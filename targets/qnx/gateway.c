/* gateway: hand-written HTTP server for the dashboard (priority 20).
 *
 *   GET  /, /app.js, ...   static files from the dashboard directory
 *   GET  /events           Server-Sent Events, the protocol in docs/EVENTS.md
 *   POST /mode/<sync|watch>, /chaos/<ai-crash|ai-hang|ai-leak|asystole|leadoff|normal>
 *                          written to /dev/beat/ctl (vitalsd stays the only writer of control state)
 *   POST /chaos/hog-on|hog-off   spawns / stops the hog process
 *   POST /therapy/pi-on|pi-off   shock requests go to therapyd's inheriting / fixed-priority channel
 *
 * Reads the ring, /otb_state and /otb_ai PROT_READ: the gateway cannot disturb the safety
 * path, and it runs below it. One thread, select() with a 50 ms tick; a client that cannot
 * keep up is dropped rather than buffered.
 *
 *   gateway -d DASHBOARD_DIR [-p 8080] [-b bindir] [-H hog_threads] [-C runmask] [-r record] [-E "env label"]
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../../core/alarms.h"
#include "../../core/cnn.h"
#include "common.h"

extern char **environ;

#define MAXCLI 32
#define OUTCAP (256u * 1024u)

typedef struct {
    int    fd;
    int    sse;
    size_t inlen;
    char   in[2048];
} client_t;

static client_t           cli[MAXCLI];
static const otb_ring_t  *ring;
static const otb_state_t *st;
static const otb_ai_t    *ai;
static const char        *dashdir, *bindir = ".", *record = "?", *envlabel = "QNX 8.0";
static int                hog_threads = 1;
static const char        *hog_mask;   /* -C: pin the load (live priority-inversion demo) */
static pid_t              hog_pid;

/* ---------- output buffer for one tick's events ---------- */
static char   out[OUTCAP];
static size_t outlen;

static void emit(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void emit(const char *fmt, ...)
{
    if (outlen >= OUTCAP - 1)
        return;
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(out + outlen, OUTCAP - outlen, fmt, ap);
    va_end(ap);
    if (k > 0)
        outlen = outlen + (size_t)k < OUTCAP ? outlen + (size_t)k : OUTCAP - 1;
}

/* ---------- HTTP helpers ---------- */
static void send_all(int fd, const char *p, size_t n)
{
    while (n > 0) {
        ssize_t k = send(fd, p, n, 0);
        if (k <= 0) {
            if (k == -1 && errno == EINTR)
                continue;
            return;
        }
        p += k;
        n -= (size_t)k;
    }
}

static void set_blocking(int fd, int blocking)
{
    int fl = fcntl(fd, F_GETFL);
    fcntl(fd, F_SETFL, blocking ? (fl & ~O_NONBLOCK) : (fl | O_NONBLOCK));
}

static void reply(int fd, int code, const char *ctype, const char *body, size_t n)
{
    char h[256];
    const char *msg = code == 200 ? "OK" : code == 404 ? "Not Found" : code == 501 ? "Not Implemented" : "Bad Request";
    int k = snprintf(h, sizeof h,
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\n"
                     "Connection: close\r\n\r\n", code, msg, ctype, n);
    set_blocking(fd, 1);
    send_all(fd, h, (size_t)k);
    send_all(fd, body, n);
}

static const char *mime(const char *path)
{
    const char *e = strrchr(path, '.');
    if (!e) return "application/octet-stream";
    if (!strcmp(e, ".html")) return "text/html; charset=utf-8";
    if (!strcmp(e, ".js")) return "text/javascript; charset=utf-8";
    if (!strcmp(e, ".css")) return "text/css; charset=utf-8";
    if (!strcmp(e, ".json")) return "application/json";
    if (!strcmp(e, ".svg")) return "image/svg+xml";
    return "application/octet-stream";
}

static void serve_file(int fd, const char *url)
{
    if (strstr(url, "..")) {
        reply(fd, 400, "text/plain", "bad path\n", 9);
        return;
    }
    char path[700];
    snprintf(path, sizeof path, "%s%s", dashdir, strcmp(url, "/") ? url : "/index.html");
    FILE *f = fopen(path, "rb");
    if (!f) {
        reply(fd, 404, "text/plain", "not found\n", 10);
        return;
    }
    struct stat sb;
    char *buf = NULL;
    size_t n = 0;
    if (fstat(fileno(f), &sb) == 0 && sb.st_size > 0 && sb.st_size < 4 * 1024 * 1024 &&
        (buf = malloc((size_t)sb.st_size)) != NULL)
        n = fread(buf, 1, (size_t)sb.st_size, f);
    fclose(f);
    reply(fd, 200, mime(path), buf ? buf : "", n);
    free(buf);
}

/* ---------- commands ---------- */
static int ctl(const char *cmd)
{
    int fd = open("/dev/beat/ctl", O_WRONLY);
    if (fd == -1)
        return -1;
    ssize_t k = write(fd, cmd, strlen(cmd));
    close(fd);
    return k == (ssize_t)strlen(cmd) ? 0 : -1;
}

static int hog(int on)
{
    if (!on) {
        if (hog_pid > 0)
            kill(hog_pid, SIGTERM);
        return 0;
    }
    if (hog_pid > 0)
        return 0;
    char path[600], n[16];
    snprintf(path, sizeof path, "%s/hog", bindir);
    snprintf(n, sizeof n, "%d", hog_threads);
    /* priority 40, at most 5 minutes even if nobody presses "stop" */
    char *argv[] = { path, "-n", n, "-p", "40", "-s", "300", hog_mask ? "-c" : NULL, (char *)hog_mask, NULL };
    int e = posix_spawn(&hog_pid, path, NULL, NULL, argv, environ);
    if (e) {
        otb_log(OTB_WARN, "spawn hog: %s", strerror(e));
        hog_pid = 0;
        return -1;
    }
    return 0;
}

static void command(int fd, const char *url)
{
    static const struct { const char *url, *cmd; } map[] = {
        { "/mode/sync", "sync" },         { "/mode/watch", "watch" },
        { "/chaos/ai-crash", "crash" },   { "/chaos/ai-hang", "hang" },   { "/chaos/ai-leak", "leak" },
        { "/chaos/asystole", "asystole" }, { "/chaos/leadoff", "leadoff" }, { "/chaos/normal", "normal" },
        { "/therapy/pi-on", "pi-on" },    { "/therapy/pi-off", "pi-off" },
    };
    int rc = 1;
    if (!strcmp(url, "/chaos/hog-on"))
        rc = hog(1);
    else if (!strcmp(url, "/chaos/hog-off"))
        rc = hog(0);
    else
        for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
            if (!strcmp(url, map[i].url))
                rc = ctl(map[i].cmd);
    if (rc == 0)
        reply(fd, 200, "text/plain", "ok\n", 3);
    else if (rc > 0)
        reply(fd, 404, "text/plain", "unknown command\n", 16);
    else
        reply(fd, 501, "text/plain", "command failed on the target\n", 29);
    otb_log(OTB_INFO, "%s -> %s", url, rc == 0 ? "ok" : "failed");
}

/* ---------- event stream ---------- */
static otb_reader_t rd;
static uint32_t     epoch, ev_pos, log_pos, alarm_pos, ai_pos;
static uint64_t     next_stats;

static void hello(void)
{
    emit("event: hello\ndata: {\"type\":\"hello\",\"source\":\"qnx\",\"record\":\"%s\",\"fs\":%u,\"mode\":\"%s\","
         "\"limit_ms\":%u,\"env\":\"%s\"}\n\n", record, OTB_FS_HZ,
         atomic_load(&st->mode) == MODE_WATCH ? "watch" : "sync", st->limit_us / 1000u, envlabel);
}

static void hist_json(const char *name, const hist_t *h, int comma)
{
    emit("\"%s\":{\"p50_us\":%.1f,\"p99_us\":%.1f,\"max_us\":%.1f}%s", name, (double)hist_quantile(h, 500) / 1e3,
         (double)hist_quantile(h, 990) / 1e3, h->count ? (double)h->max / 1e3 : 0.0, comma ? "," : "");
}

static void stats_and_health(void)
{
    uint32_t tb = atomic_load(&st->sync_true_beats), on = atomic_load(&st->sync_count[SV_ON_BEAT]);
    uint32_t gated = atomic_load(&st->sync_gated[SG_LEADOFF]) + atomic_load(&st->sync_gated[SG_SATURATED]) +
                     atomic_load(&st->sync_gated[SG_LOCKOUT]);
    emit("event: stats\ndata: {\"type\":\"stats\",\"beats\":%u,\"shockable_pct\":%.2f,\"skips\":%u,\"gated\":%u,"
         "\"escapes\":%u,\"hog\":%d,\"hog_threads\":%d,\"fault\":%u,\"mode\":\"%s\",\"dropped_events\":0,"
         "\"leadoff\":%u,\"lockout\":%u,", tb, tb ? 100.0 * on / tb : 0.0,
         atomic_load(&st->sync_inhibited), gated, atomic_load(&st->sync_escapes), hog_pid > 0, hog_threads,
         atomic_load(&st->ecg_fault), atomic_load(&st->mode) == MODE_WATCH ? "watch" : "sync",
         atomic_load(&st->sync_leadoff), atomic_load(&st->sync_lockout));
    hist_json("wake", &st->ecg_wake, 1);
    hist_json("age", &st->sync_age, 1);
    hist_json("shock", &st->sync_shock, 1);
    hist_json("eps", &st->sync_eps, 1);
    hist_json("alarm", &st->alarm_latency, 1);
    emit("\"counts\":{");
    for (int v = 0; v < SV__COUNT; v++)
        emit("\"%s\":%u%s", sync_verdict_name((sync_verdict_t)v), atomic_load(&st->sync_count[v]),
             v + 1 < SV__COUNT ? "," : "");
    emit("},\"therapy\":{\"pi\":%u,\"down\":%u,\"modes\":[", atomic_load(&st->th_pi), atomic_load(&st->th_down));
    for (int m = 0; m < 2; m++)
        emit("%s{\"mode\":\"%s\",\"requests\":%u,\"ok\":%u,\"timeouts\":%u,\"stale\":%u,\"refused\":%u,"
             "\"blocked_last_ms\":%.2f,\"blocked_max_ms\":%.2f}", m ? "," : "", m == TH_CH_PI ? "inheritance" : "fixed",
             atomic_load(&st->th_req[m]), atomic_load(&st->th_ok[m]), atomic_load(&st->th_timeout[m]),
             atomic_load(&st->th_stale[m]), atomic_load(&st->th_refused[m]), atomic_load(&st->th_block_last_us[m]) / 1e3,
             atomic_load(&st->th_block_max_us[m]) / 1e3);
    emit("]}}\n\n");

    emit("event: health\ndata: {\"type\":\"health\",\"uptime_s\":%.1f,\"procs\":[",
         (double)(otb_now_ns() - st->boot_ns) / 1e9);
    for (uint32_t i = 0; i < st->nchild && i < OTB_MAX_CHILD; i++) {
        const otb_child_t *c = &st->child[i];
        int s = atomic_load(&c->last_status);
        char why[32] = "";
        if (atomic_load(&c->restarts)) {
            if (WIFSIGNALED(s))
                snprintf(why, sizeof why, "signal %d", WTERMSIG(s));
            else if (WIFEXITED(s))
                snprintf(why, sizeof why, "exit %d", WEXITSTATUS(s));
        }
        emit("%s{\"name\":\"%s\",\"state\":\"%s\",\"pid\":%d,\"restarts\":%u,\"hb_kills\":%u,\"last_exit\":\"%s\","
             "\"last_restart_ms\":%.2f,\"max_restart_ms\":%.2f}", i ? "," : "", c->name,
             atomic_load(&c->pid) > 0 ? "running" : "restarting", atomic_load(&c->pid), atomic_load(&c->restarts),
             atomic_load(&c->heartbeat_kills), why, (double)atomic_load(&c->last_recovery_us) / 1e3,
             (double)atomic_load(&c->max_recovery_us) / 1e3);
    }
    const otb_svc_t *v = &st->net;
    uint32_t vs = atomic_load(&v->state);
    if (vs != SVC_UNWATCHED) {
        static const char *svs[] = { "", "running", "restoring", "failed" };
        emit("],\"services\":[{\"name\":\"%s\",\"state\":\"%s\",\"pid\":%d,\"restarts\":%u,\"step\":\"%s\","
             "\"socket_ms\":%.1f,\"address_ms\":%.1f,\"ssh_ms\":%.1f,\"dashboard_ms\":%.1f,\"max_address_ms\":%.1f,"
             "\"during\":{\"beats\":%u,\"on_beat\":%u,\"late\":%u,\"skipped\":%u}}",
             v->name, svs[vs < 4 ? vs : 0], atomic_load(&v->pid), atomic_load(&v->restarts), v->step,
             atomic_load(&v->stack_us) / 1e3, atomic_load(&v->addr_us) / 1e3, atomic_load(&v->ssh_us) / 1e3,
             atomic_load(&v->dash_us) / 1e3, atomic_load(&v->max_addr_us) / 1e3, atomic_load(&v->beats_during),
             atomic_load(&v->on_beat_during), atomic_load(&v->late_during), atomic_load(&v->skipped_during));
    }
    emit("],\"ai\":{\"pid\":%d,\"classified\":%llu,\"leaked_mib\":%llu}}\n\n", atomic_load(&ai->pid),
         (unsigned long long)atomic_load(&ai->classified),
         (unsigned long long)(atomic_load(&ai->leaked_bytes) >> 20));
}

static uint32_t us_to_idx(uint64_t us, uint64_t t0)
{
    uint64_t ns = us * 1000u;
    return ns > t0 ? (uint32_t)((ns - t0) * OTB_FS_HZ / 1000000000ull) : 0;
}

static void reset_positions(void)
{
    otb_reader_init(&rd, ring);
    epoch = atomic_load(&st->epoch);
    ev_pos = atomic_load(&st->sync_ev_head);
    log_pos = atomic_load(&st->sync_log_head);
    alarm_pos = atomic_load(&st->alarm_log_head);
    ai_pos = atomic_load(&ai->log_head);
}

static void tick(void)
{
    outlen = 0;
    if (atomic_load(&st->epoch) != epoch) {   /* ecg_src restarted: dashboard starts over */
        reset_positions();
        hello();
    }
    uint64_t t0 = atomic_load(&st->t0_ns);

    /* ECG samples since the last tick; annotations become "truth" marks */
    otb_sample_t s;
    int first = 1;
    uint32_t truth[64], ntruth = 0;
    while (otb_ring_read(ring, &rd, &s) == OTB_RD_OK) {
        if (first)
            emit("event: ecg\ndata: {\"type\":\"ecg\",\"idx0\":%u,\"v\":[%d", s.idx, s.v);
        else
            emit(",%d", s.v);
        first = 0;
        if ((s.flags & OTB_F_ANN_BEAT) && ntruth < 64)
            truth[ntruth++] = s.idx;
    }
    if (!first)
        emit("]}\n\n");
    for (uint32_t i = 0; i < ntruth; i++)
        emit("event: truth\ndata: {\"type\":\"truth\",\"idx\":%u,\"sym\":\"\\u00b7\"}\n\n", truth[i]);

    /* syncd events */
    uint32_t h = atomic_load_explicit(&st->sync_ev_head, memory_order_acquire);
    if (h - ev_pos > OTB_EVLOG)
        ev_pos = h - OTB_EVLOG;
    for (; ev_pos != h; ev_pos++) {
        const otb_ev_t *e = &st->sync_ev[ev_pos % OTB_EVLOG];
        switch (e->type) {
        case EV_BEAT:
            emit("event: beat\ndata: {\"type\":\"beat\",\"idx\":%u,\"cross_idx\":%u,\"detect_idx\":%u,\"hr_x10\":%u}\n\n",
                 e->idx, e->a, e->b, atomic_load(&st->hr_x10));
            break;
        case EV_SHOCK:
            /* a = 1: therapyd acted after syncd had stopped waiting for it */
            emit("event: shock\ndata: {\"type\":\"shock\",\"r_est_idx\":%u,\"edge_after_r_est_us\":%lld%s}\n\n", e->idx,
                 (long long)e->v, e->a == 1 ? ",\"stale\":true" : "");
            break;
        case EV_SKIP: {
            /* a = 0: interlock (too late to fire); 2: therapyd did not reply by the deadline;
             * 3: therapyd not running; 4: therapyd refused it as past its deadline */
            static const char *why[] = { "interlock", "interlock", "driver-timeout", "driver-down",
                                         "driver-refused" };
            emit("event: skip\ndata: {\"type\":\"skip\",\"r_est_idx\":%u,\"late_by_us\":%lld,\"why\":\"%s\"}\n\n",
                 e->idx, (long long)e->v, why[e->a < 5 ? e->a : 0]);
            break;
        }
        case EV_GATE:
            emit("event: gate\ndata: {\"type\":\"gate\",\"r_est_idx\":%u,\"reason\":\"%s\"}\n\n", e->idx,
                 sync_gate_reason_name((sync_gate_reason_t)e->a));
            break;
        default:
            break;
        }
    }

    /* verdicts (judged against the true R) */
    h = atomic_load(&st->sync_log_head);
    if (h - log_pos > OTB_SYNC_LOG)
        log_pos = h - OTB_SYNC_LOG;
    for (; log_pos != h; log_pos++) {
        const sync_result_t *r = &st->sync_log[log_pos % OTB_SYNC_LOG];
        uint64_t at = r->r_us ? r->r_us : r->shock_us;
        emit("event: verdict\ndata: {\"type\":\"verdict\",\"verdict\":\"%s\",\"r_idx\":%u,\"delay_us\":%lld}\n\n",
             sync_verdict_name(r->verdict), us_to_idx(at, t0), (long long)r->delay_us);
    }

    /* alarms */
    h = atomic_load(&st->alarm_log_head);
    if (h - alarm_pos > OTB_ALARM_LOG)
        alarm_pos = h - OTB_ALARM_LOG;
    for (; alarm_pos != h; alarm_pos++) {
        const otb_alarm_ev_t *e = &st->alarm_log[alarm_pos % OTB_ALARM_LOG];
        emit("event: alarm\ndata: {\"type\":\"alarm\",\"name\":\"%s\",\"state\":\"%s\",\"idx\":%u,\"latency_us\":%u}\n\n",
             alarm_name(e->bit), e->raised ? "raised" : "cleared", e->idx, e->latency_us);
    }

    /* AI advisories */
    h = atomic_load(&ai->log_head);
    if (h - ai_pos > OTB_AI_LOG)
        ai_pos = h - OTB_AI_LOG;
    for (; ai_pos != h; ai_pos++) {
        const otb_advisory_t *a = &ai->log[ai_pos % OTB_AI_LOG];
        emit("event: advisory\ndata: {\"type\":\"advisory\",\"idx\":%u,\"class\":\"%s\",\"logits\":[]}\n\n", a->idx,
             cnn_class_name(a->cls));
    }

    uint64_t now = otb_now_ns();
    if (now >= next_stats) {
        next_stats = now + 1000000000ull;
        stats_and_health();
    }
}

static void drop(client_t *c)
{
    close(c->fd);
    c->fd = -1;
}

static void broadcast(void)
{
    if (!outlen)
        return;
    for (int i = 0; i < MAXCLI; i++) {
        if (cli[i].fd < 0 || !cli[i].sse)
            continue;
        ssize_t k = send(cli[i].fd, out, outlen, 0);
        if (k != (ssize_t)outlen)
            drop(&cli[i]);   /* too slow or gone: never buffer for a client */
    }
}

static void handle(client_t *c)
{
    char method[8], url[256];
    if (sscanf(c->in, "%7s %255s", method, url) != 2) {
        drop(c);
        return;
    }
    char *q = strchr(url, '?');
    if (q)
        *q = 0;
    if (!strcmp(method, "GET") && !strcmp(url, "/events")) {
        static const char h[] = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\n"
                                "Connection: keep-alive\r\n\r\n";
        send_all(c->fd, h, sizeof h - 1);
        size_t keep = outlen;
        outlen = 0;
        hello();
        stats_and_health();
        send_all(c->fd, out, outlen);
        outlen = keep;
        c->sse = 1;
        return;
    }
    if (!strcmp(method, "GET"))
        serve_file(c->fd, url);
    else if (!strcmp(method, "POST"))
        command(c->fd, url);
    else
        reply(c->fd, 400, "text/plain", "bad request\n", 12);
    drop(c);
}

int main(int argc, char **argv)
{
    int port = 8080, c;
    long nc = sysconf(_SC_NPROCESSORS_ONLN);
    hog_threads = nc > 1 ? (int)nc - 1 : 1;   /* leave one core for the network stack and us */
    while ((c = getopt(argc, argv, "d:p:b:H:r:E:C:")) != -1) {
        switch (c) {
        case 'd': dashdir = optarg; break;
        case 'p': port = atoi(optarg); break;
        case 'b': bindir = optarg; break;
        case 'H': hog_threads = atoi(optarg); break;
        case 'C': hog_mask = optarg; break;
        case 'r': record = strrchr(optarg, '/') ? strrchr(optarg, '/') + 1 : optarg; break;
        case 'E': envlabel = optarg; break;
        default: return 2;
        }
    }
    otb_log_init("gateway");
    if (!dashdir) {
        fprintf(stderr, "usage: gateway -d DASHBOARD_DIR [-p port] [-b bindir] [-H hog_threads] [-r record] [-E env]\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    ring = otb_shm_map(OTB_SHM_RING, sizeof(otb_ring_t), 0, 0);
    st = otb_shm_map(OTB_SHM_STATE, sizeof(otb_state_t), 0, 0);
    ai = otb_shm_map(OTB_SHM_AI, sizeof(otb_ai_t), 0, 0);
    if (!ring || !st || !ai || !otb_ring_valid(ring) || st->magic != OTB_STATE_MAGIC) {
        otb_log(OTB_ERR, "shared memory not initialised (start through supervisor)");
        return 1;
    }
    int ls = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    if (ls == -1 || bind(ls, (struct sockaddr *)&sa, sizeof sa) == -1 || listen(ls, 16) == -1) {
        otb_log(OTB_ERR, "listen on %d: %s", port, strerror(errno));
        return 1;
    }
    set_blocking(ls, 0);
    for (int i = 0; i < MAXCLI; i++)
        cli[i].fd = -1;
    reset_positions();
    otb_log(OTB_INFO, "dashboard on port %d from %s, hog button uses %d thread(s)", port, dashdir, hog_threads);

    uint64_t next_tick = otb_now_ns();
    for (;;) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ls, &rf);
        int maxfd = ls;
        for (int i = 0; i < MAXCLI; i++)
            if (cli[i].fd >= 0) {
                FD_SET(cli[i].fd, &rf);
                if (cli[i].fd > maxfd)
                    maxfd = cli[i].fd;
            }
        uint64_t now = otb_now_ns();
        uint64_t wait = next_tick > now ? next_tick - now : 0;
        struct timeval tv = { (time_t)(wait / 1000000000ull), (suseconds_t)((wait % 1000000000ull) / 1000u) };
        int n = select(maxfd + 1, &rf, NULL, NULL, &tv);
        if (n > 0 && FD_ISSET(ls, &rf)) {
            int fd = accept(ls, NULL, NULL);
            if (fd >= 0) {
                int slot = -1;
                for (int i = 0; i < MAXCLI && slot < 0; i++)
                    if (cli[i].fd < 0)
                        slot = i;
                if (slot < 0) {
                    close(fd);
                } else {
                    set_blocking(fd, 0);
                    cli[slot] = (client_t){ .fd = fd };
                }
            }
        }
        for (int i = 0; n > 0 && i < MAXCLI; i++) {
            client_t *k = &cli[i];
            if (k->fd < 0 || !FD_ISSET(k->fd, &rf))
                continue;
            ssize_t r = recv(k->fd, k->in + k->inlen, sizeof k->in - 1 - k->inlen, 0);
            if (r <= 0) {
                drop(k);
                continue;
            }
            if (k->sse)
                continue;        /* SSE clients send nothing we need */
            k->inlen += (size_t)r;
            k->in[k->inlen] = 0;
            if (strstr(k->in, "\r\n\r\n"))
                handle(k);
            else if (k->inlen >= sizeof k->in - 1)
                drop(k);
        }
        if (hog_pid > 0 && waitpid(hog_pid, NULL, WNOHANG) == hog_pid)
            hog_pid = 0;
        now = otb_now_ns();
        if (now >= next_tick) {
            next_tick = now + 50000000ull;
            tick();
            broadcast();
        }
    }
}

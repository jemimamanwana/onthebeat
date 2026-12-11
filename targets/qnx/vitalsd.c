/* vitalsd: resource manager that makes the system cat-able (priority 30).
 *
 *   /dev/beat/hr          heart rate (bpm); "--" with no rate or during asystole / lead-off
 *   /dev/beat/alarms      active alarms and recent alarm events with their latency
 *   /dev/beat/sync        Sync mode: verdict counts, skips, escapes, last shocks
 *   /dev/beat/latency     latency histograms (p50 / p99 / p99.9 / max)
 *   /dev/beat/advisories  AI classifier output (advisory only)
 *   /dev/beat/health      per-process pid, restarts, exit status, recovery time
 *   /dev/beat/ctl         write commands:  echo crash > /dev/beat/ctl
 *                           crash | hang | leak          fault in the AI process
 *                           asystole | leadoff | normal  ECG input fault
 *                           pi-on | pi-off  therapyd channel: priority inheritance on / off
 *                           sync | watch                 mode shown by the dashboard
 *
 * Text is rendered when a reader opens the file at offset 0, from shared memory that the
 * safety-path processes write. vitalsd never sits on the safety path: if it dies, the
 * shocks and alarms carry on and the supervisor restarts it.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/iofunc.h>    /* before dispatch.h, so RESMGR_OCB_T is iofunc_ocb_t */
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include "../../core/alarms.h"
#include "../../core/cnn.h"
#include "common.h"

typedef struct {
    iofunc_attr_t attr;      /* must be first: ocb->attr points here */
    const char   *name;
    mode_t        mode;
    size_t        len;
    char          buf[8192];
} node_t;

static node_t nodes[] = {
    { .name = "hr", .mode = 0444 },      { .name = "alarms", .mode = 0444 },
    { .name = "sync", .mode = 0444 },    { .name = "latency", .mode = 0444 },
    { .name = "advisories", .mode = 0444 }, { .name = "health", .mode = 0444 },
    { .name = "ctl", .mode = 0666 },
};
#define NNODES (sizeof nodes / sizeof nodes[0])

static otb_state_t    *st;
static const otb_ai_t *ai;

static void put(node_t *n, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(node_t *n, const char *fmt, ...)
{
    if (n->len >= sizeof n->buf)
        return;
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(n->buf + n->len, sizeof n->buf - n->len, fmt, ap);
    va_end(ap);
    if (k > 0)
        n->len += (size_t)k < sizeof n->buf - n->len ? (size_t)k : sizeof n->buf - n->len - 1;
}

static double sec_of(uint32_t idx) { return (double)idx / OTB_FS_HZ; }

static void hist_row(node_t *n, const char *label, const hist_t *h)
{
    if (h->count == 0) {
        put(n, "%-34s %10s\n", label, "no data");
        return;
    }
    put(n, "%-34s %10llu %10.1f %10.1f %10.1f %10.1f\n", label, (unsigned long long)h->count,
        (double)hist_quantile(h, 500) / 1e3, (double)hist_quantile(h, 990) / 1e3,
        (double)hist_quantile(h, 999) / 1e3, (double)h->max / 1e3);
}

static void render(node_t *n)
{
    n->len = 0;
    if (!strcmp(n->name, "hr")) {
        uint32_t hr = atomic_load(&st->hr_x10);
        /* hr_x10 only changes on a beat, so during asystole or lead-off it still holds the
         * last rate; show no rate then, as the dashboard does */
        uint32_t act = atomic_load(&st->alarms_active);
        if (hr && !(act & (ALM_ASYSTOLE | ALM_LEADOFF)))
            put(n, "%u.%u\n", hr / 10u, hr % 10u);
        else
            put(n, "--\n");
    } else if (!strcmp(n->name, "alarms")) {
        uint32_t act = atomic_load(&st->alarms_active);
        put(n, "active:");
        if (!act)
            put(n, " none");
        for (uint32_t b = 1; b <= ALM_LEADOFF; b <<= 1)
            if (act & b)
                put(n, " %s", alarm_name(b));
        put(n, "\nrecent events (criteria met -> published):\n");
        uint32_t h = atomic_load(&st->alarm_log_head);
        for (uint32_t i = h > OTB_ALARM_LOG ? h - OTB_ALARM_LOG : 0; i < h; i++) {
            const otb_alarm_ev_t *e = &st->alarm_log[i % OTB_ALARM_LOG];
            put(n, "  %-9s %-7s at %9.3f s   latency %u us\n", alarm_name(e->bit),
                e->raised ? "raised" : "cleared", sec_of(e->idx), e->latency_us);
        }
    } else if (!strcmp(n->name, "sync")) {
        uint32_t tb = atomic_load(&st->sync_true_beats);
        uint32_t on = atomic_load(&st->sync_count[SV_ON_BEAT]);
        put(n, "window %u ms after the detector's R estimate\n", st->limit_us / 1000u);
        put(n, "beats %u   shocked within window %.2f%%   skipped by interlock %u   escapes %u\n", tb,
            tb ? 100.0 * on / tb : 0.0, atomic_load(&st->sync_inhibited), atomic_load(&st->sync_escapes));
        put(n, "signal gate: %s%s   blocked: lead-off %u, saturated %u, lockout %u\n",
            atomic_load(&st->sync_leadoff) ? "LEAD-OFF, shocks blocked" : "ok",
            atomic_load(&st->sync_lockout) ? "  (lockout active)" : "",
            atomic_load(&st->sync_gated[SG_LEADOFF]), atomic_load(&st->sync_gated[SG_SATURATED]),
            atomic_load(&st->sync_gated[SG_LOCKOUT]));
        put(n, "therapyd: requests go to the %s channel   driver down %u\n",
            atomic_load(&st->th_pi) ? "priority-inheritance" : "FIXED-priority (inheritance off)",
            atomic_load(&st->th_down));
        for (int m = 0; m < 2; m++)
            put(n, "  %-11s requests %u  in time %u  no reply by the deadline %u  acted after syncd gave up %u"
                   "  stale, refused %u  syncd blocked max %.2f ms\n", m == TH_CH_PI ? "inheritance" : "fixed",
                atomic_load(&st->th_req[m]), atomic_load(&st->th_ok[m]), atomic_load(&st->th_timeout[m]),
                atomic_load(&st->th_stale[m]), atomic_load(&st->th_refused[m]),
                atomic_load(&st->th_block_max_us[m]) / 1e3);
        put(n, "verdicts:");
        for (int v = 0; v < SV__COUNT; v++)
            put(n, " %s %u", sync_verdict_name((sync_verdict_t)v), atomic_load(&st->sync_count[v]));
        uint64_t t0 = atomic_load(&st->t0_ns);
        put(n, "\nlast shocks (time of R, shock - R):\n");
        uint32_t h = atomic_load(&st->sync_log_head);
        for (uint32_t i = h > 16u ? h - 16u : 0; i < h; i++) {
            const sync_result_t *r = &st->sync_log[i % OTB_SYNC_LOG];
            double rt = r->r_us && r->r_us * 1000u >= t0 ? (double)(r->r_us * 1000u - t0) / 1e9 : 0.0;
            put(n, "  %-10s R %9.3f s   %+8.1f ms\n", sync_verdict_name(r->verdict), rt, (double)r->delay_us / 1e3);
        }
    } else if (!strcmp(n->name, "latency")) {
        put(n, "%-34s %10s %10s %10s %10s %10s\n", "(microseconds)", "count", "p50", "p99", "p99.9", "max");
        hist_row(n, "ecg_src timer wake", &st->ecg_wake);
        hist_row(n, "syncd sample age", &st->sync_age);
        hist_row(n, "syncd time to shock (R -> edge)", &st->sync_shock);
        hist_row(n, "syncd epsilon (check -> edge)", &st->sync_eps);
        hist_row(n, "guardian sample age", &st->guard_age);
        hist_row(n, "guardian alarm latency", &st->alarm_latency);
    } else if (!strcmp(n->name, "advisories")) {
        put(n, "ADVISORY ONLY: never gates a shock or an alarm\n");
        if (ai->magic != OTB_AI_MAGIC) {
            put(n, "no classifier output\n");
            return;
        }
        put(n, "ai_analyst pid %d, beats classified %llu, leaked %llu MiB\n", atomic_load(&ai->pid),
            (unsigned long long)atomic_load(&ai->classified),
            (unsigned long long)(atomic_load(&ai->leaked_bytes) >> 20));
        put(n, "class counts:");
        for (int c = 0; c < CNN_CLASSES; c++)
            put(n, " %s %u", cnn_class_name(c), atomic_load(&ai->class_count[c]));
        put(n, "\nlast beats:\n");
        uint32_t h = atomic_load(&ai->log_head);
        for (uint32_t i = h > 10u ? h - 10u : 0; i < h; i++)
            put(n, "  %9.3f s  %s\n", sec_of(ai->log[i % OTB_AI_LOG].idx), cnn_class_name(ai->log[i % OTB_AI_LOG].cls));
    } else if (!strcmp(n->name, "health")) {
        uint64_t now = otb_now_ns();
        put(n, "up %.1f s\n", (double)(now - st->boot_ns) / 1e9);
        put(n, "%-11s %7s %8s %8s %-28s %13s %13s\n", "process", "pid", "restarts", "hb_kills", "last exit",
            "recovery_us", "max_recov_us");
        for (uint32_t i = 0; i < st->nchild && i < OTB_MAX_CHILD; i++) {
            const otb_child_t *c = &st->child[i];
            char why[40] = "-";
            if (atomic_load(&c->restarts)) {
                int s = atomic_load(&c->last_status);
                if (WIFSIGNALED(s))
                    snprintf(why, sizeof why, "signal %d", WTERMSIG(s));
                else if (WIFEXITED(s))
                    snprintf(why, sizeof why, "exit %d", WEXITSTATUS(s));
            }
            put(n, "%-11s %7d %8u %8u %-28s %13llu %13llu\n", c->name, atomic_load(&c->pid),
                atomic_load(&c->restarts), atomic_load(&c->heartbeat_kills), why,
                (unsigned long long)atomic_load(&c->last_recovery_us),
                (unsigned long long)atomic_load(&c->max_recovery_us));
        }
        const otb_svc_t *v = &st->net;
        uint32_t vs = atomic_load(&v->state);
        if (vs != SVC_UNWATCHED) {
            static const char *svs[] = { "-", "up", "RESTORING", "FAILED" };
            put(n, "\nsystem service (started by SLM, guarded by the supervisor)\n");
            put(n, "%-11s %7d %8u  %-9s %s\n", v->name, atomic_load(&v->pid), atomic_load(&v->restarts),
                svs[vs < 4 ? vs : 0], v->step);
            if (atomic_load(&v->restarts))
                put(n, "  last restore, from the death notice: /dev/socket %.1f ms, vtnet0 address %.1f ms, "
                       "ssh %.1f ms, dashboard %.1f ms\n"
                       "  safety path meanwhile: %u beats, %u shocked on the beat, %u late, %u skipped\n",
                    atomic_load(&v->stack_us) / 1e3, atomic_load(&v->addr_us) / 1e3, atomic_load(&v->ssh_us) / 1e3,
                    atomic_load(&v->dash_us) / 1e3, atomic_load(&v->beats_during), atomic_load(&v->on_beat_during),
                    atomic_load(&v->late_during), atomic_load(&v->skipped_during));
        }
    } else if (!strcmp(n->name, "ctl")) {
        static const char *fault[] = { "normal", "asystole", "leadoff" };
        uint32_t f = atomic_load(&st->ecg_fault);
        put(n, "mode %s, ecg %s\n", atomic_load(&st->mode) == MODE_WATCH ? "watch" : "sync", f < 3 ? fault[f] : "?");
        put(n, "therapyd channel: %s\n", atomic_load(&st->th_pi) ? "pi (inheritance)" : "fixed (inheritance off)");
        put(n, "commands: crash hang leak | asystole leadoff normal | sync watch | pi-on pi-off\n");
    }
}

static int command(const char *cmd)
{
    if (!strcmp(cmd, "crash") || !strcmp(cmd, "hang") || !strcmp(cmd, "leak")) {
        atomic_store(&st->ai_chaos, cmd[0] == 'c' ? AI_CRASH : cmd[0] == 'h' ? AI_HANG : AI_LEAK);
        atomic_fetch_add(&st->ai_chaos_seq, 1u);
    } else if (!strcmp(cmd, "asystole")) {
        atomic_store(&st->ecg_fault, ECG_ASYSTOLE);
    } else if (!strcmp(cmd, "leadoff")) {
        atomic_store(&st->ecg_fault, ECG_LEADOFF);
    } else if (!strcmp(cmd, "normal")) {
        atomic_store(&st->ecg_fault, ECG_NORMAL);
    } else if (!strcmp(cmd, "sync")) {
        atomic_store(&st->mode, MODE_SYNC);
    } else if (!strcmp(cmd, "watch")) {
        atomic_store(&st->mode, MODE_WATCH);
    } else if (!strcmp(cmd, "pi-on")) {
        atomic_store(&st->th_pi, 1u);
    } else if (!strcmp(cmd, "pi-off")) {
        atomic_store(&st->th_pi, 0u);
    } else {
        return EINVAL;
    }
    otb_log(OTB_INFO, "ctl: %s", cmd);
    return EOK;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;
    node_t *n = (node_t *)ocb->attr;
    if (ocb->offset == 0)
        render(n);
    size_t off = (size_t)ocb->offset;
    size_t nb = off < n->len ? n->len - off : 0;
    if (nb > msg->i.nbytes)
        nb = msg->i.nbytes;
    _IO_SET_READ_NBYTES(ctp, nb);
    if (nb == 0)
        return _RESMGR_NPARTS(0);
    SETIOV(ctp->iov, n->buf + off, nb);
    ocb->offset += (off_t)nb;
    return _RESMGR_NPARTS(1);
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;
    node_t *n = (node_t *)ocb->attr;
    if (strcmp(n->name, "ctl"))
        return EBADF;
    size_t nb = msg->i.nbytes;
    char cmd[64];
    size_t take = nb < sizeof cmd - 1 ? nb : sizeof cmd - 1;
    if (resmgr_msgget(ctp, cmd, take, sizeof msg->i) == -1)
        return errno;
    cmd[take] = 0;
    for (size_t i = 0; i < take; i++)   /* "crash\n" -> "crash" */
        if (cmd[i] == '\n' || cmd[i] == '\r' || cmd[i] == ' ')
            cmd[i] = 0;
    status = command(cmd);
    if (status != EOK)
        return status;
    _IO_SET_WRITE_NBYTES(ctp, nb);
    return _RESMGR_NPARTS(0);
}

int main(void)
{
    otb_log_init("vitalsd");
    st = otb_shm_map(OTB_SHM_STATE, sizeof(otb_state_t), 0, 1);
    ai = otb_shm_map(OTB_SHM_AI, sizeof(otb_ai_t), 0, 0);
    if (!st || !ai || st->magic != OTB_STATE_MAGIC) {
        otb_log(OTB_ERR, "shared memory not initialised (start through supervisor)");
        return 1;
    }
    dispatch_t *dpp = dispatch_create();
    if (!dpp) {
        otb_log(OTB_ERR, "dispatch_create: %s", strerror(errno));
        return 1;
    }
    static resmgr_connect_funcs_t cf;
    static resmgr_io_funcs_t io;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &io);
    io.read = io_read;
    io.write = io_write;
    resmgr_attr_t ra;
    memset(&ra, 0, sizeof ra);
    ra.nparts_max = 1;
    ra.msg_max_size = 2048;
    for (size_t i = 0; i < NNODES; i++) {
        char path[64];
        snprintf(path, sizeof path, "/dev/beat/%s", nodes[i].name);
        iofunc_attr_init(&nodes[i].attr, S_IFREG | nodes[i].mode, NULL, NULL);
        if (resmgr_attach(dpp, &ra, path, _FTYPE_ANY, 0, &cf, &io, &nodes[i].attr) == -1) {
            otb_log(OTB_ERR, "resmgr_attach %s: %s", path, strerror(errno));
            return 1;
        }
    }
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (!ctp) {
        otb_log(OTB_ERR, "dispatch_context_alloc failed");
        return 1;
    }
    otb_log(OTB_INFO, "serving /dev/beat/");
    for (;;) {
        dispatch_context_t *c2 = dispatch_block(ctp);
        if (!c2) {
            if (errno == EINTR)
                continue;
            otb_log(OTB_ERR, "dispatch_block: %s", strerror(errno));
            return 1;
        }
        ctp = c2;
        dispatch_handler(ctp);
    }
}

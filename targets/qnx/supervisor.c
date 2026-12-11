/* supervisor: starts the whole system and keeps it running (priority 63).
 *
 *  - creates and initialises the shared-memory objects (/otb_ring, /otb_state, /otb_ai)
 *  - posix_spawn()s each process with SCHED_FIFO at its priority
 *  - caps ai_analyst's address space with prlimit(RLIMIT_AS) right after spawning it
 *  - a reaper thread blocks in waitpid() and turns each death into a pulse, so a crash is
 *    noticed immediately and the process is restarted
 *  - ai_analyst sends a heartbeat pulse every 100 ms; after 300 ms of silence it is killed
 *    (SIGKILL) and restarted
 *  - records restarts, exit status and recovery time per process in /otb_state, which
 *    vitalsd serves as /dev/beat/health
 *
 *  - with -N, also guards the network stack (io-sock), which SLM starts, not us: see netguard.c
 *
 *   supervisor -r /data/home/qnxuser/otb/data/201 [-b bindir] [-m ai_mem_mib] [-L limit_ms]
 *              [-g dashboard_dir | -g none] [-E "environment label for the dashboard"]
 *              [-N [-A "io-sock arguments"]] [-c runmask]
 *   -c MASK   live priority-inversion demo: therapyd runs on the lowest CPU in MASK and the
 *             dashboard's load (hog) puts one thread on each CPU in MASK, e.g. 0xE: CPU 1 for
 *             therapyd, hogs on 1-3, CPU 0 stays free for the dashboard and ssh
 */
#include <errno.h>
#include <libgen.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "common.h"
#include "netguard.h"

extern char **environ;

#define HB_TIMEOUT_NS    300000000ull   /* 3 missed heartbeats */
#define HB_GRACE_NS     2000000000ull   /* time allowed for a new AI to send its first one */
#define RESPAWN_GAP_NS   200000000ull   /* minimum time between two starts of one process */

typedef struct {
    const char *name;
    int         prio;
    char       *argv[12];
    int         is_ai;
    /* runtime */
    uint64_t    spawned_ns, last_hb_ns, death_ns;
    int         awaiting_hb;      /* AI restarted, first heartbeat not seen yet */
    int         respawn_due;
} child_t;

static otb_state_t    *st;
static child_t         ch[OTB_MAX_CHILD];
static unsigned        nch;
static char            bindir[512];
static uint64_t        ai_mem;
static int             self_coid;
static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t quit;

static void on_signal(int s) { (void)s; quit = 1; }

static int spawn_child(unsigned i)
{
    child_t *c = &ch[i];
    char path[600];
    snprintf(path, sizeof path, "%s/%s", bindir, c->name);
    c->argv[0] = path;

    posix_spawnattr_t a;
    posix_spawnattr_init(&a);
    struct sched_param sp = { .sched_priority = c->prio };
    int e = posix_spawnattr_setflags(&a, POSIX_SPAWN_SETSCHEDULER | POSIX_SPAWN_SETSCHEDPARAM);
    if (!e)
        e = posix_spawnattr_setschedpolicy(&a, SCHED_FIFO);
    if (!e)
        e = posix_spawnattr_setschedparam(&a, &sp);
    pid_t pid = 0;
    pthread_mutex_lock(&mtx);
    if (!e)
        e = posix_spawn(&pid, path, NULL, &a, c->argv, environ);
    posix_spawnattr_destroy(&a);
    if (e) {
        pthread_mutex_unlock(&mtx);
        otb_log(OTB_ERR, "spawn %s: %s", path, strerror(e));
        return -1;
    }
    atomic_store(&st->child[i].pid, pid);
    pthread_mutex_unlock(&mtx);

    if (c->is_ai) {
        struct rlimit rl = { .rlim_cur = ai_mem, .rlim_max = ai_mem };
        if (prlimit(pid, RLIMIT_AS, &rl, NULL) == -1)
            otb_log(OTB_WARN, "prlimit %s: %s", c->name, strerror(errno));
        c->awaiting_hb = 1;
    }
    uint64_t now = otb_now_ns();
    c->spawned_ns = now;
    c->last_hb_ns = 0;
    if (c->death_ns && !c->is_ai) {
        uint64_t us = (now - c->death_ns) / 1000u;
        atomic_store(&st->child[i].last_recovery_us, us);
        if (us > atomic_load(&st->child[i].max_recovery_us))
            atomic_store(&st->child[i].max_recovery_us, us);
    }
    otb_log(OTB_INFO, "started %s (pid %d, prio %d)", c->name, pid, c->prio);
    return 0;
}

/* Blocks in waitpid(); every death becomes a pulse to the main loop. */
static void *reaper(void *arg)
{
    (void)arg;
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, NULL);
    for (;;) {
        int status;
        pid_t pid = waitpid(-1, &status, 0);
        if (pid == -1) {
            struct timespec ts = { 0, 10000000 };   /* no children yet (ECHILD) */
            nanosleep(&ts, NULL);
            continue;
        }
        pthread_mutex_lock(&mtx);
        for (unsigned i = 0; i < nch; i++) {
            if (atomic_load(&st->child[i].pid) == pid) {
                atomic_store(&st->child[i].pid, 0);
                atomic_store(&st->child[i].last_status, status);
                MsgSendPulse(self_coid, PRIO_SUPERVISOR, OTB_PC_CHILD_DIED, (int)i);
                break;
            }
        }
        pthread_mutex_unlock(&mtx);
    }
    return NULL;
}

static void describe_exit(int status, char *buf, size_t n)
{
    if (WIFSIGNALED(status))
        snprintf(buf, n, "killed by signal %d (%s)", WTERMSIG(status), strsignal(WTERMSIG(status)));
    else if (WIFEXITED(status))
        snprintf(buf, n, "exited with %d", WEXITSTATUS(status));
    else
        snprintf(buf, n, "status 0x%x", status);
}

static void on_death(unsigned i, uint64_t now)
{
    child_t *c = &ch[i];
    char why[96];
    describe_exit(atomic_load(&st->child[i].last_status), why, sizeof why);
    otb_log(OTB_WARN, "%s %s: restarting", c->name, why);
    c->death_ns = now;
    atomic_store(&st->child[i].last_death_ns, now);
    atomic_fetch_add(&st->child[i].restarts, 1u);
    c->respawn_due = 1;
}

static int init_shm(uint32_t limit_us)
{
    otb_ring_t *ring = otb_shm_map(OTB_SHM_RING, sizeof(otb_ring_t), 1, 1);
    st = otb_shm_map(OTB_SHM_STATE, sizeof(otb_state_t), 1, 1);
    otb_ai_t *ai = otb_shm_map(OTB_SHM_AI, sizeof(otb_ai_t), 1, 1);
    otb_therapy_t *th = otb_shm_map(OTB_SHM_THERAPY, sizeof(otb_therapy_t), 1, 1);
    if (!ring || !st || !ai || !th)
        return -1;
    memset(th, 0, sizeof *th);
    th->magic = OTB_THERAPY_MAGIC;
    otb_ring_init(ring);
    memset(st, 0, sizeof *st);
    st->limit_us = limit_us;
    st->th_pi = 1;                 /* priority inheritance on, the QNX default */
    hist_init(&st->ecg_wake);
    hist_init(&st->sync_shock);
    hist_init(&st->sync_eps);
    hist_init(&st->sync_age);
    hist_init(&st->guard_age);
    hist_init(&st->alarm_latency);
    st->boot_ns = otb_now_ns();
    st->nchild = nch;
    for (unsigned i = 0; i < nch; i++)
        snprintf(st->child[i].name, sizeof st->child[i].name, "%s", ch[i].name);
    memset(ai, 0, sizeof *ai);
    ai->magic = OTB_AI_MAGIC;
    atomic_thread_fence(memory_order_release);
    st->magic = OTB_STATE_MAGIC;   /* last: children check it */
    return 0;
}

int main(int argc, char **argv)
{
    const char *rec = NULL;
    unsigned ai_mib = 64, limit_ms = 60;
    const char *dash = NULL, *env = "QNX 8.0";
    int guard_net = 0;
    netguard_cfg_t ng = { .iosock_args = "-m phy -m pci -m usb -d vtnet_pci",   /* /proc/boot/slm.cfg */
                          .ifname = "vtnet0", .start_net = "/usr/bin/start_net.sh",
                          .start_ssh = "/usr/etc/startup/startup_ssh.sh" };
    snprintf(bindir, sizeof bindir, "%s", dirname(strdup(argv[0])));
    int c;
    const char *pinmask = NULL;
    while ((c = getopt(argc, argv, "r:b:m:L:g:E:NA:c:")) != -1) {
        switch (c) {
        case 'r': rec = optarg; break;
        case 'b': snprintf(bindir, sizeof bindir, "%s", optarg); break;
        case 'm': ai_mib = (unsigned)strtoul(optarg, NULL, 10); break;
        case 'L': limit_ms = (unsigned)strtoul(optarg, NULL, 10); break;
        case 'g': dash = optarg; break;
        case 'E': env = optarg; break;
        case 'N': guard_net = 1; break;
        case 'A': ng.iosock_args = optarg; break;
        case 'c': pinmask = optarg; break;   /* therapyd + dashboard load share these CPUs */
        default: return 2;
        }
    }
    otb_log_init("supervisor");
    if (!rec) {
        fprintf(stderr, "usage: supervisor -r RECBASE [-b bindir] [-m ai_mem_mib] [-L limit_ms] [-N] [-c runmask]\n");
        return 2;
    }
    ai_mem = (uint64_t)ai_mib << 20;

    /* start order: servers first, then the producer, then the AI */
    ch[nch++] = (child_t){ .name = "vitalsd", .prio = PRIO_VITALSD };
    ch[nch++] = (child_t){ .name = "therapyd", .prio = PRIO_THERAPYD,
                           .argv = { NULL, pinmask ? "-c" : NULL, (char *)pinmask, NULL } };
    ch[nch++] = (child_t){ .name = "syncd", .prio = PRIO_SYNCD };
    ch[nch++] = (child_t){ .name = "guardian", .prio = PRIO_GUARDIAN };
    ch[nch++] = (child_t){ .name = "ecg_src", .prio = PRIO_ECG_SRC,
                           .argv = { NULL, "-r", (char *)rec, NULL } };
    ch[nch++] = (child_t){ .name = "ai_analyst", .prio = PRIO_AI, .is_ai = 1 };
    static char dashbuf[600];
    if (!dash) {
        snprintf(dashbuf, sizeof dashbuf, "%s/dashboard", bindir);
        dash = dashbuf;
    }
    if (strcmp(dash, "none"))
        ch[nch++] = (child_t){ .name = "gateway", .prio = PRIO_GATEWAY,
                               .argv = { NULL, "-d", (char *)dash, "-b", bindir, "-r", (char *)rec, "-E", (char *)env,
                                         pinmask ? "-C" : NULL, (char *)pinmask, NULL } };

    if (init_shm(limit_ms * 1000u))
        return 1;
    otb_rt_init(PRIO_SUPERVISOR);
    name_attach_t *att = name_attach(NULL, OTB_NAME_SUPERVISOR, 0);
    if (!att) {
        otb_log(OTB_ERR, "name_attach: %s", strerror(errno));
        return 1;
    }
    self_coid = ConnectAttach(0, 0, att->chid, _NTO_SIDE_CHANNEL, 0);
    if (self_coid == -1) {
        otb_log(OTB_ERR, "ConnectAttach: %s", strerror(errno));
        return 1;
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    pthread_t rt;
    if (pthread_create(&rt, NULL, reaper, NULL)) {
        otb_log(OTB_ERR, "reaper thread failed");
        return 1;
    }
    for (unsigned i = 0; i < nch; i++) {
        spawn_child(i);
        if (i < 3) {
            struct timespec ts = { 0, 50000000 };   /* let servers name_attach first */
            nanosleep(&ts, NULL);
        }
    }
    /* The housekeeping tick is a timer PULSE at the supervisor's own priority, not a
     * receive timeout. A thread that receives a pulse runs at the pulse's priority, so after
     * each heartbeat (sent at PRIO_AI) this thread is at 10 until it receives something
     * else. With a timeout as the tick, a hung AI spinning at FIFO 10 on the only CPU the
     * hogs left free kept the watchdog from running: measured 85.7 s instead of 300 ms
     * (DECISIONS D12). The tick pulse puts the thread back at 63 every 20 ms. */
    struct sigevent tev;
    SIGEV_PULSE_INIT(&tev, self_coid, PRIO_SUPERVISOR, OTB_PC_SUP_TICK, 0);
    timer_t tick;
    if (timer_create(CLOCK_MONOTONIC, &tev, &tick) == -1) {
        otb_log(OTB_ERR, "timer_create: %s", strerror(errno));
        return 1;
    }
    struct itimerspec its = { .it_value = { 0, 20000000 }, .it_interval = { 0, 20000000 } };
    if (timer_settime(tick, 0, &its, NULL) == -1) {
        otb_log(OTB_ERR, "timer_settime: %s", strerror(errno));
        return 1;
    }
    if (guard_net && netguard_start(st, &ng))
        otb_log(OTB_WARN, "network guard not running; the rest of the system is unaffected");
    otb_log(OTB_INFO, "system up: record %s, AI address space limit %u MiB", rec, ai_mib);

    union {
        struct _pulse pulse;
        uint16_t      type;
        char          raw[256];
    } msg;
    while (!quit) {
        int rcvid = MsgReceive(att->chid, &msg, sizeof msg, NULL);
        uint64_t now = otb_now_ns();
        if (rcvid != -1 && otb_handle_msg(rcvid, &msg)) {
            if (msg.pulse.code == OTB_PC_CHILD_DIED && (unsigned)msg.pulse.value.sival_int < nch) {
                on_death((unsigned)msg.pulse.value.sival_int, now);
            } else if (msg.pulse.code == OTB_PC_HEARTBEAT) {
                for (unsigned i = 0; i < nch; i++) {
                    child_t *k = &ch[i];
                    if (!k->is_ai || atomic_load(&st->child[i].pid) != msg.pulse.value.sival_int)
                        continue;
                    k->last_hb_ns = now;
                    if (k->awaiting_hb && k->death_ns) {   /* recovered: death -> first heartbeat */
                        uint64_t us = (now - k->death_ns) / 1000u;
                        atomic_store(&st->child[i].last_recovery_us, us);
                        if (us > atomic_load(&st->child[i].max_recovery_us))
                            atomic_store(&st->child[i].max_recovery_us, us);
                        otb_log(OTB_INFO, "%s recovered in %llu us", k->name, (unsigned long long)us);
                    }
                    k->awaiting_hb = 0;
                }
            }
        }
        for (unsigned i = 0; i < nch; i++) {
            child_t *k = &ch[i];
            pid_t pid = atomic_load(&st->child[i].pid);
            if (k->is_ai && pid > 0) {
                uint64_t ref = k->last_hb_ns ? k->last_hb_ns : k->spawned_ns;
                uint64_t lim = k->last_hb_ns ? HB_TIMEOUT_NS : HB_GRACE_NS;
                if (now - ref > lim) {
                    otb_log(OTB_WARN, "%s missed its heartbeat for %llu ms: killing pid %d", k->name,
                            (unsigned long long)((now - ref) / 1000000u), pid);
                    atomic_fetch_add(&st->child[i].heartbeat_kills, 1u);
                    kill(pid, SIGKILL);
                    k->last_hb_ns = now;   /* don't re-kill while the reaper catches up */
                }
            }
            if (k->respawn_due && now - k->spawned_ns >= RESPAWN_GAP_NS) {
                k->respawn_due = 0;
                spawn_child(i);
            }
        }
    }

    otb_log(OTB_INFO, "stopping");
    for (unsigned i = 0; i < nch; i++) {
        pid_t pid = atomic_load(&st->child[i].pid);
        if (pid > 0)
            kill(pid, SIGTERM);
    }
    struct timespec ts = { 0, 200000000 };
    nanosleep(&ts, NULL);
    shm_unlink(OTB_SHM_RING);
    shm_unlink(OTB_SHM_STATE);
    shm_unlink(OTB_SHM_AI);
    return 0;
}

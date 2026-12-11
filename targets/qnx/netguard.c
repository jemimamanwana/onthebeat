/* netguard: the supervisor's guard for the network stack, a process we did not start.
 *
 * On the SDP 8.0 quick-start image io-sock is launched by SLM. When io-sock is killed, SLM
 * logs it but then loops trying to stop its dependants (network-init, qconn) before a
 * restart and never restarts it (docs/DECISIONS.md D11). Without io-sock there are no
 * sockets: no ssh, no sudo, no dashboard. The safety path does not use the network at all.
 *
 * This thread asks the process manager to tell it about every process death
 * (procmgr_event_notify_add(PROCMGR_EVENT_PROCESS_DEATH), registered as a secure event
 * only procmgr may deliver), so there is no polling while things are fine. When the dead
 * pid is io-sock it restores the network the way the image's own boot does, and times each
 * step from the death notice:
 *   1. spawn io-sock with the image's arguments and boot environment (SCHED_RR 21, as SLM
 *      ran it)                                                               -> /dev/socket
 *   2. stop the stale dhcpcd, run the image's start_net.sh                    -> vtnet0 address
 *   3. stop the stale sshd (its listening socket died with the old stack); SLM restarts
 *      it, or we run the image's startup_ssh.sh after 3 s                     -> :22 accepts
 *   4. SIGTERM our gateway; the supervisor's normal restart path brings it back -> :8080
 * It also records what the safety path did while the network was down.
 *
 * Runs at PRIO_NETGUARD (22): below every safety process, just above io-sock (21).
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>

#include "common.h"
#include "netguard.h"

/* The boot environment SLM gives the services it starts (`pidin -p slm env` on the SDP 8.0
 * quick-start image). The supervisor runs under sudo, which strips it; without
 * PCI_CAP_MODULE_DIR the new io-sock cannot load the PCI MSI-X capability module, the
 * virtio NIC gets no interrupts, and the stack comes back with an address but no traffic. */
static char *g_bootenv[] = {
    "PATH=/proc/boot:/system/bin:/usr/bin:/bin",
    "LD_LIBRARY_PATH=/proc/boot:/system/lib:/system/lib/dll",
    "HOME=/data/home/root",
    "TERM=xterm-256color",
    "PCI_BKWD_COMPAT_MODULE=/proc/boot/pci_bkwd_compat.so",
    "PCI_SLOG_MODULE=pci_slog2.so",
    "PCI_CAP_MODULE_DIR=/proc/boot",
    NULL,
};

#define IOSOCK_PRIO   21
#define STEP_POLL_NS  1000000ull      /* 1 ms between checks while restoring */

static otb_state_t *g_st;
static netguard_cfg_t g_cfg;
static char  g_iosock_path[256];
static char  g_argbuf[256];
static char *g_argv[20];
static int   g_chid = -1, g_coid = -1;

static void step(const char *s)
{
    snprintf(g_st->net.step, sizeof g_st->net.step, "%s", s);
    otb_log(OTB_INFO, "netguard: %s", s);
}

static void sleep_ns(uint64_t ns)
{
    struct timespec ts = { (time_t)(ns / 1000000000ull), (long)(ns % 1000000000ull) };
    nanosleep(&ts, NULL);
}

/* pid of the first process whose executable's basename is `base`; its path into `path` */
static pid_t find_process(const char *base, char *path, size_t n)
{
    DIR *d = opendir("/proc");
    if (!d)
        return -1;
    pid_t found = -1;
    struct dirent *e;
    while (found == -1 && (e = readdir(d)) != NULL) {
        char *end;
        long pid = strtol(e->d_name, &end, 10);
        if (*end || pid <= 1)
            continue;
        char f[64], exe[256];
        snprintf(f, sizeof f, "/proc/%ld/exefile", pid);
        int fd = open(f, O_RDONLY);
        if (fd == -1)
            continue;
        ssize_t r = read(fd, exe, sizeof exe - 1);
        close(fd);
        if (r <= 0)
            continue;
        exe[r] = 0;
        exe[strcspn(exe, " \n")] = 0;
        const char *b = strrchr(exe, '/') ? strrchr(exe, '/') + 1 : exe;
        if (!strcmp(b, base)) {
            found = (pid_t)pid;
            if (path)
                snprintf(path, n, "%s", exe);
        }
    }
    closedir(d);
    return found;
}

static int has_ipv4(const char *ifname)
{
    struct ifaddrs *ifa, *p;
    if (getifaddrs(&ifa) == -1)
        return 0;
    int ok = 0;
    for (p = ifa; p && !ok; p = p->ifa_next)
        ok = p->ifa_addr && p->ifa_addr->sa_family == AF_INET && !strcmp(p->ifa_name, ifname);
    freeifaddrs(ifa);
    return ok;
}

static int port_accepts(int port)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == -1)
        return 0;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int ok = connect(s, (struct sockaddr *)&a, sizeof a) == 0;
    close(s);
    return ok;
}

static pid_t read_pidfile(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    long pid = -1;
    if (fscanf(f, "%ld", &pid) != 1)
        pid = -1;
    fclose(f);
    return (pid_t)pid;
}

/* SIGTERM, then SIGKILL after 2 s */
static void stop_pid(pid_t pid)
{
    if (pid <= 1 || kill(pid, SIGTERM) == -1)
        return;
    for (int i = 0; i < 2000; i++) {
        if (kill(pid, 0) == -1 && errno == ESRCH)
            return;
        sleep_ns(STEP_POLL_NS);
    }
    kill(pid, SIGKILL);
}

/* this thread blocks every signal; children must not inherit that */
static pid_t ng_spawn(const char *path, char *const argv[], int policy, int prio)
{
    posix_spawnattr_t a;
    if (posix_spawnattr_init(&a))
        return -1;
    sigset_t none;
    sigemptyset(&none);
    short fl = POSIX_SPAWN_SETSIGMASK;
    int e = 0;
    if (prio > 0) {
        struct sched_param sp = { .sched_priority = prio };
        fl |= POSIX_SPAWN_SETSCHEDULER | POSIX_SPAWN_SETSCHEDPARAM;
        e = posix_spawnattr_setschedpolicy(&a, policy);
        if (!e)
            e = posix_spawnattr_setschedparam(&a, &sp);
    }
    if (!e)
        e = posix_spawnattr_setsigmask(&a, &none);
    if (!e)
        e = posix_spawnattr_setflags(&a, fl);
    pid_t pid = -1;
    if (!e)
        e = posix_spawn(&pid, path, NULL, &a, argv, g_bootenv);
    posix_spawnattr_destroy(&a);
    if (e) {
        otb_log(OTB_ERR, "netguard: spawn %s: %s", path, strerror(e));
        return -1;
    }
    return pid;
}

typedef int (*cond_fn)(const void *);
static int c_socket(const void *x) { (void)x; struct stat sb; return stat("/dev/socket", &sb) == 0; }
static int c_addr(const void *x) { return has_ipv4((const char *)x); }
static int c_port(const void *x) { return port_accepts(*(const int *)x); }

/* wait up to limit_ms for cond; returns us since t0, or 0 on timeout */
static uint32_t wait_for(cond_fn f, const void *arg, uint64_t t0, unsigned limit_ms)
{
    for (unsigned i = 0; i < limit_ms; i++) {
        if (f(arg)) {
            uint64_t us = (otb_now_ns() - t0) / 1000u;
            return us ? (uint32_t)us : 1u;
        }
        sleep_ns(STEP_POLL_NS);
    }
    return 0;
}

static void restore(uint64_t t0)
{
    otb_svc_t *n = &g_st->net;
    atomic_store(&n->state, SVC_RESTORING);
    atomic_store(&n->last_death_ns, t0);
    atomic_fetch_add(&n->restarts, 1u);
    atomic_store(&n->stack_us, 0u);
    atomic_store(&n->addr_us, 0u);
    atomic_store(&n->ssh_us, 0u);
    atomic_store(&n->dash_us, 0u);
    uint32_t b0 = atomic_load(&g_st->sync_true_beats), on0 = atomic_load(&g_st->sync_count[SV_ON_BEAT]);
    uint32_t l0 = atomic_load(&g_st->sync_count[SV_LATE]) + atomic_load(&g_st->sync_count[SV_VULNERABLE]);
    uint32_t s0 = atomic_load(&g_st->sync_inhibited);
    int failed = 0;

    step("io-sock died: starting a new one");
    pid_t np = ng_spawn(g_iosock_path, g_argv, SCHED_RR, IOSOCK_PRIO);
    atomic_store(&n->pid, np > 0 ? np : 0);
    uint32_t us = np > 0 ? wait_for(c_socket, NULL, t0, 10000) : 0;
    atomic_store(&n->stack_us, us);
    failed |= !us;

    step("stack up: restarting dhcpcd (start_net.sh)");
    stop_pid(read_pidfile("/var/run/dhcpcd/pid"));
    char *sn[] = { "/bin/sh", (char *)g_cfg.start_net, NULL };
    if (ng_spawn("/bin/sh", sn, SCHED_OTHER, 0) > 0)
        us = wait_for(c_addr, g_cfg.ifname, t0, 30000);
    else
        us = 0;
    atomic_store(&n->addr_us, us);
    if (us > atomic_load(&n->max_addr_us))
        atomic_store(&n->max_addr_us, us);
    failed |= !us;

    step("address back: restarting sshd");
    stop_pid(read_pidfile("/var/run/sshd.pid"));
    int p22 = 22;
    us = wait_for(c_port, &p22, t0, 3000);           /* SLM's "ssh" component, if it restarts it */
    if (!us) {
        step("sshd not back: running startup_ssh.sh");
        char *ss[] = { "/bin/sh", (char *)g_cfg.start_ssh, NULL };
        if (ng_spawn("/bin/sh", ss, SCHED_OTHER, 0) > 0)
            us = wait_for(c_port, &p22, t0, 5000);
    }
    atomic_store(&n->ssh_us, us);
    failed |= !us;

    step("ssh back: restarting the dashboard gateway");
    for (unsigned i = 0; i < g_st->nchild; i++)
        if (!strcmp(g_st->child[i].name, "gateway") && atomic_load(&g_st->child[i].pid) > 0)
            kill(atomic_load(&g_st->child[i].pid), SIGTERM);
    int p8080 = 8080;
    us = wait_for(c_port, &p8080, t0, 5000);
    atomic_store(&n->dash_us, us);

    atomic_store(&n->beats_during, atomic_load(&g_st->sync_true_beats) - b0);
    atomic_store(&n->on_beat_during, atomic_load(&g_st->sync_count[SV_ON_BEAT]) - on0);
    atomic_store(&n->late_during, atomic_load(&g_st->sync_count[SV_LATE]) +
                                  atomic_load(&g_st->sync_count[SV_VULNERABLE]) - l0);
    atomic_store(&n->skipped_during, atomic_load(&g_st->sync_inhibited) - s0);
    atomic_store(&n->state, failed ? SVC_FAILED : SVC_UP);
    char msg[48];
    snprintf(msg, sizeof msg, failed ? "restore incomplete" : "restored in %.0f ms",
             atomic_load(&n->addr_us) / 1e3);
    step(msg);
    otb_log(OTB_INFO, "netguard: socket %u us, address %u us, ssh %u us, dashboard %u us; "
            "safety path meanwhile: %u beats, %u on the beat, %u late, %u skipped",
            atomic_load(&n->stack_us), atomic_load(&n->addr_us), atomic_load(&n->ssh_us),
            atomic_load(&n->dash_us), atomic_load(&n->beats_during), atomic_load(&n->on_beat_during),
            atomic_load(&n->late_during), atomic_load(&n->skipped_during));
}

static void *run(void *arg)
{
    (void)arg;
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, NULL);
    for (;;) {
        struct _pulse p;
        if (MsgReceivePulse(g_chid, &p, sizeof p, NULL) == -1) {
            otb_log(OTB_ERR, "netguard: MsgReceivePulse: %s", strerror(errno));
            sleep_ns(100000000ull);
            continue;
        }
        if (p.code != OTB_PC_PROC_DEATH)
            continue;
        uint64_t now = otb_now_ns();
        pid_t dead = (pid_t)p.value.sival_int;
        if (dead > 0 && dead == atomic_load(&g_st->net.pid))
            restore(now);
    }
    return NULL;
}

int netguard_start(otb_state_t *st, const netguard_cfg_t *cfg)
{
    g_st = st;
    g_cfg = *cfg;
    snprintf(st->net.name, sizeof st->net.name, "io-sock");
    pid_t pid = find_process("io-sock", g_iosock_path, sizeof g_iosock_path);
    if (pid <= 0) {
        otb_log(OTB_ERR, "netguard: no io-sock process found (run as root?)");
        return -1;
    }
    /* argv: path + the image's arguments (split on spaces) */
    snprintf(g_argbuf, sizeof g_argbuf, "%s", cfg->iosock_args);
    unsigned n = 0;
    g_argv[n++] = g_iosock_path;
    for (char *t = strtok(g_argbuf, " "); t && n < 19; t = strtok(NULL, " "))
        g_argv[n++] = t;
    g_argv[n] = NULL;

    g_chid = ChannelCreate(0);
    g_coid = g_chid == -1 ? -1 : ConnectAttach(0, 0, g_chid, _NTO_SIDE_CHANNEL, 0);
    if (g_coid == -1) {
        otb_log(OTB_ERR, "netguard: channel: %s", strerror(errno));
        return -1;
    }
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, g_coid, PRIO_NETGUARD, OTB_PC_PROC_DEATH, 0);
    SIGEV_MAKE_UPDATEABLE(&ev);                  /* procmgr puts the dead pid in the value */
    if (MsgRegisterEvent(&ev, SYSMGR_COID) == -1) {   /* only procmgr may deliver it */
        otb_log(OTB_ERR, "netguard: MsgRegisterEvent: %s", strerror(errno));
        return -1;
    }
    if (procmgr_event_notify_add(PROCMGR_EVENT_PROCESS_DEATH, &ev) == -1) {
        otb_log(OTB_ERR, "netguard: procmgr_event_notify_add: %s", strerror(errno));
        return -1;
    }
    atomic_store(&st->net.pid, pid);
    atomic_store(&st->net.state, SVC_UP);
    snprintf(st->net.step, sizeof st->net.step, "watching");

    pthread_attr_t a;
    struct sched_param sp = { .sched_priority = PRIO_NETGUARD };
    pthread_t t;
    if (pthread_attr_init(&a) || pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED) ||
        pthread_attr_setschedpolicy(&a, SCHED_FIFO) || pthread_attr_setschedparam(&a, &sp) ||
        pthread_create(&t, &a, run, NULL)) {
        otb_log(OTB_ERR, "netguard: thread failed");
        return -1;
    }
    otb_log(OTB_INFO, "netguard: watching %s (pid %d), restore args \"%s\"", g_iosock_path, pid, cfg->iosock_args);
    return 0;
}

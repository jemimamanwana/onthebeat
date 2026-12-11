/* therapyd for the benchmark: see therapy.h. QNX message passing under __QNX__; a Unix
 * socket in the Linux port (kept for portability, no results published). */
#ifdef __QNX__
#define _QNX_SOURCE            /* POSIX plus the Neutrino calls, under -std=c11 */
#else
#define _GNU_SOURCE            /* ppoll */
#endif
#include "therapy.h"

#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef __QNX__
#include <sys/neutrino.h>
#else
#include <poll.h>
#include <sys/socket.h>
#endif

extern char **environ;

#define TH_LOG 8192u

typedef struct {
    _Atomic uint32_t ready;
    _Atomic int32_t  chid;       /* QNX: the driver's channel */
    _Atomic uint32_t head;       /* acts written */
    _Atomic uint32_t check;      /* 1: refuse requests past their deadline */
    _Atomic uint32_t refused;    /* requests refused as stale */
    th_act_t         log[TH_LOG];
} th_shm_t;

typedef struct { uint32_t seq; uint32_t pad; uint64_t r_est_ns, deadline_ns; } th_req_t;
typedef struct { uint32_t seq; uint32_t pad; uint64_t act_ns; } th_rep_t;

static th_mode_t g_mode;
static th_shm_t *g_shm;
static char      g_name[64];
static pid_t     g_child;
static uint32_t  g_tail;
#ifdef __QNX__
static int       g_coid = -1;
#else
static int       g_fd = -1;
#endif

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

int th_mode_parse(const char *s, th_mode_t *m)
{
#ifdef __QNX__
    if (!strcmp(s, "pi")) { *m = TH_PI; return 0; }
    if (!strcmp(s, "fixed")) { *m = TH_FIXED; return 0; }
#else
    if (!strcmp(s, "socket")) { *m = TH_SOCKET; return 0; }
#endif
    return -1;
}

const char *th_mode_name(th_mode_t m)
{
    switch (m) {
    case TH_PI: return "qnx-msg-pi";
    case TH_FIXED: return "qnx-msg-fixed";
    case TH_SOCKET: return "unix-socket";
    default: return "none";
    }
}

const char *th_driver_policy(void)
{
#ifdef __QNX__
    return "separate process, SCHED_RR priority 10 (QNX default)";
#else
    return "separate process, SCHED_OTHER (Linux default)";
#endif
}

static th_shm_t *map_log(const char *name, int create)
{
    int fd = shm_open(name, create ? (O_RDWR | O_CREAT | O_TRUNC) : O_RDWR, 0600);
    if (fd == -1)
        return NULL;
    if (create && ftruncate(fd, sizeof(th_shm_t)) == -1) {
        close(fd);
        return NULL;
    }
    void *p = mmap(NULL, sizeof(th_shm_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    return p == MAP_FAILED ? NULL : p;
}

/* ---------------- driver process ---------------- */

/* The deadline check: 1 if the request may still be acted on at time t. */
static int in_time(th_shm_t *s, const th_req_t *req, uint64_t t)
{
    if (!atomic_load_explicit(&s->check, memory_order_relaxed) || t <= req->deadline_ns)
        return 1;
    atomic_fetch_add(&s->refused, 1u);
    return 0;
}

static void act(th_shm_t *s, uint32_t seq, uint64_t r_est_ns, uint64_t t)
{
    uint32_t h = atomic_load_explicit(&s->head, memory_order_relaxed);
    s->log[h % TH_LOG] = (th_act_t){ seq, r_est_ns, t };
    atomic_store_explicit(&s->head, h + 1u, memory_order_release);
}

int th_driver_main(int argc, char **argv)
{
    th_mode_t m;
    if (argc < 4 || th_mode_parse(argv[2], &m)) {
        fprintf(stderr, "therapyd: bad arguments\n");
        return 2;
    }
    th_shm_t *s = map_log(argv[3], 0);
    if (!s) {
        fprintf(stderr, "therapyd: shm %s: %s\n", argv[3], strerror(errno));
        return 1;
    }
    if (mlockall(MCL_CURRENT | MCL_FUTURE) == -1)
        fprintf(stderr, "therapyd: mlockall: %s\n", strerror(errno));
#ifdef __QNX__
    int chid = ChannelCreate(m == TH_FIXED ? _NTO_CHF_FIXED_PRIORITY : 0u);
    if (chid == -1) {
        fprintf(stderr, "therapyd: ChannelCreate: %s\n", strerror(errno));
        return 1;
    }
    atomic_store(&s->chid, chid);
    atomic_store(&s->ready, 1u);
    for (;;) {
        th_req_t req;
        rcvid_t r = MsgReceive(chid, &req, sizeof req, NULL);
        if (r == -1) {
            if (errno == EINTR)
                continue;
            fprintf(stderr, "therapyd: MsgReceive: %s\n", strerror(errno));
            return 1;
        }
        if (r == 0)
            continue;                                   /* a pulse: nothing to do */
        uint64_t t = now_ns();
        if (in_time(s, &req, t))
            act(s, req.seq, req.r_est_ns, t);           /* ---- the shock happens here ---- */
        else
            t = 0;                                      /* stale: refused, no shock */
        th_rep_t rep = { req.seq, 0, t };
        if (MsgReply(r, 0, &rep, sizeof rep) == -1 && errno != ESRCH)
            fprintf(stderr, "therapyd: MsgReply: %s\n", strerror(errno));  /* ESRCH: sender gave up */
    }
#else
    if (argc < 5)
        return 2;
    int fd = atoi(argv[4]);
    atomic_store(&s->ready, 1u);
    for (;;) {
        th_req_t req;
        ssize_t n = recv(fd, &req, sizeof req, 0);
        if (n == 0)
            return 0;                                   /* the benchmark went away */
        if (n != (ssize_t)sizeof req) {
            if (n == -1 && errno == EINTR)
                continue;
            fprintf(stderr, "therapyd: recv: %s\n", n == -1 ? strerror(errno) : "short message");
            return 1;
        }
        uint64_t t = now_ns();
        if (in_time(s, &req, t))
            act(s, req.seq, req.r_est_ns, t);           /* ---- the shock happens here ---- */
        else
            t = 0;                                      /* stale: refused, no shock */
        th_rep_t rep = { req.seq, 0, t };
        if (send(fd, &rep, sizeof rep, 0) == -1 && errno != EPIPE)
            fprintf(stderr, "therapyd: send: %s\n", strerror(errno));
    }
#endif
}

/* ---------------- benchmark side ---------------- */

int th_start(th_mode_t m, const char *self, int check_deadline)
{
    g_mode = m;
    snprintf(g_name, sizeof g_name, "/otb_therapy_%d", (int)getpid());
    g_shm = map_log(g_name, 1);
    if (!g_shm) {
        fprintf(stderr, "otb_sync: therapy shm: %s\n", strerror(errno));
        return -1;
    }
    atomic_store(&g_shm->check, check_deadline ? 1u : 0u);
    char fdarg[16] = "-";
#ifndef __QNX__
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) == -1) {
        fprintf(stderr, "otb_sync: socketpair: %s\n", strerror(errno));
        return -1;
    }
    g_fd = sv[0];
    if (fcntl(g_fd, F_SETFD, FD_CLOEXEC) == -1)
        return -1;
    snprintf(fdarg, sizeof fdarg, "%d", sv[1]);
#endif
    posix_spawnattr_t a;
    posix_spawnattr_init(&a);
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
#ifdef __QNX__
    int policy = SCHED_RR;
    sp.sched_priority = 10;
#else
    int policy = SCHED_OTHER;
    sp.sched_priority = 0;
#endif
    if (posix_spawnattr_setflags(&a, POSIX_SPAWN_SETSCHEDULER | POSIX_SPAWN_SETSCHEDPARAM) ||
        posix_spawnattr_setschedpolicy(&a, policy) || posix_spawnattr_setschedparam(&a, &sp)) {
        fprintf(stderr, "otb_sync: spawn attributes failed\n");
        return -1;
    }
    char *argv[] = { (char *)self, "--therapyd", (char *)(m == TH_PI ? "pi" : m == TH_FIXED ? "fixed" : "socket"),
                     g_name, fdarg, NULL };
    int e = posix_spawn(&g_child, self, NULL, &a, argv, environ);
    posix_spawnattr_destroy(&a);
#ifndef __QNX__
    close(sv[1]);
#endif
    if (e) {
        fprintf(stderr, "otb_sync: spawn therapyd (%s): %s\n", self, strerror(e));
        return -1;
    }
    for (int i = 0; i < 300 && !atomic_load(&g_shm->ready); i++) {
        struct timespec ts = { 0, 10000000 };
        nanosleep(&ts, NULL);
    }
    if (!atomic_load(&g_shm->ready)) {
        fprintf(stderr, "otb_sync: therapyd did not start\n");
        return -1;
    }
#ifdef __QNX__
    /* no _NTO_CHF_UNBLOCK on the driver's channel, so a timeout releases the sender at once */
    g_coid = ConnectAttach(0, g_child, atomic_load(&g_shm->chid), _NTO_SIDE_CHANNEL, 0);
    if (g_coid == -1) {
        fprintf(stderr, "otb_sync: ConnectAttach to therapyd: %s\n", strerror(errno));
        return -1;
    }
#endif
    return 0;
}

int th_fire(uint32_t seq, uint64_t r_est_ns, uint64_t deadline_ns)
{
    th_req_t req = { seq, 0, r_est_ns, deadline_ns };
    th_rep_t rep;
    uint64_t t = now_ns();
    if (deadline_ns < t + 100000u)
        deadline_ns = t + 100000u;                      /* at least 100 us to deliver it */
#ifdef __QNX__
    uint64_t to = deadline_ns - t;
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &to, NULL) == -1)
        return -1;
    if (MsgSend(g_coid, &req, sizeof req, &rep, sizeof rep) == -1)
        return errno == ETIMEDOUT ? 0 : -1;
    return rep.act_ns ? 1 : 0;                          /* 0: refused as stale */
#else
    if (send(g_fd, &req, sizeof req, MSG_DONTWAIT) != (ssize_t)sizeof req)
        return -1;                                      /* socket full: the request is lost */
    for (;;) {
        t = now_ns();
        if (t >= deadline_ns)
            return 0;
        uint64_t left = deadline_ns - t;
        struct timespec ts = { (time_t)(left / 1000000000u), (long)(left % 1000000000u) };
        struct pollfd p = { g_fd, POLLIN, 0 };
        int n = ppoll(&p, 1, &ts, NULL);
        if (n == -1 && errno != EINTR)
            return -1;
        if (n <= 0)
            continue;
        ssize_t k = recv(g_fd, &rep, sizeof rep, MSG_DONTWAIT);
        if (k == (ssize_t)sizeof rep && rep.seq == seq)
            return rep.act_ns ? 1 : 0;                  /* older replies: acts already logged */
    }
#endif
}

int th_peek(th_act_t *a)
{
    if (g_tail == atomic_load_explicit(&g_shm->head, memory_order_acquire))
        return 0;
    *a = g_shm->log[g_tail % TH_LOG];
    return 1;
}

void th_pop(void) { g_tail++; }

uint32_t th_acted(void) { return atomic_load(&g_shm->head); }

uint32_t th_refused(void) { return atomic_load(&g_shm->refused); }

void th_stop(uint32_t wait_ms)
{
    uint32_t last = th_acted() + th_refused();
    for (uint32_t quiet = 0, t = 0; t < wait_ms && quiet < 200; t += 10) {
        struct timespec ts = { 0, 10000000 };
        nanosleep(&ts, NULL);
        uint32_t h = th_acted() + th_refused();
        quiet = h == last ? quiet + 10 : 0;
        last = h;
    }
    if (g_child > 0) {
        kill(g_child, SIGKILL);
        waitpid(g_child, NULL, 0);
    }
    shm_unlink(g_name);
}

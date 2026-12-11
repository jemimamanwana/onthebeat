/* qnx_timeout_probe: does TimerTimeout() release a MsgSend() whose server cannot run?
 *
 * One process, three threads, all pinned to CPU 1 except the client:
 *   server  priority 10, MsgReceive() on a channel (flags from argv), never replies quickly
 *   client  priority 62, CPU 0: TimerTimeout(5 ms, SEND|REPLY) then MsgSend(); prints how
 *           long it was blocked and what MsgSend returned
 *   hog     priority 40, CPU 1, spins for 2 s (case B only), so the server cannot run
 *
 *   A: server idle and receive-blocked, replies after 1 s     (server received, then slow)
 *   B: hog on the server's CPU, server receive-blocked at 10  (server cannot run at all)
 *
 *   qnx_timeout_probe fixed|pi          (root: SCHED_FIFO 62)
 * Found while measuring therapyd (DECISIONS D14). Build: qcc -Vgcc_ntox86_64 -o ... -D_QNX_SOURCE
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

static int        chid, coid;
static atomic_int hog_run;

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int setup(int prio, unsigned cpu)
{
    struct sched_param sp = { .sched_priority = prio };
    int e = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    if (e)
        return e;
    if (ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)(1u << cpu)) == -1)
        return errno;
    return 0;
}

static void *server(void *arg)
{
    (void)arg;
    if (setup(10, 1))
        return NULL;
    for (;;) {
        char m[16];
        rcvid_t r = MsgReceive(chid, m, sizeof m, NULL);
        if (r <= 0)
            continue;
        struct timespec ts = { 1, 0 };
        nanosleep(&ts, NULL);                           /* slow: reply after 1 s */
        MsgReply(r, 0, NULL, 0);                        /* may fail: client gave up */
    }
}

static void *hog(void *arg)
{
    (void)arg;
    if (setup(40, 1))
        return NULL;
    uint64_t end = now_ns() + 2000000000ull;
    volatile uint64_t x = 1;
    while (atomic_load(&hog_run) && now_ns() < end)
        x = x * 6364136223846793005ull + 1;
    return NULL;
}

static void probe(const char *name)
{
    char m[16] = "shock";
    uint64_t to = 5000000ull, t0 = now_ns();
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &to, NULL);
    long r = MsgSend(coid, m, sizeof m, NULL, 0);
    int err = errno;
    printf("%s: MsgSend returned %ld (%s) after %.3f ms (timeout 5 ms)\n", name, r, r == -1 ? strerror(err) : "ok",
           (double)(now_ns() - t0) / 1e6);
}

int main(int argc, char **argv)
{
    int fixed = argc > 1 && !strcmp(argv[1], "fixed");
    chid = ChannelCreate(fixed ? _NTO_CHF_FIXED_PRIORITY : 0u);
    coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (chid == -1 || coid == -1 || setup(62, 0)) {
        fprintf(stderr, "setup failed (run as root): %s\n", strerror(errno));
        return 1;
    }
    printf("channel %s\n", fixed ? "_NTO_CHF_FIXED_PRIORITY" : "default (priority inheritance)");
    pthread_t ts, th;
    pthread_create(&ts, NULL, server, NULL);
    struct timespec w = { 0, 200000000 };
    nanosleep(&w, NULL);                                /* server is now receive-blocked */
    probe("A (server received, replies after 1 s)");
    nanosleep(&(struct timespec){ 1, 500000000 }, NULL); /* let the server finish */
    atomic_store(&hog_run, 1);
    pthread_create(&th, NULL, hog, NULL);
    nanosleep(&w, NULL);                                /* hog now owns CPU 1 */
    probe("B (server cannot run: priority-40 hog on its CPU)");
    atomic_store(&hog_run, 0);
    pthread_join(th, NULL);
    return 0;
}

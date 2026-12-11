/* Step 5: watch priority inheritance save the deadline.
 *
 * Three threads in one process, like syncd -> therapyd under load in On the Beat:
 *   driver  priority 10 on CPU 1: MsgReceive(), timestamp the "shock", MsgReply()
 *   load    priority 40 on CPU 1: spins for 2 s, so a priority-10 thread there gets no CPU
 *   timer   priority 62 on CPU 0: every 200 ms sends the driver a shock request with a
 *           60 ms deadline (TimerTimeout) and prints pass or fail: did the driver act
 *           inside the window?
 *
 *   sudo ./step5_inherit pi       driver channel: ChannelCreate(0)
 *   sudo ./step5_inherit fixed    driver channel: ChannelCreate(_NTO_CHF_FIXED_PRIORITY)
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

static int        chid;
static atomic_int load_on;

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* SCHED_FIFO priority prio, pinned to one CPU (QNX 8.0 takes one CPU or all of them) */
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

static void *driver(void *arg)
{
    (void)arg;
    if (setup(10, 1))
        return NULL;
    for (;;) {
        uint64_t sent;
        rcvid_t r = MsgReceive(chid, &sent, sizeof sent, NULL);
        if (r <= 0)
            continue;
        uint64_t act = now_ns();                          /* the shock happens here */
        MsgReply(r, 0, &act, sizeof act);
    }
    return NULL;
}

static void *load(void *arg)
{
    (void)arg;
    if (setup(40, 1))
        return NULL;
    uint64_t end = now_ns() + 2000000000ull;
    volatile uint64_t x = 1;
    while (now_ns() < end)
        x = x * 6364136223846793005ull + 1;
    atomic_store(&load_on, 0);
    return NULL;
}

int main(int argc, char **argv)
{
    int fixed = argc > 1 && !strcmp(argv[1], "fixed");
    chid = ChannelCreate(fixed ? _NTO_CHF_FIXED_PRIORITY : 0u);
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    int e = setup(62, 0);
    if (chid == -1 || coid == -1 || e) {
        fprintf(stderr, "setup failed (run with sudo): %s\n", strerror(e ? e : errno));
        return 1;
    }
    printf("driver channel: %s\n", fixed ? "_NTO_CHF_FIXED_PRIORITY (no inheritance)" : "default (priority inheritance)");
    pthread_t td, tl;
    pthread_create(&td, NULL, driver, NULL);
    struct timespec gap = { 0, 200000000 };
    nanosleep(&gap, NULL);
    for (int i = 0; i < 6; i++) {
        if (i == 1) {
            atomic_store(&load_on, 1);
            pthread_create(&tl, NULL, load, NULL);        /* priority-40 load on CPU 1 */
            nanosleep(&(struct timespec){ 0, 10000000 }, NULL);
        }
        int loaded = atomic_load(&load_on);
        uint64_t t0 = now_ns(), act = 0, to = 60000000ull;  /* 60 ms deadline */
        TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &to, NULL);
        long r = MsgSend(coid, &t0, sizeof t0, &act, sizeof act);
        int err = errno;
        int still_loaded = atomic_load(&load_on);
        printf("shock %d%s: ", i, loaded ? " (load on)" : "");
        if (r == -1)
            printf("no shock (%s); the timer thread %s\n", strerror(err),
                   loaded && !still_loaded ? "stayed blocked until the load ended" : "was released by its timeout");
        else
            printf("%s\n", act - t0 <= 60000000ull ? "on time: the driver acted inside the 60 ms window"
                                                    : "LATE: the driver acted after the window");
        nanosleep(&gap, NULL);
    }
    pthread_join(tl, NULL);
    return 0;
}

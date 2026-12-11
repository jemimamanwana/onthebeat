/* Codelab step 1: a 360 Hz deadline delivered as a pulse, and a pass/fail count.
 *
 * A timer sends a pulse to our own channel at each sample's absolute deadline; we block in
 * MsgReceivePulse() and count the samples we handled before the next one was due.
 *
 *   ./step1_pulse            5 s at the default priority (10)
 *   on -p 50f ./step1_pulse  the same at priority 50, SCHED_FIFO
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <time.h>

#define HZ      360u
#define SECONDS 5u
#define CODE_TICK (_PULSE_CODE_MINAVAIL + 1)

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

int main(void)
{
    /* 1. a private channel, and a connection to it for the timer to send on */
    int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (chid == -1 || coid == -1) {
        perror("channel");
        return 1;
    }
    /* 2. a timer whose expiry is a pulse, not a signal */
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, CODE_TICK, 0);
    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) {
        perror("timer_create");
        return 1;
    }

    uint32_t on_time = 0;
    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    uint64_t t0 = now_ns() + 10000000ull;
    for (uint32_t i = 0; i < HZ * SECONDS; i++) {
        /* 3. arm a one-shot at sample i's absolute deadline (no drift, unlike a periodic timer) */
        uint64_t dl = t0 + (uint64_t)i * 1000000000ull / HZ;
        struct itimerspec its = { .it_value = { (time_t)(dl / 1000000000ull), (long)(dl % 1000000000ull) } };
        timer_settime(tid, TIMER_ABSTIME, &its, NULL);
        /* 4. block until the pulse arrives */
        struct _pulse p;
        if (MsgReceivePulse(chid, &p, sizeof p, NULL) == -1) {
            perror("MsgReceivePulse");
            return 1;
        }
        /* 5. pass or fail: did we run before sample i+1 was due? */
        if (now_ns() < dl + 1000000000ull / HZ)
            on_time++;
    }
    struct _clockperiod cp;
    ClockPeriod(CLOCK_REALTIME, NULL, &cp, 0);
    printf("%u deadlines at %u Hz, clock period %u us, ClockCycles %llu Hz\n", HZ * SECONDS, HZ, cp.nsec / 1000u,
           (unsigned long long)cps);
    printf("on time (handled before the next sample was due): %u of %u\n", on_time, HZ * SECONDS);
    return 0;
}

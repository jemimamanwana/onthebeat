/* clockperiod: show or set the QNX system clock period (the timer tick).
 *
 * QNX timers expire on clock ticks, so a 360 Hz deadline that falls between ticks fires on
 * the next one. Benchmarks record the tick they ran with.
 *
 *   clockperiod            print the current period in ns
 *   clockperiod 100000     set it to 100 us (needs root / PROCMGR_AID_CLOCKPERIOD)
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <time.h>

int main(int argc, char **argv)
{
    struct _clockperiod old;
    if (argc > 1) {
        struct _clockperiod nw = { .nsec = (uint32_t)strtoul(argv[1], NULL, 10), .fract = 0 };
        if (nw.nsec == 0 || ClockPeriod(CLOCK_REALTIME, &nw, &old, 0) == -1) {
            fprintf(stderr, "clockperiod: cannot set %s ns: %s\n", argv[1], strerror(errno));
            return 1;
        }
        printf("clock period was %u ns, ", old.nsec);
    }
    if (ClockPeriod(CLOCK_REALTIME, NULL, &old, 0) == -1) {
        fprintf(stderr, "clockperiod: %s\n", strerror(errno));
        return 1;
    }
    printf("clock period %u ns\n", old.nsec);
    return 0;
}

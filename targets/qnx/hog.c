/* hog: N threads x 100% CPU at a fixed SCHED_FIFO priority, for a fixed time.
 *
 * Default priority 40: above the AI (10), vitalsd (30) and the shell, below the safety path
 * (ecg_src 50, guardian 60, syncd 62). Everything below 40, including sshd and the network
 * stack, gets no CPU on a core the hog owns, so always give a duration.
 *
 *   hog [-n threads] [-p prio] [-s seconds] [-c cpumask]   defaults: one per CPU, 40, 60 s, any CPU
 *   -c: thread i is pinned to the i-th CPU in the mask (round robin). One CPU per thread,
 *   because QNX 8.0's quick-start image rejects runmasks naming a subset of CPUs.
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

static atomic_int stop;
static unsigned   runmask;   /* 0: any CPU */

static unsigned nth_cpu(unsigned mask, long i)
{
    int n = __builtin_popcount(mask);
    for (long k = i % n;; k--, mask &= mask - 1u)
        if (k == 0)
            return mask & -mask;
}

static void *spin(void *arg)
{
    long i = (long)(intptr_t)arg;
    if (runmask && ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)nth_cpu(runmask, i)) == -1)
        fprintf(stderr, "hog: ThreadCtl(RUNMASK): %s\n", strerror(errno));
    volatile uint64_t x = 1;
    while (!atomic_load_explicit(&stop, memory_order_relaxed))
        x = x * 6364136223846793005ull + 1442695040888963407ull;
    return NULL;
}

int main(int argc, char **argv)
{
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    int prio = 40;
    unsigned secs = 60;
    int c;
    while ((c = getopt(argc, argv, "n:p:s:c:")) != -1) {
        if (c == 'n')
            n = strtol(optarg, NULL, 10);
        else if (c == 'p')
            prio = (int)strtol(optarg, NULL, 10);
        else if (c == 's')
            secs = (unsigned)strtoul(optarg, NULL, 10);
        else if (c == 'c')
            runmask = (unsigned)strtoul(optarg, NULL, 0);
        else
            return 2;
    }
    if (n < 1 || n > 64)
        n = 1;
    /* the main thread sleeps above the spinners so it can always stop them */
    struct sched_param mp = { .sched_priority = prio + 1 };
    int e = pthread_setschedparam(pthread_self(), SCHED_FIFO, &mp);
    if (e) {
        fprintf(stderr, "hog: SCHED_FIFO %d: %s\n", prio + 1, strerror(e));
        return 1;
    }
    pthread_attr_t a;
    pthread_attr_init(&a);
    struct sched_param sp = { .sched_priority = prio };
    pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&a, SCHED_FIFO);
    pthread_attr_setschedparam(&a, &sp);
    pthread_t th[64];
    for (long i = 0; i < n; i++) {
        e = pthread_create(&th[i], &a, spin, (void *)(intptr_t)i);
        if (e) {
            fprintf(stderr, "hog: thread: %s\n", strerror(e));
            atomic_store(&stop, 1);
            n = i;
            break;
        }
    }
    fprintf(stderr, "hog: %ld thread(s) at SCHED_FIFO %d for %u s\n", n, prio, secs);
    struct timespec ts = { (time_t)secs, 0 };
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR)
        ;
    atomic_store(&stop, 1);
    for (long i = 0; i < n; i++)
        pthread_join(th[i], NULL);
    return 0;
}

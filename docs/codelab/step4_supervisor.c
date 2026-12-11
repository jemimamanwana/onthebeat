/* Codelab step 4: keep a process alive, and check each restart against a time budget.
 *
 *   ./step4_supervisor ./step2_shm writer      (root, so it can set priorities)
 *   then, from another shell:  slay -s KILL step2_shm      and watch it come back
 *
 * posix_spawn() starts the child at SCHED_FIFO 50. A reaper thread blocks in waitpid() and
 * turns each death into a pulse; the main loop restarts the child and checks, with
 * ClockCycles(), that death-noticed -> new child spawned stayed inside 100 ms (pass/fail).
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <sys/wait.h>
#include <unistd.h>

#define CODE_DIED (_PULSE_CODE_MINAVAIL + 1)
extern char **environ;

static int self_coid;

static void *reaper(void *arg)
{
    (void)arg;
    for (;;) {
        int status;
        pid_t pid = waitpid(-1, &status, 0);
        if (pid > 0)                               /* value carries the status to the main loop */
            MsgSendPulse(self_coid, -1, CODE_DIED, status);
        else
            sleep(1);
    }
    return NULL;
}

static pid_t start(char **argv)
{
    posix_spawnattr_t a;
    posix_spawnattr_init(&a);
    struct sched_param sp = { .sched_priority = 50 };
    posix_spawnattr_setflags(&a, POSIX_SPAWN_SETSCHEDULER | POSIX_SPAWN_SETSCHEDPARAM);
    posix_spawnattr_setschedpolicy(&a, SCHED_FIFO);
    posix_spawnattr_setschedparam(&a, &sp);
    pid_t pid;
    int e = posix_spawn(&pid, argv[0], NULL, &a, argv, environ);
    posix_spawnattr_destroy(&a);
    if (e) {
        fprintf(stderr, "spawn %s: %s\n", argv[0], strerror(e));
        return -1;
    }
    printf("started %s, pid %d, priority 50\n", argv[0], pid);
    fflush(stdout);
    return pid;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s program [args...]\n", argv[0]);
        return 2;
    }
    int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    self_coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    pthread_t t;
    pthread_create(&t, NULL, reaper, NULL);
    if (start(argv + 1) < 0)
        return 1;
    double cps = (double)SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    for (int restarts = 0; restarts < 5; restarts++) {
        struct _pulse p;
        if (MsgReceivePulse(chid, &p, sizeof p, NULL) == -1 || p.code != CODE_DIED)
            continue;
        uint64_t c0 = ClockCycles();               /* death noticed */
        int s = p.value.sival_int;
        if (WIFSIGNALED(s))
            printf("child killed by signal %d\n", WTERMSIG(s));
        else
            printf("child exited with %d\n", WEXITSTATUS(s));
        if (start(argv + 1) < 0)
            return 1;
        uint64_t c1 = ClockCycles();               /* replacement spawned */
        printf("restart %d inside the 100 ms budget: %s\n", restarts + 1, (double)(c1 - c0) / cps < 0.100 ? "pass" : "FAIL");
        fflush(stdout);
    }
    printf("5 restarts done; leaving the last child running\n");
    return 0;
}

/* hello: first program for the QNX target, proves the toolchain -> QEMU deploy loop. */
#include <stdio.h>
#include <sys/utsname.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>

int main(void)
{
    struct utsname u;
    if (uname(&u) != 0) {
        perror("uname");
        return 1;
    }
    printf("Hello from %s %s (%s) on %s\n", u.sysname, u.release, u.machine, u.nodename);
    printf("CPUs: %u, ClockCycles() rate: %llu Hz\n", (unsigned)_syspage_ptr->num_cpu,
           (unsigned long long)SYSPAGE_ENTRY(qtime)->cycles_per_sec);
    return 0;
}

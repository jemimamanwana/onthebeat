/* Codelab step 2: a shared-memory ring, one writer, readers that map it read-only.
 *
 *   ./step2_shm writer &        360 samples/s into /cl_ring (a counter and a timestamp)
 *   ./step2_shm reader          prints the newest sample once a second, 5 times
 *   ./step2_shm reader-write    maps it PROT_READ and tries to write: the MMU stops it (SIGSEGV)
 *
 * The writer publishes each slot with a sequence number (odd while writing, even when done),
 * so a reader never needs a lock and can never block the writer.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

#define NAME "/cl_ring"
#define CAP  1024u

typedef struct {
    _Atomic uint64_t head;                         /* samples ever written */
    struct {
        _Atomic uint64_t seq;
        uint64_t value, t_ns;
    } slot[CAP];
} ring_t;

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static ring_t *map(int writer)
{
    int fd = shm_open(NAME, writer ? (O_RDWR | O_CREAT) : O_RDONLY, 0644);
    if (fd == -1 || (writer && ftruncate(fd, sizeof(ring_t)) == -1)) {
        perror(NAME);
        return NULL;
    }
    void *p = mmap(NULL, sizeof(ring_t), writer ? PROT_READ | PROT_WRITE : PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    return p == MAP_FAILED ? NULL : p;
}

static int writer(void)
{
    ring_t *r = map(1);
    if (!r)
        return 1;
    uint64_t t0 = now_ns();
    for (uint64_t n = 0;; n++) {
        uint64_t dl = t0 + n * 1000000000ull / 360u;
        struct timespec ts = { (time_t)(dl / 1000000000ull), (long)(dl % 1000000000ull) };
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
        unsigned i = (unsigned)(n % CAP);
        atomic_store(&r->slot[i].seq, 2 * n + 1);  /* writing */
        r->slot[i].value = n;
        r->slot[i].t_ns = now_ns();
        atomic_store(&r->slot[i].seq, 2 * n + 2);  /* done */
        atomic_store(&r->head, n + 1);
    }
}

static int reader(int try_write)
{
    ring_t *r = map(0);
    if (!r)
        return 1;
    if (try_write) {
        printf("mapped PROT_READ; now writing to it...\n");
        fflush(stdout);
        atomic_store(&r->head, 0);                 /* SIGSEGV: the page is read-only */
        printf("this line is never printed\n");
        return 0;
    }
    for (int k = 0; k < 5; k++) {
        uint64_t h = atomic_load(&r->head);
        if (h == 0) {
            printf("no samples yet: is the writer running?\n");
        } else {
            uint64_t n = h - 1;
            unsigned i = (unsigned)(n % CAP);
            uint64_t s1 = atomic_load(&r->slot[i].seq);
            uint64_t v = r->slot[i].value;
            uint64_t s2 = atomic_load(&r->slot[i].seq);
            if (s1 == s2 && s1 == 2 * n + 2)
                printf("sample %llu\n", (unsigned long long)v);
            else
                printf("slot was being rewritten; a real reader just retries\n");
        }
        sleep(1);
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "writer"))
        return writer();
    if (argc == 2 && !strcmp(argv[1], "reader"))
        return reader(0);
    if (argc == 2 && !strcmp(argv[1], "reader-write"))
        return reader(1);
    fprintf(stderr, "usage: %s writer|reader|reader-write\n", argv[0]);
    return 2;
}

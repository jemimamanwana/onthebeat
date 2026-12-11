/* Helpers shared by the QNX processes: slog2 logging, shared memory, real-time setup and
 * the name_attach() server boilerplate. */
#include "common.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/iomsg.h>
#include <sys/mman.h>
#include <sys/slog2.h>
#include <sys/syspage.h>
#include <time.h>
#include <unistd.h>

static slog2_buffer_t g_slog;
static int            g_slog_ok;
static const char    *g_name = "otb";

void otb_log_init(const char *name)
{
    g_name = name;
    slog2_buffer_set_config_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.num_buffers = 1;
    cfg.buffer_set_name = name;
    cfg.verbosity_level = SLOG2_INFO;
    cfg.buffer_config[0].buffer_name = "main";
    cfg.buffer_config[0].num_pages = 4;
    g_slog_ok = slog2_register(&cfg, &g_slog, 0) == 0;
}

void otb_log(int severity, const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (g_slog_ok)
        slog2c(g_slog, 0, (uint8_t)severity, buf);
    fprintf(stderr, "%s: %s\n", g_name, buf);   /* also on the console, for the demo */
}

uint64_t otb_now_ns(void)
{
    struct timespec ts;
    /* Cannot fail for CLOCK_MONOTONIC, but fail safe if it does: "the end of time" makes the
     * interlock skip the beat and therapyd refuse the request as stale. */
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == -1)
        return UINT64_MAX;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

uint64_t otb_cycles_to_ns(uint64_t cycles)
{
    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    if (cps == 0)
        return 0;
    /* split to avoid overflow: cycles can be large */
    return (cycles / cps) * 1000000000ull + (cycles % cps) * 1000000000ull / cps;
}

void *otb_shm_map(const char *name, size_t size, int create, int writable)
{
    int fd = shm_open(name, create ? (O_RDWR | O_CREAT | O_TRUNC) : (writable ? O_RDWR : O_RDONLY), 0644);
    if (fd == -1) {
        otb_log(OTB_ERR, "shm_open %s: %s", name, strerror(errno));
        return NULL;
    }
    if (create && ftruncate(fd, (off_t)size) == -1) {
        otb_log(OTB_ERR, "ftruncate %s: %s", name, strerror(errno));
        close(fd);
        return NULL;
    }
    void *p = mmap(NULL, size, writable ? (PROT_READ | PROT_WRITE) : PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) {
        otb_log(OTB_ERR, "mmap %s: %s", name, strerror(errno));
        return NULL;
    }
    return p;
}

int otb_rt_init(int prio)
{
    int rc = 0;
    if (mlockall(MCL_CURRENT | MCL_FUTURE) == -1) {
        otb_log(OTB_WARN, "mlockall: %s", strerror(errno));
        rc = -1;
    }
    struct sched_param sp = { .sched_priority = prio };
    int e = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    if (e) {
        otb_log(OTB_WARN, "SCHED_FIFO %d: %s", prio, strerror(e));
        rc = -1;
    }
    return rc;
}

int otb_handle_msg(int rcvid, void *msg)
{
    if (rcvid == 0) {
        struct _pulse *p = msg;
        if (p->code == _PULSE_CODE_DISCONNECT) {
            ConnectDetach(p->scoid);   /* a client went away: release its connection */
            return 0;
        }
        return p->code >= _PULSE_CODE_MINAVAIL;
    }
    uint16_t type = *(uint16_t *)msg;
    if (type == _IO_CONNECT)
        MsgReply(rcvid, EOK, NULL, 0);     /* name_open() handshake */
    else
        MsgError(rcvid, ENOSYS);
    return 0;
}

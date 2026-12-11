/* Codelab step 3: your first resource manager. /dev/cl/latest becomes a file:
 *
 *   cat /dev/cl/latest              newest sample from step 2's ring, rendered as text
 *   echo "patient 7" > /dev/cl/latest   sets a label that later reads include
 *
 * Every open/read/write on that path is a message from the client's libc to this process.
 * iofunc_func_init() fills in default handlers (open, close, stat, permissions...); we only
 * override read and write. Needs root to attach a path under /dev.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/iofunc.h>   /* before dispatch.h, so RESMGR_OCB_T is iofunc_ocb_t */
#include <sys/dispatch.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define CAP 1024u
typedef struct {                                   /* same layout as step2_shm.c */
    _Atomic uint64_t head;
    struct {
        _Atomic uint64_t seq;
        uint64_t value, t_ns;
    } slot[CAP];
} ring_t;

static const ring_t *ring;
static iofunc_attr_t attr;
static char label[64] = "(no label)";
static char text[160];
static size_t textlen;

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int st = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (st != EOK)
        return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;
    if (ocb->offset == 0) {                        /* render once per read from the start */
        uint64_t h = ring ? atomic_load(&ring->head) : 0;
        textlen = (size_t)snprintf(text, sizeof text, "%s: sample %llu\n", label,
                                   h ? (unsigned long long)ring->slot[(h - 1) % CAP].value : 0ull);
    }
    size_t off = (size_t)ocb->offset;
    size_t n = off < textlen ? textlen - off : 0;
    if (n > msg->i.nbytes)
        n = msg->i.nbytes;
    _IO_SET_READ_NBYTES(ctp, n);                   /* how many bytes the client gets */
    if (n == 0)
        return _RESMGR_NPARTS(0);                  /* end of file: cat stops here */
    SETIOV(ctp->iov, text + off, n);
    ocb->offset += (off_t)n;
    return _RESMGR_NPARTS(1);                      /* reply with one iov */
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    int st = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (st != EOK)
        return st;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;
    size_t n = msg->i.nbytes < sizeof label - 1 ? msg->i.nbytes : sizeof label - 1;
    /* the data follows the header in the client's message: copy it out */
    if (resmgr_msgget(ctp, label, n, sizeof msg->i) == -1)
        return errno;
    label[n] = 0;
    label[strcspn(label, "\n")] = 0;
    _IO_SET_WRITE_NBYTES(ctp, msg->i.nbytes);      /* tell the client it was all taken */
    return _RESMGR_NPARTS(0);
}

int main(void)
{
    int fd = shm_open("/cl_ring", O_RDONLY, 0);
    if (fd != -1) {
        void *p = mmap(NULL, sizeof(ring_t), PROT_READ, MAP_SHARED, fd, 0);
        ring = p == MAP_FAILED ? NULL : p;
        close(fd);
    }
    if (!ring)
        fprintf(stderr, "step3: /cl_ring not found (start 'step2_shm writer'); serving sample 0\n");

    dispatch_t *dpp = dispatch_create();
    static resmgr_connect_funcs_t cf;
    static resmgr_io_funcs_t io;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &io);
    io.read = io_read;
    io.write = io_write;
    iofunc_attr_init(&attr, S_IFREG | 0666, NULL, NULL);
    resmgr_attr_t ra;
    memset(&ra, 0, sizeof ra);
    ra.nparts_max = 1;
    ra.msg_max_size = 1024;
    if (!dpp || resmgr_attach(dpp, &ra, "/dev/cl/latest", _FTYPE_ANY, 0, &cf, &io, &attr) == -1) {
        perror("resmgr_attach /dev/cl/latest (are you root?)");
        return 1;
    }
    printf("serving /dev/cl/latest\n");
    fflush(stdout);
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        dispatch_context_t *c = dispatch_block(ctp);
        if (c) {
            ctp = c;
            dispatch_handler(ctp);
        }
    }
}

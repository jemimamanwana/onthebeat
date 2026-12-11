/* therapyd: the shock driver. A separate process at the default priority (10) that owns the
 * "shock output". syncd (priority 62) fires a shock by MsgSend()ing it a request; therapyd
 * timestamps the moment it actually acts, logs it in /otb_therapy and replies with it.
 *
 * Two channels with the same code behind each, one receiving thread per channel:
 *   chid[TH_CH_PI]     ChannelCreate(0): QNX priority inheritance. The receiving thread runs
 *                      at the sender's priority (62) while it handles the request.
 *   chid[TH_CH_FIXED]  ChannelCreate(_NTO_CHF_FIXED_PRIORITY): inheritance off. The thread
 *                      stays at 10, below any priority-40 load.
 * syncd picks the channel per request from state->th_pi (dashboard toggle, ctl pi-on|pi-off).
 * Neither channel sets _NTO_CHF_UNBLOCK, so syncd's TimerTimeout() is not deferred to us.
 *
 * Defence in depth: each request carries the end of its shock window. A request that
 * reaches us after that is refused (logged, replied to, no shock): a stale shock is never
 * fired, however the delay arose.
 *
 *   therapyd [-c cpumask]     started by the supervisor; -c pins both threads to the lowest
 *                             CPU in the mask (live demo). On the QNX 8.0 quick-start image
 *                             ThreadCtl(_NTO_TCTL_RUNMASK) accepts one CPU or all of them,
 *                             not a subset (measured: 0x2 and 0xf work, 0x6 and 0xe give EINVAL).
 *
 * Safety-path rules: no allocation after init, memory locked, every call checked.
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <unistd.h>

#include "common.h"

static otb_therapy_t *th;
static unsigned       runmask;

static void act(uint32_t ch, const otb_th_req_t *req, uint64_t t, uint32_t refused)
{
    uint32_t h = atomic_fetch_add(&th->head, 1u);      /* two threads write: claim a slot */
    otb_act_t *a = &th->log[h % OTB_TH_LOG];
    atomic_store_explicit(&a->done, 0u, memory_order_relaxed);
    a->seq = req->seq;
    a->ch = ch;
    a->refused = refused;
    a->r_est_ns = req->r_est_ns;
    a->act_ns = t;
    atomic_store_explicit(&a->done, h + 1u, memory_order_release);
}

static int pin(void)
{
    if (runmask && ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)runmask) == -1) {
        otb_log(OTB_ERR, "ThreadCtl(RUNMASK 0x%x): %s", runmask, strerror(errno));
        return -1;
    }
    return 0;
}

static void serve(uint32_t ch)
{
    int chid = atomic_load(&th->chid[ch]);
    for (;;) {
        otb_th_req_t req;
        struct _msg_info info;
        rcvid_t r = MsgReceive(chid, &req, sizeof req, &info);
        if (r == -1) {
            if (errno == EINTR)
                continue;
            otb_log(OTB_ERR, "MsgReceive: %s", strerror(errno));
            exit(1);                                   /* the supervisor restarts us */
        }
        if (r == 0)
            continue;                                  /* a pulse: nothing to do */
        if (info.srcmsglen < (_Ssizet)sizeof req || req.type != OTB_TH_MSG_SHOCK) {
            /* short or unknown: never act on a partly filled request */
            MsgError(r, ENOSYS);
            continue;
        }
        uint64_t t = otb_now_ns();
        uint32_t stale = t > req.deadline_ns;          /* past the window: refuse */
        /* ---- the shock happens here, unless stale ---- */
        act(ch, &req, t, stale);
        otb_th_rep_t rep = { req.seq, stale, stale ? 0 : t };
        if (MsgReply(r, 0, &rep, sizeof rep) == -1 && errno != ESRCH)
            otb_log(OTB_WARN, "MsgReply: %s", strerror(errno));   /* ESRCH: syncd gave up */
    }
}

static void *fixed_thread(void *arg)
{
    (void)arg;
    if (pin())
        exit(1);
    serve(TH_CH_FIXED);
    return NULL;
}

int main(int argc, char **argv)
{
    otb_log_init("therapyd");
    int c;
    while ((c = getopt(argc, argv, "c:")) != -1) {
        if (c == 'c') {
            runmask = (unsigned)strtoul(optarg, NULL, 0);
            runmask &= -runmask;                       /* lowest CPU only: see above */
        }
        else
            return 2;
    }
    th = otb_shm_map(OTB_SHM_THERAPY, sizeof(otb_therapy_t), 0, 1);
    if (!th || th->magic != OTB_THERAPY_MAGIC) {
        otb_log(OTB_ERR, "shared memory not initialised (start through supervisor)");
        return 1;
    }
    if (otb_rt_init(PRIO_THERAPYD) || pin())
        return 1;
    int pi = ChannelCreate(0u);
    int fixed = ChannelCreate(_NTO_CHF_FIXED_PRIORITY);
    if (pi == -1 || fixed == -1) {
        otb_log(OTB_ERR, "ChannelCreate: %s", strerror(errno));
        return 1;
    }
    atomic_store(&th->chid[TH_CH_PI], pi);
    atomic_store(&th->chid[TH_CH_FIXED], fixed);

    pthread_attr_t a;
    struct sched_param sp = { .sched_priority = PRIO_THERAPYD };
    pthread_t t;
    int e = pthread_attr_init(&a);
    if (!e)
        e = pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
    if (!e)
        e = pthread_attr_setschedpolicy(&a, SCHED_FIFO);
    if (!e)
        e = pthread_attr_setschedparam(&a, &sp);
    if (!e)
        e = pthread_create(&t, &a, fixed_thread, NULL);
    if (e) {
        otb_log(OTB_ERR, "fixed-priority thread: %s", strerror(e));
        return 1;
    }
    atomic_store(&th->pid, (int32_t)getpid());         /* last: syncd connects on this */
    otb_log(OTB_INFO, "ready: channel %d (inheritance), channel %d (fixed priority)%s", pi, fixed,
            runmask ? ", pinned" : "");
    serve(TH_CH_PI);
    return 0;
}

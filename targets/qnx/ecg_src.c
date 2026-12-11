/* ecg_src: replays an MIT-BIH record into the shared ring at 360 Hz.
 *
 * A one-shot timer, re-armed on an absolute deadline for every sample, delivers a pulse to
 * a private channel. (A periodic 1/360 s timer drifts against the system tick, because its
 * interval is rounded to ticks; absolute deadlines do not drift.) On each pulse every
 * sample whose ideal time (t0 + idx/360 s) has passed is pushed, so a late wake-up never
 * shifts the time base, it only delays samples (and that delay is measured). After each
 * block, a pulse goes to syncd and guardian at their own priorities.
 *
 * Faults (from /otb_state, set via /dev/beat/ctl): asystole = flat line, leadoff = rail.
 *
 *   ecg_src -r /data/otb/data/201 [-o offset_s]
 */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

#include "../../core/otbfile.h"
#include "common.h"


typedef struct {
    const char *name;
    int         prio;
    int         coid;
    uint64_t    retry_ns;
} target_t;

static void notify(target_t *t, uint64_t now)
{
    if (t->coid == -1) {
        if (now < t->retry_ns)
            return;
        t->coid = name_open(t->name, 0);
        if (t->coid == -1) {
            t->retry_ns = now + 100000000ull;   /* not up yet (or restarting): retry in 100 ms */
            return;
        }
    }
    if (MsgSendPulse(t->coid, t->prio, OTB_PC_SAMPLES, 0) == -1) {
        name_close(t->coid);                    /* server died; reconnect when it is back */
        t->coid = -1;
        t->retry_ns = now;
    }
}

/* one-shot timer at an absolute CLOCK_MONOTONIC deadline */
static int arm(timer_t tid, uint64_t when_ns)
{
    struct itimerspec its = { .it_value = { (time_t)(when_ns / 1000000000ull), (long)(when_ns % 1000000000ull) } };
    if (timer_settime(tid, TIMER_ABSTIME, &its, NULL) == -1) {
        otb_log(OTB_ERR, "timer_settime: %s", strerror(errno));
        return -1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    const char *rec = NULL;
    uint32_t offset_s = 0;
    int c;
    while ((c = getopt(argc, argv, "r:o:")) != -1) {
        if (c == 'r')
            rec = optarg;
        else if (c == 'o')
            offset_s = (uint32_t)strtoul(optarg, NULL, 10);
        else
            return 2;
    }
    otb_log_init("ecg_src");
    if (!rec) {
        fprintf(stderr, "usage: ecg_src -r RECBASE [-o offset_s]\n");
        return 2;
    }

    /* --- init: everything allocated here, nothing after --- */
    char p1[512], p2[512];
    snprintf(p1, sizeof p1, "%s.ecg", rec);
    snprintf(p2, sizeof p2, "%s.ann", rec);
    otb_ecg_t ecg;
    otb_anns_t ann;
    if (otb_load_ecg(p1, &ecg) || otb_load_ann(p2, &ann) || ecg.n < OTB_FS_HZ) {
        otb_log(OTB_ERR, "cannot load %s", rec);
        return 1;
    }
    unsigned char *is_r = calloc(ecg.n, 1);
    if (!is_r)
        return 1;
    for (uint32_t i = 0; i < ann.n; i++)
        if (ann.a[i].sample < ecg.n)
            is_r[ann.a[i].sample] = 1;
    otb_free_ann(&ann);

    otb_ring_t *ring = otb_shm_map(OTB_SHM_RING, sizeof(otb_ring_t), 0, 1);
    otb_state_t *st = otb_shm_map(OTB_SHM_STATE, sizeof(otb_state_t), 0, 1);
    if (!ring || !st || !otb_ring_valid(ring) || st->magic != OTB_STATE_MAGIC) {
        otb_log(OTB_ERR, "shared memory not initialised (start through supervisor)");
        return 1;
    }
    otb_rt_init(PRIO_ECG_SRC);

    int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    if (chid == -1) {
        otb_log(OTB_ERR, "ChannelCreate: %s", strerror(errno));
        return 1;
    }
    int self = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (self == -1) {
        otb_log(OTB_ERR, "ConnectAttach: %s", strerror(errno));
        return 1;
    }
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, self, PRIO_ECG_SRC, OTB_PC_TICK, 0);
    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) {
        otb_log(OTB_ERR, "timer_create: %s", strerror(errno));
        return 1;
    }

    uint64_t t0 = otb_now_ns() + 50000000ull;   /* first sample 50 ms from now */
    atomic_store(&st->t0_ns, t0);
    atomic_fetch_add(&st->epoch, 1u);           /* consumers restart their detectors */

    if (arm(tid, t0))
        return 1;

    target_t tg[2] = { { OTB_NAME_SYNCD, PRIO_SYNCD, -1, 0 }, { OTB_NAME_GUARDIAN, PRIO_GUARDIAN, -1, 0 } };
    uint32_t first = (offset_s * OTB_FS_HZ) % ecg.n;
    uint32_t next = 0;
    otb_log(OTB_INFO, "replaying %s (%u s) from %u s at %u Hz", rec, ecg.n / OTB_FS_HZ, offset_s, OTB_FS_HZ);

    /* --- run --- */
    for (;;) {
        struct _pulse p;
        if (MsgReceivePulse(chid, &p, sizeof p, NULL) == -1) {
            if (errno == EINTR)
                continue;
            otb_log(OTB_ERR, "MsgReceivePulse: %s", strerror(errno));
            return 1;
        }
        if (p.code != OTB_PC_TICK)
            continue;
        uint64_t now = otb_now_ns();
        uint64_t due = otb_ideal_ns(t0, next);
        if (due > now) {                         /* early pulse: nothing due yet */
            if (arm(tid, due))
                return 1;
            continue;
        }
        hist_add(&st->ecg_wake, now - due);
        uint32_t fault = atomic_load(&st->ecg_fault);
        /* bounded: at most one second of backlog per wake-up */
        for (uint32_t k = 0; k < OTB_FS_HZ && otb_ideal_ns(t0, next) <= now; k++, next++) {
            uint32_t pos = (first + next) % ecg.n;
            otb_sample_t s;
            s.idx = next;
            s.ts_ns = now;
            if (fault == ECG_ASYSTOLE) {
                s.v = 0;
                s.flags = OTB_F_FAULT_INJ;
            } else if (fault == ECG_LEADOFF) {
                s.v = OTB_ADC_RAIL + 23;
                s.flags = OTB_F_FAULT_INJ;
            } else {
                s.v = ecg.v[pos];
                s.flags = is_r[pos] ? OTB_F_ANN_BEAT : 0;
            }
            otb_ring_push(ring, &s);
        }
        if (arm(tid, otb_ideal_ns(t0, next)))   /* next deadline; past deadlines fire at once */
            return 1;
        atomic_store(&st->samples, next);
        notify(&tg[0], now);
        notify(&tg[1], now);
    }
}

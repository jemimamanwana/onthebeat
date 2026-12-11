/* guardian: Watch-mode safety path (priority 60).
 *
 * Same wake-up as syncd (pulse from ecg_src). Beat detection -> heart rate -> alarm state
 * machine (core/alarms.c: asystole 4.0 s, brady, tachy, lead-off). Alarm latency is
 * measured from the moment the criteria were met (the ideal time of the sample that met
 * them) to the moment the alarm is published in shared memory.
 * Safety-path rules: no allocation after init, memory locked, every call checked.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "../../core/alarms.h"
#include "../../core/rdetect.h"
#include "common.h"

int main(void)
{
    otb_log_init("guardian");
    otb_ring_t *ring = otb_shm_map(OTB_SHM_RING, sizeof(otb_ring_t), 0, 0);
    otb_state_t *st = otb_shm_map(OTB_SHM_STATE, sizeof(otb_state_t), 0, 1);
    if (!ring || !st || !otb_ring_valid(ring) || st->magic != OTB_STATE_MAGIC) {
        otb_log(OTB_ERR, "shared memory not initialised (start through supervisor)");
        return 1;
    }
    otb_rt_init(PRIO_GUARDIAN);
    name_attach_t *att = name_attach(NULL, OTB_NAME_GUARDIAN, 0);
    if (!att) {
        otb_log(OTB_ERR, "name_attach: %s", strerror(errno));
        return 1;
    }

    otb_reader_t rd;
    otb_reader_init(&rd, ring);
    rdetect_t det;
    rdetect_init(&det);
    alarms_t alm;
    uint32_t epoch = atomic_load(&st->epoch);
    uint64_t t0 = atomic_load(&st->t0_ns);
    int started = 0;
    uint32_t base = 0;       /* stream index of the detector's sample 0 (see syncd.c) */
    uint64_t dropped = 0;
    otb_log(OTB_INFO, "ready");

    union {
        struct _pulse pulse;
        uint16_t      type;
        char          raw[256];
    } msg;
    for (;;) {
        int rcvid = MsgReceive(att->chid, &msg, sizeof msg, NULL);
        if (rcvid == -1) {
            if (errno == EINTR)
                continue;
            otb_log(OTB_ERR, "MsgReceive: %s", strerror(errno));
            return 1;
        }
        if (!otb_handle_msg(rcvid, &msg) || msg.pulse.code != OTB_PC_SAMPLES)
            continue;
        if (atomic_load(&st->epoch) != epoch) {      /* ecg_src restarted: new time base */
            epoch = atomic_load(&st->epoch);
            t0 = atomic_load(&st->t0_ns);
            rdetect_init(&det);
            otb_reader_init(&rd, ring);
            started = 0;
            dropped = 0;
            continue;
        }
        otb_sample_t s;
        while (otb_ring_read(ring, &rd, &s) == OTB_RD_OK) {
            if (rd.dropped != dropped) {          /* lapped by the writer: restart detection */
                dropped = rd.dropped;
                started = 0;
            }
            if (!started) {
                alarms_init(&alm, s.idx);
                rdetect_init(&det);
                base = s.idx;
                started = 1;
            }
            rdetect_beat_t b;
            if (rdetect_step(&det, s.v, &b)) {
                alarms_beat(&alm, base + b.n_peak);
                atomic_store(&st->hr_x10, alarms_hr_x10(&alm));
            }
            alarm_change_t c;
            if (alarms_step(&alm, s.idx, s.v, &c)) {
                atomic_store(&st->alarms_active, alm.active);   /* ---- alarm published ---- */
                uint64_t now = otb_now_ns();
                uint64_t met = otb_ideal_ns(t0, s.idx);
                uint64_t lat = now > met ? now - met : 0;
                for (uint32_t bit = 1; bit <= ALM_LEADOFF; bit <<= 1) {
                    if (!((c.raised | c.cleared) & bit))
                        continue;
                    if (c.raised & bit)
                        hist_add(&st->alarm_latency, lat);
                    uint32_t h = atomic_load(&st->alarm_log_head);
                    otb_alarm_ev_t *e = &st->alarm_log[h % OTB_ALARM_LOG];
                    e->bit = bit;
                    e->raised = (c.raised & bit) != 0;
                    e->idx = s.idx;
                    e->latency_us = (uint32_t)(lat / 1000u);
                    atomic_store(&st->alarm_log_head, h + 1u);
                    otb_log(OTB_WARN, "%s %s at sample %u, latency %llu us", alarm_name(bit),
                            e->raised ? "RAISED" : "cleared", s.idx, (unsigned long long)(lat / 1000u));
                }
            }
            uint64_t t = otb_now_ns();
            uint64_t ideal = otb_ideal_ns(t0, s.idx);
            hist_add(&st->guard_age, t > ideal ? t - ideal : 0);
        }
    }
}

/* syncd: Sync-mode safety path (priority 62, the highest application priority).
 *
 * Blocks on its name_attach() channel; every OTB_PC_SAMPLES pulse from ecg_src means new
 * samples in the ring. For each sample it runs the causal R detector; on a detection the
 * signal-quality gate first blocks beats on a saturated / lead-off signal (and a lockout
 * of beats after the signal returns), then the skip-if-late interlock decides, immediately before the edge, whether the shock can still
 * land within the window of the detector's R estimate. If yes, the "shock line" edge is
 * fired: syncd MsgSend()s a request to therapyd, the separate priority-10 process that owns
 * the shock output, and waits for its reply at most until the window closes. The shock time
 * is the moment therapyd acted (its own timestamp). If not, the beat is skipped.
 * epsilon is interlock check -> therapyd's act.
 *
 * Priority inheritance: on therapyd's plain channel its receiving thread runs at our 62
 * while it handles the request; on its _NTO_CHF_FIXED_PRIORITY channel it stays at 10, and
 * any priority-40 load on its CPU delays it. state->th_pi chooses the channel per request.
 * Measured on QNX 8.0 (tools/qnx_timeout_probe.c, DECISIONS D14): when the fixed-priority
 * receiver cannot run, our TimerTimeout() does not release the MsgSend() until it does, so
 * syncd itself stalls: a textbook priority inversion. Acts that land after we gave up are
 * still read back from therapyd's log and scored at the time they really happened.
 *
 * Ground truth (annotation flags in the ring) is used only to score shocks afterwards, the
 * same way as targets/posix/otb_sync.c, so the two QNX measurements agree.
 * Safety-path rules: no allocation after init, memory locked, every call checked.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "../../core/rdetect.h"
#include "common.h"

static otb_state_t          *st;
static const otb_therapy_t  *th;
static sync_tracker_t        trk;

/* ---- therapyd connection ---- */
static int32_t  th_conn_pid;           /* pid our coids point at; 0: not connected */
static int      th_coid[2] = { -1, -1 };
static uint32_t th_seq, th_tail;
static uint32_t th_judged[64];          /* seq of acts already scored from a reply */

static void th_disconnect(void)
{
    for (int i = 0; i < 2; i++)
        if (th_coid[i] != -1) {
            ConnectDetach(th_coid[i]);
            th_coid[i] = -1;
        }
    th_conn_pid = 0;
}

static int th_connect(void)
{
    int32_t pid = atomic_load(&th->pid);
    if (pid == th_conn_pid && th_coid[0] != -1)
        return 0;
    th_disconnect();
    if (pid <= 0)
        return -1;
    for (int i = 0; i < 2; i++) {
        th_coid[i] = ConnectAttach(0, pid, atomic_load(&th->chid[i]), _NTO_SIDE_CHANNEL, 0);
        if (th_coid[i] == -1) {
            th_disconnect();
            return -1;
        }
    }
    th_conn_pid = pid;
    return 0;
}

/* Ask therapyd to shock; wait for the reply until deadline_ns at most.
 * 1: acted, *act_ns set; 0: no reply by the deadline; 2: therapyd replied that the request
 * was already past its deadline and refused it; -1: therapyd not running. */
static int th_fire(uint32_t ch, uint32_t seq, uint64_t r_est, uint64_t deadline_ns, uint64_t *act_ns)
{
    if (th_connect())
        return -1;
    otb_th_req_t req = { OTB_TH_MSG_SHOCK, 0, seq, r_est, deadline_ns };
    otb_th_rep_t rep;
    uint64_t now = otb_now_ns();
    uint64_t to = deadline_ns > now + 100000u ? deadline_ns - now : 100000u;   /* >= 100 us */
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &to, NULL) == -1)
        return -1;
    if (MsgSend(th_coid[ch], &req, sizeof req, &rep, sizeof rep) == -1) {
        if (errno == ETIMEDOUT)
            return 0;
        th_disconnect();                     /* ESRCH / EBADF: therapyd died; reconnect later */
        return -1;
    }
    if (rep.pad)                             /* therapyd refused it as stale */
        return 2;
    *act_ns = rep.act_ns;
    return 1;
}

static void event(uint32_t type, uint32_t idx, uint32_t a, uint32_t b, int64_t v)
{
    uint32_t h = atomic_load_explicit(&st->sync_ev_head, memory_order_relaxed);
    otb_ev_t *e = &st->sync_ev[h % OTB_EVLOG];
    e->type = type;
    e->idx = idx;
    e->a = a;
    e->b = b;
    e->v = v;
    atomic_store_explicit(&st->sync_ev_head, h + 1u, memory_order_release);
}

static void publish(const sync_result_t *r, uint32_t k)
{
    for (uint32_t i = 0; i < k; i++) {
        if (r[i].verdict != SV_MISSED && r[i].verdict != SV_SPURIOUS && r[i].delay_us >= 0)
            hist_add(&st->sync_shock, (uint64_t)r[i].delay_us * 1000u);
        uint32_t h = atomic_load(&st->sync_log_head);
        st->sync_log[h % OTB_SYNC_LOG] = r[i];
        atomic_store(&st->sync_log_head, h + 1u);
        atomic_fetch_add(&st->sync_count[r[i].verdict], 1u);
    }
}

int main(void)
{
    otb_log_init("syncd");
    otb_ring_t *ring = otb_shm_map(OTB_SHM_RING, sizeof(otb_ring_t), 0, 0);
    st = otb_shm_map(OTB_SHM_STATE, sizeof(otb_state_t), 0, 1);
    if (!ring || !st || !otb_ring_valid(ring) || st->magic != OTB_STATE_MAGIC) {
        otb_log(OTB_ERR, "shared memory not initialised (start through supervisor)");
        return 1;
    }
    th = otb_shm_map(OTB_SHM_THERAPY, sizeof(otb_therapy_t), 0, 0);
    if (!th || th->magic != OTB_THERAPY_MAGIC) {
        otb_log(OTB_ERR, "therapyd shared memory not initialised (start through supervisor)");
        return 1;
    }
    th_tail = atomic_load(&th->head);
    otb_rt_init(PRIO_SYNCD);
    name_attach_t *att = name_attach(NULL, OTB_NAME_SYNCD, 0);
    if (!att) {
        otb_log(OTB_ERR, "name_attach: %s", strerror(errno));
        return 1;
    }

    const uint64_t limit_us = st->limit_us;
    otb_reader_t rd;
    otb_reader_init(&rd, ring);
    rdetect_t det;
    rdetect_init(&det);
    sync_tracker_init(&trk, limit_us);
    sync_gate_t gate;
    sync_gate_init(&gate, SYNC_GATE_LOCKOUT_BEATS);
    /* The detector numbers samples from its own init; base maps them to stream indices,
     * so a restarted syncd (or ecg_src) still computes the right R time. */
    int have_base = 0;
    uint32_t base = 0;
    uint64_t dropped = 0;
    uint32_t epoch = atomic_load(&st->epoch);
    uint64_t t0 = atomic_load(&st->t0_ns);
    sync_result_t out[8];
    otb_log(OTB_INFO, "ready, window %llu ms", (unsigned long long)(limit_us / 1000u));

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
            sync_tracker_init(&trk, limit_us);
            sync_gate_init(&gate, SYNC_GATE_LOCKOUT_BEATS);
            otb_reader_init(&rd, ring);
            have_base = 0;
            dropped = 0;
            continue;
        }
        otb_sample_t s;
        while (otb_ring_read(ring, &rd, &s) == OTB_RD_OK) {
            uint64_t ideal = otb_ideal_ns(t0, s.idx);
            /* acts therapyd made after we stopped waiting: score them where they landed */
            for (uint32_t head = atomic_load(&th->head); th_tail != head; th_tail++) {
                const otb_act_t *a = &th->log[th_tail % OTB_TH_LOG];
                if (atomic_load_explicit(&a->done, memory_order_acquire) != th_tail + 1u)
                    break;                       /* still being written */
                if (th_judged[a->seq % 64u] == a->seq || a->r_est_ns < t0)
                    continue;                    /* scored from its reply / older epoch */
                if (a->refused) {                /* arrived past its deadline: no shock */
                    atomic_fetch_add(&st->th_refused[a->ch & 1u], 1u);
                    continue;
                }
                atomic_fetch_add(&st->th_stale[a->ch & 1u], 1u);
                atomic_store(&st->shock_edge_ns, a->act_ns);
                uint32_t idx = (uint32_t)((a->r_est_ns - t0) * OTB_FS_HZ / 1000000000ull);
                if (a->act_ns - a->r_est_ns > limit_us * 1000u)
                    atomic_fetch_add(&st->sync_escapes, 1u);
                event(EV_SHOCK, idx, 1, 0, (int64_t)((a->act_ns - a->r_est_ns) / 1000u));   /* a = 1: stale */
                publish(out, sync_on_shock(&trk, a->act_ns / 1000u, out, 8));
            }
            if ((s.flags & OTB_F_ANN_BEAT) && s.idx >= OTB_WARMUP_SAMPLES) {
                atomic_fetch_add(&st->sync_true_beats, 1u);
                publish(out, sync_on_r(&trk, ideal / 1000u, out, 8));
            }
            if (rd.dropped != dropped) {          /* lapped by the writer: samples lost */
                dropped = rd.dropped;
                rdetect_init(&det);
                have_base = 0;
            }
            if (!have_base) {
                base = s.idx;
                have_base = 1;
            }
            sync_gate_sample(&gate, s.idx, s.v);
            rdetect_beat_t b;
            if (rdetect_step(&det, s.v, &b)) {
                uint32_t peak = base + b.n_peak;               /* stream index of the R estimate */
                sync_gate_reason_t why = sync_gate_permit(&gate, peak);
                if (why != SG_PERMIT) {
                    atomic_fetch_add(&st->sync_gated[why], 1u);   /* bad signal: no shock */
                    event(EV_GATE, peak, (uint32_t)why, 0, 0);
                    goto next;
                }
                uint64_t r_est = otb_ideal_ns(t0, peak);       /* the true R is unknown live */
                uint64_t c0 = ClockCycles();
                uint64_t before = otb_now_ns();
                if (sync_interlock_permit(r_est / 1000u, before / 1000u, limit_us)) {
                    /* ---- fire: therapyd drives the shock line ---- */
                    uint32_t ch = atomic_load(&st->th_pi) ? TH_CH_PI : TH_CH_FIXED;
                    uint32_t seq = ++th_seq;
                    uint64_t edge = 0;
                    atomic_fetch_add(&st->th_req[ch], 1u);
                    int r = th_fire(ch, seq, r_est, r_est + limit_us * 1000u, &edge);
                    uint64_t c1 = ClockCycles();
                    uint32_t blk = (uint32_t)(otb_cycles_to_ns(c1 - c0) / 1000u);
                    atomic_store(&st->th_block_last_us[ch], blk);
                    if (blk > atomic_load(&st->th_block_max_us[ch]))
                        atomic_store(&st->th_block_max_us[ch], blk);
                    event(EV_BEAT, peak, base + b.n_cross, base + b.n_detect, 0);   /* after the edge */
                    if (r == 1) {
                        th_judged[seq % 64u] = seq;
                        atomic_fetch_add(&st->th_ok[ch], 1u);
                        atomic_store(&st->shock_edge_ns, edge);
                        hist_add(&st->sync_eps, edge > before ? edge - before : 0);
                        if (edge - r_est > limit_us * 1000u)
                            atomic_fetch_add(&st->sync_escapes, 1u);
                        event(EV_SHOCK, peak, 0, 0, (int64_t)((edge - r_est) / 1000u));
                        publish(out, sync_on_shock(&trk, edge / 1000u, out, 8));
                    } else if (r == 2) {
                        /* refused as stale, and told so: count it once here, not again
                         * when the log scan meets the same act */
                        th_judged[seq % 64u] = seq;
                        atomic_fetch_add(&st->th_refused[ch], 1u);
                        event(EV_SKIP, peak, 4u, 0,
                              (int64_t)((otb_now_ns() - r_est) / 1000u) - (int64_t)limit_us);
                    } else {
                        /* no shock on this beat (unless therapyd acts later: see the log scan) */
                        atomic_fetch_add(r == 0 ? &st->th_timeout[ch] : &st->th_down, 1u);
                        event(EV_SKIP, peak, r == 0 ? 2u : 3u, 0,
                              (int64_t)((otb_now_ns() - r_est) / 1000u) - (int64_t)limit_us);
                    }
                } else {
                    atomic_fetch_add(&st->sync_inhibited, 1u);   /* skip this beat */
                    event(EV_BEAT, peak, base + b.n_cross, base + b.n_detect, 0);
                    event(EV_SKIP, peak, 0, 0, (int64_t)((before - r_est) / 1000u) - (int64_t)limit_us);
                }
            }
        next:
            atomic_store(&st->sync_leadoff, (uint32_t)gate.leadoff);
            atomic_store(&st->sync_lockout, gate.remaining);
            uint64_t t = otb_now_ns();
            hist_add(&st->sync_age, t > ideal ? t - ideal : 0);
            publish(out, sync_poll(&trk, t / 1000u, out, 8));
        }
    }
}

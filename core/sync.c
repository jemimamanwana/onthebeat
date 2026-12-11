#include "sync.h"

#include <string.h>

#include "otb.h"

sync_window_t sync_vulnerable(uint64_t rr_prev_us)
{
    sync_window_t w;
    uint64_t s = rr_prev_us / 5u;             /* 0.20 * RR */
    uint64_t e = (rr_prev_us * 9u) / 20u;     /* 0.45 * RR */
    w.start_us = s < 120000u ? 120000u : s;
    w.end_us = e < 200000u ? 200000u : (e > 450000u ? 450000u : e);
    if (w.end_us < w.start_us)
        w.end_us = w.start_us;
    return w;
}

int sync_interlock_permit(uint64_t r_est_us, uint64_t now_us, uint64_t limit_us)
{
    /* now before the estimate cannot happen on one monotonic clock; treat it as a fault */
    if (now_us < r_est_us)
        return 0;
    return now_us - r_est_us <= limit_us;
}

void sync_gate_init(sync_gate_t *g, uint32_t lockout_beats)
{
    memset(g, 0, sizeof *g);
    g->lockout_beats = lockout_beats;
}

void sync_gate_sample(sync_gate_t *g, uint32_t n, int16_t v)
{
    if (v >= OTB_ADC_RAIL || v <= -OTB_ADC_RAIL) {
        g->have_sat = 1;
        g->last_sat_n = n;
        g->ok_run = 0;
        if (g->sat_run < SYNC_GATE_LEADOFF_N)
            g->sat_run++;
        if (g->sat_run >= SYNC_GATE_LEADOFF_N)
            g->leadoff = 1;
    } else {
        g->sat_run = 0;
        if (g->ok_run < SYNC_GATE_LEADOFF_N)
            g->ok_run++;
        if (g->leadoff && g->ok_run >= SYNC_GATE_LEADOFF_N) {
            g->leadoff = 0;
            g->remaining = g->lockout_beats;   /* signal is back: hold off a few beats */
        }
    }
}

sync_gate_reason_t sync_gate_permit(sync_gate_t *g, uint32_t n_peak)
{
    sync_gate_reason_t r = SG_PERMIT;
    uint32_t from = n_peak > SYNC_GATE_SAT_WINDOW ? n_peak - SYNC_GATE_SAT_WINDOW : 0;
    if (g->leadoff)
        r = SG_LEADOFF;
    else if (g->have_sat && g->last_sat_n >= from)
        r = SG_SATURATED;
    else if (g->remaining > 0) {
        g->remaining--;
        r = SG_LOCKOUT;
    }
    g->blocked[r]++;
    return r;
}

const char *sync_gate_reason_name(sync_gate_reason_t r)
{
    switch (r) {
    case SG_PERMIT:    return "PERMIT";
    case SG_LEADOFF:   return "LEADOFF";
    case SG_SATURATED: return "SATURATED";
    case SG_LOCKOUT:   return "LOCKOUT";
    }
    return "?";
}

sync_verdict_t sync_classify(uint64_t r_us, uint64_t rr_prev_us, uint64_t shock_us, uint64_t limit_us)
{
    if (shock_us + SYNC_EARLY_TOL_US < r_us)
        return SV_EARLY;
    if (shock_us < r_us)
        return SV_ON_BEAT;   /* within the QRS, just before the annotated R */
    uint64_t dt = shock_us - r_us;
    if (dt <= limit_us)
        return SV_ON_BEAT;
    sync_window_t w = sync_vulnerable(rr_prev_us);
    if (dt >= w.start_us && dt <= w.end_us)
        return SV_VULNERABLE;
    return SV_LATE;
}

const char *sync_verdict_name(sync_verdict_t v)
{
    static const char *const names[SV__COUNT] = {
        "ON_BEAT", "LATE", "VULNERABLE", "EARLY", "SPURIOUS", "MISSED",
    };
    return (unsigned)v < SV__COUNT ? names[v] : "?";
}

void sync_tracker_init(sync_tracker_t *t, uint64_t limit_us)
{
    memset(t, 0, sizeof *t);
    t->limit_us = limit_us ? limit_us : SYNC_DEFAULT_LIMIT_US;
    t->rr_prev_us = SYNC_DEFAULT_RR_US;
}

static uint32_t emit(sync_tracker_t *t, sync_result_t r, sync_result_t *out, uint32_t n, uint32_t max)
{
    t->count[r.verdict]++;
    if (n < max)
        out[n++] = r;
    return n;
}

/* Judge one shock against the current R. */
static uint32_t judge(sync_tracker_t *t, uint64_t shock_us, sync_result_t *out, uint32_t n, uint32_t max)
{
    sync_result_t r = { SV_SPURIOUS, 0, shock_us, 0 };
    if (t->have_r && !t->shocked && shock_us + SYNC_EARLY_TOL_US >= t->last_r_us) {
        r.r_us = t->last_r_us;
        r.delay_us = (int64_t)shock_us - (int64_t)t->last_r_us;
        r.verdict = sync_classify(t->last_r_us, t->rr_prev_us, shock_us, t->limit_us);
        t->shocked = 1;
    }
    return emit(t, r, out, n, max);
}

static void drop_front(sync_tracker_t *t, uint32_t k)
{
    for (uint32_t i = k; i < t->npending; i++)
        t->pending[i - k] = t->pending[i];
    t->npending -= k;
}

uint32_t sync_on_shock(sync_tracker_t *t, uint64_t shock_us, sync_result_t *out, uint32_t max)
{
    uint32_t n = 0;
    if (t->npending == SYNC_PENDING_MAX) {      /* queue full: judge the oldest now */
        n = judge(t, t->pending[0], out, n, max);
        drop_front(t, 1);
    }
    t->pending[t->npending++] = shock_us;
    return n;
}

uint32_t sync_poll(sync_tracker_t *t, uint64_t now_us, sync_result_t *out, uint32_t max)
{
    uint32_t n = 0, k = 0;
    while (k < t->npending && t->pending[k] + SYNC_EARLY_TOL_US < now_us)
        n = judge(t, t->pending[k++], out, n, max);
    drop_front(t, k);
    return n;
}

uint32_t sync_on_r(sync_tracker_t *t, uint64_t r_us, sync_result_t *out, uint32_t max)
{
    uint32_t n = 0, k = 0;
    /* shocks well before this R belong to the previous cycle */
    while (k < t->npending && t->pending[k] + SYNC_EARLY_TOL_US < r_us)
        n = judge(t, t->pending[k++], out, n, max);
    drop_front(t, k);

    if (t->have_r) {
        if (!t->shocked) {
            sync_result_t m = { SV_MISSED, t->last_r_us, 0, 0 };
            n = emit(t, m, out, n, max);
        }
        if (r_us > t->last_r_us) {
            uint64_t rr = r_us - t->last_r_us;
            if (rr >= 200000u && rr <= 3000000u)   /* ignore implausible intervals */
                t->rr_prev_us = rr;
        }
    }
    t->have_r = 1;
    t->last_r_us = r_us;
    t->shocked = 0;
    /* shocks still pending are within 40 ms before this R (or after it): they stay
     * pending and are judged against this R by the next poll */
    return n;
}

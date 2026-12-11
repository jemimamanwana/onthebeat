/* CBMC proof harnesses for the shock decision logic in core/.
 *
 *   make verify          runs every proof below (CBMC=/path/to/cbmc if it is not on PATH)
 *
 * Each `proof_*` function is one proof, run as
 *   cbmc verify/sync_proofs.c core/sync.c core/rdetect.c --function <name> <checks>
 * (the checks are in verify/prove.sh). Inputs come from nondet_*() functions, which CBMC
 * treats as returning any value, and from uninitialised locals, which CBMC treats as any
 * value too. A passing proof therefore covers every input allowed by the __CPROVER_assume()
 * lines, not a sample of inputs. What is and is not proved: docs/VERIFICATION.md.
 *
 * The functions under proof are compiled from core/ unchanged. Proof 2 also models two lines
 * of glue in targets/qnx (syncd's deadline and therapyd's stale check); verify/check_glue.sh
 * fails if those lines change, so the model cannot silently drift from the code.
 */
#include <stdint.h>

#include "../core/otb.h"
#include "../core/rdetect.h"
#include "../core/sync.h"

uint64_t nondet_u64(void);
uint32_t nondet_u32(void);
int16_t  nondet_i16(void);
int      nondet_int(void);

/* Vacuity guard. A proof whose assumptions contradict each other passes trivially, so each
 * proof marks the branches that matter with REACH("..."). With -DOTB_REACH (prove.sh runs
 * this as a second pass) every REACH becomes a failing assertion, and prove.sh requires
 * each one to FAIL, i.e. to be reachable with the assumptions in force. */
#ifdef OTB_REACH
#define REACH(what) __CPROVER_assert(0, "REACH " what)
#else
#define REACH(what) ((void)0)
#endif

/* ===================================================================================
 * Proof 1: the skip-if-late interlock, sync_interlock_permit(), for every 64-bit input.
 * It permits exactly when r_est <= now <= r_est + limit: never outside the window, and
 * never skips a beat that is still inside it. No bounds at all.
 * =================================================================================== */
void proof_interlock_exact(void)
{
    uint64_t r = nondet_u64(), now = nondet_u64(), limit = nondet_u64();
    int p = sync_interlock_permit(r, now, limit);
    __CPROVER_assert(p == 0 || p == 1, "returns 0 or 1");
    if (p) {
        REACH("interlock permits");
        __CPROVER_assert(now >= r, "never permits before the R estimate");
        __CPROVER_assert(now - r <= limit, "never permits after R estimate + limit");
    }
    if (now >= r && now - r <= limit)
        __CPROVER_assert(p == 1, "never skips a beat that is still inside the window");
}

/* ===================================================================================
 * Proof 2: the deadline backstop, end to end.
 * syncd (targets/qnx/syncd.c) asks the interlock, then sends therapyd a request whose
 * deadline is r_est + limit_us * 1000 ns; therapyd (targets/qnx/therapyd.c) refuses the
 * request if its clock is past that deadline when it acts. Claim: whatever happens between
 * the check and the act (preemption, load, priority inversion), a shock that is not refused
 * lands no later than limit_us after the R estimate, to the nanosecond.
 * Bounds: limit_us is any uint32_t (its type in otb_state_t); r_est_ns < 2^63 ns (292 years
 * of uptime); act_ns is any value (check_ns does not enter the deadline, so it is not needed).
 * =================================================================================== */
void proof_deadline_backstop(void)
{
    uint64_t r_est_ns = nondet_u64(), act_ns = nondet_u64();
    uint32_t limit32 = nondet_u32();
    const uint64_t limit_us = limit32;                        /* syncd: const uint64_t limit_us = st->limit_us */
    __CPROVER_assume(r_est_ns < (1ull << 63));

    /* syncd.c: if (sync_interlock_permit(r_est / 1000u, before / 1000u, limit_us)).
     * The interlock's inputs are left arbitrary here (any r_us, any now_us), so the claim
     * does not depend on the interlock at all: the deadline alone bounds the shock. (Passing
     * the real divisions makes the SAT problem take hours; proof 1 covers the interlock.) */
    if (!sync_interlock_permit(nondet_u64(), nondet_u64(), limit_us))
        return;                                               /* beat skipped: no request */
    uint64_t deadline_ns = r_est_ns + limit_us * 1000u;       /* syncd.c: r_est + limit_us * 1000u */
    __CPROVER_assert(deadline_ns >= r_est_ns, "the deadline does not wrap");
    uint32_t stale = act_ns > deadline_ns;                    /* therapyd.c: stale = t > req.deadline_ns */
    if (stale)
        REACH("therapyd refuses a stale request");
    if (!stale && act_ns >= r_est_ns) {
        REACH("therapyd accepts a request");
        __CPROVER_assert(act_ns - r_est_ns <= limit_us * 1000u,
                         "an accepted shock is never later than R estimate + limit");
    }
}

/* ===================================================================================
 * Proof 3: the signal-quality gate's decision, sync_gate_sample() then sync_gate_permit().
 * For any gate state (only the field ranges the code itself maintains are assumed), any
 * new sample and any beat:
 *   - PERMIT only if lead-off is not active, no saturated sample lies within
 *     SYNC_GATE_SAT_WINDOW samples before the beat's R estimate (or after it), and no
 *     lockout beats remain;
 *   - a beat refused for lockout uses up exactly one lockout beat;
 *   - when lead-off clears, the full lockout is armed;
 *   - a saturated sample is always recorded as the latest one, so "the latest saturated
 *     sample" in the first rule really is the latest for any sample history.
 * Bound: sample indices do not wrap (uint32_t at 360 Hz wraps after 138 days).
 * =================================================================================== */
void proof_gate_decision(void)
{
    sync_gate_t g;                                            /* every field starts arbitrary */
    __CPROVER_assume(g.remaining <= g.lockout_beats);
    __CPROVER_assume(g.sat_run <= SYNC_GATE_LEADOFF_N && g.ok_run <= SYNC_GATE_LEADOFF_N);
    __CPROVER_assume(g.leadoff == 0 || g.leadoff == 1);
    __CPROVER_assume(g.have_sat == 0 || g.have_sat == 1);
    for (int i = 0; i < 4; i++)
        __CPROVER_assume(g.blocked[i] < 0xffffffffu);         /* counters below 2^32 - 1 */

    uint32_t n = nondet_u32();
    int16_t v = nondet_i16();
    __CPROVER_assume(!g.have_sat || n >= g.last_sat_n);       /* indices only move forward */
    int leadoff_before = g.leadoff;
    sync_gate_sample(&g, n, v);
    if (v >= OTB_ADC_RAIL || v <= -OTB_ADC_RAIL)
        __CPROVER_assert(g.have_sat && g.last_sat_n == n, "a saturated sample is recorded as the latest");
    if (leadoff_before && !g.leadoff)
        __CPROVER_assert(g.remaining == g.lockout_beats, "lead-off clearing arms the full lockout");

    int leadoff = g.leadoff, have_sat = g.have_sat;
    uint32_t last = g.last_sat_n, remaining = g.remaining;
    uint32_t peak = nondet_u32();
    sync_gate_reason_t why = sync_gate_permit(&g, peak);
    int recent_sat = have_sat && (uint64_t)last + SYNC_GATE_SAT_WINDOW >= peak;
    if (why == SG_PERMIT) {
        REACH("gate permits");
        __CPROVER_assert(!leadoff, "never permits while lead-off is active");
        __CPROVER_assert(!recent_sat, "never permits within 200 ms after a saturated sample");
        __CPROVER_assert(remaining == 0, "never permits while locked out");
    }
    if (leadoff_before && !g.leadoff)
        REACH("lead-off clears");
    if (why == SG_LOCKOUT)
        REACH("gate refuses for lockout");
    if (why == SG_LOCKOUT)
        __CPROVER_assert(g.remaining == remaining - 1, "a lockout refusal uses one lockout beat");
    if (!leadoff && !recent_sat && remaining == 0)
        __CPROVER_assert(why == SG_PERMIT, "a clean beat with no lockout is permitted");
    __CPROVER_assert(g.remaining <= g.lockout_beats, "the lockout counter stays in range");
}

/* ===================================================================================
 * Proof 4: exactly lockout_beats beats are refused after lead-off clears.
 * Start from a gate in lead-off (one good sample short of clearing), feed one good sample,
 * then ask about lockout_beats + 1 beats on a clean signal: the first lockout_beats are
 * refused as LOCKOUT, the next one is permitted. lockout_beats is any value 0..4 (the code
 * uses 4); the loop is unrolled 6 times.
 * =================================================================================== */
#define PROOF_MAX_LOCKOUT 4u
void proof_gate_lockout_sequence(void)
{
    sync_gate_t g;
    uint32_t lockout = nondet_u32();
    __CPROVER_assume(lockout <= PROOF_MAX_LOCKOUT);
    sync_gate_init(&g, lockout);
    /* lead-off active, the last saturated sample at index s, then 179 good samples */
    uint32_t s = nondet_u32();
    __CPROVER_assume(s < 0x7fffffffu);
    g.leadoff = 1; g.have_sat = 1; g.last_sat_n = s;
    g.sat_run = 0; g.ok_run = SYNC_GATE_LEADOFF_N - 1u;

    int16_t v = nondet_i16();
    __CPROVER_assume(v < OTB_ADC_RAIL && v > -OTB_ADC_RAIL);  /* a good sample */
    sync_gate_sample(&g, s + SYNC_GATE_LEADOFF_N, v);
    __CPROVER_assert(!g.leadoff, "lead-off clears after 180 good samples");

    uint32_t peak = s + SYNC_GATE_LEADOFF_N;                  /* beats well clear of the saturation */
    for (uint32_t k = 0; k <= lockout; k++) {
        peak += 100u;
        sync_gate_reason_t why = sync_gate_permit(&g, peak);
        if (k < lockout)
            __CPROVER_assert(why == SG_LOCKOUT, "the first lockout_beats beats are refused");
        else
            __CPROVER_assert(why == SG_PERMIT, "the beat after the lockout is permitted");
    }
    if (lockout == PROOF_MAX_LOCKOUT)
        REACH("a full 4-beat lockout runs to the end");
}

/* ===================================================================================
 * Proof 5: the detector never reports the same beat twice.
 * syncd makes one shock decision per beat the detector reports, so "never two shocks for
 * one beat" comes down to the detector: it must never report two beats whose R estimates
 * are closer than its 200 ms refractory period (72 samples). Proved for ANY detector state
 * and any input sample: the filter values, thresholds and levels are all left arbitrary;
 * only these facts about the sample counters are assumed (each holds from rdetect_init()
 * and is re-established by every step, which the proof also checks):
 *   learn_until is 720 (2 s); n does not wrap; a previous beat lies in the past;
 *   a candidate started after the warm-up, its peak no earlier than its start, and no
 *   earlier than the previous beat.
 * Because the step re-establishes them, the result holds for every sequence of samples.
 * =================================================================================== */
#define RD_LEARN 720u
#define RD_NMAX 0xfffffff0u           /* n below this: no wrap (about 138 days at 360 Hz) */
static int rd_inv(const rdetect_t *d, uint32_t nmax)
{
    if (d->learn_until != RD_LEARN || d->n >= nmax)
        return 0;
    if (d->have_beat != 0 && d->have_beat != 1)
        return 0;
    if (d->in_cand != 0 && d->in_cand != 1)
        return 0;
    if (d->have_beat && (d->last_beat_n >= d->n || d->last_beat_n < RD_LEARN))
        return 0;
    if (d->in_cand) {
        if (d->cand_start < RD_LEARN || d->cand_peak_n < d->cand_start || d->cand_peak_n >= d->n)
            return 0;
        if (d->have_beat && d->cand_peak_n < d->last_beat_n)
            return 0;
    }
    return 1;
}

void proof_detector_no_double_beat(void)
{
    rdetect_t d;                                              /* arbitrary state */
    __CPROVER_assume(rd_inv(&d, RD_NMAX - 1u));            /* one more sample still fits */
    int had_beat = d.have_beat;
    uint32_t last = d.last_beat_n;
    rdetect_beat_t b;
    int16_t v = nondet_i16();
    int got = rdetect_step(&d, v, &b);
    __CPROVER_assert(rd_inv(&d, RD_NMAX), "the counter facts still hold after the step");
    if (got) {
        __CPROVER_assert(d.have_beat && d.last_beat_n >= RD_LEARN, "a reported beat is recorded");
        if (had_beat) {
            REACH("the detector reports a beat after an earlier one");
            __CPROVER_assert(d.last_beat_n >= last + 72u, "never a second beat within 200 ms of the last");
            __CPROVER_assert(b.n_peak >= last - RD_GROUP_DELAY + 72u,
                             "reported R estimates are at least 200 ms apart");
        }
    }
}

/* ===================================================================================
 * Proof 6: the verdict windows used to score shocks (not to authorise them).
 * sync_classify() says ON_BEAT exactly for R - 40 ms <= shock <= R + limit; the modelled
 * vulnerable window starts at R + 120 ms or later, and is well formed; for any limit under
 * 120 ms (the default is 60) an ON_BEAT shock is never in the vulnerable window.
 * Bounds: times < 2^63 us; RR from 200 ms to 3 s (what the tracker accepts, or its 800 ms
 * default); limit < 120 ms.
 * The window's END is NOT always <= 450 ms, as sync.h used to state: see INC-006 and
 * docs/VERIFICATION.md, "Counterexample found". This proof asserts the property that holds.
 * =================================================================================== */
void proof_verdict_windows(void)
{
    uint64_t r = nondet_u64(), shock = nondet_u64(), rr = nondet_u64(), limit = nondet_u64();
    __CPROVER_assume(r < (1ull << 63) && shock < (1ull << 63));
    __CPROVER_assume(rr >= 200000u && rr <= 3000000u);
    __CPROVER_assume(limit < 120000u);

    sync_window_t w = sync_vulnerable(rr);
    __CPROVER_assert(w.start_us >= 120000u, "vulnerable window starts at R + 120 ms or later");
    __CPROVER_assert(w.start_us <= w.end_us, "vulnerable window is well formed");
    __CPROVER_assert(w.end_us <= 450000u || w.end_us == w.start_us,
                     "window ends by R + 450 ms, unless it has collapsed to its start");

    sync_verdict_t verdict = sync_classify(r, rr, shock, limit);
    int in_window = shock + SYNC_EARLY_TOL_US >= r && (shock < r || shock - r <= limit);
    __CPROVER_assert((verdict == SV_ON_BEAT) == in_window, "ON_BEAT exactly on [R - 40 ms, R + limit]");
    if (w.end_us > 450000u)
        REACH("collapsed vulnerable window (INC-006)");
    if (verdict == SV_ON_BEAT && shock >= r)
        __CPROVER_assert(shock - r < w.start_us, "an ON_BEAT shock is never in the vulnerable window");
}

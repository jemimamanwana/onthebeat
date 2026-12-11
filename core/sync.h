/* Sync-mode timing model: where did a shock land relative to the cardiac cycle?
 *
 * All times are microseconds on one monotonic clock. Pure integer maths.
 *
 *  ON_BEAT     R - 40 ms <= shock <= R + limit. The 40 ms lead covers wide QRS complexes
 *              whose annotation sits late in the complex. limit defaults to 60 ms and is a
 *              parameter until the standard is cited.
 *  VULNERABLE  inside the modelled T-wave vulnerable window (a shock here risks VF)
 *  LATE        after the limit but outside the vulnerable window
 *  EARLY       more than 40 ms before the R peak it is attributed to
 *  SPURIOUS    no R peak in the current cycle to attribute it to, or a second shock in one cycle
 *  MISSED      (tracker only) an R peak that received no shock before the next R
 *
 * Vulnerable window (MIT-BIH has no T-wave annotations, so this is a model):
 *   start = max(120 ms, 0.20 * RR_prev)    end = max(start, clamp(0.45 * RR_prev, 200 ms, 450 ms))
 * So the window ends by R + 450 ms only when RR_prev <= 2.25 s. For a slower rhythm, start
 * (0.20 * RR_prev) is past 450 ms and the window collapses to the single instant R + start,
 * e.g. RR_prev = 2.5 s gives [500 ms, 500 ms]. Found by CBMC (docs/VERIFICATION.md,
 * docs/incidents/INC-006). The window only labels a shock VULNERABLE vs LATE after the fact;
 * it never decides whether a shock may fire.
 */
#ifndef OTB_SYNC_H
#define OTB_SYNC_H

#include <stdint.h>

typedef enum {
    SV_ON_BEAT = 0,
    SV_LATE,
    SV_VULNERABLE,
    SV_EARLY,
    SV_SPURIOUS,
    SV_MISSED,
    SV__COUNT
} sync_verdict_t;

#define SYNC_DEFAULT_LIMIT_US  60000u
#define SYNC_DEFAULT_RR_US     800000u
#define SYNC_EARLY_TOL_US      40000u

typedef struct {
    uint64_t start_us, end_us;   /* offsets after R */
} sync_window_t;

sync_window_t  sync_vulnerable(uint64_t rr_prev_us);

/* Skip-if-late interlock. Called on the safety path immediately before the shock edge,
 * with the detector's own estimate of the R peak (the true R is unknown live).
 * Permits the shock only if it would still land within limit_us of that estimate;
 * otherwise this beat is skipped and the system waits for the next one.
 * Returns 1 = fire, 0 = inhibit. */
int            sync_interlock_permit(uint64_t r_est_us, uint64_t now_us, uint64_t limit_us);
/* Signal-quality gate. A saturated input (lead off: the amplifier sits on its rail) makes
 * the R detector fire on the step edges, which would shock with no heartbeat behind it.
 * Feed every sample to sync_gate_sample(); ask sync_gate_permit() for each detected beat,
 * before the interlock. A beat is blocked if
 *   - lead-off is active (SYNC_GATE_LEADOFF_N saturated samples in a row, cleared after
 *     the same number of good ones; the same 0.5 s debounce as the lead-off alarm), or
 *   - any sample from SYNC_GATE_SAT_WINDOW before its R estimate up to now was saturated
 *     (covers the first step, before lead-off is declared, and short glitches), or
 *   - it is one of the first lockout_beats detected after lead-off cleared (the detector's
 *     adaptive levels are still recovering from the rail).
 * Fixed memory, integer only. */
#define SYNC_GATE_LEADOFF_N     180u   /* 0.5 s at 360 Hz */
#define SYNC_GATE_SAT_WINDOW    72u    /* 200 ms */
#define SYNC_GATE_LOCKOUT_BEATS 4u

typedef enum {
    SG_PERMIT = 0,
    SG_LEADOFF,       /* lead-off active */
    SG_SATURATED,     /* saturated sample in the beat's window */
    SG_LOCKOUT,       /* within the lockout after lead-off cleared */
} sync_gate_reason_t;

typedef struct {
    uint32_t lockout_beats;
    uint32_t remaining;        /* lockout beats still to block */
    uint32_t sat_run, ok_run;
    int      leadoff;
    int      have_sat;
    uint32_t last_sat_n;       /* sample index of the last saturated sample */
    uint32_t blocked[4];       /* per reason, index = sync_gate_reason_t */
} sync_gate_t;

void               sync_gate_init(sync_gate_t *g, uint32_t lockout_beats);
void               sync_gate_sample(sync_gate_t *g, uint32_t n, int16_t v);
sync_gate_reason_t sync_gate_permit(sync_gate_t *g, uint32_t n_peak);
const char        *sync_gate_reason_name(sync_gate_reason_t r);

sync_verdict_t sync_classify(uint64_t r_us, uint64_t rr_prev_us, uint64_t shock_us, uint64_t limit_us);
const char    *sync_verdict_name(sync_verdict_t v);

/* Online tracker. Feed true R peaks (sync_on_r) and shocks (sync_on_shock) as they
 * happen, and call sync_poll regularly. A shock is judged only once it can no longer
 * belong to a later R (40 ms have passed, or the next R arrived), because a shock may
 * legitimately land up to 40 ms before the annotated R of a wide QRS.
 * Results come out through the caller's array; fixed memory, no allocation. */
#define SYNC_PENDING_MAX 4u

typedef struct {
    sync_verdict_t verdict;
    uint64_t r_us;              /* attributed R (0 if spurious, or the missed R) */
    uint64_t shock_us;          /* 0 for MISSED */
    int64_t  delay_us;          /* shock - R */
} sync_result_t;

typedef struct {
    uint64_t limit_us;
    uint64_t last_r_us, rr_prev_us;
    int      have_r, shocked;
    uint64_t pending[SYNC_PENDING_MAX];
    uint32_t npending;
    uint32_t count[SV__COUNT];
} sync_tracker_t;

void     sync_tracker_init(sync_tracker_t *t, uint64_t limit_us);
uint32_t sync_on_shock(sync_tracker_t *t, uint64_t shock_us, sync_result_t *out, uint32_t max);
uint32_t sync_on_r(sync_tracker_t *t, uint64_t r_us, sync_result_t *out, uint32_t max);
uint32_t sync_poll(sync_tracker_t *t, uint64_t now_us, sync_result_t *out, uint32_t max);

#endif

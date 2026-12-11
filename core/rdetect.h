/* Low-latency causal R-wave detector (integer arithmetic, fixed memory).
 *
 * Pan-Tompkins integrates energy over 150 ms, which delays a detection by roughly
 * 100 ms: fine for heart rate, too slow for a synchronized shock. This detector keeps
 * the Pan-Tompkins ideas (band-limiting, slope energy, adaptive signal/noise peaks,
 * refractory period, T-wave rejection, search-back threshold relief) but uses short
 * windows so a beat is reported within a few tens of milliseconds of the R peak.
 *
 * Pipeline at 360 Hz:
 *   lp[n] = sum x[n-5..n]           6-tap moving sum, nulls 60/120/180 Hz mains
 *   d[n]  = lp[n] - lp[n-4]          slope over ~11 ms
 *   f[n]  = sum |d[n-7..n]|          slope energy over ~22 ms
 * A beat is a rising crossing of the adaptive threshold, committed RD_CONFIRM samples
 * later (or sooner if the feature has already fallen below 3/4 of its running max).
 */
#ifndef OTB_RDETECT_H
#define OTB_RDETECT_H

#include <stdint.h>

/* Filter lengths (samples). Overridable at compile time for the DS1 parameter sweep. */
#ifndef RD_LP_N
#define RD_LP_N   6    /* 6 taps at 360 Hz null 60/120/180 Hz mains */
#endif
#ifndef RD_D_N
#define RD_D_N    4
#endif
#ifndef RD_F_N
#define RD_F_N    8
#endif
/* Samples to wait after the threshold crossing before committing (unless the feature
 * has already fallen past its peak). This is the main term in decision latency. */
#ifndef RD_CONFIRM
#define RD_CONFIRM 3
#endif
#define RD_HIST   16   /* power of two >= max(RD_LP_N, RD_D_N, RD_F_N) + 1 */
#if RD_LP_N >= RD_HIST || RD_D_N >= RD_HIST || RD_F_N >= RD_HIST
#error "filter length exceeds history buffer"
#endif

typedef struct {
    /* filter state (circular buffers indexed by n) */
    int32_t  x[RD_HIST];
    int32_t  lp[RD_HIST];
    int32_t  ad[RD_HIST];   /* |d| */
    int32_t  lp_sum, f;
    uint32_t n;             /* samples processed */

    /* adaptive levels (feature units) */
    int32_t  spk, npk, thr;
    /* amplitude path: baseline (Q8) and adaptive amplitude levels */
    int32_t  base_q8, aspk, anpk, athr, cand_amax;

    /* candidate tracking */
    int      in_cand;
    uint32_t cand_start, cand_peak_n;
    int32_t  cand_max;

    /* beat history */
    uint32_t last_beat_n;   /* sample index of last reported beat (0 = none yet) */
    int      have_beat;
    int32_t  last_beat_f;   /* feature peak of last beat, for T-wave rejection */
    uint32_t rr_avg;        /* running RR average in samples */
    int32_t  noise_peak;    /* largest sub-threshold peak since last beat (search-back) */
    int      searched_back; /* threshold relief already applied in this gap */
    uint32_t learn_until;   /* warm-up: learn levels, no detections before this sample */
} rdetect_t;

typedef struct {
    uint32_t n_cross;       /* sample index where the feature crossed the threshold */
    uint32_t n_detect;      /* sample index at which the decision was made */
    uint32_t n_peak;        /* sample index of the feature peak (best R estimate) */
    int32_t  strength;      /* feature value at the peak */
} rdetect_beat_t;

void rdetect_init(rdetect_t *d);
/* Feed one sample (baseline-centred ADC units). Returns 1 and fills *beat on detection. */
int  rdetect_step(rdetect_t *d, int16_t v, rdetect_beat_t *beat);

/* Group delay of the filter chain in samples, for aligning n_peak with the true R peak:
 * (LP_N-1)/2 + D_N/2 + (F_N-1)/2. */
#define RD_GROUP_DELAY ((unsigned)(RD_LP_N - 1 + RD_D_N + RD_F_N - 1) / 2u)

#endif

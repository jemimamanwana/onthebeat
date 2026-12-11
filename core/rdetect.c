#include "rdetect.h"

#include <string.h>

#define FS            360u
#define REFRACT       72u    /* 200 ms: no second beat inside this */
#define TWAVE_WIN     130u   /* 360 ms: beats closer than this must look like QRS, not T */
#define LEARN         (2u * FS)
#ifndef THR_NUM                /* threshold = npk + (spk - npk) * THR_NUM / THR_DEN */
#define THR_NUM       9
#define THR_DEN       20
#endif
#ifndef TW_NUM                 /* T-wave if slope energy < last QRS * TW_NUM / TW_DEN */
#define TW_NUM        2
#define TW_DEN        3
#endif
/* Amplitude path (0 = off). A candidate may also start when the baseline-corrected
 * amplitude crosses anpk + (aspk - anpk) * AMP_NUM / AMP_DEN. Wide ventricular beats
 * have gentle slopes but large amplitude, so this path starts them earlier. Such a
 * candidate is accepted only if its slope energy reaches thr * SLOPE_NUM / SLOPE_DEN
 * within the confirmation window. */
#ifndef AMP_NUM
#define AMP_NUM       1
#define AMP_DEN       2
#endif
#ifndef SLOPE_NUM
#define SLOPE_NUM     2
#define SLOPE_DEN     3
#endif

static inline uint32_t idx(uint32_t n) { return n & (RD_HIST - 1u); }

void rdetect_init(rdetect_t *d)
{
    memset(d, 0, sizeof *d);
    d->rr_avg = FS;          /* assume 60 bpm until learned */
    d->learn_until = LEARN;
}

static void update_thr(rdetect_t *d)
{
    d->thr = d->npk + (d->spk - d->npk) * THR_NUM / THR_DEN;
    if (d->thr < 1)
        d->thr = 1;
    d->athr = d->anpk + (d->aspk - d->anpk) * AMP_NUM / AMP_DEN;
    if (d->athr < 1)
        d->athr = 1;
}

static int accept_beat(rdetect_t *d, rdetect_beat_t *beat, uint32_t n_now)
{
    uint32_t pk = d->cand_peak_n;
    int32_t  fmax = d->cand_max;

    /* an amplitude-started candidate still needs a QRS-like slope */
    if (fmax * SLOPE_DEN < d->thr * SLOPE_NUM)
        return 0;

    if (d->have_beat) {
        uint32_t rr = pk - d->last_beat_n;
        if (rr < REFRACT)
            return 0;
        /* T-wave check: a candidate soon after a beat with much less slope energy is a T wave. */
        if (rr < TWAVE_WIN && fmax * TW_DEN < d->last_beat_f * TW_NUM) {
            d->npk = (d->npk * 7 + fmax) / 8;
            update_thr(d);
            return 0;
        }
        if (rr < 3u * FS)
            d->rr_avg = (d->rr_avg * 7u + rr) / 8u;
    }
    d->spk = (d->spk * 7 + fmax) / 8;
    d->aspk = (d->aspk * 7 + d->cand_amax) / 8;
    update_thr(d);
    d->have_beat = 1;
    d->last_beat_n = pk;
    d->last_beat_f = fmax;
    d->noise_peak = 0;
    d->searched_back = 0;

    beat->n_cross = d->cand_start;
    beat->n_detect = n_now;
    beat->n_peak = pk;
    beat->strength = fmax;
    return 1;
}

int rdetect_step(rdetect_t *d, int16_t v, rdetect_beat_t *beat)
{
    uint32_t n = d->n++;

    /* lp: 6-tap moving sum */
    d->lp_sum += v - d->x[idx(n - RD_LP_N)];
    d->x[idx(n)] = v;
    d->lp[idx(n)] = d->lp_sum;

    /* d, |d| and the 8-tap energy sum */
    int32_t dd = d->lp_sum - d->lp[idx(n - RD_D_N)];
    int32_t ad = dd < 0 ? -dd : dd;
    d->f += ad - d->ad[idx(n - RD_F_N)];
    d->ad[idx(n)] = ad;
    int32_t f = d->f;

    /* baseline-corrected amplitude of the low-passed signal (baseline time constant ~0.7 s,
     * Q8 fixed point: |lp_sum| <= 6 * 32768, so << 8 stays inside int32) */
    d->base_q8 += ((d->lp_sum * 256) - d->base_q8) / 256;
    int32_t am = d->lp_sum - d->base_q8 / 256;
    if (am < 0)
        am = -am;

    if (n < d->learn_until) {
        /* warm-up: signal level = max feature, noise = half its mean */
        if (f > d->spk)
            d->spk = f;
        d->npk = (d->npk * 255 + f / 2) / 256;
        if (am > d->aspk)
            d->aspk = am;
        d->anpk = (d->anpk * 255 + am / 2) / 256;
        update_thr(d);
        return 0;
    }

    if (!d->in_cand) {
        /* search-back relief, once per gap: after 1.66 RR of silence, move the signal
         * level halfway toward the largest peak seen since the last beat */
        if (d->have_beat && !d->searched_back && n - d->last_beat_n > (d->rr_avg * 166u) / 100u
            && d->noise_peak > d->npk) {
            d->spk = (d->spk + d->noise_peak) / 2;
            update_thr(d);
            d->searched_back = 1;
        }
        int refractory = d->have_beat && n - d->last_beat_n < REFRACT + RD_GROUP_DELAY;
        if (f >= d->thr || (AMP_NUM > 0 && !refractory && am >= d->athr)) {
            d->in_cand = 1;
            d->cand_start = n;
            d->cand_max = f;
            d->cand_amax = am;
            d->cand_peak_n = n;
        } else {
            if (f > d->noise_peak)
                d->noise_peak = f;
            /* slow noise tracking while idle */
            if ((n & 7u) == 0) {
                d->npk = (d->npk * 63 + f / 2) / 64;
                d->anpk = (d->anpk * 63 + am / 2) / 64;
            }
            update_thr(d);
        }
        return 0;
    }

    /* inside a candidate: follow the feature to its peak */
    if (f > d->cand_max) {
        d->cand_max = f;
        d->cand_peak_n = n;
    }
    if (am > d->cand_amax)
        d->cand_amax = am;
    int fell = f * 4 < d->cand_max * 3;
    int timeout = n - d->cand_start >= (uint32_t)RD_CONFIRM;
    if (!fell && !timeout)
        return 0;

    d->in_cand = 0;
    if (accept_beat(d, beat, n)) {
        /* report the peak position compensated for the filter's group delay */
        beat->n_peak = d->cand_peak_n >= RD_GROUP_DELAY ? d->cand_peak_n - RD_GROUP_DELAY : 0;
        return 1;
    }
    d->npk = (d->npk * 7 + d->cand_max) / 8;
    d->anpk = (d->anpk * 7 + d->cand_amax) / 8;
    update_thr(d);
    return 0;
}

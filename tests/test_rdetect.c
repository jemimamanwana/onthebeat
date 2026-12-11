/* Detector tests on synthetic signals (the MIT-BIH scoring lives in eval_detector). */
#include <math.h>
#include <string.h>

#include "../core/rdetect.h"
#include "check.h"

#define FS 360

/* Synthetic beat: narrow Gaussian QRS (amp a, sigma 8 ms) + broad T wave 250 ms later. */
static int16_t synth(uint32_t n, uint32_t rr, double qrs_amp, double t_amp)
{
    uint32_t ph = n % rr;
    double t = (double)ph / FS;
    double q = qrs_amp * exp(-pow((t - 0.1) / 0.008, 2));
    double tw = t_amp * exp(-pow((t - 0.35) / 0.04, 2));
    return (int16_t)lrint(q + tw);
}

static uint32_t run(uint32_t rr, double qa, double ta, uint32_t secs, uint32_t *max_delay, uint32_t *t_hits)
{
    rdetect_t d;
    rdetect_init(&d);
    uint32_t beats = 0;
    *max_delay = 0;
    *t_hits = 0;
    for (uint32_t n = 0; n < secs * FS; n++) {
        rdetect_beat_t b;
        if (rdetect_step(&d, synth(n, rr, qa, ta), &b)) {
            beats++;
            uint32_t r_true = (n / rr) * rr + 36; /* QRS centre at 0.1 s */
            if (b.n_detect >= r_true && b.n_detect - r_true < rr / 2 && b.n_detect - r_true > *max_delay)
                *max_delay = b.n_detect - r_true;
            uint32_t ph = b.n_peak % rr;
            if (ph > 90 && ph < 170)
                (*t_hits)++;
        }
    }
    return beats;
}

int main(void)
{
    uint32_t md, th;

    /* 75 bpm, 60 s: one detection per beat after the 2 s warm-up, none on T waves */
    uint32_t n = run(288, 400, 120, 60, &md, &th);
    CHECK(n >= 72 && n <= 74);
    CHECK_EQ_U(th, 0);
    CHECK(md * 1000 / FS <= 40);   /* decision within 40 ms of the R peak */

    /* 150 bpm */
    n = run(144, 400, 120, 60, &md, &th);
    CHECK(n >= 145 && n <= 148);
    CHECK_EQ_U(th, 0);

    /* inverted QRS (negative polarity lead) is still detected */
    n = run(288, -400, -100, 60, &md, &th);
    CHECK(n >= 72 && n <= 74);

    /* tall T wave (60% of QRS) is rejected */
    n = run(288, 400, 240, 60, &md, &th);
    CHECK(n >= 72 && n <= 74);
    CHECK_EQ_U(th, 0);

    /* flatline: nothing after warm-up */
    rdetect_t d;
    rdetect_init(&d);
    uint32_t cnt = 0;
    for (uint32_t i = 0; i < 20 * FS; i++) {
        rdetect_beat_t b;
        cnt += (uint32_t)rdetect_step(&d, 0, &b);
    }
    CHECK_EQ_U(cnt, 0);

    /* refractory: never two beats closer than 200 ms */
    rdetect_init(&d);
    uint32_t last = 0, closest = 1u << 30;
    for (uint32_t i = 0; i < 60 * FS; i++) {
        rdetect_beat_t b;
        if (rdetect_step(&d, synth(i, 100, 400, 0), &b)) { /* RR 278 ms (216 bpm) */
            if (last && b.n_peak - last < closest)
                closest = b.n_peak - last;
            last = b.n_peak;
        }
    }
    CHECK(closest >= 72);

    /* determinism: same input, same output */
    rdetect_t a1, a2;
    rdetect_init(&a1);
    rdetect_init(&a2);
    int same = 1;
    for (uint32_t i = 0; i < 30 * FS; i++) {
        rdetect_beat_t b1, b2;
        int16_t v = synth(i, 250, 300, 90);
        int r1 = rdetect_step(&a1, v, &b1), r2 = rdetect_step(&a2, v, &b2);
        same &= r1 == r2 && (!r1 || memcmp(&b1, &b2, sizeof b1) == 0);
    }
    CHECK(same);

    CHECK_DONE("rdetect");
}

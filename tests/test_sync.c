#include "../core/sync.h"
#include "check.h"

#define MS 1000ull

int main(void)
{
    /* --- vulnerable window model --- */
    sync_window_t w = sync_vulnerable(800 * MS);   /* 75 bpm */
    CHECK_EQ_U(w.start_us, 160 * MS);
    CHECK_EQ_U(w.end_us, 360 * MS);
    w = sync_vulnerable(400 * MS);                 /* 150 bpm: floors apply */
    CHECK_EQ_U(w.start_us, 120 * MS);
    CHECK_EQ_U(w.end_us, 200 * MS);
    w = sync_vulnerable(2000 * MS);                /* 30 bpm: cap applies */
    CHECK_EQ_U(w.start_us, 400 * MS);
    CHECK_EQ_U(w.end_us, 450 * MS);

    /* --- classification --- */
    uint64_t R = 10000 * MS, rr = 800 * MS, lim = 60 * MS;
    CHECK(sync_classify(R, rr, R, lim) == SV_ON_BEAT);
    CHECK(sync_classify(R, rr, R + 60 * MS, lim) == SV_ON_BEAT);
    CHECK(sync_classify(R, rr, R + 60 * MS + 1, lim) == SV_LATE);
    CHECK(sync_classify(R, rr, R - 40 * MS, lim) == SV_ON_BEAT);   /* inside a wide QRS */
    CHECK(sync_classify(R, rr, R - 40 * MS - 1, lim) == SV_EARLY);
    CHECK(sync_classify(R, rr, R + 159 * MS, lim) == SV_LATE);
    CHECK(sync_classify(R, rr, R + 160 * MS, lim) == SV_VULNERABLE);
    CHECK(sync_classify(R, rr, R + 360 * MS, lim) == SV_VULNERABLE);
    CHECK(sync_classify(R, rr, R + 361 * MS, lim) == SV_LATE);
    CHECK(sync_verdict_name(SV_VULNERABLE)[0] == 'V');
    CHECK(sync_verdict_name((sync_verdict_t)99)[0] == '?');

    /* --- skip-if-late interlock --- */
    CHECK(sync_interlock_permit(R, R, lim) == 1);
    CHECK(sync_interlock_permit(R, R + 60 * MS, lim) == 1);
    CHECK(sync_interlock_permit(R, R + 60 * MS + 1, lim) == 0);   /* 1 us late: skip the beat */
    CHECK(sync_interlock_permit(R, R + 300 * MS, lim) == 0);      /* would land in the T wave */
    CHECK(sync_interlock_permit(R, R - 1, lim) == 0);             /* clock fault: never fire */
    CHECK(sync_interlock_permit(R, R + 10 * MS, 0) == 0);         /* zero window permits nothing late */

    /* --- tracker --- */
    sync_tracker_t t;
    sync_result_t out[8];
    uint32_t k;
    sync_tracker_init(&t, 0);
    CHECK_EQ_U(t.limit_us, SYNC_DEFAULT_LIMIT_US);

    /* shock with no R yet: spurious once judged */
    k = sync_on_shock(&t, 500 * MS, out, 8);
    CHECK_EQ_U(k, 0);                                  /* deferred, not judged yet */
    k = sync_poll(&t, 600 * MS, out, 8);
    CHECK(k == 1 && out[0].verdict == SV_SPURIOUS);

    /* normal beat + timely shock */
    sync_on_r(&t, 1000 * MS, out, 8);
    sync_on_shock(&t, 1030 * MS, out, 8);
    k = sync_poll(&t, 1071 * MS, out, 8);
    CHECK(k == 1 && out[0].verdict == SV_ON_BEAT && out[0].delay_us == 30000 && out[0].r_us == 1000 * MS);

    /* second shock in the same cycle: spurious */
    sync_on_shock(&t, 1300 * MS, out, 8);
    k = sync_poll(&t, 1400 * MS, out, 8);
    CHECK(k == 1 && out[0].verdict == SV_SPURIOUS);

    /* shock 20 ms BEFORE the annotated R (wide QRS) is credited to that R, not the previous one */
    k = sync_on_shock(&t, 1780 * MS, out, 8);
    CHECK_EQ_U(k, 0);
    k = sync_on_r(&t, 1800 * MS, out, 8);
    CHECK_EQ_U(k, 0);                                  /* previous R was shocked: no MISSED */
    k = sync_poll(&t, 1900 * MS, out, 8);
    CHECK(k == 1 && out[0].verdict == SV_ON_BEAT && out[0].r_us == 1800 * MS && out[0].delay_us == -20000);

    /* R with no shock -> MISSED when the next R arrives */
    sync_on_r(&t, 2600 * MS, out, 8);                  /* R at 2600 never gets a shock */
    k = sync_on_r(&t, 3400 * MS, out, 8);
    CHECK(k == 1 && out[0].verdict == SV_MISSED && out[0].r_us == 2600 * MS);

    /* late shock in the vulnerable window, using the measured RR (800 ms) */
    sync_on_shock(&t, 3400 * MS + 250 * MS, out, 8);
    k = sync_poll(&t, 3700 * MS, out, 8);
    CHECK(k == 1 && out[0].verdict == SV_VULNERABLE);

    /* a shock pending when the next R arrives, well before it, is judged against the old R */
    sync_on_r(&t, 4200 * MS, out, 8);
    sync_on_shock(&t, 4200 * MS + 500 * MS, out, 8);   /* 500 ms after R: past the window */
    k = sync_on_r(&t, 5000 * MS, out, 8);
    CHECK(k == 1 && out[0].verdict == SV_LATE && out[0].r_us == 4200 * MS);

    /* implausible RR (<200 ms) does not overwrite the RR estimate */
    uint64_t rr_before = t.rr_prev_us;
    sync_on_shock(&t, 5010 * MS, out, 8);
    sync_on_r(&t, 5100 * MS, out, 8);
    CHECK_EQ_U(t.rr_prev_us, rr_before);

    /* queue overflow judges the oldest instead of dropping it */
    sync_tracker_init(&t, 60 * MS);
    sync_on_r(&t, 1000 * MS, out, 8);
    uint32_t judged = 0;
    for (uint32_t i = 0; i < SYNC_PENDING_MAX + 2u; i++)
        judged += sync_on_shock(&t, (1001 + i) * MS, out, 8);
    CHECK_EQ_U(judged, 2);
    judged += sync_poll(&t, 9999 * MS, out, 8);
    CHECK_EQ_U(judged, SYNC_PENDING_MAX + 2u);
    CHECK_EQ_U(t.count[SV_ON_BEAT], 1);
    CHECK_EQ_U(t.count[SV_SPURIOUS], SYNC_PENDING_MAX + 1u);

    CHECK_DONE("sync");
}

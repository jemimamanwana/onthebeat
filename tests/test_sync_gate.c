/* Signal-quality gate (core/sync.c sync_gate_*): no shocks on a saturated / lead-off
 * signal, and a lockout of N beats after the signal returns. */
#include <math.h>
#include <stdio.h>

#include "../core/otb.h"
#include "../core/rdetect.h"
#include "../core/sync.h"
#include "check.h"

#define FS   360u
#define RR   288u            /* 75 bpm */
#define RAIL (OTB_ADC_RAIL + 23)

/* Synthetic beat as in test_rdetect.c: QRS at 0.1 s into each cycle, T wave at 0.35 s. */
static int16_t beat(uint32_t n)
{
    double t = (double)(n % RR) / FS;
    return (int16_t)lrint(400.0 * exp(-pow((t - 0.1) / 0.008, 2)) + 80.0 * exp(-pow((t - 0.35) / 0.04, 2)));
}

/* Signal with the rail between [off_from, off_to). */
static int16_t signal_at(uint32_t n, uint32_t off_from, uint32_t off_to)
{
    return (n >= off_from && n < off_to) ? (int16_t)RAIL : beat(n);
}

static int near_true_r(uint32_t n_peak)
{
    uint32_t ph = (n_peak + RR - 36u) % RR;   /* distance from the QRS centre */
    return ph < 11u || ph > RR - 11u;         /* within 30 ms */
}

static void test_state_machine(void)
{
    sync_gate_t g;
    sync_gate_init(&g, 4);
    uint32_t n = 0;
    for (; n < 1000; n++)
        sync_gate_sample(&g, n, 100);
    CHECK_EQ_U(sync_gate_permit(&g, 990), SG_PERMIT);

    /* one saturated sample: beats whose window contains it are blocked, but no lead-off */
    sync_gate_sample(&g, n++, (int16_t)RAIL);
    CHECK_EQ_U(sync_gate_permit(&g, n - 1u), SG_SATURATED);
    CHECK_EQ_U(sync_gate_permit(&g, n - 1u + SYNC_GATE_SAT_WINDOW), SG_SATURATED);
    CHECK_EQ_U(sync_gate_permit(&g, n + SYNC_GATE_SAT_WINDOW), SG_PERMIT);
    CHECK(!g.leadoff);
    CHECK_EQ_U(g.remaining, 0);          /* a glitch is not a lead-off: no lockout */

    /* negative rail counts too */
    sync_gate_sample(&g, n++, (int16_t)-RAIL);
    CHECK_EQ_U(sync_gate_permit(&g, n - 1u), SG_SATURATED);
    sync_gate_sample(&g, n++, 0);        /* break the run */

    /* lead-off after SYNC_GATE_LEADOFF_N saturated samples in a row */
    for (uint32_t i = 0; i < SYNC_GATE_LEADOFF_N - 1u; i++)
        sync_gate_sample(&g, n++, (int16_t)RAIL);
    CHECK(!g.leadoff);
    sync_gate_sample(&g, n++, (int16_t)RAIL);
    CHECK(g.leadoff);
    CHECK_EQ_U(sync_gate_permit(&g, n - 1u), SG_LEADOFF);

    /* still active until SYNC_GATE_LEADOFF_N good samples, even outside the window */
    for (uint32_t i = 0; i < SYNC_GATE_LEADOFF_N - 1u; i++)
        sync_gate_sample(&g, n++, 0);
    CHECK(g.leadoff);
    CHECK_EQ_U(sync_gate_permit(&g, n - 1u), SG_LEADOFF);
    sync_gate_sample(&g, n++, 0);
    CHECK(!g.leadoff);
    CHECK_EQ_U(g.remaining, 4);

    /* then exactly 4 beats are locked out, the 5th is permitted */
    for (int i = 0; i < 4; i++)
        CHECK_EQ_U(sync_gate_permit(&g, n - 1u), SG_LOCKOUT);
    CHECK_EQ_U(sync_gate_permit(&g, n - 1u), SG_PERMIT);
    CHECK_EQ_U(g.blocked[SG_LOCKOUT], 4);

    /* a broken run of saturation does not declare lead-off */
    sync_gate_init(&g, 4);
    for (uint32_t i = 0; i < 3u * SYNC_GATE_LEADOFF_N; i++)
        sync_gate_sample(&g, i, (int16_t)(i % 100u == 99u ? 0 : RAIL));
    CHECK(!g.leadoff);

    CHECK(sync_gate_reason_name(SG_LOCKOUT)[0] == 'L');
}

/* Replays 10 s normal, 3 s lead-off, 10 s normal through the real detector. */
static void test_leadoff_episode(void)
{
    const uint32_t off_from = 10u * FS, off_to = 13u * FS, end = 23u * FS;
    rdetect_t d;
    rdetect_init(&d);
    sync_gate_t g;
    sync_gate_init(&g, SYNC_GATE_LOCKOUT_BEATS);
    uint32_t raw_bad = 0;        /* detections during/after the fault not on a true R */
    uint32_t shocks_bad = 0;     /* permitted detections not on a true R */
    uint32_t shocks_in_fault = 0, lockouts = 0, shocks_after = 0, shocks_before = 0;
    uint32_t last_lockout_n = 0;
    for (uint32_t n = 0; n < end; n++) {
        int16_t v = signal_at(n, off_from, off_to);
        sync_gate_sample(&g, n, v);
        rdetect_beat_t b;
        if (!rdetect_step(&d, v, &b))
            continue;
        int good = near_true_r(b.n_peak) && !(b.n_peak >= off_from && b.n_peak < off_to);
        if (!good && n >= off_from)
            raw_bad++;
        sync_gate_reason_t r = sync_gate_permit(&g, b.n_peak);
        if (r == SG_LOCKOUT) {
            lockouts++;
            last_lockout_n = n;
        }
        if (r != SG_PERMIT)
            continue;
        if (!good)
            shocks_bad++;
        if (n >= off_from && n < off_to + SYNC_GATE_LEADOFF_N)
            shocks_in_fault++;
        if (n < off_from)
            shocks_before++;
        else
            shocks_after++;
    }
    CHECK(raw_bad >= 1);                 /* the hazard is real: the detector fires on the rail */
    CHECK_EQ_U(shocks_bad, 0);           /* ...and the gate lets none of those through */
    CHECK_EQ_U(shocks_in_fault, 0);
    CHECK_EQ_U(lockouts, SYNC_GATE_LOCKOUT_BEATS);
    CHECK(last_lockout_n > off_to);
    printf("  lead-off episode: %u bad detections without the gate, 0 allowed; shocks %u before, %u after\n",
           raw_bad, shocks_before, shocks_after);
    CHECK(shocks_before >= 9);           /* 12.5 beats in 10 s, minus the 2 s detector warm-up */
    CHECK(shocks_after >= 7);            /* 12.5 beats, minus the 0.5 s debounce and 4 locked out */
}

/* A 50 ms glitch: beats near it are blocked, beats well after it are not. */
static void test_glitch(void)
{
    const uint32_t g_from = 10u * FS + 200u, g_to = g_from + 18u;
    rdetect_t d;
    rdetect_init(&d);
    sync_gate_t g;
    sync_gate_init(&g, SYNC_GATE_LOCKOUT_BEATS);
    uint32_t bad = 0, permitted_late = 0;
    for (uint32_t n = 0; n < 20u * FS; n++) {
        int16_t v = signal_at(n, g_from, g_to);
        sync_gate_sample(&g, n, v);
        rdetect_beat_t b;
        if (rdetect_step(&d, v, &b) && sync_gate_permit(&g, b.n_peak) == SG_PERMIT) {
            if (!near_true_r(b.n_peak))
                bad++;
            if (n > g_to + 2u * FS)
                permitted_late++;
        }
    }
    CHECK_EQ_U(bad, 0);
    CHECK(permitted_late >= 8);          /* ~9.7 beats in the last 7.7 s */
    CHECK(!g.leadoff);
}

int main(void)
{
    test_state_machine();
    test_leadoff_episode();
    test_glitch();
    CHECK_DONE("sync_gate");
}

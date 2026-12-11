#include "../core/alarms.h"
#include "../core/otb.h"
#include "check.h"

/* Drive the alarm machine with beats every rr samples from n0 for k beats; returns next n. */
static uint32_t beats(alarms_t *a, uint32_t n0, uint32_t rr, uint32_t k, uint32_t *raised_any)
{
    uint32_t n = n0;
    for (uint32_t b = 0; b < k; b++) {
        for (uint32_t i = 0; i < rr; i++, n++) {
            alarm_change_t c;
            if (i == 0)
                alarms_beat(a, n);
            alarms_step(a, n, 0, &c);
            if (raised_any)
                *raised_any |= c.raised;
        }
    }
    return n;
}

int main(void)
{
    alarms_t a;
    alarm_change_t c;

    /* --- ASYSTOLE fires at exactly 4.0 s after the last beat on a flatline --- */
    alarms_init(&a, 0);
    uint32_t raised = 0;
    uint32_t n = beats(&a, 0, 288, 10, &raised); /* 75 bpm */
    CHECK_EQ_U(raised, 0);
    CHECK_EQ_U(alarms_hr_x10(&a), 750);
    uint32_t last_beat = n - 288;
    uint32_t fired_at = 0;
    for (; n < last_beat + 2000; n++) {
        alarms_step(&a, n, 0, &c);
        if ((c.raised & ALM_ASYSTOLE) && !fired_at)
            fired_at = n;
    }
    CHECK_EQ_U(fired_at, last_beat + ALM_ASYSTOLE_N);
    CHECK_EQ_U(fired_at - last_beat, 1440); /* 4.000 s at 360 Hz */
    CHECK(a.active & ALM_ASYSTOLE);
    /* a beat clears it */
    alarms_beat(&a, n);
    alarms_step(&a, n, 0, &c);
    CHECK(c.cleared & ALM_ASYSTOLE);

    /* no beat ever since monitoring started also counts */
    alarms_init(&a, 100);
    fired_at = 0;
    for (n = 100; n < 3000; n++) {
        alarms_step(&a, n, 0, &c);
        if (c.raised & ALM_ASYSTOLE)
            fired_at = n;
    }
    CHECK_EQ_U(fired_at, 100 + 1440);

    /* --- BRADY / TACHY need a full window of 8 RR intervals --- */
    alarms_init(&a, 0);
    raised = 0;
    n = beats(&a, 0, 600, 8, &raised); /* 36 bpm, but only 7 intervals so far */
    CHECK(!(raised & ALM_BRADY));
    raised = 0;
    n = beats(&a, n, 600, 1, &raised);
    CHECK(raised & ALM_BRADY);
    CHECK_EQ_U(alarms_hr_x10(&a), 360);

    alarms_init(&a, 0);
    raised = 0;
    n = beats(&a, 0, 140, 12, &raised); /* 154 bpm */
    CHECK(raised & ALM_TACHY);
    CHECK(!(raised & ALM_BRADY));

    /* boundaries: exactly 150 bpm (RR 144) and exactly 40 bpm (RR 540) do not alarm */
    alarms_init(&a, 0);
    raised = 0;
    beats(&a, 0, 144, 12, &raised);
    CHECK(!(raised & ALM_TACHY));
    alarms_init(&a, 0);
    raised = 0;
    beats(&a, 0, 540, 12, &raised);
    CHECK(!(raised & (ALM_BRADY | ALM_ASYSTOLE)));

    /* TACHY clears when the rate falls back */
    alarms_init(&a, 0);
    n = beats(&a, 0, 140, 12, NULL);
    CHECK(a.active & ALM_TACHY);
    n = beats(&a, n, 288, 10, NULL);
    CHECK(!(a.active & ALM_TACHY));

    /* --- LEAD_OFF: 0.5 s of saturation, suppresses ASYSTOLE, restarts its clock --- */
    alarms_init(&a, 0);
    n = beats(&a, 0, 288, 5, NULL);
    uint32_t lo_at = 0;
    uint32_t start = n, asys_during_leadoff = 0;
    for (; n < start + 3000; n++) {
        alarms_step(&a, n, OTB_ADC_RAIL + 20, &c);
        if (c.raised & ALM_LEADOFF)
            lo_at = n;
        asys_during_leadoff |= c.raised & ALM_ASYSTOLE;
    }
    CHECK_EQ_U(asys_during_leadoff, 0);
    CHECK_EQ_U(lo_at, start + ALM_LEADOFF_N - 1);
    CHECK(a.active & ALM_LEADOFF);
    CHECK(!(a.active & ALM_ASYSTOLE));
    /* reconnect with a flat (but valid) signal: LEAD_OFF clears after 0.5 s, then asystole
     * is counted from the reconnection, not from the last beat before the lead came off */
    uint32_t back = n, cleared_at = 0;
    fired_at = 0;
    for (; n < back + 2200; n++) {
        alarms_step(&a, n, 0, &c);
        if (c.cleared & ALM_LEADOFF)
            cleared_at = n;
        if (c.raised & ALM_ASYSTOLE)
            fired_at = n;
    }
    CHECK_EQ_U(cleared_at, back + ALM_LEADOFF_N - 1);
    CHECK_EQ_U(fired_at, cleared_at + ALM_ASYSTOLE_N);

    /* negative rail counts as saturation too */
    alarms_init(&a, 0);
    for (n = 0; n < 200; n++)
        alarms_step(&a, n, -OTB_ADC_RAIL - 1, &c);
    CHECK(a.active & ALM_LEADOFF);

    CHECK(alarm_name(ALM_ASYSTOLE)[0] == 'A');
    CHECK(alarm_name(0)[0] == '?');
    CHECK_DONE("alarms");
}

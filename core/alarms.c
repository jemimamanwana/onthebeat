#include "alarms.h"

#include <string.h>

#include "otb.h"

void alarms_init(alarms_t *a, uint32_t start_n)
{
    memset(a, 0, sizeof *a);
    a->ref_n = start_n;
}

void alarms_beat(alarms_t *a, uint32_t peak_n)
{
    if (a->have_beat && peak_n > a->last_beat_n) {
        uint32_t rr = peak_n - a->last_beat_n;
        if (a->rr_count == ALM_RR_WIN)
            a->rr_sum -= a->rr[a->rr_pos];
        else
            a->rr_count++;
        a->rr[a->rr_pos] = rr;
        a->rr_sum += rr;
        a->rr_pos = (a->rr_pos + 1u) % ALM_RR_WIN;
    }
    a->have_beat = 1;
    a->last_beat_n = peak_n;
    if (peak_n > a->ref_n)
        a->ref_n = peak_n;
}

static void set_bit(alarms_t *a, uint32_t bit, int on, alarm_change_t *c)
{
    int was = (a->active & bit) != 0;
    if (on && !was) {
        a->active |= bit;
        c->raised |= bit;
    } else if (!on && was) {
        a->active &= ~bit;
        c->cleared |= bit;
    }
}

int alarms_step(alarms_t *a, uint32_t n, int16_t v, alarm_change_t *chg)
{
    alarm_change_t c = {0, 0};
    int sat = v >= OTB_ADC_RAIL || v <= -OTB_ADC_RAIL;

    /* lead-off with symmetric 0.5 s debounce */
    if (sat) {
        a->ok_run = 0;
        if (a->sat_run < ALM_LEADOFF_N)
            a->sat_run++;
    } else {
        a->sat_run = 0;
        if (a->ok_run < ALM_LEADOFF_N)
            a->ok_run++;
    }
    if (!(a->active & ALM_LEADOFF) && a->sat_run >= ALM_LEADOFF_N) {
        set_bit(a, ALM_LEADOFF, 1, &c);
        set_bit(a, ALM_ASYSTOLE, 0, &c);   /* technical alarm replaces the clinical one */
    } else if ((a->active & ALM_LEADOFF) && a->ok_run >= ALM_LEADOFF_N) {
        set_bit(a, ALM_LEADOFF, 0, &c);
        a->ref_n = n;                       /* restart the asystole clock on reconnection */
        a->rr_count = a->rr_pos = a->rr_sum = 0;
        a->have_beat = 0;
    }

    int leadoff = (a->active & ALM_LEADOFF) != 0;
    set_bit(a, ALM_ASYSTOLE, !leadoff && n >= a->ref_n && n - a->ref_n >= ALM_ASYSTOLE_N, &c);

    int full = a->rr_count == ALM_RR_WIN && !leadoff;
    set_bit(a, ALM_BRADY, full && a->rr_sum > ALM_BRADY_RR * ALM_RR_WIN, &c);
    set_bit(a, ALM_TACHY, full && a->rr_sum < ALM_TACHY_RR * ALM_RR_WIN, &c);

    if (chg)
        *chg = c;
    return c.raised || c.cleared;
}

uint32_t alarms_hr_x10(const alarms_t *a)
{
    if (a->rr_count == 0 || a->rr_sum == 0)
        return 0;
    /* bpm = 60 * fs / mean_rr ; x10 for one decimal */
    return (600u * OTB_FS_HZ * a->rr_count + a->rr_sum / 2u) / a->rr_sum;
}

const char *alarm_name(uint32_t bit)
{
    switch (bit) {
    case ALM_ASYSTOLE: return "ASYSTOLE";
    case ALM_BRADY:    return "BRADY";
    case ALM_TACHY:    return "TACHY";
    case ALM_LEADOFF:  return "LEAD_OFF";
    default:           return "?";
    }
}

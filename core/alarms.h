/* Watch-mode alarm state machine. Pure function of (sample index, sample value, beats).
 * All timing is in samples at 360 Hz, so thresholds are exact integers:
 *   ASYSTOLE  no beat for 4.0 s            (1440 samples) since the last beat peak
 *   BRADY     mean of last 8 RR > 1.5 s    (< 40 bpm)
 *   TACHY     mean of last 8 RR < 0.4 s    (> 150 bpm)
 *   LEAD_OFF  |v| at the ADC rail for 0.5 s; suppresses ASYSTOLE while active
 */
#ifndef OTB_ALARMS_H
#define OTB_ALARMS_H

#include <stdint.h>

enum {
    ALM_ASYSTOLE = 1u << 0,
    ALM_BRADY    = 1u << 1,
    ALM_TACHY    = 1u << 2,
    ALM_LEADOFF  = 1u << 3,
};

#define ALM_ASYSTOLE_N   1440u  /* 4.0 s */
#define ALM_BRADY_RR     540u   /* 1.5 s  -> 40 bpm  */
#define ALM_TACHY_RR     144u   /* 0.4 s  -> 150 bpm */
#define ALM_RR_WIN       8u
#define ALM_LEADOFF_N    180u   /* 0.5 s */

typedef struct {
    uint32_t ref_n;             /* last beat peak, or the time monitoring (re)started */
    uint32_t last_beat_n;
    int      have_beat;
    uint32_t rr[ALM_RR_WIN];
    uint32_t rr_count, rr_pos, rr_sum;
    uint32_t sat_run, ok_run;
    uint32_t active;            /* ALM_* bits */
} alarms_t;

typedef struct {
    uint32_t raised;            /* bits that became active at this sample */
    uint32_t cleared;           /* bits that became inactive at this sample */
} alarm_change_t;

void alarms_init(alarms_t *a, uint32_t start_n);
/* Report a detected beat with its peak sample index (call before alarms_step for that sample). */
void alarms_beat(alarms_t *a, uint32_t peak_n);
/* Advance to sample n with value v. Returns 1 if anything changed. */
int  alarms_step(alarms_t *a, uint32_t n, int16_t v, alarm_change_t *chg);
/* Heart rate in bpm x10 from the RR window (0 if not enough beats). */
uint32_t alarms_hr_x10(const alarms_t *a);
const char *alarm_name(uint32_t bit);

#endif

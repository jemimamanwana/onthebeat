/* Shared constants and the sample record for On the Beat. Pure C11. */
#ifndef OTB_H
#define OTB_H

#include <stdint.h>

#define OTB_FS_HZ          360u   /* MIT-BIH sampling rate */
#define OTB_ADU_PER_MV     200    /* MIT-BIH gain */
#define OTB_ADC_RAIL       1000   /* |v| at or above this counts as saturated (11-bit ADC centred on 0) */

/* Sample flags carried through the ring. */
#define OTB_F_ANN_BEAT     0x0001u  /* ground-truth beat annotation at this sample (replay only) */
#define OTB_F_FAULT_INJ    0x0002u  /* sample was synthesised by a fault mode (asystole/leadoff) */

typedef struct {
    int16_t  v;      /* ADC units, baseline-centred (MIT-BIH: raw - 1024) */
    uint16_t flags;  /* OTB_F_* */
    uint32_t idx;    /* sample index since start (wraps after ~138 days at 360 Hz) */
    uint64_t ts_ns;  /* monotonic timestamp when the sample was produced */
} otb_sample_t;

/* Convert a sample count to microseconds at OTB_FS_HZ (exact integer maths). */
static inline uint64_t otb_samples_to_us(uint64_t n) { return (n * 1000000u) / OTB_FS_HZ; }

#endif

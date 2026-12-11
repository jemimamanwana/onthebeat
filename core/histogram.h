/* Fixed-memory latency histogram in nanoseconds.
 * Buckets are geometric, 8 per octave (each bucket ~9% wide), from 1 ns to ~18 minutes.
 * Percentiles return the bucket's upper edge, clamped to the exact observed max. */
#ifndef OTB_HISTOGRAM_H
#define OTB_HISTOGRAM_H

#include <stdint.h>

#define HIST_SUB      8u
#define HIST_OCTAVES  40u
#define HIST_BUCKETS  (HIST_SUB * HIST_OCTAVES)

typedef struct {
    uint32_t b[HIST_BUCKETS];
    uint64_t count, sum, min, max;
} hist_t;

void     hist_init(hist_t *h);
void     hist_add(hist_t *h, uint64_t ns);
/* q in per-mille: 500 = p50, 990 = p99, 999 = p99.9. Returns 0 if empty. */
uint64_t hist_quantile(const hist_t *h, uint32_t q_permille);
uint64_t hist_upper_edge(uint32_t bucket);
uint32_t hist_bucket_of(uint64_t ns);

#endif

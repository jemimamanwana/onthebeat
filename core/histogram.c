#include "histogram.h"

#include <string.h>

/* 2^(k/8) for k = 0..8, scaled by 2^16 (integer, so no floating point on the hot path) */
static const uint32_t frac16[HIST_SUB + 1] = {
    65536, 71468, 77936, 84990, 92682, 101070, 110218, 120194, 131072,
};

void hist_init(hist_t *h)
{
    memset(h, 0, sizeof *h);
    h->min = UINT64_MAX;
}

static uint32_t ilog2_u64(uint64_t v)
{
    uint32_t r = 0;
    while (v >>= 1)
        r++;
    return r;
}

uint32_t hist_bucket_of(uint64_t ns)
{
    if (ns == 0)
        ns = 1;
    uint32_t oct = ilog2_u64(ns);
    if (oct >= HIST_OCTAVES)
        return HIST_BUCKETS - 1u;
    /* position inside the octave: ns / 2^oct in [1,2), scaled by 2^16 */
    uint64_t scaled = oct >= 16 ? ns >> (oct - 16u) : ns << (16u - oct);
    uint32_t sub = 0;
    while (sub + 1u < HIST_SUB && scaled >= frac16[sub + 1u])
        sub++;
    return oct * HIST_SUB + sub;
}

uint64_t hist_upper_edge(uint32_t bucket)
{
    uint32_t oct = bucket / HIST_SUB, sub = bucket % HIST_SUB;
    uint64_t f = frac16[sub + 1u];
    return oct >= 16 ? f << (oct - 16u) : (f >> (16u - oct));
}

void hist_add(hist_t *h, uint64_t ns)
{
    h->b[hist_bucket_of(ns)]++;
    h->count++;
    h->sum += ns;
    if (ns < h->min)
        h->min = ns;
    if (ns > h->max)
        h->max = ns;
}

uint64_t hist_quantile(const hist_t *h, uint32_t q_permille)
{
    if (h->count == 0)
        return 0;
    if (q_permille > 1000u)
        q_permille = 1000u;
    /* rank = ceil(count * q / 1000), at least 1 */
    uint64_t rank = (h->count * q_permille + 999u) / 1000u;
    if (rank == 0)
        rank = 1;
    uint64_t acc = 0;
    for (uint32_t i = 0; i < HIST_BUCKETS; i++) {
        acc += h->b[i];
        if (acc >= rank) {
            uint64_t e = hist_upper_edge(i);
            return e > h->max ? h->max : e;
        }
    }
    return h->max;
}

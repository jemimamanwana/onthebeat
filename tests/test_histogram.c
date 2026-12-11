#include "../core/histogram.h"
#include "check.h"

int main(void)
{
    hist_t h;
    hist_init(&h);
    CHECK_EQ_U(hist_quantile(&h, 500), 0);

    /* buckets are monotonic and each upper edge is above its own values */
    int mono = 1, covers = 1;
    uint32_t prev = 0;
    for (uint64_t v = 1; v < (1ull << 36); v = v * 11 / 10 + 1) {
        uint32_t b = hist_bucket_of(v);
        mono &= b >= prev;
        covers &= hist_upper_edge(b) >= v;
        prev = b;
    }
    CHECK(mono);
    CHECK(covers);
    /* bucket width is at most ~9.05% (2^(1/8)) above 1 us */
    int narrow = 1;
    for (uint32_t b = 10 * HIST_SUB; b < 35 * HIST_SUB; b++)
        narrow &= hist_upper_edge(b) * 1000 <= hist_upper_edge(b - 1) * 1091 + 1000; /* +1 ns rounding */
    CHECK(narrow);
    CHECK_EQ_U(hist_bucket_of(0), hist_bucket_of(1));
    CHECK_EQ_U(hist_bucket_of(~0ull), HIST_BUCKETS - 1);

    /* 1..1000 us uniform: quantiles within one bucket (~9%) above the true value */
    for (uint64_t us = 1; us <= 1000; us++)
        hist_add(&h, us * 1000);
    CHECK_EQ_U(h.count, 1000);
    CHECK_EQ_U(h.min, 1000);
    CHECK_EQ_U(h.max, 1000000);
    uint64_t p50 = hist_quantile(&h, 500), p99 = hist_quantile(&h, 990);
    CHECK(p50 >= 500000 && p50 <= 546000);
    CHECK(p99 >= 990000 && p99 <= 1000000);         /* clamped to the exact max */
    CHECK_EQ_U(hist_quantile(&h, 1000), 1000000);
    CHECK_EQ_U(hist_quantile(&h, 2000), 1000000);   /* q > 1000 is clamped */
    CHECK(hist_quantile(&h, 0) >= 1000 && hist_quantile(&h, 0) <= 1091);

    /* a single outlier shows up in max and p99.9 but not p99 */
    hist_t o;
    hist_init(&o);
    for (int i = 0; i < 999; i++)
        hist_add(&o, 5000);
    hist_add(&o, 80000000);
    CHECK(hist_quantile(&o, 990) <= 5500);
    CHECK_EQ_U(hist_quantile(&o, 1000), 80000000);
    CHECK_EQ_U(o.max, 80000000);

    CHECK_DONE("histogram");
}

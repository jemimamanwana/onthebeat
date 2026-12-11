#include <stdlib.h>
#include <string.h>

#include "../core/ring.h"
#include "check.h"

static otb_sample_t mk(uint32_t i)
{
    otb_sample_t s;
    memset(&s, 0, sizeof s);
    s.v = (int16_t)(i % 2000u);
    s.idx = i;
    s.ts_ns = 1000ull * i;
    return s;
}

int main(void)
{
    otb_ring_t *r = malloc(sizeof *r);
    if (!r)
        return 1;
    otb_ring_init(r);
    CHECK(otb_ring_valid(r));

    otb_reader_t rd;
    otb_reader_init(&rd, r);
    otb_sample_t out;
    CHECK(otb_ring_read(r, &rd, &out) == OTB_RD_EMPTY);

    /* in-order delivery */
    for (uint32_t i = 0; i < 100; i++) {
        otb_sample_t s = mk(i);
        otb_ring_push(r, &s);
    }
    int ok = 1;
    for (uint32_t i = 0; i < 100; i++)
        ok &= otb_ring_read(r, &rd, &out) == OTB_RD_OK && out.idx == i && out.ts_ns == 1000ull * i;
    CHECK(ok);
    CHECK(otb_ring_read(r, &rd, &out) == OTB_RD_EMPTY);
    CHECK_EQ_U(rd.dropped, 0);

    /* a late reader only sees new samples */
    otb_reader_t late;
    otb_reader_init(&late, r);
    otb_sample_t s100 = mk(100);
    otb_ring_push(r, &s100);
    CHECK(otb_ring_read(r, &late, &out) == OTB_RD_OK && out.idx == 100);

    /* overrun: writer laps a stalled reader; reader skips ahead, counts the loss, stays in order */
    otb_reader_t slow;
    otb_reader_init(&slow, r);
    uint32_t base = 101;
    for (uint32_t i = 0; i < 3u * OTB_RING_CAP; i++) {
        otb_sample_t s = mk(base + i);
        otb_ring_push(r, &s);
    }
    CHECK(otb_ring_read(r, &slow, &out) == OTB_RD_OK);
    CHECK(slow.dropped > 0);
    uint32_t prev = out.idx;
    int mono = 1;
    while (otb_ring_read(r, &slow, &out) == OTB_RD_OK) {
        mono &= out.idx == prev + 1u;
        prev = out.idx;
    }
    CHECK(mono);
    CHECK_EQ_U(prev, base + 3u * OTB_RING_CAP - 1u);
    CHECK_EQ_U(slow.dropped + (OTB_RING_CAP / 2u), 3u * OTB_RING_CAP);

    /* a ring with a bad header is rejected */
    r->magic = 0;
    CHECK(!otb_ring_valid(r));
    CHECK(!otb_ring_valid(NULL));

    free(r);
    CHECK_DONE("ring");
}

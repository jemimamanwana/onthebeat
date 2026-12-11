#include "ring.h"

#include <string.h>

void otb_ring_init(otb_ring_t *r)
{
    memset(r, 0, sizeof *r);
    r->magic = OTB_RING_MAGIC;
    r->cap = OTB_RING_CAP;
    atomic_store_explicit(&r->head, 0, memory_order_release);
}

int otb_ring_valid(const otb_ring_t *r)
{
    return r != NULL && r->magic == OTB_RING_MAGIC && r->cap == OTB_RING_CAP;
}

void otb_ring_push(otb_ring_t *r, const otb_sample_t *s)
{
    uint64_t n = atomic_load_explicit(&r->head, memory_order_relaxed);
    otb_slot_t *sl = &r->slot[n & (OTB_RING_CAP - 1u)];

    atomic_store_explicit(&sl->seq, 2u * n + 1u, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    sl->s = *s;
    atomic_store_explicit(&sl->seq, 2u * n + 2u, memory_order_release);
    atomic_store_explicit(&r->head, n + 1u, memory_order_release);
}

void otb_reader_init(otb_reader_t *rd, const otb_ring_t *r)
{
    rd->next = atomic_load_explicit(&((otb_ring_t *)r)->head, memory_order_acquire);
    rd->dropped = 0;
}

otb_rd_status_t otb_ring_read(const otb_ring_t *r, otb_reader_t *rd, otb_sample_t *out)
{
    otb_ring_t *rw = (otb_ring_t *)r; /* atomics need non-const; we only load */

    /* Bounded: at most a few retries, each one moves the cursor forward. */
    for (int attempt = 0; attempt < 4; attempt++) {
        uint64_t head = atomic_load_explicit(&rw->head, memory_order_acquire);
        if (rd->next >= head)
            return OTB_RD_EMPTY;
        if (head - rd->next > OTB_RING_CAP - 1u) {
            uint64_t skip_to = head - (OTB_RING_CAP / 2u);
            rd->dropped += skip_to - rd->next;
            rd->next = skip_to;
        }
        const otb_slot_t *sl = &r->slot[rd->next & (OTB_RING_CAP - 1u)];
        uint64_t want = 2u * rd->next + 2u;
        uint64_t s1 = atomic_load_explicit(&rw->slot[rd->next & (OTB_RING_CAP - 1u)].seq, memory_order_acquire);
        if (s1 != want)
            continue; /* being rewritten or already lapped: re-evaluate */
        otb_sample_t tmp = sl->s;
        atomic_thread_fence(memory_order_acquire);
        uint64_t s2 = atomic_load_explicit(&rw->slot[rd->next & (OTB_RING_CAP - 1u)].seq, memory_order_relaxed);
        if (s2 != want)
            continue;
        *out = tmp;
        rd->next++;
        return OTB_RD_OK;
    }
    return OTB_RD_EMPTY;
}

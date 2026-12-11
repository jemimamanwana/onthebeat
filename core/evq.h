/* Fixed-size single-producer/single-consumer event queue (header-only, C11 atomics).
 *
 * The safety path pushes small fixed-size events; a low-priority reporter drains them.
 * push never blocks and never allocates: if the queue is full the event is dropped and
 * counted, because reporting must never delay the safety path.
 */
#ifndef OTB_EVQ_H
#define OTB_EVQ_H

#include <stdatomic.h>
#include <stdint.h>

#define EVQ_CAP 1024u   /* power of two */

enum {
    EV_BEAT = 1,   /* idx = R estimate, a = cross idx, b = detect idx, v = hr_x10 */
    EV_TRUTH,      /* idx = annotated R, a = symbol */
    EV_SHOCK,      /* idx = R estimate, v = edge - R estimate (us) */
    EV_SKIP,       /* idx = R estimate, v = late by (us) */
    EV_VERDICT,    /* a = verdict, idx = true R idx (0 if none), v = delay (us) */
    EV_ALARM,      /* a = alarm bit, b = 1 raised / 0 cleared, idx = sample */
    EV_GATE,       /* idx = R estimate, a = sync_gate_reason_t: beat blocked by the signal gate */
};

typedef struct {
    uint32_t type;
    uint32_t idx;
    uint32_t a, b;
    int64_t  v;
} otb_event_t;

typedef struct {
    _Atomic uint32_t head, tail;
    _Atomic uint32_t dropped;
    otb_event_t      e[EVQ_CAP];
} otb_evq_t;

static inline void evq_init(otb_evq_t *q)
{
    atomic_store(&q->head, 0);
    atomic_store(&q->tail, 0);
    atomic_store(&q->dropped, 0);
}

static inline int evq_push(otb_evq_t *q, const otb_event_t *ev)
{
    uint32_t h = atomic_load_explicit(&q->head, memory_order_relaxed);
    uint32_t t = atomic_load_explicit(&q->tail, memory_order_acquire);
    if (h - t >= EVQ_CAP) {
        atomic_fetch_add_explicit(&q->dropped, 1u, memory_order_relaxed);
        return 0;
    }
    q->e[h & (EVQ_CAP - 1u)] = *ev;
    atomic_store_explicit(&q->head, h + 1u, memory_order_release);
    return 1;
}

static inline int evq_pop(otb_evq_t *q, otb_event_t *ev)
{
    uint32_t t = atomic_load_explicit(&q->tail, memory_order_relaxed);
    uint32_t h = atomic_load_explicit(&q->head, memory_order_acquire);
    if (t == h)
        return 0;
    *ev = q->e[t & (EVQ_CAP - 1u)];
    atomic_store_explicit(&q->tail, t + 1u, memory_order_release);
    return 1;
}

#endif

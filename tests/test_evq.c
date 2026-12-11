#include <stdlib.h>

#include "../core/evq.h"
#include "check.h"

int main(void)
{
    otb_evq_t *q = malloc(sizeof *q);
    if (!q)
        return 1;
    evq_init(q);
    otb_event_t e = {0}, o;
    CHECK(!evq_pop(q, &o));

    /* FIFO order */
    for (uint32_t i = 0; i < 10; i++) {
        e.type = EV_BEAT;
        e.idx = i;
        CHECK(evq_push(q, &e));
    }
    int order = 1;
    for (uint32_t i = 0; i < 10; i++)
        order &= evq_pop(q, &o) && o.idx == i && o.type == EV_BEAT;
    CHECK(order);
    CHECK(!evq_pop(q, &o));

    /* full queue drops (never blocks) and counts the drops */
    uint32_t ok = 0;
    for (uint32_t i = 0; i < EVQ_CAP + 5u; i++) {
        e.idx = i;
        ok += (uint32_t)evq_push(q, &e);
    }
    CHECK_EQ_U(ok, EVQ_CAP);
    CHECK_EQ_U(atomic_load(&q->dropped), 5);
    /* the oldest events survive, the newest were dropped */
    CHECK(evq_pop(q, &o) && o.idx == 0);
    /* space frees up after a pop, including across the index wrap */
    CHECK(evq_push(q, &e));
    uint32_t n = 0;
    while (evq_pop(q, &o))
        n++;
    CHECK_EQ_U(n, EVQ_CAP);

    free(q);
    CHECK_DONE("evq");
}

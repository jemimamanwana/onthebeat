/* Single-writer, many-reader sample ring designed to live in shared memory.
 *
 * The writer never waits: it overwrites the oldest slot. Readers keep their own
 * cursor in private memory, so a reader can map the ring PROT_READ and still work.
 * Each slot carries a sequence number (seqlock style) so a reader can detect a slot
 * that was overwritten while it was being copied.
 */
#ifndef OTB_RING_H
#define OTB_RING_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include "otb.h"

#define OTB_RING_CAP 4096u          /* power of two; ~11 s at 360 Hz */
#define OTB_RING_MAGIC 0x4F544252u  /* "OTBR" */

typedef struct {
    _Atomic uint64_t seq;           /* 2*n+1 while writing sample n, 2*n+2 when complete */
    otb_sample_t     s;
} otb_slot_t;

typedef struct {
    uint32_t         magic;
    uint32_t         cap;
    _Atomic uint64_t head;          /* number of samples ever written */
    otb_slot_t       slot[OTB_RING_CAP];
} otb_ring_t;

typedef struct {
    uint64_t next;                  /* next sample number to read */
    uint64_t dropped;               /* samples lost to overrun */
} otb_reader_t;

typedef enum { OTB_RD_OK = 0, OTB_RD_EMPTY = 1 } otb_rd_status_t;

void   otb_ring_init(otb_ring_t *r);
int    otb_ring_valid(const otb_ring_t *r);
void   otb_ring_push(otb_ring_t *r, const otb_sample_t *s);

/* Start reading at the current head (only new samples). */
void   otb_reader_init(otb_reader_t *rd, const otb_ring_t *r);
/* Copy the next sample. Skips ahead (counting drops) if the writer lapped us. */
otb_rd_status_t otb_ring_read(const otb_ring_t *r, otb_reader_t *rd, otb_sample_t *out);

#endif

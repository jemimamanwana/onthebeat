/* ai_analyst: advisory beat classifier (priority 10). Allowed to crash, hang or leak.
 *
 * Maps the sample ring and the state PROT_READ: it cannot write anything the safety path
 * reads. Its own output goes to /otb_ai. It runs its own copy of the R detector, waits for
 * 128 samples after each beat, and classifies the 256-sample window with the 1D CNN
 * (core/cnn.c, AAMI N/S/V/F/Q). Every 100 ms the main loop sends a heartbeat pulse to the
 * supervisor; if the loop stops (hang), the heartbeat stops and the supervisor kills it.
 * The supervisor also caps its address space (prlimit RLIMIT_AS) so a leak ends in a
 * failed allocation, not in memory pressure on the safety path.
 *
 * Faults, requested through /dev/beat/ctl (state->ai_chaos, acted on when ai_chaos_seq
 * changes after this instance started): crash (SIGSEGV), hang (spin), leak (allocate until
 * the limit, then abort).
 */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

#include "../../core/cnn.h"
#include "../../core/rdetect.h"
#include "common.h"

#define HISTLEN 2048u

static void chaos(otb_ai_t *ai, uint32_t what, int sup)
{
    switch (what) {
    case AI_CRASH:
        otb_log(OTB_WARN, "fault: crash (SIGSEGV)");
        *(volatile int *)0 = 1;
        break;
    case AI_HANG:
        otb_log(OTB_WARN, "fault: hang (spinning, no more heartbeats)");
        for (;;)
            ;
    case AI_LEAK:
        otb_log(OTB_WARN, "fault: leak (allocating until RLIMIT_AS)");
        for (uint32_t k = 0;; k++) {
            /* still alive while leaking: keep the heartbeat so the address-space limit,
             * not the watchdog, is what stops it */
            if (sup != -1 && k % 16u == 0)
                MsgSendPulse(sup, PRIO_AI, OTB_PC_HEARTBEAT, getpid());
            char *p = malloc(1u << 20);
            if (!p) {
                otb_log(OTB_WARN, "allocation failed after %llu MiB: aborting",
                        (unsigned long long)(atomic_load(&ai->leaked_bytes) >> 20));
                abort();
            }
            memset(p, 0xA5, 1u << 20);   /* touch it so it is really committed */
            atomic_fetch_add(&ai->leaked_bytes, 1u << 20);
            struct timespec ts = { 0, 5000000 };
            nanosleep(&ts, NULL);
        }
    default:
        break;
    }
}

int main(void)
{
    otb_log_init("ai_analyst");
    const otb_ring_t *ring = otb_shm_map(OTB_SHM_RING, sizeof(otb_ring_t), 0, 0);
    const otb_state_t *st = otb_shm_map(OTB_SHM_STATE, sizeof(otb_state_t), 0, 0);
    otb_ai_t *ai = otb_shm_map(OTB_SHM_AI, sizeof(otb_ai_t), 0, 1);
    if (!ring || !st || !ai || !otb_ring_valid(ring) || st->magic != OTB_STATE_MAGIC) {
        otb_log(OTB_ERR, "shared memory not initialised (start through supervisor)");
        return 1;
    }
    ai->magic = OTB_AI_MAGIC;
    atomic_store(&ai->pid, getpid());
    atomic_store(&ai->leaked_bytes, 0);

    int sup = name_open(OTB_NAME_SUPERVISOR, 0);
    if (sup == -1)
        otb_log(OTB_WARN, "name_open %s: %s (no heartbeat)", OTB_NAME_SUPERVISOR, strerror(errno));

    uint32_t seen_chaos = atomic_load(&st->ai_chaos_seq);
    otb_reader_t rd;
    otb_reader_init(&rd, ring);
    rdetect_t det;
    rdetect_init(&det);
    static int16_t hist[HISTLEN];
    static cnn_ws_t ws;
    uint32_t pending[64], npend = 0, latest = 0;
    uint32_t epoch = atomic_load(&st->epoch);
    int have_base = 0;
    uint32_t base = 0;       /* stream index of the detector's sample 0 (see syncd.c) */
    uint64_t next_hb = 0;
    otb_log(OTB_INFO, "ready (pid %d)", getpid());

    for (;;) {
        uint64_t now = otb_now_ns();
        if (now >= next_hb) {
            if (sup != -1 && MsgSendPulse(sup, PRIO_AI, OTB_PC_HEARTBEAT, getpid()) == -1)
                otb_log(OTB_WARN, "heartbeat: %s", strerror(errno));
            next_hb = now + 100000000ull;
        }
        uint32_t cs = atomic_load(&st->ai_chaos_seq);
        if (cs != seen_chaos) {
            seen_chaos = cs;
            chaos(ai, atomic_load(&st->ai_chaos), sup);
        }
        if (atomic_load(&st->epoch) != epoch) {
            epoch = atomic_load(&st->epoch);
            rdetect_init(&det);
            otb_reader_init(&rd, ring);
            npend = 0;
            have_base = 0;
        }

        otb_sample_t s;
        while (otb_ring_read(ring, &rd, &s) == OTB_RD_OK) {
            if (!have_base) {
                base = s.idx;
                have_base = 1;
            }
            hist[s.idx % HISTLEN] = s.v;
            latest = s.idx;
            rdetect_beat_t b;
            if (rdetect_step(&det, s.v, &b) && npend < 64)
                pending[npend++] = base + b.n_peak;
        }
        uint32_t keep = 0;
        for (uint32_t i = 0; i < npend; i++) {
            uint32_t r = pending[i];
            if (r < 128u || latest - r > HISTLEN - 300u)
                continue;                   /* too early in the stream, or too old: drop */
            if (r + 128u > latest) {
                pending[keep++] = r;
                continue;
            }
            int16_t w[CNN_IN];
            for (uint32_t k = 0; k < CNN_IN; k++)
                w[k] = hist[(r - 128u + k) % HISTLEN];
            float in[CNN_IN], lg[CNN_CLASSES];
            cnn_prepare(w, in);
            int c = cnn_forward(&ws, in, lg);
            uint32_t h = atomic_load(&ai->log_head);
            ai->log[h % OTB_AI_LOG].idx = r;
            ai->log[h % OTB_AI_LOG].cls = c;
            atomic_store(&ai->log_head, h + 1u);
            atomic_fetch_add(&ai->class_count[c], 1u);
            atomic_fetch_add(&ai->classified, 1u);
        }
        npend = keep;

        struct timespec ts = { 0, 20000000 };   /* 20 ms: the AI is not on a deadline */
        nanosleep(&ts, NULL);
    }
}

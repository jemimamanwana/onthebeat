/* therapyd for the benchmark: the "shock output" owned by a separate driver process.
 *
 * The timing thread does not drive the shock line itself. It asks a driver process to do
 * it, and the shock happens when the driver actually acts. The driver runs at the
 * operating system's default priority (QNX: round-robin 10; Linux: SCHED_OTHER), as an
 * ordinary driver or daemon would.
 *
 *   TH_PI      QNX: MsgSend() to a normal channel. The receiving thread runs at the
 *              sender's priority (priority inheritance), so the driver acts at 62.
 *   TH_FIXED   QNX: the same, but the channel is created with _NTO_CHF_FIXED_PRIORITY:
 *              the driver stays at 10, below the priority-40 load.
 *   TH_SOCKET  Linux port (kept for portability; no results are published, per the
 *              organisers' licence guidance): a request over a Unix socket to a daemon.
 *
 * The sender waits for the reply only until its deadline (end of the shock window). Each
 * request carries that deadline. By default the driver acts on every request it receives,
 * however late (the hazard, as measured first); the caller judges each act at the time it
 * really happened, so a stale request shows up as a late or vulnerable-window shock, as it
 * would on hardware. With the deadline check on (otb_sync -K) the driver refuses any
 * request already past its deadline: "stale, refused".
 */
#ifndef OTB_THERAPY_H
#define OTB_THERAPY_H

#include <stdint.h>

typedef enum { TH_NONE = 0, TH_PI, TH_FIXED, TH_SOCKET } th_mode_t;

typedef struct {
    uint32_t seq;          /* request number, from 1 */
    uint64_t r_est_ns;     /* the detector's R estimate the shock was for */
    uint64_t act_ns;       /* when the driver acted (CLOCK_MONOTONIC) */
} th_act_t;

int         th_mode_parse(const char *s, th_mode_t *m);
const char *th_mode_name(th_mode_t m);
const char *th_driver_policy(void);   /* how the driver is scheduled, for the results */

/* Create the shared log, spawn the driver (same executable, `self`), connect to it. Call
 * before raising the caller's own priority. Returns 0 or -1 (message on stderr). */
int  th_start(th_mode_t m, const char *self, int check_deadline);
/* Ask the driver to shock for the beat at r_est_ns; wait for its reply until deadline_ns.
 * Returns 1 = replied in time, 0 = no reply by the deadline, -1 = could not send. */
int  th_fire(uint32_t seq, uint64_t r_est_ns, uint64_t deadline_ns);
/* The driver's acts, in the order it performed them. */
int  th_peek(th_act_t *a);            /* 1 if one is available */
void th_pop(void);
uint32_t th_acted(void);              /* acts logged so far */
uint32_t th_refused(void);            /* requests refused as past their deadline (-K) */
/* After the run: give the driver up to wait_ms to act on what it still holds, then stop it. */
void th_stop(uint32_t wait_ms);

/* Entry point of the driver process: otb_sync --therapyd MODE SHM [FD] */
int  th_driver_main(int argc, char **argv);

#endif

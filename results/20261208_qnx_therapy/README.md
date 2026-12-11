# therapyd on QNX: priority inheritance on vs off (8 Dec 2026)

Record 201 (atrial fibrillation), 300 s, `otb_sync -p fifo -H 4 -T pi|fixed`: the timing
thread at SCHED_FIFO 62, four SCHED_FIFO 40 hog threads (one per vCPU), and the shock
driven by a separate process at SCHED_RR 10 (the QNX default) reached with `MsgSend()`.
Each request waits for the reply only until the end of the 60 ms window
(`TimerTimeout(_NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY)`).

QNX SDP 8.0 in a QEMU/KVM guest on WSL2: a virtual machine, not hardware. Following the
organisers' guidance on the QNX licence, these files hold counts, pass/fail and the time
from the true R wave to our shock only: no timing of QNX itself.

| channel | beats | on the beat | late | danger window | no shock | time from R to shock, p50 / max |
|---|---:|---:|---:|---:|---:|---|
| plain (`ChannelCreate(0)`, inheritance) | 439 | 438 (99.77%) | 0 | 0 | 1 missed (detector) | 3.5 / 8.5 ms |
| `_NTO_CHF_FIXED_PRIORITY` (no inheritance) | 439 | 0 | 0 | 0 | 439 | - |

With inheritance off the first shock request never completed while the load ran: therapyd
at priority 10 never got a CPU, and syncd (priority 62) stayed blocked in that one
`MsgSend()` until the hogs hit their safety stop after the run, even though the request
carried a 60 ms timeout. It saw 9 of the 439 beats (the ring overran: 105,046 samples
lost), fired nothing, and the driver never acted. No shock was late or in the danger
window: none was delivered at all. That is the inversion: the highest-priority process
waited on the lowest.

`tools/qnx_timeout_probe.c` isolates the timeout behaviour (same guest): with a hog owning
the CPU of a receive-blocked priority-10 thread on a fixed-priority channel, a short
`TimerTimeout()` on the `MsgSend()` did not release the sender until the hog stopped; on a
plain channel the receiver was boosted, ran and the call completed. We report this as
observed; we have not found it documented. DECISIONS D14.

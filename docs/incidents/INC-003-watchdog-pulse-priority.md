# INC-003: Supervisor watchdog ran at the AI's priority and could not kill a hung AI under load

| | |
|---|---|
| **ID** | INC-003 |
| **Date found** | 8 Dec 2026 |
| **Severity** | S3 Moderate (see the [scale](README.md#severity-scale)) |
| **Component** | `targets/qnx/supervisor.c` (watchdog of the advisory AI process) |
| **Status** | Fixed: the watchdog tick in `targets/qnx/supervisor.c` `main()`. Write-up: README, *Lesson: a pulse sets the receiver's priority*; DECISIONS D12 |

## How it was found

Fault injection under load, on the first run of `image/demo.sh`: 3 real-time hog threads at
priority 40 on 3 of the 4 CPUs, then "hang the AI". The supervisor is meant to kill an AI
whose heartbeat has been silent for 300 ms (a design limit). It did not kill it until the
hogs were switched off. Earlier fault tests ran without load (`image/target/p5_check.sh`)
and earlier load tests ran without the fault, and both had passed.

## What happened

1. On QNX a thread that receives a message or pulse runs at the **sender's** priority unless
   its channel has `_NTO_CHF_FIXED_PRIORITY`. The supervisor's channel came from
   `name_attach()`, which takes no channel flags.
2. The AI sends its heartbeat pulse at its own priority, 10. After each heartbeat the
   supervisor's main thread (normally 63) was running at 10.
3. The watchdog's 20 ms tick was a `TimerTimeout()` on `MsgReceive()`. A timeout wakes the
   thread at the priority it already has: 10.
4. The hung AI spun at FIFO priority 10 on the only CPU the hogs had left free. The
   supervisor, now also at 10, queued behind it and could not run until the load stopped.

The safety paths were not affected: they run at 50 to 62, above both. Every beat in the run
was shocked on the beat. SSH to the guest was unusable while the AI spun.

## Potential patient impact (had this been a real device)

No direct impact on therapy or alarms, which are isolated from the AI by priority and by
process boundaries; that isolation worked. The impact is the loss of a supporting safety
mechanism: a hung advisory process stays hung and holds a CPU while the device is under
load, which is exactly when the CPU is scarce. On a real device it would also have hidden
the advisory display's failure from the clinician for as long as the load lasted.

## Root cause

The watchdog accepted messages from the process it watches and let those messages set its
priority. The priority-inheritance rule is documented QNX behaviour; the design did not
account for it on this channel, and the tick mechanism (a receive timeout) cannot restore
priority.

## Fix

The fix, in `targets/qnx/supervisor.c` `main()`: the tick is
a periodic `timer_create()` pulse built with `SIGEV_PULSE_INIT` at `PRIO_SUPERVISOR` (63),
every 20 ms. Each tick pulse puts the main thread back at 63, whatever the last heartbeat
did to it. Not chosen: sending the heartbeat at 63 (the advisory process would then control
the supervisor's priority). Design record: [DECISIONS D12](../DECISIONS.md).

## How the fix was verified

Same scenario on QNX 8.0 in QEMU (3 hogs at priority 40, hang the AI): the AI was killed
within its heartbeat limit and restarted, with the load still on, and every beat in the run
was again shocked on the beat. The measured figures are in DECISIONS D12 and the README,
labelled as VM timing. `image/demo.sh` scene 3 repeats this check on every run, and the
dashboard shows the restart and heartbeat-kill counts in the health table.

## Lesson and prevention

- A watchdog that receives messages from what it watches must not let those messages set
  its priority: drive it from a pulse at its own priority, or give its channel
  `_NTO_CHF_FIXED_PRIORITY`.
- Fault tests run **under load**. `image/demo.sh` keeps the CPUs loaded for every AI fault
  scene for this reason.
- The same pattern (a priority-10 process holding up a high-priority one) became a
  deliberate demonstration later: therapyd with priority inheritance on and off
  ([DECISIONS D14](../DECISIONS.md)).

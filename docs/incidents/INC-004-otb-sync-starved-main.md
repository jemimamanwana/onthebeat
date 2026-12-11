# INC-004: Benchmark control thread starved under full real-time load

| | |
|---|---|
| **ID** | INC-004 |
| **Date found** | 8 Dec 2026 |
| **Severity** | S4 Minor (see the [scale](README.md#severity-scale)): test tool, but it affected the validity of the benchmark |
| **Component** | `targets/posix/otb_sync.c` (the portable timing benchmark) |
| **Status** | Fixed in `targets/posix/otb_sync.c` `main()` |

## How it was found

Running the benchmark under full load on QNX 8.0 in QEMU. In the 4-hog scenario (a FIFO-40
hog thread on every CPU) the run never started its measurement and never ended: the hogs
spun until the guest was reset, and SSH and the serial console starved with them.

## What happened

`main()` created the FIFO-40 hog threads first, then the producer and consumer threads
(priorities 50 and 62), and is also the thread that ends the run. But `main()` itself ran
at normal (non-real-time) priority. With a hog on every CPU, nothing at normal priority
runs again, so `main()` never got to start the measured threads or to stop the hogs.

On QNX a FIFO thread runs until it blocks, which is the behaviour a real-time system is
supposed to have: nothing reserves CPU time for lower priorities.

## Potential patient impact (had this been a real device)

None directly: this is the benchmark harness, not device code. The risk was to the
evidence: a harness whose control thread sits below its own load only completes where a
scheduler safety net lends that thread CPU time, so its results would partly be a property
of the harness. On a device, the analogous design (a control thread below the load it
supervises) would mean losing control of the system under full load.

## Root cause

The thread responsible for ending the run had a lower priority than the load it started.
It had passed on a development host whose scheduler lends non-real-time threads a slice of
CPU time, which hid it.

## Fix

The fix, in `targets/posix/otb_sync.c`: in FIFO
mode `main()` raises itself to FIFO 41, just above the hogs, and only sleeps in
`pthread_join()`, the same pattern `targets/qnx/hog.c` already used. The measured threads
(50 and 62) are unchanged, so the measurement itself is unchanged.

## How the fix was verified

On QNX 8.0 in QEMU: a 4-hog run on 4 vCPUs ran to completion and ended normally, with
**26 of 26** beats shocked on the beat. The full 300 s QNX matrix then ran to completion
(`results/20261208_qnx_qemu`).

## Lesson and prevention

- In a real-time test, every thread that controls the run (starts it, stops it, watches it)
  must be above the load it creates, and must block rather than poll.
- Passing on one machine is not evidence for another. Scheduler safety nets can hide a
  design error; benchmarks now name the scheduler settings they ran with.

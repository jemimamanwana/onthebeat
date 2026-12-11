# Kernel trace: therapyd's priority around each FIRE message (9 Dec 2026)

QNX 8.0 `tracelogger` traces of the live system, to show priority inheritance in the kernel's
own events rather than in our counters. QNX SDP 8.0 in a QEMU/KVM guest with 4 vCPUs on WSL2:
a virtual machine, not hardware.

![Kernel trace: what runs on therapyd's CPU after a FIRE message](../../docs/img/inheritance-trace.svg)

Following the organisers' guidance on the QNX licence (timing of QNX itself is not
published), this folder holds the order of events and the priorities only. The raw traces
(`.kev`) and their `traceprinter` text carry the kernel's timestamps, so they are not in the
repository; the figure is drawn in event order, not to scale in time.

## Setup

The full system as `image/demo.sh` starts it (`supervisor -N -c 0xE`, record 201, Sync mode):
therapyd pinned to CPU 1 (runmask `0x2`, checked with `pidin rmasks`), the dashboard's CPU load
on (`POST /chaos/hog-on`: three SCHED_FIFO 40 hog threads, one on each of CPUs 1-3). Two traces
of 3 s each, wide mode so thread events carry priorities:

```sh
# on the target, as root
echo pi-on > /dev/beat/ctl
on -p 50f tracelogger -w -n 0 -s 3 -f /tmp/otb_pi_on.kev
on -p 50f tracelogger -w -n 0 -s 3 -f /tmp/otb_pi_off.kev &
sleep 0.5; echo pi-off > /dev/beat/ctl; wait      # inheritance switched off inside the trace
echo pi-on > /dev/beat/ctl
# on the host
traceprinter -f otb_pi_on.kev > otb_pi_on.txt     # likewise for off
python3 tools/trace_inheritance.py on=otb_pi_on.txt off=otb_pi_off.txt \
    --json summary.json --svg docs/img/inheritance-trace.svg
```

`tracelogger` runs at priority 50, above the load. At its default priority 10, its per-CPU
threads sat READY behind the priority-40 hogs and the first trace never finished: the tracer
starved exactly like an un-boosted therapyd. At 50 it stays below syncd (62) and changes
nothing for therapyd's fixed-priority thread (10, still below the load).

## What the trace shows

Output of `tools/trace_inheritance.py` ([extraction.txt](extraction.txt), [summary.json](summary.json)):

| trace | FIRE from | therapyd thread made READY at | then runs? | runs at | preempted | reply to syncd | CPU 1 from the send on |
|---|---|---|---|---|---|---|---|
| inheritance on | syncd, 62, CPU 0 | thread 1, **priority 62** | yes, CPU 1 | **62** | hog (40) | yes | hog (40) → therapyd (62) → syncd (62) → hog (40) |
| inheritance on | syncd, 62, CPU 0 | thread 1, **priority 62** | yes, CPU 1 | **62** | hog (40) | yes | hog (40) → therapyd (62) → syncd (62) → hog (40) |
| off (sent before the switch) | syncd, 62, CPU 0 | thread 1, priority 62 | yes, CPU 1 | 62 | hog (40) | yes | hog (40) → therapyd (62) → syncd (62) → hog (40) |
| **off (after the switch)** | syncd, 62, CPU 0 | thread 2, **priority 10** | **never**, to the end of the trace | – | – | **no** | hog (40) only |

- **Inheritance on:** each FIRE message makes therapyd READY *at syncd's priority* (62), so the
  next thread to run on its CPU is therapyd, preempting the priority-40 load; it fires and
  replies. syncd then runs briefly on CPU 1 to take the reply (it may run on any CPU) before
  the hog resumes.
- **Inheritance off:** the FIRE message to the `_NTO_CHF_FIXED_PRIORITY` channel makes therapyd's
  second thread READY *at its own priority* (10). Below the load, it never runs: only the hog
  runs on CPU 1 for the rest of the trace, and syncd never gets a reply in it. This is the
  blocked request of the 300 s benchmark ([results](../20261208_qnx_therapy/README.md)), seen
  in the kernel.
- Only two FIRE messages fell in the 3 s "on" trace: record 201 was in a slow stretch at that
  point (the guardian raised BRADY alarms in the same minutes).

**One thing we did not expect.** After replying, therapyd's thread 1 goes back to RECEIVE
*still at priority 62*. In both traces it never shows priority 10, and `pidin` shows it at 62
between messages. So "it drops back to 10 when it replies", which the codelab used to say, is
not what the kernel shows: it keeps the last priority it inherited while it waits. A blocked
thread uses no CPU, so this changes no result above, and each message makes it READY at the
sender's priority again. We report it as observed; we have not looked for where the QNX docs
describe it.

## Files

- `extraction.txt`, `summary.json`: the script's report and data (event order and priorities).
- [`tools/trace_inheritance.py`](../../tools/trace_inheritance.py): the extraction and the figure.
  Run it on your own `traceprinter` output with the commands above.

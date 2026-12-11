# INC-005: Demo scene 6 reported a network-recovery time it had not measured

| | |
|---|---|
| **ID** | INC-005 |
| **Date found** | 9 Dec 2026 |
| **Severity** | S4 Minor (see the [scale](README.md#severity-scale)): evidence only, no device behaviour affected |
| **Component** | `image/demo.sh`, scene 6 (kill `io-sock`, the QNX network stack, from the serial console) |
| **Status** | Fixed in `image/demo.sh` (scene 6); README, QNX_EVIDENCE, DEMO_SCRIPT and the replay notes updated. Since 11 Dec the scene reports pass/fail only (see the last section) |

## How it was found

Reviewing the demo's output. Scene 6 printed how long after the kill the host could see
the dashboard again, and the figure was close to zero: far shorter than the network could
possibly have taken to come back, since after a new network stack starts the guest still
has to get its address again over DHCP before the host can reach it. A result that looks
too good was treated as a defect until explained.

## What happened

The scene sends the kill command over the serial console, because SSH and the dashboard
both travel over the network stack being killed. It started the host's stopwatch only after
the console helper (`tools/qnx_console.py`) returned. The helper waits for an end-of-command
marker and can return only at its timeout, long after the network is back. By then the
dashboard was already reachable, so the host "measured" the time between two moments that
both came after the recovery.

## Potential patient impact (had this been a real device)

None: the shock timer never uses the network and was unaffected (the scene's own counts
show every beat in that window shocked on the beat). The impact was on the evidence: a
recovery figure that was not a measurement had been printed in the demo's results table,
and the replay recording (`docs/replay/`) was made before the fix and shows it.

## Root cause

A host-side stopwatch around a step whose completion time the host cannot observe
precisely. The measurement point was wrong, not the system.

## Fix

The fix, in `image/demo.sh` scene 6: the console
command gets a short timeout; the script then waits until SSH answers **and** the
supervisor's `io-sock` restart count has gone up, and prints the supervisor's own figures,
which it times from the kernel's death notice (new network stack, address back). If the
restart count did not change, the scene says the kill did not happen instead of printing
a number.

## How the fix was verified

Re-run of `image/demo.sh` on QEMU/KVM after the fix: the `io-sock` restart count
increased by one, the supervisor's restore figures were printed, and **9 of 9** beats in
that window were shocked on the beat. The README, QNX_EVIDENCE and DEMO_SCRIPT were
updated to quote
only the supervisor's figures, and `docs/replay/README.md` notes that the recording
predates the fix (its event data is correct; only the scene's printed host timing was not).

## Later change (11 Dec 2026)

Following the organisers' guidance on the QNX licence (no timing of QNX components), scene 6
and `image/netkill_demo.sh` no longer print the network stack's restore times at all. They
report pass/fail: the supervisor's `io-sock` restart count went up, the network came back,
and how many beats in the outage were shocked on the beat. The check below, that a counter
proves the fault happened, is unchanged.

## Lesson and prevention

- Time an event where it is observed: here, in the supervisor that receives the death
  notice, not on a host behind a console helper with its own timeout.
- Every scene that reports a recovery also checks a counter that proves the fault
  happened (a restart count went up), and says so plainly when it did not.
- A figure that is better than physically plausible is a bug report, not a result.

# INC-002: Safety processes used detector-relative sample numbers as stream indices after a restart

| | |
|---|---|
| **ID** | INC-002 |
| **Date found** | 8 Dec 2026 |
| **Severity** | S2 Serious (see the [scale](README.md#severity-scale)) |
| **Component** | `targets/qnx/syncd.c` (Sync safety path), `targets/qnx/guardian.c` (Watch safety path), `targets/qnx/ai_analyst.c` |
| **Status** | Fixed in `targets/qnx/syncd.c`, `guardian.c` and `ai_analyst.c` (the `base` stream index). Open action: an automated test that restarts `syncd` and `guardian` mid-stream |

## How it was found

Code review, while wiring the lead-off gate ([INC-001](INC-001-lead-off-false-shocks.md))
into `syncd`. The gate needs the stream index of each beat's R estimate, which led to the
question of where that index came from. It had not been seen to fail at runtime: every
check so far started the safety processes before the first sample, which hides it.

## What happened

The R detector (`core/rdetect.c`) numbers samples from its own initialisation: the first
sample it is fed is sample 0. `syncd`, `guardian` and `ai_analyst` used those numbers
directly as indices into the sample stream, which `ecg_src` numbers from the start of the
record. The two agree only if the process starts before the first sample is written.

After a restart of any of these processes, or after the reader was lapped by the writer and
skipped samples, the detector's sample 0 was really stream sample N, but the code treated
it as sample 0:

- **syncd:** every R estimate was computed N samples in the past. The skip-if-late
  interlock would then see every beat as too late and **skip every shock**.
- **guardian:** beat times fed to the alarm state machine were wrong by N samples, so the
  heart rate and the asystole, brady and tachy timing would have been wrong after a restart.
- **ai_analyst:** classified the wrong 256-sample window (advisory only).

## Potential patient impact (had this been a real device)

- Sync mode: after any restart of the timing process, therapy would have been withheld on
  every beat while the device appeared to be running. The interlock fails safe (no late
  shock), so no inappropriate shock, but the patient would not receive the synchronised
  shock the clinician had armed.
- Watch mode: alarm timing would have been wrong after a restart of the monitoring
  process. A missed or delayed asystole alarm is a serious hazard.
- The trigger is the very event the architecture is designed to survive: a restart by the
  supervisor. Recovery would have looked successful in the process table.

## Root cause

An implicit assumption ("our sample 0 is the stream's sample 0") that holds on a cold
start and nowhere else, not stated in the code, and not exercised by any test, because all
tests started the consumers first.

## Fix

The fix, in `targets/qnx/syncd.c`, `guardian.c` and `ai_analyst.c`: each of the
three processes records `base`, the stream index of the first sample it feeds after every
detector initialisation, and maps detector sample numbers to stream indices as
`base + n`. The detector is re-initialised (and `base` reset) when the reader is lapped
by the writer (`rd.dropped` changes) and when `ecg_src` restarts (a new `epoch` in shared
state). Design record: [DECISIONS D9](../DECISIONS.md), last paragraph.

## How the fix was verified

- Code review of the three call sites against the ring's reader semantics.
- Target bring-up checks after the fix: `image/target/p5_check.sh` restarts `ai_analyst`
  by `kill -9`, crash, hang and leak, and each restart was recorded in `/dev/beat/health`;
  `image/demo.sh` restarts `ai_analyst` (scenes 2 and 3) and `therapyd` (scene 5) while
  `syncd` keeps shocking on the beat.
- **Not yet verified by an automated test:** no check restarts `syncd` or `guardian`
  themselves in the middle of a stream and then counts shocks on the beat. This is the
  open action on this incident.

## Lesson and prevention

- Any index that crosses a process boundary must say which clock or counter it is on.
  Process-local counters are converted at the boundary, in one place.
- "Restart and continue" is a requirement, so it needs its own test: start a consumer
  late, and restart it mid-stream, then check the same outputs as a cold start (open
  action above).

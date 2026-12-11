# INC-001: Shocks could fire on a lead-off signal with no heartbeat behind it

| | |
|---|---|
| **ID** | INC-001 |
| **Date found** | 8 Dec 2026 |
| **Severity** | S1 Catastrophic (see the [scale](README.md#severity-scale)) |
| **Component** | Sync mode safety path: R detector feeding the shock decision (`core/rdetect.c`, `core/sync.c`, `targets/qnx/syncd.c`, `targets/posix/otb_sync.c`, `otb_live.c`) |
| **Status** | Fixed: the signal-quality gate in `core/sync.c`, used by `targets/qnx/syncd.c`. Verified on the target with `image/target/gate_check.sh` |
| **Hazard** | [SAFETY_CASE.md](../SAFETY_CASE.md) H3: shock with no heartbeat behind it (SPURIOUS) |

## How it was found

Hazard analysis of the lead-off fault while building Sync mode. When an electrode comes
off, the amplifier sits on its rail, and the question was what the R detector does with a
step to the rail. A replay test through the real detector answered it: on a lead-off
episode (10 s normal, 3 s on the rail, 10 s normal) the detector reported **2 false
beats**, one on the step to the rail and one on the step back.

## What happened

Before the fix nothing between the detector and the shock decision looked at signal
quality. A detected "beat" went straight to the skip-if-late interlock, which only checks
time. So each false detection on the rail edges would have been shocked. The lead-off
alarm existed, but it needs 0.5 s of continuous saturation before it is raised, and the
detector fires on the first step within a few samples, so waiting for the alarm would
still have let the first false shock through.

## Potential patient impact (had this been a real device)

An inappropriate shock with no R wave behind it is an unsynchronised shock. It can land
in the T wave's vulnerable window and induce ventricular fibrillation ([source](https://doi.org/10.1161/CIR.0000000000001193)). Lead-off is a common
event in practice (patient movement, gel drying, a cable pulled during transport), so the
exposure would not have been rare.

## Root cause

The design treated "the detector found a beat" as sufficient evidence of a heartbeat. The
detector's adaptive thresholds react to any large slope, and a step to the rail is the
largest slope the signal can have. No control sat between signal quality and therapy.

## Fix

The fix adds a
signal-quality gate in `core/sync.c` (`sync_gate_sample`, `sync_gate_permit`), checked
before the interlock in `syncd`, `otb_sync` and `otb_live`. A beat is blocked if:

1. lead-off is active (180 saturated samples in a row, cleared after 180 good ones: the
   same 0.5 s debounce as the alarm);
2. any sample from 72 samples (200 ms) before the beat's R estimate up to now was
   saturated, which catches the first step before lead-off is declared;
3. it is one of the first 4 beats detected after lead-off clears, while the detector's
   adaptive levels recover from the rail (the lockout).

Blocked beats are counted per reason and shown in `/dev/beat/sync` and on the dashboard.
Design record: [DECISIONS D9](../DECISIONS.md).

## How the fix was verified

- **Host test** `tests/test_sync_gate.c` (runs in `make test` and in CI): the same lead-off
  episode through the real detector gives 2 false detections without the gate and
  **0 shocks allowed** with it; exactly **4 beats** locked out after the signal returns;
  shocks resume afterwards. A 50 ms glitch gives no false shock and no lockout. The gate's
  state machine is also checked on its own (32 checks in total).
- **Target** `image/target/gate_check.sh` on QNX 8.0 in QEMU: lead off for 4 s on
  record 100 gave **0 SPURIOUS** verdicts; the step to the rail was blocked as
  "saturated" before the LEAD_OFF alarm was raised, the step back as "lead-off";
  **4 beats** were locked out; shocks then resumed on the beat.
- **Benchmarks unchanged:** no MIT-BIH benchmark record reaches the rail (largest |v| is
  861 against a rail of 1000), so the gate changes no benchmark result.
- **Formal:** the "never permits during lead-off, after a saturated sample or in the
  lockout" properties are proved with CBMC, see [VERIFICATION.md](../VERIFICATION.md).

## Lesson and prevention

- A detection is not evidence of a heartbeat. Signal quality must gate therapy, as a
  separate control in front of the timing check, and it has to act on the first bad
  sample: a debounced alarm is too slow to be the gate.
- Every new input fault (lead-off, saturation, flat line) now gets a replay test through
  the real detector that counts what would have been shocked.

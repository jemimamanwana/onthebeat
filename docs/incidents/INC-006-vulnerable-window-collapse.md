# INC-006: The documented vulnerable-window model was wrong for slow rhythms

| | |
|---|---|
| **ID** | INC-006 |
| **Date found** | 9 Dec 2026 |
| **Severity** | S4 Minor (see the [scale](README.md#severity-scale)): a scoring label only; no effect on whether a shock is allowed |
| **Component** | `core/sync.c` `sync_vulnerable()` and its description in `core/sync.h` (and DECISIONS D4) |
| **Status** | Documentation corrected; code unchanged by decision (fix deferred, reasons below) |

## How it was found

By formal verification, not by testing. The CBMC proof of the verdict windows
(`proof_verdict_windows` in [`verify/sync_proofs.c`](../../verify/sync_proofs.c)) asserted
what `core/sync.h` said: the modelled vulnerable window always ends by R + 450 ms. CBMC
refuted it with a counterexample. The unit tests had checked the window at beat intervals of
400 ms, 800 ms and 2000 ms (`tests/test_sync.c`) and all passed: none of them is above
2.25 s, which is where the statement stops being true.

## What happened

`core/sync.h` and DECISIONS D4 described the model as

```
start = max(120 ms, 0.20 * RR_prev)    end = clamp(0.45 * RR_prev, 200 ms, 450 ms)
```

The code adds one more step, which the description left out: if `end` comes out before
`start`, it is raised to `start` (`if (w.end_us < w.start_us) w.end_us = w.start_us;`).
For RR_prev above 2.25 s, 0.20 × RR_prev is past 450 ms, so `start` is past the end clamp
and the window collapses to a single instant.

Counterexample: RR_prev = 2.5 s gives start = 500 ms; 0.45 × 2.5 s = 1125 ms, clamped to
450 ms, then raised to 500 ms. The "window" is [R + 500 ms, R + 500 ms].

## Potential patient impact (had this been a real device)

None on therapy. The vulnerable window is only used **after** a shock, to label it
VULNERABLE rather than LATE in the results; it never authorises or blocks a shock. Whether
a shock may fire is decided by the signal-quality gate and the skip-if-late interlock, both
proved independently of this window ([VERIFICATION.md](../VERIFICATION.md)). The ON_BEAT
window (up to R + 60 ms) is proved never to overlap the vulnerable window, which always
starts at R + 120 ms or later.

The impact is on reporting: for a rhythm slower than about 27 bpm, a very late shock would
almost always be labelled LATE instead of VULNERABLE, which understates how bad it was.
Both labels are failures (neither is ON_BEAT), so an on-the-beat count can never change;
only the split between "late" and "danger window" could, in tables that report the two
separately.

How often it can occur in our data: of 109,405 beat intervals in the 48 exported MIT-BIH
records that the tracker accepts as RR_prev (200 ms to 3 s), **66** are above 2.25 s (62 in
record 232, 2 in 207, 2 in 219). **None** are in the records used for any published shock
result (100, 201, 203, 208), so no published figure is affected.

## Root cause

The description was written from the intended formula, and the edge-case guard in the code
was not carried into it. The tests chose representative heart rates (150, 75 and 30 bpm)
and did not probe the point where the two clamps cross.

## Fix

- `core/sync.h` now states what the code does: the window ends by R + 450 ms only when
  RR_prev is at most 2.25 s; slower than that it collapses to the single instant R + start.
  DECISIONS D4 says the same. **Comment and documentation only; no code changed.**
- The proof asserts the property that does hold (the window ends by R + 450 ms *unless it
  has collapsed to its start*), and its reachability pass confirms the collapsed case is
  real. The counterexample is kept in [VERIFICATION.md](../VERIFICATION.md#counterexample-found).

## Why the code fix is deferred

1. **It cannot change whether a shock fires.** The window feeds a label, not a decision, and
   that separation is itself proved.
2. **It changes no published number.** None of the benchmark records reaches the collapse
   range, and the on-the-beat counts cannot change in any case.
3. **The right behaviour is a modelling decision, not a code tweak.** Capping `start`, or
   letting the window scale past 450 ms, are both defensible, and choosing between them
   needs a physiological reference for T-wave timing at very slow rates. The whole window is
   already an approximation (MIT-BIH has no T-wave annotations); the planned upgrade is to
   validate it against the QT database's T-wave annotations ([DECISIONS D4](../DECISIONS.md)),
   and the slow-rate case should be settled then, with that data.
4. **Changing `core/` during the feature freeze** would mean re-running the host tests, the
   proofs and the QNX benchmarks for a change with no safety effect.

## How the fix was verified

`make test` and `make verify` pass with the corrected comment (no code changed, so behaviour
is identical); `make qnx` builds without warnings.

## Lesson and prevention

- Write down every branch of a formula, including the guards. A comment that describes the
  intent rather than the code is a specification nobody is checking.
- Test at the boundaries where clamps meet (here RR = 2.25 s), not only at typical values.
  A model checker finds these crossings automatically, which is why the proofs now run on
  every push.

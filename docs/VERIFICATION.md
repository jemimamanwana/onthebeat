# Formal verification of the shock decision

> Not a medical device. This page states exactly what a bounded model checker has proved
> about the code that decides whether a shock may fire, and what it has not.

The decision logic in `core/` is checked with [CBMC](https://www.cprover.org/cbmc/), a
bounded model checker for C. CBMC compiles the real source files and turns each claim into
a logic formula; a SAT solver then either proves the claim for **every** input allowed by
the stated assumptions, or produces a concrete counterexample. It is not testing: a pass
covers all 2^64 values of a 64-bit input, not a sample of them.

```
make verify          # needs cbmc: sudo apt install cbmc
```

Result on 9 Dec 2026, CBMC 5.95.1 (Ubuntu 24.04's `cbmc` package, the one CI installs),
also run with CBMC 6.11.0; the whole run takes under 10 s:

```
PASS  proof_interlock_exact             4 claims
PASS  proof_deadline_backstop           2 claims
PASS  proof_gate_decision               8 claims
PASS  proof_gate_lockout_sequence       3 claims
PASS  proof_detector_no_double_beat     4 claims
PASS  proof_verdict_windows             5 claims
6 of 6 proofs passed
REACH ... every marked branch reachable in all 6 proofs (no vacuous passes)
glue  ... the 5 modelled lines of QNX glue are unchanged
```

The harness is [`verify/sync_proofs.c`](../verify/sync_proofs.c); the runner is
[`verify/prove.sh`](../verify/prove.sh). Nothing in `core/` was changed for the proof.

## What is proved

The sources under proof are `core/sync.c` and `core/rdetect.c`, unchanged. Besides the
claims below, every proof except the detector one also checks the whole code it reaches for
**signed and unsigned arithmetic overflow**, and every proof checks for **out-of-bounds array
access, invalid pointers, division by zero, undefined shifts and incomplete loop
unrolling**. All of those pass.

| Property | Proof | Function(s) | Inputs and bounds |
|---|---|---|---|
| **A shock is never authorised outside its window.** The skip-if-late interlock permits exactly when `r_est <= now <= r_est + limit`. It also never skips a beat that is still inside the window. | `proof_interlock_exact` | `sync_interlock_permit` | All 64-bit values of `r_est`, `now` and `limit`. **No bounds.** |
| **An accepted shock is never later than R estimate + limit, to the nanosecond, whatever delays the request.** syncd sends the request with deadline `r_est + limit_us * 1000` ns and therapyd refuses it if its clock is past the deadline when it acts; the deadline cannot wrap. | `proof_deadline_backstop` | `sync_interlock_permit` + the modelled glue (below) | `limit_us`: any `uint32_t` (its type in `otb_state_t`). `r_est` < 2^63 ns (292 years of uptime). The act time: any value. The interlock's inputs are left arbitrary, so this holds even if the interlock were bypassed. |
| **Never while lead-off is active.** | `proof_gate_decision` | `sync_gate_sample`, `sync_gate_permit` | Any gate state whose counters are in the ranges the code maintains (lockout remaining ≤ lockout length; run counters ≤ 180; flags 0/1; per-reason counters below 2^32 − 1); any new sample value; any sample and beat index, with indices that do not run backwards (no 32-bit wrap: 138 days at 360 Hz). |
| **Never within 200 ms after a saturated sample** (72 samples before the beat's R estimate, or any time after it), and a saturated sample is always recorded as the latest one, so this holds for every sample history. | `proof_gate_decision` | same | same |
| **Never while locked out**, and the full lockout is armed whenever lead-off clears; each lockout refusal uses up exactly one lockout beat; conversely a clean beat with no lockout left is permitted. | `proof_gate_decision` | same | same |
| **Exactly the lockout length is refused** after lead-off clears: from a gate in lead-off, one good sample clears it, then the first *L* beats on a clean signal are refused as LOCKOUT and beat *L* + 1 is permitted. | `proof_gate_lockout_sequence` | `sync_gate_init`, `sync_gate_sample`, `sync_gate_permit` | Any lockout length *L* from 0 to 4 (the code uses 4); any last-saturation index below 2^31; any good sample value. |
| **Never twice for the same beat.** The detector never reports two beats whose R estimates are closer than its 200 ms refractory period (72 samples), and its sample counters stay consistent after every step, so this holds for every sequence of samples. | `proof_detector_no_double_beat` | `rdetect_step` (and its static helpers) | **Any** detector state: every filter value, threshold and adaptive level is arbitrary. Only facts about the sample counters are assumed, and the proof checks that each step re-establishes them: the warm-up end is 720 samples; the sample counter does not wrap (below 2^32 − 16); a previous beat is in the past and after the warm-up; an open candidate started after the warm-up, and its peak is no earlier than its start or the previous beat. Memory checks only (see below). |
| **Verdict windows (scoring, not authorisation).** `sync_classify` says ON_BEAT exactly for `R − 40 ms <= shock <= R + limit`; the modelled vulnerable window starts at R + 120 ms or later and is well formed; an ON_BEAT shock is never in the vulnerable window. | `proof_verdict_windows` | `sync_vulnerable`, `sync_classify` | Times < 2^63 µs; RR from 200 ms to 3 s (what the tracker accepts, or its 800 ms default); limit < 120 ms (the default is 60). |

**How "never twice for the same beat" follows.** `syncd` makes exactly one shock decision
each time `rdetect_step()` returns a beat (read from `targets/qnx/syncd.c`, not proved), and
the proof shows two reported beats are always at least 200 ms apart. A second shock in one
cardiac cycle would additionally be scored SPURIOUS by the tracker.

### The modelled glue

Proof 2 needs three lines from the QNX processes, which CBMC cannot compile against the QNX
headers, so the harness restates them:

| File | Line the proof models |
|---|---|
| `targets/qnx/syncd.c` | `if (sync_interlock_permit(r_est / 1000u, before / 1000u, limit_us))` |
| `targets/qnx/syncd.c` | `th_fire(ch, seq, r_est, r_est + limit_us * 1000u, &edge)` (the deadline) |
| `targets/qnx/syncd.c`, `common.h` | `const uint64_t limit_us = st->limit_us;` with `uint32_t limit_us;` in the state |
| `targets/qnx/therapyd.c` | `uint32_t stale = t > req.deadline_ns;` |

[`verify/check_glue.sh`](../verify/check_glue.sh) runs as part of `make verify` and fails if
any of these lines changes, so the model cannot drift from the shipped code without the
proof failing.

### Evidence that the proofs can fail

Two guards against a proof that passes for the wrong reason:

- **No vacuous passes.** Contradictory assumptions would make any claim "pass". Each proof
  marks the branches that matter (`REACH(...)`: the interlock permits, therapyd accepts and
  refuses, the gate permits, lead-off clears, a lockout refusal, a full 4-beat lockout, a
  second detector beat, the collapsed window below). `make verify` runs a second pass in
  which every marker is an assertion that must fail, that is, the branch must be reachable
  under the proof's assumptions. All 9 markers are reachable.
- **Mutations are caught.** Each of these deliberate bugs, applied to a scratch copy of
  `core/` (never to the real files), makes the named proof fail with a counterexample.
  `make mutate` ([`verify/mutate.sh`](../verify/mutate.sh)) applies them one at a time and
  checks; CI runs it on every push:

| Mutation | Caught by |
|---|---|
| interlock permits up to `limit + 1` | `proof_interlock_exact`: "never permits after R estimate + limit" |
| gate ignores lead-off | `proof_gate_decision`: "never permits while lead-off is active" |
| saturation window off by one (`>` for `>=`) | `proof_gate_decision`: "never permits within 200 ms after a saturated sample" |
| lockout not armed when lead-off clears | `proof_gate_lockout_sequence`: "the first lockout_beats beats are refused" |
| lockout counter allowed to go below zero | unsigned-overflow check in `sync_gate_permit` |
| detector refractory check removed | `proof_detector_no_double_beat`: "never a second beat within 200 ms" |

## Counterexample found

CBMC refuted one statement in the documentation of the scoring model. `core/sync.h`
said the vulnerable window is

```
start = max(120 ms, 0.20 * RR_prev)    end = clamp(0.45 * RR_prev, 200 ms, 450 ms)
```

which implies the window always ends by R + 450 ms. **It does not.** For RR_prev above
2.25 s, `start` is above 450 ms, and `sync_vulnerable()` then raises `end` to `start`
(`if (w.end_us < w.start_us) w.end_us = w.start_us;`). Counterexample: RR_prev = 2.5 s gives
start = 500 ms, 0.45 × RR = 1125 ms clamped to 450 ms, then end raised to 500 ms: the window
collapses to the single instant R + 500 ms.

**Effect:** scoring only. The window is used to label a shock VULNERABLE rather than LATE
after the fact; it never authorises or blocks a shock. For rhythms slower than about
27 bpm (RR over 2.25 s), a very late shock would almost always be labelled LATE, not
VULNERABLE. The authorisation proofs above are unaffected, and so is the ON_BEAT window:
with the 60 ms limit, ON_BEAT shocks are always well before any vulnerable window.

**Status:** the comment in `core/sync.h` (and DECISIONS D4) now states what the code does;
the code is unchanged. The proof asserts the property that does hold (the window ends by
450 ms *unless it has collapsed to its start*), and the `REACH` pass confirms the collapsed
case is real. Logged as [INC-006](incidents/INC-006-vulnerable-window-collapse.md), with how
often it can occur in MIT-BIH (66 of 109,405 beat intervals, none in a benchmark record)
and why the code fix is deferred.

## What is NOT proved

- **The detector's R estimate.** Every timing claim is relative to the detector's own
  estimate of the R peak. How close that estimate is to the true R wave is an algorithm
  property, measured on MIT-BIH and reported separately ([DECISIONS D6 and D7](DECISIONS.md)),
  not proved. Nor is it proved that the detector finds every beat, or that every beat it
  reports is real (the gate's job on a saturated signal is proved; noise that does not
  reach the rail is not covered).
- **The detector's arithmetic.** The detector proof leaves all filter values arbitrary,
  and with arbitrary 32-bit values its sums can overflow (for example `lp_sum` near
  2^31). Those are values no real signal produces (the code bounds `|lp_sum|` by
  6 × 32768 in a comment), but absence of overflow in `rdetect.c` for real inputs is **not
  proved**; that proof runs with memory checks only. Its claim is about the sample counters,
  and it holds for any filter values, including wrapped ones.
- **OS scheduling and timing.** Nothing here says *when* the check runs or how long the act
  takes. ε (check to edge) and the time to shock are measured on the target, not proved.
  The deadline proof is exactly what makes a late act harmless (it is refused), but it does
  not prove the act happens at all: a refused request means a skipped beat.
- **The rest of the QNX glue.** Only the five lines above are modelled. Message passing,
  shared memory, the event log, restarts, priority inheritance and the clocks themselves
  (`ClockCycles()`, `CLOCK_MONOTONIC` being monotonic and shared) are assumed, not proved.
  That `syncd` asks for one decision per reported beat is read from the code, not proved.
- **Concurrency.** Each proof is single-threaded. therapyd's two receiving threads and the
  lock-free shared-memory protocols are not model-checked.
- **The compiler, the C library, the QNX kernel and the hardware.** CBMC checks the C
  source against the C standard's semantics; the binary that `qcc` produces is not checked,
  and neither is the processor.
- **Beyond the stated bounds.** For example: uptimes over 292 years (the deadline could
  wrap), a sample counter that has wrapped (after 138 days of continuous running at 360 Hz),
  or a lockout longer than 4 beats in the sequence proof (the decision proof covers any
  length).
- **The scoring tracker** (`sync_on_shock`, `sync_on_r`, `sync_poll`) is not proved; it
  judges shocks after the fact and decides nothing.

## How to reproduce

```
sudo apt install cbmc          # Ubuntu 24.04: CBMC 5.95.1
make verify                    # or: bash verify/prove.sh
CBMC=/path/to/cbmc make verify # a cbmc that is not on PATH (CBMC 6.x also works)
```

To see a counterexample trace for one proof:

```
cbmc verify/sync_proofs.c core/sync.c core/rdetect.c --function proof_gate_decision \
     --bounds-check --pointer-check --signed-overflow-check --unsigned-overflow-check --trace
```

`make verify` runs in CI on every push (the `verify` job in
[`.github/workflows/test.yml`](../.github/workflows/test.yml)), on Ubuntu 24.04 with the apt
package.

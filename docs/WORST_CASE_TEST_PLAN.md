# Worst-case timing test plan (QNX 8.0)

The claim we want to be able to defend in front of a safety reviewer is not "QNX is fast
on average". It is:

> **No synchronized shock ever fires later than the sync window plus ε after the
> detector's R estimate, where ε is the check-to-edge time of the safety path; ε is bounded by design, and therapyd's
> deadline check refuses any act past the window; and nothing the AI process does (crash, hang, leak, CPU burn) changes
> that or the alarm latencies.**

This plan describes how we produce evidence for that claim, and how we report it honestly.

> **Licence guidance (11 Dec 2026).** The organisers' answer on the QNX licence (section
> 4.6(i)): counts, pass/fail and timing of our own application may be published; timing of
> QNX itself and comparisons with other OSes may not. The plan below still measures what it
> lists, to find faults, but only counts, pass/fail and our own software's timings are
> published. ε is held to its bound by design and by therapyd's deadline check (proved with
> CBMC), and only pass/fail against it is reported.

## 1. Why the bound has this shape

A shock's lateness has two parts.

| Part | What sets it | How it is bounded |
|---|---|---|
| Detector delay (R peak → decision) | the ECG signal and `core/rdetect.c` | Deterministic function of the input; measured over all MIT-BIH beats (`make eval-ds2`). Not bounded for arbitrary signals (a low-amplitude beat can cross the threshold late), which is exactly why the interlock exists. |
| OS delay (decision → shock edge) | scheduling, timers, interference | Bounded by the interlock (skip if late) and by therapyd's deadline check (refuse if late); the priorities make it rare. |

The **skip-if-late interlock** (`sync_interlock_permit`, called immediately before the
edge) turns an unbounded detector delay into a skipped beat instead of a late shock. After
the check, the only remaining exposure is the time from the check to the edge (ε). On the
safety path ε is a few instructions at the highest application priority with no blocking
call in between, so it is short and its maximum is measurable. Any shock whose
re-timestamped edge lands past the window is counted as an **escape**; the target is zero.

The interlock uses the detector's own R estimate, so the bound is stated against that
estimate. An **escape** is an edge more than the window after the estimate: that is the
OS term, and the target is zero. The estimate can itself be later than the true R; that is
the algorithm term, and the OS cannot fix it. With zero scheduling delay it makes 4 of
49,517 held-out DS2 beats (0.008%) late against the true R (DECISIONS D7). Both are
reported: escapes (vs the estimate) and LATE / VULNERABLE verdicts (vs the true R).

## 2. What is measured

Per run, from `otb_sync` (portable) and from the QNX-native `syncd`/`guardian`/`vitalsd`:

Published:

- time to shock (true R → edge) for delivered shocks; % of true beats shocked within the window
- interlock skips, **escapes** (must be 0), spurious and missed shocks, stale requests refused
- Watch mode: asystole alarm raised (pass/fail), AI restarted within 100 ms (pass/fail)

Measured on the target for diagnosis only, not published (timing of QNX itself): timer
wake latency, sample age at use, ε (check → edge), how long a message send blocked. Every
maximum is stored with its timestamp so it can be matched to a kernel trace.

## 3. Load and fault matrix

All runs use AF record 201 and sinus record 100 on loop. Loads run at a priority between
the AI (10) and the safety path (≥ 50), i.e. above everything a real product would run
there.

| ID | Load | Faults | Duration (QEMU) |
|----|------|--------|-----------------|
| B0 | none | none | 1 h |
| C1 | CPU hog, one thread per core, prio 40 | none | 1 h |
| M1 | AI leaks until `RLIMIT_AS`, restarts, repeats | leak every 10 s | 1 h |
| A1 | none | AI crash / hang / leak, one every 10 s | 1 h |
| I1 | gateway SSE clients + HTTP flood from host | none | 1 h |
| X1 | C1 + I1 | A1 faults | **8 h overnight soak** |
| X2 | as X1, `hog` raised to prio 55 (above the producer, below syncd/guardian) | A1 faults | 1 h, expected to show where the design's boundary is |

X2 is deliberately adversarial: it shows what happens when a misconfigured process outranks
part of the pipeline, and that the interlock turns the damage into skipped beats, not late
shocks.

## 4. Capturing the worst case

- Run QNX kernel event tracing (`tracelogger` in ring mode) during X1. When a run sets a
  new maximum for ε or sample age, the safety path records the timestamp; we stop the
  trace a few seconds later and decode it with `traceprinter` to see what ran at that
  moment, and publish the order of events, not their times. (Check option names against
  the SDP 8.0 docs before scripting this.)
- Log every maximum and every escape with `slog2`.

## 5. Pass criteria

- Escapes: **0** across all runs.
- Asystole alarm: raised every time 4.000 s pass without a beat, with and without load
  (pass/fail; QEMU results are labelled as such). guardian's own latency is measured for
  diagnosis and not published.
- AI restart after crash: supervisor-measured, pass if the new AI's first heartbeat comes
  within 100 ms.
- Fault isolation: with the A1/M1 faults, the counts (escapes, skips, late shocks) match B0
  and the alarms are still raised. Pass/fail, published as such.
- No drift: in the 8-hour X1 run, hour 8's counts match hour 1's.

## 6. Other operating systems

Not compared. `bench/run_bench.sh` is the Linux port of the benchmark harness, kept for
portability. No results are published, per the organisers' licence guidance.

## 7. Reporting rules

- Every table states the environment: QEMU accelerator (TCG or KVM/WHPX), host CPU, vCPUs,
  whether it ran inside WSL2. **A VM is not hardware**; numbers from a VM are labelled as
  such everywhere they appear.
- Numbers come from `results/*.json` produced by `bench/`; the README links the raw files.
- If a Raspberry Pi 5 becomes available, the same matrix (B0, C1, X1 shortened to 2 h)
  runs on it and is reported separately as hardware numbers.

## 8. Certification framing (careful wording)

On the Beat is a research demo, not a device and not certified. The pitch is that its
architecture is the kind a certification argument can be built on: a bounded safety path,
an interlock that fails safe (skip, never late), and OS-enforced isolation of the
non-deterministic AI. QNX sells safety-certified variants of its OS; before the
submission names any specific standard or certificate, cite QNX's own published page for
it. The QNX SDP 8.0 used here is the non-commercial QNX Everywhere
edition.

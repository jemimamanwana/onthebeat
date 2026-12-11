# Incident reports

> Not a medical device. These are the real defects we found while building On the Beat,
> written the way a medical-device team would log them, so that the reasoning about
> patient impact is explicit even for a demo system that never delivers a shock.

Every report states how the defect was found, what it would have meant on a real device,
the root cause, the fix (and the file it is in), how the fix was verified, and what we changed so
the same class of defect is caught earlier. Facts and counts come from the repository
development history and test output. No timing figures from the QNX guest are quoted here; those live
in the results folders with their environment labels.

| ID | Title | Found | Severity | Status |
|---|---|---|---|---|
| [INC-001](INC-001-lead-off-false-shocks.md) | Shocks could fire on a lead-off signal with no heartbeat behind it | 8 Dec 2026 | **S1** | Fixed, verified on host and target |
| [INC-002](INC-002-restart-stream-index.md) | Safety processes used detector-relative sample numbers as stream indices after a restart | 8 Dec 2026 | **S2** | Fixed; restart test is an open action |
| [INC-003](INC-003-watchdog-pulse-priority.md) | Supervisor watchdog ran at the AI's priority and could not kill a hung AI under load | 8 Dec 2026 | **S3** | Fixed, verified on target |
| [INC-004](INC-004-otb-sync-starved-main.md) | Benchmark control thread starved under full real-time load | 8 Dec 2026 | **S4** | Fixed, verified on target |
| [INC-005](INC-005-demo-scene6-measurement.md) | Demo scene 6 reported a network-recovery time it had not measured | 9 Dec 2026 | **S4** | Fixed, verified on target |
| [INC-006](INC-006-vulnerable-window-collapse.md) | The documented vulnerable-window model was wrong for slow rhythms (scoring label only) | 9 Dec 2026 | **S4** | Documentation corrected; code fix deferred |

## Severity scale

Patterned on ISO 14971 severity levels, applied to the function the defect touches *as if
this were a real synchronised-cardioversion device*:

| Level | Meaning |
|---|---|
| **S1** Catastrophic | Could cause an inappropriate shock (one with no R wave behind it, or in the vulnerable window), which can induce ventricular fibrillation ([source](https://doi.org/10.1161/CIR.0000000000001193)). |
| **S2** Serious | Loss or corruption of a safety function (therapy withheld, alarm timing wrong) without an inappropriate shock. |
| **S3** Moderate | A supporting safety mechanism (watchdog, recovery) degraded; the shock path and alarms unaffected. |
| **S4** Minor | No device behaviour affected; the defect is in a test tool or in evidence, and could have led to a wrong claim. |

## How the defects were found

| Method | Incidents |
|---|---|
| Hazard analysis, then a replay test through the real detector | INC-001 |
| Code review while wiring in a related change | INC-002 |
| Fault injection under load (the first run of `image/demo.sh`) | INC-003 |
| Running the same benchmark on a second OS | INC-004 |
| Reviewing a figure that looked too good | INC-005 |
| Formal verification (CBMC counterexample; the unit tests passed) | INC-006 |

Three of the first five needed two conditions at once (a fault **and** load, or a restart **and**
a running stream) and passed every test that exercised only one of them. That is the main
lesson, and it is why `image/demo.sh` injects faults while the CPUs are loaded. INC-006 is
the other kind of blind spot: a boundary no test chose, found by a model checker that
tries every input.

The hazards and controls these defects relate to are in [SAFETY_CASE.md](../SAFETY_CASE.md).

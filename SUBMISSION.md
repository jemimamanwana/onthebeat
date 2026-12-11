# On the Beat: submission guide

**✅ QNX licence compliant**

> **Licence compliance.** This project runs on QNX 8.0 under the QNX
> Non-Commercial licence and complies with it. Section 4.6(i) of that
> licence does not allow publishing performance or benchmark results of QNX
> itself without approval, so we asked the organisers in writing and
> followed their answer: this repo publishes only counts, pass/fail and
> timings of our own software. It contains no timing of QNX components and
> no comparison with other operating systems. No licence keys or QNX SDP
> files are included. Every test behind our results is in the repo, so you
> can re-run it on your own QNX target.
> Organisers' guidance: https://qnx.devpost.com/forum_topics/45882-can-hackathon-entries-publish-latency-measurements-made-on-qnx-8-0

**On the Beat** is a QNX 8.0 heart monitor that times a simulated cardioversion shock to
every heartbeat of a real recorded patient (MIT-BIH, atrial fibrillation), never into the
T-wave's danger window. The shock is fired by a low-priority driver process, and QNX
priority inheritance keeps it on the beat under full CPU load while the AI and the network
stack are crashed around it. Everything below is a claim, the file that backs it, and how to
check it yourself.

QNX Global Hackathon 2026 · Category: Robotics & Medical · Apache-2.0 ·
[README](README.md) · [Video](https://www.youtube.com/watch?v=um5H-KSN-co) ·
[Replay in your browser](https://jemimamanwana.github.io/onthebeat/docs/replay/) ·
[Codelab](https://jemimamanwana.github.io/onthebeat/docs/codelab/)

> **Not a medical device.** No shock is ever delivered: the "shock line" is a timestamped
> event. Every result in this repo was measured on QNX 8.0 in a virtual machine, not on hardware.

## Technological Implementation

| Claim | Evidence | How to verify |
|---|---|---|
| A priority-10 driver fires every shock on time because of priority inheritance: **438 of 439** beats on the beat with inheritance on, **0 of 439** with it off (record 201, 300 s, priority-40 load on every CPU). With it off, syncd was stuck in its first request until the load stopped, so it only processed 9 of the 439 beats; the other 430 happened with nothing able to shock them. Its 60 ms `TimerTimeout()` did not release the `MsgSend()`: we observed this (`tools/qnx_timeout_probe.c`) but have not found it documented | [README: Priority inheritance](README.md#priority-inheritance-saves-the-deadline), [results/20261208_qnx_therapy](results/20261208_qnx_therapy/README.md), DECISIONS D14 | `bash image/demo.sh --deploy`, scene 4; or live `echo pi-off > /dev/beat/ctl` and watch the shock marks stop on the dashboard |
| Defence in depth: each FIRE message carries the end of its window and therapyd refuses it once past ("stale, refused"), so a delayed request can never become a late shock. With inheritance off it had nothing to refuse (the request never reached the starved driver): the check stops wrong shocks, only inheritance keeps the right ones | [README: Priority inheritance](README.md#priority-inheritance-saves-the-deadline), [SAFETY_CASE H8](docs/SAFETY_CASE.md), [results/20261208_qnx_therapy_check](results/20261208_qnx_therapy_check/README.md), CBMC `proof_deadline_backstop` | `make verify`; on QNX, `otb_sync -T fixed -K` (see `bench/run_bench_qnx.sh`, `CHECK=1`) |
| Kill the network stack (`io-sock`) mid-run: **pass**, 7 of 7 kills restored by the supervisor, every beat during each outage shocked on the beat | [README: What we measured](README.md#what-we-measured), [SAFETY_CASE H7](docs/SAFETY_CASE.md), [INC-005](docs/incidents/INC-005-demo-scene6-measurement.md) | `bash image/demo.sh`, scene 6, or `bash image/netkill_demo.sh` |
| Crash, hang, leak or `kill -9` the AI: **pass**, restarted every time, safety-path counters unaffected, every beat on the beat under load | [SAFETY_CASE H4](docs/SAFETY_CASE.md), [image/target/p5_check.sh](image/target/p5_check.sh) | `bash image/demo.sh`, scenes 2 and 3; or the dashboard's chaos buttons |
| `kill -9` the shock driver (therapyd): **pass**, restarted by the supervisor between two beats; a request that finds it down is no shock, never a late one | [SAFETY_CASE H8](docs/SAFETY_CASE.md), DECISIONS D14 | `bash image/demo.sh`, scene 5 |
| The shock decision is **formally verified with CBMC: 6 of 6 proofs pass** (window, deadline backstop, lead-off gate and lockout, never twice per beat, verdicts), plus overflow and bounds checks; a reachability pass shows no proof is vacuous; 6 of 6 deliberate mutations are caught | [docs/VERIFICATION.md](docs/VERIFICATION.md), [verify/](verify/) | `sudo apt install cbmc && make verify`; `make mutate` for the mutations |
| CBMC found a real discrepancy the unit tests missed (the vulnerable-window model for slow rhythms) | [INC-006](docs/incidents/INC-006-vulnerable-window-collapse.md) | Read INC-006; the `REACH` line for `proof_verdict_windows` in `make verify` shows the case is real |
| Host unit tests and an R-wave detector tuned on MIT-BIH DS1 and reported once on held-out DS2 (Se 99.73%, +P 99.61%) | [tests/](tests/), [README: Detector results](README.md#detector-results) | `make test`; `make eval-ds2` |
| It genuinely builds for and runs on QNX 8.0 | [README: On QNX 8.0](README.md#on-qnx-80-qemu), [Makefile](Makefile) | `source ~/qnx800/qnxsdp-env.sh && make qnx` (no warnings at `-Wall -Wextra`) |
| CI on every push: host tests, the CBMC proofs and the mutation check | [.github/workflows/test.yml](.github/workflows/test.yml) | The Actions tab on GitHub |

## Design

| Claim | Evidence | How to verify |
|---|---|---|
| A live dashboard on QNX: ECG strip with a mark for every shock and skip, timing panels, process health, fault buttons | [dashboard/](dashboard/), README GIF | `bash image/demo.sh --deploy`, open <http://127.0.0.1:8080/> |
| A recorded QNX session replays in any browser, no install, with the scenes labelled | [docs/replay/](docs/replay/README.md) | Open the [replay](https://jemimamanwana.github.io/onthebeat/docs/replay/) |
| "Hear the heartbeat": opt-in sound. With inheritance off you hear the heartbeat continue while the shock clicks fall silent; an aria-live region announces the change in words; a visual cue for sound-off users | `dashboard/sound.js` (shared with the replay as `docs/replay/sound.js`) | Replay → **Sound** on → scene 4 |
| Process isolation by design: each part is its own process at its own priority; the AI maps the signal read-only | [README architecture](README.md), [docs/QNX_EVIDENCE.md](docs/QNX_EVIDENCE.md) | `pidin` on the target; `/dev/beat/health` |
| One-command demo with seven scenes and a results summary | [image/demo.sh](image/demo.sh), [docs/DEMO_SCRIPT.md](docs/DEMO_SCRIPT.md) | `bash image/demo.sh --deploy` (add `--auto` for no key presses) |

## Potential Impact

| Claim | Evidence | How to verify |
|---|---|---|
| A reference architecture for device makers: an untrusted AI and a low-priority driver next to a shock path, neither able to make a shock late | [README](README.md), [docs/SAFETY_CASE.md](docs/SAFETY_CASE.md) | Read the safety case: hazards H1–H8, each with its control and its evidence |
| A hazard-based safety case, patterned on medical-device practice, with open items stated | [docs/SAFETY_CASE.md](docs/SAFETY_CASE.md) | Read it; every control links to code and a measurement |
| Six real defects written up as clinical-style incident reports (severity, patient impact had it been a device, root cause, the fix and the file it is in, verification, lesson) | [docs/incidents/](docs/incidents/README.md) | Read the index; each report names the file its fix is in |
| A general lesson other QNX developers can use: a watchdog that receives pulses from what it watches inherits their priority | [README: Lesson](README.md#lesson-a-pulse-sets-the-receivers-priority), [INC-003](docs/incidents/INC-003-watchdog-pulse-priority.md), codelab step 4 | Codelab step 4 |

## Innovation & AI Creativity

| Claim | Evidence | How to verify |
|---|---|---|
| The deadline moves: each shock is timed to the R wave of an irregular heartbeat (atrial fibrillation), not to a steady control-loop period | [README: What makes it different](README.md) | Run Sync mode on record 201 (atrial fibrillation) |
| The untrusted-AI pattern: a 1D CNN beat classifier in pure C (matches PyTorch within 2.4e-6 on 50 DS2 beats), advisory only, allowed to crash, hang or leak | [ml/report.md](ml/report.md), [ml/](ml/), `core/cnn.c` | `make test` (golden-vector test); dashboard chaos buttons |
| Inheritance shown in the QNX kernel's own trace: with it on, each FIRE message makes the driver ready at syncd's priority (62) and it preempts the priority-40 load; with it off, the driver's thread is made ready at 10 and never runs in the rest of the trace (shown in event order, not to scale in time). We also report what we did not expect (the thread keeps its last inherited priority while it waits) | [results/20261209_qnx_inheritance_trace](results/20261209_qnx_inheritance_trace/README.md), `tools/trace_inheritance.py`, `docs/img/inheritance-trace.svg` | Re-run the `tracelogger` commands in that README, then `python3 tools/trace_inheritance.py on=... off=...` (the raw traces carry kernel timestamps, so they are not published) |
| Formal methods on the safety core, with the counterexample published rather than hidden | [docs/VERIFICATION.md](docs/VERIFICATION.md), [INC-006](docs/incidents/INC-006-vulnerable-window-collapse.md) | `make verify` |

## Bonus: Best Codelab / Tutorial

| Claim | Evidence | How to verify |
|---|---|---|
| "Hit the beat": five small C programs that rebuild the core mechanisms (timer pulse, shared-memory ring, resource manager, supervisor restart, priority inheritance in miniature), about 70 minutes on the QEMU quick-start image; every output captured on the target | [docs/codelab/README.md](docs/codelab/README.md), [HTML version](https://jemimamanwana.github.io/onthebeat/docs/codelab/) | Follow it on a fresh quick-start guest; `make -C docs/codelab` builds the steps (SDP sourced) |

## Bonus: Best use of QNX-specific Technologies

| Claim | Evidence | How to verify |
|---|---|---|
| Message passing with priority inheritance (and `_NTO_CHF_FIXED_PRIORITY` to show the hazard) | `targets/qnx/therapyd.c`, `syncd.c` `th_fire()` | `echo pi-off` / `pi-on > /dev/beat/ctl` |
| Pulses at chosen priorities, `timer_create()` pulses, `ClockCycles()` timestamps | `supervisor.c`, `ecg_src.c`, `syncd.c` | [QNX_EVIDENCE.md](docs/QNX_EVIDENCE.md) maps each to file:function |
| A resource manager at `/dev/beat/` (`hr`, `alarms`, `sync`, `latency`, `health`, `ctl`) | `targets/qnx/vitalsd.c` | `cat /dev/beat/health` on the target |
| Supervisor with `posix_spawn` priorities, `RLIMIT_AS`, reaper thread, heartbeat watchdog; the network stack is an ordinary restartable process | `supervisor.c`, `netguard.c` | `slay -s KILL io-sock`; `kill -9` any child |
| Kernel event tracing (`tracelogger -w`, `traceprinter`) | [results/20261209_qnx_inheritance_trace](results/20261209_qnx_inheritance_trace/README.md) | Re-run the commands in that README |
| Every API checked against the SDP 8.0 headers | [docs/QNX_EVIDENCE.md](docs/QNX_EVIDENCE.md) | Read it |

## Build and run

- Host tests (any Linux or WSL with `gcc`): `make test`
- Proofs: `sudo apt install cbmc && make verify`
- QNX 8.0 build (SDP 8.0 at `~/qnx800`): `source ~/qnx800/qnxsdp-env.sh && make qnx`
- Full demo on the SDP 8.0 QEMU quick-start image (needs `qemu-system-x86` and KVM):
  `bash image/demo.sh --deploy`, then open <http://127.0.0.1:8080/>
- Details: [README: Build and test](README.md#build-and-test-host) and
  [On QNX 8.0](README.md#on-qnx-80-qemu)

## Limits we state openly

- **VM only.** QNX ran in a QEMU/KVM guest inside WSL2. No number in this repo comes from
  hardware, and each is labelled as measured in a VM.
- **Not a medical device.** No shock is ever delivered. The vulnerable window is a model
  (MIT-BIH has no T-wave annotations; DECISIONS D4).
- **The advisory AI is weak on the S and F classes** (DS2 sensitivity 1.3% and 0.0%). It is
  reported honestly in [ml/report.md](ml/report.md); its output never gates a shock or an alarm.
- **The detector's R estimate is measured, not proved.** The CBMC proofs bound the shock
  relative to the detector's estimate; how close that estimate is to the true R wave is
  measured on MIT-BIH (see [VERIFICATION.md](docs/VERIFICATION.md#what-is-not-proved)).
- **A faulty AI, not a malicious one.** On the quick-start image a non-root process can raise
  its own priority to 63, so a deliberately hostile AI could outrank syncd (62). The
  mitigation (a lower unprivileged priority ceiling at boot and/or a QNX security policy) is
  not implemented. See [SAFETY_CASE: Residual risk](docs/SAFETY_CASE.md#residual-risk).

## Built with AI assistance

Developed with Claude Code under my direction.

![On the Beat: watch the heart, hit the beat](docs/img/banner.png)

# On the Beat

A heart shock has milliseconds to land on the beat. On the Beat shows QNX 8.0 keeping it
on time while a low-priority driver, an AI and the network stack fail around it.

**Judges: start with [SUBMISSION.md](SUBMISSION.md)** · [Video](https://www.youtube.com/watch?v=um5H-KSN-co) (under 3 min) ·
[Replay in your browser](https://jemimamanwana.github.io/onthebeat/docs/replay/) · [Codelab](https://jemimamanwana.github.io/onthebeat/docs/codelab/)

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

## Fault scoreboard

Each fault was injected while the shock timer ran on QNX 8.0 in a QEMU/KVM guest (a virtual
machine, not hardware), on record 201 (atrial fibrillation) unless noted. Late means after
the 60 ms window or inside the T wave's danger window.

| Fault injected | What happened | Late shocks | Evidence |
|---|---|---:|---|
| Priority-40 load on every CPU, 300 s | 438 of 439 beats on the beat (1 the detector missed) | **0** | [results](results/20261208_qnx_therapy/README.md) |
| Same load, priority inheritance **off** | 0 of 439 shocked: the driver never ran, so no shock rather than a late one | **0** | [results](results/20261208_qnx_therapy/README.md) |
| Same, inheritance off + deadline check | 0 of 439 shocked; nothing reached the driver to refuse | **0** | [results](results/20261208_qnx_therapy_check/README.md) |
| AI crashed (SIGSEGV), 3 CPUs loaded | restarted within 100 ms: pass; 19 of 20 on the beat (1 detector miss) | **0** | `image/demo.sh` scene 2 |
| AI hung, 3 CPUs loaded | caught by the 300 ms heartbeat watchdog, restarted: pass; 19 of 19 | **0** | scene 3, [INC-003](docs/incidents/INC-003-watchdog-pulse-priority.md) |
| AI leaking memory (record 100) | stopped by its 64 MiB address-space cap, restarted: pass | **0** | `p5_check.sh`, [H4](docs/SAFETY_CASE.md) |
| `kill -9` the shock driver | restarted within 100 ms: pass; 17 of 17 on the beat | **0** | scene 5 |
| Network stack (`io-sock`) killed | restored 7 of 7 times; every beat during each outage on the beat | **0** | scene 6, [H7](docs/SAFETY_CASE.md) |
| Electrode off (signal on the rail; host test) | 0 shocks allowed on the bad signal; 4 beats locked out after | **0** | `make test`, [INC-001](docs/incidents/INC-001-lead-off-false-shocks.md) |
| No heartbeat for 4 s (record 100) | ASYSTOLE alarm raised: pass | n/a | `p5_check.sh`, [H6](docs/SAFETY_CASE.md) |

<sub>Scenes 2–6: one `image/demo.sh --auto` run, 11 Dec 2026; every run prints its own table.</sub>

## Proof, not promises

- **Formal proofs.** 6 CBMC proofs on the shock-decision code, e.g. an accepted shock is
  never later than the R estimate plus the window ([VERIFICATION](docs/VERIFICATION.md)).
  CBMC found a real bug our tests missed ([INC-006](docs/incidents/INC-006-vulnerable-window-collapse.md)).
- **Tests.** 95 host checks (`make test`); the detector is scored on held-out MIT-BIH
  records (DS2: 99.73% sensitivity, 99.61% +P).
- **The kernel's own trace.** With inheritance on, the driver runs at 62; off, it sits
  ready at 10 and never runs ([trace](#priority-inheritance-saves-the-deadline)).
- **Raw data.** Every run's JSON and per-beat CSV is in [results/](results/).
- **Our mistakes, written up.** 6 [incident reports](docs/incidents/README.md) with
  root cause and fix.

## Reproduce in 3 commands

```sh
make test                      # 95 host checks: any Linux/WSL host with gcc
make verify                    # 6 CBMC proofs (CBMC=/path/to/cbmc if it is not on PATH)
bash image/demo.sh --deploy    # the full demo on QNX 8.0 in QEMU, then open http://127.0.0.1:8080/
```

The third needs QNX SDP 8.0 at `~/qnx800`, the SDP 8.0 QEMU quick-start image,
`qemu-system-x86` and KVM ([details](#on-qnx-80-qemu)). No SDP? The
[replay](https://jemimamanwana.github.io/onthebeat/docs/replay/) shows a recorded run in your browser.

## What it is

**A QNX 8.0 heart monitor that times a simulated cardioversion shock to every heartbeat.
The shock is fired by a low-priority driver process, and QNX priority inheritance keeps it
on the beat under full CPU load, while the AI and the network stack crash around it.**

It is a reference architecture for medical device makers: it shows how to put an untrusted
AI and a low-priority driver next to a shock path on QNX without either one being able to
make a shock late. Every claim comes with the measurement, the code and the failure mode
it guards against.

**What makes it different.** A steady control loop only has to be on time. A synchronized
shock has to hit a moving target: the R wave of a real patient's irregular heartbeat
(MIT-BIH, atrial fibrillation), never the T wave, where a badly timed shock can start
ventricular fibrillation ([source](https://doi.org/10.1161/CIR.0000000000001193)). The safety idea is shown three ways: measured at scale (438 of
439 beats on the beat, 0 with inheritance off), visible in the QNX kernel's own trace
(the driver ready at 62 vs stuck at 10), and replayable in your browser with no install.
When a result surprised us, such as a watchdog bug or a detail in the trace, we published
it with the fix or the caveat. The real defects we found are written up as clinical-style
[incident reports](docs/incidents/README.md), with severity, patient impact, root cause and fix.

![syncd at priority 62 sends each shock to therapyd, a priority-10 driver, as a QNX message; with priority inheritance therapyd runs at 62, above a priority-40 load, and 438 of 439 beats are shocked on the beat. Without inheritance: 0 shocks. No shock is late either way.](docs/img/priority-path.svg)

<details>
<summary>Text version of this figure</summary>

syncd (priority 62) decides when to shock and sends each shock to therapyd, the driver
that owns the shock output (priority 10), as a QNX message. With priority inheritance,
therapyd runs at 62 while it handles the message, above a priority-40 load on its CPU.
Without it, therapyd stays at 10 and never runs. Shocks on the beat, out of 439 beats
(record 201, 300 s, priority-40 load on every CPU): with inheritance on, 438; with
inheritance off, 0, and the sender stayed blocked on the driver until the load stopped.
No shock was late or in the T-wave's danger window in either run. Measured on QNX 8.0 in a
QEMU/KVM guest, not on hardware.

</details>

![The dashboard running on QNX 8.0: live ECG with a shock mark on every R wave, the time from each R wave to its shock, and the timing counters](docs/img/dashboard.gif)

<sub>Live on QNX 8.0 in a QEMU/KVM guest: record 201 (atrial fibrillation), 3 of 4 CPUs
loaded by real-time hogs. Each ▼ is a shock; the histogram is the time from the true R
wave to each shock.</sub>

Turn on sound: with inheritance off you'll hear the heartbeat continue while the shocks go silent. (The **Sound** switch on the dashboard and the [replay](https://jemimamanwana.github.io/onthebeat/docs/replay/); off by default.)

**[Watch the replay in your browser](https://jemimamanwana.github.io/onthebeat/docs/replay/)**
(a recorded QNX 8.0 session, no install) · **[Run the demo](#on-qnx-80-qemu)** (one command) · [What we measured](#what-we-measured) ·
[QNX evidence](docs/QNX_EVIDENCE.md) · [Safety case](docs/SAFETY_CASE.md) ·
[Codelab](docs/codelab/README.md) · [Design decisions](docs/DECISIONS.md)

> **New to QNX? [Take the codelab](https://jemimamanwana.github.io/onthebeat/docs/codelab/)**
> ([Markdown version](docs/codelab/README.md)): build the core of this system yourself in
> five small C programs, about 70 minutes on the QEMU quick-start image. Pulses, shared
> memory, a resource manager, a supervisor, and in step 5 the 438-vs-0 priority-inheritance
> result in miniature. Every output in it was captured on the target.

### For judges

1. **Watch the video:** [On the Beat on YouTube](https://www.youtube.com/watch?v=um5H-KSN-co) (under 3 min).
2. **No QNX SDP?** Run `make test` on any Linux/WSL host with `gcc` for the host tests.
3. **Full demo on QNX 8.0:** needs SDP 8.0 at `~/qnx800`, the SDP 8.0 QEMU quick-start
   image, `qemu-system-x86` and KVM. Run `bash image/demo.sh --deploy`, then open
   <http://127.0.0.1:8080/> ([details](#on-qnx-80-qemu)).
4. **Where to look:** [QNX evidence](docs/QNX_EVIDENCE.md) (feature → file:function), the
   [priority inheritance table](#priority-inheritance-saves-the-deadline),
   [safety case](docs/SAFETY_CASE.md).
5. **Learn it hands-on:** the [codelab](https://jemimamanwana.github.io/onthebeat/docs/codelab/)
   rebuilds the five QNX mechanisms behind the demo, re-verified on a fresh guest.

> **Not a medical device.** A research and demo project for the QNX Global Hackathon
> (Robotics & Medical). It never delivers a shock: the "shock line" is a timestamped event.

## Priority inheritance saves the deadline

The process that decides when to shock (`syncd`, priority 62) is not the one that drives
the shock output. That is `therapyd`, a separate process at the default priority 10, as a
device driver usually is. `syncd` sends it each shock as a QNX message and waits at most
until the 60 ms window closes. On QNX, a thread that receives a message runs at the
sender's priority until it replies: **priority inheritance**, the default. One channel
flag, `_NTO_CHF_FIXED_PRIORITY`, turns it off. therapyd runs at the default priority 10
because that is where a driver lands unless someone hand-tunes it, and in the live demo it
shares one pinned CPU with the load (`supervisor -c`), which recreates a single-core
embedded device on the 4-vCPU VM. Same engine, record 201, 300 s, a priority-40 hog thread
on every CPU:

| shock driver | on the beat | late | danger window | no shock | time from R to shock, p50 / max |
|---|---:|---:|---:|---:|---|
| QNX, message, inheritance on (default) | **438 / 439** | 0 | 0 | 1 (detector miss) | 3.5 / 8.5 ms |
| QNX, message, `_NTO_CHF_FIXED_PRIORITY` | **0 / 439** | 0 | 0 | 439 | – |

With inheritance off, the driver never got a CPU, and `syncd`'s first request never
finished: the highest-priority process in the system waited on the lowest until the load
stopped. Its 60 ms timeout did not release it. That is a priority inversion, and it
delivered no shocks rather than late ones. With inheritance on, the load made no
difference.

**The kernel trace shows it.** `tracelogger` on the live system, load on, therapyd pinned:
with inheritance on, each FIRE message makes therapyd ready *at syncd's priority, 62*, and
it is the next thread to run on its CPU, preempting the priority-40 load. With inheritance
off, the same message makes it ready at 10, and it never runs before the trace ends
([raw traces, extraction script and details](results/20261209_qnx_inheritance_trace/README.md)).
One thing we did not expect: after replying, therapyd waits for the next message still at
62; it never shows 10 in either trace. A waiting thread uses no CPU, so this changes no result.

![Kernel trace: with inheritance on, therapyd runs at priority 62 right after the FIRE message, above the priority-40 load; with inheritance off it is ready at priority 10 and never runs](docs/img/inheritance-trace.svg)

**Defence in depth.** Each FIRE message also carries the end of its window, and the live
`therapyd` refuses any request that reaches it later ("stale, refused"), so a delayed
request can never become a late shock, however it was delayed. CBMC proves this
([VERIFICATION](docs/VERIFICATION.md)): an accepted shock is never later than the R
estimate plus the window. With inheritance off it changed nothing in our run: the one
request never reached the starved driver, so there was nothing to refuse. The check stops
wrong shocks; only inheritance keeps the right ones.

Results: [`results/20261208_qnx_therapy`](results/20261208_qnx_therapy/README.md),
[`…_qnx_therapy_check`](results/20261208_qnx_therapy_check/README.md).
Try it live: the dashboard's **Priority inheritance** switch, `image/demo.sh` scene 4, or
[codelab step 5](docs/codelab/README.md#step-5--priority-inheritance-saves-the-deadline-10-min).

One real-time engine, two modes:

- **Sync**: some arrhythmias are treated with a shock that must land on the R-wave of
  the heartbeat. A shock that lands in the T-wave's vulnerable window can trigger
  ventricular fibrillation (2023 ACC/AHA/ACCP/HRS atrial fibrillation guideline,
  recommendation 3 in section 8.2.2 and its supporting text: [Joglar et al., *Circulation*
  2024;149:e1–e156](https://doi.org/10.1161/CIR.0000000000001193)). On the Beat detects each R-wave as it happens and fires a
  simulated shock pulse, then judges where it landed.
- **Watch**: life-critical alarms (asystole, brady, tachy, lead-off) with measured
  latency. Beside them runs the **untrusted AI next to life-critical code** pattern: a
  beat classifier in its own low-priority process, with read-only access to the signal, a
  memory cap and a heartbeat watchdog. It is not a diagnostic tool and its output never
  gates a shock or an alarm. It stands in for any AI a device maker wants to ship beside
  the safety path, and it is allowed to crash, hang or leak without affecting the alarms.

## What we measured

Everything below ran on QNX 8.0 in a QEMU/KVM guest (4 vCPUs) on one laptop: a virtual
machine, not hardware. Counts and pass/fail, plus the time from the true R wave to our
shock and the detector's decision delay.

**1. Full real-time load.** With a priority-40 hog thread on every CPU, QNX 8.0 out of the
box **skipped 0% of beats**: the interlock never had to hold a shock back, and no shock
escaped the window (record 201: 438 of 439 beats shocked on the beat, the other one a
detector miss; record 100: 368 of 368). [Table below](#benchmark-harness-otb_sync).

QNX schedules strictly by priority, so the safety path must be the highest-priority work:
a runaway real-time task at a higher priority can freeze every CPU it runs on. We hit this
ourselves when a benchmark bug froze the QNX guest ([D10](docs/DECISIONS.md),
[INC-004](docs/incidents/INC-004-otb-sync-starved-main.md)).

**2. Fault isolation (microkernel).** On QNX the network stack is an ordinary process
(`io-sock`). We killed it with `slay -s KILL io-sock` from the serial console in the
middle of a Sync run, 3 times. The shock timer never noticed: **every beat during the
outages was shocked on the beat**, with 0 late, 0 skipped and 0 missed. The supervisor
learns of the death from the process manager, starts a new `io-sock`, then restores DHCP,
`sshd` and the dashboard. Across all 7 kills so far (the 3 above on 8 Dec, two in
`image/demo.sh` runs on 8 Dec and two on 9 Dec), **7 of 7** were restored and every beat
during each outage was shocked on the beat. The AI classifier can crash, hang or leak: it is restarted every
time with the alarms unaffected, and a hang is caught by the 300 ms heartbeat watchdog even
with 3 CPUs loaded (after the [D12](docs/DECISIONS.md) fix).

## Lesson: a pulse sets the receiver's priority

`image/demo.sh` hung the AI while 3 of the 4 CPUs were loaded, and the supervisor did not
kill it until the load was switched off, far past its 300 ms limit. The shock timer was
unaffected throughout; only the watchdog was late.

What happened:

1. On QNX, a thread that receives a message or pulse runs at the **sender's** priority.
   This is priority inheritance, and it is usually what you want: a server works at its
   client's priority.
2. The AI (priority 10) sends a heartbeat pulse every 100 ms. Each one set the
   supervisor's main thread (normally 63) to priority 10.
3. The watchdog tick was a timeout on `MsgReceive()`. A timeout wakes the thread at the
   priority it already has: 10.
4. The hung AI spun at FIFO 10 on the only CPU the hogs left free. The supervisor, now
   also at 10, queued behind it and could not run until the hogs stopped.

**Fix:** the tick is now a periodic timer **pulse at priority 63**
(`SIGEV_PULSE_INIT(&ev, coid, PRIO_SUPERVISOR, …)` with `timer_create()`). Every 20 ms
the kernel delivers a priority-63 pulse, which puts the thread back at 63. With the same
load, the hang is now caught by the watchdog while the load is still on, and the AI is
restarted (pass on every `image/demo.sh` run since).

**The general rule:** a watchdog that receives messages from the thing it watches must
not let those messages set its priority. Either drive it with a pulse at its own
priority, or create its channel with `_NTO_CHF_FIXED_PRIORITY`. Load tests without the
fault never showed this bug, and fault tests without load never did either. Only both
together exposed it. Details in [DECISIONS D12](docs/DECISIONS.md); also covered in the
[codelab, step 4](docs/codelab/README.md#step-4--keep-it-alive-and-check-the-restart-10-min).

## Status

Complete for the QNX Global Hackathon.

- [x] Core C engine with host unit tests: shared-memory ring, low-latency R detector,
      alarm state machine, shock-timing verdicts, latency histogram
- [x] Detector tuned on DS1, reported on DS2 (see below)
- [x] Skip-if-late interlock on the shock path
- [x] Portable timing benchmark (`otb_sync`; a Linux port is kept for portability, no Linux results published)
- [x] Untrusted-AI pattern, with a beat classifier as the AI (advisory only, never a
      diagnosis): PyTorch → C, matches PyTorch within 2.4e-6 on 50 DS2 beats, on the host
      and on QNX; see [ml/report.md](ml/report.md). RR features tried, rejected by DS1 CV
      (0.379 vs 0.396); see [DECISIONS D13](docs/DECISIONS.md)
- [x] Dashboard (live rhythm strip, shock and skip marks, timing evidence, fault buttons)
      driven by the real engine on a development host
- [x] QNX 8.0 processes (supervisor, ecg_src, syncd, therapyd, guardian, ai_analyst, vitalsd, hog)
      running on the QNX 8.0 QEMU quick-start image; see [docs/QNX_EVIDENCE.md](docs/QNX_EVIDENCE.md)
- [x] Signal-quality gate: no shock while the lead is off, then a 4-beat lockout ([docs/SAFETY_CASE.md](docs/SAFETY_CASE.md) H3)
- [x] Gateway + dashboard on QNX (live strip, inheritance switch, process health, fault buttons)
- [x] QNX benchmark under full real-time load (below)
- [x] Network stack killed mid-run and restored by the supervisor (`image/netkill_demo.sh`)
- [x] One-command demo (`image/demo.sh`); its first run found and fixed a watchdog bug ([D12](docs/DECISIONS.md))
- [x] Codelab: [docs/codelab](docs/codelab/README.md)

## Detector results

Tuned on MIT-BIH **DS1** only and reported on the held-out **DS2** (de Chazal inter-patient
split), evaluated once:

| set | beats | Se | +P | decision delay after the true R peak (p50 / p95 / p99) |
|---|---:|---:|---:|---|
| DS2 (held out) | 49,653 | 99.73% | 99.61% | 2.8 / 11.1 / 16.7 ms |
| DS1 (tuning) | 50,961 | 99.53% | 98.85% | 5.6 / 11.1 / 38.9 ms |

±150 ms match, first 2 s and ventricular-flutter episodes excluded (as in ANSI/AAMI EC57).
How we got there, including what did not work: [docs/DECISIONS.md](docs/DECISIONS.md).

## Build and test (host)

Needs Linux or WSL with `gcc` and `make`, plus Python 3 with `numpy` and `wfdb` for the data.

```sh
bash ml/fetch_data.sh            # MIT-BIH v1.0.0 from PhysioNet into ml/data/mitdb (not committed)
python ml/export_records.py      # convert to the binary format in ml/data/bin
make test                        # unit tests
make eval-ds2                    # detector on the held-out DS2 set (eval-ds1, eval: all)
```

### Dashboard on a development host

```sh
make posix                       # builds build/otb_sync and build/otb_live
python3 tools/devserver.py --record ml/data/bin/208 --env "describe this machine; say VM if it is one"
# open http://localhost:8080
```

`otb_live` runs the real detector, interlock, alarms and classifier in one process and
streams [docs/EVENTS.md](docs/EVENTS.md). AI fault buttons need the QNX build, where the
classifier is a separate process.

### What the shock interlock does and does not bound

It guarantees a shock fires no later than the 60 ms window (+ ε, the check-to-edge time)
after the **detector's** R estimate, or not at all. The estimate itself can be wrong: with
zero scheduling delay, 4 of 49,517 held-out beats (0.008%) would still be late against the
true R. Details: [docs/DECISIONS.md](docs/DECISIONS.md) D7.

## On QNX 8.0 (QEMU)

Needs QNX SDP 8.0 (`qcc` 12.2.0) installed in Linux/WSL at `~/qnx800`, the SDP 8.0 QEMU
quick-start image unpacked at `~/qnx800/images/qemu/qemu`, `qemu-system-x86` and,
for speed, KVM.

**The whole demo in one command:**

```sh
bash image/demo.sh --deploy       # first time: builds and deploys; afterwards just image/demo.sh
```

It boots the guest if needed, starts the system on record 201 with the dashboard at
<http://127.0.0.1:8080/>, then runs one scene per Enter, all while Sync mode times shocks:

1. load 3 of the 4 CPUs with real-time hogs at priority 40 (above the AI and the dashboard);
2. crash the AI (the supervisor restarts it);
3. hang the AI (missed heartbeat; the supervisor kills and restarts it);
4. priority inheritance off under the load: therapyd stays at priority 10 and the shocks
   stop; then the load goes off and inheritance goes back on;
5. `kill -9 therapyd`, the process that owns the shock output (the supervisor restarts it);
6. kill the network stack (io-sock) from the serial console (the supervisor restores it);
7. results: a per-scene table (beats, shocks on the beat, late, skipped, and pass/fail
   for each recovery).

`--auto` runs it without key presses. Step by step:

```sh
source ~/qnx800/qnxsdp-env.sh
make qnx                          # targets/qnx -> build/qnx-x86_64 (ARCH=aarch64le for a Pi)
make posix-qnx                    # otb_sync / otb_live for QNX (targets/posix)
bash image/run_qemu.sh fg         # in its own terminal: boots the quick-start image headless
bash image/setup_ssh.sh           # once: installs an ssh key for qnxuser via the serial console
bash image/deploy.sh              # copies build/qnx-x86_64 and records to ~/otb on the guest
bash image/otb_ssh.sh 'sh -s' < image/target/p5_check.sh   # start the system, inject faults
```

`run_qemu.sh` boots the image without root (user-mode networking, ssh on port 2222, a
qcow2 overlay so the image is never modified). The scripts log in as `qnxuser`, password
`qnxuser`. That is the **quick-start image's default credential**, not something this
project sets. The scripts pass it to `sudo` on the guest. Change it, or use a different
image, before you put the guest on any network you don't control. The guest's ports are
forwarded to 127.0.0.1 only. On the guest the system is plain files:

```sh
cat /dev/beat/hr /dev/beat/sync /dev/beat/latency /dev/beat/health
echo crash > /dev/beat/ctl        # or hang, leak, asystole, leadoff, normal
```

Kill the network stack mid-run (the supervisor runs with `-N`, which makes it guard
`io-sock`; SSH dies with the stack, so the script uses the serial console):

```sh
bash image/netkill_demo.sh        # host side; prints pass/fail and the safety-path counts
```

## Benchmark harness (`otb_sync`)

`otb_sync` (`targets/posix/otb_sync.c`) replays a record at 360 Hz for 300 s with the
detector, the skip-if-late interlock and a 60 ms window. The producer is at FIFO 50 and the
consumer/shock thread at FIFO 62. "4 hogs" means 4 busy FIFO-40 threads, one on each of the
guest's 4 vCPUs.

| scenario | beats | skipped by the interlock | shocked within the window | escapes | time from R to shock, median / slowest (ms) |
|---|---:|---:|---:|---:|---|
| record 100, no load | 368 | **0** | 100.00% | 0 | 9.1 / 12.3 |
| record 100, 4 hogs on 4 CPUs | 368 | **0** | 100.00% | 0 | 9.1 / 12.1 |
| record 201, no load | 439 | **0** | 99.77% | 0 | 3.8 / 9.0 |
| record 201, 4 hogs on 4 CPUs | 439 | **0** | 99.77% | 0 | 3.5 / 12.8 |

- **Escapes are 0 in every row:** no shock landed later than the window after the
  detector's R estimate.
- **Shocked within the window below 100% without skips** (record 201) is one beat the
  detector itself missed. It is an algorithm term.
- **Time from R to shock** is the whole of our pipeline: the detector's decision delay plus
  the shock. Percentiles are histogram bucket edges (`core/histogram.c`, 8 buckets per
  octave, about 9% wide); the slowest is exact.

Environment, as stamped into every result file (`results/20261208_qnx_qemu`): SDP 8.0
quick-start image, QEMU 8.2.2 KVM guest (4 vCPU, 2 GB) on WSL2 on a 12th Gen Intel Core
i7-1255U laptop, SCHED_FIFO as root, 1 ms clock period. A virtual machine, not hardware.
Reproduce: `bench/run_bench_qnx.sh`, then `bench/summarize.py`.

`bench/run_bench.sh` is the Linux port of the benchmark harness, kept for portability. No
results are published, per the organisers' licence guidance.

## Data and licence

- ECG data: [MIT-BIH Arrhythmia Database](https://physionet.org/content/mitdb/1.0.0/)
  (Moody & Mark, 2001; Goldberger et al., PhysioNet, 2000), Open Data Commons
  Attribution License v1.0.
- Code: Apache License 2.0, see [LICENSE](LICENSE).

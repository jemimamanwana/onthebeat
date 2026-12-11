# Decisions

Short records of choices a reviewer might question, newest last.

Following the organisers' guidance on the QNX licence (section 4.6(i)), the figures here are
counts, pass/fail and timings of our own software only: no timing of QNX components and no
comparison with other OSes. Records written before that guidance were edited to match.

## D1. Pivot from VIGIL to On the Beat (7 Dec 2026)
Monitors that only survive an AI crash ("the AI can crash, the alarm can't") were
already common; synchronized-shock timing was not explored, so it became the headline.
VIGIL, the original monitor design, survives as **Watch mode** beside **Sync mode**
(synchronized cardioversion timing).

## D2. Our own low-latency R detector instead of Pan-Tompkins
Pan-Tompkins' 150 ms integration window delays each detection by ~100 ms, which eats
the whole synchronized-shock budget. `core/rdetect.c` keeps its structure (band-limit,
slope energy, adaptive signal/noise peaks, refractory, T-wave rejection, search-back)
with short windows: 6-tap moving sum (nulls 60/120/180 Hz mains), 4-sample slope,
8-sample energy. Integer arithmetic only.

Results on all 48 MIT-BIH records (`make eval`, MLII, +/-150 ms match, first 2 s
and ventricular-flutter episodes excluded as in ANSI/AAMI EC57):

| beats | missed | false | Se | +P | decision delay after R: p50 / p95 / p99 / max |
|------:|------:|------:|---:|---:|---|
| 109,364 | 441 | 704 | 99.60% | 99.36% | 27.8 / 47.2 / 58.3 / 152.8 ms |

Record 108 (large P waves, noise) accounts for most false detections.

**Disclosure:** two parameters (threshold fraction 9/20, T-wave slope ratio 2/3) were
chosen by a small sweep on these same 48 records; there is no held-out set for them.
A higher threshold trades sensitivity for positive predictivity; we favour +P because
in Sync mode a false detection can put a shock on a T-wave.

## D3. "On the beat" includes 40 ms before the annotated R
MIT-BIH annotates wide (e.g. bundle-branch-block) beats late in the QRS, so a correct
detection can precede the annotation (record 111: median -17 ms). A shock anywhere in
the QRS is synchronous, so the window is [R - 40 ms, R + limit].

## D4. Vulnerable-window model
MIT-BIH has no T-wave annotations. Per beat: start = max(120 ms, 0.20 RR),
end = max(start, clamp(0.45 RR, 200 ms, 450 ms)). The window ends by R + 450 ms only for
RR <= 2.25 s; slower than that it collapses to the single instant R + start (found by CBMC,
[INC-006](incidents/INC-006-vulnerable-window-collapse.md)). This is a model, stated as such
in the UI.
Upgrade path: validate against QTDB T-wave annotations.

Source for the hazard itself: "Unsynchronized or inappropriately synchronized cardioversion
can induce VF if the shock energy is delivered during the vulnerable period, the inscription
of the T wave" (2023 ACC/AHA/ACCP/HRS guideline for atrial fibrillation, section 8.2.2,
supporting text for recommendation 3, which is Class 1, LOE C-LD: Joglar et al.,
*Circulation* 2024;149:e1–e156, [doi:10.1161/CIR.0000000000001193](https://doi.org/10.1161/CIR.0000000000001193)). Synchronized
cardioversion itself dates to Lown, Amarasingham and Neuman, *JAMA* 1962;182:548–555
(PMID 13931298). The source supports the hazard only. The window's bounds above
(0.20/0.45 RR, 120/200/450 ms) are our model, not taken from it.

## D5. Sync limit is a parameter
`SYNC_DEFAULT_LIMIT_US` = 60 ms. It is not presented as a figure from a standard
until the standard's text is cited.

## D6. Detector re-tuned on DS1 only, reported on DS2 (supersedes D2's numbers)
D2's parameters were chosen on all 48 records. They are replaced by a DS1-only tuning
(de Chazal DS1 = tuning, DS2 = held out; paced records 102/104/107/217 in neither).

Diagnosis (`OTB_LATE_MS=40` in `eval_detector`): the threshold crossing happened at the R
peak (median 0 ms) but every decision waited the full 30.6 ms confirmation timeout, and
the p99 tail came from late crossings on **wide ventricular beats** (75% of beats decided
> 40 ms late were class V; half from record 208). Two changes:

1. Confirmation wait made a parameter (`RD_CONFIRM`), now 3 samples (8.3 ms).
2. An **amplitude path**: a candidate may also start when the baseline-corrected
   amplitude crosses its own adaptive threshold (`AMP` 1/2), but it is accepted only if
   its slope energy reaches 2/3 of the slope threshold within the confirmation window
   (`SLOPE` 2/3). Wide beats have gentle slopes but large amplitude.

Selection rule, fixed before looking at results: keep DS1 Se ≥ 99.45% and +P ≥ 98.85%
(the old configuration's DS1 level), then minimise DS1 p99 decision delay. Grids:
`tools/grid.sh v1|v2`, results in `results/sweep_ds1_v*.csv` (630 configurations).
DS2 was evaluated once, for the chosen configuration only.

| set | beats | Se | +P | decision delay p50 / p95 / p99 / max | R-estimate error p99 |
|---|---:|---:|---:|---|---:|
| DS1 before (D2 params) | 50,961 | 99.49% | 98.91% | 30.6 / 50.0 / 100.0 / 152.8 ms | +69.4 ms |
| DS1 after (tuning set) | 50,961 | 99.53% | 98.85% | 5.6 / 11.1 / 38.9 / 111.1 ms | +16.7 ms |
| **DS2 after (held out)** | 49,653 | **99.73%** | **99.61%** | **2.8 / 11.1 / 16.7 / 113.9 ms** | −5.6 ms |
| all 48 after | 109,364 | 99.64% | 99.24% | 2.8 / 11.1 / 36.1 / 133.3 ms | +13.9 ms |

The max (~110 ms) remains: a handful of beats still cross late. The skip-if-late
interlock exists for exactly these; they become skipped beats, not late shocks.
Negative delays are decisions at the onset of wide QRS complexes, before the annotated
peak; shocks more than 40 ms before the annotation are reported as EARLY.

## D7. What the interlock bounds, and what it does not
Found while watching the dashboard on record 208: one shock landed ~100 ms after the true
R, with the interlock's own check passing. The interlock bounds **time since the
detector's R estimate** (`edge - R_est <= limit + ε`). It cannot see the gap between
that estimate and the true R, which is an algorithm error, not a scheduling error.

Measured offline with zero scheduling delay (`eval_detector`, shock at the decision
sample, 60 ms limit, verdicts as in `sync.c`):

| set | matched beats | on the beat | LATE vs true R | early (> 40 ms before R) | skipped |
|---|---:|---:|---:|---:|---:|
| DS1 (tuning) | 50,722 | 98.80% | 109 (0.215%) | 499 (0.98%) | 0 |
| DS2 (held out) | 49,517 | 99.37% | **4 (0.008%)** | 307 (0.62%) | 0 |

The 4 DS2 cases (records 105, 214, 221, 228; 3 of them ventricular beats) all have an
R estimate 64–89 ms late. "Early" shocks are decisions at the onset of wide QRS
complexes, before the annotated peak.

Consequences:
1. The worst-case claim is split into two terms and stated that way everywhere:
   **Timing term** (bounded by the interlock and the deadline check): `edge - R_est <= limit + ε`.
   **Algorithm term** (measured, not bounded): `R_est - R_true`, reported from MIT-BIH.
2. The benchmark keeps judging against the true R, so both terms show up in its verdicts.
3. Possible mitigation, not applied: skip beats whose candidate was started by the
   amplitude path (wide beats). It would need tuning on DS1 and costs shockable beats;
   left as an open decision.

## D8. QNX bring-up choices (8 Dec 2026)

- **QEMU without root.** The quick-start `runimage` needs sudo for a bridge. We boot the
  same `ifs.bin` and disk with user-mode networking (`image/run_qemu.sh`) from a qcow2
  overlay. On WSL, QEMU must run in a foreground `wsl.exe` session (`run_qemu.sh fg`):
  WSL stops an idle distro, and a daemonized QEMU with it, soon after the last session.
- **Time base.** Samples are stamped with `CLOCK_MONOTONIC` ns (same as `otb_sync`, so the
  ground truth is computed identically in both). `ClockCycles()` is used only for
  ε (check → edge), where resolution matters most.
- **Absolute one-shot timer in `ecg_src`.** A periodic 1/360 s `timer_create` timer drifted
  against the 1 ms system tick. Re-arming a one-shot at each sample's absolute deadline
  keeps every deadline on the ideal 360 Hz grid, so a late wake-up is a one-off rather than
  a drift. Timer expiry is still quantised to the tick; `clockperiod` shows/sets it and
  every benchmark records it.
- **Ownership of shared memory.** One writer per field group; `ai_analyst` maps the ring
  and the state `PROT_READ` and writes only `/otb_ai`. `vitalsd` may read a histogram
  mid-update; that affects display only.
- **AI memory limit.** QNX 8.0 has `prlimit()`, so the supervisor caps `ai_analyst`'s
  `RLIMIT_AS` right after `posix_spawn()` rather than trusting the AI to limit itself.
  The leak fault keeps its heartbeat, so the limit (not the watchdog) stops it: measured
  "allocation failed after 61 MiB" with a 64 MiB limit.
- **Recovery** is measured by the supervisor from the moment it learns of the death
  (reaper thread in `waitpid()` → pulse) to the new instance's first heartbeat, and reported
  as pass/fail against 100 ms (the heartbeat period). For a hang, detection itself takes the
  300 ms heartbeat timeout, reported separately.
- **Shocks on a bad signal (was open, fixed in D9).** Lead-off (rail) and its recovery
  produced detector hits, so `syncd` fired SPURIOUS shocks on them.

## D9. Signal-quality gate before the interlock (8 Dec 2026)

`core/sync.c` `sync_gate_*` blocks shocks while lead-off is active, for beats whose
window contains a saturated sample, and for a lockout of 4 beats after lead-off clears.
The lead-off alarm alone was not enough: it needs 0.5 s of saturation, and the detector
fires on the first step within milliseconds. Used by `syncd`, `otb_sync` and `otb_live`.
No MIT-BIH benchmark record reaches the rail (max |v| 861 vs 1000), so benchmark results
are unchanged by it. Evidence and hazard row: `docs/SAFETY_CASE.md` H3.

Found while wiring it in: the detector numbers samples from its own init, and `syncd`,
`guardian` and `ai_analyst` used those numbers as stream indices. That only holds if they
start before the first sample; after a restart every R estimate would be in the past and
the interlock would skip every beat. They now offset by the stream index of the first
sample fed after each detector init, and re-init after ring overruns.

## D10. The benchmark harness, and the 1 ms tick (8 Dec 2026)

- **Where it runs.** QNX runs in a QEMU/KVM guest (4 vCPUs) inside WSL2 on one laptop: a
  virtual machine, not hardware. `otb_sync` runs with SCHED_FIFO and `mlockall`; "4 hogs"
  means a FIFO-40 hog thread on every vCPU, so every CPU is loaded.
- **Linux port.** `bench/run_bench.sh` is the Linux port of the benchmark harness, kept for
  portability. No results are published, per the organisers' licence guidance (11 Dec 2026):
  its output folders are in `.gitignore`.
- **QNX clock period.** `ClockPeriod()` *set* returns ENOTSUP on the SDP 8.0 quick-start
  image, even as root, so the period stays at its 1 ms default and every run used it. The
  planned runs at a smaller tick were dropped: the runner would have recorded them as 1 ms
  runs under the same file names.
- **Strict priorities.** QNX has no throttle that reserves CPU time for lower priorities: a
  FIFO thread runs until it blocks. So the thread that controls a run must sit above the
  load it creates; the first 4-hog run froze the guest until it did
  ([INC-004](incidents/INC-004-otb-sync-starved-main.md)).

## D11. Killing the network stack mid-run: what the image does, and what we added (8 Dec 2026)

- **What the docs say.** The SDP 8.0 docs name the network manager `io-sock` and document
  SLM's `<SLM:repair>` with `-r restart` as the default. They say nothing about restarting
  `io-sock` at runtime or about whether sockets survive.
- **What the quick-start image does.** SLM starts `io-sock -m phy -m pci -m usb -d
  vtnet_pci` (`/proc/boot/slm.cfg`, no repair element). After `slay -s KILL io-sock`, SLM
  logged the termination but never restarted it. Its log shows a loop of "Cannot stop
  component 'io-sock' (component 'network-init' is not dead)" / "Cannot stop
  'network-init' ('qconn' is not dead)" / "Retry stop action". The network stayed down
  until a reboot. Without sockets, `sudo` fails too ("unable to create sockets").
- **Restarting it by hand is not enough.** A new `io-sock` brings `/dev/socket` back, but
  the old `dhcpcd` and `sshd` are still running against the dead stack. And if `io-sock`
  inherits the supervisor's environment (from `sudo`) instead of SLM's boot environment,
  it logs `MSIX capability not supported ... PCI_ERR_NO_MODULE` (no
  `PCI_CAP_MODULE_DIR`). vtnet0 then has an address from the saved lease but passes no
  traffic: it could not ping 10.0.2.2.
- **What we built.** `supervisor -N` starts `netguard.c`, which gets a pulse from the
  process manager for every process death
  (`procmgr_event_notify_add(PROCMGR_EVENT_PROCESS_DEATH)`, updateable so the pulse carries
  the pid, registered with `MsgRegisterEvent(…, SYSMGR_COID)`). When the dead pid is
  `io-sock` it:
  1. spawns `io-sock` with the image's arguments and boot environment, SCHED_RR 21 as SLM
     ran it;
  2. stops the stale `dhcpcd` and runs the image's `start_net.sh`;
  3. stops the stale `sshd` (SLM restarted it in both runs whose logs we kept) and falls back to
     `startup_ssh.sh`;
  4. restarts our gateway.

  Each step is timed from the death notice. The guard thread is at priority 22, below the
  safety path.
- **Why not fix SLM's config.** `slm.cfg` lives in the boot image (`/proc/boot`), and a
  rebuilt IFS would no longer be the stock quick-start image. The guard needs no image
  change. On an image whose SLM does restart `io-sock`, run without `-N`: the guard
  always starts its own stack and does not check for one SLM started.
- **"Address back" is not "network usable".** `dhcpcd` can apply a saved lease to an
  interface that passes no traffic, so `image/netkill_demo.sh` also checks end to end from
  the host through QEMU's port forward.

## D12. The supervisor's watchdog tick is a priority-63 pulse, not a receive timeout (8 Dec 2026)

- **Found by `image/demo.sh`.** With 3 hog threads at priority 40 on 3 of the 4 CPUs, a
  hung AI was not killed within its 300 ms limit, only after the hogs stopped.
  The safety path was unaffected: every beat was on the beat. SSH was unusable while it
  lasted.
- **Cause: QNX pulse priority.** A thread that receives a message or pulse runs at the
  sender's priority unless the channel has `_NTO_CHF_FIXED_PRIORITY`. `name_attach()`
  creates its own channel and its flags take no channel flags. The AI sends its heartbeat
  at `PRIO_AI` (10), so after each heartbeat the supervisor's main thread ran at 10. The
  20 ms tick was a `TimerTimeout()` on `MsgReceive()`, and a timeout unblocks the thread
  at the priority it already has. Once the AI hung, it spun at FIFO 10 on the only CPU the
  hogs had left, and the supervisor, also at 10, waited behind it. Without load there is
  always a free CPU, which is why `p5_check.sh` never showed it.
- **Fix.** The tick is a periodic `timer_create()` pulse (`SIGEV_PULSE_INIT` at
  `PRIO_SUPERVISOR`, 20 ms), so every 20 ms the kernel delivers a priority-63 pulse and the
  main thread runs at 63 again. After the fix, under the same load: the hang is caught by
  the watchdog with the load still on and the AI restarted (pass).
- **Not chosen.** Sending the heartbeat at priority 63 would put the advisory process in
  control of the supervisor's priority. Resetting the priority by hand after every
  receive would also work, but the tick pulse is the standard QNX pattern and needs no
  extra kernel call per message.

## D13. RR-interval features: tried, rejected by DS1 cross-validation; v1 kept (8 Dec 2026)

- **What was tried (v2).** Each beat's window joined by 3 RR features: previous RR, next
  RR, and previous RR / mean of the last up to 10 RR intervals (in v2's
  `ml/beats.py` and a C port, `core/rrfeat.c`; the C features were bit-identical to Python's). The 32
  pooled CNN features plus these 3 fed a `Linear(35, 5)` head.
- **How the settings were chosen.** 5-fold cross-validation on DS1, folds by record, with
  the metric fixed before running: macro F1 over N, S, V, F, pooled out-of-fold
  (`ml/cv.py`, `ml/cv_results.md`). Grid: head linear | MLP, class-weight power 0.5 | 1.0,
  8 | 12 epochs. Chosen: linear head, power 0.5, 8 epochs. DS2 was loaded only after that,
  once.
- **Result, as measured.** RR features did not help where the model was weakest. In CV,
  the best no-RR setting (0.396) beat every RR setting (0.314–0.379). On DS2, V improved
  (Se 83.2% vs 81.4%, +P 81.5% vs 77.8%), but S stayed undetected (Se 0.1%, v1 1.3%).
  Weighting S harder found more S beats but called many normal beats in atrial
  fibrillation records S. Full numbers and the caveat that DS2 had been seen before (v1's
  result motivated this change) were in the v2 version of `ml/report.md`; the key figures are above.
- **Decision: reverted to v1.** v2 shipped briefly and was then
  reverted: its own selection metric preferred no RR features (best RR setting 0.379 vs
  0.396 without), and the one gain (V on DS2) was measured on data already seen. The shipped
  classifier is v1 (`Linear(32, 5)` head, `ml/report.md`). The v2 code (`core/rrfeat.c`,
  `ml/cv.py`) and the CV results are not in this repository; the figures above are from
  that run. The classifier is advisory either way: it
  never gates a shock or an alarm.

## D14. therapyd: a priority-10 process owns the shock output (8 Dec 2026)

- **What changed.** `syncd` no longer drives the shock line itself. It sends each shock
  to `therapyd` (`targets/qnx/therapyd.c`), a separate process at the default priority 10,
  with `MsgSend()` and a `TimerTimeout(_NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY)` that ends
  with the 60 ms window. The shock time is therapyd's own timestamp of the moment it
  acted. This is the usual shape of a real device: the decision and the hardware driver
  live in different processes, and the driver does not run at the highest priority.
- **Two channels.** therapyd serves `ChannelCreate(0)` (priority inheritance: the
  receiving thread runs at the sender's 62 until it replies) and
  `ChannelCreate(_NTO_CHF_FIXED_PRIORITY)` (inheritance off), one thread each, the same
  code behind both. `ctl pi-on|pi-off` picks the channel per request. The flag was
  checked in the 8.0 headers (`sys/neutrino.h`, `0x0001u`); `_NTO_CHF_UNBLOCK` is not set,
  so the kernel does not defer syncd's timeout to therapyd.
- **Measured (QEMU/KVM guest, VM timing; record 201, 300 s, priority-40 hog on every
  CPU, `otb_sync -T`).** Inheritance on: 438 of 439 beats on the beat (one detector miss),
  0 late, 0 in the danger window, time from R to shock p50 3.5 ms, max 8.5 ms. Inheritance
  off: no shocks at all. syncd's first request never completed while the load ran: it was
  blocked in that `MsgSend()` until the hogs stopped. Nothing was late, because nothing was
  delivered.
- **The timeout did not save it.** `tools/qnx_timeout_probe.c`: a short `TimerTimeout()`
  on a `MsgSend()` to a receive-blocked priority-10 thread whose CPU a priority-40 hog
  owns returned ETIMEDOUT only once the hog stopped on the fixed-priority channel; on the
  plain one the receiver was boosted, ran and the call completed. The `TimerTimeout()` page
  (8.0) says the call fails with ETIMEDOUT when the timer fires in a listed state; it
  does not describe this case. We report it as observed on this VM, not as documented
  behaviour. Consequence for the design: a timeout is not a substitute for inheritance
  here; if inheritance is off, the high-priority sender itself is held.
- **Live demo.** `supervisor -c 0xE` pins therapyd to CPU 1 and the dashboard's hogs one
  per CPU on 1–3, so CPU 0 stays free for the dashboard and ssh. Without pinning, therapyd
  simply runs on the free CPU and the inversion does not show. On the 8.0 quick-start
  image `ThreadCtl(_NTO_TCTL_RUNMASK)` takes one CPU or all of them; a subset (0x6, 0xE)
  gives EINVAL (measured), hence one CPU per thread. Seen live: inheritance off under
  load stalled syncd while the load ran; the heart rate (guardian, a separate process)
  kept updating; once the load stopped, 5 backlogged beats were skipped by the
  interlock, none late. `kill -9 therapyd`: our supervisor restarted it between two beats
  (pass).
- **Linux port.** `otb_sync -T socket` sends the request to a daemon over a Unix socket
  (`SOCK_SEQPACKET`): the Linux port of the harness, kept for portability. No results are
  published, per the organisers' licence guidance.
- **Defence in depth: the deadline check (added the same day).** Each FIRE message carries
  the end of its window (`otb_th_req_t.deadline_ns`); therapyd refuses any request that
  reaches it later, logs it and replies, and syncd counts it as "stale, refused". The
  benchmark drivers do the same with `otb_sync -K`. The hazard results above were measured
  without it and stay as they are. With it, QNX inheritance off (300 s, same load): no
  change, 0 refused, syncd still blocked until the load stopped: the request never reached
  the starved driver, so there was nothing to refuse. The check does not fix an inversion;
  inheritance does. It closes the other failure, a delayed request turning into a late
  shock, however the delay arises; CBMC proves an accepted shock is never later than the R
  estimate plus the window (`proof_deadline_backstop`, [VERIFICATION](VERIFICATION.md)). The
  check removes wrong shocks; it cannot create right ones.

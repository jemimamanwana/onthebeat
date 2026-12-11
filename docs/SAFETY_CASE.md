# Safety case (Sync and Watch modes)

> Not a medical device. This is the reasoning a safety reviewer would ask for, written
> for a demo system that never delivers a shock.

Each row: a hazard, what causes it, the control in the design, and the evidence that the
control works. "Test" means it runs in `make test`; "Target" means it is checked on QNX
in QEMU (`image/target/p5_check.sh` or the benchmarks). Following the organisers' guidance
on the QNX licence, the evidence is counts, pass/fail and timings of our own software only:
no timing of QNX components.

Defects found against these hazards during development, with their severity, root cause, fix
and verification, are logged in [incidents/](incidents/README.md) (INC-001 relates to H3,
INC-002 to H5 (restart of a safety-path process), INC-003 to H4 (the AI watchdog)).

| # | Hazard | Cause | Control | Evidence |
|---|---|---|---|---|
| H1 | Shock lands late, in the T-wave's vulnerable window | OS scheduling or timer delay between the R estimate and the shock edge | **Skip-if-late interlock** (`core/sync.c` `sync_interlock_permit`), called on the safety path immediately before the edge: fires only if the edge can still land within the window of the detector's R estimate, otherwise skips the beat. Residual exposure is ε (check → edge), kept short by design (no blocking call between them); therapyd's deadline check (H8) then refuses any act past the window. | Test: `tests/test_sync.c`; CBMC `proof_deadline_backstop` ([VERIFICATION](VERIFICATION.md)). Target: escapes counted in every run (target 0; 0 in every run so far). |
| H2 | Shock lands late against the *true* R | The detector's own R estimate is late (wide or low-amplitude beats) | Not bounded by the OS; measured and reported separately (DECISIONS D7). | `make eval-ds2`: 4 of 49,517 held-out beats (0.008%) late with zero OS delay. |
| **H3** | **Shock with no heartbeat behind it** (SPURIOUS) on a lead-off or saturated signal | When an electrode comes off, the amplifier sits on its rail. The R detector fires on the step to the rail and on the step back, and its adaptive levels take a few beats to recover. The lead-off alarm needs 0.5 s of saturation, so blocking on the alarm alone would still let the first false shock through. | **Signal-quality gate** (`core/sync.c` `sync_gate_sample` / `sync_gate_permit`), checked before the interlock in `syncd`, `otb_sync` and `otb_live`. Blocks a beat if (a) lead-off is active (180 saturated samples in a row, cleared after 180 good ones: the same 0.5 s debounce as the alarm), (b) any sample from 200 ms before the beat's R estimate up to now is saturated (this catches the first step, before lead-off is declared, and short glitches), or (c) it is one of the first **4 beats** detected after lead-off clears (the lockout). Blocked beats are counted per reason and shown in `/dev/beat/sync`. | Test: `tests/test_sync_gate.c`, which checks the state machine, replays 10 s normal / 3 s rail / 10 s normal through the real detector (2 false detections without the gate, **0 shocks allowed** with it, exactly 4 beats locked out, shocks resume after), and a 50 ms glitch (no false shocks, no lockout). Target: `echo leadoff > /dev/beat/ctl`, then `normal`: no SPURIOUS verdicts, lockout count 4. |
| H4 | The AI interferes with the safety path | Crash, hang, memory leak or CPU burn in the advisory classifier | Separate process at priority 10, below every safety-path process. It maps the ring and the safety state `PROT_READ`. Its address space is capped by the supervisor (`prlimit RLIMIT_AS`). It is killed after 300 ms without a heartbeat and restarted. Its output never gates a shock or an alarm. | Target: `p5_check.sh` (crash, hang, leak, `kill -9`: restarted every time, before the next heartbeat was due; safety-path counters unaffected). `image/demo.sh` repeats crash and hang with 3 of 4 CPUs loaded: hang detected by the watchdog and the AI restarted, every beat on the beat (pass). Before the D12 fix a hang under load was not detected until the load stopped (the safety path was unaffected either way). |
| H5 | A safety-path process dies | Software fault in `syncd`, `guardian` or `ecg_src` | Supervisor restarts it immediately (reaper thread in `waitpid()` → pulse). Detectors restart from the stream position they rejoin at (stream-index mapping in `syncd.c` / `guardian.c`). | Target: `/dev/beat/health` restart count; pass if the replacement is running within 100 ms. |
| H6 | Asystole goes unannounced | Alarm path delayed by load | `guardian` at priority 60, woken by a pulse at its priority for every block of samples; alarm latency measured from the moment the criteria were met. | Target: `/dev/beat/alarms`: ASYSTOLE is raised every time the criteria are met, with CPU load on (pass, QEMU/KVM). guardian also measures its own latency, criteria met to published, for diagnosis; it is not published. |
| H7 | Losing the network stops or delays therapy | The network stack (`io-sock`) or its NIC driver crashes, hangs or is killed | The safety path uses no sockets: samples, pulses and results move through shared memory and QNX messages, so it does not depend on `io-sock`. The stack runs at priority 21, below every safety process. The supervisor (`-N`, `netguard.c`) learns of `io-sock`'s death from the process manager and restores the stack, DHCP, `sshd` and the dashboard. Each step is timed, and the shock timer's verdicts during the outage are recorded. | Target: `image/netkill_demo.sh`, 3 runs: every beat during the outages shocked on the beat, 0 late, 0 skipped, 0 missed; the network restored every time (7 of 7 kills so far). `/dev/beat/health` and the dashboard show the restore. |
| H8 | Priority inversion: the shock waits on a low-priority driver | The shock output is owned by `therapyd`, a separate process at priority 10; a priority-40 job on its CPU keeps it from running while the priority-62 `syncd` waits for it | **Priority inheritance** on the message channel (QNX default): therapyd runs at syncd's priority while it handles a request (`therapyd.c`, DECISIONS D14). Each request waits at most until the window closes (`TimerTimeout`); a request with no reply is no shock on that beat, never a late one, and any act after a timeout is still logged and scored. A dead therapyd is restarted by the supervisor; a request that finds it down is no shock. **Deadline check (defence in depth):** each FIRE message carries the end of its window and therapyd refuses any request that arrives later ("stale, refused"), so however a request is delayed it never becomes a late shock. Inheritance must stay on: `pi-off` exists only to show the hazard. | Measured (VM, record 201, 300 s, priority-40 load on every CPU): inheritance on, 438/439 on the beat, 0 late, 0 in the danger window; off, 0 shocks and syncd blocked until the load stopped (the timeout did not release it: see D14). Live: `kill -9 therapyd` → restarted by the supervisor between two beats (pass). With the deadline check, inheritance off: unchanged (nothing reached the driver to refuse), which is why inheritance, not the check, is the primary mitigation. The check is defence in depth against the other failure, a delayed request turning into a late shock: CBMC proves an accepted shock is never later than the R estimate plus the window (`proof_deadline_backstop`). Residual: the inversion stalls syncd only; guardian's alarms are separate processes and kept running (measured live). |

## Residual risk

**The untrusted-AI controls assume a faulty AI, not a malicious one.** H4's controls
(separate process, read-only mappings, memory cap, heartbeat watchdog, priority 10) contain
an AI that crashes, hangs, leaks or burns CPU at its own priority. They do not contain an AI
written to attack the safety path. On the QNX 8.0 quick-start image a non-root process can
raise its own priority up to 63 (`/proc/config` shows `priv_prio.prio:64`; the ceiling is a
boot option), so a deliberately hostile AI could set itself above syncd (62) and spin,
taking the CPU from the shock path. Nothing in this project prevents that today.

Mitigation path, **not implemented**:

- Lower the unprivileged priority ceiling at boot, below the safety-path priorities, so a
  non-root AI cannot raise itself above them.
- And/or confine the AI with a QNX security policy (`secpol`). In exploration on the
  quick-start guest, a process spawned with a security type was refused connections
  (EPERM) to other typed processes' channels, and a mutable policy could be pushed at run
  time. That was exploration only: no policy is shipped, and whether a policy can also deny
  the priority change was not tested.

## Open items

- H7 restores the network with the image's own boot steps and boot environment, which
  are copied into `netguard.c` from `/proc/boot/slm.cfg` and `pidin -p slm env`. Another
  image needs its own values (`-A` sets the `io-sock` arguments). The guard does not
  rate-limit restarts. While the network is down, the dashboard and SSH are unavailable:
  the display is lost, not the therapy timing.

- Lockout length (4 beats) and the saturation window (200 ms) are engineering choices
  checked on synthetic signals and on MIT-BIH (no record reaches the rail, so the gate
  never changes a benchmark result). They have not been validated against real electrode
  lead-off recordings.
- The gate keys on the rail only. A floating, noisy but unsaturated lead is not caught by
  it; the detector's own noise rejection is the only control there.

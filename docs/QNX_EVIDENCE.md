# QNX evidence

Where each QNX 8.0 feature is used, and what it buys. Every API was checked against the
SDP 8.0 headers in `$QNX_TARGET/usr/include` before use. Following the organisers' guidance
on the QNX licence, results here are counts, pass/fail and timings of our own software only:
no timing of QNX components.

| QNX feature | Where | Why it matters here |
|---|---|---|
| Separate processes, `posix_spawn()` with `POSIX_SPAWN_SETSCHEDULER` / `SETSCHEDPARAM` | `targets/qnx/supervisor.c` `spawn_child()` | Each part starts at its own `SCHED_FIFO` priority (syncd 62, guardian 60, ecg_src 50, vitalsd 30, ai_analyst 10). A fault in one address space cannot corrupt another. This contains a faulty AI, not a malicious one: on the quick-start image a non-root process can raise its own priority up to 63, above syncd ([residual risk](SAFETY_CASE.md#residual-risk)). |
| `prlimit(RLIMIT_AS)` on a child | `supervisor.c` `spawn_child()` | The supervisor, not the AI, caps the AI's memory. Measured: the leak fault fails its allocation at 61 MiB of a 64 MiB limit and is restarted. |
| `waitpid()` in a reaper thread → `MsgSendPulse()` | `supervisor.c` `reaper()` | A crash is noticed when it happens and turned into a pulse for the main loop. The AI is restarted every time, its first heartbeat within the 100 ms heartbeat period (pass/fail, QEMU/KVM). |
| Heartbeat pulses + a periodic `timer_create()` pulse at the supervisor's own priority | `ai_analyst.c` `main()`, `supervisor.c` `main()` | A hung AI is killed (`SIGKILL`) after 300 ms without a heartbeat and restarted: pass with 3 CPUs loaded by priority-40 hogs. |
| Pulse priority: a receiving thread runs at the priority of the pulse it got | `supervisor.c` `main()`; DECISIONS D12 | Found by `image/demo.sh`: with a `TimerTimeout()` tick, the supervisor dropped to the heartbeat's priority (10), and a hung AI spinning at 10 on the last free CPU kept the watchdog from running until the load stopped. A 20 ms tick pulse at priority 63 fixes it. |
| **Priority inheritance on `MsgSend()`** (the default) vs `ChannelCreate(_NTO_CHF_FIXED_PRIORITY)` | `targets/qnx/therapyd.c` `main()`, `serve()`; `syncd.c` `th_fire()`; DECISIONS D14 | The shock is fired by a priority-10 driver process. With inheritance it runs at syncd's 62 while it handles the request: 438 of 439 beats on the beat under a priority-40 load on every CPU (300 s). With the flag set: 0 shocks, syncd blocked in one request until the load stopped. Live switch: `echo pi-off > /dev/beat/ctl`. |
| Kernel event tracing: `tracelogger -w` (wide mode: thread events carry priorities), `traceprinter` on the host | `tools/trace_inheritance.py`; [results/20261209_qnx_inheritance_trace](../results/20261209_qnx_inheritance_trace/README.md); figure `docs/img/inheritance-trace.svg` | The kernel's own events show inheritance at work. Inheritance on: each FIRE message makes therapyd READY at priority 62, and it is the next thread to run on its CPU, at 62, preempting the priority-40 hog. Off: the message makes therapyd's other thread READY at 10 and it never runs before the trace ends (only the hog runs on that CPU). Also observed: after replying, the thread waits for the next message still at 62. Reported as event order and priorities only. |
| `TimerTimeout(_NTO_TIMEOUT_SEND \| _NTO_TIMEOUT_REPLY)` before `MsgSend()` | `syncd.c` `th_fire()`, `tools/qnx_timeout_probe.c` | Each shock request waits at most until the window closes. Observed: when the fixed-priority receiver cannot run, the timeout does not release the sender until it does, so the timeout is not a substitute for inheritance. |
| `ThreadCtl(_NTO_TCTL_RUNMASK)` | `therapyd.c` `pin()`, `hog.c` `spin()`, `docs/codelab/step5_inherit.c` | Pins the driver and the load to the same CPU for the live inversion demo. On 8.0 it takes one CPU or all, not a subset (EINVAL, measured). |
| `name_attach()` / `name_open()` | `syncd.c`, `guardian.c`, `supervisor.c`, `ecg_src.c` `notify()` | Services find each other by name; `ecg_src` reconnects when a server restarts. `common.c` `otb_handle_msg()` answers `_IO_CONNECT` and releases connections on `_PULSE_CODE_DISCONNECT`. |
| `timer_create()` with `SIGEV_PULSE_INIT`, absolute `timer_settime()` | `ecg_src.c` `main()`, `arm()` | The 360 Hz sample clock is a pulse on a private channel, re-armed at each sample's absolute deadline so it never drifts against the tick (DECISIONS D8). |
| `MsgSendPulse()` at the receiver's priority | `ecg_src.c` `notify()` | syncd and guardian are woken at 62 and 60, so they run ahead of everything below them the moment samples arrive. |
| `ChannelCreate(_NTO_CHF_PRIVATE)`, `ConnectAttach(_NTO_SIDE_CHANNEL)` | `ecg_src.c`, `supervisor.c` | Private channels for the timer and for the reaper's pulses. |
| POSIX shared memory (`shm_open`, `mmap`), `PROT_READ` mappings | `common.c` `otb_shm_map()`, `ai_analyst.c` | Samples flow through a lock-free ring in `/otb_ring`. The AI maps the ring and the safety state read-only: it cannot write anything the safety path reads. |
| Resource manager (`resmgr_attach`, `iofunc_*`, `dispatch_*`) | `targets/qnx/vitalsd.c` | `/dev/beat/{hr,alarms,sync,latency,advisories,health}` are plain files: `cat` them. `/dev/beat/ctl` takes commands (`echo crash > /dev/beat/ctl`). |
| `ClockCycles()` + `SYSPAGE_ENTRY(qtime)->cycles_per_sec` | `syncd.c`, `common.c` `otb_cycles_to_ns()`, `supervisor.c` | Cycle-resolution timestamps for the interlock check and the shock edge, and for the supervisor's restart check (pass/fail against 100 ms). |
| `ClockPeriod()` | `targets/qnx/clockperiod.c`, `image/target/bench_otb_sync.sh` | Timers expire on ticks, and every benchmark records the tick it ran with. Setting it returns ENOTSUP on the quick-start image, so every run used the 1 ms default (DECISIONS D10). |
| `mlockall()`, `pthread_setschedparam(SCHED_FIFO)` | `common.c` `otb_rt_init()` | No page faults on the safety path; fixed priorities. |
| `slog2` | `common.c` `otb_log()` | All processes log to slog2 (`slog2info`), and to stderr for the demo console. |
| The network stack is a process (`io-sock`) that can die and be restarted while everything else runs | `targets/qnx/netguard.c` `restore()` | Killed with `slay -s KILL io-sock` from the serial console mid-Sync-run, 3 times: every beat during the outages was shocked on the beat (0 late, 0 skipped, 0 missed), and the supervisor restored the stack, DHCP, `sshd` and the dashboard each time. Across all 7 kills so far (the 3 here on 8 Dec, two in `image/demo.sh` runs on 8 Dec and two on 9 Dec), 7 of 7 were restored and every beat during each outage was shocked on the beat. QEMU/KVM guest. |
| `procmgr_event_notify_add(PROCMGR_EVENT_PROCESS_DEATH)` with `SIGEV_MAKE_UPDATEABLE`, registered by `MsgRegisterEvent(…, SYSMGR_COID)` | `netguard.c` `netguard_start()` | The process manager tells the supervisor about the death of a process it did *not* spawn (SLM started `io-sock`), with the dead pid in the pulse. No polling, and only procmgr may deliver the event. |
| `/proc/<pid>/exefile`, SLM (`/proc/boot/slm.cfg`, `slmctl`) | `netguard.c` `find_process()`; DECISIONS D11 | Finds the running stack and its executable. SLM, the image's launcher, logged the death but looped trying to stop `io-sock`'s dependants and never restarted it. |

## How to see it on the target

```sh
bash image/otb_ssh.sh 'sh -s' < image/target/p5_check.sh
```

and

```sh
bash image/netkill_demo.sh
```

kills the network stack from the serial console mid-Sync-run and prints whether the
supervisor restored it and the safety-path counts. The first command starts the system on record 100,
reads every `/dev/beat` file, kills the AI with
`kill -9`, then makes it crash, hang and leak, and raises an asystole alarm. Expected
(QEMU/KVM, 8 Dec 2026): heart rate ≈ 73, every shock `ON_BEAT`, four AI restarts, each
back before its next heartbeat was due, and `ASYSTOLE raised`.

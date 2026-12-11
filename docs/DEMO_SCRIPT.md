# Demo video script (target 2:45, limit 2:50)

Recorded from one live run of `bash image/demo.sh`, with the dashboard
(`http://127.0.0.1:8080/`) and the terminal side by side. Narration is about 390 words at
an easy pace; cut the dead time between scenes in the edit, not the scenes themselves.
Every number below is one we measured; the run you record will print its own, so **read
the on-screen numbers, not this page**, wherever the two differ. Following the organisers'
guidance on the QNX licence, say only counts, pass/fail and our own software's timings: no
timing of QNX itself, and no comparison with other OSes.

> Not a medical device. Say it once (0:20) and leave the footer visible.

## Before you press record

- Close memory-heavy apps: the QEMU guest needs about 2 GB. Last time Windows reaped it.
- `bash image/demo.sh --deploy` once to boot, build and deploy; stop it, then start the
  real take with plain `bash image/demo.sh` (the guest stays up, boot is instant).
- Dashboard in Sync mode, browser zoom so the strip, the "Who fires the shock" panel and
  the Processes table fit; terminal font large enough to read on a phone.
- Rehearse once: the inheritance-off scene stalls syncd by design until the load goes off,
  and in the io-sock scene the dashboard is gone until the network is restored. The full
  run takes a few minutes with `--auto` (0 late shocks in every scene).

## Script

| time | screen | action | say |
|---|---|---|---|
| 0:00 | Dashboard, live strip, ▼ on every R wave | (already running) | "A cardioversion shock has to land on the heartbeat. Land it a fifth of a second late, in the T-wave, and it can stop the heart. So what decides *when* it fires?" |
| 0:12 | Terminal, scene 0 notes | – | "This is On the Beat: a QNX 8.0 system that times a shock to every heartbeat. It's a reference architecture: an untrusted AI and a low-priority driver, sharing a machine with a shock path. Not a medical device: nothing is ever delivered." |
| 0:28 | README architecture / process table, or the Processes panel | – | "Each part is its own process. syncd, at priority 62, decides. therapyd, a driver at the default priority 10, owns the shock output. An AI classifier runs at 10 too, and the supervisor at 63 restarts anything that dies." |
| 0:45 | Dashboard, CPU load on | **Enter**: scene 1 | "Load three of the four CPUs with real-time threads at priority 40. That's above the driver, the AI and this dashboard." *(beat)* "Every shock still lands on the beat." |
| 1:00 | "Who fires the shock" panel | **Enter**: scene 2, then 3 (crash, hang the AI). Cut to the result lines | "Crash the AI: back in a few milliseconds. Hang it: the watchdog kills it after about 300 ms. The shocks never notice." |
| 1:15 | Switch flips to **off**, bars stop growing, HR keeps moving | **Enter**: scene 4 | "Now the important part. syncd sends each shock to the priority-10 driver as a QNX message. By default the driver *inherits* syncd's priority while it handles it. I turn that off, one channel flag, with the load still on…" *(let it sit 3–4 s)* "…and the shocks stop. The driver can't get a CPU, and syncd, the most important process here, is stuck waiting on the least important one. That's a priority inversion. The heart rate keeps updating: the alarms are separate processes." |
| 1:45 | Terminal: load off, inheritance on, counters | (scene 4 continues by itself) | "Load off, inheritance back on. The beats syncd missed while it was stuck get no shock: none is fired late. And if a stale request ever does reach the driver, it carries its deadline and the driver refuses it." |
| 1:58 | Processes table, therapyd restart count | **Enter**: scene 5 | "Kill the driver outright: back in about a millisecond, between two heartbeats." |
| 2:06 | Terminal, serial console line; dashboard goes grey, then returns | **Enter**: scene 6 | "Kill the network stack itself. The safety path uses no sockets, so it doesn't care. The supervisor rebuilds the network and the dashboard comes back." |
| 2:20 | Terminal, scene 7 results table; then README "Priority inheritance" table | **Enter**: scene 7 | "Over five minutes with every CPU loaded: inheritance on, 438 of 439 beats on the beat. Off: none, and syncd stuck until the load stopped. Not one shock late, either way. And if a delayed request ever reaches the driver, it carries its deadline and is refused. On QNX, inheritance is what a message does by default." |
| 2:40 | Banner / repo URL | – | "On the Beat, on QNX 8.0. Watch the heart. Hit the beat." |

## Facts the narration relies on (check before recording)

| claim | source |
|---|---|
| 438/439 on the beat with inheritance, 0 without, syncd blocked until the load stopped | `results/20261208_qnx_therapy/README.md` |
| AI hang caught by the 300 ms watchdog and the AI restarted, under load, 0 late shocks | README key numbers, SAFETY_CASE H4 |
| therapyd restarted between two beats after `kill -9` | DECISIONS D14 |
| network stack restored 7 of 7 times, every beat on the beat meanwhile | README key numbers, SAFETY_CASE H7 |
| all numbers come from a VM (QEMU/KVM guest), not hardware | say it if there's room; the dashboard shows it |

Wording rule: counts, pass/fail and our own software's timings only. No timing of QNX
itself (timer wake-up, message latency, network-stack restore times) and no comparison
with other OSes, per the organisers' licence guidance.

# Replay: one recorded QNX 8.0 session, in your browser

**[Watch the replay](https://jemimamanwana.github.io/onthebeat/docs/replay/)** (GitHub Pages).

This folder is the On the Beat dashboard playing back one recorded run of
`bash image/demo.sh --auto` on QNX 8.0, recorded on 9 Dec 2026 in a QEMU/KVM guest with 4 vCPUs
(a virtual machine, not hardware). Nothing is simulated: every number, beat and shock mark is
an event the QNX gateway sent during that run, replayed at real speed. It is not live, so
the buttons that would change the running system are disabled. Following the organisers'
guidance on the QNX licence, the recording was scrubbed of timings of QNX itself (see
`session.jsonl` below); everything else is as recorded.

| Time | Scene |
|---|---|
| 0:00 | 0. Baseline: record 201 in Sync mode, no load |
| 0:20 | 1. Load: 3 real-time hogs at priority 40 |
| 0:40 | 2. Crash the AI |
| 0:53 | 3. Hang the AI |
| 1:06 | 4. Priority inheritance off under the load (no shocks: syncd waits on therapyd), then load off and inheritance back on |
| 1:28 | 5. `kill -9 therapyd` |
| 1:40 | 6. Kill `io-sock`, the network stack, from the serial console: the stream drops until the network is restored |
| 2:42 | 7. Results |

## Files

- `index.html`, `style.css`, `app.js`, `sound.js`, `bench.json`: copies of `dashboard/`. `app.js` is
  byte-for-byte the live dashboard's code. `bench.json` holds the measured QNX therapyd runs.
- `replay.js`, `replay.css`: the replay layer. `replay.js` loads first and replaces the
  browser's `EventSource` with a player that reads `session.jsonl`, and the page clock with a
  virtual clock that stops on pause. Seeking resets the dashboard and re-feeds every event up
  to that point (silently: the sound plays only events at the current playback time). POST
  commands are refused.
- `session.jsonl`: the recording. Line 1 is `{"type":"meta",...}` (date, environment, event
  counts). Every other line is `{"t": seconds from start, "type", "data"}`:
  - the gateway's SSE events (types and fields in [docs/EVENTS.md](../EVENTS.md)), unchanged
    except that `tools/make_replay.py` `scrub()` removes timings of QNX itself: `stats` loses
    `wake`, `age` and `eps` and each therapy mode's `blocked_*_ms`; `health` loses the network
    stack's restore times; our supervisor's restart times become a pass/fail `restart_ok`,
    and a `skip` keeps its reason but not how late it was;
  - `scene`: the demo's scene headings, taken from its output with host timestamps;
  - `gap` / `connected`: where the stream dropped and came back. The recorder counts 3 s
    without data as a drop, so a gap starts about 3 s after the real outage began.

Times are when each event *arrived at the host*, so network batching shows up as small jitter.
The timing figures left inside the events (time from R to shock) are measured on the QNX
side and are not affected.

## What this run showed

From the demo's own summary, same run: 17 of 17 beats on the beat at baseline, 28 of 28 under
load, AI crash and hang with every beat on the beat (the AI restarted both times, the hang
caught by the watchdog), no shocks at all while inheritance was off under load, therapyd
restarted after `kill -9` (pass), and 11 of 11 beats
on the beat while the network stack was down (restored by the supervisor).

This recording shows a `demo.sh` timing bug in scene 6, since fixed in `image/demo.sh` ([INC-005](../incidents/INC-005-demo-scene6-measurement.md)). The
serial-console helper timed out waiting for its own end-of-command marker, although the kill
went through, so the script's "host sees the dashboard again" time was measured after the
network was already back. The fixed script waits for the supervisor's
restore and reports pass/fail instead. The recording predates the fix, but its data is
correct: every event in it is what the system sent, and the gap in the stream is the real
outage. The scene headings in the recording carry no timings.

## Re-record it

In WSL, with the QNX guest running and `image/deploy.sh` done:

```sh
python3 tools/record_sse.py ~/sse.jsonl &
bash image/demo.sh --auto | python3 tools/stamp_lines.py ~/demo.log
kill %1
python3 tools/make_replay.py ~/sse.jsonl ~/demo.log docs/replay/session.jsonl --date YYYY-MM-DD
```

To view it locally, serve the `docs/` folder over HTTP (browsers don't let a page `fetch`
from `file://`), e.g. `python3 -m http.server -d docs`, then open `/replay/`.

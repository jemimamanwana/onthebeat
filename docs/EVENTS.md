# Event stream (dashboard ⇄ system)

The dashboard consumes one Server-Sent Events stream at `GET /events`. On QNX it is served
by `gateway`; on a development host, `tools/devserver.py` produces the identical stream
from `build/otb_live` (the real detector, interlock, alarms and classifier in one host process) so the dashboard is always driven by real output.

Every event is `event: <type>` + `data: <one JSON object>`.

Some fields time QNX itself (`wake`, `age`, `eps`, the therapy modes' `blocked_*_ms`, and the
network stack's `socket_ms`, `address_ms`, `ssh_ms`, `dashboard_ms`), and our supervisor's
`last_restart_ms` / `max_restart_ms` and a skip's `late_by_us` are kept off the page too (the
dashboard shows restarts as pass/fail against 100 ms). They are sent for
diagnosis on your own target, but the dashboard does not display them and the published
replay has them removed: following the organisers' guidance on the QNX licence, we publish
counts, pass/fail and timings of our own software only. Times are in microseconds on
the system's monotonic clock unless named otherwise; sample indices (`idx`) are at 360 Hz.

| type | when | fields |
|---|---|---|
| `hello` | on connect | `source` ("qnx" / "dev"), `record`, `fs`, `mode`, `limit_ms`, `env` (free text, e.g. "QEMU x86_64 (VM)") |
| `ecg` | every 50 ms | `idx0` (index of first sample), `v` (array of ADC units, 200 per mV) |
| `beat` | detector commits a beat | `idx` (R estimate), `cross_idx`, `detect_idx`, `hr_x10` |
| `truth` | annotated R passes (replay only) | `idx`, `sym` |
| `shock` | interlock permits and the edge fires | `r_est_idx`, `edge_after_r_est_us` |
| `skip` | interlock inhibits a beat | `r_est_idx`, `late_by_us` |
| `gate` | the signal check blocks a beat (no shock) | `r_est_idx`, `reason` (LEADOFF, SATURATED, LOCKOUT) |
| `verdict` | a shock or beat is judged against the true R | `verdict` (ON_BEAT, LATE, VULNERABLE, EARLY, SPURIOUS, MISSED), `r_idx`, `delay_us` |
| `alarm` | alarm raised or cleared | `name` (ASYSTOLE, BRADY, TACHY, LEAD_OFF), `state` ("raised"/"cleared"), `idx`, `latency_us` (QNX: criteria met to published) |
| `advisory` | AI classified a beat | `idx`, `class` (N S V F Q), `logits` |
| `stats` | every 1 s | `beats`, `shockable_pct`, `skips`, `gated` (blocked by the signal check), `leadoff`, `lockout` (QNX), `hog_threads` (QNX), `escapes`, `hog` (0/1), `fault` (0 normal, 1 asystole, 2 lead-off), `mode`, `dropped_events`, `wake`, `age`, `shock`, `eps` (each `{p50_us, p99_us, max_us}`; `eps` = interlock check to shock edge), `counts` (per verdict) |
| `health` | every 1 s | `procs`: `[{name, state, pid, restarts, hb_kills, last_exit, last_restart_ms, max_restart_ms}]`, `uptime_s`, `ai` `{pid, classified, leaked_mib}`, `services` (with `supervisor -N`): `[{name: "io-sock", state, pid, restarts, step, socket_ms, address_ms, ssh_ms, dashboard_ms, max_address_ms, during: {beats, on_beat, late, skipped}}]`, times from the death notice (QNX only; the dev host runs one process, so it sends no health and AI chaos is not available there) |

Commands (QNX gateway; the dev server implements the ones it can and returns 501 otherwise):

On QNX, mode and fault commands are written to `/dev/beat/ctl` (vitalsd); `hog-on` starts
`hog` on all CPUs but one at priority 40, for at most 5 minutes.

- `POST /mode/sync`, `POST /mode/watch`
- `POST /chaos/hog-on`, `/chaos/hog-off`, `/chaos/ai-crash`, `/chaos/ai-hang`, `/chaos/ai-leak`,
  `/chaos/asystole`, `/chaos/leadoff`, `/chaos/normal`

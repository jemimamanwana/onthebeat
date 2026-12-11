#!/usr/bin/env python3
"""Merge a recorded SSE stream with demo.sh's scene headings into docs/replay/session.jsonl.

    python3 tools/make_replay.py sse.jsonl demo.log docs/replay/session.jsonl --date 2026-12-09

Inputs (both stamped with the host wall clock):
  sse.jsonl   from tools/record_sse.py: {"t", "type", "data"} per event, plus "connected"/"gap"
  demo.log    `bash image/demo.sh --auto | python3 tools/stamp_lines.py demo.log`

Output, one JSON object per line, times in seconds from the first recorded event:
  {"type": "meta", "data": {...}}                         first line: date, environment, counts
  {"t": 12.3, "type": "scene", "data": {"n": 1, "title": "..."}}   from the "== N. ... ==" headings
  {"t": 12.4, "type": "<SSE event type>", "data": {...}}  every recorded event, unchanged
  {"t": ..., "type": "gap" | "connected", "data": {...}}  where the stream dropped and came back

"scene", "meta", "gap" and "connected" are added by the recorder and this script; every other
line is what the QNX gateway sent (docs/EVENTS.md), minus the fields scrub() removes: timings of
QNX itself (timer wake-up, sample age, interlock-to-edge, how long a message send blocked,
network-stack restore times) and our supervisor's restart times, which become a pass/fail
`restart_ok` (every restart within 100 ms); a skip keeps its reason but not how late it was.
Following the organisers' guidance on the QNX licence, the replay publishes counts, pass/fail
and the time from R to shock only. Standard library only.
"""
import argparse
import collections
import json
import re
import sys

ANSI = re.compile(r"\x1b\[[0-9;]*m")
SCENE = re.compile(r"^== (\d+)\. (.*) ==$")
STATS_DROP = ("wake", "age", "eps")
THERAPY_DROP = ("blocked_last_ms", "blocked_max_ms")
SERVICE_DROP = ("socket_ms", "address_ms", "ssh_ms", "dashboard_ms", "max_address_ms")
RESTART_LIMIT_MS = 100.0   # the AI's heartbeat period


def scrub(r: dict) -> dict:
    """Remove the QNX timing fields from one event, in place (see the module docstring)."""
    d = r.get("data") or {}
    if r.get("type") == "stats":
        for k in STATS_DROP:
            d.pop(k, None)
        for m in (d.get("therapy") or {}).get("modes", []):
            for k in THERAPY_DROP:
                m.pop(k, None)
    elif r.get("type") == "skip":
        d.pop("late_by_us", None)
    elif r.get("type") == "health":
        for p in d.get("procs", []):
            if "max_restart_ms" in p:
                p["restart_ok"] = p["max_restart_ms"] < RESTART_LIMIT_MS
            p.pop("last_restart_ms", None)
            p.pop("max_restart_ms", None)
        for v in d.get("services", []):
            for k in SERVICE_DROP:
                v.pop(k, None)
            if str(v.get("step", "")).startswith("restored in"):
                v["step"] = "restored"
    return r


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("sse")
    ap.add_argument("demo_log")
    ap.add_argument("out")
    ap.add_argument("--date", required=True)
    ap.add_argument("--env", default="QNX SDP 8.0, QEMU/KVM guest with 4 vCPUs on WSL2. VM timing, not hardware timing.")
    a = ap.parse_args()

    events = [json.loads(line) for line in open(a.sse, encoding="utf-8") if line.strip()]
    if not events:
        print("no events recorded", file=sys.stderr)
        return 1
    scenes = []
    for line in open(a.demo_log, encoding="utf-8"):
        ts, _, text = line.partition(" ")
        m = SCENE.match(ANSI.sub("", text).strip())
        if m:
            scenes.append({"t": float(ts), "type": "scene", "data": {"n": int(m.group(1)), "title": m.group(2)}})

    t0 = next(e["t"] for e in events if e["type"] not in ("gap", "connected"))
    t0 = min(t0, *(s["t"] for s in scenes if s["t"] >= t0 - 1)) if scenes else t0
    scenes = [s for s in scenes if s["t"] >= t0 - 1]
    if not scenes or scenes[0]["t"] > t0 + 1:
        # the stream starts in demo.sh's baseline, which has no heading of its own
        scenes.insert(0, {"t": t0, "type": "scene", "data": {"n": 0, "title": "Baseline: record 201 in Sync mode, no load"}})
    rows = scenes + [scrub(e) for e in events]
    rows.sort(key=lambda r: r["t"])
    counts = collections.Counter(r["type"] for r in rows)
    meta = {
        "recorded": a.date,
        "env": a.env,
        "duration_s": round(rows[-1]["t"] - t0, 2),
        "source": "image/demo.sh --auto on QNX 8.0; stream recorded on the host with tools/record_sse.py",
        "counts": dict(sorted(counts.items())),
    }
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write(json.dumps({"type": "meta", "data": meta}, separators=(",", ":")) + "\n")
        for r in rows:
            r = {"t": round(max(0.0, r["t"] - t0), 3), "type": r["type"], "data": r["data"]}
            f.write(json.dumps(r, separators=(",", ":")) + "\n")
    print(f"wrote {a.out}: {len(rows)} lines, {meta['duration_s']} s, scenes "
          + ", ".join(f"{s['data']['n']}@{s['t'] - t0:.1f}s" for s in scenes))
    return 0


if __name__ == "__main__":
    sys.exit(main())

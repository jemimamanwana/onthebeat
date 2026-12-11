#!/usr/bin/env python3
"""Record the gateway's Server-Sent Events stream to JSON lines, with arrival times.

    python3 tools/record_sse.py out.jsonl [--url http://127.0.0.1:8080/events]

Each line is {"t": <host wall clock, seconds>, "type": <event type>, "data": <the event's
JSON object>}. The host clock is used so the lines can be merged with other host-side logs
(tools/make_replay.py merges them with demo.sh's scene headings).

The stream can drop: the gateway restarts with the supervisor, and the demo kills the
network stack (io-sock), after which the TCP connection just goes silent. A read that
stalls for --stall seconds counts as a drop. Every drop and reconnect is written as a
{"type": "gap"} / {"type": "connected"} line so a replay shows the outage honestly.
Stops on SIGINT/SIGTERM. Standard library only.
"""
import argparse
import http.client
import json
import signal
import socket
import sys
import time
from urllib.parse import urlparse

stop = False


def on_signal(*_):
    global stop
    stop = True


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--url", default="http://127.0.0.1:8080/events")
    ap.add_argument("--stall", type=float, default=3.0, help="seconds without data that count as a drop")
    a = ap.parse_args()
    signal.signal(signal.SIGINT, on_signal)
    signal.signal(signal.SIGTERM, on_signal)
    u = urlparse(a.url)
    n = 0
    with open(a.out, "w", encoding="utf-8") as f:
        def put(kind, data):
            f.write(json.dumps({"t": round(time.time(), 4), "type": kind, "data": data}, separators=(",", ":")) + "\n")
            f.flush()

        connected = False
        while not stop:
            try:
                c = http.client.HTTPConnection(u.hostname, u.port or 80, timeout=a.stall)
                c.request("GET", u.path or "/", headers={"Accept": "text/event-stream"})
                r = c.getresponse()
                if r.status != 200:
                    raise OSError(f"HTTP {r.status}")
                put("connected", {})
                connected = True
                kind, data = None, []
                while not stop:
                    line = r.fp.readline()
                    if not line:
                        raise OSError("stream closed")
                    line = line.decode("utf-8", "replace").rstrip("\r\n")
                    if line.startswith("event:"):
                        kind = line[6:].strip()
                    elif line.startswith("data:"):
                        data.append(line[5:].lstrip())
                    elif line == "":
                        if kind and data:
                            try:
                                put(kind, json.loads("\n".join(data)))
                                n += 1
                            except json.JSONDecodeError:
                                pass
                        kind, data = None, []
            except (OSError, socket.timeout, http.client.HTTPException) as e:
                if connected:
                    put("gap", {"reason": str(e) or type(e).__name__})
                    connected = False
                if not stop:
                    time.sleep(0.25)
    print(f"recorded {n} events to {a.out}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())

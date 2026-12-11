"""Development server for the On the Beat dashboard (Linux / WSL, Python 3 stdlib only).

Runs build/otb_live (the real engine) and serves:
  GET  /            dashboard/ static files
  GET  /events      Server-Sent Events, one event per otb_live JSON line (docs/EVENTS.md)
  POST /mode/<sync|watch>, /chaos/<action>   forwarded to otb_live's stdin

On QNX the gateway process serves the same routes. AI chaos needs separate processes,
so here it answers 501.

Usage: python3 tools/devserver.py [--record ml/data/bin/201] [--port 8080] [--env "label"]
"""
import argparse
import json
import mimetypes
import os
import queue
import subprocess
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STATIC = os.path.join(ROOT, "dashboard")
COMMANDS = {
    "/mode/sync": "mode sync",
    "/mode/watch": "mode watch",
    "/chaos/hog-on": "hog on",
    "/chaos/hog-off": "hog off",
    "/chaos/asystole": "fault asystole",
    "/chaos/leadoff": "fault leadoff",
    "/chaos/normal": "fault normal",
}
NOT_ON_DEV = {"/chaos/ai-crash", "/chaos/ai-hang", "/chaos/ai-leak"}


class Hub:
    """Fans engine lines out to every connected client; remembers hello for late joiners."""

    def __init__(self):
        self.lock = threading.Lock()
        self.clients = set()
        self.hello = None

    def add(self):
        q = queue.Queue(maxsize=2000)
        with self.lock:
            self.clients.add(q)
        return q

    def remove(self, q):
        with self.lock:
            self.clients.discard(q)

    def publish(self, line):
        try:
            kind = json.loads(line)["type"]
        except (ValueError, KeyError):
            return
        if kind == "hello":
            self.hello = line
        msg = f"event: {kind}\ndata: {line}\n\n".encode()
        with self.lock:
            for q in list(self.clients):
                try:
                    q.put_nowait(msg)
                except queue.Full:   # a stalled browser tab must not stall anyone else
                    self.clients.discard(q)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--record", default="ml/data/bin/201")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--env", default="development host (not QNX)")
    ap.add_argument("--engine", default=os.path.join(ROOT, "build", "otb_live"))
    a = ap.parse_args()

    engine = subprocess.Popen([a.engine, "-r", a.record, "-E", a.env], cwd=ROOT, stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, text=True, bufsize=1)
    hub = Hub()
    engine_lock = threading.Lock()

    def pump():
        for line in engine.stdout:
            hub.publish(line.strip())
        print("devserver: engine exited", file=sys.stderr)
        os._exit(1)

    threading.Thread(target=pump, daemon=True).start()

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_GET(self):
            if self.path == "/events":
                return self.events()
            path = "index.html" if self.path in ("/", "") else self.path.split("?")[0].lstrip("/")
            full = os.path.realpath(os.path.join(STATIC, path))
            if not full.startswith(os.path.realpath(STATIC) + os.sep) or not os.path.isfile(full):
                return self.send_error(404)
            with open(full, "rb") as f:
                body = f.read()
            self.send_response(200)
            self.send_header("Content-Type", mimetypes.guess_type(full)[0] or "application/octet-stream")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def events(self):
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            q = hub.add()
            try:
                if hub.hello:
                    self.wfile.write(f"event: hello\ndata: {hub.hello}\n\n".encode())
                while True:
                    try:
                        self.wfile.write(q.get(timeout=15))
                    except queue.Empty:
                        self.wfile.write(b": keep-alive\n\n")
                    self.wfile.flush()
            except (BrokenPipeError, ConnectionResetError):
                pass
            finally:
                hub.remove(q)

        def do_POST(self):
            if self.path in COMMANDS:
                with engine_lock:
                    engine.stdin.write(COMMANDS[self.path] + "\n")
                    engine.stdin.flush()
                self.send_response(204)
                self.end_headers()
            elif self.path in NOT_ON_DEV:
                self.send_response(501)
                body = b"AI chaos needs the QNX build: the AI runs as its own process there."
                self.send_header("Content-Type", "text/plain")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            else:
                self.send_error(404)

    srv = ThreadingHTTPServer(("0.0.0.0", a.port), Handler)
    srv.daemon_threads = True
    print(f"devserver: http://localhost:{a.port}  (record {a.record})", file=sys.stderr)
    try:
        srv.serve_forever()
    finally:
        engine.terminate()


if __name__ == "__main__":
    main()

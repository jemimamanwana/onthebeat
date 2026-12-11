#!/usr/bin/env python3
"""Run shell commands on the QNX QEMU guest through its serial console.

image/run_qemu.sh exposes the guest's serial port on 127.0.0.1:4555. The quick-start
image shows a login prompt there; this logs in (default qnxuser/qnxuser), sends one
command, waits for a unique end marker and prints what the command wrote. Used to
install an SSH key before SSH works (image/setup_ssh.sh).

  python3 tools/qnx_console.py 'uname -a'
  python3 tools/qnx_console.py --wait-boot 180      # wait until the shell answers
"""
import argparse
import re
import socket
import sys
import time
import uuid


def connect(port: int, timeout: float) -> socket.socket:
    deadline = time.time() + timeout
    while True:
        try:
            return socket.create_connection(("127.0.0.1", port), timeout=5)
        except OSError:
            if time.time() > deadline:
                raise
            time.sleep(1)


def login(sock: socket.socket, user: str, password: str, timeout: float) -> bool:
    """Log in if the console shows a login prompt; no-op if a shell is already there."""
    deadline = time.time() + timeout
    sock.settimeout(1)
    buf = b""
    sock.sendall(b"\r")
    sent_user = False
    while time.time() < deadline:
        try:
            chunk = sock.recv(65536)
        except socket.timeout:
            if not buf:
                sock.sendall(b"\r")
            continue
        if not chunk:
            return False
        buf += chunk
        tail = buf[-200:]
        if tail.rstrip().endswith(b"login:"):
            sock.sendall(user.encode() + b"\r")
            sent_user = True
            buf = b""
        elif tail.rstrip().endswith(b"Password:"):
            sock.sendall(password.encode() + b"\r")
            buf = b""
        elif tail.rstrip().endswith((b"$", b"#")) and (sent_user or len(buf) < 400):
            return True
    return False


def run(sock: socket.socket, cmd: str, timeout: float) -> str | None:
    tag = uuid.uuid4().hex[:8]
    # The marker is split in the command so the echoed command line never matches it.
    line = f"{cmd}; echo OTB_''END_{tag}_$?\r"
    sock.sendall(line.encode())
    buf = b""
    want = f"OTB_END_{tag}_".encode()
    deadline = time.time() + timeout
    sock.settimeout(1)
    while time.time() < deadline:
        try:
            chunk = sock.recv(65536)
        except socket.timeout:
            continue
        if not chunk:
            break
        buf += chunk
        i = buf.find(want)
        if i >= 0 and b"\n" in buf[i:]:
            out = buf[:i].decode(errors="replace").replace("\r", "")
            out = re.sub(r"\x1b\[[0-9;?]*[A-Za-z]", "", out)   # colours, bracketed paste
            # Drop the echoed command line.
            first_nl = out.find("\n")
            return out[first_nl + 1:] if first_nl >= 0 else ""
    return None


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", nargs="?")
    ap.add_argument("--port", type=int, default=4555)
    ap.add_argument("--timeout", type=float, default=60)
    ap.add_argument("--wait-boot", type=float, metavar="SECONDS",
                    help="poll until the shell answers (up to SECONDS)")
    ap.add_argument("--user", default="qnxuser")
    ap.add_argument("--password", default="qnxuser")
    a = ap.parse_args()
    sock = connect(a.port, a.wait_boot or 10)
    if not login(sock, a.user, a.password, a.wait_boot or 20):
        print("could not get a shell on the console (login failed?)", file=sys.stderr)
        return 1
    if a.wait_boot:
        deadline = time.time() + a.wait_boot
        while time.time() < deadline:
            out = run(sock, "echo ready", 5)
            if out is not None:
                print("guest shell is ready")
                break
        else:
            print("guest shell did not answer", file=sys.stderr)
            return 1
    if a.cmd:
        out = run(sock, a.cmd, a.timeout)
        if out is None:
            print("timed out waiting for the command", file=sys.stderr)
            return 1
        sys.stdout.write(out)
    return 0


if __name__ == "__main__":
    sys.exit(main())

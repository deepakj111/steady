#!/usr/bin/env python3
"""Steady bridge: serves the dashboard and relays telemetry and commands.

    # host simulator (no QNX): starts steady-hostsim and serves the dashboard
    python3 host/bridge/bridge.py --hostsim build/host/steady-hostsim --clips clips

    # QNX target: reads steady-tap on port 7400; commands run over ssh
    python3 host/bridge/bridge.py --target 192.168.122.50 [--ssh-port 22] [--user root]

Then open http://127.0.0.1:8080. The bridge listens on loopback only.

Telemetry: one TCP connection to the source, relayed to browsers as
Server-Sent Events (GET /stream). Commands: POST /action with
{"action": ..., "arg": ...}. Every command is checked against a fixed
allow-list, built from fixed templates (never from free text), and the
exact command line that ran is returned so the dashboard can show it.

Standard library only. SPDX-License-Identifier: Apache-2.0
"""
from __future__ import annotations

import argparse
import contextlib
import json
import os
import queue
import shlex
import socket
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

HERE = Path(__file__).resolve().parent
DASHBOARD = HERE.parent / "dashboard"
REMOTE_DIR = "/data/steady"

ENUMS = {
    "profile": ("hobby", "digital"),
    "mode": ("auto", "none", "wflc", "ai", "nopred"),
    "ai": ("normal", "wild", "frozen", "late", "nan", "hog", "invert"),
}
INTS = {"clip": (0, 31), "delay": (0, 50), "prio": (1, 100)}   # loop priority: lower it, never above 100
NOARG = ("ai-kill", "ctl-kill", "reset", "hog", "isolation", "status")
TARGET_ONLY = ("ctl-kill", "hog", "isolation", "status", "prio")


def validate(action: str, arg) -> str | None:
    """Return the normalised argument, '' for no-arg actions, or None if refused."""
    if action in ENUMS:
        return arg if isinstance(arg, str) and arg in ENUMS[action] else None
    if action in INTS:
        try:
            v = int(arg)
        except (TypeError, ValueError):
            return None
        lo, hi = INTS[action]
        return str(v) if lo <= v <= hi else None
    if action in NOARG:
        return ""
    return None


def remote_command(action: str, arg: str) -> str:
    """Fixed command templates for the QNX target. arg is already validated."""
    b = f"{REMOTE_DIR}/bin"
    if action in ENUMS or action in ("clip", "delay", "prio"):
        return f"{b}/steady-cmd {action} {arg}"
    return {
        "reset": f"{b}/steady-cmd reset",
        "status": f"{b}/steady-cmd status",
        # steady-cmd prints a pid only if steady-guard reports one running
        # (never 0: `kill -9 0` would hit the shell's own process group)
        "ai-kill": f"p=$({b}/steady-cmd pid ai) && kill -9 $p",
        "ctl-kill": f"p=$({b}/steady-cmd pid ctl) && kill -9 $p",
        # a runaway at priority 40: 100% of the loop's own CPU, 90% of the others
        "hog": f"nohup {b}/steady-hog -p 40 -t 15 -c loop >/dev/null 2>&1 &",
        "isolation": f"{b}/steady-ai -t; ls -l /dev/servo0",
    }[action]


def hostsim_command(action: str, arg: str) -> str | None:
    if action in ENUMS or action in ("clip", "delay"):
        return f"{action} {arg}"
    return {"ai-kill": "ai kill", "reset": "reset"}.get(action)



def _clean(v: object, depth: int = 0) -> object:
    if v is None or isinstance(v, (bool, int, float)):
        return v
    if isinstance(v, str):
        return v[:256]
    if isinstance(v, list) and depth < 4:
        return [_clean(x, depth + 1) for x in v[:1024]]
    if isinstance(v, dict) and depth < 4:
        return {str(k)[:64]: _clean(x, depth + 1) for k, x in list(v.items())[:256]}
    return None


def clean_telemetry(line: bytes) -> str | None:
    """One telemetry line from the target, or None. Whoever holds the port is
    not trusted: only a JSON object is relayed, re-serialised with bounded
    sizes (the dashboard escapes every string it shows, too)."""
    if not line.startswith(b"{") or len(line) >= 16384:
        return None
    try:
        obj = json.loads(line.decode("utf-8", "replace"))
    except ValueError:
        return None
    return json.dumps(_clean(obj)) if isinstance(obj, dict) else None

class Hub:
    """Fan-out of telemetry lines to every connected browser."""

    def __init__(self) -> None:
        self.lock = threading.Lock()
        self.clients: list[queue.Queue] = []
        self.connected = False

    def add(self) -> queue.Queue:
        q: queue.Queue = queue.Queue(maxsize=500)
        with self.lock:
            self.clients.append(q)
        return q

    def remove(self, q: queue.Queue) -> None:
        with self.lock:
            if q in self.clients:
                self.clients.remove(q)

    def publish(self, line: str) -> None:
        with self.lock:
            for q in self.clients:
                with contextlib.suppress(queue.Full):   # slow browser: drop, never block the source
                    q.put_nowait(line)


class Source(threading.Thread):
    """Reads JSON lines from the telemetry socket, reconnecting as needed."""

    def __init__(self, hub: Hub, host: str, port: int) -> None:
        super().__init__(daemon=True)
        self.hub, self.host, self.port = hub, host, port
        self.sock: socket.socket | None = None
        self.send_lock = threading.Lock()

    def send_line(self, text: str) -> bool:
        with self.send_lock:
            if not self.sock:
                return False
            try:
                self.sock.sendall((text + "\n").encode())
                return True
            except OSError:
                return False

    def run(self) -> None:
        while True:
            try:
                s = socket.create_connection((self.host, self.port), timeout=3)
                s.settimeout(5)
                self.sock = s
                self.hub.connected = True
                self.hub.publish(json.dumps({"type": "bridge", "connected": True}))
                buf = b""
                while True:
                    chunk = s.recv(65536)
                    if not chunk:
                        break
                    buf += chunk
                    while b"\n" in buf:
                        line, buf = buf.split(b"\n", 1)
                        msg = clean_telemetry(line)
                        if msg is not None:
                            self.hub.publish(msg)
            except OSError:
                pass
            self.sock = None
            if self.hub.connected:
                self.hub.connected = False
                self.hub.publish(json.dumps({"type": "bridge", "connected": False}))
            time.sleep(1.0)


class Bridge:
    def __init__(self, args: argparse.Namespace) -> None:
        self.args = args
        self.hub = Hub()
        self.mode = "target" if args.target else "hostsim"
        host = args.target or "127.0.0.1"
        self.source = Source(self.hub, host, args.tap_port)

    def info(self) -> dict:
        actions = sorted(set(ENUMS) | set(INTS) | set(NOARG))
        if self.mode == "hostsim":
            actions = [a for a in actions if a not in TARGET_ONLY]
        return {"mode": self.mode, "target": self.args.target, "actions": actions,
                "enums": ENUMS, "ints": INTS}

    def run_action(self, action: str, arg) -> dict:
        val = validate(action, arg)
        if val is None:
            return {"ok": False, "error": f"refused: {action!r} {arg!r} is not allowed"}
        if self.mode == "hostsim":
            line = hostsim_command(action, val)
            if line is None:
                return {"ok": False, "error": f"{action}: needs the QNX target"}
            ok = self.source.send_line(line)
            return {"ok": ok, "command": f"steady-hostsim <- {line}",
                    "output": "" if ok else "host simulator not connected"}
        remote = remote_command(action, val)
        a = self.args
        cmd = ["ssh", "-p", str(a.ssh_port), "-o", "BatchMode=yes", "-o", "ConnectTimeout=3",
               f"{a.user}@{a.target}", remote]
        shown = " ".join(shlex.quote(c) for c in cmd[:-1]) + " " + shlex.quote(remote)
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=20)
            out = (r.stdout + r.stderr).strip()
            return {"ok": r.returncode == 0, "command": shown, "output": out[-2000:]}
        except (OSError, subprocess.TimeoutExpired) as e:
            return {"ok": False, "command": shown, "output": str(e)}


def make_handler(bridge: Bridge, http_port: int):
    allowed_hosts = {f"127.0.0.1:{http_port}", f"localhost:{http_port}"}

    class Handler(BaseHTTPRequestHandler):
        server_version = "steady-bridge"

        def log_message(self, fmt, *a):   # quiet
            pass

        def _same_origin(self) -> bool:
            # refuse requests that other web sites could forge (DNS rebinding, CSRF)
            if self.headers.get("Host", "") not in allowed_hosts:
                return False
            origin = self.headers.get("Origin")
            return origin is None or origin.split("://", 1)[-1] in allowed_hosts

        def _send(self, code: int, body: bytes, ctype: str) -> None:
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            if not self._same_origin():
                return self._send(403, b"forbidden\n", "text/plain")
            path = self.path.split("?", 1)[0]
            if path == "/stream":
                return self._stream()
            if path == "/info":
                return self._send(200, json.dumps(bridge.info()).encode(), "application/json")
            name = "index.html" if path == "/" else path.lstrip("/")
            f = (DASHBOARD / name).resolve()
            if DASHBOARD.resolve() not in f.parents or not f.is_file():
                return self._send(404, b"not found\n", "text/plain")
            ctype = {".html": "text/html; charset=utf-8", ".js": "text/javascript",
                     ".css": "text/css", ".svg": "image/svg+xml"}.get(f.suffix, "application/octet-stream")
            return self._send(200, f.read_bytes(), ctype)

        def do_POST(self):
            if not self._same_origin() or self.path != "/action":
                return self._send(403, b"forbidden\n", "text/plain")
            n = int(self.headers.get("Content-Length", "0") or 0)
            if n > 1024:
                return self._send(413, b"too large\n", "text/plain")
            try:
                req = json.loads(self.rfile.read(n) or b"{}")
                res = bridge.run_action(str(req.get("action", "")), req.get("arg"))
            except (ValueError, AttributeError):
                res = {"ok": False, "error": "bad request"}
            bridge.hub.publish(json.dumps({"type": "command", **res}))
            return self._send(200, json.dumps(res).encode(), "application/json")

        def _stream(self):
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            q = bridge.hub.add()
            try:
                hello = {"type": "bridge", "connected": bridge.hub.connected, **bridge.info()}
                self.wfile.write(f"data: {json.dumps(hello)}\n\n".encode())
                self.wfile.flush()
                while True:
                    try:
                        line = q.get(timeout=15)
                        self.wfile.write(f"data: {line}\n\n".encode())
                    except queue.Empty:
                        self.wfile.write(b": keep-alive\n\n")
                    self.wfile.flush()
            except OSError:
                pass
            finally:
                bridge.hub.remove(q)

    return Handler


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--hostsim", metavar="BINARY", help="start this steady-hostsim binary")
    src.add_argument("--target", metavar="ADDRESS", help="QNX target running steady-tap")
    ap.add_argument("--clips", default="clips", help="clip folder for the host simulator")
    ap.add_argument("--tap-port", type=int, default=7400)
    ap.add_argument("--ssh-port", type=int, default=22)
    ap.add_argument("--user", default="root")
    ap.add_argument("--http", type=int, default=8080)
    args = ap.parse_args()

    child = None
    if args.hostsim:
        if not os.access(args.hostsim, os.X_OK):
            print(f"bridge: {args.hostsim} not found; run 'make host' first", file=sys.stderr)
            return 1
        child = subprocess.Popen([args.hostsim, "--serve", str(args.tap_port), "--clips", args.clips])
        time.sleep(0.3)

    bridge = Bridge(args)
    bridge.source.start()
    httpd = ThreadingHTTPServer(("127.0.0.1", args.http), make_handler(bridge, args.http))
    httpd.daemon_threads = True
    where = f"QNX target {args.target}" if args.target else "host simulator (not QNX)"
    print(f"bridge: dashboard on http://127.0.0.1:{args.http}  source: {where}", file=sys.stderr)
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        if child:
            child.terminate()
    return 0


if __name__ == "__main__":
    sys.exit(main())

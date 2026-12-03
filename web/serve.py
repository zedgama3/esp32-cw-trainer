#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Jared Fowkes (K0JIN)
"""Serves the CW trainer web page and bridges it to the ESP32's USB serial port.

Run in WSL (the board attached with usbipd), then open http://localhost:8000 in
Chrome on Windows (WSL mirrored networking forwards localhost):

    python3 web/serve.py [--port /dev/ttyACM0] [--http 8000]

Only the Python standard library is used. Listens on 127.0.0.1 only.

  GET  /          the page (files in this folder)
  GET  /events    Server-Sent Events: one serial line per event
  POST /send      body = one command line for the board (e.g. "w 20")

On connect (and whenever a page connects) the bridge sends "o 1" so the board
switches to JSON output, and "?" so it reports its settings. Stop the bridge
(Ctrl+C) before flashing: the port can only be open once.
"""

import argparse
import json
import os
import queue
import termios
import threading
import time
import tty
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))


class Serial:
    """Raw serial port with auto-reconnect; broadcasts each received line."""

    def __init__(self, path):
        self.path = path
        self.fd = None
        self.lock = threading.Lock()
        self.clients = set()
        self.clients_lock = threading.Lock()
        threading.Thread(target=self._run, daemon=True).start()

    def subscribe(self):
        q = queue.Queue(maxsize=2000)
        with self.clients_lock:
            self.clients.add(q)
        return q

    def unsubscribe(self, q):
        with self.clients_lock:
            self.clients.discard(q)

    def broadcast(self, line):
        with self.clients_lock:
            for q in list(self.clients):
                try:
                    q.put_nowait(line)
                except queue.Full:
                    pass  # a stalled page drops lines rather than stalling the bridge

    def status(self, up):
        self.broadcast(json.dumps({"t": "bridge", "port": self.path, "up": up}))

    def write(self, line):
        with self.lock:
            if self.fd is None:
                return False
            try:
                os.write(self.fd, (line.strip() + "\r").encode())
                return True
            except OSError:
                return False

    def _open(self):
        fd = os.open(self.path, os.O_RDWR | os.O_NOCTTY)
        tty.setraw(fd)
        attrs = termios.tcgetattr(fd)
        attrs[2] &= ~termios.HUPCL  # don't drop DTR on close (avoids resets)
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
        return fd

    def _run(self):
        while True:
            try:
                fd = self._open()
            except OSError:
                time.sleep(1)
                continue
            with self.lock:
                self.fd = fd
            print(f"serial: opened {self.path}")
            self.status(True)
            self.write("o 1")
            self.write("?")
            buf = b""
            try:
                while True:
                    chunk = os.read(fd, 4096)
                    if not chunk:
                        raise OSError("closed")
                    buf += chunk
                    while b"\n" in buf:
                        raw, buf = buf.split(b"\n", 1)
                        line = raw.decode(errors="replace").strip()
                        if line:
                            self.broadcast(line)
            except OSError:
                pass
            with self.lock:
                self.fd = None
            try:
                os.close(fd)
            except OSError:
                pass
            print(f"serial: lost {self.path}, retrying")
            self.status(False)
            time.sleep(1)


def make_handler(serial):
    class Handler(SimpleHTTPRequestHandler):
        def __init__(self, *a, **kw):
            super().__init__(*a, directory=HERE, **kw)

        def log_message(self, fmt, *args):
            pass

        def end_headers(self):
            self.send_header("Cache-Control", "no-store")
            super().end_headers()

        def do_GET(self):
            if self.path != "/events":
                return super().do_GET()
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.end_headers()
            q = serial.subscribe()
            try:
                up = serial.fd is not None
                self.wfile.write(f"data: {json.dumps({'t': 'bridge', 'port': serial.path, 'up': up})}\n\n".encode())
                self.wfile.flush()
                if up:
                    serial.write("o 1")
                    serial.write("?")
                while True:
                    try:
                        line = q.get(timeout=15)
                        self.wfile.write(f"data: {line}\n\n".encode())
                    except queue.Empty:
                        self.wfile.write(b": ping\n\n")
                    self.wfile.flush()
            except (BrokenPipeError, ConnectionResetError, OSError):
                pass
            finally:
                serial.unsubscribe(q)

        def do_POST(self):
            if self.path != "/send":
                self.send_error(404)
                return
            n = int(self.headers.get("Content-Length", 0))
            line = self.rfile.read(min(n, 200)).decode(errors="replace")
            ok = serial.write(line)
            self.send_response(204 if ok else 503)
            self.end_headers()

    return Handler


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--port", default="/dev/ttyACM0")
    ap.add_argument("--http", type=int, default=8000)
    args = ap.parse_args()
    serial = Serial(args.port)
    server = ThreadingHTTPServer(("127.0.0.1", args.http), make_handler(serial))
    server.daemon_threads = True
    print(f"CW trainer page: http://localhost:{args.http}   (Ctrl+C to stop)")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        serial.write("o 0")


if __name__ == "__main__":
    main()

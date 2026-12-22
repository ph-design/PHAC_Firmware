"""Local, read-only HTTP bridge for the PH-AC encoder RAM firmware."""

import argparse
import csv
import io
import json
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

from encoder_scope import Axis, Stream, open_device
from replay_ec11 import read_csv


LIMIT = 150_000
LOCK = threading.Lock()
PAGE = Path(__file__).with_suffix(".html")


class Session:
    def __init__(self):
        self.id = str(time.time_ns())
        self.rows = []
        self.total = self.us = 0
        self.axes = (Axis(), Axis())
        self.health = None

    def add(self, row):
        us, x, y, segment = row
        self.us = us
        if self.rows and self.rows[-1][1:] == row[1:]:
            return  # heartbeat
        self.rows.append(row)
        self.total += 1
        if len(self.rows) > LIMIT:
            del self.rows[:LIMIT // 10]
        for axis, level in zip(self.axes, (x, y)):
            axis.update(us, level, segment)

    def status(self):
        axes = {}
        for name, a in zip("XY", self.axes):
            axes[name] = dict(level=a.level, positive=a.pos, negative=a.neg,
                              net=a.pos-a.neg, invalid=a.invalid, returns_2ms=a.returns,
                              changes=a.pos+a.neg+a.invalid)
        return dict(id=self.id, total=self.total, retained=len(self.rows), us=self.us,
                    axes=axes, transport=self.health)


sessions = {"live": Session()}
connected = False


def reader():
    global connected
    while True:
        device = None
        try:
            device = open_device()
            stream = Stream()
            session = Session()
            while True:
                packet = bytes(device.read(64, 1200))
                if len(packet) != 64:
                    break
                rows = list(stream.decode(packet))
                with LOCK:
                    sessions["live"] = session
                    for row in rows:
                        session.add(row)
                    session.health = dict(lost=stream.lost, dropped=stream.dropped,
                                          stalls=stream.stalls, segments=stream.segment+1)
                    connected = True
        except (OSError, RuntimeError, ValueError):
            pass
        finally:
            with LOCK:
                connected = False
            if device is not None:
                device.close()
        time.sleep(1)


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def send_bytes(self, data, kind, filename=None):
        self.send_response(200)
        self.send_header("Content-Type", kind + "; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Cross-Origin-Resource-Policy", "same-origin")
        self.send_header("Content-Security-Policy", "default-src 'self'; script-src 'self' 'unsafe-inline'; "
                         "style-src 'unsafe-inline'; frame-ancestors 'none'")
        if filename:
            self.send_header("Content-Disposition", f'attachment; filename="{filename}"')
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        try:
            self.wfile.write(data)
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
            pass

    def do_GET(self):
        if self.headers.get("Host") not in (f"127.0.0.1:{self.server.server_port}",
                                            f"localhost:{self.server.server_port}"):
            return self.send_error(403)
        url = urlsplit(self.path)
        if url.path == "/":
            return self.send_bytes(PAGE.read_bytes(), "text/html")
        if url.path in ("/encoder_sim.js", "/mouse_view.js"):
            return self.send_bytes(PAGE.with_name(url.path[1:]).read_bytes(), "text/javascript")
        if url.path not in ("/api/status", "/api/events", "/api/capture.csv"):
            return self.send_error(404)
        query = parse_qs(url.query)
        source = query.get("source", ["live"])[0]
        if source not in sessions:
            return self.send_error(404)
        try:
            after = int(query.get("after", ["0"])[0])
        except ValueError:
            return self.send_error(400)
        with LOCK:
            session = sessions[source]
            result = dict(connected=connected, **{k: v.status() for k, v in sessions.items()})
            if url.path == "/api/events":
                start = session.total - len(session.rows)
                reset = (query.get("id", [""])[0] != session.id or
                         not start <= after <= session.total)
                result.update(reset=reset, rows=session.rows[0 if reset else after-start:])
            elif url.path == "/api/capture.csv":
                rows = session.rows.copy()
        if url.path == "/api/capture.csv":
            csvfile = io.StringIO()
            writer = csv.writer(csvfile)
            writer.writerow(("t_us", "x", "y", "segment"))
            writer.writerows(rows)
            return self.send_bytes(csvfile.getvalue().encode(), "text/csv", f"PHAC-{source}.csv")
        self.send_bytes(json.dumps(result, separators=(",", ":")).encode(), "application/json")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", type=Path, help="recorded CSV to inspect alongside live data")
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()
    if args.reference:
        ref = sessions["reference"] = Session()
        with args.reference.open(encoding="utf-8-sig", newline="") as f:
            for row in read_csv(f):
                ref.add(row)
    with ThreadingHTTPServer(("127.0.0.1", args.port), Handler) as server:
        threading.Thread(target=reader, daemon=True).start()
        print(f"PH-AC scope at http://127.0.0.1:{server.server_port}/", flush=True)
        server.serve_forever()


if __name__ == "__main__":
    main()

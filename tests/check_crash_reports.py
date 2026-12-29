#!/usr/bin/env python3
"""Crashes the built programs and checks the reports they send.

    python3 tests/check_crash_reports.py BUILD_DIR/bin

For builds whose DSNs point to this computer: configure with
-DFV_SENTRY_DSN_VIEWER=http://viewer@127.0.0.1:8797/1
-DFV_SENTRY_DSN_SERVER=http://server@127.0.0.1:8797/2
(ctest then runs this as reporting.crashes). Listens there itself, so no
report leaves the computer, and keeps the programs' settings and reports in
a temporary folder."""

import gzip
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

PORT = 8797


class Report:
    def __init__(self, path, body):
        self.project = path.split("/")[2]
        self.body = body
        self.items = []
        at = body.index(b"\n") + 1
        while at < len(body):
            end = body.find(b"\n", at)
            header = json.loads(body[at:end if end >= 0 else None])
            length = header.get("length", 0)
            self.items.append((header["type"], body[end + 1:end + 1 + length]))
            at = end + 1 + length + 1

    def event(self):
        return next((json.loads(data) for kind, data in self.items if kind == "event"), None)


class Receiver:
    def __init__(self):
        self.reports = []
        outer = self

        class Handler(BaseHTTPRequestHandler):
            def do_POST(self):
                body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
                if self.headers.get("Content-Encoding") == "gzip":
                    body = gzip.decompress(body)
                outer.reports.append(Report(self.path, body))
                self.send_response(200)
                self.end_headers()
                self.wfile.write(b"{}")

            def log_message(self, *args):
                pass

        self.server = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def wait(self, count, seconds):
        end = time.monotonic() + seconds
        while len(self.reports) < count and time.monotonic() < end:
            time.sleep(0.05)
        return self.reports

    def close(self):
        self.server.shutdown()
        self.server.server_close()


failures = 0


def check(what, ok, detail=""):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what + ("" if ok else f"  {detail}"), flush=True)
    failures += not ok


def frames(event):
    values = event.get("exception", {}).get("values") or [{}]
    return values[0].get("stacktrace", {}).get("frames", [])


def main():
    bin_dir = Path(sys.argv[1])
    exe = ".exe" if os.name == "nt" else ""
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        env = {**os.environ, "QT_QPA_PLATFORM": "offscreen", "HOME": tmp, "USERPROFILE": tmp, "LOCALAPPDATA": tmp,
               "APPDATA": tmp, "XDG_STATE_HOME": f"{tmp}/state", "XDG_CONFIG_HOME": f"{tmp}/config",
               "XDG_CACHE_HOME": f"{tmp}/cache", "FVOYAGER_RUNTIME_DIR": f"{tmp}/run",
               "FV_TEST_SECRET": "SECRET_IN_ENVIRONMENT"}
        named = f"{tmp}/SECRET_FILE.fits"

        def run(program, *args, seconds=20, **more):
            return subprocess.run([str(bin_dir / (program + exe)), *args], env={**env, **more}, capture_output=True,
                                  text=True, timeout=seconds)

        viewer = (bin_dir / ("fvoyager" + exe)).exists()
        programs = [("server", "fvoyager-server", "2", ["--send-reports=true"], {})]
        if viewer:
            programs.insert(0, ("viewer", "fvoyager", "1", [], {"FVOYAGER_REPORTS_SEND": "yes"}))
        receiver = Receiver()
        for label, program, project, on, on_env in programs:
            receiver.reports.clear()
            shutil.rmtree(Path(tmp) / "state", ignore_errors=True)
            r = run(program, "--crash-test")
            check(f"{label}: off until agreed to", r.returncode == 1 and "not on" in r.stderr, r.stderr)
            check(f"{label}: nothing kept or sent when off",
                  not receiver.reports and not list(Path(tmp).rglob("crash-reports")))
            args = [named] if label == "viewer" else ["--root", tmp]
            r = run(program, *on, "--crash-test", *args, **on_env)
            check(f"{label}: crashes", r.returncode not in (0, 1, 2), f"{r.returncode} {r.stderr}")
            reports = receiver.wait(1, 6)
            if not reports:   # caught in the process itself: sent at the next start
                nudge = subprocess.Popen([str(bin_dir / (program + exe)), *on,
                                          *(["--root", tmp] if label == "server" else [])],
                                         env={**env, **on_env}, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                reports = receiver.wait(1, 12)
                nudge.terminate()
                nudge.wait(15)
            check(f"{label}: one report", len(reports) == 1, f"{len(reports)} came")
            if not reports:
                continue
            event = reports[0].event()
            check(f"{label}: to its own project", reports[0].project == project, reports[0].project)
            check(f"{label}: has the crash's stack", len(frames(event)) >= 2, json.dumps(event)[:500])
            check(f"{label}: release named", event.get("release", "").startswith("fvoyager@"), event.get("release"))
            check(f"{label}: small", len(reports[0].body) < 500_000, f"{len(reports[0].body)} bytes")
            check(f"{label}: no breadcrumbs", not event.get("breadcrumbs"), event.get("breadcrumbs"))
            check(f"{label}: no computer name", not event.get("server_name"), event.get("server_name"))
            check(f"{label}: no memory", [kind for kind, _ in reports[0].items] == ["event"],
                  [kind for kind, _ in reports[0].items])
            left = [word for word in (b"SECRET_IN_ENVIRONMENT", b"SECRET_FILE", tmp.encode()) if word in reports[0].body]
            check(f"{label}: no environment, command line or folder of the user's", not left, left)
            print(f"       {len(reports[0].body)} bytes, items {[k for k, _ in reports[0].items]}, "
                  f"{len(frames(event))} frames, "
                  f"{len(event.get('threads', {}).get('values', []))} threads", flush=True)
        receiver.close()

        # Without a network the report waits, and goes out once there is one.
        shutil.rmtree(Path(tmp) / "state", ignore_errors=True)
        run("fvoyager-server", "--send-reports=true", "--crash-test")
        time.sleep(3)
        # Kept where the check "nothing kept or sent when off" looks.
        check("offline: the report is kept", any(Path(tmp).rglob("crash-reports")))
        args = [str(bin_dir / ("fvoyager-server" + exe)), "--send-reports=true", "--root", tmp]
        quiet = {"env": env, "stdout": subprocess.DEVNULL, "stderr": subprocess.DEVNULL}
        offline = subprocess.Popen(args, **quiet)
        time.sleep(3)
        offline.terminate()
        offline.wait(15)
        receiver = Receiver()
        online = subprocess.Popen(args, **quiet)
        reports = receiver.wait(1, 20)
        online.terminate()
        online.wait(15)
        check("offline: the report waits for a network", len(reports) == 1, f"{len(reports)} came")
        receiver.close()
    print("all checks passed" if not failures else f"{failures} check(s) failed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

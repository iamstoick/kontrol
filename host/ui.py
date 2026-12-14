#!/usr/bin/env python3
"""kontrol-ui: local operator dashboard for Kontrol.

Toto has no widget toolkit, so the operator surface lives here on
the host: a loopback-only status page showing kontrol.conf, the
`toto run checkconf.gzv` verdict, and what to run next. Read-only.

  python3 ui.py [--conf kontrol.conf] [--toto toto] [--port 24803]

Routes: GET / (HTML dashboard), GET /api/status (JSON). Binds
127.0.0.1 only. Needs `toto` on PATH (or --toto) and the Toto
runtime library path (LD_LIBRARY_PATH) exactly like any toto run.
"""

import argparse
import html
import json
import os
import subprocess
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer

PAGE = """<!doctype html>
<html><head><meta charset="utf-8"><title>Kontrol</title></head>
<body>
<h1>Kontrol</h1>
<p>{summary}</p>
<h2>Warnings</h2>
<p>{warnings}</p>
<h2>kontrol.conf</h2>
<pre>{conf}</pre>
<h2>checkconf output</h2>
<pre>{check}</pre>
<h2>Next steps</h2>
<pre>toto test                        # full suite
toto run main.gzv                  # loopback demo
toto run checkconf.gzv             # re-validate kontrol.conf</pre>
</body></html>
"""


def run_checkconf(toto_bin: str, workdir: str):
    """Run `toto run checkconf.gzv` in workdir; return (rc, output)."""
    try:
        p = subprocess.run(
            [toto_bin, "run", "checkconf.gzv"],
            cwd=workdir, capture_output=True, text=True, timeout=180,
        )
        return p.returncode, (p.stdout + p.stderr)[-4000:]
    except (OSError, subprocess.TimeoutExpired) as e:
        return 99, f"E: check failed to run: {e}"


def check_status(toto_bin: str, conf_path: str) -> dict:
    try:
        with open(conf_path) as f:
            conf_text = f.read()
    except OSError as e:
        return {"ok": False, "conf_file": conf_path,
                "error": f"cannot read conf: {e}"}
    workdir = os.path.dirname(os.path.abspath(conf_path)) or "."
    rc, out = run_checkconf(toto_bin, workdir)
    lines = out.splitlines()
    summary = next((l for l in lines if l.startswith("screens:")), "")
    warnings = [l for l in lines if l.startswith("warning:")]
    ok = rc == 0 and "Ok(CHECK-OK)" in out
    return {"ok": ok, "conf_file": os.path.abspath(conf_path),
            "summary": summary, "warnings": warnings,
            "check_output": out, "exit_code": rc,
            "conf": conf_text}


class Handler(BaseHTTPRequestHandler):
    server_version = "kontrol-ui/1"

    def _send(self, code: int, ctype: str, body: bytes):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):  # noqa: N802 (http.server naming)
        cfg = self.server.kontrol_cfg  # type: ignore[attr-defined]
        if self.path == "/api/status":
            st = check_status(cfg["toto"], cfg["conf"])
            self._send(200, "application/json",
                       json.dumps(st, indent=2).encode())
        elif self.path == "/":
            st = check_status(cfg["toto"], cfg["conf"])
            if st.get("error"):
                body = f"<h1>Kontrol</h1><p>E: {html.escape(st['error'])}</p>"
                self._send(500, "text/html; charset=utf-8", body.encode())
                return
            warns = "<br>".join(html.escape(w) for w in st["warnings"]) or "none"
            page = PAGE.format(
                summary=html.escape(st["summary"] or "(no summary)"),
                warnings=warns,
                conf=html.escape(st["conf"]),
                check=html.escape(st["check_output"]),
            )
            self._send(200, "text/html; charset=utf-8", page.encode())
        else:
            self._send(404, "text/plain", b"not found")

    def log_message(self, *args):
        pass


def serve(bind: str, port: int, toto_bin: str, conf: str) -> HTTPServer:
    srv = HTTPServer((bind, port), Handler)
    srv.kontrol_cfg = {"toto": toto_bin, "conf": conf}  # type: ignore[attr-defined]
    return srv


def main() -> int:
    ap = argparse.ArgumentParser(description="Kontrol operator dashboard")
    ap.add_argument("--conf", default="kontrol.conf")
    ap.add_argument("--toto", default="toto")
    ap.add_argument("--bind", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=24803)
    args = ap.parse_args()
    srv = serve(args.bind, args.port, args.toto, args.conf)
    print(f"kontrol-ui: http://{args.bind}:{args.port}/ (Ctrl-C to stop)")
    sys.stdout.flush()
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())

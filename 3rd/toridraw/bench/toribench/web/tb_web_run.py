#!/usr/bin/env python3
"""Run the wasm build of toribench in Chrome, one fresh browser per process.

    web/tb_web_run.py --chrome google-chrome --processes 5 --out DIR -- --scene village

Writes DIR/process-N.txt, which `toribench --from DIR` turns into a report. What
follows `--` goes to the program. The page is served with the two headers that
make it cross-origin isolated: without them performance.now moves in steps of
0.1 ms and not 0.005.

Chrome is told to compile with its optimising compiler from the start. Left
alone it swaps code while a contest is running, which charges the first kernels
for the slow version of themselves.
"""

import argparse
import functools
import http.server
import json
import os
import subprocess
import sys
import tempfile
import threading
import urllib.parse


class Handler(http.server.SimpleHTTPRequestHandler):
    result = None
    done = threading.Event()

    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        Handler.result = json.loads(body)
        self.send_response(204)
        self.end_headers()
        Handler.done.set()

    def log_message(self, *_):
        pass


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("--chrome", default="google-chrome")
    ap.add_argument("--site", default=os.path.join(here, "..", "build", "web"))
    ap.add_argument("--processes", type=int, default=5)
    ap.add_argument("--core", type=int, help="Linux: keep the browser on this core")
    ap.add_argument("--timeout", type=int, default=600)
    ap.add_argument("--out", required=True)
    ap.add_argument("rest", nargs="*")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)

    server = http.server.ThreadingHTTPServer(
        ("127.0.0.1", 0), functools.partial(Handler, directory=args.site))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    for p in range(args.processes):
        Handler.done.clear()
        query = urllib.parse.urlencode([("a", a) for a in ["--child", str(p), *args.rest]])
        url = "http://127.0.0.1:%d/tb_web.html?%s" % (server.server_address[1], query)
        with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as profile:
            command = [args.chrome, "--headless=new", "--disable-gpu", "--no-first-run",
                       # Without these a new profile can stop at a question nobody sees.
                       "--no-default-browser-check", "--disable-search-engine-choice-screen",
                       "--password-store=basic",
                       "--disable-extensions", "--disable-background-networking", "--mute-audio",
                       "--js-flags=--no-liftoff --no-wasm-lazy-compilation",
                       "--user-data-dir=" + profile, url]
            if args.core is not None:
                command = ["taskset", "-c", str(args.core)] + command
            browser = subprocess.Popen(command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            finished = Handler.done.wait(args.timeout)
            browser.terminate()
            browser.wait()
        if not finished:
            sys.exit("process %d: nothing after %d s" % (p, args.timeout))
        r = Handler.result
        if r["code"] != 0 or not r["isolated"]:
            sys.exit("process %d failed (code %s, isolated %s):\n%s" % (
                p, r["code"], r["isolated"], "\n".join(r["errors"][-20:])))
        with open(os.path.join(args.out, "process-%d.txt" % p), "w") as f:
            f.write("\n".join(r["lines"]) + "\n")
        print("process %d of %d: %d lines" % (p + 1, args.processes, len(r["lines"])), file=sys.stderr)


main()

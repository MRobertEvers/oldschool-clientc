#!/usr/bin/env python3
"""Gives out the page of v4/platform/web, on 127.0.0.1 alone.

  python3 v4/platform/web/serve.py [--port 8470] [--debug | --page FOLDER] [--recording FILE] [--world PORT]

  /             the page (v4/build/web/page, or another build's)
  /boot         ?manifest=...: which files the client opens by name before it runs, as JSON
  /files/...    those, and what the client asks for as it runs: manifests, revconfigs, scripts
  /recording    the file of --recording. It holds a player's name: nobody else is given it, and no
                browser keeps it, for the next one has the same address
  /world/...    what a server of 2004 on this computer gives out at --world, its web port: its archives
                and the instruments of its songs. It does not let a page read them that is not its own
"""
import argparse, http.server, json, os, re, urllib.error, urllib.parse, urllib.request

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
# build/manifests: those that ./launch makes, a profile's changes in them.
SERVED = ("manifests/", "build/manifests/", "revconfig/", "script/", "config/")
WORLD = re.compile(r"/world(/(crc|(title|config|interface|media|versionlist|textures|wordenc|sounds|models)-?\d+|[\w/-]+\.(sf2|mid)))")


def boot_files(manifest):
    """The manifest and every .ini that is named in one of them, from its own folder. Beside a
    RevConfig v3 looks for the generated roles too, by a name that is written nowhere."""
    found, left = [], [manifest]
    while left:
        path = left.pop()
        if path in found or not path.startswith(SERVED) or not os.path.isfile(os.path.join(ROOT, path)):
            continue
        found.append(path)
        left.append(path[:-len(".ini")] + "_roles.gen.ini")
        with open(os.path.join(ROOT, path), encoding="utf-8", errors="replace") as f:
            for name in re.findall(r"^[^#;=\n]*=\s*(\S+\.ini)\s*$", f.read(), re.M):
                left.append(os.path.normpath(os.path.join(os.path.dirname(path), name)))
    return found


class Handler(http.server.SimpleHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    recording = None
    page = None
    world = None

    def translate_path(self, path):
        path = os.path.normpath(urllib.parse.unquote(urllib.parse.urlsplit(path).path)).lstrip("/")
        if path == "recording":
            return self.recording or "/nowhere"
        if path.startswith("files/"):
            path = path[len("files/"):]
            return os.path.join(ROOT, path) if path.startswith(SERVED) else "/nowhere"
        return os.path.join(self.page, path)

    def do_GET(self):
        asked = urllib.parse.urlsplit(self.path)
        if asked.path == "/boot":
            manifest = urllib.parse.parse_qs(asked.query).get("manifest", [""])[0]
            self.answer("application/json", json.dumps(boot_files(manifest)).encode())
        elif asked.path.startswith("/world/"):
            self.answer_from_world(WORLD.fullmatch(asked.path))
        else:
            super().do_GET()

    def answer_from_world(self, wanted):
        if not wanted or not self.world:
            return self.send_error(404)
        try:
            with urllib.request.urlopen(f"http://127.0.0.1:{self.world}{wanted[1]}", timeout=20) as reply:
                self.answer("application/octet-stream", reply.read())
        except urllib.error.HTTPError as error:
            self.send_error(error.code)
        except OSError:
            self.send_error(502)

    def answer(self, kind, body):
        self.send_response(200)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def end_headers(self):
        is_recording = urllib.parse.urlsplit(self.path).path == "/recording"
        self.send_header("Cache-Control", "no-store" if is_recording else "no-cache")
        super().end_headers()

    def log_message(self, form, *values):
        if len(values) > 1 and str(values[1]).startswith(("4", "5")):
            super().log_message(form, *values)


def main():
    ask = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ask.add_argument("--port", type=int, default=8470)
    ask.add_argument("--debug", action="store_true", help="the page of DEBUG=1")
    ask.add_argument("--page", metavar="FOLDER", help="the page of another build, as v4/build/web_plain/page")
    ask.add_argument("--recording")
    ask.add_argument("--world", type=int, metavar="PORT")
    said = ask.parse_args()
    Handler.page = os.path.abspath(said.page or os.path.join(ROOT, "v4", "build", "web_debug" if said.debug else "web", "page"))
    Handler.recording = said.recording and os.path.abspath(said.recording)
    Handler.world = said.world
    http.server.ThreadingHTTPServer(("127.0.0.1", said.port), Handler).serve_forever()


if __name__ == "__main__":
    main()

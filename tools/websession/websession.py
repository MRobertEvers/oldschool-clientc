#!/usr/bin/env python3
"""
The map editor's web SESSION SERVICE: "the servers are run on the server".

One long-running process on the host that a browser reaches at ONE origin.
It serves the web client (build-web/), lists the revconfigs of ONE content
tree, opens a session for a revconfig -- starts `torirsmaped --revconfig <w>`
(which builds the first pair and boots the game server with the debugger on,
docs/MAPED_SESSIONS.md) or JOINS the one already running for that world on
that tree -- and relays every channel the page needs to the session's
processes on the host's loopback:

  browser (one origin)              service                 host process (loopback)
  /s/<w>/maped/{open,io,close,ping} XHR byte pipe        ->  torirsmaped (the maped wire)
  /s/<w>/js5      WebSocket        raw splice            ->  js5_server on the revision cache (the editor's cache)
  /s/<w>/game     WebSocket        raw splice            ->  torirsserver's game port (play clients: game + JS5)
  /s/<w>/dap      WebSocket        message relay + token ->  torirsserver's DAP port (session.json debug)
  /s/<w>/lsp      WebSocket        message relay         ->  runescript-lsp --content-root <tree> --world <w> (stdio)
  /s/<w>/boot/... GET              files of the repository (manifests, revconfigs) the page boots
  /s/<w>/<file>   GET              build-web/<file> (the page, the wasm, the Script panel)
  /api/...        JSON             revconfigs, sessions, open, close, state

Why a separate process and not more io_server: io_server is a C file server
whose one worker thread serves one request at a time (its /maped/ proxy holds
it up to 250 ms per wait); this service supervises child processes (spawn,
join, idle stop), keeps several long-lived relays open at once (DAP, LSP,
WebSocket splices) and decides who may use them. That is an event loop with
subprocesses, which Python's standard library has and the C server does not.
It needs nothing beyond the standard library, and runs where a world build
already needs Python 3 (WSL, Linux, macOS, Windows).

SECURITY. Whoever reaches this service can write the content tree, run a
build (make, sscompile: code paths the user controls) and run scripts on the
game server. So: it binds 127.0.0.1 by default; every request needs the
service's token (printed on its start line; `?token=` once sets an HttpOnly
SameSite=Strict cookie); the Host header must name this service (DNS
rebinding) and an Origin, when sent, must be this origin (cross-site
requests); a non-loopback bind is refused unless --public-host names the
host the browser uses. No accounts: one token, one content tree.
Never expose it unauthenticated. File paths from the browser are resolved
under their root (no '..', no absolute path, no symlink escape): resolve_under.

Usage:
  python3 tools/websession/websession.py [--port 8097] [--host 127.0.0.1]
      [--content-dir OSRS-Content/osrs-content] [--repo-root .] [--web-root build-web]
      [--bin-dir src/<obj>_opt] [--lsp tools/runescript-lsp/runescript-lsp]
      [--token T] [--idle-minutes N] [--public-host name:port]
"""

import argparse
import asyncio
import base64
import collections
import gzip
import hashlib
import hmac
import json
import mimetypes
import os
import posixpath
import re
import secrets
import signal
import socket
import sys
import time
import urllib.parse

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))

COOKIE = "torirs_websession"
WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
WORLD_RE = re.compile(r"^[a-z][a-z0-9_]{1,39}$")
LABELLED_RE = re.compile(r"^osrs[0-9]+$")
HEAD_MAX = 64 * 1024
BODY_MAX = 16 * 1024 * 1024
PIPE_WAIT_MAX_MS = 250
PIPE_IDLE_S = 120
PIPE_READ_MAX = 4 * 1024 * 1024


# ---- paths ----------------------------------------------------------------------


class PathRefused(Exception):
    pass


def resolve_under(root, rel):
    """`rel` (a path from the browser, '/'-separated) as a real path inside
    `root`. Refused: empty, absolute (/x, \\x, C:), a '..' or '.' part, a
    backslash or NUL, and anything whose resolved path (symlinks followed)
    is not inside the resolved root."""
    if not isinstance(rel, str) or rel == "":
        raise PathRefused("an empty path")
    if "\x00" in rel or "\\" in rel:
        raise PathRefused("a backslash or NUL in the path")
    if rel.startswith("/") or re.match(r"^[A-Za-z]:", rel):
        raise PathRefused("an absolute path")
    parts = rel.split("/")
    for part in parts:
        if part in ("..", "."):
            raise PathRefused("a '..' or '.' in the path")
    root_real = os.path.realpath(root)
    joined = os.path.realpath(os.path.join(root_real, *[p for p in parts if p]))
    if joined != root_real and not joined.startswith(root_real.rstrip(os.sep) + os.sep):
        raise PathRefused("the path leaves its root (a symlink?)")
    return joined


def norm_path(path):
    """A resolved path in session.json's spelling: '/' separators."""
    return os.path.realpath(path).replace("\\", "/")


# ---- processes -------------------------------------------------------------------


def pid_alive(pid):
    if not isinstance(pid, int) or pid <= 0:
        return False
    if os.name == "nt":
        import ctypes

        handle = ctypes.windll.kernel32.OpenProcess(0x1000, False, pid)  # QUERY_LIMITED_INFORMATION
        if not handle:
            return False
        code = ctypes.c_ulong()
        ctypes.windll.kernel32.GetExitCodeProcess(handle, ctypes.byref(code))
        ctypes.windll.kernel32.CloseHandle(handle)
        return code.value == 259  # STILL_ACTIVE
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


def free_port(host="127.0.0.1"):
    s = socket.socket()
    s.bind((host, 0))
    port = s.getsockname()[1]
    s.close()
    return port


def exe(name):
    return name + ".exe" if os.name == "nt" else name


def find_bin_dir(repo):
    """The object folder holding the newest torirsmaped: src/<obj>_opt/."""
    best = None
    src = os.path.join(repo, "src")
    try:
        names = os.listdir(src)
    except OSError:
        return None
    for name in names:
        candidate = os.path.join(src, name, exe("torirsmaped"))
        if os.path.isfile(candidate):
            mtime = os.path.getmtime(candidate)
            if best is None or mtime > best[0]:
                best = (mtime, os.path.join(src, name))
    return best[1] if best else None


# ---- the content tree ------------------------------------------------------------


def list_revconfigs(content_root, repo_root):
    """Every pack/<name>/ with its pack_revconfig_<name>.ini, sorted."""
    out = []
    pack = os.path.join(content_root, "pack")
    try:
        names = sorted(os.listdir(pack))
    except OSError:
        return out
    for name in names:
        if not WORLD_RE.match(name):
            continue
        if not os.path.isfile(os.path.join(pack, name, "pack_revconfig_%s.ini" % name)):
            continue
        out.append({
            "name": name,
            "kind": "frozen revision" if LABELLED_RE.match(name) else "own",
            "client_revconfig": os.path.isfile(
                os.path.join(repo_root, "revconfig", name, "client_revconfig_%s.ini" % name)),
        })
    return out


def read_ini(path):
    sections = collections.OrderedDict()
    section = ""
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for raw in f:
            line = raw.strip()
            if not line or line[0] in ";#":
                continue
            if line.startswith("[") and "]" in line:
                section = line[1:line.index("]")]
                sections.setdefault(section, collections.OrderedDict())
                continue
            if "=" in line:
                k, v = line.split("=", 1)
                sections.setdefault(section, collections.OrderedDict())[k.strip()] = v.strip()
    return sections


def compile_set(content_root, world):
    """The script files the revconfig compiles: the .rs2 lines of
    pack/<w>/script.packsources, which names every file it builds (one path from
    the content root per line). Content-relative paths, sorted. A folder or
    `<official> -> <copy>` line is the old form: `error` names it."""
    sources = os.path.join(content_root, "pack", world, "script.packsources")
    files = set()
    try:
        with open(sources, "r", encoding="utf-8", errors="replace") as f:
            lines = f.read().splitlines()
    except OSError:
        return {"files": []}
    for n, raw in enumerate(lines, 1):
        line = raw.strip()
        if not line or line.startswith(("//", ";", "#")):
            continue
        if " -> " in line or line.endswith("/"):
            return {"files": [], "error": "pack/%s/script.packsources:%d: \"%s\" is the old form; a world's lists "
                                         "name every file, one per line" % (world, n, line)}
        if line.endswith(".rs2"):
            files.add(line)
    return {"files": sorted(files)}


def listed_files(content_root, world):
    """Every file pack/<w>/*.packsources names (paths from the content root),
    read now: the editor names a new file in its list as it saves it, so a
    long-running service never keeps an old reading (tools/world_lists.py
    caches its readings for one-shot tools)."""
    out = set()
    pack = os.path.join(content_root, "pack", world)
    try:
        names = sorted(f for f in os.listdir(pack) if f.endswith(".packsources"))
    except OSError:
        return out
    for name in names:
        with open(os.path.join(pack, name), "r", encoding="utf-8", errors="replace") as f:
            for raw in f:
                line = raw.strip()
                if line and not line.startswith(("//", ";", "#")):
                    out.add(line)
    return out


# ---- WebSocket (RFC 6455, the server side) -----------------------------------------


def ws_accept(key):
    return base64.b64encode(hashlib.sha1((key + WS_GUID).encode()).digest()).decode()


def ws_frame(opcode, payload):
    head = bytearray([0x80 | opcode])
    n = len(payload)
    if n < 126:
        head.append(n)
    elif n < 65536:
        head.append(126)
        head += n.to_bytes(2, "big")
    else:
        head.append(127)
        head += n.to_bytes(8, "big")
    return bytes(head) + payload


class WebSocket:
    def __init__(self, reader, writer):
        self.reader = reader
        self.writer = writer
        self.closed = False

    async def recv(self):
        """(opcode, bytes) of the next whole message; None once closed."""
        message = bytearray()
        opcode = None
        while True:
            try:
                b0, b1 = await self.reader.readexactly(2)
                n = b1 & 0x7F
                if n == 126:
                    n = int.from_bytes(await self.reader.readexactly(2), "big")
                elif n == 127:
                    n = int.from_bytes(await self.reader.readexactly(8), "big")
                if n > BODY_MAX:
                    return None
                mask = await self.reader.readexactly(4) if b1 & 0x80 else None
                data = bytearray(await self.reader.readexactly(n))
            except (asyncio.IncompleteReadError, ConnectionError):
                return None
            if mask:
                for i in range(len(data)):
                    data[i] ^= mask[i & 3]
            op = b0 & 0x0F
            if op == 8:
                await self.close()
                return None
            if op == 9:
                await self.send_raw(10, bytes(data))
                continue
            if op == 10:
                continue
            if op != 0:
                opcode = op
            message += data
            if b0 & 0x80:
                return opcode, bytes(message)

    async def send_raw(self, opcode, payload):
        if self.closed:
            return
        try:
            self.writer.write(ws_frame(opcode, payload))
            await self.writer.drain()
        except ConnectionError:
            self.closed = True

    async def send_text(self, text):
        await self.send_raw(1, text.encode("utf-8") if isinstance(text, str) else text)

    async def close(self):
        if not self.closed:
            try:
                self.writer.write(ws_frame(8, b""))
                await self.writer.drain()
            except ConnectionError:
                pass
            self.closed = True
        try:
            self.writer.close()
        except Exception:
            pass


# ---- content-length framing (DAP and LSP share it) ----------------------------------


async def read_framed(reader):
    """One `Content-Length: N\\r\\n\\r\\n<body>` message; None at the end."""
    length = None
    while True:
        try:
            line = await reader.readline()
        except (ConnectionError, ValueError):
            return None
        if not line:
            return None
        line = line.strip()
        if not line:
            if length is None:
                continue
            break
        name, _, value = line.decode("latin-1").partition(":")
        if name.strip().lower() == "content-length":
            length = int(value.strip())
    try:
        return await reader.readexactly(length)
    except (asyncio.IncompleteReadError, ConnectionError):
        return None


def framed(body):
    return b"Content-Length: %d\r\n\r\n" % len(body) + body


# ---- HTTP ---------------------------------------------------------------------------


class Request:
    def __init__(self, method, target, version, headers, body):
        self.method = method
        self.target = target
        self.version = version
        self.headers = headers  # lower-case name -> value
        self.body = body
        parsed = urllib.parse.urlsplit(target)
        self.path = urllib.parse.unquote(parsed.path)
        self.query = urllib.parse.parse_qs(parsed.query, keep_blank_values=True)
        self.raw_query = parsed.query

    def q(self, name, default=None):
        v = self.query.get(name)
        return v[0] if v else default

    def cookie(self, name):
        for part in self.headers.get("cookie", "").split(";"):
            k, _, v = part.strip().partition("=")
            if k == name:
                return v
        return None


async def read_request(reader):
    try:
        head = await reader.readuntil(b"\r\n\r\n")
    except (asyncio.IncompleteReadError, asyncio.LimitOverrunError, ConnectionError):
        return None
    lines = head.decode("latin-1").split("\r\n")
    try:
        method, target, version = lines[0].split(" ", 2)
    except ValueError:
        return None
    headers = {}
    for line in lines[1:]:
        if ":" in line:
            k, v = line.split(":", 1)
            headers[k.strip().lower()] = v.strip()
    body = b""
    length = int(headers.get("content-length", "0") or 0)
    if length > BODY_MAX:
        return None
    if length:
        try:
            body = await reader.readexactly(length)
        except (asyncio.IncompleteReadError, ConnectionError):
            return None
    return Request(method, target, version, headers, body)


def asset_tag(etag):
    """The short version a page names a file of its build by."""
    return hashlib.sha1(etag.encode("utf-8")).hexdigest()[:12]


# The most files one boot-etags answer lists (a listing cut short says so:
# the page then asks for the rest one by one, as before).
BOOT_ETAGS_MAX = 4000
# The most groups and files a boot-reads list keeps (a first scene and the
# boot's loaders read a few hundred groups).
BOOT_READS_MAX = 8000
BOOT_READS_FILES_MAX = 400


class Response:
    def __init__(self, status=200, body=b"", content_type="text/plain; charset=utf-8", headers=None):
        self.status = status
        self.body = body.encode("utf-8") if isinstance(body, str) else body
        self.content_type = content_type
        self.headers = headers or []


def json_response(obj, status=200):
    return Response(status, json.dumps(obj, indent=1), "application/json")


REASONS = {200: "OK", 204: "No Content", 303: "See Other", 304: "Not Modified", 400: "Bad Request", 401: "Unauthorized",
           403: "Forbidden", 404: "Not Found", 405: "Method Not Allowed", 409: "Conflict", 410: "Gone",
           421: "Misdirected Request", 500: "Internal Server Error", 502: "Bad Gateway",
           503: "Service Unavailable"}


async def write_response(writer, res, keep_alive):
    head = ["HTTP/1.1 %d %s" % (res.status, REASONS.get(res.status, "Status")),
            "Content-Length: %d" % len(res.body),
            "X-Content-Type-Options: nosniff",
            "Connection: %s" % ("keep-alive" if keep_alive else "close")]
    # Nothing is stored unless the response says how (the page's files do:
    # static_file); an API answer or a refusal is never reused.
    if not any(h.lower().startswith("cache-control:") for h in res.headers):
        head.append("Cache-Control: no-store")
    if res.body or res.status not in (204, 303, 304):
        head.append("Content-Type: %s" % res.content_type)
    head += res.headers
    writer.write(("\r\n".join(head) + "\r\n\r\n").encode("latin-1") + res.body)
    await writer.drain()


# ---- the maped pipe (the wasm editor's synchronous-XHR link) ----------------------------


class MapedPipe:
    """One TCP connection to an editor server, driven by XHRs: io writes the
    request body and answers everything the server said since (after waiting
    up to `wait` ms for the first byte). The same routes as io_server's
    /maped/ proxy (src/ioserver/io_maped_proxy.c), which editor_host_remote.c
    and maped_wire.mjs speak; ids are random, never sequential."""

    def __init__(self, pipe_id, session, reader, writer):
        self.id = pipe_id
        self.session = session
        self.reader = reader
        self.writer = writer
        self.buffer = bytearray()
        self.event = asyncio.Event()
        self.peer_closed = False
        self.last_used = time.monotonic()
        self.task = asyncio.ensure_future(self._pump())

    async def _pump(self):
        try:
            while True:
                chunk = await self.reader.read(65536)
                if not chunk:
                    break
                self.buffer += chunk
                self.event.set()
        except (ConnectionError, OSError):
            pass
        self.peer_closed = True
        self.event.set()

    async def io(self, body, wait_ms):
        self.last_used = time.monotonic()
        if body:
            try:
                self.writer.write(body)
                await self.writer.drain()
            except (ConnectionError, OSError):
                self.peer_closed = True
        if not self.buffer and not self.peer_closed and wait_ms > 0:
            self.event.clear()
            try:
                await asyncio.wait_for(self.event.wait(), wait_ms / 1000.0)
            except asyncio.TimeoutError:
                pass
        out = bytes(self.buffer[:PIPE_READ_MAX])
        del self.buffer[:len(out)]
        return out

    def close(self):
        self.task.cancel()
        try:
            self.writer.close()
        except Exception:
            pass


class SyncState:
    """One tagged editor-wire connection (Service.maped_ws), by byte offset
    (u32, wrapping) in both directions: every byte the server said since the
    page's last blocking read (so that read can answer it again, and the
    socket's copy is dropped by the page), and the next byte the server takes
    from the page (so a repeat is skipped)."""

    def __init__(self, key, session, server_reader, server_writer):
        self.id = key
        self.session = session
        self.writer = server_writer
        self.up_next = 0
        self.down_base = 0
        self.down_buf = bytearray()
        self.down_total = 0
        self.closed = False
        self.event = asyncio.Event()
        self.sink = None
        self.last_used = time.monotonic()
        self.task = asyncio.ensure_future(self._pump(server_reader))

    async def _pump(self, reader):
        try:
            while True:
                data = await reader.read(65536)
                if not data:
                    break
                offset = self.down_total
                self.down_buf += data
                # Only a blocking read acknowledges; with none for a while the
                # page has had the socket's copies: keep the last 8 MB.
                if len(self.down_buf) > 8 * 1024 * 1024:
                    drop = len(self.down_buf) - 8 * 1024 * 1024
                    del self.down_buf[:drop]
                    self.down_base = (self.down_base + drop) & 0xFFFFFFFF
                self.down_total = (self.down_total + len(data)) & 0xFFFFFFFF
                self.event.set()
                if self.sink:
                    self.sink(offset.to_bytes(4, "little") + data)
        except (ConnectionError, OSError):
            pass
        self.closed = True
        self.event.set()

    def attach(self, sink):
        """The page's socket: every byte from now on, tagged. Earlier ones
        reached the page by a blocking read or reach it by the next."""
        self.sink = sink

    def up(self, offset, data):
        skip = (self.up_next - offset) & 0xFFFFFFFF
        if skip >= 0x80000000 or skip >= len(data):
            return  # all seen (a gap cannot happen: the page resends from its oldest unacknowledged)
        data = data[skip:]
        self.up_next = (self.up_next + len(data)) & 0xFFFFFFFF
        try:
            self.writer.write(data)
        except (ConnectionError, OSError, RuntimeError):
            self.closed = True

    async def read_from(self, frm, wait_ms):
        # The page has every byte before `frm`: forget them.
        have = (frm - self.down_base) & 0xFFFFFFFF
        if have < 0x80000000:
            drop = min(have, len(self.down_buf))
            del self.down_buf[:drop]
            self.down_base = (self.down_base + drop) & 0xFFFFFFFF
        if not self.down_buf and not self.closed and wait_ms > 0:
            self.event.clear()
            try:
                await asyncio.wait_for(self.event.wait(), wait_ms / 1000.0)
            except asyncio.TimeoutError:
                pass
        return bytes(self.down_buf[:PIPE_READ_MAX])

    def close(self):
        self.closed = True
        self.task.cancel()
        try:
            self.writer.close()
        except Exception:
            pass


# ---- sessions ---------------------------------------------------------------------------


class Session:
    """One revconfig's editor server, spawned here or joined."""

    def __init__(self, service, world):
        self.service = service
        self.world = world
        self.proc = None
        self.spawned = False
        self.maped_port = 0
        self.state = "stopped"
        self.reason = ""
        self.info = {}
        self.attached = 0
        self.last_activity = time.monotonic()
        self.log_path = os.path.join(service.state_dir, "logs", "%s.maped.log" % world)
        self.breakpoints = {}
        # Play tabs handed out (/play): each its own account (play_account).
        self.play_tabs = 0
        self.opening = None
        # The session's one language server (SharedLsp), shared by every
        # page: indexing the world takes seconds, paid once per session.
        self.lsp = None

    def touch(self):
        self.last_activity = time.monotonic()

    def attach(self):
        self.attached += 1
        self.touch()

    def detach(self):
        self.attached = max(0, self.attached - 1)
        self.touch()

    def find_session_json(self):
        """The live session.json for this world on this content tree."""
        root = os.path.join(self.service.repo_root, "build", "sessions")
        want = norm_path(self.service.content_root)
        try:
            names = os.listdir(root)
        except OSError:
            return None
        for name in names:
            if name != self.world and not name.startswith(self.world + "@"):
                continue
            path = os.path.join(root, name, "session.json")
            try:
                with open(path, "r", encoding="utf-8") as f:
                    info = json.load(f)
            except (OSError, ValueError):
                continue
            if info.get("world") != self.world:
                continue
            if norm_path(info.get("content_root", "")) != want:
                continue
            if not pid_alive((info.get("pids") or {}).get("torirsmaped", 0)):
                continue
            return info
        return None

    def refresh(self):
        info = self.find_session_json()
        if info:
            self.info = info
            self.maped_port = int((info.get("ports") or {}).get("maped", 0) or self.maped_port)
            server = info.get("server", "")
            self.state = {"running": "running", "building": "building", "booting": "booting",
                          "stopped": "running", "failed": "failed"}.get(server, "running")
            if server == "failed":
                self.reason = "the game server failed (its log is in %s/logs)" % info.get("session_dir", "?")
            elif server == "stopped":
                self.reason = "the editor server runs; its game server is stopped"
            else:
                self.reason = ""
        elif self.proc is not None and self.proc.returncode is not None:
            if self.state not in ("failed", "stopped"):
                self.state = "failed"
                self.reason = self.reason or "the editor server exited (code %s); see %s" % (
                    self.proc.returncode, self.log_path)
        elif self.proc is None and self.state in ("running", "building", "booting"):
            self.state = "stopped"
            self.reason = "the session ended"
        return self

    def progress(self):
        """The newest line the session wrote: the pair build's progress."""
        candidates = [self.log_path]
        session_dir = self.info.get("session_dir")
        if session_dir and os.path.isdir(os.path.join(session_dir, "logs")):
            for n in os.listdir(os.path.join(session_dir, "logs")):
                candidates.append(os.path.join(session_dir, "logs", n))
        newest = None
        for c in candidates:
            try:
                m = os.path.getmtime(c)
            except OSError:
                continue
            if newest is None or m > newest[0]:
                newest = (m, c)
        if not newest:
            return ""
        try:
            with open(newest[1], "rb") as f:
                f.seek(0, 2)
                size = f.tell()
                f.seek(max(0, size - 4096))
                tail = f.read().decode("utf-8", "replace").splitlines()
        except OSError:
            return ""
        lines = [l for l in tail if l.strip()]
        return "%s: %s" % (os.path.basename(newest[1]), lines[-1][:300]) if lines else ""

    def public(self):
        self.refresh()
        ports = dict(self.info.get("ports") or {})
        return {
            "world": self.world,
            "state": self.state,
            "reason": self.reason,
            "spawned_here": self.spawned,
            "attached": self.attached,
            "ports": ports,
            "pair_generation": self.info.get("pair_generation"),
            "server": self.info.get("server"),
            "session_dir": self.info.get("session_dir"),
            "content_root": norm_path(self.service.content_root),
            "progress": self.progress(),
            # "" when the Script panel's language server can run here; else
            # why not (a page's completion would otherwise just never answer).
            "language_server": self.service.lsp_missing(),
        }

    async def open(self):
        """Join the running session, or start one. Idempotent."""
        if self.opening:
            return await self.opening
        self.opening = asyncio.ensure_future(self._open())
        try:
            return await self.opening
        finally:
            self.opening = None

    async def _open(self):
        self.refresh()
        if self.info and self.maped_port and self.state != "failed" and self.find_session_json():
            return True
        if self.proc is not None and self.proc.returncode is None and self.maped_port:
            return True
        svc = self.service
        os.makedirs(os.path.dirname(self.log_path), exist_ok=True)
        port_file = os.path.join(svc.state_dir, "%s.port" % self.world)
        for p in (port_file, port_file + ".refused"):
            try:
                os.remove(p)
            except OSError:
                pass
        argv = svc.maped_argv(self.world, port_file)
        env = svc.maped_env()
        self.state = "starting"
        self.reason = ""
        log = open(self.log_path, "ab")
        try:
            self.proc = await asyncio.create_subprocess_exec(
                *argv, cwd=svc.repo_root, env=env, stdin=asyncio.subprocess.DEVNULL, stdout=log, stderr=log)
        except OSError as e:
            log.close()
            self.state = "failed"
            self.reason = "cannot start %s: %s" % (argv[0], e)
            return False
        log.close()
        self.spawned = True
        deadline = time.monotonic() + svc.start_timeout
        while time.monotonic() < deadline:
            if os.path.exists(port_file + ".refused"):
                with open(port_file + ".refused", "r", encoding="utf-8", errors="replace") as f:
                    self.reason = f.read().strip()
                await self._reap()
                # Held by another live session on this tree: join it.
                if self.find_session_json():
                    self.spawned = False
                    self.proc = None
                    self.refresh()
                    return True
                self.state = "failed"
                return False
            try:
                with open(port_file, "r") as f:
                    text = f.read().strip()
                if text:
                    self.maped_port = int(text)
                    self.state = "building"
                    self.touch()
                    return True
            except (OSError, ValueError):
                pass
            if self.proc.returncode is not None:
                self.state = "failed"
                self.reason = "the editor server exited (code %s) before it listened; see %s" % (
                    self.proc.returncode, self.log_path)
                return False
            await asyncio.sleep(0.2)
        self.state = "failed"
        self.reason = "the editor server did not listen within %d s; see %s" % (svc.start_timeout, self.log_path)
        await self.stop()
        return False

    async def _reap(self):
        if self.proc is not None:
            try:
                await asyncio.wait_for(self.proc.wait(), 5)
            except asyncio.TimeoutError:
                pass

    async def stop(self):
        """Stop the editor server this service started (it stops its game
        server). A joined session is not ours to stop."""
        if self.proc is None or self.proc.returncode is not None:
            self.proc = None
            self.spawned = False
            self.state = "stopped"
            return
        try:
            self.proc.terminate()
        except ProcessLookupError:
            pass
        try:
            await asyncio.wait_for(self.proc.wait(), 10)
        except asyncio.TimeoutError:
            self.proc.kill()
            await self.proc.wait()
        self.proc = None
        self.spawned = False
        self.state = "stopped"
        self.reason = "stopped"
        self.info = {}
        self.maped_port = 0
        if self.lsp is not None:
            self.lsp.stop()
            self.lsp = None


class SharedLsp:
    """One runescript-lsp for a session, shared by every page's WebSocket.

    A language server serves one client and indexes the world when it starts
    (about ten seconds for torirs): one per page made every page wait that
    long before its first completion. Here it is started once, initialized
    once, and kept while the session runs. Each page's requests get ids of
    the server's own (answers go back to the page that asked, with its id);
    its `initialize` is answered with the server's first answer; notifications
    the server sends (diagnostics) go to every page. A document two pages
    have open is opened once and closed when the last one closes it, its
    versions counted here."""

    def __init__(self, argv, cwd):
        self.argv = argv
        self.cwd = cwd
        self.proc = None
        self.ready = None
        self.init_result = None
        self.clients = {}
        self.next_client = 1
        self.next_id = 1
        self.pending = {}
        self.open_count = {}
        self.versions = {}
        self.reader = None

    async def ensure(self):
        if self.proc is not None and self.proc.returncode is None and self.ready is not None:
            await self.ready
            return
        self.proc = await asyncio.create_subprocess_exec(
            *self.argv, cwd=self.cwd, stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.DEVNULL)
        self.pending = {}
        self.open_count = {}
        self.versions = {}
        loop = asyncio.get_running_loop()
        self.ready = loop.create_future()
        self.reader = asyncio.ensure_future(self.read_loop())
        first = self.new_id()
        self.pending[first] = (None, None)
        self.write({"jsonrpc": "2.0", "id": first, "method": "initialize",
                    "params": {"processId": None, "rootUri": None, "capabilities": {"textDocument": {
                        "publishDiagnostics": {}, "hover": {"contentFormat": ["plaintext", "markdown"]},
                        "definition": {}, "completion": {}}}}})
        await self.ready

    def new_id(self):
        self.next_id += 1
        return self.next_id

    def write(self, msg):
        if self.proc is None or self.proc.stdin is None:
            return
        try:
            self.proc.stdin.write(framed(json.dumps(msg).encode("utf-8")))
        except (ConnectionError, RuntimeError):
            pass

    async def read_loop(self):
        while True:
            body = await read_framed(self.proc.stdout)
            if body is None:
                break
            try:
                msg = json.loads(body)
            except ValueError:
                continue
            if "id" in msg and "method" not in msg:
                cid, their_id = self.pending.pop(msg["id"], (None, None))
                if cid is None:
                    if not self.ready.done():
                        self.init_result = msg.get("result")
                        self.write({"jsonrpc": "2.0", "method": "initialized", "params": {}})
                        self.ready.set_result(True)
                    continue
                ws = self.clients.get(cid)
                if ws is not None:
                    msg["id"] = their_id
                    await ws.send_text(json.dumps(msg))
            elif "id" in msg:
                # A request of the server's own (progress, registration):
                # answered here, for every page.
                self.write({"jsonrpc": "2.0", "id": msg["id"], "result": None})
            else:
                for ws in list(self.clients.values()):
                    await ws.send_text(json.dumps(msg))
        if self.ready is not None and not self.ready.done():
            self.ready.set_result(False)
        for ws in list(self.clients.values()):
            await ws.close()

    def from_client(self, cid, docs, msg):
        method = msg.get("method")
        params = msg.get("params") or {}
        if "id" in msg and method is None:
            return None  # an answer to a request this relay already answered
        if method == "initialize":
            return {"jsonrpc": "2.0", "id": msg.get("id"), "result": self.init_result}
        if method in ("initialized", "exit"):
            return None
        if method == "shutdown":
            return {"jsonrpc": "2.0", "id": msg.get("id"), "result": None}
        if method == "textDocument/didOpen":
            uri = params["textDocument"]["uri"]
            docs.add(uri)
            self.open_count[uri] = self.open_count.get(uri, 0) + 1
            self.versions[uri] = self.versions.get(uri, 0) + 1
            if self.open_count[uri] == 1:
                params["textDocument"]["version"] = self.versions[uri]
                self.write(msg)
            else:
                self.write({"jsonrpc": "2.0", "method": "textDocument/didChange", "params": {
                    "textDocument": {"uri": uri, "version": self.versions[uri]},
                    "contentChanges": [{"text": params["textDocument"].get("text", "")}]}})
            return None
        if method == "textDocument/didChange":
            uri = params["textDocument"]["uri"]
            self.versions[uri] = self.versions.get(uri, 0) + 1
            params["textDocument"]["version"] = self.versions[uri]
            self.write(msg)
            return None
        if method == "textDocument/didClose":
            uri = params["textDocument"]["uri"]
            docs.discard(uri)
            self.close_doc(uri)
            return None
        if "id" in msg:
            ours = self.new_id()
            self.pending[ours] = (cid, msg["id"])
            msg["id"] = ours
        self.write(msg)
        return None

    def close_doc(self, uri):
        left = self.open_count.get(uri, 0) - 1
        if left > 0:
            self.open_count[uri] = left
            return
        self.open_count.pop(uri, None)
        self.write({"jsonrpc": "2.0", "method": "textDocument/didClose", "params": {"textDocument": {"uri": uri}}})

    async def serve(self, ws):
        await self.ensure()
        cid = self.next_client
        self.next_client += 1
        self.clients[cid] = ws
        docs = set()
        try:
            while True:
                got = await ws.recv()
                if got is None:
                    break
                try:
                    msg = json.loads(got[1])
                except ValueError:
                    continue
                answer = self.from_client(cid, docs, msg)
                if answer is not None:
                    await ws.send_text(json.dumps(answer))
                if self.proc is not None and self.proc.stdin is not None:
                    try:
                        await self.proc.stdin.drain()
                    except ConnectionError:
                        break
        finally:
            self.clients.pop(cid, None)
            for uri in docs:
                self.close_doc(uri)
            for key, (owner, _) in list(self.pending.items()):
                if owner == cid:
                    self.pending.pop(key, None)

    def stop(self):
        if self.proc is not None and self.proc.returncode is None:
            try:
                self.proc.kill()
            except ProcessLookupError:
                pass
        self.proc = None
        self.ready = None


# ---- the service ------------------------------------------------------------------------


class Service:
    def __init__(self, args):
        self.args = args
        self.repo_root = os.path.realpath(args.repo_root)
        self.content_root = os.path.realpath(args.content_dir if os.path.isabs(args.content_dir)
                                             else os.path.join(self.repo_root, args.content_dir))
        self.web_root = os.path.realpath(args.web_root if os.path.isabs(args.web_root)
                                         else os.path.join(self.repo_root, args.web_root))
        self.state_dir = os.path.join(self.repo_root, "build", "websession")
        self.bin_dir = os.path.realpath(args.bin_dir) if args.bin_dir else find_bin_dir(self.repo_root)
        self.lsp = args.lsp or os.path.join(self.repo_root, "tools", "runescript-lsp", exe("runescript-lsp"))
        self.token = args.token or os.environ.get("TORIRS_WEBSESSION_TOKEN") or secrets.token_hex(16)
        self.port = args.port
        self.host = args.host
        self.idle_s = args.idle_minutes * 60 if args.idle_minutes else 0
        self.start_timeout = args.start_timeout
        self.sessions = {}
        self.pipes = {}
        self.syncs = {}
        self.js5 = {}
        # (path, mtime_ns, size) -> a future of the file's gzip (static_file)
        self.gzip_cache = {}
        self.allowed_hosts = set()
        self.server = None

    # -- policy --

    def set_port(self, port):
        self.port = port
        self.allowed_hosts = {"127.0.0.1:%d" % port, "localhost:%d" % port, "[::1]:%d" % port}
        for h in self.args.public_host or []:
            self.allowed_hosts.add(h.lower())

    def host_ok(self, req):
        return req.headers.get("host", "").lower() in self.allowed_hosts

    def origin_ok(self, req):
        origin = req.headers.get("origin")
        if not origin or origin == "null":
            return origin is None
        host = urllib.parse.urlsplit(origin).netloc.lower()
        return host in self.allowed_hosts

    def token_ok(self, req):
        given = req.cookie(COOKIE) or ""
        auth = req.headers.get("authorization", "")
        if auth.lower().startswith("bearer "):
            given = auth[7:].strip()
        return bool(given) and hmac.compare_digest(given.encode(), self.token.encode())

    # -- sessions --

    def session(self, world):
        if not WORLD_RE.match(world or ""):
            return None
        s = self.sessions.get(world)
        if s is None:
            s = self.sessions[world] = Session(self, world)
        return s

    def maped_argv(self, world, port_file):
        if self.args.maped_cmd:
            argv = list(self.args.maped_cmd)
        else:
            argv = [os.path.join(self.bin_dir or "", exe("torirsmaped"))]
        argv += ["0", "--port-file", port_file, "--content-dir", self.content_root,
                "--repo-root", self.repo_root, "--revconfig", world]
        if self.args.read_only:
            argv.append("--read-only")
        return argv

    def maped_env(self):
        """The editor server's environment: the game server and js5_server of
        the same object folder as torirsmaped (its defaults name src/build_opt/),
        and the same folder for the make its pair builds run -- as the live
        tests start it (src/maped/test/live_e2e/run.sh). What the service's own
        environment already says wins."""
        env = dict(os.environ)
        # No native play client on a host that serves browsers: play is a tab.
        env["TORIRSMAPED_LIVE_PLAY_BIN"] = ""
        env.setdefault("TORIRSMAPED_LIVE_IO_BIN", "")
        if self.bin_dir and not self.args.maped_cmd:
            env.setdefault("TORIRSMAPED_LIVE_SERVER_BIN", os.path.join(self.bin_dir, exe("torirsserver")))
            env.setdefault("TORIRSMAPED_LIVE_JS5_BIN", os.path.join(self.bin_dir, exe("js5_server")))
            base = os.path.basename(self.bin_dir.rstrip("/\\"))
            if base.endswith("_opt") and "MAKEFLAGS" not in env:
                env["MAKEFLAGS"] = "PLATFORM_OBJ_BASE=%s" % base[:-4]
        return env

    def world_revision(self, world):
        """The revision a world is built on, and its cache folder."""
        try:
            ini = read_ini(os.path.join(self.content_root, "pack", world, "server_revconfig_%s.ini" % world))
        except OSError:
            ini = {}
        rev = ""
        for sec in ini.values():
            for k, v in sec.items():
                if k in ("rev", "revision", "wire") and re.match(r"^osrs[0-9]+$", v):
                    rev = v
        if not rev and LABELLED_RE.match(world):
            rev = world
        return rev or "osrs243"

    def editor_manifest(self, world):
        """build/websession/manifests/manifest_<w>_mapeditor.ini: the editor
        manifest with this world's client revconfig, written once per open."""
        rev = self.world_revision(world)
        base = os.path.join(self.repo_root, "manifests", "manifest_%s_mapeditor.ini" % world)
        if not os.path.isfile(base):
            base = os.path.join(self.repo_root, "manifests", "manifest_torirs_mapeditor.ini")
        with open(base, "r", encoding="utf-8") as f:
            text = f.read()
        text = re.sub(r"(?m)^(dir|content_dir|client_revconfig|client_revconfig_ui)=\.\./", r"\1=../../../", text)
        text = re.sub(r"(?m)^repo_root=\.\.$", "repo_root=../../..", text)
        text = re.sub(r"(?m)^client_revconfig=.*$",
                      "client_revconfig=../../../revconfig/%s/client_revconfig_%s.ini" % (world, world), text)
        text = re.sub(r"(?m)^dir=\.\./\.\./\.\./cache\.osrs[0-9]+$", "dir=../../../cache.%s" % rev, text)
        rel = "build/websession/manifests/manifest_%s_mapeditor.ini" % world
        path = os.path.join(self.repo_root, *rel.split("/"))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        header = "; Written by tools/websession/websession.py for the web editor of %s (do not edit).\n" % world
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(header + text)
        return rel, rev

    async def js5_port(self, rev):
        """The js5_server serving the revision's cache (the editor client's
        cache, as the desktop editor reads cache.<rev>), started once."""
        entry = self.js5.get(rev)
        if entry and entry["proc"].returncode is None:
            return entry["port"]
        cache = os.path.join(self.repo_root, "cache.%s" % rev)
        binary = os.path.join(self.bin_dir or "", exe("js5_server"))
        if not os.path.isdir(cache) or not os.path.isfile(binary):
            return 0
        port = free_port()
        log = open(os.path.join(self.state_dir, "logs", "js5_%s.log" % rev), "ab")
        proc = await asyncio.create_subprocess_exec(
            binary, "--cache", cache, "--port", str(port), "--revision", re.sub(r"\D", "", rev),
            "--max-pending", "65535", cwd=self.repo_root, stdin=asyncio.subprocess.DEVNULL, stdout=log, stderr=log)
        log.close()
        self.js5[rev] = {"proc": proc, "port": port}
        for _ in range(50):
            try:
                r, w = await asyncio.open_connection("127.0.0.1", port)
                w.close()
                break
            except OSError:
                await asyncio.sleep(0.1)
        return port

    # -- routes --

    async def handle(self, reader, writer):
        try:
            while True:
                req = await read_request(reader)
                if req is None:
                    break
                if req.headers.get("upgrade", "").lower() == "websocket":
                    await self.upgrade(req, reader, writer)
                    return
                res = await self.route(req)
                if self.args.test_network_latency_ms:
                    # The request's way here and the answer's way back.
                    await asyncio.sleep(2 * self.args.test_network_latency_ms / 1000.0)
                keep = req.headers.get("connection", "").lower() != "close"
                await write_response(writer, res, keep)
                if not keep:
                    break
        except (ConnectionError, OSError):
            pass
        finally:
            try:
                writer.close()
            except Exception:
                pass

    def gate(self, req):
        """A refusal Response, or None when the request may go on."""
        if not self.host_ok(req):
            return Response(421, "this service answers only to %s\n" % ", ".join(sorted(self.allowed_hosts)))
        if not self.origin_ok(req):
            return Response(403, "a request from another origin\n")
        if not self.token_ok(req):
            return Response(401, "the service's token is needed: open the URL its start line printed "
                                 "(it carries ?token=)\n")
        return None

    async def route(self, req):
        if not self.host_ok(req):
            return self.gate(req)
        token = req.q("token")
        if req.method == "GET" and token is not None:
            if not hmac.compare_digest(token.encode(), self.token.encode()):
                return Response(401, "wrong token\n")
            query = [(k, v) for k, vs in req.query.items() if k != "token" for v in vs]
            location = req.path + ("?" + urllib.parse.urlencode(query) if query else "")
            return Response(303, b"", headers=[
                "Location: %s" % location,
                "Set-Cookie: %s=%s; Path=/; HttpOnly; SameSite=Strict" % (COOKIE, self.token)])
        refusal = self.gate(req)
        if refusal:
            return refusal
        path = req.path
        if path == "/" or path == "/index.html":
            return await self.static_file(os.path.join(REPO, "src", "web"), "sessions.html", req)
        if path.startswith("/api/"):
            return await self.api(req)
        m = re.match(r"^/s/([^/]+)/(.*)$", path)
        if m:
            return await self.session_route(req, m.group(1), m.group(2))
        return Response(404, "no such route\n")

    async def api(self, req):
        path = req.path
        if path == "/api/revconfigs" and req.method == "GET":
            out = list_revconfigs(self.content_root, self.repo_root)
            for r in out:
                s = self.sessions.get(r["name"])
                r["session"] = s.public() if s else Session(self, r["name"]).public()
            # content_git: whether the Changes route (git status) can say
            # anything about this tree (a copy that is not a checkout has none).
            return json_response({"content_root": norm_path(self.content_root), "revconfigs": out,
                                  "content_git": self.content_is_git()})
        if path == "/api/sessions" and req.method == "GET":
            return json_response({"sessions": [s.public() for s in self.sessions.values()]})
        m = re.match(r"^/api/sessions/([^/]+)(?:/(open|close|state|play|files|changes|file|log|breakpoints))?$", path)
        if not m:
            return Response(404, "no such route\n")
        s = self.session(m.group(1))
        if s is None:
            return Response(400, "not a revconfig name\n")
        what = m.group(2) or "state"
        if what in ("open", "close") and req.method != "POST":
            return Response(405, "POST\n")
        if what == "open":
            if not os.path.isfile(os.path.join(self.content_root, "pack", s.world, "pack_revconfig_%s.ini" % s.world)):
                return Response(404, "no revconfig %s in %s\n" % (s.world, norm_path(self.content_root)))
            ok = await s.open()
            leaving = self.session(req.q("leaving", "")) if req.q("leaving") else None
            if ok and leaving is not None and leaving is not s:
                asyncio.ensure_future(self.close_when_left(leaving, self.args.swap_grace_s))
            out = s.public()
            if ok:
                manifest, rev = self.editor_manifest(s.world)
                out["editor_url"] = self.editor_url(s.world, manifest)
                # A play tab plays as the session's account, which needs the
                # game server's port: until it has one, ask /play again.
                user, password = self.play_account(s)
                if user:
                    out["play_url"] = self.play_url(s.world, rev, user, password)
            return json_response(out, 200 if ok else 502)
        if what == "close":
            await s.stop()
            return json_response(s.public())
        if what == "files":
            return json_response(compile_set(self.content_root, s.world))
        if what == "breakpoints":
            # The Script panel's breakpoints, per file, kept for the session
            # (every page of it sees the same set; gone when the service stops).
            if req.method == "PUT":
                try:
                    bps = json.loads(req.body.decode("utf-8") or "{}")
                except ValueError:
                    return Response(400, "a JSON object {path: [lines]}\n")
                if not isinstance(bps, dict):
                    return Response(400, "a JSON object {path: [lines]}\n")
                s.breakpoints = {str(k): sorted({int(x) for x in v if isinstance(x, int) and x > 0})
                                 for k, v in bps.items() if isinstance(v, list)}
            return json_response(s.breakpoints)
        if what == "log":
            return self.session_log(s, req.q("name", "server"))
        if what == "file":
            return self.file_state(req.q("path", ""), req.q("text") == "1")
        if what == "changes":
            return json_response({"changes": await self.changes(s.world)})
        if what == "play":
            user, password = self.play_account(s, tab=True)
            return json_response({"play_url": self.play_url(s.world, self.world_revision(s.world), user,
                                                            password or "web"), "user": user})
        return json_response(s.public())

    def session_log(self, s, name):
        """The last 200 lines of one of the session's logs (server, build) or
        of its editor server's: the failure "one click away"."""
        s.refresh()
        if name == "maped":
            path = s.log_path
        elif name in ("server", "build") and s.info.get("session_dir"):
            path = os.path.join(s.info["session_dir"], "logs", "%s.log" % name)
        else:
            return Response(404, "no such log (server, build, maped)\n")
        try:
            with open(path, "rb") as f:
                f.seek(0, 2)
                f.seek(max(0, f.tell() - 65536))
                lines = f.read().decode("utf-8", "replace").splitlines()[-200:]
        except OSError:
            return Response(404, "no %s log yet\n" % name)
        return Response(200, "\n".join(lines) + "\n")

    def file_state(self, rel, with_text):
        """A content file as it is on disk now: whether it exists, its SHA-1
        and size (the Script panel's "changed on the server since you opened
        it" check), and its text when asked. Read only; the path is the
        browser's, so it is resolved under the content root."""
        try:
            path = resolve_under(self.content_root, rel)
        except PathRefused as e:
            return Response(403, "%s: %s\n" % (rel, e))
        out = {"path": rel, "exists": os.path.isfile(path), "sha1": "", "size": 0}
        if out["exists"]:
            with open(path, "rb") as f:
                data = f.read()
            out["sha1"] = hashlib.sha1(data).hexdigest()
            out["size"] = len(data)
            if with_text:
                out["text"] = data.decode("utf-8", "replace")
        return json_response(out)

    def content_is_git(self):
        """The content tree is inside a git checkout (a .git folder or file
        in it or above it)."""
        at = os.path.realpath(self.content_root)
        while True:
            if os.path.exists(os.path.join(at, ".git")):
                return True
            up = os.path.dirname(at)
            if up == at:
                return False
            at = up

    async def changes(self, world):
        """What the revconfig's own folders (maps/, configs/ and pack/ of the
        world) and every file its lists name hold that git HEAD does not (read
        only: the editor's Changes panel does Discard). The lists name the
        world's scripts, spawns and records wherever they are: no folder of
        the tree is the world's by its name."""
        folders = ["maps/%s" % world, "configs/%s" % world, "pack/%s" % world]
        listed = listed_files(self.content_root, world)
        try:
            proc = await asyncio.create_subprocess_exec(
                "git", "-C", self.content_root, "status", "--porcelain=v1", "-z", "--untracked-files=all", "--",
                ".", stdin=asyncio.subprocess.DEVNULL, stdout=asyncio.subprocess.PIPE,
                stderr=asyncio.subprocess.DEVNULL)
        except OSError:
            return []
        out, _ = await proc.communicate()
        # Porcelain paths are the checkout's (osrs-content/maps/...): made
        # content-relative with the content root's prefix in the checkout.
        prefix = ""
        try:
            pp = await asyncio.create_subprocess_exec(
                "git", "-C", self.content_root, "rev-parse", "--show-prefix", stdin=asyncio.subprocess.DEVNULL,
                stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.DEVNULL)
            prefix = (await pp.communicate())[0].decode("utf-8", "replace").strip()
        except OSError:
            pass
        rows = []
        for entry in out.decode("utf-8", "replace").split("\0"):
            if len(entry) > 3:
                code = entry[:2]
                state = {"??": "new", "A ": "added", "D ": "deleted", " D": "deleted"}.get(code, "modified")
                path = entry[3:]
                path = path[len(prefix):] if path.startswith(prefix) else path
                if path in listed or any(path.startswith(d + "/") for d in folders):
                    rows.append({"state": state, "path": path})
        return rows

    def play_manifest(self, world, rev):
        """build/websession/manifests/manifest_<w>_play.ini: the revision's
        play manifest with the world's client revconfig, so the client names
        the world's pack (the game server refuses another as "game updated"),
        as the editor server fills one for a native play client
        (torirs_maped_live.c)."""
        base = os.path.join(self.repo_root, "manifests", "manifest_%s.ini" % rev)
        with open(base, "r", encoding="utf-8") as f:
            text = f.read()
        text = re.sub(r"(?m)^([A-Za-z_]+)=\.\./", r"\1=../../../", text)
        text = re.sub(r"(?m)^client_revconfig=.*$",
                      "client_revconfig=../../../revconfig/%s/client_revconfig_%s.ini" % (world, world), text)
        if os.path.isfile(os.path.join(self.repo_root, "revconfig", world, "client_revconfig_%s_ui.ini" % world)):
            text = re.sub(r"(?m)^client_revconfig_ui=.*$",
                          "client_revconfig_ui=../../../revconfig/%s/client_revconfig_%s_ui.ini" % (world, world), text)
        rel = "build/websession/manifests/manifest_%s_play.ini" % world
        path = os.path.join(self.repo_root, *rel.split("/"))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write("; Written by tools/websession/websession.py for a web play client of %s (do not edit).\n" % world
                    + text)
        return rel

    async def close_when_left(self, s, grace_s=60):
        """A page swapped away from `s` (File > Open revconfig on the web):
        once no page is attached to it any more -- the leaving page's sockets
        close as it navigates -- stop it, if this service started it. A
        session another page still uses, or one this service joined, stays."""
        deadline = time.monotonic() + grace_s
        while time.monotonic() < deadline:
            await asyncio.sleep(1)
            if s.attached == 0:
                break
        if s.spawned and s.attached == 0:
            print("websession: %s left by its last page (a revconfig swap): stopped" % s.world, flush=True)
            await s.stop()
        elif s.spawned:
            print("websession: %s still has %d page connection(s) after a swap: left running" % (s.world, s.attached),
                  flush=True)

    def editor_url(self, world, manifest):
        q = [("arg", "--manifest"), ("arg", manifest), ("js5_url", "js5"), ("shell", "editor"), ("fullcanvas", "1")]
        return "/s/%s/index.html?%s" % (world, urllib.parse.urlencode(q))

    def play_account(self, s, tab=False):
        """The session's play account, as the editor server's own play client
        gets it (torirs_maped_live.c ToriRSMapEd_SetupPlayAccount and
        play_copy_fixture): `maped<game port>`, whose save is made from the
        fresh-Lumbridge fixture on first use -- a character in the world, not
        a "Set display name" screen. None until the game server has a port."""
        s.refresh()
        game = int((s.info.get("ports") or {}).get("game", 0) or 0)
        session_dir = s.info.get("session_dir")
        if not game or not session_dir:
            return None, None
        user = "maped%d" % game
        if tab:
            # Each play tab its own account: the first is the session's own,
            # the next maped<port>b, c, ... A second tab as the same account
            # got no answer while the first was still logged in.
            n = s.play_tabs
            s.play_tabs += 1
            if n:
                user += "abcdefghijklmnopqrstuvwxyz"[min(n, 25)]
        save = os.path.join(session_dir, "saves", "%s.ini" % user)
        fixture = os.path.join(self.repo_root, "test", "quests", "fixtures", "fresh_lumbridge.ini")
        if not os.path.exists(save) and os.path.isfile(fixture):
            os.makedirs(os.path.dirname(save), exist_ok=True)
            with open(fixture, "r", encoding="utf-8", errors="replace") as f:
                lines = f.read().splitlines()
            with open(save, "w", encoding="utf-8", newline="\n") as f:
                for line in lines:
                    f.write("name = %s\n" % user if line.startswith("name =") or line.startswith("name=") else line + "\n")
        return user, "lane%drun" % game

    def play_url(self, world, rev, user=None, password="web"):
        user = user or "web%s" % secrets.token_hex(2)
        try:
            manifest = self.play_manifest(world, rev)
        except OSError:
            manifest = "manifests/manifest_%s.ini" % rev
        args = "--manifest,%s,--user,%s,--pass,%s" % (manifest, user, password)
        q = [("args", args), ("ws", "game"), ("idb", "ws_%s" % world)]
        return "/s/%s/index.html?%s" % (world, urllib.parse.urlencode(q))

    async def static_file(self, root, rel, req=None, boot=False):
        """A file of the page (build-web/) or a boot file (the repository).

        Cacheable, never stale: every answer carries an ETag made of the file's
        mtime and size and `Cache-Control: no-cache`, so a second load asks
        "still this one?" and gets a 304 with no body. That is also what lets
        the browser keep the module's COMPILED code between loads (it caches
        the code of a wasm streamed from a response its HTTP cache holds;
        `no-store` ruled that out). Text and wasm go gzipped when the browser
        takes it (a .br or .gz written beside the file by the build is
        preferred; otherwise the gzip is made once per file version and
        kept). A boot file's 404 says `X-Torirs-Boot: absent`: the repository
        was asked and has no such file, so the page need not try elsewhere."""
        try:
            path = resolve_under(root, rel)
        except PathRefused as e:
            return Response(403, "%s: %s\n" % (rel, e))
        if not os.path.isfile(path):
            return Response(404, "%s: not found\n" % rel, headers=["X-Torirs-Boot: absent"] if boot else None)
        st = os.stat(path)
        etag = '"%x-%x"' % (st.st_mtime_ns, st.st_size)
        ctype = mimetypes.guess_type(path)[0] or "application/octet-stream"
        if path.endswith((".mjs", ".js")):
            ctype = "text/javascript"
        elif path.endswith(".wasm"):
            ctype = "application/wasm"
        elif path.endswith((".ini", ".scm", ".rs2", ".sources", ".txt")):
            ctype = "text/plain; charset=utf-8"
        accept = (req.headers.get("accept-encoding", "") if req else "").lower()
        compressible = ctype.startswith(("text/", "application/wasm", "application/json", "application/javascript",
                                         "image/svg")) and st.st_size >= 1024
        # A versioned name (`?v=<tag>`, the tag of this very file: the page
        # wrote it, page_versioned) never changes: kept by the browser with no
        # revalidation. Any other request, an old tag included, revalidates.
        versioned = req is not None and req.q("v") == asset_tag(etag)
        headers = ["ETag: %s" % etag,
                   "Cache-Control: %s" % ("public, max-age=31536000, immutable" if versioned else "no-cache")]
        if req is not None and root == self.web_root and path.endswith(".html"):
            return self.page_versioned(req, path, etag, headers, accept)
        if compressible:
            headers.append("Vary: Accept-Encoding")
        if req is not None and etag in [t.strip() for t in req.headers.get("if-none-match", "").split(",")]:
            return Response(304, b"", ctype, headers)
        encoding = None
        body = None
        if compressible:
            for enc, ext in (("br", ".br"), ("gzip", ".gz")):
                if enc not in accept:
                    continue
                try:
                    pre = os.stat(path + ext)
                except OSError:
                    continue
                if pre.st_mtime_ns >= st.st_mtime_ns:
                    with open(path + ext, "rb") as f:
                        body = f.read()
                    encoding = enc
                    break
            if body is None and "gzip" in accept:
                body = await self.gzipped(path, st)
                encoding = "gzip"
        if body is None:
            with open(path, "rb") as f:
                body = f.read()
        if encoding:
            headers.append("Content-Encoding: %s" % encoding)
        return Response(200, body, ctype, headers)

    def boot_etags(self, roots):
        return json_response(self.boot_etags_data(roots))

    def boot_etags_data(self, roots):
        """The ETag of every boot file under each `root` (folders of the
        repository, as the boot route serves them): {"roots": [...], "files":
        {path: etag}}. A page holding a copy whose ETag is listed uses it
        without asking again, so a boot's files (the plugins' scripts read one
        after another) cost this one round trip instead of one each; a path
        under a listed root that is not listed is not there. The ETags are
        static_file's own."""
        out = {"roots": [], "files": {}}
        budget = BOOT_ETAGS_MAX
        for root in roots[:8]:
            try:
                top = resolve_under(self.repo_root, root)
            except PathRefused:
                continue
            if not os.path.isdir(top):
                continue
            rel_root = root.strip("/")
            out["roots"].append(rel_root)
            for dirpath, dirnames, filenames in os.walk(top):
                dirnames.sort()
                for name in sorted(filenames):
                    if budget <= 0:
                        out["truncated"] = True
                        return out
                    try:
                        st = os.stat(os.path.join(dirpath, name))
                    except OSError:
                        continue
                    rel = os.path.relpath(os.path.join(dirpath, name), top).replace(os.sep, "/")
                    out["files"]["%s/%s" % (rel_root, rel)] = '"%x-%x"' % (st.st_mtime_ns, st.st_size)
                    budget -= 1
        return out

    def boot_reads_kept(self, s, key):
        folder = os.path.join(self.state_dir, "boot_reads", s.world)
        path = os.path.join(folder, hashlib.sha1(key.encode("utf-8")).hexdigest() + ".json")
        try:
            with open(path, "r", encoding="utf-8") as f:
                kept = json.load(f)
        except (OSError, ValueError):
            kept = {"key": key, "cache": [], "files": []}
        return folder, path, kept

    async def boot_start(self, s, req):
        """Everything a page's boot asks before the module can start, in ONE
        answer (index.html asks it first thing): the boot files -- the
        manifest named by `manifest` and the RevConfig INIs it names, each
        with its ETag and bytes, or null when the repository has none -- the
        ETags of the boot's script folders (`root`, as /boot-etags), the
        boot's reads an earlier boot of this manifest made (/boot-reads), and
        whether the session's editor server answers (/maped/ping). On a
        remote link these were a chain of round trips before main(); the
        page still revalidates nothing it was given here."""
        manifest = req.q("manifest", "") or ""
        out = {"files": {}, "etags": self.boot_etags_data(req.query.get("root", [])), "reads": None, "maped": None}
        if manifest and len(manifest) < 400:
            _, _, kept = self.boot_reads_kept(s, manifest)
            out["reads"] = {"cache": kept.get("cache", []), "files": kept.get("files", [])}

            def take(rel):
                norm = posixpath.normpath(rel)
                try:
                    path = resolve_under(self.repo_root, norm)
                except PathRefused:
                    return None
                if not os.path.isfile(path):
                    out["files"][rel] = None
                    return None
                with open(path, "rb") as f:
                    data = f.read()
                st = os.stat(path)
                out["files"][rel] = {"etag": '"%x-%x"' % (st.st_mtime_ns, st.st_size),
                                     "b64": base64.b64encode(data).decode("ascii")}
                return data

            data = take(manifest)
            if data is not None:
                folder = manifest.rsplit("/", 1)[0] + "/" if "/" in manifest else ""
                # The keys the page's boot.revconfigPaths reads: comments cut,
                # any section; a cache INI's generated roles sibling too.
                for raw in data.decode("utf-8", "replace").split("\n"):
                    line = raw.split(";")[0].split("#")[0].strip()
                    k, eq, v = line.partition("=")
                    if not eq or k.strip() not in ("client_revconfig_ui", "client_revconfig"):
                        continue
                    rel = folder + v.strip()
                    take(rel)
                    if re.search(r"(^|/)client_revconfig_[^/]*\.ini$", v.strip()) and not v.strip().endswith("_ui.ini"):
                        take(rel[:-4] + "_roles.gen.ini")
        out["js5_master"] = await self.js5_master(s)
        s.refresh()
        if s.maped_port:
            try:
                r, w = await asyncio.wait_for(asyncio.open_connection("127.0.0.1", s.maped_port), 5)
                w.close()
                out["maped"] = {"ok": True, "detail": "torirsmaped for %s through the session service" % s.world}
            except (OSError, asyncio.TimeoutError):
                out["maped"] = {"ok": False, "detail": "no editor server answers for %s" % s.world}
        else:
            out["maped"] = {"ok": False, "detail": "no editor server for %s: open the session first" % s.world}
        return json_response(out)

    async def js5_master(self, s):
        """The JS5 master index (255/255) the session's cache server serves,
        base64, asked of it here on loopback: the page checks every stored
        reference table against it before its first read (torirs_js5.js
        referenceServed), and fetching it itself costs a socket, a handshake
        and a request -- three round trips on a remote link before a warm boot
        may read what it holds. None when the server cannot say."""
        rev = self.world_revision(s.world)
        try:
            port = await self.js5_port(rev)
        except OSError:
            return None
        number = int(re.sub(r"\D", "", rev) or 0)
        if not port or not number:
            return None
        try:
            r, w = await asyncio.wait_for(asyncio.open_connection("127.0.0.1", port), 5)
        except (OSError, asyncio.TimeoutError):
            return None
        try:
            w.write(bytes([15]) + number.to_bytes(4, "big") + bytes(16))
            await w.drain()
            status = await asyncio.wait_for(r.readexactly(1), 5)
            if status[0] != 0:
                return None
            w.write(bytes([1, 255, 0, 255]))
            await w.drain()
            head = await asyncio.wait_for(r.readexactly(8), 5)
            if head[0] != 255 or head[1:3] != b"\x00\xff":
                return None
            compressed = int.from_bytes(head[4:8], "big")
            total = 5 + compressed + (0 if head[3] == 0 else 4)
            container = bytearray(head[3:])
            wire = 8
            while len(container) < total:
                if wire % 512 == 0:
                    await asyncio.wait_for(r.readexactly(1), 5)  # the block marker
                    wire += 1
                take = min(total - len(container), 512 - (wire % 512))
                container += await asyncio.wait_for(r.readexactly(take), 5)
                wire += take
            return {"revision": number, "b64": base64.b64encode(bytes(container)).decode("ascii")}
        except (OSError, asyncio.TimeoutError, asyncio.IncompleteReadError):
            return None
        finally:
            w.close()

    def boot_reads(self, s, req):
        """The groups and files a boot of one manifest had to fetch
        (torirs_hostio.js "THE BOOT'S READS"): GET answers the list kept for
        `key` (empty when none), POST merges a boot's own list into it. The
        next boot of that manifest, in any browser, asks for all of them at
        once instead of one round trip at a time. Kept per world and manifest
        in build/websession/boot_reads/; only shapes are taken (integers,
        relative paths), and the list is bounded."""
        key = req.q("key", "") or ""
        if not key or len(key) > 400:
            return Response(400, "a key (the boot's manifest) is needed\n")
        folder, path, kept = self.boot_reads_kept(s, key)
        if req.method == "GET":
            return json_response({"cache": kept.get("cache", []), "files": kept.get("files", [])})
        if req.method != "POST":
            return Response(405, "GET or POST\n")
        try:
            got = json.loads(req.body.decode("utf-8") or "{}")
        except ValueError:
            return Response(400, "a JSON object {cache: [[table, archive, flags]...], files: [path...]}\n")
        cache = {tuple(e) for e in kept.get("cache", []) if isinstance(e, list) and len(e) == 3}
        for e in got.get("cache", []) if isinstance(got, dict) else []:
            if (isinstance(e, list) and len(e) == 3 and all(isinstance(v, int) for v in e)
                    and 0 <= e[0] < 256 and 0 <= e[1] < (1 << 24) and 0 <= e[2] < (1 << 16)):
                cache.add(tuple(e))
        files = set(f for f in kept.get("files", []) if isinstance(f, str))
        for f in got.get("files", []) if isinstance(got, dict) else []:
            if isinstance(f, str) and 0 < len(f) < 300 and not f.startswith("/") and ".." not in f.split("/"):
                files.add(f)
        out = {"key": key, "cache": [list(e) for e in sorted(cache)][:BOOT_READS_MAX],
               "files": sorted(files)[:BOOT_READS_FILES_MAX]}
        os.makedirs(folder, exist_ok=True)
        tmp = path + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(out, f)
        os.replace(tmp, path)
        return json_response({"cache": len(out["cache"]), "files": len(out["files"])})

    def asset_versions(self):
        """Each file of the web root by its tag: what a page of this build
        names its scripts, styles and module by (page_versioned). Not the
        pages themselves, and not ES modules, whose relative imports would not
        carry the tag."""
        out = {}
        try:
            names = os.listdir(self.web_root)
        except OSError:
            return out
        for name in names:
            if name.endswith((".html", ".mjs", ".br", ".gz", ".symbols")):
                continue
            try:
                st = os.stat(os.path.join(self.web_root, name))
            except OSError:
                continue
            if os.path.isfile(os.path.join(self.web_root, name)):
                out[name] = asset_tag('"%x-%x"' % (st.st_mtime_ns, st.st_size))
        return out

    def page_versioned(self, req, path, etag, headers, accept):
        """A page of the web root with its build's versions in it: the map
        (window.torirsAssetVersion, for what the page loads by script) right
        after <head>, and every src/href naming a file of the web root given
        `?v=<tag>`. The page itself revalidates on every load (no-cache), so a
        new build reaches the next load as a whole: new page, new tags, new
        files; an unchanged build costs the page's 304 and nothing else."""
        versions = self.asset_versions()
        with open(path, "rb") as f:
            raw = f.read().decode("utf-8", "replace")
        tag = hashlib.sha1((etag + json.dumps(versions, sort_keys=True)).encode("utf-8")).hexdigest()[:20]
        page_etag = '"p-%s"' % tag
        headers = ["ETag: %s" % page_etag, "Cache-Control: no-cache", "Vary: Accept-Encoding"]
        if page_etag in [t.strip() for t in req.headers.get("if-none-match", "").split(",")]:
            return Response(304, b"", "text/html; charset=utf-8", headers)

        def name(m):
            v = versions.get(m.group(2))
            return m.group(0) if not v else "%s%s?v=%s%s" % (m.group(1), m.group(2), v, m.group(3))

        body = re.sub(r'(\s(?:src|href)=")([A-Za-z0-9_.\-]+)(")', name, raw)
        body = re.sub(r"(<head[^>]*>)", lambda m: m.group(1) + "\n<script>window.torirsAssetVersion=%s;</script>"
                      % json.dumps(versions, sort_keys=True), body, count=1, flags=re.I)
        data = body.encode("utf-8")
        if "gzip" in accept:
            data = gzip.compress(data, 6)
            headers.append("Content-Encoding: gzip")
        return Response(200, data, "text/html; charset=utf-8", headers)

    async def gzipped(self, path, st):
        """The file gzipped, made once per (path, mtime, size) off the event
        loop and kept: the module is ~11 MB and its gzip takes a moment."""
        key = (path, st.st_mtime_ns, st.st_size)
        cached = self.gzip_cache.get(key)
        if cached is None:
            def make():
                with open(path, "rb") as f:
                    return gzip.compress(f.read(), 6)
            cached = asyncio.ensure_future(asyncio.to_thread(make))
            self.gzip_cache = {k: v for k, v in self.gzip_cache.items() if k[0] != path}
            self.gzip_cache[key] = cached
        return await cached

    async def session_route(self, req, world, rest):
        s = self.session(world)
        if s is None:
            return Response(400, "not a revconfig name\n")
        if rest.startswith("maped/"):
            return await self.maped_route(req, s, rest[6:])
        if rest.startswith("boot/"):
            return await self.static_file(self.repo_root, rest[5:], req, boot=True)
        if rest == "boot-etags":
            return self.boot_etags(req.query.get("root", []))
        if rest == "boot-reads":
            return self.boot_reads(s, req)
        if rest == "boot-start":
            return await self.boot_start(s, req)
        if rest in ("io", "stats"):
            return Response(404, "no io_server here: a dat2 world fills its cache over JS5\n")
        return await self.static_file(self.web_root, rest or "index.html", req)

    async def maped_route(self, req, s, route):
        self.sweep_pipes()
        s.refresh()
        if route == "ping":
            if not s.maped_port:
                return Response(502, "no editor server for %s: open the session first\n" % s.world)
            try:
                r, w = await asyncio.open_connection("127.0.0.1", s.maped_port)
                w.close()
            except OSError:
                return Response(502, "no editor server answers for %s\n" % s.world)
            return Response(200, "torirsmaped for %s through the session service\n" % s.world)
        if req.method != "POST":
            return Response(405, "POST\n")
        if route == "open":
            if not s.maped_port:
                return Response(502, "no editor server for %s: open the session first\n" % s.world)
            try:
                r, w = await asyncio.open_connection("127.0.0.1", s.maped_port)
            except OSError:
                return Response(502, "no editor server answers for %s\n" % s.world)
            pipe_id = secrets.randbelow(2 ** 31 - 2) + 1
            while pipe_id in self.pipes:
                pipe_id = secrets.randbelow(2 ** 31 - 2) + 1
            self.pipes[pipe_id] = MapedPipe(pipe_id, s, r, w)
            s.attach()
            return Response(200, str(pipe_id))
        pipe = self.pipes.get(int(req.q("s", "0")) if (req.q("s", "") or "").isdigit() else 0)
        if route == "sync":
            return await self.maped_sync(req, s)
        if route == "close":
            if pipe and pipe.session is s:
                self.close_pipe(pipe)
            return Response(204)
        if route == "io":
            if not pipe or pipe.session is not s:
                return Response(410, "no such editor-server pipe (closed, or the service restarted)\n")
            try:
                wait = max(0, min(PIPE_WAIT_MAX_MS, int(req.q("wait", "0"))))
            except ValueError:
                wait = 0
            s.touch()
            await self.lag()
            out = await pipe.io(req.body, wait)
            if not out and pipe.peer_closed:
                self.close_pipe(pipe)
                return Response(410, "the editor server closed the connection\n")
            return Response(200, out, "application/octet-stream")
        return Response(404, "no such route\n")

    def close_pipe(self, pipe):
        if self.pipes.pop(pipe.id, None):
            pipe.close()
            pipe.session.detach()

    def sweep_pipes(self):
        now = time.monotonic()
        for sync in list(self.syncs.values()):
            if sync.closed or (sync.sink is None and now - sync.last_used > PIPE_IDLE_S):
                self.close_sync(sync)
        for pipe in list(self.pipes.values()):
            if now - pipe.last_used > PIPE_IDLE_S or (pipe.peer_closed and not pipe.buffer):
                self.close_pipe(pipe)

    # -- WebSockets --

    async def upgrade(self, req, reader, writer):
        refusal = self.gate(req)
        m = re.match(r"^/s/([^/]+)/(js5|game|dap|lsp|maped/ws)$", req.path)
        if refusal is None and not m:
            refusal = Response(404, "no such WebSocket route\n")
        s = self.session(m.group(1)) if m else None
        if refusal is None and s is None:
            refusal = Response(400, "not a revconfig name\n")
        if refusal:
            await write_response(writer, refusal, False)
            writer.close()
            return
        kind = m.group(2)
        s.refresh()
        s.attach()
        try:
            if kind in ("js5", "game"):
                if kind == "js5":
                    port = await self.js5_port(self.world_revision(s.world))
                else:
                    port = int((s.info.get("ports") or {}).get("game", 0) or 0)
                if not port:
                    await write_response(writer, Response(502, "no %s server for %s yet\n" % (kind, s.world)), False)
                    return
                await self.splice(req, reader, writer, port)
            elif kind == "maped/ws":
                await self.maped_ws(req, reader, writer, s)
            elif kind == "dap":
                await self.dap_relay(req, reader, writer, s)
            else:
                await self.lsp_relay(req, reader, writer, s)
        except Exception as e:  # one relay's failure must not be silent, nor stop the service
            print("websession: the %s relay of %s failed: %r" % (kind, s.world, e), file=sys.stderr, flush=True)
        finally:
            s.detach()
            try:
                writer.close()
            except Exception:
                pass

    async def splice(self, req, reader, writer, port):
        """Hand the upgrade to a WebSocket server on loopback and copy bytes
        both ways: the backend answers the handshake itself."""
        try:
            br, bw = await asyncio.open_connection("127.0.0.1", port)
        except OSError:
            await write_response(writer, Response(502, "nothing listens on the backend\n"), False)
            return
        head = ["GET / HTTP/1.1", "Host: 127.0.0.1:%d" % port]
        for k, v in req.headers.items():
            if k in ("host", "cookie", "origin", "authorization"):
                continue
            head.append("%s: %s" % (k, v))
        bw.write(("\r\n".join(head) + "\r\n\r\n").encode("latin-1"))

        loop = asyncio.get_running_loop()
        delay = self.args.test_network_latency_ms / 1000.0

        def put(dst, data):
            try:
                dst.write(data)
            except (ConnectionError, OSError, RuntimeError):
                pass

        async def copy(src, dst):
            try:
                while True:
                    data = await src.read(65536)
                    if not data:
                        break
                    if delay:
                        # --test-network-latency-ms: each chunk lands `delay`
                        # later, in order (timers of one delay run in order).
                        loop.call_later(delay, put, dst, data)
                        continue
                    dst.write(data)
                    await dst.drain()
            except (ConnectionError, OSError):
                pass
            if delay:
                await asyncio.sleep(delay)
            try:
                dst.close()
            except Exception:
                pass

        await asyncio.gather(copy(reader, bw), copy(br, writer))

    async def accept_ws(self, req, writer):
        key = req.headers.get("sec-websocket-key", "")
        writer.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                      "Sec-WebSocket-Accept: %s\r\n\r\n" % ws_accept(key)).encode("latin-1"))
        await writer.drain()

    async def lag(self):
        """--test-latency-ms: each message the service relays waits this long
        first, standing in for a network between the browser and the host."""
        if self.args.test_latency_ms:
            await asyncio.sleep(self.args.test_latency_ms / 1000.0)

    async def maped_ws(self, req, reader, writer, s):
        """The editor wire over one WebSocket: binary messages carry the maped
        byte stream, both ways, to a connection of the session's editor
        server -- the asynchronous link (no XHR, nothing polled). Messages
        need not be whole frames; the reader joins them.

        The wasm editor's socket is TAGGED (?tagged=1&key=K): each message
        starts with its byte offset (u32, little-endian) in its direction, and
        the connection is the key's (SyncState), so the blocking read its
        remaining synchronous calls need (/maped/sync?s=K) and the socket
        carry one stream without loss or repeat -- also before the socket is
        open, which it cannot be while a C call waits
        (editor_host_remote.c maped_web_io). The Script panel's is plain."""
        tagged = req.q("tagged") == "1"
        sync = None
        if tagged:
            sync = await self.sync_state(req.q("key", ""), s)
            if sync is None:
                await write_response(writer, Response(502, "no editor server answers for %s\n" % s.world), False)
                return
        else:
            if not s.maped_port:
                await write_response(writer, Response(502, "no editor server for %s: open the session first\n"
                                                      % s.world), False)
                return
            try:
                mr, mw = await asyncio.open_connection("127.0.0.1", s.maped_port)
            except OSError:
                await write_response(writer, Response(502, "no editor server answers for %s\n" % s.world), False)
                return
        await self.accept_ws(req, writer)
        ws = WebSocket(reader, writer)
        loop = asyncio.get_running_loop()
        delay = max(self.args.test_latency_ms, self.args.test_network_latency_ms) / 1000.0

        def later(fn, data):
            # Each message delivered `delay` after it arrived, in order (the
            # loop runs timers of one delay in the order they were set): a
            # stand-in for a network's latency, not for its bandwidth.
            if delay:
                loop.call_later(delay, fn, data)
            else:
                fn(data)

        def to_browser(data):
            if not ws.closed:
                try:
                    writer.write(ws_frame(2, data))
                except (ConnectionError, OSError, RuntimeError):
                    ws.closed = True

        if sync:
            sync.attach(lambda tagged_bytes: later(to_browser, tagged_bytes))
            while True:
                msg = await ws.recv()
                if msg is None:
                    break
                s.touch()
                data = msg[1]
                later(lambda d: sync.up(int.from_bytes(d[:4], "little"), d[4:]), data)
            await asyncio.sleep(delay)
            self.close_sync(sync)
            return

        def to_server(data):
            try:
                mw.write(data)
            except (ConnectionError, OSError, RuntimeError):
                pass

        async def up():
            while True:
                msg = await ws.recv()
                if msg is None:
                    break
                s.touch()
                later(to_server, msg[1])
            await asyncio.sleep(delay)
            mw.close()

        async def down():
            while True:
                try:
                    data = await mr.read(65536)
                except (ConnectionError, OSError):
                    data = b""
                if not data:
                    break
                later(to_browser, data)
            await asyncio.sleep(delay)
            await ws.close()

        await asyncio.gather(up(), down(), return_exceptions=True)

    async def sync_state(self, key, s):
        """The tagged connection `key` names, made on first use (by its socket
        or by its first blocking read, whichever comes first)."""
        if not re.match(r"^[0-9a-f]{16,64}$", key or ""):
            return None
        sync = self.syncs.get(key)
        if sync is not None:
            return sync if sync.session is s and not sync.closed else None
        if not s.maped_port:
            return None
        try:
            mr, mw = await asyncio.open_connection("127.0.0.1", s.maped_port)
        except OSError:
            return None
        sync = SyncState(key, s, mr, mw)
        self.syncs[key] = sync
        s.attach()
        return sync

    def close_sync(self, sync):
        if self.syncs.pop(sync.id, None) is not None:
            sync.close()
            sync.session.detach()

    def new_pipe_id(self):
        pipe_id = secrets.randbelow(2 ** 31 - 2) + 1
        while pipe_id in self.pipes or pipe_id in self.syncs:
            pipe_id = secrets.randbelow(2 ** 31 - 2) + 1
        return pipe_id

    async def maped_sync(self, req, s):
        """The tagged connection's blocking read (see maped_ws): the page's
        bytes from offset `up` again (those the server has are skipped), then
        every byte from offset `from` on, waiting up to `wait` ms for the
        first."""
        try:
            frm = int(req.q("from", "0"))
            up = int(req.q("up", "0"))
            wait = max(0, min(PIPE_WAIT_MAX_MS, int(req.q("wait", "0"))))
        except ValueError:
            return Response(400, "from, up and wait are numbers\n")
        sync = await self.sync_state(req.q("s", ""), s)
        if sync is None:
            return Response(410, "no such editor-server connection\n")
        s.touch()
        sync.last_used = time.monotonic()
        await self.lag()
        if req.body:
            sync.up(up, req.body)
        out = await sync.read_from(frm, wait)
        return Response(200, out, "application/octet-stream", headers=["X-Up-Acked: %d" % sync.up_next])

    async def dap_relay(self, req, reader, writer, s):
        """Browser DAP messages (one JSON per WebSocket message) to the game
        server's debugger. The token stays here: it is added to attach and
        launch, and never sent to the browser."""
        debug = s.info.get("debug") or {}
        port = int(debug.get("port") or 0)
        token = debug.get("token") or ""
        if not port:
            await write_response(writer, Response(502, "no debugger for %s yet\n" % s.world), False)
            return
        try:
            dr, dw = await asyncio.open_connection(debug.get("host") or "127.0.0.1", port)
        except OSError:
            await write_response(writer, Response(502, "the debugger does not answer\n"), False)
            return
        await self.accept_ws(req, writer)
        ws = WebSocket(reader, writer)

        async def up():
            while True:
                msg = await ws.recv()
                if msg is None:
                    break
                try:
                    obj = json.loads(msg[1].decode("utf-8"))
                except ValueError:
                    continue
                if obj.get("type") == "request" and obj.get("command") in ("attach", "launch"):
                    obj.setdefault("arguments", {})["token"] = token
                dw.write(framed(json.dumps(obj).encode("utf-8")))
                await dw.drain()
            dw.close()

        async def down():
            while True:
                body = await read_framed(dr)
                if body is None:
                    break
                await ws.send_text(body)
            await ws.close()

        await asyncio.gather(up(), down(), return_exceptions=True)

    def lsp_missing(self):
        """"" when the language server binary is there; else the sentence."""
        if os.path.isfile(self.lsp):
            return ""
        return ("language server: %s is not built on this host: run `make -C tools/runescript-lsp` there (a C "
                "program; no Node or tree-sitter CLI needed), or start the service with --lsp <path>" % self.lsp)

    async def lsp_relay(self, req, reader, writer, s):
        """The session's runescript-lsp (`--content-root <tree> --world <w>`,
        SharedLsp: one per session, every page's socket relayed to it), LSP
        messages one per WebSocket message."""
        if self.lsp_missing():
            # Said over the socket, where the page reads it: a refused
            # handshake reaches a page as a bare "connection failed".
            await self.accept_ws(req, writer)
            ws = WebSocket(reader, writer)
            await ws.send_text(json.dumps({"jsonrpc": "2.0", "method": "window/showMessage", "params": {
                "type": 1, "message": self.lsp_missing()}}))
            await ws.close()
            return
        if s.lsp is None:
            s.lsp = SharedLsp([self.lsp, "--content-root", self.content_root, "--world", s.world], self.repo_root)
        await self.accept_ws(req, writer)
        ws = WebSocket(reader, writer)
        try:
            await s.lsp.serve(ws)
        except OSError as e:
            await ws.send_text(json.dumps({"jsonrpc": "2.0", "method": "window/showMessage", "params": {
                "type": 1, "message": "language server: cannot start %s: %s" % (self.lsp, e)}}))
        await ws.close()

    # -- lifetime --

    async def sweep_idle(self):
        """Stop the sessions this service started that no browser has used
        for the idle time (off unless --idle-minutes: sessions are personal).
        A joined session is someone else's and is never stopped here."""
        self.sweep_pipes()
        if not self.idle_s:
            return []
        stopped = []
        now = time.monotonic()
        for s in list(self.sessions.values()):
            if s.spawned and s.attached == 0 and now - s.last_activity > self.idle_s:
                print("websession: %s idle for %d s with no browser attached: stopped" % (s.world, self.idle_s),
                      flush=True)
                await s.stop()
                stopped.append(s.world)
        return stopped

    async def idle_sweeper(self):
        while True:
            await asyncio.sleep(15)
            await self.sweep_idle()

    # No --parent-pid: torirsmaped would stop when its connections all close
    # (an editor's own server), and a browser's connections come and go. A
    # session outlives a restart of this service instead, which joins it again
    # through its session.json; shutdown stops the ones it started.
    async def shutdown(self):
        if getattr(self, "prewarm", None):
            self.prewarm.cancel()
        for s in self.sessions.values():
            if s.spawned:
                print("websession: stopping the %s session it started" % s.world, flush=True)
            elif s.refresh().maped_port and s.state != "stopped":
                print("websession: leaving the %s session running: it joined it, another process started it"
                      % s.world, flush=True)
            await s.stop()
        for e in self.js5.values():
            if e["proc"].returncode is None:
                e["proc"].terminate()
                await e["proc"].wait()

    async def start(self):
        os.makedirs(os.path.join(self.state_dir, "logs"), exist_ok=True)
        # The page's big files gzipped BEFORE the first page can ask for them
        # (~1 s for the module): the first boot after a restart used to wait
        # for its own module's gzip. A build made while the service runs is
        # picked up within seconds by the watch below.
        await self.prewarm_gzip()
        self.server = await asyncio.start_server(self.handle, self.host, self.port, limit=HEAD_MAX)
        self.set_port(self.server.sockets[0].getsockname()[1])
        self.prewarm = asyncio.ensure_future(self.prewarm_watch())
        return self.server

    async def prewarm_watch(self):
        while True:
            await asyncio.sleep(3)
            await self.prewarm_gzip()

    async def prewarm_gzip(self):
        """The page's big files gzipped once at start, in the background: the
        first browser to load the editor would otherwise wait for the
        module's gzip (~0.5 s) inside its own boot."""
        try:
            names = sorted(os.listdir(self.web_root))
        except OSError:
            return
        for name in names:
            path = os.path.join(self.web_root, name)
            if not name.endswith((".wasm", ".js", ".mjs", ".css", ".html")) or not os.path.isfile(path):
                continue
            if os.path.isfile(path + ".br") or os.path.isfile(path + ".gz"):
                continue
            try:
                st = os.stat(path)
                if st.st_size >= 1024:
                    await self.gzipped(path, st)
            except OSError:
                pass


def loopback(host):
    return host in ("127.0.0.1", "localhost", "::1")


def parse_args(argv=None):
    p = argparse.ArgumentParser(description="The map editor's web session service (docs/MAPED_WEB.md).")
    p.add_argument("--host", default="127.0.0.1")
    p.add_argument("--port", type=int, default=8097)
    p.add_argument("--repo-root", default=REPO)
    p.add_argument("--content-dir", default="OSRS-Content/osrs-content")
    p.add_argument("--web-root", default="build-web")
    p.add_argument("--bin-dir", default=None, help="the object folder with torirsmaped and js5_server")
    p.add_argument("--lsp", default=None)
    p.add_argument("--token", default=None)
    p.add_argument("--idle-minutes", type=int, default=0, help="stop a session no browser used for N minutes (0: never)")
    p.add_argument("--public-host", action="append", help="host:port a browser uses for a non-loopback bind")
    p.add_argument("--read-only", action="store_true", help="open every session read-only")
    p.add_argument("--start-timeout", type=int, default=120)
    p.add_argument("--swap-grace-s", type=int, default=60, help=argparse.SUPPRESS)
    p.add_argument("--test-latency-ms", type=int, default=0,
                   help="delay every relayed editor-wire message by N ms (a stand-in for a network)")
    p.add_argument("--test-network-latency-ms", type=int, default=0,
                   help="N ms each way on everything: every HTTP answer waits 2N, every relayed WebSocket "
                        "chunk (JS5, game, the editor wire) N (a stand-in for a whole network)")
    # Tests: the editor server's command in place of <bin-dir>/torirsmaped.
    p.add_argument("--maped-cmd", nargs="+", default=None, help=argparse.SUPPRESS)
    return p.parse_args(argv)


async def amain(args):
    if not loopback(args.host) and not args.public_host:
        print("websession: refusing to bind %s without --public-host: this service writes the content tree and "
              "runs builds; on a network it must sit behind its token and a name the browser uses" % args.host,
              file=sys.stderr)
        return 2
    svc = Service(args)
    await svc.start()
    print("websession: serving %s for %s on http://%s:%d/?token=%s (bin %s)" % (
        norm_path(svc.content_root), norm_path(svc.repo_root), "127.0.0.1" if loopback(args.host) else args.host,
        svc.port, svc.token, svc.bin_dir), flush=True)
    if svc.lsp_missing():
        # Once, where whoever started the service looks: every page's
        # completion and diagnostics are off until it is built.
        print("websession: %s" % svc.lsp_missing(), file=sys.stderr, flush=True)
    stop = asyncio.Event()
    loop = asyncio.get_running_loop()
    for sig in (signal.SIGINT, signal.SIGTERM):
        try:
            loop.add_signal_handler(sig, stop.set)
        except (NotImplementedError, RuntimeError):
            signal.signal(sig, lambda *_: loop.call_soon_threadsafe(stop.set))
    sweeper = asyncio.ensure_future(svc.idle_sweeper())
    await stop.wait()
    sweeper.cancel()
    svc.server.close()
    await svc.shutdown()
    return 0


def main(argv=None):
    return asyncio.run(amain(parse_args(argv)))


if __name__ == "__main__":
    sys.exit(main())

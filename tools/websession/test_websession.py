#!/usr/bin/env python3
"""Tests for the web session service (tools/websession/websession.py).

Hermetic: a small content tree and repository in a temporary folder, and a
fake editor server (fake_maped.py beside this file) that writes its port
file and session.json as torirsmaped does and echoes the maped wire. Runs
on Linux, macOS and Windows (`make -C src test-websession`).
"""

import asyncio
import gzip
import base64
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))
import websession  # noqa: E402
from content_layout import folder, home  # noqa: E402  (fixtures in the tree's layout)

TOKEN = "t0ken-for-tests"
BP_FILE = home("feature", "torirs", "a.rs2")


def make_tree(root, worlds=("torirs", "osrs243")):
    content = os.path.join(root, "OSRS-Content", "osrs-content")
    for w in worlds:
        os.makedirs(os.path.join(content, "pack", w))
        with open(os.path.join(content, "pack", w, "pack_revconfig_%s.ini" % w), "w") as f:
            f.write("[pack]\n")
        os.makedirs(os.path.join(root, "revconfig", w))
        with open(os.path.join(root, "revconfig", w, "client_revconfig_%s.ini" % w), "w") as f:
            f.write("[pack]\nrevconfig = pack_revconfig_%s.ini\n" % w)
        os.makedirs(os.path.join(content, folder("feature", w)))
        with open(os.path.join(content, home("feature", w, "a.rs2")), "w") as f:
            f.write("[proc,a]\n")
    with open(os.path.join(content, "pack", "torirs", "script.packsources"), "w") as f:
        f.write("// the world\n%s\n%s\n%s\n" % (home("other", "osrs243", "b.constant"),
                                                 home("feature", "torirs", "a.rs2"), home("other", "torirs", "a.rs2")))
    os.makedirs(os.path.join(root, "build-web"))
    with open(os.path.join(root, "build-web", "index.html"), "w") as f:
        f.write("<!doctype html>page")
    os.makedirs(os.path.join(root, "manifests"))
    with open(os.path.join(root, "manifests", "manifest_torirs_mapeditor.ini"), "w") as f:
        f.write("[cache:boot]\ndir=../cache.osrs243\n[editor:boot]\ncontent_dir=../OSRS-Content/osrs-content\n"
                "repo_root=..\n[ui:boot]\nclient_revconfig=../revconfig/torirs/client_revconfig_torirs.ini\n")
    with open(os.path.join(root, "manifests", "manifest_osrs243.ini"), "w") as f:
        f.write("[cache:boot]\ndir=../cache.osrs243.sparse\n[ui:boot]\n"
                "client_revconfig=../revconfig/osrs243/client_revconfig_osrs243.ini\n")
    with open(os.path.join(root, "secret.txt"), "w") as f:
        f.write("outside the web root")
    return content


class Http:
    """A raw HTTP/1.1 client, so the Host and Origin headers are the test's."""

    def __init__(self, port):
        self.port = port

    async def request(self, method, path, body=b"", host=None, cookie=True, origin=None, headers=()):
        r, w = await asyncio.open_connection("127.0.0.1", self.port)
        lines = ["%s %s HTTP/1.1" % (method, path), "Host: %s" % (host or "127.0.0.1:%d" % self.port),
                 "Content-Length: %d" % len(body), "Connection: close"]
        if cookie:
            lines.append("Cookie: %s=%s" % (websession.COOKIE, TOKEN if cookie is True else cookie))
        if origin:
            lines.append("Origin: %s" % origin)
        lines += list(headers)
        w.write(("\r\n".join(lines) + "\r\n\r\n").encode() + body)
        await w.drain()
        data = await r.read()
        w.close()
        head, _, payload = data.partition(b"\r\n\r\n")
        status = int(head.split(b" ")[1])
        hdrs = {}
        for line in head.decode("latin-1").split("\r\n")[1:]:
            k, _, v = line.partition(":")
            hdrs[k.strip().lower()] = v.strip()
        return status, hdrs, payload

    async def json(self, method, path):
        status, _, payload = await self.request(method, path)
        return status, json.loads(payload.decode() or "null")


class ServiceCase(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.root = tempfile.mkdtemp(prefix="websession_test_")
        self.content = make_tree(self.root)
        args = websession.parse_args([
            "--port", "0", "--repo-root", self.root, "--token", TOKEN, "--start-timeout", "20",
            "--maped-cmd", sys.executable, os.path.join(HERE, "fake_maped.py")])
        self.svc = websession.Service(args)
        await self.svc.start()
        self.http = Http(self.svc.port)

    async def asyncTearDown(self):
        await self.svc.shutdown()
        self.svc.server.close()
        await self.svc.server.wait_closed()
        shutil.rmtree(self.root, ignore_errors=True)


class PathSafety(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="websession_paths_")
        os.makedirs(os.path.join(self.root, "a", "b"))
        open(os.path.join(self.root, "a", "b", "f.rs2"), "w").close()

    def tearDown(self):
        shutil.rmtree(self.root, ignore_errors=True)

    def test_a_path_under_the_root_resolves(self):
        self.assertEqual(websession.resolve_under(self.root, "a/b/f.rs2"),
                         os.path.realpath(os.path.join(self.root, "a", "b", "f.rs2")))

    def test_refusals(self):
        for bad in ["", "../x", "a/../../x", "a/./b", "/etc/passwd", "C:/Windows", "c:x", "a\\b", "a/\x00b",
                    "..", "a/b/.."]:
            with self.assertRaises(websession.PathRefused, msg=repr(bad)):
                websession.resolve_under(self.root, bad)

    @unittest.skipIf(os.name == "nt", "symlinks need a privilege on Windows")
    def test_a_symlink_out_of_the_root_is_refused(self):
        outside = tempfile.mkdtemp(prefix="websession_out_")
        try:
            os.symlink(outside, os.path.join(self.root, "a", "escape"))
            with self.assertRaises(websession.PathRefused):
                websession.resolve_under(self.root, "a/escape/x")
            os.symlink(os.path.join(self.root, "a", "b"), os.path.join(self.root, "inside"))
            self.assertTrue(websession.resolve_under(self.root, "inside/f.rs2").endswith("f.rs2"))
        finally:
            shutil.rmtree(outside, ignore_errors=True)


class CompileSet(unittest.TestCase):
    def test_the_listed_scripts(self):
        root = tempfile.mkdtemp(prefix="websession_cs_")
        try:
            content = make_tree(root)
            got = websession.compile_set(content, "torirs")
            self.assertEqual(got["files"], sorted([home("feature", "torirs", "a.rs2"),
                                                   home("other", "torirs", "a.rs2")]))
            with open(os.path.join(content, "pack", "torirs", "script.packsources"), "a") as f:
                f.write(folder("other", "osrs243") + "/\n")
            got = websession.compile_set(content, "torirs")
            self.assertEqual(got["files"], [])
            self.assertIn("pack/torirs/script.packsources:5: \"%s/\" is the old form" % folder("other", "osrs243"),
                          got["error"])
        finally:
            shutil.rmtree(root, ignore_errors=True)


class Changes(unittest.TestCase):
    """The Changes panel's rows: the world's own folders and every file its
    lists name that git HEAD does not hold, wherever that file is."""

    def test_the_listed_files_and_the_world_folders(self):
        root = tempfile.mkdtemp(prefix="websession_ch_")
        try:
            content = make_tree(root)
            git = ["git", "-C", content, "-c", "user.name=t", "-c", "user.email=t@t"]
            subprocess.run(git + ["init", "-q"], check=True)
            subprocess.run(git + ["add", "-A"], check=True)
            subprocess.run(git + ["commit", "-q", "-m", "tree"], check=True)
            for rel in (home("feature", "torirs", "a.rs2"),      # torirs' list names it
                        home("feature", "osrs243", "a.rs2"),     # no torirs list names it
                        "pack/torirs/pack_revconfig_torirs.ini", "maps/torirs/m50_50.jm2", "maps/osrs243/m1_1.jm2"):
                os.makedirs(os.path.dirname(os.path.join(content, rel)), exist_ok=True)
                with open(os.path.join(content, rel), "a") as f:
                    f.write("changed\n")
            svc = type("Svc", (), {"content_root": content})()
            rows = asyncio.run(websession.Service.changes(svc, "torirs"))
            self.assertEqual(sorted((r["state"], r["path"]) for r in rows),
                             sorted([("modified", home("feature", "torirs", "a.rs2")),
                                     ("modified", "pack/torirs/pack_revconfig_torirs.ini"),
                                     ("new", "maps/torirs/m50_50.jm2")]))
        finally:
            shutil.rmtree(root, ignore_errors=True)


class Serving(ServiceCase):
    """The page's files are cacheable but never stale (ETag + no-cache, a 304
    for an unchanged one), text and wasm go gzipped, a boot file's 404 says
    the repository has no such file, and boot-etags lists a folder's ETags as
    the boot route gives them."""

    async def test_an_unchanged_file_is_a_304_without_a_body(self):
        status, hdrs, body = await self.http.request("GET", "/s/torirs/index.html")
        self.assertEqual(status, 200)
        self.assertEqual(hdrs["cache-control"], "no-cache")
        etag = hdrs["etag"]
        status, hdrs, body = await self.http.request("GET", "/s/torirs/index.html",
                                                     headers=["If-None-Match: %s" % etag])
        self.assertEqual((status, body), (304, b""))
        status, hdrs, _ = await self.http.request("GET", "/api/revconfigs")
        self.assertEqual(hdrs["cache-control"], "no-store")

    async def test_the_module_goes_gzipped_with_its_type(self):
        wasm = bytes(range(256)) * 64
        with open(os.path.join(self.root, "build-web", "torirs.wasm"), "wb") as f:
            f.write(wasm)
        status, hdrs, body = await self.http.request("GET", "/s/torirs/torirs.wasm",
                                                     headers=["Accept-Encoding: gzip, deflate, br"])
        self.assertEqual(status, 200)
        self.assertEqual(hdrs["content-type"], "application/wasm")
        self.assertEqual(hdrs["content-encoding"], "gzip")
        self.assertEqual(gzip.decompress(body), wasm)
        status, hdrs, body = await self.http.request("GET", "/s/torirs/torirs.wasm")
        self.assertNotIn("content-encoding", hdrs)
        self.assertEqual(body, wasm)

    async def test_a_missing_boot_file_says_so_and_a_listing_matches_the_route(self):
        status, hdrs, _ = await self.http.request("GET", "/s/torirs/boot/revconfig/torirs/nope.ini")
        self.assertEqual((status, hdrs.get("x-torirs-boot")), (404, "absent"))
        status, listing = await self.http.json("GET", "/s/torirs/boot-etags?root=revconfig/torirs&root=../x")
        self.assertEqual(status, 200)
        self.assertEqual(listing["roots"], ["revconfig/torirs"])
        path = "revconfig/torirs/client_revconfig_torirs.ini"
        status, hdrs, _ = await self.http.request("GET", "/s/torirs/boot/" + path)
        self.assertEqual(listing["files"], {path: hdrs["etag"]})


class Gate(ServiceCase):
    async def test_no_token_is_401(self):
        status, _, _ = await self.http.request("GET", "/api/revconfigs", cookie=False)
        self.assertEqual(status, 401)
        status, _, _ = await self.http.request("GET", "/api/revconfigs", cookie="wrong")
        self.assertEqual(status, 401)

    async def test_bearer_token_is_taken(self):
        status, _, _ = await self.http.request("GET", "/api/revconfigs", cookie=False,
                                               headers=["Authorization: Bearer %s" % TOKEN])
        self.assertEqual(status, 200)

    async def test_the_token_link_sets_the_cookie_and_drops_the_token(self):
        status, hdrs, _ = await self.http.request("GET", "/s/torirs/index.html?token=%s&a=1" % TOKEN, cookie=False)
        self.assertEqual(status, 303)
        self.assertEqual(hdrs["location"], "/s/torirs/index.html?a=1")
        self.assertIn("HttpOnly", hdrs["set-cookie"])
        self.assertIn("SameSite=Strict", hdrs["set-cookie"])
        status, _, _ = await self.http.request("GET", "/?token=nope", cookie=False)
        self.assertEqual(status, 401)

    async def test_another_host_header_is_refused(self):
        status, _, _ = await self.http.request("GET", "/api/revconfigs", host="evil.example:%d" % self.svc.port)
        self.assertEqual(status, 421)

    async def test_another_origin_is_refused(self):
        status, _, _ = await self.http.request("POST", "/api/sessions/torirs/open", origin="http://evil.example")
        self.assertEqual(status, 403)
        status, _, _ = await self.http.request("GET", "/api/revconfigs", origin="http://localhost:%d" % self.svc.port)
        self.assertEqual(status, 200)

    async def test_files_stay_under_their_roots(self):
        status, _, body = await self.http.request("GET", "/s/torirs/index.html")
        self.assertEqual((status, body), (200, b"<!doctype html>page"))
        for path in ["/s/torirs/../secret.txt", "/s/torirs/%2e%2e/secret.txt", "/s/torirs/boot/../secret.txt",
                     "/s/torirs/boot/%2e%2e%2fsecret.txt", "/s/torirs/boot//etc/passwd"]:
            status, _, body = await self.http.request("GET", path)
            self.assertIn(status, (403, 404), path)
            self.assertNotIn(b"outside the web root", body, path)
        status, _, body = await self.http.request("GET", "/s/torirs/boot/secret.txt")
        self.assertEqual(status, 200)  # the boot root is the repository: inside it

    async def test_the_file_state_route_stays_in_the_content_tree(self):
        status, body = await self.http.json("GET", "/api/sessions/torirs/file?path=%s&text=1" % home("feature", "torirs", "a.rs2"))
        self.assertEqual(status, 200)
        self.assertTrue(body["exists"])
        self.assertEqual(body["text"].replace("\r\n", "\n"), "[proc,a]\n")
        self.assertEqual(len(body["sha1"]), 40)
        for bad in ["../secret.txt", "/etc/passwd", "server/../../secret.txt", "server\\x"]:
            status, _, raw = await self.http.request("GET", "/api/sessions/torirs/file?path=" + bad)
            self.assertEqual(status, 403, bad)
            self.assertNotIn(b"outside the web root", raw)
        status, body = await self.http.json("GET", "/api/sessions/torirs/file?path=%s" % home("feature", "torirs", "new.rs2"))
        self.assertEqual((status, body["exists"]), (200, False))

    async def test_a_bad_world_name_is_refused(self):
        status, _, _ = await self.http.request("POST", "/api/sessions/..%2fx/open")
        self.assertIn(status, (400, 404))
        status, _, _ = await self.http.request("POST", "/api/sessions/Bad.Name/open")
        self.assertEqual(status, 400)
        status, _, body = await self.http.request("POST", "/api/sessions/nosuch/open")
        self.assertEqual(status, 404, body)
        self.assertNotIn("nosuch", self.svc.sessions and [w for w, s in self.svc.sessions.items() if s.proc])


class Sessions(ServiceCase):
    async def test_revconfigs_are_listed(self):
        status, body = await self.http.json("GET", "/api/revconfigs")
        self.assertEqual(status, 200)
        names = {r["name"]: r for r in body["revconfigs"]}
        self.assertEqual(sorted(names), ["osrs243", "torirs"])
        self.assertEqual(names["osrs243"]["kind"], "frozen revision")
        self.assertEqual(names["torirs"]["kind"], "own")

    async def test_open_spawns_once_and_a_second_open_joins(self):
        status, a = await self.http.json("POST", "/api/sessions/torirs/open")
        self.assertEqual(status, 200, a)
        self.assertTrue(a["spawned_here"])
        self.assertIn("/s/torirs/index.html?", a["editor_url"])
        self.assertNotIn("play_url", a)  # the fake's game server has no port: no account yet
        pid = self.svc.sessions["torirs"].proc.pid
        status, b = await self.http.json("POST", "/api/sessions/torirs/open")
        self.assertEqual(status, 200)
        self.assertEqual(self.svc.sessions["torirs"].proc.pid, pid)
        self.assertEqual(a["ports"]["maped"], b["ports"]["maped"])
        manifest = os.path.join(self.root, "build", "websession", "manifests", "manifest_torirs_mapeditor.ini")
        with open(manifest) as f:
            text = f.read()
        self.assertIn("client_revconfig=../../../revconfig/torirs/client_revconfig_torirs.ini", text)
        self.assertIn("dir=../../../cache.osrs243", text)
        status, p = await self.http.json("GET", "/api/sessions/torirs/play")
        play = os.path.join(self.root, "build", "websession", "manifests", "manifest_torirs_play.ini")
        with open(play) as f:
            text = f.read()
        self.assertIn("client_revconfig=../../../revconfig/torirs/client_revconfig_torirs.ini", text)
        self.assertIn("manifest_torirs_play.ini", p["play_url"].replace("%2F", "/"))
        self.assertIn("ws=game", p["play_url"])

    async def test_a_running_session_of_another_process_is_joined_not_spawned(self):
        port = websession.free_port()
        listener = socket.socket()
        listener.bind(("127.0.0.1", port))
        listener.listen(1)
        folder = os.path.join(self.root, "build", "sessions", "torirs")
        os.makedirs(folder)
        with open(os.path.join(folder, "session.json"), "w") as f:
            json.dump({"version": 1, "world": "torirs", "content_root": websession.norm_path(self.content),
                       "pids": {"torirsmaped": os.getpid(), "torirsserver": 0},
                       "ports": {"maped": port, "game": 1, "js5": 2, "io": 3, "debug": 4},
                       "debug": {"host": "127.0.0.1", "port": 4, "token": "x" * 64}, "server": "running",
                       "pair_generation": 2}, f)
        try:
            status, body = await self.http.json("POST", "/api/sessions/torirs/open")
            self.assertEqual(status, 200, body)
            self.assertFalse(body["spawned_here"])
            self.assertEqual(body["ports"]["maped"], port)
            self.assertIsNone(self.svc.sessions["torirs"].proc)
            self.assertNotIn("x" * 64, json.dumps(body))  # the debug token never reaches the browser
        finally:
            listener.close()

    async def test_a_dead_session_json_is_not_joined(self):
        folder = os.path.join(self.root, "build", "sessions", "torirs")
        os.makedirs(folder)
        with open(os.path.join(folder, "session.json"), "w") as f:
            json.dump({"world": "torirs", "content_root": websession.norm_path(self.content),
                       "pids": {"torirsmaped": 2 ** 22 + 12345}, "ports": {"maped": 1}}, f)
        status, body = await self.http.json("POST", "/api/sessions/torirs/open")
        self.assertEqual(status, 200, body)
        self.assertTrue(body["spawned_here"])

    async def test_the_maped_pipe_carries_bytes_both_ways(self):
        await self.http.json("POST", "/api/sessions/torirs/open")
        status, _, body = await self.http.request("GET", "/s/torirs/maped/ping?port=1")
        self.assertEqual(status, 200, body)
        status, _, pipe = await self.http.request("POST", "/s/torirs/maped/open?port=1")
        self.assertEqual(status, 200)
        self.assertTrue(pipe.isdigit())
        self.assertEqual(self.svc.sessions["torirs"].attached, 1)
        got = b""
        # Sent once: a poll that comes back empty (the echo took longer than
        # its wait, as on a loaded machine) must not send the bytes again.
        for i in range(20):
            status, _, out = await self.http.request("POST", "/s/torirs/maped/io?s=%s&wait=200" % pipe.decode(),
                                                     body=b"" if i else b"hello maped")
            self.assertEqual(status, 200)
            got += out
            if got == b"hello maped":
                break
        self.assertEqual(got, b"hello maped")
        status, _, _ = await self.http.request("POST", "/s/osrs243/maped/io?s=%s" % pipe.decode(), body=b"x")
        self.assertEqual(status, 410)  # another session's pipe id is not this one's
        status, _, _ = await self.http.request("POST", "/s/torirs/maped/close?s=%s" % pipe.decode())
        self.assertEqual(status, 204)
        self.assertEqual(self.svc.sessions["torirs"].attached, 0)
        status, _, _ = await self.http.request("POST", "/s/torirs/maped/io?s=%s" % pipe.decode())
        self.assertEqual(status, 410)

    async def test_the_tagged_link_s_blocking_read_neither_loses_nor_repeats(self):
        await self.http.json("POST", "/api/sessions/torirs/open")
        key = "0123456789abcdef0123456789abcdef"
        base = "/s/torirs/maped/sync?s=%s" % key
        got = b""
        status, hdrs, out = await self.http.request("POST", base + "&from=0&up=0&wait=200", body=b"hello")
        self.assertEqual(status, 200)
        self.assertEqual(hdrs["x-up-acked"], "5")
        got += out
        for _ in range(10):
            if got == b"hello":
                break
            status, hdrs, out = await self.http.request("POST", base + "&from=%d&up=5&wait=200" % len(got))
            got += out
        self.assertEqual(got, b"hello")
        # The page sends again from its oldest unacknowledged byte: the
        # server takes only what is new, and answers from the page's offset.
        status, hdrs, out = await self.http.request("POST", base + "&from=5&up=0&wait=200", body=b"hello world")
        self.assertEqual(hdrs["x-up-acked"], "11")
        for _ in range(10):
            if out == b" world":
                break
            status, hdrs, more = await self.http.request("POST", base + "&from=%d&up=11&wait=200" % (5 + len(out)))
            out += more
        self.assertEqual(out, b" world")
        status, _, _ = await self.http.request("POST", "/s/torirs/maped/sync?s=nothex&from=0&up=0")
        self.assertEqual(status, 410)
        self.assertEqual(self.svc.sessions["torirs"].attached, 1)

    async def test_idle_sessions_close_only_when_asked_and_unattached(self):
        await self.http.json("POST", "/api/sessions/torirs/open")
        s = self.svc.sessions["torirs"]
        self.assertEqual(await self.svc.sweep_idle(), [])  # off by default
        self.svc.idle_s = 1
        status, _, pipe = await self.http.request("POST", "/s/torirs/maped/open")
        s.last_activity -= 5
        self.assertEqual(await self.svc.sweep_idle(), [])  # a browser is attached
        await self.http.request("POST", "/s/torirs/maped/close?s=%s" % pipe.decode())
        s.last_activity -= 5
        self.assertEqual(await self.svc.sweep_idle(), ["torirs"])
        self.assertIsNone(s.proc)
        self.assertEqual(s.public()["state"], "stopped")

    async def test_a_swap_stops_the_session_left_when_no_page_uses_it(self):
        await self.http.json("POST", "/api/sessions/torirs/open")
        old = self.svc.sessions["torirs"].proc
        status, body = await self.http.json("POST", "/api/sessions/osrs243/open?leaving=torirs")
        self.assertEqual(status, 200, body)
        for _ in range(40):
            await asyncio.sleep(0.1)
            if self.svc.sessions["torirs"].proc is None:
                break
        self.assertIsNone(self.svc.sessions["torirs"].proc)
        self.assertIsNotNone(old.returncode)
        self.assertIsNotNone(self.svc.sessions["osrs243"].proc)

    async def test_a_swap_keeps_a_session_another_page_uses(self):
        await self.http.json("POST", "/api/sessions/torirs/open")
        status, _, pipe = await self.http.request("POST", "/s/torirs/maped/open")
        await self.http.json("POST", "/api/sessions/osrs243/open?leaving=torirs")
        await asyncio.sleep(2.5)
        self.assertIsNotNone(self.svc.sessions["torirs"].proc)
        await self.http.request("POST", "/s/torirs/maped/close?s=%s" % pipe.decode())

    async def test_breakpoints_are_kept_per_session(self):
        status, _, _ = await self.http.request("PUT", "/api/sessions/torirs/breakpoints",
                                               body=json.dumps({BP_FILE: [3, 1, 3, -2, "x"]}).encode())
        self.assertEqual(status, 200)
        status, body = await self.http.json("GET", "/api/sessions/torirs/breakpoints")
        self.assertEqual(body, {BP_FILE: [1, 3]})
        status, _, _ = await self.http.request("PUT", "/api/sessions/torirs/breakpoints", body=b"[1]")
        self.assertEqual(status, 400)

    async def test_close_stops_the_editor_server(self):
        await self.http.json("POST", "/api/sessions/torirs/open")
        proc = self.svc.sessions["torirs"].proc
        status, body = await self.http.json("POST", "/api/sessions/torirs/close")
        self.assertEqual(status, 200)
        self.assertEqual(body["state"], "stopped")
        self.assertIsNotNone(proc.returncode)

    async def test_a_refused_open_says_why(self):
        os.environ["FAKE_MAPED_REFUSE"] = "revconfig torirs is held by pid 1 (a test)"
        try:
            status, body = await self.http.json("POST", "/api/sessions/torirs/open")
        finally:
            del os.environ["FAKE_MAPED_REFUSE"]
        self.assertEqual(status, 502)
        self.assertEqual(body["state"], "failed")
        self.assertIn("held by pid 1", body["reason"])


class DapRelay(ServiceCase):
    async def test_the_token_is_added_to_attach_and_never_sent_back(self):
        seen = []

        async def fake_dap(reader, writer):
            while True:
                body = await websession.read_framed(reader)
                if body is None:
                    break
                msg = json.loads(body)
                seen.append(msg)
                reply = {"type": "response", "request_seq": msg["seq"], "command": msg["command"], "success": True}
                writer.write(websession.framed(json.dumps(reply).encode()))
                await writer.drain()

        dap = await asyncio.start_server(fake_dap, "127.0.0.1", 0)
        dap_port = dap.sockets[0].getsockname()[1]
        s = self.svc.session("torirs")
        s.info = {"world": "torirs", "debug": {"host": "127.0.0.1", "port": dap_port, "token": "secret-token"}}
        s.refresh = lambda: s  # the fake has no session.json: keep the info above
        r, w = await asyncio.open_connection("127.0.0.1", self.svc.port)
        key = base64.b64encode(os.urandom(16)).decode()
        w.write(("GET /s/torirs/dap HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                 "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nCookie: %s=%s\r\n\r\n"
                 % (self.svc.port, key, websession.COOKIE, TOKEN)).encode())
        await w.drain()
        head = await r.readuntil(b"\r\n\r\n")
        self.assertIn(b"101", head.split(b"\r\n")[0])
        self.assertIn(websession.ws_accept(key).encode(), head)

        def client_frame(text):
            data = text.encode()
            mask = os.urandom(4)
            masked = bytes(b ^ mask[i & 3] for i, b in enumerate(data))
            n = len(data)
            hdr = bytes([0x81, 0x80 | n]) if n < 126 else bytes([0x81, 0x80 | 126]) + n.to_bytes(2, "big")
            return hdr + mask + masked

        w.write(client_frame(json.dumps({"seq": 1, "type": "request", "command": "initialize", "arguments": {}})))
        w.write(client_frame(json.dumps({"seq": 2, "type": "request", "command": "attach", "arguments": {"repack": True}})))
        await w.drain()
        ws = websession.WebSocket(r, w)
        replies = [json.loads((await asyncio.wait_for(ws.recv(), 5))[1]) for _ in range(2)]
        self.assertEqual([x["command"] for x in replies], ["initialize", "attach"])
        self.assertNotIn("token", seen[0].get("arguments", {}))
        self.assertEqual(seen[1]["arguments"]["token"], "secret-token")
        self.assertTrue(seen[1]["arguments"]["repack"])
        w.close()
        dap.close()

    async def test_a_websocket_without_the_token_is_refused(self):
        r, w = await asyncio.open_connection("127.0.0.1", self.svc.port)
        w.write(("GET /s/torirs/dap HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                 "Sec-WebSocket-Key: x\r\nSec-WebSocket-Version: 13\r\n\r\n" % self.svc.port).encode())
        await w.drain()
        head = await r.read()
        self.assertTrue(head.startswith(b"HTTP/1.1 401"), head[:40])
        w.close()


if __name__ == "__main__":
    unittest.main(verbosity=2)

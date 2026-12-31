#!/usr/bin/env python3
"""Every game verb, called with no arguments, on a client that is in a world.

A verb's optional arguments are the request's case: absent, the verb answers
for "none given" or refuses in a sentence. It must never hand the absent value
to a helper that asserts it -- `npcs` did (agent_text_holds(plain, NULL) ->
strlen(NULL)), which in a release build is a segfault of the whole client.

The verbs are read from g_agent_verbs_game in src/agent/agent_verbs_game.c, so
a new one is covered without editing this file. The client boots the osrs243
world (the cache.osrs243 the tree ships beside it),
logs in on private saves and prefs, and waits until npcs are synced -- the
state in which `npcs` reaches its name matcher. The world is the tree's own
standalone server (src/build_opt/torirsserver, `--rev osrs243`) on a free port
over tcp, since only an EMBED_SERVER=1 client can embed one. Then each verb is
called with {} and must answer (ok, or ok:false with an error sentence) while
the client stays up.

    python3 tools/agent/test_game_verbs.py [--exe src/torirs] [--server src/build_opt/torirsserver]
    python3 tools/agent/test_game_verbs.py --rev osrs1 --pair build/servcache/osrs1 ...
"""

import argparse
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import torirs_agent  # noqa: E402


def game_verbs():
    path = os.path.join(REPO, "src", "agent", "agent_verbs_game.c")
    with open(path, encoding="utf-8") as f:
        text = f.read()
    start = text.index("g_agent_verbs_game[] = {")
    end = text.index("{ NULL, NULL, 0, NULL, NULL }", start)
    verbs = re.findall(r'\{\s*"([a-z_]+)",', text[start:end])
    if not verbs:
        sys.exit("test_game_verbs: found no verbs in %s" % path)
    return verbs


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


# Where the test character stands: near npcs, since `npcs` must reach its
# matcher. OS1's world has npcs only on Tutorial Island (its tutorial.spawn).
HOME = {"osrs1": "3094,3107"}
DEFAULT_HOME = "3222,3218"


def write_manifest(port, rev, cache=None, revconfig=None):
    """manifest_<rev>.ini on its shipped cache (or the pair's client cache),
    dialling the test's server, beside the original so its relative paths hold
    (manifests/.*.ini is the gitignored spelling for a generated one). The base
    manifest is the revision's own: its [cache:boot] identity is what the
    client decodes the cache as, so an osrs1 pair under the osrs243 manifest
    is read as 243 records and the client falls over before any verb."""
    source = os.path.join(REPO, "manifests", "manifest_%s.ini" % rev)
    if not os.path.isfile(source):
        sys.exit("test_game_verbs: no manifest for --rev %s (%s)" % (rev, source))
    target = os.path.join(REPO, "manifests", ".test_game_verbs.ini")
    with open(source, encoding="utf-8") as f:
        lines = f.read().split("\n")
    out = []
    for line in lines:
        if line.startswith("dir=../cache."):
            # The cache the server serves: the pair's client cache, or the
            # revision's full cache (not a manifest's .sparse variant).
            line = "dir=%s" % (os.path.relpath(cache, os.path.join(REPO, "manifests"))
                               if cache else "../cache.%s" % rev)
        elif revconfig and line.startswith("client_revconfig="):
            line = "client_revconfig=%s" % os.path.relpath(revconfig,
                                                           os.path.join(REPO, "manifests"))
        elif revconfig and line.startswith("client_revconfig_ui="):
            line = "client_revconfig_ui=%s" % os.path.relpath(
                revconfig.replace(".ini", "_ui.ini"), os.path.join(REPO, "manifests"))
        elif line.startswith("transport="):
            line = "transport=tcp"
        elif line.startswith("host="):
            line = "host=127.0.0.1"
        elif line.startswith("port="):
            line = "port=%d" % port
        out.append(line)
    with open(target, "w", encoding="utf-8") as f:
        f.write("\n".join(out))
    return target


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=None, help="the client (default src/torirs)")
    ap.add_argument("--keep", action="store_true", help="keep the scratch directory")
    ap.add_argument("--server", default=os.path.join(REPO, "src", "build_opt", "torirsserver"),
                    help="the world server (default src/build_opt/torirsserver)")
    ap.add_argument("--pair", help="a torirspack pair (<dir>/client, <dir>/server): the "
                                   "world boots from it, stamped, and the client is seeded "
                                   "with its client cache, e.g. build/servcache/torirs")
    ap.add_argument("--rev", default="osrs243",
                    help="the revision: the client boots manifests/manifest_<rev>.ini and "
                         "the server runs --rev <rev> (default osrs243; with --pair, the "
                         "pair's own, e.g. osrs1 for build/servcache/osrs1)")
    ap.add_argument("--client-revconfig", help="the client revconfig the manifest names "
                                               "(with --pair: the one whose [pack] is the "
                                               "pair's layout, or the world refuses the login)")
    args = ap.parse_args()

    if not args.pair and not os.path.isfile(
            os.path.join(REPO, "cache.%s" % args.rev, "main_file_cache.dat2")):
        sys.exit("test_game_verbs: no cache.%s -- fetch it, or pass --pair" % args.rev)
    verbs = game_verbs()
    if not os.path.isfile(args.server):
        sys.exit("test_game_verbs: %s is not built: make -C src torirsserver" % args.server)
    scratch = tempfile.mkdtemp(prefix="test_game_verbs_")
    port = free_port()
    pair_client = os.path.join(os.path.abspath(args.pair), "client") if args.pair else None
    manifest = write_manifest(port, args.rev, pair_client,
                              os.path.abspath(args.client_revconfig)
                              if args.client_revconfig else None)
    os.environ.update({
        "SDL_VIDEODRIVER": os.environ.get("SDL_VIDEODRIVER", "dummy"),
        "SDL_AUDIODRIVER": os.environ.get("SDL_AUDIODRIVER", "dummy"),
        "TORIRSSERVER_SAVES": os.path.join(scratch, "saves"),
        "TORIRSSERVER_TUTORIAL_HOME": HOME.get(args.rev, DEFAULT_HOME),
        "TORIRS_PREFS": os.path.join(scratch, "preferences.ini"),
        "TORIRS_PLUGIN_PREFS": os.path.join(scratch, "plugin_prefs.ini"),
    })
    os.makedirs(os.environ["TORIRSSERVER_SAVES"])
    failures = 0
    agent = None
    server = None
    server_log = os.path.join(scratch, "server.log")
    try:
        env = dict(os.environ)
        env.update({
            "TORIRSSERVER_CACHE": pair_client or os.path.join(REPO, "cache.%s" % args.rev),
            "TORIRSSERVER_CONTENT": os.path.join(REPO, "OSRS-Content", "osrs-content"),
            "TORIRSSERVER_DEV": "1",
            "TORIRS_STDERR_UNBUFFERED": "1",
        })
        if args.pair:
            # The pair's server cache, held to its client by the stamp; a
            # login naming another pack revconfig stem is refused (reply 6).
            env["TORIRSSERVER_SERVER_CACHE"] = os.path.join(os.path.abspath(args.pair), "server")
        with open(server_log, "wb") as sink:
            server = subprocess.Popen([os.path.abspath(args.server), str(port), "--rev", args.rev],
                                      cwd=scratch, env=env, stdout=sink, stderr=subprocess.STDOUT)
        deadline = time.time() + 300
        while True:
            with open(server_log, "rb") as f:
                if b"listening on" in f.read():
                    break
            if server.poll() is not None or time.time() > deadline:
                sys.exit("test_game_verbs: the server did not start; its log is %s" % server_log)
            time.sleep(0.5)
        agent, info = torirs_agent.start(
            manifest, port_file=os.path.join(scratch, "agent.port"), exe=args.exe, wait=300.0,
            extra=("--user", "verbtest", "--pass", "verbtest99"))
        if info.get("error"):
            sys.exit("test_game_verbs: %s" % info["error"])
        # In a world, with npcs synced: what `npcs` walks.
        deadline = time.time() + 240
        npc_count = 0
        while time.time() < deadline:
            # `npcs` with no name, every pass: the call the fault crashed on.
            try:
                reply = agent.call("npcs", limit=50)
                if reply.get("ok") and reply.get("npcs"):
                    npc_count = len(reply["npcs"])
                    break
                agent.call("wait", frames=20)
            except (ConnectionError, OSError) as e:
                print("  FAIL npcs with no name: the client stopped answering (%s); its log is %s"
                      % (e, info["log"]))
                failures += 1
                agent = None
                break
        if failures:
            print("test_game_verbs: %d failure(s)" % failures)
            return 1
        if not npc_count:
            sys.exit("test_game_verbs: no npc synced within 240 s; the client log is %s" % info["log"])
        print("test_game_verbs: in a world with %d npc(s); %d game verb(s): %s"
              % (npc_count, len(verbs), " ".join(verbs)))
        for verb in verbs:
            try:
                reply = agent.call(verb, timeout=60)
            except (ConnectionError, OSError) as e:
                failures += 1
                print("  FAIL %-12s the client stopped answering (%s); log %s" % (verb, e, info["log"]))
                break
            if reply.get("ok"):
                print("  ok   %-12s answered" % verb)
            elif isinstance(reply.get("error"), str) and reply["error"]:
                print("  ok   %-12s refused: %s" % (verb, reply["error"][:90]))
            else:
                failures += 1
                print("  FAIL %-12s neither an answer nor a sentence: %r" % (verb, reply))
        # The other shape of the same fault: an id and no name, which reaches the
        # same matcher (npc_click shares agent_npc_wanted with npcs).
        some = agent.call("npcs", limit=1)
        if some.get("ok") and some.get("npcs"):
            npc_id = some["npcs"][0]["id"]
            for verb in ("npcs", "npc_click"):
                try:
                    reply = agent.call(verb, timeout=60, npc_id=npc_id)
                except (ConnectionError, OSError) as e:
                    failures += 1
                    print("  FAIL %-12s npc_id=%d and no name: the client stopped answering (%s)" % (verb, npc_id, e))
                    break
                if reply.get("ok") or reply.get("error"):
                    print("  ok   %-12s npc_id=%d and no name: %s" % (verb, npc_id, "answered" if reply.get("ok") else "refused: " + reply["error"][:70]))
                else:
                    failures += 1
                    print("  FAIL %-12s npc_id=%d: neither an answer nor a sentence: %r" % (verb, npc_id, reply))
        # The chrome verbs in a play client (no editor): `ui` read the editor's
        # panel registry and segfaulted any play client (2026-12-11). It refuses
        # now, naming why; ui with panel= and ui_click by label reach the same
        # matcher and must answer too.
        for verb, kwargs, want in (("ui", {}, "not an editor window"),
                                   ("ui", {"visible_only": True}, "not an editor window"),
                                   ("ui", {"panel": "Catalog"}, "not an editor window"),
                                   ("ui_click", {"label": "no such caption", "panel": "Catalog"}, None)):
            try:
                reply = agent.call(verb, timeout=60, **kwargs)
            except (ConnectionError, OSError) as e:
                failures += 1
                print("  FAIL %-12s %r in a play client: the client stopped answering (%s)" % (verb, kwargs, e))
                break
            error = reply.get("error") if isinstance(reply.get("error"), str) else ""
            if reply.get("ok") or not error or (want and want not in error):
                failures += 1
                print("  FAIL %-12s %r in a play client: wanted a refusal%s, got %r"
                      % (verb, kwargs, " saying %r" % want if want else "", reply))
            else:
                print("  ok   %-12s %r in a play client refused: %s" % (verb, kwargs, error[:80]))
        # Still up after all of them.
        try:
            agent.request("hello")
        except Exception as e:  # noqa: BLE001
            failures += 1
            print("  FAIL the client did not answer hello after the verbs: %s" % e)
    finally:
        if agent is not None:
            try:
                agent.call("quit", timeout=10)
            except Exception:  # noqa: BLE001
                pass
        if server is not None:
            server.terminate()
            try:
                server.wait(timeout=30)
            except subprocess.TimeoutExpired:
                server.kill()
        try:
            os.remove(manifest)
        except OSError:
            pass
        if not args.keep:
            shutil.rmtree(scratch, ignore_errors=True)
    print("test_game_verbs: %d verb(s), %d failure(s)" % (len(verbs), failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

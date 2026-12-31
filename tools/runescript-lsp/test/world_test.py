#!/usr/bin/env python3
"""Drive runescript-lsp against the real content tree, one world at a time.

    make -C tools/runescript-lsp test-worlds
    python3 tools/runescript-lsp/test/world_test.py [content-root [binary]]

A world (pack/<w>/script.packsources and its pack revconfig) names the files it
compiles. A world's version of another file is a file of its own that its list
names, with a version note directly above the line (`// version of <path>`);
the list does not name <path>. Indexed whole, the tree answered
`[opnpc1,tanner]` with both the official file and torirs_extras's version of
it. These checks pin the per-world answers on content nobody wrote for the
test:

  - which file a trigger resolves to, per world;
  - that a world's own content resolves in it and is "not compiled" in another;
  - that a file a version note names says which file is the world's version
    of it, and that only the note says so (a listed file with no note above
    it is no file's version);
  - that editing script.packsources changes the answers without a restart
    (on a scratch tree whose `pack/` is a copy, whose folders down to the
    tanner's feature folder are its own, and whose everything else links to
    the real tree: POSIX only);
  - and it prints the index's size, time and memory per world.

The files are found as every reader finds them, by the worlds' lists
(tools/world_lists.py) and their version notes; the one path the test makes,
torirs's own tanner.rs2, is chosen by tools/content_layout.py home().

SKIPs when the tree is not there.
"""

import json
import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from protocol_test import Server, check, FAILURES, DEFAULT_BINARY, file_uri  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
DEFAULT_CONTENT = os.path.join(REPO_ROOT, "OSRS-Content", "osrs-content")

sys.path.insert(0, os.path.join(REPO_ROOT, "tools"))
import content_layout  # noqa: E402
import world_lists  # noqa: E402

# The files the checks use, from the content root: found by find_files().
TANNER = TANNER_EXTRAS = TANNER_TORIRS = COOKING = COOKING_TORIRS = THISTLE = None


def version_in(content_root, world, of):
    """The file `world`'s script list names with a version note of `of`
    directly above it (`// version of <of> [hash <h>]`), or None."""
    note = "// version of " + of
    previous = ""
    with open(os.path.join(content_root, "pack", world, "script.packsources"), encoding="utf-8") as handle:
        for line in handle:
            line = line.strip()
            if previous == note or previous.startswith(note + " "):
                return line or None
            previous = line
    return None


def find_files(content_root):
    """The test's files by the lists: the official tanner and cooking scripts
    (osrs243's), torirs_extras's and torirs's versions of them (the lines their
    notes name), the Thistlewick quest script (torirs's), and the place a new
    torirs version of the tanner goes (home() in torirs of his feature)."""
    global TANNER, TANNER_EXTRAS, TANNER_TORIRS, COOKING, COOKING_TORIRS, THISTLE
    TANNER = world_lists.find(content_root, "osrs243", "area_alkharid/tanner.rs2")
    TANNER_EXTRAS = version_in(content_root, "torirs_extras", TANNER)
    COOKING = world_lists.find(content_root, "osrs243", "skill_cooking/cooking.rs2")
    COOKING_TORIRS = version_in(content_root, "torirs", COOKING)
    THISTLE = world_lists.find(content_root, "torirs", "quest_thistlewick/quest_thistlewick.rs2")
    split = content_layout.split(TANNER, world_lists.worlds(content_root))
    check(split is not None, "the tanner's file is a feature's (scripts/<feature>/<world>/)", TANNER)
    if split is None:
        return
    TANNER_TORIRS = content_layout.home(split[0], "torirs", split[2])
    check(TANNER_EXTRAS is not None, "torirs_extras's list has its version of the tanner", TANNER)
    check(COOKING_TORIRS is not None, "torirs's list has its version of cooking.rs2", COOKING)
    check(not os.path.exists(os.path.join(content_root, TANNER_TORIRS)),
          "torirs has no version of the tanner yet", TANNER_TORIRS)


def uri_path(uri):
    path = uri[len("file://"):]
    if len(path) > 2 and path[0] == "/" and path[2] == ":":
        path = path[1:]
    return os.path.normcase(os.path.normpath(path))


def same_file(uri, path):
    return uri_path(uri) == os.path.normcase(os.path.normpath(path))


def resident_kb(pid):
    """VmRSS of a process, or None where /proc is not there."""
    try:
        with open(f"/proc/{pid}/status") as handle:
            for line in handle:
                if line.startswith("VmRSS:"):
                    return int(line.split()[1])
    except OSError:
        return None
    return None


class Session:
    """One server on one content root, with the world given on its command line."""

    def __init__(self, binary, content_root, world=None, options=None):
        args = ["--content-root", content_root]
        if world:
            args += ["--world", world]
        self.server = Server(binary, args)
        self.content_root = content_root
        started = time.time()
        self.result = self.server.request("initialize", {
            "processId": os.getpid(),
            "rootUri": None,
            "capabilities": {},
            "initializationOptions": options or {},
        })
        self.seconds = time.time() - started
        self.rss_kb = resident_kb(self.server.process.pid)
        self.server.notify("initialized", {})
        self.info = self.result["capabilities"].get("experimental", {}).get("runescriptWorld", {})
        self.texts = {}

    def path(self, relative):
        return os.path.join(self.content_root, *relative.split("/"))

    def open(self, relative):
        path = self.path(relative)
        with open(path, encoding="utf-8") as handle:
            text = handle.read()
        uri = file_uri(path)
        self.texts[uri] = text
        self.server.notify("textDocument/didOpen", {
            "textDocument": {"uri": uri, "languageId": "runescript", "version": 1, "text": text},
        })
        return uri

    def position(self, uri, needle, offset=1):
        for row, line in enumerate(self.texts[uri].split("\n")):
            column = line.find(needle)
            if column >= 0:
                return {"line": row, "character": column + offset}
        raise AssertionError(f"{needle!r} not found")

    def definition(self, uri, needle, offset=1):
        return self.server.request("textDocument/definition", {
            "textDocument": {"uri": uri}, "position": self.position(uri, needle, offset),
        }) or []

    def hover(self, uri, needle, offset=1):
        result = self.server.request("textDocument/hover", {
            "textDocument": {"uri": uri}, "position": self.position(uri, needle, offset),
        })
        return (result or {}).get("contents", {}).get("value", "")

    def symbols(self, query):
        return self.server.request("workspace/symbol", {"query": query}) or []

    def diagnostics(self, uri):
        # A request after the notification guarantees the server has answered it.
        self.server.request("textDocument/documentSymbol", {"textDocument": {"uri": uri}})
        published = [n["params"]["diagnostics"] for n in self.server.notifications
                     if n.get("method") == "textDocument/publishDiagnostics"
                     and n["params"]["uri"] == uri]
        return published[-1] if published else None

    def close(self):
        self.server.close()


def rs2_files(locations):
    return sorted({uri_path(entry["uri"]) for entry in locations
                   if entry["uri"].endswith(".rs2")})


def named(symbols, name):
    return [entry for entry in symbols if entry["name"] == name]


def tanner_case(binary, content_root, world, expected):
    """`[opnpc1,tanner]` resolves to exactly one file in `world`."""
    session = Session(binary, content_root, world)
    target = session.path(expected)
    uri = session.open(expected)

    found = named(session.symbols("[opnpc1,tanner]"), "[opnpc1,tanner]")
    check(len(found) == 1 and same_file(found[0]["location"]["uri"], target),
          f"{world}: workspace symbol [opnpc1,tanner] is {expected} only",
          json.dumps([entry["location"]["uri"] for entry in found]))

    files = rs2_files(session.definition(uri, "[opnpc1,tanner]", offset=9))
    check(files == [os.path.normcase(os.path.normpath(target))],
          f"{world}: definition of the tanner from his [opnpc1] header lands in {expected} only",
          str(files))
    hover = session.hover(uri, "[opnpc1,tanner]", offset=9)
    check("lookup tier: specific" in hover, f"{world}: the header's hover names its lookup tier",
          hover[-300:])
    diagnostics = session.diagnostics(uri)
    check(diagnostics is not None and not any(d.get("code") == "outside-world"
                                              for d in diagnostics),
          f"{world}: {os.path.basename(expected)} is compiled by the world", str(diagnostics)[:300])
    session.close()
    return session


def main():
    content_root = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_CONTENT
    binary = sys.argv[2] if len(sys.argv) > 2 else DEFAULT_BINARY

    if not os.path.isdir(os.path.join(content_root, "pack", "torirs")):
        print(f"SKIP: no content tree at {content_root}")
        return 0
    if not os.path.exists(binary):
        print(f"SKIP: no binary at {binary}")
        return 0
    content_root = os.path.abspath(content_root)
    find_files(content_root)
    if FAILURES:
        print(f"\n{len(FAILURES)} checks failed")
        return 1

    print("tanner, per world")
    tanner_case(binary, content_root, "torirs_extras", TANNER_EXTRAS)
    tanner_case(binary, content_root, "torirs", TANNER)
    tanner_case(binary, content_root, "osrs243", TANNER)

    print("\na world's own content")
    session = Session(binary, content_root, "torirs")
    uri = session.open(THISTLE)
    locations = session.definition(uri, "[opnpc1,thistle_elder]", offset=9)
    check(any(entry["uri"].endswith(".npc") for entry in locations),
          "torirs: thistle_elder resolves to its npc record", json.dumps(locations)[:300])
    diagnostics = session.diagnostics(uri)
    check(diagnostics == [], "torirs: the Thistlewick quest script has no diagnostics",
          str(diagnostics)[:400])

    print("\na file the world has its version of (the note above its list line)")
    cooking = session.open(COOKING)
    diagnostics = session.diagnostics(cooking) or []
    version = session.path(COOKING_TORIRS)
    check(len(diagnostics) == 1 and diagnostics[0]["severity"] == 3
          and diagnostics[0]["range"]["start"]["line"] == 0,
          "torirs: the official cooking.rs2 gets one information diagnostic at line 1",
          json.dumps(diagnostics)[:400])
    message = diagnostics[0]["message"] if diagnostics else ""
    check(message == f"not compiled by world torirs; world torirs compiles {COOKING_TORIRS}, "
          "its version of this file",
          "torirs: it names the world's version of it", message)
    related = (diagnostics[0].get("relatedInformation") or [{}])[0] if diagnostics else {}
    check(same_file(related.get("location", {}).get("uri", "file:///none"), version),
          "torirs: and links the world's file", json.dumps(related))
    session.close()

    session = Session(binary, content_root, "osrs243")
    uri = session.open(THISTLE)
    diagnostics = session.diagnostics(uri) or []
    check(len(diagnostics) == 1 and diagnostics[0]["message"] == "not compiled by world osrs243",
          "osrs243: the Thistlewick script is 'not compiled by world osrs243', and nothing else",
          json.dumps(diagnostics)[:400])
    locations = session.definition(uri, "[opnpc1,thistle_elder]", offset=9)
    check(not any(entry["uri"].endswith(".npc") for entry in locations),
          "osrs243: thistle_elder does not resolve there", json.dumps(locations)[:300])
    session.close()

    print("\nswitching world without a restart (initializationOptions, then a setting)")
    session = Session(binary, content_root, None, {"world": "torirs_extras"})
    check(session.info.get("world") == "torirs_extras" and session.info.get("mode") == "world",
          "initializationOptions.world picks the world", json.dumps(session.info))
    session.server.notify("workspace/didChangeConfiguration",
                          {"settings": {"runescript": {"world": "torirs"}}})
    uri = session.open(TANNER)
    found = named(session.symbols("[opnpc1,tanner]"), "[opnpc1,tanner]")
    check(len(found) == 1 and same_file(found[0]["location"]["uri"], session.path(TANNER)),
          "after the setting changes to torirs, [opnpc1,tanner] is the official file",
          json.dumps(found)[:300])
    worlds = [n["params"] for n in session.server.notifications
              if n.get("method") == "runescript/world"]
    check(bool(worlds) and worlds[-1].get("world") == "torirs",
          "runescript/world announces the switch", json.dumps(worlds[-1:])[:300])
    session.close()

    print("\nthe mode in force, per world")
    rows = []
    for world in [None, "osrs243", "torirs", "torirs_extras", "osrs1", "all"]:
        session = Session(binary, content_root, world)
        info = session.info
        rows.append((world or "auto", info.get("mode"), info.get("world"), info.get("files"),
                     info.get("names"), info.get("indexMs"), round(session.seconds, 2),
                     session.rss_kb))
        if world is None:
            check(info.get("world") == "osrs243",
                  "no world asked for: the tree's own revision's world (meta.ini rev_name)",
                  json.dumps(info))
            check(set(info.get("worlds", [])) >= {"osrs1", "osrs243", "torirs", "torirs_extras"},
                  "initialize lists the tree's worlds", json.dumps(info.get("worlds")))
        if world == "all":
            check(info.get("mode") == "tree", "`all` indexes the whole tree", json.dumps(info))
        session.close()
    print(f"\n  {'asked':14} {'mode':5} {'world':14} {'files':>6} {'names':>8} "
          f"{'index ms':>8} {'init s':>6} {'RSS MB':>7}")
    for asked, mode, world, files, names, ms, seconds, rss in rows:
        print(f"  {asked:14} {mode:5} {str(world):14} {files:6} {names:8} {ms:8} {seconds:6} "
              f"{(rss or 0) / 1024:7.0f}")

    edit_case(binary, content_root)

    print()
    if FAILURES:
        print(f"{len(FAILURES)} checks failed")
        return 1
    print("all checks passed")
    return 0


def shadow(content_root, scratch, folder):
    """`folder` (from the content root) and each folder above it made the
    scratch tree's own, every other entry beside them a link into the real
    tree: a file written there lands in the scratch tree, never through a
    link into the real one. pack/ is a copy."""
    parts = folder.split("/")
    for depth in range(len(parts) + 1):
        here = os.path.join(content_root, *parts[:depth])
        there = os.path.join(scratch, *parts[:depth])
        own = parts[depth] if depth < len(parts) else None
        os.makedirs(there, exist_ok=True)
        if depth == len(parts):
            break
        for entry in os.listdir(here):
            if entry == own:
                continue
            if depth == 0 and entry == "pack":
                shutil.copytree(os.path.join(here, entry), os.path.join(there, entry))
                continue
            os.symlink(os.path.join(here, entry), os.path.join(there, entry))
    for entry in os.listdir(os.path.join(content_root, *parts)):
        os.symlink(os.path.join(content_root, *parts, entry), os.path.join(scratch, *parts, entry))


def edit_case(binary, content_root):
    """The world's version of the official file, named in script.packsources in
    the official file's place, moves the answer with no restart; the version
    note above its line, and nothing else, says whose version it is."""
    print("\nediting script.packsources (scratch tree)")
    scratch = tempfile.mkdtemp(prefix="rslsp_world_")
    try:
        try:
            shadow(content_root, scratch, os.path.dirname(os.path.dirname(TANNER_TORIRS)))
        except (OSError, NotImplementedError) as error:
            print(f"  SKIP: cannot link the scratch tree here ({error})")
            return

        session = Session(binary, scratch, "torirs")
        official = session.path(TANNER)
        version = session.path(TANNER_TORIRS)
        uri = session.open(TANNER)
        files = rs2_files(session.definition(uri, "[opnpc1,tanner]", offset=9))
        check(files == [os.path.normcase(os.path.normpath(official))],
              "before: torirs compiles the official tanner.rs2", str(files))

        os.makedirs(os.path.dirname(version), exist_ok=True)
        shutil.copyfile(official, version)
        sources = session.path("pack/torirs/script.packsources")
        with open(sources, encoding="utf-8") as handle:
            original = handle.read()
        check(f"{TANNER}\n" in original, "torirs's list names the official tanner.rs2", "")

        # The world's file in the official file's place, with no note: the
        # world compiles it, and nothing says whose version it is.
        with open(sources, "w", encoding="utf-8") as handle:
            handle.write(original.replace(f"{TANNER}\n", f"{TANNER_TORIRS}\n"))
        started = time.time()
        session.server.notify("workspace/didChangeWatchedFiles", {
            "changes": [{"uri": file_uri(sources), "type": 2}],
        })
        files = rs2_files(session.definition(uri, "[opnpc1,tanner]", offset=9))
        seconds = time.time() - started
        check(files == [os.path.normcase(os.path.normpath(version))],
              f"after the world's line and didChangeWatchedFiles: the world's file (re-index {seconds:.2f} s)",
              str(files))
        diagnostics = session.diagnostics(uri) or []
        check(len(diagnostics) == 1 and diagnostics[0]["message"] == "not compiled by world torirs"
              and not diagnostics[0].get("relatedInformation"),
              "no note: the official file is only 'not compiled', whatever the world's path is",
              json.dumps(diagnostics)[:300])

        # The note above the line: now the official file names it.
        with open(sources, "w", encoding="utf-8") as handle:
            handle.write(original.replace(
                f"{TANNER}\n", f"// version of {TANNER} hash 0123456789abcdef\n{TANNER_TORIRS}\n"))
        session.server.notify("workspace/didChangeWatchedFiles", {
            "changes": [{"uri": file_uri(sources), "type": 2}],
        })
        diagnostics = session.diagnostics(uri) or []
        check(len(diagnostics) == 1 and diagnostics[0]["message"] ==
              f"not compiled by world torirs; world torirs compiles {TANNER_TORIRS}, its version of this file",
              "with the note: the open official file names the world's version of it",
              json.dumps(diagnostics)[:300])

        # A note that is not directly above the line says nothing.
        with open(sources, "w", encoding="utf-8") as handle:
            handle.write(original.replace(
                f"{TANNER}\n", f"// version of {TANNER}\n\n{TANNER_TORIRS}\n"))
        session.server.notify("workspace/didChangeWatchedFiles", {
            "changes": [{"uri": file_uri(sources), "type": 2}],
        })
        diagnostics = session.diagnostics(uri) or []
        check(len(diagnostics) == 1 and diagnostics[0]["message"] == "not compiled by world torirs",
              "a blank line between the note and the line: the note says nothing",
              json.dumps(diagnostics)[:300])

        # A client that watches nothing: the stamp check notices on its own.
        # The official file's line back, the world's file gone.
        with open(sources, "w", encoding="utf-8") as handle:
            handle.write(original)
        os.remove(version)
        time.sleep(2.2)
        files = rs2_files(session.definition(uri, "[opnpc1,tanner]", offset=9))
        check(files == [os.path.normcase(os.path.normpath(official))],
              "with the line taken out and no notification, the next request sees it",
              str(files))
        session.close()
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())

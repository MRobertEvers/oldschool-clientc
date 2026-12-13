#!/usr/bin/env python3
"""Agent verbs against a SLOW editor server: every effect happens exactly once.

The editor window never waits for its server (editor_host.h): an action that
finds its document or record still on its way runs again when it arrives, an
agent verb completes before it answers (and is asked again only when it
changed nothing), and `wait until=idle` returns once nothing the window asked
its server for is unanswered. This drives the real client through the agent
tool on a private content tree with every editor-server request delayed
(TORIRSMAPED_TEST_DELAY='*:<ms>'), and checks after each verb that its effect
landed ONCE: History rows, the unsaved count, the editor's state, and the
files a Save writes, byte for byte:

  make_copy (the very first verb after start), add_trigger, collision
  toggle_block (twice: before and after opening a second square), view
  open_squares, open_trigger, a catalog pick placed with world_click, a
  minimap paint, Undo; then make_copy / add_trigger again in a loop with an
  Undo and a Save between (a refused or retried action must leave nothing
  behind: no half-applied edit, no file written twice).

    python3 tools/agent/test_verb_waits.py [--exe src/torirs] [--delay-ms 1500] [--loops 3]
        [--content <private tree>] [--keep]

The client runs headless (SDL's dummy video driver), its editor server as its
own process with the delay. Without --content a private tree is made under the
scratch folder (a git worktree of OSRS-Content: torirs_agent.py content), so
`git diff` there is the record of what the verbs wrote.
"""

import argparse
import filecmp
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import torirs_agent  # noqa: E402

MANIFEST = os.path.join(REPO, "manifests", "manifest_torirs_mapeditor.ini")


class Run:
    def __init__(self, agent, tree, log, idle_ms):
        self.agent = agent
        self.tree = tree
        self.repo = os.path.dirname(tree)
        self.log = log
        self.idle_ms = idle_ms
        self.failures = 0
        self.rows = []

    def check(self, ok, what, detail=""):
        if not ok:
            self.failures += 1
        print("  %s %s%s" % ("ok  " if ok else "FAIL", what, (": " + detail) if detail else ""), flush=True)
        return ok

    def call(self, verb, **args):
        return self.agent.call(verb, timeout=self.idle_ms / 1000.0 + 120.0, **args)

    def idle(self):
        # The session's first pair build runs on for minutes: `settled` waits
        # for the editor link alone.
        reply = self.call("wait", until="settled", timeout_ms=self.idle_ms)
        if not reply.get("ok"):
            self.check(False, "wait until=settled", reply.get("error", ""))
        return reply

    def history(self):
        """The History panel's rows (the panel opened once, first)."""
        ui = self.call("ui", panel="History")
        for panel in ui.get("panels", []):
            if panel.get("title") != "History":
                continue
            for widget in panel.get("widgets", []):
                # row_count: `rows` is only the list's visible window (four
                # rows in a small History panel: what read as "a toggle was
                # not counted" on 2026-12-13).
                if widget.get("kind") in ("vlist", "list") and "row_count" in widget:
                    return widget["row_count"]
        return None

    def editor(self):
        return self.call("editor")

    def state(self):
        e = self.editor()
        return self.history(), e.get("unsaved"), e

    def git_diff(self, path):
        return subprocess.run(["git", "-C", self.repo, "diff", "--", path], capture_output=True, text=True).stdout

    def git_status(self):
        out = subprocess.run(["git", "-C", self.repo, "status", "--porcelain", "--untracked-files=all"],
                             capture_output=True, text=True).stdout
        return sorted(line[3:] for line in out.splitlines() if line.strip())

    def save(self):
        self.call("action", action="file.save_all")
        self.idle()
        unsaved = self.editor().get("unsaved")
        self.check(unsaved == 0, "Save all left nothing unsaved", "unsaved %r" % unsaved)

    def step(self, label, verb, want_rows, want_unsaved=None, **args):
        """One verb, then wait until idle: its History rows and unsaved count
        moved by exactly what it does, and an ok answer had its effect."""
        rows0, unsaved0, _ = self.state()
        t0 = time.time()
        reply = self.call(verb, **args)
        answered = time.time() - t0
        self.idle()
        rows1, unsaved1, e = self.state()
        ok = bool(reply.get("ok"))
        effect_rows = None if rows0 is None or rows1 is None else rows1 - rows0
        effect_unsaved = None if unsaved0 is None or unsaved1 is None else unsaved1 - unsaved0
        self.rows.append((label, ok, round(answered, 2), effect_rows, effect_unsaved))
        self.check(ok, "%s answered ok in %.2fs" % (label, answered),
                   (reply.get("status") or reply.get("message") or "")[:160] if ok else reply.get("error", "")[:160])
        if want_rows is None:
            # The verb says whether it changed anything: a row exactly then.
            said = (reply.get("status") or "") + (reply.get("message") or "")
            want_rows = 0 if (" 0 of " in said or "nothing" in said) else 1
        self.check(effect_rows == want_rows, "%s: History rows %r -> %r (+%r, want +%r)"
                   % (label, rows0, rows1, effect_rows, want_rows))
        if want_unsaved is not None:
            self.check(effect_unsaved == want_unsaved, "%s: unsaved %r -> %r (want +%r)"
                       % (label, unsaved0, unsaved1, want_unsaved))
        return reply, e


def panel_widgets(run, title):
    """The widgets of the panel titled `title` (opened first, through its
    View action), or None when this window has no such panel."""
    ui = run.call("ui", panel=title)
    for panel in ui.get("panels", []):
        if panel.get("title") == title and panel.get("visible", True):
            return panel.get("widgets", [])
    for action in run.call("actions", text=title.lower()).get("actions", []):
        if action.get("action", "").startswith("view."):
            run.call("action", action=action["action"])
            run.idle()
            break
    ui = run.call("ui", panel=title)
    for panel in ui.get("panels", []):
        if panel.get("title") == title:
            return panel.get("widgets", [])
    return None


def widget(widgets, label, kind=None):
    for w in widgets or []:
        if w.get("label") == label and (kind is None or w.get("kind") == kind):
            return w
    return None


def run_panel_actions(run):
    """The actions whose catalog lookup answered BUSY and returned without
    acting before (2026-12-13): each must act once, on the first click, with
    the server slow -- never "click again"."""
    # Shop: Open a shop by its key (the label query), then Check (the
    # owner's record and its op trigger query).
    shop = panel_widgets(run, "Shop builder")
    if run.check(shop is not None, "the Shop panel is there"):
        key = "the_lighthouse_store"
        run.call("ui_set", panel="Shop builder", label="Shop", text=key, enter=False)
        run.call("ui_click", panel="Shop builder", label="Open")
        run.idle()
        owner = widget(panel_widgets(run, "Shop builder"), "Owner npc")
        run.check(owner is not None and owner.get("text"), "Shop Open %s on the first click: its owner is read" % key,
                  json.dumps(owner)[:160])
        lines0 = len(run.call("log", limit=4000).get("lines", []))
        run.call("ui_click", panel="Shop builder", label="Check")
        run.idle()
        lines = run.call("log", limit=4000).get("lines", [])[lines0:]
        problems = widget(panel_widgets(run, "Shop builder"), "Problems")
        status = [w for w in panel_widgets(run, "Shop builder") or [] if w.get("kind") == "label" and w.get("text")]
        run.check(problems is not None and (problems.get("row_count", 0) > 0 or any("check" in (w.get("text") or "").lower()
                                                                                    for w in status)),
                  "Shop Check on the first click: it ran (problems or a verdict)",
                  json.dumps([w.get("text") for w in status])[:200] + " " + json.dumps(lines[-3:])[:200])
    # Accounts: Put here + Return (the obj query).
    acct = panel_widgets(run, "Accounts")
    if run.check(acct is not None, "the Accounts panel is there"):
        run.call("ui_set", panel="Accounts", label="Put here", text="coins", enter=True)
        run.idle()
        acct = panel_widgets(run, "Accounts")
        lists = [w for w in acct or [] if w.get("kind") == "vlist" and w.get("row_count", 0) > 0
                 and any("coin" in (r.get("text") or "").lower() for r in w.get("rows", []))]
        said = [l for l in run.call("log", limit=200).get("lines", []) if "accounts" in l.lower()]
        run.check(bool(lists) or bool(said), "Accounts Put here 'coins' + Return on the first press: listed, or a "
                  "sentence why not", json.dumps([w.get("label") for w in acct or []][:12])[:200] + json.dumps(said[-2:])[:200])
    # Spawns: a spawn's name typed as a display name (the name query).
    spawns = panel_widgets(run, "Spawns")
    if run.check(spawns is not None, "the Spawns panel is there"):
        listing = [w for w in spawns if w.get("kind") == "vlist" and w.get("row_count", 0) > 0 and w.get("rows")]
        if not listing:
            print("  skip Spawns name resolve: no spawn row listed near the camera")
        else:
            rows0, unsaved0, _ = run.state()
            run.call("ui_click", widget=listing[0]["id"], row=listing[0]["rows"][0]["row"])
            run.idle()
            run.call("ui_set", panel="Spawns", label="Spawn name", text="Hans", enter=False)
            run.call("ui_click", panel="Spawns", label="Apply edit")
            run.idle()
            rows1, unsaved1, _ = run.state()
            lines = run.call("log", limit=200).get("lines", [])
            said = [l for l in lines if "'Hans'" in l]
            run.check(rows1 == (rows0 or 0) + 1 or any("named 'Hans'" in l for l in said),
                      "Spawns Apply edit with a display name on the first click: one edit (or a sentence why not)",
                      "rows %r -> %r; %s" % (rows0, rows1, json.dumps(said[-2:])[:200]))


def file_bytes(path):
    with open(path, "rb") as f:
        return f.read()


def check_copy(run, reply, sources_before, label):
    """make_copy's files after a Save: the copy is the official file byte for
    byte, and scripts.sources gained exactly its two lines (the hash comment
    and the arrow), appended, once."""
    official = os.path.join(run.tree, reply.get("official", ""))
    copy = os.path.join(run.tree, reply.get("copy", ""))
    sources = os.path.join(run.tree, "pack", "torirs", "scripts.sources")
    run.check(os.path.isfile(copy) and filecmp.cmp(official, copy, shallow=False),
              "%s: the copy %s is the official file byte for byte" % (label, reply.get("copy")),
              "%d vs %d bytes" % (os.path.getsize(official) if os.path.isfile(official) else -1,
                                  os.path.getsize(copy) if os.path.isfile(copy) else -1))
    after = file_bytes(sources)
    added = after[len(sources_before):] if after.startswith(sources_before) else None
    run.check(added is not None, "%s: scripts.sources kept every byte it had (appended to, not rewritten)" % label,
              "%d -> %d bytes" % (len(sources_before), len(after)))
    if added is not None:
        lines = [line for line in added.decode("utf-8", "replace").splitlines() if line.strip()]
        arrows = [line for line in lines if "->" in line]
        run.check(len(arrows) == 1 and reply.get("copy", "") in arrows[0] and len(lines) <= 3,
                  "%s: scripts.sources gained one arrow line" % label, json.dumps(lines)[:300])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=None, help="the client (default: torirs_agent's)")
    ap.add_argument("--delay-ms", type=int, default=1500, help="every editor-server request's delay")
    ap.add_argument("--loops", type=int, default=3, help="make_copy / add_trigger rounds with Undo between")
    ap.add_argument("--content", help="a private content tree (default: make one in the scratch folder)")
    ap.add_argument("--keep", action="store_true", help="keep the scratch folder")
    args = ap.parse_args()

    scratch = tempfile.mkdtemp(prefix="test_verb_waits_")
    tree = os.path.abspath(args.content) if args.content else torirs_agent.make_content(os.path.join(scratch, "content"))
    settings = os.path.join(scratch, "settings")
    os.makedirs(settings)
    os.environ.update({
        "SDL_VIDEODRIVER": os.environ.get("SDL_VIDEODRIVER", "dummy"),
        "SDL_AUDIODRIVER": os.environ.get("SDL_AUDIODRIVER", "dummy"),
        "TORIRSMAPED_TEST_DELAY": "*:%d" % args.delay_ms if args.delay_ms > 0 else "",
        "TORIRS_EDITOR_LAYOUT": os.path.join(settings, "editor_layout.ini").replace("\\", "/"),
        "TORIRS_EDITOR_HOTKEYS": os.path.join(settings, "editor_hotkeys.ini").replace("\\", "/"),
        "TORIRS_EDITOR_PREFS": os.path.join(settings, "editor_prefs.ini").replace("\\", "/"),
        "TORIRS_EDITOR_RECENT": os.path.join(settings, "editor_recent.ini").replace("\\", "/"),
        "TORIRS_PREFS": os.path.join(settings, "preferences.ini").replace("\\", "/"),
    })
    # Every request waits `delay`; a verb is a handful of them in a row.
    idle_ms = max(30000, args.delay_ms * 40)
    agent = None
    run = None
    try:
        agent, info = torirs_agent.start(MANIFEST, window="1280x800", port_file=os.path.join(scratch, "agent.port"),
                                         exe=args.exe, wait=600.0, content=tree)
        if info.get("error"):
            sys.exit("test_verb_waits: %s" % info["error"])
        run = Run(agent, tree, info["log"], idle_ms)
        print("test_verb_waits: editor up on %s, every request delayed %d ms" % (tree, args.delay_ms), flush=True)
        # The first call, always: no real editor is ever started.
        logger = "echo {path}:{line}"
        armed = run.call("external_editor", command=logger)
        run.check(armed.get("template") == logger and armed.get("held") is False, "a logger is the external editor",
                  json.dumps(armed)[:200])
        # The History panel open, so `ui` lists its rows.
        for action in run.call("actions", text="history").get("actions", []):
            if action.get("action", "").startswith("view."):
                run.call("action", action=action["action"])
                break
        sources = os.path.join(tree, "pack", "torirs", "scripts.sources")
        sources0 = file_bytes(sources)

        # 1. make_copy as the first verb after start (with History opened by
        #    the first `state`, which waits for nothing).
        reply, _ = run.step("make_copy npc:tanner (first verb)", "make_copy", 1, 2, entity="npc:tanner")
        run.save()
        if reply.get("ok"):
            check_copy(run, reply, sources0, "make_copy (first verb)")

        # 2. add_trigger: one header appended, once.
        reply, _ = run.step("add_trigger npc:thistle_elder opnpc5", "add_trigger", 1, 1,
                            entity="npc:thistle_elder", trigger="opnpc5")
        target = reply.get("target") or ""
        run.save()
        if reply.get("ok") and target:
            diff = run.git_diff(target) or open(os.path.join(tree, target), encoding="utf-8", errors="replace").read()
            removed = [l for l in diff.splitlines() if l.startswith("-") and not l.startswith("---")]
            header = reply.get("header") or ""
            text = file_bytes(os.path.join(tree, target)).decode("utf-8", "replace")
            run.check(not removed, "add_trigger: %s was only appended to" % target, "\n".join(removed[:4]))
            run.check(header and text.count(header) == 1, "add_trigger: the header %r is in it once" % header,
                      "%d times" % text.count(header))

        # 3. Collision toggle in the first square, a second square, a toggle there.
        run.step("collision toggle_block 3200,3200", "collision", 1, None, x=3200, z=3200, level=0,
                 action="toggle_block")
        before = run.editor().get("squares_open") or []
        opened = run.call("view", open_squares=[51, 50, 51, 50])
        run.check(opened.get("ok"), "view open_squares answered", json.dumps(opened)[:200])
        run.idle()
        after = run.editor().get("squares_open") or []
        run.check(any(s.get("x") == 51 and s.get("z") == 50 for s in after),
                  "view open_squares 51,50: the square is open", "%d -> %d squares" % (len(before), len(after)))
        run.call("camera", x=3300, z=3210)
        run.idle()
        run.step("collision toggle_block 3300,3210 (new square)", "collision", 1, None, x=3300, z=3210, level=0,
                 action="toggle_block")

        # 4. open_trigger: no edit; the logger is asked once.
        run.step("open_trigger npc:tanner", "open_trigger", 0, 0, entity="npc:tanner")

        # 5. A catalog pick placed with the Place tool.
        run.call("ui_set", panel="Catalog", label="Find", text="crate")
        run.idle()
        ui = run.call("ui", panel="Catalog", visible_only=True)
        listing = None
        for panel in ui.get("panels", []):
            for widget in panel.get("widgets", []):
                if widget.get("kind") in ("vlist", "list") and widget.get("rows"):
                    listing = listing or widget
        if run.check(listing is not None, "Catalog find 'crate' lists rows"):
            # A crate itself (the first row can be a multiloc with no model).
            rows = [r for r in listing["rows"] if "crate" in r.get("text", "") and "multiloc" not in r.get("text", "")]
            run.call("ui_click", widget=listing["id"], row=(rows[0] if rows else listing["rows"][0])["row"])
            run.idle()
            pick = run.editor().get("pick") or {}
            run.check(pick.get("kind") in ("loc", "npc", "obj"), "a catalog row is the pick", json.dumps(pick))
            run.call("action", action="tool.place")
            run.call("camera", x=3205, z=3205)
            run.idle()
            run.step("world_click 3205,3205 with Place", "world_click", 1, None, x=3205, z=3205, level=0)

        # 6. A minimap paint (the Palette's floor picks), one undo step.
        # With the Palette's floor picks already the tile's, it changes
        # nothing and says so ("0 of 1 tile changed"): no row then.
        reply, _ = run.step("minimap_paint 3210,3206", "minimap_paint", None, None, x=3210, z=3206)

        # 6b. The panel actions that used to drop a click while their catalog
        #     answer was on its way.
        run_panel_actions(run)

        # 7. Undo: one row back, once.
        run.step("undo (action edit.undo)", "action", 0, None, action="edit.undo")

        run.save()

        # 8. make_copy / add_trigger again, with Undo between, the files
        #    checked after every Save.
        for n in range(args.loops):
            sources_now = file_bytes(sources)
            status_before = run.git_status()
            # Its row takes the place of the row the last Undo undid (a new
            # edit drops the redo tail): the row count stays.
            reply, _ = run.step("make_copy npc:farmer round %d" % (n + 1), "make_copy", 0, 2, entity="npc:farmer")
            run.save()
            if reply.get("ok"):
                check_copy(run, reply, sources_now, "make_copy round %d" % (n + 1))
            run.step("undo the copy round %d" % (n + 1), "action", 0, None, action="edit.undo")
            run.save()
            run.check(file_bytes(sources) == sources_now and run.git_status() == status_before,
                      "round %d: after Undo and Save the tree is as before the copy" % (n + 1),
                      json.dumps(sorted(set(run.git_status()) ^ set(status_before)))[:300])

        lines = run.call("log", limit=2000).get("lines", [])
        blocked = [l for l in lines if "blocked the window" in l or "waits for its answer inside a call" in l]
        run.check(not blocked, "no request held the window", json.dumps(blocked[:3]))
        launches = [l for l in lines if "echo " in l and ("not started" in l or "launch" in l)]
        print("  (logger launches: %d)" % len(launches))
    finally:
        if agent is not None:
            try:
                agent.call("quit", timeout=30, discard=True)
            except Exception:  # noqa: BLE001
                pass
        if run is not None:
            print("\n| verb | answered ok | answer (s) | History rows | unsaved |")
            print("|---|---|---|---|---|")
            for label, ok, seconds, rows, unsaved in run.rows:
                print("| %s | %s | %.2f | %+d | %s |" % (label, "yes" if ok else "NO", seconds,
                                                     rows if rows is not None else -999,
                                                     "%+d" % unsaved if unsaved is not None else "?"))
        if not args.keep and not args.content:
            git_dir, _ = torirs_agent.content_git_dir()
            subprocess.run(["git", "--git-dir", git_dir, "worktree", "remove", "--force",
                            os.path.join(scratch, "content", "repo")], capture_output=True)
            shutil.rmtree(scratch, ignore_errors=True)
        elif args.keep:
            print("test_verb_waits: scratch kept in %s" % scratch)
    failures = run.failures if run else 1
    print("test_verb_waits: %d failure(s)" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

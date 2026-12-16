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
        self.panel_rows = []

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


def find_panel(run, title, visible_only=False):
    """The panel titled `title` as `ui` lists it, or None."""
    args = {"panel": title}
    if visible_only:
        args["visible_only"] = True
    for panel in run.call("ui", **args).get("panels", []):
        if panel.get("title") == title:
            return panel
    return None


def open_panel(run, title, view_action):
    """Open the panel through ITS OWN View action (a toggle: only when it is
    closed) and say whether it is on screen (`ui ... visible_only=true`)."""
    panel = find_panel(run, title)
    if panel is None or not panel.get("visible"):
        run.call("action", action=view_action)
        run.idle()
    panel = find_panel(run, title, visible_only=True)
    run.check(panel is not None and panel.get("visible", True), "%s is open (%s) and on screen" % (title, view_action),
              json.dumps(panel)[:160] if panel else "not listed with visible_only")
    return panel is not None


def panel_widgets(run, title):
    panel = find_panel(run, title)
    return panel.get("widgets", []) if panel else []


def widget(widgets, label, kind=None):
    for w in widgets or []:
        if w.get("label") == label and (kind is None or w.get("kind") == kind):
            return w
    return None


def status_label(run, title, prefix):
    """The panel's labels whose text starts with `prefix` (its status line)."""
    return [w.get("label") or w.get("text") or "" for w in panel_widgets(run, title)
            if w.get("kind") == "label" and (w.get("label") or w.get("text") or "").startswith(prefix)]


def log_count(run, cursor, needle):
    """Console lines since `cursor` that contain `needle`."""
    reply = run.call("log", since=cursor, limit=2000)
    return sum(1 for line in reply.get("lines", []) if needle in line), reply


def log_cursor(run):
    return run.call("log", limit=1).get("cursor", 0)


def once(run, label, act, effect, needle=None):
    """Do `act` ONCE (nothing done before it since the panel opened), wait
    until the link is settled, then `effect()` -> (ok, detail); with `needle`,
    the Console says it exactly once."""
    cursor = log_cursor(run)
    act()
    run.idle()
    ok, detail = effect()
    said = None
    if needle is not None:
        said, _ = log_count(run, cursor, needle)
    run.panel_rows.append((label, ok, said))
    run.check(ok, "%s on the first click" % label, detail)
    if needle is not None:
        run.check(said == 1, "%s ran exactly once" % label, "%r said %d times" % (needle, said))


def make_test_shop(run, key, copy_key):
    """A shop the builder wrote (New, an owner, a row, Save), copied on disk to
    `copy_key`: a pair no document of this window holds, so its Open fetches
    both through the slow server. The builder's files are found as every
    reader finds them, by the worlds' lists (pack/<world>/*.packsources); each
    copy's line goes in the same list, after its source's."""
    run.call("ui_set", panel="Shop builder", label="Shop", text=key, enter=False)
    run.call("ui_click", panel="Shop builder", label="New")
    run.idle()
    # An npc with op3 "Trade" and no [opnpc3,...] anywhere: Save's check passes.
    run.call("ui_set", panel="Shop builder", label="Owner npc", text="auburn_tanner", enter=False)
    # A cache inv no shop script stocks (Save refuses an unbound one).
    run.call("ui_set", panel="Shop builder", label="Cache inv", text="wyrmscraig_general_shop", enter=False)
    run.call("ui_set", panel="Shop builder", label="obj", text="coins", enter=False)
    run.call("ui_click", panel="Shop builder", label="+ stock")
    run.idle()
    run.call("ui_click", panel="Shop builder", label="Save")
    run.idle()
    made = set()
    pack = os.path.join(run.tree, "pack")
    for world in sorted(os.listdir(pack)):
        if not os.path.isdir(os.path.join(pack, world)):
            continue
        for list_name in sorted(os.listdir(os.path.join(pack, world))):
            if not list_name.endswith(".packsources"):
                continue
            list_path = os.path.join(pack, world, list_name)
            with open(list_path, encoding="utf-8", newline="") as f:
                lines = f.read().splitlines(True)
            out = []
            for line in lines:
                out.append(line)
                rel = line.strip()
                if rel.rsplit("/", 1)[-1] not in (key + ".rs2", key + ".inv"):
                    continue
                copy_rel = rel.replace(key, copy_key)
                out.append(line.replace(rel, copy_rel))
                if rel in made:
                    continue
                made.add(rel)
                target = os.path.join(run.tree, copy_rel)
                os.makedirs(os.path.dirname(target), exist_ok=True)
                with open(os.path.join(run.tree, rel), "rb") as f:
                    text = f.read().replace(key.encode(), copy_key.encode())
                with open(target, "wb") as f:
                    f.write(text)
            if len(out) != len(lines):
                with open(list_path, "w", encoding="utf-8", newline="") as f:
                    f.write("".join(out))
    return len(made)


def run_panel_actions(run):
    """Each panel action that asks the catalog or opens a document clicked
    ONCE, as the first thing after its preconditions, with every server
    request slow: it must have its effect once, never "click again"."""
    # Shop builder: Open (the pair's documents and the generated-shop query),
    # then Check (the owner's record, its op trigger query, the inv).
    if open_panel(run, "Shop builder", "view.shop"):
        made = make_test_shop(run, "y7waitshop", "y7waitcopy")
        run.check(made == 2, "the builder saved a shop to copy", "%d files" % made)
        run.call("ui_set", panel="Shop builder", label="Shop", text="y7waitcopy", enter=False)
        once(run, "Shop builder Open", lambda: run.call("ui_click", panel="Shop builder", label="Open"),
             lambda: ((widget(panel_widgets(run, "Shop builder"), "Owner npc") or {}).get("text") == "auburn_tanner",
                      json.dumps(widget(panel_widgets(run, "Shop builder"), "Owner npc"))[:160]),
             needle="Opened shop y7waitcopy")
        once(run, "Shop builder Check", lambda: run.call("ui_click", panel="Shop builder", label="Check"),
             lambda: (bool(status_label(run, "Shop builder", "Check: ")), json.dumps(status_label(run, "Shop builder", ""))[:200]),
             needle="Check: ")
    # Accounts: an account made and chosen (offline: edits write its save),
    # the Items tab, then Put here + Return (the obj query): the Return runs
    # once -- it puts coins in the selected slot, or says to click one.
    if open_panel(run, "Accounts", "view.accounts"):
        run.call("ui_set", panel="Accounts", label="Name", text="y7wait", enter=False)
        run.call("ui_set", panel="Accounts", label="Password", text="slowlink42", enter=False)
        run.call("ui_click", panel="Accounts", label="New account")
        run.idle()
        chosen = None
        for _ in range(60):
            chosen = (widget(panel_widgets(run, "Accounts"), "Account") or {}).get("text")
            if chosen == "y7wait":
                break
            run.call("wait", frames=10)
        if run.check(chosen == "y7wait", "Accounts: account y7wait made and chosen", repr(chosen)):
            tabs = [w for w in panel_widgets(run, "Accounts") if w.get("kind") == "tabstrip"]
            run.call("ui_click", widget=tabs[0]["id"], tab=1)
            run.idle()

            # Slot 0 of the Backpack (the Items tab shows the Equipment
            # first) selected by a click in the well, as a user does: the
            # put itself is proved, not only "click a slot first".
            run.agent.select("Backpack", label="Container", panel="Accounts")
            run.idle()
            wells = [w for w in panel_widgets(run, "Accounts") if w.get("kind") == "graph" and w.get("rect")
                     and w.get("visible", True)]
            print("  (Accounts wells: %s)" % json.dumps([{k: w.get(k) for k in ("id", "rect", "visible", "hidden")}
                                                       for w in wells]))

            def slot0_said():
                return status_label(run, "Accounts", "slot 0") + [l for l in status_label(run, "Accounts", "")
                                                                  if "(slot 0)" in l]
            if run.check(bool(wells), "Accounts: the Items well is listed", json.dumps(panel_widgets(run, "Accounts"))[:200]):
                # The backpack's first cell (accounts_panel.c ACCT_INV_X/Y,
                # CELL_W/H: its middle); the Items tab's well is the one a
                # click there selects (the Account tab's loadout well is
                # listed too).
                for well in wells:
                    rect = well["rect"]
                    run.call("mouse", x=rect[0] + 8 + 20, y=rect[1] + 4 + 17)
                    run.idle()
                    if slot0_said():
                        break
            slot_said = slot0_said()
            run.check(bool(slot_said), "Accounts: a click in the well selected slot 0",
                      json.dumps([w.get("label") or w.get("text") for w in panel_widgets(run, "Accounts")
                                  if w.get("kind") == "label"])[:300])

            def put_said():
                n, reply = log_count(run, put_cursor[0], "accounts: ")
                lines = [l for l in reply.get("lines", []) if "slot 0 <- " in l]
                agrees = False
                for _ in range(60):
                    if status_label(run, "Accounts", "view agrees with the last Set"):
                        agrees = True
                        break
                    run.call("wait", frames=10)
                return len(lines) == 1 and agrees, "put lines %s; verify %r" % (
                    json.dumps(lines)[:200], status_label(run, "Accounts", "view agrees"))
            put_cursor = [log_cursor(run)]
            once(run, "Accounts Put here + Return (into slot 0)", lambda: run.call("ui_set", panel="Accounts",
                                                                                     label="Put here", text="coins",
                                                                                     enter=True), put_said)
    # Quest board: a quest opened, its triggers read through the catalog.
    if open_panel(run, "Quest board", "view.quest"):
        run.call("ui_set", panel="Quest board", label="Quest", text="arthur", enter=False)

        def quest_parts():
            parts = [w for w in panel_widgets(run, "Quest board") if w.get("kind") == "vlist" and "part" in (w.get("label") or "")]
            count = parts[0].get("row_count", 0) if parts else 0
            return count > 0, "%d parts" % count
        # The board is said once, by the read that has every answer (the
        # Open runs again when the catalog's are in).
        once(run, "Quest board Open (triggers)", lambda: run.call("ui_click", panel="Quest board", label="Open"), quest_parts,
             needle="Quest arthur: ")
    # Catalog palette: a Catalog pick added with the hotkey (the pick's record).
    if open_panel(run, "Catalog palette", "view.catalog_palette"):
        run.call("ui_set", panel="Catalog palette", label="Name", text="y7wait", enter=False)
        run.call("ui_click", panel="Catalog palette", label="New palette")
        run.idle()
        open_panel(run, "Catalog", "view.catalog")
        run.call("ui_set", panel="Catalog", label="Find", text="barrel")
        run.idle()
        catalog = find_panel(run, "Catalog", visible_only=True) or {}
        lists = [w for w in catalog.get("widgets", []) if w.get("kind") in ("vlist", "list") and w.get("rows")]
        if run.check(bool(lists), "Catalog find 'barrel' lists rows"):
            run.call("ui_click", widget=lists[0]["id"], row=lists[0]["rows"][-1]["row"])
            run.idle()
            once(run, "Catalog palette Add pick (ctrl+shift+a)", lambda: run.call("key", chord="ctrl+shift+a"),
                 lambda: (True, ""), needle="to the palette")
    # Instance: the loc selected in the World as the trigger (its record).
    # The palette's pick (a barrel, Place armed) put down near the camera,
    # then selected.
    x, z = 3214, 3214
    run.call("camera", x=x, z=z)
    run.call("wait", until="idle", timeout_ms=run.idle_ms)
    # The panels opened so far cover the World in a small window: hidden
    # for the two clicks (a toggle), shown again after.
    run.call("action", action="view.hide_panels")
    run.idle()
    # force: a loc's tile can hover as its neighbour (a tall model).
    placed = run.call("world_click", x=x, z=z, level=0, force=True)
    run.idle()
    run.call("action", action="tool.select")
    picked = run.call("world_click", x=x, z=z, level=0, force=True)
    run.idle()
    run.call("action", action="view.hide_panels")
    run.idle()
    print("  (place: %s; select: %s)" % ((placed.get("status") or placed.get("error") or "")[:100],
                                       (picked.get("status") or picked.get("error") or "")[:100]))
    if run.check((run.editor().get("selection") or {}).get("locs", 0) > 0, "a loc is selected at %d,%d" % (x, z)):
        once(run, "Instance open selection (file.new_instance)", lambda: run.call("action", action="file.new_instance"),
             lambda: (bool((widget(panel_widgets(run, "New instance"), "Trigger loc") or {}).get("text")),
                      json.dumps(widget(panel_widgets(run, "New instance"), "Trigger loc"))[:160]))
        run.call("ui_click", panel="New instance", label="Cancel")
        run.idle()
    # Record: the pick's record (catalog.edit_record), Set field (its
    # document, one edit).
    run.call("action", action="catalog.edit_record")
    run.idle()
    if open_panel(run, "Record", "view.record"):
        run.call("ui_set", panel="Record", label="Field", text="op5", enter=False)
        run.call("ui_set", panel="Record", label="Value", text="Wait-test", enter=False)
        before, unsaved0, _ = run.state()
        once(run, "Record Set field", lambda: run.call("ui_click", panel="Record", label="Set field"),
             lambda: (run.history() == (before or 0) + 1, "History rows %r -> %r" % (before, run.history())))
    # Spawns in a square whose spawn file is the torirs world's own (m73_56:
    # the shared files' rows are shown, not edited): a row selected; a display
    # name typed and Applied (the name query), then Edit npc... (the NPC
    # editor's document).
    run.call("view", open_squares=[73, 56, 73, 56])
    run.idle()
    run.call("camera", x=4696, z=3632)
    run.call("wait", until="idle", timeout_ms=run.idle_ms)
    # The Spawns list follows the selected tile's square (the barrel's,
    # m50_50, until now), not the camera: a tile of m73_56 selected, as a
    # user clicks one.
    run.call("action", action="view.hide_panels")
    run.idle()
    run.call("action", action="tool.select")
    run.call("world_click", x=4696, z=3632, level=0, force=True)
    run.idle()
    run.call("action", action="view.hide_panels")
    run.idle()
    if open_panel(run, "Spawns", "view.spawns"):
        for _ in range(60):
            if status_label(run, "Spawns", "m73_56:"):
                break
            run.call("wait", frames=10)
        listing = [w for w in panel_widgets(run, "Spawns") if w.get("kind") == "vlist" and w.get("row_count", 0) > 0]
        rows = [r for r in (listing[0].get("rows") or []) if " npc " in r.get("text", "")
                and not r.get("text", "").startswith("~")] if listing else []
        if run.check(bool(rows), "Spawns lists the world's own npc rows at m73_56", json.dumps(listing[:1])[:200]):
            run.call("ui_click", widget=listing[0]["id"], row=rows[0]["row"])
            run.idle()
            run.call("ui_set", panel="Spawns", label="Spawn name", text="Hans", enter=False)
            before, unsaved0, _ = run.state()
            once(run, "Spawns Apply edit (display name)", lambda: run.call("ui_click", panel="Spawns", label="Apply edit"),
                 lambda: (run.history() == (before or 0) + 1, "History rows %r -> %r" % (before, run.history())),
                 needle="'Hans' is npc hans")
            once(run, "Spawns Edit npc...", lambda: run.call("ui_click", panel="Spawns", label="Edit npc..."),
                 lambda: (find_panel(run, "NPC editor", visible_only=True) is not None
                          or find_panel(run, "Record", visible_only=True) is not None,
                          "NPC editor / Record not on screen"))


def file_bytes(path):
    with open(path, "rb") as f:
        return f.read()


def check_copy(run, reply, sources_before, label):
    """make_copy's files after a Save: the world's version is the official
    file byte for byte, and in script.packsources its line took the official
    file's line (a `// version of <official> hash <h>` note directly above
    it), every other line as it was (the lists name every file; no arrow
    lines)."""
    official = os.path.join(run.tree, reply.get("official", ""))
    copy = os.path.join(run.tree, reply.get("copy", ""))
    sources = os.path.join(run.tree, "pack", "torirs", "script.packsources")
    run.check(os.path.isfile(copy) and filecmp.cmp(official, copy, shallow=False),
              "%s: the copy %s is the official file byte for byte" % (label, reply.get("copy")),
              "%d vs %d bytes" % (os.path.getsize(official) if os.path.isfile(official) else -1,
                                  os.path.getsize(copy) if os.path.isfile(copy) else -1))
    official_rel = reply.get("official", "").replace("\\", "/")
    copy_rel = reply.get("copy", "").replace("\\", "/")
    before = sources_before.decode("utf-8", "replace").splitlines()
    after = file_bytes(sources).decode("utf-8", "replace").splitlines()

    def paths(lines):
        return [line.strip() for line in lines if line.strip() and not line.lstrip().startswith(("//", ";", "#"))]

    before_paths = paths(before)
    after_paths = paths(after)
    at = after.index(copy_rel) if copy_rel in after else -1
    run.check(official_rel in before_paths and official_rel not in after_paths and after_paths.count(copy_rel) == 1,
              "%s: the copy's line replaced the official line after the save" % label,
              "official %s: %s -> %s; copy %s: %d line(s)" % (official_rel, official_rel in before_paths,
                                                            official_rel in after_paths, copy_rel,
                                                            after_paths.count(copy_rel)))
    note = after[at - 1].split() if at > 0 else []
    run.check(len(note) == 6 and note[:3] == ["//", "version", "of"] and note[3] == official_rel
              and note[4] == "hash" and len(note[5]) == 16,
              "%s: a version note above the version's line names the official file and its hash" % label,
              after[at - 1] if at > 0 else "no copy line")
    run.check(sorted(set(before_paths) - {official_rel}) == sorted(set(after_paths) - {copy_rel})
              and not any("->" in line for line in after_paths),
              "%s: every other line of script.packsources as it was, no arrow line" % label,
              json.dumps(sorted(set(after_paths) ^ set(before_paths)))[:300])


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
    # Every request waits `delay`; a verb is a handful of them in a row, and
    # Make copy of combat.rs2 (37 KB) is ~40 splices, then the two saves that
    # opening it in the user's editor makes: ~65 s at 1.5 s a request.
    idle_ms = max(30000, args.delay_ms * 80)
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
        sources = os.path.join(tree, "pack", "torirs", "script.packsources")
        sources0 = file_bytes(sources)

        # 1. make_copy as the first verb after start (with History opened by
        #    the first `state`, which waits for nothing).
        # Opening the copy in the user's editor saves it, and its arrow with
        # it: both on disk, nothing unsaved, whatever the link's timing.
        reply, _ = run.step("make_copy npc:tanner (first verb)", "make_copy", 1, 0, entity="npc:tanner")
        if reply.get("ok"):
            check_copy(run, reply, sources0, "make_copy (first verb), before any Save")
        run.save()

        # 2. add_trigger: one header appended, once.
        # Opened in the user's editor, so saved first: nothing unsaved.
        reply, _ = run.step("add_trigger npc:thistle_elder opnpc5", "add_trigger", 1, 0,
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
            reply, _ = run.step("make_copy npc:farmer round %d" % (n + 1), "make_copy", 0, 0, entity="npc:farmer")
            if reply.get("ok"):
                check_copy(run, reply, sources_now, "make_copy round %d" % (n + 1))
            # Undo takes the copy back in the session: one unsaved document
            # (the list is no document: the save that removes the copy gives
            # the official file its line back, list_note_file).
            run.step("undo the copy round %d" % (n + 1), "action", 0, 1, action="edit.undo")
            run.save()
            run.check(file_bytes(sources) == sources_now and run.git_status() == status_before,
                      "round %d: after Undo and Save the tree is as before the copy" % (n + 1),
                      json.dumps(sorted(set(run.git_status()) ^ set(status_before)))[:300])

        # 9. The panel actions that used to drop a click while their catalog
        #    answer or document was on its way (last: they add edits and move
        #    the camera away).
        run_panel_actions(run)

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
            print("\n| panel action | first click | said |")
            print("|---|---|---|")
            for label, ok, said in run.panel_rows:
                print("| %s | %s | %s |" % (label, "ok" if ok else "FAIL", "-" if said is None else said))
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

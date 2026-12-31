#!/usr/bin/env python3
"""Run the verb conformance harness and score it, one row per verb.

This is the gate that replaces "it compiles".  It builds its own binary into
its own objdir, ensures the script pack (the server refuses to boot on a stale
one), rewrites the manifest to the embedded transport, runs
test/quests/_conformance.lua headlessly in a private session, prints the
per-verb table, and exits 0 only when EVERY verb passed.

A harness that returns 0 with failures is worse than none, so every one of
these is non-zero:
  * the build, the pack, or the client process failing,
  * verb_list.py --check disagreeing with the harness,
  * no ledger, or a ledger with no SUMMARY row,
  * any verb row that is not PASS,
  * any verb with no row at all (the run aborted before reaching it),
  * t.finish's row without an exit=0 SUMMARY behind it,
  * t.blocked's row without a real BLOCKED row and a blocked= SUMMARY bucket,
  * t.note's row without its probe folded into the detail.

Usage:
  tools/quest_gate/conformance.py [--label truth] [--keep] [--session DIR]
"""

# This directory holds queue.py (the QUEUE.tsv tool). Python puts a script's
# own directory FIRST on sys.path, so from here `import queue` -- which the
# standard library's concurrent.futures does -- found ours, and run.py
# --jobs N died on ThreadPoolExecutor ("module 'queue' has no attribute
# 'SimpleQueue'", 2026-09-20; the full-suite re-run never ran a quest). The
# scrub below must run before ANY other import; the directory goes back on
# the END of the path so quest_list/build_support/ledger still resolve.
import os as _os
import sys as _sys
_HERE = _os.path.dirname(_os.path.abspath(__file__))
_sys.path[:] = [_p for _p in _sys.path if _os.path.abspath(_p or ".") != _HERE]
_sys.path.append(_HERE)

import argparse
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(os.path.dirname(HERE))
# The revision the gate runs: its manifest (manifests/manifest_<rev>.ini), its
# cache (cache.<rev>) and, unless QUEST_PROTO_REV says otherwise, its protocol.
# QUEST_REV=osrs242 runs the previous revision's pair.
QUEST_REV = os.environ.get("QUEST_REV", "osrs243")

import build_support  # noqa: E402
import pack_fingerprint  # noqa: E402
import verb_list  # noqa: E402

HARNESS = os.path.join(REPO_ROOT, "test", "quests", "_conformance.lua")
SKIP_MARKER = "--@skip"
MAX_ATTEMPTS = 12
FIXTURE = os.path.join(REPO_ROOT, "test", "quests", "fixtures", "fresh_lumbridge.ini")
NOTE_PROBE = "CONFORMANCE_NOTE_PROBE"
USER = "qdconform"
# The quest default (quest_list.DEFAULT_MAX_FRAMES).  At 40000 the harness had
# outgrown its cap: with 86 seam rows a clean run drew 39,510 frames (about 30
# a tick), so the 87th row (seam.iban_temple_door_regicide_shortcut, b48-seam1)
# was cut off mid-row as "frame cap, or the client exited 0".  At 60000 it had
# outgrown it again: with 105 seam rows (raid seam6's eat-delay port added
# seam.eat_does_not_hold_queued_hit and seam.eat_delay_clocks) a run reached the
# cap at tick 1975 and the last two rows ERRORed on the frame cap.  At 80000 it
# had outgrown it a third time: with 132 seam rows (raid seam8 added nineteen)
# a run reached the cap at tick 2649 and the last row
# (seam.verzik_entry_forms_cage_and_death) ERRORed on the frame cap.  At 120000
# it had outgrown it a fourth time: with 146 seam rows (raid seam10 added five,
# the Verzik yellow-pool row alone ~330 ticks) a run drew exactly 120000 frames
# (6118 drawn, 113882 skipped) and ended at tick 3984 inside the last row
# (seam.special_attack_spent).  At 160000 it had outgrown it a fifth time:
# with 182 seam rows (raid seam31 added the goblin stop-and-press row, ~50
# ticks, and three pure rows) a run reached the cap at tick 5325 inside
# seam.raid_enter_party_branch_solo_unchanged and the last seven rows
# ERRORed on the frame cap.  The v3 merge (2026-10-06) carries both
# branches' rows (218 seam rows and 229 verbs against the raid branch's 182
# and 202; v3 alone drew ~51,000 for 101 seam rows and set 120000), hence
# 280000.  2026-11-22: the 102 verb rows that had none (the shipyard and a
# charting voyage, the CoX room helpers, an Entry Mode raid through every
# ToB solver, Yama solo) outgrew it a sixth time, at row 510 of 610 inside
# seam.drink_item_list_fast_press; hence 700000.
MAX_FRAMES = "700000"
# Render skip, as run.py: on unless --render-every-frame (run.py's RENDER_SKIP
# banner). The harness proves the quest runs' own mode, and its render.* rows
# switch it themselves either way.
RENDER_SKIP = True


def run(command, **kwargs):
    print("+ " + " ".join(command), flush=True)
    return subprocess.call(command, **kwargs)


def build(label, warm_from):
    """Build into THIS gate's own objdir.

    This used to never seed from another objdir: seeding with a plain
    `cp -Rp` was tried and it poisoned the answer -- mtimes survive the copy,
    GNU Make 3.81 here compares whole seconds, and make declared 465 of 540
    copied objects fresh. That is exactly CLAUDE.md's "never mutate source to
    prove a test fails" hazard, on a build product instead of a source file.

    It is safe now: src/makefile runs tools/objverify.py before make
    evaluates anything, and objverify deletes any object whose CONTENT hash
    (not mtime) no longer matches its recorded prerequisites -- precisely the
    case a mtime-preserving copy produces. See tools/quest_gate/build_support.py
    for the write-up and the 2026-09-19 measurement (a warm-seeded build here
    forced 78 genuinely-stale objects to rebuild by content, then finished in
    ~27s against ~61s cold). warm_from is "auto" (pick the freshest sibling
    objdir), an explicit directory, or None (always cold, the old behaviour).
    """
    target = "torirs_qd_%s" % label
    code, binary, seeded_from = build_support.build(
        REPO_ROOT, "build_qd_%s" % label, target, warm_from=warm_from, run=run)
    if seeded_from:
        print("conformance: seeded build_qd_%s_opt_es from %s" % (label, seeded_from),
              flush=True)
    return code, binary


def manifest():
    """The shipped manifest points at a sparse JS5 cache this tree does not
    have; the content test rewrites it the same way (tools/content_selftest.py).

    It is written INTO manifests/, not into the run's own directory, because
    the manifest's own directory is load-bearing: the same rewritten file, run
    from the session dir instead, boots a client where ::objbox and the cook's
    quest-start mount nothing at all -- four chat verbs flip from PASS to
    not_visible and nothing in the log says why. Measured A/B, 2026-09-19:
    manifests/ 50/78, session dir 46/78. The name is a dotfile this gate owns
    and rewrites every run; `dir=` inside it is absolute, so two sessions
    racing it write the same bytes.""" 
    source = os.path.join(REPO_ROOT, "manifests", "manifest_%s.ini" % QUEST_REV)
    out = os.path.join(REPO_ROOT, "manifests", ".conformance.ini")
    lines = []
    with open(source, "r", encoding="utf-8") as handle:
        for line in handle:
            if line.startswith("dir="):
                line = "dir=%s\n" % os.path.join(REPO_ROOT, "cache.%s" % QUEST_REV)
            elif line.startswith("transport="):
                line = "transport=embed\n"
            # The PROTOCOL is the cache's and content's own revision
            # (QUEST_REV). Set QUEST_PROTO_REV to run the same test on
            # another revision's protocol against that cache.
            elif line.startswith("rev="):
                line = "rev=%s\n" % os.environ.get("QUEST_PROTO_REV", QUEST_REV)
            elif line.startswith("client_version="):
                line = "client_version=%s\n" % (
                    os.environ.get("QUEST_PROTO_REV", QUEST_REV)[len("osrs"):])
            lines.append(line)
    with open(out, "w", encoding="utf-8") as handle:
        handle.writelines(lines)
    return out


def session(directory):
    saves = os.path.join(directory, "saves")
    os.makedirs(saves, exist_ok=True)
    with open(FIXTURE, "r", encoding="utf-8") as handle:
        save = handle.read()
    save = save.replace("name = fresh_lumbridge", "name = %s" % USER)
    with open(os.path.join(saves, "%s.ini" % USER), "w", encoding="utf-8") as handle:
        handle.write(save)
    return saves


def harness_with_skips(skips, out_path):
    """A copy of the harness with its SKIP table filled in.

    There is no pcall in the plugin sandbox, so a verb that RAISES ends the
    run where it stands and every verb after it never gets called.  Rather
    than score 25 verbs "no row", the runner attributes the error to the first
    verb with no row, marks it, and re-runs from the top: the aborting verb
    costs its own row and nobody else's.  The generated copy is kept beside
    the attempt's ledger because it is the exact script that produced it."""
    entries = ", ".join('["%s"] = true' % name for name in sorted(skips))
    table = "        local SKIP = {%s} %s\n" % (
        (" " + entries + " ") if entries else "", SKIP_MARKER)
    replaced = False
    with open(HARNESS, "r", encoding="utf-8") as handle:
        lines = handle.readlines()
    for index, line in enumerate(lines):
        if SKIP_MARKER in line and "local SKIP" in line:
            lines[index] = table
            replaced = True
            break
    assert replaced, "test/quests/_conformance.lua lost its %s line" % SKIP_MARKER
    with open(out_path, "w", encoding="utf-8") as handle:
        handle.writelines(lines)
    return out_path


def client(binary, manifest_path, directory, saves, log_path, script):
    environment = dict(os.environ)
    environment.update({
        "SDL_VIDEODRIVER": "dummy",
        "SDL_AUDIODRIVER": "dummy",
        "TORIRS_STDERR_UNBUFFERED": "1",
        "TORIRS_PLUGINS": "1",
        # Only the Lua host registers, and its manifest below names only the
        # quest driver: no item-stats, xp/loot trackers, tile
        # indicator or NXT plugins. Run book rule (owner, 2026-09-20): a quest
        # test's screenshots show the engine's own frame and nothing a plugin
        # painted, and no plugin's hooks sit between the driver and the
        # client. TORIRS_PLUGIN_ONLY is torirs_plugin_registry.c's switch;
        # "lua" is TORIRS_PLUGIN_LUA.id. Proved 2026-09-20: doric green, 23
        # shots, zero plugin= lines in client.log.
        "TORIRS_PLUGIN_ONLY": "lua",
        "TORIRS_PLUGIN_LOG": "1",
        "TORIRS_CONTENT_TEST": directory,
        "TORIRS_QUEST_SCRIPT": script,
        # Resolved UNDER script/: "script/plugins/..." double-prefixes and
        # silently loads no driver at all, which reads exactly like a dead one.
        "TORIRS_PLUGIN_MANIFEST": "plugins/quest_driver.ini",
        "TORIRS_PLUGIN_PREFS": os.path.join(directory, "plugin_prefs.ini"),
        "TORIRS_PREFS": "",
        "TORIRS_EDITOR_LAYOUT": "",
        "TORIRSSERVER_SAVES": saves,
        "TORIRSSERVER_STAFF_LEVEL": "2",
        "TORIRSSERVER_HOME": "3222,3218",
        "TORIRS_MAX_FRAMES": MAX_FRAMES,
        "TORIRS_EMBED_CLOCK_MS": "20",
        "TORIRS_RENDER_SKIP": "1" if RENDER_SKIP else "0",
    })
    command = [binary, "--manifest", manifest_path, "--user", USER, "--pass", "test",
               "--soft3d", "--window", "765x503"]
    print("+ " + " ".join(command), flush=True)
    with open(log_path, "wb") as log:
        # cwd is the repo root, ALWAYS: TORIRS_PLUGIN_MANIFEST resolves under
        # script/ relative to the working directory, so running this from
        # src/ (which is what `make -C src test-quest-conformance` does) finds
        # no quest_driver.ini, silently loads the default plugin set instead,
        # and the run reads exactly like a dead driver -- no QUEST line, no
        # ledger, nothing to say why.
        return subprocess.call(command, env=environment, cwd=REPO_ROOT,
                               stdout=log, stderr=subprocess.STDOUT)


def read_ledger(path):
    """(rows, summary).  A row is (index, step, verdict, ticks, shots, detail)."""
    if not os.path.isfile(path):
        return [], None
    rows = []
    summary = None
    with open(path, "r", encoding="utf-8", errors="replace") as handle:
        for line in handle:
            line = line.rstrip("\n")
            if not line or line == "quest-ledger-v1" or line.startswith("index\t"):
                continue
            fields = line.split("\t")
            if fields[0] == "SUMMARY":
                summary = fields
                continue
            while len(fields) < 6:
                fields.append("")
            rows.append(fields)
    return rows, summary


def script_error(rows):
    """The message of the row the scheduler wrote when the coroutine raised."""
    for row in rows:
        if row[1] == "script-error":
            return row[5]
    return None


def score(order, collected, terminal_blocked, summary, exit_code):
    """One result line per verb, in the harness's own plan order, re-graded
    against the evidence a Lua coroutine cannot see."""
    results = []
    unreached = False
    for name in order:
        row = collected.get(name)
        if row is None:
            results.append((name, "no-row", "never reached: the run ended before this verb"))
            unreached = True
            continue
        verdict, detail = row[0], row[1]
        if name == "note" and verdict != "ERROR" and NOTE_PROBE not in detail:
            verdict = "FAIL"
            detail = "t.note did not fold %s into the next row's detail -- %s" % (
                NOTE_PROBE, detail)
        if name == "blocked" and verdict != "ERROR":
            # t.blocked ends the run (it calls t.finish(0) itself), so the
            # harness claims the row and makes the call after its loop -- the
            # same shape t.finish's row has.  What it claims is checkable from
            # here and nowhere else: the row t.blocked wrote under its own
            # fixed name, with the verdict the phase-1 ledger writer reserves
            # for it, and a SUMMARY that counted it in the blocked bucket
            # instead of as a failure.
            #
            # The verb's own conformance row is ALSO named `blocked` now that
            # the controls live on the root of `t` (there is no `t.t` to name
            # it after any more), so `collected` -- first row per name wins --
            # holds the harness's claim, not the evidence.  The evidence is
            # the row t.blocked itself wrote: the one row named `blocked`
            # whose verdict really is BLOCKED, tracked separately as the
            # attempts run.
            written = terminal_blocked
            # The whole SUMMARY line: `exit=` is its own column and the
            # counts (`pass=N fail=M blocked=K`) are the one after it, so
            # reading a single field would look for the bucket in the wrong
            # place -- which it did, on the run that landed this.
            bucket = "\t".join(summary) if summary else ""
            if written is None or "blocked=" not in bucket:
                verdict = "FAIL"
                detail = ("t.blocked left no BLOCKED row behind it (row=%s, summary=%s)"
                          % ("none" if written is None else written[2], bucket or "none"))
        if name == "finish" and verdict != "ERROR":
            clean = summary is not None and "exit=0" in summary[4] and exit_code == 0
            if not clean:
                verdict = "FAIL"
                detail = "no exit=0 SUMMARY behind the row (summary=%s, process exit=%d)" % (
                    summary[4] if summary else "none", exit_code)
        results.append((name, verdict, detail))
    return results, unreached


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--label", default="conform",
                        help="private objdir/target suffix (build_qd_<label>_*, torirs_qd_<label>)")
    parser.add_argument("--session", default=None,
                        help="session directory (default build/quest_gate/_conformance)")
    parser.add_argument("--keep", action="store_true", help="keep a previous session directory")
    parser.add_argument("--no-build", action="store_true", help="use the binary already built")
    parser.add_argument("--warm-from", default="auto",
                        help="seed a not-yet-existing objdir from this one, or 'auto' for the "
                             "freshest sibling *_opt_es objdir (default: auto; see "
                             "build_support.py for why this is safe)")
    parser.add_argument("--no-warm", action="store_true",
                        help="always build cold; overrides --warm-from")
    parser.add_argument("--render-every-frame", action="store_true",
                        help="draw every frame (TORIRS_RENDER_SKIP=0), as run.py's flag")
    arguments = parser.parse_args()
    global RENDER_SKIP
    RENDER_SKIP = not arguments.render_every_frame

    if run([sys.executable, os.path.join(HERE, "verb_list.py"), "--check"]) != 0:
        print("conformance: the harness and the driver disagree about the verb set",
              file=sys.stderr)
        return 1

    binary = os.path.join(REPO_ROOT, "src", "torirs_qd_%s" % arguments.label)
    if not arguments.no_build:
        warm_from = None if arguments.no_warm else arguments.warm_from
        code, binary = build(arguments.label, warm_from)
        if code != 0:
            print("conformance: build failed", file=sys.stderr)
            return code
    if not os.path.isfile(binary):
        print("conformance: no binary at %s" % binary, file=sys.stderr)
        return 1

    # The server REFUSES to boot on a stale pack, and this tree carries
    # uncommitted content, so the pack is rebuilt whenever its inputs changed
    # (a stat fingerprint, shared with run.py; TORIRS_QUEST_ALWAYS_BUILD=1
    # rebuilds every run).
    code = pack_fingerprint.ensure_pack(run, label="conformance")
    if code != 0:
        print("conformance: the script pack did not build", file=sys.stderr)
        return code
    # The server config pack too, under the same lock (built into a staging
    # directory and swapped in whole; pack_fingerprint.ensure_server_pack).
    code = pack_fingerprint.ensure_server_pack(run, label="conformance")
    if code != 0:
        print("conformance: the server pack did not build", file=sys.stderr)
        return code

    root = arguments.session or os.path.join(REPO_ROOT, "build", "quest_gate", "_conformance")
    if os.path.isdir(root) and not arguments.keep:
        shutil.rmtree(root)
    os.makedirs(root, exist_ok=True)
    manifest_path = manifest()

    # Verbs AND seam rows, in the harness's own plan order: a seam row
    # proves a behaviour under the verb layer (verb_list.py's banner names
    # the four), and a seam row nobody grades is a row that can be deleted
    # with nothing going red.
    order = verb_list.rows_in_plan_order()
    collected = {}          # verb -> (verdict, detail)
    terminal_blocked = None  # the row t.blocked itself wrote, verdict BLOCKED
    skips = set()
    summary = None
    exit_code = 1
    attempts = []
    stale_retried = False

    for attempt in range(1, MAX_ATTEMPTS + 1):
        directory = os.path.join(root, "attempt-%02d" % attempt)
        os.makedirs(directory, exist_ok=True)
        saves = session(directory)
        script = harness_with_skips(skips, os.path.join(directory, "_conformance.lua"))
        log_path = os.path.join(directory, "log.txt")
        exit_code = client(binary, manifest_path, directory, saves, log_path, script)
        scripts_refused = pack_fingerprint.stale_pack_refused(log_path)
        servpack_refused = pack_fingerprint.server_pack_refused(log_path)
        if not stale_retried and (scripts_refused or servpack_refused):
            # The fingerprint said current and the server disagreed: its
            # refusal wins -- rebuild once and run this attempt again.
            stale_retried = True
            if scripts_refused and \
                    pack_fingerprint.rebuild_after_refusal(run, label="conformance") != 0:
                print("conformance: the script pack did not rebuild after the STALE refusal",
                      file=sys.stderr)
                return 1
            if servpack_refused and \
                    pack_fingerprint.rebuild_server_pack_after_refusal(run,
                                                                       label="conformance") != 0:
                print("conformance: the server pack did not rebuild after the server refused it",
                      file=sys.stderr)
                return 1
            directory = os.path.join(root, "attempt-%02d-after-rebuild" % attempt)
            os.makedirs(directory, exist_ok=True)
            saves = session(directory)
            script = harness_with_skips(skips, os.path.join(directory, "_conformance.lua"))
            log_path = os.path.join(directory, "log.txt")
            exit_code = client(binary, manifest_path, directory, saves, log_path, script)
        rows, summary = read_ledger(os.path.join(directory, "ledger.tsv"))
        attempts.append((attempt, directory, exit_code, len(rows)))

        for row in rows:
            if row[1] in ("script-error", "conformance-plan"):
                continue
            if row[1] == "blocked" and row[2] == "BLOCKED":
                terminal_blocked = row
            collected.setdefault(row[1], (row[2], row[5]))

        if not rows:
            print("conformance: attempt %d wrote no ledger row at all -- the driver "
                  "never ran; see %s" % (attempt, log_path), file=sys.stderr)
            break

        remaining = [name for name in order if name not in collected]
        if not remaining:
            break

        # The first verb still without a row is the one the run died on.
        blocked = remaining[0]
        error = script_error(rows)
        if error:
            collected[blocked] = ("ERROR", "raised instead of answering: %s" % error)
        else:
            collected[blocked] = ("ERROR",
                "the run ended here with no script-error row (frame cap, or the "
                "client exited %d) -- see %s" % (exit_code, log_path))
        skips.add(blocked)
        print("conformance: attempt %d stopped at %s; re-running with it skipped"
              % (attempt, blocked), flush=True)
    else:
        print("conformance: gave up after %d attempts" % MAX_ATTEMPTS, file=sys.stderr)

    results, unreached = score(order, collected, terminal_blocked, summary, exit_code)

    width = max(len(name) for name in order)
    print("")
    print("verb conformance -- %d attempt(s) under %s" % (len(attempts), root))
    print("%-*s  %-8s  %s" % (width, "row", "result", "detail"))
    print("%s  %s  %s" % ("-" * width, "-" * 8, "-" * 40))
    passed = 0
    for name, verdict, detail in results:
        if verdict == "PASS":
            passed += 1
        print("%-*s  %-8s  %s" % (width, name, verdict, detail[:160]))
    print("")
    for attempt, directory, code, count in attempts:
        print("attempt %d: exit %d, %d ledger row(s), %s" % (attempt, code, count, directory))
    print("summary: %s" % ("\t".join(summary) if summary else "NONE"))
    print("rows:    %d/%d PASS (%d verb(s) + %d seam row(s))"
          % (passed, len(order), len(verb_list.verbs_from_harness()),
             len(verb_list.seams_from_harness())))
    print("")

    if not collected:
        print("conformance: no ledger rows at all -- see the attempt logs", file=sys.stderr)
        return 1
    if unreached:
        print("conformance: %d row(s) never got written"
              % sum(1 for _, verdict, _ in results if verdict == "no-row"), file=sys.stderr)
        return 1
    if passed != len(order):
        print("conformance: %d of %d rows failed" % (len(order) - passed, len(order)),
              file=sys.stderr)
        return 1
    if summary is None:
        print("conformance: the last attempt wrote no SUMMARY row", file=sys.stderr)
        return 1
    if exit_code != 0:
        print("conformance: the client exited %d" % exit_code, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

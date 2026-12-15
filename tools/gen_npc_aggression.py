#!/usr/bin/env python3
"""huntmode=aggressive for every spawned npc the wiki calls aggressive and we never made hunt.

Why (docs/rsprox-analysis/missing_content_audit, 2026-11-28): the Wilderness
skeletons by the Mage of Zamorak never attacked. `gen_npc_stats.py` writes
`huntmode=aggressive` from the wiki's `aggressive = Yes`, but it skips every npc
with any hand-authored block (skeleton_unarmed has one, for Crumble Undead), and
`_explicit/configs/server_fields.generated.npc` states `huntmode=none` /
`param=huntrange,0` for nearly every npc, so the skipped ones never hunt.
RSProx recordings show 79 such world types attacking recorders unprovoked
(docs/rsprox-analysis/missing_content_audit/aggression_world_npcs.tsv).

The rule, per npc spawned in any .spawn file:
  - the wiki infobox version whose id list holds this npc's id (the same
    `WikiCorpus.resolve` join gen_npc_stats.py uses) says aggressive;
  - no hand-authored (non-generated) .npc block states `huntmode=` for it --
    that is somebody's decision (the raids set `none` on purpose);
  - it has no `[ai_timer]`, `[ai_hunt]`, `[ai_opplayer2]` or `[ai_applayer2]`
    script of its own (a scripted fight picks its own targets);
  - it is not a boss/minigame/instance name (rsprox_spawns.DENY);
  - its effective huntmode is not already aggressive*.
Then it gets `huntmode=aggressive` + `param=huntrange,5` (gen_npc_stats's
DEFAULT_AGGRO_HUNTRANGE) in npc/configs/npc_aggression.generated.npc, and the
`huntmode=` / `param=huntrange,` lines for it are deleted from
server_fields.generated.npc (a field stated twice fails the servpack).

Also listed with --report: recorded unprovoked attackers the wiki does NOT call
aggressive (kept as the wiki says; read the recording).

    python3 tools/gen_npc_aggression.py [--write] [--report FILE]
"""
import argparse
import glob
import importlib.util
import os
import re
import sys

import home_blocks

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
CONTENT = os.path.join(REPO, "OSRS-Content", "osrs-content")
SCRIPTS = os.path.join(CONTENT, "server", "scripts")
OUT = os.path.join(SCRIPTS, "osrs243", "npc", "configs", "npc_aggression.generated.npc")
BASE = os.path.join(SCRIPTS, "osrs243", "_explicit", "configs", "server_fields.generated.npc")
HUNTRANGE = 5

sys.path.insert(0, HERE)
import gen_npc_stats as G  # noqa: E402

spec = importlib.util.spec_from_file_location("rsprox_spawns", os.path.join(HERE, "rsprox", "rsprox_spawns.py"))
RS = importlib.util.module_from_spec(spec)
spec.loader.exec_module(RS)

RECORDED = os.path.join(REPO, "docs", "rsprox-analysis", "missing_content_audit", "aggression_world_npcs.tsv")
# Names the join must not make hunt: the cache's own "unaggressive" twins, quest
# and minigame fights, and npcs whose "attack" is a disguise or a transform
# mechanic (they wake when disturbed, which is their own script, not a hunt).
EXCLUDE = re.compile(
    r"unagg?ressive|passive|^kr_|^culinaromancer|^trollromance|^soulbane|^arenamage|^shantay_guard|^mm2_|"
    r"^tbwcu_|^safalaan|^pirate_irate|_bubbles$|_inactive$|^flytrap|^gnomeballer|^nasty_tree|_sitting$|"
    r"_invisible\d*$|^warguild_|^mudskipper|^castle_drakan_|^sotfa_")

# The wiki's `aggressive = Varies` reads as not aggressive. Where the page says
# which version varies and it is not this id, the answer for this id is here.
VARIES = {
    # "Guard dog": only the Xeric's Glade dogs by the fruit stalls (version 2,
    # hosidius_guarddog 7209) wait for a thief. Version 1 (id 114) is the one in
    # McGrubor's Wood, Handelmort Mansion and the Black Arm hideout, and hunts.
    "guarddog": "wiki 'Guard dog' (aggressive = Varies: only version 2, Xeric's Glade, waits for a thief)",
}
AI = re.compile(r"^\[(ai_timer|ai_hunt|ai_opplayer2|ai_applayer2|ai_queue1),([a-z0-9_]+)\]", re.M)


def blocks(path):
    cur = None
    for line in open(path, errors="replace"):
        line = line.rstrip("\n")
        m = re.match(r"^\[([a-z0-9_]+)\]\s*$", line)
        if m:
            cur = m.group(1)
            continue
        if cur:
            yield cur, line


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--report")
    args = ap.parse_args()

    ids = {}
    for line in open(os.path.join(CONTENT, "configs", "osrs243", "all.npc.compack"), encoding="latin-1"):
        if "=" in line and not line.startswith("//"):
            i, n = line.rstrip("\n").split("=", 1)
            ids[n] = int(i)
    recs = RS.read_records(os.path.join(CONTENT, "configs", "osrs243", "all.npc"))

    spawned = set()
    for p in glob.glob(os.path.join(SCRIPTS, "**", "*.spawn"), recursive=True):
        if "/build" in p:
            continue
        sec = None
        for line in open(p, errors="replace"):
            if line.startswith("===="):
                sec = line
                continue
            if sec and "NPC" in sec:
                w = line.split()
                if w and not w[0].startswith("//"):
                    spawned.add(w[0])

    stated, effective = set(), {}
    for p in glob.glob(os.path.join(SCRIPTS, "**", "*.npc"), recursive=True):
        if "/build" in p or os.path.abspath(p) == os.path.abspath(OUT):
            continue
        generated = ".generated." in os.path.basename(p)
        for name, line in blocks(p):
            if line.startswith("huntmode="):
                effective[name] = line.split("=", 1)[1].split()[0]
                if not generated:
                    stated.add(name)
    scripted = set()
    for p in glob.glob(os.path.join(SCRIPTS, "**", "*.rs2"), recursive=True):
        if "/build" in p:
            continue
        scripted.update(m.group(2) for m in AI.finditer(open(p, errors="replace").read()))

    recorded = {}
    for line in open(RECORDED, errors="replace"):
        f = line.rstrip("\n").split("\t")
        if len(f) > 8:
            recorded[f[1]] = "RSProx %s session(s), first %s" % (f[0], f[8].split()[0])

    corpus = G.WikiCorpus()
    emit, skipped = [], []
    for name in sorted(spawned | set(recorded)):
        if name not in ids or name not in recs:
            continue
        if effective.get(name, "").startswith("aggressive"):
            continue
        rec = recs[name]
        level = int(rec.get("vislevel", "0") or 0) if rec.get("vislevel", "0").lstrip("-").isdigit() else 0
        size = int(rec.get("size", "1")) if rec.get("size", "1").isdigit() else 1
        out = corpus.resolve(ids[name], rec.get("name", ""))
        wiki = None
        if out["status"] == "resolved":
            wiki = bool(G.extract_fields(out["version"]["fields"], level, size).get("aggressive"))
        if wiki is False and name in VARIES:
            wiki = True
        if wiki is False or (wiki is None and name not in recorded):
            if name in recorded:
                skipped.append((name, "wiki says not aggressive", out.get("title") or ""))
            continue
        if name not in spawned or not re.fullmatch(r"[a-z0-9_]+", name):
            continue
        title = VARIES.get(name) or (("wiki %r (aggressive = Yes)" % out.get("title")) if wiki else recorded[name])
        if wiki and name in recorded:
            title += "; " + recorded[name]
        why = None
        if EXCLUDE.search(name):
            why = "mechanic/quest name"
        elif name in stated:
            why = "huntmode stated by hand"
        elif name in scripted:
            why = "own ai script"
        elif RS.DENY.search(name):
            why = "boss/minigame name"
        if why:
            skipped.append((name, why, out.get("title") or ""))
            continue
        emit.append((name, ids[name], title))

    text = [
        "// huntmode=aggressive for spawned npcs the wiki calls aggressive and no file\n",
        "// made hunt. Generated by tools/gen_npc_aggression.py -- do not edit, re-run it\n",
        "// (its docstring has the rule). Each block cites the wiki page its id joins to.\n",
        "// %d npcs. docs/rsprox-analysis/missing_content_audit.\n" % len(emit),
    ]
    for name, i, title in emit:
        text.append("\n// %s, npc %d\n[%s]\nhuntmode=aggressive\nparam=huntrange,%d\n"
                    % (title, i, name, HUNTRANGE))
    print("gen_npc_aggression: %d npcs to make aggressive; %d skipped" % (len(emit), len(skipped)))
    if args.report:
        with open(args.report, "w") as f:
            for r in emit:
                f.write("EMIT\t%s\t%d\t%s\n" % r)
            for r in skipped:
                f.write("SKIP\t%s\t%s\t%s\n" % r)
    if not args.write:
        return 0
    names = set(n for n, _i, _t in emit)
    removed = 0
    for path in glob.glob(os.path.join(SCRIPTS, "**", "*.generated.npc"), recursive=True):
        if "/build" in path or os.path.abspath(path) == os.path.abspath(OUT):
            continue
        lines = open(path, errors="replace").read().split("\n")
        out_lines, cur, here = [], None, 0
        for line in lines:
            m = re.match(r"^\[([a-z0-9_]+)\]\s*$", line)
            if m:
                cur = m.group(1)
            if cur in names and (line.startswith("huntmode=") or line.startswith("param=huntrange,")):
                here += 1
                continue
            out_lines.append(line)
        if here:
            with open(path, "w") as f:
                f.write("\n".join(out_lines))
            removed += here
    home_blocks.layer_writable(CONTENT, "osrs243", "npc", OUT, "gen_npc_aggression")
    with open(OUT, "w") as f:
        f.write("".join(text))
    print("gen_npc_aggression: wrote %s; removed %d base lines" % (OUT, removed))
    return 0


if __name__ == "__main__":
    sys.exit(main())

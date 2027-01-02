#!/usr/bin/env python3
"""World npc spawns the dump never had, rebuilt from RSProx recordings.

The world roster (scripts/areas/world/osrs243/m<X>_<Z>.spawn, one file per map
square) began as a dump last touched 2023-08-28: Varlamore, the Wilderness
Slayer Cave, Scurrius, the new Wilderness Agility pit and everything else
Jagex placed later was absent, and so were the shops, pickpockets and monsters
on those npcs (docs/rsprox-analysis/missing_content_audit). Every recording is
a newer dump of the npcs near the recorder, so:

  scan     every transcript (in parallel) -> one row per npc LIFE: session,
           index, type, level, the median tile of every tile it was seen on,
           its spread, its first tile.
  build    pool lives per type, cluster their medians (single linkage, 6
           tiles, same level); a cluster's spawn count is the most distinct
           npc indices any ONE session saw in it at once, placed at that
           session's medians. Then drop:
             - types a script spawns (npc_add / npc_changetype, or a
               .constant/.enum/.dbrow list), and seasonal/boss/minigame/instance
               names;
             - a row with an npc of the same display name already within 6
               tiles in our .spawn files (an older variant of the same spawn);
             - a row on a square under z 4000 is kept; a deeper (dungeon)
               square only when our world already spawns something in it or
               three sessions saw it there (Cam Torum, 1441,9516), because the
               default transcript translates instance tiles back onto their
               template squares;
             - lives that wandered more than 20 tiles from their median
               (followers, other players' npcs).
           A cluster seen in only one session is dropped (a dynamic spawn
           seen once is not a spawn).
           --write adds each row to its map square's file, at the end of the
           NPC section, with a `// RSProx: N session(s)` comment. It only
           adds: a row already in the files counts as ours, so a second run
           places nothing twice and hand edits stay. A square with no file
           gets one, named at the end of every spawn.packsources that lists
           the world's square files.

    python3 tools/rsprox/rsprox_spawns.py scan --out lives.tsv <transcript>...
    python3 tools/rsprox/rsprox_spawns.py build --lives lives.tsv [--write]
"""
import argparse
import collections
import glob
import os
import re
import statistics
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import content_layout  # noqa: E402  (tools/content_layout.py)
import name_ids  # noqa: E402  (tools/name_ids.py)
import world_lists  # noqa: E402  (tools/world_lists.py)
from concurrent.futures import ProcessPoolExecutor

# Single spawns our .spawn files already place where a wanderer's median
# lands outside the 6-tile rule. Each names the recording that fixes ours.
HAND_PLACED = {
    # m44_52.spawn 2847,3386 is the recorded respawn tile (RSProx index 4731
    # [1611], add jump=true); its wander median is 10 tiles west.
    "fire_bird",
}

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
CONTENT = os.path.join(REPO, "OSRS-Content", "osrs-content")
# the world's spawn files, one per map square
SQUARES = "areas/world"
WORLD = "osrs243"


def square_file(mx, mz):
    """A map square's spawn file, from the content root."""
    return content_layout.home(SQUARES, WORLD, "m%d_%d.spawn" % (mx, mz))


def tree_files(exts):
    """The files the tree's worlds' lists name ending in `exts`."""
    return [os.path.join(CONTENT, p) for p in world_lists.files(CONTENT, None, exts)]

NPC = re.compile(r"^\s+\[(add|walk|run|idle|crawl|teleport|telejump|del)\] npc=\(index=(\d+), id=([a-z0-9_]+) \((\d+)\)"
                 r"(?:, multinpc=[^)]*\))?, coord=\((\d+), (\d+), (\d+)\)\)(?:, newcoord=\((\d+), (\d+), (\d+)\))?")
TICK = re.compile(r"^\[(\d+)\]")

DENY = re.compile(
    r"pet|follower|transmog|thrall|kitten|^cat_|familiar|summon|baby|_jr$|bunny|puppy|^dog_|clue|league|"
    r"deadman|dmm_|tournament|_marker|^trail_|random|macro_|invitation|seasonal|^gm_|grid|^sailing_|^boat_|"
    r"projectile|_dummy|headbar|^toa_|^tob_|verzik|araxxor|araxyte|abyssalsire|hallowed|hunllef|tempoross|"
    r"^clanwars|^barbassault|rubble|_target|boulder|^crystal_|^akkha|^olaf2|^mm_lab|^gim_|^colosseum|^yama|"
    r"^dom_|wind_|^raids_|^cox_|^inferno|^tzhaar_fight|^nightmare|^pest_|^br_|^lms_|^castlewars|^soul_wars|"
    r"^gotr_|^wint_|^zalcano|^gauntlet|^vorkath|^nex_|^godwars_boss|_cs$|_cutscene|_vis$|^myq|^ds2_|^dt2_|"
    r"^sote_|^bcs_|^vmq|^wgs_|^fairy2_|_quest|^huey|^spindel|^venenatis|^callisto|^vetion|^artio|^calvarion|"
    r"^scurrius|^rat_boss|^leviathan|^whisperer|^duke_|^muspah|^tormented|^royal_titan|^hueycoatl|^amoxliatl|"
    r"^sol_|^ent_totems|^gathering_event|^forestry|^hespori|^pmoon_|^moon_|^fortis_colosseum|^hs_|^elite_|"
    r"cat_hell|growncat|overgrowncat|lazycat|wilycat|^cat\d|halloween|xmas|easter|christmas|hween|_event_|"
    r"vardorvis|_spawn$|dark_core|blasted_ore|^quest_|puzzle_|tentacle|wisp|_projectile|^regicide_|twilight_cultist|"
    r"nylocas|^olm_|^tfa_|^maiden_|^superior_|^shade|^lotr_|^doti_|^grab_|^tbwt_|^25th_|^scrambled_|^tlati_stranded|"
    r"^sang_myq|^alliance_|^canoeing_|^hauntedmine_|^fourdiamonds|^ent_enjoyer|^vm_school|^spiritofadventure|^ramble_|"
    r"_spawning$|^contact_|^eva_|^templetrek|^mm_padulah|^mm_skeleton|^double_agent|^jailguard",
    re.I)


def scan_file(path):
    rows = []
    sess = os.path.basename(path).split(".")[0]
    lives = {}
    def close(idx):
        lv = lives.pop(idx, None)
        if lv and lv["tiles"]:
            xs = [t[0] for t in lv["tiles"]]
            zs = [t[1] for t in lv["tiles"]]
            mx, mz = int(statistics.median(xs)), int(statistics.median(zs))
            spread = max(max(abs(x - mx) for x in xs), max(abs(z - mz) for z in zs))
            rows.append((sess, idx, lv["type"], lv["level"], mx, mz, spread, lv["tiles"][0][0], lv["tiles"][0][1], len(lv["tiles"])))
    with open(path, errors="replace") as f:
        for line in f:
            m = NPC.match(line)
            if not m:
                continue
            kind, idx, ty = m.group(1), int(m.group(2)), m.group(3)
            x, z, lvl = int(m.group(5)), int(m.group(6)), int(m.group(7))
            if x >= 6400 or z >= 12800:
                continue
            if kind == "del":
                close(idx)
                continue
            lv = lives.get(idx)
            if lv is None or lv["type"] != ty:
                if lv is not None:
                    close(idx)
                lv = lives[idx] = {"type": ty, "level": lvl, "tiles": []}
            if m.group(8):
                x, z = int(m.group(8)), int(m.group(9))
            if len(lv["tiles"]) < 4000:
                lv["tiles"].append((x, z))
    for idx in list(lives):
        close(idx)
    return rows


def cmd_scan(args):
    files = sorted(args.transcripts)
    with open(args.out, "w") as out, ProcessPoolExecutor(max_workers=8) as ex:
        for rows in ex.map(scan_file, files, chunksize=4):
            for r in rows:
                out.write("\t".join(map(str, r)) + "\n")
    return 0


def read_records(paths):
    recs = {}
    for path in paths:
        cur = None
        for line in open(path, errors="replace"):
            line = line.rstrip("\n")
            if line.startswith("[") and line.endswith("]"):
                cur = line[1:-1]
                recs[cur] = {}
            elif cur and "=" in line:
                k, v = line.split("=", 1)
                recs[cur].setdefault(k, v)
    return recs


def norm(s):
    return re.sub(r"[^a-z0-9]", "", (s or "").lower())


def our_spawns():
    rows = []
    for p in tree_files((".spawn",)):
        sec = None
        for line in open(p, errors="replace"):
            if line.startswith("===="):
                sec = line
                continue
            if sec and "NPC" in sec:
                w = line.split()
                if len(w) >= 4 and w[1].isdigit() and w[2].isdigit():
                    rows.append((w[0], int(w[1]), int(w[2]), int(w[3])))
    return rows


def scripted_names():
    """Types a SCRIPT spawns or swaps to: a name on an npc_add / npc_changetype
    line, or in a .constant / .enum / .dbrow (spawn lists, encounter tables).
    A trigger header naming the npc ([opnpc3,x], a dialogue) is not a spawn:
    those are the world npcs this file exists to place."""
    names = set()
    word = re.compile(r"[a-z0-9_]+")
    for path in tree_files((".rs2", ".constant", ".enum", ".dbrow")):
        f = os.path.basename(path)
        if f.endswith(".rs2"):
            for line in open(path, errors="replace"):
                if "npc_add" in line or "npc_changetype" in line:
                    names.update(word.findall(line))
        elif f.endswith((".constant", ".enum", ".dbrow")) and ".generated." not in f:
            names.update(word.findall(open(path, errors="replace").read()))
    return names


def count_rows(lines, kind):
    """The rows under the file's `==== <kind>` sections."""
    n, sec = 0, None
    for line in lines:
        if line.startswith("===="):
            sec = line.split()[1]
        elif sec == kind and line.strip() and not line.lstrip().startswith("//"):
            n += 1
    return n


def place(rows):
    """Add (type, x, z, level, sessions) rows to their map squares' files, each
    at the end of the NPC section. Returns the files this made (paths from the
    content root), which no list names yet."""
    by_square = collections.defaultdict(list)
    for ty, x, z, lvl, sessions in rows:
        by_square[(x >> 6, z >> 6)].append(
            "%-45s %5d %5d %d // RSProx: %d session(s)" % (ty, x, z, lvl, sessions))
    new = []
    for (mx, mz), text in sorted(by_square.items()):
        rel = square_file(mx, mz)
        path = os.path.join(CONTENT, rel)
        if os.path.exists(path):
            with open(path, encoding="utf-8", newline="") as f:
                lines = f.read().rstrip("\n").split("\n")
        else:
            new.append(rel)
            lines = ["// Map square m%d_%d --- 0 npc, 0 obj." % (mx, mz), "//",
                     "// First written by tools/rsprox/rsprox_spawns.py; kept by hand.",
                     "// Source: RSProx recordings (docs/rsprox-analysis/missing_content_audit",
                     "// in the code repository)", "", "==== NPC ===="]
        if "==== NPC ====" not in lines:
            # NPC goes before OBJ; a file may have no section at all
            at = next((i for i, line in enumerate(lines) if line.startswith("====")), None)
            if at is None:
                lines += ["", "==== NPC ===="]
            else:
                lines[at:at] = ["==== NPC ====", ""]
        head = lines.index("==== NPC ====")
        end = head + 1
        for i in range(head + 1, len(lines)):
            if lines[i].startswith("===="):
                break
            if lines[i].strip():
                end = i + 1
        lines[end:end] = text
        if re.match(r"// Map square m\d+_\d+ --- \d+ npc, \d+ obj\.$", lines[0]):
            lines[0] = "// Map square m%d_%d --- %d npc, %d obj." % (
                mx, mz, count_rows(lines, "NPC"), count_rows(lines, "OBJ"))
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write("\n".join(lines) + "\n")
    return new


def square_lists():
    """Every spawn.packsources that names the world's map square files."""
    prefix = content_layout.folder(SQUARES, WORLD) + "/"
    return [os.path.join(CONTENT, "pack", w, "spawn.packsources") for w in world_lists.worlds(CONTENT)
            if any(p.startswith(prefix) for p in world_lists.listed(CONTENT, w, "spawn"))]


def list_new(new):
    """Name new square files at the end of each list (its order is the load
    order: docs/PACK_REVCONFIG.md)."""
    for path in square_lists() if new else ():
        with open(path, "a", encoding="utf-8", newline="") as f:
            f.write("".join(rel + "\n" for rel in new))


def cmd_build(args):
    npcs = read_records([os.path.join(CONTENT, p) for p in world_lists.listed(CONTENT, "osrs243", "npc")])
    maps = set(os.path.basename(p)[:-4] for p in glob.glob(os.path.join(name_ids.tree_asset_dir(CONTENT, "maps"), "m*_*.jl2")))
    ours = our_spawns()
    grid = collections.defaultdict(list)
    squares = set()
    for t, x, z, l in ours:
        grid[(x >> 3, z >> 3, l)].append((t, x, z))
        squares.add((x >> 6, z >> 6))
    scripted = scripted_names()

    def display(t):
        return norm(npcs.get(t, {}).get("name"))

    per_type = collections.defaultdict(list)
    for line in open(args.lives):
        sess, idx, ty, lvl, mx, mz, spread, fx, fz, n = line.rstrip("\n").split("\t")
        if int(spread) > 20 or int(n) < 2:
            continue
        per_type[(ty, int(lvl))].append((sess, int(idx), int(mx), int(mz)))

    out_rows, why = [], collections.Counter()
    for (ty, lvl), pts in per_type.items():
        if ty not in npcs or DENY.search(ty) or ty in scripted:
            why["type filtered"] += 1
            continue
        if not npcs[ty].get("name") or npcs[ty].get("name") in ("default", "null"):
            why["no name"] += 1
            continue
        # single-linkage clusters within 6 tiles
        clusters = []
        for p in pts:
            hit = None
            for c in clusters:
                if any(max(abs(p[2] - q[2]), abs(p[3] - q[3])) <= 6 for q in c):
                    hit = c
                    break
            if hit is None:
                clusters.append([p])
            else:
                hit.append(p)
        for c in clusters:
            by_sess = collections.defaultdict(dict)
            for s, i, x, z in c:
                by_sess[s][i] = (x, z)
            best = max(by_sess.values(), key=len)
            sessions = len(by_sess)
            if sessions < 2:
                why["seen in one session only"] += len(best)
                continue
            for (x, z) in best.values():
                if (x >> 6, z >> 6) and "m%d_%d" % (x >> 6, z >> 6) not in maps:
                    why["no map square"] += 1
                    continue
                if z >= 4000 and (x >> 6, z >> 6) not in squares and sessions < 3:
                    why["deep square with no world spawns"] += 1
                    continue
                if ty in HAND_PLACED:
                    why["hand-placed single spawn"] += 1
                    continue
                d = display(ty)
                near = False
                for dx in (-1, 0, 1):
                    for dz in (-1, 0, 1):
                        for (t2, x2, z2) in grid.get(((x >> 3) + dx, (z >> 3) + dz, lvl), []):
                            if max(abs(x2 - x), abs(z2 - z)) <= 6 and (t2 == ty or display(t2) == d):
                                near = True
                if near:
                    why["already ours nearby"] += 1
                    continue
                out_rows.append((ty, x, z, lvl, sessions))
                grid[(x >> 3, z >> 3, lvl)].append((ty, x, z))
    out_rows.sort(key=lambda r: (r[1] >> 6, r[2] >> 6, r[0], r[1], r[2]))
    print("rsprox_spawns: %d rows over %d types; %s" % (
        len(out_rows), len(set(r[0] for r in out_rows)), dict(why)))
    if args.write:
        new = place(out_rows)
        list_new(new)
        print("rsprox_spawns: placed %d rows, %d new square files" % (len(out_rows), len(new)))
    if args.report:
        with open(args.report, "w") as f:
            for r in out_rows:
                f.write("\t".join(map(str, r)) + "\n")
    return 0


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("scan")
    s.add_argument("--out", required=True)
    s.add_argument("transcripts", nargs="+")
    b = sub.add_parser("build")
    b.add_argument("--lives", required=True)
    b.add_argument("--write", action="store_true")
    b.add_argument("--report")
    args = ap.parse_args()
    return cmd_scan(args) if args.cmd == "scan" else cmd_build(args)


if __name__ == "__main__":
    sys.exit(main())

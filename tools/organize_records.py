#!/usr/bin/env python3
"""Organize a revision's records into area/feature homes (the owner's ruling:
records are authored whole in area/feature files, LostCity's layout; the
revision's `_unpack/all.<type>` keeps only the records nobody organized).

    python3 tools/organize_records.py build --content <tree> --out <dir>
        [--lostcity <LostCity content dir>] [--squares <squares.tsv>] [--rev osrs243]
    python3 tools/organize_records.py validate --out <dir> --answers <dir or file>...

`build` writes into <dir>:
  descriptors.jsonl   one line per UNORGANIZED record (every type): what it is,
                      where it is placed, who names it, its name family, its
                      LostCity counterpart -- evidence for whoever places it
  rules.tsv           type, id, name, rule, home folder, home file: the records
                      a deterministic rule places (each line names its rule)
  rules_report.txt    per rule and type: records placed, and the rule's
                      accuracy on the records that already have a home
                      (held out: does the rule give the home they have?)
  taxonomy.md         every home folder of the revision, what belongs there,
                      the file convention inside configs/, how to propose one
  folder_map.tsv      LostCity's folders -> ours, with the conflicts
  lostcity_squares.tsv  x, z, LostCity area folder, count (from LostCity's maps)
  batches/NNNN.jsonl  what the rules leave, ~250 records a batch, whole name
                      families together, a few already-organized records mixed
                      in unmarked; --keep-batches N keeps 0000..N-1 as they are
                      and leaves their records out of the rest
  answers/_folders.tsv  declared folders (proposals accepted, the square
                      table's new areas, LostCity's areas and quests we lack)
  --key PATH          the mixed-in records' real homes, written OUTSIDE <dir>
                      (the agents must not read it)
  ANSWER_FORMAT.txt   what an answer file holds
`validate` checks answer files against the batches and scores the held-out ones.

It reads the content tree and writes only into <dir>.
"""

import argparse
import collections
import glob
import json
import os
import re
import sys
import zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import organize_layout as layout  # noqa: E402

COMMENT = ("//", ";", "#")
REV = "osrs243"
BATCH = 250
HOLDOUT_PER_BATCH = 6
# The owner (2026-12-15): "All files should have a home in the core folders":
# from the batches tools/organize_unpack.py writes on, nothing stays.
NO_STAY_FROM = 500
AUTO_PCT = 0.9
AUTO_MIN = 20
# A file that is not a home: the generated server layers and the examine text
# fold into each record's home; the per-square spawn dumps are placement data.
NOT_HOME = re.compile(r"(\.generated\.|/_explicit/|/examine\.|/_unpack/)")
NAMELESS = re.compile(r"^(?:[a-z]+_)?\d+$")
LOSTCITY_TYPES = {"underlay": "flo", "overlay": "flo"}
SCRIPT_TOKEN = re.compile(r"[a-z_][a-z0-9_]*")


def parse_blocks(path, keep_lines=False):
    """[(name, {key: [values]}, line)] of a record file. A `server_param=`
    line (a param only the server states, docs/ORGANIZE.md) is the record's
    param like any `param=` line, read under `param`: evidence does not ask
    which layer stated it."""
    out = []
    cur = None
    with open(path, encoding="utf-8", errors="replace") as f:
        for n, line in enumerate(f, 1):
            s = line.strip()
            if not s or s.startswith(COMMENT):
                continue
            if s[0] == "[" and s.endswith("]"):
                cur = (s[1:-1], collections.defaultdict(list), n)
                out.append(cur)
                continue
            if cur is None or "=" not in s:
                continue
            k, v = s.split("=", 1)
            v = v.split(" //")[0].strip()
            if v == "default":
                continue
            k = k.strip()
            cur[1]["param" if k == "server_param" else k].append(v)
    return out


def read_table(path):
    ids = {}
    if not os.path.isfile(path):
        return ids
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = re.match(r"^(\d+)\s*=\s*(\S+)", line)
            if m:
                ids[m.group(2)] = int(m.group(1))
    return ids


def home_of(rel):
    """(folder, file) of a record file under server/scripts/<rev>/."""
    parts = rel.split("/")[3:]
    if "configs" in parts:
        i = parts.index("configs")
        return "/".join(parts[:i]), "/".join(parts[i:])
    return "/".join(parts[:-1]), parts[-1]


# Per-aspect folders: homes only for a record with no area, quest or minigame
# (the owner's Q3); a LostCity area never maps to one of them.
ASPECT = ("doors", "ladders_stairs", "shop", "shop_universal")


def canonical(folder):
    """The convention's spelling of a folder: an area is `areas/area_<name>`."""
    if folder.startswith("areas/"):
        leaf = folder.split("/", 1)[1]
        if not leaf.startswith("area_"):
            return "areas/area_" + leaf
    return folder


def is_aspect(folder):
    return folder.split("/")[0] in ASPECT


def stem_of(name):
    s = re.sub(r"(_?\d+)+$", "", name)
    s = re.sub(r"_(f|m|male|female|left|right|open|closed|lit|unlit|full|empty|noted|cert)$", "", s)
    return s or name


# ------------------------------------------------------------------ load ---

class Tree:
    def __init__(self, content, rev):
        self.content = content
        self.rev = rev
        self.export = {}       # type -> {name: keys}
        self.ids = {}          # type -> {name: id}
        self.homes = collections.defaultdict(lambda: collections.defaultdict(set))  # type -> name -> {(folder, file)}
        self.folder_files = collections.defaultdict(collections.Counter)  # (folder, type) -> file counts
        self.generated = collections.defaultdict(lambda: collections.defaultdict(dict))  # type -> name -> keys
        self.examine = {}
        cfg = os.path.join(content, "configs", rev)
        for path in sorted(glob.glob(os.path.join(cfg, "all.*"))):
            t = path.rsplit(".", 1)[-1]
            if t in ("compack", "order") or ".compack" in path or ".order" in path:
                continue
            self.export[t] = {n: k for n, k, _ in parse_blocks(path)}
            self.ids[t] = read_table(os.path.join(content, "pack", rev, "%s.pack" % t))
        for t in ("npc", "loc"):
            p = os.path.join(cfg, "examine.%s" % t)
            if os.path.isfile(p):
                for n, k, _ in parse_blocks(p):
                    if k.get("desc"):
                        self.examine[(t, n)] = k["desc"][0]
        root = os.path.join(content, "server", "scripts", rev)
        for dp, dn, fn in os.walk(root):
            dn[:] = sorted(d for d in dn if not d.startswith("."))
            for f in fn:
                t = f.rsplit(".", 1)[-1]
                if t not in self.export:
                    continue
                path = os.path.join(dp, f)
                rel = os.path.relpath(path, content).replace(os.sep, "/")
                blocks = parse_blocks(path)
                if NOT_HOME.search("/" + rel):
                    for n, k, _ in blocks:
                        self.generated[t][n].update(k)
                    continue
                folder, file = home_of(rel)
                self.folder_files[(folder, t)][file] += len(blocks)
                for n, k, _ in blocks:
                    self.homes[t][n].add((folder, file))
        self.all_folders = set()
        for dp, dn, fn in os.walk(root):
            rel = os.path.relpath(dp, root).replace(os.sep, "/")
            if rel.startswith(("_unpack", "_explicit")) or "/configs" in "/" + rel or "/scripts" in "/" + rel:
                continue
            if "configs" in dn or "scripts" in dn:
                self.all_folders.add("" if rel == "." else rel)
        self.models = {}
        mp = os.path.join(content, "pack", rev, "7_models.pack")
        if os.path.isfile(mp):
            with open(mp, encoding="utf-8", errors="replace") as f:
                for line in f:
                    m = re.match(r"^(\d+)\s*=\s*(\S+)", line)
                    if m:
                        self.models[int(m.group(1))] = m.group(2)

    def unorganized(self, t):
        return [n for n in self.export[t] if n not in self.homes[t]]

    def organized_export(self, t):
        return [n for n in self.export[t] if n in self.homes[t]]


# ------------------------------------------------------------- evidence ---

def placements(tree):
    """npc and loc -> {name: Counter(square)} from the spawn files and maps."""
    c = tree.content
    npc = collections.defaultdict(collections.Counter)
    lst = os.path.join(c, "pack", tree.rev, "spawn.packsources")
    files = []
    if os.path.isfile(lst):
        files = [os.path.join(c, l.strip()) for l in open(lst) if l.strip() and not l.startswith(COMMENT)]
    else:
        for dp, dn, fn in os.walk(os.path.join(c, "server", "scripts", tree.rev)):
            files += [os.path.join(dp, f) for f in fn if f.endswith(".spawn")]
    for path in files:
        sect = None
        for line in open(path, encoding="utf-8", errors="replace"):
            s = line.strip()
            if s.startswith("===="):
                sect = s
                continue
            if sect != "==== NPC ====" or not s or s.startswith(("//", "-")):
                continue
            p = s.split()
            if len(p) >= 3 and p[1].isdigit() and p[2].isdigit():
                npc[p[0]][(int(p[1]) >> 6, int(p[2]) >> 6)] += 1
    byid = {i: n for n, i in tree.ids.get("loc", {}).items()}
    loc = collections.defaultdict(collections.Counter)
    for path in glob.glob(os.path.join(c, "maps", tree.rev, "*.jl2")):
        m = re.search(r"m(\d+)_(\d+)\.jl2$", path)
        sq = (int(m.group(1)), int(m.group(2)))
        for line in open(path, encoding="utf-8", errors="replace"):
            m2 = re.match(r"^\d+ \d+ \d+: (\d+) ", line)
            if m2 and int(m2.group(1)) in byid:
                loc[byid[int(m2.group(1))]][sq] += 1
    return {"npc": npc, "loc": loc}


def script_refs(tree, names):
    """name -> Counter(folder) of the revision's scripts naming it."""
    refs = collections.defaultdict(collections.Counter)
    root = os.path.join(tree.content, "server", "scripts", tree.rev)
    for dp, dn, fn in os.walk(root):
        for f in fn:
            if not f.endswith(".rs2"):
                continue
            rel = os.path.relpath(os.path.join(dp, f), tree.content).replace(os.sep, "/")
            if "/_unpack/" in rel:
                continue
            folder = home_of(rel)[0] if "/scripts/" in rel[len("server/scripts/%s/" % tree.rev):] else \
                "/".join(rel.split("/")[3:-1])
            parts = rel.split("/")[3:]
            if "scripts" in parts:
                folder = "/".join(parts[:parts.index("scripts")])
            seen = set()
            with open(os.path.join(dp, f), encoding="utf-8", errors="replace") as fh:
                for tok in SCRIPT_TOKEN.findall(fh.read()):
                    if tok in names and tok not in seen:
                        seen.add(tok)
                        refs[tok][folder] += 1
    return refs


VALUE_TOKEN = re.compile(r"[a-z][a-z0-9_]*[a-z_][a-z0-9_]*")


def record_refs(tree):
    """(type, name) -> Counter((referrer type, referrer name)) from record values."""
    names = {}
    for t, recs in tree.export.items():
        for n in recs:
            names.setdefault(n, []).append(t)
    refs = collections.defaultdict(set)
    blocks = []
    for t, recs in tree.export.items():
        for n, keys in recs.items():
            blocks.append((t, n, keys))
    for t, byname in tree.generated.items():
        for n, keys in byname.items():
            blocks.append((t, n, keys))
    root = os.path.join(tree.content, "server", "scripts", tree.rev)
    for dp, dn, fn in os.walk(root):
        for f in fn:
            t = f.rsplit(".", 1)[-1]
            if t in tree.export and not NOT_HOME.search(dp + "/" + f):
                for n, keys, _ in parse_blocks(os.path.join(dp, f)):
                    blocks.append((t, n, keys))
    skip = {"name", "desc", "op1", "op2", "op3", "op4", "op5", "iop1", "iop2", "iop3", "iop4", "iop5"}
    for t, n, keys in blocks:
        for k, vals in keys.items():
            if k in skip:
                continue
            for v in vals:
                for tok in VALUE_TOKEN.findall(v.lower()):
                    if tok in names and tok != n:
                        for tt in names[tok]:
                            refs[(tt, tok)].add((t, n))
    return refs


def lostcity_load(lc):
    """LostCity: type -> name -> [(folder, file)], ids/models by name, maps."""
    out = {"homes": collections.defaultdict(lambda: collections.defaultdict(list)),
           "blocks": collections.defaultdict(dict), "packs": {}, "folders": set()}
    root = os.path.join(lc, "scripts")
    for dp, dn, fn in os.walk(root):
        for f in fn:
            t = f.rsplit(".", 1)[-1]
            if t in ("rs2", "constant", "if", "md", "txt"):
                continue
            rel = os.path.relpath(os.path.join(dp, f), root).replace(os.sep, "/")
            if rel.startswith("_unpack/") or rel.startswith("_test/"):
                continue
            parts = rel.split("/")
            if "configs" in parts:
                i = parts.index("configs")
                folder, file = "/".join(parts[:i]), "/".join(parts[i:])
            else:
                folder, file = "/".join(parts[:-1]), parts[-1]
            out["folders"].add(folder)
            for n, k, _ in parse_blocks(os.path.join(dp, f)):
                out["homes"][t][n].append((folder, file))
                out["blocks"][t][n] = k
    for p in glob.glob(os.path.join(lc, "pack", "*.pack")):
        t = os.path.basename(p)[:-5]
        out["packs"][t] = {i: n for n, i in read_table(p).items()}
    return out


def lostcity_squares(lc, lcd):
    """(x, z) -> Counter(LostCity area folder) from its maps' npcs and locs."""
    sq = collections.defaultdict(collections.Counter)
    for path in glob.glob(os.path.join(lc, "maps", "m*_*.jm2")):
        m = re.search(r"m(\d+)_(\d+)\.jm2$", path)
        key = (int(m.group(1)), int(m.group(2)))
        sect = None
        for line in open(path, encoding="utf-8", errors="replace"):
            s = line.strip()
            if s.startswith("===="):
                sect = s
                continue
            t = {"==== NPC ====": "npc", "==== LOC ====": "loc"}.get(sect)
            if not t:
                continue
            m2 = re.match(r"^\d+ \d+ \d+: (\d+)", s)
            if not m2:
                continue
            name = lcd["packs"].get(t, {}).get(int(m2.group(1)))
            for folder, _ in lcd["homes"][t].get(name, []):
                if folder.startswith("areas/"):
                    sq[key][folder] += 1
    return sq


def lc_key(t, keys, lcd=None, models=None):
    """A record's display identity for matching across revisions."""
    name = (keys.get("name") or [""])[0].lower()
    if not name or name == "null":
        return None
    ops = tuple(v.lower() for k in sorted(keys) if re.match(r"^i?op\d$", k) for v in keys[k])
    if t == "npc":
        size = (keys.get("size") or ["1"])[0]
        return (name, size, ops)
    if t == "obj":
        wear = (keys.get("wearpos") or [""])[0]
        return (name, wear, ops)
    if t == "loc":
        w = (keys.get("width") or ["1"])[0]
        l = (keys.get("length") or ["1"])[0]
        return (name, w, l, ops)
    return (name, ops)


# --------------------------------------------------------------- folders ---

def folder_map(tree, lcd):
    """LostCity folder -> our folder. An area maps to our `areas/area_<name>`
    (the convention's spelling, existing or declared), a quest or minigame to
    ours of the same path or leaf, anything else to the same path; never to a
    per-aspect folder (shop/<town>, doors, ladders_stairs). Shared records that
    live elsewhere with us are reported as the conflict, not followed."""
    ours = tree.all_folders | {f for (f, t) in tree.folder_files}
    votes = collections.defaultdict(collections.Counter)
    for t in tree.export:
        lt = LOSTCITY_TYPES.get(t, t)
        for n, homes in tree.homes[t].items():
            for lf, _ in lcd["homes"][lt].get(n, []):
                for of, _ in homes:
                    votes[lf][of] += 1

    def strip(leaf):
        return re.sub(r"^(area|areas|quest|game|minigame|skill)_", "", leaf)
    out = {}
    for lf in sorted(lcd["folders"]):
        # LostCity spells some folders with `+` or a space (`ladders+stairs`,
        # `drop tables`): ours use `_`.
        norm = re.sub(r"[+ ]", "_", lf)
        top = norm.split("/")[0]
        leaf = norm.split("/")[-1]
        if top == "areas":
            of = canonical("areas/" + strip(leaf))
            exists = of in ours or ("areas/" + strip(leaf)) in ours
            how = "area: ours %s" % ("exists" if exists else "declared (new)")
        elif norm in ours:
            of, how = norm, "same path" if norm == lf else "same path, `_` for `+`/space"
        else:
            same = sorted(o for o in ours if o.split("/")[0] == top and strip(o.split("/")[-1]) == strip(leaf))
            if len(same) == 1:
                of, how = same[0], "same %s, same name" % top
            else:
                of, how = norm, "declared (new)"
        v = votes.get(lf)
        conflict = ""
        if v:
            elsewhere = [(f, c) for f, c in v.most_common() if canonical(f) != of]
            if elsewhere and elsewhere[0][1] >= 3:
                conflict = "shared records live with us in %s (%d)%s" % (
                    elsewhere[0][0], elsewhere[0][1], " (aspect folder: LostCity's home wins)"
                    if is_aspect(elsewhere[0][0]) else "")
        out[lf] = (of, how, conflict)
    return out


def square_folder(area):
    """The square table's area column as a home folder."""
    if area.startswith(("areas/", "minigames/", "quests/")):
        return canonical(area)
    if area.startswith(("minigame_", "game_")):
        return "minigames/" + area
    return canonical("areas/" + area)


def default_file(tree, folder, t):
    files = tree.folder_files.get((folder, t))
    if files:
        return files.most_common(1)[0][0]
    leaf = re.sub(r"^(area|quest|game|minigame|skill)_", "", folder.split("/")[-1]) or folder
    return layout.home_file(leaf, t)


# ------------------------------------------------------------------- rules ---

class Evidence:
    def __init__(self, tree, lcd, squares_tsv):
        self.tree = tree
        self.lcd = lcd
        all_names = set()
        for t in tree.export:
            all_names |= set(tree.export[t])
        print("organize: placements ...", flush=True)
        self.place = placements(tree)
        print("organize: script references ...", flush=True)
        self.sref = script_refs(tree, all_names)
        print("organize: record references ...", flush=True)
        self.rref = record_refs(tree)
        # square -> (area folder, confidence): the square table's high and
        # medium rows (squares/squares.tsv); no row, no area.
        self.square_table = {}
        if squares_tsv and os.path.isfile(squares_tsv):
            with open(squares_tsv) as f:
                for line in f:
                    p = line.rstrip("\n").split("\t")
                    if len(p) < 5 or not p[0].isdigit() or p[4] not in ("high", "medium") or p[3] in ("none", ""):
                        continue
                    self.square_table[(int(p[0]), int(p[1]))] = (square_folder(p[3]), p[4])
        self.family = collections.defaultdict(lambda: collections.defaultdict(collections.Counter))
        for t in tree.export:
            for n, homes in sorted(tree.homes[t].items()):
                for f, _ in sorted(homes):
                    self.family[t][stem_of(n)][f] += 1
        self.fmap = folder_map(tree, lcd) if lcd else {}
        # (type, stem) -> Counter(folder) of records earlier answers placed.
        self.answered_family = {}
        self.lc_index = collections.defaultdict(lambda: collections.defaultdict(list))
        if lcd:
            for lt, byname in lcd["blocks"].items():
                for n, keys in byname.items():
                    k = lc_key(lt, keys)
                    if k:
                        self.lc_index[lt][k].append(n)

    # Each rule: (folder, file or None, note) or None. `self_name` excluded.
    def r_lostcity(self, t, n):
        if not self.lcd:
            return None
        lt = LOSTCITY_TYPES.get(t, t)
        homes = self.lcd["homes"][lt].get(n)
        kind = "name"
        if not homes:
            k = lc_key(t, self.tree.export[t].get(n, {}))
            cands = self.lc_index[lt].get(k, []) if k else []
            homes = [h for c in cands for h in self.lcd["homes"][lt].get(c, [])]
            kind = "display"
        if not homes or len({h for h in homes}) != 1:
            return None
        lf, lfile = homes[0]
        ours = self.fmap.get(lf, (lf, "", ""))[0]
        return ours, lfile, "lostcity %s match %s/%s" % (kind, lf, lfile)

    def area_of(self, sq):
        """(folder, confidence) of a square, or None."""
        return self.square_table.get(sq)

    def r_placement(self, t, n, holdout=False):
        sq = self.place.get(t, {}).get(n)
        if not sq:
            return None
        areas = set()
        for s, cnt in sq.items():
            a = self.area_of(s)
            if a:
                areas.add(a[0])
        if len(areas) == 1:
            return areas.pop(), None, "placed in %d square(s) of one area" % len(sq)
        return None

    def r_scripts(self, t, n):
        c = self.sref.get(n)
        if c and len(c) == 1:
            f = next(iter(c))
            return f, None, "named only by scripts of %s" % f
        return None

    def r_owner(self, t, n, holdout=False):
        users = self.rref.get((t, n))
        if not users:
            return None
        homes = set()
        for ut, un in users:
            h = {f for f, _ in self.tree.homes[ut].get(un, ())}
            if not h:
                return None
            homes |= h
        if len(homes) == 1:
            return homes.pop(), None, "used only by records of that home"
        return None

    def r_dbrow(self, t, n):
        if t != "dbrow":
            return None
        table = (self.tree.export[t].get(n, {}).get("table") or [None])[0]
        h = {f for f, _ in self.tree.homes["dbtable"].get(table, ())} if table else set()
        if len(h) == 1:
            return h.pop(), None, "its table %s lives there" % table
        return None

    def r_family(self, t, n, holdout=False):
        c = self.family[t].get(stem_of(n))
        if not c:
            return None
        if holdout:
            c = c.copy()
            for f, _ in self.tree.homes[t].get(n, ()):
                c[f] -= 1
            c = +c
        if len(c) == 1:
            return next(iter(c)), None, "name family %s lives there" % stem_of(n)
        return None


RULES = ["lostcity_home", "dbrow_table", "follows_owner", "single_script_folder", "placement_area", "name_family"]


def apply_rules(ev, t, n, holdout=False):
    out = {}
    out["lostcity_home"] = ev.r_lostcity(t, n)
    out["dbrow_table"] = ev.r_dbrow(t, n)
    out["follows_owner"] = ev.r_owner(t, n, holdout)
    out["single_script_folder"] = ev.r_scripts(t, n)
    out["placement_area"] = ev.r_placement(t, n, holdout)
    out["name_family"] = ev.r_family(t, n, holdout)
    return out


# ---------------------------------------------------- round 2: known homes ---

STEM_PURITY = 0.95
STEM_MIN = 10
RULES2 = ["ruling", "lostcity_name", "stem_table", "follows_owner", "name_family", "single_script_folder",
          "hints_agree", "placement_high"]
KINDS = ["lostcity_name", "stem_table", "follows_owner", "name_family", "single_script_folder", "placement_high"]


def read_final_npc(out, keep, reconcile):
    """(npc, name) -> (folder, file, source): the answers of batches
    0000..keep-1 with the reconciliation's overrides applied."""
    final = {}
    for i in range(keep):
        path = os.path.join(out, "answers", "%04d.tsv" % i)
        assert os.path.isfile(path), path
        with open(path, encoding="utf-8") as f:
            for j, line in enumerate(f):
                p = line.rstrip("\n").split("\t")
                if j == 0 or len(p) < 5 or p[0] != "npc":
                    continue
                final[("npc", p[2])] = (home(p[3]), p[4], "answer")
    if reconcile:
        with open(os.path.join(reconcile, "overrides.tsv"), encoding="utf-8") as f:
            next(f)
            for line in f:
                p = line.rstrip("\n").split("\t")
                if len(p) >= 6 and (p[0], p[2]) in final:
                    final[(p[0], p[2])] = (home(p[4]), p[5], "override")
    return final


def read_rulings(reconcile):
    """[(compiled pattern, folder, certainty)] of the reconciliation's stem
    rulings (the lines whose pattern is a regular expression)."""
    out = []
    if not reconcile:
        return out
    with open(os.path.join(reconcile, "stem_rulings.tsv"), encoding="utf-8") as f:
        next(f)
        for line in f:
            p = line.rstrip("\n").split("\t")
            if len(p) < 6 or not p[0].startswith("^") or "|" in p[1] or " " in p[1]:
                continue
            out.append((re.compile(p[0]), home(p[1]), p[5]))
    return out


class Known:
    """Every record's known home: organized in the tree, or an npc the answers
    filed (not `stay`)."""

    def __init__(self, tree, final):
        self.tree = tree
        self.final = {k: v for k, v in final.items() if k[1] not in tree.homes["npc"]}

    def homes(self, t, n):
        h = {home(f) for f, _ in self.tree.homes[t].get(n, ())}
        v = self.final.get((t, n))
        if v and v[0] != "stay":
            h.add(v[0])
        return h

    def population(self):
        for t in sorted(self.tree.homes):
            for n in sorted(self.tree.homes[t]):
                yield t, n
        for (t, n), v in sorted(self.final.items()):
            if v[0] != "stay":
                yield t, n


def name_prefixes(name):
    tokens = name.split("_")
    return ["_".join(tokens[:k]) for k in range(len(tokens) - 1, 0, -1)]


class StemTable:
    """Name prefix -> home of the npc records that carry it, where one home
    holds >= STEM_PURITY of >= STEM_MIN of them; and the rulings."""

    def __init__(self, known, rulings):
        self.rulings = rulings
        self.counts = collections.defaultdict(collections.Counter)
        for t, n in known.population():
            if t != "npc":
                continue
            h = known.homes(t, n)
            if len(h) != 1:
                continue
            f = next(iter(h))
            for p in name_prefixes(n):
                self.counts[p][f] += 1
        self.pure_count = sum(1 for p in self.counts if self._pure(p, None))

    def _pure(self, p, exclude):
        c = self.counts.get(p)
        if not c:
            return None
        if exclude:
            c = c.copy()
            c[exclude] -= 1
            c = +c
        total = sum(c.values())
        if total < STEM_MIN:
            return None
        f, top = c.most_common(1)[0]
        if top < STEM_PURITY * total:
            return None
        return f, p, "%d npc, %d%%" % (total, 100 * top // total)

    def ruling(self, name):
        for rx, f, cert in self.rulings:
            if rx.search(name):
                return f, rx.pattern, "ruling (%s)" % cert
        return None

    def lookup(self, name, exclude=None):
        r = self.ruling(name)
        if r:
            return r
        for p in name_prefixes(name):
            r = self._pure(p, exclude)
            if r:
                return r
        return None

    def write(self, path):
        with open(path, "w") as f:
            f.write("prefix\thome_folder\tnpc_records\tpurity\n")
            for p in sorted(self.counts):
                r = self._pure(p, None)
                if r:
                    c = self.counts[p]
                    f.write("%s\t%s\t%d\t%.3f\n" % (p, r[0], sum(c.values()), c[r[0]] / sum(c.values())))
            for rx, fo, cert in self.rulings:
                f.write("%s\t%s\truling\t%s\n" % (rx.pattern, fo, cert))


class Rules2:
    def __init__(self, tree, ev, known, stems):
        self.tree, self.ev, self.known, self.stems = tree, ev, known, stems
        self.family = collections.defaultdict(collections.Counter)
        for t, n in known.population():
            h = known.homes(t, n)
            if len(h) == 1:
                self.family[(t, stem_of(n))][next(iter(h))] += 1

    def _own(self, t, n, holdout):
        h = self.known.homes(t, n) if holdout else set()
        return next(iter(h)) if len(h) == 1 else None

    def lostcity_name(self, t, n):
        lcd = self.ev.lcd
        if not lcd:
            return None
        homes = [h for h in lcd["homes"][LOSTCITY_TYPES.get(t, t)].get(n, ())
                 if h[0].split("/")[0] not in LC_ASPECT]
        if not homes or len({h[0] for h in homes}) != 1 or len({h[1] for h in homes}) != 1:
            return None
        lf, lfile = homes[0]
        return home(self.ev.fmap.get(lf, (lf, "", ""))[0]), lfile, "LostCity %s/%s" % (lf, lfile)

    def apply(self, t, n, holdout=False):
        own = self._own(t, n, holdout)
        out = dict.fromkeys(RULES2)
        r = self.stems.ruling(n)
        if r:
            out["ruling"] = (r[0], None, r[2])
        out["lostcity_name"] = self.lostcity_name(t, n)
        st = self.stems.lookup(n, own if t == "npc" else None)
        if st and not st[2].startswith("ruling"):
            out["stem_table"] = (st[0], None, "stem %s*: %s" % (st[1], st[2]))
        users = self.ev.rref.get((t, n))
        if users:
            homes = set()
            ok = True
            for ut, un in users:
                h = self.known.homes(ut, un)
                if not h:
                    ok = False
                    break
                homes |= h
            if ok and len(homes) == 1:
                out["follows_owner"] = (homes.pop(), None, "used only by records of that home")
        fam = self.family.get((t, stem_of(n)))
        if fam:
            if own:
                fam = fam.copy()
                fam[own] -= 1
                fam = +fam
            if len(fam) == 1:
                out["name_family"] = (next(iter(fam)), None, "name family lives there")
        sr = self.ev.sref.get(n)
        if sr and len(sr) == 1:
            out["single_script_folder"] = (home(next(iter(sr))), None, "named only by scripts there")
        sq = self.ev.place.get(t, {}).get(n)
        if sq:
            areas = {self.ev.area_of(s)[0] for s in sq if self.ev.area_of(s) and self.ev.area_of(s)[1] == "high"}
            if len(areas) == 1:
                out["placement_high"] = (areas.pop(), None, "placed in one high-confidence area")
        votes = {k: home(out[k][0]) for k in KINDS if out[k]}
        folders = set(votes.values())
        if len(folders) == 1 and len(votes) >= 2:
            out["hints_agree"] = (folders.pop(), None, "agree: " + "+".join(sorted(votes)))
        return out

    def agree_pairs(self, t, n, holdout=False):
        res = self.apply(t, n, holdout)
        if not res["hints_agree"]:
            return []
        kinds = sorted(k for k in KINDS if res[k])
        f = res["hints_agree"][0]
        return [("%s+%s" % (a, b), f) for i, a in enumerate(kinds) for b in kinds[i + 1:]]


def real_data(tree, t, n):
    """Whether the record carries authored server data (generated keys off
    their common value, or examine text)."""
    if (t, n) in tree.examine:
        return True
    g = tree.generated[t].get(n)
    if not g:
        return False
    common = tree.common[t]
    return any(v and v[0] != common.get(k) for k, v in g.items())


def build(args):
    tree = Tree(args.content, args.rev)
    tree.common = {}
    for t, byname in tree.generated.items():
        cnt = collections.defaultdict(collections.Counter)
        for keys in byname.values():
            for k, v in keys.items():
                if v:
                    cnt[k][v[0]] += 1
        tree.common[t] = {k: c.most_common(1)[0][0] for k, c in cnt.items()}
    for t in tree.export:
        tree.common.setdefault(t, {})
    lcd = lostcity_load(args.lostcity) if args.lostcity else None
    out = args.out
    os.makedirs(os.path.join(out, "batches"), exist_ok=True)
    ev = Evidence(tree, lcd, args.squares)

    # LostCity's square facts.
    if lcd:
        lsq = lostcity_squares(args.lostcity, lcd)
        with open(os.path.join(out, "lostcity_squares.tsv"), "w") as f:
            f.write("x\tz\tlostcity_folder\tcount\n")
            for (x, z), c in sorted(lsq.items()):
                for folder, n in c.most_common():
                    f.write("%d\t%d\t%s\t%d\n" % (x, z, folder, n))
        with open(os.path.join(out, "folder_map.tsv"), "w") as f:
            f.write("lostcity_folder\tour_folder\thow\tconflict\n")
            for lf, (of, how, conflict) in sorted(ev.fmap.items()):
                f.write("%s\t%s\t%s\t%s\n" % (lf, of, how, conflict))

    # ---- round 2: the npc homes are known; rules for every other type ----
    report = []
    final = read_final_npc(out, args.keep_batches, args.reconcile)
    with open(os.path.join(out, "final_npc.tsv"), "w") as f:
        f.write("type\tid\tname\thome_folder\thome_file\tsource\n")
        for (t, n), (folder, file, src) in sorted(final.items()):
            f.write("%s\t%s\t%s\t%s\t%s\t%s\n" % (t, tree.ids.get(t, {}).get(n, ""), n, folder, file, src))
    tops = collections.Counter(f.split("/")[0] if f != "stay" else "stay" for f, _, _ in final.values())
    report.append("FINAL NPC HOMES (answers 0000-%04d + %d overrides): %d records; by top folder: %s"
                  % (args.keep_batches - 1, sum(1 for v in final.values() if v[2] == "override"),
                     len(final), ", ".join("%s %d" % kv for kv in tops.most_common())))
    known = Known(tree, final)
    rulings = read_rulings(args.reconcile)
    stems = StemTable(known, rulings)
    report.append("STEM TABLE: %d pure prefixes (>= %d%% of >= %d npc records) + %d rulings; written to stem_table.tsv"
                  % (stems.pure_count, STEM_PURITY * 100, STEM_MIN, len(rulings)))
    stems.write(os.path.join(out, "stem_table.tsv"))
    r2 = Rules2(tree, ev, known, stems)

    # Held-out accuracy: every record with a known home (organized in the tree,
    # or an npc the answers filed), its own contribution taken out.
    acc = collections.defaultdict(lambda: [0, 0, 0, 0])   # covered, correct, covered non-aspect, correct
    pairs = collections.defaultdict(lambda: [0, 0])
    for t, n in known.population():
        actual = known.homes(t, n)
        res = r2.apply(t, n, holdout=True)
        aspect_only = all(is_aspect(f) for f in actual)
        for rule, r in res.items():
            if r is None:
                continue
            a = acc[(rule, t)]
            ok = home(r[0]) in actual
            a[0] += 1
            a[1] += ok
            if not aspect_only:
                a[2] += 1
                a[3] += ok
        for pair, folder in r2.agree_pairs(t, n, holdout=True):
            pairs[(t, pair)][0] += 1
            pairs[(t, pair)][1] += folder in actual
    report.append("")
    report.append("HELD-OUT ACCURACY (records with a known home; `non-aspect`: leaving out records whose only "
                  "home is doors/ladders_stairs/shop)")
    report.append("%-18s %-10s %8s %8s %7s %10s %8s" % ("rule", "type", "covered", "correct", "pct",
                                                      "non-aspect", "pct"))
    trusted = collections.defaultdict(list)
    for (rule, t), (cov, ok, cov2, ok2) in sorted(acc.items()):
        pct2 = ok2 / cov2 if cov2 else 0
        report.append("%-18s %-10s %8d %8d %6.1f%% %10d %6.1f%%"
                      % (rule, t, cov, ok, 100.0 * ok / cov if cov else 0, cov2, 100.0 * pct2))
        if cov2 >= AUTO_MIN and pct2 >= AUTO_PCT:
            trusted[t].append(rule)
    report.append("")
    report.append("HINTS AGREE, per pair of kinds (held out):")
    for (t, pair), (cov, ok) in sorted(pairs.items()):
        if cov >= 5:
            report.append("  %-10s %-34s %6d %6d %6.1f%%" % (t, pair, cov, ok, 100.0 * ok / cov))
    order_by_type = {t: [r for r in RULES2 if r in rs] for t, rs in trusted.items()}
    stem_ok = {t: True for (rule, t), (cov, ok, cov2, ok2) in acc.items()
               if rule in ("stem_table", "ruling") and cov2 >= AUTO_MIN and ok2 >= AUTO_PCT * cov2}
    report.append("")
    report.append("TRUSTED (>= %d%% on >= %d held-out, non-aspect), in precedence order:" % (AUTO_PCT * 100, AUTO_MIN))
    for t in sorted(order_by_type):
        report.append("  %-10s %s" % (t, " > ".join(order_by_type[t])))

    placed = collections.Counter()
    rows = []
    leftover = collections.defaultdict(list)
    descs = open(os.path.join(out, "descriptors.jsonl"), "w")
    stays = collections.Counter()
    for t in sorted(tree.export):
        for n in tree.unorganized(t):
            if (t, n) in final:
                continue
            res = r2.apply(t, n)
            d = descriptor(tree, ev, t, n, {k: v for k, v in res.items() if v})
            # The stem table's home goes to the agents as `family_home` only
            # for a type it files right (held out, >= AUTO_PCT): for objs and
            # locs an npc stem names the wrong home most of the time.
            st = stems.lookup(n)
            if st and stem_ok.get(t):
                d["family_home"] = "%s*: %s (%s)" % (st[1], st[0], st[2])
            descs.write(json.dumps(d, separators=(",", ":")) + "\n")
            chosen = None
            for rule in order_by_type.get(t, []):
                if res.get(rule):
                    chosen = (rule, res[rule])
                    break
            if chosen:
                rule, (folder, file, note) = chosen
                folder = home(folder)
                rows.append((t, tree.ids.get(t, {}).get(n, ""), n, rule, folder,
                             file or default_file(tree, folder, t)))
                placed[(rule, t)] += 1
                continue
            if not (d.get("text") or d.get("desc") or d.get("placed") or d.get("scripts") or d.get("used_by")
                    or st or d.get("real")):
                stays[t] += 1
                continue
            leftover[t].append(d)
    descs.close()
    with open(os.path.join(out, "rules.tsv"), "w") as f:
        f.write("type\tid\tname\trule\thome_folder\thome_file\n")
        for r in rows:
            f.write("\t".join(str(x) for x in r) + "\n")
    report.append("")
    report.append("FILED BY RULE (unorganized records, npc excluded: the answers file them)")
    for (rule, t), c in sorted(placed.items()):
        report.append("  %-18s %-10s %7d" % (rule, t, c))
    report.append("  total filed %d, of which into a per-aspect folder (%s): %d"
                  % (sum(placed.values()), "/".join(ASPECT), sum(1 for r in rows if is_aspect(r[4]))))
    report.append("STAY by rule (no name, examine, placement, reference, stem or real data): %s, total %d"
                  % (dict(stays), sum(stays.values())))

    # Generic creatures, people and things: one definition standing in many
    # areas. Counted here; their home is the taxonomy's shared folder.
    report += generic_counts(tree, ev)

    # Batches: the first `keep` files stay exactly as they are (answered or
    # being answered); every other record of theirs is left out of the rest.
    keep = args.keep_batches
    kept = set()
    for i in range(keep):
        path = os.path.join(out, "batches", "%04d.jsonl" % i)
        assert os.path.isfile(path), path
        with open(path) as f:
            for line in f:
                d = json.loads(line)
                kept.add((d["t"], d["n"]))
    for path in glob.glob(os.path.join(out, "batches", "*.jsonl")):
        if int(os.path.basename(path)[:4]) >= keep:
            os.remove(path)
    groups = collections.OrderedDict()
    order = []
    obj = [d for d in leftover.pop("obj", []) if (d["t"], d["n"]) not in kept]
    loc = [d for d in leftover.pop("loc", []) if (d["t"], d["n"]) not in kept]
    leftover.pop("npc", None)
    order += sorted([d for d in obj if d.get("real")], key=batch_key)
    order += sorted([d for d in loc if d.get("real") or d.get("desc")], key=batch_key)
    order += sorted([d for d in obj if not d.get("real")], key=batch_key)
    order += sorted([d for d in loc if not (d.get("real") or d.get("desc"))], key=batch_key)
    for t in sorted(leftover):
        order += sorted([d for d in leftover[t] if (d["t"], d["n"]) not in kept], key=batch_key)
    # Whole name families per batch where they fit: a family is split only
    # when it is bigger than a batch.
    for d in order:
        key = (d["t"], bool(d.get("real") or (d["t"] == "loc" and d.get("desc"))) if d["t"] in ("obj", "loc")
               else False, stem_of(d["n"]))
        groups.setdefault(key, []).append(d)
    batches = []
    cur = []
    for recs in groups.values():
        if cur and len(cur) + len(recs) > BATCH:
            batches.append(cur)
            cur = []
        while len(recs) > BATCH:
            batches.append(recs[:BATCH])
            recs = recs[BATCH:]
        cur += recs
    if cur:
        batches.append(cur)

    # The held-out key lives outside the agents' folder (--key).
    key_rows = []
    if os.path.isfile(args.key):
        with open(args.key) as f:
            next(f)
            key_rows = [l.rstrip("\n").split("\t") for l in f if l.strip()]
    key_rows = [r for r in key_rows if int(r[0]) < keep]
    used = {(r[1], r[2]) for r in key_rows} | kept
    holdout_pool = []
    for t in ("npc", "obj", "loc", "seq", "spotanim", "enum", "varp", "inv", "struct", "dbrow"):
        names = [n for n in tree.organized_export(t) if (t, n) not in used
                 and len({f for f, _ in tree.homes[t][n]}) == 1]
        holdout_pool += [(t, n) for n in names[::7]]
    # Interleave types so every batch gets a mix.
    holdout_pool.sort(key=lambda tn: (zlib.crc32(tn[1].encode()) % 1000, tn[0], tn[1]))
    hi = 0
    batch_counts = collections.Counter()
    nb = keep
    for part in batches:
        mixed = list(part)
        for _ in range(HOLDOUT_PER_BATCH):
            if hi >= len(holdout_pool):
                break
            t, n = holdout_pool[hi]
            hi += 1
            res = apply_rules(ev, t, n, holdout=True)
            d = descriptor(tree, ev, t, n, res, holdout=True)
            mixed.insert((hi * 41) % (len(mixed) + 1), d)
            f, file = sorted(tree.homes[t][n])[0]
            key_rows.append(["%04d" % nb, t, n, f, file])
        with open(os.path.join(out, "batches", "%04d.jsonl" % nb), "w") as f:
            for d in mixed:
                f.write(json.dumps(d, separators=(",", ":")) + "\n")
        batch_counts[part[0]["t"]] += 1
        nb += 1
    os.makedirs(os.path.dirname(os.path.abspath(args.key)), exist_ok=True)
    with open(args.key, "w") as f:
        f.write("batch\ttype\tname\thome_folder\thome_file\n")
        for r in key_rows:
            f.write("\t".join(r) + "\n")
    rebuilt = [d for b in batches for d in b]
    report.append("")
    report.append("BATCHES: kept 0000-%04d (%d records); rebuilt %04d-%04d: %d files, %d records "
                  "(+%d held-out each while the pool lasts: %d used); first type per batch %s"
                  % (keep - 1, len(kept), keep, nb - 1, len(batches), len(rebuilt), HOLDOUT_PER_BATCH, hi,
                     dict(batch_counts)))
    by_type = collections.Counter(d["t"] for d in rebuilt)
    real = collections.Counter(d["t"] for d in rebuilt if d.get("real"))
    fam = collections.Counter(d["t"] for d in rebuilt if d.get("family_home"))
    report.append("  per type: %s; with real data: %s; carrying family_home: %s"
                  % (dict(by_type), dict(real), dict(fam)))
    split = sum(1 for k, v in groups.items() if len(v) > BATCH)
    report.append("  name families bigger than a batch (split): %d" % split)
    registry = write_registry(tree, ev, out, args.squares)
    report.append("  folder registry answers/_folders.tsv: %d declared folders" % len(registry))
    with open(os.path.join(out, "rules_report.txt"), "w") as f:
        f.write("\n".join(report) + "\n")
    write_taxonomy(tree, os.path.join(out, "taxonomy.md"), registry)
    write_answer_format(os.path.join(out, "ANSWER_FORMAT.txt"))
    print("\n".join(report))


def batch_key(d):
    return (d["t"], stem_of(d["n"]), d.get("id") if isinstance(d.get("id"), int) else 0)


def descriptor(tree, ev, t, n, res, holdout=False):
    keys = tree.export[t].get(n, {})
    d = {"t": t, "id": tree.ids.get(t, {}).get(n, ""), "n": n}
    text = (keys.get("name") or [""])[0]
    if text and text != "null":
        d["text"] = text
    desc = tree.examine.get((t, n)) or (keys.get("desc") or [""])[0]
    if desc and desc != "null":
        d["desc"] = desc[:120]
    ops = [v for k in sorted(keys) if re.match(r"^i?op\d$", k) for v in keys[k] if v.lower() != "hidden"]
    if ops:
        d["ops"] = ops
    for k in ("category", "members", "size", "vislevel", "wearpos", "shape", "width", "length", "cost",
              "readyanim", "table", "type", "inputtype", "outputtype"):
        if keys.get(k):
            d[k] = keys[k][0]
    models = []
    for k in sorted(keys):
        if re.match(r"^(model\d*|models|head\d*|manwear\d*|womanwear\d*)$", k):
            for v in keys[k]:
                for tok in re.findall(r"\d+", v)[:2]:
                    name = tree.models.get(int(tok))
                    if name:
                        models.append(name.split("/")[-1])
    if models:
        d["models"] = sorted(set(models))[:6]
    sq = ev.place.get(t, {}).get(n)
    if sq:
        d["placed"] = ["%d_%d:%d%s" % (s[0], s[1], c, ("@%s(%s)" % ev.area_of(s)) if ev.area_of(s) else "")
                       for s, c in sq.most_common(5)]
    sr = ev.sref.get(n)
    if sr:
        d["scripts"] = ["%s:%d" % (f, c) for f, c in sr.most_common(5)]
    users = ev.rref.get((t, n))
    if users:
        u = collections.Counter()
        for ut, un in sorted(users):
            h = sorted({f for f, _ in tree.homes[ut].get(un, ())})
            u["%s %s%s" % (ut, un, ("@" + h[0]) if h else "")] += 1
        d["used_by"] = [k for k, _ in u.most_common(5)]
    fam = ev.family[t].get(stem_of(n))
    if fam:
        if holdout:
            fam = fam.copy()
            for f, _ in tree.homes[t].get(n, ()):
                fam[f] -= 1
            fam = +fam
        if fam:
            d["family"] = "%s: %s" % (stem_of(n), ", ".join("%s %d" % kv for kv in fam.most_common(3)))
    if ev.lcd:
        lt = LOSTCITY_TYPES.get(t, t)
        homes = ev.lcd["homes"][lt].get(n)
        kind = "name"
        if not homes:
            k = lc_key(t, keys)
            cands = ev.lc_index[lt].get(k, []) if k else []
            homes = [h for c in cands for h in ev.lcd["homes"][lt].get(c, [])]
            kind = "display"
        if homes:
            d["lostcity"] = "%s: %s" % (kind, ", ".join(sorted({"%s/%s" % h for h in homes}))[:160])
    fh = ev.answered_family.get((t, stem_of(n)))
    if fh:
        d["family_home"] = ", ".join("%s %d" % kv for kv in fh.most_common(3))
    if not holdout and real_data(tree, t, n):
        d["real"] = 1
    elif holdout and t == "npc":
        d["real"] = 1
    hints = ["%s=%s" % (r, v[0]) for r, v in res.items() if v]
    if hints:
        d["hints"] = hints
    return d


def read_answers(answers_dir):
    """(type, name) -> (folder, file) of every answer file NNNN.tsv."""
    out = {}
    for path in sorted(glob.glob(os.path.join(answers_dir, "[0-9][0-9][0-9][0-9].tsv"))):
        with open(path, encoding="utf-8") as f:
            for i, line in enumerate(f):
                p = line.rstrip("\n").split("\t")
                if i == 0 or len(p) < 5:
                    continue
                out[(p[0], p[2])] = (canonical(p[3]) if p[3] != "stay" else "stay", p[4])
    return out


# Folder names agents proposed independently that name an existing or
# better-named folder: proposal -> the folder used.
MERGE = {
    "minigames/minigame_barbassault": "minigames/minigame_barbarianassault",
    "minigames/game_gnomeball": "minigames/game_gnomeball",
    # The reconciliation of the npc answers (tools/organize_data/reconcile).
    "quests/quest_dogq": "quests/quest_ruffsituation",
    "quests/quest_crab": "quests/quest_crabquest",
    "quests/quest_impetuousimpulses": "minigames/minigame_puropuro",
    "bosses/boss_skotizo": "minigames/minigame_skotizo",
    # Where our name and LostCity's differ for one thing, LostCity's wins
    # (the owner, 2026-12-14).
    "trail": "minigames/game_trail",
}


def home(folder):
    """The folder a filing names: the convention's spelling, merges applied."""
    if folder in ("stay", ""):
        return folder
    f = canonical(folder)
    return MERGE.get(f, f)


# LostCity's per-aspect folders: never a home taken from LostCity.
LC_ASPECT = ("doors", "ladders+stairs", "shop", "drop tables")


def write_registry(tree, ev, out, squares_tsv):
    """answers/_folders.tsv: every folder declared beyond the tree's own --
    accepted proposals, the square table's new areas, LostCity's areas and
    quests we lack -- so agents reuse a name instead of inventing one."""
    ours = tree.all_folders
    reg = collections.OrderedDict()

    def add(folder, origin, what):
        folder = MERGE.get(canonical(folder), canonical(folder))
        plain = "areas/" + folder.split("/", 1)[1][5:] if folder.startswith("areas/area_") else None
        if folder in ours:
            return
        note = ""
        if plain and plain in ours:
            note = " (same place as our %s, which merges into it)" % plain
        if folder not in reg:
            reg[folder] = (origin, what + note)
    for path in sorted(glob.glob(os.path.join(out, "answers", "*.proposals.tsv"))):
        with open(path, encoding="utf-8") as f:
            for line in f:
                p = line.rstrip("\n").split("\t", 1)
                if len(p) == 2 and "/" in p[0]:
                    add(p[0].strip(), "proposed (%s)" % os.path.basename(path)[:4], p[1].strip())
    if squares_tsv:
        na = os.path.join(os.path.dirname(squares_tsv), "new_areas.tsv")
        if os.path.isfile(na):
            with open(na, encoding="utf-8") as f:
                next(f)
                for line in f:
                    p = line.rstrip("\n").split("\t")
                    if p and p[0]:
                        add(square_folder(p[0]), "square table", p[3] if len(p) > 3 else "")
    for lf, (of, how, _) in sorted(ev.fmap.items()):
        if lf.split("/")[0] in ("areas", "quests", "minigames") and "declared" in how:
            add(of, "LostCity %s" % lf, "translated from LostCity's folder")
    path = os.path.join(out, "answers", "_folders.tsv")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write("folder\torigin\twhat\n")
        for folder, (origin, what) in reg.items():
            f.write("%s\t%s\t%s\n" % (folder, origin, what))
    return reg


def generic_counts(tree, ev):
    """Unorganized records that stand in many areas with one definition."""
    lines = ["", "GENERIC records (one definition, many places), unorganized:"]
    text_count = collections.defaultdict(collections.Counter)
    for t in ("npc", "obj", "loc"):
        for n, k in tree.export[t].items():
            v = (k.get("name") or [""])[0]
            if v and v != "null":
                text_count[t][v.lower()] += 1
    for t in ("npc", "loc"):
        many = real = shared_name = 0
        for n in tree.unorganized(t):
            sq = ev.place.get(t, {}).get(n, {})
            areas = {ev.area_of(s)[0] for s in sq if ev.area_of(s)}
            v = (tree.export[t][n].get("name") or [""])[0].lower()
            if len(areas) >= 2:
                many += 1
                if real_data(tree, t, n):
                    real += 1
            elif v and text_count[t][v] >= 5 and len(sq) >= 2:
                shared_name += 1
        lines.append("  %s: placed in >= 2 areas %d (with real data %d); a display name shared by >= 5 "
                     "records and placed in >= 2 squares %d" % (t, many, real, shared_name))
    users_many = 0
    for n in tree.unorganized("obj"):
        users = ev.rref.get(("obj", n), ())
        homes = {f for ut, un in users for f, _ in tree.homes[ut].get(un, ())}
        if len(homes) >= 2:
            users_many += 1
    lines.append("  obj: used by records of >= 2 homes %d (drop tables, shops, quests sharing it)" % users_many)
    return lines


# --------------------------------------------------------------- taxonomy ---

def write_taxonomy(tree, path, registry):
    folders = collections.defaultdict(collections.Counter)
    files = collections.defaultdict(list)
    for folder in tree.all_folders:
        folders[folder]
    for (folder, t), fc in tree.folder_files.items():
        folders[folder][t] += sum(fc.values())
        files[folder] += ["%s (%d)" % (f, c) for f, c in fc.most_common(3)]

    def what(folder):
        leaf = folder.split("/")[-1]
        if folder.startswith("areas/"):
            name = re.sub(r"^area_", "", leaf).replace("_", " ")
            return "the %s area: its people, shops, scenery, doors and objects placed there" % name
        if folder.startswith("quests/"):
            return "the %s quest: its npcs, items, locs and vars" % re.sub(r"^quest_", "", leaf).replace("_", " ")
        if folder.startswith("minigames/"):
            return "the %s minigame" % re.sub(r"^(minigame|game)_", "", leaf).replace("_", " ")
        if leaf.startswith("skill_"):
            return "the %s skill: its tools, products, resources, training locs" % leaf[6:].replace("_", " ")
        if folder.startswith("bosses/"):
            return "the %s boss: its npcs, drops, arena" % re.sub(r"^boss_", "", leaf).replace("_", " ")
        if leaf.startswith("interface_"):
            return "the %s interface: its vars, enums, invs" % leaf[10:].replace("_", " ")
        return "%s: shared records of that system" % leaf.replace("_", " ")
    lines = ["# Home folders of %s (server/scripts/%s/<folder>/configs/)" % (tree.rev, tree.rev), "",
             "Each record lives whole (client and server keys in one block) in ONE file under its home",
             "folder's configs/. A home is where a person would look for the thing: the area it stands in,",
             "the quest or minigame it belongs to, the skill it trains. Shared building blocks (seqs,",
             "spotanims, enums, structs, params) go with the one record or feature that uses them.", "",
             "File convention inside configs/: one file per topic and type, named for the folder",
             "(`<area>.npc`, `<quest>.obj`) unless the folder already splits by topic; a new record goes",
             "in the folder's existing file of its type (the most used one listed below).", "",
             "A NEW folder is proposed only when no existing folder fits and at least five records share",
             "the new home: an area by its in-game name (`areas/area_<name>`), a quest `quests/quest_<name>`,",
             "a minigame `minigames/minigame_<name>`. Write it to the proposals file with one sentence."]
    # The same place under two names (ours `areas/lumbridge`, LostCity's and ours
    # `areas/area_lumbridge`): the `area_` form is the convention (LostCity's,
    # and most of ours); the other is merged into it when records move.
    leafs = collections.defaultdict(list)
    for folder in folders:
        if folder.startswith("areas/"):
            leafs[re.sub(r"^area_", "", folder.split("/", 1)[1])].append(folder)
    dups = {k: sorted(v) for k, v in leafs.items() if len(v) > 1}
    lines.append("")
    lines.append("SAME PLACE, TWO FOLDERS (answer with the `areas/area_<name>` one; the other merges into it):")
    for k in sorted(dups):
        lines.append("- %s" % " = ".join(dups[k]))
    lines.append("")
    lines.append("PER-ASPECT FOLDERS (%s): homes ONLY for a record with no area, quest or minigame. A"
                 % ", ".join(ASPECT))
    lines.append("shop keeper, a door or a ladder that stands in an area or belongs to a quest goes THERE.")
    lines.append("SKILL THINGS (trees, rocks, fishing spots, altars, ranges, anvils, farming patches) go to")
    lines.append("their skill folder even when placed in an area.")
    lines.append("")
    lines.append("GENERIC creatures and people (one definition standing in many areas: cow, man, goblin,")
    lines.append("guard, hill giant, hellhound) with real data (`real: 1`) go to `npc/configs/<family>.npc`")
    lines.append("-- the npc folder already keeps per-family files (barbarian.npc, dark_wizard.npc,")
    lines.append("highwayman.npc, skeleton_mage.npc ...): one file per family, named for the family. Without")
    lines.append("real data they `stay`. A generic one that ALSO has a quest/area use keeps the specific home.")
    lines.append("Generic objs (one item many features use: drop tables, shops) are proposed for")
    lines.append("`general/configs/<family>.obj`, generic scenery locs for `general/configs/<family>.loc`:")
    lines.append("not accepted yet, answer `stay` for those until they are.")
    lines.append("")
    lines.append("PROPOSED AND ACCEPTED (declared folders; also in answers/_folders.tsv): reuse these names.")
    for folder, (origin, note) in registry.items():
        lines.append("- %s -- %s [%s]" % (folder, note, origin))
    lines.append("Merged: %s" % "; ".join("%s -> %s" % kv for kv in sorted(MERGE.items()) if kv[0] != kv[1]))
    lines.append("")
    lines.append("| folder | what belongs there | records by type | files (records) |")
    lines.append("|---|---|---|---|")
    for folder in sorted(folders):
        if not folder:
            continue
        c = folders[folder]
        lines.append("| %s | %s | %s | %s |" % (folder, what(folder),
                                              ", ".join("%s %d" % kv for kv in c.most_common()) or "scripts only",
                                              "; ".join(files[folder][:4])))
    with open(path, "w") as f:
        f.write("\n".join(lines) + "\n")


def write_answer_format(path):
    with open(path, "w") as f:
        f.write("""One answer file per batch: answers/NNNN.tsv, tab-separated, a header line, then one line
per record of the batch, in any order:

type	id	name	home_folder	home_file	confidence	reason

  type, id, name   as the batch line gives them (`t`, `id`, `n`)
  home_folder      a folder of taxonomy.md (`areas/area_lumbridge`, `quests/quest_cook`),
                   or one declared in answers/NNNN.proposals.tsv (folder<TAB>one sentence why)
  home_file        the file under it, `configs/<name>.<type>` (the folder's existing file of
                   that type when it has one)
  confidence       high | medium | low
  reason           at most eight words
  or, to leave the record in _unpack: home_folder `stay`, home_file `-` (batches before
  0500 only; from 0500 every record gets a folder: unsure is confidence `low` with the reason)
""")


# --------------------------------------------------------------- validate ---

def validate(args):
    out = args.out
    folders = set()
    with open(os.path.join(out, "taxonomy.md")) as f:
        for line in f:
            m = re.match(r"^\| ([^|]+) \| ", line)
            if m and m.group(1) not in ("folder", "---"):
                folders.add(m.group(1).strip())
    # An area folder's `area_` form is the convention (taxonomy.md): accepted
    # for every area folder that exists under its other name.
    folders |= {"areas/area_" + f.split("/", 1)[1] for f in list(folders)
                if f.startswith("areas/") and not f.split("/", 1)[1].startswith("area_")}
    reg = os.path.join(out, "answers", "_folders.tsv")
    if os.path.isfile(reg):
        with open(reg, encoding="utf-8") as f:
            next(f)
            folders |= {l.split("\t")[0] for l in f if l.strip()}
    key = {}
    with open(args.key) as f:
        next(f)
        for line in f:
            b, t, n, folder, file = line.rstrip("\n").split("\t")
            key[(b, t, n)] = MERGE.get(canonical(folder), canonical(folder))
    problems = []
    agree = total = 0
    answered_batches = 0
    for ans in sorted(glob.glob(os.path.join(args.answers, "[0-9][0-9][0-9][0-9].tsv"))):
        b = os.path.basename(ans)[:4]
        answered_batches += 1
        want = set()
        with open(os.path.join(out, "batches", "%s.jsonl" % b)) as f:
            for line in f:
                d = json.loads(line)
                want.add((d["t"], d["n"]))
        proposed = set()
        prop = ans[:-4] + ".proposals.tsv"
        if os.path.isfile(prop):
            proposed = {MERGE.get(canonical(l.split("\t")[0]), canonical(l.split("\t")[0]))
                        for l in open(prop) if l.strip()}
        seen = collections.Counter()
        fam = collections.defaultdict(set)
        with open(ans) as f:
            for n_line, line in enumerate(f, 1):
                if n_line == 1 or not line.strip():
                    continue
                p = line.rstrip("\n").split("\t")
                if len(p) < 7:
                    problems.append("%s:%d: %d fields, want 7" % (ans, n_line, len(p)))
                    continue
                t, i, n, folder, file, conf, reason = p[:7]
                seen[(t, n)] += 1
                if (t, n) not in want:
                    problems.append("%s:%d: %s %s is not in batch %s" % (ans, n_line, t, n, b))
                folder = MERGE.get(canonical(folder), canonical(folder)) if folder != "stay" else folder
                if folder != "stay" and folder not in folders and folder not in proposed:
                    problems.append("%s:%d: %s: folder %s is neither in taxonomy.md nor proposed"
                                    % (ans, n_line, n, folder))
                if folder == "stay" and int(b) >= NO_STAY_FROM:
                    problems.append("%s:%d: %s: `stay` is no answer from batch %04d on (give the best folder, "
                                    "confidence low)" % (ans, n_line, n, NO_STAY_FROM))
                if conf not in ("high", "medium", "low"):
                    problems.append("%s:%d: confidence %r" % (ans, n_line, conf))
                if len(reason.split()) > 8:
                    problems.append("%s:%d: reason longer than eight words" % (ans, n_line))
                # (a `<type>_<id>` name is no family: unnamed records are not one)
                if folder != "stay" and not (n.startswith(t + "_") and n[len(t) + 1:].isdigit()):
                    fam[(t, stem_of(n))].add(folder)
                if (b, t, n) in key:
                    total += 1
                    agree += folder == key[(b, t, n)]
        for k in want:
            if seen[k] != 1:
                problems.append("%s: %s %s answered %d times" % (ans, k[0], k[1], seen[k]))
        for (t, s), fs in fam.items():
            areas = {f for f in fs if f.startswith("areas/")}
            if len(areas) > 1:
                problems.append("%s: name family %s %s split across %s (give a reason)"
                                % (ans, t, s, " ".join(sorted(areas))))
    for p in problems:
        print("validate: " + p)
    print("validate: %d answer file(s), %d problem(s); held-out agreement %d of %d (%.1f%%)"
          % (answered_batches, len(problems), agree, total, 100.0 * agree / total if total else 0))
    return 1 if problems else 0


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("build")
    p.add_argument("--content", required=True)
    p.add_argument("--out", required=True)
    p.add_argument("--rev", default=REV)
    p.add_argument("--lostcity")
    p.add_argument("--squares")
    p.add_argument("--key", required=True, help="the held-out key's path, OUTSIDE the agents' folder")
    p.add_argument("--reconcile", help="the npc reconciliation (overrides.tsv, stem_rulings.tsv)")
    p.add_argument("--keep-batches", type=int, default=0,
                   help="keep batches 0000..N-1 exactly as they are; rebuild the rest")
    p = sub.add_parser("validate")
    p.add_argument("--out", required=True)
    p.add_argument("--answers", required=True)
    p.add_argument("--key", required=True)
    args = ap.parse_args(argv)
    if args.cmd == "build":
        build(args)
        return 0
    return validate(args)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

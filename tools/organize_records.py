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
  batches/NNNN.jsonl  what the rules leave, ~250 records a batch, related records
                      together, a few already-organized records mixed in unmarked
  holdout_key.tsv     those mixed-in records' real homes (not for the agents)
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

COMMENT = ("//", ";", "#")
REV = "osrs243"
BATCH = 250
HOLDOUT_PER_BATCH = 6
AUTO_PCT = 0.9
AUTO_MIN = 20
# A file that is not a home: the generated server layers and the examine text
# fold into each record's home; the per-square spawn dumps are placement data.
NOT_HOME = re.compile(r"(\.generated\.|/_explicit/|/examine\.|/_unpack/)")
NAMELESS = re.compile(r"^(?:[a-z]+_)?\d+$")
LOSTCITY_TYPES = {"underlay": "flo", "overlay": "flo"}
SCRIPT_TOKEN = re.compile(r"[a-z_][a-z0-9_]*")


def parse_blocks(path, keep_lines=False):
    """[(name, {key: [values]}, line)] of a record file."""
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
            cur[1][k.strip()].append(v)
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
            self.ids[t] = read_table(path + ".compack")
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
    lst = os.path.join(c, "pack", tree.rev, "spawns.sources")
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
    """LostCity folder -> our folder (by name, then by shared records)."""
    ours = {f for (f, t) in tree.folder_files}
    votes = collections.defaultdict(collections.Counter)
    for t in tree.export:
        lt = LOSTCITY_TYPES.get(t, t)
        for n, homes in tree.homes[t].items():
            for lf, _ in lcd["homes"][lt].get(n, []):
                for of, _ in homes:
                    votes[lf][of] += 1
    out = {}
    for lf in sorted(lcd["folders"]):
        leaf = lf.split("/")[-1]
        cands = [o for o in ours if o == lf]
        how = "same path"
        if not cands:
            cands = [o for o in ours if o.split("/")[-1] == leaf]
            how = "same leaf"
        if not cands:
            stripped = re.sub(r"^(area|quest|game|minigame|skill)_", "", leaf)
            cands = [o for o in ours if re.sub(r"^(area|quest|game|minigame|skill)_", "", o.split("/")[-1]) == stripped]
            how = "same leaf without prefix"
        v = votes.get(lf)
        top = v.most_common(1)[0] if v else None
        conflict = ""
        if len(cands) > 1:
            conflict = "several of ours: " + " ".join(sorted(cands))
        if top and cands and top[0] not in cands and top[1] >= 3:
            conflict = (conflict + "; " if conflict else "") + "shared records say %s (%d)" % top
        if len(cands) == 1:
            out[lf] = (cands[0], how, conflict)
        elif top and top[1] >= 3:
            out[lf] = (top[0], "shared records (%d)" % top[1], conflict)
        else:
            out[lf] = (lf, "new (no folder of ours)", conflict)
    return out


def default_file(tree, folder, t):
    files = tree.folder_files.get((folder, t))
    if files:
        return files.most_common(1)[0][0]
    leaf = re.sub(r"^(area|quest|game|minigame|skill)_", "", folder.split("/")[-1]) or folder
    return "configs/%s.%s" % (leaf, t)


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
        # square -> area: the squares agent's high-confidence rows, else seeded
        # from where organized records under areas/ are placed.
        self.square_table = {}
        if squares_tsv and os.path.isfile(squares_tsv):
            with open(squares_tsv) as f:
                for line in f:
                    p = line.rstrip("\n").split("\t")
                    if len(p) >= 4 and p[0].isdigit() and p[3].lower().startswith("high"):
                        self.square_table[(int(p[0]), int(p[1]))] = p[2]
        self.seed = collections.defaultdict(collections.Counter)
        for t in ("npc", "loc"):
            for n, homes in tree.homes[t].items():
                areas = {f for f, _ in homes if f.startswith("areas/")}
                if len(areas) != 1:
                    continue
                a = areas.pop()
                for sq, cnt in self.place[t].get(n, {}).items():
                    self.seed[sq][a] += cnt
        self.family = collections.defaultdict(lambda: collections.defaultdict(collections.Counter))
        for t in tree.export:
            for n, homes in tree.homes[t].items():
                for f, _ in homes:
                    self.family[t][stem_of(n)][f] += 1
        self.fmap = folder_map(tree, lcd) if lcd else {}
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

    def area_of(self, sq, exclude=None):
        a = self.square_table.get(sq)
        if a:
            return a
        c = self.seed.get(sq)
        if not c:
            return None
        if exclude:
            c = c - exclude
        return c.most_common(1)[0][0] if c else None

    def r_placement(self, t, n, holdout=False):
        sq = self.place.get(t, {}).get(n)
        if not sq:
            return None
        areas = set()
        for s, cnt in sq.items():
            excl = None
            if holdout:
                own = {f for f, _ in self.tree.homes[t].get(n, ()) if f.startswith("areas/")}
                if len(own) == 1:
                    excl = collections.Counter({next(iter(own)): cnt})
            a = self.area_of(s, excl)
            if a:
                areas.add(a)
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

    # Accuracy on the records that already have a home.
    report = []
    acc = collections.defaultdict(lambda: [0, 0])
    lc_disagree = collections.Counter()
    for t in sorted(tree.export):
        for n in tree.organized_export(t):
            actual = {f for f, _ in tree.homes[t][n]}
            res = apply_rules(ev, t, n, holdout=True)
            for rule, r in res.items():
                if r:
                    a = acc[(rule, t)]
                    a[0] += 1
                    if r[0] in actual:
                        a[1] += 1
                    elif rule == "lostcity_home":
                        lc_disagree["%s -> ours %s" % (r[0], " ".join(sorted(actual)))] += 1
    report.append("ACCURACY on records that already have a home (rule's folder == their folder)")
    report.append("%-22s %-10s %8s %8s %7s" % ("rule", "type", "covered", "correct", "pct"))
    rule_pct = {}
    for (rule, t), (cov, ok) in sorted(acc.items()):
        report.append("%-22s %-10s %8d %8d %6.1f%%" % (rule, t, cov, ok, 100.0 * ok / cov if cov else 0))
    tot = collections.defaultdict(lambda: [0, 0])
    for (rule, t), (cov, ok) in acc.items():
        tot[rule][0] += cov
        tot[rule][1] += ok
    report.append("")
    for rule in RULES:
        cov, ok = tot.get(rule, [0, 0])
        rule_pct[rule] = ok / cov if cov else 0
        report.append("%-22s all types %8d %8d %6.1f%%" % (rule, cov, ok, 100.0 * rule_pct[rule]))
    report.append("")
    report.append("LostCity home vs ours, top disagreements (LostCity's folder, mapped -> our folder):")
    for k, v in lc_disagree.most_common(25):
        report.append("  %5d  %s" % (v, k))

    # A rule places records of a type on its own only where it gave the home
    # records of that type really have at least AUTO_PCT of the time (on at
    # least AUTO_MIN of them); elsewhere it is evidence in the descriptor.
    trusted = {}
    for (rule, t), (cov, ok) in acc.items():
        if cov >= AUTO_MIN and ok >= AUTO_PCT * cov:
            trusted.setdefault(t, []).append((ok / cov, rule))
    order_by_type = {t: [r for _, r in sorted(v, reverse=True)] for t, v in trusted.items()}
    report.append("")
    report.append("trusted (rule, type) pairs, most accurate first (>= %d%% on >= %d records; the rest is "
                  "evidence only):" % (AUTO_PCT * 100, AUTO_MIN))
    for t in sorted(order_by_type):
        report.append("  %-10s %s" % (t, " > ".join(order_by_type[t])))

    placed = collections.Counter()
    rows = []
    leftover = collections.defaultdict(list)
    descs = open(os.path.join(out, "descriptors.jsonl"), "w")
    stays = collections.Counter()
    for t in sorted(tree.export):
        for n in tree.unorganized(t):
            res = apply_rules(ev, t, n)
            d = descriptor(tree, ev, t, n, res)
            descs.write(json.dumps(d, separators=(",", ":")) + "\n")
            chosen = None
            for rule in order_by_type.get(t, []):
                if res.get(rule):
                    chosen = (rule, res[rule])
                    break
            if chosen:
                rule, (folder, file, note) = chosen
                rows.append((t, tree.ids.get(t, {}).get(n, ""), n, rule, folder,
                             file or default_file(tree, folder, t)))
                placed[(rule, t)] += 1
                continue
            has_text = bool(d.get("text"))
            evidence = d.get("placed") or d.get("scripts") or d.get("used_by") or d.get("lostcity")
            if not has_text and not evidence and NAMELESS.match(n):
                stays[t] += 1
                continue
            if not has_text and not evidence and not d.get("real"):
                stays[t] += 1
                continue
            leftover[t].append(d)
    descs.close()
    with open(os.path.join(out, "rules.tsv"), "w") as f:
        f.write("type\tid\tname\trule\thome_folder\thome_file\n")
        for r in rows:
            f.write("\t".join(str(x) for x in r) + "\n")
    report.append("")
    report.append("PLACED by rule (unorganized records)")
    for (rule, t), c in sorted(placed.items()):
        report.append("  %-22s %-10s %7d" % (rule, t, c))
    report.append("  total placed %d" % sum(placed.values()))
    report.append("STAY in _unpack (no text, no evidence, no real data): %s, total %d"
                  % (dict(stays), sum(stays.values())))

    # Batches.
    priority = []
    for t in ("npc", "obj", "loc"):
        recs = leftover.pop(t, [])
        priority += sorted([d for d in recs if d.get("real")], key=batch_key)
        priority += sorted([d for d in recs if not d.get("real")], key=batch_key)
    for t in sorted(leftover):
        priority += sorted(leftover[t], key=batch_key)
    holdout_pool = []
    for t in ("npc", "obj", "loc", "seq", "spotanim", "enum", "varp", "inv"):
        for n in tree.organized_export(t)[::37]:
            if len({f for f, _ in tree.homes[t][n]}) == 1:
                holdout_pool.append((t, n))
    hk = open(os.path.join(out, "holdout_key.tsv"), "w")
    hk.write("batch\ttype\tname\thome_folder\thome_file\n")
    nb = 0
    hi = 0
    batch_counts = collections.Counter()
    for i in range(0, len(priority), BATCH):
        part = priority[i:i + BATCH]
        mixed = list(part)
        for _ in range(HOLDOUT_PER_BATCH):
            if hi >= len(holdout_pool):
                break
            t, n = holdout_pool[hi]
            hi += 1
            res = apply_rules(ev, t, n, holdout=True)
            d = descriptor(tree, ev, t, n, res, holdout=True)
            pos = (hi * 41) % (len(mixed) + 1)
            mixed.insert(pos, d)
            f, file = sorted(tree.homes[t][n])[0]
            hk.write("%04d\t%s\t%s\t%s\t%s\n" % (nb, t, n, f, file))
        with open(os.path.join(out, "batches", "%04d.jsonl" % nb), "w") as f:
            for d in mixed:
                f.write(json.dumps(d, separators=(",", ":")) + "\n")
        batch_counts[part[0]["t"]] += 1
        nb += 1
    hk.close()
    report.append("")
    report.append("BATCHES: %d files of up to %d records (+%d held-out each): %d records; first type per batch %s"
                  % (nb, BATCH, HOLDOUT_PER_BATCH, len(priority), dict(batch_counts)))
    by_type = collections.Counter(d["t"] for d in priority)
    real = collections.Counter(d["t"] for d in priority if d.get("real"))
    report.append("  per type: %s; with real data: %s" % (dict(by_type), dict(real)))
    with open(os.path.join(out, "rules_report.txt"), "w") as f:
        f.write("\n".join(report) + "\n")
    write_taxonomy(tree, os.path.join(out, "taxonomy.md"))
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
        d["placed"] = ["%d_%d:%d%s" % (s[0], s[1], c, ("@" + ev.area_of(s)) if ev.area_of(s) else "")
                       for s, c in sq.most_common(5)]
    sr = ev.sref.get(n)
    if sr:
        d["scripts"] = ["%s:%d" % (f, c) for f, c in sr.most_common(5)]
    users = ev.rref.get((t, n))
    if users:
        u = collections.Counter()
        for ut, un in users:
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
    if not holdout and real_data(tree, t, n):
        d["real"] = 1
    elif holdout and t == "npc":
        d["real"] = 1
    hints = ["%s=%s" % (r, v[0]) for r, v in res.items() if v]
    if hints:
        d["hints"] = hints
    return d


# --------------------------------------------------------------- taxonomy ---

def write_taxonomy(tree, path):
    folders = collections.defaultdict(collections.Counter)
    files = collections.defaultdict(list)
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
    lines.append("| folder | what belongs there | records by type | files (records) |")
    lines.append("|---|---|---|---|")
    for folder in sorted(folders):
        if not folder:
            continue
        c = folders[folder]
        lines.append("| %s | %s | %s | %s |" % (folder, what(folder),
                                              ", ".join("%s %d" % kv for kv in c.most_common()),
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
  or, to leave the record in _unpack: home_folder `stay`, home_file `-`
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
    key = {}
    with open(os.path.join(out, "holdout_key.tsv")) as f:
        next(f)
        for line in f:
            b, t, n, folder, file = line.rstrip("\n").split("\t")
            key[(b, t, n)] = folder
    problems = []
    agree = total = 0
    answered_batches = 0
    for ans in sorted(glob.glob(os.path.join(args.answers, "*.tsv"))):
        b = os.path.basename(ans)[:4]
        if ans.endswith(".proposals.tsv"):
            continue
        answered_batches += 1
        want = set()
        with open(os.path.join(out, "batches", "%s.jsonl" % b)) as f:
            for line in f:
                d = json.loads(line)
                want.add((d["t"], d["n"]))
        proposed = set()
        prop = ans[:-4] + ".proposals.tsv"
        if os.path.isfile(prop):
            proposed = {l.split("\t")[0] for l in open(prop) if l.strip()}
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
                if folder != "stay" and folder not in folders and folder not in proposed:
                    problems.append("%s:%d: %s: folder %s is neither in taxonomy.md nor proposed"
                                    % (ans, n_line, n, folder))
                if conf not in ("high", "medium", "low"):
                    problems.append("%s:%d: confidence %r" % (ans, n_line, conf))
                if len(reason.split()) > 8:
                    problems.append("%s:%d: reason longer than eight words" % (ans, n_line))
                if folder != "stay":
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
    p = sub.add_parser("validate")
    p.add_argument("--out", required=True)
    p.add_argument("--answers", required=True)
    args = ap.parse_args(argv)
    if args.cmd == "build":
        build(args)
        return 0
    return validate(args)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

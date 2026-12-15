#!/usr/bin/env python3
"""A home for every record of a revision's `_unpack` dump: the evidence, the
mechanical rules, the classifier batches, and what is left.

    python3 tools/organize_unpack.py build --content <organized tree> \
        --resolved tools/organize_data/resolved.tsv --out <dir> \
        [--lostcity <LostCity content>] [--squares tools/organize_data/squares/squares.tsv] \
        [--folder-map tools/organize_data/folder_map.tsv] \
        [--batches <organize>/batches --first-batch 500 --key <private>/holdout_key.tsv]

The owner (2026-12-15): "54k files should not stay in _unpack. All files should
have a home in the core folders. The _unpack files shouldn't even be checked
into git." The first organize round batched a record only when it had found
evidence for it (`used_by`, `scripts`, `table`); 45k records had none and never
reached a classifier, and the classifier could answer `stay`. This tool reads
the ORGANIZED tree (every record in its home file or in the dump, through the
revision's `<type>.packsources`) and builds the evidence from every source the
tree has:

  users (who names the record)
    rec   a config record of any type whose value names it (typed where the
          format types it: enum/struct/param/dbrow values by their declared
          type, `param=` and `server_param=` by the param's type, seq keys,
          obj links, basevar...)
    rs2   a server script or constant file (its folder)
    cs2   a clientscript (scripts/<rev>/*.cs2: names, `~proc` calls, hooks)
    if    an interface (interfaces/<rev>/*.if: hook script ids, varp/inv/stat
          triggers, cs1 varp/varbit/inv ops, model anims)
  placement (where it is put)
    loc   the map squares that place it (maps/<rev>/*.jl2|jm2)
    npc, obj  the spawn files that place it (their folder)
    overlay, underlay  the map squares that paint it
    mapelement  the world map icons and the locs (`mapfunction`) that show it
  links
    varbit -> its base varp; dbrow -> its table; obj -> the obj its cert /
    placeholder / bought form stands for; LostCity's record of the same name

A user's FOLDER: a homed record's home folder, a server file's folder. A
clientscript, an interface or an unhomed record has no folder of its own: its
folders are its own users' folders, through any chain (an enum read by a struct
read by a clientscript hooked by an interface a quest's script opens: the quest).

`build` writes into <dir>:
  evidence.jsonl      one line per `_unpack` record: what it is and every kind
                      of evidence (the batch line is a subset of it)
  rules_unpack.tsv    the mapping's rules.tsv format: records a rule files
                      (`=<type>:<name>` in home_folder: the same home as that
                      record, resolved after it: tools/organize_apply.py)
  remainder.tsv       records with no name and no user anywhere (not filed)
  report.txt          per type: evidence by kind, filed by rule, batched, left;
                      each rule's held-out accuracy on records that have a home
and, with --batches, the classifier batches NNNN.jsonl from --first-batch and
the held-out key rows appended to --key (outside the agents' folder).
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
import organize_records as orec  # noqa: E402

REV = "osrs243"
UNPACK = "_unpack"
BATCH = 250
HOLDOUT_PER_BATCH = 6
TRUST_PCT = 0.90
TRUST_MIN = 20
MANY = 8                     # a folder set larger than this is "many"
TOKEN = re.compile(r"[A-Za-z0-9_]*[A-Za-z][A-Za-z0-9_]*")
VAR_TOKEN = re.compile(r"%([A-Za-z0-9_]+)")
STRING = re.compile(r'"(?:[^"\\]|\\.)*"')
HOOK = re.compile(r'"([a-z0-9_]+)\(')
def nameless(t, n):
    """A record whose name is only its type and id (`enum_1143`,
    `varbit_6992`): no name at all. `bricks_1` is a name."""
    return n.startswith(t + "_") and n[len(t) + 1:].isdigit()

# A declared value type (enum/param/dbtable column) -> the record type it names.
VALUE_TYPE = {"obj": "obj", "namedobj": "obj", "npc": "npc", "loc": "loc", "struct": "struct",
              "enum": "enum", "seq": "seq", "spotanim": "spotanim", "dbrow": "dbrow", "inv": "inv",
              "varp": "varp", "varbit": "varbit", "mapelement": "mapelement", "param": "param",
              "component": "if", "interface": "if", "idkit": "idk", "idk": "idk", "overlay": "overlay",
              "underlay": "underlay", "hitsplat": "hitsplat", "healthbar": "healthbar"}
SCALAR = {"int", "string", "boolean", "coord", "graphic", "model", "category", "stat", "synth", "fontmetrics",
          "char", "long", "default", ""}
# Keys whose value is display text, never a reference.
TEXT_KEYS = re.compile(r"^(name|desc|i?op\d+|text|activetext|debugname|external|internal|targetverb|"
                       r"opbase|conditionalop\d*|subop\d*|membersop\d*)$")
OBJ_LINK = {"certlink", "certtemplate", "placeholderlink", "placeholdertemplate", "boughtlink",
            "boughttemplate"}
KEY_TYPE = {"basevar": "varp", "table": "dbtable", "healthbar": "healthbar", "multivar": "varp",
            "multivarbit": "varbit", "stock": "obj"}
for _k in OBJ_LINK:
    KEY_TYPE[_k] = "obj"
CS1_VAR = {5: ("varp", 1), 13: ("varp", 1), 14: ("varbit", 1), 4: ("inv", 1), 10: ("inv", 1)}


def _smart(data, i):
    if data[i] < 128:
        return data[i], i + 1
    return ((data[i] << 8) | data[i + 1]) - 32768, i + 2


def binary_locs(data):
    """The loc ids of a cache loc map file (smart id deltas, smart position
    deltas, an attribute byte each)."""
    out, i, lid = [], 0, -1
    try:
        while i < len(data):
            d, i = _smart(data, i)
            if d == 0:
                break
            lid += d
            while True:
                pd, i = _smart(data, i)
                if pd == 0:
                    break
                i += 1
                out.append(lid)
    except IndexError:
        pass
    return out


def binary_floors(data):
    """(kind, id) of every tile's overlay ('o') and underlay ('u') in a cache
    terrain file (4 x 64 x 64 tiles of byte opcodes: 0 ends a tile, 1 a height
    byte ends it, 2-49 an overlay byte, 50-81 settings, 82+ underlay = op - 81;
    the floors are stored as id + 1)."""
    out, i = [], 0
    try:
        for _ in range(4 * 64 * 64):
            while True:
                op = data[i]
                i += 1
                if op == 0:
                    break
                if op == 1:
                    i += 1
                    break
                if op <= 49:
                    if data[i]:
                        out.append(("o", data[i] - 1))
                    i += 1
                elif op > 81:
                    out.append(("u", op - 82))
    except IndexError:
        pass
    return out


def read_list(path):
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            s = line.strip()
            if s and not s.startswith(("//", "#", ";")):
                out.append(s)
    return out


def server_folder(rel, rev):
    """The feature folder of a file under server/scripts/<rev>/ ("(root)" for
    a file at the top)."""
    parts = rel.split("/")[3:]
    for cut in ("configs", "scripts"):
        if cut in parts[:-1]:
            return "/".join(parts[:parts.index(cut)]) or "(root)"
    return "/".join(parts[:-1]) or "(root)"


def strip_comment(line):
    i = line.find("//")
    while i >= 0:
        if line[:i].count('"') % 2 == 0:
            return line[:i]
        i = line.find("//", i + 2)
    return line


# ------------------------------------------------------------------ tree ---

class Tree:
    """The organized tree, read through the revision's lists."""

    def __init__(self, content, rev):
        self.content, self.rev = content, rev
        self.root = "server/scripts/%s/" % rev
        self.types = []
        self.blocks = collections.defaultdict(list)   # (t, n) -> [(path, keys)]
        self.homes = collections.defaultdict(set)     # (t, n) -> {home path}
        self.dumped = set()
        self.ids, self.byid = {}, {}
        pack = os.path.join(content, "pack", rev)
        for lst in sorted(glob.glob(os.path.join(pack, "*.packsources"))):
            t = os.path.basename(lst)[:-len(".packsources")]
            if t in ("script", "spawn"):
                continue
            self.types.append(t)
            for p in read_list(lst):
                if not p.startswith(self.root):
                    continue
                dump = "/%s/" % UNPACK in p
                for n, keys, _ in orec.parse_blocks(os.path.join(content, p)):
                    self.blocks[(t, n)].append((p, keys))
                    if dump:
                        self.dumped.add((t, n))
                    else:
                        self.homes[(t, n)].add(p)
            ids = orec.read_table(os.path.join(content, "configs", rev, "all.%s.compack" % t))
            self.ids[t] = ids
            self.byid[t] = {i: n for n, i in ids.items()}
        self.names = collections.defaultdict(set)    # name -> {type}
        for t, n in self.blocks:
            self.names[n].add(t)
        self.scripts = [p for p in read_list(os.path.join(pack, "script.packsources")) if p.startswith(self.root)]
        self.spawns = [p for p in read_list(os.path.join(pack, "spawn.packsources")) if p.startswith(self.root)]

    def keys(self, t, n):
        """The record's block (its home block, else its dump block)."""
        b = self.blocks.get((t, n))
        if not b:
            return {}
        for p, k in b:
            if "/%s/" % UNPACK not in p:
                return k
        return b[0][1]

    def home_folder(self, t, n):
        """The record's home folder; None in the dump, and None for the
        tree's `_explicit/` (a generated layer kept as a file, not a topic)."""
        h = self.homes.get((t, n))
        if not h:
            return None
        f = server_folder(sorted(h)[0], self.rev)
        return None if f == "_explicit" else f


# ---------------------------------------------------------------- graph ---

class Graph:
    """users[node] = {user node: kind}; a node is ("rec", t, n), ("rs2", path),
    ("cs2", name), ("if", name)."""

    def __init__(self, tree):
        self.tree = tree
        self.users = collections.defaultdict(dict)
        self.ambiguous = set()          # (user, used) edges whose name names several types
        self.place = collections.defaultdict(collections.Counter)   # (t, n) -> Counter((x, z))
        self.spawned = collections.defaultdict(collections.Counter)  # (t, n) -> Counter(folder)
        self.cs2 = {}                   # name -> path
        self.cs2_byid = {}
        self.ifaces = set()
        self.param_type = {}
        self.param_default = {}
        self.dbtable_cols = {}

    def test_user(self, user):
        """A user that is test content (selftest/): its uses say nothing
        about where a record belongs."""
        if user[0] == "rs2":
            return server_folder(user[1], self.tree.rev).startswith("selftest")
        if user[0] == "rec":
            return any(server_folder(h, self.tree.rev).startswith("selftest")
                       for h in self.tree.homes.get((user[1], user[2]), ()))
        return False

    def add(self, user, t, n, kind, amb=False):
        node = ("rec", t, n) if t not in ("cs2", "if") else (t, n)
        if node == user or self.test_user(user):
            return
        self.users[node].setdefault(user, kind)
        if amb:
            self.ambiguous.add((user, node))

    def by_name(self, user, name, kind, want=None, var=False):
        """An edge from `user` to every record called `name` (of type `want`
        when the format types it)."""
        types = set(self.tree.names.get(name, ()))
        if name in self.cs2:
            types.add("cs2")
        if name in self.ifaces:
            types.add("if")
        if var:
            types &= {"varp", "varbit", "varc"}
        if want:
            types &= {want}
        if not types:
            return
        amb = len(types) > 1
        for t in types:
            self.add(user, t, name, kind, amb)

    # -- sources -----------------------------------------------------------

    def load_types(self):
        tr = self.tree
        for (t, n), blocks in tr.blocks.items():
            if t == "param":
                k = tr.keys(t, n)
                self.param_type[n] = (k.get("type") or [""])[0]
                self.param_default[n] = (k.get("default") or [""])[0]
            if t == "dbtable":
                k = tr.keys(t, n)
                cols = {}
                for v in k.get("column", ()):
                    p = v.split(",")
                    cols[p[0]] = p[1:]
                self.dbtable_cols[n] = cols

    def load_clientscripts(self):
        tr = self.tree
        for path in sorted(glob.glob(os.path.join(tr.content, "scripts", tr.rev, "*.cs2"))):
            with open(path, encoding="utf-8", errors="replace") as f:
                head = f.read(400)
            m = re.search(r"^\[(?:clientscript|proc),([^\]]+)\]", head, re.M)
            if not m:
                continue
            name = m.group(1)
            self.cs2[name] = path
            m2 = re.match(r"^// (\d+)", head)
            if m2:
                self.cs2_byid[int(m2.group(1))] = name
        for path in sorted(glob.glob(os.path.join(tr.content, "interfaces", tr.rev, "*.if"))):
            self.ifaces.add(os.path.basename(path)[:-3])

    def scan_text(self, user, text, strip_strings):
        seen = set()
        for line in text.split("\n"):
            line = strip_comment(line)
            if strip_strings:
                for h in HOOK.findall(line):
                    if h in self.cs2 and ("cs2", h) not in seen:
                        seen.add(("cs2", h))
                        self.add(user, "cs2", h, "hook")
                line = STRING.sub(" ", line)
            for v in VAR_TOKEN.findall(line):
                if ("var", v) not in seen:
                    seen.add(("var", v))
                    self.by_name(user, v, user[0], var=True)
            for tok in TOKEN.findall(line):
                if tok not in seen:
                    seen.add(tok)
                    self.by_name(user, tok, user[0])

    def load_scripts(self):
        tr = self.tree
        files = list(tr.scripts)
        # Server files of no config type that no list names as a record file
        # (hunt, mesanim, vars, varn ...): their names are uses too.
        listed = set(files)
        known = set(tr.types) | {"rs2", "constant", "spawn"}
        for dp, dn, fn in os.walk(os.path.join(tr.content, tr.root)):
            dn[:] = [d for d in dn if not d.startswith((".", UNPACK, "_explicit"))]
            for f in fn:
                ext = f.rsplit(".", 1)[-1]
                rel = os.path.relpath(os.path.join(dp, f), tr.content).replace(os.sep, "/")
                if ext not in known and rel not in listed and "." in f and not f.endswith((".md", ".txt")):
                    files.append(rel)
        for rel in files:
            with open(os.path.join(tr.content, rel), encoding="utf-8", errors="replace") as f:
                self.scan_text(("rs2", rel), f.read(), True)
        for name, path in self.cs2.items():
            with open(path, encoding="utf-8", errors="replace") as f:
                text = f.read()
            self.scan_text(("cs2", name), text, True)

    def load_interfaces(self):
        tr = self.tree
        for name in sorted(self.ifaces):
            user = ("if", name)
            path = os.path.join(tr.content, "interfaces", tr.rev, name + ".if")
            with open(path, encoding="utf-8", errors="replace") as f:
                for line in f:
                    if "=" not in line or line.startswith("//"):
                        continue
                    k, v = line.rstrip("\n").split("=", 1)
                    if k.startswith("on") and v.startswith("i:"):
                        sid = int(v.split(",")[0][2:])
                        if sid in self.cs2_byid:
                            self.add(user, "cs2", self.cs2_byid[sid], "if")
                    elif k in ("varptriggers", "invtriggers"):
                        t = "varp" if k == "varptriggers" else "inv"
                        for x in v.split(","):
                            if x.strip().lstrip("-").isdigit() and int(x) in tr.byid.get(t, {}):
                                self.add(user, t, tr.byid[t][int(x)], "if")
                    elif k in ("modelanim", "activeanim"):
                        if v.strip().lstrip("-").isdigit() and int(v) in tr.byid.get("seq", {}):
                            self.add(user, "seq", tr.byid["seq"][int(v)], "if")
                    elif k.startswith("cs1script"):
                        ops = [int(x) for x in v.split(",") if x.strip().lstrip("-").isdigit()]
                        i = 0
                        while i < len(ops):
                            op = ops[i]
                            if op in CS1_VAR:
                                t = CS1_VAR[op][0]
                                if i + 1 < len(ops) and ops[i + 1] in tr.byid.get(t, {}):
                                    self.add(user, t, tr.byid[t][ops[i + 1]], "if")
                                if op in (4, 10) and i + 2 < len(ops) and ops[i + 2] in tr.byid.get("obj", {}):
                                    self.add(user, "obj", tr.byid["obj"][ops[i + 2]], "if")
                                i += {4: 3, 10: 3, 13: 3, 5: 2, 14: 2}[op]
                            elif op in (1, 2, 3):
                                i += 2
                            else:
                                i += 1
                    elif k in ("linkobj", "obj") and v.isdigit() and int(v) in tr.byid.get("obj", {}):
                        self.add(user, "obj", tr.byid["obj"][int(v)], "if")

    def typed(self, user, vtype, value):
        rt = VALUE_TYPE.get(vtype)
        if vtype in SCALAR or rt is None and vtype:
            return
        for tok in TOKEN.findall(value):
            if rt == "if":
                tok = tok.split(":")[0]
            self.by_name(user, tok, "rec", want=rt)

    def load_records(self):
        tr = self.tree
        for (t, n), blocks in tr.blocks.items():
            user = ("rec", t, n)
            for path, keys in blocks:
                inp = (keys.get("inputtype") or [""])[0]
                out = (keys.get("outputtype") or [""])[0]
                for k, vals in keys.items():
                    if TEXT_KEYS.match(k):
                        continue
                    for v in vals:
                        if k == "param":
                            p = v.split(",", 1)
                            # A server field stated at its standard value (the
                            # explicit form states every one) is no use of it.
                            if len(p) > 1 and p[1] in ("null", "default", self.param_default.get(p[0], "\0")):
                                continue
                            self.by_name(user, p[0], "rec", want="param")
                            if len(p) > 1:
                                self.typed(user, self.param_type.get(p[0], ""), p[1])
                        elif t == "enum" and k == "val":
                            p = v.split(",", 1)
                            self.typed(user, inp, p[0])
                            if len(p) > 1:
                                self.typed(user, out, p[1])
                        elif t == "enum" and k == "default":
                            self.typed(user, out, v)
                        elif t == "param" and k == "default":
                            self.typed(user, (keys.get("type") or [""])[0], v)
                        elif t == "dbrow" and k == "data":
                            p = v.split(",")
                            cols = self.dbtable_cols.get((keys.get("table") or [""])[0], {})
                            types = cols.get(p[0])
                            if types is None:
                                for tok in TOKEN.findall(",".join(p[1:])):
                                    self.by_name(user, tok, "rec")
                            else:
                                for i, x in enumerate(p[1:]):
                                    self.typed(user, types[i % len(types)] if types else "", x)
                        elif k in KEY_TYPE:
                            for tok in TOKEN.findall(v):
                                self.by_name(user, tok, "rec", want=KEY_TYPE[k])
                        elif "anim" in k:
                            for tok in TOKEN.findall(v):
                                self.by_name(user, tok, "rec", want="seq")
                        elif t == "loc" and k == "mapfunction" and v.isdigit():
                            me = tr.byid.get("mapelement", {}).get(int(v))
                            if me:
                                self.add(user, "mapelement", me, "rec")
                        elif t == "dbtable" or (t == "inv" and k == "param"):
                            continue
                        else:
                            for tok in TOKEN.findall(v):
                                self.by_name(user, tok, "rec")

    def load_placement(self):
        tr = self.tree
        lbyid = tr.byid.get("loc", {})
        obyid, ubyid = tr.byid.get("overlay", {}), tr.byid.get("underlay", {})
        for path in glob.glob(os.path.join(tr.content, "maps", tr.rev, "m*_*.j[lm]2")):
            m = re.search(r"m(\d+)_(\d+)\.j[lm]2$", path)
            sq = (int(m.group(1)), int(m.group(2)))
            sect = None
            with open(path, encoding="utf-8", errors="replace") as f:
                for line in f:
                    if line.startswith("===="):
                        sect = line.strip()
                        continue
                    m2 = re.match(r"^\d+ \d+ \d+: (.*)", line)
                    if not m2:
                        continue
                    if sect == "==== LOC ====":
                        lid = int(m2.group(1).split()[0])
                        if lid in lbyid:
                            self.place[("loc", lbyid[lid])][sq] += 1
                    elif sect == "==== MAP ====":
                        for tok in m2.group(1).split():
                            # The map stream stores a floor as id + 1 (0: none).
                            if tok[0] == "o":
                                i = int(tok[1:].split(";")[0]) - 1
                                if i in obyid:
                                    self.place[("overlay", obyid[i])][sq] += 1
                            elif tok[0] == "u":
                                i = int(tok[1:]) - 1
                                if i in ubyid:
                                    self.place[("underlay", ubyid[i])][sq] += 1
        # A revision whose maps are the cache's binary files (osrs1:
        # maps/<rev>/l<x>_<z>.map locs, m<x>_<z>.map terrain).
        for path in glob.glob(os.path.join(tr.content, "maps", tr.rev, "[lm]*_*.map")):
            m = re.search(r"([lm])(\d+)_(\d+)\.map$", path)
            sq = (int(m.group(2)), int(m.group(3)))
            with open(path, "rb") as f:
                data = f.read()
            if m.group(1) == "l":
                for lid in binary_locs(data):
                    if lid in lbyid:
                        self.place[("loc", lbyid[lid])][sq] += 1
            else:
                for kind, fid in binary_floors(data):
                    byid = obyid if kind == "o" else ubyid
                    if fid in byid:
                        self.place[("overlay" if kind == "o" else "underlay", byid[fid])][sq] += 1
        mebyid = tr.byid.get("mapelement", {})
        for path in glob.glob(os.path.join(tr.content, "worldmap", "areas", tr.rev, "*.wmc")):
            with open(path, encoding="utf-8", errors="replace") as f:
                for line in f:
                    m = re.match(r"^icon\d+=(\d+),(\d+),", line)
                    if m and int(m.group(1)) in mebyid:
                        c = int(m.group(2))
                        sq = (((c >> 14) & 0x3FFF) >> 6, (c & 0x3FFF) >> 6)
                        self.place[("mapelement", mebyid[int(m.group(1))])][sq] += 1
        for rel in tr.spawns:
            folder = server_folder(rel, tr.rev)
            sect = None
            with open(os.path.join(tr.content, rel), encoding="utf-8", errors="replace") as f:
                for line in f:
                    s = line.strip()
                    if s.startswith("===="):
                        sect = {"==== NPC ====": "npc", "==== OBJ ====": "obj"}.get(s)
                        continue
                    if not sect or not s or s.startswith(("//", "-")):
                        continue
                    p = s.split()
                    if len(p) >= 3 and p[1].isdigit() and p[2].isdigit():
                        self.place[(sect, p[0])][(int(p[1]) >> 6, int(p[2]) >> 6)] += 1
                        self.spawned[(sect, p[0])][folder] += 1

    # -- folders through chains ----------------------------------------------

    def anchor(self, node):
        """The folder a user node has of its own, or None."""
        if node[0] == "rs2":
            return server_folder(node[1], self.tree.rev)
        if node[0] == "rec":
            return self.tree.home_folder(node[1], node[2])
        return None

    def solve(self):
        """folders[node]: the folders an unanchored node's users reach (a
        frozenset, or MANY_SET when more than MANY)."""
        uses = collections.defaultdict(set)
        for used, us in self.users.items():
            for u in us:
                uses[u].add(used)
        F = {}
        queue = collections.deque()
        for node in list(uses):
            a = self.anchor(node)
            if a is not None:
                F[node] = frozenset([a])
                queue.append(node)
        while queue:
            x = queue.popleft()
            fx = F[x]
            for y in uses.get(x, ()):
                if self.anchor(y) is not None:
                    continue
                fy = F.get(y, frozenset())
                if fy is MANY_SET or fx <= fy:
                    continue
                new = fy | fx
                if fx is MANY_SET or len(new) > MANY:
                    new = MANY_SET
                F[y] = new
                queue.append(y)
        self.F = F

    def folders_of(self, node):
        a = self.anchor(node)
        if a is not None:
            return frozenset([a])
        return self.F.get(node, frozenset())


MANY_SET = frozenset(["*many*"])


# ---------------------------------------------------------------- rules ---

def bfs_folders(g, start, exclude, limit=4000):
    """The folders `start`'s users reach through unanchored nodes, never
    through `exclude` (a held-out record: its own home must not come back to it
    round a cycle). None when the walk is too wide to say."""
    seen, out = {start, exclude}, set()
    q = collections.deque([start])
    while q:
        x = q.popleft()
        for u in g.users.get(x, ()):
            if u in seen:
                continue
            seen.add(u)
            a = g.anchor(u)
            if a is not None:
                out.add(a)
                if len(out) > MANY:
                    return MANY_SET
                continue
            q.append(u)
            if len(seen) > limit:
                return MANY_SET
    return frozenset(out)


def user_summary(g, t, n, own_out=None):
    """(direct folders Counter, chain folders Counter, unresolved users, kinds Counter,
    ambiguous count, users list)."""
    node = ("rec", t, n)
    direct, chain = collections.Counter(), collections.Counter()
    unresolved, kinds, amb = [], collections.Counter(), 0
    users = g.users.get(node, {})
    for u, kind in users.items():
        kinds[u[0]] += 1
        if (u, node) in g.ambiguous:
            amb += 1
        a = g.anchor(u)
        if a is not None:
            direct[a] += 1
            continue
        fs = bfs_folders(g, u, node) if own_out else g.F.get(u, frozenset())
        if not fs:
            unresolved.append(u)
        for f in fs:
            chain[f] += 1
    return direct, chain, unresolved, kinds, amb, users


def follow_target(tree, t, n):
    """The record an obj form or a varbit stands for: (type, name, rule)."""
    k = tree.keys(t, n)
    if t == "obj":
        for tmpl, link, rule in (("certtemplate", "certlink", "cert_of"),
                                 ("placeholdertemplate", "placeholderlink", "placeholder_of"),
                                 ("boughttemplate", "boughtlink", "bought_of")):
            if k.get(tmpl) and k.get(link) and ("obj", k[link][0]) in tree.blocks:
                return "obj", k[link][0], rule
    if t == "varbit" and k.get("basevar") and ("varp", k["basevar"][0]) in tree.blocks:
        return "varp", k["basevar"][0], "varbit_of_varp"
    if t == "dbrow" and k.get("table") and ("dbtable", k["table"][0]) in tree.blocks:
        return "dbtable", k["table"][0], "dbrow_of_table"
    return None


def rig_of(tree, n):
    """A seq's frame group (its first frame's archive group: the skeleton
    the animation moves): seqs of one rig animate one model family."""
    fr = tree.keys("seq", n).get("frame")
    if not fr:
        return None
    x = fr[0].split(",")[0]
    return int(x) >> 16 if x.isdigit() else None


class Planner:
    def __init__(self, tree, g, lc, fmap, squares):
        self.tree, self.g, self.lc, self.fmap, self.squares = tree, g, lc, fmap, squares
        # dbtable -> Counter(folder) of its homed rows
        self.table_rows = collections.defaultdict(collections.Counter)
        self.rows_of = {}
        self.rig_seqs = {}
        self.prefix = collections.defaultdict(collections.Counter)
        self.prefix_files = {}
        for (t, n) in tree.homes:
            f = tree.home_folder(t, n)
            if f and not nameless(t, n):
                rel = sorted(tree.homes[(t, n)])[0][len(tree.root) + len(f) + 1:]
                for p in orec.name_prefixes(n):
                    self.prefix[(t, p)][f] += 1
                    self.prefix_files.setdefault((t, p, f), collections.Counter())[rel] += 1
        self.rig = collections.defaultdict(collections.Counter)
        for (t, n) in tree.blocks:
            if t == "dbrow" and tree.homes.get((t, n)):
                tb = (tree.keys(t, n).get("table") or [""])[0]
                self.table_rows[tb][tree.home_folder(t, n)] += 1
                self.rows_of.setdefault(tb, []).append((t, n))
            if t == "seq" and tree.homes.get((t, n)):
                r = rig_of(tree, n)
                if r is not None:
                    self.rig[r][tree.home_folder(t, n)] += 1
                    self.rig_seqs.setdefault(r, []).append(n)

    def names_folders(self, t, n, held_out=None):
        """Counter(folder) of the homed records this record's own values name
        (params left out: a building block, not a topic)."""
        node = ("rec", t, n)
        c = collections.Counter()
        for ut, un in self.g.uses.get(node, ()):
            if ut == "param" or (node, ("rec", ut, un)) in self.g.ambiguous:
                continue
            f = self.tree.home_folder(ut, un)
            if f:
                c[f] += 1
        return c

    def lostcity(self, t, n):
        if not self.lc:
            return None
        lt = orec.LOSTCITY_TYPES.get(t, t)
        homes = [h for h in self.lc["homes"][lt].get(n, ()) if h[0].split("/")[0] not in orec.LC_ASPECT]
        if not homes or len({h[0] for h in homes}) != 1:
            return None
        return orec.home(self.fmap.get(homes[0][0], homes[0][0])), homes[0]

    def candidates(self, t, n, held_out=None):
        """{rule: folder or ("=", type, name)} for one record. held_out: the
        record's own folder, for the accuracy check (its own contribution out)."""
        out = {}
        tree, g = self.tree, self.g
        direct, chain, unresolved, kinds, amb, users = user_summary(g, t, n, held_out)
        if users and not unresolved and not amb:
            allf = set(direct) | set(chain)
            if len(allf) == 1 and "*many*" not in allf and "(root)" not in allf:
                f = allf.pop()
                out["users_one_folder" if not chain else "users_one_folder_chain"] = f
        ft = follow_target(tree, t, n)
        if ft:
            tt, tn, rule = ft
            if rule in ("cert_of", "placeholder_of", "bought_of"):
                out[rule] = ("=", tt, tn)
            elif rule == "varbit_of_varp" and not users:
                out[rule] = ("=", tt, tn)
            elif rule == "dbrow_of_table" and not users:
                rows = self.table_rows.get(tn, collections.Counter()).copy()
                if held_out:
                    rows[held_out] -= 1
                    rows = +rows
                if len(rows) == 1:
                    out["dbrow_table_rows"] = next(iter(rows))
        lcn = self.lostcity(t, n)
        if lcn:
            out["lostcity_name"] = lcn[0]
        sp = g.spawned.get((t, n))
        if sp and len(sp) == 1:
            out["spawn_folder"] = next(iter(sp))
        if not nameless(t, n):
            for p in orec.name_prefixes(n):
                c = self.prefix.get((t, p))
                if not c:
                    continue
                if held_out:
                    c = c.copy()
                    c[held_out] -= 1
                    c = +c
                total = sum(c.values())
                if total < PREFIX_MIN:
                    continue
                f, top = c.most_common(1)[0]
                if top >= PREFIX_PURITY * total:
                    out["name_prefix"] = f
                    self.last_prefix = p
                break
        nf = self.names_folders(t, n, held_out)
        if len(nf) == 1:
            out["names_one_folder"] = next(iter(nf))
        if t == "seq":
            r = rig_of(tree, n)
            c = self.rig.get(r)
            if c:
                if held_out:
                    c = c.copy()
                    c[held_out] -= 1
                    c = +c
                if len(c) == 1 and sum(c.values()) >= 2:
                    out["rig_one_folder"] = next(iter(c))
        if getattr(self, "display", None) is not None and t in ("npc", "loc", "obj"):
            k = orec.lc_key(t, tree.keys(t, n))
            c = collections.Counter(f for on, f in self.display.get((t, k), ()) if on != n) if k else None
            if c and len(c) == 1:
                out["other_rev_display"] = next(iter(c))
        pl = g.place.get((t, n))
        if pl and t != "loc":
            # A loc's placement is a hint for the classifier, never a rule.
            areas = {self.squares[s][0] for s in pl if s in self.squares}
            if len(areas) == 1 and all(s in self.squares for s in pl):
                out["placed_one_area"] = areas.pop()
        if t == "spotanim":
            a = (tree.keys(t, n).get("anim") or [""])[0]
            if ("seq", a) in tree.blocks:
                out["spotanim_of_seq"] = ("=", "seq", a)
        return out


PREFIX_MIN = 10
PREFIX_PURITY = 0.95
RULE_ORDER = ["cert_of", "placeholder_of", "bought_of", "users_one_folder", "lostcity_name",
              "users_one_folder_chain", "other_rev_display", "spotanim_of_seq", "rig_one_folder", "varbit_of_varp",
              "dbrow_table_rows", "name_prefix", "names_one_folder", "placed_one_area", "spawn_folder"]
ALWAYS = {"cert_of", "placeholder_of", "bought_of", "varbit_of_varp"}   # certain by construction


# ---------------------------------------------------------------- build ---

def lostcity_table(tree, g, t, n):
    """LostCity's filing of the small table types it has, as a PROPOSAL
    (rule, folder, file) for the owner: every floor a map paints in
    scripts/floors/{overlay,underlay}.flo (an unpainted one stays in its
    `_unpack`), every identity kit in scripts/player/configs/{man,woman}.idk by
    the body part (0-6 man, 7-13 woman). Our homes need configs/."""
    if t in ("overlay", "underlay") and g.place.get((t, n)):
        return "lostcity_floors", "floors", "configs/%s.%s" % (t, t)
    if t == "idk":
        bp = (tree.keys(t, n).get("bodypart") or ["0"])[0]
        part = int(bp) if bp.lstrip("-").isdigit() else 0
        return "lostcity_idk", "player", "configs/%s.idk" % ("woman" if part >= 7 else "man")
    return None


def load_resolved(path):
    out = {}
    with open(path, encoding="utf-8") as f:
        next(f)
        for line in f:
            t, i, n, h, src = line.rstrip("\n").split("\t")
            out[(t, n)] = (i, h, src)
    return out


def read_fmap(path):
    out = {}
    if path and os.path.isfile(path):
        with open(path, encoding="utf-8") as f:
            next(f)
            for line in f:
                p = line.rstrip("\n").split("\t")
                if len(p) >= 2:
                    out[p[0]] = p[1]
    return out


def read_squares(path):
    sq = {}
    if path and os.path.isfile(path):
        with open(path, encoding="utf-8") as f:
            for line in f:
                p = line.rstrip("\n").split("\t")
                if len(p) < 5 or not p[0].isdigit() or p[4] not in ("high", "medium") or p[3] in ("none", ""):
                    continue
                sq[(int(p[0]), int(p[1]))] = (orec.square_folder(p[3]), p[4])
    return sq


def short(node, g):
    if node[0] == "rec":
        f = g.anchor(node)
        return "%s %s%s" % (node[1], node[2], ("@" + f) if f else "")
    if node[0] == "rs2":
        return "rs2 %s" % node[1].split("/", 3)[3]
    fs = g.F.get(node, frozenset())
    via = ">" + ("many" if fs is MANY_SET else ",".join(sorted(fs)[:3])) if fs else ""
    return "%s %s%s" % (node[0], node[1], via)


def evidence(tree, g, plan, squares, t, n, held_out=None):
    """The descriptor of one record: what it is and every kind of evidence."""
    k = tree.keys(t, n)
    d = {"t": t, "id": tree.ids.get(t, {}).get(n, ""), "n": n}
    text = (k.get("name") or [""])[0]
    if text and text != "null":
        d["text"] = text
    desc = (k.get("desc") or [""])[0]
    if desc and desc != "null":
        d["desc"] = desc[:120]
    ops = [v for kk in sorted(k) if re.match(r"^i?op\d$", kk) for v in k[kk] if v.lower() != "hidden"]
    if ops:
        d["ops"] = ops[:6]
    for kk in ("category", "members", "wearpos", "shape", "width", "length", "cost", "size", "table", "basevar",
               "inputtype", "outputtype", "type", "default", "scope", "bodypart", "colour", "texture",
               "sprite", "certlink", "placeholderlink", "boughtlink", "anim", "model"):
        if k.get(kk) and t not in ("seq",):
            d[kk] = k[kk][0][:60]
    if t == "enum":
        vals = k.get("val", [])
        d["vals"] = len(vals)
        if vals:
            d["sample"] = vals[:4]
    if t == "struct":
        d["params"] = [v[:60] for v in k.get("param", [])[:5]]
    if t == "dbrow":
        d["data"] = [v[:60] for v in k.get("data", [])[:3]]
    if t == "inv":
        st = k.get("stock", [])
        if st:
            d["stock"] = st[:4]
    if t == "seq":
        fr = k.get("frame", [])
        if fr:
            d["frames"] = len(fr)
            d["framegroup"] = fr[0].split(",")[0]
    direct, chain, unresolved, kinds, amb, users = user_summary(g, t, n, held_out)
    if users:
        ranked = sorted(users, key=lambda u: (g.anchor(u) is None, u))
        d["used_by"] = [short(u, g) for u in ranked[:6]]
        d["users"] = len(users)
        uf = direct + chain
        if uf:
            d["user_folders"] = ["%s %d" % kv for kv in uf.most_common(5)]
        if unresolved:
            d["users_unplaced"] = len(unresolved)
    out_refs = collections.Counter()
    node = ("rec", t, n)
    for kind_t, kind_n in g.uses.get(node, ()):
        f = tree.home_folder(kind_t, kind_n)
        if f:
            out_refs[f] += 1
    if out_refs:
        d["names_records_of"] = ["%s %d" % kv for kv in out_refs.most_common(4)]
    ft = follow_target(tree, t, n)
    if ft:
        f = tree.home_folder(ft[0], ft[1])
        d["stands_for" if t == "obj" else ("base" if t == "varbit" else "of_table")] = \
            "%s %s%s" % (ft[0], ft[1], ("@" + f) if f else " (no home yet)")
    pl = g.place.get((t, n))
    if pl:
        d["placed"] = ["%d_%d:%d%s" % (s[0], s[1], c, ("@%s(%s)" % squares[s]) if s in squares else "")
                       for s, c in pl.most_common(5)]
        d["squares"] = len(pl)
        areas = collections.Counter(squares[s][0] for s in pl if s in squares)
        if areas:
            d["placed_areas"] = ["%s %d" % kv for kv in areas.most_common(4)]
    sp = g.spawned.get((t, n))
    if sp:
        d["spawn_files"] = ["%s %d" % kv for kv in sp.most_common(3)]
    lcn = plan.lostcity(t, n)
    if lcn:
        d["lostcity"] = "%s/%s -> %s" % (lcn[1][0], lcn[1][1], lcn[0])
    near = neighbours(tree, t, n, held_out)
    if near:
        d["near"] = near
    fam = plan_family(tree, t, n, held_out)
    if fam:
        d["family"] = fam
    return d


_NB = {}


def neighbours(tree, t, n, held_out=None):
    """The homes of the nearest records by id (same type) that have one."""
    if t not in _NB:
        ids = sorted((i, nm) for nm, i in tree.ids.get(t, {}).items())
        _NB[t] = ids
    ids = _NB[t]
    i = tree.ids.get(t, {}).get(n)
    if i is None:
        return []
    import bisect
    pos = bisect.bisect_left(ids, (i, ""))
    out = []
    for step in (-1, 1):
        j, got = pos + step if step > 0 else pos - 1, 0
        if step > 0 and j < len(ids) and ids[j][0] == i:
            j += 1
        while 0 <= j < len(ids) and got < 2 and abs(ids[j][0] - i) <= 50:
            f = tree.home_folder(t, ids[j][1])
            if f:
                out.append("%+d %s@%s" % (ids[j][0] - i, ids[j][1], f))
                got += 1
            j += step
    return out


_FAM = {}


def plan_family(tree, t, n, held_out=None):
    if not _FAM:
        for (tt, nm), h in tree.homes.items():
            _FAM.setdefault((tt, orec.stem_of(nm)), collections.Counter())[tree.home_folder(tt, nm)] += 1
    s = orec.stem_of(n)
    if nameless(t, n):
        return None
    c = _FAM.get((t, s))
    if not c:
        return None
    if held_out:
        c = c.copy()
        c[held_out] -= 1
        c = +c
    return "%s: %s" % (s, ", ".join("%s %d" % kv for kv in c.most_common(3))) if c else None


def rule_file(tree, g, plan, rule, folder, t, n):
    """The file a ruled record goes to in its folder: beside the records
    that decided it (their file, or its stem with this type's extension: an
    npc's seq goes to <npc file stem>.seq), else the folder's own file."""
    node = ("rec", t, n)
    src = []
    if rule.startswith("users_one_folder"):
        src = [u for u in g.users.get(node, ()) if u[0] == "rec"]
    elif rule == "names_one_folder":
        src = [("rec",) + x for x in g.uses.get(node, ()) if x[0] != "param"]
    elif rule == "rig_one_folder":
        r = rig_of(tree, n)
        src = [("rec", "seq", m) for m in plan.rig_seqs.get(r, ())]
    elif rule == "dbrow_table_rows":
        tb = (tree.keys(t, n).get("table") or [""])[0]
        src = [("rec", "dbrow", m) for (tt, m) in plan.rows_of.get(tb, ())]
    files = collections.Counter()
    if rule == "name_prefix":
        for p in orec.name_prefixes(n):
            c = plan.prefix_files.get((t, p, folder))
            if c:
                return c.most_common(1)[0][0]
    for u in src:
        for h in tree.homes.get((u[1], u[2]), ()):
            if server_folder(h, tree.rev) != folder:
                continue
            rel = h[len(tree.root) + len(folder) + 1:]
            files[rel if u[1] == t else rel[:-len(u[1])] + t] += 1
    if files:
        return files.most_common(1)[0][0]
    return default_file(tree, folder, t)


def default_file(tree, folder, t, cache={}):
    """The folder's own file of the type: configs/<leaf>.<type> (an existing
    one spelt with the folder's prefix, `configs/quest_x.varbit`, when the
    folder has that instead). Never the folder's biggest file of another topic."""
    if not cache:
        for (tt, nm), hs in tree.homes.items():
            for h in hs:
                f = server_folder(h, tree.rev)
                rel = h[len(tree.root) + len(f) + 1:] if f != "(root)" else h[len(tree.root):]
                cache.setdefault((f, tt), collections.Counter())[rel] += 1
    full = folder.split("/")[-1]
    leaf = re.sub(r"^(area|quest|game|minigame|skill|boss|interface)_", "", full) or folder
    have = cache.get((folder, t), {})
    for stem in (leaf, full):
        if "configs/%s.%s" % (stem, t) in have:
            return "configs/%s.%s" % (stem, t)
    return "configs/%s.%s" % (leaf, t)


def build(args):
    print("organize_unpack: reading the tree ...", flush=True)
    tree = Tree(args.content, args.rev)
    res = load_resolved(args.resolved)
    # The target: every record the organized tree leaves in the dump. That is
    # resolved.tsv's `_unpack` set plus the records it gave a fallback home
    # for absent fields that `cachepack organize --missed=effective` kept in
    # the dump (their block says what the dump says).
    target = sorted(k for k in tree.dumped if not tree.homes.get(k))
    tree.virtual = set()
    namesake = {}
    if args.namesake:
        # Another revision's resolved table: a record of the same type and
        # REAL name takes that home's folder and file under this revision's
        # tree. (A `<type>_<id>` name is no name: ids are not stable across
        # revisions; osrs1's npc 6 is a Woman, osrs243's an aberrant spectre.)
        other = load_resolved(args.namesake)
        oroot = "server/scripts/%s/" % args.namesake_rev
        for k in target:
            v = other.get(k)
            if v and not nameless(*k) and v[1].startswith(oroot):
                namesake[k] = tree.root + v[1][len(oroot):]
        for k, path in namesake.items():
            tree.homes[k].add(path)
            tree.virtual.add(k)
        target = [k for k in target if k not in namesake]
    in_res = sum(1 for k in target if k in res and res[k][1] == UNPACK)
    kept = collections.Counter("%s %s" % (k[0], res[k][2]) for k in target if k in res and res[k][1] != UNPACK)
    g = Graph(tree)
    g.load_types()
    g.load_clientscripts()
    print("organize_unpack: records ...", flush=True)
    g.load_records()
    print("organize_unpack: scripts and clientscripts ...", flush=True)
    g.load_scripts()
    g.load_interfaces()
    print("organize_unpack: placement ...", flush=True)
    g.load_placement()
    g.uses = collections.defaultdict(set)
    for used, us in g.users.items():
        if used[0] == "rec":
            for u in us:
                if u[0] == "rec":
                    g.uses[u].add((used[1], used[2]))
    print("organize_unpack: folders through chains ...", flush=True)
    g.solve()
    lc = orec.lostcity_load(args.lostcity) if args.lostcity else None
    fmap = read_fmap(args.folder_map)
    squares = read_squares(args.squares)
    plan = Planner(tree, g, lc, fmap, squares)
    plan.display = None
    if args.namesake:
        # The other revision's records by what they show (display name, size or
        # wear slot, ops: LostCity's matching key): a record with no name of
        # its own matches the other revision's records that show the same.
        print("organize_unpack: the other revision's records ...", flush=True)
        ot = Tree(args.content, args.namesake_rev)
        plan.display = collections.defaultdict(list)
        for (t, n), hs in ot.homes.items():
            if t in ("npc", "loc", "obj"):
                k = orec.lc_key(t, ot.keys(t, n))
                f = ot.home_folder(t, n)
                if k and f:
                    plan.display[(t, k)].append((n, f))
    os.makedirs(args.out, exist_ok=True)
    report = []
    report.append("TARGET: %d records the organized tree leaves in _unpack: %d resolved there (%s), and %s"
                  % (len(target), in_res, args.resolved, ", ".join("%s %d" % kv for kv in sorted(kept.items()))))
    report.append("  records whose tree home is _explicit/ (not used as a folder here): %d"
                  % sum(1 for k, h in tree.homes.items() if any("/_explicit/" in x for x in h)))

    # ---- held-out accuracy of each rule on records that have a home -----
    acc = collections.defaultdict(lambda: [0, 0])
    homed = sorted(k for k in tree.homes if tree.home_folder(*k))
    for t, n in homed:
        own = tree.home_folder(t, n)
        cands = plan.candidates(t, n, held_out=own)
        for rule, v in cands.items():
            if isinstance(v, tuple):
                f = tree.home_folder(v[1], v[2])
                if f is None:
                    continue
            else:
                f = v
            acc[(rule, t)][0] += 1
            acc[(rule, t)][1] += orec.home(f) == orec.home(own)
    trusted = collections.defaultdict(set)
    report.append("")
    report.append("HELD-OUT ACCURACY (records that have a home; the record's own contribution out)")
    report.append("%-24s %-10s %8s %8s %7s" % ("rule", "type", "covered", "correct", "pct"))
    for (rule, t), (cov, ok) in sorted(acc.items()):
        report.append("%-24s %-10s %8d %8d %6.1f%%" % (rule, t, cov, ok, 100.0 * ok / cov))
        if cov >= TRUST_MIN and ok >= TRUST_PCT * cov:
            trusted[t].add(rule)
    # The links, whatever else the record has: does the record live with the
    # record it stands for (folder; and the follow rule's exact file)?
    link = collections.defaultdict(lambda: [0, 0, 0])
    for t, n in homed:
        ft = follow_target(tree, t, n)
        if not ft or not tree.homes.get((ft[0], ft[1])):
            continue
        mine = sorted(tree.homes[(t, n)])[0]
        theirs = sorted(tree.homes[(ft[0], ft[1])])[0]
        same_file = theirs if ft[0] == t else theirs[:-len(ft[0])] + t
        c = link[(ft[2], t)]
        c[0] += 1
        c[1] += server_folder(mine, tree.rev) == server_folder(theirs, tree.rev)
        c[2] += mine == same_file
    report.append("LINKS (every homed record with a homed link target): covered, same folder, the rule's file")
    for (rule, t), (cov, okf, okp) in sorted(link.items()):
        report.append("  %-16s %-8s %7d %7d %5.1f%% %7d %5.1f%%" % (rule, t, cov, okf, 100.0 * okf / cov, okp,
                                                              100.0 * okp / cov))
    report.append("TRUSTED (>= %d%% of >= %d): %s" % (TRUST_PCT * 100, TRUST_MIN,
                                                     "; ".join("%s: %s" % (t, ", ".join(sorted(r)))
                                                               for t, r in sorted(trusted.items()))))

    # ---- every target record -------------------------------------------
    ev_kinds = collections.defaultdict(collections.Counter)
    decision, descs_by = {}, {}
    with open(os.path.join(args.out, "evidence.jsonl"), "w", encoding="utf-8") as ef:
        for t, n in target:
            d = evidence(tree, g, plan, squares, t, n)
            ef.write(json.dumps(d, separators=(",", ":")) + "\n")
            kinds = set("user_" + u[0] for u in g.users.get(("rec", t, n), {}))
            if d.get("placed") or d.get("spawn_files"):
                kinds.add("placement")
            if d.get("lostcity"):
                kinds.add("lostcity")
            if d.get("base") or d.get("stands_for") or d.get("of_table"):
                kinds.add("link")
            if d.get("names_records_of"):
                kinds.add("names_homed_records")
            named = not nameless(t, n)
            for kk in kinds:
                ev_kinds[t][kk] += 1
            ev_kinds[t]["any" if kinds else "none"] += 1
            ev_kinds[t]["named"] += named
            prop = lostcity_table(tree, g, t, n)
            if prop:
                decision[(t, n)] = ("proposal",) + prop
                continue
            cands = plan.candidates(t, n)
            chosen = None
            for rule in RULE_ORDER:
                if rule in cands and (rule in ALWAYS or rule in trusted[t]):
                    chosen = (rule, cands[rule])
                    break
            if chosen:
                decision[(t, n)] = ("rule",) + chosen
                continue
            users = bool(g.users.get(("rec", t, n))) or bool(d.get("placed")) or bool(d.get("spawn_files"))
            if not named and not users:
                decision[(t, n)] = ("remainder", "names homed records" if d.get("names_records_of") else "nothing")
            else:
                decision[(t, n)] = ("batch",)
            descs_by[(t, n)] = d

    def final(key, depth=0):
        """placed | batch | remainder: where a record ends once its rule's
        target is resolved (a follow takes its target's fate)."""
        if key not in decision:
            return "placed" if tree.homes.get(key) else "remainder"
        dc = decision[key]
        if dc[0] != "rule":
            return dc[0]
        if isinstance(dc[2], tuple) and depth < 8:
            return final((dc[2][1], dc[2][2]), depth + 1)
        return "placed"

    filed = collections.defaultdict(collections.Counter)
    rows, descs, remainder, props = [], [], [], []
    for (t, n), dc in sorted(decision.items()):
        if dc[0] == "rule":
            rule, v = dc[1], dc[2]
            if isinstance(v, tuple):
                rows.append((t, tree.ids.get(t, {}).get(n, "-"), n, rule, "=%s:%s" % (v[1], v[2]), "="))
                fate = final((t, n))
                filed[t]["%s->%s" % (rule, fate)] += 1
                if fate == "remainder":
                    remainder.append((t, n, "follows %s:%s, which has nothing" % (v[1], v[2])))
            else:
                f = orec.home(v)
                rows.append((t, tree.ids.get(t, {}).get(n, "-"), n, rule, f, rule_file(tree, g, plan, rule, f, t, n)))
                filed[t][rule] += 1
        elif dc[0] == "proposal":
            props.append((t, tree.ids.get(t, {}).get(n, "-"), n, dc[1], dc[2], dc[3]))
            filed[t]["proposed:" + dc[1]] += 1
        elif dc[0] == "batch":
            descs.append(descs_by[(t, n)])
            filed[t]["batch"] += 1
        else:
            filed[t]["remainder:" + dc[1]] += 1
            remainder.append((t, n, dc[1]))
            if dc[1] != "nothing":
                # no name and no user, but its values name homed records: a
                # classifier can use that, so it is batched too
                descs.append(descs_by[(t, n)])
    for (t, n), path in sorted(namesake.items()):
        folder = server_folder(path, tree.rev)
        rows.append((t, tree.ids.get(t, {}).get(n, "-"), n, "%s_namesake" % args.namesake_rev, folder,
                     path[len(tree.root) + len(folder) + 1:]))
        filed[t]["%s_namesake" % args.namesake_rev] += 1
    # A cert/placeholder form the mapping sent to `stay` and a fallback homed in
    # a file of its own: it follows its item (the resolver applies this only
    # where nothing else gives it a home).
    for (t, n), (i, h, src) in sorted(res.items()):
        if src.startswith("fallback") and (t, n) in tree.blocks:
            ft = follow_target(tree, t, n)
            if ft and ft[2] in ("cert_of", "placeholder_of", "bought_of"):
                rows.append((t, i, n, ft[2], "=%s:%s" % (ft[0], ft[1]), "="))
                filed[t]["fallback_form_follows"] += 1
    with open(os.path.join(args.out, "rules_unpack.tsv"), "w", encoding="utf-8", newline="\n") as f:
        f.write("type\tid\tname\trule\thome_folder\thome_file\n")
        for r in rows:
            f.write("\t".join(str(x) for x in r) + "\n")
    with open(os.path.join(args.out, "rules_tables_proposed.tsv"), "w", encoding="utf-8", newline="\n") as f:
        f.write("type\tid\tname\trule\thome_folder\thome_file\n")
        for r in props:
            f.write("\t".join(str(x) for x in r) + "\n")
    # The owner (2026-12-15): "For empty or unused, put them in an empty.X or
    # unused.X". `=unused` resolves through the mapping's unused_home.tsv.
    with open(os.path.join(args.out, "rules_unused.tsv"), "w", encoding="utf-8", newline="\n") as f:
        f.write("type\tid\tname\trule\thome_folder\thome_file\n")
        for t, n, why in remainder:
            if why == "nothing":
                rule = "unused_no_evidence" if tree.keys(t, n) else "empty_no_evidence"
                f.write("%s\t%s\t%s\t%s\t=unused\t=\n" % (t, tree.ids.get(t, {}).get(n, "-"), n, rule))
                filed[t][rule] += 1
    with open(os.path.join(args.out, "remainder.tsv"), "w", encoding="utf-8", newline="\n") as f:
        f.write("type\tid\tname\twhy\tblock\n")
        for t, n, why in remainder:
            k = tree.keys(t, n)
            blk = "; ".join("%s=%s" % (kk, ",".join(v)[:40]) for kk, v in k.items())[:300]
            f.write("%s\t%s\t%s\t%s\t%s\n" % (t, tree.ids.get(t, {}).get(n, "-"), n, why, blk or "(every key default)"))

    report.append("")
    report.append("EVIDENCE per type (records of the _unpack set that have each kind)")
    for t in sorted(ev_kinds):
        c = ev_kinds[t]
        report.append("  %-10s %6d: %s" % (t, c["any"] + c["none"], ", ".join(
            "%s %d" % kv for kv in sorted(c.items()) if kv[0] not in ("any", "none"))
            + "; with any %d, none %d" % (c["any"], c["none"])))
    report.append("")
    report.append("PLACED per type (a follow rule `x->fate`: its target is homed or ruled (placed), batched, or left)")
    tot = collections.Counter()
    for t in sorted(filed):
        report.append("  %-10s %s" % (t, ", ".join("%s %d" % kv for kv in sorted(filed[t].items()))))
        for kk, v in filed[t].items():
            tot[kk] += v
    report.append("  TOTAL %s" % ", ".join("%s %d" % kv for kv in sorted(tot.items())))

    if args.batches:
        report += write_batches(args, tree, g, plan, squares, res, descs)
    with open(os.path.join(args.out, "report.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(report) + "\n")
    print("\n".join(report))
    return 0


def write_batches(args, tree, g, plan, squares, res, descs):
    """Batches of ~BATCH lines from args.first_batch: same type together,
    whole name families, adjacent ids; HOLDOUT_PER_BATCH homed records mixed in
    (their homes in --key, outside the agents' folder)."""
    def bkey(d):
        named = not nameless(d["t"], d["n"])
        return (d["t"], not named, orec.stem_of(d["n"]) if named else "", d["id"] if isinstance(d["id"], int) else 0)
    descs = sorted(descs, key=bkey)
    groups = collections.OrderedDict()
    for d in descs:
        named = not nameless(d["t"], d["n"])
        groups.setdefault((d["t"], orec.stem_of(d["n"]) if named else "#"), []).append(d)
    batches, cur = [], []
    for (t, stem), recs in groups.items():
        if cur and (cur[-1]["t"] != t or len(cur) + len(recs) > BATCH):
            # a family that does not fit starts a new batch; small families
            # of one type share one
            if cur[-1]["t"] != t or len(recs) <= BATCH:
                batches.append(cur)
                cur = []
        while len(recs) > BATCH:
            take = BATCH - len(cur)
            cur += recs[:take]
            batches.append(cur)
            cur, recs = [], recs[take:]
        cur += recs
    if cur:
        batches.append(cur)
    # The held-out pool: homed records of the batches' types.
    types = {d["t"] for d in descs}
    pool = []
    for (t, n), hs in sorted(tree.homes.items()):
        # (a record with no cache id is a server-only record: its empty id
        # would mark it as held out)
        if t in types and len({server_folder(h, tree.rev) for h in hs}) == 1 and tree.home_folder(t, n) \
                and tree.ids.get(t, {}).get(n) is not None:
            pool.append((t, n))
    pool = pool[::5]
    pool.sort(key=lambda tn: (zlib.crc32(("%s:%s" % tn).encode()) % 100000, tn))
    by_type = collections.defaultdict(list)
    for tn in pool:
        by_type[tn[0]].append(tn)
    key_rows, used = [], set()
    nb = args.first_batch
    os.makedirs(args.batches, exist_ok=True)
    for old in glob.glob(os.path.join(args.batches, "[0-9][0-9][0-9][0-9].jsonl")):
        if int(os.path.basename(old)[:4]) >= nb:
            os.remove(old)
    lines = 0
    for part in batches:
        t = part[0]["t"]
        mixed = list(part)
        for j in range(HOLDOUT_PER_BATCH):
            src = by_type.get(t) or pool
            while src and src[-1] in used:
                src.pop()
            if not src:
                break
            ht, hn = src.pop()
            used.add((ht, hn))
            own = tree.home_folder(ht, hn)
            d = evidence(tree, g, plan, squares, ht, hn, held_out=own)
            mixed.insert((zlib.crc32(hn.encode()) + j * 41) % (len(mixed) + 1), d)
            hp = sorted(tree.homes[(ht, hn)])[0]
            key_rows.append(["%04d" % nb, ht, hn, own, hp[len(tree.root) + len(own) + 1:]])
        with open(os.path.join(args.batches, "%04d.jsonl" % nb), "w", encoding="utf-8", newline="\n") as f:
            for d in mixed:
                f.write(json.dumps(d, separators=(",", ":")) + "\n")
                lines += 1
        nb += 1
    if args.key:
        exist = []
        if os.path.isfile(args.key):
            with open(args.key, encoding="utf-8") as f:
                next(f)
                exist = [l.rstrip("\n").split("\t") for l in f if l.strip()]
        exist = [r for r in exist if int(r[0]) < args.first_batch]
        with open(args.key, "w", encoding="utf-8", newline="\n") as f:
            f.write("batch\ttype\tname\thome_folder\thome_file\n")
            for r in exist + key_rows:
                f.write("\t".join(r) + "\n")
    per = collections.Counter(b[0]["t"] for b in batches)
    return ["", "BATCHES %04d-%04d: %d files, %d lines (%d records + %d held out); batches per type: %s"
            % (args.first_batch, nb - 1, len(batches), lines, len(descs), len(key_rows),
               ", ".join("%s %d" % kv for kv in sorted(per.items())))]


def taxonomy(args):
    """taxonomy.md from a resolved table (the folders as they will be, not as
    an old tree had them): the preface of the previous taxonomy, then one row
    per folder: records by type and its biggest files."""
    root = "server/scripts/%s/" % args.rev
    folders = collections.defaultdict(collections.Counter)
    files = collections.defaultdict(collections.Counter)
    with open(args.resolved, encoding="utf-8") as f:
        next(f)
        for line in f:
            t, _, n, h, src = line.rstrip("\n").split("\t")
            if not h.startswith(root) or "/configs/" not in h[len(root):]:
                continue
            folder, rel = h[len(root):].split("/configs/", 1)
            folders[folder][t] += 1
            files[folder]["configs/" + rel] += 1
    for p in glob.glob(os.path.join(args.mapping, "reconcile", "folders*.tsv")):
        with open(p, encoding="utf-8") as f:
            next(f)
            for line in f:
                r = line.rstrip("\n").split("\t")
                if r and r[0] and (len(r) < 5 or r[4] in ("new", "exists")):
                    folders[r[0]]
    preface = []
    if args.previous and os.path.isfile(args.previous):
        with open(args.previous, encoding="utf-8") as f:
            for line in f:
                if line.startswith("| folder |"):
                    break
                preface.append(line.rstrip("\n"))
    out = preface + ["", "(Rebuilt by tools/organize_unpack.py taxonomy from %s: every folder records go to, "
                         "with the records it will hold.)" % os.path.basename(args.resolved), "",
                     "| folder | what belongs there | records by type | files (records) |", "|---|---|---|---|"]
    for folder in sorted(folders):
        c = folders[folder]
        leaf = folder.split("/")[-1]
        what = re.sub(r"^(area|quest|minigame|game|skill|boss|interface)_", "", leaf).replace("_", " ")
        out.append("| %s | %s | %s | %s |" % (folder, what, ", ".join("%s %d" % kv for kv in c.most_common())
                                              or "(declared)", "; ".join("%s (%d)" % kv for kv in
                                                                         files[folder].most_common(4))))
    with open(args.out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out) + "\n")
    print("organize_unpack: taxonomy: %d folders -> %s" % (len(folders), args.out))
    return 0


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("build")
    p.add_argument("--content", required=True)
    p.add_argument("--resolved", required=True)
    p.add_argument("--out", required=True)
    p.add_argument("--rev", default=REV)
    p.add_argument("--lostcity")
    p.add_argument("--squares")
    p.add_argument("--folder-map")
    p.add_argument("--batches")
    p.add_argument("--first-batch", type=int, default=500)
    p.add_argument("--key")
    p.add_argument("--namesake", help="another revision's resolved.tsv: a record of the same type and name "
                                      "takes that home under this revision")
    p.add_argument("--namesake-rev", default="osrs243")
    p = sub.add_parser("taxonomy", help="taxonomy.md from a resolved table")
    p.add_argument("--resolved", required=True)
    p.add_argument("--mapping", required=True)
    p.add_argument("--out", required=True)
    p.add_argument("--previous", help="the previous taxonomy.md (its preface is kept)")
    p.add_argument("--rev", default=REV)
    args = ap.parse_args(argv)
    return build(args) if args.cmd == "build" else taxonomy(args)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

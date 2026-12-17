#!/usr/bin/env python3
"""Move a content tree to the area-then-world layout (tools/content_layout.py).

    python3 tools/scripts_move.py plan  --content <tree> [--repo <code checkout>] --out <plan dir>
    python3 tools/scripts_move.py apply --content <tree> [--repo <code checkout>] --plan <plan dir>
    python3 tools/scripts_move.py check --content <tree> [--repo <code checkout>]

What goes where (the owner's ruling, 2026-12-15: "The script files should be in
the scripts assets folder organized the same way as the other assets"; "Area,
then world"; "Scripts and records" together):

    server/scripts/<world>/<feature>/{scripts,configs}/<rest>  -> scripts/<feature>/<world>/<rest>
    server/scripts/<world>/<feature>/<rest>                    -> scripts/<feature>/<world>/<rest>
    server/scripts/<world>/replaces/<as above>                 -> the same: the world's file
    server/scripts/<rev>/selftest/{quests,minigames}/...       -> selftest/<rev>/...
    configs/<world>/<a world's own record or notes file>       -> its feature's folder (OWN below)
    scripts/<world>/*.cs2, *.cs2b                              -> clientscripts/<world>/...

`plan` writes nothing but the plan: moves.tsv (every file, old and new path),
lists.tsv (every .packsources line), refs.tsv (every other mention it rewrites,
in the content tree and, with --repo, in the code checkout), hand.tsv (every
mention it can NOT rewrite: a path a program builds from parts), report.txt. It
fails, listing them, when two files would take one path (but JOINS: records of
one feature that stood in two files of one name), when a file has no feature, or
when a list names a file that is not there. `apply` does the plan and
refuses when the tree is no longer the one planned. `check` says what still
speaks of the old places. Planning an already moved tree finds nothing.

A list is rewritten line for line: each path in its line's place, so the spawn
list keeps its load order. The other lists are kept sorted by path, as their
headers say; a note above a path travels with it.
"""

import argparse
import collections
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout as layout  # noqa: E402

KINDS = ("scripts", "configs")
ORDERED = ("spawn.packsources",)
RECORDS = {"loc", "npc", "obj", "seq", "spotanim", "varp", "varbit", "varc", "varn", "vars", "enum", "struct", "param",
           "inv", "dbrow", "dbtable", "idk", "overlay", "underlay", "mapelement", "hitsplat", "healthbar"}

# A world's own features, filed as the taxonomy files a revision's
# (tools/organize_data/taxonomy.md): (world, old path below server/scripts/<world>/)
# -> (feature, subfolder of the world's folder). The longest old path wins.
OWN = {
    ("torirs", "thistle"): ("areas/area_thistlewick", ""),
    ("torirs", "thistle/quest_thistlewick"): ("quests/quest_thistlewick", ""),
    ("torirs", "thistle/thistle_den"): ("quests/quest_thistlewick", ""),
    ("torirs", "halloween2026"): ("seasonal/halloween2026", ""),
    ("torirs_extras", "curses"): ("skill_prayer", "curses"),
    ("torirs_extras", "summoning"): ("skill_summoning", ""),
    ("torirs_extras", "rs2012_qbd"): ("bosses/boss_queen_black_dragon", ""),
    ("torirs_extras", "rs2012_tormented_demons"): ("bosses/boss_tormented_demons", ""),
}
# The record and notes files a world keeps in configs/<world>/: (world, regular
# expression on the path below configs/<world>/, feature, subfolder, new name or None).
OWN_RECORDS = [
    ("torirs", r"thistle\.\w+$", "areas/area_thistlewick", "", None),
    ("torirs", r"halloween2026\.\w+$", "seasonal/halloween2026", "", None),
    ("torirs", r"torirslive\.enum$", "interface_settings_side", "", None),
    ("torirs_extras", r"curses/(.*)$", "skill_prayer", "curses", None),
    ("torirs_extras", r"curses\.\w+$", "skill_prayer", "curses", None),
    ("torirs_extras", r"rs2012_qbd_td/(.*)$", "bosses/boss_queen_black_dragon", "port", None),
    ("torirs_extras", r"rs2012\.\w+$", "bosses/boss_queen_black_dragon", "", None),
    # two notes of one name: the server scripts' keeps it, the records' says which it is
    ("torirs_extras", r"summoning/PROVENANCE\.md$", "skill_summoning", "", "PROVENANCE.records.md"),
    ("torirs_extras", r"summoning/(.*)$", "skill_summoning", "", None),
    ("torirs_extras", r"summoning_cohort_\w+\.\w+$", "skill_summoning", "cohorts", None),
    ("torirs_extras", r"summoning\w*\.\w+$", "skill_summoning", "", None),
]
# Not record files: name tables, index packs and the marker are package tables
# (pack/<world>/), never moved here.
NOT_RECORDS = re.compile(r"(\.names|\.pack|\.memberpack|\.bin|\.order|\.compack|^\.revision)$")
# Files at the top of a world's server scripts: (pattern, feature).
TOP = [
    (r"selftest\w*\.rs2$", "selftest"),
    (r"configs/selftest\.\w+$", "selftest"),
    (r"\w+\.constant$", "general"),
    (r"_explicit/configs/(.*)$", "general"),
]
# Records to take out of a file two features share: (old path, record name, new
# path). The rs2012 port's records are named by number, so these are the ones the
# Tormented Demons alone use, found by following the references: their npcs' and
# scripts' seqs, spotanims, objs and locs, and those records' own (39: 3 npcs,
# 15 seqs, 14 objs, 7 spotanims). One both bosses use, or neither, stays.
TD = "scripts/bosses/boss_tormented_demons/torirs_extras/rs2012_tormented_demons."
REMAP_MARKER = "// rs2012-material-ledger-remapped-v1"
SPLITS = [
    ("configs/torirs_extras/rs2012.npc", r"rs2012_tormented_demon_(magic|melee|ranged)$", TD + "npc"),
    ("configs/torirs_extras/rs2012.spotanim", r"rs2012_td_", TD + "spotanim"),
    ("configs/torirs_extras/rs2012.seq", r"rs2012_seq_(660|1091[7-9]|1092[0-35-9]|1096[15])$", TD + "seq"),
    ("configs/torirs_extras/rs2012.obj",
     r"rs2012_obj_(6746|12158|12159|12160|12163|12176|1447[2-7]|2026[89])$", TD + "obj"),
]
# Two record files of one feature and name, no record in both: the second joins
# the first (old path -> the old path of the file it joins). Any other two
# files for one path are a problem the plan stops on.
JOINS = {
    "configs/torirs_extras/curses.varp": "server/scripts/torirs_extras/curses/configs/curses.varp",
    "configs/torirs_extras/summoning.varp": "server/scripts/torirs_extras/summoning/configs/summoning.varp",
}

TEXT = {"rs2", "constant", "packsources", "pack", "ini", "md", "txt", "tsv", "csv", "py", "mk", "c", "h", "sh", "ps1",
        "bat", "spawn", "json", "cfg", "js", "mjs", "html", "lua", "in", "expect", "mdc", "yml", "yaml", "toml", "map",
        "gitignore", "rsmod", "signed"} | RECORDS
TEXT_NAMES = {"makefile", "Makefile", "GNUmakefile", "Dockerfile", ".gitignore", ".gitattributes"}
# Records of what was: logs, captured states, patches against trees that are gone.
HISTORY = re.compile(r"(^|/)(backup|\.git|\.vs|\.cursor|node_modules|build)/|^tools/perf/results/|\.(log|patch)$"
                     r"|^test/quests/orchestrator/|^tools/(scripts_move|content_layout|test_scripts_move)\.py$"
                     r"|^3rd/sqlite/|^deprecated/|^tools/deprecated/")


class Tree:
    """What is in the tree, and where each old path goes."""

    def __init__(self, content):
        self.content = content
        self.worlds = layout.worlds(content)
        self.files = self._files()
        self.features = collections.defaultdict(set)  # world -> its feature paths, as the old tree spells them
        for f in self.files:
            p = f.split("/")
            if f.startswith("server/scripts/") and len(p) > 4 and p[2] in self.worlds:
                r = p[4:] if p[3] == "replaces" else p[3:]
                for i, x in enumerate(r[:-1]):
                    if x in KINDS and i:
                        self.features[p[2]].add("/".join(r[:i]))
                        break
            got = layout.split(f, self.worlds)
            if got:
                self.features[got[1]].add(got[0])
        self._index()
        # The features as the moved tree spells them are features too: a
        # mention a plan of the moved tree would read (`server/scripts/osrs1/
        # gameframe`, a folder with no scripts/ or configs/ in it; a feature
        # only another world has) is read the same way now, so a second plan
        # finds nothing.
        for f in self.files:
            got = self.new_path(f) if f.startswith(("server/", "configs/")) else None
            got = got and layout.split(got, self.worlds)
            if got:
                self.features[got[1]].add(got[0])
        self._index()

    def _index(self):
        self.any_feature = set().union(*self.features.values()) if self.features else set()
        self.leaf = collections.defaultdict(set)
        for f in self.any_feature:
            self.leaf[f.rsplit("/", 1)[-1]].add(f)

    def _files(self):
        out = []
        for top in ("server", "configs", "scripts", "clientscripts", "pack", "selftest"):
            for dp, dn, fn in os.walk(os.path.join(self.content, top)):
                r = os.path.relpath(dp, self.content).replace(os.sep, "/")
                dn[:] = sorted(d for d in dn if not (r == "server" and d == "pack")
                               and not (r.startswith("server/scripts") and (d == "build" or d.startswith("build_")))
                               and d != layout.UNPACK)
                out += ["%s/%s" % (r, f) for f in sorted(fn)]
        return out

    # -- one path ----------------------------------------------------------
    def server_path(self, world, rel):
        """server/scripts/<world>/<rel> -> its new path, or None (no feature
        can be read from it). `rel` may be a file that does not exist: the
        rule, not the tree, decides."""
        r = rel.split("/")
        if r[0] == "replaces":
            r = r[1:]
        rel = "/".join(r)
        if not rel:
            return None
        if r[0] == layout.UNPACK:
            return "/".join([layout.unpack_dir(world)] + r[1:])
        if r[0] == "selftest" and len(r) > 1:
            return "/".join([layout.EVIDENCE, world] + r[1:])
        for pat, feature in TOP:
            m = re.match(pat, rel)
            if m:
                return layout.home(feature, world, m.group(1) if m.groups() else r[-1])
        best = max((o for w, o in OWN if w == world and (rel + "/").startswith(o + "/")), key=len, default=None)
        if best is not None:
            feature, sub = OWN[(world, best)]
            rest = [x for x in r[best.count("/") + 1:-1] if x not in KINDS] + r[-1:]
            return layout.home(feature, world, "/".join(([sub] if sub else []) + rest))
        for i, x in enumerate(r[:-1]):
            if x in KINDS:
                if not i:
                    return None
                # a scripts/ or configs/ folder further down says nothing the
                # extension does not
                rest = [y for y in r[i + 1:-1] if y not in KINDS] + r[-1:]
                return layout.home("/".join(r[:i]), world, "/".join(rest))
        # a file outside scripts/ and configs/: the feature is the longest
        # folder that is one, else the folder the file is in
        for n in range(len(r) - 1, 0, -1):
            if "/".join(r[:n]) in self.any_feature:
                return layout.home("/".join(r[:n]), world, "/".join(r[n:]))
        return layout.home("/".join(r[:-1]), world, r[-1]) if len(r) > 1 else None

    def config_path(self, world, rel):
        """configs/<world>/<rel> -> its new path, or None (a table, or a file no rule names)."""
        if NOT_RECORDS.search(rel):
            return None
        for w, pat, feature, sub, name in OWN_RECORDS:
            m = re.match(pat, rel) if w == world else None
            if m:
                rest = name or (m.group(1) if m.groups() else rel.split("/")[-1])
                return layout.home(feature, world, "/".join(([sub] if sub else []) + [rest]))
        return None

    def new_path(self, f):
        """The new path of a file of the tree: `f` itself when it stays, "" when
        it goes, None when no rule says."""
        p = f.split("/")
        if f.startswith("server/scripts/") and len(p) > 3 and p[2] in self.worlds:
            rel = "/".join(p[3:])
            if rel == ".revision":
                return ""   # the folder it marks is gone; the lists say what a world builds
            m = re.match(r"_tables/(\w+\.pack)$", rel)
            if m:
                return "pack/%s/%s" % (p[2], m.group(1))
            return self.server_path(p[2], rel)
        if p[0] == "configs" and len(p) > 2:
            if NOT_RECORDS.search("/".join(p[2:])):
                return f
            return self.config_path(p[1], "/".join(p[2:]))
        if p[0] == "scripts" and len(p) > 2 and p[1] in self.worlds:
            return layout.clientscript(p[1], "/".join(p[2:]))
        if p[0] == "server":
            return None
        return f

    # -- a folder ----------------------------------------------------------
    def new_folder(self, world, rel):
        """server/scripts/<world>/<rel> naming a folder -> its new path, or None."""
        rel = rel.strip("/")
        if not rel or rel == "replaces":
            return None
        r = rel.split("/")
        if rel == "selftest":
            return "%s/%s" % (layout.EVIDENCE, world)
        if any(x in KINDS for x in r) or rel in self.any_feature \
                or r[0] in (layout.UNPACK, "selftest", "replaces") or (world, rel) in OWN:
            got = self.server_path(world, rel + "/x")
            return got[:-2] if got else None
        if any(f.startswith(rel + "/") for f in self.any_feature):
            return "%s/%s" % (layout.SCRIPTS, rel)
        return None


# --------------------------------------------------------------------------
# Mentions: paths in prose, comments, lists and literals
# --------------------------------------------------------------------------

SEG = r"(?:[A-Za-z0-9_.+~\-]|<[^<>\n/]{1,40}>|\*)"
TOKEN = re.compile(r"(?:%s+/)+%s*" % (SEG, SEG))
OTHER_TREE = re.compile(r"osrs2\d\d-content/|LostCity[\w-]*/|lostcity/|content/scripts/|2004scape|rsmod/|2009scape", re.I)
PLACEHOLDER = re.compile(r"^(<.*>|\*)$")
# A placeholder that stands for a world or revision: `<rev>`, `<new rev>`,
# `<world>`, `<w>`, `<new>`. `<feature>`, `<p>`, `*` stand for other things.
WORLD_PLACEHOLDER = re.compile(r"^<(?:[^<>]*\b(?:rev|revision|world)\b[^<>]*|w|new)>$")
BUILD_OUT = re.compile(r"^server/scripts/(?:(osrs1)/build|build(?:_(\w+|<[^>]*>|\*))?)(?=/|$)")
DOTS = re.compile(r"[.]+$")
COMMENT_LINE = re.compile(r"^\s*(//|/\*|\*|#|;)")


class Rewriter:
    def __init__(self, tree, moved):
        self.tree = tree
        self.moved = moved          # old file -> new file
        self.worlds = tree.worlds
        self.default = [w for w in ("osrs243",) if w in tree.worlds] + [w for w in tree.worlds if w != "osrs243"]

    def _world_path(self, world, rest):
        """What follows `server/scripts/<world>/`."""
        dir_like = rest.endswith("/") or rest == ""
        bare = rest.rstrip("/")
        if not bare:
            return None
        full = "server/scripts/%s/%s" % (world, bare)
        if full in self.moved:
            return self.moved[full]
        parts = bare.split("/")
        last = parts[-1]
        if not dir_like and ("." in last.strip(".") or any(x in KINDS for x in parts[:-1]) and "*" in last):
            return self.tree.server_path(world, bare)
        got = self.tree.new_folder(world, bare)
        return got and got + ("/" if dir_like else "")

    def token(self, tok, line, own, code):
        """The new spelling of one path-like token, None to leave it, or
        False: an old place this cannot spell (a person looks)."""
        trail = DOTS.search(tok)
        if trail:
            got = self.token(tok[:trail.start()], line, own, code)
            return got + trail.group(0) if got else got
        at = tok.find("server/scripts/")
        head, body = (tok[:at], tok[at:]) if at >= 0 else ("", tok)
        if at > 0 and tok[at - 1] != "/":
            return None
        if OTHER_TREE.search(head):
            return None
        if at >= 0:
            m = BUILD_OUT.match(body)
            if m:
                world = m.group(1) or m.group(2) or self.default[0]
                return head + layout.build_scripts(world) + body[m.end():]
            rest = body[len("server/scripts/"):]
            if not rest:
                return False if code else head + layout.SCRIPTS + "/"
            world, _, after = rest.partition("/")
            if world in self.worlds or PLACEHOLDER.match(world):
                if not after and not code:     # "the osrs243 scripts": no one folder holds them
                    return head + "scripts/<feature>/" + rest
                got = self._world_path(world, after)
                return head + got if got else False
            if "server/scripts/%s/%s" % (self.default[0], rest.rstrip("/")) in self.moved:
                return head + self._world_path(self.default[0], rest)  # a mention older than the worlds' folders
            return False
        if body == "server/scripts" or body.endswith("/server/scripts"):
            return None if code or OTHER_TREE.search(body) else body[:-len("server/scripts")] + layout.SCRIPTS
        parts = body.split("/")
        if parts[0] == "configs" and len(parts) > 2 and body in self.moved:
            return self.moved[body]
        if parts[0] == "scripts" and len(parts) > 1 and (parts[1] in self.worlds or WORLD_PLACEHOLDER.match(parts[1])):
            # `scripts/<world>/...`: the old clientscript folder. Not when a
            # world follows: `scripts/<feature>/<world>` is the new layout.
            if len(parts) > 2 and (parts[2] in self.worlds or WORLD_PLACEHOLDER.match(parts[2])):
                return None
            after = "/".join(parts[2:])
            if len(parts) > 3 and any(x in KINDS for x in parts[3:-1]):
                got = self._world_path(parts[1], after)
                if got:
                    return got
            if len(parts) <= 3:
                return "/".join([layout.CLIENTSCRIPTS] + parts[1:])
            return None
        if parts[0] in self.worlds and len(parts) > 2:
            after = "/".join(parts[1:])
            if after.startswith("selftest/") or self._head(parts[1:]):
                got = self._world_path(parts[0], after)
                return got[len("scripts/"):] if got and got.startswith("scripts/") else got
            return None
        if parts[0] == "selftest" and len(parts) > 2 and parts[1] in ("quests", "minigames"):
            return "%s/%s/%s" % (layout.EVIDENCE, self.default[0], "/".join(parts[1:]))
        if OTHER_TREE.search(line):
            return None
        return self._bare(parts, own)

    def _head(self, parts):
        """The known feature that begins these folders, or None."""
        for n in range(len(parts) - 1, 0, -1):
            if "/".join(parts[:n]) in self.tree.any_feature:
                return "/".join(parts[:n])
        return None

    def _bare(self, parts, own):
        """`quests/quest_x/configs/x.npc`: from a world's folder, no world said.
        Only a file that is there, or a feature's scripts/ or configs/ folder."""
        at = next((i for i, x in enumerate(parts[:-1]) if x in KINDS), None)
        if at is None:
            return None
        rest = "/".join(parts)
        if at == 0 or parts[0] == "..":
            # beside the file that says it
            if own and parts[-1] != "":
                world, dirs = own
                for d in dirs:
                    old = "server/scripts/%s/%s/%s" % (world, d, "/".join(parts[at:]))
                    if self.moved.get(old, "").startswith("scripts/"):
                        got = layout.split(self.moved[old], self.worlds)
                        return got[2] if got else None
            return None
        feature = "/".join(parts[:at])
        full = [feature] if feature in self.tree.any_feature else sorted(self.tree.leaf.get(feature, ()))
        if len(full) != 1:
            return None
        short = len(full[0]) - len(feature)
        for world in self.default:
            old = "server/scripts/%s/%s/%s" % (world, full[0], "/".join(parts[at:]).rstrip("/"))
            folder_like = parts[-1] == "" or "." not in parts[-1]
            if old in self.moved or (folder_like and full[0] in self.tree.features[world]):
                new = self._world_path(world, full[0] + rest[len(feature):])
                if new and new.startswith("scripts/"):
                    return new[len("scripts/") + short:]
        return None

    LITERALS = re.compile(r"""(["'])([\w.\-*]+)\1(?:(\s*[,/]\s*)(["'])[\w.\-*]+\4)+""")
    ONE = re.compile(r"""(["'])([\w.\-*]+)\1""")

    def literals(self, text):
        """`"server", "scripts", "osrs243", "doors", "configs", "doors.loc"`:
        a path a program joins from literals."""
        done = []

        def sub(m):
            segs = [x.group(2) for x in self.ONE.finditer(m.group(0))]
            for i in range(len(segs)):
                path = "/".join(segs[i:])
                if path.startswith("server/scripts/") and len(segs) - i > 3:
                    new = self.token(path, "", None, True)
                elif path in self.moved:
                    new = self.moved[path]
                elif i == 0 and any(x in KINDS for x in segs[1:-1]):
                    new = self._bare(segs, None)
                else:
                    continue
                if new:
                    sep = ", " if "," in m.group(3) else " / "
                    q = m.group(1)
                    out = sep.join(q + s + q for s in segs[:i] + new.split("/"))
                    done.append((text.count("\n", 0, m.start()) + 1, " ".join(m.group(0).split()), out))
                    return out
                break
            return m.group(0)
        return self.LITERALS.sub(sub, text), done

    def rewrite(self, rel, text, code):
        """(new text, [(line, old, new)], [(line, what a person must look at)]).
        `code`: not a document; a comment line of a program is prose too."""
        done, hand = [], []
        own = None
        p = rel.split("/")
        if rel.startswith("server/scripts/") and len(p) > 4:
            dirs = ["/".join(p[3:n]) for n in range(4, len(p)) if p[n - 1] not in KINDS]
            own = (p[2], dirs[::-1])
        if rel.endswith((".py", ".js", ".mjs")):
            text, done = self.literals(text)
        out = []
        for n, line in enumerate(text.split("\n"), 1):
            if "/" not in line or len(line) > 20000:
                out.append(line)
                continue
            program = code and not COMMENT_LINE.match(line)

            def sub(m):
                tok = m.group(0)
                got = self.token(tok, line, own, program)
                follow = line[m.end():m.end() + 1]
                if got is False or (got and tok.endswith("/") and "server/scripts/" in tok and follow and follow in "%${"):
                    if program:
                        hand.append((n, line.strip()[:300]))
                    return tok      # prose of a place older than the worlds' folders stays as history
                if got and got != tok:
                    done.append((n, tok, got))
                    return got
                return tok
            new = TOKEN.sub(sub, line)
            if program and re.search(r"server/scripts(?![\w/])|[\"']server[\"']\s*[,/]\s*[\"']scripts[\"']", new):
                hand.append((n, line.strip()[:300]))
            out.append(new)
        return "\n".join(out), done, hand


# --------------------------------------------------------------------------
# plan, apply, check
# --------------------------------------------------------------------------

def text_files(top, skip):
    """The text files below `top` (git's own list when it is a checkout)."""
    names = None
    try:
        # git's list, unless `top` is a folder git ignores (a test's temp
        # folder in a checkout's build directory): there it lists nothing
        root = subprocess.run(["git", "-C", top, "rev-parse", "--show-toplevel"],
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        rel = os.path.relpath(top, root.stdout.decode().strip()) if root.returncode == 0 else None
        ignored = rel not in (None, ".") and subprocess.run(
            ["git", "-C", root.stdout.decode().strip(), "check-ignore", "-q", rel.replace(os.sep, "/")],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0
        if root.returncode == 0 and not ignored:
            got = subprocess.run(["git", "-C", top, "ls-files", "-co", "--exclude-standard", "-z"],
                                 stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            if got.returncode == 0:
                names = sorted(set(got.stdout.decode("utf-8", "surrogateescape").split("\0")))
    except (OSError, ValueError):   # no git; a folder on another drive than its checkout
        pass
    if names is None:
        names = []
        for dp, dn, fn in os.walk(top):
            dn[:] = sorted(d for d in dn if d not in (".git", "build"))
            names += [os.path.relpath(os.path.join(dp, f), top).replace(os.sep, "/") for f in sorted(fn)]
    for f in names:
        base = f.rsplit("/", 1)[-1]
        if not f or skip(f) or not (base in TEXT_NAMES or base.rsplit(".", 1)[-1] in TEXT):
            continue
        if os.path.isfile(os.path.join(top, f)) and not os.path.islink(os.path.join(top, f)):
            yield f


def read(path):
    with open(path, encoding="utf-8", errors="surrogateescape", newline="") as f:
        return f.read()


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
        f.write(text)


def prose(rel):
    return rel.endswith((".md", ".txt", ".tsv", ".mdc"))


def content_skip(f):
    """The content tree's files whose paths are data of another place: a port
    from another cache, the record of an upgrade that was run."""
    return f.startswith(("port/", "models/", "sprites/", "maps/", "interfaces/"))


def crlf_files(args):
    """The files the tool takes apart line by line (the lists, the records it
    splits or joins, the organize tables) that end their lines in CRLF. A
    Windows checkout with core.autocrlf has them; the tool writes LF, so it
    refuses such a tree rather than leave it with mixed line ends."""
    want = []
    for dp, dn, fn in os.walk(os.path.join(args.content, "pack")):
        want += [os.path.join(dp, f) for f in fn if f.endswith(".packsources")]
    want += [os.path.join(args.content, o) for o, pat, n in SPLITS] + \
        [os.path.join(args.content, x) for k, v in JOINS.items() for x in (k, v)]
    if args.repo:
        for dp, dn, fn in os.walk(os.path.join(args.repo, "tools/organize_data")):
            want += [os.path.join(dp, f) for f in fn if f.endswith(".tsv")]
    out = []
    for p in want:
        if os.path.isfile(p):
            with open(p, "rb") as f:
                if b"\r\n" in f.read():
                    out.append(p)
    return out


def make_plan(args):
    crlf = crlf_files(args)
    if crlf:
        sys.exit("scripts_move: %d file(s) end lines in CRLF (a Windows checkout?), e.g. %s: run it on an LF "
                 "checkout (WSL) of both repositories" % (len(crlf), crlf[0]))
    tree = Tree(args.content)
    moved, problems, kinds = {}, [], {}
    for f in tree.files:
        new = tree.new_path(f)
        if new is None:
            problems.append("%s: no rule says where it goes" % f)
        elif new != f:
            moved[f] = new
    taken = collections.defaultdict(list)
    for f in tree.files:
        new = moved.get(f, f)
        if new:
            taken[new.lower()].append(f)
    joins = {}
    for new, olds in sorted(taken.items()):
        into = JOINS.get(olds[0]) or JOINS.get(olds[-1])
        if len(olds) == 2 and into in olds:
            other = olds[0] if olds[1] == into else olds[1]
            both = record_names(read(os.path.join(args.content, into))) & \
                record_names(read(os.path.join(args.content, other)))
            if both:
                problems.append("%s: %s and %s both state %s" % (new, into, other, ", ".join(sorted(both))))
            joins[other] = into
        elif len(olds) > 1:
            problems.append("%s: %d files would take this path: %s" % (new, len(olds), ", ".join(olds)))
    # a split runs when its file is there and moves and one of its records
    # matches: the same test split_records makes, record name by record name
    splits = [(o, pat, n) for o, pat, n in SPLITS if o in moved and
              any(re.match(pat, x) for x in record_names(read(os.path.join(args.content, o))))]
    for o, pat, n in splits:
        if n.lower() in taken:
            problems.append("%s: the records split from %s would go to a file that exists" % (n, o))
    for f in moved:
        ext = f.rsplit(".", 1)[-1]
        kinds[f] = ("marker" if not moved[f] else "clientscript" if f.startswith("scripts/") else
                    "evidence" if moved[f].startswith(layout.EVIDENCE + "/") else "script" if ext == "rs2" else
                    "constant" if ext == "constant" else "spawn" if ext == "spawn" else
                    "record" if ext in RECORDS else "table" if ext == "pack" else "notes")
    rw = Rewriter(tree, {k: v for k, v in moved.items() if v})
    lists, refs, hand, left = [], [], [], []
    for f in tree.files:
        if not (f.startswith("pack/") and f.endswith(".packsources")):
            continue
        for n, line in enumerate(read(os.path.join(args.content, f)).split("\n"), 1):
            s = line.strip()
            if not s or s.startswith(("//", ";", "#")):
                continue
            if not os.path.isfile(os.path.join(args.content, s)):
                problems.append("%s:%d: %s is not there" % (f, n, s))
            elif s in joins:
                lists.append((f, n, s, "-"))
            elif moved.get(s):
                lists.append((f, n, s, moved[s]))
                lists += [(f, n, "+", new) for o, pat, new in splits if o == s]
            else:
                left.append((f, n, s))
    scan = [("content", args.content, content_skip)]
    if args.repo:
        scan.append(("repo", args.repo, lambda f: bool(HISTORY.search(f)) or f.startswith("OSRS-Content/")))
    for label, top, skip in scan:
        for f in text_files(top, skip):
            text = read(os.path.join(top, f))
            new, done, look = rw.rewrite(f if label == "content" or f.endswith((".py", ".js", ".mjs")) else "",
                                         text, not prose(f))
            if label == "content" and f.endswith(".packsources"):
                body = {n for n, line in enumerate(text.split("\n"), 1) if line.strip() in moved}
                done = [d for d in done if d[0] not in body]
            refs += [(label, f, n, a, b) for n, a, b in done]
            hand += [(label, f, n, t) for n, t in look]
    tables = organize_tables(tree, args.repo) if args.repo else []
    return Plan(tree, moved, kinds, splits, joins, lists, refs, hand, left, tables, problems)


Plan = collections.namedtuple("Plan", "tree moved kinds splits joins lists refs hand left tables problems")


def record_names(text):
    return set(re.findall(r"^\[([^\]]+)\]", text, re.M))


def organize_tables(tree, repo):
    """The organize mapping's homes (tools/organize_data/): each table's
    (folder, `configs/<file>`) columns as (feature, file), [(file, new text,
    lines changed)]. A column that names no file (`stay`, `=unused`, `=type:name`)
    stays."""
    out = []
    top = os.path.join(repo, "tools/organize_data")
    for dp, dn, fn in os.walk(top):
        world = "osrs1" if "/osrs1" in dp.replace(os.sep, "/") else "osrs243"
        for f in sorted(fn):
            if not f.endswith(".tsv") or world not in tree.worlds:
                continue
            path = os.path.join(dp, f)
            lines = read(path).split("\n")
            head = lines[0].split("\t")
            pairs = [(head.index(a), head.index(b)) for a, b in (
                ("home_folder", "home_file"), ("new_home_folder", "new_home_file"), ("folder", "file"))
                if a in head and b in head]
            homes = [i for i, h in enumerate(head) if h in ("home", "fallback_home")]
            n = 0
            for k, line in enumerate(lines[1:], 1):
                r = line.split("\t")
                for a, b in pairs:
                    if len(r) > max(a, b) and r[a] and r[b].startswith("configs/"):
                        got = layout.split(tree.server_path(world, r[a] + "/" + r[b]), tree.worlds)
                        r[a], r[b] = got[0], got[2]
                        n += 1
                for a in homes:
                    if len(r) > a and "/configs/" in r[a] and not r[a].startswith("server/"):
                        # the home in full, from the content root (organize_apply reads it so)
                        r[a] = tree.server_path(world, r[a])
                        n += 1
                lines[k] = "\t".join(r)
            if n:
                out.append((os.path.relpath(path, repo).replace(os.sep, "/"), "\n".join(lines), n))
    return out


def plan(args):
    tree, moved, kinds, splits, joins, lists, refs, hand, left, tables, problems = make_plan(args)
    os.makedirs(args.out, exist_ok=True)

    def tsv(name, head, rows):
        with open(os.path.join(args.out, name), "w", encoding="utf-8", errors="surrogateescape", newline="\n") as f:
            f.write("\t".join(head) + "\n")
            for r in rows:
                f.write("\t".join(str(x).replace("\t", " ") for x in r) + "\n")
    tsv("moves.tsv", ("old", "new", "kind"), [(o, n or "-", kinds[o]) for o, n in sorted(moved.items())])
    tsv("splits.tsv", ("old", "records", "new"), splits)
    tsv("joins.tsv", ("old", "joins"), sorted(joins.items()))
    tsv("tables.tsv", ("table", "homes"), [(f, n) for f, text, n in tables])
    tsv("lists.tsv", ("list", "line", "old", "new"), lists)
    tsv("refs.tsv", ("where", "file", "line", "old", "new"), refs)
    tsv("hand.tsv", ("where", "file", "line", "text"), hand)

    def world_of(f):
        p = f.split("/")
        return p[2] if f.startswith("server/") else p[1]
    count = collections.Counter((f.split("/")[0], world_of(f), kinds[f]) for f in moved)
    rep = ["scripts_move plan: %d file(s) move (%d join another), %d go, %d split, %d list line(s) in %d list(s), %d mention(s) in %d file(s), "
           "%d to change by hand in %d file(s), %d organize table(s) (%d homes), %d problem(s)" % (
               sum(1 for n in moved.values() if n), len(joins), sum(1 for n in moved.values() if not n), len(splits),
               len(lists), len({l[0] for l in lists}), len(refs), len({r[:2] for r in refs}),
               len(hand), len({h[:2] for h in hand}), len(tables), sum(t[2] for t in tables), len(problems))]
    rep += ["  %-8s %-14s %-12s %6d" % (k + (v,)) for k, v in sorted(count.items())]
    per = collections.Counter(os.path.dirname(l[0]) for l in lists)
    rep += ["  list lines: %-20s %6d" % kv for kv in sorted(per.items())]
    other = collections.Counter((l[0], l[2].split("/")[0]) for l in left)
    rep += ["  list lines that stay: %s %s/ %d" % (k + (v,)) for k, v in sorted(other.items())]
    rep += ["problem: " + p for p in problems]
    with open(os.path.join(args.out, "report.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(rep) + "\n")
    print("\n".join(rep))
    return 1 if problems else 0


def rewrite_list(name, text, sub, extra):
    """A .packsources list with its moved lines in place; a list whose header
    says sorted is sorted again, each note with the path under it."""
    lines = text.split("\n")
    head = []
    while lines and (lines[0].startswith("//") or not lines[0].strip()):
        head.append(lines.pop(0))
    # a note directly above the first path is that path's, not the header's
    notes = []
    while head and head[-1].startswith("// official-hash"):
        notes.insert(0, head.pop())
    entries = []
    for line in lines:
        s = line.strip()
        if s.startswith("//"):
            notes.append(s)
        elif sub.get(s) == "-":     # its records joined a file the list names already
            notes = []
        elif s:
            entries.append((sub.get(s, s), notes))
            notes = []
            entries += [(new, []) for new in extra.get(s, ())]
    if os.path.basename(name) not in ORDERED:
        entries.sort(key=lambda e: e[0])
    body = [x for path, above in entries for x in above + [path]] + notes
    return "\n".join(head + body) + "\n"


def split_records(text, pat):
    """(the file without the records whose name matches, those records)."""
    kept, taken, lead = [], [], []
    into = None
    for line in text.split("\n"):
        m = re.match(r"^\[([^\]]+)\]", line)
        if m:
            if into is None:        # what stands before the first record is the file's
                kept, lead = lead, []
            into = taken if re.match(pat, m.group(1)) else kept
            into += lead + [line]
            lead = []
        elif line.startswith("//") or into is None:
            lead.append(line)      # a comment run goes with what follows it
        else:
            into += lead + [line]
            lead = []
    into += lead
    return "\n".join(kept), "\n".join(taken).rstrip("\n") + "\n"


def apply(args):
    def rows(name):
        with open(os.path.join(args.plan, name), encoding="utf-8", errors="surrogateescape") as f:
            next(f)
            return [l.rstrip("\n").split("\t") for l in f]
    tree, moved, kinds, splits, joins, lists, refs, hand, left, tables, problems = make_plan(args)
    assert not problems, "the plan has problems: run plan and read report.txt"
    planned = {o: ("" if n == "-" else n) for o, n, k in rows("moves.tsv")}
    assert planned == moved, "the tree is no longer the one planned: plan again"
    assert rows("refs.tsv") == [[str(x).replace("\t", " ") for x in r] for r in refs], \
        "the mentions are no longer the ones planned: plan again"
    c = args.content
    # 1. the mentions, in the files where they are now
    rw = Rewriter(tree, {k: v for k, v in moved.items() if v})
    by_list = collections.defaultdict(dict)
    extra = collections.defaultdict(lambda: collections.defaultdict(list))
    above = None
    for f, n, old, new in lists:
        if old == "+":
            extra[f][above].append(new)
        else:
            by_list[f][old] = new
            above = old
    for label, f in sorted({r[:2] for r in refs} | {("content", f) for f in by_list}):
        top = c if label == "content" else args.repo
        text = read(os.path.join(top, f))
        if label == "content" and f in by_list:
            text = rewrite_list(f, text, by_list[f], extra[f])
        new = rw.rewrite(f if label == "content" or f.endswith((".py", ".js", ".mjs")) else "", text, not prose(f))[0]
        write(os.path.join(top, f), new)
    for f, text, n in tables:
        write(os.path.join(args.repo, f), rw.rewrite("", text, False)[0])
    # 2. the files
    for old, new in sorted(moved.items(), key=lambda m: m[0] in joins):
        s = os.path.join(c, old)
        if not new:
            os.remove(s)
            continue
        d = os.path.join(c, new)
        os.makedirs(os.path.dirname(d), exist_ok=True)
        if old in joins:
            write(d, read(d).rstrip("\n") + "\n\n" + read(s).strip("\n") + "\n")
            os.remove(s)
            continue
        assert not os.path.exists(d), "%s: in the way of %s" % (new, old)
        os.rename(s, d)
    for old, pat, new in splits:
        path = os.path.join(c, moved[old])
        was = read(path)
        kept, taken = split_records(was, pat)
        assert record_names(taken), "%s: no record matches %s" % (old, pat)
        assert not record_names(kept) & record_names(taken), "%s: a record in both halves" % old
        assert record_names(kept) | record_names(taken) == record_names(was), "%s: a record lost" % old
        write(path, kept)
        # the material bake's marker says the file's retex rows are already
        # remapped (src/engine/proctex/test/rs2012_material_bake.c): true of
        # the records taken out too, and a file without it is remapped again
        if was.startswith(REMAP_MARKER + "\n"):
            taken = REMAP_MARKER + "\n" + taken
        write(os.path.join(c, new), taken)
    # 3. the folders that are empty now
    for top in ("server", "scripts", "configs"):
        for dp, dn, fn in os.walk(os.path.join(c, top), topdown=False):
            if not os.listdir(dp):
                os.rmdir(dp)
    print("scripts_move apply: %d file(s) moved, %d gone, %d split, %d list(s), %d mention(s) rewritten" % (
        sum(1 for n in moved.values() if n), sum(1 for n in moved.values() if not n), len(splits), len(by_list), len(refs)))
    return 0


def check(args):
    tree, moved, kinds, splits, joins, lists, refs, hand, left, tables, problems = make_plan(args)
    for p in problems:
        print("problem: " + p)
    for o, n in sorted(moved.items())[:40]:
        print("not moved: %s -> %s" % (o, n))
    for r in refs:
        print("%s: %s:%d: %s -> %s" % r)
    for h in hand:
        print("%s: %s:%d: %s" % h)
    print("scripts_move check: %d file(s) to move, %d old mention(s), %d line(s) naming the old root, %d problem(s)" % (
        len(moved), len(refs), len(hand), len(problems)))
    return 1 if moved or refs or problems or tables else 0


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("plan", "apply", "check"):
        p = sub.add_parser(name)
        p.add_argument("--content", required=True)
        p.add_argument("--repo")
        if name != "check":
            p.add_argument("--out" if name == "plan" else "--plan", required=True)
    args = ap.parse_args(argv)
    return {"plan": plan, "apply": apply, "check": check}[args.cmd](args)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

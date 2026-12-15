#!/usr/bin/env python3
"""The organize mapping resolved: ONE home per record of a revision.

    python3 tools/organize_apply.py resolve --content <tree> [--rev osrs243]
        [--mapping tools/organize_data | none] [--out <resolved.tsv>] [--summary]

The organize mapping (tools/organize_data/) is many files written in rounds:
rules.tsv (records a deterministic rule files), answers/NNNN.tsv (the rest,
batch by batch), reconcile/overrides.tsv, overrides2.tsv and overrides3.tsv
(each correcting the answers of its own round: batches 0000-0040, 0041-0050,
0051-0471), the declared folders (reconcile/folders*.tsv, answers/_folders.tsv,
answers/*.proposals.tsv, taxonomy.md), reconcile/area_spellings.tsv (folder
spellings -> the canonical one) and fallback_homes.tsv (a home for a record the
mapping leaves in `_unpack` although it cannot stay there: its server fields
are absent or differ from the revision's table). `cachepack organize` reads
none of that: it reads the one table this command writes.

resolved.tsv, one line per record of the revision (every record the
revision's lists state: the cache's, in the export or the `_unpack` dump, and
the server's own):

    type  id  name  home  source

  home    the record's home file, a path from the content root, or `_unpack`
          (the revision's dump, server/scripts/<rev>/_unpack/all.<type>)
  id      the record's id in the revision's id table, `-` for a name the build
          numbers (a server-only record)
  source  what decided it, by precedence:
            override<N>:<batch>   the round-N reconciliation moved it
            tree                  its one authored (feature) file today
            tree:<k>-of-<n>       several authored files: the first area/quest/
                                  minigame file (an aspect file -- doors,
                                  ladders_stairs, shop, attack_anims, ... --
                                  only when there is no other; the owner's Q3)
            answer:<batch>        the batch's answer
            rule:<rule>           rules.tsv
            fallback:<absent|deviates>  fallback_homes.tsv (an `absent` one is
                                  for `--missed=keep`; under `--missed=standard`
                                  the record has the table's values and stays in
                                  `_unpack`: cachepack organize decides)
            generated             stated only by generated files: the first
                                  one's folder, its name without `.generated`
            stay / unmapped       `_unpack`
          The folder of every mapping home is spelled through
          area_spellings.tsv, last and only here. A tree home keeps its path,
          and a mapping home whose canonical folder the tree lacks, while the
          tree has the same place under an old spelling (`areas/varrock` for
          `areas/area_varrock`), goes to the tree's folder: never two folders
          for one place (--folder-renames lists them for an explicit rename).

Checks (each failure is printed with what it names; exit 1 when any):
  every record of the revision has exactly one line; every home's extension is
  its type; every home folder exists in the tree or is declared; no home is a
  generated file, the export or the dump; a tree record keeps its file unless
  an override moves it; an override applies only to its own round's answers.
"""

import argparse
import collections
import glob
import os
import re
import sys

COMMENT = ("//", ";", "#")
GENERATED = re.compile(r"(\.generated\.|/examine\.[a-z]+$)")
# Per-aspect homes: a record has one of these only when no area, quest,
# minigame or other feature file states it (the owner's Q3).
ASPECT_FOLDERS = ("doors", "ladders_stairs", "shop", "shop_universal", "npc", "general")
ASPECT_FILES = re.compile(r"^(attack_anims\w*|attack_sounds\w*|defend_anims\w*|tolerance|equipment)\.")
ROUNDS = ((1, 0, 40, "overrides.tsv"), (2, 41, 50, "overrides2.tsv"), (3, 51, 9999, "overrides3.tsv"))
UNPACK = "_unpack"
HOME_FILE = re.compile(r"^configs/([\w.-]+/)*[\w-]+(\.[\w-]+)*\.[a-z]+$")


def rows(path):
    """The data lines of a tab-separated file with a header, split."""
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.rstrip("\r\n")
            if n == 1 or not line.strip():
                continue
            yield n, line.split("\t")


def headers(path):
    """[(name, line)] of the `[name]` block headers of a record file."""
    out = []
    with open(path, encoding="latin-1") as f:
        for n, line in enumerate(f, 1):
            if line.startswith("["):
                s = line.rstrip("\r\n").rstrip()
                if s.endswith("]"):
                    out.append((s[1:-1], n))
    return out


def read_list(path):
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            s = line.strip()
            if s and not s.startswith(COMMENT):
                out.append(s)
    return out


def read_ids(path):
    ids = {}
    if os.path.isfile(path):
        with open(path, encoding="latin-1") as f:
            for line in f:
                m = re.match(r"^(\d+)\s*=\s*(\S+)", line)
                if m:
                    ids.setdefault(m.group(2), int(m.group(1)))
    return ids


class Revision:
    """What the revision's lists state, per type: every record and the files
    that state it, by kind (export or dump, feature, generated)."""

    def __init__(self, content, rev):
        self.content = content
        self.rev = rev
        self.types = []
        self.cache = {}       # type -> [name] in file order (export or dump)
        self.feature = {}     # type -> {name: [path]}
        self.generated = {}   # type -> {name: [path]}
        self.ids = {}         # type -> {name: id}
        self.folders = set()  # folders under server/scripts/<rev>/ (relative to it)
        self.examined = {}    # type -> {name}: stated by an examine.<type> file (its text is data)
        pack = os.path.join(content, "pack", rev)
        root = "server/scripts/%s/" % rev
        export_dir = "configs/%s/" % rev
        for lst in sorted(glob.glob(os.path.join(pack, "*.packsources"))):
            t = os.path.basename(lst)[:-len(".packsources")]
            if t in ("script", "spawn"):
                continue
            self.types.append(t)
            self.cache[t], self.feature[t], self.generated[t] = [], {}, {}
            for p in read_list(lst):
                path = os.path.join(content, p)
                dump = p == root + "%s/all.%s" % (UNPACK, t)
                if p == export_dir + "all." + t or dump:
                    self.cache[t] += [n for n, _ in headers(path)]
                    continue
                if os.path.basename(p).startswith("examine."):
                    self.examined.setdefault(t, set()).update(n for n, _ in headers(path))
                kind = self.generated if GENERATED.search("/" + p) else self.feature
                if not p.startswith(root) and kind is self.feature:
                    continue  # not the revision's (a world's own file)
                for n, _ in headers(path):
                    kind[t].setdefault(n, []).append(p)
            self.ids[t] = read_ids(os.path.join(content, "configs", rev, "all.%s.compack" % t))
        sroot = os.path.join(content, root)
        for dp, dn, fn in os.walk(sroot):
            dn[:] = [d for d in dn if not d.startswith(".")]
            r = os.path.relpath(dp, sroot).replace(os.sep, "/")
            if r != ".":
                self.folders.add(r)

    def records(self, t):
        seen = set()
        for n in self.cache[t]:
            if n not in seen:
                seen.add(n)
                yield n
        for n in sorted(set(self.feature[t]) | set(self.generated[t])):
            if n not in seen:
                seen.add(n)
                yield n


class Mapping:
    def __init__(self, path):
        self.path = path
        self.rule = {}        # (type, name) -> (folder, file, rule)
        self.answer = {}      # (type, name) -> (folder, file, batch)
        self.override = {}    # round -> {(type, name): (folder, file, why)}
        self.fallback = {}    # (type, name) -> (home path under server/scripts/<rev>, why)
        self.spell = {}
        self.declared = set()
        self.problems = []
        if path is None:
            return
        p = os.path.join(path, "rules.tsv")
        for n, r in rows(p):
            if len(r) < 6:
                self.problems.append("%s:%d: %d fields, want 6" % (p, n, len(r)))
                continue
            self.rule[(r[0], r[2])] = (r[4], r[5], r[3])
        for p in sorted(glob.glob(os.path.join(path, "answers", "[0-9][0-9][0-9][0-9].tsv"))):
            batch = os.path.basename(p)[:4]
            for n, r in rows(p):
                if len(r) < 5:
                    self.problems.append("%s:%d: %d fields, want 7" % (p, n, len(r)))
                    continue
                self.answer[(r[0], r[2])] = (r[3], r[4], batch)
        for rnd, _, _, name in ROUNDS:
            self.override[rnd] = {}
            p = os.path.join(path, "reconcile", name)
            for n, r in rows(p):
                self.override[rnd][(r[0], r[2])] = (r[4], r[5], r[6] if len(r) > 6 else "")
        p = os.path.join(path, "fallback_homes.tsv")
        if os.path.isfile(p):
            for n, r in rows(p):
                self.fallback[(r[0], r[1])] = (r[4], r[2].split("/")[0])
        for n, r in rows(os.path.join(path, "reconcile", "area_spellings.tsv")):
            if r[0] != r[1]:
                self.spell[r[0]] = r[1]
            self.declared.add(r[1])
        for p in glob.glob(os.path.join(path, "reconcile", "folders*.tsv")) + \
                [os.path.join(path, "answers", "_folders.tsv")]:
            for n, r in rows(p):
                self.declared.add(r[0])
        for p in glob.glob(os.path.join(path, "answers", "*.proposals.tsv")):
            with open(p, encoding="utf-8") as f:
                for line in f:
                    s = line.split("\t")[0].strip()
                    if s and s != "folder":
                        self.declared.add(s)
        tax = os.path.join(path, "taxonomy.md")
        if os.path.isfile(tax):
            with open(tax, encoding="utf-8") as f:
                self.declared |= set(re.findall(r"^\| ([^ |]+) \|", f.read(), re.M))

    @staticmethod
    def round_of(batch):
        b = int(batch)
        for rnd, lo, hi, _ in ROUNDS:
            if lo <= b <= hi:
                return rnd
        raise AssertionError(batch)


def spelling_only(old, canon):
    """`areas/varrock` -> `areas/area_varrock`: the same place, spelled
    differently (not a merge into another folder)."""
    return old.startswith("areas/") and not old.split("/", 1)[1].startswith("area_") and \
        "/" not in old.split("/", 1)[1] and canon == "areas/area_" + old.split("/", 1)[1]


def folder_renames(rev, mp, lines, path):
    """Each tree folder under a spelling the table renames: old, canonical,
    the records resolved into it, the script files it holds."""
    root = "server/scripts/%s/" % rev.rev
    count = collections.Counter()
    for _, _, _, home, _ in lines:
        if home.startswith(root):
            rel = home[len(root):]
            for old in mp.spell:
                if rel.startswith(old + "/"):
                    count[old] += 1
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("old_spelling\tcanonical\tspelling_only\tcanonical_in_tree\trecords\tscript_files\n")
        for old in sorted(mp.spell):
            if old not in rev.folders:
                continue
            scripts = 0
            for dp, dn, fn in os.walk(os.path.join(rev.content, root, old)):
                scripts += sum(1 for x in fn if x.endswith((".rs2", ".constant")))
            f.write("%s\t%s\t%s\t%s\t%d\t%d\n" % (
                old, mp.spell[old], "yes" if spelling_only(old, mp.spell[old]) else "no",
                "yes" if mp.spell[old] in rev.folders else "no", count[old], scripts))


def family(name):
    """fallback.py's name family: the name without its trailing numbers and
    form words (`_f`, `_open`, ...)."""
    f = re.sub(r"(_?\d+)+$", "", name)
    f = re.sub(r"_(f|m|male|female|left|right|open|closed|lit|unlit|full|empty|noted|cert)$", "", f)
    return f or name


def is_aspect(path, root):
    rel = path[len(root):]
    return rel.split("/")[0] in ASPECT_FOLDERS or bool(ASPECT_FILES.match(os.path.basename(rel)))


def resolve(rev, mp):
    """(lines [(type, id, name, home, source)], problems [sentence], notes Counter)."""
    root = "server/scripts/%s/" % rev.rev
    out, problems = [], list(mp.problems)
    notes = collections.Counter()
    used_override = set()

    # A place the tree already has under an old spelling (`areas/varrock`)
    # and not yet under the canonical one keeps the tree's folder: two folders
    # for one place is worse than a non-canonical name, and renaming a folder
    # moves its scripts too (a step of its own: folder_renames.tsv).
    kept = {}
    for old, canon in mp.spell.items():
        if old in rev.folders and canon not in rev.folders and spelling_only(old, canon):
            kept[canon] = old

    def mapped_home(folder, hfile):
        folder = mp.spell.get(folder, folder)
        if folder in kept:
            notes["mapping home in %s kept in the tree's %s (spelling only)" % (folder, kept[folder])] += 1
            folder = kept[folder]
        return folder, root + folder + "/" + hfile

    def valid(folder, hfile, where):
        """A mapping line names a folder and `configs/<stem>.<type>`; one that
        does not is not applied (the record is as if that line were absent)."""
        if folder == "stay":
            return True
        if folder and not folder.startswith("/") and not folder.endswith("/") and \
                HOME_FILE.match(hfile):
            return True
        notes["mapping line not applied (no folder or no file name): " + where] += 1
        return False

    for t in rev.types:
        for name in rev.records(t):
            key = (t, name)
            rid = rev.ids[t].get(name)
            rid = "-" if rid is None else str(rid)
            feat = rev.feature[t].get(name, [])
            home = source = None
            ans = mp.answer.get(key)
            if ans:
                rnd = Mapping.round_of(ans[2])
                ov = mp.override[rnd].get(key)
                if ov and not valid(ov[0], ov[1], "override%d %s [%s]" % (rnd, t, name)):
                    ov = None
                if ov:
                    used_override.add((rnd, key))
                    if ov[0] == "stay":
                        home, source = UNPACK, "override%d:%s" % (rnd, ans[2])
                    else:
                        folder, home = mapped_home(ov[0], ov[1])
                        source = "override%d:%s" % (rnd, ans[2])
            if home is None and feat:
                if len(feat) == 1:
                    home, source = feat[0], "tree"
                else:
                    main = [p for p in feat if not is_aspect(p, root)]
                    pick = (main or feat)[0]
                    home = pick
                    source = "tree:%d-of-%d" % (feat.index(pick) + 1, len(feat))
                    notes["several feature files"] += 1
            if ans and not valid(ans[0], ans[1], "answer %s %s [%s]" % (ans[2], t, name)):
                ans = None
            if home is None and ans:
                if ans[0] == "stay":
                    home, source = UNPACK, "stay"
                else:
                    folder, home = mapped_home(ans[0], ans[1])
                    source = "answer:" + ans[2]
            if home is None and key in mp.rule and \
                    valid(mp.rule[key][0], mp.rule[key][1], "rule %s [%s]" % (t, name)):
                r = mp.rule[key]
                if r[0] == "stay":
                    home, source = UNPACK, "stay"
                else:
                    folder, home = mapped_home(r[0], r[1])
                    source = "rule:" + r[2]
            if home is None:
                gen = rev.generated[t].get(name)
                in_cache = name in rev.cache_set[t]
                if gen and not in_cache:
                    g = gen[0]
                    base = os.path.basename(g)
                    base = base.replace(".generated.", ".").replace("_generated.", ".")
                    home, source = os.path.dirname(g) + "/" + base, "generated"
            if home is None:
                home, source = UNPACK, "unmapped"
            if home == UNPACK and key in mp.fallback:
                fb = mp.fallback[key]
                home, source = root + fb[0], "fallback:" + fb[1]
            elif home == UNPACK and name in rev.examined.get(t, ()):
                # Its examine text is authored data the dump does not hold:
                # a family home, as fallback.py's rule (3) gives one.
                folder = "npc" if t == "npc" else "general"
                home, source = root + "%s/configs/%s.%s" % (folder, family(name), t), "fallback:examine"
            out.append((t, rid, name, home, source))
            # the checks
            if home != UNPACK:
                if not home.endswith("." + t):
                    problems.append("%s [%s]: home %s is not a .%s file (%s)" % (t, name, home, t, source))
                if GENERATED.search("/" + home) or "/%s/" % UNPACK in home or home.startswith("configs/"):
                    problems.append("%s [%s]: home %s is a generated file, the export or the dump (%s)"
                                    % (t, name, home, source))
                if home.startswith(root):
                    rel = home[len(root):]
                    folder = rel.split("/configs/")[0] if "/configs/" in rel else os.path.dirname(rel)
                    if folder in mp.spell and (source.startswith("tree") or folder in kept.values()):
                        # The tree's own folder keeps its spelling: renaming a
                        # folder moves its scripts too, which is not organize's.
                        if source.startswith("tree"):
                            notes["tree folder %s kept (the spellings say %s)" % (folder, mp.spell[folder])] += 1
                    elif folder in mp.spell:
                        problems.append("%s [%s]: folder %s is a spelling of %s (%s)"
                                        % (t, name, folder, mp.spell[folder], source))
                    if folder not in rev.folders and folder not in mp.declared and \
                            not source.startswith(("tree", "generated")):
                        problems.append("%s [%s]: folder %s is neither in the tree nor declared (%s)"
                                        % (t, name, folder, source))
                elif not source.startswith(("tree", "generated")):
                    problems.append("%s [%s]: home %s is not the revision's (%s)" % (t, name, home, source))
            if feat and home not in feat and not source.startswith("override"):
                problems.append("%s [%s]: the tree states it in %s but it goes to %s (%s)"
                                % (t, name, feat[0], home, source))
    for rnd, ov in mp.override.items():
        for key in ov:
            if (rnd, key) not in used_override:
                ans = mp.answer.get(key)
                notes["override%d outside its round (%s)" % (
                    rnd, "no answer" if not ans else "answered in round %d" % Mapping.round_of(ans[2]))] += 1
    seen = set()
    for t, _, n, _, _ in out:
        if (t, n) in seen:
            problems.append("%s [%s]: resolved twice" % (t, n))
        seen.add((t, n))
    for key in mp.fallback:
        if key not in seen:
            notes["fallback for a record the revision does not state"] += 1
    return out, problems, notes


def summary(lines, notes):
    by_top = collections.Counter()
    by_source = collections.Counter()
    by_type = collections.defaultdict(collections.Counter)
    for t, _, _, home, source in lines:
        if home == UNPACK:
            top = UNPACK
        else:
            rel = home.split("/", 3)[3] if home.startswith("server/scripts/") else home
            top = rel.split("/")[0]
        by_top[top] += 1
        kind = source.split(":")[0]
        if kind.startswith("override"):
            kind = kind[:9]
        by_source[kind] += 1
        by_type[t]["_unpack" if home == UNPACK else "home"] += 1
    s = ["organize_apply: %d record(s); %d to homes, %d stay in _unpack"
         % (len(lines), len(lines) - by_top[UNPACK], by_top[UNPACK])]
    s.append("  by source: " + ", ".join("%s %d" % kv for kv in sorted(by_source.items(), key=lambda x: -x[1])))
    s.append("  by type (home/_unpack): " + ", ".join(
        "%s %d/%d" % (t, c["home"], c["_unpack"]) for t, c in sorted(by_type.items())))
    s.append("  by top folder: " + ", ".join("%s %d" % kv for kv in sorted(by_top.items(), key=lambda x: -x[1])))
    for k, v in sorted(notes.items()):
        s.append("  note: %s: %d" % (k, v))
    return "\n".join(s)


def write_resolved(path, lines):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("type\tid\tname\thome\tsource\n")
        for line in lines:
            f.write("\t".join(line) + "\n")


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("resolve")
    p.add_argument("--content", required=True)
    p.add_argument("--rev", default="osrs243")
    p.add_argument("--mapping", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "organize_data"),
                   help="the mapping folder, or `none` (every record keeps its tree home or stays)")
    p.add_argument("--out")
    p.add_argument("--folder-renames", help="write the tree folders the spellings rename (TSV)")
    p.add_argument("--max-problems", type=int, default=40)
    args = ap.parse_args(argv)
    rev = Revision(args.content, args.rev)
    rev.cache_set = {t: set(v) for t, v in rev.cache.items()}
    mp = Mapping(None if args.mapping == "none" else args.mapping)
    lines, problems, notes = resolve(rev, mp)
    if args.out:
        write_resolved(args.out, lines)
    if args.folder_renames:
        folder_renames(rev, mp, lines, args.folder_renames)
    print(summary(lines, notes))
    for pr in problems[:args.max_problems]:
        print("organize_apply: " + pr)
    if len(problems) > args.max_problems:
        print("organize_apply: ... and %d more" % (len(problems) - args.max_problems))
    print("organize_apply: %d problem(s)" % len(problems))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

#!/usr/bin/env python3
"""The organize mapping resolved: ONE home per record of a revision.

    python3 tools/organize_apply.py resolve --content <tree> [--rev osrs243]
        [--mapping tools/organize_data | none] [--out <resolved.tsv>] [--summary]
    python3 tools/organize_apply.py effective --content <tree> [--rev osrs243]
        --dump <checker a.dump of the world's build> --missed <organize.missed.tsv>
        --out <effective.tsv>      (cachepack organize --missed=effective; see
                                    "effective" below)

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
revision's lists, pack/<rev>/<type>.packsources, state: the cache's, in the
`_unpack` dump or a home, and the server's own):

    type  id  name  home  source

  home    the record's home file, a path from the content root, or `_unpack`
          (the revision's dump, scripts/_unpack/<rev>/all.<type>)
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
          The tree's folders are the features (organize_layout.split_home) of
          the files the revision's lists name; a path that is no feature's file
          of the revision (an old-layout path) has none.

Checks (each failure is printed with what it names; exit 1 when any):
  every record of the revision has exactly one line; every home's extension is
  its type; every home folder exists in the tree or is declared; no home is a
  generated file or the dump; a tree record keeps its file unless
  an override moves it; an override applies only to its own round's answers.
"""

import argparse
import collections
import glob
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout  # noqa: E402
import organize_layout as layout  # noqa: E402

COMMENT = ("//", ";", "#")
GENERATED = re.compile(r"(\.generated\.|/examine\.[a-z]+$)")
# Per-aspect homes: a record has one of these only when no area, quest,
# minigame or other feature file states it (the owner's Q3).
ASPECT_FOLDERS = ("doors", "ladders_stairs", "shop", "shop_universal", "npc", "general")
ASPECT_FILES = re.compile(r"^(attack_anims\w*|attack_sounds\w*|defend_anims\w*|tolerance|equipment)\.")
ROUNDS = ((1, 0, 40, "overrides.tsv"), (2, 41, 50, "overrides2.tsv"), (3, 51, 499, "overrides3.tsv"),
          (4, 500, 9999, "overrides4.tsv"))
FOLLOW = re.compile(r"^=([a-z]+):(.+)$")
RULE2_FILES = ("rules_unpack.tsv", "rules_lostcity_tables.tsv", "rules_unused.tsv")
UNUSED = "=unused"
UNPACK = layout.UNPACK
HOME_FILE = re.compile(r"^([\w.-]+/)*[\w-]+(\.[\w-]+)*\.[a-z]+$")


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
    that state it, by kind (dump, feature, generated). A file is the
    revision's when pack/<rev>/<type>.packsources names it."""

    def __init__(self, content, rev):
        self.content = content
        self.rev = rev
        self.types = []
        self.cache = {}       # type -> [name] in file order (the dump)
        self.feature = {}     # type -> {name: [path]}
        self.generated = {}   # type -> {name: [path]}
        self.ids = {}         # type -> {name: id}
        # The features of the files the revision's lists name (every list,
        # script.packsources and spawn.packsources included), and how many
        # script files (.rs2, .constant) each holds.
        self.folders = set()
        self.scripts = collections.Counter()
        self.examined = {}    # type -> {name}: stated by an examine.<type> file (its text is data)
        pack = os.path.join(content, "pack", rev)
        for lst in sorted(glob.glob(os.path.join(pack, "*.packsources"))):
            t = os.path.basename(lst)[:-len(".packsources")]
            listed = read_list(lst)
            for p in listed:
                got = layout.split_home(rev, p)
                if got:
                    self.folders.add(got[0])
                    if p.endswith((".rs2", ".constant")):
                        self.scripts[got[0]] += 1
            if t in ("script", "spawn"):
                continue
            self.types.append(t)
            self.cache[t], self.feature[t], self.generated[t] = [], {}, {}
            for p in listed:
                path = os.path.join(content, p)
                if p == layout.dump_path(rev, t):
                    self.cache[t] += [n for n, _ in headers(path)]
                    continue
                if os.path.basename(p).startswith("examine."):
                    self.examined.setdefault(t, set()).update(n for n, _ in headers(path))
                kind = self.generated if GENERATED.search("/" + p) else self.feature
                for n, _ in headers(path):
                    kind[t].setdefault(n, []).append(p)
            # The revision's id table's pins (pack/<rev>/<type>.pack).
            self.ids[t] = read_ids(os.path.join(content, "pack", rev, "%s.pack" % t))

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
        self.rule2 = {}       # rules_unpack.tsv: the same, for a record that would stay in `_unpack`
        self.answer = {}      # (type, name) -> (folder, file, batch)
        self.override = {}    # round -> {(type, name): (folder, file, why)}
        self.fallback = {}    # (type, name) -> (home path from the content root, why)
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
        # In precedence order, each only for a record the ones before leave in
        # `_unpack`: the evidence rules, LostCity's table files (floors, kits),
        # and the records with no name and no user (`=unused`: unused_home.tsv
        # says where, in one place, until the owner rules).
        for name in RULE2_FILES:
            p = os.path.join(path, name)
            if not os.path.isfile(p):
                continue
            for n, r in rows(p):
                if len(r) < 6:
                    self.problems.append("%s:%d: %d fields, want 6" % (p, n, len(r)))
                    continue
                self.rule2.setdefault((r[0], r[2]), (r[4], r[5], r[3]))
        self.unused = {}      # rule -> (folder, file with <type>)
        p = os.path.join(path, "unused_home.tsv")
        if os.path.isfile(p):
            for n, r in rows(p):
                if not r[0].startswith("#"):
                    assert len(r) == 3, "%s:%d: want rule<TAB>folder<TAB>file" % (p, n)
                    self.unused[r[0]] = (r[1], r[2])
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
            if rnd == 4 and not os.path.isfile(p):
                continue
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


def under(folder, old):
    """Whether feature `folder` is `old` or a feature inside it."""
    return folder == old or folder.startswith(old + "/")


def folder_renames(rev, mp, lines, path):
    """Each tree folder under a spelling the table renames: old, canonical,
    the records resolved into it, the script files the revision's
    script.packsources names in it."""
    count = collections.Counter()
    for _, _, _, home, _ in lines:
        got = layout.split_home(rev.rev, home)
        if got:
            for old in mp.spell:
                if under(got[0], old):
                    count[old] += 1
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("old_spelling\tcanonical\tspelling_only\tcanonical_in_tree\trecords\tscript_files\n")
        for old in sorted(mp.spell):
            if old not in rev.folders:
                continue
            scripts = sum(n for f, n in rev.scripts.items() if under(f, old))
            f.write("%s\t%s\t%s\t%s\t%d\t%d\n" % (
                old, mp.spell[old], "yes" if spelling_only(old, mp.spell[old]) else "no",
                "yes" if mp.spell[old] in rev.folders else "no", count[old], scripts))


def family(name):
    """fallback.py's name family: the name without its trailing numbers and
    form words (`_f`, `_open`, ...)."""
    f = re.sub(r"(_?\d+)+$", "", name)
    f = re.sub(r"_(f|m|male|female|left|right|open|closed|lit|unlit|full|empty|noted|cert)$", "", f)
    return f or name


def is_aspect(path, rev):
    """An aspect file: in an aspect feature (the revision's file), or of an
    aspect file name."""
    got = layout.split_home(rev, path)
    return (got is not None and got[0].split("/")[0] in ASPECT_FOLDERS) or \
        bool(ASPECT_FILES.match(os.path.basename(path)))


def resolve(rev, mp):
    """(lines [(type, id, name, home, source)], problems [sentence], notes Counter)."""
    out, problems = [], list(mp.problems)
    notes = collections.Counter()
    used_override = set()
    follows, feats = {}, {}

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
        return folder, layout.home_path(rev.rev, folder, hfile)

    def valid(folder, hfile, where):
        """A mapping line names a folder and `<stem>.<type>` (which may name a
        subfolder); one that does not is not applied (the record is as if that line were absent)."""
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
                    main = [p for p in feat if not is_aspect(p, rev.rev)]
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
            if home == UNPACK and key in mp.rule2:
                # rules_unpack.tsv: a home for a record the rest of the
                # mapping leaves in the dump (`stay` included: the owner,
                # 2026-12-15, "All files should have a home in the core
                # folders"). `=<type>:<name>` follows that record's home.
                r = mp.rule2[key]
                if r[0] == UNUSED:
                    if r[2] not in mp.unused:
                        problems.append("%s [%s]: `=unused` by rule %s, which unused_home.tsv does not name"
                                        % (t, name, r[2]))
                        r = ("stay", "-", r[2])
                    else:
                        r = (mp.unused[r[2]][0], mp.unused[r[2]][1].replace("<type>", t), r[2])
                m = FOLLOW.match(r[0])
                if m:
                    follows[key] = (m.group(1), m.group(2), r[2])
                elif r[0] != "stay" and valid(r[0], r[1], "rules_unpack %s [%s]" % (t, name)):
                    folder, home = mapped_home(r[0], r[1])
                    source = "rule:" + r[2]
            if home == UNPACK and key in mp.fallback and key not in follows:
                # (a follower takes its target's home first; the fallback
                # only if the target stays: below)
                fb = mp.fallback[key]
                home, source = fb[0], "fallback:" + fb[1]
            elif home == UNPACK and name in rev.examined.get(t, ()):
                # Its examine text is authored data the dump does not hold:
                # a family home, as fallback.py's rule (3) gives one.
                folder = "npc" if t == "npc" else "general"
                home, source = layout.home_path(rev.rev, folder, layout.home_file(family(name), t)), \
                    "fallback:examine"
            out.append([t, rid, name, home, source])
            feats[key] = feat
    # The follows, once every other record is resolved (a chain is followed
    # to its end): the target's home file, or for another type the file of
    # the same name beside it (a varbit beside its varp's `x.varp`: `x.varbit`).
    at = {(l[0], l[2]): l for l in out}
    for _ in range(8):
        moved = 0
        for key, (tt, tn, rule) in follows.items():
            line, target = at[key], at.get((tt, tn))
            if target is None:
                notes["follow rule names a record the revision does not state: %s %s" % (tt, tn)] += 1
                continue
            if target[3] == UNPACK or line[3] != UNPACK:
                continue
            th = target[3]
            line[3] = th if tt == key[0] else th[:-len(tt)] + key[0]
            line[4] = "rule:" + rule
            moved += 1
        if not moved:
            break
    for key in follows:
        if at[key][3] == UNPACK and key in mp.fallback:
            fb = mp.fallback[key]
            at[key][3], at[key][4] = fb[0], "fallback:" + fb[1]
        if at[key][3] == UNPACK:
            notes["follow rule whose target stays in _unpack (it follows once the target has a home)"] += 1
    out = [tuple(l) for l in out]
    for t, rid, name, home, source in out:
        key = (t, name)
        feat = feats[key]
        # the checks
        if home != UNPACK:
            if not home.endswith("." + t):
                problems.append("%s [%s]: home %s is not a .%s file (%s)" % (t, name, home, t, source))
            if GENERATED.search("/" + home) or content_layout.is_dump(home):
                problems.append("%s [%s]: home %s is a generated file or the dump (%s)"
                                % (t, name, home, source))
            got = layout.split_home(rev.rev, home)
            if got:
                folder = got[0]
                if folder in mp.spell and (source.startswith("tree") or folder in kept.values()):
                    # The tree's own folder keeps its spelling: renaming a
                    # folder moves its scripts too, which is not organize's.
                    if source.startswith("tree"):
                        notes["tree folder %s kept (the spellings say %s)" % (folder, mp.spell[folder])] += 1
                elif folder in mp.spell and key in follows:
                    # A follower shares its target's file: the tree's folder.
                    notes["follow rule into its target's tree folder %s (the spellings say %s)"
                          % (folder, mp.spell[folder])] += 1
                elif folder in mp.spell:
                    problems.append("%s [%s]: folder %s is a spelling of %s (%s)"
                                    % (t, name, folder, mp.spell[folder], source))
                if folder not in rev.folders and folder not in mp.declared and \
                        not source.startswith(("tree", "generated")):
                    problems.append("%s [%s]: folder %s is neither in the tree nor declared (%s)"
                                    % (t, name, folder, source))
            elif not source.startswith(("tree", "generated")):
                problems.append("%s [%s]: home %s is not the revision's (%s)" % (t, name, home, source))
        if feat and home not in feat and key in follows:
            # an override sent it to `stay` (round 3: a form whose item had no
            # home); its item has one now and it follows it
            notes["follow rule moves a tree record its override had sent to stay"] += 1
        elif feat and home not in feat and not source.startswith("override"):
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


def summary(rev, lines, notes):
    by_top = collections.Counter()
    by_source = collections.Counter()
    by_type = collections.defaultdict(collections.Counter)
    for t, _, _, home, source in lines:
        if home == UNPACK:
            top = UNPACK
        else:
            got = layout.split_home(rev, home)
            top = (got[0] if got else home).split("/")[0]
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


# ---- effective: the engine's values for a missed record's absent fields ----------------------
#
# `cachepack organize --missed=effective --effective <tsv>` states, for every
# server field a record leaves unstated (`organize.missed.tsv` of a keep run
# names them), the value the engine EFFECTIVELY has for it today: read from the
# behaviour checker's dump of the world's build (src/torirsserver/test/
# servcache_semantic.c: `npcdef`, `eparam`, `objreq`, `varp`, `inv`, `sym`), and
# spelled in the register's own value words (fields/<type>.ini `values`, the
# pack id tables' names). Where the raw engine value has no word, the word that
# BEHAVES the same is used, and why is the row's last column, naming the engine
# code that makes it the same:
#
#   facing -1      south: npc_spawn (torirs_server_world.c) faces an npc with
#                  facing < 0 TORIRSSERVER_FACE_SOUTH (6), and it is the only
#                  reader of the def's facing.
#   healthbar -2   the bar its size picks: npc_headbar_id (torirs_server_encode.c)
#                  substitutes healthbar_for_size(npc->size) for UNSET, and a
#                  change of type moves the size and the def together
#                  (npc_changetype_rehydrate), so the record's own size decides.
#   defaultmode    unstated: ToriRSServer_WorldNpcDefaultMode derives wander from
#                  a radius (nomove ? 0 : wanderrange) > 0, else none; patrol
#                  outranks both. The derived word stated gives the same mode.
#   anims -1       null: the npc's attack/block/death seq is the def's -1 either
#                  way (npc_spawn); `null` is -1, the params' declared default.
#   a param with no row: the param's declared default (`default=` of its
#                  `.param` block), which is what the script ops answer.
#
# A field no word reproduces gets the engine's own value and is listed (the row
# says `difference:`): stating it gives the record a def or a param row where it
# had none. The checker's differences after the build must be exactly those.

EFF_NPC_INT = {"attack": "att", "defence": "def", "strength": "str", "hitpoints": "hp", "ranged": "rng",
               "magic": "mag", "death_delay": "dd", "blocksight": "bs", "maxrange": "mx", "timer": "timer",
               "respawnrate": "resp", "nomove": "nm", "wanderrange": "wr", "param:attackrate": "ar",
               "param:huntrange": "hr", "param:attackrange": "arng"}
EFF_NPC_WORDS = {"blockwalk": ("bw", {0: "none", 1: "npc", 2: "all", 3: "player"}),
                 "moverestrict": ("mr", {0: "normal", 1: "blocked", 2: "blocked+normal", 3: "indoors",
                                         4: "outdoors", 5: "nomove", 6: "passthru"}),
                 "huntmode": ("hm", {0: "none", 1: "aggressive", 2: "aggressive_melee"}),
                 "retaliate": ("ret", {0: "no", 1: "yes"}), "hitsplat": ("hs", {0: "no", 1: "yes"}),
                 "forcemulti": ("fm", {0: "no", 1: "yes"}), "givechase": ("gc", {0: "no", 1: "yes"})}
EFF_FACING = {0: "northwest", 1: "north", 2: "northeast", 3: "west", 4: "east", 5: "southwest", 6: "south",
              7: "southeast"}
EFF_MODES = {0: "none", 1: "wander", 2: "patrol"}
# torirs_server_encode.c healthbar_for_size, by the names torirs_server_ids.c resolves.
EFF_BAR_FOR_SIZE = {4: "healthbar_standard_60", 5: "healthbar_standard_80", 6: "healthbar_standard_120",
                    7: "healthbar_standard_120", 8: "healthbar_standard_160", 9: "healthbar_standard_160"}
# The checker dump's `sym` kinds (enum ToriRSServerPackKind order).
EFF_SYM = {"npc": 0, "obj": 1, "loc": 2, "seq": 3, "spotanim": 4, "inv": 5, "varp": 6, "varbit": 7,
           "stat": 12, "param": 13, "hitsplat": 14, "healthbar": 15, "synth": 16, "enum": 17, "struct": 18,
           "dbrow": 20, "category": 21}
EFF_PARAM_REF = {"seq": "seq", "obj": "obj", "namedobj": "obj", "synth": "synth", "loc": "loc", "npc": "npc",
                 "spotanim": "spotanim", "struct": "struct", "enum": "enum", "stat": "stat", "inv": "inv",
                 "category": "category", "dbrow": "dbrow", "healthbar": "healthbar", "hitsplat": "hitsplat"}
EFF_INT_TYPES = ("int", "boolean", "coord", "char")


def eff_dump(path):
    """The checker dump's lines we read, keyed: names per sym kind, npcdef, eparam, objreq, varp, inv."""
    d = {"names": collections.defaultdict(dict), "ids": collections.defaultdict(dict), "npcdef": {},
         "eparam": {}, "objreq": {}, "varp": {}, "inv": {}}
    with open(path, encoding="latin-1") as f:
        for line in f:
            w = line.split()
            if not w:
                continue
            if w[0] == "sym":
                kind, rid, name = int(w[1]), int(w[2]), w[3]
                d["names"][kind][rid] = name
                d["ids"][kind][name] = rid
            elif w[0] == "npcdef":
                d["npcdef"][int(w[1])] = w[2:]
            elif w[0] == "npcdefault":
                d["npcdefault"] = w[2:]
            elif w[0] == "eparam":
                kind, rid = w[1].split(":")
                rest = line.rstrip("\n").split(" ", 2)[2]  # a string value may hold spaces
                d["eparam"][(kind, int(rid))] = {m.group(1): m.group(2) for m in
                                                 re.finditer(r"(\d+)=(.*?)(?= \d+=|$)", rest)}
            elif w[0] == "objreq":
                d["objreq"][int(w[1])] = [tuple(int(v) for v in x.split(":")) for x in w[2:]]
            elif w[0] == "varp" and w[1] != "slots":
                d["varp"][int(w[1])] = dict(zip(w[2::2], w[3::2]))
            elif w[0] == "inv":
                d["inv"][int(w[1])] = w[2:]
    return d


def eff_npcdef(words):
    """`hp 10 att 1 ... anims a b c ... mode 0/0 bonus ... patrol N ...` -> {name: [values]}."""
    out, name = {}, None
    for word in words:
        if re.match(r"^-?\d+(/\d+)?$", word) and name is not None:
            out[name].append(word)
        else:
            name = word
            out[name] = []
    return out


def eff_params(content, rev):
    """{param name: (type, declared default text)} from the files param.packsources names."""
    out = {}
    lst = os.path.join(content, "pack", rev, "param.packsources")
    for rel in read_list(lst):
        name, block = None, {}
        with open(os.path.join(content, rel), encoding="latin-1") as f:
            for line in list(f) + ["[]\n"]:
                s = line.strip()
                if s.startswith("["):
                    if name:
                        out[name] = (block.get("type", "int"), block.get("default", "default"))
                    name, block = s[1:-1], {}
                elif "=" in s and not s.startswith(COMMENT):
                    k, v = s.split("=", 1)
                    block[k] = v
    return out


def eff_sizes(content, rev):
    """{npc name: size} from the files npc.packsources names (a later stated size wins)."""
    out = {}
    for rel in read_list(os.path.join(content, "pack", rev, "npc.packsources")):
        name = None
        with open(os.path.join(content, rel), encoding="latin-1") as f:
            for line in f:
                s = line.strip()
                if s.startswith("[") and s.endswith("]"):
                    name = s[1:-1]
                elif name and s.startswith("size=") and s[5:].isdigit():
                    out[name] = int(s[5:])
    return out


def effective(content, rev, dump_path, missed_path):
    """[(type, name, field, line, why)] for every missed field of every missed record."""
    d = eff_dump(dump_path)
    params = eff_params(content, rev)
    sizes = eff_sizes(content, rev)
    names = d["names"]
    out, problems = [], []

    def ref_name(kind, value, what):
        v = int(value)
        if v == -1:
            return "null"
        n = names[EFF_SYM[kind]].get(v)
        if n is None:
            problems.append("%s: %s id %d has no name in the dump" % (what, kind, v))
            return str(v)
        return n

    def declared(pname, what):
        ptype, text = params.get(pname, (None, None))
        if ptype is None:
            problems.append("%s: param %s is declared by no file param.packsources names" % (what, pname))
            return "default"
        if text in ("default", ""):
            return "0" if ptype in EFF_INT_TYPES else "null"
        return text

    def param_value(kind, rid, pname, what):
        """The script ops' answer for a param of a record (no def param): the row, else the declared default."""
        pid = d["ids"][EFF_SYM["param"]].get(pname)
        ep = d["eparam"].get((kind, rid), {})
        if pid is not None and str(pid) in ep:
            raw = ep[str(pid)]
            if raw.startswith("s:"):
                return raw[2:], "the record's param row (dump)"
            ptype = params.get(pname, ("int", ""))[0]
            if ptype in EFF_PARAM_REF:
                return ref_name(EFF_PARAM_REF[ptype], raw, what), "the record's param row (dump)"
            return raw, "the record's param row (dump)"
        return declared(pname, what), "no row: the param's declared default"

    for _, row in rows(missed_path):
        t, name, fields = row[0], row[1], row[4]
        what = "%s [%s]" % (t, name)
        rid = d["ids"][EFF_SYM[t]].get(name)
        if rid is None:
            problems.append("%s: not in the dump's %s names" % (what, t))
            continue
        for field in fields.split(","):
            pname = field[6:] if field.startswith("param:") else None
            key = "param" if pname else field
            why = None
            value = None
            if t == "npc":
                nd = eff_npcdef(d["npcdef"].get(rid, []))
                if not nd:
                    problems.append("%s: no npcdef line in the dump" % what)
                    break
                # The dump writes the default for an npc with no def (dump_npcs).
                has_def = d["npcdef"][rid] != d.get("npcdefault")
                if field == "param:damagetype":
                    # The def's damagetype is bound (servercodec) and read by
                    # nothing in the engine; scripts read npc_param, which
                    # answers the param's declared default for these.
                    value, why = param_value("npc", rid, pname, what)
                    why = "same behaviour: the def's field has no reader; npc_param: " + why
                elif field in EFF_NPC_INT:
                    value, why = nd[EFF_NPC_INT[field]][0], "engine field (npcdef)"
                    if field == "param:attackrange":
                        pdecl = declared(pname, what)
                        if value != pdecl:
                            why = ("difference: npc_param(attackrange) answers %s (the engine's field, "
                                   "torirs_server_combat.c) where it answered the declared default %s; "
                                   "its script readers (elvarg.rs2, cox_minions.rs2, fightcave_selftest.rs2) "
                                   "ask their own npcs" % (value, pdecl))
                elif field in EFF_NPC_WORDS:
                    col, words = EFF_NPC_WORDS[field]
                    value, why = words[int(nd[col][0])], "engine field (npcdef)"
                elif field == "facing":
                    f = int(nd["face"][0])
                    value = EFF_FACING[f if f >= 0 else 6]
                    why = "engine field" if f >= 0 else ("same behaviour: facing -1 spawns south "
                                                         "(torirs_server_world.c npc_spawn)")
                elif field == "healthbar":
                    hb = int(nd["hb"][0])
                    if hb == -2:
                        size = sizes.get(name, 1)
                        value = EFF_BAR_FOR_SIZE.get(size, "healthbar_standard_30")
                        why = ("same behaviour: UNSET takes the bar of the npc's size %d "
                               "(torirs_server_encode.c npc_headbar_id/healthbar_for_size)" % size)
                    else:
                        value, why = ref_name("healthbar", hb, what), "engine field (npcdef)"
                elif field == "defaultmode":
                    mode, stated = (int(x) for x in nd["mode"][0].split("/"))
                    if stated:
                        value, why = EFF_MODES[mode], "engine field (npcdef)"
                    else:
                        radius = 0 if int(nd["nm"][0]) else int(nd["wr"][0])
                        derived = 2 if int(nd["patrol"][0]) > 0 else (1 if radius > 0 else 0)
                        value = EFF_MODES[derived]
                        why = ("same behaviour: unstated derives %s from the radius %d "
                               "(torirs_server_world.c ToriRSServer_WorldNpcDefaultMode)" % (value, radius))
                elif field == "patrol":
                    if int(nd["patrol"][0]) != 0:
                        problems.append("%s: a patrol the table does not state" % what)
                        continue
                    value, why = "empty", "engine field (npcdef)"
                elif field in ("param:attack_anim", "param:defend_anim", "param:death_anim"):
                    i = ("param:attack_anim", "param:defend_anim", "param:death_anim").index(field)
                    value, why = ref_name("seq", nd["anims"][i], what), "engine field (npcdef)"
                elif field == "param:death_drop":
                    value, why = ref_name("obj", nd["drop"][0], what), "engine field (npcdef)"
                elif field in ("param:attack_sound", "param:defend_sound", "param:death_sound"):
                    i = ("param:attack_sound", "param:defend_sound", "param:death_sound").index(field)
                    value, why = ref_name("synth", nd["snd"][i], what), "engine field (npcdef)"
                elif pname:
                    value, why = param_value("npc", rid, pname, what)
                else:
                    problems.append("%s: no engine reading for npc field %s" % (what, field))
                    continue
                if not has_def:
                    why += "; gains a def"
            elif t == "obj" and field == "levelrequire":
                req = d["objreq"].get(rid, [])
                if not req:
                    out.append((t, name, field, "levelrequire=empty", "engine: no requirement (objreq)"))
                for n, (stat, level) in enumerate(req, 1):
                    out.append((t, name, field, "levelrequire%d=%s,%d" % (n, ref_name("stat", stat, what), level),
                                "engine: the cache's requirement (objreq)"))
                continue
            elif pname and t in ("obj", "loc"):
                value, why = param_value(t, rid, pname, what)
            elif t == "varp":
                v = d["varp"].get(rid)
                words = {"transmit": ("transmit", "no", "yes"), "protect": ("protect", "no", "yes"),
                         "wholewrite": ("ww", "deny", "allow"), "wholeread": ("wr", "deny", "allow"),
                         "scope": ("perm", "temp", "perm")}
                if v is None or field not in words:
                    problems.append("%s: no engine reading for varp field %s" % (what, field))
                    continue
                col, off, on = words[field]
                value, why = (on if v[col] == "1" else off), "engine (varp)"
                if field == "scope" and value == "temp":
                    why = "engine (varp): not perm; temp and shared read alike (apply_varp_scope)"
            elif t == "inv":
                v = d["inv"].get(rid)
                cols = {"shared": 0, "restock": 1, "allstock": 2, "stackall": 3}
                if v is None:
                    problems.append("%s: no inv line in the dump" % what)
                    continue
                vals = dict(zip(v[0::2], v[1::2]))
                if field in ("restock", "allstock", "stackall"):
                    value, why = ("yes" if vals[field] == "1" else "no"), "engine (inv)"
                elif field == "scope":
                    value = "shared" if vals["shared"] == "1" else "perm"
                    why = ("engine (inv): shared %s; perm and temp read alike (torirs_server_servercodec.c "
                           "apply_inv_scope)" % vals["shared"])
                elif field == "stock":
                    if vals["stock"] != "0":
                        problems.append("%s: stock the table does not state" % what)
                        continue
                    value, why = "empty", "engine (inv)"
                else:
                    problems.append("%s: no engine reading for inv field %s" % (what, field))
                    continue
            else:
                problems.append("%s: no engine reading for %s field %s" % (what, t, field))
                continue
            # A missed field is one the cache does not state: a param the
            # server has and no client does, `server_param` (docs/ORGANIZE.md).
            line = "server_param=%s,%s" % (pname, value) if pname else "%s=%s" % (key, value)
            out.append((t, name, field, line, why))
    return out, problems


def write_effective(path, lines):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("type\tname\tfield\tline\twhy\n")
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
    p.add_argument("--require-homes", action="store_true",
                   help="a record left in _unpack is a problem (the dump is not kept by git)")
    e = sub.add_parser("effective", help="the engine's values for missed fields (--missed=effective)")
    e.add_argument("--content", required=True)
    e.add_argument("--rev", default="osrs243")
    e.add_argument("--dump", required=True, help="the behaviour checker's dump of the world's build")
    e.add_argument("--missed", required=True, help="organize.missed.tsv of a --missed=keep dry run")
    e.add_argument("--out", required=True)
    args = ap.parse_args(argv)
    if args.cmd == "effective":
        lines, problems = effective(args.content, args.rev, args.dump, args.missed)
        write_effective(args.out, lines)
        whys = collections.Counter(w.split(":")[0].split(";")[0] for *_, w in lines)
        gains = len({(t, n) for t, n, _, _, w in lines if w.endswith("gains a def")})
        print("organize_apply: effective: %d line(s) for %d record(s); %d npc(s) gain a def" % (
            len(lines), len({(t, n) for t, n, *_ in lines}), gains))
        for k, v in whys.most_common():
            print("  %s: %d" % (k, v))
        for pr in problems[:40]:
            print("organize_apply: " + pr)
        print("organize_apply: %d problem(s)" % len(problems))
        return 1 if problems else 0
    rev = Revision(args.content, args.rev)
    rev.cache_set = {t: set(v) for t, v in rev.cache.items()}
    mp = Mapping(None if args.mapping == "none" else args.mapping)
    lines, problems, notes = resolve(rev, mp)
    if args.require_homes:
        problems += ["%s [%s]: no home (%s): the dump is not kept, every record needs one" % (t, n, s)
                     for t, _, n, h, s in lines if h == UNPACK]
    if args.out:
        write_resolved(args.out, lines)
    if args.folder_renames:
        folder_renames(rev, mp, lines, args.folder_renames)
    print(summary(rev.rev, lines, notes))
    for pr in problems[:args.max_problems]:
        print("organize_apply: " + pr)
    if len(problems) > args.max_problems:
        print("organize_apply: ... and %d more" % (len(problems) - args.max_problems))
    print("organize_apply: %d problem(s)" % len(problems))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

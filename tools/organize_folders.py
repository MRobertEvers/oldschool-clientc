#!/usr/bin/env python3
"""Rename or merge a revision's feature folders, with every list line that
names their files.

    python3 tools/organize_folders.py plan --content <tree> --rev osrs243 \
        (--from F --to G)... | --spellings tools/organize_data/reconcile/area_spellings.tsv [--spelling-only] \
        [--repo <code checkout>] --out <plan dir>
    python3 tools/organize_folders.py apply --content <tree> --plan <plan dir>

`plan` touches nothing. For each (old folder -> new folder) of the revision
(scripts/<old>/<rev>/ -> scripts/<new>/<rev>/, tools/content_layout.py; a
feature inside the old one goes with it) the files to move are those the
revision's lists (pack/<rev>/*.packsources) name in the old feature: another
world's files are whatever its lists name and stay, and any list line naming a
moved file follows it. It writes:
  moves.tsv      every file: old path, new path, kind (records, script, other),
                 and `merge` when the new path exists already (a records
                 file's blocks are appended to it; a script that exists at both
                 paths is a conflict and the plan refuses)
  lists.tsv      every `.packsources` line (any world's) that names a moved
                 file: list, old line, new line
  refs.tsv       every other mention of an old folder path in the text files any
                 world's lists name and pack/'s own files, and (with --repo) in
                 the code checkout's tools, src and docs: file:line and the
                 text, for a person to change
  report.txt     the counts
`apply` performs a plan on a tree (moves, merges, list rewrites; lists stay
sorted, spawn.packsources keeps its load order, a comment below a list's header
stays above its path) and refuses when the tree no longer matches the plan.
"""

import argparse
import collections
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout  # noqa: E402

# The lists whose order is behaviour (tools/revconfig_lists.py ORDERED): kept
# line for line, never re-sorted.
ORDERED = ("spawn.packsources",)
RECORD_EXT = {"loc", "npc", "obj", "seq", "spotanim", "varp", "varbit", "varc", "enum", "struct", "param", "inv",
              "dbrow", "dbtable", "idk", "overlay", "underlay", "mapelement", "hitsplat", "healthbar"}
TEXT_EXT = (".rs2", ".constant", ".packsources", ".ini", ".md", ".txt", ".tsv", ".py", ".mk", ".c", ".h", ".sh",
            ".spawn", ".json", ".cfg") + tuple("." + e for e in RECORD_EXT)


def pairs_from(args):
    out = []
    for a, b in zip(args.from_ or [], args.to or []):
        out.append((a.strip("/"), b.strip("/"), "given"))
    if args.spellings:
        with open(args.spellings, encoding="utf-8") as f:
            next(f)
            for line in f:
                r = line.rstrip("\n").split("\t")
                if len(r) < 2 or r[0] == r[1]:
                    continue
                old, new = r[0], r[1]
                spelling = old.startswith("areas/") and new == "areas/area_" + old.split("/", 1)[1]
                if args.spelling_only and not spelling:
                    continue
                out.append((old, new, "spelling" if spelling else "merge"))
    return out


def constants(path):
    out = {}
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = re.match(r"^\s*\^(\w+)\s*=\s*(.*?)\s*(//.*)?$", line)
            if m:
                out[m.group(1)] = m.group(2)
    return out


def constant_clash(a, b):
    """The constant names two files both define with different values."""
    ca, cb = constants(a), constants(b)
    return sorted(k for k in set(ca) & set(cb) if ca[k] != cb[k])


def list_files(content):
    """{list path from the content root: [its lines, as written]} of every
    world's pack/<world>/*.packsources."""
    out = {}
    for world in content_layout.worlds(content):
        d = os.path.join(content, "pack", world)
        for f in sorted(os.listdir(d)):
            if f.endswith(".packsources"):
                with open(os.path.join(d, f), encoding="utf-8") as fh:
                    out["pack/%s/%s" % (world, f)] = [l.strip() for l in fh]
    return out


def named(lines):
    return [s for s in lines if s and not s.startswith(("//", "#", ";"))]


def plan(args):
    lists_of = list_files(args.content)
    # Every file a list names (any world's): what exists, for a merge.
    every = {p for lines in lists_of.values() for p in named(lines)}
    # The revision's files, by feature: those its own lists name.
    by_feature = collections.defaultdict(list)
    for lst, lines in sorted(lists_of.items()):
        if lst.split("/")[1] != args.rev:
            continue
        for p in named(lines):
            got = content_layout.split(p, [args.rev])
            if got and p not in by_feature[got[0]]:
                by_feature[got[0]].append(p)

    def files_of(old):
        """(path, the old feature's path to its file's feature, file) of each
        file of the revision in feature `old` or a feature inside it."""
        out = []
        for feature in sorted(by_feature):
            if feature == old or feature.startswith(old + "/"):
                for p in sorted(by_feature[feature]):
                    out.append((p, feature[len(old):], content_layout.split(p, [args.rev])[2]))
        return out
    pairs = [p for p in pairs_from(args) if files_of(p[0])]
    os.makedirs(args.out, exist_ok=True)
    moves, problems = [], []
    moved = {}
    per = collections.Counter()
    for old, new, why in pairs:
        for src, inner, name in files_of(old):
            dst = content_layout.home(new + inner, args.rev, name)
            per[(old, new)] += 1
            ext = name.rsplit(".", 1)[-1]
            kind = "records" if ext in RECORD_EXT else "script" if ext in ("rs2", "constant") else "other"
            exists = dst in every
            how = why
            if exists and name.endswith(".constant"):
                clash = constant_clash(os.path.join(args.content, src), os.path.join(args.content, dst))
                if clash:
                    problems.append("%s -> %s: both define %s differently" % (src, dst, ", ".join(clash)))
                kind = "constants"   # disjoint (or equal) constants: merged like records
            elif exists and kind != "records":
                # Two scripts of one name: a RuneScript file's name is not
                # what its triggers are found by, so the moved one is
                # renamed for the folder it came from.
                stem, ext2 = name.rsplit(".", 1)
                dst = content_layout.home(new + inner, args.rev, "%s_%s.%s" % (
                    stem, re.sub(r"\W", "_", old.split("/")[-1]), ext2))
                if dst in every:
                    problems.append("%s -> %s: a %s file exists at both paths" % (src, dst, kind))
                exists = False
                how = why + ",renamed"
            moves.append((src, dst, kind, "merge" if exists else "move", how))
            moved[src] = dst
    lists = []
    for lst, lines in sorted(lists_of.items()):
        for n, s in enumerate(lines, 1):
            if s in moved:
                lists.append((lst, n, s, moved[s]))
    olds = [p[0] for p in pairs]
    # A mention: the folder after `scripts/` (`scripts/areas/x/<rev>/...`, a
    # staged tree's `.../scripts/areas/x/`), or bare; a path that stops at the
    # folder (`"scripts/areas/x"`) too.
    pat = re.compile(r"(?:(?<=%s/)|(?<![A-Za-z0-9_/.\-]))(%s)(?=/|\")" % (
        re.escape(content_layout.SCRIPTS), "|".join(re.escape(o) for o in sorted(olds, key=len, reverse=True)))) \
        if olds else None
    refs = []

    def scan_file(path, label, rel):
        try:
            with open(path, encoding="utf-8", errors="replace") as fh:
                for n, line in enumerate(fh, 1):
                    if pat.search(line) and content_layout.SCRIPTS + "/" in line:
                        refs.append((label, rel, n, line.strip()[:200]))
        except OSError:
            pass

    def scan(top, label, skip_dirs):
        for dp, dn, fn in os.walk(top):
            dn[:] = [d for d in dn if not d.startswith(".") and d not in skip_dirs]
            for f in fn:
                if not f.endswith(TEXT_EXT):
                    continue
                path = os.path.join(dp, f)
                scan_file(path, label, os.path.relpath(path, top).replace(os.sep, "/"))
    if pat:
        # The content tree: the files the lists name, and pack/'s own (its
        # inis and notes; the lists are lists.tsv's).
        for p in sorted(every):
            if p.endswith(TEXT_EXT):
                scan_file(os.path.join(args.content, p), "content", p)
        for world in content_layout.worlds(args.content):
            d = os.path.join(args.content, "pack", world)
            for f in sorted(os.listdir(d)):
                if f.endswith(TEXT_EXT) and not f.endswith(".packsources"):
                    scan_file(os.path.join(d, f), "content", "pack/%s/%s" % (world, f))
        if args.repo:
            for sub in ("tools", "src", "docs", "3rd/rscache/tools"):
                scan(os.path.join(args.repo, sub), "repo:" + sub, {"build", "organize_data"})
    with open(os.path.join(args.out, "moves.tsv"), "w", encoding="utf-8", newline="\n") as f:
        f.write("old\tnew\tkind\taction\twhy\n")
        for m in moves:
            f.write("\t".join(m) + "\n")
    with open(os.path.join(args.out, "lists.tsv"), "w", encoding="utf-8", newline="\n") as f:
        f.write("list\tline\told\tnew\n")
        for l in lists:
            f.write("%s\t%d\t%s\t%s\n" % l)
    with open(os.path.join(args.out, "refs.tsv"), "w", encoding="utf-8", newline="\n") as f:
        f.write("where\tfile\tline\ttext\n")
        for r in refs:
            f.write("%s\t%s\t%d\t%s\n" % r)
    c = collections.Counter((m[4], m[2], m[3]) for m in moves)
    rep = ["organize_folders plan: %d folder pair(s), %d file(s) (%s), %d list line(s) in %d list(s), "
           "%d other mention(s) (%s), %d problem(s)" % (
               len(pairs), len(moves), ", ".join("%s %s %s %d" % (k + (v,)) for k, v in sorted(c.items())),
               len(lists), len({l[0] for l in lists}), len(refs),
               ", ".join("%s %d" % kv for kv in collections.Counter(r[0] for r in refs).items()), len(problems))]
    for (old, new), n in sorted(per.items()):
        rep.append("  %-32s -> %-36s %4d file(s)" % (old, new, n))
    rep += ["problem: " + p for p in problems]
    with open(os.path.join(args.out, "report.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(rep) + "\n")
    print("\n".join(rep))
    return 1 if problems else 0


def read_tsv(path):
    with open(path, encoding="utf-8") as f:
        next(f)
        return [l.rstrip("\n").split("\t") for l in f if l.strip()]


def apply(args):
    moves = read_tsv(os.path.join(args.plan, "moves.tsv"))
    lists = read_tsv(os.path.join(args.plan, "lists.tsv"))
    for src, dst, kind, action, why in moves:
        s = os.path.join(args.content, src)
        d = os.path.join(args.content, dst)
        assert os.path.isfile(s), "the tree no longer matches the plan: %s is gone" % src
        assert (action == "merge") == os.path.exists(d), "the tree no longer matches the plan: %s" % dst
    for src, dst, kind, action, why in moves:
        s = os.path.join(args.content, src)
        d = os.path.join(args.content, dst)
        if action == "merge":
            with open(s, encoding="utf-8") as fs:
                text = fs.read()
            with open(d, encoding="utf-8") as fd:
                into = fd.read()
            body = text.split("\n")
            # a records file's own header comment is dropped (its blocks are
            # kept); a constants file's comments say what its values are: kept
            while kind == "records" and body and (body[0].startswith("//") or not body[0].strip()):
                body.pop(0)
            # one blank line between the two, and the file ends as the moved one
            # did (the organizer's own form: a block, then a blank line), so a
            # later organize run finds nothing to rewrite
            ending = "\n" * max(1, len(text) - len(text.rstrip("\n")))
            with open(d, "w", encoding="utf-8", newline="\n") as fd:
                fd.write(into.rstrip("\n") + "\n\n" + "\n".join(body).rstrip("\n") + ending)
            os.remove(s)
        else:
            os.makedirs(os.path.dirname(d), exist_ok=True)
            os.rename(s, d)
    by_list = collections.defaultdict(dict)
    for lst, n, old, new in lists:
        by_list[lst][old] = new
    for lst, sub in by_list.items():
        p = os.path.join(args.content, lst)
        with open(p, encoding="utf-8") as f:
            lines = f.read().split("\n")
        head = []
        while lines and (lines[0].startswith("//") or not lines[0].strip()):
            head.append(lines.pop(0))
        # A comment below the header belongs to the path under it: it
        # travels with it.
        entries, notes = {}, []
        for l in lines:
            s = l.strip()
            if not s:
                continue
            if s.startswith("//"):
                notes.append(s)
                continue
            path = sub.get(s, s)
            entries.setdefault(path, [])
            entries[path] += notes
            notes = []
        # The load order: each renamed path in its line's place; a merged
        # file's line goes (the file it joined keeps its own place).
        paths = list(entries) if os.path.basename(lst) in ORDERED else sorted(entries)
        body = [n for path in paths for n in entries[path] + [path]] + notes
        with open(p, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(head + body) + "\n")
    # the old folders, emptied, go (deepest first; never the top folder)
    for d in sorted({os.path.dirname(m[0]) for m in moves}, key=lambda x: -x.count("/")):
        while "/" in d and os.path.isdir(os.path.join(args.content, d)) and \
                not os.listdir(os.path.join(args.content, d)):
            os.rmdir(os.path.join(args.content, d))
            d = os.path.dirname(d)
    print("organize_folders apply: %d file(s) moved or merged, %d list(s) rewritten" % (len(moves), len(by_list)))
    return 0


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("plan")
    p.add_argument("--content", required=True)
    p.add_argument("--rev", default="osrs243")
    p.add_argument("--from", dest="from_", action="append")
    p.add_argument("--to", action="append")
    p.add_argument("--spellings")
    p.add_argument("--spelling-only", action="store_true")
    p.add_argument("--repo")
    p.add_argument("--out", required=True)
    p = sub.add_parser("apply")
    p.add_argument("--content", required=True)
    p.add_argument("--plan", required=True)
    args = ap.parse_args(argv)
    return plan(args) if args.cmd == "plan" else apply(args)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

"""fixrefs.py PLAN CONTENT REPO [--check]: rewrite every mention of an old-spelling osrs243 folder path
(organize_folders plan's refs.tsv files, and a sweep of the repo and content text files) to the
canonical folder; the one renamed script by its new name. --check: only count what is left."""
import os, re, sys
plan, content, repo = sys.argv[1:4]
check = "--check" in sys.argv
pairs = []
renames = {}
with open(os.path.join(plan, "moves.tsv"), encoding="utf-8") as f:
    next(f)
    for line in f:
        old, new, kind, action, why = line.rstrip("\n").split("\t")
        if "copy" in why:   # a world's replaces/ copy: the same folder pair
            continue
        root = "server/scripts/osrs243/"
        o, n = old[len(root):], new[len(root):]
        if "renamed" in why:
            renames[o] = n
        po, pn = o.split("/")[0] + "/" + o.split("/")[1], n.split("/")[0] + "/" + n.split("/")[1]
        if (po, pn) not in pairs:
            pairs.append((po, pn))
olds = "|".join(re.escape(o.split("/", 1)[1]) for o, n in pairs)
canon = {o.split("/", 1)[1]: n for o, n in pairs}
PAT = re.compile(r"(?:(?<=osrs243/)|(?<=\$rev/)|(?<=\}/)|(?<=%%s/)|(?<=/replaces/)|(?<=/scripts/)|(?<![A-Za-z0-9_/.\-]))areas/(%s)(?=/[A-Za-z0-9_.]|\")" % olds)
TEXT = (".rs2", ".constant", ".md", ".txt", ".tsv", ".py", ".mk", ".c", ".h", ".sh", ".spawn", ".json", ".ini",
        ".loc", ".npc", ".obj", ".varp", ".varbit", ".inv", ".enum", ".seq", ".ladder", "makefile", ".expect", ".yml")
SKIP = {".git", "build", "backup", "OSRS-Content", "base-content", "node_modules", "organize_data"}
def walk(top):
    for dp, dn, fn in os.walk(top):
        dn[:] = [d for d in dn if d not in SKIP and not d.startswith("build_") and not d.startswith(".")]
        for f in fn:
            if f.endswith(TEXT):
                yield os.path.join(dp, f)
total = files = 0
for top in (content, repo):
    for p in walk(top):
        try:
            s = open(p, encoding="utf-8", newline="").read()
        except (UnicodeDecodeError, OSError):
            continue
        t = s
        for o, n in renames.items():
            t = t.replace(o, n)
        t, k = PAT.subn(lambda m: canon[m.group(1)], t)
        if t != s:
            files += 1
            total += k + sum(s.count(o) for o in renames)
            if not check:
                with open(p, "w", encoding="utf-8", newline="") as f:
                    f.write(t)
print("fixrefs: %s %d mention(s) in %d file(s)" % ("left" if check else "rewrote", total, files))

"""fixrefs2.py PLAN CONTENT REPO [--check]: like fixrefs.py for any folder pairs of a plan (moves.tsv):
a mention `<old>/(configs|scripts)/...` (bare, or after server/scripts/osrs243/) becomes `<new>/...`;
a renamed file by its new path."""
import os, re, sys
plan, content, repo = sys.argv[1:4]
check = "--check" in sys.argv
root = "server/scripts/osrs243/"
pairs, renames = {}, {}
for line in open(os.path.join(plan, "moves.tsv"), encoding="utf-8").read().splitlines()[1:]:
    old, new, kind, action, why = line.split("\t")
    if "copy" in why:   # a world's replaces/ copy: the same folder pair
        continue
    o, n = old[len(root):], new[len(root):]
    if "renamed" in why:
        renames[o] = n
    for cut in ("/configs/", "/scripts/"):
        if cut in o:
            pairs[o.split(cut)[0]] = n.split(cut)[0]
            break
olds = "|".join(re.escape(o) for o in sorted(pairs, key=len, reverse=True))
# after a path prefix: up to a folder's end too (`".../osrs243/trail"`); bare: only as a path
PAT = re.compile(r"(?:(?<=osrs243/)|(?<=/replaces/)|(?<=/scripts/))(%s)(?=/(?:configs|scripts)/|\")"
                 r"|(?<![A-Za-z0-9_/.\-])(%s)(?=/(?:configs|scripts)/)" % (olds, olds))
TEXT = (".rs2", ".constant", ".md", ".txt", ".tsv", ".py", ".mk", ".c", ".h", ".sh", ".spawn", ".json", ".ini",
        ".loc", ".npc", ".obj", ".varp", ".varbit", ".inv", ".enum", ".seq", ".ladder", "makefile", ".expect", ".yml")
SKIP = {".git", "build", "backup", "OSRS-Content", "base-content", "node_modules", "organize_data"}
total = files = 0
for top in (content, repo):
    for dp, dn, fn in os.walk(top):
        dn[:] = [d for d in dn if d not in SKIP and not d.startswith("build_") and not d.startswith(".")]
        for f in fn:
            if not f.endswith(TEXT):
                continue
            p = os.path.join(dp, f)
            try:
                s = open(p, encoding="utf-8", newline="").read()
            except (UnicodeDecodeError, OSError):
                continue
            t = s
            for o, n in renames.items():
                t = t.replace(o, n)
            t, k = PAT.subn(lambda m: pairs[m.group(1) or m.group(2)], t)
            if t != s:
                files += 1
                total += k + sum(s.count(o) for o in renames)
                if not check:
                    open(p, "w", encoding="utf-8", newline="").write(t)
print("fixrefs2: pairs %s; %s %d mention(s) in %d file(s)" % (pairs, "left" if check else "rewrote", total, files))

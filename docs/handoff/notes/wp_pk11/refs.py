"""For each no_record row of measure's TSV: how many listed source files
(scripts, constants, record files of every type) mention the name as a token."""
import os, re, sys, collections
tsv, content = sys.argv[1], sys.argv[2]
rows = [l.rstrip("\n").split("\t") for l in open(tsv)]
by_world = collections.defaultdict(list)
for r in rows:
    if r[2] == "no_record": by_world[r[0]].append(r)
TOK = re.compile(r"[A-Za-z0-9_]+")
out = open(tsv + ".refs", "w")
for w, items in by_world.items():
    want = {r[3] for r in items}
    hits = collections.Counter(); where = {}
    pdir = os.path.join(content, "pack", w)
    files = set()
    for f in os.listdir(pdir):
        if f.endswith(".packsources"):
            for l in open(os.path.join(pdir, f)):
                l = l.strip()
                if l and not l.startswith(("//", "#", ";")): files.add(l)
    for p in files:
        try: text = open(os.path.join(content, p), encoding="utf-8", errors="replace").read()
        except FileNotFoundError: continue
        for tok in set(TOK.findall(text)) & want:
            hits[tok] += 1; where.setdefault(tok, p)
    for r in items:
        out.write("\t".join(r + [str(hits[r[3]]), where.get(r[3], "")]) + "\n")
    used = sum(1 for r in items if hits[r[3]])
    per = collections.Counter((r[1], bool(hits[r[3]])) for r in items)
    print(w, "no_record", len(items), "referenced", used, dict(sorted(per.items())))

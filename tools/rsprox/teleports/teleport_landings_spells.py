#!/usr/bin/env python3
"""Per spellbook component and op: the recorded landing box, centre and counts."""
import collections, re, sys
rows = [l.rstrip("\n").split("\t") for l in open(sys.argv[1])]
g = collections.defaultdict(list)
for f in rows:
    if len(f) < 12: continue
    trig = f[3]
    m = re.search(r"if_button(\d)\] com=magic_spellbook:(\w+)", "[" + trig) or None
    m2 = re.search(r"com=magic_spellbook:(\w+) \(\d+:\d+\), op=(\d+)", trig)
    m1 = re.match(r"if_button(\d) com=magic_spellbook:(\w+)", trig)
    if m2: comp, op = m2.group(1), m2.group(2)
    elif m1: comp, op = m1.group(2), m1.group(1)
    else: continue
    g[(comp, op)].append((int(f[8]), int(f[9]), int(f[10]), f[0]))
for (comp, op), pts in sorted(g.items()):
    c = collections.Counter((x // 8, z // 8, l) for x, z, l, s in pts).most_common(1)[0][0]
    clu = [(x, z, l, s) for x, z, l, s in pts if l == c[2] and abs(x // 8 - c[0]) <= 1 and abs(z // 8 - c[1]) <= 1]
    xs = [p[0] for p in clu]; zs = [p[1] for p in clu]
    print(f"{comp:28s} op{op}  {len(clu):4d}x/{len({p[3] for p in clu}):3d}s  box {min(xs)}..{max(xs)},{min(zs)}..{max(zs)},{c[2]}  centre {(min(xs)+max(xs))/2:g},{(min(zs)+max(zs))/2:g}  (other {len(pts)-len(clu)})")

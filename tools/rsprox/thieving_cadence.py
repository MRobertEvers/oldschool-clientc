#!/usr/bin/env python3
"""Pickpocket cadence: attempt-to-attempt gaps (no fail between), and for each
attempt A whose previous attempt is A0, the click ticks in (A0, A]."""
import re, sys, collections
for path in sys.argv[1:]:
    tick=None; ev=[]
    for line in open(path, encoding="utf-8", errors="replace"):
        m = re.match(r"^\[(\d+)\]", line)
        if m: tick=int(m.group(1)); continue
        s=line.strip()
        if "You attempt to pick" in s: ev.append((tick,"A"))
        elif "You fail to pick" in s: ev.append((tick,"F"))
        elif re.match(r"\[opnpc\d", s): ev.append((tick,"c"))
        elif "You pick the" in s: ev.append((tick,"P"))
    gaps=collections.Counter(); shapes=collections.Counter()
    atts=[t for t,k in ev if k=="A"]; fails=set(t for t,k in ev if k=="F")
    clicks=[t for t,k in ev if k=="c"]
    for a0,a in zip(atts, atts[1:]):
        if any(a0 < f <= a for f in fails): continue
        gaps[a-a0]+=1
        cs=tuple(sorted(set(c-a0 for c in clicks if a0 < c <= a)))
        shapes[(a-a0, cs)]+=1
    print("==", path.rsplit("/",1)[-1], "gaps", sorted(gaps.items()))
    for k,v in shapes.most_common(12): print("   gap %d clicks at %s : %d" % (k[0], k[1], v))

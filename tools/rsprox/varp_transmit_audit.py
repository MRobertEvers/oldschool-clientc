#!/usr/bin/env python3
"""Every varp the recordings send (a varbit through its base varp), against our
effective `transmit`: each varp record osrs243's list names, whole in its home
(docs/ORGANIZE.md).

The tick log writes every varp write, sent or not, so a var written on the recorded
tick can still never reach the client. A varp nobody gave `transmit=yes` states
`transmit=no`: the Colosseum's wave clock, glory and modifier ranks were written
right and sent never (2026-10-24). Every row printed is a recorded var we do not
send: give its record `transmit=yes` (and its real scope).

    python3 tools/rsprox/varp_transmit_audit.py <transcript|@list>... [--after 30]
"""
import collections, os, re, sys
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CT = os.path.join(ROOT, "OSRS-Content", "osrs-content")
sys.path.insert(0, os.path.join(ROOT, "tools"))
from var_ids import var_ids  # noqa: E402
IDS = var_ids(CT)
vb = {}
import home_blocks  # noqa: E402  (tools/home_blocks.py)
for blk in re.split(r"^(?=\[)", home_blocks.revision_text(CT, "osrs243", "varbit"), flags=re.M):
    h = re.match(r"\[(varbit_\w+)\]", blk.strip()); b = re.search(r"basevar=(varp_\w+)", blk)
    if h and b and ("varbit", h.group(1)) in IDS and ("varp", b.group(1)) in IDS:
        vb[IDS[("varbit", h.group(1))]] = IDS[("varp", b.group(1))]
transmit = {}; gen = {}
for rel in home_blocks.listed(CT, "osrs243", "varp"):   # osrs243's varp records, whole in their homes
    for f in [rel]:
        p = os.path.join(CT, rel)
        for m in re.finditer(r"^\[(varp_\w*)\]\n(.*?)(?=^\[|\Z)", open(p, encoding="latin-1").read(), re.M | re.S):
            t = re.search(r"^transmit=(\w+)", m.group(2), re.M)
            if not t or ("varp", m.group(1)) not in IDS: continue
            d = gen if "generated" in f else transmit
            d[IDS[("varp", m.group(1))]] = t.group(1)
args = sys.argv[1:]; after = 30
if "--after" in args: i = args.index("--after"); after = int(args[i + 1]); del args[i:i + 2]
paths = []
for a in args:
    paths += [l.strip() for l in open(a[1:])] if a.startswith("@") else [a]
R = collections.Counter(); S = collections.defaultdict(set); name = {}
for p in paths:
    if not p or not os.path.exists(p): continue
    t = 0
    for l in open(p, errors="replace"):
        mm = re.match(r"^\[(\d+)\]", l)
        if mm: t = int(mm.group(1)); continue
        if t < after: continue
        m = re.search(r"\[(varp_small|varp_large|varbit)\] id=(\S+) \((\d+)\)", l)
        if not m: continue
        i = int(m.group(3)); vp = vb.get(i, -1) if m.group(1) == "varbit" else i
        R[vp] += 1; S[vp].add(p); name.setdefault(vp, set()).add(m.group(2))
for vp, n in sorted(R.items(), key=lambda x: (-len(S[x[0]]), -x[1])):
    eff = transmit.get(vp, gen.get(vp, "?"))
    if eff != "yes":
        print(f"{vp:6d} transmit={eff:3s} R={n:6d} ({len(S[vp])} sess)  {', '.join(sorted(name[vp]))[:110]}")

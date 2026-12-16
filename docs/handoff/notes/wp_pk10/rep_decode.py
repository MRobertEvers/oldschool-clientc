"""rep_decode.py A_DIR B_DIR: per type (configs/osrs243/all.<type> of two `cachepack unpack`s), records only in A,
only in B, and decoded-different."""
import os, sys
def blocks(p):
    out = {}; cur = None
    for line in open(p, encoding="latin1"):
        line = line.rstrip("\n")
        if line.startswith("["): cur = out.setdefault(line, []); continue
        if cur is not None and line and not line.startswith("//"): cur.append(line)
    return out
a, b = sys.argv[1], sys.argv[2]
for f in sorted(os.listdir(os.path.join(a, "configs/osrs243"))):
    if not f.startswith("all.") or f.count(".") != 1: continue
    pa, pb = os.path.join(a, "configs/osrs243", f), os.path.join(b, "configs/osrs243", f)
    if not os.path.exists(pb): print(f, "missing in B"); continue
    A, B = blocks(pa), blocks(pb)
    ona = [k for k in A if k not in B]; onb = [k for k in B if k not in A]
    ch = [k for k in A if k in B and A[k] != B[k]]
    if ona or onb or ch:
        print("%-14s %6d records A, %6d B: %d only in A, %d only in B, %d differ  e.g. %s %s" % (
            f, len(A), len(B), len(ona), len(onb), len(ch), ona[:2], ch[:2]))

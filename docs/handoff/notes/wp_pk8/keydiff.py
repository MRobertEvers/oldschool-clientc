"""keydiff.py A_DIR B_DIR [types]: per record ([name] blocks of configs/osrs243/all.<type>), the keys whose lines
differ between A (official decode) and B; counts per type/key: records with the key only in B, only in A, changed."""
import collections, os, sys
def blocks(path):
    out = {}; cur = None
    for line in open(path, encoding="latin1"):
        line = line.rstrip("\n")
        if line.startswith("["):
            cur = line; out[cur] = collections.defaultdict(list); continue
        if cur is None or not line or line.startswith("//"): continue
        k = line.split("=", 1)[0]
        if k in ("param", "server_param") and "=" in line:
            k = k + ":" + line.split("=", 1)[1].split(",", 1)[0]
        out[cur][k].append(line)
    return out
a, b = sys.argv[1], sys.argv[2]
types = sys.argv[3].split(",") if len(sys.argv) > 3 else ["loc", "npc", "obj"]
for t in types:
    A = blocks(os.path.join(a, "configs/osrs243/all." + t)); B = blocks(os.path.join(b, "configs/osrs243/all." + t))
    c = collections.Counter(); ex = {}
    recs = set()
    for r in set(A) | set(B):
        if r not in A or r not in B: c[("record", "only in " + ("B" if r in B else "A"))] += 1; continue
        for k in set(A[r]) | set(B[r]):
            x, y = A[r].get(k, []), B[r].get(k, [])
            if x == y: continue
            kk = k.split(":")[0] if k.startswith("param:") and False else k
            kind = "added" if not x or all(l.endswith("=default") for l in x) else ("removed" if not y else "changed")
            c[(kk, kind)] += 1; recs.add(r)
            ex.setdefault((kk, kind), (r, x[:2], y[:2]))
    print("== %s: %d record(s) differ" % (t, len(recs)))
    # fold params
    pc = collections.Counter()
    for (k, kind), n in sorted(c.items(), key=lambda kv: -kv[1]):
        if k.startswith("param:"): pc[kind] += n; pc[(kind, "names")] = pc.get((kind, "names"), 0) + 1; continue
        print("  %-24s %-8s %6d   e.g. %s %s -> %s" % (k, kind, n, *ex[(k, kind)]))
    for kind in ("added", "removed", "changed"):
        if pc[kind]: print("  %-24s %-8s %6d   (%d distinct param ids)" % ("param:*", kind, pc[kind], pc[(kind, "names")]))
    pk = [(k, kind, n) for (k, kind), n in c.items() if k.startswith("param:")]
    for k, kind, n in sorted(pk, key=lambda x: -x[2])[:12]:
        print("     %-22s %-8s %6d   e.g. %s %s -> %s" % (k, kind, n, *ex[(k, kind)]))

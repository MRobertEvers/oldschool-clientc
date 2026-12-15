"""enumrows.py <cache dir> <enum id>...: an enum record of index 2 group 8, as the server pack holds it:
its keys and values in stored order (decoded as OSRS enum opcodes 1-6)."""
import os, sys, struct, bz2, gzip
sys.path.insert(0, "/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk2")
import dat2hash
def container(cache, idx, grp):
    for i, g, size, raw in dat2hash.groups(cache, {(idx, grp)}):
        kind = raw[0]; n = struct.unpack(">I", raw[1:5])[0]
        return raw[5:5+n] if kind == 0 else bz2.decompress(b"BZh1" + raw[9:9+n]) if kind == 1 else gzip.decompress(raw[9:9+n])
class R:
    def __init__(s, b): s.b = b; s.p = 0
    def u(s, n): v = int.from_bytes(s.b[s.p:s.p+n], "big"); s.p += n; return v
    def i4(s): v = struct.unpack(">i", s.b[s.p:s.p+4])[0]; s.p += 4; return v
    def smart(s, big): 
        if big and s.b[s.p] & 0x80: return s.u(4) & 0x7fffffff
        return s.u(2) if big else s.u(2)
    def cstr(s):
        e = s.b.index(0, s.p); v = s.b[s.p:e].decode("latin-1"); s.p = e + 1; return v
def files_of(cache, grp):
    r = R(container(cache, 255, 2)); proto = r.u(1)
    if proto >= 6: r.u(4)
    flags = r.u(1); big = proto >= 7
    def cnt(): return (r.u(4) & 0x7fffffff) if (big and r.b[r.p] & 0x80) else r.u(2)
    n = cnt(); ids = []; acc = 0
    for _ in range(n): acc += cnt(); ids.append(acc)
    if flags & 1: r.p += 4 * n
    r.p += 4 * n
    if flags & 2: r.p += 64 * n
    if flags & 4: r.p += 8 * n
    r.p += 4 * n
    fc = [cnt() for _ in range(n)]
    fids = {}
    for g, c in zip(ids, fc):
        acc = 0; l = []
        for _ in range(c): acc += cnt(); l.append(acc)
        fids[g] = l
    return fids[grp]
def split(data, ids):
    n = len(ids); chunks = data[-1]; p = len(data) - 1 - chunks * n * 4
    sizes = [0] * n; table = R(data); table.p = p; per = []
    for c in range(chunks):
        acc = 0; row = []
        for f in range(n): acc += table.i4(); row.append(acc)
        per.append(row)
    out = {i: b"" for i in ids}; at = 0
    for c in range(chunks):
        for f in range(n): out[ids[f]] += data[at:at+per[c][f]]; at += per[c][f]
    return out
def decode(b):
    r = R(b); rows = []; meta = {}
    while True:
        op = r.u(1)
        if op == 0: break
        if op in (1, 2): meta[op] = r.u(1)
        elif op == 3: meta["default"] = r.cstr()
        elif op == 4: meta["default"] = r.i4()
        elif op in (5, 6):
            n = r.u(2)
            for _ in range(n): k = r.i4(); rows.append((k, r.cstr() if op == 5 else r.i4()))
        else: raise SystemExit("opcode %d" % op)
    return meta, rows
cache = sys.argv[1]
recs = split(container(cache, 2, 8), files_of(cache, 8))
for e in map(int, sys.argv[2:]):
    meta, rows = decode(recs[e])
    first = {}
    for k, v in rows: first.setdefault(k, v)
    print("enum %d: %d bytes, %d rows stored (ENUM_GETOUTPUTCOUNT), %d keys; first-match: %s" % (e, len(recs[e]), len(rows), len(first), ", ".join("%s=%s" % (k, first[k]) for k in sorted(first)[:8]) + (" ..." if len(first) > 8 else "") + ("; key 25=%s" % first.get(25) if e == 681 else "") + ("; key 24=%s" % first.get(24) if e in (255,1497,1505,5917,680) else "")))
if os.environ.get("CMP"):
    other = split(container(os.environ["CMP"], 2, 8), files_of(os.environ["CMP"], 8))
    for e in map(int, sys.argv[2:]):
        fa = {}; fb = {}
        for k, v in decode(recs[e])[1]: fa.setdefault(k, v)
        for k, v in decode(other[e])[1]: fb.setdefault(k, v)
        print("enum %d: first-match maps %s (%d vs %d keys)" % (e, "EQUAL" if fa == fb else "DIFFER", len(fa), len(fb)))

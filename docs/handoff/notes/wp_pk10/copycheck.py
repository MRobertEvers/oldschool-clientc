"""copycheck.py <content> <base keep> <new keep>: for each world's replaces/ copy listed, every record of the copy is
in the world's client and server config group (index 2) of the new build, and each record not changed by the world
(same block text as the official file) has the same bytes as the base build's."""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "enumrows.py")).read().split("cache = sys.argv[1]")[0])
content, base, new = sys.argv[1:4]
GROUP = {"enum": 8, "varp": 16, "loc": 6, "npc": 9, "obj": 10, "underlay": 1}
HDR = re.compile(r'^\[([^\]]+)\]\s*$')
def blocks(p):
    out = {}; cur = None
    for l in open(p, encoding="utf-8"):
        m = HDR.match(l)
        if m: cur = m.group(1); out[cur] = []; continue
        if cur and l.strip() and not l.strip().startswith("//"): out[cur].append(l.strip())
    return out
def ids(t):
    m = {}
    for l in open(os.path.join(content, "configs/osrs243/all.%s.compack" % t)):
        l = l.split("//")[0].strip()
        if "=" in l and l.split("=")[0].isdigit(): i, n = l.split("=", 1); m[n.strip()] = int(i)
    return m
cache = {}
def recs(keep, world, half, t):
    k = (keep, world, half, t)
    if k not in cache:
        d = os.path.join(keep, world, half); g = GROUP[t]
        cache[k] = split(container(d, 2, g), files_of(d, g))
    return cache[k]
for world in ("torirs", "torirs_extras"):
    for lst in sorted(os.listdir(os.path.join(content, "pack", world))):
        if not lst.endswith(".packsources") or lst.split(".")[0] not in GROUP: continue
        t = lst.split(".")[0]
        for line in open(os.path.join(content, "pack", world, lst)):
            p = line.strip()
            if "/replaces/" not in p or p.startswith("//"): continue
            official = "server/scripts/osrs243/" + p.split("/replaces/", 1)[1]
            cb, ob = blocks(os.path.join(content, p)), blocks(os.path.join(content, official))
            idt = ids(t); res = {"client": [0, 0, 0], "server": [0, 0, 0]}
            for name in cb:
                same = cb[name] == ob.get(name)
                for half in ("client", "server"):
                    nr = recs(new, world, half, t); br = recs(base, world, half, t)
                    i = idt.get(name)
                    if i is None or i not in br: continue   # not a record of this half (server-only)
                    r = res[half]; r[0] += 1
                    r[1] += i in nr
                    r[2] += nr.get(i) == br.get(i)
            print("%s %s: %d records (%d changed by the world); client %d/%d present, %d/%d bytes as the base build; server %d/%d present, %d/%d" % (
                world, p, len(cb), sum(cb[n] != ob.get(n) for n in cb),
                res["client"][1], res["client"][0], res["client"][2], res["client"][0],
                res["server"][1], res["server"][0], res["server"][2], res["server"][0]))

#!/usr/bin/env python3
"""pk10 step 1: records stated in more than one listed file, per world, per type."""
import os, sys, re, collections
root = sys.argv[1]  # content root (osrs-content)
worlds = sys.argv[2:] or ["osrs1", "osrs243", "torirs", "torirs_extras"]
hdr = re.compile(r'^\[([^\]]+)\]\s*$')
def classify(p, w):
    if p.startswith(f"configs/{w}/"): return "world-configs"
    if p.startswith(f"server/scripts/{w}/replaces/"): return "world-replaces"
    if p.startswith(f"server/scripts/{w}/"): return "world-scripts"
    m = re.match(r'(configs|server/scripts)/([^/]+)/', p)
    return f"{m.group(1)}:{m.group(2)}" if m else "other"
for w in worlds:
    pk = os.path.join(root, "pack", w)
    for f in sorted(os.listdir(pk)):
        if not f.endswith(".packsources") or f in ("script.packsources", "spawn.packsources"): continue
        typ = f[:-len(".packsources")]
        names = collections.defaultdict(list)
        odd = []
        nfiles = 0
        for ln, line in enumerate(open(os.path.join(pk, f)), 1):
            s = line.strip()
            if not s or s.startswith(("//", ";", "#")): continue
            if " " in s or "(" in s: odd.append((ln, s))
            p = s
            nfiles += 1
            fp = os.path.join(root, p)
            if not os.path.isfile(fp):
                odd.append((ln, "MISSING " + p)); continue
            for bl, bline in enumerate(open(fp, encoding="utf-8", errors="replace"), 1):
                m = hdr.match(bline)
                if m: names[m.group(1)].append((p, bl))
        multi = {n: v for n, v in names.items() if len(v) > 1}
        if not multi and not odd: continue
        cls = collections.Counter()
        for n, v in multi.items():
            files = sorted(set(p for p, _ in v))
            key = " + ".join(sorted(classify(p, w) for p in files)) if len(files) > 1 else "same-file x%d" % len(v)
            cls[key] += 1
        print(f"{w} {typ}: files {nfiles}, records {len(names)}, stated more than once {len(multi)}")
        for k, c in cls.most_common(): print(f"    {c:6d}  {k}")
        for n, v in sorted(multi.items())[:int(os.environ.get('SHOW','6'))]:
            print("       ", n, "  ".join(f"{p}:{l}" for p, l in v))
        for o in odd: print("    LIST", o)

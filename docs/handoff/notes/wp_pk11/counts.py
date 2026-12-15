import os, re, sys
c = sys.argv[1]
worlds = ["osrs1", "osrs243", "torirs", "torirs_extras"]
types = set()
data = {}
for w in worlds:
    d = os.path.join(c, "pack", w)
    for f in sorted(os.listdir(d)):
        if not f.endswith(".pack") or f.count(".") != 1 or f[0].isdigit():
            continue
        t = f[:-5]; types.add(t)
        pin = bare = 0
        for l in open(os.path.join(d, f), encoding="utf-8"):
            s = l.split("//")[0].strip()
            if not s or s[0] in ";#":
                continue
            s = s.split()[0]
            if re.match(r"^\d+=", s): pin += 1
            else: bare += 1
        data[(w, t)] = (pin, bare)
print("type".ljust(11) + "".join(w.rjust(22) for w in worlds))
tot = {w: [0, 0, 0] for w in worlds}
for t in sorted(types):
    row = t.ljust(11)
    for w in worlds:
        if (w, t) in data:
            p, b = data[(w, t)]; row += ("%d+%d" % (p, b)).rjust(22); tot[w][0] += p; tot[w][1] += b; tot[w][2] += 1
        else: row += "-".rjust(22)
    print(row)
print("files".ljust(11) + "".join(("%d tables %d+%d" % (tot[w][2], tot[w][0], tot[w][1])).rjust(22) for w in worlds))

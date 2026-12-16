"""pinned names whose id the world's built client does not hold (and client ids no pin names)."""
import os, sys, re
sys.path.insert(0, os.path.expanduser("~/mi-pk11/tools"))
import pack_revconfig_init as init
content, keep = sys.argv[1], sys.argv[2]
read = [f for n, f in vars(init).items() if callable(f) and (f.__doc__ or "").startswith("{index: {group id")][0]
for w in ("osrs1", "osrs243", "torirs", "torirs_extras"):
    inv = read(os.path.join(keep, w, "client"), content)[2]
    groups = {}
    f = os.path.join(content, "pack", w, "2_configs.pack") if w != "osrs1" else os.path.join(content, "configs", "osrs1", "groups.pack")
    if not os.path.isfile(f):
        f = os.path.join(content, "pack", "osrs243", "2_configs.pack")
    for l in open(f, encoding="utf-8"):
        m = re.match(r"^\s*(\d+)\s*=\s*(\w+)", l)
        if m: groups[m.group(2)] = int(m.group(1))
    for t, g in sorted(groups.items(), key=lambda x: x[1]):
        p = os.path.join(content, "pack", w, t + ".pack")
        if not os.path.isfile(p): continue
        held = inv.get(g, set())
        pins = {}
        for l in open(p, encoding="utf-8"):
            m = re.match(r"^(\d+)=(\S+)", l)
            if m: pins[int(m.group(1))] = m.group(2)
        miss = [(i, pins[i]) for i in sorted(pins) if i not in held]
        extra = [i for i in sorted(held) if i not in pins]
        if miss or extra:
            print("%-13s %-10s pinned %6d client %6d: %d pinned not in client %s; %d client ids no pin %s" % (
                w, t, len(pins), len(held), len(miss), miss[:8], len(extra), extra[:8]))
print("done")

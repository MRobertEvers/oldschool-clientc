"""Move the 8 world files out of replaces/: scripts/<p>/<w> -> server/scripts/<w>/<p>; the lists
name the new path in its sorted place, without the official-hash note."""
import os, sys
FILES = ["scripts/minigames/minigame_colosseum/torirs/colosseum.enum",
 "scripts/seasonal/torirs/halloween.varp",
 "scripts/general/torirs_extras/general.enum",
 "scripts/interface_chrome/torirs_extras/stats.enum",
 "scripts/interface_skill_guide/torirs_extras/skill_guide.enum",
 "scripts/minigames/minigame_pestcontrol/torirs_extras/pestcontrol.enum",
 "scripts/general/torirs_extras/general.varp",
 "scripts/skill_prayer/torirs_extras/prayer.varp"]
new = {}
for f in FILES:
    n = f.replace("/replaces/", "/", 1)
    if os.path.exists(n): sys.exit("EXISTS: %s" % n)
    os.makedirs(os.path.dirname(n), exist_ok=True); os.rename(f, n); new[f] = n
    d = os.path.dirname(f)
    while d and not os.listdir(d): os.rmdir(d); d = os.path.dirname(d)
for w in ("torirs", "torirs_extras"):
    for t in ("enum", "varp"):
        p = "pack/%s/%s.packsources" % (w, t)
        lines = open(p, encoding="utf-8").read().split("\n")
        head = [l for l in lines if l.startswith("//") and not l.startswith("// official-hash")]
        paths = [l for l in lines if l.strip() and not l.startswith(("//", ";", "#"))]
        paths = sorted(new.get(x, x) for x in paths)
        open(p, "w", encoding="utf-8", newline="\n").write("\n".join(head + paths) + "\n")
        print(p, sum(x in new.values() for x in paths), "world file(s)")

#!/usr/bin/env python3
"""Per stun in an RSProx transcript: stun tick S, click ticks after it, the first
pickpocket attempt after S, and the first player move after S."""
import re, sys
for path in sys.argv[1:]:
    ev = []  # (tick, kind, text)
    tick = None; inplayer = False
    for line in open(path, encoding="utf-8", errors="replace"):
        m = re.match(r"^\[(\d+)\]", line)
        if m: tick = int(m.group(1)); inplayer = False; continue
        s = line.strip()
        if s.startswith("[player_info]"): inplayer = True; continue
        if s.startswith("[npc_info") or (s.startswith("[") and not line.startswith("        ") and not s.startswith("[walk") and not s.startswith("[run") and not s.startswith("[sequence") and not s.startswith("[spotanim") and not s.startswith("[facing") and not s.startswith("[hit")):
            if not line.startswith("            "): inplayer = False
        if "You've been stunned" in s: ev.append((tick, "S", ""))
        elif "You attempt to pick" in s: ev.append((tick, "A", ""))
        elif re.match(r"\[opnpc\d", s): ev.append((tick, "c", s[1:8]))
        elif s.startswith("[move_gameclick") or s.startswith("[move_minimapclick"): ev.append((tick, "m", ""))
        elif inplayer and re.match(r"\[(walk|run|crawl|teleport)", s): ev.append((tick, "W", s[:60]))
    print("==", path.rsplit("/",1)[-1])
    stuns = [t for t, k, _ in ev if k == "S"]
    for S in stuns:
        after = [(t - S, k, x) for t, k, x in ev if S - 3 <= t <= S + 12 and k != "S"]
        print("S=%d " % S + " ".join("%+d%s%s" % (d, k, "" if k != "c" else x[-2:]) for d, k, x in after))

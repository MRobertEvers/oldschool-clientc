#!/usr/bin/env python3
"""Teleport-item landings from teleport_landings_scan.py output, keyed by the item
named in the trigger chain and the option taken (submenu subop, Rub-menu answer,
or the op). Usage: teleport_landings_items.py <scan.tsv>"""
import collections, re, sys
JEWEL = r"(amulet_of_glory|games_necklace|necklace_of_minigames|ring_of_dueling|necklace_of_passage|ring_of_life|xeric|drakan|chronicle|giantsoul|cowbell|sailor|ring_of_shadows|book_of_the_dead|ring_of_returning|digsite_pendant|ring_of_wealth|skills_necklace|combat_bracelet|burning_amulet|slayer_ring|ring_of_the_elements|pendant_of_ates|camulet|ectophial|enchanted_lyre|royal_seed_pod|mm2_royal|eternal_glory|quetzal_whistle|icon_of|ardougne_cloak|ardy_cape|karamja_gloves|morytania_legs|desert_amulet|fremennik_sea|explorers_ring|rada|kandarin_headgear|western_banner|varrock_armour|falador_shield|wilderness_sword|kourend|construct_cape|skillcape_|max_cape|music_cape|xeric_talisman)"
rows=[l.rstrip("\n").split("\t") for l in open(sys.argv[1])]
g=collections.defaultdict(list)
for f in rows:
    if len(f)<12: continue
    ch=f[11]
    parts=ch.split(" >> ")
    last=parts[-1]
    item=None
    for p in reversed(parts):
        m=re.search(r"obj=([a-z0-9_]+)",p)
        if m and re.search(JEWEL,m.group(1)): item=re.sub(r"_\d+$","",m.group(1)); break
    if not item: continue
    m=re.search(r"subop=(\d+)",last)
    if m: how="subop"+m.group(1)
    else:
        m=re.search(r"resume_pausebutton com=([a-z_0-9:]+).*sub=(\d+)",last)
        if m: how=m.group(1)+":"+m.group(2)
        else:
            m=re.search(r"op=(\d+)",last); how="op"+(m.group(1) if m else "?")
    g[(item,how)].append((int(f[8]),int(f[9]),int(f[10]),f[0]))
for k,pts in sorted(g.items()):
    c=collections.Counter((x//8,z//8,l) for x,z,l,s in pts).most_common(1)[0][0]
    clu=[p for p in pts if p[2]==c[2] and abs(p[0]//8-c[0])<=1 and abs(p[1]//8-c[1])<=1]
    if len(clu)<1: continue
    xs=[p[0] for p in clu]; zs=[p[1] for p in clu]
    print(f"{k[0]:34s} {k[1]:26s} {len(clu):4d}x/{len({p[3] for p in clu}):3d}s box {min(xs)}..{max(xs)},{min(zs)}..{max(zs)},{c[2]} (other {len(pts)-len(clu)})")

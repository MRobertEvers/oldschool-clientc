"""Round 4 reconciliation (batches 0500-0622): folders4.tsv, overrides4.tsv,
stem_rulings4.tsv, and the area_spellings.tsv row for Tourist Trap.

Rules (each override line says which):
  F  a folder agents proposed: accepted (>= 5 records, a real event/area) or
     mapped to the folder the tree already has; `areas/area_world` is no
     place: map labels go to general.
  P  a record an agent parked in general (or elsewhere) for want of a folder
     that exists: re-homed to it (fairy rings, beekeeper, gravedigger,
     Amoxliatl, Tapoyauik, adventure paths, Grimstone, snail quest).
  S  a family split between agents: one ruling per family from the evidence
     build (existing homes of the family, users); a record whose own users
     all live in the folder its agent chose keeps it.
"""
import collections, os, re
import common4 as c

A = c.answers()
ev = c.evidence()
sp = c.spellings()
tf = c.tree_folders()

# tree files per (folder, type) from the resolve over the organized tree
files = collections.defaultdict(collections.Counter)
fam_files = collections.defaultdict(collections.Counter)
for i, l in enumerate(open(c.HERE + "/../resolved_with_rules.tsv", encoding="utf-8")):
    if not i:
        continue
    t, _, n, h, src = l.rstrip("\n").split("\t")
    if h == "_unpack" or not h.startswith("server/scripts/osrs243/"):
        continue
    rel = h.split("/", 3)[3]
    if "/configs/" not in rel:
        continue
    f, fl = rel.split("/configs/", 1)
    files[(f, t)]["configs/" + fl] += 1


def canon(f):
    f = c.orec.home(f)
    return sp.get(f, f)


def file_for(folder, t, stem=None, prefer=None):
    have = files.get((folder, t), {})
    if prefer and prefer in have:
        return prefer
    if stem:
        for fl in have:
            if os.path.basename(fl).startswith(stem):
                return fl
    leaf = re.sub(r"^(area|quest|game|minigame|skill|boss|interface)_", "", folder.split("/")[-1])
    for s in (leaf, folder.split("/")[-1]):
        if "configs/%s.%s" % (s, t) in have:
            return "configs/%s.%s" % (s, t)
    return "configs/%s.%s" % (leaf, t)


def own_users_agree(key, folder):
    """The record's own users all live in `folder` (its agent's choice stands)."""
    uf = ev.get(key, {}).get("user_folders")
    if not uf:
        return False
    fs = {x.rsplit(" ", 1)[0] for x in uf}
    return fs == {folder}


# ---- F: proposed folders -------------------------------------------------
NEW_FOLDERS = {
    "macro_surprise_exam": "Surprise Exam random event (Mr Mordaut): the pattern_*_dummy item icons and the "
                           "Book of Knowledge reward; like the other macro_<event> folders",
    "macro_beekeeper": "Beekeeper random event: its npcs, outfit, start/destination varbits, bee position varps "
                       "and component varcs; like the other macro_<event> folders",
    "floors": "LostCity's scripts/floors: every overlay and underlay a map paints (LostCity overlay.flo/underlay.flo); "
              "ours overlay.overlay / underlay.underlay under configs/",
}
EXISTING = ["minigames/minigame_trouble_brewing", "minigames/minigame_adventurepaths", "bosses/boss_amoxliatl",
            "minigames/minigame_bingo", "areas/area_tapoyauik", "quests/quest_barbariantraining",
            "areas/area_deaths_office", "bosses/boss_gryphon", "macro_gravedigger", "transport_fairyrings"]
RENAMED = {"areas/area_world": "general"}                              # no such place: map labels                              # no such place: map labels

# ---- P and S: rulings (pattern, type filter or None, folder, file stem, why, policy, keep-own-users)
RULINGS = [
    (r"^(fairyrings_|fairy_ring|fairyring)", None, "transport_fairyrings", "fairy_rings",
     "fairy ring rows/icons; agents filed general for want of the folder (0500, 0552)", "P", True),
    (r"(^|_)beekeeper|^macro_bee", None, "macro_beekeeper", "beekeeper",
     "Beekeeper random event (0556, 0600, 0608, 0616 notes)", "P", False),
    (r"^(varp_)?macro_digger|^macro_gravedigger", None, "macro_gravedigger", "gravedigger",
     "Gravedigger random event; folder exists (0556, 0616 notes)", "P", False),
    (r"amoxliatl|frost_nagua", None, "bosses/boss_amoxliatl", "amoxliatl",
     "Amoxliatl boss; folder exists with the family (0580, 0584, 0588, 0592 notes)", "P", False),
    (r"tapoyauik", None, "areas/area_tapoyauik", "tapoyauik", "Tapoyauik dungeon; folder exists", "P", False),
    (r"^enum_481[0-3]$", "enum", "minigames/minigame_adventurepaths", "adventurepaths",
     "adventurer outfit enums named for adventure paths (0532 notes)", "P", False),
    (r"^grimstone_", None, "areas/area_grimstone", "grimstone", "Grimstone; folder exists (0544 notes)", "P", False),
    (r"^snailquest_", None, "quests/quest_shellofafriend", "shellofafriend",
     "round 3 merged snailquest into Shell of a Friend (0524 notes)", "P", False),
    (r"^tourtrap_", None, "quests/quest_desertrescue", "desertrescue",
     "Tourist Trap: LostCity's quest_desertrescue (0560 notes)", "P", False),
    (r"^skill_guide_", "dbrow", "interface_skill_guide", "skill_guide",
     "agents split 204/204; the table and 9 of 11 homed siblings live in interface_skill_guide", "S", False),
    (r"^rocko_", None, "general", "rocko",
     "round 3 ruled rocko_ general; 90 of 95 homed siblings there", "S", True),
    (r"^sangvesti_", None, "areas/area_vampyrium", "vampyrium",
     "agents split vampyrium 62 / castle_drakan 56; homed siblings vampyrium 28 (doors 29 is an aspect)", "S", True),
    (r"^(varbit_|varp_)?brut_", None, "quests/quest_barbariantraining", "barbariantraining",
     "Barbarian Training; round 3: items/anims/vars to the quest, brut_ locs stay with Ancient Cavern", "S", True),
    (r"^(varbit_|varp_)?(game_)?brew_|^human_drink_(red|blue)_rum|^steam_pump", None,
     "minigames/minigame_trouble_brewing", "trouble_brewing",
     "Trouble Brewing; 226 of 265 homed brew_ siblings there (0572, 0580, 0600, 0616 notes)", "S", True),
    (r"^gryphon_", None, "bosses/boss_gryphon", "gryphon",
     "20 of 27 homed gryphon_ siblings in boss_gryphon; dom/hunter answers came from names_records_of only",
     "S", True),
    (r"^(vfx_|varbit_|npc_)?rat_boss", None, "areas/area_misthalin_underground", "misthalin_underground",
     "Scurrius (rat_boss): all 19 homed siblings in area_misthalin_underground (0576, 0592, 0604 notes)", "S", True),
]


def ruling_for(t, n):
    for pat, tt, folder, stem, why, pol, keep in RULINGS:
        if (tt is None or tt == t) and re.search(pat, n):
            if pol == "S" and t == "loc" and stem == "barbariantraining":
                return None          # brut_ locs: Ancient Cavern (round 3)
            return folder, stem, why, pol, keep
    return None


over, applied = [], collections.Counter()
for key, a in sorted(A.items()):
    t, n = key
    old = canon(a["folder"])
    new = newfile = why = None
    r = ruling_for(t, n)
    if r:
        folder, stem, why0, pol, keep = r
        if folder != old and not (keep and own_users_agree(key, old)):
            new, why = folder, "%s %s" % (pol, why0)
            newfile = file_for(folder, t, stem)
    if new is None and old in RENAMED:
        new = RENAMED[old]
        why = "F %s -> %s" % (old, new)
        newfile = file_for(new, t, prefer=("configs/map_labels.mapelement" if t == "mapelement" else None)) \
            if new != "general" or t != "mapelement" else "configs/map_labels.mapelement"
    if new is None:
        continue
    applied[why.split(" ", 1)[0] + " " + (r[0] if r and why.startswith(("P", "S")) else new)] += 1
    over.append((t, a["id"], n, old, new, newfile, why[:160]))

os.makedirs(c.HERE + "/out", exist_ok=True)
with open(c.HERE + "/out/overrides4.tsv", "w", encoding="utf-8", newline="\n") as f:
    f.write("type\tid\tname\told_home_folder\tnew_home_folder\tnew_home_file\twhy\n")
    for o in over:
        f.write("\t".join(o) + "\n")

# folders4.tsv
count = collections.Counter()
for key, a in A.items():
    count[canon(a["folder"])] += 1
for o in over:
    count[o[3]] -= 1
    count[o[4]] += 1
with open(c.HERE + "/out/folders4.tsv", "w", encoding="utf-8", newline="\n") as f:
    f.write("folder\twhat it is\trecords_final_0500_0622\tmerges / proposals\tstatus\n")
    for folder, what in NEW_FOLDERS.items():
        f.write("%s\t%s\t%d\t%s\tnew\n" % (folder, what, count[folder],
                                           "proposal 0560/0561" if folder == "macro_surprise_exam" else
                                           "proposal 0600/0610" if folder == "macro_beekeeper" else
                                           "LostCity floors (rules_lostcity_tables.tsv)"))
    for folder in EXISTING:
        f.write("%s\talready a folder of the tree (accepted in rounds 1-3); the agents' taxonomy.md predated "
                "the organized tree\t%d\tproposed again in 0500-0622\texists\n" % (folder, count[folder]))
    f.write("quests/quest_touristtrap\tTourist Trap, a second folder for LostCity's quests/quest_desertrescue "
            "(both in the tree: 77 and 67 tourtrap_ records); round 4 files new tourtrap_ records to "
            "quest_desertrescue; a folder rename (touristtrap -> desertrescue) is recommended\t%d\tproposal 0550\t"
            "duplicate of quests/quest_desertrescue\n" % count["quests/quest_touristtrap"])
    f.write("areas/area_world\tnot a place: kingdom/region map labels go to general/osrs243/map_labels.mapelement"
            "\t0\tanswers 0552-0555\trejected\n")

with open(c.HERE + "/out/stem_rulings4.tsv", "w", encoding="utf-8", newline="\n") as f:
    f.write("pattern\thome_folder\thome_file\trecords_moved\tevidence\tcertainty\tpolicy\n")
    for pat, tt, folder, stem, why, pol, keep in RULINGS:
        moved = sum(1 for o in over if re.search(pat, o[2]) and (tt is None or o[0] == tt) and o[4] == folder)
        f.write("%s\t%s\tconfigs/<family file>\t%d\t%s%s\t%s\tR4%s\n" % (
            pat, folder, moved, why, "; a record whose own users all live in its agent's folder keeps it"
            if keep else "", "data" if pol == "S" else "folder", pol))

print("overrides4: %d" % len(over))
for k, v in sorted(applied.items(), key=lambda kv: -kv[1]):
    print("  %5d %s" % (v, k))
print("new folders:", {k: count[k] for k in NEW_FOLDERS})

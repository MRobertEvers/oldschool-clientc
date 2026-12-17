Batches 0435-0438 hold structs and varbits only (no objs/locs). Least sure decisions:
- Structs (0435, part of 0436): used only by unhomed enums/dbrows, so stay; only deadmanskull and interface_collection users filed.
- amenity_* varbits (0436): chose `sailing` (port amenity locs); alternative was stay or per-port areas. Bank-chest ones kept with the family despite interface_bank scripts.
- ahoy_ectotokens/grinder: chose skill_prayer (scripts) over quest_ghostsahoy (stem).
- ardougne_*/atjun_* diary vars: interface_diaries by stem; follows_owner pointed to ardougne_east for one.
- cluequest*: quest_xmarksthespot (scripts), though the main var is shared by five quests.
- champions_*: quest_championschallenge; alternative skill_construction (banner scripts).
- crab_trap_*: skill_hunter (script) not quest_crabquest (stem).
- arceuus_runestone: skill_mining; alternative areas/area_arceuus.
- Stayed: bas_*, aec, anl*, brew_*_bottle, br_tutorial, brut_miniquest, busy, chickenquest, current_hint_arrow, antifire_potion, arceuus_spellbook_unlocked.

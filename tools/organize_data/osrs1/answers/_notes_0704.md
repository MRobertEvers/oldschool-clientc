# Notes, batches 0704-0707 (osrs1 locs)

Least sure decisions:
- Unnamed multi-area scenery got general/configs/<family>.loc with the family taken from the nearest homed neighbour's name (broken_timber, oldlongtable, oldpileofbricks, timberdefence, grandfireplace_oldbrick, pineapple_plant_no_pineapples). These family names are placeholders; a real name is unknown. Ids 2733-2776 (37 records, many areas) are the weakest.
- Ids 3047-3096 (alkharid squares, neighbours general) went to minigames/game_duelarena because ids 3097+ are duel arena flags; alternative areas/area_alkharid.
- Ids 2452-2477 (3x3 per area, portals) went to skill_runecraft as mysterious ruins and rune portals, though their neighbours say grand tree.
- Ids 2020, 2021, 2118 (dead tree, whirlpool) to quest_waterfall; neighbours said kraken or scorpion catcher.
- Ids 3200-3202 to duel arena/castle wars by placement, over the viking-quest neighbours.
- Elemental workshop split: 3403-3405, 3423-3430 near quest_elementalworkshopii, 3407-3421 near quest_elemental_workshop; probably one quest.
- Ids 2714-2721 hoppers to skill_cooking (mill); 2291-2293 unnamed went general rather than agility.

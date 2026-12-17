Notes for batches 0592-0595 (spotanims and structs only; no varbits, objs or locs arrived).

- vfx_lowerniel_drakan_*: chose quests/quest_bloodmoonrises (records name it); alternative areas/area_castle_drakan, where the other vfx_drakan_* combos went.
- vfx_mahjarrat_*: all to quests/quest_deserttreasureii; alternative bosses/boss_dt2 (near ids) or quest_whileguthixsleeps.
- vfx_frost_nagua (Amoxliatl): no folder in the taxonomy, so areas/area_varlamore, low. Other agents' neighbours show bosses/boss_amoxliatl; reconcile.
- vfx_rat_boss (Scurrius): areas/varrock low; alternative skill_combat.
- Leagues structs split: relic perks (param_879, dbrows at general) to general league_relics.struct; XP/mastery/task structs and league settings to seasonal. Alternative: all seasonal.
- wyvern_skeleton_*: area_asgarnia_ice_cave, though wyvern_skeleton_travel_breath is also used by wintertodt script.
- Settings structs (param_1077/1078): interface_settings_side, although their enum users reach "colosseum" in names_records_of (noise).
- Combat path structs 689-704: skill_combat low; no owner found.
- World-region and website-link structs: interface_logout low.
- nature_spirit, mad_angel, maggot_king, wom_wall_crush: low guesses.

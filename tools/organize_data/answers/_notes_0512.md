# Notes, batches 0512-0515 (all dbrows)

- skill_features rows (about 1000, `skill_feature_<skill>_<thing>`): filed by the skill in the stem, to `<skill_folder>/configs/skill_features.dbrow`. Alternative: the quest/minigame/skill whose item the row names (cooking rows naming tbwt, cox, ghostsahoy, chompybird, fishing items). I chose the skill because the row is a skill-guide entry, not the item. Stem `defence` went to skill_combat (no defence folder). Those with no skill folder among names_records_of got medium.
- league_task_* (action table) and agility_shortcut_teleport_* (teleport_generic): `seasonal` (near ids and users), not general (table home) or skill_agility.
- food_cooked_karambwan: general (food_table home); alternative quest_tbwt or skill_cooking.
- maplink rows: the area of the source square, not ladders_stairs. maplink_0_40_150_6_26_up is low: src 40_150 (Yanille dungeon square) but dest 40_50, I used areas/area_ardougne_east. maplink_1_49_71 (lotr_ruins door) read as Lair of Tarn Razorlor.
- File names within homes (skill_features.dbrow, *_maplinks.dbrow, league_tasks.dbrow) are my invention; merge to existing files if reconciling.

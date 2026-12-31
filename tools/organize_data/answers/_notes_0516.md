# Notes, batches 0516-0519 (all dbrows)

- skill_features rows (about 1000): filed by name stem to the skill, not to interface_skill_guide (the table's home), per the "feature the row is about" rule. Alternative: keep them all in interface_skill_guide.
- hitpoints and ranged stems: no skill folder of their own, so skill_combat (confidence medium). Alternative: split by item type.
- Row file for skill rows is `configs/skill_features.dbrow` in each skill folder (new file name, topic file).
- league_task_* action rows: `seasonal` (near ids all seasonal; table home general). Alternative: general.
- bingo_rs_* reward_selection rows: general (family and table), though they name quest rewards.
- maplink rows: filed to the area/quest of the stairs, not ladders_stairs. The two 0_44_154 rows (taverly underground square, dest white wolf mountain) are low: could be area_white_wolf_mountain. lunar galleon stairs went to quest_lunardiplomacy (could be area_lunar_isle).
- Coordinates 0_43_71 unknown square; the loc name decided.

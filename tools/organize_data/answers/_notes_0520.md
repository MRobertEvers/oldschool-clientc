# Notes for batches 0520-0523 (all dbrows)

- skill_feature_* and skill_guide_* rows (about 1000): table home is interface_skill_guide (a scripts-only folder), but I filed each by the skill it is about, as the brief says for tables spanning many features (medium). Alternative: keep them all together in interface_skill_guide. Files: configs/skill_features.dbrow and configs/skill_guide.dbrow in each skill folder.
- No folder exists for attack, strength, defence, hitpoints or ranged: all go to skill_combat. The combat-icon row too. captains_log icon and all sailing rows go to `sailing`.
- maplink_* rows (4) went to ladders_stairs by table and family (medium). Some name a quest or area loc (grim_witch_ladder_up, lotr_ruins_door, sos_pest_portal); an area or quest home could be better.
- league_task_* (action table) to `seasonal` by family and near ids, although the table home is general.
- bingo_rs_7x7 to general (family and near agree), file configs/bingo.dbrow.
- cluehelper_* to minigames/game_trail, file configs/game_trail.dbrow (invented name; the folder's real file is unknown).
- poh_* and cape_rack_hotspot to skill_construction.

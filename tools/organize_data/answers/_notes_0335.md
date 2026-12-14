# Notes, batches 0335-0338

All 948 records are dbrows named cluehelper_* (clue-scroll helper table rows: coordinate, cryptic, emote, fairyring, hotcold, map, music, outfit, requirement_*, skillchallenge, combat_encounter). No other types occurred.

Least sure decisions:
1. Folder: I used minigames/game_trail (LostCity's clue-trail home, declared in folder_map.tsv and taxonomy "Merged: trail -> minigames/game_trail"). The alternative is the plain `trail` folder, which taxonomy lists with trail_* configs (7 dbrows). Reconcile if `trail` is the canonical name.
2. File: configs/game_trail.dbrow for all. Alternative: a topic file such as configs/cluehelper.dbrow, or one file per clue type.
3. cluehelper_requirement_* (obj/quest/stat), cluehelper_outfit_* and cluehelper_combat_encounter_* rows: no direct trail script or obj user, only other cluehelper dbrows; filed with the family at medium confidence.
4. cluehelper_skillchallenge_elite_* and hotcold_* rows are used by enums, not objs; same home.

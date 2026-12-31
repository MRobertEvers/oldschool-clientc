# Notes, batches 0504-0507 (all dbrows: 730 music rows, 46+17 slayer tasks, maplinks, league tasks, misc)

Method: music rows were filed by their `unlockhint` text (quest named -> that quest; boss/minigame -> its folder; place -> area), by a keyword table applied after reading every distinct hint.

Least sure:
- League task rows (`league_task_*`, table `action`, of_table general): filed to `seasonal` because all near ids live there, though each task is about an area or skill; alternative `general`.
- `greenman_mask_willow`: ent_totems (names_records_of 2) vs its siblings in `general`; chose ent_totems, low.
- `clue_seers_village_teleport` (teleport_generic): `seasonal` by near ids; alternative `minigames/game_trail`.
- Music with vague places: Warrens, Molch, Ice Path, Island of Stone, Mountain Camp, Gorak/Killerwatt plane, Maggot King, Yu'biusk, Old School Museum, Brine Rat Cavern, Dragontooth Island (all low). Observatory and Creature Creation also low.
- "Automatically"/"somewhere" tracks went to `interface_music`; ocean tracks (Ardent, Sunset, Barracuda...) to `sailing`.
- Maplinks: area of the loc beats ladders_stairs (skavid_cave2 -> Yanille by source square).
- Maplink rows have an empty name and id in the batch; copied as empty.

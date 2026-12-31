# Round 2 review

251 overrides over the 2,551 answers of batches 0041-0050; none touches a round-1 record. No `stay` is left in these ten batches.

## The 181 `stay` (P8)
- **Data (106, 33 stems):** pottery_* (34) to Tombs of Amascut (seq `pottery_tomb_bobbing01` is used by a `toa_zebak_pottery` loc); mah3_* (27) to Curse of Arrav (coa_ seqs used by mah3_ locs); luc2_* (8) to While Guthix Sleeps (73 siblings script there); chickenquest_ (4) to Recipe for Disaster; cowboss_ to Ides of Milk; bim_ to Below Ice Mountain; arcquest_; dov_; scar_ventriculus to DT2 (same squares as `dt2_scar_maze`); toms_fever to Cabin Fever; and a dozen singletons that follow a sibling's script folder. `mourning_stocks` goes to Mourning's End II only by sibling majority (87 vs 49 references).
- **Area fallback (4):** tk1_fairyhouse (area_gnome), goblin_cavewall_stalagmite (area_lostcity), max_rockslide (warriorsguild), favour_standing_torch (misthalin_underground).
- **General fallback (71):** the data names nothing: rocko_* (8: the one seq points to a synth `tcs` that no quest dbrow names), 4d_ torches, greybox_, bricks, figureheads, madmachine, gravestones, crystal_wall, bh_, and others. Listed in `stem_rulings2.tsv` with policy `P8 general`. Possible owner lookups: rocko_* (prison and customs office quest), bh_crane/portcullis, crystal_cluster.
- `rocko_*` and `crown_jewel_*`: the latter is sailing by dbrow `sailing_dock_the_crown_jewel`.

## P9
`area_spellings.tsv` maps 23 spellings. It reverses two round-1 choices: `trail` now maps to `minigames/game_trail` and `areas/taverly/dungeon` to `areas/area_dungeon`, as taxonomy.md and folder_map say. Round-1 overrides that used `trail` or `area_dungeon` are mapped by it. `quest_piratetreasure` (proposal 0047) is renamed `quest_piratestreasure` after the dbrow.

## P10 (62 moves to `general/configs/<family>.loc`)
runetemple_* (22; 11 areas, top area 14 of 66 known), fai_varrock_* (27; 15 areas, varrock 221 of 1,109), dorgesh_ (4), sarim_ (4), canafis, hos, piscarilius, shayzien (5). Applied only where a record's own placements span 2+ areas. wild1_..wild6_ stay (nearly all placements in the Wilderness); moss_covered_rock is already general. `lunar_*` kept (its two top areas are Lunar Isle surroundings) - owner may differ.

## P11
Kept: frost_moon_* (skill_combat scripts own the armour), brew_*, vc_, sw_, coa_, the dwarf cannon split (quest scenery / player cannon / Leagues copies). Changed: `biohazardlooserailing` to `area_combat_training` (placement high, sibling script folder), `raids_vial_elder_3` to CoX, `fortis_door_l_reverse_open` to Varlamore.

## Unsettled
- brew_* npcs (4 monkeys) sit in thegreatbrainrobbery while brew_ locs are in Rum Deal.
- `sw_zenyte_ring_enchanted_recoil` has a skill_combat script but stays with Soul Wars.
- P0: 10 name matches, all agree; the 2 display-only matches stay (door, runecraft ruin).

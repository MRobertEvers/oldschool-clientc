# Home folders of osrs243 (server/scripts/osrs243/<folder>/configs/)

Each record lives whole (client and server keys in one block) in ONE file under its home
folder's configs/. A home is where a person would look for the thing: the area it stands in,
the quest or minigame it belongs to, the skill it trains. Shared building blocks (seqs,
spotanims, enums, structs, params) go with the one record or feature that uses them.

File convention inside configs/: one file per topic and type, named for the folder
(`<area>.npc`, `<quest>.obj`) unless the folder already splits by topic; a new record goes
in the folder's existing file of its type (the most used one listed below).

A NEW folder is proposed only when no existing folder fits and at least five records share
the new home: an area by its in-game name (`areas/area_<name>`), a quest `quests/quest_<name>`,
a minigame `minigames/minigame_<name>`. Write it to the proposals file with one sentence.

SAME PLACE, TWO FOLDERS (answer with the `areas/area_<name>` one; the other merges into it):
- areas/alkharid = areas/area_alkharid
- areas/ardougne_east = areas/area_ardougne_east
- areas/area_karamja = areas/karamja
- areas/area_wilderness = areas/wilderness
- areas/area_wizard_tower = areas/wizard_tower

PER-ASPECT FOLDERS (doors, ladders_stairs, shop, shop_universal): homes ONLY for a record with no area, quest or minigame. A
shop keeper, a door or a ladder that stands in an area or belongs to a quest goes THERE.
SKILL THINGS (trees, rocks, fishing spots, altars, ranges, anvils, farming patches) go to
their skill folder even when placed in an area.

GENERIC creatures and people (one definition standing in many areas: cow, man, goblin,
guard, hill giant, hellhound) with real data (`real: 1`) go to `npc/configs/<family>.npc`
-- the npc folder already keeps per-family files (barbarian.npc, dark_wizard.npc,
highwayman.npc, skeleton_mage.npc ...): one file per family, named for the family. Without
real data they `stay`. A generic one that ALSO has a quest/area use keeps the specific home.
Generic objs (one item many features use: drop tables, shops) go to
`general/configs/<family>.obj`, generic scenery locs (placed in two or more areas) to
`general/configs/<family>.loc` (accepted by the owner, 2026-12-14); with no name and no real
data they `stay`.

PROPOSED AND ACCEPTED (declared folders; also in answers/_folders.tsv): reuse these names.
- bosses/boss_abyssal_sire -- The Abyssal Sire boss: its npcs and arena. [proposed (0000)]
- quests/quest_aluftaloft -- Aluft Aloft quest: its gnome cast and helpers. [proposed (0000)]
- minigames/minigame_barbarianassault -- Barbarian Assault minigame: its npcs, penance monsters and helpers. [proposed (0001)]
- areas/area_castle_drakan -- Castle Drakan area: its venators, sanguidae and crows. [proposed (0002)]
- quests/quest_championschallenge -- Champions' Challenge miniquest: its champion npcs. [proposed (0002)]
- minigames/minigame_clancup -- Clan Cup event: boss copies used in the clan cup arenas. [proposed (0002)]
- areas/area_darkmeyer -- Darkmeyer, the vampyre city (darkm_ npcs, 56_52 square) has no area folder. [proposed (0003)]
- minigames/minigame_deadman -- Deadman mode content (deadman_ npcs: guards, bankers, breach bosses) has no folder. [proposed (0003)]
- areas/area_daeyalt_mine -- Daeyalt Mine (dmine_ npcs placed 57_152) has no area folder. [proposed (0004)]
- minigames/minigame_dom -- Doom of Mokhaiotl boss encounter (dom_ npcs) has no folder. [proposed (0004)]
- areas/area_falador -- Falador town and farm: falador_* and fai_* people, guards, wildlife and the farm animals share this stem and placement. (same place as our areas/falador, which merges into it) [proposed (0006)]
- minigames/minigame_ent_totems -- The ent_totems_* family (spirit animals, ents, destinations, site variants) is one self-contained feature of 60+ records. [proposed (0006)]
- areas/area_fossil_island -- Fossil Island: roughly seventy fossil_* npcs (camp, pools, tar monsters, puffer fish, zygomites) share one stem and placement. [proposed (0007)]
- minigames/minigame_volcanic_mine -- The Volcanic Mine minigame: fossil_mining_boulder_* variants and the lava beast are its records (10). [proposed (0007)]
- minigames/minigame_gotr -- Guardians of the Rift minigame: gotr_* guardians, barriers, abyssal npcs (26 records). [proposed (0008)]
- areas/area_great_conch -- Great Conch island: the great_conch_hermit_crab and shell npcs (5 records). [proposed (0008)]
- areas/area_mos_leharmless -- Mos Le Harmless island fauna: the harmless_island_* animals (5 records), placed on the island squares. [proposed (0008)]
- bosses/boss_hueycoatl -- The Hueycoatl boss: twelve huey_* records (head phases, tail, body part, pet, seers) share one stem. [proposed (0009)]
- areas/area_myths_guild -- Myths' Guild: the myths_guild_* npcs (dog, Freja, Primula, Lutwidge, Ellen, adventurer) share one stem and the 38_44 square (6 records). [proposed (0014)]
- minigames/minigame_rat_pits -- Rat Pits minigame: the twelve pitrat_* pit rats (Ardougne, Keldagrim, Port Sarim, Varrock pits) share one stem and no folder. [proposed (0015)]
- areas/area_port_roberts -- Port Roberts: seven port_roberts_* npcs (bar patron, bartender, jail and market guards) share one stem. [proposed (0017)]
- bosses/boss_royal_titans -- Royal Titans boss: Branda, Eldric, their inactive forms, elemental summons and pets (8 records, stems rt_, rtbranda_, rteldric_). [proposed (0018)]
- quests/quest_generalsshadow -- General's Shadow miniquest: the shadow_maj_* npcs (bouncer, ghost, Khazard, scout, Sin Seer; 7 records) with a miniquest dbrow ref. [proposed (0019)]
- areas/area_slepe -- Slepe: about 50 slepe_* npcs (children, poor and posh villagers, sisters, lector, boatman) share one stem and the 57_51 to 58_52 squares. [proposed (0020)]
- minigames/minigame_soul_wars -- Soul Wars minigame on the Isle of Souls: soul_wars_* avatars, souls, barricades and tutorial npcs (about 28 records here). [proposed (0021)]
- minigames/minigame_tempoross -- Tempoross minigame: tempoross_* boss, pool, lobby and island npcs (about 24 records here). [proposed (0022)]
- areas/area_ferox_enclave -- Ferox Enclave Wilderness hub: the six wildy_hub_* npcs (acolytes, banker, Ferox, Sigismund, Camarst) share one stem and square 48_56. [proposed (0026)]
- quests/quest_birdsandthewasps -- The baw_* family (Farmer Bea, bee dealer, honey buzzards, wasp swarms; 15 records) belongs to the quest named by dbrow quest_birdsandthewasps. [proposed (0027)]
- areas/area_clan_hall -- Clan Hall: the 23 clan_hall_* bankers, gardeners and bartender variants share one stem. [proposed (0028)]
- areas/area_deepfin_point -- Deepfin Point: 15 deepfin_* dwarves, divers, Brikka and Durrik (its shop already exists as shop/deepfin_point). [proposed (0028)]
- quests/quest_crabquest -- The crab_* cast (main crab, cutscene crabs, flotsam, penguin; 13 records) is one self-contained new quest. [proposed (0028)]
- quests/quest_ruffsituation -- The dogq_* cast (Chase, stray dogs and puppies, goblins, outlaws) plus the shelter and adoptable dog pets it unlocks; named by its content code. [proposed (0028)]
- quests/quest_graveyard -- The graveyard_* family (Fremennik echoes, feast, warband, skeleton guards) is one self-contained quest cast of about 33 records. [proposed (0032)]
- minigames/minigame_mastering_mixology -- The Mastering Mixology minigame: mm_lab_supervisor and mm_lab_tech npcs (8 records) share one stem. [proposed (0033)]
- quests/quest_bloodmoonrises -- The sixth Myreque quest (myq6_ stem: Aranei, Sugadinti, Sarei, Veliaf, prisoners; dbrow quest_bloodmoonrises) has no folder; 140+ records share it. [proposed (0033)]
- minigames/minigame_pvptutorial -- The PvP tutorial (Pete Kayer): 75 pvptut_* npcs (tutor, bosses, sparring partners) are one self-contained feature. [proposed (0035)]
- areas/area_red_rock -- Red Rock (Sailing port): red_rock_* captain, engineer, sailors and workers (10 records) share one stem. [proposed (0035)]
- minigames/minigame_roguesden -- Rogues' Den minigame: roguesden_* guards, mazemaster and trader (5 records). [proposed (0035)]
- quests/quest_curseoftheemptylord -- The Curse of the Empty Lord miniquest: the secret_ghost and secret_ghost_* Mysterious ghosts (14 records here), used by dbrow miniquest_curseoftheemptylord. [proposed (0037)]
- quests/quest_writingsonthewall -- Writing on the Wall quest: the wotw_* cast (Betty, Hudson, soldiers, villagers; 16 records here), used by dbrow quest_writingsonthewall. [proposed (0040)]
- areas/area_wyrmscraig -- Wyrmscraig settlement: ten wyrmscraig_* villagers, nobles, shopkeepers and wyrmlings share one stem. [proposed (0040)]
- areas/area_abyss -- named from the world map label or worldmap map "abyss" [square table]
- areas/area_ancient_cavern -- named from the world map label or worldmap map "ancient cavern" [square table]
- areas/area_ape_atoll -- Ape Atoll (world map label; Maniacal monkey npcs for its dungeon) [square table]
- areas/area_ardent_ocean_underground -- named from the world map label or worldmap map "ardent ocean underground" [square table]
- areas/area_ardougne_underground -- named from the world map label or worldmap map "ardougne underground" [square table]
- areas/area_asgarnia_ice_cave -- named from the world map label or worldmap map "asgarnia ice cave" [square table]
- areas/area_braindeath_island -- named from the world map label or worldmap map "braindeath island" [square table]
- areas/area_burgh_de_rott -- named from the world map label or worldmap map "burgh de rott" [square table]
- areas/area_cam_torum -- named from the world map label or worldmap map "cam torum" [square table]
- areas/area_camdozaal -- named from the world map label or worldmap map "camdozaal" [square table]
- areas/area_corsair_cove -- named from the world map label or worldmap map "corsair cove" [square table]
- areas/area_desert_underground -- named from the world map label or worldmap map "desert underground" [square table]
- areas/area_digsite -- named from the world map label or worldmap map "digsite" [square table]
- areas/area_dwarven_mines -- named from the world map label or worldmap map "dwarven mines" [square table]
- areas/area_eagles_peak -- named from the world map label or worldmap map "eagles peak" [square table]
- areas/area_feldip_hills -- named from the world map label or worldmap map "feldip hills" [square table]
- areas/area_feldip_underground -- named from the world map label or worldmap map "feldip underground" [square table]
- areas/area_fremennik_isles -- named from the world map label or worldmap map "fremennik isles" [square table]
- areas/area_fremennik_slayer_cave -- named from the world map label or worldmap map "fremennik slayer cave" [square table]
- areas/area_ghorrock_prison -- named from the world map label or worldmap map "ghorrock prison" [square table]
- areas/area_harmony_island -- named from the world map label or worldmap map "harmony island" [square table]
- areas/area_hosidius -- named from the world map label or worldmap map "hosidius" [square table]
- areas/area_isle_of_souls -- named from the world map label or worldmap map "isle of souls" [square table]
- areas/area_kebos -- named from the world map label or worldmap map "kebos" [square table]
- areas/area_kebos_underground -- named from the world map label or worldmap map "kebos underground" [square table]
- areas/area_kourend_underground -- named from the world map label or worldmap map "kourend underground" [square table]
- areas/area_lassar_undercity -- named from the world map label or worldmap map "lassar undercity" [square table]
- areas/area_last_man_standing -- named from the world map label or worldmap map "last man standing" [square table]
- areas/area_lovakengj -- named from the world map label or worldmap map "lovakengj" [square table]
- areas/area_lunar_isle -- named from the world map label or worldmap map "lunar isle" [square table]
- areas/area_meiyerditch -- named from the world map label or worldmap map "meiyerditch" [square table]
- areas/area_menaphos -- Menaphos city (label) [square table]
- areas/area_misthalin_underground -- named from the world map label or worldmap map "misthalin underground" [square table]
- areas/area_mole_hole -- named from the world map label or worldmap map "mole hole" [square table]
- areas/area_mor_ul_rek -- named from the world map label or worldmap map "mor ul rek" [square table]
- areas/area_morytania_underground -- named from the world map label or worldmap map "morytania underground" [square table]
- areas/area_neypotzli -- named from the world map label or worldmap map "neypotzli" [square table]
- areas/area_northern_ocean_underground -- named from the world map label or worldmap map "northern ocean underground" [square table]
- areas/area_ourania_altar -- named from the world map label or worldmap map "ourania altar" [square table]
- areas/area_piscarilius -- named from the world map label or worldmap map "piscarilius" [square table]
- areas/area_piscatoris -- named from the world map label or worldmap map "piscatoris" [square table]
- areas/area_port_khazard -- named from the world map label or worldmap map "port khazard" [square table]
- areas/area_port_phasmatys -- named from the world map label or worldmap map "port phasmatys" [square table]
- areas/area_rellekka -- named from the world map label or worldmap map "rellekka" [square table]
- areas/area_shrouded_ocean_underground -- named from the world map label or worldmap map "shrouded ocean underground" [square table]
- areas/area_slayer_tower -- named from the world map label or worldmap map "slayer tower" [square table]
- areas/area_stranglewood -- named from the world map label or worldmap map "stranglewood" [square table]
- areas/area_stronghold_underground -- named from the world map label or worldmap map "stronghold underground" [square table]
- areas/area_sunset_ocean_underground -- named from the world map label or worldmap map "sunset ocean underground" [square table]
- areas/area_tarn_razorlor -- named from the world map label or worldmap map "tarn razorlor" [square table]
- areas/area_tirannwn -- named from the world map label or worldmap map "tirannwn" [square table]
- areas/area_tolnas_rift -- named from the world map label or worldmap map "tolnas rift" [square table]
- areas/area_tree_gnome_village -- named from the world map label or worldmap map "tree gnome village" [square table]
- areas/area_trollheim -- named from the world map label or worldmap map "trollheim" [square table]
- areas/area_unquiet_ocean_underground -- named from the world map label or worldmap map "unquiet ocean underground" [square table]
- areas/area_vampyrium -- named from the world map label or worldmap map "vampyrium" [square table]
- areas/area_varlamore_underground -- named from the world map label or worldmap map "varlamore underground" [square table]
- areas/area_waterbirth_island -- named from the world map label or worldmap map "waterbirth island" [square table]
- areas/area_western_ocean_underground -- named from the world map label or worldmap map "western ocean underground" [square table]
- areas/area_witchaven -- named from the world map label or worldmap map "witchaven" [square table]
- areas/area_woodcutting_guild -- named from the world map label or worldmap map "woodcutting guild" [square table]
- areas/area_yamas_lair -- named from the world map label or worldmap map "yamas lair" [square table]
- areas/area_dungeon -- translated from LostCity's folder [LostCity areas/area_taverly/dungeon]
- minigames/game_gamesroom/boardgames_draughts -- translated from LostCity's folder [LostCity minigames/game_gamesroom/boardgames_draughts]
- minigames/game_gamesroom/boardgames_runelink -- translated from LostCity's folder [LostCity minigames/game_gamesroom/boardgames_runelink]
- minigames/game_gamesroom/general -- translated from LostCity's folder [LostCity minigames/game_gamesroom/general]
- minigames/game_trail -- translated from LostCity's folder [LostCity minigames/game_trail]
Merged: bosses/boss_skotizo -> minigames/minigame_skotizo; minigames/minigame_barbassault -> minigames/minigame_barbarianassault; quests/quest_crab -> quests/quest_crabquest; quests/quest_dogq -> quests/quest_ruffsituation; quests/quest_impetuousimpulses -> minigames/minigame_puropuro; trail -> minigames/game_trail


(Rebuilt by tools/organize_unpack.py taxonomy from resolved.tsv: every folder records go to, with the records it will hold.)

| folder | what belongs there | records by type | files (records) |
|---|---|---|---|
| _explicit |  explicit | varc 197 | configs/varc_types.varc (197) |
| areas/alkharid | alkharid | varbit 2, varp 2 | configs/osman.varbit (2); configs/osman.varp (1); configs/tanner.varp (1) |
| areas/ardougne_east | ardougne east | npc 3, varp 1 | configs/necromancer_tower.npc (3); configs/wilderness_lever.varp (1) |
| areas/area_abyss | abyss | loc 37, seq 4, dbrow 1 | configs/abyss.loc (37); configs/abyss.seq (4); configs/abyss.dbrow (1) |
| areas/area_alkharid | alkharid | loc 60, npc 35, obj 20, varbit 19, seq 11, dbrow 8, mapelement 3, varp 3, inv 1 | configs/alkharid.loc (58); configs/alkharid.npc (32); configs/alkharid.obj (20); configs/alkharid.seq (11) |
| areas/area_ancient_cavern | ancient cavern | loc 147, seq 6, mapelement 4, dbrow 1 | configs/ancient_cavern.loc (147); configs/ancient_cavern.seq (6); configs/ancient_cavern.mapelement (4); configs/ancient_cavern.dbrow (1) |
| areas/area_ape_atoll | ape atoll | dbrow 5, loc 5, mapelement 3, npc 1 | configs/ape_atoll.dbrow (5); configs/ape_atoll.loc (5); configs/ape_atoll.mapelement (3); configs/ape_atoll.npc (1) |
| areas/area_arceuus | arceuus | loc 659, dbrow 128, npc 64, obj 39, seq 16, spotanim 7, mapelement 4, enum 1 | configs/arceuus.loc (659); configs/arceuus_stairs_maplinks.dbrow (125); configs/arceuus.npc (64); configs/arceuus.obj (39) |
| areas/area_ardent_ocean_underground | ardent ocean underground | loc 1, mapelement 1 | configs/ardent_ocean_underground.loc (1); configs/ardent_ocean_underground.mapelement (1) |
| areas/area_ardougne_east | ardougne east | npc 56, loc 36, inv 13, mapelement 7, obj 7, dbrow 6, varbit 2, seq 1 | configs/ardougne_east.npc (52); configs/ardougne_east.loc (29); configs/ardougne_east.inv (13); configs/ardougne_east.mapelement (7) |
| areas/area_ardougne_underground | ardougne underground | loc 7, mapelement 3, npc 3, seq 2, dbrow 1 | configs/ardougne_underground.loc (7); configs/ardougne_underground.mapelement (3); configs/ardougne_underground.npc (3); configs/ardougne_underground.seq (2) |
| areas/area_ardougne_west | ardougne west | npc 64, loc 20, dbrow 7, mapelement 1, seq 1 | configs/mourner.npc (26); configs/ardougne_west.npc (16); configs/ardougne_west.dbrow (7); configs/ardougne_west.loc (7) |
| areas/area_asgarnia_ice_cave | asgarnia ice cave | loc 97, seq 7, mapelement 6, spotanim 4, npc 3, dbrow 2 | configs/asgarnia_ice_cave.loc (97); configs/asgarnia_ice_cave.seq (7); configs/asgarnia_ice_cave.mapelement (6); configs/asgarnia_ice_cave.spotanim (4) |
| areas/area_barbarian_outpost | barbarian outpost | npc 3, mapelement 2, dbrow 1 | configs/barbarian_outpost.npc (3); configs/barbarian_outpost.mapelement (2); configs/barbarian_outpost.dbrow (1) |
| areas/area_braindeath_island | braindeath island | mapelement 3, dbrow 2 | configs/braindeath_island.mapelement (3); configs/braindeath_island.dbrow (2) |
| areas/area_brimhaven | brimhaven | loc 27, mapelement 14, npc 8, dbrow 6, inv 3 | configs/brimhaven.loc (27); configs/brimhaven.mapelement (14); configs/brimhaven.npc (8); configs/brimhaven.dbrow (6) |
| areas/area_burgh_de_rott | burgh de rott | loc 168, npc 11, varbit 10, seq 3, dbrow 1, inv 1, mapelement 1 | configs/burgh_de_rott.loc (168); configs/burgh_de_rott.npc (11); configs/burgh_de_rott.varbit (10); configs/burgh_de_rott.seq (3) |
| areas/area_burthorpe | burthorpe | npc 14, loc 11, dbrow 4, mapelement 2 | configs/troll_thrower.npc (13); configs/burthorpe.loc (11); configs/burthorpe.dbrow (4); configs/burthorpe.mapelement (2) |
| areas/area_cam_torum | cam torum | loc 234, npc 72, mapelement 9, seq 9, inv 4, dbrow 1, varbit 1 | configs/cam_torum.loc (234); configs/cam_torum.npc (72); configs/cam_torum.mapelement (9); configs/cam_torum.seq (9) |
| areas/area_camdozaal | camdozaal | loc 171, varbit 50, obj 34, seq 8, varp 8, mapelement 5, npc 4, param 4, spotanim 4, dbrow 1 | configs/camdozaal.loc (171); configs/camdozaal.varbit (50); configs/camdozaal.obj (34); configs/camdozaal.varp (8) |
| areas/area_camelot | camelot | npc 11, loc 2, dbrow 1, mapelement 1 | configs/camelot.npc (11); configs/camelot.loc (2); configs/camelot.dbrow (1); configs/camelot.mapelement (1) |
| areas/area_canifis | canifis | loc 75, obj 75, npc 47, spotanim 20, seq 8, dbrow 4, inv 4, mapelement 3 | configs/canifis.loc (75); configs/canifis.obj (75); configs/canafis_citizen.npc (35); configs/canifis.spotanim (20) |
| areas/area_castle_drakan | castle drakan | dbrow 412, loc 393, obj 100, varbit 73, spotanim 49, seq 42, npc 24, varp 21, dbtable 17, varc 2, mapelement 1 | configs/castle_drakan.loc (393); configs/castle_drakan.dbrow (380); configs/castle_drakan.obj (100); configs/castle_drakan.varbit (73) |
| areas/area_catherby | catherby | loc 9, npc 5, dbrow 2, mapelement 1 | configs/catherby.loc (9); configs/catherby.npc (5); configs/catherby.dbrow (2); configs/catherby.mapelement (1) |
| areas/area_clan_hall | clan hall | loc 126, struct 27, npc 26, param 21, obj 20, dbrow 10, seq 4, enum 2, dbtable 1, inv 1, mapelement 1, varbit 1, varc 1 | configs/clan_hall.loc (126); configs/clan_hall.struct (27); configs/clan_hall.npc (26); configs/clan_hall.param (21) |
| areas/area_combat_training | combat training | loc 8, npc 5, mapelement 2, varp 2, inv 1 | configs/combat_training.loc (7); configs/combat_training_camp.npc (5); configs/combat_training.mapelement (2); configs/combat_training.varp (2) |
| areas/area_corsair_cove | corsair cove | mapelement 1 | configs/corsair_cove.mapelement (1) |
| areas/area_daeyalt_mine | daeyalt mine | loc 108, npc 17, obj 2, seq 1, varbit 1 | configs/daeyalt_mine.loc (108); configs/daeyalt_mine.npc (17); configs/daeyalt_mine.obj (2); configs/area_daeyalt_mine.seq (1) |
| areas/area_darkmeyer | darkmeyer | loc 400, npc 81, seq 29, varbit 9, obj 5, mapelement 3, varp 2 | configs/darkmeyer.loc (400); configs/darkmeyer.npc (81); configs/darkmeyer.seq (29); configs/darkmeyer.varbit (7) |
| areas/area_deaths_office | deaths office | loc 65, varbit 3, seq 2, varp 1 | configs/deaths_office.loc (65); configs/deaths_office.varbit (3); configs/deaths_office.seq (2); configs/deaths_office.varp (1) |
| areas/area_deepfin_point | deepfin point | loc 23, npc 16, inv 2, mapelement 2, varbit 1 | configs/deepfin_point.loc (23); configs/deepfin_point.npc (16); configs/deepfin_point.inv (2); configs/deepfin_point.mapelement (2) |
| areas/area_desert | desert | loc 480, npc 55, seq 24, mapelement 21, dbrow 19, obj 9, varbit 2, enum 1, varc 1, varp 1 | configs/desert.loc (480); configs/desert.npc (52); configs/desert.seq (24); configs/desert.mapelement (21) |
| areas/area_desert_underground | desert underground | loc 25, mapelement 1 | configs/desert_underground.loc (25); configs/desert_underground.mapelement (1) |
| areas/area_digsite | digsite | loc 14, obj 9, dbrow 3, mapelement 3, npc 2, seq 1 | configs/digsite.loc (14); configs/digsite.obj (9); configs/digsite.dbrow (3); configs/digsite.mapelement (3) |
| areas/area_dungeon | dungeon | dbrow 4, loc 4, npc 4, obj 4 | configs/dungeon.dbrow (4); configs/taverly_dungeon.obj (4); configs/taverly_dungeon.npc (3); configs/taverly_dungeon.loc (2) |
| areas/area_dwarven_mines | dwarven mines | mapelement 5, dbrow 2, npc 2, loc 1 | configs/dwarven_mines.mapelement (5); configs/dwarven_mines.dbrow (2); configs/dwarven_mines.npc (2); configs/dwarven_mines.loc (1) |
| areas/area_eagles_peak | eagles peak | dbrow 1, mapelement 1 | configs/eagles_peak.dbrow (1); configs/eagles_peak.mapelement (1) |
| areas/area_falador | falador | loc 425, npc 105, seq 23, obj 11, dbrow 9, mapelement 8, enum 2 | configs/falador.loc (425); configs/falador.npc (104); configs/falador.seq (23); configs/falador.obj (11) |
| areas/area_feldip_hills | feldip hills | dbrow 5, npc 3, loc 2, mapelement 2 | configs/feldip_hills.dbrow (5); configs/feldip_hills.npc (3); configs/feldip_hills.loc (2); configs/feldip_hills.mapelement (2) |
| areas/area_feldip_underground | feldip underground | mapelement 4, npc 3 | configs/feldip_underground.mapelement (4); configs/feldip_underground.npc (3) |
| areas/area_ferox_enclave | ferox enclave | loc 121, npc 6, seq 3, varbit 3, dbrow 1, mapelement 1 | configs/ferox_enclave.loc (121); configs/ferox_enclave.npc (6); configs/ferox_enclave.seq (3); configs/ferox_enclave.varbit (3) |
| areas/area_fishing_platform | fishing platform | npc 15, loc 7, seq 3, dbrow 1, mapelement 1 | configs/fishing_platform.npc (15); configs/fishing_platform.loc (7); configs/fishing_platform.seq (3); configs/fishing_platform.dbrow (1) |
| areas/area_forthos | forthos | loc 50, obj 20, npc 15, spotanim 7, varbit 6, mapelement 4, dbrow 1 | configs/forthos.loc (50); configs/forthos.obj (20); configs/forthos.npc (10); configs/forthos.spotanim (7) |
| areas/area_fossil_island | fossil island | loc 613, obj 119, varbit 104, seq 93, npc 47, spotanim 19, mapelement 13, varp 7, enum 5, dbrow 3, varc 2 | configs/fossil_island.loc (613); configs/fossil_island.varbit (104); configs/fossil_island.seq (91); configs/area_fossil_island.obj (87) |
| areas/area_fremennik_isles | fremennik isles | loc 294, npc 14, seq 12, mapelement 6, dbrow 5, varbit 2 | configs/fremennik_isles.loc (294); configs/fremennik_isles.npc (14); configs/fremennik_isles.seq (12); configs/fremennik_isles.mapelement (6) |
| areas/area_fremennik_slayer_cave | fremennik slayer cave | mapelement 8, dbrow 2, loc 1 | configs/fremennik_slayer_cave.mapelement (8); configs/fremennik_slayer_cave.dbrow (2); configs/fremennik_slayer_cave.loc (1) |
| areas/area_ghorrock_prison | ghorrock prison | loc 148, mapelement 3, seq 1 | configs/ghorrock_prison.loc (148); configs/ghorrock_prison.mapelement (3); configs/ghorrock_prison.seq (1) |
| areas/area_gnome | gnome | loc 109, obj 62, npc 59, seq 39, dbrow 12, enum 8, mapelement 4, varbit 3, varp 3, spotanim 2 | configs/gnome.loc (94); configs/rometti.obj (60); configs/gnome.npc (59); configs/gnome.seq (37) |
| areas/area_godwars | godwars | loc 323, obj 194, seq 158, npc 87, spotanim 60, varbit 56, varp 25, dbrow 8, mapelement 6, varc 6, struct 4, enum 2 | configs/godwars.loc (323); configs/godwars.obj (194); configs/godwars.seq (127); configs/godwars.npc (87) |
| areas/area_great_conch | great conch | loc 161, mapelement 8, seq 7, inv 6, varbit 6, npc 5, varp 4 | configs/great_conch.loc (161); configs/great_conch.mapelement (8); configs/great_conch.inv (6); configs/great_conch.varbit (6) |
| areas/area_grimstone | grimstone | loc 12, npc 6, param 1, seq 1 | configs/grimstone.loc (12); configs/grimstone.npc (6); configs/grimstone.param (1); configs/grimstone.seq (1) |
| areas/area_guthixian_archive | guthixian archive | loc 765, seq 643, spotanim 410, varbit 205, dbrow 154, npc 106, varp 74, obj 33, varc 19, dbtable 14, healthbar 10, param 9, hitsplat 5, enum 4, inv 3, struct 1 | configs/guthixian_archive.loc (765); configs/guthixian_archive.seq (633); configs/guthixian_archive.spotanim (410); configs/guthixian_archive.varbit (204) |
| areas/area_harmony_island | harmony island | dbrow 2, mapelement 1 | configs/harmony_island.dbrow (2); configs/harmony_island.mapelement (1) |
| areas/area_heroes_guild | heroes guild | (declared) |  |
| areas/area_hosidius | hosidius | loc 251, npc 60, obj 35, varbit 32, mapelement 9, seq 5, struct 4, varp 4, dbrow 2, varc 1 | configs/hosidius.loc (251); configs/hosidius.npc (60); configs/area_hosidius.obj (35); configs/hosidius.varbit (32) |
| areas/area_isle_of_souls | isle of souls | loc 21, npc 5, varbit 3, mapelement 1 | configs/isle_of_souls.loc (21); configs/isle_of_souls.npc (5); configs/isle_of_souls.varbit (3); configs/isle_of_souls.mapelement (1) |
| areas/area_kalphite | kalphite | seq 47, loc 32, npc 11, spotanim 9, mapelement 7, obj 3, varbit 3, enum 2, dbrow 1 | configs/kalphite.seq (47); configs/kalphite.loc (31); configs/kalphite.npc (11); configs/kalphite.spotanim (9) |
| areas/area_karamja | karamja | loc 115, npc 28, varbit 28, dbrow 15, obj 15, inv 9, mapelement 8, seq 2, varp 2 | configs/karamja.loc (60); configs/karam_dungeon.loc (53); configs/karamja.npc (28); configs/karamja.varbit (28) |
| areas/area_kebos | kebos | loc 103, npc 32, varbit 25, seq 11, mapelement 7, dbrow 6, varp 4, obj 2 | configs/kebos.loc (103); configs/kebos.npc (32); configs/kebos.varbit (25); configs/kebos.seq (11) |
| areas/area_kebos_underground | kebos underground | loc 79, mapelement 7, npc 7, seq 1, varbit 1 | configs/kebos_underground.loc (79); configs/kebos_underground.mapelement (7); configs/kebos_underground.npc (7); configs/kebos_underground.seq (1) |
| areas/area_keldagrim | keldagrim | loc 251, npc 156, obj 55, varbit 23, seq 16, varp 7, mapelement 5, dbrow 2, inv 1 | configs/keldagrim.loc (251); configs/keldagrim.npc (156); configs/keldagrim.obj (55); configs/keldagrim.varbit (23) |
| areas/area_kingstown | kingstown | npc 43, loc 29, dbrow 21, mapelement 2, seq 1 | configs/kingstown.npc (43); configs/kingstown.loc (29); configs/kingstown_maplinks.dbrow (20); configs/kingstown.mapelement (2) |
| areas/area_kourend_underground | kourend underground | npc 38, loc 31, mapelement 10, seq 2 | configs/kourend_underground.npc (38); configs/kourend_underground.loc (31); configs/kourend_underground.mapelement (10); configs/kourend_underground.seq (2) |
| areas/area_lassar_undercity | lassar undercity | loc 626, mapelement 3, seq 2 | configs/lassar_undercity.loc (626); configs/lassar_undercity.mapelement (3); configs/lassar_undercity.seq (2) |
| areas/area_last_man_standing | last man standing | obj 222, varbit 170, loc 69, varp 36, mapelement 18, enum 14, npc 7, dbrow 1 | configs/last_man_standing.obj (222); configs/last_man_standing.varbit (170); configs/last_man_standing.loc (69); configs/last_man_standing.varp (36) |
| areas/area_lostcity | lostcity | loc 100, npc 8, mapelement 6, dbrow 2, seq 1 | configs/lostcity.loc (100); configs/lostcity.npc (8); configs/lostcity.mapelement (6); configs/lostcity.dbrow (2) |
| areas/area_lovakengj | lovakengj | loc 81, npc 27, varbit 26, varp 7, mapelement 6, dbrow 2 | configs/lovakengj.loc (81); configs/lovakengj.npc (27); configs/lovakengj.varbit (26); configs/lovakengj.varp (7) |
| areas/area_lumbridge | lumbridge | (declared) |  |
| areas/area_lunar_isle | lunar isle | loc 199, npc 56, obj 30, seq 25, inv 5, dbrow 4, spotanim 4, mapelement 2, varbit 1 | configs/lunar_isle.loc (199); configs/lunar_isle.npc (56); configs/lunar_isle.obj (30); configs/lunar_isle.seq (25) |
| areas/area_mage_arena | mage arena | loc 21, npc 13, obj 6, varp 6, varbit 5, enum 3, inv 3, dbrow 2, mapelement 2, seq 2, param 1, spotanim 1 | configs/mage_arena.loc (21); configs/mage_arena.npc (13); configs/mage_arena.obj (6); configs/mage_arena.varp (6) |
| areas/area_mausoleum | mausoleum | loc 47, mapelement 1 | configs/mausoleum.loc (47); configs/mausoleum.mapelement (1) |
| areas/area_meiyerditch | meiyerditch | loc 201, obj 9, npc 6, dbrow 4, mapelement 1 | configs/meiyerditch.loc (201); configs/meiyerditch.obj (9); configs/meiyerditch.npc (6); configs/meiyerditch.dbrow (4) |
| areas/area_menaphos | menaphos | npc 4, loc 2, mapelement 1 | configs/menaphos.npc (4); configs/menaphos.loc (2); configs/menaphos.mapelement (1) |
| areas/area_miscellania | miscellania | loc 55, npc 53, seq 12, varbit 6, dbrow 4, inv 3, mapelement 3 | configs/miscellania.loc (55); configs/miscellania.npc (53); configs/miscellania.seq (12); configs/miscellania.varbit (5) |
| areas/area_misthalin_underground | misthalin underground | loc 95, seq 23, mapelement 18, npc 13, spotanim 7, obj 3, varbit 2 | configs/misthalin_underground.loc (95); configs/misthalin_underground.seq (23); configs/misthalin_underground.mapelement (18); configs/misthalin_underground.npc (13) |
| areas/area_mole_hole | mole hole | loc 52, mapelement 1 | configs/mole_hole.loc (52); configs/mole_hole.mapelement (1) |
| areas/area_monastery | monastery | (declared) |  |
| areas/area_mor_ul_rek | mor ul rek | loc 74, npc 33, seq 3, dbrow 2, mapelement 2, enum 1, spotanim 1 | configs/mor_ul_rek.loc (74); configs/mor_ul_rek.npc (33); configs/mor_ul_rek.seq (3); configs/mor_ul_rek.dbrow (2) |
| areas/area_mortmyre | mortmyre | npc 26, loc 16, seq 10, dbrow 5, mapelement 5, varbit 2, varp 1 | configs/mortmyre.npc (26); configs/mortmyre.loc (16); configs/mortmyre.seq (10); configs/mortmyre.dbrow (5) |
| areas/area_morytania_underground | morytania underground | loc 59, mapelement 5, npc 3, seq 2, varbit 1 | configs/morytania_underground.loc (59); configs/morytania_underground.mapelement (5); configs/morytania_underground.npc (3); configs/morytania_underground.seq (2) |
| areas/area_mos_leharmless | mos leharmless | loc 66, npc 9, seq 5, dbrow 4, mapelement 3, obj 2 | configs/mos_leharmless.loc (66); configs/mos_leharmless.npc (9); configs/mos_leharmless.seq (5); configs/mos_leharmless.dbrow (4) |
| areas/area_myths_guild | myths guild | npc 7, obj 2, dbrow 1, inv 1, mapelement 1 | configs/myths_guild.npc (7); configs/myths_guild.obj (2); configs/myths_guild.dbrow (1); configs/myths_guild.inv (1) |
| areas/area_neypotzli | neypotzli | loc 348, mapelement 7, npc 3, seq 1 | configs/neypotzli.loc (348); configs/neypotzli.mapelement (7); configs/neypotzli.npc (3); configs/neypotzli.seq (1) |
| areas/area_northern_ocean_underground | northern ocean underground | loc 7, mapelement 6, npc 2 | configs/northern_ocean_underground.loc (7); configs/northern_ocean_underground.mapelement (6); configs/northern_ocean_underground.npc (2) |
| areas/area_ourania_altar | ourania altar | loc 8, mapelement 2, dbrow 1 | configs/ourania_altar.loc (8); configs/ourania_altar.mapelement (2); configs/ourania_altar.dbrow (1) |
| areas/area_paterdomus | paterdomus | loc 5, dbrow 1, mapelement 1, npc 1 | configs/paterdomus.loc (5); configs/paterdomus.dbrow (1); configs/paterdomus.mapelement (1); configs/paterdomus.npc (1) |
| areas/area_piscarilius | piscarilius | loc 261, npc 54, inv 17, mapelement 5, seq 2, dbrow 1, varbit 1 | configs/piscarilius.loc (261); configs/piscarilius.npc (54); configs/piscarilius.inv (17); configs/piscarilius.mapelement (5) |
| areas/area_piscatoris | piscatoris | dbrow 3, loc 2, mapelement 2 | configs/piscatoris.dbrow (3); configs/piscatoris.loc (2); configs/piscatoris.mapelement (2) |
| areas/area_port_khazard | port khazard | dbrow 2, mapelement 1, npc 1 | configs/port_khazard.dbrow (2); configs/port_khazard.mapelement (1); configs/port_khazard.npc (1) |
| areas/area_port_phasmatys | port phasmatys | loc 20, dbrow 3, mapelement 3 | configs/port_phasmatys.loc (20); configs/port_phasmatys.dbrow (3); configs/port_phasmatys.mapelement (3) |
| areas/area_port_roberts | port roberts | npc 35, loc 14, inv 10, varbit 4, mapelement 1, varp 1 | configs/port_roberts.npc (35); configs/port_roberts.loc (14); configs/port_roberts.inv (10); configs/port_roberts.varbit (3) |
| areas/area_port_sarim | port sarim | (declared) |  |
| areas/area_prifddinas | prifddinas | loc 418, obj 183, npc 75, varbit 23, dbrow 12, seq 8, varp 6, mapelement 5, enum 1, inv 1 | configs/prifddinas.loc (418); configs/prifddinas.obj (183); configs/prifddinas.npc (75); configs/prifddinas.varbit (21) |
| areas/area_quidamortem | quidamortem | loc 58, npc 4, dbrow 2, enum 2, mapelement 1 | configs/quidamortem.loc (58); configs/quidamortem.npc (4); configs/quidamortem.dbrow (2); configs/quidamortem.enum (2) |
| areas/area_red_rock | red rock | loc 25, npc 10, inv 4, mapelement 1 | configs/red_rock.loc (25); configs/red_rock.npc (10); configs/red_rock.inv (4); configs/red_rock.mapelement (1) |
| areas/area_rellekka | rellekka | loc 11, obj 8, dbrow 7, mapelement 5, npc 5 | configs/rellekka.loc (11); configs/area_rellekka.obj (8); configs/rellekka.dbrow (7); configs/rellekka.mapelement (5) |
| areas/area_seers | seers | loc 19, npc 15, mapelement 9, obj 9, dbrow 6, varp 2, seq 1, varbit 1 | configs/seers.npc (14); configs/mcgrubors_wood.loc (11); configs/seers.mapelement (9); configs/seers.dbrow (6) |
| areas/area_shayzien | shayzien | loc 455, npc 165, obj 126, mapelement 16, seq 10, varbit 8, dbrow 4, varp 1 | configs/shayzien.loc (455); configs/shayzien.npc (165); configs/shayzien.obj (126); configs/shayzien.mapelement (16) |
| areas/area_shilo | shilo | loc 68, npc 8, obj 6, mapelement 3, dbrow 2, varbit 1 | configs/shilo.loc (68); configs/shilo.npc (8); configs/shilo.obj (6); configs/shilo.mapelement (3) |
| areas/area_shrouded_ocean_underground | shrouded ocean underground | (declared) |  |
| areas/area_slayer_tower | slayer tower | loc 82, mapelement 5, seq 2, dbrow 1, npc 1 | configs/slayer_tower.loc (82); configs/slayer_tower.mapelement (5); configs/slayer_tower.seq (2); configs/slayer_tower.dbrow (1) |
| areas/area_slepe | slepe | loc 108, npc 86, obj 18, dbrow 2, mapelement 2, seq 2 | configs/slepe.loc (108); configs/slepe.npc (86); configs/slepe.obj (18); configs/slepe.dbrow (2) |
| areas/area_stranglewood | stranglewood | loc 334, mapelement 3, varbit 3, obj 2, varp 2, seq 1 | configs/stranglewood.loc (334); configs/stranglewood.mapelement (3); configs/stranglewood.varbit (3); configs/stranglewood.obj (2) |
| areas/area_stronghold | stronghold | loc 100, npc 58, obj 30, dbrow 23, varbit 19, seq 16, mapelement 8, varp 5, struct 1 | configs/stronghold.loc (100); configs/stronghold.npc (58); configs/stronghold.obj (30); configs/stronghold_maplinks.dbrow (19) |
| areas/area_stronghold_underground | stronghold underground | mapelement 4 | configs/stronghold_underground.mapelement (4) |
| areas/area_sunbleak_island | sunbleak island | loc 16 | configs/sunbleak_island.loc (16) |
| areas/area_sunset_ocean_underground | sunset ocean underground | loc 1, mapelement 1 | configs/sunset_ocean_underground.loc (1); configs/sunset_ocean_underground.mapelement (1) |
| areas/area_tapoyauik | tapoyauik | loc 115, varbit 3, seq 2, spotanim 1, varp 1 | configs/tapoyauik.loc (115); configs/tapoyauik.varbit (3); configs/tapoyauik.seq (2); configs/tapoyauik.spotanim (1) |
| areas/area_tarn_razorlor | tarn razorlor | loc 494, seq 48, npc 40, spotanim 17, obj 4, dbrow 2, mapelement 2, varbit 1 | configs/tarn_razorlor.loc (494); configs/tarn_razorlor.seq (48); configs/tarn_razorlor.npc (40); configs/tarn_razorlor.spotanim (17) |
| areas/area_taverly | taverly | loc 35, mapelement 17, npc 9, dbrow 2, seq 1 | configs/taverly.loc (35); configs/taverly.mapelement (17); configs/taverly.npc (9); configs/taverly.dbrow (2) |
| areas/area_tirannwn | tirannwn | loc 34, npc 12, mapelement 10, dbrow 9 | configs/tirannwn.loc (34); configs/tirannwn.npc (12); configs/tirannwn.mapelement (10); configs/tirannwn.dbrow (9) |
| areas/area_tlati | tlati | loc 178, npc 23, mapelement 6, obj 4, varbit 2, dbrow 1 | configs/tlati.loc (178); configs/tlati.npc (23); configs/tlati.mapelement (6); configs/tlati.obj (4) |
| areas/area_tolnas_rift | tolnas rift | dbrow 4, mapelement 4 | configs/tolnas_rift.dbrow (4); configs/tolnas_rift.mapelement (4) |
| areas/area_tree_gnome_village | tree gnome village | mapelement 1 | configs/tree_gnome_village.mapelement (1) |
| areas/area_trollheim | trollheim | mapelement 7, dbrow 5, loc 3 | configs/trollheim.mapelement (7); configs/trollheim.dbrow (5); configs/trollheim.loc (3) |
| areas/area_trollweiss | trollweiss | obj 7, dbrow 3, loc 2, mapelement 2 | configs/trollweiss.obj (7); configs/trollweiss.dbrow (2); configs/trollweiss.loc (2); configs/trollweiss.mapelement (2) |
| areas/area_unquiet_ocean_underground | unquiet ocean underground | loc 36, varbit 15, varp 1 | configs/unquiet_ocean_underground.loc (36); configs/unquiet_ocean_underground.varbit (15); configs/unquiet_ocean_underground.varp (1) |
| areas/area_vampyrium | vampyrium | loc 564, varbit 75, dbrow 63, obj 40, npc 14, seq 13, varp 8, mapelement 5, enum 1 | configs/vampyrium.loc (564); configs/vampyrium.varbit (75); configs/vampyrium.dbrow (63); configs/vampyrium.obj (40) |
| areas/area_varlamore | varlamore | loc 1906, npc 464, obj 83, seq 66, varbit 52, mapelement 41, dbrow 24, varp 16, dbtable 1, inv 1, spotanim 1 | configs/varlamore.loc (1891); configs/varlamore.npc (425); configs/varlamore.obj (83); configs/varlamore.seq (58) |
| areas/area_varlamore_underground | varlamore underground | loc 149, mapelement 1 | configs/varlamore_underground.loc (149); configs/varlamore_underground.mapelement (1) |
| areas/area_varrock | varrock | (declared) |  |
| areas/area_vt | vt | mapelement 1 | configs/vt.mapelement (1) |
| areas/area_waterbirth_island | waterbirth island | loc 66, mapelement 13, npc 11, seq 5, dbrow 4, varbit 1 | configs/waterbirth_island.loc (66); configs/waterbirth_island.mapelement (13); configs/waterbirth_island.npc (11); configs/waterbirth_island.seq (5) |
| areas/area_western_ocean_underground | western ocean underground | loc 35, mapelement 3 | configs/western_ocean_underground.loc (35); configs/western_ocean_underground.mapelement (3) |
| areas/area_white_wolf_mountain | white wolf mountain | loc 19, npc 8, dbrow 2, mapelement 1 | configs/white_wolf_mountain.loc (19); configs/white_wolf_mountain.npc (8); configs/white_wolf_mountain.dbrow (2); configs/white_wolf_mountain.mapelement (1) |
| areas/area_wilderness | wilderness | loc 424, obj 39, dbrow 32, mapelement 32, npc 31, varbit 13, spotanim 9, seq 7, varp 3, varc 1 | configs/wilderness.loc (424); configs/wilderness.obj (37); configs/wilderness.mapelement (32); configs/wilderness.dbrow (31) |
| areas/area_witchaven | witchaven | dbrow 2, mapelement 1 | configs/witchaven.dbrow (2); configs/witchaven.mapelement (1) |
| areas/area_wizard_tower | wizard tower | loc 46, npc 8, dbrow 1, mapelement 1, varbit 1 | configs/wizard_tower.loc (46); configs/wizard_tower.npc (8); configs/ambient_sfx.dbrow (1); configs/wizard_tower.mapelement (1) |
| areas/area_woodcutting_guild | woodcutting guild | loc 4, npc 4, mapelement 1 | configs/woodcutting_guild.loc (4); configs/woodcutting_guild.npc (4); configs/woodcutting_guild.mapelement (1) |
| areas/area_wyrmscraig | wyrmscraig | obj 196, loc 122, npc 10, seq 7, varbit 7, mapelement 4, inv 2, varp 2, dbrow 1 | configs/wyrmscraig.obj (190); configs/wyrmscraig.loc (122); configs/wyrmscraig.npc (10); configs/wyrmscraig.seq (7) |
| areas/area_yamas_lair | yamas lair | varbit 69, loc 19, varp 12, dbrow 1, mapelement 1 | configs/yamas_lair.varbit (69); configs/yamas_lair.loc (19); configs/yamas_lair.varp (12); configs/yamas_lair.dbrow (1) |
| areas/area_yanille | yanille | npc 40, loc 20, mapelement 11, dbrow 9, obj 3 | configs/ogre.npc (20); configs/yanille.npc (19); configs/yanille.loc (13); configs/yanille.mapelement (11) |
| areas/barbarian_village | barbarian village | loc 67, varbit 6, npc 3, dbrow 1, mapelement 1, varp 1 | configs/barbarian_village.loc (67); configs/barbarian_village.varbit (6); configs/barbarian_village.npc (3); configs/barbarian_village.dbrow (1) |
| areas/dorgeshkaan | dorgeshkaan | loc 465, npc 90, varbit 78, seq 60, obj 54, mapelement 15, dbrow 5, varp 3, spotanim 2, inv 1, struct 1 | configs/dorgeshkaan.loc (465); configs/dorgeshkaan.npc (90); configs/dorgeshkaan.varbit (78); configs/dorgeshkaan.seq (60) |
| areas/draynor | draynor | loc 136, npc 54, seq 25, obj 11, mapelement 8, dbrow 5, spotanim 4, varbit 3, struct 1 | configs/draynor.loc (87); configs/draynor_manor.loc (49); configs/draynor.npc (38); configs/draynor.seq (21) |
| areas/edgeville | edgeville | loc 13, npc 7, obj 3, dbrow 1, mapelement 1 | configs/edgeville.loc (13); configs/edgeville.npc (7); configs/edgeville.obj (3); configs/edgeville.dbrow (1) |
| areas/entrana | entrana | npc 7, loc 6, dbrow 1, mapelement 1, seq 1 | configs/entrana.npc (7); configs/entrana.loc (6); configs/entrana.dbrow (1); configs/entrana.mapelement (1) |
| areas/heroes_guild | heroes guild | loc 7, mapelement 2, npc 2 | configs/heroes_guild.loc (7); configs/heroes_guild.mapelement (2); configs/heroes_guild.npc (2) |
| areas/karamja | karamja | loc 5, npc 3 | configs/plantation.loc (5); configs/metal_dragon.npc (3) |
| areas/lumbridge | lumbridge | npc 113, loc 60, varbit 14, obj 12, seq 12, dbrow 8, mapelement 5, varp 3, inv 2, enum 1 | configs/lumbridge.npc (113); configs/lumbridge.loc (60); configs/lumbridge.varbit (14); configs/lumbridge.obj (12) |
| areas/monastery | monastery | loc 16, varbit 9, npc 5, mapelement 2, varp 2 | configs/monastery.loc (15); configs/prayer_guild.varbit (8); configs/monk.npc (5); configs/monastery.mapelement (2) |
| areas/port_sarim | port sarim | obj 159, loc 63, npc 38, seq 6, inv 3, dbrow 2, mapelement 1 | configs/port_sarim.obj (159); configs/port_sarim.loc (63); configs/port_sarim.npc (38); configs/port_sarim.seq (6) |
| areas/rimmington | rimmington | loc 87, npc 17, varbit 4, dbrow 3, mapelement 3, varp 2, inv 1 | configs/rimmington.loc (87); configs/rimmington.npc (17); configs/rimmington.varbit (4); configs/rimmington.dbrow (3) |
| areas/taverly/dungeon | dungeon | npc 2 | configs/taverly_dungeon.npc (2) |
| areas/varrock | varrock | loc 1170, npc 160, seq 117, varbit 84, obj 49, dbrow 13, mapelement 11, enum 9, varp 8, inv 7, struct 5, spotanim 1 | configs/varrock.loc (1170); configs/varrock.npc (160); configs/varrock.seq (117); configs/varrock.varbit (78) |
| areas/wilderness | wilderness | npc 6 | configs/bandit_camp.npc (5); configs/king_dragon.npc (1) |
| areas/wizard_tower | wizard tower | npc 2 | configs/wizard_tower.npc (2) |
| bosses/boss_abyssal_sire | abyssal sire | loc 168, seq 49, npc 23, obj 7, param 2, spotanim 2, dbrow 1, struct 1, varbit 1, varc 1 | configs/abyssal_sire.loc (168); configs/abyssal_sire.seq (47); configs/abyssal_sire.npc (16); configs/boss_abyssal_sire.npc (7) |
| bosses/boss_amoxliatl | amoxliatl | spotanim 28, seq 25, loc 16, dbrow 2, obj 2, varbit 1 | configs/amoxliatl.spotanim (28); configs/amoxliatl.seq (25); configs/amoxliatl.loc (16); configs/amoxliatl.dbrow (2) |
| bosses/boss_araxxor | araxxor | loc 141, seq 59, obj 26, varbit 23, spotanim 18, npc 16, varp 5, dbrow 1, enum 1, mapelement 1, param 1, struct 1 | configs/araxxor.loc (141); configs/araxxor.seq (59); configs/araxxor.obj (26); configs/araxxor.varbit (23) |
| bosses/boss_corp | corp | seq 16, loc 10, obj 6, spotanim 6, dbrow 2, enum 2, npc 2, varbit 2, mapelement 1 | configs/corp.seq (16); configs/corp.loc (10); configs/corp.obj (6); configs/corp.spotanim (6) |
| bosses/boss_dt2 | dt2 | seq 180, obj 95, spotanim 95, loc 67, npc 42, varbit 22, dbrow 9, varp 8, dbtable 1 | configs/dt2.seq (180); configs/dt2.obj (95); configs/dt2.spotanim (95); configs/dt2.loc (52) |
| bosses/boss_giantmole | giantmole | obj 12, npc 10, seq 10, spotanim 4, loc 2, dbrow 1, enum 1 | configs/giantmole.obj (12); configs/giantmole.seq (10); configs/giantmole.npc (9); configs/giantmole.spotanim (4) |
| bosses/boss_gryphon | gryphon | seq 35, spotanim 11, loc 10, obj 6 | configs/boss_gryphon.seq (28); configs/gryphon.spotanim (11); configs/gryphon.loc (10); configs/gryphon.seq (7) |
| bosses/boss_hueycoatl | hueycoatl | loc 147, seq 66, varbit 42, spotanim 35, npc 27, obj 12, varp 10, dbrow 5, dbtable 1, struct 1 | configs/hueycoatl.loc (147); configs/hueycoatl.varbit (42); configs/hueycoatl.spotanim (35); configs/hueycoatl.seq (34) |
| bosses/boss_muspah | muspah | seq 44, spotanim 20, npc 12, varbit 10, loc 9, varp 9, obj 7, enum 1, varc 1 | configs/muspah.seq (44); configs/muspah.spotanim (20); configs/muspah.varbit (10); configs/muspah.loc (9) |
| bosses/boss_nightmare | nightmare | loc 115, seq 97, npc 68, varbit 34, spotanim 24, obj 14, varp 14, dbrow 1, enum 1, mapelement 1, param 1 | configs/nightmare.loc (115); configs/nightmare.seq (97); configs/nightmare.npc (44); configs/nightmare.varbit (34) |
| bosses/boss_royal_titans | royal titans | seq 70, loc 23, varbit 18, spotanim 16, npc 11, varp 7, obj 4, enum 1, struct 1 | configs/royal_titans.seq (70); configs/royal_titans.loc (23); configs/royal_titans.varbit (18); configs/royal_titans.spotanim (16) |
| bosses/boss_scurrius | scurrius | (declared) |  |
| bosses/boss_skotizo | skotizo | (declared) |  |
| bosses/boss_tormented_demons | tormented demons | seq 19, obj 13, spotanim 13, varp 10, npc 8, struct 2, mapelement 1 | configs/tormented_demons.seq (19); configs/tormented_demons.obj (13); configs/tormented_demons.spotanim (13); configs/tormented_demons.varp (10) |
| bosses/boss_wilderness_singles | wilderness singles | loc 151, seq 55, npc 34, spotanim 24, obj 11, enum 2, mapelement 1 | configs/bosses.loc (147); configs/wilderness_singles.seq (36); configs/bosses.npc (34); configs/wilderness_singles.spotanim (24) |
| bosses/boss_zalcano | zalcano | seq 45, loc 39, obj 9, spotanim 7, npc 5, dbrow 1, mapelement 1 | configs/zalcano.seq (45); configs/zalcano.loc (39); configs/boss_zalcano.obj (9); configs/zalcano.spotanim (7) |
| cannon | cannon | varbit 22, varp 17, seq 16, obj 7, loc 3, spotanim 2, dbrow 1, struct 1, varc 1 | configs/cannon.varbit (22); configs/cannon.varp (17); configs/cannon.seq (16); configs/cannon.obj (7) |
| canoes | canoes | seq 62, loc 37, npc 18, varbit 16, dbrow 10, varp 9, obj 2, dbtable 1, inv 1 | configs/canoes.seq (62); configs/canoes.loc (37); configs/canoes.npc (18); configs/canoes.varbit (16) |
| donator | donator | varc 2 | configs/donator.varc (2) |
| doors | doors | loc 1092, seq 6, param 2, varbit 2 | configs/doors.loc (642); configs/doubledoors.loc (270); configs/doors_selfstage.loc (180); configs/doors.seq (6) |
| drop_tables | drop tables | npc 183, seq 29, obj 6, dbrow 1, dbtable 1 | configs/drop_tables.npc (183); configs/drop_tables.seq (29); configs/drop_tables.obj (6); configs/gem_rock_table.dbrow (1) |
| floors | floors | overlay 497, underlay 235 | configs/overlay.overlay (497); configs/underlay.underlay (235) |
| forestry | forestry | obj 125, dbrow 82, npc 64, varbit 56, seq 54, varp 27, loc 26, spotanim 26, dbtable 4, param 4, enum 2, inv 2, healthbar 1 | configs/forestry.obj (125); configs/forestry.varbit (56); configs/forestry.seq (54); configs/forestry_shop.dbrow (47) |
| general | general | loc 3772, enum 3752, param 2039, seq 2014, varp 1974, obj 1622, dbrow 1423, struct 1031, varbit 772, overlay 162, spotanim 88, mapelement 86, healthbar 67, varc 49, dbtable 34, hitsplat 32, underlay 29, npc 26, inv 10, idk 2 | configs/empty.enum (3365); configs/unused.varp (1745); configs/empty.param (1612); configs/empty.struct (731) |
| general/scripts/enchanted_jewellry | enchanted jewellry | obj 12 | configs/necklace_of_passage.obj (12) |
| general_use | general use | loc 506, obj 165, npc 14, seq 11, varbit 10, varp 5, struct 4, dbrow 3, enum 3 | configs/general_use.loc (397); configs/packs.obj (93); configs/tables.loc (37); configs/holiday.obj (34) |
| holidayevents/xmas2004 | xmas2004 | obj 3 | configs/xmas_yoyo.obj (3) |
| interface_account | account | varc 15, enum 5, varbit 4, struct 3, varp 2 | configs/account.varc (15); configs/account.varbit (4); configs/account.enum (3); configs/account.struct (3) |
| interface_bank | bank | varbit 180, loc 125, enum 70, varc 48, varp 23, npc 21, param 9, inv 7, seq 5, dbrow 4, dbtable 1, obj 1 | configs/bank.varbit (179); configs/interface_bank.loc (120); configs/bank.enum (70); configs/bank.varc (48) |
| interface_bankpin | bankpin | varp 3, inv 1, obj 1 | configs/bankpin.varp (3); configs/bankpin.inv (1); configs/bankpin.obj (1) |
| interface_book | book | obj 17, seq 3, spotanim 2 | configs/book.obj (17); configs/book.seq (3); configs/book.spotanim (2) |
| interface_chat | chat | varc 40, enum 9, varbit 7, seq 1 | configs/chat.varc (40); configs/chat.enum (9); configs/chat.varbit (7); configs/chat.seq (1) |
| interface_chrome | chrome | varc 583, varbit 125, varp 101, enum 85, struct 67, param 8, dbtable 1 | configs/xptracker.varc (398); configs/chrome.varc (160); configs/chrome.varbit (95); configs/chrome.struct (67) |
| interface_collection | collection | varbit 1276, varp 360, enum 147, struct 143, obj 39, param 18, varc 9, inv 1, seq 1 | configs/collection.varbit (1129); configs/collection.varp (286); configs/collection_kc.varbit (145); configs/collection.enum (121) |
| interface_combat | combat | varp 63, dbrow 38, varbit 35, struct 8, enum 1 | configs/combat_tab.varp (51); configs/combat_tab.dbrow (38); configs/combat.varbit (21); configs/combat_tab.varbit (13) |
| interface_combat_achievements | combat achievements | struct 695, varbit 669, varp 70, enum 45, obj 44, spotanim 32, seq 27, param 26, varc 2, loc 1, mapelement 1 | configs/combat_achievements.struct (656); configs/ca.varbit (566); configs/combat_achievements.varbit (103); configs/ca.varp (63) |
| interface_diaries | diaries | varbit 275, varp 108, obj 55, seq 12, npc 11, struct 4, dbrow 2, dbtable 2, loc 2, spotanim 2, enum 1 | configs/diaries.varbit (215); configs/diaries.varp (106); configs/diaries.obj (47); configs/interface_diaries.varbit (32) |
| interface_emote | emote | seq 158, varbit 24, spotanim 8, enum 5, varp 1 | configs/emote.seq (147); configs/emote.varbit (24); configs/interface_emote.seq (11); configs/emote.enum (5) |
| interface_equipment | equipment | varbit 121, varc 112, varp 12, inv 3, enum 2 | configs/quiver.varc (112); configs/equipment.varbit (104); configs/quiver.varbit (15); configs/worn_item_bonus.varp (7) |
| interface_farming | farming | varbit 182, varp 44, enum 8, npc 3, varc 3, seq 2, inv 1, loc 1 | configs/farming.varbit (126); configs/farming_tools.varbit (56); configs/farming.varp (33); configs/farming_tools.varp (7) |
| interface_friends | friends | varc 126, varbit 118, struct 89, enum 49, varp 30 | configs/friendchat.varc (103); configs/friends.struct (89); configs/friends.varbit (64); configs/friendchat.varbit (54) |
| interface_grandexchange | grandexchange | varp 50, inv 22, varbit 19, npc 4, enum 3, dbrow 1, obj 1, struct 1 | configs/ge.varp (46); configs/grandexchange.inv (12); configs/grandexchange.varbit (12); configs/ge.inv (10) |
| interface_hiscores | hiscores | dbrow 106, varbit 35, varp 30, varc 11, enum 6, dbtable 3 | configs/hiscores.dbrow (106); configs/hiscores.varbit (34); configs/hiscores.varp (30); configs/hiscores.varc (11) |
| interface_journal | journal | varbit 4, varp 2 | configs/journal.varbit (4); configs/journal.varp (2) |
| interface_logout | logout | struct 26, varbit 13, varc 9, enum 8 | configs/logout.struct (26); configs/logout.varbit (13); configs/logout.varc (9); configs/logout.enum (6) |
| interface_loottools | loottools | varbit 61, varp 39, enum 2, inv 1, param 1, varc 1 | configs/loottools.varbit (61); configs/loottools.varp (39); configs/loottools.enum (2); configs/loottools.inv (1) |
| interface_music | music | varbit 370, varp 215, dbrow 27, struct 2, varc 2, dbtable 1, enum 1 | configs/music_playlist.varbit (304); configs/music.varp (215); configs/music.varbit (66); configs/music.dbrow (27) |
| interface_orbs | orbs | enum 7, varc 4, varbit 3 | configs/worldmap.enum (7); configs/orbs.varc (4); configs/interface_orbs.varbit (2); configs/orbs.varbit (1) |
| interface_questjournal | questjournal | varbit 26, varc 12, enum 10, varp 10, dbtable 1, obj 1 | configs/questjournal.varbit (26); configs/questjournal.varc (12); configs/questjournal.varp (10); configs/questlist.enum (7) |
| interface_settings_side | settings side | struct 385, varbit 373, varp 90, enum 40, param 27, varc 19 | configs/settings_side.struct (385); configs/settings_side.varbit (367); configs/settings_side.varp (90); configs/settings_side.enum (36) |
| interface_skill_guide | skill guide | dbrow 301, inv 107, varbit 16, varc 7, enum 6, param 4, dbtable 3, varp 2 | configs/skill_guide.dbrow (204); configs/skill_guide.inv (100); configs/skill_guide_v2_inline_icon.dbrow (97); configs/skill_guide.varbit (16) |
| interface_skillmulti | skillmulti | enum 4, varc 2, varp 2 | configs/skillmulti.enum (4); configs/skillmulti.varc (2); configs/skillmulti.varp (2) |
| interface_slayer | slayer | dbrow 101, varbit 75, npc 19, obj 8, enum 6, varp 6, param 4, seq 3, dbtable 1, varc 1 | configs/slayer_unlock.dbrow (101); configs/slayer_rewards.varbit (69); configs/slayer_rewards.npc (18); configs/slayer_unlock.obj (8) |
| interface_summary | summary | varbit 2, varc 2, varp 1 | configs/summary.varbit (2); configs/summary.varc (2); configs/summary.varp (1) |
| item_imbue | item imbue | obj 68, enum 4 | configs/item_imbue.obj (68); configs/soul_wars_imbue.enum (4) |
| ladders_stairs | ladders stairs | dbrow 2409, loc 1681, struct 13, varbit 4, seq 3, dbtable 1, mapelement 1, param 1 | configs/maplink.dbrow (2280); configs/ladders.loc (1482); configs/maplinks.loc (195); configs/maplink_landings.dbrow (129) |
| levelup | levelup | dbrow 24, varbit 24, varp 5, seq 3, spotanim 3, dbtable 1 | configs/levelup_unlocks.dbrow (24); configs/levelup.varbit (24); configs/levelup.varp (5); configs/levelup.seq (3) |
| macro_beekeeper | macro beekeeper | varc 12, obj 10, varbit 8, npc 2, loc 1 | configs/macro_beekeeper.varc (12); configs/macro_beekeeper.obj (10); configs/macro_beekeeper.varbit (8); configs/macro_beekeeper.npc (2) |
| macro_certer | macro certer | obj 10, npc 6, inv 1, varp 1 | configs/macro_certer.obj (10); configs/macro_certer.npc (6); configs/macro_certer.inv (1); configs/macro_certer.varp (1) |
| macro_combilock_pirate | macro combilock pirate | dbrow 13, varbit 3, dbtable 2, npc 2, enum 1, varp 1 | configs/macro_combilock_pirate.dbrow (13); configs/macro_combilock_pirate.varbit (3); configs/combilock.dbtable (2); configs/macro_combilock_pirate.npc (2) |
| macro_count_check | macro count check | npc 2, seq 2 | configs/macro_count_check.npc (2); configs/macro_count_check.seq (2) |
| macro_drill_demon | macro drill demon | loc 45, obj 13, seq 12, varbit 4, dbrow 1, npc 1 | configs/macro_drill_demon.loc (45); configs/macro_drill_demon.obj (13); configs/macro_drill_demon.seq (11); configs/macro_drill_demon.varbit (4) |
| macro_events | macro events | obj 130, seq 6, npc 4 | configs/antimacro.obj (130); configs/antimacro.seq (6); configs/antimacro.npc (4) |
| macro_evil_bob_island | macro evil bob island | obj 11, loc 7, npc 3, dbrow 1 | configs/macro_evil_bob_island.obj (11); configs/macro_evil_bob_island.loc (7); configs/macro_evil_bob_island.npc (3); configs/macro_evil_bob_island.dbrow (1) |
| macro_evil_twin | macro evil twin | npc 61, loc 22, seq 10, varbit 8, varp 3, spotanim 2, dbrow 1 | configs/macro_evil_twin.npc (61); configs/macro_evil_twin.loc (22); configs/macro_evil_twin.varbit (8); configs/macro_evil_twin.seq (7) |
| macro_freaky_forester | macro freaky forester | npc 9, obj 9, seq 5, loc 2, dbrow 1 | configs/macro_freaky_forester.npc (9); configs/macro_freaky_forester.obj (9); configs/freaky_forester.seq (5); configs/macro_freaky_forester.loc (2) |
| macro_frog | macro frog | npc 14, obj 12, seq 4, dbrow 1 | configs/macro_frog.npc (14); configs/macro_frog.obj (12); configs/macro_frog.seq (4); configs/macro_frog.dbrow (1) |
| macro_genie | macro genie | npc 1 | configs/macro_genie.npc (1) |
| macro_gravedigger | macro gravedigger | obj 47, varbit 33, loc 17, varp 4, npc 1 | configs/macro_gravedigger.obj (47); configs/macro_gravedigger.varbit (33); configs/macro_gravedigger.loc (17); configs/macro_gravedigger.varp (4) |
| macro_invite | macro invite | npc 6, varp 4, seq 1, varbit 1 | configs/macro_invite.npc (6); configs/macro_invite.varp (4); configs/macro_invite.seq (1); configs/macro_invite.varbit (1) |
| macro_jekyll | macro jekyll | npc 2, seq 2 | configs/macro_jekyll.npc (2); configs/macro_jekyll.seq (2) |
| macro_maze | macro maze | loc 11, npc 2, dbrow 1, seq 1 | configs/macro_maze.loc (11); configs/macro_maze.npc (2); configs/macro_maze.dbrow (1); configs/macro_maze.seq (1) |
| macro_mime | macro mime | loc 12, npc 5, seq 2, dbrow 1 | configs/macro_mime.loc (12); configs/macro_mime.npc (5); configs/macro_mime.seq (2); configs/macro_mime.dbrow (1) |
| macro_mysterious_old_man | macro mysterious old man | npc 3 | configs/macro_mysterious_old_man.npc (3) |
| macro_pillory | macro pillory | seq 5, npc 4 | configs/macro_pillory.seq (5); configs/macro_pillory.npc (4) |
| macro_pinball | macro pinball | loc 30, seq 12, varbit 10, npc 3, varp 2, dbrow 1 | configs/macro_pinball.loc (30); configs/macro_pinball.varbit (10); configs/pinball.seq (8); configs/macro_pinball.seq (4) |
| macro_prison_pete | macro prison pete | npc 14, loc 8, seq 5, varp 5, varbit 4, dbrow 1, obj 1, spotanim 1 | configs/macro_prison_pete.npc (14); configs/macro_prison_pete.loc (8); configs/macro_prison_pete.seq (5); configs/macro_prison_pete.varp (5) |
| macro_quiz_master | macro quiz master | npc 2, obj 2, varp 2, dbrow 1, seq 1, varbit 1 | configs/macro_quiz_master.npc (2); configs/macro_quiz_master.obj (2); configs/macro_quiz_master.varp (2); configs/macro_quiz_master.dbrow (1) |
| macro_rick_turpentine | macro rick turpentine | npc 2 | configs/macro_rick_turpentine.npc (2) |
| macro_sandwich_lady | macro sandwich lady | varc 14, seq 7, obj 6, npc 1 | configs/macro_sandwich_lady.varc (14); configs/macro_sandwich_lady.seq (7); configs/macro_sandwich_lady.obj (6); configs/macro_sandwich_lady.npc (1) |
| macro_schedule | macro schedule | varbit 1, varc 1, varp 1 | configs/macro_schedule.varbit (1); configs/macro_schedule.varc (1); configs/macro_schedule.varp (1) |
| macro_strange_plant | macro strange plant | seq 5, varp 1 | configs/macro_strange_plant.seq (5); configs/macro_strange_plant.varp (1) |
| macro_surprise_exam | macro surprise exam | obj 104 | configs/macro_surprise_exam.obj (104) |
| minigames/game_agilityarena | agilityarena | loc 68, seq 21, dbrow 19, obj 11, varbit 6, npc 5, varp 3, dbtable 2, spotanim 2, enum 1, mapelement 1 | configs/agilityarena.loc (68); configs/agilityarena.seq (21); configs/agilityarena.dbrow (13); configs/agilityarena.obj (11) |
| minigames/game_bountyhunter | bountyhunter | obj 297, dbrow 50, loc 36, varbit 21, npc 5, mapelement 4, param 3, varp 3, enum 2, seq 2, inv 1 | configs/bountyhunter.obj (293); configs/bounty_hunter_shop.dbrow (49); configs/bountyhunter.loc (36); configs/bountyhunter.varbit (21) |
| minigames/game_clanwars | clanwars | loc 80, obj 65, varbit 42, enum 37, varp 6, npc 3, dbrow 2, seq 2, mapelement 1, varc 1 | configs/clanwars.loc (80); configs/clanwars.obj (65); configs/clanwars.varbit (41); configs/clanwars.enum (37) |
| minigames/game_duelarena | duelarena | loc 231, varbit 22, npc 16, varp 7, inv 6, enum 3, dbrow 1, mapelement 1 | configs/duelarena.loc (209); configs/duel.loc (22); configs/duelarena.npc (16); configs/duel.varbit (14) |
| minigames/game_gamesroom | gamesroom | loc 1 | configs/gamesroom.loc (1) |
| minigames/game_gamesroom/boardgames_draughts | boardgames draughts | obj 12, varp 1 | configs/boardgames_draughts.obj (12); configs/boardgames_draughts.varp (1) |
| minigames/game_gamesroom/boardgames_runelink | boardgames runelink | obj 12, seq 1, varp 1 | configs/boardgames_runelink.obj (12); configs/boardgames_runelink.seq (1); configs/boardgames_runelink.varp (1) |
| minigames/game_gamesroom/general | general | varbit 135, loc 67, obj 16, seq 10, varp 10, inv 2, npc 2 | configs/general.varbit (135); configs/boardgames.loc (54); configs/general.obj (15); configs/gamesroom.loc (13) |
| minigames/game_gnomeball | gnomeball | seq 28, npc 16, obj 3, dbrow 2, loc 1, mapelement 1, spotanim 1, varbit 1 | configs/gnomeball.seq (28); configs/gnomeball.npc (16); configs/gnomeball.obj (3); configs/gnomeball.dbrow (2) |
| minigames/game_lootkeys | lootkeys | obj 5, enum 1 | configs/lootkeys.obj (5); configs/wildy_loot.enum (1) |
| minigames/game_mortton | mortton | obj 226, loc 116, seq 27, struct 19, npc 16, dbrow 3, mapelement 2, param 2, spotanim 2, inv 1, varbit 1 | configs/mortton.obj (226); configs/mortton.loc (116); configs/mortton.seq (26); configs/mortton_shades.npc (16) |
| minigames/game_partyroom | partyroom | loc 19, seq 8, npc 4, inv 2, mapelement 1 | configs/partyroom.loc (19); configs/partyroom.seq (8); configs/partyroom.npc (4); configs/partyroom.inv (2) |
| minigames/game_pvparena | pvparena | obj 164, varbit 154, varp 50, enum 26, npc 22, loc 12, varc 9, inv 1 | configs/pvparena.obj (164); configs/pvparena.varbit (154); configs/pvparena.varp (50); configs/pvparena.npc (22) |
| minigames/game_ranging | ranging | npc 17, loc 6, varp 3, obj 2, mapelement 1 | configs/ranging.npc (17); configs/ranging.loc (6); configs/ranging.varp (3); configs/ranging.obj (2) |
| minigames/game_shootingstars | shootingstars | varbit 51, obj 14, varp 14, loc 12, npc 9, seq 6, enum 2, struct 1, varc 1 | configs/shootingstars.varbit (46); configs/shootingstars.obj (14); configs/shootingstars.loc (11); configs/shootingstars.varp (10) |
| minigames/game_sledracing | sledracing | varbit 15, loc 10, varp 4, npc 1, obj 1 | configs/sledracing.varbit (15); configs/sledracing.loc (10); configs/sledracing.varp (4); configs/sledracing.npc (1) |
| minigames/game_tearsofguthix | tearsofguthix | loc 40, seq 16, varp 8, varbit 6, dbrow 2, enum 1, mapelement 1 | configs/tog.loc (40); configs/tearsofguthix.seq (16); configs/tog.varp (8); configs/tog.varbit (4) |
| minigames/game_trail | trail | obj 2257, dbrow 2239, varbit 315, loc 194, seq 90, npc 69, varp 46, dbtable 28, enum 14, spotanim 10, param 8, inv 5, varc 4 | configs/trail.obj (1852); configs/game_trail.dbrow (1791); configs/cluehelper.dbrow (338); configs/trail.varbit (168) |
| minigames/game_trawler | trawler | loc 67, varbit 64, npc 15, obj 14, varp 10, dbrow 8, seq 7, enum 2, inv 1, mapelement 1 | configs/trawler.loc (67); configs/trawler.varbit (64); configs/trawler.npc (15); configs/trawler.obj (14) |
| minigames/game_wildyevents | wildyevents | obj 11, varp 11, varbit 8, loc 7, npc 4, enum 2 | configs/wildyevents.obj (11); configs/wildyevents.varp (10); configs/wildyevents.loc (7); configs/wildwars.npc (4) |
| minigames/minigame_adventurepaths | adventurepaths | enum 231, varbit 140, param 50, obj 34, varp 17, struct 3 | configs/adventurepaths.enum (231); configs/adventurepaths.varbit (140); configs/adventurepaths.param (50); configs/adventurepaths.obj (34) |
| minigames/minigame_barbarianassault | barbarianassault | loc 125, obj 115, seq 84, varbit 75, npc 59, spotanim 34, enum 14, varp 10, dbrow 3, inv 1, mapelement 1 | configs/barbarianassault.loc (125); configs/barbarianassault.obj (115); configs/barbarianassault.seq (84); configs/barbarianassault.varbit (75) |
| minigames/minigame_barrows | barrows | obj 173, loc 123, varbit 33, npc 18, seq 18, varp 10, spotanim 7, enum 6, dbrow 3, param 2, mapelement 1, struct 1 | configs/barrows.obj (173); configs/barrows.loc (123); configs/barrows.varbit (33); configs/barrows.npc (18) |
| minigames/minigame_bingo | bingo | varbit 55, obj 30, varp 24, varc 10 | configs/bingo.varbit (55); configs/bingo.obj (30); configs/bingo.varp (24); configs/bingo.varc (10) |
| minigames/minigame_blastfurnace | blastfurnace | seq 129, loc 57, varbit 33, varp 29, npc 20, obj 4, inv 2, dbrow 1, mapelement 1 | configs/blastfurnace.seq (126); configs/blastfurnace.loc (57); configs/blastfurnace.varbit (33); configs/blastfurnace.varp (29) |
| minigames/minigame_brimstone | brimstone | loc 79, obj 23, varbit 1 | configs/brimstone.loc (79); configs/brimstone.obj (23); configs/brimstone.varbit (1) |
| minigames/minigame_bryophyta | bryophyta | loc 5, obj 4, dbrow 1, npc 1, varp 1 | configs/bryophyta.loc (5); configs/bryophyta.obj (4); configs/bryophyta.dbrow (1); configs/bryophyta.npc (1) |
| minigames/minigame_castlewars | castlewars | obj 165, loc 84, dbrow 48, varbit 27, npc 13, varp 11, seq 4, spotanim 3, inv 2, enum 1, mapelement 1 | configs/castlewars.obj (165); configs/castlewars.loc (84); configs/castlewars.dbrow (46); configs/castlewars.varbit (27) |
| minigames/minigame_catacombs | catacombs | loc 53, obj 10, varbit 5, npc 3, dbrow 1 | configs/catacombs.loc (53); configs/catacombs.obj (10); configs/catacombs.varbit (5); configs/catacombs.npc (3) |
| minigames/minigame_cerberus | cerberus | seq 37, obj 15, loc 7, npc 7, spotanim 6, dbrow 2, mapelement 2, varp 2 | configs/cerberus.seq (36); configs/cerberus.obj (15); configs/cerberus.loc (7); configs/cerberus.npc (7) |
| minigames/minigame_chasm_of_fire | chasm of fire | loc 96, seq 95, obj 94, spotanim 52, npc 20, varbit 10, varp 8, mapelement 2, dbrow 1, enum 1, hitsplat 1, param 1 | configs/chasm_of_fire.seq (84); configs/yama.obj (69); configs/chasm_of_fire.loc (68); configs/chasm_of_fire.spotanim (52) |
| minigames/minigame_clancup | clancup | npc 17, loc 3, varbit 3, obj 2 | configs/clancup.npc (17); configs/clancup.loc (3); configs/clancup.varbit (3); configs/clancup.obj (2) |
| minigames/minigame_colosseum | colosseum | loc 334, struct 229, seq 119, spotanim 85, param 66, enum 59, varbit 59, npc 50, obj 46, varp 41, inv 4, varc 3, dbrow 2, hitsplat 1, mapelement 1 | configs/colosseum.loc (334); configs/colosseum.struct (229); configs/colosseum.seq (117); configs/colosseum.spotanim (85) |
| minigames/minigame_cox | cox | loc 279, seq 183, obj 153, varp 124, npc 96, spotanim 58, varbit 44, dbrow 22, enum 7, varc 5, param 4, inv 3, healthbar 2 | configs/cox.loc (279); configs/cox.seq (181); configs/cox.obj (153); configs/cox.varp (115) |
| minigames/minigame_dagannothkings | dagannothkings | obj 54, seq 27, npc 23, spotanim 5, loc 4, mapelement 1 | configs/dagannothkings.obj (52); configs/dagannothkings.seq (26); configs/dagannothkings.npc (17); configs/dks.npc (6) |
| minigames/minigame_deadman | deadman | obj 345, loc 194, varbit 185, npc 182, struct 87, dbrow 81, seq 75, varp 72, inv 51, spotanim 51, enum 21, param 10, varc 10, dbtable 6 | configs/deadman.obj (345); configs/deadman.loc (194); configs/deadman.varbit (184); configs/deadman.npc (182) |
| minigames/minigame_dom | dom | seq 82, spotanim 62, loc 34, varp 23, varbit 22, dbrow 16, npc 12, obj 12, dbtable 2, inv 2, varc 1 | configs/dom.seq (82); configs/dom.spotanim (62); configs/dom.loc (34); configs/dom.varp (23) |
| minigames/minigame_ent_totems | ent totems | varbit 164, loc 102, npc 75, dbrow 68, seq 57, obj 43, varp 21, dbtable 6, struct 1 | configs/ent_totems.loc (102); configs/minigame_ent_totems.varbit (99); configs/ent_totems.npc (75); configs/ent_totems.dbrow (67) |
| minigames/minigame_fightcave | fightcave | seq 42, npc 20, spotanim 12, varp 11, varbit 3, dbrow 2, loc 2, obj 2, mapelement 1 | configs/fightcave.seq (42); configs/fightcave.npc (20); configs/fightcave.spotanim (12); configs/fightcave.varp (11) |
| minigames/minigame_fountain_of_rune | fountain of rune | spotanim 12, loc 4, seq 2, mapelement 1, npc 1, varbit 1 | configs/fountain_of_rune.spotanim (12); configs/fountain_of_rune.loc (3); configs/fountain_of_rune.seq (2); configs/minigame_fountain_of_rune.loc (1) |
| minigames/minigame_gauntlet | gauntlet | loc 204, obj 113, varbit 62, varp 60, npc 41, seq 34, spotanim 18, inv 3, enum 2, struct 2, dbrow 1, mapelement 1 | configs/gauntlet.loc (204); configs/gauntlet.obj (110); configs/gauntlet.varbit (60); configs/gauntlet.varp (60) |
| minigames/minigame_gorilla | gorilla | varp 1 | configs/gorilla.varp (1) |
| minigames/minigame_gotr | gotr | loc 233, obj 116, varbit 39, seq 38, dbrow 29, npc 27, spotanim 25, param 6, enum 5, varp 5 | configs/gotr.loc (233); configs/gotr.obj (116); configs/gotr.varbit (39); configs/gotr.dbrow (28) |
| minigames/minigame_grotesque | grotesque | seq 64, spotanim 60, loc 18, npc 15, varp 8, obj 6, varbit 6, dbrow 1, enum 1 | configs/grotesque.seq (64); configs/grotesque.spotanim (60); configs/grotesque.loc (18); configs/grotesque.npc (15) |
| minigames/minigame_group_ironman | group ironman | (declared) |  |
| minigames/minigame_ham_storerooms | ham storerooms | loc 7, dbrow 1, mapelement 1 | configs/ham_storerooms.loc (7); configs/ham_storerooms.dbrow (1); configs/ham_storerooms.mapelement (1) |
| minigames/minigame_hespori | hespori | loc 24, obj 11, spotanim 9, seq 6, npc 3, dbrow 1, mapelement 1, varbit 1, varp 1 | configs/hespori.loc (24); configs/hespori.obj (11); configs/hespori.spotanim (9); configs/minigame_hespori.seq (5) |
| minigames/minigame_hydra | hydra | seq 45, spotanim 26, obj 23, npc 10, loc 2, dbrow 1, enum 1, mapelement 1, varp 1 | configs/hydra.seq (45); configs/hydra.spotanim (26); configs/hydra.obj (23); configs/hydra.npc (10) |
| minigames/minigame_inferno | inferno | loc 81, seq 74, varp 65, varbit 30, npc 27, obj 15, spotanim 15, dbrow 1, enum 1, mapelement 1, param 1 | configs/inferno.loc (81); configs/inferno.seq (74); configs/inferno.varp (65); configs/inferno.varbit (29) |
| minigames/minigame_karuulm | karuulm | loc 67, obj 34, dbrow 4, seq 4, spotanim 3, mapelement 1, npc 1 | configs/karuulm.loc (67); configs/karuulm.obj (34); configs/karuulm.dbrow (4); configs/karuulm.seq (4) |
| minigames/minigame_kraken | kraken | loc 9, spotanim 6, npc 5, obj 5, seq 4, dbrow 1, mapelement 1, varp 1 | configs/kraken.loc (9); configs/kraken.spotanim (6); configs/kraken.npc (5); configs/kraken.obj (5) |
| minigames/minigame_larran | larran | loc 6, obj 5, mapelement 1, npc 1 | configs/larran.loc (6); configs/larran.obj (5); configs/larran.mapelement (1); configs/larran.npc (1) |
| minigames/minigame_lithkren | lithkren | loc 112, npc 4, mapelement 1, seq 1 | configs/lithkren.loc (112); configs/lithkren.npc (4); configs/lithkren.mapelement (1); configs/lithkren.seq (1) |
| minigames/minigame_magearena2 | magearena2 | obj 29, varbit 12, seq 10, npc 7, spotanim 3, varp 3, dbrow 1, loc 1 | configs/magearena2.obj (29); configs/magearena2.varbit (12); configs/magearena2.seq (10); configs/magearena2.npc (7) |
| minigames/minigame_mastering_mixology | mastering mixology | loc 104, obj 61, varbit 60, seq 44, dbrow 17, varp 16, npc 11, spotanim 11, enum 10, inv 5, param 2 | configs/mastering_mixology.loc (104); configs/mastering_mixology.obj (61); configs/mastering_mixology.varbit (60); configs/mastering_mixology.seq (44) |
| minigames/minigame_motherlode | motherlode | loc 40, obj 31, npc 17, varp 11, enum 4, varbit 3, seq 2, dbrow 1, inv 1, mapelement 1, param 1, spotanim 1 | configs/motherlode.loc (40); configs/motherlode.obj (31); configs/motherlode.npc (17); configs/motherlode.varp (11) |
| minigames/minigame_mta | mta | loc 84, obj 58, varbit 38, varp 36, seq 15, npc 13, enum 7, dbrow 5, spotanim 5, inv 1, mapelement 1, param 1 | configs/mta.loc (84); configs/mta.obj (58); configs/mta.varbit (38); configs/mta.varp (36) |
| minigames/minigame_nightmarezone | nightmarezone | npc 142, obj 98, loc 29, seq 12, varbit 12, varp 8, enum 7, spotanim 2, mapelement 1, varc 1 | configs/nightmarezone.npc (142); configs/nightmarezone.obj (98); configs/nightmarezone.loc (29); configs/nightmarezone.seq (12) |
| minigames/minigame_obor | obor | loc 8, obj 2, npc 1, varp 1 | configs/obor.loc (8); configs/obor.obj (2); configs/obor.npc (1); configs/obor.varp (1) |
| minigames/minigame_pestcontrol | pestcontrol | loc 183, npc 93, seq 82, obj 72, spotanim 16, varp 15, varbit 11, enum 7, dbrow 2, mapelement 2 | configs/pestcontrol.loc (183); configs/pestcontrol.npc (93); configs/pestcontrol.seq (82); configs/pestcontrol.obj (72) |
| minigames/minigame_puropuro | puropuro | obj 55, varbit 49, loc 42, seq 38, spotanim 36, npc 12, varp 9, enum 4, struct 3, dbrow 2, mapelement 1 | configs/puropuro.obj (55); configs/puropuro.varbit (49); configs/puropuro.loc (42); configs/puropuro.seq (38) |
| minigames/minigame_pvptutorial | pvptutorial | varbit 161, npc 75, varp 38, obj 27, dbrow 9, seq 7, enum 4, struct 3, inv 2, loc 2, dbtable 1, varc 1 | configs/pvptutorial.varbit (161); configs/pvptutorial.npc (75); configs/pvptutorial.varp (38); configs/pvptutorial.obj (27) |
| minigames/minigame_pyramidplunder | pyramidplunder | loc 96, obj 37, varbit 37, seq 22, npc 10, varp 10, spotanim 3, dbrow 1 | configs/pyramidplunder.loc (55); configs/plunder.loc (41); configs/pyramidplunder.obj (33); configs/pyramidplunder.varbit (30) |
| minigames/minigame_rat_pits | rat pits | npc 12, dbrow 2, loc 1, mapelement 1 | configs/rat_pits.npc (12); configs/rat_pits.dbrow (2); configs/rat_pits.loc (1); configs/rat_pits.mapelement (1) |
| minigames/minigame_revcaves | revcaves | obj 62, npc 29, seq 10, varp 7, loc 3, dbrow 2, varbit 1 | configs/revcaves.obj (62); configs/revcaves.npc (29); configs/revcaves.seq (10); configs/revcaves.varp (6) |
| minigames/minigame_roguesden | roguesden | seq 55, loc 51, obj 30, varbit 13, npc 5, inv 4, dbrow 2, spotanim 1, varp 1 | configs/roguesden.seq (55); configs/roguesden.loc (51); configs/roguesden.obj (30); configs/roguesden.varbit (13) |
| minigames/minigame_sarachnis | sarachnis | loc 8, npc 5, seq 5, obj 4, spotanim 2, dbrow 1, enum 1, mapelement 1, varp 1 | configs/sarachnis.loc (8); configs/sarachnis.npc (5); configs/minigame_sarachnis.seq (5); configs/sarachnis.obj (4) |
| minigames/minigame_sepulchre | sepulchre | loc 959, varbit 91, npc 56, seq 47, obj 39, spotanim 16, varp 12, dbrow 8, enum 1, inv 1 | configs/sepulchre.loc (959); configs/sepulchre.varbit (91); configs/sepulchre.npc (56); configs/minigame_sepulchre.seq (44) |
| minigames/minigame_shaman | shaman | loc 2, varp 1 | configs/shaman.loc (2); configs/shaman.varp (1) |
| minigames/minigame_sire | sire | loc 2, mapelement 1, seq 1, varp 1 | configs/sire.loc (2); configs/sire.mapelement (1); configs/sire.seq (1); configs/sire.varp (1) |
| minigames/minigame_skotizo | skotizo | npc 13, loc 5, seq 5, obj 3, dbrow 1, varp 1 | configs/skotizo.npc (13); configs/skotizo.loc (5); configs/skotizo.seq (5); configs/skotizo.obj (3) |
| minigames/minigame_soul_wars | soul wars | loc 308, obj 66, npc 38, varbit 38, varp 19, seq 14, mapelement 10, enum 6, dbrow 2, spotanim 1 | configs/soul_wars.loc (308); configs/soul_wars.obj (66); configs/soul_wars.npc (38); configs/soul_wars.varbit (38) |
| minigames/minigame_speedrunning | speedrunning | obj 24, struct 1 | configs/speedrunning.obj (24); configs/speedrunning.struct (1) |
| minigames/minigame_tai_bwo_wannai_cleanup | tai bwo wannai cleanup | obj 78, struct 4 | configs/tai_bwo_wannai_cleanup.obj (78); configs/tai_bwo_wannai_cleanup.struct (4) |
| minigames/minigame_templetrek | templetrek | npc 156, seq 156, loc 84, obj 59, varp 24, varbit 12, spotanim 5, enum 2, inv 1 | configs/templetrek.npc (156); configs/templetrek.seq (156); configs/templetrek.loc (84); configs/templetrek.obj (59) |
| minigames/minigame_tempoross | tempoross | loc 170, npc 48, obj 35, seq 34, varbit 18, spotanim 14, dbrow 7, varp 4, inv 1, mapelement 1, struct 1 | configs/tempoross.loc (170); configs/tempoross.npc (48); configs/tempoross.obj (35); configs/tempoross.seq (33) |
| minigames/minigame_thermy | thermy | loc 4, npc 3, obj 3, enum 1, mapelement 1, spotanim 1, varp 1 | configs/thermy.loc (4); configs/thermy.npc (3); configs/thermy.obj (3); configs/thermy.enum (1) |
| minigames/minigame_tithe_farm | tithe farm | obj 19, loc 11 | configs/tithe_farm.obj (19); configs/tithe_farm.loc (11) |
| minigames/minigame_toa | toa | loc 1579, seq 348, varbit 220, npc 175, spotanim 162, obj 142, varp 108, struct 69, dbrow 57, enum 51, hitsplat 26, varc 17, param 16, healthbar 7, inv 6, dbtable 1 | configs/toa.loc (1579); configs/toa.seq (327); configs/toa.varbit (219); configs/toa.npc (175) |
| minigames/minigame_tob | tob | loc 450, npc 196, dbrow 166, seq 93, varbit 68, spotanim 62, obj 56, varp 54, enum 7, dbtable 2, inv 2, mapelement 2, varc 2, healthbar 1, hitsplat 1, struct 1 | configs/tob.loc (450); configs/tob.npc (157); configs/tob_nylo.dbrow (151); configs/tob.seq (93) |
| minigames/minigame_trouble_brewing | trouble brewing | loc 142, obj 100, dbrow 32, seq 24, varbit 20, npc 6, spotanim 6, varp 5, inv 1, struct 1 | configs/trouble_brewing.loc (142); configs/trouble_brewing.obj (100); configs/brew_shop.dbrow (32); configs/trouble_brewing.seq (24) |
| minigames/minigame_volcanic_mine | volcanic mine | loc 57, seq 16, obj 14, npc 11, varbit 11, enum 2, spotanim 2, dbrow 1, mapelement 1, param 1, varp 1 | configs/minigame_volcanic_mine.loc (43); configs/volcanic_mine.seq (15); configs/volcanic_mine.loc (14); configs/minigame_volcanic_mine.obj (14) |
| minigames/minigame_vorkath | vorkath | loc 21, seq 16, npc 14, obj 12, spotanim 7, varp 4 | configs/vorkath.loc (21); configs/vorkath.seq (16); configs/vorkath.npc (14); configs/vorkath.obj (12) |
| minigames/minigame_warriorsguild | warriorsguild | loc 60, npc 40, obj 30, seq 23, varbit 12, spotanim 11, varp 6, inv 2, dbrow 1, mapelement 1 | configs/warriorsguild.loc (60); configs/warriorsguild.npc (40); configs/warriorsguild.obj (30); configs/warriorsguild.seq (23) |
| minigames/minigame_wilderness_sword | wilderness sword | varp 1 | configs/wilderness_sword.varp (1) |
| minigames/minigame_wildy_bosses | wildy bosses | loc 30, varp 11, seq 9, varbit 8, obj 5, npc 3, enum 1 | configs/wildy_bosses.loc (21); configs/wildy_bosses.varp (10); configs/escape_caves.loc (9); configs/wildy_bosses.seq (9) |
| minigames/minigame_wildyslayer | wildyslayer | npc 26, loc 17, dbrow 1 | configs/wildyslayer.npc (26); configs/wildyslayer.loc (17); configs/wildyslayer.dbrow (1) |
| minigames/minigame_wintertodt | wintertodt | loc 72, obj 35, varp 24, npc 19, seq 6, mapelement 5, varbit 5, spotanim 3, dbrow 2, enum 2, hitsplat 2, healthbar 1 | configs/wintertodt.loc (72); configs/wintertodt.obj (35); configs/wintertodt.varp (24); configs/wintertodt.npc (19) |
| minigames/minigame_zenyte | zenyte | obj 6 | configs/zenyte.obj (6) |
| minigames/minigame_zulrah | zulrah | dbrow 84, varp 42, obj 39, seq 23, npc 22, loc 14, spotanim 5, varbit 2, dbtable 1, enum 1, mapelement 1 | configs/zulrah_phase.dbrow (47); configs/zulrah.obj (39); configs/zulrah.varp (39); configs/zulrah.dbrow (37) |
| npc | npc | npc 691, seq 170, spotanim 16, varbit 1 | configs/tolerance.npc (106); configs/npc.npc (34); configs/test_silly.npc (31); configs/barbarian.npc (18) |
| player | player | npc 512, obj 374, varp 353, idk 305, varbit 248, dbrow 53, param 53, enum 31, struct 30, varc 29, loc 12, inv 5, hitsplat 2, dbtable 1 | configs/player.npc (512); configs/player.varbit (213); configs/dummy.obj (211); configs/varp_defaults.varp (205) |
| quests | quests | loc 196, varbit 122, varp 59, dbrow 28, mapelement 17, enum 8, spotanim 1 | configs/quest_start_icons.loc (196); configs/speedrun.varbit (60); configs/speedrun.varp (37); configs/quests.dbrow (28) |
| quests/quest_aluftaloft | aluftaloft | npc 32, seq 18, varbit 18, loc 16, obj 15, spotanim 6, varp 6 | configs/aluftaloft.npc (32); configs/aluftaloft.seq (18); configs/aluftaloft.loc (16); configs/quest_aluftaloft.varbit (16) |
| quests/quest_animalmagnetism | animalmagnetism | varbit 40, seq 38, obj 27, npc 13, varp 6, loc 3, inv 2, spotanim 2, dbrow 1, enum 1, mapelement 1 | configs/animalmagnetism.varbit (39); configs/animalmagnetism.seq (38); configs/animalmagnetism.obj (21); configs/animalmagnetism.npc (10) |
| quests/quest_anl | anl | obj 27 | configs/anl.obj (27) |
| quests/quest_anothersliceofham | anothersliceofham | loc 248, seq 66, npc 52, obj 30, varbit 14, spotanim 5, dbrow 4, varp 3, enum 1, mapelement 1 | configs/anothersliceofham.loc (246); configs/anothersliceofham.seq (65); configs/slice.npc (35); configs/anothersliceofham.obj (30) |
| quests/quest_arena | arena | npc 47, seq 31, loc 9, obj 8, varbit 5, dbrow 2, mapelement 2, spotanim 2, varp 2, enum 1 | configs/quest_arena.npc (47); configs/arena.seq (28); configs/arena.loc (9); configs/quest_arena.obj (8) |
| quests/quest_arthur | arthur | obj 10, loc 9, npc 6, seq 3, varp 3, dbrow 1, mapelement 1 | configs/quest_arthur.obj (9); configs/quest_arthur.loc (6); configs/arthur.loc (3); configs/quest_arthur.npc (3) |
| quests/quest_ascentofarceuus | ascentofarceuus | loc 61, npc 25, varbit 13, obj 2, seq 2, dbrow 1, mapelement 1, varp 1 | configs/ascentofarceuus.loc (61); configs/ascentofarceuus.npc (25); configs/quest_ascentofarceuus.varbit (10); configs/ascentofarceuus.varbit (3) |
| quests/quest_atailoftwocats | atailoftwocats | npc 33, seq 28, loc 25, varbit 24, obj 14, varp 7, dbrow 3, enum 2, mapelement 1 | configs/twocats.npc (26); configs/atailoftwocats.loc (25); configs/atailoftwocats.seq (25); configs/twocats.obj (14) |
| quests/quest_atfirstlight | atfirstlight | loc 13, varbit 10, npc 8, obj 6, dbrow 5, mapelement 1, seq 1, varp 1 | configs/atfirstlight.loc (13); configs/atfirstlight.npc (8); configs/quest_atfirstlight.varbit (8); configs/atfirstlight.obj (6) |
| quests/quest_ball | ball | loc 12, obj 10, npc 6, varp 2, dbrow 1, enum 1, mapelement 1, varbit 1 | configs/ball.loc (11); configs/quest_ball.obj (10); configs/witches_house.npc (6); configs/quest_ball.varp (2) |
| quests/quest_barbariantraining | barbariantraining | obj 136, seq 24, varbit 16, npc 2, spotanim 1, struct 1, varp 1 | configs/barbariantraining.obj (136); configs/barbariantraining.seq (24); configs/barbariantraining.varbit (16); configs/barbariantraining.npc (2) |
| quests/quest_barcrawl | barcrawl | obj 2, varp 2, dbrow 1, npc 1, varbit 1 | configs/quest_barcrawl.obj (2); configs/barcrawl.varp (2); configs/barcrawl.dbrow (1); configs/barcrawl.npc (1) |
| quests/quest_bearyoursoul | bearyoursoul | obj 5, dbrow 2, varbit 1 | configs/bearyoursoul.obj (5); configs/bearyoursoul.dbrow (2); configs/quest_bearyoursoul.varbit (1) |
| quests/quest_belowicemountain | belowicemountain | npc 51, loc 33, seq 17, varbit 9, dbrow 4, varp 4, obj 2, mapelement 1 | configs/belowicemountain.npc (51); configs/belowicemountain.loc (33); configs/belowicemountain.seq (17); configs/quest_belowicemountain.varbit (7) |
| quests/quest_beneathcursedsands | beneathcursedsands | loc 150, npc 131, varbit 29, obj 18, seq 13, dbrow 6, spotanim 6, varp 5, mapelement 1, param 1, varc 1 | configs/beneathcursedsands.loc (150); configs/beneathcursedsands.npc (131); configs/beneathcursedsands.obj (18); configs/quest_beneathcursedsands.varbit (18) |
| quests/quest_betweenarock | betweenarock | obj 32, seq 28, npc 24, varbit 15, varp 14, loc 9, dbrow 4, mapelement 2, struct 1 | configs/betweenarock.obj (32); configs/betweenarock.seq (28); configs/betweenarock.npc (24); configs/betweenarock.varp (14) |
| quests/quest_biohazard | biohazard | obj 30, loc 19, npc 13, varbit 4, seq 3, dbrow 1, enum 1, mapelement 1, spotanim 1, varp 1 | configs/quest_biohazard.obj (30); configs/quest_biohazard.loc (13); configs/quest_biohazard.npc (10); configs/biohazard.loc (6) |
| quests/quest_birdsandthewasps | birdsandthewasps | npc 24, obj 18, varbit 14, loc 8, seq 4, dbrow 1, inv 1, mapelement 1, varp 1 | configs/birdsandthewasps.npc (24); configs/birdsandthewasps.obj (18); configs/birdsandthewasps.loc (8); configs/birdsandthewasps.varbit (7) |
| quests/quest_blackarmgang | blackarmgang | obj 23, loc 7, varbit 3, npc 2, varp 2, dbrow 1, enum 1, mapelement 1 | configs/quest_blackarmgang.obj (15); configs/blackarmgang.obj (8); configs/quest_blackarmgang.loc (7); configs/quest_blackarmgang.varbit (3) |
| quests/quest_blackknight | blackknight | npc 12, loc 11, varbit 11, obj 7, seq 5, dbrow 3, mapelement 3, spotanim 3, varp 3 | configs/quest_blackknight.npc (12); configs/blackknight.loc (8); configs/blackknight.varbit (8); configs/blackknight.obj (7) |
| quests/quest_bloodmoonrises | bloodmoonrises | npc 392, seq 314, loc 230, spotanim 96, varbit 21, dbrow 16, obj 16, varp 4, mapelement 1, param 1 | configs/bloodmoonrises.npc (392); configs/bloodmoonrises.seq (311); configs/bloodmoonrises.loc (229); configs/bloodmoonrises.spotanim (96) |
| quests/quest_bonevoyage | bonevoyage | loc 36, npc 14, obj 6, varbit 5, varp 5, seq 2, dbrow 1, mapelement 1 | configs/quest_bonevoyage.loc (33); configs/bonevoyage.npc (14); configs/bonevoyage.obj (6); configs/bonevoyage.varbit (5) |
| quests/quest_cabinfever | cabinfever | loc 128, npc 45, varbit 27, obj 23, seq 18, spotanim 6, varp 4, dbrow 2, enum 1, mapelement 1 | configs/cabinfever.loc (128); configs/cabinfever.npc (45); configs/cabinfever.obj (23); configs/quest_cabinfever.varbit (22) |
| quests/quest_championschallenge | championschallenge | seq 57, loc 47, obj 25, npc 18, varbit 15, spotanim 13, varp 3, dbrow 2, enum 2, mapelement 1 | configs/championschallenge.seq (56); configs/quest_championschallenge.loc (47); configs/championschallenge.obj (25); configs/championschallenge.npc (18) |
| quests/quest_childrenofthesun | childrenofthesun | npc 79, varbit 13, loc 10, seq 5, dbrow 3, mapelement 1, varp 1 | configs/childrenofthesun.npc (79); configs/childrenofthesun.varbit (13); configs/childrenofthesun.loc (10); configs/childrenofthesun.seq (5) |
| quests/quest_chompybird | chompybird | obj 60, seq 19, loc 14, npc 11, enum 3, spotanim 2, struct 2, dbrow 1, mapelement 1, varp 1 | configs/cbhat.obj (36); configs/chompybird.seq (17); configs/quest_chompybird.obj (16); configs/quest_chompybird.loc (11) |
| quests/quest_clientofkourend | clientofkourend | obj 22, varbit 13, npc 4, dbrow 1, mapelement 1, struct 1, varp 1 | configs/clientofkourend.obj (22); configs/clientofkourend.varbit (13); configs/clientofkourend.npc (4); configs/clientofkourend.dbrow (1) |
| quests/quest_cog | cog | loc 16, obj 10, npc 3, mapelement 2, varp 2, dbrow 1, enum 1 | configs/quest_cog.loc (16); configs/quest_cog.obj (10); configs/quest_cog.npc (3); configs/cog.mapelement (2) |
| quests/quest_coldwar | coldwar | loc 221, seq 85, npc 43, obj 18, varbit 18, dbrow 5, spotanim 5, enum 1, mapelement 1 | configs/coldwar.loc (221); configs/coldwar.seq (85); configs/coldwar.npc (43); configs/coldwar.obj (18) |
| quests/quest_contact | contact | loc 114, npc 53, seq 35, varbit 22, spotanim 10, dbrow 6, obj 4, inv 3, enum 1, mapelement 1, varp 1 | configs/contact.loc (114); configs/contact.npc (53); configs/contact.seq (35); configs/quest_contact.varbit (14) |
| quests/quest_cook | cook | loc 16, seq 3, dbrow 2, mapelement 1, varbit 1, varp 1 | configs/quest_cook.loc (16); configs/cook.seq (3); configs/cook.dbrow (2); configs/cook.mapelement (1) |
| quests/quest_corsaircurse | corsaircurse | npc 35, loc 13, seq 12, varbit 6, varp 2, dbrow 1, mapelement 1, obj 1, spotanim 1 | configs/corsaircurse.npc (35); configs/corsaircurse.loc (13); configs/corsaircurse.seq (7); configs/quest_corsaircurse.seq (5) |
| quests/quest_crab | crab | (declared) |  |
| quests/quest_crabquest | crabquest | varbit 48, loc 46, obj 30, seq 22, npc 17, spotanim 4, varp 3 | configs/quest_crabquest.loc (46); configs/crabquest.varbit (32); configs/crabquest.obj (30); configs/crabquest.seq (21) |
| quests/quest_crest | crest | obj 18, loc 14, npc 6, varbit 4, varp 3, mapelement 2, dbrow 1, enum 1 | configs/quest_crest.obj (18); configs/quest_crest.loc (13); configs/quest_crest.npc (5); configs/quest_crest.varbit (3) |
| quests/quest_currentaffairs | currentaffairs | varbit 27, obj 19, npc 6, varp 4, seq 3, loc 2, dbrow 1, mapelement 1 | configs/quest_currentaffairs.varbit (25); configs/currentaffairs.obj (19); configs/currentaffairs.npc (6); configs/currentaffairs.varp (4) |
| quests/quest_curseofarrav | curseofarrav | loc 452, seq 76, varbit 30, npc 29, obj 18, spotanim 15, dbrow 6, varp 4, mapelement 1 | configs/curseofarrav.loc (447); configs/curseofarrav.seq (76); configs/curseofarrav.npc (29); configs/curseofarrav.varbit (26) |
| quests/quest_curseoftheemptylord | curseoftheemptylord | npc 14, obj 12, seq 2, varbit 2, dbrow 1 | configs/curseoftheemptylord.npc (14); configs/curseoftheemptylord.obj (12); configs/quest_curseoftheemptylord.seq (2); configs/quest_curseoftheemptylord.varbit (2) |
| quests/quest_daddyshome | daddyshome | loc 79, obj 9, varbit 8, seq 5, npc 3, dbrow 1, mapelement 1, varp 1 | configs/daddyshome.loc (79); configs/daddyshome.obj (9); configs/quest_daddyshome.varbit (8); configs/daddyshome.npc (3) |
| quests/quest_darknessofhallowvale | darknessofhallowvale | loc 305, npc 204, seq 100, obj 34, varbit 29, spotanim 12, dbrow 3, enum 1, mapelement 1, varp 1 | configs/darknessofhallowvale.loc (305); configs/darknessofhallowvale.npc (204); configs/darknessofhallowvale.seq (100); configs/darknessofhallowvale.obj (34) |
| quests/quest_death | death | loc 109, npc 47, obj 24, seq 22, varp 4, dbrow 2, enum 2, spotanim 2, mapelement 1, varbit 1 | configs/quest_death.loc (88); configs/quest_death.obj (24); configs/quest_death.npc (22); configs/death.loc (21) |
| quests/quest_deathontheisle | deathontheisle | npc 92, obj 52, varbit 49, loc 48, seq 15, spotanim 5, varp 2, dbrow 1, mapelement 1 | configs/deathontheisle.npc (92); configs/deathontheisle.obj (52); configs/quest_deathontheisle.varbit (49); configs/deathontheisle.loc (48) |
| quests/quest_deathtothedorgeshuun | deathtothedorgeshuun | seq 61, loc 57, npc 51, varbit 24, obj 13, spotanim 12, dbrow 3, varp 2, mapelement 1 | configs/deathtothedorgeshuun.seq (59); configs/deathtothedorgeshuun.loc (53); configs/dttd_mill.npc (45); configs/quest_deathtothedorgeshuun.varbit (24) |
| quests/quest_defenderofvarrock | defenderofvarrock | loc 132, npc 79, varbit 16, seq 9, obj 7, dbrow 4, mapelement 1, param 1, spotanim 1, varp 1 | configs/defenderofvarrock.npc (79); configs/quest_defenderofvarrock.loc (68); configs/defenderofvarrock.loc (64); configs/quest_defenderofvarrock.varbit (16) |
| quests/quest_demon | demon | seq 30, loc 26, varbit 18, varp 12, spotanim 8, obj 7, dbrow 4, npc 4, enum 1, mapelement 1 | configs/demon.seq (30); configs/quest_demon.loc (20); configs/quest_demon.varp (11); configs/quest_demon.varbit (10) |
| quests/quest_depthsofdespair | depthsofdespair | npc 10, varbit 5, obj 4, loc 3, dbrow 1, mapelement 1, varp 1 | configs/depthsofdespair.npc (10); configs/depthsofdespair.varbit (5); configs/depthsofdespair.obj (4); configs/depthsofdespair.loc (3) |
| quests/quest_desertrescue | desertrescue | loc 53, npc 40, obj 33, seq 19, varbit 18, dbrow 4, varp 4, enum 1, mapelement 1 | configs/desertrescue.loc (53); configs/desertrescue.npc (40); configs/desertrescue.obj (33); configs/desertrescue.seq (19) |
| quests/quest_deserttreasure | deserttreasure | loc 114, varbit 87, obj 71, npc 58, seq 45, varp 19, spotanim 7, dbrow 4, enum 1, mapelement 1 | configs/deserttreasure.loc (93); configs/deserttreasure.obj (71); configs/deserttreasure.npc (56); configs/deserttreasure.varbit (51) |
| quests/quest_deserttreasureii | deserttreasureii | loc 859, npc 210, varbit 136, obj 128, seq 111, spotanim 80, dbrow 49, varp 18, dbtable 9, enum 2, inv 1, mapelement 1 | configs/deserttreasureii.loc (859); configs/deserttreasureii.npc (210); configs/deserttreasureii.obj (128); configs/deserttreasureii.seq (111) |
| quests/quest_deviousminds | deviousminds | obj 12, npc 7, seq 7, varbit 6, loc 5, spotanim 3, dbrow 1, enum 1, mapelement 1 | configs/deviousminds.obj (12); configs/deviousminds.npc (7); configs/deviousminds.seq (7); configs/quest_deviousminds.varbit (6) |
| quests/quest_dogq | dogq | (declared) |  |
| quests/quest_doric | doric | dbrow 1, loc 1, mapelement 1, npc 1, varp 1 | configs/doric.dbrow (1); configs/quest_doric.loc (1); configs/doric.mapelement (1); configs/doric.npc (1) |
| quests/quest_dragon | dragon | loc 194, seq 40, obj 26, varbit 22, npc 18, spotanim 11, dbrow 7, varp 3, mapelement 2, enum 1 | configs/quest_dragon.loc (181); configs/dragon.seq (40); configs/quest_dragon.obj (24); configs/quest_dragon.varbit (22) |
| quests/quest_dragonslayer2 | dragonslayer2 | loc 552, npc 134, varbit 109, seq 90, obj 89, spotanim 18, varp 11, dbrow 9, mapelement 1, struct 1 | configs/dragonslayer2.loc (552); configs/dragonslayer2.npc (134); configs/dragonslayer2.obj (89); configs/dragonslayer2.seq (84) |
| quests/quest_dreammentor | dreammentor | seq 79, loc 46, npc 28, varbit 27, spotanim 22, obj 18, dbrow 7, varp 6, inv 2, enum 1, mapelement 1 | configs/dreammentor.seq (79); configs/dreammentor.loc (46); configs/dreammentor.npc (28); configs/dreammentor.spotanim (22) |
| quests/quest_druid | druid | varbit 18, obj 8, varp 2, dbrow 1, enum 1, loc 1, mapelement 1 | configs/druid.varbit (18); configs/quest_druid.obj (8); configs/druid.dbrow (1); configs/quest_items.enum (1) |
| quests/quest_druidspirit | druidspirit | loc 43, obj 29, seq 15, spotanim 12, npc 5, varp 5, varbit 3, dbrow 1, enum 1, mapelement 1 | configs/quest_druidspirit.loc (43); configs/quest_druidspirit.obj (29); configs/druidspirit.seq (15); configs/druidspirit.spotanim (12) |
| quests/quest_drunkmonk | drunkmonk | obj 2, dbrow 1, mapelement 1, npc 1, varp 1 | configs/quest_drunkmonk.obj (2); configs/drunkmonk.dbrow (1); configs/drunkmonk.mapelement (1); configs/quest_drunkmonk.npc (1) |
| quests/quest_eadgar | eadgar | loc 22, obj 22, npc 15, varbit 8, varp 5, seq 4, struct 3, dbrow 2, spotanim 2, enum 1, mapelement 1 | configs/quest_eadgar.obj (20); configs/quest_eadgar.loc (17); configs/quest_eadgar.npc (10); configs/eadgar.varbit (8) |
| quests/quest_eaglepeak | eaglepeak | loc 191, seq 34, obj 32, varbit 28, npc 20, spotanim 11, dbrow 2, varp 2, enum 1, mapelement 1 | configs/eaglepeak.loc (191); configs/eaglepeak.obj (32); configs/eaglepeak.seq (32); configs/quest_eaglepeak.varbit (27) |
| quests/quest_elemental_workshop | elemental workshop | loc 122, seq 42, obj 19, varbit 11, npc 5, dbrow 2, enum 1, mapelement 1, spotanim 1 | configs/quest_elemental_workshop.loc (97); configs/elemental_workshop.loc (25); configs/elemental_workshop.seq (21); configs/quest_elemental_workshop.seq (21) |
| quests/quest_elementalworkshopii | elementalworkshopii | loc 168, varbit 102, seq 34, obj 27, npc 8, spotanim 5, varp 4, dbrow 2, enum 1, mapelement 1, struct 1 | configs/quest_elementalworkshopii.loc (118); configs/elementalworkshopii.varbit (82); configs/elementalworkshopii.loc (50); configs/elementalworkshopii.seq (32) |
| quests/quest_elena | elena | loc 32, npc 17, obj 16, seq 11, varbit 11, varp 3, dbrow 1, enum 1, mapelement 1 | configs/elena.loc (18); configs/quest_elena.varbit (11); configs/elena.npc (10); configs/elena.seq (9) |
| quests/quest_enakhraslament | enakhraslament | loc 209, varbit 64, obj 62, seq 31, npc 29, spotanim 14, varp 3, dbrow 2, enum 1, mapelement 1 | configs/enakhraslament.loc (209); configs/enakhraslament.obj (62); configs/quest_enakhraslament.varbit (54); configs/enakhraslament.seq (31) |
| quests/quest_enlightenedjourney | enlightenedjourney | seq 52, loc 47, obj 30, spotanim 30, varbit 24, npc 23, enum 5, dbrow 2, mapelement 1, varp 1 | configs/enlightenedjourney.seq (50); configs/enlightenedjourney.loc (47); configs/zep_flight.obj (30); configs/enlightenedjourney.spotanim (30) |
| quests/quest_entertheabyss | entertheabyss | varbit 39, obj 6, varp 5, npc 2, dbrow 1, inv 1 | configs/entertheabyss.varbit (27); configs/quest_entertheabyss.varbit (12); configs/entertheabyss.obj (6); configs/entertheabyss.varp (5) |
| quests/quest_ethicallyacquiredantiquities | ethicallyacquiredantiquities | dbrow 20, varbit 16, loc 8, obj 8, npc 7, dbtable 1, mapelement 1, varp 1 | configs/ethicallyacquiredantiquities.dbrow (20); configs/quest_ethicallyacquiredantiquities.varbit (15); configs/ethicallyacquiredantiquities.loc (8); configs/ethicallyacquiredantiquities.obj (8) |
| quests/quest_fairytale1 | fairytale1 | varbit 34, npc 19, seq 11, obj 10, loc 9, varp 3, dbrow 1, enum 1, mapelement 1, struct 1 | configs/fairytale1.varbit (28); configs/fairytale1.npc (19); configs/fairytale1.obj (10); configs/fairytale1.loc (9) |
| quests/quest_fairytale2 | fairytale2 | loc 159, npc 72, seq 51, obj 24, varbit 11, dbrow 3, enum 1, mapelement 1, struct 1 | configs/fairytale2.loc (159); configs/fairytale2.npc (72); configs/fairytale2.seq (45); configs/fairytale2.obj (24) |
| quests/quest_fenkenstrain | fenkenstrain | loc 81, varbit 57, obj 42, seq 25, npc 13, varp 8, dbrow 4, mapelement 2, enum 1 | configs/fenkenstrain.loc (81); configs/fenkenstrain.obj (42); configs/fenkenstrain.varbit (36); configs/quest_fenkenstrain.varbit (21) |
| quests/quest_finaldawn | finaldawn | npc 216, loc 187, dbrow 89, seq 78, spotanim 73, varbit 35, obj 21, dbtable 7, varp 4, mapelement 1 | configs/finaldawn.npc (216); configs/finaldawn.loc (187); configs/finaldawn.dbrow (89); configs/finaldawn.seq (78) |
| quests/quest_fishingcompo | fishingcompo | loc 28, obj 6, varp 4, varbit 3, npc 2, dbrow 1, enum 1, mapelement 1, seq 1 | configs/quest_fishingcompo.loc (23); configs/quest_fishingcompo.obj (6); configs/fishingcompo.loc (5); configs/quest_fishingcompo.varbit (3) |
| quests/quest_fluffs | fluffs | obj 47, npc 23, varp 9, loc 4, seq 4, param 3, varbit 1 | configs/quest_fluffs.obj (47); configs/quest_fluffs.npc (23); configs/quest_fluffs.varp (8); configs/quest_fluffs.loc (3) |
| quests/quest_forgettabletale | forgettabletale | varbit 50, loc 44, obj 27, npc 22, seq 21, varp 9, dbrow 3, enum 1, mapelement 1 | configs/forgettabletale.loc (44); configs/quest_forgettabletale.varbit (44); configs/forgettabletale.obj (27); configs/forgettabletale.npc (22) |
| quests/quest_forsakentower | forsakentower | loc 82, varbit 59, dbrow 22, obj 17, npc 9, varp 7, mapelement 2, enum 1 | configs/forsakentower.loc (82); configs/forsakentower.varbit (59); configs/forsakentower_maplinks.dbrow (20); configs/forsakentower.obj (17) |
| quests/quest_fremennikexiles | fremennikexiles | varbit 43, loc 37, npc 25, seq 14, obj 12, dbrow 6, varp 5, spotanim 3, enum 1, mapelement 1, varc 1 | configs/fremennikexiles.varbit (43); configs/fremennikexiles.loc (31); configs/fremennikexiles.npc (25); configs/fremennikexiles.seq (14) |
| quests/quest_gardenofdeath | gardenofdeath | obj 32, loc 22, varp 7, dbrow 2, enum 1, mapelement 1, seq 1, varbit 1 | configs/gardenofdeath.obj (32); configs/gardenofdeath.loc (22); configs/gardenofdeath.varp (7); configs/gardenofdeath.dbrow (2) |
| quests/quest_gardenoftranquility | gardenoftranquility | loc 79, varbit 31, obj 27, seq 17, npc 10, varp 8, dbrow 1, enum 1, mapelement 1 | configs/gardenoftranquility.loc (79); configs/gardenoftranquility.varbit (31); configs/gardenoftranquility.obj (27); configs/gardenoftranquility.seq (17) |
| quests/quest_generalsshadow | generalsshadow | npc 14, obj 6, seq 4, dbrow 2, loc 2, varbit 2, spotanim 1 | configs/generalsshadow.npc (14); configs/generalsshadow.obj (6); configs/generalsshadow.seq (4); configs/generalsshadow.dbrow (2) |
| quests/quest_gettingahead | gettingahead | loc 41, obj 9, npc 6, varbit 6, seq 2, dbrow 1, mapelement 1, varp 1 | configs/gettingahead.loc (41); configs/gettingahead.obj (9); configs/gettingahead.npc (6); configs/gettingahead.varbit (6) |
| quests/quest_ghostsahoy | ghostsahoy | loc 190, obj 52, npc 24, seq 23, varbit 18, varp 16, dbrow 1, enum 1, mapelement 1, spotanim 1, struct 1 | configs/ghostsahoy.loc (190); configs/ghostsahoy.obj (52); configs/ghostsahoy.npc (24); configs/ghostsahoy.seq (22) |
| quests/quest_giantdwarf | giantdwarf | obj 27, varp 21, loc 18, varbit 15, seq 8, dbrow 2, enum 1, mapelement 1, npc 1 | configs/giantdwarf.obj (27); configs/giantdwarf.varp (21); configs/giantdwarf.loc (18); configs/giantdwarf.varbit (15) |
| quests/quest_gobdip | gobdip | obj 25, npc 10, varbit 7, loc 4, seq 2, dbrow 1, enum 1, mapelement 1, varp 1 | configs/quest_gobdip.obj (21); configs/quest_gobdip.varbit (7); configs/gobdip.npc (6); configs/gobdip.loc (4) |
| quests/quest_golem | golem | loc 117, varbit 34, obj 20, npc 7, varp 5, seq 3, dbrow 1, enum 1, mapelement 1 | configs/golem.loc (117); configs/golem.varbit (34); configs/golem.obj (20); configs/golem.npc (7) |
| quests/quest_grail | grail | npc 10, obj 10, dbrow 1, enum 1, loc 1, mapelement 1, struct 1, varp 1 | configs/quest_grail.obj (10); configs/fisher_realm.npc (6); configs/quest_grail.npc (3); configs/grail.dbrow (1) |
| quests/quest_grandtree | grandtree | obj 24, loc 20, npc 20, varp 4, enum 2, seq 2, dbrow 1, mapelement 1, varbit 1 | configs/quest_grandtree.obj (24); configs/quest_grandtree.npc (20); configs/quest_grandtree.loc (18); configs/quest_grandtree.varp (4) |
| quests/quest_graveyard | graveyard | loc 392, npc 88, varbit 66, seq 41, obj 21, varp 10, dbrow 3, enum 1, struct 1 | configs/graveyard.loc (392); configs/graveyard.npc (88); configs/graveyard.seq (39); configs/graveyard.varbit (34) |
| quests/quest_grimtales | grimtales | loc 221, seq 28, obj 27, varbit 18, npc 13, dbrow 3, spotanim 3, enum 1, mapelement 1 | configs/grimtales.loc (221); configs/grimtales.obj (27); configs/quest_grimtales.seq (18); configs/grimtales.varbit (18) |
| quests/quest_handinthesand | handinthesand | obj 31, varbit 27, loc 14, npc 11, seq 4, varp 4, dbrow 1, enum 1, mapelement 1 | configs/handsand.obj (31); configs/handinthesand.varbit (17); configs/handsand.loc (12); configs/handsand.varbit (10) |
| quests/quest_haunted | haunted | loc 51, varbit 19, obj 17, varp 6, npc 5, dbrow 2, enum 1, mapelement 1, param 1, seq 1 | configs/quest_haunted.loc (28); configs/haunted.loc (23); configs/quest_haunted.varbit (18); configs/quest_haunted.obj (16) |
| quests/quest_hauntedmine | hauntedmine | loc 48, seq 26, varbit 22, npc 15, obj 13, dbrow 5, spotanim 3, mapelement 2, varp 2, enum 1 | configs/hauntedmine.loc (44); configs/hauntedmine.seq (24); configs/hauntedmine.varbit (22); configs/quest_hauntedmine.npc (13) |
| quests/quest_hazeelcult | hazeelcult | loc 28, npc 27, varbit 15, obj 9, varp 5, dbrow 1, enum 1, mapelement 1, param 1, seq 1 | configs/quest_hazeelcult.loc (25); configs/quest_hazeelcult.npc (25); configs/hazeelcult.varbit (14); configs/quest_hazeelcult.obj (8) |
| quests/quest_heartofdarkness | heartofdarkness | loc 110, npc 83, varbit 43, obj 22, seq 18, dbrow 16, varp 4, dbtable 2, inv 2, mapelement 1, struct 1 | configs/heartofdarkness.loc (110); configs/heartofdarkness.npc (83); configs/heartofdarkness.varbit (43); configs/heartofdarkness.obj (22) |
| quests/quest_hero | hero | loc 15, obj 14, npc 7, varbit 6, varp 2, dbrow 1, enum 1, mapelement 1, struct 1 | configs/quest_hero.obj (14); configs/quest_hero.loc (13); configs/quest_hero.npc (7); configs/hero.varbit (6) |
| quests/quest_hetty | hetty | obj 2, dbrow 1, enum 1, loc 1, mapelement 1, npc 1, varp 1 | configs/quest_hetty.obj (2); configs/hetty.dbrow (1); configs/quest_items.enum (1); configs/hetty.loc (1) |
| quests/quest_horror | horror | loc 83, varbit 73, obj 46, npc 30, seq 12, spotanim 8, varp 5, enum 4, dbrow 3, mapelement 1 | configs/quest_horror.loc (81); configs/quest_horror.obj (46); configs/quest_horror.varbit (41); configs/horror.varbit (32) |
| quests/quest_hunt | hunt | obj 9, varbit 5, varp 5, loc 3, dbrow 1, enum 1, mapelement 1 | configs/quest_hunt.obj (6); configs/hunt.varbit (5); configs/quest_hunt.varp (4); configs/quest_hunt.loc (3) |
| quests/quest_icthlarin | icthlarin | npc 67, varbit 62, loc 52, seq 29, obj 27, dbrow 3, varp 3, enum 1, inv 1, mapelement 1 | configs/icthlarin.npc (67); configs/icthlarin.varbit (62); configs/icthlarin.loc (52); configs/icthlarin.seq (29) |
| quests/quest_idesofmilk | idesofmilk | seq 46, obj 27, varbit 18, spotanim 17, loc 15, npc 11, varp 6, dbrow 3, mapelement 1 | configs/idesofmilk.seq (46); configs/idesofmilk.obj (27); configs/idesofmilk.spotanim (17); configs/idesofmilk.loc (15) |
| quests/quest_ikov | ikov | obj 19, loc 12, dbrow 10, npc 9, seq 5, varp 2, enum 1, mapelement 1, spotanim 1, varbit 1 | configs/quest_ikov.obj (19); configs/quest_ikov.loc (10); configs/quest_ikov.npc (9); configs/quest_ikov.dbrow (8) |
| quests/quest_imp | imp | obj 15, seq 14, loc 3, varp 2, dbrow 1, enum 1, mapelement 1, spotanim 1 | configs/imp.seq (14); configs/quest_imp.obj (12); configs/quest_imp.loc (3); configs/imp.obj (3) |
| quests/quest_impetuousimpulses | impetuousimpulses | (declared) |  |
| quests/quest_inaidofthemyreque | inaidofthemyreque | npc 59, loc 31, varbit 30, obj 29, seq 25, spotanim 6, varp 5, dbrow 4, enum 1, mapelement 1, param 1 | configs/myreque2.npc (59); configs/inaidofthemyreque.loc (29); configs/myreque2.obj (28); configs/inaidofthemyreque.seq (22) |
| quests/quest_insearchofknowledge | insearchofknowledge | varbit 13, obj 12, loc 3, varp 2, dbrow 1 | configs/insearchofknowledge.varbit (13); configs/insearchofknowledge.obj (12); configs/insearchofknowledge.loc (3); configs/insearchofknowledge.varp (2) |
| quests/quest_itexam | itexam | loc 111, obj 89, npc 13, varbit 10, varp 3, dbrow 2, seq 2, enum 1, mapelement 1 | configs/itexam.loc (102); configs/quest_itexam.obj (88); configs/quest_itexam.loc (9); configs/itexam.varbit (9) |
| quests/quest_itgronigen | itgronigen | loc 200, seq 27, obj 21, npc 18, varbit 14, varp 3, spotanim 2, dbrow 1, enum 1, mapelement 1 | configs/itgronigen.loc (187); configs/itgronigen.seq (26); configs/quest_itgronigen.npc (16); configs/itgronigen.varbit (13) |
| quests/quest_itwatchtower | itwatchtower | loc 122, varbit 55, obj 51, npc 25, seq 17, varp 5, spotanim 4, dbrow 1, enum 1, mapelement 1 | configs/quest_itwatchtower.loc (110); configs/quest_itwatchtower.obj (51); configs/itwatchtower.varbit (50); configs/quest_itwatchtower.npc (25) |
| quests/quest_junglepotion | junglepotion | loc 11, dbrow 1, mapelement 1 | configs/quest_junglepotion.loc (10); configs/junglepotion.dbrow (1); configs/junglepotion.loc (1); configs/junglepotion.mapelement (1) |
| quests/quest_kingdomdivided | kingdomdivided | loc 272, npc 163, seq 57, varbit 36, obj 33, spotanim 11, dbrow 7, varp 4, param 2, mapelement 1, struct 1 | configs/kingdomdivided.loc (272); configs/kingdomdivided.npc (163); configs/kingdomdivided.seq (57); configs/kingdomdivided.obj (33) |
| quests/quest_kingsransom | kingsransom | loc 418, npc 45, seq 40, varbit 37, obj 12, varp 4, dbrow 3, enum 1, mapelement 1, spotanim 1, struct 1 | configs/kingsransom.loc (418); configs/kingsransom.npc (45); configs/kingsransom.seq (40); configs/kingsransom.varbit (37) |
| quests/quest_landofthegoblins | landofthegoblins | loc 378, npc 117, seq 54, varbit 26, spotanim 23, obj 19, dbrow 5, varp 3, enum 1, mapelement 1 | configs/landofthegoblins.loc (378); configs/landofthegoblins.npc (117); configs/landofthegoblins.seq (54); configs/landofthegoblins.varbit (26) |
| quests/quest_legends | legends | loc 90, obj 67, dbrow 20, npc 19, seq 10, spotanim 5, varp 5, enum 2, dbtable 1, mapelement 1, param 1, varbit 1 | configs/quest_legends.loc (81); configs/quest_legends.obj (49); configs/quest_legends.npc (19); configs/legends_items.obj (18) |
| quests/quest_losttribe | losttribe | loc 29, npc 21, varbit 17, obj 15, seq 4, dbrow 2, varp 2, enum 1, mapelement 1 | configs/losttribe.loc (29); configs/losttribe.npc (21); configs/losttribe.varbit (16); configs/losttribe.obj (15) |
| quests/quest_lunardiplomacy | lunardiplomacy | loc 173, varbit 51, obj 32, seq 30, npc 7, varp 7, dbrow 4, enum 1, mapelement 1 | configs/lunardiplomacy.loc (173); configs/lunardiplomacy.varbit (51); configs/lunardiplomacy.obj (32); configs/lunardiplomacy.seq (30) |
| quests/quest_makingfriendswithmyarm | makingfriendswithmyarm | loc 171, npc 61, varbit 46, seq 32, obj 8, varp 6, dbrow 5, spotanim 4, mapelement 1, struct 1 | configs/makingfriendswithmyarm.loc (171); configs/makingfriendswithmyarm.npc (61); configs/makingfriendswithmyarm.varbit (46); configs/makingfriendswithmyarm.seq (32) |
| quests/quest_makinghistory | makinghistory | loc 22, obj 12, varbit 12, npc 9, varp 3, dbrow 1, enum 1, mapelement 1, seq 1 | configs/quest_makinghistory.loc (17); configs/makinghistory.obj (12); configs/makinghistory.npc (9); configs/makinghistory.varbit (9) |
| quests/quest_mcannon | mcannon | loc 42, obj 26, seq 23, varbit 12, npc 9, dbrow 3, enum 3, struct 3, varp 2, mapelement 1 | configs/quest_mcannon.obj (26); configs/mcannon.loc (24); configs/mcannon.seq (23); configs/quest_mcannon.loc (18) |
| quests/quest_meatandgreet | meatandgreet | npc 16, seq 10, varbit 10, varc 4, loc 2, obj 2, dbrow 1, mapelement 1, varp 1 | configs/meatandgreet.npc (16); configs/meatandgreet.seq (10); configs/meatandgreet.varbit (10); configs/meatandgreet.varc (4) |
| quests/quest_misc | misc | varbit 35, obj 11, varp 5, dbrow 2, mapelement 2, enum 1, loc 1 | configs/misc.varbit (21); configs/quest_misc.varbit (14); configs/misc.obj (11); configs/quest_misc.varp (5) |
| quests/quest_misthalinmystery | misthalinmystery | loc 66, npc 28, varbit 21, seq 12, obj 9, varp 5, dbrow 1, enum 1, mapelement 1 | configs/misthalinmystery.loc (66); configs/misthalinmystery.npc (28); configs/misthalinmystery.varbit (21); configs/misthalinmystery.seq (11) |
| quests/quest_mm | mm | loc 161, obj 138, npc 106, seq 49, varbit 36, enum 25, varp 7, dbrow 4, inv 3, param 2, mapelement 1, spotanim 1, struct 1 | configs/quest_mm.loc (161); configs/quest_mm.obj (127); configs/quest_mm.npc (106); configs/mm.seq (48) |
| quests/quest_monkeymadnessii | monkeymadnessii | loc 293, npc 92, varbit 47, obj 44, seq 35, spotanim 8, dbrow 5, varp 4, enum 1, mapelement 1 | configs/monkeymadnessii.loc (293); configs/monkeymadnessii.npc (92); configs/monkeymadnessii.varbit (47); configs/monkeymadnessii.obj (44) |
| quests/quest_mortton | mortton | obj 40, param 21, enum 13, npc 12, varp 9, varbit 5, loc 3, dbrow 2, seq 2, mapelement 1 | configs/quest_mortton.obj (40); configs/quest_mortton.param (21); configs/quest_mortton.enum (13); configs/quest_mortton.npc (12) |
| quests/quest_mountaindaughter | mountaindaughter | loc 63, obj 26, npc 19, seq 17, varbit 14, dbrow 1, enum 1, mapelement 1, varp 1 | configs/quest_mountaindaughter.loc (41); configs/mountaindaughter.obj (24); configs/mountaindaughter.loc (22); configs/quest_mountaindaughter.npc (19) |
| quests/quest_mourningsendparti | mourningsendparti | obj 49, loc 21, varbit 19, seq 5, dbrow 3, npc 3, enum 1, mapelement 1, struct 1, varp 1 | configs/mourningsendparti.obj (49); configs/mourningsendparti.loc (21); configs/mourningsendparti.varbit (19); configs/mourningsendparti.seq (5) |
| quests/quest_mourningsendpartii | mourningsendpartii | loc 329, varbit 235, obj 42, varp 24, npc 21, seq 15, dbrow 2, mapelement 1, spotanim 1 | configs/mend2.loc (246); configs/mourningsendpartii.varbit (216); configs/mourningsendpartii.loc (83); configs/mourningsendpartii.obj (42) |
| quests/quest_murder | murder | obj 54, loc 46, npc 15, varp 4, mapelement 2, param 2, dbrow 1, enum 1, seq 1 | configs/quest_murder.obj (54); configs/quest_murder.loc (36); configs/murder.loc (10); configs/sinclair_mansion.npc (9) |
| quests/quest_myarmsbigadventure | myarmsbigadventure | loc 116, seq 51, npc 37, varbit 24, spotanim 22, obj 6, varp 3, dbrow 2, enum 1, mapelement 1, struct 1 | configs/myarmsbigadventure.loc (116); configs/myarmsbigadventure.seq (51); configs/myarmsbigadventure.npc (37); configs/myarmsbigadventure.spotanim (22) |
| quests/quest_nightatthetheatre | nightatthetheatre | loc 85, npc 36, varbit 11, obj 8, seq 7, spotanim 6, dbrow 2, varp 2, mapelement 1 | configs/nightatthetheatre.loc (85); configs/nightatthetheatre.npc (36); configs/nightatthetheatre.varbit (11); configs/nightatthetheatre.obj (8) |
| quests/quest_olafsquest | olafsquest | loc 127, obj 27, npc 18, seq 15, varbit 13, dbrow 1, enum 1, mapelement 1, varp 1 | configs/olafsquest.loc (127); configs/olafsquest.obj (27); configs/olafsquest.npc (18); configs/olafsquest.seq (15) |
| quests/quest_onesmallfavour | onesmallfavour | obj 71, loc 63, varbit 11, npc 10, seq 3, varp 3, dbrow 1, enum 1, mapelement 1 | configs/onesmallfavour.obj (71); configs/onesmallfavour.loc (63); configs/onesmallfavour.npc (10); configs/quest_onesmallfavour.varbit (10) |
| quests/quest_pandemonium | pandemonium | loc 70, npc 22, seq 8, obj 5, dbrow 3, mapelement 2, varbit 2, varp 1 | configs/pandemonium.loc (70); configs/pandemonium.npc (22); configs/pandemonium.seq (6); configs/pandemonium.obj (5) |
| quests/quest_pathofglouphrie | pathofglouphrie | loc 317, seq 75, npc 49, varbit 20, obj 15, varp 8, dbrow 7, spotanim 6, mapelement 1 | configs/pathofglouphrie.loc (317); configs/pathofglouphrie.seq (75); configs/pathofglouphrie.npc (49); configs/pathofglouphrie.obj (15) |
| quests/quest_perilousmoons | perilousmoons | loc 91, seq 90, varbit 86, obj 80, npc 63, spotanim 51, varp 17, dbrow 3, inv 1, mapelement 1, struct 1, varc 1 | configs/perilousmoons.seq (90); configs/perilousmoons.loc (89); configs/perilousmoons.obj (80); configs/perilousmoons.varbit (69) |
| quests/quest_piratestreasure | piratestreasure | loc 17 | configs/piratestreasure.loc (17) |
| quests/quest_porcineofinterest | porcineofinterest | loc 44, varbit 9, npc 7, seq 7, obj 4, dbrow 2, mapelement 1, spotanim 1, varp 1 | configs/porcineofinterest.loc (44); configs/porcineofinterest.npc (7); configs/porcineofinterest.seq (7); configs/quest_porcineofinterest.varbit (6) |
| quests/quest_priest | priest | loc 9, obj 5, seq 4, varbit 4, npc 2, varp 2, dbrow 1, mapelement 1, spotanim 1 | configs/priest.loc (9); configs/quest_priest.obj (4); configs/priest.seq (4); configs/quest_priest.npc (2) |
| quests/quest_priestperil | priestperil | loc 70, obj 20, npc 11, seq 7, varbit 7, enum 5, dbrow 1, mapelement 1, spotanim 1, varp 1 | configs/priestperil.loc (70); configs/priestperil.obj (20); configs/quest_priestperil.npc (11); configs/priestperil.seq (7) |
| quests/quest_prince | prince | obj 11, varbit 9, varp 3, dbrow 2, npc 2, enum 1, loc 1, mapelement 1 | configs/quest_prince.obj (10); configs/prince.varbit (8); configs/prince.dbrow (2); configs/quest_prince.npc (2) |
| quests/quest_pryingtimes | pryingtimes | varbit 268, dbrow 67, varp 13, loc 6, npc 4, obj 3, mapelement 1 | configs/pryingtimes.varbit (264); configs/pryingtimes.dbrow (67); configs/pryingtimes.varp (13); configs/pryingtimes.loc (6) |
| quests/quest_queenofthieves | queenofthieves | npc 11, loc 7, varbit 5, obj 2, dbrow 1, mapelement 1, varp 1 | configs/queenofthieves.npc (11); configs/queenofthieves.loc (7); configs/quest_queenofthieves.varbit (4); configs/queenofthieves.obj (2) |
| quests/quest_ragandboneman | ragandboneman | obj 410, loc 138, seq 72, npc 41, varbit 38, spotanim 19, varp 7, dbrow 5, enum 2, mapelement 2 | configs/ragandboneman.obj (410); configs/ragandboneman.loc (138); configs/ragandboneman.seq (72); configs/ragandboneman.npc (41) |
| quests/quest_ratcatchers | ratcatchers | npc 69, loc 64, varbit 41, obj 14, seq 12, varp 12, dbrow 4, spotanim 3, enum 1, mapelement 1 | configs/ratcatchers.npc (69); configs/ratcatchers.loc (64); configs/ratcatchers.varbit (33); configs/ratcatchers.obj (14) |
| quests/quest_recipefordisaster | recipefordisaster | loc 456, obj 184, seq 175, npc 162, varbit 88, inv 46, spotanim 26, varp 20, dbrow 16, struct 6, enum 2, param 2, mapelement 1 | configs/recipefordisaster.loc (456); configs/recipefordisaster.obj (184); configs/recipefordisaster.seq (174); configs/recipefordisaster.npc (162) |
| quests/quest_recruitmentdrive | recruitmentdrive | loc 106, varbit 39, obj 35, npc 9, seq 9, varp 8, dbrow 2, mapelement 1 | configs/recruitmentdrive.loc (106); configs/recruitmentdrive.obj (35); configs/quest_recruitmentdrive.varbit (34); configs/recruitmentdrive.npc (9) |
| quests/quest_redreef | redreef | loc 28, npc 28, varbit 14, obj 9, varp 6, dbrow 5, mapelement 1 | configs/redreef.loc (28); configs/redreef.npc (28); configs/redreef.varbit (13); configs/redreef.obj (9) |
| quests/quest_regicide | regicide | loc 157, obj 52, npc 33, varbit 33, seq 30, varp 6, dbrow 2, spotanim 2, enum 1, inv 1, mapelement 1, struct 1 | configs/quest_regicide.loc (131); configs/quest_regicide.obj (52); configs/quest_regicide.npc (30); configs/regicide.seq (30) |
| quests/quest_ribbitingtale | ribbitingtale | npc 32, loc 18, varc 6, obj 2, varbit 2, dbrow 1, mapelement 1, varp 1 | configs/ribbitingtale.npc (32); configs/ribbitingtale.loc (10); configs/quest_ribbitingtale.loc (8); configs/ribbitingtale.varc (6) |
| quests/quest_romeojuliet | romeojuliet | obj 9, loc 6, npc 3, seq 3, varp 2, dbrow 1, enum 1, mapelement 1, spotanim 1 | configs/quest_romeojuliet.obj (7); configs/romeojuliet.loc (5); configs/romeojuliet.npc (3); configs/quest_romeojuliet.seq (3) |
| quests/quest_routequest | routequest | loc 27, npc 27, seq 14, varbit 11, varp 5 | configs/quest_routequest.npc (27); configs/routequest.loc (26); configs/routequest.seq (14); configs/quest_routequest.varbit (11) |
| quests/quest_rovingelves | rovingelves | obj 16, npc 15, varbit 4, loc 3, seq 2, varp 2, dbrow 1, enum 1, mapelement 1, spotanim 1 | configs/rovingelves.npc (15); configs/rovingelves.obj (14); configs/quest_rovingelves.varbit (3); configs/rovingelves.loc (2) |
| quests/quest_royaltrouble | royaltrouble | loc 159, obj 32, varbit 27, seq 20, npc 15, spotanim 9, varp 7, dbrow 3, enum 1 | configs/royaltrouble.loc (159); configs/royaltrouble.obj (32); configs/quest_royaltrouble.varbit (23); configs/royaltrouble.seq (20) |
| quests/quest_ruffsituation | ruffsituation | obj 137, npc 106, loc 26, varbit 23, dbrow 12, seq 5, varc 4, varp 4, dbtable 1, enum 1 | configs/ruffsituation.obj (137); configs/ruffsituation.npc (106); configs/ruffsituation.loc (26); configs/quest_ruffsituation.varbit (15) |
| quests/quest_rumdeal | rumdeal | loc 88, npc 35, dbrow 29, obj 24, seq 24, varbit 13, spotanim 3, varp 2, mapelement 1 | configs/rumdeal.loc (88); configs/rumdeal.npc (35); configs/rumdeal_maplink.dbrow (28); configs/rumdeal.obj (24) |
| quests/quest_runemysteries | runemysteries | obj 4, dbrow 1, enum 1, mapelement 1, npc 1, varp 1 | configs/quest_runemysteries.obj (4); configs/runemysteries.dbrow (1); configs/quest_items.enum (1); configs/runemysteries.mapelement (1) |
| quests/quest_scorpcatcher | scorpcatcher | obj 16, npc 3, loc 2, dbrow 1, mapelement 1, varp 1 | configs/quest_scorpcatcher.obj (16); configs/quest_scorpcatcher.npc (3); configs/scorpcatcher.dbrow (1); configs/scorpcatcher.loc (1) |
| quests/quest_scrambled | scrambled | npc 40, varbit 30, loc 29, seq 28, obj 12, varp 7, dbrow 2, dbtable 1, mapelement 1 | configs/scrambled.npc (40); configs/scrambled.varbit (30); configs/scrambled.seq (28); configs/quest_scrambled.loc (16) |
| quests/quest_seaslug | seaslug | loc 54, seq 25, obj 9, spotanim 4, npc 3, dbrow 1, enum 1, mapelement 1, varp 1 | configs/quest_seaslug.loc (49); configs/seaslug.seq (25); configs/seaslug.obj (9); configs/seaslug.loc (5) |
| quests/quest_secretsofthenorth | secretsofthenorth | loc 89, npc 47, varbit 36, obj 16, dbrow 4, varp 4, mapelement 1 | configs/secretsofthenorth.loc (89); configs/secretsofthenorth.npc (47); configs/secretsofthenorth.varbit (36); configs/secretsofthenorth.obj (16) |
| quests/quest_shadowsofcustodia | shadowsofcustodia | loc 32, seq 26, varbit 19, npc 16, obj 8, varp 3, dbrow 2, mapelement 1 | configs/shadowsofcustodia.loc (32); configs/shadowsofcustodia.seq (26); configs/shadowsofcustodia.varbit (19); configs/shadowsofcustodia.npc (16) |
| quests/quest_shadowstorm | shadowstorm | npc 33, seq 16, obj 12, loc 11, varbit 11, dbrow 4, spotanim 4, enum 1, mapelement 1, varp 1 | configs/shadowstorm.npc (33); configs/shadowstorm.seq (13); configs/shadowstorm.obj (12); configs/quest_shadowstorm.varbit (11) |
| quests/quest_sheep | sheep | loc 30, varp 2, dbrow 1, mapelement 1 | configs/quest_sheep.loc (27); configs/sheep.loc (3); configs/quest_sheep.varp (2); configs/sheep.dbrow (1) |
| quests/quest_sheepherder | sheepherder | npc 20, obj 10, varbit 9, dbrow 7, varp 3, dbtable 1, enum 1, loc 1, mapelement 1, seq 1 | configs/quest_sheepherder.npc (18); configs/quest_sheepherder.obj (10); configs/quest_sheepherder.varbit (8); configs/sheepherder_sheep_data.dbrow (4) |
| quests/quest_shellofafriend | shellofafriend | obj 11, dbrow 5, dbtable 1 | configs/shellofafriend.obj (11); configs/shellofafriend.dbrow (5); configs/shellofafriend.dbtable (1) |
| quests/quest_shieldofarrav | shieldofarrav | loc 5 | configs/quest_shieldofarrav.loc (5) |
| quests/quest_sinsofthefather | sinsofthefather | loc 329, npc 177, obj 82, seq 71, varbit 44, dbrow 32, spotanim 31, varp 22, dbtable 3, enum 2, mapelement 1 | configs/quest_sinsofthefather.loc (191); configs/sinsofthefather.npc (177); configs/sinsofthefather.loc (138); configs/sinsofthefather.obj (82) |
| quests/quest_sleepinggiants | sleepinggiants | loc 183, varbit 61, struct 50, seq 25, varp 19, param 12, obj 8, enum 5, npc 5, mapelement 4, dbrow 3 | configs/sleepinggiants.loc (183); configs/sleepinggiants.varbit (61); configs/sleepinggiants.struct (50); configs/sleepinggiants.varp (19) |
| quests/quest_songoftheelves | songoftheelves | loc 1592, varbit 608, npc 219, varp 68, seq 48, obj 30, dbrow 15, spotanim 7, mapelement 1, struct 1 | configs/songoftheelves.loc (1592); configs/songoftheelves.varbit (607); configs/songoftheelves.npc (219); configs/songoftheelves.varp (68) |
| quests/quest_soulsbane | soulsbane | loc 128, seq 37, npc 35, varbit 34, spotanim 17, varp 5, dbrow 1, mapelement 1 | configs/soulsbane.loc (128); configs/soulsbane.npc (35); configs/soulsbane.seq (35); configs/soulsbane.varbit (34) |
| quests/quest_spiritsoftheelid | spiritsoftheelid | loc 39, obj 24, npc 12, seq 10, varbit 6, dbrow 3, enum 1, mapelement 1, spotanim 1 | configs/spiritsoftheelid.loc (39); configs/spiritsoftheelid.obj (24); configs/spiritsoftheelid.npc (12); configs/spiritsoftheelid.seq (10) |
| quests/quest_squire | squire | obj 4, dbrow 2, enum 1, mapelement 1, npc 1, varbit 1, varp 1 | configs/quest_squire.obj (4); configs/squire.dbrow (2); configs/quest_items.enum (1); configs/squire.mapelement (1) |
| quests/quest_swansong | swansong | loc 53, npc 33, seq 28, varbit 13, obj 10, dbrow 2, spotanim 2, enum 1, mapelement 1, struct 1 | configs/swansong.loc (53); configs/swansong.npc (33); configs/swansong.seq (28); configs/swansong.varbit (13) |
| quests/quest_taleoftherighteous | taleoftherighteous | varbit 33, loc 18, npc 17, obj 4, varp 3, dbrow 1, mapelement 1, seq 1 | configs/taleoftherighteous.varbit (33); configs/taleoftherighteous.loc (18); configs/taleoftherighteous.npc (17); configs/taleoftherighteous.obj (4) |
| quests/quest_tasteofhope | tasteofhope | npc 76, loc 57, seq 35, obj 17, spotanim 10, varbit 7, dbrow 6, mapelement 1, varp 1 | configs/tasteofhope.npc (76); configs/tasteofhope.loc (57); configs/tasteofhope.seq (35); configs/tasteofhope.obj (17) |
| quests/quest_tbwt | tbwt | npc 62, obj 54, seq 49, loc 25, varbit 17, spotanim 13, varp 7, dbrow 6, struct 4, enum 1, inv 1, mapelement 1, param 1 | configs/tbwt_npcs.npc (57); configs/tbwt.obj (54); configs/tbwt.seq (48); configs/tbwt.loc (24) |
| quests/quest_tearsofguthix | tearsofguthix | obj 11, seq 11, npc 6, varbit 4, loc 3, dbrow 1, mapelement 1, varp 1 | configs/tearsofguthix.obj (11); configs/tearsofguthix.seq (9); configs/quest_tearsofguthix.npc (6); configs/tearsofguthix.varbit (4) |
| quests/quest_templeoftheeye | templeoftheeye | loc 68, varbit 34, npc 29, dbrow 8, spotanim 4, obj 3, varp 3, seq 2, mapelement 1 | configs/templeoftheeye.loc (68); configs/templeoftheeye.varbit (34); configs/templeoftheeye.npc (29); configs/templeoftheeye.dbrow (5) |
| quests/quest_theeyesofglouphrie | theeyesofglouphrie | loc 94, obj 43, seq 41, npc 39, varbit 37, varp 12, enum 3, inv 3, spotanim 3, dbrow 1, mapelement 1 | configs/theeyesofglouphrie.loc (93); configs/theeyesofglouphrie.obj (43); configs/eyeglo.npc (39); configs/eyeglo.seq (38) |
| quests/quest_thefeud | thefeud | obj 103, npc 75, varbit 47, loc 40, seq 26, enum 24, varp 15, inv 4, spotanim 2, dbrow 1, mapelement 1 | configs/thefeud.npc (75); configs/roguetrader.obj (67); configs/thefeud.loc (40); configs/thefeud.obj (36) |
| quests/quest_thefremennikisles | thefremennikisles | npc 55, obj 40, loc 30, seq 19, varbit 14, varp 6, dbrow 5, spotanim 4, enum 1, mapelement 1 | configs/fris.npc (55); configs/thefremennikisles.obj (37); configs/thefremennikisles.loc (23); configs/thefremennikisles.seq (16) |
| quests/quest_thegreatbrainrobbery | thegreatbrainrobbery | loc 528, npc 87, seq 87, obj 41, varbit 21, spotanim 5, dbrow 2, varp 2, enum 1, mapelement 1, struct 1 | configs/thegreatbrainrobbery.loc (528); configs/thegreatbrainrobbery.npc (87); configs/thegreatbrainrobbery.seq (81); configs/thegreatbrainrobbery.obj (41) |
| quests/quest_theslugmenace | theslugmenace | loc 220, obj 41, npc 39, seq 35, varbit 28, varp 15, spotanim 8, dbrow 2, enum 1, mapelement 1, struct 1 | configs/theslugmenace.loc (220); configs/theslugmenace.obj (41); configs/theslugmenace.npc (39); configs/theslugmenace.seq (35) |
| quests/quest_totem | totem | varbit 18, varp 8, obj 6, loc 4, enum 3, dbrow 1, mapelement 1 | configs/totem.varbit (18); configs/quest_totem.obj (6); configs/totem.varp (5); configs/totem.loc (4) |
| quests/quest_touristtrap | touristtrap | loc 78 | configs/touristtrap.loc (78) |
| quests/quest_toweroflife | toweroflife | loc 129, obj 53, seq 48, varbit 47, npc 26, dbrow 5, varp 3, enum 2, mapelement 2, spotanim 2 | configs/toweroflife.loc (129); configs/toweroflife.obj (53); configs/toweroflife.seq (48); configs/toweroflife.varbit (47) |
| quests/quest_tree | tree | npc 18, seq 11, varbit 11, loc 8, obj 6, varp 3, spotanim 2, dbrow 1, mapelement 1 | configs/quest_tree.npc (15); configs/tree.seq (11); configs/quest_tree.varbit (8); configs/quest_tree.obj (6) |
| quests/quest_troll | troll | loc 47, npc 25, varbit 17, obj 6, seq 2, varp 2, dbrow 1, enum 1, mapelement 1, struct 1 | configs/quest_troll.loc (42); configs/quest_troll.npc (25); configs/quest_troll.varbit (9); configs/troll.varbit (8) |
| quests/quest_troll_love | troll love | seq 26, loc 23, npc 15, obj 6, varp 3, dbrow 2, enum 1, mapelement 1, spotanim 1 | configs/troll_love.seq (24); configs/quest_troll_love.loc (20); configs/quest_troll_love.npc (15); configs/quest_troll_love.obj (6) |
| quests/quest_troubledtortugans | troubledtortugans | loc 95, npc 55, obj 16, varbit 15, seq 9, dbrow 6, mapelement 1, varp 1 | configs/troubledtortugans.loc (78); configs/troubledtortugans.npc (55); configs/jatoba.loc (17); configs/troubledtortugans.obj (16) |
| quests/quest_twilightspromise | twilightspromise | npc 121, loc 60, varbit 10, seq 7, obj 6, varp 3, dbrow 2, mapelement 1 | configs/twilightspromise.npc (121); configs/twilightspromise.loc (60); configs/twilightspromise.varbit (10); configs/twilightspromise.obj (6) |
| quests/quest_upass | upass | loc 172, npc 57, obj 50, varbit 25, seq 20, varp 6, dbrow 5, param 3, spotanim 3, inv 2, mapelement 2, struct 2, enum 1 | configs/upass.loc (145); configs/upass.obj (50); configs/quest_upass.npc (38); configs/quest_upass.loc (27) |
| quests/quest_vampire | vampire | varbit 8, loc 6, npc 4, seq 4, dbrow 2, obj 2, spotanim 2, varp 2, enum 1, mapelement 1 | configs/quest_vampire.varbit (7); configs/vampire.loc (4); configs/quest_vampire.npc (4); configs/vampire.seq (4) |
| quests/quest_viking | viking | loc 214, obj 186, npc 85, varbit 44, seq 31, varp 13, spotanim 4, dbrow 3, mapelement 1, struct 1 | configs/viking.loc (214); configs/viking.obj (177); configs/quest_viking.npc (65); configs/viking.varbit (33) |
| quests/quest_wanted | wanted | varbit 55, npc 34, obj 25, seq 11, varp 4, spotanim 3, dbrow 1, enum 1, mapelement 1 | configs/wanted.varbit (55); configs/wanted.npc (34); configs/wanted.obj (25); configs/wanted.seq (10) |
| quests/quest_waterfall | waterfall | loc 40, obj 16, npc 5, seq 4, varbit 3, dbrow 2, mapelement 2, enum 1, spotanim 1, varp 1 | configs/waterfall.loc (31); configs/waterfall.obj (16); configs/quest_waterfall.loc (9); configs/waterfall.npc (5) |
| quests/quest_whatliesbelow | whatliesbelow | loc 47, obj 26, npc 21, seq 14, varbit 9, dbrow 3, enum 1, mapelement 1, varp 1 | configs/whatliesbelow.loc (47); configs/whatliesbelow.obj (26); configs/whatliesbelow.npc (21); configs/whatliesbelow.seq (14) |
| quests/quest_whileguthixsleeps | whileguthixsleeps | loc 786, seq 294, npc 175, varbit 139, spotanim 86, obj 51, varp 17, dbrow 9, enum 5, healthbar 1, mapelement 1, struct 1 | configs/wgs.loc (535); configs/whileguthixsleeps.seq (280); configs/whileguthixsleeps.loc (251); configs/wgs.npc (175) |
| quests/quest_writingsonthewall | writingsonthewall | loc 56, varbit 39, npc 31, obj 6, seq 4, varp 2, dbrow 1 | configs/writingsonthewall.loc (56); configs/writingsonthewall.varbit (39); configs/writingsonthewall.npc (31); configs/writingsonthewall.obj (6) |
| quests/quest_xmarksthespot | xmarksthespot | varbit 29, dbrow 10, varp 7, npc 6, obj 6, mapelement 1, param 1, seq 1 | configs/xmarksthespot.varbit (24); configs/xmarksthespot.dbrow (10); configs/xmarksthespot.varp (7); configs/xmarksthespot.npc (6) |
| quests/quest_zanaris | zanaris | npc 7, loc 2, obj 2, varp 2, mapelement 1 | configs/quest_zanaris.npc (7); configs/zanaris.loc (2); configs/quest_zanaris.obj (2); configs/quest_zanaris.varp (2) |
| quests/quest_zogreflesheaters | zogreflesheaters | loc 53, varbit 34, obj 32, varp 13, npc 12, seq 9, dbrow 2, enum 1, mapelement 1 | configs/zogreflesheaters.loc (53); configs/zogreflesheaters.varbit (34); configs/zogreflesheaters.obj (32); configs/zogreflesheaters.varp (13) |
| quests/quest_zombiequeen | zombiequeen | loc 46, obj 37, npc 18, varbit 16, varp 4, dbrow 1, enum 1, mapelement 1, seq 1, struct 1 | configs/quest_zombiequeen.loc (37); configs/quest_zombiequeen.obj (37); configs/zombiequeen.varbit (16); configs/zombiequeen.npc (12) |
| sailing | sailing | dbrow 2446, loc 1764, obj 1570, varbit 1112, seq 521, npc 386, varp 181, mapelement 175, spotanim 78, dbtable 70, varc 26, param 11, enum 10, inv 10 | configs/sailing.loc (1278); configs/sailing.varbit (1011); configs/sailing.obj (775); configs/sailing.dbrow (759) |
| seasonal | seasonal | dbrow 3026, obj 2021, varbit 1551, loc 1387, struct 560, seq 479, spotanim 423, varp 389, enum 218, param 198, npc 147, varc 35, inv 23, dbtable 17, mapelement 3 | configs/seasonal.dbrow (2232); configs/seasonal.loc (648); configs/leagues.obj (568); configs/leagues.dbrow (475) |
| shop | shop | varbit 93, dbrow 20, varp 17, enum 6, param 2, dbtable 1, obj 1, varc 1 | configs/shop.varbit (93); configs/omnishop.dbrow (20); configs/shop.varp (13); configs/shop.enum (5) |
| shop/al_kharid | al kharid | inv 11 | configs/al_kharid.inv (2); configs/dommiks_crafting_store.inv (1); configs/fadli.inv (1); configs/alis_discount_wares__1.inv (1) |
| shop/aldarin | aldarin | inv 13, npc 3 | configs/aldarin.inv (10); configs/aldarin.npc (3); configs/faustus_fruit_and_veg.inv (1); configs/tocis_gem_store.inv (1) |
| shop/alices_farm | alices farm | inv 1 | configs/alices_farming_shop.inv (1) |
| shop/ape_atoll | ape atoll | inv 6 | configs/ape_atoll.inv (1); configs/hamabs_crafting_emporium.inv (1); configs/solihibs_food_stall.inv (1); configs/ifabas_general_store.inv (1) |
| shop/arceuus | arceuus | inv 3 | configs/filaminas_wares.inv (1); configs/regaths_wares.inv (1); configs/thyrias_wares.inv (1) |
| shop/around_the_rogues_castle | around the rogues castle | inv 1 | configs/edwards_wilderness_cape_shop.inv (1) |
| shop/auburnvale | auburnvale | inv 4, npc 1 | configs/auburnvale.inv (2); configs/auburnvale_general_store.inv (1); configs/lunamis_axe_shop.inv (1); configs/auburnvale.npc (1) |
| shop/bandit_camp | bandit camp | inv 2, npc 1 | configs/bandit_bargains.inv (1); configs/neils_wilderness_cape_shop.inv (1); configs/bandit_camp.npc (1) |
| shop/barbarian_village | barbarian village | inv 1 | configs/helmet_shop.inv (1) |
| shop/bedabin_camp | bedabin camp | inv 1 | configs/bedabin_village_bartering.inv (1) |
| shop/blast_furnace_in_keldagrim | blast furnace in keldagrim | inv 3, npc 2 | configs/blast_furnace_in_keldagrim.npc (2); configs/blast_furnace_in_keldagrim.inv (1); configs/armour_store.inv (1); configs/ore_seller.inv (1) |
| shop/brimhaven | brimhaven | inv 2 | configs/davons_amulet_store__1.inv (1); configs/the_shrimp_and_parrot.inv (1) |
| shop/burgh_de_rott | burgh de rott | inv 1 | configs/aurels_supplies.inv (1) |
| shop/burthorpe | burthorpe | inv 4 | configs/dancing_donkey_inn.inv (1); configs/burthorpe_supplies.inv (1); configs/tostig.inv (1); configs/flying_horse_inn.inv (1) |
| shop/cam_torum | cam torum | inv 4 | configs/yarnios_baked_goods.inv (1); configs/cam_torum_general_store.inv (1); configs/huitos_herbal_supplies.inv (1); configs/tizoros_pickaxes.inv (1) |
| shop/canifis | canifis | inv 3 | configs/general_store_canifis__1.inv (1); configs/rufus_meat_emporium.inv (1); configs/barkers_haberdashery.inv (1) |
| shop/catherby | catherby | inv 14 | configs/catherby.inv (6); configs/hicktons_archery_emporium__1.inv (1); configs/hicktons_archery_emporium__2.inv (1); configs/hicktons_archery_emporium__3.inv (1) |
| shop/chaos_temple | chaos temple | inv 1, npc 1 | configs/simons_wilderness_cape_shop.inv (1); configs/chaos_temple.npc (1) |
| shop/civitas_illa_fortis | civitas illa fortis | inv 19, npc 6 | configs/civitas_illa_fortis.inv (11); configs/civitas_illa_fortis.npc (6); configs/fortis_bakers_stall.inv (1); configs/fortis_blacksmith__1.inv (1) |
| shop/darkmeyer | darkmeyer | inv 4 | configs/darkmeyer_general_store.inv (1); configs/darkmeyer_lantern_shop.inv (1); configs/darkmeyer_meat_shop.inv (1); configs/darkmeyer_seamstress.inv (1) |
| shop/deepfin_point | deepfin point | inv 5 | configs/deepfin_point.inv (4); configs/deepfin_point_ore_exchange.inv (1) |
| shop/dorgesh_kaan | dorgesh kaan | inv 4 | configs/dorgesh_kaan.inv (1); configs/dorgesh_kaan_general_supplies.inv (1); configs/miltogs_lamps.inv (1); configs/reldaks_leather_armour.inv (1) |
| shop/draynor_manor | draynor manor | inv 1 | configs/avas_odds_and_ends.inv (1) |
| shop/draynor_village | draynor village | inv 16, loc 1, obj 1 | configs/draynor_village.inv (13); configs/diangos_toy_store.inv (1); configs/draynor_seed_market.inv (1); configs/wine_shop.inv (1) |
| shop/dttd | dttd | inv 1 | configs/nardoks_bone_weapons.inv (1) |
| shop/dwarven_mine | dwarven mine | inv 2 | configs/crossbow_shop_dwarven_mine.inv (1); configs/dwarven_shopping_store.inv (1) |
| shop/dwarven_mines | dwarven mines | inv 1 | configs/nurmofs_pickaxe_shop.inv (1) |
| shop/east_ardougne | east ardougne | inv 7, npc 5 | configs/east_ardougne.npc (5); configs/aemads_adventuring_supplies__1.inv (1); configs/ardougne_silver_stall.inv (1); configs/ardougne_gem_stall.inv (1) |
| shop/east_of_dark_warriors_fortress | east of dark warriors fortress | inv 1, npc 1 | configs/sams_wilderness_cape_shop.inv (1); configs/east_of_dark_warriors_fortress.npc (1) |
| shop/east_of_wilderness_agility_course | east of wilderness agility course | inv 1, npc 1 | configs/darrens_wilderness_cape_shop.inv (1); configs/east_of_wilderness_agility_course.npc (1) |
| shop/edgeville | edgeville | inv 3 | configs/edgeville_general_store.inv (1); configs/oziach_shop.inv (1); configs/richards_wilderness_cape_shop.inv (1) |
| shop/entrana | entrana | inv 1 | configs/frincos_fabulous_herb_store.inv (1) |
| shop/falador | falador | inv 14 | configs/falador.inv (7); configs/waynes_chains_chainmail_specialist.inv (1); configs/falador_party_room.inv (1); configs/herquins_gems.inv (1) |
| shop/falador_park | falador park | inv 2 | configs/initiate_temple_knight_armoury.inv (1); configs/proselyte_temple_knight_armoury.inv (1) |
| shop/farming_guild | farming guild | inv 5, npc 2 | configs/farming_guild.inv (3); configs/farming_guild.npc (2); configs/allannas_farming_shop.inv (1); configs/amelias_seed_shop.inv (1) |
| shop/farming_supplies | farming supplies | npc 4, inv 1 | configs/farming_supplies.npc (4); configs/farming_supplies.inv (1) |
| shop/feldip_hills | feldip hills | inv 2 | configs/dodgy_mikes_second_hand_clothing.inv (1); configs/harpoon_joes_house_of_rum.inv (1) |
| shop/fight_arena | fight arena | inv 1 | configs/fight_arena_bar.inv (1) |
| shop/fishing_guild | fishing guild | inv 1 | configs/fishing_guild_shop.inv (1) |
| shop/forgotten_cemetery | forgotten cemetery | inv 1, npc 1 | configs/ians_wilderness_cape_shop.inv (1); configs/forgotten_cemetery.npc (1) |
| shop/grand_tree | grand tree | inv 7 | configs/grand_tree.inv (2); configs/giannes_restaurant.inv (1); configs/gulluck_and_sons.inv (1); configs/funchs_fine_groceries.inv (1) |
| shop/graveyard_of_shadows_bone_yard | graveyard of shadows bone yard | inv 1, npc 1 | configs/larrys_wilderness_cape_shop.inv (1); configs/graveyard_of_shadows_bone_yard.npc (1) |
| shop/gutanoth | gutanoth | inv 2 | configs/dals_general_ogre_supplies.inv (1); configs/gruds_herblore_stall.inv (1) |
| shop/hosidius | hosidius | inv 13 | configs/hosidius.inv (8); configs/little_shop_of_horace.inv (1); configs/logava_gricollers_cooking_supplies.inv (1); configs/the_golden_field.inv (1) |
| shop/hunter_guild | hunter guild | struct 20, inv 7, param 7, npc 3, enum 1 | configs/hunter_guild.struct (20); configs/hunter_guild.param (7); configs/hunter_guild.inv (3); configs/hunter_guild.npc (3) |
| shop/jatizso | jatizso | inv 6 | configs/armour_shop_jatizso.inv (1); configs/keepa_kettilons_store.inv (1); configs/flosis_fishmongers.inv (1); configs/ore_store.inv (1) |
| shop/jiggig | jiggig | inv 1 | configs/uglugs_stuffsies.inv (1) |
| shop/karamja | karamja | inv 1 | configs/jiminuas_jungle_store__1.inv (1) |
| shop/kastori | kastori | inv 3, npc 1 | configs/kastori.inv (1); configs/kastori_general_store.inv (1); configs/sulisals_superb_fishing_store.inv (1); configs/kastori.npc (1) |
| shop/keldagrim | keldagrim | inv 13 | configs/keldagrim.inv (4); configs/crossbow_shop_keldagrim.inv (1); configs/agmundi_quality_clothes.inv (1); configs/carefree_crafting_stall.inv (1) |
| shop/keldagrim_palace | keldagrim palace | inv 2 | configs/keldagrims_best_bread.inv (1); configs/vermundis_clothes_stall.inv (1) |
| shop/lava_dragon_isle | lava dragon isle | inv 1, npc 1 | configs/williams_wilderness_cape_shop.inv (1); configs/lava_dragon_isle.npc (1) |
| shop/lighthouse | lighthouse | inv 1 | configs/the_lighthouse_store.inv (1) |
| shop/lletya | lletya | inv 8, npc 3 | configs/lletya.inv (4); configs/lletya.npc (3); configs/lletya_archery_shop.inv (1); configs/lletya_seamstress.inv (1) |
| shop/lost_property | lost property | obj 13, loc 5, npc 3, enum 2, varbit 2 | configs/lost_property.obj (13); configs/lost_property.loc (5); configs/lost_property.npc (3); configs/lost_property.enum (2) |
| shop/lovakengj | lovakengj | inv 4, npc 2 | configs/lovakengj.npc (2); configs/lovakengj.inv (1); configs/little_muntys_little_shop.inv (1); configs/the_deeper_lode.inv (1) |
| shop/lumbridge | lumbridge | inv 3 | configs/bobs_brilliant_axes.inv (1); configs/lumbridge_general_store.inv (1); configs/the_sheared_ram.inv (1) |
| shop/lunar_isle | lunar isle | inv 3 | configs/moon_clan_fine_clothes.inv (1); configs/moon_clan_general_store.inv (1); configs/baba_yagas_magic_shop__2.inv (1) |
| shop/mage_arena | mage arena | inv 1 | configs/lundails_arena_side_rune_shop.inv (1) |
| shop/marim | marim | inv 1 | configs/oobapohks_javelin_store.inv (1) |
| shop/meiyerditch | meiyerditch | inv 1 | configs/trader_svens_black_market_goods.inv (1) |
| shop/menaphos | menaphos | inv 3 | configs/blades_by_urbi.inv (1); configs/jamilas_craft_stall.inv (1); configs/nathifas_bake_stall.inv (1) |
| shop/mining_guild | mining guild | inv 2 | configs/hendors_awesome_ores.inv (1); configs/yarsuls_prodigious_pickaxes.inv (1) |
| shop/misc | misc | inv 31, npc 2 | configs/misc.inv (24); configs/misc.npc (2); configs/blurberry_bar.inv (1); configs/garden_centre.inv (1) |
| shop/miscellania | miscellania | inv 2 | configs/island_fishmonger.inv (1); configs/greengrocer_of_miscellania.inv (1) |
| shop/miscellania_and_etceteria_dungeon | miscellania and etceteria dungeon | inv 4, npc 4, loc 1 | configs/miscellania_and_etceteria_dungeon.npc (4); configs/the_esoterican_arms.inv (1); configs/miscellanian_clothes_shop.inv (1); configs/miscellanian_food_shop.inv (1) |
| shop/mistrock | mistrock | inv 3 | configs/mistrock_mining_supplies.inv (1); configs/shields_of_mistrock.inv (1); configs/mistrock.inv (1) |
| shop/mor_ul_rek | mor ul rek | inv 1, npc 1 | configs/tzhaar_mej_rohs_rune_store__1.inv (1); configs/mor_ul_rek.npc (1) |
| shop/mortton | mortton | inv 2 | configs/razmire_builders_merchants.inv (1); configs/razmire_general_store.inv (1) |
| shop/mos_leharmless | mos leharmless | inv 2, loc 1 | configs/lovecrafts_tackle.inv (1); configs/two_feet_charleys_fish_shop.inv (1); configs/mos_leharmless.loc (1) |
| shop/mount_karuulm | mount karuulm | inv 1, npc 1 | configs/mount_karuulm_weapon_shop.inv (1); configs/mount_karuulm.npc (1) |
| shop/musa_point_karamja | musa point karamja | inv 1 | configs/karamja_general_store__1.inv (1) |
| shop/museum_camp | museum camp | inv 1, npc 1 | configs/fossil_island_general_store.inv (1); configs/museum_camp.npc (1) |
| shop/myths_guild | myths guild | inv 1 | configs/myths_guild_herbalist.inv (1) |
| shop/nardah | nardah | inv 9, npc 3, seq 1 | configs/nardah.inv (5); configs/nardah.npc (3); configs/seddus_adventurers_store.inv (1); configs/roks_chocs_box.inv (1) |
| shop/neitiznot | neitiznot | inv 1, npc 1 | configs/neitiznot_supplies.inv (1); configs/neitiznot.npc (1) |
| shop/north_of_east_ardougne | north of east ardougne | inv 1 | configs/richards_farming_shop.inv (1) |
| shop/north_west_corner_of_keldagrim | north west corner of keldagrim | inv 1 | configs/quality_weapons_shop.inv (1) |
| shop/of_champions_guild | of champions guild | inv 1 | configs/valaines_shop_of_champions.inv (1) |
| shop/of_legends_guild | of legends guild | inv 1 | configs/legends_guild_general_store.inv (1) |
| shop/of_legends_guild_west_side | of legends guild west side | inv 1 | configs/legends_guild_shop_of_useful_items.inv (1) |
| shop/of_myths_guild | of myths guild | inv 2, npc 2 | configs/of_myths_guild.npc (2); configs/myths_guild_armoury.inv (1); configs/myths_guild_weaponry.inv (1) |
| shop/of_the_heroes_guild | of the heroes guild | inv 1 | configs/happy_heroes_hemporium.inv (1) |
| shop/of_the_warriors_guild | of the warriors guild | inv 1 | configs/warrior_guild_potion_shop.inv (1) |
| shop/of_warriors_guild | of warriors guild | inv 2 | configs/warrior_guild_armoury.inv (1); configs/warrior_guild_food_shop.inv (1) |
| shop/ortus_farm | ortus farm | inv 1, npc 1 | configs/agelus_farm_shop.inv (1); configs/ortus_farm.npc (1) |
| shop/outer_fortis | outer fortis | inv 1, npc 1 | configs/outer_fortis_general_store__1.inv (1); configs/outer_fortis.npc (1) |
| shop/pollnivneach | pollnivneach | inv 2 | configs/the_asp_snake_bar.inv (1); configs/pollnivneach_general_store.inv (1) |
| shop/port_khazard | port khazard | inv 1 | configs/khazard_general_store.inv (1) |
| shop/port_phasmatys | port phasmatys | inv 2, npc 1 | configs/port_phasmatys.inv (1); configs/port_phasmatys_general_store.inv (1); configs/port_phasmatys.npc (1) |
| shop/port_phasmatys_docks | port phasmatys docks | inv 1 | configs/ak_haranus_exotic_shop.inv (1) |
| shop/port_piscarilius | port piscarilius | inv 8 | configs/port_piscarilius.inv (4); configs/kenelmes_wares.inv (1); configs/frankies_fishing_emporium.inv (1); configs/tynans_fishing_supplies.inv (1) |
| shop/port_roberts | port roberts | inv 21 | configs/port_roberts.inv (12); configs/port_roberts_cannonball_stall.inv (1); configs/port_roberts_fur_stall.inv (1); configs/port_roberts_gem_stall.inv (1) |
| shop/port_sarim | port sarim | inv 5 | configs/brians_battleaxe_bazaar.inv (1); configs/gerrants_fishy_business.inv (1); configs/grums_gold_exchange.inv (1); configs/bettys_magic_emporium.inv (1) |
| shop/prifddinas | prifddinas | inv 19, npc 17 | configs/prifddinas.npc (17); configs/prifddinas.inv (1); configs/amlodds_magical_supplies.inv (1); configs/aneirins_armour.inv (1) |
| shop/ranging_guild | ranging guild | inv 12 | configs/ranging_guild.inv (7); configs/aarons_archery_appendages__1.inv (1); configs/aarons_archery_appendages__2.inv (1); configs/aarons_archery_appendages__3.inv (1) |
| shop/rellekka | rellekka | inv 6 | configs/rellekka_longhall_bar.inv (1); configs/yrsas_accoutrements.inv (1); configs/fremennik_fish_monger.inv (1); configs/fremennik_fur_trader.inv (1) |
| shop/rimmington | rimmington | inv 3 | configs/rommiks_crafty_supplies.inv (1); configs/rimmington_general_store.inv (1); configs/brians_archery_supplies.inv (1) |
| shop/rogues_den | rogues den | inv 3 | configs/martin_thwaits_lost_and_found__1.inv (1); configs/martin_thwaits_lost_and_found__2.inv (1); configs/martin_thwaits_lost_and_found__3.inv (1) |
| shop/salvager_overlook | salvager overlook | loc 6, inv 2, npc 1 | configs/salvager_overlook.loc (6); configs/salvager_overlook.inv (1); configs/salvager_overlook_general_store.inv (1); configs/salvager_overlook.npc (1) |
| shop/sawmill | sawmill | inv 1 | configs/construction_supplies.inv (1) |
| shop/shayzien | shayzien | inv 6 | configs/blairs_armour.inv (1); configs/brigets_weapons.inv (1); configs/jennifers_general_supplies.inv (1); configs/shayzien_styles.inv (1) |
| shop/shilo_village | shilo village | inv 2 | configs/fernaheis_fishing_hut__1.inv (1); configs/oblis_general_store__1.inv (1) |
| shop/slayer_equipment | slayer equipment | inv 3 | configs/slayer_equipment.inv (2); configs/slayer_equipment_shop.inv (1) |
| shop/smithing_minigame | smithing minigame | inv 1 | configs/smithing_smiths_shop.inv (1) |
| shop/sophanem | sophanem | inv 2 | configs/sophanem.inv (1); configs/the_spice_is_right.inv (1) |
| shop/south_falador_farm | south falador farm | inv 1 | configs/sarahs_farming_shop.inv (1) |
| shop/south_of_baxtorian_falls | south of baxtorian falls | inv 1 | configs/rasolo_the_wandering_merchant.inv (1) |
| shop/south_of_lava_maze | south of lava maze | inv 1, npc 1 | configs/edmonds_wilderness_cape_shop.inv (1); configs/south_of_lava_maze.npc (1) |
| shop/sunset_coast | sunset coast | inv 7, npc 2 | configs/sunset_coast.inv (5); configs/sunset_coast.npc (2); configs/picarias_fishing_shop.inv (1); configs/sunset_coast_general_store.inv (1) |
| shop/swan_song_dungeon | swan song dungeon | inv 1 | configs/arnolds_eclectic_supplies.inv (1) |
| shop/tai_bwo_wannai | tai bwo wannai | inv 6 | configs/tai_bwo_wannai.inv (4); configs/tamayus_spear_stall__1.inv (1); configs/tiadeches_karambwan_stall.inv (1) |
| shop/tal_teklan | tal teklan | inv 6, npc 2 | configs/tal_teklan.inv (4); configs/tal_teklan.npc (2); configs/dyes_to_die_for.inv (1); configs/tal_teklan_general_store.inv (1) |
| shop/taverley | taverley | inv 2 | configs/gaius_two_handed_shop.inv (1); configs/jatixs_herblore_shop.inv (1) |
| shop/tempoross_cove | tempoross cove | inv 1 | configs/ishmaels_fish_he_sells.inv (1) |
| shop/the_pandemonium | the pandemonium | inv 7, npc 1 | configs/the_pandemonium.inv (6); configs/hendersons_catch_of_the_day.inv (1); configs/the_pandemonium.npc (1) |
| shop/the_warrens | the warrens | inv 2 | configs/warrens_fish_monger.inv (1); configs/warrens_general_store.inv (1) |
| shop/tree_gnome_village | tree gnome village | inv 3 | configs/tree_gnome_village.inv (2); configs/bolkoys_village_shop.inv (1) |
| shop/troll_stronghold | troll stronghold | inv 1 | configs/leprechaun_larrys_farming_supplies.inv (1) |
| shop/tyras_camp | tyras camp | inv 1 | configs/quartermasters_stores.inv (1) |
| shop/varrock | varrock | inv 20, loc 2 | configs/varrock.inv (8); configs/varrock.loc (2); configs/lowes_archery_emporium.inv (1); configs/horviks_armour_shop.inv (1) |
| shop/void_knights_outpost | void knights outpost | inv 3 | configs/void_knight_archery_store.inv (1); configs/void_knight_general_store.inv (1); configs/void_knight_magic_store.inv (1) |
| shop/west_ardougne | west ardougne | inv 1 | configs/west_ardougne_general_store.inv (1) |
| shop/white_wolf_mountain | white wolf mountain | inv 1 | configs/crossbow_shop_white_wolf_mountain.inv (1) |
| shop/wilderness_bandit_camp | wilderness bandit camp | inv 2 | configs/tonys_pizza_bases.inv (1); configs/bandit_duty_free.inv (1) |
| shop/wizards_guild | wizards guild | inv 7 | configs/wizards_guild.inv (5); configs/magic_guild_store_mystic_robes__1.inv (1); configs/magic_guild_store_runes_and_staves.inv (1) |
| shop/woodcutting_guild | woodcutting guild | inv 1, npc 1 | configs/perrys_chop_chop_shop.inv (1); configs/woodcutting_guild.npc (1) |
| shop/yanille | yanille | inv 2, npc 1 | configs/frenitas_cookery_shop.inv (1); configs/alecks_hunter_emporium.inv (1); configs/yanille.npc (1) |
| shop/zanaris | zanaris | inv 3 | configs/irksol_shop.inv (1); configs/jukat_shop.inv (1); configs/zanaris_general_store.inv (1) |
| skill_agility | agility | loc 554, dbrow 400, obj 209, seq 105, enum 57, varbit 49, varp 29, npc 28, param 14, varc 8, mapelement 6, struct 6, dbtable 2, spotanim 2 | configs/agility.loc (256); configs/maplink_agility.loc (222); configs/skill_features.dbrow (214); configs/graceful.obj (164) |
| skill_combat | combat | obj 5053, dbrow 755, seq 682, spotanim 623, param 111, enum 70, varp 56, varbit 48, struct 45, npc 26, hitsplat 13, dbtable 10, varc 6, loc 1 | configs/bas/attack_sounds.obj (2480); configs/combat.seq (656); configs/bas/attack_anims_modern.obj (553); configs/equipment.obj (495) |
| skill_combat/scripts/player/gear | gear | dbrow 2 | configs/charges.dbrow (2) |
| skill_construction | construction | loc 2586, dbrow 2222, obj 1489, npc 658, varbit 599, enum 372, seq 291, varp 101, struct 46, varc 44, inv 30, param 21, spotanim 20, dbtable 9, mapelement 4 | configs/construction.loc (2202); configs/construction.obj (1489); configs/poh_runtime_generated.dbrow (1463); configs/construction.varbit (599) |
| skill_cooking | cooking | obj 1280, dbrow 259, struct 186, loc 66, param 26, spotanim 15, seq 12, varp 8, npc 4, varbit 4, enum 3, dbtable 2 | configs/cooking.obj (403); configs/gnome_cooking/gnome_products.obj (320); configs/skill_features.dbrow (209); configs/cooking.struct (84) |
| skill_crafting | crafting | obj 794, dbrow 290, seq 38, loc 32, enum 10, inv 10, spotanim 9, dbtable 7, struct 5, npc 3, varbit 3, mapelement 2, varc 1, varp 1 | configs/crafting.obj (416); configs/skill_features.dbrow (214); configs/leather/leather_gear.obj (57); configs/snelm/snelm.obj (54) |
| skill_farming | farming | loc 2672, obj 1151, varbit 417, varp 383, dbrow 332, npc 74, enum 47, seq 37, dbtable 11, spotanim 7, param 3, inv 2, mapelement 2, struct 2 | configs/farming_crop.loc (1745); configs/farming.obj (1138); configs/compost_bin.loc (443); configs/farming.loc (427) |
| skill_firemaking | firemaking | dbrow 90, seq 39, obj 29, loc 6, spotanim 6, npc 1, struct 1 | configs/skill_features.dbrow (88); configs/firemaking.seq (39); configs/firemaking.obj (29); configs/firemaking.loc (6) |
| skill_fishing | fishing | obj 328, npc 180, dbrow 133, enum 99, struct 60, seq 44, loc 28, param 8, spotanim 6, varbit 6, mapelement 3, dbtable 2, varp 1 | configs/fishing.obj (326); configs/fishing.npc (178); configs/skill_features.dbrow (92); configs/fishing_movement.enum (69) |
| skill_fletching | fletching | obj 659, dbrow 219, seq 74, varp 10, varbit 7, dbtable 3, enum 1, spotanim 1 | configs/fletching.obj (246); configs/bolts/bolts.obj (164); configs/skill_features.dbrow (123); configs/crossbow/crossbow.obj (84) |
| skill_herblore | herblore | obj 1557, dbrow 305, enum 273, varbit 166, varp 163, loc 69, struct 33, seq 8, param 7, dbtable 3, inv 1, mapelement 1, spotanim 1 | configs/decanting/decant_potion.obj (919); configs/herblore.obj (409); configs/herblore.varp (163); configs/herblore.varbit (160) |
| skill_hunter | hunter | dbrow 1458, loc 980, obj 498, varbit 302, varp 264, seq 214, npc 175, spotanim 65, param 15, dbtable 13, enum 4, struct 4, inv 3, mapelement 3 | configs/lucky_impling_loot.dbrow (1005); configs/hunter.loc (682); configs/hunter.obj (391); configs/moss_lizard.loc (297) |
| skill_magic | magic | obj 591, dbrow 572, varbit 158, seq 150, spotanim 114, enum 39, param 30, varp 27, varc 20, npc 10, loc 6, dbtable 5 | configs/magic.obj (471); configs/skill_features.dbrow (288); configs/magic.varbit (152); configs/magic_spells.dbrow (132) |
| skill_mining | mining | loc 180, obj 146, dbrow 97, seq 29, npc 25, varbit 7, varp 7, param 6, enum 2, spotanim 2, dbtable 1 | configs/rocks.loc (88); configs/mining.obj (74); configs/skill_features.dbrow (72); configs/mining.loc (65) |
| skill_prayer | prayer | obj 168, dbrow 102, varbit 91, loc 44, varp 20, seq 19, struct 8, spotanim 6, param 3, dbtable 2, enum 2, inv 1 | configs/prayer.varbit (90); configs/skill_features.dbrow (67); configs/bonemeal.obj (66); configs/bones.obj (41) |
| skill_runecraft | runecraft | loc 232, obj 181, dbrow 149, varbit 45, npc 34, varp 27, seq 18, enum 17, inv 9, dbtable 4, mapelement 2, param 2, spotanim 1 | configs/runecraft.loc (232); configs/runecraft.obj (142); configs/skill_features.dbrow (92); configs/runecraft.varbit (44) |
| skill_slayer | slayer | dbrow 830, obj 218, varbit 171, seq 159, npc 154, varp 65, spotanim 45, enum 11, loc 7, dbtable 6 | configs/slayer_master_task.dbrow (298); configs/slayer.obj (218); configs/slayer.varbit (156); configs/slayer.npc (152) |
| skill_smithing | smithing | dbrow 417, obj 87, inv 49, loc 35, seq 8, enum 5, struct 5, varbit 4, npc 3, dbtable 2, param 2, spotanim 1, varc 1, varp 1 | configs/skill_features.dbrow (248); configs/smithing.dbrow (159); configs/smithing.obj (52); configs/smithing.inv (49) |
| skill_thieving | thieving | npc 267, dbrow 150, obj 84, loc 80, varc 22, varbit 16, seq 15, varp 12, dbtable 7, spotanim 5, enum 1, mapelement 1 | configs/thieving.npc (267); configs/skill_features.dbrow (81); configs/thieving.loc (79); configs/thieving.obj (78) |
| skill_woodcutting | woodcutting | loc 266, dbrow 146, seq 102, obj 80, varbit 42, npc 22, varp 13, dbtable 5, enum 2, spotanim 2 | configs/trees.loc (146); configs/woodcutting.seq (102); configs/woodcutting.loc (73); configs/woodcutting.obj (65) |
| staff_potato | staff potato | npc 4 | configs/staff_potato.npc (4) |
| trail | trail | loc 44, varp 18, dbrow 7, enum 7, obj 7, inv 6, dbtable 1 | configs/trail_stash.loc (44); configs/trail.varp (18); configs/trail.obj (7); configs/trail_rewards.dbrow (6) |
| transport_charter | transport charter | dbrow 269, npc 180, inv 9, dbtable 4, varbit 4 | configs/charter_fare.dbrow (229); configs/trader_stan.npc (157); configs/charter_port.dbrow (40); configs/transport_charter.npc (23) |
| transport_fairyrings | transport fairyrings | dbrow 64, mapelement 64, seq 3 | configs/transport_fairyrings.dbrow (64); configs/fairyrings.mapelement (64); configs/transport_fairyrings.seq (3) |
| transport_glider | transport glider | npc 41, loc 7, varbit 1 | configs/glider.npc (36); configs/glider.loc (6); configs/transport_glider.npc (5); configs/transport_glider.loc (1) |
| transport_lovakengj_minecart | transport lovakengj minecart | loc 18, npc 11, obj 1 | configs/lovakengj_minecart.loc (18); configs/lovakengj_minecart.npc (11); configs/lovakengj_minecart.obj (1) |
| transport_ship | transport ship | loc 13, seq 5 | configs/transport_ship.loc (13); configs/transport_ship.seq (5) |
| tutorial | tutorial | loc 53, obj 43, npc 31, varbit 27, struct 16, varp 13, dbrow 1, mapelement 1, varc 1 | configs/tutorial.loc (53); configs/tutorial.obj (43); configs/tutorial.npc (31); configs/tutorial.varbit (27) |

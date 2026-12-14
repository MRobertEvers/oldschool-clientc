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

| folder | what belongs there | records by type | files (records) |
|---|---|---|---|
| areas/alkharid | the alkharid area: its people, shops, scenery, doors and objects placed there | varp 2 | configs/tanner.varp (1); configs/osman.varp (1) |
| areas/ardougne_east | the ardougne east area: its people, shops, scenery, doors and objects placed there | npc 3, varp 1 | configs/necromancer_tower.npc (3); configs/wilderness_lever.varp (1) |
| areas/area_alkharid | the alkharid area: its people, shops, scenery, doors and objects placed there | varp 1 | configs/shantay_jail.varp (1) |
| areas/area_arceuus | the arceuus area: its people, shops, scenery, doors and objects placed there | dbrow 124 | configs/arceuus_stairs_maplinks.dbrow (124) |
| areas/area_ardougne_east | the ardougne east area: its people, shops, scenery, doors and objects placed there | loc 2 | configs/doors.loc (2) |
| areas/area_ardougne_west | the ardougne west area: its people, shops, scenery, doors and objects placed there | loc 3, npc 2, dbrow 1 | configs/ardougne_west.dbrow (1); configs/manhole.loc (2); configs/doors.loc (1); configs/mourner.npc (2) |
| areas/area_barbarian_outpost | the barbarian outpost area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_brimhaven | the brimhaven area: its people, shops, scenery, doors and objects placed there | loc 6 | configs/brimhaven.loc (6) |
| areas/area_burthorpe | the burthorpe area: its people, shops, scenery, doors and objects placed there | npc 10 | configs/troll_thrower.npc (10) |
| areas/area_camelot | the camelot area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_canifis | the canifis area: its people, shops, scenery, doors and objects placed there | npc 20 | configs/canafis_citizen.npc (20) |
| areas/area_catherby | the catherby area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_combat_training | the combat training area: its people, shops, scenery, doors and objects placed there | varp 2 | configs/combat_training.varp (2) |
| areas/area_desert | the desert area: its people, shops, scenery, doors and objects placed there | loc 4, dbrow 2, enum 1, varp 1 | configs/desert_heat_zones.dbrow (2); configs/magic_carpet.enum (1); configs/desert.loc (4); configs/desert_heat.varp (1) |
| areas/area_fishing_platform | the fishing platform area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_forthos | the forthos area: its people, shops, scenery, doors and objects placed there | npc 1 | configs/temple_spider.npc (1) |
| areas/area_gnome | the gnome area: its people, shops, scenery, doors and objects placed there | enum 8, varp 3 | configs/cook_book.enum (4); configs/cocktail_guide.enum (4); configs/gnome_restaurant.varp (3) |
| areas/area_godwars | the godwars area: its people, shops, scenery, doors and objects placed there | npc 61, varp 15, loc 4 | configs/godwars.varp (15); configs/godwars.npc (61); configs/godwars.loc (4) |
| areas/area_guthixian_archive | the guthixian archive area: its people, shops, scenery, doors and objects placed there | npc 56, varp 10 | configs/tfa_ocellus.npc (11); configs/tfa_atrium.npc (10); configs/tfa_dagonhai.npc (9); configs/guthixian_archive.varp (10) |
| areas/area_kalphite | the kalphite area: its people, shops, scenery, doors and objects placed there | enum 1 | configs/kalphite_cocoon.enum (1) |
| areas/area_karamja | the karamja area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_keldagrim | the keldagrim area: its people, shops, scenery, doors and objects placed there | varp 1 | configs/keldagrim.varp (1) |
| areas/area_kingstown | the kingstown area: its people, shops, scenery, doors and objects placed there | dbrow 20 | configs/kingstown_maplinks.dbrow (20) |
| areas/area_lostcity | the lostcity area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_mage_arena | the mage arena area: its people, shops, scenery, doors and objects placed there | varp 5, enum 3, npc 3, param 1, dbrow 1 | configs/mage_arena.param (1); configs/mage_arena.dbrow (1); configs/mage_arena.enum (3); configs/mage_arena.varp (5) |
| areas/area_mausoleum | the mausoleum area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_miscellania | the miscellania area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_mortmyre | the mortmyre area: its people, shops, scenery, doors and objects placed there | npc 10 | configs/mortmyre.npc (10) |
| areas/area_paterdomus | the paterdomus area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_prifddinas | the prifddinas area: its people, shops, scenery, doors and objects placed there | varp 1, enum 1 | configs/prifddinas.varp (1); configs/clan_crystal.enum (1) |
| areas/area_quidamortem | the quidamortem area: its people, shops, scenery, doors and objects placed there | npc 4 | configs/quidamortem.npc (4) |
| areas/area_seers | the seers area: its people, shops, scenery, doors and objects placed there | varp 2 | configs/bees.varp (1); configs/coal_truck.varp (1) |
| areas/area_shayzien | the shayzien area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_shilo | the shilo area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_stronghold | the stronghold area: its people, shops, scenery, doors and objects placed there | dbrow 19, varp 3 | configs/stronghold_maplinks.dbrow (19); configs/stronghold.varp (3) |
| areas/area_taverly | the taverly area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_tlati | the tlati area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_trollweiss | the trollweiss area: its people, shops, scenery, doors and objects placed there | dbrow 1 | configs/chill_zones.dbrow (1) |
| areas/area_varlamore | the varlamore area: its people, shops, scenery, doors and objects placed there | varp 6, npc 4 | configs/gemstone_crab.npc (4); configs/gemstone_crab.varp (6) |
| areas/area_vt | the vt area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_white_wolf_mountain | the white wolf mountain area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_wilderness | the wilderness area: its people, shops, scenery, doors and objects placed there | dbrow 1, varp 1 | configs/wilderness_zones.dbrow (1); configs/wilderness.varp (1) |
| areas/area_wizard_tower | the wizard tower area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/area_yanille | the yanille area: its people, shops, scenery, doors and objects placed there | dbrow 2 | configs/yanille_maplinks.dbrow (2) |
| areas/barbarian_village | the barbarian village area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/dorgeshkaan | the dorgeshkaan area: its people, shops, scenery, doors and objects placed there | npc 2 | configs/dorgeshkaan.npc (2) |
| areas/draynor | the draynor area: its people, shops, scenery, doors and objects placed there | npc 4 | configs/witch.npc (2); configs/manor_trees.npc (1); configs/draynor_manor.npc (1) |
| areas/edgeville | the edgeville area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/entrana | the entrana area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/falador | the falador area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/heroes_guild | the heroes guild area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/karamja | the karamja area: its people, shops, scenery, doors and objects placed there | loc 5, npc 3 | configs/plantation.loc (5); configs/metal_dragon.npc (3) |
| areas/lumbridge | the lumbridge area: its people, shops, scenery, doors and objects placed there | npc 44 | configs/lumbridge.npc (44) |
| areas/monastery | the monastery area: its people, shops, scenery, doors and objects placed there | npc 2, varp 1 | configs/monk.npc (2); configs/prayer_guild.varp (1) |
| areas/port_sarim | the port sarim area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/rimmington | the rimmington area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/taverly/dungeon | the dungeon area: its people, shops, scenery, doors and objects placed there | npc 2 | configs/taverly_dungeon.npc (2) |
| areas/varrock | the varrock area: its people, shops, scenery, doors and objects placed there | enum 4, varp 4, npc 3 | configs/varrock.npc (3); configs/vm_patrol_workmen.enum (4); configs/vm_natural_history_quiz.varp (4) |
| areas/wilderness | the wilderness area: its people, shops, scenery, doors and objects placed there | npc 6 | configs/bandit_camp.npc (5); configs/king_dragon.npc (1) |
| areas/wizard_tower | the wizard tower area: its people, shops, scenery, doors and objects placed there | npc 2 | configs/wizard_tower.npc (2) |
| areas/world | the world area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| areas/world_rsprox | the world rsprox area: its people, shops, scenery, doors and objects placed there | scripts only |  |
| bosses/boss_araxxor | the araxxor boss: its npcs, drops, arena | scripts only |  |
| bosses/boss_corp | the corp boss: its npcs, drops, arena | scripts only |  |
| bosses/boss_dt2 | the dt2 boss: its npcs, drops, arena | scripts only |  |
| bosses/boss_giantmole | the giantmole boss: its npcs, drops, arena | scripts only |  |
| bosses/boss_muspah | the muspah boss: its npcs, drops, arena | varp 6 | configs/muspah.varp (6) |
| bosses/boss_nightmare | the nightmare boss: its npcs, drops, arena | scripts only |  |
| bosses/boss_skotizo | the skotizo boss: its npcs, drops, arena | scripts only |  |
| bosses/boss_tormented_demons | the tormented demons boss: its npcs, drops, arena | varp 10, npc 4 | configs/tormented_demons.npc (4); configs/tormented_demons.varp (10) |
| bosses/boss_wilderness_singles | the wilderness singles boss: its npcs, drops, arena | npc 10 | configs/bosses.npc (10) |
| bosses/boss_zalcano | the zalcano boss: its npcs, drops, arena | scripts only |  |
| cannon | cannon: shared records of that system | varp 9 | configs/cannon.varp (9) |
| canoes | canoes: shared records of that system | dbrow 10, varp 9, npc 7, dbtable 1 | configs/canoes.npc (7); configs/canoe_station.dbtable (1); configs/canoe_station.dbrow (10); configs/canoes.varp (9) |
| donator | donator: shared records of that system | scripts only |  |
| doors | doors: shared records of that system | loc 1084, param 2 | configs/doors.loc (627); configs/doubledoors.loc (276); configs/doors_selfstage.loc (181); configs/doors.param (2) |
| drop_tables | drop tables: shared records of that system | dbrow 1, dbtable 1 | configs/gem_rock_table.dbrow (1); configs/drop_table.dbtable (1) |
| forestry | forestry: shared records of that system | varp 12, npc 3 | configs/sapling.npc (2); configs/forester.npc (1); configs/forestry.varp (12) |
| general | general: shared records of that system | varp 94, dbrow 74, enum 6, dbtable 2 | configs/loc_transform_carriers.varp (58); configs/settings_ground_items.varp (12); configs/fairy_rings.varp (12); configs/slotspace.enum (3) |
| general/scripts/enchanted_jewellry | enchanted jewellry: shared records of that system | varp 15 | falador_shield.varp (2); horn_of_plenty.varp (2); amulet_of_bounty.varp (1) |
| general_use | general use: shared records of that system | varp 3 | configs/hopper.varp (3) |
| interface_account | the account interface: its vars, enums, invs | scripts only |  |
| interface_bank | the bank interface: its vars, enums, invs | varp 12, param 1, enum 1 | configs/bank.varp (12); configs/bank.param (1); configs/bank.enum (1) |
| interface_bankpin | the bankpin interface: its vars, enums, invs | varp 3 | configs/bankpin.varp (3) |
| interface_book | the book interface: its vars, enums, invs | scripts only |  |
| interface_chat | the chat interface: its vars, enums, invs | scripts only |  |
| interface_chrome | the chrome interface: its vars, enums, invs | varp 55 | configs/xpdrops.varp (53); configs/chrome.varp (2) |
| interface_collection | the collection interface: its vars, enums, invs | varp 98, enum 2 | configs/collection_kc.enum (1); configs/collection_mailbox.enum (1); configs/collection.varp (54); configs/collection_kc.varp (44) |
| interface_combat | the combat interface: its vars, enums, invs | varp 52 | configs/combat_tab.varp (48); configs/combat_style_memory.varp (4) |
| interface_combat_achievements | the combat achievements interface: its vars, enums, invs | varp 39 | configs/ca.varp (39) |
| interface_diaries | the diaries interface: its vars, enums, invs | varp 64, dbrow 2, dbtable 2 | configs/diary_tasks.dbrow (2); configs/diaries.varp (62); configs/diary_varrock.varp (2); configs/diary_task.dbtable (2) |
| interface_emote | the emote interface: its vars, enums, invs | varp 1 | configs/emote.varp (1) |
| interface_equipment | the equipment interface: its vars, enums, invs | varp 2 | configs/quiver.varp (2) |
| interface_farming | the farming interface: its vars, enums, invs | varp 6, npc 1 | configs/farming_tools.npc (1); configs/farming_tools.varp (6) |
| interface_friends | the friends interface: its vars, enums, invs | varp 1 | configs/friendchat.varp (1) |
| interface_grandexchange | the grandexchange interface: its vars, enums, invs | varp 1 | configs/ge.varp (1) |
| interface_hiscores | the hiscores interface: its vars, enums, invs | varp 1 | configs/hiscores.varp (1) |
| interface_journal | the journal interface: its vars, enums, invs | varp 2 | configs/journal.varp (2) |
| interface_logout | the logout interface: its vars, enums, invs | scripts only |  |
| interface_loottools | the loottools interface: its vars, enums, invs | varp 2 | configs/loottools.varp (2) |
| interface_music | the music interface: its vars, enums, invs | varp 179 | configs/music.varp (179) |
| interface_orbs | the orbs interface: its vars, enums, invs | scripts only |  |
| interface_questjournal | the questjournal interface: its vars, enums, invs | varp 2, dbtable 0 | configs/quest.dbtable (0); configs/questjournal.varp (2) |
| interface_settings_side | the settings side interface: its vars, enums, invs | varp 17, enum 2 | configs/settings_side.varp (17); configs/settings_player_vars.enum (2) |
| interface_skill_guide | the skill guide interface: its vars, enums, invs | scripts only |  |
| interface_skillmulti | the skillmulti interface: its vars, enums, invs | varp 1 | configs/skillmulti.varp (1) |
| interface_slayer | the slayer interface: its vars, enums, invs | npc 13, varp 5, enum 3 | configs/slayer_rewards.npc (13); configs/slayer_unlock.enum (3); configs/slayer_rewards.varp (5) |
| interface_summary | the summary interface: its vars, enums, invs | varp 1 | configs/summary.varp (1) |
| item_imbue | item imbue: shared records of that system | scripts only |  |
| ladders_stairs | ladders stairs: shared records of that system | dbrow 2409, loc 1613, dbtable 1 | configs/ladders.loc (1416); configs/maplinks.loc (194); configs/maplink_landings.loc (3); configs/maplink.dbrow (2280) |
| levelup | levelup: shared records of that system | dbtable 1 | configs/levelup.dbtable (1) |
| macro_certer | macro certer: shared records of that system | varp 1 | configs/macro_certer.varp (1) |
| macro_combilock_pirate | macro combilock pirate: shared records of that system | varp 1 | configs/macro_combilock_pirate.varp (1) |
| macro_count_check | macro count check: shared records of that system | scripts only |  |
| macro_drill_demon | macro drill demon: shared records of that system | scripts only |  |
| macro_drunken_dwarf | macro drunken dwarf: shared records of that system | scripts only |  |
| macro_evil_bob_island | macro evil bob island: shared records of that system | scripts only |  |
| macro_evil_twin | macro evil twin: shared records of that system | npc 41, varp 1 | configs/macro_evil_twin.npc (41); configs/macro_evil_twin.varp (1) |
| macro_freaky_forester | macro freaky forester: shared records of that system | scripts only |  |
| macro_frog | macro frog: shared records of that system | scripts only |  |
| macro_genie | macro genie: shared records of that system | scripts only |  |
| macro_invite | macro invite: shared records of that system | npc 4, varp 4 | configs/macro_invite.npc (4); configs/macro_invite.varp (4) |
| macro_jekyll | macro jekyll: shared records of that system | scripts only |  |
| macro_maze | macro maze: shared records of that system | scripts only |  |
| macro_mime | macro mime: shared records of that system | scripts only |  |
| macro_mysterious_old_man | macro mysterious old man: shared records of that system | scripts only |  |
| macro_pillory | macro pillory: shared records of that system | scripts only |  |
| macro_pinball | macro pinball: shared records of that system | varp 1 | configs/macro_pinball.varp (1) |
| macro_prison_pete | macro prison pete: shared records of that system | varp 5, npc 1 | configs/macro_prison_pete.npc (1); configs/macro_prison_pete.varp (5) |
| macro_quiz_master | macro quiz master: shared records of that system | varp 2, npc 2 | configs/macro_quiz_master.varp (2); configs/macro_quiz_master.npc (2) |
| macro_rick_turpentine | macro rick turpentine: shared records of that system | scripts only |  |
| macro_sandwich_lady | macro sandwich lady: shared records of that system | scripts only |  |
| macro_schedule | macro schedule: shared records of that system | varp 1 | configs/macro_schedule.varp (1) |
| macro_strange_plant | macro strange plant: shared records of that system | varp 1 | configs/macro_strange_plant.varp (1) |
| minigames/game_agilityarena | the agilityarena minigame | varp 2, enum 1 | configs/agilityarena_pillars.enum (1); configs/agilityarena.varp (2) |
| minigames/game_boons | the boons minigame | scripts only |  |
| minigames/game_bountyhunter | the bountyhunter minigame | scripts only |  |
| minigames/game_clanwars | the clanwars minigame | scripts only |  |
| minigames/game_duelarena | the duelarena minigame | varp 4 | configs/duel.varp (4) |
| minigames/game_flowerpoker | the flowerpoker minigame | scripts only |  |
| minigames/game_gamesroom | the gamesroom minigame | scripts only |  |
| minigames/game_gnomeball | the gnomeball minigame | scripts only |  |
| minigames/game_lootkeys | the lootkeys minigame | scripts only |  |
| minigames/game_managing_miscellania | the managing miscellania minigame | scripts only |  |
| minigames/game_middleman | the middleman minigame | scripts only |  |
| minigames/game_mortton | the mortton minigame | obj 56, loc 53, struct 19, npc 14, param 1, inv 1 | configs/flamtaer_pyre.struct (13); configs/mortton_shades.struct (6); configs/mortton_shades.param (1); configs/mortton.obj (56) |
| minigames/game_partyroom | the partyroom minigame | inv 1 | configs/partyroom.inv (1) |
| minigames/game_pvparena | the pvparena minigame | scripts only |  |
| minigames/game_ranging | the ranging minigame | scripts only |  |
| minigames/game_shootingstars | the shootingstars minigame | enum 2, varp 2 | configs/star_sites.enum (2); configs/star.varp (2) |
| minigames/game_sledracing | the sledracing minigame | varp 3, npc 1, obj 1 | configs/sledracing.npc (1); configs/sledracing.varp (3); configs/sledracing.obj (1) |
| minigames/game_tearsofguthix | the tearsofguthix minigame | varp 8 | configs/tog.varp (8) |
| minigames/game_trawler | the trawler minigame | dbrow 6, enum 2, varp 2 | configs/trawler.enum (2); configs/trawler.varp (2); configs/trawler.dbrow (6) |
| minigames/game_well | the well minigame | scripts only |  |
| minigames/game_wildyevents | the wildyevents minigame | scripts only |  |
| minigames/game_wildyvault | the wildyvault minigame | scripts only |  |
| minigames/minigame_barrows | the barrows minigame | varp 9 | configs/barrows.varp (9) |
| minigames/minigame_blastfurnace | the blastfurnace minigame | varp 26 | configs/blastfurnace.varp (26) |
| minigames/minigame_brimstone | the brimstone minigame | scripts only |  |
| minigames/minigame_bryophyta | the bryophyta minigame | varp 1 | configs/bryophyta.varp (1) |
| minigames/minigame_castlewars | the castlewars minigame | varp 2 | configs/castlewars.varp (2) |
| minigames/minigame_catacombs | the catacombs minigame | scripts only |  |
| minigames/minigame_cerberus | the cerberus minigame | varp 2 | configs/cerberus.varp (2) |
| minigames/minigame_chasm_of_fire | the chasm of fire minigame | varp 5, npc 4 | configs/yama.varp (5); configs/yama.npc (4) |
| minigames/minigame_colosseum | the colosseum minigame | npc 43, varp 32, inv 3 | configs/colosseum.inv (3); configs/colosseum.npc (43); configs/colosseum.varp (32) |
| minigames/minigame_cox | the cox minigame | varp 117, npc 66, dbrow 14, loc 8 | configs/cox.varp (108); configs/cox_party.varp (5); configs/cox_resource.varp (4); configs/cox_cooking.dbrow (14) |
| minigames/minigame_dagannothkings | the dagannothkings minigame | npc 3 | configs/dks.npc (3) |
| minigames/minigame_fightcave | the fightcave minigame | npc 13, varp 11 | configs/fightcave.npc (13); configs/fightcave.varp (11) |
| minigames/minigame_fountain_of_rune | the fountain of rune minigame | loc 1 | configs/fountain_of_rune.loc (1) |
| minigames/minigame_gauntlet | the gauntlet minigame | varp 55, npc 28, inv 2, obj 2 | configs/gauntlet_monsters.npc (28); configs/gauntlet.varp (55); configs/gauntlet.inv (2); configs/gauntlet_pet.obj (2) |
| minigames/minigame_gorilla | the gorilla minigame | varp 1 | configs/gorilla.varp (1) |
| minigames/minigame_grotesque | the grotesque minigame | varp 7 | configs/grotesque.varp (7) |
| minigames/minigame_ham_storerooms | the ham storerooms minigame | scripts only |  |
| minigames/minigame_hespori | the hespori minigame | varp 1 | configs/hespori.varp (1) |
| minigames/minigame_hydra | the hydra minigame | varp 1 | configs/hydra.varp (1) |
| minigames/minigame_inferno | the inferno minigame | varp 62, npc 21 | configs/inferno.npc (21); configs/inferno.varp (62) |
| minigames/minigame_karuulm | the karuulm minigame | scripts only |  |
| minigames/minigame_kraken | the kraken minigame | varp 1 | configs/kraken.varp (1) |
| minigames/minigame_larran | the larran minigame | scripts only |  |
| minigames/minigame_lithkren | the lithkren minigame | scripts only |  |
| minigames/minigame_magearena2 | the magearena2 minigame | varp 2 | configs/magearena2.varp (2) |
| minigames/minigame_motherlode | the motherlode minigame | npc 14, varp 11, loc 4, enum 3, inv 1 | configs/motherlode_veins.enum (3); configs/motherlode.varp (11); configs/motherlode_shop.inv (1); configs/motherlode.npc (14) |
| minigames/minigame_mta | the mta minigame | varp 28 | configs/mta.varp (28) |
| minigames/minigame_nightmarezone | the nightmarezone minigame | varp 5 | configs/nightmarezone.varp (5) |
| minigames/minigame_obor | the obor minigame | varp 1 | configs/obor.varp (1) |
| minigames/minigame_pestcontrol | the pestcontrol minigame | varp 14 | configs/pestcontrol.varp (14) |
| minigames/minigame_puropuro | the puropuro minigame | varp 3 | configs/puropuro.varp (3) |
| minigames/minigame_pyramidplunder | the pyramidplunder minigame | varp 9, npc 6 | configs/plunder.varp (9); configs/plunder.npc (6) |
| minigames/minigame_revcaves | the revcaves minigame | varp 4, loc 1 | configs/revcaves.varp (3); configs/ethereum.varp (1); configs/revcaves.loc (1) |
| minigames/minigame_rots | the rots minigame | scripts only |  |
| minigames/minigame_sarachnis | the sarachnis minigame | varp 1 | configs/sarachnis.varp (1) |
| minigames/minigame_sepulchre | the sepulchre minigame | varp 2 | configs/sepulchre.varp (2) |
| minigames/minigame_shaman | the shaman minigame | varp 1 | configs/shaman.varp (1) |
| minigames/minigame_sire | the sire minigame | varp 1 | configs/sire.varp (1) |
| minigames/minigame_skotizo | the skotizo minigame | varp 1 | configs/skotizo.varp (1) |
| minigames/minigame_templetrek | the templetrek minigame | varp 24 | configs/templetrek.varp (24) |
| minigames/minigame_thermy | the thermy minigame | varp 1 | configs/thermy.varp (1) |
| minigames/minigame_toa | the toa minigame | npc 105, varp 65, dbrow 44, enum 34, inv 3, dbtable 1 | configs/toa_invocation.dbtable (1); configs/toa.npc (105); configs/toa_invocation.dbrow (44); configs/toa.varp (40) |
| minigames/minigame_tob | the tob minigame | dbrow 151, npc 143, varp 48, dbtable 2, inv 1 | configs/tob_lobby.inv (1); configs/tob_nylo.dbrow (151); configs/tob.npc (117); configs/tob_verzik.npc (26) |
| minigames/minigame_vorkath | the vorkath minigame | varp 4 | configs/vorkath.varp (4) |
| minigames/minigame_warriorsguild | the warriorsguild minigame | varp 4 | configs/warriorsguild.varp (4) |
| minigames/minigame_wilderness_sword | the wilderness sword minigame | varp 1 | configs/wilderness_sword.varp (1) |
| minigames/minigame_wildy_bosses | the wildy bosses minigame | varp 8 | configs/wildy_bosses.varp (7); configs/escape_caves.varp (1) |
| minigames/minigame_wildyslayer | the wildyslayer minigame | scripts only |  |
| minigames/minigame_wintertodt | the wintertodt minigame | varp 23, npc 3, loc 1, enum 1 | configs/wintertodt.loc (1); configs/wintertodt.npc (3); configs/wintertodt_warm_items.enum (1); configs/wintertodt.varp (23) |
| minigames/minigame_zenyte | the zenyte minigame | scripts only |  |
| minigames/minigame_zulrah | the zulrah minigame | dbrow 47, varp 42, npc 14, dbtable 1 | configs/zulrah_phase.dbrow (47); configs/zulrah.varp (39); configs/zulandra.varp (3); configs/zulrah_phase.dbtable (1) |
| npc | npc: shared records of that system | npc 146, param 1 | configs/tolerance.npc (104); configs/barbarian.npc (18); configs/dragon.npc (7); configs/npc.param (1) |
| player | player: shared records of that system | varp 186, obj 75, enum 14, param 12 | configs/varp_defaults.varp (103); configs/player_design.varp (14); configs/osm_hotkeys.varp (9); configs/gameframe.enum (5) |
| quests | quests: shared records of that system | varp 15, enum 2 | configs/quest_progress.enum (2); configs/recent_quests.varp (9); configs/questpoints.varp (5); configs/quest_xp_rewards.varp (1) |
| quests/quest_animalmagnetism | the animalmagnetism quest: its npcs, items, locs and vars | varp 4 | configs/anma.varp (4) |
| quests/quest_anothersliceofham | the anothersliceofham quest: its npcs, items, locs and vars | npc 10, varp 3 | configs/quest_anothersliceofham.varp (3); configs/slice.npc (7); configs/slice_tunnel.npc (3) |
| quests/quest_arena | the arena quest: its npcs, items, locs and vars | npc 5, varp 1 | configs/quest_arena.varp (1); configs/quest_arena.npc (5) |
| quests/quest_arthur | the arthur quest: its npcs, items, locs and vars | varp 3, npc 2 | configs/quest_arthur_excalibur.varp (1); configs/quest_arthur_crate.varp (1); configs/quest_arthur.varp (1); configs/quest_arthur.npc (2) |
| quests/quest_ascentofarceuus | the ascentofarceuus quest: its npcs, items, locs and vars | npc 8, varp 1 | configs/ascentofarceuus.varp (1); configs/ascentofarceuus.npc (8) |
| quests/quest_atailoftwocats | the atailoftwocats quest: its npcs, items, locs and vars | varp 5, npc 1 | configs/twocats.varp (4); configs/atailoftwocats.varp (1); configs/twocats.npc (1) |
| quests/quest_atfirstlight | the atfirstlight quest: its npcs, items, locs and vars | dbrow 4, varp 1 | configs/atfirstlight.varp (1); configs/afl_maplink.dbrow (4) |
| quests/quest_ball | the ball quest: its npcs, items, locs and vars | npc 5, varp 2 | configs/witches_house.npc (5); configs/quest_ball.varp (2) |
| quests/quest_barcrawl | the barcrawl quest: its npcs, items, locs and vars | varp 2 | configs/barcrawl.varp (2) |
| quests/quest_bearyoursoul | the bearyoursoul quest: its npcs, items, locs and vars | varp 1 | configs/bearyoursoul.varp (1) |
| quests/quest_belowicemountain | the belowicemountain quest: its npcs, items, locs and vars | npc 5, varp 4 | configs/belowicemountain.npc (5); configs/belowicemountain.varp (4) |
| quests/quest_beneathcursedsands | the beneathcursedsands quest: its npcs, items, locs and vars | varp 1 | configs/beneathcursedsands.varp (1) |
| quests/quest_betweenarock | the betweenarock quest: its npcs, items, locs and vars | varp 14, npc 9 | configs/betweenarock.varp (14); configs/betweenarock.npc (9) |
| quests/quest_biohazard | the biohazard quest: its npcs, items, locs and vars | varp 1 | configs/quest_biohazard.varp (1) |
| quests/quest_blackarmgang | the blackarmgang quest: its npcs, items, locs and vars | varp 2, npc 1 | configs/quest_blackarmgang.varp (2); configs/quest_blackarmgang.npc (1) |
| quests/quest_blackknight | the blackknight quest: its npcs, items, locs and vars | npc 5, varp 2 | configs/quest_blackknight.npc (5); configs/quest_blackknight.varp (2) |
| quests/quest_bonevoyage | the bonevoyage quest: its npcs, items, locs and vars | varp 5 | configs/bonevoyage.varp (5) |
| quests/quest_cabinfever | the cabinfever quest: its npcs, items, locs and vars | varp 4 | configs/cabinfever.varp (4) |
| quests/quest_childrenofthesun | the childrenofthesun quest: its npcs, items, locs and vars | varp 1 | configs/childrenofthesun.varp (1) |
| quests/quest_chompybird | the chompybird quest: its npcs, items, locs and vars | enum 3, npc 2, varp 1 | configs/quest_chompybird.npc (2); configs/chompy_hats.enum (3); configs/quest_chompybird.varp (1) |
| quests/quest_clientofkourend | the clientofkourend quest: its npcs, items, locs and vars | varp 1 | configs/clientofkourend.varp (1) |
| quests/quest_cog | the cog quest: its npcs, items, locs and vars | npc 3, varp 2 | configs/quest_cog.varp (2); configs/quest_cog.npc (3) |
| quests/quest_coldwar | the coldwar quest: its npcs, items, locs and vars | scripts only |  |
| quests/quest_contact | the contact quest: its npcs, items, locs and vars | npc 4, varp 1 | configs/contact.varp (1); configs/contact.npc (4) |
| quests/quest_cook | the cook quest: its npcs, items, locs and vars | varp 1 | configs/quest_cook.varp (1) |
| quests/quest_corsaircurse | the corsaircurse quest: its npcs, items, locs and vars | npc 10, varp 2 | configs/corsaircurse.varp (2); configs/corsaircurse.npc (10) |
| quests/quest_crest | the crest quest: its npcs, items, locs and vars | varp 2, npc 1 | configs/quest_crest.npc (1); configs/quest_crest.varp (2) |
| quests/quest_currentaffairs | the currentaffairs quest: its npcs, items, locs and vars | varp 4, npc 2 | configs/currentaffairs.npc (2); configs/currentaffairs.varp (4) |
| quests/quest_curseofarrav | the curseofarrav quest: its npcs, items, locs and vars | varp 1 | configs/curseofarrav.varp (1) |
| quests/quest_daddyshome | the daddyshome quest: its npcs, items, locs and vars | varp 1 | configs/daddyshome.varp (1) |
| quests/quest_darknessofhallowvale | the darknessofhallowvale quest: its npcs, items, locs and vars | npc 16, varp 1 | configs/darknessofhallowvale.varp (1); configs/darknessofhallowvale.npc (16) |
| quests/quest_death | the death quest: its npcs, items, locs and vars | npc 12, varp 4, enum 1 | configs/death_thin.npc (7); configs/death_combat.npc (5); configs/death_dice_anim.enum (1); configs/quest_death.varp (4) |
| quests/quest_deathontheisle | the deathontheisle quest: its npcs, items, locs and vars | varp 2, npc 1 | configs/deathontheisle.varp (2); configs/deathontheisle.npc (1) |
| quests/quest_deathtothedorgeshuun | the deathtothedorgeshuun quest: its npcs, items, locs and vars | npc 7, varp 1 | configs/dttd_extra.varp (1); configs/dttd_mill.npc (7) |
| quests/quest_defenderofvarrock | the defenderofvarrock quest: its npcs, items, locs and vars | varp 1 | configs/quest_defenderofvarrock.varp (1) |
| quests/quest_demon | the demon quest: its npcs, items, locs and vars | varp 11, npc 2 | configs/quest_demon.varp (11); configs/quest_demon.npc (2) |
| quests/quest_depthsofdespair | the depthsofdespair quest: its npcs, items, locs and vars | varp 1, npc 1 | configs/depthsofdespair.varp (1); configs/depthsofdespair.npc (1) |
| quests/quest_desertrescue | the desertrescue quest: its npcs, items, locs and vars | varp 3, dbrow 2, npc 1, loc 1 | configs/mining_camp.dbrow (1); configs/desertrescue_mining.dbrow (1); configs/desertrescue.varp (3); configs/desertrescue.npc (1) |
| quests/quest_deserttreasure | the deserttreasure quest: its npcs, items, locs and vars | npc 20, varp 17 | configs/deserttreasure.npc (18); configs/dt_ice.npc (2); configs/deserttreasure.varp (17) |
| quests/quest_deserttreasureii | the deserttreasureii quest: its npcs, items, locs and vars | varp 1 | configs/deserttreasureii.varp (1) |
| quests/quest_deviousminds | the deviousminds quest: its npcs, items, locs and vars | scripts only |  |
| quests/quest_doric | the doric quest: its npcs, items, locs and vars | varp 1 | configs/quest_doric.varp (1) |
| quests/quest_dragon | the dragon quest: its npcs, items, locs and vars | npc 9, varp 3 | configs/quest_dragon.varp (3); configs/quest_dragon.npc (9) |
| quests/quest_dragonslayer2 | the dragonslayer2 quest: its npcs, items, locs and vars | varp 2 | configs/dragonslayer2.varp (2) |
| quests/quest_dreammentor | the dreammentor quest: its npcs, items, locs and vars | varp 6, npc 4 | configs/dreammentor.npc (4); configs/dreammentor.varp (6) |
| quests/quest_druid | the druid quest: its npcs, items, locs and vars | varp 1 | configs/quest_druid.varp (1) |
| quests/quest_druidspirit | the druidspirit quest: its npcs, items, locs and vars | varp 5, loc 3, npc 2 | configs/quest_druidspirit.npc (2); configs/quest_druidspirit.varp (5); configs/quest_druidspirit.loc (3) |
| quests/quest_drunkmonk | the drunkmonk quest: its npcs, items, locs and vars | npc 1, varp 1 | configs/quest_drunkmonk.npc (1); configs/quest_drunkmonk.varp (1) |
| quests/quest_eadgar | the eadgar quest: its npcs, items, locs and vars | npc 9, varp 4 | configs/quest_eadgar.varp (4); configs/quest_eadgar.npc (9) |
| quests/quest_eaglepeak | the eaglepeak quest: its npcs, items, locs and vars | npc 9, varp 2 | configs/eaglepeak.varp (2); configs/eaglepeak.npc (9) |
| quests/quest_elemental_workshop | the elemental workshop quest: its npcs, items, locs and vars | npc 1 | configs/quest_elemental_workshop.npc (1) |
| quests/quest_elementalworkshopii | the elementalworkshopii quest: its npcs, items, locs and vars | scripts only |  |
| quests/quest_elena | the elena quest: its npcs, items, locs and vars | varp 3 | configs/quest_elena.varp (3) |
| quests/quest_enakhraslament | the enakhraslament quest: its npcs, items, locs and vars | varp 3, npc 1, loc 0 | configs/enakhraslament.loc (0); configs/enakhraslament.npc (1); configs/enakhraslament.varp (3) |
| quests/quest_enlightenedjourney | the enlightenedjourney quest: its npcs, items, locs and vars | enum 4, npc 1, varp 1 | configs/enlightenedjourney.npc (1); configs/zep_flight.enum (4); configs/zep_flight.varp (1) |
| quests/quest_entertheabyss | the entertheabyss quest: its npcs, items, locs and vars | varp 3, inv 1 | configs/entertheabyss.varp (3); configs/entertheabyss.inv (1) |
| quests/quest_ethicallyacquiredantiquities | the ethicallyacquiredantiquities quest: its npcs, items, locs and vars | varp 1 | configs/ethicallyacquiredantiquities.varp (1) |
| quests/quest_fairytale1 | the fairytale1 quest: its npcs, items, locs and vars | npc 3, varp 2 | configs/fairytale1.varp (2); configs/fairytale1.npc (3) |
| quests/quest_fairytale2 | the fairytale2 quest: its npcs, items, locs and vars | npc 5 | configs/fairytale2.npc (5) |
| quests/quest_fenkenstrain | the fenkenstrain quest: its npcs, items, locs and vars | varp 4, npc 1 | configs/fenkenstrain.varp (4); configs/fenkenstrain.npc (1) |
| quests/quest_finaldawn | the finaldawn quest: its npcs, items, locs and vars | varp 1 | configs/finaldawn.varp (1) |
| quests/quest_fishingcompo | the fishingcompo quest: its npcs, items, locs and vars | varp 4 | configs/quest_fishingcompo.varp (2); configs/quest_fishingcompo_comp.varp (2) |
| quests/quest_fluffs | the fluffs quest: its npcs, items, locs and vars | varp 8, param 3 | configs/quest_fluffs.varp (8); configs/quest_fluffs.param (3) |
| quests/quest_forgettabletale | the forgettabletale quest: its npcs, items, locs and vars | varp 9 | configs/forgettabletale.varp (9) |
| quests/quest_forsakentower | the forsakentower quest: its npcs, items, locs and vars | dbrow 20, varp 6, npc 4 | configs/forsakentower_maplinks.dbrow (20); configs/forsakentower.npc (4); configs/forsakentower.varp (6) |
| quests/quest_fremennikexiles | the fremennikexiles quest: its npcs, items, locs and vars | varp 2 | configs/fremennikexiles.varp (2) |
| quests/quest_gardenofdeath | the gardenofdeath quest: its npcs, items, locs and vars | varp 7 | configs/gardenofdeath.varp (7) |
| quests/quest_gardenoftranquility | the gardenoftranquility quest: its npcs, items, locs and vars | npc 5, varp 4 | configs/gardenoftranquility.npc (5); configs/gardenoftranquility.varp (4) |
| quests/quest_gettingahead | the gettingahead quest: its npcs, items, locs and vars | npc 1, varp 1 | configs/gettingahead.npc (1); configs/gettingahead.varp (1) |
| quests/quest_ghostsahoy | the ghostsahoy quest: its npcs, items, locs and vars | varp 15, npc 1 | configs/ghostsahoy.npc (1); configs/ghostsahoy.varp (15) |
| quests/quest_giantdwarf | the giantdwarf quest: its npcs, items, locs and vars | varp 20 | configs/giantdwarf.varp (20) |
| quests/quest_gobdip | the gobdip quest: its npcs, items, locs and vars | varp 1 | configs/quest_gobdip.varp (1) |
| quests/quest_golem | the golem quest: its npcs, items, locs and vars | varp 2 | configs/golem.varp (2) |
| quests/quest_grail | the grail quest: its npcs, items, locs and vars | npc 3, varp 1 | configs/quest_grail.varp (1); configs/quest_grail.npc (2); configs/black_knight_titan.npc (1) |
| quests/quest_grandtree | the grandtree quest: its npcs, items, locs and vars | varp 4, npc 2, enum 1 | configs/daconia_coords.enum (1); configs/quest_grandtree.varp (4); configs/quest_grandtree.npc (2) |
| quests/quest_grimtales | the grimtales quest: its npcs, items, locs and vars | scripts only |  |
| quests/quest_handinthesand | the handinthesand quest: its npcs, items, locs and vars | varp 2 | configs/handsand.varp (2) |
| quests/quest_haunted | the haunted quest: its npcs, items, locs and vars | varp 6, npc 2, param 1 | configs/quest_haunted.npc (2); configs/quest_haunted.varp (6); configs/quest_haunted.param (1) |
| quests/quest_hauntedmine | the hauntedmine quest: its npcs, items, locs and vars | npc 4, varp 2 | configs/quest_hauntedmine.npc (2); configs/hauntedmine_mine.npc (2); configs/quest_hauntedmine.varp (2) |
| quests/quest_hazeelcult | the hazeelcult quest: its npcs, items, locs and vars | varp 4, npc 1, param 1 | configs/quest_hazeelcult.npc (1); configs/quest_hazeelcult.param (1); configs/quest_hazeelcult.varp (4) |
| quests/quest_heartofdarkness | the heartofdarkness quest: its npcs, items, locs and vars | varp 1 | configs/heartofdarkness.varp (1) |
| quests/quest_hero | the hero quest: its npcs, items, locs and vars | npc 2, varp 1 | configs/quest_hero.varp (1); configs/quest_hero.npc (2) |
| quests/quest_hetty | the hetty quest: its npcs, items, locs and vars | varp 1 | configs/quest_hetty.varp (1) |
| quests/quest_horror | the horror quest: its npcs, items, locs and vars | npc 14, varp 4 | configs/quest_horror.npc (14); configs/quest_horror.varp (4) |
| quests/quest_hunt | the hunt quest: its npcs, items, locs and vars | varp 4 | configs/quest_hunt.varp (4) |
| quests/quest_icthlarin | the icthlarin quest: its npcs, items, locs and vars | npc 10, varp 3 | configs/icthlarin.varp (3); configs/icthlarin.npc (10) |
| quests/quest_idesofmilk | the idesofmilk quest: its npcs, items, locs and vars | varp 2, npc 2 | configs/idesofmilk.varp (2); configs/idesofmilk.npc (2) |
| quests/quest_ikov | the ikov quest: its npcs, items, locs and vars | dbrow 8, npc 4, varp 2 | configs/quest_ikov.dbrow (8); configs/quest_ikov.varp (2); configs/quest_ikov.npc (4) |
| quests/quest_imp | the imp quest: its npcs, items, locs and vars | varp 2 | configs/quest_imp.varp (2) |
| quests/quest_inaidofthemyreque | the inaidofthemyreque quest: its npcs, items, locs and vars | npc 19, varp 5 | configs/myreque2.npc (19); configs/myreque2.varp (5) |
| quests/quest_insearchofknowledge | the insearchofknowledge quest: its npcs, items, locs and vars | varp 1 | configs/insearchofknowledge.varp (1) |
| quests/quest_itexam | the itexam quest: its npcs, items, locs and vars | varp 3 | configs/quest_itexam.varp (3) |
| quests/quest_itgronigen | the itgronigen quest: its npcs, items, locs and vars | varp 3, npc 3 | configs/quest_itgronigen.varp (3); configs/quest_itgronigen.npc (3) |
| quests/quest_itwatchtower | the itwatchtower quest: its npcs, items, locs and vars | varp 4, npc 1 | configs/quest_itwatchtower.npc (1); configs/quest_itwatchtower.varp (4) |
| quests/quest_junglepotion | the junglepotion quest: its npcs, items, locs and vars | scripts only |  |
| quests/quest_kingdomdivided | the kingdomdivided quest: its npcs, items, locs and vars | varp 1 | configs/kingdomdivided.varp (1) |
| quests/quest_kingsransom | the kingsransom quest: its npcs, items, locs and vars | varp 3 | configs/kingsransom.varp (3) |
| quests/quest_landofthegoblins | the landofthegoblins quest: its npcs, items, locs and vars | varp 2 | configs/landofthegoblins.varp (2) |
| quests/quest_legends | the legends quest: its npcs, items, locs and vars | dbrow 16, obj 9, loc 5, varp 4, param 1, npc 1, enum 1, dbtable 1 | configs/quest_legends.varp (4); configs/legends_zones.dbrow (8); configs/legends_gem_data.dbrow (7); configs/legends_jungle.dbrow (1) |
| quests/quest_losttribe | the losttribe quest: its npcs, items, locs and vars | varp 2 | configs/losttribe.varp (2) |
| quests/quest_lunardiplomacy | the lunardiplomacy quest: its npcs, items, locs and vars | varp 6 | configs/lunardiplomacy.varp (6) |
| quests/quest_makingfriendswithmyarm | the makingfriendswithmyarm quest: its npcs, items, locs and vars | varp 1 | configs/makingfriendswithmyarm.varp (1) |
| quests/quest_makinghistory | the makinghistory quest: its npcs, items, locs and vars | varp 2 | configs/quest_makinghistory.varp (2) |
| quests/quest_mcannon | the mcannon quest: its npcs, items, locs and vars | npc 3, varp 2, dbrow 1 | configs/cannon.dbrow (1); configs/mcannon.npc (3); configs/quest_mcannon.varp (2) |
| quests/quest_meatandgreet | the meatandgreet quest: its npcs, items, locs and vars | npc 3, varp 1 | configs/meatandgreet.npc (3); configs/meatandgreet.varp (1) |
| quests/quest_misc | the misc quest: its npcs, items, locs and vars | varp 4 | configs/quest_misc.varp (4) |
| quests/quest_misthalinmystery | the misthalinmystery quest: its npcs, items, locs and vars | npc 7, varp 5, enum 1, obj 1 | configs/misthalinmystery.enum (1); configs/misthalinmystery.varp (5); configs/misthalinmystery.obj (1); configs/misthalinmystery.npc (7) |
| quests/quest_mm | the mm quest: its npcs, items, locs and vars | obj 14, npc 9, varp 7, loc 5, param 2, enum 2 | configs/quest_mm.varp (7); configs/quest_mm.param (2); configs/quest_mm.obj (14); configs/quest_mm.loc (5) |
| quests/quest_monkeymadnessii | the monkeymadnessii quest: its npcs, items, locs and vars | varp 1 | configs/monkeymadnessii.varp (1) |
| quests/quest_mortton | the mortton quest: its npcs, items, locs and vars | param 21, obj 15, enum 13, varp 9, varbit 2, dbrow 1 | configs/quest_mortton.param (21); configs/quest_mortton_temple_zones.dbrow (1); configs/quest_mortton.obj (15); configs/quest_mortton.varbit (2) |
| quests/quest_mountaindaughter | the mountaindaughter quest: its npcs, items, locs and vars | npc 1, varp 1 | configs/quest_mountaindaughter.npc (1); configs/quest_mountaindaughter.varp (1) |
| quests/quest_mourningsendparti | the mourningsendparti quest: its npcs, items, locs and vars | npc 1, varp 1 | configs/mend1.npc (1); configs/mend1.varp (1) |
| quests/quest_mourningsendpartii | the mourningsendpartii quest: its npcs, items, locs and vars | varp 18 | configs/mend2.varp (18) |
| quests/quest_murder | the murder quest: its npcs, items, locs and vars | varp 4, param 2 | configs/quest_murder.varp (2); configs/quest_murder_evidence.varp (1); configs/quest_murder_poisonproof.varp (1); configs/quest_murder.param (2) |
| quests/quest_myarmsbigadventure | the myarmsbigadventure quest: its npcs, items, locs and vars | scripts only |  |
| quests/quest_nightatthetheatre | the nightatthetheatre quest: its npcs, items, locs and vars | npc 33, varp 1 | configs/nightatthetheatre.npc (33); configs/nightatthetheatre.varp (1) |
| quests/quest_olafsquest | the olafsquest quest: its npcs, items, locs and vars | npc 1, varp 1 | configs/olafsquest.npc (1); configs/quest_olafsquest.varp (1) |
| quests/quest_onesmallfavour | the onesmallfavour quest: its npcs, items, locs and vars | varp 3, npc 1 | configs/onesmallfavour.npc (1); configs/onesmallfavour.varp (3) |
| quests/quest_pandemonium | the pandemonium quest: its npcs, items, locs and vars | npc 6, varp 1 | configs/pandemonium.varp (1); configs/pandemonium.npc (6) |
| quests/quest_pathofglouphrie | the pathofglouphrie quest: its npcs, items, locs and vars | varp 1 | configs/pathofglouphrie.varp (1) |
| quests/quest_perilousmoons | the perilousmoons quest: its npcs, items, locs and vars | varp 2 | configs/perilousmoons.varp (2) |
| quests/quest_porcineofinterest | the porcineofinterest quest: its npcs, items, locs and vars | npc 1, varp 1 | configs/porcineofinterest.npc (1); configs/porcineofinterest.varp (1) |
| quests/quest_priest | the priest quest: its npcs, items, locs and vars | varp 1, npc 1 | configs/quest_priest.varp (1); configs/quest_priest.npc (1) |
| quests/quest_priestperil | the priestperil quest: its npcs, items, locs and vars | npc 6, enum 4, loc 3, varp 1 | configs/priestperil.loc (3); configs/quest_priestperil.npc (6); configs/quest_priestperil.varp (1); configs/priestperil.enum (4) |
| quests/quest_prince | the prince quest: its npcs, items, locs and vars | varp 2 | configs/quest_prince.varp (2) |
| quests/quest_pryingtimes | the pryingtimes quest: its npcs, items, locs and vars | varp 2, npc 2 | configs/pryingtimes.varp (2); configs/pryingtimes.npc (2) |
| quests/quest_queenofthieves | the queenofthieves quest: its npcs, items, locs and vars | varp 1 | configs/queenofthieves.varp (1) |
| quests/quest_ragandboneman | the ragandboneman quest: its npcs, items, locs and vars | varp 3 | configs/ragandboneman.varp (3) |
| quests/quest_ratcatchers | the ratcatchers quest: its npcs, items, locs and vars | npc 28, varp 11 | configs/ratcatchers.varp (11); configs/ratcatchers.npc (28) |
| quests/quest_recipefordisaster | the recipefordisaster quest: its npcs, items, locs and vars | varp 13, npc 3 | configs/recipefordisaster.npc (3); configs/recipefordisaster.varp (13) |
| quests/quest_recruitmentdrive | the recruitmentdrive quest: its npcs, items, locs and vars | varp 7, npc 1 | configs/recruitmentdrive_combolock.varp (4); configs/recruitmentdrive.varp (3); configs/recruitmentdrive.npc (1) |
| quests/quest_redreef | the redreef quest: its npcs, items, locs and vars | npc 6, varp 4 | configs/redreef.npc (6); configs/redreef.varp (4) |
| quests/quest_regicide | the regicide quest: its npcs, items, locs and vars | varp 5 | configs/quest_regicide.varp (5) |
| quests/quest_ribbitingtale | the ribbitingtale quest: its npcs, items, locs and vars | npc 1, varp 1 | configs/ribbitingtale.npc (1); configs/ribbitingtale.varp (1) |
| quests/quest_romeojuliet | the romeojuliet quest: its npcs, items, locs and vars | varp 2 | configs/quest_romeojuliet.varp (2) |
| quests/quest_routequest | the routequest quest: its npcs, items, locs and vars | npc 16, varp 5 | configs/quest_routequest.npc (16); configs/quest_routequest.varp (5) |
| quests/quest_rovingelves | the rovingelves quest: its npcs, items, locs and vars | varp 1 | configs/quest_rovingelves.varp (1) |
| quests/quest_royaltrouble | the royaltrouble quest: its npcs, items, locs and vars | varp 2, npc 1 | configs/royaltrouble.varp (2); configs/royaltrouble.npc (1) |
| quests/quest_rumdeal | the rumdeal quest: its npcs, items, locs and vars | dbrow 28, varp 2, npc 1 | configs/rumdeal_maplink.dbrow (28); configs/rumdeal.npc (1); configs/rumdeal.varp (2) |
| quests/quest_runemysteries | the runemysteries quest: its npcs, items, locs and vars | varp 1 | configs/quest_runemysteries.varp (1) |
| quests/quest_scorpcatcher | the scorpcatcher quest: its npcs, items, locs and vars | varp 1 | configs/quest_scorpcatcher.varp (1) |
| quests/quest_scrambled | the scrambled quest: its npcs, items, locs and vars | npc 3, varp 3 | configs/scrambled.npc (3); configs/scrambled.varp (3) |
| quests/quest_seaslug | the seaslug quest: its npcs, items, locs and vars | varp 1 | configs/quest_seaslug.varp (1) |
| quests/quest_secretsofthenorth | the secretsofthenorth quest: its npcs, items, locs and vars | varp 1 | configs/secretsofthenorth.varp (1) |
| quests/quest_shadowsofcustodia | the shadowsofcustodia quest: its npcs, items, locs and vars | npc 1, varp 1 | configs/shadowsofcustodia.npc (1); configs/shadowsofcustodia.varp (1) |
| quests/quest_shadowstorm | the shadowstorm quest: its npcs, items, locs and vars | npc 1, varp 1 | configs/shadowstorm.npc (1); configs/shadowstorm.varp (1) |
| quests/quest_sheep | the sheep quest: its npcs, items, locs and vars | varp 2 | configs/quest_sheep.varp (2) |
| quests/quest_sheepherder | the sheepherder quest: its npcs, items, locs and vars | dbrow 6, npc 4, varp 2, dbtable 1 | configs/sheepherder_sheep_data.dbrow (4); configs/sheepherder_area.dbrow (2); configs/sheepherder_sheep_data.dbtable (1); configs/quest_sheepherder.varp (2) |
| quests/quest_sinsofthefather | the sinsofthefather quest: its npcs, items, locs and vars | varp 17, npc 16 | configs/sinsofthefather.npc (16); configs/sinsofthefather.varp (17) |
| quests/quest_sleepinggiants | the sleepinggiants quest: its npcs, items, locs and vars | varp 13, npc 2 | configs/sleepinggiants.npc (2); configs/sleepinggiants.varp (13) |
| quests/quest_songoftheelves | the songoftheelves quest: its npcs, items, locs and vars | varp 2 | configs/songoftheelves.varp (2) |
| quests/quest_soulsbane | the soulsbane quest: its npcs, items, locs and vars | npc 16, varp 4 | configs/soulsbane.npc (16); configs/soulsbane.varp (4) |
| quests/quest_spiritsoftheelid | the spiritsoftheelid quest: its npcs, items, locs and vars | npc 3 | configs/spiritsoftheelid.npc (3) |
| quests/quest_squire | the squire quest: its npcs, items, locs and vars | varp 1, npc 1 | configs/quest_squire.varp (1); configs/quest_squire.npc (1) |
| quests/quest_swansong | the swansong quest: its npcs, items, locs and vars | npc 2 | configs/swansong.npc (2) |
| quests/quest_taleoftherighteous | the taleoftherighteous quest: its npcs, items, locs and vars | npc 3, varp 1 | configs/taleoftherighteous.varp (1); configs/taleoftherighteous.npc (3) |
| quests/quest_tasteofhope | the tasteofhope quest: its npcs, items, locs and vars | varp 1 | configs/tasteofhope.varp (1) |
| quests/quest_tbwt | the tbwt quest: its npcs, items, locs and vars | varp 6, dbrow 5, npc 2, inv 1, param 1 | configs/quest_tbwt.varp (6); configs/tbwt_grind.dbrow (5); configs/tbwt_npcs.npc (2); configs/tbwt_zembo.inv (1) |
| quests/quest_tearsofguthix | the tearsofguthix quest: its npcs, items, locs and vars | npc 2, varp 1 | configs/quest_tearsofguthix.npc (2); configs/tearsofguthix.varp (1) |
| quests/quest_templeoftheeye | the templeoftheeye quest: its npcs, items, locs and vars | dbrow 3, varp 2 | configs/templeoftheeye_maplink.dbrow (3); configs/templeoftheeye.varp (2) |
| quests/quest_theeyesofglouphrie | the theeyesofglouphrie quest: its npcs, items, locs and vars | varp 12, npc 12 | configs/theeyesofglouphrie.varp (12); configs/eyeglo.npc (12) |
| quests/quest_thefeud | the thefeud quest: its npcs, items, locs and vars | varp 14, npc 2 | configs/roguetrader.varp (13); configs/thefeud.varp (1); configs/thefeud.npc (2) |
| quests/quest_thefremennikisles | the thefremennikisles quest: its npcs, items, locs and vars | varp 6, npc 5 | configs/fris.npc (5); configs/thefremennikisles.varp (6) |
| quests/quest_thegreatbrainrobbery | the thegreatbrainrobbery quest: its npcs, items, locs and vars | varp 2 | configs/thegreatbrainrobbery.varp (2) |
| quests/quest_theslugmenace | the theslugmenace quest: its npcs, items, locs and vars | varp 15, loc 1, npc 1 | configs/theslugmenace.loc (1); configs/theslugmenace.npc (1); configs/theslugmenace.varp (15) |
| quests/quest_totem | the totem quest: its npcs, items, locs and vars | varp 3, enum 1 | configs/handelmort_traps.varp (2); configs/totem_combodoor.varp (1); configs/alphabet.enum (1) |
| quests/quest_toweroflife | the toweroflife quest: its npcs, items, locs and vars | varp 2 | configs/toweroflife.varp (2) |
| quests/quest_tree | the tree quest: its npcs, items, locs and vars | npc 3, varp 2 | configs/quest_tree.npc (3); configs/quest_tree.varp (2) |
| quests/quest_troll | the troll quest: its npcs, items, locs and vars | npc 16, varp 1 | configs/quest_troll.npc (16); configs/quest_troll.varp (1) |
| quests/quest_troll_love | the troll love quest: its npcs, items, locs and vars | varp 3, npc 1, obj 1 | configs/quest_troll_love.npc (1); configs/quest_troll_love.obj (1); configs/quest_troll_love.varp (3) |
| quests/quest_troubledtortugans | the troubledtortugans quest: its npcs, items, locs and vars | npc 2, varp 1, dbrow 1, loc 1 | configs/troubledtortugans.varp (1); configs/jatoba.dbrow (1); configs/troubledtortugans.npc (2); configs/jatoba.loc (1) |
| quests/quest_twilightspromise | the twilightspromise quest: its npcs, items, locs and vars | npc 12, varp 3 | configs/twilightspromise.varp (3); configs/twilightspromise.npc (12) |
| quests/quest_upass | the upass quest: its npcs, items, locs and vars | npc 8, varp 6, loc 4, param 3 | configs/quest_upass.varp (6); configs/quest_upass.param (3); configs/quest_upass.loc (4); configs/quest_upass.npc (8) |
| quests/quest_vampire | the vampire quest: its npcs, items, locs and vars | npc 3, varp 2 | configs/quest_vampire.npc (3); configs/quest_vampire.varp (2) |
| quests/quest_viking | the viking quest: its npcs, items, locs and vars | varp 12, npc 7, obj 1 | configs/quest_viking.npc (7); configs/quest_viking.obj (1); configs/quest_viking.varp (12) |
| quests/quest_wanted | the wanted quest: its npcs, items, locs and vars | varp 3, npc 2 | configs/wanted.varp (3); configs/wanted.npc (2) |
| quests/quest_waterfall | the waterfall quest: its npcs, items, locs and vars | varp 1 | configs/quest_waterfall.varp (1) |
| quests/quest_whatliesbelow | the whatliesbelow quest: its npcs, items, locs and vars | varp 1, npc 1 | configs/whatliesbelow.varp (1); configs/whatliesbelow.npc (1) |
| quests/quest_whileguthixsleeps | the whileguthixsleeps quest: its npcs, items, locs and vars | npc 76, varp 12, enum 5 | configs/wgs.npc (76); configs/wgs_notes.enum (5); configs/whileguthixsleeps.varp (12) |
| quests/quest_xmarksthespot | the xmarksthespot quest: its npcs, items, locs and vars | varp 2, npc 1 | configs/xmarksthespot.varp (2); configs/xmarksthespot.npc (1) |
| quests/quest_zanaris | the zanaris quest: its npcs, items, locs and vars | npc 7, varp 2 | configs/quest_zanaris.varp (2); configs/quest_zanaris.npc (7) |
| quests/quest_zogreflesheaters | the zogreflesheaters quest: its npcs, items, locs and vars | varp 11, npc 2 | configs/zogreflesheaters.varp (11); configs/zogreflesheaters.npc (2) |
| quests/quest_zombiequeen | the zombiequeen quest: its npcs, items, locs and vars | npc 3, varp 3 | configs/zombiequeen.npc (3); configs/quest_zombiequeen.varp (3) |
| sailing | sailing: shared records of that system | obj 442, varp 69, npc 2 | configs/boat_selection.varp (22); configs/sailing_cannon_panel.varp (19); configs/sailing_interfaces.varp (13); configs/cargo_crates_bas.obj (442) |
| seasonal | seasonal: shared records of that system | scripts only |  |
| shop | shop: shared records of that system | varp 10 | configs/shop.varp (6); configs/omnishop.varp (4) |
| shop/al_kharid | al kharid: shared records of that system | inv 9 | configs/fadli.inv (1); configs/dommiks_crafting_store.inv (1); configs/shantay_pass_shop.inv (1) |
| shop/aldarin | aldarin: shared records of that system | inv 3 | configs/faustus_fruit_and_veg.inv (1); configs/aldarin_general_store.inv (1); configs/tocis_gem_store.inv (1) |
| shop/alices_farm | alices farm: shared records of that system | inv 1 | configs/alices_farming_shop.inv (1) |
| shop/ape_atoll | ape atoll: shared records of that system | inv 5 | configs/tutabs_magical_market.inv (1); configs/dagas_scimitar_smithy__1.inv (1); configs/hamabs_crafting_emporium.inv (1) |
| shop/arceuus | arceuus: shared records of that system | inv 3 | configs/filaminas_wares.inv (1); configs/regaths_wares.inv (1); configs/thyrias_wares.inv (1) |
| shop/around_the_rogues_castle | around the rogues castle: shared records of that system | inv 1 | configs/edwards_wilderness_cape_shop.inv (1) |
| shop/auburnvale | auburnvale: shared records of that system | inv 2 | configs/lunamis_axe_shop.inv (1); configs/auburnvale_general_store.inv (1) |
| shop/bandit_camp | bandit camp: shared records of that system | inv 2 | configs/bandit_bargains.inv (1); configs/neils_wilderness_cape_shop.inv (1) |
| shop/barbarian_village | barbarian village: shared records of that system | inv 1 | configs/helmet_shop.inv (1) |
| shop/bedabin_camp | bedabin camp: shared records of that system | inv 1 | configs/bedabin_village_bartering.inv (1) |
| shop/blast_furnace_in_keldagrim | blast furnace in keldagrim: shared records of that system | inv 2 | configs/armour_store.inv (1); configs/ore_seller.inv (1) |
| shop/brimhaven | brimhaven: shared records of that system | inv 2 | configs/the_shrimp_and_parrot.inv (1); configs/davons_amulet_store__1.inv (1) |
| shop/burgh_de_rott | burgh de rott: shared records of that system | inv 1 | configs/aurels_supplies.inv (1) |
| shop/burthorpe | burthorpe: shared records of that system | inv 4 | configs/burthorpe_supplies.inv (1); configs/flying_horse_inn.inv (1); configs/dancing_donkey_inn.inv (1) |
| shop/cam_torum | cam torum: shared records of that system | inv 4 | configs/tizoros_pickaxes.inv (1); configs/yarnios_baked_goods.inv (1); configs/huitos_herbal_supplies.inv (1) |
| shop/canifis | canifis: shared records of that system | inv 3 | configs/barkers_haberdashery.inv (1); configs/general_store_canifis__1.inv (1); configs/rufus_meat_emporium.inv (1) |
| shop/catherby | catherby: shared records of that system | inv 8 | configs/arheins_general_goods.inv (1); configs/candle_shop.inv (1); configs/hicktons_archery_emporium__2.inv (1) |
| shop/chaos_temple | chaos temple: shared records of that system | inv 1 | configs/simons_wilderness_cape_shop.inv (1) |
| shop/civitas_illa_fortis | civitas illa fortis: shared records of that system | inv 9 | configs/cobados_groceries.inv (1); configs/fortis_silk_stall.inv (1); configs/fortis_blacksmith__1.inv (1) |
| shop/darkmeyer | darkmeyer: shared records of that system | inv 4 | configs/darkmeyer_lantern_shop.inv (1); configs/darkmeyer_meat_shop.inv (1); configs/darkmeyer_seamstress.inv (1) |
| shop/deepfin_point | deepfin point: shared records of that system | inv 1 | configs/deepfin_point_ore_exchange.inv (1) |
| shop/dorgesh_kaan | dorgesh kaan: shared records of that system | inv 3 | configs/dorgesh_kaan_general_supplies.inv (1); configs/miltogs_lamps.inv (1); configs/reldaks_leather_armour.inv (1) |
| shop/draynor_manor | draynor manor: shared records of that system | inv 1 | configs/avas_odds_and_ends.inv (1) |
| shop/draynor_village | draynor village: shared records of that system | inv 3 | configs/draynor_seed_market.inv (1); configs/diangos_toy_store.inv (1); configs/wine_shop.inv (1) |
| shop/dttd | dttd: shared records of that system | inv 1 | configs/nardoks_bone_weapons.inv (1) |
| shop/dwarven_mine | dwarven mine: shared records of that system | inv 2 | configs/dwarven_shopping_store.inv (1); configs/crossbow_shop_dwarven_mine.inv (1) |
| shop/dwarven_mines | dwarven mines: shared records of that system | inv 1 | configs/nurmofs_pickaxe_shop.inv (1) |
| shop/east_ardougne | east ardougne: shared records of that system | inv 7 | configs/zeneshas_plate_mail_body_shop.inv (1); configs/aemads_adventuring_supplies__1.inv (1); configs/ardougne_gem_stall.inv (1) |
| shop/east_of_dark_warriors_fortress | east of dark warriors fortress: shared records of that system | inv 1 | configs/sams_wilderness_cape_shop.inv (1) |
| shop/east_of_wilderness_agility_course | east of wilderness agility course: shared records of that system | inv 1 | configs/darrens_wilderness_cape_shop.inv (1) |
| shop/edgeville | edgeville: shared records of that system | inv 3 | configs/oziach_shop.inv (1); configs/richards_wilderness_cape_shop.inv (1); configs/edgeville_general_store.inv (1) |
| shop/entrana | entrana: shared records of that system | inv 1 | configs/frincos_fabulous_herb_store.inv (1) |
| shop/falador | falador: shared records of that system | inv 7 | configs/flynns_mace_market.inv (1); configs/cassies_shield_shop.inv (1); configs/herquins_gems.inv (1) |
| shop/falador_park | falador park: shared records of that system | inv 2 | configs/proselyte_temple_knight_armoury.inv (1); configs/initiate_temple_knight_armoury.inv (1) |
| shop/farming_guild | farming guild: shared records of that system | inv 2 | configs/allannas_farming_shop.inv (1); configs/amelias_seed_shop.inv (1) |
| shop/farming_supplies | farming supplies: shared records of that system | inv 1 | configs/farming_supplies.inv (1) |
| shop/feldip_hills | feldip hills: shared records of that system | inv 2 | configs/harpoon_joes_house_of_rum.inv (1); configs/dodgy_mikes_second_hand_clothing.inv (1) |
| shop/fight_arena | fight arena: shared records of that system | inv 1 | configs/fight_arena_bar.inv (1) |
| shop/fishing_guild | fishing guild: shared records of that system | inv 1 | configs/fishing_guild_shop.inv (1) |
| shop/forgotten_cemetery | forgotten cemetery: shared records of that system | inv 1 | configs/ians_wilderness_cape_shop.inv (1) |
| shop/grand_tree | grand tree: shared records of that system | inv 5 | configs/fine_fashions.inv (1); configs/gulluck_and_sons.inv (1); configs/funchs_fine_groceries.inv (1) |
| shop/graveyard_of_shadows_bone_yard | graveyard of shadows bone yard: shared records of that system | inv 1 | configs/larrys_wilderness_cape_shop.inv (1) |
| shop/gutanoth | gutanoth: shared records of that system | inv 2 | configs/dals_general_ogre_supplies.inv (1); configs/gruds_herblore_stall.inv (1) |
| shop/hosidius | hosidius: shared records of that system | inv 5 | configs/little_shop_of_horace.inv (1); configs/vannahs_farming_stall.inv (1); configs/logava_gricollers_cooking_supplies.inv (1) |
| shop/hunter_guild | hunter guild: shared records of that system | inv 4 | configs/leons_prototype_crossbow.inv (2); configs/pellem_fur_store.inv (1); configs/imia_supplies.inv (1) |
| shop/jatizso | jatizso: shared records of that system | inv 6 | configs/armour_shop_jatizso.inv (1); configs/keepa_kettilons_store.inv (1); configs/contraband_yak_produce.inv (1) |
| shop/jiggig | jiggig: shared records of that system | inv 1 | configs/uglugs_stuffsies.inv (1) |
| shop/karamja | karamja: shared records of that system | inv 1 | configs/jiminuas_jungle_store__1.inv (1) |
| shop/kastori | kastori: shared records of that system | inv 2 | configs/kastori_general_store.inv (1); configs/sulisals_superb_fishing_store.inv (1) |
| shop/keldagrim | keldagrim: shared records of that system | inv 10 | configs/carefree_crafting_stall.inv (1); configs/quality_armour_shop.inv (1); configs/gunsliks_assorted_items.inv (1) |
| shop/keldagrim_palace | keldagrim palace: shared records of that system | inv 2 | configs/vermundis_clothes_stall.inv (1); configs/keldagrims_best_bread.inv (1) |
| shop/kourend_castle | kourend castle: shared records of that system | inv 0 | configs/kourend_castle_gem_stall.inv (0) |
| shop/lava_dragon_isle | lava dragon isle: shared records of that system | inv 1 | configs/williams_wilderness_cape_shop.inv (1) |
| shop/lighthouse | lighthouse: shared records of that system | inv 1 | configs/the_lighthouse_store.inv (1) |
| shop/lletya | lletya: shared records of that system | inv 4 | configs/lletya_general_store.inv (1); configs/lletya_seamstress.inv (1); configs/lletya_food_store.inv (1) |
| shop/lost_property | lost property: shared records of that system | scripts only |  |
| shop/lovakengj | lovakengj: shared records of that system | inv 3 | configs/the_deeper_lode.inv (1); configs/toothys_pickaxes.inv (1); configs/little_muntys_little_shop.inv (1) |
| shop/lumbridge | lumbridge: shared records of that system | inv 3 | configs/bobs_brilliant_axes.inv (1); configs/lumbridge_general_store.inv (1); configs/the_sheared_ram.inv (1) |
| shop/lunar_isle | lunar isle: shared records of that system | inv 3 | configs/baba_yagas_magic_shop__2.inv (1); configs/moon_clan_fine_clothes.inv (1); configs/moon_clan_general_store.inv (1) |
| shop/mage_arena | mage arena: shared records of that system | inv 1 | configs/lundails_arena_side_rune_shop.inv (1) |
| shop/marim | marim: shared records of that system | inv 1 | configs/oobapohks_javelin_store.inv (1) |
| shop/meiyerditch | meiyerditch: shared records of that system | inv 1 | configs/trader_svens_black_market_goods.inv (1) |
| shop/menaphos | menaphos: shared records of that system | inv 3 | configs/jamilas_craft_stall.inv (1); configs/blades_by_urbi.inv (1); configs/nathifas_bake_stall.inv (1) |
| shop/mining_guild | mining guild: shared records of that system | inv 2 | configs/yarsuls_prodigious_pickaxes.inv (1); configs/hendors_awesome_ores.inv (1) |
| shop/misc | misc: shared records of that system | inv 7 | configs/nulodion__1.inv (1); configs/scavvo.inv (1); configs/sebamo.inv (1) |
| shop/miscellania | miscellania: shared records of that system | inv 2 | configs/greengrocer_of_miscellania.inv (1); configs/island_fishmonger.inv (1) |
| shop/miscellania_and_etceteria_dungeon | miscellania and etceteria dungeon: shared records of that system | inv 4 | configs/the_esoterican_arms.inv (1); configs/miscellanian_clothes_shop.inv (1); configs/miscellanian_general_store.inv (1) |
| shop/mistrock | mistrock: shared records of that system | inv 2 | configs/mistrock_mining_supplies.inv (1); configs/shields_of_mistrock.inv (1) |
| shop/mor_ul_rek | mor ul rek: shared records of that system | inv 1 | configs/tzhaar_mej_rohs_rune_store__1.inv (1) |
| shop/mortton | mortton: shared records of that system | inv 2 | configs/razmire_builders_merchants.inv (1); configs/razmire_general_store.inv (1) |
| shop/mos_leharmless | mos leharmless: shared records of that system | inv 2 | configs/two_feet_charleys_fish_shop.inv (1); configs/lovecrafts_tackle.inv (1) |
| shop/mount_karuulm | mount karuulm: shared records of that system | inv 1 | configs/mount_karuulm_weapon_shop.inv (1) |
| shop/musa_point_karamja | musa point karamja: shared records of that system | inv 1 | configs/karamja_general_store__1.inv (1) |
| shop/museum_camp | museum camp: shared records of that system | inv 1 | configs/fossil_island_general_store.inv (1) |
| shop/myths_guild | myths guild: shared records of that system | inv 1 | configs/myths_guild_herbalist.inv (1) |
| shop/nardah | nardah: shared records of that system | inv 4 | configs/seddus_adventurers_store.inv (1); configs/nardah_general_store.inv (1); configs/nardah_hunter_shop.inv (1) |
| shop/neitiznot | neitiznot: shared records of that system | inv 1 | configs/neitiznot_supplies.inv (1) |
| shop/north_of_east_ardougne | north of east ardougne: shared records of that system | inv 1 | configs/richards_farming_shop.inv (1) |
| shop/north_west_corner_of_keldagrim | north west corner of keldagrim: shared records of that system | inv 1 | configs/quality_weapons_shop.inv (1) |
| shop/of_champions_guild | of champions guild: shared records of that system | inv 1 | configs/valaines_shop_of_champions.inv (1) |
| shop/of_legends_guild | of legends guild: shared records of that system | inv 1 | configs/legends_guild_general_store.inv (1) |
| shop/of_legends_guild_west_side | of legends guild west side: shared records of that system | inv 1 | configs/legends_guild_shop_of_useful_items.inv (1) |
| shop/of_myths_guild | of myths guild: shared records of that system | inv 2 | configs/myths_guild_armoury.inv (1); configs/myths_guild_weaponry.inv (1) |
| shop/of_the_heroes_guild | of the heroes guild: shared records of that system | inv 1 | configs/happy_heroes_hemporium.inv (1) |
| shop/of_the_warriors_guild | of the warriors guild: shared records of that system | inv 1 | configs/warrior_guild_potion_shop.inv (1) |
| shop/of_warriors_guild | of warriors guild: shared records of that system | inv 2 | configs/warrior_guild_armoury.inv (1); configs/warrior_guild_food_shop.inv (1) |
| shop/ortus_farm | ortus farm: shared records of that system | inv 1 | configs/agelus_farm_shop.inv (1) |
| shop/outer_fortis | outer fortis: shared records of that system | inv 1 | configs/outer_fortis_general_store__1.inv (1) |
| shop/pollnivneach | pollnivneach: shared records of that system | inv 2 | configs/the_asp_snake_bar.inv (1); configs/pollnivneach_general_store.inv (1) |
| shop/port_khazard | port khazard: shared records of that system | inv 1 | configs/khazard_general_store.inv (1) |
| shop/port_phasmatys | port phasmatys: shared records of that system | inv 1 | configs/port_phasmatys_general_store.inv (1) |
| shop/port_phasmatys_docks | port phasmatys docks: shared records of that system | inv 1 | configs/ak_haranus_exotic_shop.inv (1) |
| shop/port_piscarilius | port piscarilius: shared records of that system | inv 4 | configs/tynans_fishing_supplies.inv (1); configs/leenzs_general_supplies.inv (1); configs/kenelmes_wares.inv (1) |
| shop/port_roberts | port roberts: shared records of that system | inv 9 | configs/port_roberts_silk_stall.inv (1); configs/port_roberts_cannonball_stall.inv (1); configs/port_roberts_fur_stall.inv (1) |
| shop/port_sarim | port sarim: shared records of that system | inv 5 | configs/grums_gold_exchange.inv (1); configs/gerrants_fishy_business.inv (1); configs/bettys_magic_emporium.inv (1) |
| shop/prifddinas | prifddinas: shared records of that system | inv 18 | configs/prifddinas_herbal_supplies.inv (1); configs/prifddinas_gem_stall.inv (1); configs/aneirins_armour.inv (1) |
| shop/ranging_guild | ranging guild: shared records of that system | inv 5 | configs/aarons_archery_appendages__1.inv (1); configs/aarons_archery_appendages__2.inv (1); configs/authentic_throwing_weapons.inv (1) |
| shop/rellekka | rellekka: shared records of that system | inv 6 | configs/rellekka_longhall_bar.inv (1); configs/yrsas_accoutrements.inv (1); configs/fremennik_fur_trader.inv (1) |
| shop/rimmington | rimmington: shared records of that system | inv 3 | configs/rommiks_crafty_supplies.inv (1); configs/rimmington_general_store.inv (1); configs/brians_archery_supplies.inv (1) |
| shop/rogues_den | rogues den: shared records of that system | inv 3 | configs/martin_thwaits_lost_and_found__1.inv (1); configs/martin_thwaits_lost_and_found__3.inv (1); configs/martin_thwaits_lost_and_found__2.inv (1) |
| shop/salvager_overlook | salvager overlook: shared records of that system | inv 1 | configs/salvager_overlook_general_store.inv (1) |
| shop/sawmill | sawmill: shared records of that system | inv 1 | configs/construction_supplies.inv (1) |
| shop/shayzien | shayzien: shared records of that system | inv 6 | configs/daryls_ranging_surplus.inv (1); configs/brigets_weapons.inv (1); configs/shayzien_styles.inv (1) |
| shop/shilo_village | shilo village: shared records of that system | inv 2 | configs/fernaheis_fishing_hut__1.inv (1); configs/oblis_general_store__1.inv (1) |
| shop/slayer_equipment | slayer equipment: shared records of that system | inv 1 | configs/slayer_equipment_shop.inv (1) |
| shop/smithing_minigame | smithing minigame: shared records of that system | inv 1 | configs/smithing_smiths_shop.inv (1) |
| shop/sophanem | sophanem: shared records of that system | inv 1 | configs/the_spice_is_right.inv (1) |
| shop/south_falador_farm | south falador farm: shared records of that system | inv 1 | configs/sarahs_farming_shop.inv (1) |
| shop/south_of_baxtorian_falls | south of baxtorian falls: shared records of that system | inv 1 | configs/rasolo_the_wandering_merchant.inv (1) |
| shop/south_of_lava_maze | south of lava maze: shared records of that system | inv 1 | configs/edmonds_wilderness_cape_shop.inv (1) |
| shop/sunset_coast | sunset coast: shared records of that system | inv 2 | configs/sunset_coast_general_store.inv (1); configs/picarias_fishing_shop.inv (1) |
| shop/swan_song_dungeon | swan song dungeon: shared records of that system | inv 1 | configs/arnolds_eclectic_supplies.inv (1) |
| shop/tai_bwo_wannai | tai bwo wannai: shared records of that system | inv 2 | configs/tamayus_spear_stall__1.inv (1); configs/tiadeches_karambwan_stall.inv (1) |
| shop/tal_teklan | tal teklan: shared records of that system | inv 2 | configs/dyes_to_die_for.inv (1); configs/tal_teklan_general_store.inv (1) |
| shop/taverley | taverley: shared records of that system | inv 2 | configs/jatixs_herblore_shop.inv (1); configs/gaius_two_handed_shop.inv (1) |
| shop/tempoross_cove | tempoross cove: shared records of that system | inv 1 | configs/ishmaels_fish_he_sells.inv (1) |
| shop/the_pandemonium | the pandemonium: shared records of that system | inv 1 | configs/hendersons_catch_of_the_day.inv (1) |
| shop/the_warrens | the warrens: shared records of that system | inv 2 | configs/warrens_fish_monger.inv (1); configs/warrens_general_store.inv (1) |
| shop/tree_gnome_village | tree gnome village: shared records of that system | inv 1 | configs/bolkoys_village_shop.inv (1) |
| shop/troll_stronghold | troll stronghold: shared records of that system | inv 1 | configs/leprechaun_larrys_farming_supplies.inv (1) |
| shop/tyras_camp | tyras camp: shared records of that system | inv 1 | configs/quartermasters_stores.inv (1) |
| shop/varrock | varrock: shared records of that system | inv 13 | configs/ye_olde_tea_shoppe.inv (1); configs/zaffs_superior_staffs.inv (1); configs/pie_shop.inv (1) |
| shop/void_knights_outpost | void knights outpost: shared records of that system | inv 3 | configs/void_knight_archery_store.inv (1); configs/void_knight_magic_store.inv (1); configs/void_knight_general_store.inv (1) |
| shop/west_ardougne | west ardougne: shared records of that system | inv 1 | configs/west_ardougne_general_store.inv (1) |
| shop/white_wolf_mountain | white wolf mountain: shared records of that system | inv 1 | configs/crossbow_shop_white_wolf_mountain.inv (1) |
| shop/wilderness_bandit_camp | wilderness bandit camp: shared records of that system | inv 2 | configs/tonys_pizza_bases.inv (1); configs/bandit_duty_free.inv (1) |
| shop/wizards_guild | wizards guild: shared records of that system | inv 2 | configs/magic_guild_store_mystic_robes__1.inv (1); configs/magic_guild_store_runes_and_staves.inv (1) |
| shop/woodcutting_guild | woodcutting guild: shared records of that system | inv 1 | configs/perrys_chop_chop_shop.inv (1) |
| shop/yanille | yanille: shared records of that system | inv 2 | configs/frenitas_cookery_shop.inv (1); configs/alecks_hunter_emporium.inv (1) |
| shop/zanaris | zanaris: shared records of that system | inv 3 | configs/jukat_shop.inv (1); configs/irksol_shop.inv (1); configs/zanaris_general_store.inv (1) |
| shop_universal | shop universal: shared records of that system | scripts only |  |
| skill_afk | the afk skill: its tools, products, resources, training locs | scripts only |  |
| skill_agility | the agility skill: its tools, products, resources, training locs | dbrow 153, loc 66, varp 22, enum 18, param 8, npc 1, dbtable 1 | configs/agility.varp (18); configs/agility_helper.varp (4); configs/agility.npc (1); configs/maplink_agility.dbrow (151) |
| skill_combat | the combat skill: its tools, products, resources, training locs | obj 3186, dbrow 330, param 80, varp 45, npc 15, dbtable 3, enum 1 | configs/combat.varp (19); configs/scorching_bow.varp (8); configs/magic/autocast.varp (3); configs/combat.param (57) |
| skill_combat/scripts/player/gear | gear: shared records of that system | varp 7 | zulrah_item_charges.varp (2); moon_degrade.varp (2); barrows_degrade.varp (2) |
| skill_construction | the construction skill: its tools, products, resources, training locs | dbrow 904, varp 35, dbtable 4, npc 3, inv 1 | configs/poh_servant.inv (1); configs/construction.varp (34); configs/poh_servant.varp (1); configs/poh_runtime_generated.dbrow (745) |
| skill_cooking | the cooking skill: its tools, products, resources, training locs | obj 79, dbrow 45, loc 12, param 10, varp 8, struct 3, dbtable 1 | configs/cooking_generic.dbtable (1); configs/cooking_sources.loc (12); configs/cooking_generic.dbrow (45); configs/gnome_cooking/gnome_products.obj (46) |
| skill_crafting | the crafting skill: its tools, products, resources, training locs | dbrow 74, dbtable 7, varp 1 | configs/thread_used.varp (1); configs/fabric_armour/fabric_armour.dbtable (1); configs/gem/gem.dbtable (1); configs/leather/leather.dbtable (1) |
| skill_farming | the farming skill: its tools, products, resources, training locs | loc 1423, varp 355, dbrow 177, enum 39, dbtable 11 | configs/farming_runtime.varp (123); configs/farming_patch_slots.varp (80); configs/farming_state.varp (67); configs/crops.dbtable (2) |
| skill_firemaking | the firemaking skill: its tools, products, resources, training locs | scripts only |  |
| skill_fishing | the fishing skill: its tools, products, resources, training locs | npc 161, enum 69, dbrow 40, dbtable 2, param 1, varp 1 | configs/fishing_catch.dbrow (33); configs/fishing_equipment.dbrow (7); configs/fishing_movement.enum (69); configs/fishing.npc (161) |
| skill_fletching | the fletching skill: its tools, products, resources, training locs | dbrow 95, dbtable 3 | configs/fletching.dbtable (2); configs/crossbow/crossbow.dbtable (1); configs/bolts/bolts.dbrow (33); configs/crossbow/crossbow.dbrow (16) |
| skill_herblore | the herblore skill: its tools, products, resources, training locs | obj 522, enum 149, dbrow 146, dbtable 3, param 2, inv 1 | configs/herblore.dbtable (3); configs/herb_sack.inv (1); configs/brewing/brew.dbrow (108); configs/identifying/identify.dbrow (20) |
| skill_hunter | the hunter skill: its tools, products, resources, training locs | dbrow 1306, varp 237, npc 15, dbtable 13, inv 2, loc 1 | configs/birdhouse.dbtable (2); configs/impling_loot.dbtable (1); configs/box_trap.dbtable (1); configs/quetzal_transport.npc (14) |
| skill_magic | the magic skill: its tools, products, resources, training locs | dbrow 144, varp 11, dbtable 2, param 2 | configs/magic_spells.dbrow (130); configs/magic_staff.dbrow (14); configs/rune_pouch.varp (4); configs/spellbook_filter.varp (2) |
| skill_mining | the mining skill: its tools, products, resources, training locs | loc 89, dbrow 23, obj 21, param 5, varp 3, dbtable 1 | configs/pickaxes.param (4); configs/mining.param (1); configs/mine.dbtable (1); configs/pickaxes.obj (21) |
| skill_prayer | the prayer skill: its tools, products, resources, training locs | dbrow 29, varp 12, dbtable 1, param 1 | configs/prayers.varp (7); configs/ectofuntus.varp (4); configs/prayer_drain.varp (1); configs/prayers.dbrow (29) |
| skill_runecraft | the runecraft skill: its tools, products, resources, training locs | loc 65, dbrow 32, obj 25, varp 17, dbtable 3, param 1, enum 1, npc 1 | configs/runecraft.obj (16); configs/runecraft_pouch.obj (9); configs/runecraft.param (1); configs/runecraft_combo.dbrow (12) |
| skill_slayer | the slayer skill: its tools, products, resources, training locs | dbrow 170, varp 31, enum 10, dbtable 1 | configs/slayer_task_member.dbtable (1); configs/slayer_master_task.dbtable (0); configs/slayer_task.dbtable (0); configs/slayer_task_member_broad.dbrow (145) |
| skill_smithing | the smithing skill: its tools, products, resources, training locs | dbrow 169, loc 3, dbtable 2 | configs/smithing.dbrow (159); configs/smelting.dbrow (10); configs/smithing_sources.loc (3); configs/smithing.dbtable (1) |
| skill_thieving | the thieving skill: its tools, products, resources, training locs | dbrow 63, varp 8, dbtable 5 | configs/blackjack.varp (5); configs/ham_pickpocket.varp (1); configs/thieving_stunned.varp (1); configs/chests/trapped_chest.dbtable (1) |
| skill_woodcutting | the woodcutting skill: its tools, products, resources, training locs | loc 93, dbrow 25, varp 5, dbtable 2, npc 2 | configs/tree_timer.varp (3); configs/sulliuscep.varp (1); configs/action_delay.varp (1); configs/bird_nests.dbtable (1) |
| staff_potato | staff potato: shared records of that system | scripts only |  |
| staff_privilege | staff privilege: shared records of that system | scripts only |  |
| storage_magic | storage magic: shared records of that system | scripts only |  |
| trail | trail: shared records of that system | loc 44, varp 18, enum 7, dbrow 7, obj 7, inv 6, dbtable 1 | configs/trail_clue_drop.dbtable (1); configs/trail_stash.loc (44); configs/trail_steps.enum (5); configs/trail_stash.enum (2) |
| transport_charter | transport charter: shared records of that system | dbrow 244, dbtable 2, inv 1 | configs/trader_stan_shop.inv (1); configs/charter_fare.dbrow (228); configs/charter_port.dbrow (16); configs/charter_port.dbtable (1) |
| transport_glider | transport glider: shared records of that system | scripts only |  |
| transport_lovakengj_minecart | transport lovakengj minecart: shared records of that system | npc 12 | configs/lovakengj_minecart.npc (12) |
| transport_ship | transport ship: shared records of that system | scripts only |  |
| tutorial | tutorial: shared records of that system | loc 18, varp 7, npc 4 | configs/tutorial.loc (18); configs/tutorial.varp (7); configs/tutorial.npc (4) |

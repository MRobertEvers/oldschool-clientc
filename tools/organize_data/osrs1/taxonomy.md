# Home folders of osrs1 (scripts/<folder>/osrs1/)

Each record lives whole (client and server keys in one block) in ONE file in its home
folder's osrs1 folder. A home is where a person would look for the thing: the area it stands in,
the quest or minigame it belongs to, the skill it trains. Shared building blocks (seqs,
spotanims, enums, structs, params) go with the one record or feature that uses them.

File convention inside a folder: one file per topic and type, named for the folder
(`<area>.npc`, `<quest>.obj`) unless the folder already splits by topic; a new record goes
in the folder's existing file of its type (the most used one listed below).

A NEW folder is proposed only when no existing folder fits and at least five records share
the new home: an area by its in-game name (`areas/area_<name>`), a quest `quests/quest_<name>`,
a minigame `minigames/minigame_<name>`. Write it to the proposals file with one sentence.

SAME PLACE, TWO FOLDERS (answer with the `areas/area_<name>` one; the other merges into it):

PER-ASPECT FOLDERS (doors, ladders_stairs, shop, shop_universal): homes ONLY for a record with no area, quest or minigame. A
shop keeper, a door or a ladder that stands in an area or belongs to a quest goes THERE.
SKILL THINGS (trees, rocks, fishing spots, altars, ranges, anvils, farming patches) go to
their skill folder even when placed in an area.

GENERIC creatures and people (one definition standing in many areas: cow, man, goblin,
guard, hill giant, hellhound) with real data (`real: 1`) go to folder `npc`, `<family>.npc`
-- the npc folder already keeps per-family files (barbarian.npc, dark_wizard.npc,
highwayman.npc, skeleton_mage.npc ...): one file per family, named for the family. Without
real data they `stay`. A generic one that ALSO has a quest/area use keeps the specific home.
Generic objs (one item many features use: drop tables, shops) go to folder `general`,
`<family>.obj`, generic scenery locs (placed in two or more areas) to folder `general`,
`<family>.loc` (accepted by the owner, 2026-12-14); with no name and no real data they `stay`.

PROPOSED AND ACCEPTED (declared folders; also in answers/_folders.tsv): reuse these names.
Merged: bosses/boss_skotizo -> minigames/minigame_skotizo; minigames/minigame_barbassault -> minigames/minigame_barbarianassault; quests/quest_crab -> quests/quest_crabquest; quests/quest_dogq -> quests/quest_ruffsituation; quests/quest_impetuousimpulses -> minigames/minigame_puropuro; trail -> minigames/game_trail

| folder | what belongs there | records by type | files (records) |
|---|---|---|---|
| areas/area_abyss | the abyss area: its people, shops, scenery, doors and objects placed there | loc 18, seq 4 | abyss.loc (18); abyss.seq (4) |
| areas/area_alkharid | the alkharid area: its people, shops, scenery, doors and objects placed there | loc 56, npc 25, varbit 15, seq 11, obj 10, varp 2 | alkharid.loc (55); shantay_pass.loc (1); alkharid.npc (25); alkharid.obj (10) |
| areas/area_ancient_cavern | the ancient cavern area: its people, shops, scenery, doors and objects placed there | loc 132, seq 6 | ancient_cavern.loc (132); ancient_cavern.seq (6) |
| areas/area_ape_atoll | the ape atoll area: its people, shops, scenery, doors and objects placed there | loc 22 | ape_atoll.loc (22) |
| areas/area_arceuus | the arceuus area: its people, shops, scenery, doors and objects placed there | seq 2 | arceuus.seq (2) |
| areas/area_ardent_ocean_underground | the ardent ocean underground area: its people, shops, scenery, doors and objects placed there | loc 1 | ardent_ocean_underground.loc (1) |
| areas/area_ardougne_east | the ardougne east area: its people, shops, scenery, doors and objects placed there | loc 52, npc 33, inv 1, seq 1 | ardougne_east.inv (1); ardougne_east.loc (50); doors.loc (2); ardougne_east.npc (28) |
| areas/area_ardougne_underground | the ardougne underground area: its people, shops, scenery, doors and objects placed there | loc 18, npc 2, seq 2 | ardougne_underground.loc (18); ardougne_underground.npc (2); ardougne_underground.seq (2) |
| areas/area_ardougne_west | the ardougne west area: its people, shops, scenery, doors and objects placed there | npc 35, loc 12, seq 1 | ardougne_west.loc (4); manhole.loc (3); doors.loc (2); ardougne_west.npc (12) |
| areas/area_asgarnia_ice_cave | the asgarnia ice cave area: its people, shops, scenery, doors and objects placed there | loc 19, seq 7, spotanim 3 | asgarnia_ice_cave.loc (19); asgarnia_ice_cave.seq (7); asgarnia_ice_cave.spotanim (3) |
| areas/area_barbarian_outpost | the barbarian outpost area: its people, shops, scenery, doors and objects placed there | loc 20, npc 2 | barbarian_outpost.loc (20); barbarian_outpost.npc (2) |
| areas/area_barbarian_village | the barbarian village area: its people, shops, scenery, doors and objects placed there | loc 55, npc 2 | barbarian_village.loc (55); barbarian_village.npc (2) |
| areas/area_brimhaven | the brimhaven area: its people, shops, scenery, doors and objects placed there | loc 36, npc 8 | brimhaven.loc (36); brimhaven.npc (8) |
| areas/area_burgh_de_rott | the burgh de rott area: its people, shops, scenery, doors and objects placed there | loc 163, varbit 9, npc 5, seq 3 | burgh_de_rott.loc (163); burgh_de_rott.npc (5); burgh_de_rott.seq (3); burgh_de_rott.varbit (9) |
| areas/area_burthorpe | the burthorpe area: its people, shops, scenery, doors and objects placed there | loc 15, npc 10 | burthorpe.loc (15); troll_thrower.npc (7); burthorpe.npc (3) |
| areas/area_cam_torum | the cam torum area: its people, shops, scenery, doors and objects placed there | seq 7 | cam_torum.seq (7) |
| areas/area_camdozaal | the camdozaal area: its people, shops, scenery, doors and objects placed there | seq 3, spotanim 1 | area_camdozaal.seq (2); camdozaal.seq (1); camdozaal.spotanim (1) |
| areas/area_camelot | the camelot area: its people, shops, scenery, doors and objects placed there | npc 3 | camelot.npc (3) |
| areas/area_canifis | the canifis area: its people, shops, scenery, doors and objects placed there | loc 72, npc 47, spotanim 20, seq 8 | canifis.loc (72); canafis_citizen.npc (30); canifis.npc (17); canifis.seq (6) |
| areas/area_catherby | the catherby area: its people, shops, scenery, doors and objects placed there | loc 5, npc 3 | catherby.loc (5); catherby.npc (3) |
| areas/area_combat_training | the combat training area: its people, shops, scenery, doors and objects placed there | loc 4, npc 1, varp 1 | combat_training.loc (3); combat_training_camp.loc (1); combat_training_camp.npc (1); combat_training.varp (1) |
| areas/area_daeyalt_mine | the daeyalt mine area: its people, shops, scenery, doors and objects placed there | loc 52, seq 1 | daeyalt_mine.loc (52); area_daeyalt_mine.seq (1) |
| areas/area_darkmeyer | the darkmeyer area: its people, shops, scenery, doors and objects placed there | seq 8, loc 1 | darkmeyer.loc (1); darkmeyer.seq (8) |
| areas/area_desert | the desert area: its people, shops, scenery, doors and objects placed there | loc 122, npc 42, seq 13, obj 1, varbit 1 | desert.loc (122); desert.npc (41); bedabincamp.npc (1); desert.obj (1) |
| areas/area_desert_underground | the desert underground area: its people, shops, scenery, doors and objects placed there | loc 10 | desert_underground.loc (10) |
| areas/area_digsite | the digsite area: its people, shops, scenery, doors and objects placed there | loc 20, obj 6, npc 2, seq 1 | digsite.loc (20); digsite.npc (2); digsite.obj (6); digsite.seq (1) |
| areas/area_draynor | the draynor area: its people, shops, scenery, doors and objects placed there | loc 140, npc 37, seq 19, obj 16, spotanim 1, varbit 1 | draynor.loc (129); draynor_manor.loc (11); draynor.npc (30); witch.npc (4) |
| areas/area_dungeon | the dungeon area: its people, shops, scenery, doors and objects placed there | loc 4, npc 3, obj 2 | dungeon.loc (2); taverly_dungeon.loc (2); taverly_dungeon.npc (3); taverly_dungeon.obj (2) |
| areas/area_dwarven_mines | the dwarven mines area: its people, shops, scenery, doors and objects placed there | npc 2, loc 1 | dwarven_mines.loc (1); dwarven_mines.npc (2) |
| areas/area_edgeville | the edgeville area: its people, shops, scenery, doors and objects placed there | loc 7, npc 5, obj 2 | edgeville.loc (7); edgeville.npc (5); edgeville.obj (2) |
| areas/area_entrana | the entrana area: its people, shops, scenery, doors and objects placed there | npc 9, loc 3, seq 1 | entrana.loc (3); entrana.npc (9); entrana.seq (1) |
| areas/area_falador | the falador area: its people, shops, scenery, doors and objects placed there | loc 350, npc 74, seq 23, obj 3 | falador.loc (350); falador.npc (73); dwarven_mine.npc (1); falador.obj (3) |
| areas/area_feldip_hills | the feldip hills area: its people, shops, scenery, doors and objects placed there | npc 3 | feldip_hills.npc (3) |
| areas/area_feldip_underground | the feldip underground area: its people, shops, scenery, doors and objects placed there | loc 3 | feldip_underground.loc (3) |
| areas/area_fishing_platform | the fishing platform area: its people, shops, scenery, doors and objects placed there | npc 7, seq 3, loc 2 | fishing_platform.loc (2); fishing_platform.npc (7); fishing_platform.seq (3) |
| areas/area_fossil_island | the fossil island area: its people, shops, scenery, doors and objects placed there | seq 17, npc 2, spotanim 2 | fossil_island.npc (2); fossil_island.seq (17); fossil_island.spotanim (2) |
| areas/area_fremennik_isles | the fremennik isles area: its people, shops, scenery, doors and objects placed there | loc 242, npc 26, seq 12, varbit 2 | fremennik_isles.loc (242); fremennik_isles.npc (26); fremennik_isles.seq (12); fremennik_isles.varbit (2) |
| areas/area_fremennik_slayer_cave | the fremennik slayer cave area: its people, shops, scenery, doors and objects placed there | loc 1 | fremennik_slayer_cave.loc (1) |
| areas/area_gnome | the gnome area: its people, shops, scenery, doors and objects placed there | loc 77, seq 32, npc 27, varbit 3, varp 3, obj 2, spotanim 1 | gnome.loc (73); gnome_restaurant.loc (2); brimstail_cave.loc (1); gnome.npc (27) |
| areas/area_godwars | the godwars area: its people, shops, scenery, doors and objects placed there | seq 11, spotanim 3, obj 1, varbit 1, varp 1 | godwars.obj (1); godwars.seq (11); godwars.spotanim (3); godwars.varbit (1) |
| areas/area_guthixian_archive | the guthixian archive area: its people, shops, scenery, doors and objects placed there | seq 1 | guthixian_archive.seq (1) |
| areas/area_harmony_island | the harmony island area: its people, shops, scenery, doors and objects placed there | loc 159 | harmony_island.loc (159) |
| areas/area_heroes_guild | the heroes guild area: its people, shops, scenery, doors and objects placed there | loc 5, npc 2 | heroes_guild.loc (5); heroes_guild.npc (2) |
| areas/area_hosidius | the hosidius area: its people, shops, scenery, doors and objects placed there | npc 1, seq 1 | hosidius.npc (1); hosidius.seq (1) |
| areas/area_kalphite | the kalphite area: its people, shops, scenery, doors and objects placed there | seq 45, loc 20, npc 12, spotanim 4 | kalphite.loc (19); kalphite_cocoon.loc (1); kalphite.npc (12); kalphite.seq (45) |
| areas/area_karamja | the karamja area: its people, shops, scenery, doors and objects placed there | loc 88, varbit 67, npc 12, obj 11, varp 5, seq 1 | karamja.loc (84); karam_dungeon.loc (3); plantation.loc (1); karamja.npc (9) |
| areas/area_keldagrim | the keldagrim area: its people, shops, scenery, doors and objects placed there | loc 246, npc 101, obj 35, varbit 35, seq 16, varp 7 | keldagrim.loc (246); keldagrim.npc (101); keldagrim.obj (35); keldagrim.seq (16) |
| areas/area_kourend_underground | the kourend underground area: its people, shops, scenery, doors and objects placed there | seq 2 | kourend_underground.seq (2) |
| areas/area_lostcity | the lostcity area: its people, shops, scenery, doors and objects placed there | loc 104, npc 7, seq 1 | lostcity.loc (104); lostcity.npc (7); lostcity.seq (1) |
| areas/area_lumbridge | the lumbridge area: its people, shops, scenery, doors and objects placed there | loc 85, npc 75, seq 10, varp 2 | lumbridge.loc (85); lumbridge.npc (75); lumbridge.seq (10); lumbridge.varp (2) |
| areas/area_lunar_isle | the lunar isle area: its people, shops, scenery, doors and objects placed there | loc 180, npc 49, seq 24, obj 15, spotanim 2, varbit 1 | lunar_isle.loc (180); lunar_isle.npc (49); lunar_isle.obj (15); lunar_isle.seq (24) |
| areas/area_mage_arena | the mage arena area: its people, shops, scenery, doors and objects placed there | loc 21, npc 12, varp 5, obj 3, seq 2 | mage_arena.loc (21); mage_arena.npc (12); mage_arena.obj (3); mage_arena.seq (2) |
| areas/area_meiyerditch | the meiyerditch area: its people, shops, scenery, doors and objects placed there | loc 170, obj 6, npc 3 | meiyerditch.loc (170); meiyerditch.npc (3); meiyerditch.obj (6) |
| areas/area_miscellania | the miscellania area: its people, shops, scenery, doors and objects placed there | npc 50, loc 38, seq 14, varbit 6, inv 2 | miscellania.inv (2); miscellania.loc (38); miscellania.npc (50); miscellania.seq (14) |
| areas/area_misthalin_underground | the misthalin underground area: its people, shops, scenery, doors and objects placed there | loc 93, npc 1, seq 1 | misthalin_underground.loc (93); misthalin_underground.npc (1); misthalin_underground.seq (1) |
| areas/area_mole_hole | the mole hole area: its people, shops, scenery, doors and objects placed there | loc 52 | mole_hole.loc (52) |
| areas/area_monastery | the monastery area: its people, shops, scenery, doors and objects placed there | loc 17, npc 4, varp 1 | monastery.loc (16); prayer_guild.loc (1); monk.npc (3); monastery.npc (1) |
| areas/area_mor_ul_rek | the mor ul rek area: its people, shops, scenery, doors and objects placed there | loc 50, npc 34, seq 3 | mor_ul_rek.loc (50); mor_ul_rek.npc (34); mor_ul_rek.seq (3) |
| areas/area_mortmyre | the mortmyre area: its people, shops, scenery, doors and objects placed there | loc 21, npc 16, seq 10 | mortmyre.loc (21); mortmyre.npc (16); mortmyre.seq (10) |
| areas/area_morytania_underground | the morytania underground area: its people, shops, scenery, doors and objects placed there | loc 23 | morytania_underground.loc (23) |
| areas/area_mos_leharmless | the mos leharmless area: its people, shops, scenery, doors and objects placed there | loc 60, npc 7, seq 3 | mos_leharmless.loc (60); mos_leharmless.npc (7); mos_leharmless.seq (3) |
| areas/area_northern_ocean_underground | the northern ocean underground area: its people, shops, scenery, doors and objects placed there | npc 2 | northern_ocean_underground.npc (2) |
| areas/area_paterdomus | the paterdomus area: its people, shops, scenery, doors and objects placed there | loc 1, npc 1 | paterdomus.loc (1); paterdomus.npc (1) |
| areas/area_piscatoris | the piscatoris area: its people, shops, scenery, doors and objects placed there | loc 9 | piscatoris.loc (9) |
| areas/area_port_khazard | the port khazard area: its people, shops, scenery, doors and objects placed there | loc 14, npc 5 | port_khazard.loc (14); port_khazard.npc (5) |
| areas/area_port_phasmatys | the port phasmatys area: its people, shops, scenery, doors and objects placed there | loc 8 | port_phasmatys.loc (8) |
| areas/area_port_sarim | the port sarim area: its people, shops, scenery, doors and objects placed there | obj 100, loc 37, npc 29, seq 6 | port_sarim.loc (37); port_sarim.npc (29); port_sarim.obj (100); port_sarim.seq (6) |
| areas/area_prifddinas | the prifddinas area: its people, shops, scenery, doors and objects placed there | inv 1, npc 1 | prifddinas.inv (1); prifddinas.npc (1) |
| areas/area_rellekka | the rellekka area: its people, shops, scenery, doors and objects placed there | loc 47 | rellekka.loc (47) |
| areas/area_rimmington | the rimmington area: its people, shops, scenery, doors and objects placed there | loc 74, npc 15, varbit 2, varp 1 | rimmington.loc (74); rimmington.npc (15); rimmington.varbit (2); rimmington.varp (1) |
| areas/area_seers | the seers area: its people, shops, scenery, doors and objects placed there | loc 33, npc 11, obj 6, seq 1, varbit 1 | seers.loc (18); mcgrubors_wood.loc (12); bees.loc (2); seers.npc (11) |
| areas/area_shayzien | the shayzien area: its people, shops, scenery, doors and objects placed there | loc 2, npc 1 | shayzien.loc (2); shayzien.npc (1) |
| areas/area_shilo | the shilo area: its people, shops, scenery, doors and objects placed there | loc 33, npc 8, obj 4, varbit 1 | shilo.loc (33); shilo.npc (8); shilo.obj (4); shilo.varbit (1) |
| areas/area_slayer_tower | the slayer tower area: its people, shops, scenery, doors and objects placed there | loc 44, seq 2 | slayer_tower.loc (44); slayer_tower.seq (2) |
| areas/area_slepe | the slepe area: its people, shops, scenery, doors and objects placed there | loc 60 | slepe.loc (60) |
| areas/area_stronghold | the stronghold area: its people, shops, scenery, doors and objects placed there | loc 105, npc 39, seq 16, obj 12, varbit 5, varp 2 | stronghold.loc (105); stronghold.npc (39); stronghold.obj (12); stronghold.seq (16) |
| areas/area_tarn_razorlor | the tarn razorlor area: its people, shops, scenery, doors and objects placed there | loc 278, seq 48, npc 40, spotanim 8, obj 1 | tarn_razorlor.loc (278); tarn_razorlor.npc (40); tarn_razorlor.obj (1); tarn_razorlor.seq (48) |
| areas/area_taverly | the taverly area: its people, shops, scenery, doors and objects placed there | loc 29, npc 7 | taverly.loc (29); taverly.npc (7) |
| areas/area_tirannwn | the tirannwn area: its people, shops, scenery, doors and objects placed there | loc 32, npc 16 | tirannwn.loc (32); tirannwn.npc (16) |
| areas/area_trollheim | the trollheim area: its people, shops, scenery, doors and objects placed there | loc 1 | trollheim.loc (1) |
| areas/area_trollweiss | the trollweiss area: its people, shops, scenery, doors and objects placed there | loc 1 | trollweiss.loc (1) |
| areas/area_varlamore | the varlamore area: its people, shops, scenery, doors and objects placed there | loc 19 | varlamore.loc (19) |
| areas/area_varrock | the varrock area: its people, shops, scenery, doors and objects placed there | loc 996, npc 117, seq 114, varbit 68, obj 25, varp 5, spotanim 1 | varrock.loc (996); varrock.npc (117); varrock.obj (23); apothecary.obj (2) |
| areas/area_waterbirth_island | the waterbirth island area: its people, shops, scenery, doors and objects placed there | loc 71, seq 5, npc 2 | waterbirth_island.loc (71); waterbirth_island.npc (2); waterbirth_island.seq (5) |
| areas/area_white_wolf_mountain | the white wolf mountain area: its people, shops, scenery, doors and objects placed there | loc 11, npc 5 | white_wolf_mountain.loc (11); white_wolf_mountain.npc (5) |
| areas/area_wilderness | the wilderness area: its people, shops, scenery, doors and objects placed there | loc 420, npc 10, seq 7, obj 2, spotanim 1, varp 1 | wilderness.loc (420); bandit_camp.npc (7); wilderness.npc (2); king_dragon.npc (1) |
| areas/area_wizard_tower | the wizard tower area: its people, shops, scenery, doors and objects placed there | loc 28, npc 4 | wizard_tower.loc (28); wizard_tower.npc (4) |
| areas/area_yanille | the yanille area: its people, shops, scenery, doors and objects placed there | loc 24, npc 21, obj 2 | yanille.loc (22); agility_dungeon.loc (2); yanille.npc (17); ogre.npc (4) |
| areas/dorgeshkaan | the dorgeshkaan area: its people, shops, scenery, doors and objects placed there | loc 443, npc 105, varbit 77, seq 60, obj 33, varp 4, spotanim 2, inv 1 | dorgeshkaan.inv (1); dorgeshkaan.loc (443); dorgeshkaan.npc (105); dorgeshkaan.obj (33) |
| bosses/boss_giantmole | the giantmole boss: its npcs, drops, arena | seq 10, npc 4, obj 4, spotanim 4, loc 1 | boss_giantmole.loc (1); giantmole.npc (3); boss_giantmole.npc (1); giantmole.obj (4) |
| bosses/boss_wilderness_singles | the wilderness singles boss: its npcs, drops, arena | seq 12, spotanim 7, npc 1 | bosses.npc (1); wilderness_singles.seq (12); wilderness_singles.spotanim (7) |
| cannon | cannon: shared records of that system | seq 16, loc 3, varp 3 | cannon.loc (3); cannon.seq (16); cannon.varp (3) |
| canoes | canoes: shared records of that system | seq 39, loc 32, npc 12, varbit 11, varp 3, obj 2 | canoes.loc (32); canoes.npc (12); canoes.obj (2); canoes.seq (39) |
| doors | doors: shared records of that system | loc 612, seq 5, varbit 1 | doors.loc (402); doubledoors.loc (131); doors_selfstage.loc (79); doors.seq (5) |
| drop_tables | drop tables: shared records of that system | npc 68, seq 29, obj 1 | drop_tables.npc (68); drop_tables.obj (1); drop_tables.seq (29) |
| floors | floors: shared records of that system | overlay 112, underlay 78 | overlay.overlay (112); underlay.underlay (78) |
| gameframe | gameframe: shared records of that system | scripts only |  |
| general | general: shared records of that system | loc 3704, obj 2275, seq 1430, enum 682, npc 538, varp 429, inv 341, spotanim 302, param 290, varbit 161, varc 50, overlay 12, underlay 2 | empty.enum (679); unused.enum (3); unused.inv (337); general.inv (4) |
| general_use | general use: shared records of that system | loc 291, obj 48, seq 11, npc 10, spotanim 8, varp 3 | general_use.loc (189); tables.loc (37); gangplank.loc (12); general_use.npc (10) |
| holidayevents/xmas2004 | xmas2004: shared records of that system | obj 1 | xmas_yoyo.obj (1) |
| interface_bank | the bank interface: its vars, enums, invs | loc 20, npc 12, varp 6, inv 1 | bank.inv (1); interface_bank.loc (19); bank_booth.loc (1); interface_bank.npc (10) |
| interface_book | the book interface: its vars, enums, invs | seq 3, spotanim 3 | book.seq (3); book.spotanim (3) |
| interface_chat | the chat interface: its vars, enums, invs | enum 1, seq 1 | chat.enum (1); chat.seq (1) |
| interface_chrome | the chrome interface: its vars, enums, invs | enum 4, varbit 3, varp 3, inv 1 | chrome.enum (4); chrome.inv (1); xpdrops.varbit (3); xpdrops.varp (2) |
| interface_collection | the collection interface: its vars, enums, invs | varp 1 | collection.varp (1) |
| interface_diaries | the diaries interface: its vars, enums, invs | varbit 46, seq 11, obj 6, varp 3 | diaries.obj (6); interface_diaries.seq (6); diaries.seq (5); diaries.varbit (46) |
| interface_emote | the emote interface: its vars, enums, invs | seq 73, spotanim 15, varbit 9, obj 7, varp 1 | emote.obj (7); emote.seq (71); interface_emote.seq (2); emote.spotanim (15) |
| interface_equipment | the equipment interface: its vars, enums, invs | inv 1 | equipment.inv (1) |
| interface_farming | the farming interface: its vars, enums, invs | varbit 15, varp 4, loc 1, seq 1 | farming_tools.loc (1); farming_tools.seq (1); farming_tools.varbit (15); farming_tools.varp (3) |
| interface_grandexchange | the grandexchange interface: its vars, enums, invs | varbit 8, varp 1 | ge.varbit (8); ge.varp (1) |
| interface_music | the music interface: its vars, enums, invs | varp 24, varbit 9 | music.varbit (9); music.varp (24) |
| interface_questjournal | the questjournal interface: its vars, enums, invs | enum 2 | questjournal.enum (2) |
| interface_settings_side | the settings side interface: its vars, enums, invs | varp 8 | settings_side.varp (8) |
| interface_skill_guide | the skill guide interface: its vars, enums, invs | inv 5, varbit 5, varp 2 | skill_guide.inv (5); skill_guide.varbit (5); skill_guide.varp (2) |
| interface_slayer | the slayer interface: its vars, enums, invs | npc 3, varbit 1, varp 1 | slayer_rewards.npc (3); slayer_rewards.varbit (1); slayer_rewards.varp (1) |
| item_imbue | item imbue: shared records of that system | obj 2 | item_imbue.obj (2) |
| ladders_stairs | ladders stairs: shared records of that system | loc 882, varbit 4, seq 2 | ladders.loc (793); maplinks.loc (85); ladders_stairs.loc (2); ladders_stairs.seq (2) |
| levelup | levelup: shared records of that system | seq 1, spotanim 1, varp 1 | levelup.seq (1); levelup.spotanim (1); levelup.varp (1) |
| macro_beekeeper | macro beekeeper: shared records of that system | npc 2 | macro_beekeeper.npc (2) |
| macro_certer | macro certer: shared records of that system | npc 6 | macro_certer.npc (6) |
| macro_combilock_pirate | macro combilock pirate: shared records of that system | npc 2 | macro_combilock_pirate.npc (2) |
| macro_count_check | macro count check: shared records of that system | seq 2 | macro_count_check.seq (2) |
| macro_drill_demon | macro drill demon: shared records of that system | loc 44, obj 10, seq 9 | macro_drill_demon.loc (44); macro_drill_demon.obj (10); macro_drill_demon.seq (8); drill_demon.seq (1) |
| macro_events | macro events: shared records of that system | obj 64, npc 18, seq 9 | macro_events.npc (17); antimacro.npc (1); antimacro.obj (64); antimacro.seq (6) |
| macro_evil_bob_island | macro evil bob island: shared records of that system | obj 5, npc 3, loc 2 | macro_evil_bob_island.loc (2); macro_evil_bob_island.npc (3); macro_evil_bob_island.obj (5) |
| macro_evil_twin | macro evil twin: shared records of that system | npc 60, loc 20, seq 10, spotanim 2 | macro_evil_twin.loc (20); macro_evil_twin.npc (60); macro_evil_twin.seq (7); evil_twin.seq (3) |
| macro_freaky_forester | macro freaky forester: shared records of that system | obj 5, seq 5, npc 4 | macro_freaky_forester.npc (4); macro_freaky_forester.obj (5); freaky_forester.seq (5) |
| macro_frog | macro frog: shared records of that system | npc 7, seq 4, obj 2 | macro_frog.npc (7); macro_frog.obj (2); macro_frog.seq (4) |
| macro_genie | macro genie: shared records of that system | npc 1 | macro_genie.npc (1) |
| macro_gravedigger | macro gravedigger: shared records of that system | varbit 33, obj 32, loc 13, varp 4, npc 1 | macro_gravedigger.loc (13); macro_gravedigger.npc (1); macro_gravedigger.obj (32); macro_gravedigger.varbit (33) |
| macro_invite | macro invite: shared records of that system | npc 3, seq 1 | macro_invite.npc (3); macro_invite.seq (1) |
| macro_jekyll | macro jekyll: shared records of that system | npc 14, seq 2 | macro_jekyll.npc (14); macro_jekyll.seq (2) |
| macro_maze | macro maze: shared records of that system | loc 13, seq 1 | macro_maze.loc (13); macro_maze.seq (1) |
| macro_mime | macro mime: shared records of that system | loc 12, npc 4, seq 2 | macro_mime.loc (12); macro_mime.npc (4); macro_mime.seq (2) |
| macro_mysterious_old_man | macro mysterious old man: shared records of that system | npc 1 | macro_mysterious_old_man.npc (1) |
| macro_pillory | macro pillory: shared records of that system | seq 5, npc 2 | macro_pillory.npc (2); macro_pillory.seq (5) |
| macro_pinball | macro pinball: shared records of that system | loc 26, seq 12, varbit 10, npc 2, varp 2 | macro_pinball.loc (26); macro_pinball.npc (2); pinball.seq (8); macro_pinball.seq (4) |
| macro_prison_pete | macro prison pete: shared records of that system | varbit 10, loc 7, npc 5, seq 5, obj 1, spotanim 1, varp 1 | macro_prison_pete.loc (7); macro_prison_pete.npc (5); macro_prison_pete.obj (1); macro_prison_pete.seq (5) |
| macro_quiz_master | macro quiz master: shared records of that system | npc 1, obj 1, seq 1 | macro_quiz_master.npc (1); macro_quiz_master.obj (1); macro_quiz_master.seq (1) |
| macro_rick_turpentine | macro rick turpentine: shared records of that system | npc 2 | macro_rick_turpentine.npc (2) |
| macro_sandwich_lady | macro sandwich lady: shared records of that system | seq 7, obj 4, npc 1 | macro_sandwich_lady.npc (1); macro_sandwich_lady.obj (4); macro_sandwich_lady.seq (7) |
| macro_strange_plant | macro strange plant: shared records of that system | seq 5 | macro_strange_plant.seq (5) |
| minigames/game_agilityarena | the agilityarena minigame | loc 63, seq 21, npc 3, obj 3, spotanim 1, varp 1 | agilityarena.loc (63); agilityarena.npc (3); agilityarena.obj (3); agilityarena.seq (21) |
| minigames/game_clanwars | the clanwars minigame | varp 5, seq 1 | clanwars.seq (1); clanwars.varp (5) |
| minigames/game_duelarena | the duelarena minigame | loc 134, varbit 15, npc 14, varp 2 | duelarena.loc (133); duel.loc (1); duelarena.npc (14); duel.varbit (14) |
| minigames/game_gamesroom | the gamesroom minigame | loc 1 | gamesroom.loc (1) |
| minigames/game_gamesroom/boardgames_draughts | the boardgames draughts minigame | obj 12, varp 1 | boardgames_draughts.obj (12); boardgames_draughts.varp (1) |
| minigames/game_gamesroom/boardgames_runelink | the boardgames runelink minigame | obj 12, seq 1, varp 1 | boardgames_runelink.obj (12); boardgames_runelink.seq (1); boardgames_runelink.varp (1) |
| minigames/game_gamesroom/general | the general minigame | varbit 134, loc 34, obj 13, seq 10, varp 9, inv 2, npc 2 | general.inv (2); boardgames.loc (21); general.loc (13); boardgames.npc (2) |
| minigames/game_gnomeball | the gnomeball minigame | seq 28, npc 8, obj 2, loc 1 | gnomeball.loc (1); gnomeball.npc (8); gnomeball.obj (2); gnomeball.seq (28) |
| minigames/game_mortton | the mortton minigame | loc 86, obj 78, seq 27, npc 11, spotanim 2 | mortton.loc (86); mortton_shades.npc (11); mortton.obj (78); mortton.seq (26) |
| minigames/game_partyroom | the partyroom minigame | loc 20, seq 11, npc 4, inv 2 | partyroom.inv (2); partyroom.loc (20); partyroom.npc (4); partyroom.seq (11) |
| minigames/game_pvparena | the pvparena minigame | loc 2 | pvparena.loc (2) |
| minigames/game_ranging | the ranging minigame | npc 16, varp 3, loc 1, obj 1 | ranging.loc (1); ranging.npc (16); ranging.obj (1); ranging.varp (3) |
| minigames/game_sledracing | the sledracing minigame | npc 1 | sledracing.npc (1) |
| minigames/game_tearsofguthix | the tearsofguthix minigame | loc 36, seq 16, varbit 3, obj 1, spotanim 1 | tog.loc (36); tearsofguthix.obj (1); tearsofguthix.seq (16); tearsofguthix.spotanim (1) |
| minigames/game_trail | the trail minigame | obj 174, seq 80, loc 24, npc 7, spotanim 3, inv 1, varp 1 | trail.inv (1); trail.loc (24); trail.npc (7); trail.obj (174) |
| minigames/game_trawler | the trawler minigame | loc 35, obj 4, varp 3, seq 2, npc 1 | trawler.loc (35); trawler.npc (1); trawler.obj (4); trawler.seq (2) |
| minigames/minigame_barbarianassault | the barbarianassault minigame | loc 112, seq 82, npc 56, obj 44, varbit 27, spotanim 22, varp 5, inv 1 | barbarianassault.inv (1); barbarianassault.loc (112); barbarianassault.npc (56); barbarianassault.obj (44) |
| minigames/minigame_barrows | the barrows minigame | loc 126, obj 100, varbit 30, npc 18, seq 17, spotanim 4, varp 3 | barrows.loc (126); barrows.npc (18); barrows.obj (100); barrows.seq (17) |
| minigames/minigame_blastfurnace | the blastfurnace minigame | seq 125, loc 55, varbit 24, npc 9, varp 7, obj 3, spotanim 3, inv 2 | blastfurnace.inv (2); blastfurnace.loc (55); blastfurnace.npc (9); blastfurnace.obj (3) |
| minigames/minigame_castlewars | the castlewars minigame | loc 69, obj 32, varbit 24, npc 5, varp 4, seq 2, inv 1, spotanim 1 | castlewars.inv (1); castlewars.loc (69); castlewars.npc (5); castlewars.obj (32) |
| minigames/minigame_chasm_of_fire | the chasm of fire minigame | loc 2, seq 1 | chasm_of_fire.loc (2); chasm_of_fire.seq (1) |
| minigames/minigame_colosseum | the colosseum minigame | seq 1 | colosseum.seq (1) |
| minigames/minigame_cox | the cox minigame | seq 17, spotanim 7 | cox.seq (15); minigame_cox.seq (2); cox.spotanim (7) |
| minigames/minigame_dagannothkings | the dagannothkings minigame | obj 32, seq 28, npc 6, spotanim 4, loc 2 | dks.loc (2); dagannothkings.npc (3); dks.npc (3); dagannothkings.obj (32) |
| minigames/minigame_deadman | the deadman minigame | seq 1 | deadman.seq (1) |
| minigames/minigame_ent_totems | the ent totems minigame | seq 6 | ent_totems.seq (6) |
| minigames/minigame_fightcave | the fightcave minigame | seq 40, npc 18, spotanim 10, varbit 1 | fightcave.npc (18); fightcave.seq (40); fightcave.spotanim (10); fightcave.varbit (1) |
| minigames/minigame_fountain_of_rune | the fountain of rune minigame | loc 8, seq 1 | fountain_of_rune.loc (8); fountain_of_rune.seq (1) |
| minigames/minigame_gauntlet | the gauntlet minigame | seq 1 | gauntlet.seq (1) |
| minigames/minigame_ham_storerooms | the ham storerooms minigame | obj 8, loc 7, npc 7 | ham_storerooms.loc (7); ham_storerooms.npc (7); ham_storerooms.obj (8) |
| minigames/minigame_inferno | the inferno minigame | varbit 22, seq 10, varp 4, npc 3, spotanim 2 | inferno.npc (3); inferno.seq (10); inferno.spotanim (2); inferno.varbit (22) |
| minigames/minigame_kraken | the kraken minigame | loc 1, seq 1 | kraken.loc (1); kraken.seq (1) |
| minigames/minigame_motherlode | the motherlode minigame | seq 1 | motherlode.seq (1) |
| minigames/minigame_mta | the mta minigame | loc 77, obj 44, varbit 33, seq 14, npc 10, varp 8, spotanim 5 | mta.loc (77); mta.npc (10); mta.obj (44); mta.seq (14) |
| minigames/minigame_nightmarezone | the nightmarezone minigame | seq 5, npc 2 | nightmarezone.npc (2); nightmarezone.seq (5) |
| minigames/minigame_pestcontrol | the pestcontrol minigame | loc 152, npc 90, seq 80, spotanim 14, obj 10 | pestcontrol.loc (152); pestcontrol.npc (90); pestcontrol.obj (10); pestcontrol.seq (80) |
| minigames/minigame_puropuro | the puropuro minigame | loc 49, obj 35, seq 34, spotanim 33, varbit 12, npc 5, varp 3 | puropuro.loc (49); puropuro.npc (5); puropuro.obj (35); puropuro.seq (34) |
| minigames/minigame_pvptutorial | the pvptutorial minigame | seq 5, inv 1 | pvptutorial.inv (1); pvptutorial.seq (5) |
| minigames/minigame_pyramidplunder | the pyramidplunder minigame | loc 90, varbit 34, seq 22, obj 20, npc 4, varp 3, spotanim 1 | pyramidplunder.loc (79); plunder.loc (11); plunder.npc (4); pyramidplunder.obj (20) |
| minigames/minigame_roguesden | the roguesden minigame | seq 55, loc 51, obj 19, varbit 13, npc 7, varp 1 | roguesden.loc (51); roguesden.npc (7); roguesden.obj (19); roguesden.seq (55) |
| minigames/minigame_sepulchre | the sepulchre minigame | seq 3, spotanim 1 | sepulchre.seq (3); sepulchre.spotanim (1) |
| minigames/minigame_tai_bwo_wannai_cleanup | the tai bwo wannai cleanup minigame | obj 53 | tai_bwo_wannai_cleanup.obj (53) |
| minigames/minigame_templetrek | the templetrek minigame | seq 155, npc 119, loc 85, obj 42, varbit 10, spotanim 3, varp 3, inv 1 | templetrek.inv (1); templetrek.loc (85); templetrek.npc (119); templetrek.obj (42) |
| minigames/minigame_toa | the toa minigame | seq 1 | toa.seq (1) |
| minigames/minigame_trouble_brewing | the trouble brewing minigame | loc 138, obj 64, seq 24, varbit 23, spotanim 6, varp 4 | trouble_brewing.loc (138); trouble_brewing.obj (64); trouble_brewing.seq (24); trouble_brewing.spotanim (6) |
| minigames/minigame_warriorsguild | the warriorsguild minigame | loc 53, seq 23, npc 22, obj 14, varbit 10, spotanim 5, varp 2 | warriorsguild.loc (53); warriorsguild.npc (22); warriorsguild.obj (14); warriorsguild.seq (23) |
| minigames/minigame_wintertodt | the wintertodt minigame | seq 2 | wintertodt.seq (2) |
| npc | npc: shared records of that system | npc 491, seq 105, spotanim 5 | npc.npc (168); zombie.npc (43); tolerance.npc (36); tolerance.seq (18) |
| player | player: shared records of that system | idk 84, varp 16, obj 9, varbit 4, inv 1 | man.idk (46); woman.idk (38); player.inv (1); dummy.obj (5) |
| quests | quests: shared records of that system | varp 2 | questpoints.varp (2) |
| quests/quest_aluftaloft | the aluftaloft quest: its npcs, items, locs and vars | npc 31, seq 18, varbit 16, loc 13, obj 8, varp 6, spotanim 4 | aluftaloft.loc (13); aluftaloft.npc (31); aluftaloft.obj (8); aluftaloft.seq (18) |
| quests/quest_animalmagnetism | the animalmagnetism quest: its npcs, items, locs and vars | loc 21, seq 20, npc 15, obj 15, varp 3, spotanim 2, varbit 1 | animalmagnetism.loc (19); anma.loc (2); animalmagnetism.npc (14); anma.npc (1) |
| quests/quest_anothersliceofham | the anothersliceofham quest: its npcs, items, locs and vars | loc 212, seq 62, npc 48, obj 16, varbit 14, spotanim 4 | anothersliceofham.loc (210); slice_tunnel.loc (2); anothersliceofham.npc (24); slice_tunnel.npc (13) |
| quests/quest_arena | the arena quest: its npcs, items, locs and vars | npc 23, seq 14, loc 6, obj 4, varp 1 | arena.loc (6); quest_arena.npc (23); quest_arena.obj (4); arena.seq (12) |
| quests/quest_arthur | the arthur quest: its npcs, items, locs and vars | npc 13, loc 10, obj 5, seq 3, varp 1 | arthur.loc (5); quest_arthur.loc (5); quest_arthur.npc (11); beggar.npc (1) |
| quests/quest_atailoftwocats | the atailoftwocats quest: its npcs, items, locs and vars | loc 50, seq 30, npc 23, varbit 14, obj 6, varp 2 | atailoftwocats.loc (50); twocats.npc (17); atailoftwocats.npc (6); twocats.obj (6) |
| quests/quest_ball | the ball quest: its npcs, items, locs and vars | loc 11, npc 6, obj 5, varbit 1, varp 1 | ball.loc (10); witches_house.loc (1); witches_house.npc (6); quest_ball.obj (5) |
| quests/quest_barbariantraining | the barbariantraining quest: its npcs, items, locs and vars | obj 64, varbit 39, seq 23, varp 2, npc 1, spotanim 1 | barbariantraining.npc (1); barbariantraining.obj (64); barbariantraining.seq (23); barbariantraining.spotanim (1) |
| quests/quest_barcrawl | the barcrawl quest: its npcs, items, locs and vars | varbit 13, obj 1, varp 1 | quest_barcrawl.obj (1); barcrawl.varbit (13); barcrawl.varp (1) |
| quests/quest_belowicemountain | the belowicemountain quest: its npcs, items, locs and vars | npc 4, loc 2, seq 2 | belowicemountain.loc (2); belowicemountain.npc (4); belowicemountain.seq (2) |
| quests/quest_beneathcursedsands | the beneathcursedsands quest: its npcs, items, locs and vars | seq 3, npc 2 | beneathcursedsands.npc (2); beneathcursedsands.seq (3) |
| quests/quest_betweenarock | the betweenarock quest: its npcs, items, locs and vars | seq 28, npc 24, varbit 15, obj 13, loc 9, varp 1 | betweenarock.loc (9); betweenarock.npc (24); betweenarock.obj (13); betweenarock.seq (28) |
| quests/quest_biohazard | the biohazard quest: its npcs, items, locs and vars | npc 15, obj 15, loc 11, seq 4, spotanim 1 | quest_biohazard.loc (7); biohazard.loc (4); quest_biohazard.npc (14); biohazard.npc (1) |
| quests/quest_birdsandthewasps | the birdsandthewasps quest: its npcs, items, locs and vars | npc 6, seq 4 | birdsandthewasps.npc (6); birdsandthewasps.seq (4) |
| quests/quest_blackarmgang | the blackarmgang quest: its npcs, items, locs and vars | obj 10, loc 7, varp 2, npc 1 | quest_blackarmgang.loc (7); quest_blackarmgang.npc (1); quest_blackarmgang.obj (8); blackarmgang.obj (2) |
| quests/quest_blackknight | the blackknight quest: its npcs, items, locs and vars | npc 10, loc 9, seq 5, obj 3, spotanim 3, varbit 2, varp 2 | blackknight.loc (7); quest_blackknight.loc (2); quest_blackknight.npc (10); blackknight.obj (3) |
| quests/quest_bonevoyage | the bonevoyage quest: its npcs, items, locs and vars | seq 2, npc 1 | bonevoyage.npc (1); bonevoyage.seq (2) |
| quests/quest_cabinfever | the cabinfever quest: its npcs, items, locs and vars | loc 128, npc 42, varbit 27, obj 20, seq 16, spotanim 4, varp 4 | cabinfever.loc (128); cabinfever.npc (42); cabinfever.obj (20); cabinfever.seq (16) |
| quests/quest_championschallenge | the championschallenge quest: its npcs, items, locs and vars | seq 57, loc 41, npc 18, varbit 13, spotanim 9, varp 2 | quest_championschallenge.loc (41); championschallenge.npc (18); championschallenge.seq (56); quest_championschallenge.seq (1) |
| quests/quest_chompybird | the chompybird quest: its npcs, items, locs and vars | obj 34, loc 22, seq 19, npc 7, spotanim 2 | chompybird.loc (11); quest_chompybird.loc (11); quest_chompybird.npc (7); cbhat.obj (18) |
| quests/quest_clientofkourend | the clientofkourend quest: its npcs, items, locs and vars | obj 1 | clientofkourend.obj (1) |
| quests/quest_cog | the cog quest: its npcs, items, locs and vars | loc 16, obj 5, npc 3, varp 1 | quest_cog.loc (16); quest_cog.npc (3); quest_cog.obj (5); quest_cog.varp (1) |
| quests/quest_coldwar | the coldwar quest: its npcs, items, locs and vars | loc 241, seq 84, npc 34, varbit 18, obj 9, spotanim 5 | coldwar.loc (241); coldwar.npc (34); coldwar.obj (9); coldwar.seq (84) |
| quests/quest_contact | the contact quest: its npcs, items, locs and vars | loc 102, npc 41, seq 34, varbit 14, spotanim 8, obj 2, varp 1 | contact.loc (102); contact.npc (41); contact.obj (2); contact.seq (34) |
| quests/quest_cook | the cook quest: its npcs, items, locs and vars | loc 8, seq 3, varp 1 | quest_cook.loc (8); cook.seq (3); quest_cook.varp (1) |
| quests/quest_corsaircurse | the corsaircurse quest: its npcs, items, locs and vars | seq 8, spotanim 1 | corsaircurse.seq (7); quest_corsaircurse.seq (1); corsaircurse.spotanim (1) |
| quests/quest_crabquest | the crabquest quest: its npcs, items, locs and vars | npc 6, seq 3, obj 2 | crabquest.npc (6); crabquest.obj (2); crabquest.seq (3) |
| quests/quest_crest | the crest quest: its npcs, items, locs and vars | loc 13, obj 8, npc 3, varp 1 | quest_crest.loc (13); quest_crest.npc (2); crest.npc (1); quest_crest.obj (8) |
| quests/quest_currentaffairs | the currentaffairs quest: its npcs, items, locs and vars | obj 7 | currentaffairs.obj (7) |
| quests/quest_curseofarrav | the curseofarrav quest: its npcs, items, locs and vars | seq 3, npc 1 | curseofarrav.npc (1); curseofarrav.seq (3) |
| quests/quest_curseoftheemptylord | the curseoftheemptylord quest: its npcs, items, locs and vars | npc 22, obj 6, seq 2, varbit 2 | curseoftheemptylord.npc (22); curseoftheemptylord.obj (6); quest_curseoftheemptylord.seq (2); quest_curseoftheemptylord.varbit (2) |
| quests/quest_daddyshome | the daddyshome quest: its npcs, items, locs and vars | loc 3, npc 3, seq 3, varp 1 | daddyshome.loc (3); daddyshome.npc (3); quest_daddyshome.seq (2); daddyshome.seq (1) |
| quests/quest_darknessofhallowvale | the darknessofhallowvale quest: its npcs, items, locs and vars | loc 300, npc 139, seq 80, varbit 29, obj 13, spotanim 4, varp 1 | darknessofhallowvale.loc (300); darknessofhallowvale.npc (139); darknessofhallowvale.obj (13); darknessofhallowvale.seq (80) |
| quests/quest_death | the death quest: its npcs, items, locs and vars | loc 61, npc 55, seq 17, obj 13, spotanim 2, varbit 1, varp 1 | death.loc (40); quest_death.loc (21); quest_death.npc (32); death.npc (18) |
| quests/quest_deathtothedorgeshuun | the deathtothedorgeshuun quest: its npcs, items, locs and vars | seq 63, loc 59, npc 37, varbit 24, spotanim 12, obj 9, varp 1 | deathtothedorgeshuun.loc (55); dttd.loc (4); deathtothedorgeshuun.npc (23); dttd_mill.npc (14) |
| quests/quest_demon | the demon quest: its npcs, items, locs and vars | seq 30, loc 28, varbit 16, npc 9, spotanim 8, obj 3, varp 2 | quest_demon.loc (24); demon.loc (4); quest_demon.npc (9); demon.obj (3) |
| quests/quest_desertrescue | the desertrescue quest: its npcs, items, locs and vars | loc 99, varbit 44, npc 42, seq 19, obj 18, varp 3 | desertrescue.loc (80); touristtrap.loc (19); desertrescue.npc (42); desertrescue.obj (18) |
| quests/quest_deserttreasure | the deserttreasure quest: its npcs, items, locs and vars | loc 106, npc 48, seq 44, varbit 44, obj 24, varp 8, spotanim 6 | deserttreasure.loc (104); quest_deserttreasure.loc (2); deserttreasure.npc (48); deserttreasure.obj (24) |
| quests/quest_deserttreasureii | the deserttreasureii quest: its npcs, items, locs and vars | seq 9, loc 1 | deserttreasureii.loc (1); deserttreasureii.seq (9) |
| quests/quest_deviousminds | the deviousminds quest: its npcs, items, locs and vars | seq 7, npc 6, obj 5, varbit 3, spotanim 2, loc 1 | deviousminds.loc (1); deviousminds.npc (6); deviousminds.obj (5); deviousminds.seq (7) |
| quests/quest_doric | the doric quest: its npcs, items, locs and vars | npc 1, varp 1 | doric.npc (1); quest_doric.varp (1) |
| quests/quest_dragon | the dragon quest: its npcs, items, locs and vars | loc 172, seq 37, npc 20, varbit 18, obj 13, spotanim 11, varp 2 | quest_dragon.loc (160); dragon.loc (12); dragon.npc (16); quest_dragon.npc (4) |
| quests/quest_dragonslayer2 | the dragonslayer2 quest: its npcs, items, locs and vars | varp 7, seq 6, npc 2, varbit 2 | dragonslayer2.npc (2); quest_dragonslayer2.seq (6); dragonslayer2.varbit (2); dragonslayer2.varp (7) |
| quests/quest_dreammentor | the dreammentor quest: its npcs, items, locs and vars | seq 75, loc 68, npc 21, spotanim 20, varbit 19, obj 9, varp 3, inv 2 | dreammentor.inv (2); dreammentor.loc (68); dreammentor.npc (21); dreammentor.obj (9) |
| quests/quest_druid | the druid quest: its npcs, items, locs and vars | varbit 22, obj 4, varp 2, loc 1 | quest_druid.loc (1); quest_druid.obj (4); druid.varbit (22); druid.varp (1) |
| quests/quest_druidspirit | the druidspirit quest: its npcs, items, locs and vars | loc 38, obj 19, seq 15, npc 8, spotanim 8, varp 2, varbit 1 | quest_druidspirit.loc (38); quest_druidspirit.npc (8); quest_druidspirit.obj (19); druidspirit.seq (15) |
| quests/quest_drunkmonk | the drunkmonk quest: its npcs, items, locs and vars | npc 1, obj 1, varp 1 | quest_drunkmonk.npc (1); quest_drunkmonk.obj (1); quest_drunkmonk.varp (1) |
| quests/quest_eadgar | the eadgar quest: its npcs, items, locs and vars | loc 18, npc 13, obj 11, varbit 7, seq 4, varp 2, spotanim 1 | eadgar.loc (10); quest_eadgar.loc (8); quest_eadgar.npc (8); eadgar.npc (5) |
| quests/quest_eaglepeak | the eaglepeak quest: its npcs, items, locs and vars | loc 220, varbit 39, seq 32, npc 24, obj 19, spotanim 11, varp 3 | eaglepeak.loc (220); eaglepeak.npc (24); eaglepeak.obj (19); eaglepeak.seq (30) |
| quests/quest_elemental_workshop | the elemental workshop quest: its npcs, items, locs and vars | loc 85, seq 43, obj 10, varbit 10, npc 5 | elemental_workshop.loc (76); quest_elemental_workshop.loc (9); quest_elemental_workshop.npc (5); quest_elemental_workshop.obj (6) |
| quests/quest_elementalworkshopii | the elementalworkshopii quest: its npcs, items, locs and vars | loc 196, varbit 153, seq 34, obj 14, npc 9, varp 7, spotanim 4 | elementalworkshopii.loc (132); quest_elementalworkshopii.loc (64); elementalworkshopii.npc (9); elementalworkshopii.obj (14) |
| quests/quest_elena | the elena quest: its npcs, items, locs and vars | loc 26, npc 22, seq 11, obj 7, varbit 5, varp 2 | elena.loc (13); doors.loc (4); stairs.loc (4); elena.npc (19) |
| quests/quest_enakhraslament | the enakhraslament quest: its npcs, items, locs and vars | loc 204, varbit 63, obj 34, seq 33, npc 27, spotanim 9, varp 3 | enakhraslament.loc (204); enakhraslament.npc (27); enakhraslament.obj (34); enakhraslament.seq (33) |
| quests/quest_enlightenedjourney | the enlightenedjourney quest: its npcs, items, locs and vars | seq 52, loc 40, spotanim 30, varbit 22, npc 17, obj 15, varp 1 | enlightenedjourney.loc (40); enlightenedjourney.npc (17); zep_flight.obj (15); enlightenedjourney.seq (50) |
| quests/quest_entertheabyss | the entertheabyss quest: its npcs, items, locs and vars | varbit 8, npc 5, obj 3, varp 2 | entertheabyss.npc (5); entertheabyss.obj (3); entertheabyss.varbit (7); quest_entertheabyss.varbit (1) |
| quests/quest_fairytale1 | the fairytale1 quest: its npcs, items, locs and vars | varbit 34, npc 18, seq 11, loc 6, obj 6, varp 2 | fairytale1.loc (6); fairytale1.npc (18); fairytale1.obj (6); fairytale1.seq (9) |
| quests/quest_fairytale2 | the fairytale2 quest: its npcs, items, locs and vars | loc 155, npc 62, seq 49, varbit 11, obj 5, spotanim 2 | fairytale2.loc (155); fairytale2.npc (62); fairytale2.obj (5); fairytale2.seq (43) |
| quests/quest_fenkenstrain | the fenkenstrain quest: its npcs, items, locs and vars | loc 73, varbit 49, seq 25, obj 21, npc 13, varp 8 | fenkenstrain.loc (73); fenkenstrain.npc (13); fenkenstrain.obj (21); fenkenstrain.seq (20) |
| quests/quest_finaldawn | the finaldawn quest: its npcs, items, locs and vars | seq 1 | finaldawn.seq (1) |
| quests/quest_fishingcompo | the fishingcompo quest: its npcs, items, locs and vars | loc 18, obj 3, varbit 3, varp 2, seq 1 | quest_fishingcompo.loc (13); fishingcompo.loc (5); quest_fishingcompo.obj (3); quest_fishingcompo.seq (1) |
| quests/quest_fluffs | the fluffs quest: its npcs, items, locs and vars | obj 25, npc 22, seq 4, loc 3, varp 1 | quest_fluffs.loc (3); quest_fluffs.npc (22); quest_fluffs.obj (25); fluffs.seq (2) |
| quests/quest_forgettabletale | the forgettabletale quest: its npcs, items, locs and vars | varbit 76, loc 50, npc 22, obj 16, seq 11, varp 4 | forgettabletale.loc (50); forgettabletale.npc (22); forgettabletale.obj (16); forgettabletale.seq (8) |
| quests/quest_gardenofdeath | the gardenofdeath quest: its npcs, items, locs and vars | seq 1 | gardenofdeath.seq (1) |
| quests/quest_gardenoftranquility | the gardenoftranquility quest: its npcs, items, locs and vars | loc 112, obj 49, varbit 25, seq 17, npc 10, varp 3 | gardenoftranquility.loc (112); gardenoftranquility.npc (10); gardenoftranquility.obj (49); gardenoftranquility.seq (17) |
| quests/quest_generalsshadow | the generalsshadow quest: its npcs, items, locs and vars | npc 6, seq 4, loc 3, obj 2, spotanim 1, varbit 1 | quest_generalsshadow.loc (3); generalsshadow.npc (6); generalsshadow.obj (2); generalsshadow.seq (4) |
| quests/quest_ghostsahoy | the ghostsahoy quest: its npcs, items, locs and vars | loc 170, obj 27, seq 22, npc 20, varbit 15 | ghostsahoy.loc (170); ghostsahoy.npc (20); ghostsahoy.obj (27); ghostsahoy.seq (21) |
| quests/quest_giantdwarf | the giantdwarf quest: its npcs, items, locs and vars | loc 18, varbit 15, obj 14, seq 8, varp 2 | giantdwarf.loc (18); giantdwarf.obj (14); giantdwarf.seq (7); quest_giantdwarf.seq (1) |
| quests/quest_gobdip | the gobdip quest: its npcs, items, locs and vars | npc 17, obj 10, varbit 4, seq 2, loc 1, varp 1 | gobdip.loc (1); gobdip.npc (15); quest_gobdip.npc (2); quest_gobdip.obj (10) |
| quests/quest_golem | the golem quest: its npcs, items, locs and vars | loc 98, npc 10, varbit 10, obj 9, seq 3, varp 1 | golem.loc (98); golem.npc (10); golem.obj (9); golem.seq (2) |
| quests/quest_grail | the grail quest: its npcs, items, locs and vars | npc 8, obj 5, loc 1, varp 1 | quest_grail.loc (1); fisher_realm.npc (4); quest_grail.npc (3); black_knight_titan.npc (1) |
| quests/quest_grandtree | the grandtree quest: its npcs, items, locs and vars | loc 18, obj 12, npc 6, seq 2, varp 1 | quest_grandtree.loc (14); grandtree.loc (4); quest_grandtree.npc (6); quest_grandtree.obj (12) |
| quests/quest_graveyard | the graveyard quest: its npcs, items, locs and vars | seq 1 | graveyard.seq (1) |
| quests/quest_grimtales | the grimtales quest: its npcs, items, locs and vars | loc 200, seq 28, varbit 18, obj 16, npc 13, spotanim 2 | grimtales.loc (200); grimtales.npc (13); grimtales.obj (16); quest_grimtales.seq (18) |
| quests/quest_handinthesand | the handinthesand quest: its npcs, items, locs and vars | varbit 19, obj 15, npc 9, loc 8, varp 4, seq 3 | handsand.loc (7); handinthesand.loc (1); handinthesand.npc (7); handsand.npc (2) |
| quests/quest_haunted | the haunted quest: its npcs, items, locs and vars | loc 49, varbit 17, obj 9, npc 6, varp 3, seq 1 | haunted.loc (33); quest_haunted.loc (16); quest_haunted.npc (5); ernest.npc (1) |
| quests/quest_hauntedmine | the hauntedmine quest: its npcs, items, locs and vars | loc 109, seq 25, varbit 14, npc 10, obj 7, spotanim 3, varp 2 | hauntedmine.loc (107); quest_hauntedmine.loc (2); quest_hauntedmine.npc (9); hauntedmine_mine.npc (1) |
| quests/quest_hazeelcult | the hazeelcult quest: its npcs, items, locs and vars | loc 11, npc 10, obj 4, seq 1, varp 1 | quest_hazeelcult.loc (10); hazeelcult.loc (1); quest_hazeelcult.npc (10); quest_hazeelcult.obj (4) |
| quests/quest_hero | the hero quest: its npcs, items, locs and vars | loc 11, npc 7, obj 7, varbit 6, varp 2 | quest_hero.loc (10); hero.loc (1); quest_hero.npc (7); quest_hero.obj (7) |
| quests/quest_hetty | the hetty quest: its npcs, items, locs and vars | varbit 18, loc 2, varp 2, npc 1, obj 1 | hetty.loc (2); quest_hetty.npc (1); quest_hetty.obj (1); quest_hetty.varbit (18) |
| quests/quest_horror | the horror quest: its npcs, items, locs and vars | loc 70, npc 40, obj 23, varbit 15, seq 12 | horror.loc (43); quest_horror.loc (27); horror.npc (29); quest_horror.npc (11) |
| quests/quest_hunt | the hunt quest: its npcs, items, locs and vars | obj 5, varbit 5, loc 2, varp 2 | quest_hunt.loc (2); quest_hunt.obj (3); hunt.obj (2); hunt.varbit (5) |
| quests/quest_icthlarin | the icthlarin quest: its npcs, items, locs and vars | loc 70, varbit 55, npc 40, seq 26, obj 17, varp 3 | icthlarin.loc (70); icthlarin.npc (40); icthlarin.obj (17); icthlarin.seq (26) |
| quests/quest_idesofmilk | the idesofmilk quest: its npcs, items, locs and vars | npc 2, seq 2 | idesofmilk.npc (2); idesofmilk.seq (2) |
| quests/quest_ikov | the ikov quest: its npcs, items, locs and vars | loc 10, obj 10, npc 6, seq 5 | quest_ikov.loc (8); ikov.loc (2); quest_ikov.npc (6); quest_ikov.obj (10) |
| quests/quest_imp | the imp quest: its npcs, items, locs and vars | seq 14, obj 10, loc 3, spotanim 1, varp 1 | quest_imp.loc (3); quest_imp.obj (8); imp.obj (2); imp.seq (14) |
| quests/quest_inaidofthemyreque | the inaidofthemyreque quest: its npcs, items, locs and vars | npc 62, varbit 31, loc 30, seq 25, obj 14, spotanim 5, varp 4 | inaidofthemyreque.loc (29); myreque2.loc (1); inaidofthemyreque.npc (34); myreque2.npc (28) |
| quests/quest_itexam | the itexam quest: its npcs, items, locs and vars | loc 114, obj 45, npc 13, varbit 10, varp 2, seq 1 | itexam.loc (105); quest_itexam.loc (9); itexam.npc (7); quest_itexam.npc (6) |
| quests/quest_itgronigen | the itgronigen quest: its npcs, items, locs and vars | loc 182, seq 27, npc 19, varbit 15, obj 9, spotanim 2, varp 2 | itgronigen.loc (178); quest_itgronigen.loc (3); grave_of_scorpius.loc (1); quest_itgronigen.npc (17) |
| quests/quest_itwatchtower | the itwatchtower quest: its npcs, items, locs and vars | loc 108, varbit 66, npc 39, obj 27, seq 15, spotanim 4, varp 4 | quest_itwatchtower.loc (106); itwatchtower.loc (2); quest_itwatchtower.npc (39); quest_itwatchtower.obj (27) |
| quests/quest_junglepotion | the junglepotion quest: its npcs, items, locs and vars | loc 11 | quest_junglepotion.loc (10); junglepotion.loc (1) |
| quests/quest_kingdomdivided | the kingdomdivided quest: its npcs, items, locs and vars | npc 49, seq 5 | kingdomdivided.npc (49); kingdomdivided.seq (5) |
| quests/quest_kingsransom | the kingsransom quest: its npcs, items, locs and vars | loc 372, npc 45, seq 40, varbit 36, obj 5, varp 3, spotanim 1 | kingsransom.loc (372); kingsransom.npc (45); kingsransom.obj (5); kingsransom.seq (40) |
| quests/quest_landofthegoblins | the landofthegoblins quest: its npcs, items, locs and vars | loc 2, npc 1 | landofthegoblins.loc (2); landofthegoblins.npc (1) |
| quests/quest_legends | the legends quest: its npcs, items, locs and vars | loc 79, obj 34, npc 18, seq 10, spotanim 3, varp 3, varbit 2 | quest_legends.loc (71); legends.loc (4); legends_jungle.loc (4); quest_legends.npc (18) |
| quests/quest_losttribe | the losttribe quest: its npcs, items, locs and vars | loc 43, varbit 17, npc 9, obj 8, seq 4, varp 2, spotanim 1 | losttribe.loc (43); losttribe.npc (9); losttribe.obj (8); losttribe.seq (4) |
| quests/quest_lunardiplomacy | the lunardiplomacy quest: its npcs, items, locs and vars | loc 150, varbit 54, seq 30, obj 14, spotanim 8, npc 7, varp 7 | lunardiplomacy.loc (150); lunardiplomacy.npc (7); lunardiplomacy.obj (14); lunardiplomacy.seq (30) |
| quests/quest_makinghistory | the makinghistory quest: its npcs, items, locs and vars | loc 22, varbit 11, npc 8, obj 6, varp 2, seq 1 | quest_makinghistory.loc (17); makinghistory.loc (5); makinghistory.npc (8); makinghistory.obj (6) |
| quests/quest_mcannon | the mcannon quest: its npcs, items, locs and vars | loc 39, seq 22, obj 14, varbit 12, npc 4, varp 2 | mcannon.loc (21); quest_mcannon.loc (18); mcannon.npc (2); quest_mcannon.npc (2) |
| quests/quest_misc | the misc quest: its npcs, items, locs and vars | varbit 32, obj 8, varp 5, loc 1 | misc.loc (1); misc.obj (8); misc.varbit (18); quest_misc.varbit (14) |
| quests/quest_misthalinmystery | the misthalinmystery quest: its npcs, items, locs and vars | seq 8 | misthalinmystery.seq (8) |
| quests/quest_mm | the mm quest: its npcs, items, locs and vars | loc 155, npc 65, seq 41, varbit 36, obj 29, varp 5, inv 2 | mm.inv (2); quest_mm.loc (155); quest_mm.npc (65); quest_mm.obj (29) |
| quests/quest_monkeymadnessii | the monkeymadnessii quest: its npcs, items, locs and vars | loc 1 | monkeymadnessii.loc (1) |
| quests/quest_mortton | the mortton quest: its npcs, items, locs and vars | obj 25, npc 12, varp 5, loc 3, varbit 3, seq 2 | mortton.loc (3); quest_mortton.npc (12); quest_mortton.obj (25); quest_mortton.seq (2) |
| quests/quest_mountaindaughter | the mountaindaughter quest: its npcs, items, locs and vars | loc 59, npc 17, obj 17, seq 17, varbit 14 | mountaindaughter.loc (42); quest_mountaindaughter.loc (17); quest_mountaindaughter.npc (17); mountaindaughter.obj (17) |
| quests/quest_mourningsendparti | the mourningsendparti quest: its npcs, items, locs and vars | loc 38, obj 30, varbit 9, seq 4, npc 2, varp 1 | mourningsendparti.loc (38); mourningsendparti.npc (2); mourningsendparti.obj (30); mourningsendparti.seq (4) |
| quests/quest_mourningsendpartii | the mourningsendpartii quest: its npcs, items, locs and vars | loc 311, varbit 234, obj 25, varp 21, seq 15, npc 5 | mourningsendpartii.loc (229); mend2.loc (82); mend2.npc (4); mourningsendpartii.npc (1) |
| quests/quest_murder | the murder quest: its npcs, items, locs and vars | loc 46, obj 27, npc 15, seq 2, varp 2 | quest_murder.loc (35); murder.loc (11); sinclair_mansion.npc (10); quest_murder.npc (4) |
| quests/quest_myarmsbigadventure | the myarmsbigadventure quest: its npcs, items, locs and vars | seq 51, loc 45, npc 27, varbit 24, spotanim 16, obj 3, varp 3 | myarmsbigadventure.loc (45); myarmsbigadventure.npc (27); myarmsbigadventure.obj (3); myarmsbigadventure.seq (51) |
| quests/quest_olafsquest | the olafsquest quest: its npcs, items, locs and vars | loc 157, npc 17, obj 15, seq 15, varbit 13, varp 1 | olafsquest.loc (157); olafsquest.npc (17); olafsquest.obj (15); olafsquest.seq (15) |
| quests/quest_onesmallfavour | the onesmallfavour quest: its npcs, items, locs and vars | obj 44, loc 25, npc 7, varbit 6, seq 3, varp 1 | onesmallfavour.loc (25); onesmallfavour.npc (7); onesmallfavour.obj (44); onesmallfavour.seq (3) |
| quests/quest_pathofglouphrie | the pathofglouphrie quest: its npcs, items, locs and vars | seq 1 | pathofglouphrie.seq (1) |
| quests/quest_perilousmoons | the perilousmoons quest: its npcs, items, locs and vars | seq 3 | perilousmoons.seq (3) |
| quests/quest_piratestreasure | the piratestreasure quest: its npcs, items, locs and vars | loc 9 | piratestreasure.loc (9) |
| quests/quest_priest | the priest quest: its npcs, items, locs and vars | loc 9, seq 4, obj 3, npc 2, varbit 2, spotanim 1, varp 1 | priest.loc (9); quest_priest.npc (2); quest_priest.obj (2); priest.obj (1) |
| quests/quest_priestperil | the priestperil quest: its npcs, items, locs and vars | loc 55, obj 8, seq 7, npc 3, spotanim 1 | priestperil.loc (55); quest_priestperil.npc (3); priestperil.obj (8); priestperil.seq (7) |
| quests/quest_prince | the prince quest: its npcs, items, locs and vars | obj 6, npc 4, varp 1 | quest_prince.npc (4); quest_prince.obj (5); prince.obj (1); quest_prince.varp (1) |
| quests/quest_ragandboneman | the ragandboneman quest: its npcs, items, locs and vars | obj 77, varbit 15, loc 13, npc 12, varp 3 | ragandboneman.loc (13); ragandboneman.npc (12); ragandboneman.obj (77); ragandboneman.varbit (12) |
| quests/quest_ratcatchers | the ratcatchers quest: its npcs, items, locs and vars | loc 64, npc 59, varbit 40, seq 9, obj 7, varp 5, spotanim 3 | ratcatchers.loc (64); ratcatchers.npc (59); ratcatchers.obj (7); ratcatchers.seq (9) |
| quests/quest_recipefordisaster | the recipefordisaster quest: its npcs, items, locs and vars | loc 390, seq 174, npc 156, obj 101, varbit 83, spotanim 12, inv 10, varp 9 | recipefordisaster.inv (10); recipefordisaster.loc (390); recipefordisaster.npc (156); recipefordisaster.obj (101) |
| quests/quest_recruitmentdrive | the recruitmentdrive quest: its npcs, items, locs and vars | loc 110, varbit 58, obj 33, npc 10, seq 9, varp 4 | recruitmentdrive.loc (110); recruitmentdrive.npc (10); recruitmentdrive.obj (33); recruitmentdrive.seq (9) |
| quests/quest_regicide | the regicide quest: its npcs, items, locs and vars | loc 145, obj 30, seq 30, npc 27, varbit 14, varp 5, spotanim 2, inv 1 | regicide.inv (1); quest_regicide.loc (73); regicide.loc (72); quest_regicide.npc (25) |
| quests/quest_ribbitingtale | the ribbitingtale quest: its npcs, items, locs and vars | loc 2 | ribbitingtale.loc (2) |
| quests/quest_romeojuliet | the romeojuliet quest: its npcs, items, locs and vars | loc 5, obj 4, npc 3, varp 2, seq 1 | romeojuliet.loc (4); quest_romeojuliet.loc (1); romeojuliet.npc (3); quest_romeojuliet.obj (4) |
| quests/quest_routequest | the routequest quest: its npcs, items, locs and vars | loc 21, npc 16, seq 13, varbit 8, varp 2 | routequest.loc (20); quest_routequest.loc (1); quest_routequest.npc (16); routequest.seq (13) |
| quests/quest_rovingelves | the rovingelves quest: its npcs, items, locs and vars | obj 5, npc 4, loc 3, seq 2, varbit 1, varp 1 | rovingelves.loc (2); quest_rovingelves.loc (1); rovingelves.npc (4); rovingelves.obj (5) |
| quests/quest_royaltrouble | the royaltrouble quest: its npcs, items, locs and vars | loc 146, varbit 23, seq 19, obj 16, npc 14, spotanim 7, varp 6 | royaltrouble.loc (146); royaltrouble.npc (14); royaltrouble.obj (16); royaltrouble.seq (19) |
| quests/quest_ruffsituation | the ruffsituation quest: its npcs, items, locs and vars | npc 1 | ruffsituation.npc (1) |
| quests/quest_rumdeal | the rumdeal quest: its npcs, items, locs and vars | loc 86, npc 35, seq 24, varbit 13, obj 12, varp 2 | rumdeal.loc (86); rumdeal.npc (35); rumdeal.obj (12); rumdeal.seq (22) |
| quests/quest_runemysteries | the runemysteries quest: its npcs, items, locs and vars | obj 1, varp 1 | quest_runemysteries.obj (1); quest_runemysteries.varp (1) |
| quests/quest_scorpcatcher | the scorpcatcher quest: its npcs, items, locs and vars | obj 8, npc 3, loc 2, varp 1 | quest_scorpcatcher.loc (1); scorpcatcher.loc (1); quest_scorpcatcher.npc (3); quest_scorpcatcher.obj (8) |
| quests/quest_seaslug | the seaslug quest: its npcs, items, locs and vars | loc 54, seq 25, npc 11, obj 5, spotanim 4, varp 1 | seaslug.loc (48); quest_seaslug.loc (6); seaslug.npc (11); seaslug.obj (5) |
| quests/quest_shadowsofcustodia | the shadowsofcustodia quest: its npcs, items, locs and vars | seq 1 | shadowsofcustodia.seq (1) |
| quests/quest_shadowstorm | the shadowstorm quest: its npcs, items, locs and vars | npc 28, seq 16, varbit 11, loc 7, obj 7, spotanim 2, varp 1 | shadowstorm.loc (7); shadowstorm.npc (28); shadowstorm.obj (7); shadowstorm.seq (13) |
| quests/quest_sheep | the sheep quest: its npcs, items, locs and vars | loc 14, varp 1 | quest_sheep.loc (14); quest_sheep.varp (1) |
| quests/quest_sheepherder | the sheepherder quest: its npcs, items, locs and vars | npc 15, varbit 8, obj 7, varp 2, loc 1, seq 1 | quest_sheepherder.loc (1); quest_sheepherder.npc (14); sheepherder.npc (1); quest_sheepherder.obj (7) |
| quests/quest_shieldofarrav | the shieldofarrav quest: its npcs, items, locs and vars | loc 5 | quest_shieldofarrav.loc (5) |
| quests/quest_sinsofthefather | the sinsofthefather quest: its npcs, items, locs and vars | seq 7, obj 6, loc 1 | sinsofthefather.loc (1); sinsofthefather.obj (6); sinsofthefather.seq (6); quest_sinsofthefather.seq (1) |
| quests/quest_sleepinggiants | the sleepinggiants quest: its npcs, items, locs and vars | seq 3 | sleepinggiants.seq (2); quest_sleepinggiants.seq (1) |
| quests/quest_songoftheelves | the songoftheelves quest: its npcs, items, locs and vars | npc 4, obj 2 | songoftheelves.npc (4); songoftheelves.obj (2) |
| quests/quest_soulsbane | the soulsbane quest: its npcs, items, locs and vars | loc 108, seq 37, npc 33, varbit 33, spotanim 7, varp 4 | soulsbane.loc (108); soulsbane.npc (33); soulsbane.seq (35); quest_soulsbane.seq (2) |
| quests/quest_spiritsoftheelid | the spiritsoftheelid quest: its npcs, items, locs and vars | loc 64, npc 13, obj 10, seq 10, varbit 6, spotanim 1 | spiritsoftheelid.loc (64); spiritsoftheelid.npc (13); spiritsoftheelid.obj (10); spiritsoftheelid.seq (10) |
| quests/quest_squire | the squire quest: its npcs, items, locs and vars | npc 2, obj 2, varp 1 | quest_squire.npc (2); quest_squire.obj (2); quest_squire.varp (1) |
| quests/quest_swansong | the swansong quest: its npcs, items, locs and vars | loc 50, npc 29, seq 27, varbit 13, obj 5, spotanim 3 | swansong.loc (50); swansong.npc (29); swansong.obj (5); swansong.seq (27) |
| quests/quest_tasteofhope | the tasteofhope quest: its npcs, items, locs and vars | npc 2 | tasteofhope.npc (2) |
| quests/quest_tbwt | the tbwt quest: its npcs, items, locs and vars | npc 64, seq 49, obj 31, loc 22, varbit 13, varp 3, spotanim 2 | tbwt.loc (21); quest_tbwt.loc (1); quest_tbwt.npc (50); tbwt_npcs.npc (14) |
| quests/quest_tearsofguthix | the tearsofguthix quest: its npcs, items, locs and vars | seq 11, obj 5, npc 4, varbit 4, varp 1 | quest_tearsofguthix.npc (4); tearsofguthix.obj (5); tearsofguthix.seq (9); quest_tearsofguthix.seq (2) |
| quests/quest_templeoftheeye | the templeoftheeye quest: its npcs, items, locs and vars | npc 1, seq 1 | templeoftheeye.npc (1); templeoftheeye.seq (1) |
| quests/quest_theeyesofglouphrie | the theeyesofglouphrie quest: its npcs, items, locs and vars | loc 118, varbit 43, seq 39, npc 30, varp 12, obj 7, spotanim 4, inv 3 | theeyesofglouphrie.inv (3); theeyesofglouphrie.loc (117); eyeglo.loc (1); theeyesofglouphrie.npc (19) |
| quests/quest_thefeud | the thefeud quest: its npcs, items, locs and vars | obj 72, npc 52, varbit 52, loc 36, seq 26, varp 4, spotanim 2, inv 1 | thefeud.inv (1); thefeud.loc (36); thefeud.npc (52); thefeud.obj (38) |
| quests/quest_thefremennikisles | the thefremennikisles quest: its npcs, items, locs and vars | loc 50, npc 38, obj 30, seq 18, varbit 14, spotanim 3, varp 2 | thefremennikisles.loc (43); fris.loc (7); fris.npc (26); thefremennikisles.npc (12) |
| quests/quest_thegreatbrainrobbery | the thegreatbrainrobbery quest: its npcs, items, locs and vars | loc 331, seq 86, npc 81, obj 26, varbit 21, spotanim 6, varp 2 | thegreatbrainrobbery.loc (331); thegreatbrainrobbery.npc (81); thegreatbrainrobbery.obj (26); thegreatbrainrobbery.seq (80) |
| quests/quest_theslugmenace | the theslugmenace quest: its npcs, items, locs and vars | loc 224, seq 35, varbit 35, npc 34, obj 20, varp 17, spotanim 8 | theslugmenace.loc (224); theslugmenace.npc (34); theslugmenace.obj (20); theslugmenace.seq (35) |
| quests/quest_totem | the totem quest: its npcs, items, locs and vars | varbit 10, loc 4, obj 3, varp 3 | totem.loc (4); quest_totem.obj (3); totem.varbit (10); totem.varp (2) |
| quests/quest_toweroflife | the toweroflife quest: its npcs, items, locs and vars | loc 101, seq 42, varbit 40, npc 27, obj 26, spotanim 4, varp 2 | toweroflife.loc (101); toweroflife.npc (27); toweroflife.obj (26); toweroflife.seq (42) |
| quests/quest_tree | the tree quest: its npcs, items, locs and vars | npc 11, seq 11, varbit 8, loc 6, varp 2, obj 1, spotanim 1 | quest_tree.loc (5); tree.loc (1); quest_tree.npc (8); tracker_gnome.npc (3) |
| quests/quest_troll | the troll quest: its npcs, items, locs and vars | loc 63, npc 24, varbit 11, obj 3, seq 2, varp 2 | quest_troll.loc (32); troll.loc (31); quest_troll.npc (24); quest_troll.obj (3) |
| quests/quest_troll_love | the troll love quest: its npcs, items, locs and vars | seq 27, npc 11, obj 3, loc 2, spotanim 1, varp 1 | quest_troll_love.loc (1); troll_love.loc (1); quest_troll_love.npc (11); quest_troll_love.obj (3) |
| quests/quest_troubledtortugans | the troubledtortugans quest: its npcs, items, locs and vars | obj 2 | troubledtortugans.obj (2) |
| quests/quest_upass | the upass quest: its npcs, items, locs and vars | loc 145, npc 34, seq 20, obj 19, spotanim 4, varp 1 | upass.loc (134); quest_upass.loc (11); quest_upass.npc (29); upass.npc (5) |
| quests/quest_vampire | the vampire quest: its npcs, items, locs and vars | loc 15, seq 4, npc 2, obj 1, varp 1 | vampire.loc (13); quest_vampire.loc (1); quest_vampire_coffin.loc (1); quest_vampire.npc (2) |
| quests/quest_viking | the viking quest: its npcs, items, locs and vars | loc 146, obj 118, varbit 95, npc 61, seq 29, varp 5, spotanim 4 | viking.loc (146); quest_viking.npc (42); viking.npc (19); viking.obj (116) |
| quests/quest_wanted | the wanted quest: its npcs, items, locs and vars | varbit 52, npc 34, obj 20, seq 11, spotanim 2, varp 2 | wanted.npc (34); wanted.obj (20); wanted.seq (10); quest_wanted.seq (1) |
| quests/quest_waterfall | the waterfall quest: its npcs, items, locs and vars | loc 29, npc 4, obj 4, seq 4, spotanim 1 | waterfall.loc (24); quest_waterfall.loc (5); waterfall.npc (4); waterfall.obj (4) |
| quests/quest_whatliesbelow | the whatliesbelow quest: its npcs, items, locs and vars | loc 47, npc 19, obj 14, seq 13, varbit 8, spotanim 4, varp 1 | whatliesbelow.loc (47); whatliesbelow.npc (19); whatliesbelow.obj (14); whatliesbelow.seq (13) |
| quests/quest_whileguthixsleeps | the whileguthixsleeps quest: its npcs, items, locs and vars | npc 6, loc 2, seq 2 | whileguthixsleeps.loc (2); wgs.npc (6); whileguthixsleeps.seq (2) |
| quests/quest_xmarksthespot | the xmarksthespot quest: its npcs, items, locs and vars | seq 1 | xmarksthespot.seq (1) |
| quests/quest_zanaris | the zanaris quest: its npcs, items, locs and vars | npc 14, loc 2, obj 1, varp 1 | zanaris.loc (2); quest_zanaris.npc (14); quest_zanaris.obj (1); quest_zanaris.varp (1) |
| quests/quest_zogreflesheaters | the zogreflesheaters quest: its npcs, items, locs and vars | loc 51, varbit 30, npc 23, obj 15, seq 9, varp 4 | zogreflesheaters.loc (51); zogreflesheaters.npc (23); zogreflesheaters.obj (15); zogreflesheaters.seq (9) |
| quests/quest_zombiequeen | the zombiequeen quest: its npcs, items, locs and vars | loc 31, obj 18, npc 15, varbit 11, varp 2, seq 1 | quest_zombiequeen.loc (29); zombiequeen.loc (2); zombiequeen.npc (10); quest_zombiequeen.npc (5) |
| sailing | sailing: shared records of that system | loc 20, seq 6, obj 1, spotanim 1 | sailing.loc (19); sailing_boats.loc (1); port_tasks.obj (1); sailing.seq (5) |
| seasonal | seasonal: shared records of that system | loc 151, obj 122, seq 53, varbit 32, spotanim 20, varp 6, npc 3 | seasonal.loc (147); birthday.loc (4); seasonal.npc (3); christmas_2005.obj (61) |
| shop | shop: shared records of that system | varp 1 | shop.varp (1) |
| shop/al_kharid | al kharid: shared records of that system | inv 5 | al_kharid_general_store.inv (1); alis_discount_wares__1.inv (1); fadli.inv (1) |
| shop/ape_atoll | ape atoll: shared records of that system | inv 1 | ifabas_general_store.inv (1) |
| shop/around_the_rogues_castle | around the rogues castle: shared records of that system | inv 1 | edwards_wilderness_cape_shop.inv (1) |
| shop/bandit_camp | bandit camp: shared records of that system | inv 1, npc 1 | neils_wilderness_cape_shop.inv (1); bandit_camp.npc (1) |
| shop/barbarian_village | barbarian village: shared records of that system | inv 1 | helmet_shop.inv (1) |
| shop/blast_furnace_in_keldagrim | blast furnace in keldagrim: shared records of that system | inv 2, npc 2 | armour_store.inv (1); ore_seller.inv (1); blast_furnace_in_keldagrim.npc (2) |
| shop/burgh_de_rott | burgh de rott: shared records of that system | inv 1 | aurels_supplies.inv (1) |
| shop/burthorpe | burthorpe: shared records of that system | inv 1 | burthorpe_supplies.inv (1) |
| shop/canifis | canifis: shared records of that system | inv 3 | barkers_haberdashery.inv (1); general_store_canifis__1.inv (1); rufus_meat_emporium.inv (1) |
| shop/catherby | catherby: shared records of that system | inv 1 | arheins_general_goods.inv (1) |
| shop/chaos_temple | chaos temple: shared records of that system | inv 1, npc 1 | simons_wilderness_cape_shop.inv (1); chaos_temple.npc (1) |
| shop/dorgesh_kaan | dorgesh kaan: shared records of that system | inv 3 | dorgesh_kaan_general_supplies.inv (1); miltogs_lamps.inv (1); reldaks_leather_armour.inv (1) |
| shop/draynor_village | draynor village: shared records of that system | loc 1 | draynor_village.loc (1) |
| shop/dwarven_mine | dwarven mine: shared records of that system | inv 1 | dwarven_shopping_store.inv (1) |
| shop/east_ardougne | east ardougne: shared records of that system | inv 3 | aemads_adventuring_supplies__1.inv (1); ardougne_bakers_stall__1.inv (1); zeneshas_plate_mail_body_shop.inv (1) |
| shop/east_of_dark_warriors_fortress | east of dark warriors fortress: shared records of that system | inv 1, npc 1 | sams_wilderness_cape_shop.inv (1); east_of_dark_warriors_fortress.npc (1) |
| shop/east_of_wilderness_agility_course | east of wilderness agility course: shared records of that system | inv 1, npc 1 | darrens_wilderness_cape_shop.inv (1); east_of_wilderness_agility_course.npc (1) |
| shop/edgeville | edgeville: shared records of that system | inv 2 | edgeville_general_store.inv (1); richards_wilderness_cape_shop.inv (1) |
| shop/falador | falador: shared records of that system | inv 9 | falador.inv (5); cassies_shield_shop.inv (1); falador_general_store.inv (1) |
| shop/falador_park | falador park: shared records of that system | inv 2 | initiate_temple_knight_armoury.inv (1); proselyte_temple_knight_armoury.inv (1) |
| shop/forgotten_cemetery | forgotten cemetery: shared records of that system | inv 1, npc 1 | ians_wilderness_cape_shop.inv (1); forgotten_cemetery.npc (1) |
| shop/grand_tree | grand tree: shared records of that system | inv 4 | fine_fashions.inv (1); funchs_fine_groceries.inv (1); giannes_restaurant.inv (1) |
| shop/graveyard_of_shadows_bone_yard | graveyard of shadows bone yard: shared records of that system | inv 1, npc 1 | larrys_wilderness_cape_shop.inv (1); graveyard_of_shadows_bone_yard.npc (1) |
| shop/gutanoth | gutanoth: shared records of that system | inv 1 | dals_general_ogre_supplies.inv (1) |
| shop/hunter_guild | hunter guild: shared records of that system | inv 2, npc 1 | hunter_guild.inv (1); leons_prototype_crossbow.inv (1); hunter_guild.npc (1) |
| shop/jatizso | jatizso: shared records of that system | inv 6 | armour_shop_jatizso.inv (1); contraband_yak_produce.inv (1); flosis_fishmongers.inv (1) |
| shop/jiggig | jiggig: shared records of that system | inv 1 | uglugs_stuffsies.inv (1) |
| shop/karamja | karamja: shared records of that system | inv 1 | jiminuas_jungle_store__1.inv (1) |
| shop/keldagrim | keldagrim: shared records of that system | inv 4 | carefree_crafting_stall.inv (1); green_gemstone_gems.inv (1); gunsliks_assorted_items.inv (1) |
| shop/keldagrim_palace | keldagrim palace: shared records of that system | inv 2 | keldagrims_best_bread.inv (1); vermundis_clothes_stall.inv (1) |
| shop/lava_dragon_isle | lava dragon isle: shared records of that system | inv 1, npc 1 | williams_wilderness_cape_shop.inv (1); lava_dragon_isle.npc (1) |
| shop/lighthouse | lighthouse: shared records of that system | inv 1 | the_lighthouse_store.inv (1) |
| shop/lletya | lletya: shared records of that system | inv 3, npc 3 | lletya.inv (1); lletya_food_store.inv (1); lletya_general_store.inv (1); lletya.npc (3) |
| shop/lumbridge | lumbridge: shared records of that system | inv 1 | lumbridge_general_store.inv (1) |
| shop/lunar_isle | lunar isle: shared records of that system | inv 2 | moon_clan_fine_clothes.inv (1); moon_clan_general_store.inv (1) |
| shop/meiyerditch | meiyerditch: shared records of that system | inv 1 | trader_svens_black_market_goods.inv (1) |
| shop/misc | misc: shared records of that system | inv 7 | misc.inv (5); blurberry_bar.inv (1); scavvo.inv (1) |
| shop/miscellania | miscellania: shared records of that system | inv 1 | greengrocer_of_miscellania.inv (1) |
| shop/miscellania_and_etceteria_dungeon | miscellania and etceteria dungeon: shared records of that system | npc 4, inv 1, loc 1 | miscellanian_general_store.inv (1); miscellania_and_etceteria_dungeon.loc (1); miscellania_and_etceteria_dungeon.npc (4) |
| shop/mor_ul_rek | mor ul rek: shared records of that system | npc 1 | mor_ul_rek.npc (1) |
| shop/mortton | mortton: shared records of that system | inv 1 | razmire_general_store.inv (1) |
| shop/musa_point_karamja | musa point karamja: shared records of that system | inv 1 | karamja_general_store__1.inv (1) |
| shop/nardah | nardah: shared records of that system | inv 6, npc 3, seq 1 | nardah.inv (5); nardah_general_store.inv (1); nardah.npc (3); nardah.seq (1) |
| shop/neitiznot | neitiznot: shared records of that system | inv 1, npc 1 | neitiznot_supplies.inv (1); neitiznot.npc (1) |
| shop/of_champions_guild | of champions guild: shared records of that system | inv 1 | valaines_shop_of_champions.inv (1) |
| shop/of_legends_guild | of legends guild: shared records of that system | inv 1 | legends_guild_general_store.inv (1) |
| shop/pollnivneach | pollnivneach: shared records of that system | inv 1 | pollnivneach_general_store.inv (1) |
| shop/port_khazard | port khazard: shared records of that system | inv 1 | khazard_general_store.inv (1) |
| shop/port_phasmatys | port phasmatys: shared records of that system | inv 2, npc 1 | port_phasmatys.inv (1); port_phasmatys_general_store.inv (1); port_phasmatys.npc (1) |
| shop/port_phasmatys_docks | port phasmatys docks: shared records of that system | inv 1 | ak_haranus_exotic_shop.inv (1) |
| shop/ranging_guild | ranging guild: shared records of that system | inv 3 | aarons_archery_appendages__1.inv (1); aarons_archery_appendages__2.inv (1); aarons_archery_appendages__3.inv (1) |
| shop/rellekka | rellekka: shared records of that system | inv 1 | sigmund_the_merchant_shop.inv (1) |
| shop/rimmington | rimmington: shared records of that system | inv 1 | rimmington_general_store.inv (1) |
| shop/rogues_den | rogues den: shared records of that system | inv 3 | martin_thwaits_lost_and_found__1.inv (1); martin_thwaits_lost_and_found__2.inv (1); martin_thwaits_lost_and_found__3.inv (1) |
| shop/sawmill | sawmill: shared records of that system | inv 1 | construction_supplies.inv (1) |
| shop/shilo_village | shilo village: shared records of that system | inv 1 | oblis_general_store__1.inv (1) |
| shop/sophanem | sophanem: shared records of that system | inv 1 | the_spice_is_right.inv (1) |
| shop/south_of_baxtorian_falls | south of baxtorian falls: shared records of that system | inv 1 | rasolo_the_wandering_merchant.inv (1) |
| shop/south_of_lava_maze | south of lava maze: shared records of that system | inv 1, npc 1 | edmonds_wilderness_cape_shop.inv (1); south_of_lava_maze.npc (1) |
| shop/tai_bwo_wannai | tai bwo wannai: shared records of that system | inv 3 | tai_bwo_wannai.inv (2); tamayus_spear_stall__1.inv (1) |
| shop/tree_gnome_village | tree gnome village: shared records of that system | inv 1 | bolkoys_village_shop.inv (1) |
| shop/tyras_camp | tyras camp: shared records of that system | inv 1 | quartermasters_stores.inv (1) |
| shop/varrock | varrock: shared records of that system | inv 3, loc 1 | horviks_armour_shop.inv (1); pelters_veg_stall.inv (1); varrock_general_store.inv (1); varrock.loc (1) |
| shop/void_knights_outpost | void knights outpost: shared records of that system | inv 2 | void_knight_archery_store.inv (1); void_knight_general_store.inv (1) |
| shop/west_ardougne | west ardougne: shared records of that system | inv 1 | west_ardougne_general_store.inv (1) |
| shop/wilderness_bandit_camp | wilderness bandit camp: shared records of that system | inv 1 | bandit_duty_free.inv (1) |
| shop/yanille | yanille: shared records of that system | npc 1 | yanille.npc (1) |
| shop/zanaris | zanaris: shared records of that system | inv 1 | zanaris_general_store.inv (1) |
| skill_agility | the agility skill: its tools, products, resources, training locs | loc 289, seq 73, obj 11, varbit 11, npc 8, varp 2, spotanim 1 | agility.loc (214); maplink_agility.loc (64); agility_pyramid.loc (6); agility.npc (8) |
| skill_combat | the combat skill: its tools, products, resources, training locs | obj 1870, seq 255, spotanim 198, varbit 35, varp 13, npc 2, loc 1 | combat.loc (1); magic/undead.npc (2); equipment.obj (894); bas/attack_anims_modern.obj (259) |
| skill_construction | the construction skill: its tools, products, resources, training locs | loc 952, obj 881, seq 204, npc 113, varbit 71, spotanim 14, varp 13, inv 1 | construction.inv (1); construction.loc (952); construction.npc (90); poh_guards.npc (20) |
| skill_cooking | the cooking skill: its tools, products, resources, training locs | obj 779, loc 61, seq 6, spotanim 5, npc 1 | cooking.loc (24); brewing.loc (21); cooking_sources.loc (14); cooking.npc (1) |
| skill_crafting | the crafting skill: its tools, products, resources, training locs | obj 361, seq 22, loc 19, npc 3, spotanim 3, inv 1 | crafting.inv (1); crafting.loc (6); tanning.loc (5); spinning/spinning_wheels.loc (4) |
| skill_farming | the farming skill: its tools, products, resources, training locs | loc 1218, obj 656, varbit 63, npc 33, seq 32, varp 19, spotanim 6 | farming_crop.loc (996); farming.loc (196); compost_bin.loc (26); farming.npc (33) |
| skill_firemaking | the firemaking skill: its tools, products, resources, training locs | obj 13, loc 1, npc 1, seq 1, spotanim 1 | firemaking.loc (1); firemaking.npc (1); firemaking.obj (13); firemaking.seq (1) |
| skill_fishing | the fishing skill: its tools, products, resources, training locs | obj 135, npc 71, loc 12, seq 12 | fishing.loc (12); fishing.npc (70); fishing_guild.npc (1); fishing.obj (135) |
| skill_fletching | the fletching skill: its tools, products, resources, training locs | obj 208, seq 29 | fletching.obj (97); crossbow/crossbow.obj (49); stringing/bows.obj (24); fletching.seq (19) |
| skill_herblore | the herblore skill: its tools, products, resources, training locs | obj 515, loc 65, seq 4, varbit 2, spotanim 1 | brewing/brew.loc (38); herblore.loc (27); decanting/decant_potion.obj (324); herblore.obj (85) |
| skill_hunter | the hunter skill: its tools, products, resources, training locs | loc 571, obj 127, seq 116, varbit 101, npc 71, spotanim 41, varp 3 | hunter.loc (484); moss_lizard.loc (87); hunter.npc (49); quetzal_transport.npc (21) |
| skill_magic | the magic skill: its tools, products, resources, training locs | obj 102, seq 56, spotanim 41, varbit 11, loc 5, varp 4 | magic.loc (5); enchanted_jewelry.obj (58); magic.obj (17); runes.obj (13) |
| skill_mining | the mining skill: its tools, products, resources, training locs | loc 434, obj 35, seq 6, npc 2 | rocks.loc (295); mining.loc (139); mining.npc (1); mining_guild.npc (1) |
| skill_prayer | the prayer skill: its tools, products, resources, training locs | obj 41, loc 22, varp 17, seq 8, spotanim 3, varbit 1 | prayer.loc (17); altars.loc (4); ectofuntus.loc (1); bones.obj (25) |
| skill_runecraft | the runecraft skill: its tools, products, resources, training locs | loc 129, obj 71, varbit 21, seq 10, varp 6, npc 3, spotanim 3 | runecraft.loc (129); skill_runecraft.npc (3); runecraft.obj (64); runecraft_pouch.obj (7) |
| skill_slayer | the slayer skill: its tools, products, resources, training locs | seq 81, npc 71, obj 69, varp 8, spotanim 6, varbit 6 | slayer.npc (71); slayer.obj (69); slayer.seq (81); slayer.spotanim (6) |
| skill_smithing | the smithing skill: its tools, products, resources, training locs | obj 24, loc 19, inv 3, seq 3, varp 1 | smithing.inv (3); smithing.loc (9); smithing_sources.loc (7); smelting/smelting.loc (2) |
| skill_thieving | the thieving skill: its tools, products, resources, training locs | loc 24, obj 20, npc 18, seq 13, spotanim 2 | thieving.loc (24); thieving.npc (18); thieving.obj (20); thieving.seq (13) |
| skill_woodcutting | the woodcutting skill: its tools, products, resources, training locs | loc 142, seq 23, obj 16, npc 1 | woodcutting.loc (73); trees.loc (46); tree_strumps.loc (23); woodcutting.npc (1) |
| transport_charter | transport charter: shared records of that system | npc 7, inv 1 | trader_stan_shop.inv (1); trader_stan.npc (4); transport_charter.npc (3) |
| transport_fairyrings | transport fairyrings: shared records of that system | loc 109 | transport_fairyrings.loc (109) |
| transport_glider | transport glider: shared records of that system | loc 3 | glider.loc (2); transport_glider.loc (1) |
| transport_ship | transport ship: shared records of that system | loc 47, seq 8, npc 1 | transport_ship.loc (47); transport_ship.npc (1); transport_ship.seq (8) |
| tutorial | tutorial: shared records of that system | loc 18, npc 14, obj 8, varp 2, varbit 1 | tutorial.loc (18); tutorial.npc (14); tutorial.obj (8); tutorial.varbit (1) |

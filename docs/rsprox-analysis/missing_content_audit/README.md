# Missing-content audit from RSProx (2026-11-28)

> **Layout note (2026-12-15).** Parts of this page predate the current content layout: every
> record is now authored whole in one home under `scripts/<area or feature>/<rev>/`,
> named by `pack/<world>/<type>.packsources` (docs/PACK_REVCONFIG.md, "The content layout as it is").
> Where it names a `configs/<rev>/all.<type>` export, a `*.generated.<type>` layer or a tracked
> `_unpack`, read the record in its home; a server-only param is a `server_param=` line.

Started from two owner reports the same day: the Wilderness skeletons by the
Mage of Zamorak never attacked, and the Ferox Enclave barriers did nothing.
Both were "obviously missing": a recording showed it and our tree had nothing.
This audit runs the same question over every cached transcript (1,191 sessions
in `~/.rsprox-index-cache/home-default/.rsprox/binary/archive`).

## How each table was made

| file | command | what a row means |
|---|---|---|
| `recorded_ops_unbound.tsv` | `tools/rsprox/op_coverage.py recorded` | a loc/npc op some recorder pressed that has NO trigger in our tree (exact, category, parent/child or `_`). Columns: sessions, clicks, kind, op, record, parent, label. 1,497 rows of 8,621. |
| `cache_ops_unbound.tsv` | `op_coverage.py static Bank Deposit Trade Use Climb... Search ...` | every loc/npc offering one of those labels, placed in the world (maps + .spawn), with no trigger. |
| `aggression_world_npcs.tsv` | `tools/rsprox/rsprox_aggro_attacks.py` + join | an npc type that turned to the recorder with no op on it in the last 50 ticks and landed a hit within 8 ticks, while ours has no `huntmode=aggressive*` + `huntrange`, and no `.rs2` names it. 163 types. |
| `aggression_scripted_npcs.tsv` | same | same evidence, but a script names the type (raids, Colosseum, Pest Control, bosses): usually targets chosen in script, so read before changing. 200 types. |
| `recorded_npcs_unplaced.tsv` | `tools/rsprox/rsprox_npc_types.py` over all sessions, filtered | a type added on the ordinary map (x < 6400, z < 12800) that our content neither spawns nor scripts (GENERATED/NONE), with what our `.spawn` files place within 6 tiles of its first recorded tile. Pets, transmogs, thralls, randoms, Leagues/DMM and boss-mechanic npcs filtered out. 2,383 rows, 1,590 with nothing of ours nearby. |

The engine's only fallback for an unbound npc op is a generic greeting
(`TORIRSSERVER_FALLBACK_OPNPC`); an unbound loc op gets "Nothing interesting
happens." So an unbound row is a real gap, not an engine default.

Caveats: seasonal sessions (Leagues, Grid Master) are included; a "bound"
trigger may still decline; a type in `recorded_npcs_unplaced.tsv` with ours
nearby is often a newer variant of a type we place on that tile (a revision
rename), which is a smaller defect than a missing spawn.

## Findings, most obvious first

1. **Deposit boxes.** `interface_bank/osrs243/bank_deposit.rs2` binds only
   `bank_deposit_box`. Every other record in the same category 276
   "Bank Deposit Box" does nothing: `bank_deposit_box_2` (28 placed; 8 sessions
   pressed it), `kr_bank_deposit_box` (Keldagrim, 62 recorded clicks),
   `sarim_deposit_box`, `corscurs_bank_deposit_box`, `tzhaar_deposit_box`,
   `storage_postbox01_talkasti01`.
2. **Bank chests.** 24 records in category 237 have no binding, among them
   `fairy_chest_bank` (Zanaris, 7 placed, 19 sessions), `wcguild_bankchest`
   (4), `lovakengj_bank_chest_orange` (5), `fris_bank_chest_open` (8),
   `tzhaar_bank_chest`, `soul_wars_bankchest`, `barbassault_bank_chest`,
   `champions_bankchest`, `gotr_bankchest`, `tempoross_lobby_bank_chest`,
   `colosseum_bank`, `chest_alchemist01_open01` (19 sessions, 238 clicks),
   `mm_desk_bankchest`, `brimstone_bankchest`, `bh_bankchest`,
   `fossil_volcano_bank_chest`, `diary_guild_bankchest`. Banker npc
   `tfa_lobby_banker` (6 sessions) too.
3. **"Search" on crates and boxes.** 829 searchable loc types (6,272 placed)
   have no binding. Jagex answers "You search the crate but find nothing."
   (13 of 13 recorded searches of `sarim_crate*`/`crate`); ours says "Nothing
   interesting happens."
4. **Shops.** 144 npc types offer Trade with nothing bound. 43 are Varlamore
   (`fortis_shop_*`, `cam_torum_shop_*`, `aldarin_*`, `auburn_*`,
   `sunset_coast_*`, `kastori_*`, `tal_teklan_*`), plus `tzhaar_merchant_*`,
   `prif_citizen_amrod`, `islwyn_prif`, `prif_sawmill_operator`,
   `stonecutter_stonemason`, `lumbridge_blacksmith`.
5. **Aggressive world monsters that never hunt** (`aggression_world_npcs.tsv`):
   Barrows crypt skeletons (`barrows_skeleton_armed/unarmed`, 5/4 sessions),
   the rural zombies by Ferox (`zombie2_rural1/2`, spawned 4/5 times at
   3152..3173,3669..3685), the deeper dagannoths at 1812,4407,2
   (`dungeon_dagganoth_lighter/mainroom_deeper`, spawned 19/27), the Kourend
   Catacombs cyclops (`kourend_cyclops1`), the Wilderness bears and poison spiders
   (`wbr_*`), Greater Nechryael (`wild_cave_nechryael`), nagua, jaguars,
   tar monsters, the Wilderness Agility pit skeletons.
6. **Recorded world npcs we never place** (`recorded_npcs_unplaced.tsv`):
   Varlamore's wildlife almost entirely (buffalo 1,313 adds, jerboa, jaguars,
   skinks, capybara, parrots, toucans, monkeys, harpy eagles, porcupine,
   squirrels), the Wilderness Slayer Cave's Greater Nechryael (4,299 adds at
   3342,10103), Scurrius's patrolling rats, the armoured zombies, the
   Wilderness Agility pit skeletons (`wildy_agility_skeleton_1..5`), seagulls
   and crabs, the Ferox outside guards (`bh_guard_outside`).
7. **Pickpocketing.** 148 npc types with Pickpocket unbound: 49 Prifddinas elf
   citizens (`prif_citizen_*`), Varlamore wealthy citizens (`_a`, `_b`, `_d`).
8. **Mining.** 119 rock types unbound: `dwarf_gold_mine*` gold veins (155
   placed), `lovakite_rock1/2` (81), `nickelrock1`, `rubiumrock1`,
   `varlamore_mining_rock*`, `camdozaalrock2`, `crimson_lovakite2`.
9. **Shortcuts and passages pressed in recordings:**
   `prif_crystal_staircase_k` Climb up (5 sessions), `burgh_agility_shortcut_fence`,
   `dungeonkit_imcando02_door01_2x1`, `tzhaar_city_passthrough`,
   `zalcano_barrier`, `prif_slayer_dungeon_entrance`, the Soul Wars barriers,
   Sailing gangplanks.

Whole activities that show up as clusters (Mastering Mixology `mm_lab_*`,
Sailing, Varlamore thieving houses, Araxxor) are ports, not single gaps.

## Fixed 2026-11-28 (same day)

Recorded ops with no binding: 1,497 -> 1,355 of 8,621 (`recorded_ops_unbound_after.tsv`);
142 recorded ops newly answered. Checked by `test/wilderness/missing_content_smoke.lua`
(10/10) and `test/wilderness/ferox_barrier_and_skeletons.lua` (9/9) on a private pack.

| item | what changed | tool / file |
|---|---|---|
| 1, 2 bank chests + deposit boxes | 67 bindings: every "Bank chest" Use/Collect and every deposit box/chest/pot no script bound; bankers by name (10 npcs) | `tools/bank_import.py --chests` -> `interface_bank/osrs243/bank_chests.rs2`; `bankers.rs2` |
| 3 Search | 300 locs: the record's own recorded line, else its name family's recorded line (crates, boxes, drawers, wardrobes, chests, skeletons, bookcases) | `tools/search_import.py` -> `general_use/osrs243/search_generated.rs2` |
| 6 unplaced world npcs | 1,485 spawns over 466 types rebuilt from 777,186 recorded npc lives (Varlamore, Cam Torum, Aldarin, Port Roberts, Barrows crypt, Wilderness caves, Ferox guards ...) | `tools/rsprox/rsprox_spawns.py` -> the map square files, `areas/world/osrs243/m<X>_<Z>.spawn` (rows marked `// RSProx: N session(s)`; one file of their own until 2027-01-02) |
| 4 shops | 46 more shops generated (spawned owners now; inv bindings verified from recorded `shop_main_init`); 5 skipped for wiki stock lines without a restock rate | `tools/gen_shop_scripts.py` (+ restock gate), `wiki/shop_owners.csv`, `wiki/shop_inv_map.tsv` |
| 5 aggression | 40 npcs: wiki Aggressive = Yes or recorded unprovoked attacks, no hand-stated huntmode, no own AI | `tools/gen_npc_aggression.py` -> `npc/configs/npc_aggression.generated.npc` |
| engine | Wilderness waives the "too strong" (2x level) hunt check, as the reference does | `src/torirsserver/torirs_server_combat.c` |
| 7 pickpocketing | 9 new kinds (Prifddinas + Lletya elves, vyres, cave goblins, TzHaar-Hur, wealthy citizens, Bandit Camp bandits, pirates, Fremennik citizens behind the Trials) + Martin; `loot_total` / `preroll` columns | `skill_thieving/osrs243/pickpocking/*`, `pickpocket.rs2`, `thieving.rs2` |
| 8 mining | lovakite, the dwarven gold veins, the GIM iron rock | `skill_mining/osrs243/mine.dbrow`, `rocks.loc` |
| 9 shortcuts | Burgh de Rott fence, Cam Torum's tiny Imcando door, Iorwerth Dungeon entrance, each from its recording | `general/osrs243/rsprox_shortcuts.rs2` |
| reports | the Ferox barriers, the Mage of Zamorak skeletons | `areas/area_wilderness/osrs243/ferox_barrier.rs2`, `undead.npc` |

## Still open

- Search: 529 locs whose recorded answer is a find, a dialogue or a quest step (`search_left_for_content.tsv`).
- Shops: 70 owners still unspawned (seen in <2 sessions or in a filtered family), 34 inv bindings unverified, 18 with unreviewed wiki stock, 11 without restock rates, 206 token/reward shops (not coin-priced).
- Aggression: Greater Nechryael, Abyssal demon, Nechryael, Chilled jelly attacked recorders, but the wiki says "No"; kept per the wiki. Armoured zombies, feral vampyres, 3 of the Agility pit skeletons: not spawned (too few sessions).
- Pickpocketing: priests, salvagers, Emissaries Ascended (quest/Sailing); the wealthy citizens' urchin distraction and easy clue; coin pouches.
- Mining: nickel, rubium (Sailing), sunstone (momentum), calcified rocks (timer depletion + two outputs), salts/basalt, Daeyalt, barronite, volcanic sulphur, infernal shale. Each has a mechanic beyond one-ore-then-deplete.
- New spawns use the generated base stats (cache levels); `gen_npc_stats.py` skips any npc with an authored or base block, and a full rewrite of `combat_stats.generated.npc` would also apply pending drift (1,278 -> 1,257 blocks at HEAD).
- Whole activities (Mastering Mixology, Sailing, Varlamore thieving houses, Araxxor, minigame barriers) and the long tail of Talk-to dialogues (338 types).

# Reconcile review

662 overrides over 10,296 answers; no `home -> stay`, 51 `stay -> home` (each marked in `why`).

## P0 (LostCity, owner's rule)
- 538 answers have a single LostCity counterpart by internal name: 469 already agreed, 36 changed (11 were `stay`; 11 quest->area, e.g. 4 Watchtower gnomes to Yanille, Romeo to Varrock; Kharid/Canifis bankers to `interface_bank`).
- Exceptions: (a) LostCity aspect folder (`shop/<town>`) 33, handled by P4 (10 npcs to the town area); (b) display-name-only match 500 (weak: 106 agree, 394 differ, none corroborated by placement) plus ambiguous several-folder matches 273; (c) no equivalent folder 0.
- Judgement: `gnomeballer`->`area_gnome` and `horror_rockcrab`->`quest_viking` follow LostCity literally and split their families; `traiborn`->`areas/draynor` looks odd.

## Data-decided rulings
- `myq6_*` all to `quest_bloodmoonrises` (212 move; dbrow names it).
- `my2arm_*` to `quest_makingfriendswithmyarm` (36 move; scripts live in that quest's folder).
- `dogq_*` and dog breeds to `quest_ruffsituation` (47; dbrow). `quest_crab` renamed `quest_crabquest` (dbrow).
- `raeun_*` and `graveyard_*` to `quest_graveyard` (16 `stay` move; models and music dbrow).
- `100_`/`100guide_` to Recipe for Disaster (15 `stay`). `trr_*` to `quest_redreef` (16). `mourner_slave/hideout`, `mourning_arianwyn` to Mourning's End II (9).
- Varlamore numbering: `vmq1`=Children of the Sun and `vmq2`=Twilight's Promise are data; `vmq4`=Final Dawn is majority (169/170); `vmq3`=Heart of Darkness is inferred (35/41), though a dbrow also ties `vmq3_servius_palace` to Final Dawn. Myreque: `myq4`=Taste of Hope and `myq5`=Sins of the Father are data; `myq3`=Darkness of Hallowvale is inferred. `myq5_veliaf_burgh_hideout` is referenced by Darkness of Hallowvale but stays with myq5.
- Folder fixes: `quest_impetuousimpulses` is Puro-Puro (scripts), moved to `minigame_puropuro`; `areas/karamja` to `area_karamja`; `trail` kept over `minigames/game_trail` (11 move; owner may prefer LostCity's name); `boss_skotizo` into `minigame_skotizo`.

## Majority rulings
`slepe_*` to the area (18), `cam_torum_*` to `area_cam_torum` (21), `hosidius_*` (12), `mm2_*` into the quest (8, including demon gorillas and Ape Atoll residents, against P2), `raids_vial_*` to CoX, P3 `poh_*` (112 lines, 89 folder moves), P4 item/door fixes, P6 file fixes (20).

## Knowledge only (owner please look)
1. `br_*` loadout items and staff to `area_last_man_standing` (8).
2. `wild_doubledoor_open_l` to `area_wilderness` (1; no area evidence, its twin is in `doors`).
Also thin: `shop/dwarven_mine` shopkeeper to `area_dwarven_mines`; `sailing_transport_tyras_guard` to charter.

## Not settled
- `kourend_*`, `port_*`, `fossil_*`, `wild_*`/`wildy_*`, `varlamore_*`, `fai_*`, `zeah_*`, `deadman_nigel_regular` kept: their sub-stems are different content (recorded as no-change rulings).
- `vmq4_janus_house_front_door_right` and `swan_opendoor_r` moved out of `doors` but their open/closed twins are already in `doors`.
- `tt_pearl_cutscene_sailor`, `ent_trunk_dummy_for_loottracker` stay.
- `mm`/`mm_lab_*` (Mastering Mixology) kept apart from Monkey Madness.

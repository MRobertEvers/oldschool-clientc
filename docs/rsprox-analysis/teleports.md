# Teleport landings from RSProx (2026-12-03)

Every player teleport in 1,450 cached transcripts (the 1,245 already cached plus
the 77 sessions with a Lunar, Ancient or Arceuus teleport and 4 more with a rare
teleport item) was paired with the click that caused it:
`tools/rsprox/teleports/teleport_landings_scan.py` (28,800 teleports), then
grouped per spell op (`teleport_landings_spells.py`) and per item and option
(`teleport_landings_items.py`).

**How a tile is fitted.** A cast lands inside a 5x5 (radius 2) around the
spell's tile; a tablet or scroll inside a 3x3 (radius 1). The fitted tile is the
one whose box holds every recorded landing; where two tiles do, the box's middle,
rounded up. A destination with one landing is that landing (its centre is
uncertain by the radius).

## Spellbook teleports (`skill_magic/configs/magic_spells.dbrow`)

| spell | recorded (landings / sessions) | box | tile | was |
|---|---|---|---|---|
| Varrock op1, op3 | 181 casts | 3211..3215, 3422..3426 | 3213,3424 | same |
| Varrock **op2** (Grand Exchange) | 312 / 172 | 3161..3165, 3476..3480 | 3163,3478 | cast Varrock |
| Lumbridge | 67 / 53 | 3219..3223, 3216..3220 | 3221,3218 | same |
| Falador | 52 / 41 | 2963..2967, 3376..3380 | 2965,3378 | same |
| Camelot op1, op3 | 60 casts | 2755..2759, 3476..3480 | 2757,3478 | same |
| Camelot **op2** (Seers') | 24 / 12 | 2724..2728, 3482..3486 | 2726,3484 | cast Camelot |
| Watchtower **op2** (Yanille) | 5 / 5 | 2583..2586, 3097..3099 | 2584,3098 | cast Watchtower |
| Ardougne | 52 / 29 (+61 tablets) | 2659..2663, 3300..3304 | 2661,3302 | 2661,3301 |
| Kourend | 21 / 13 | 1639..1643, 3671..3675 | 1641,3673 | same |
| Trollheim | 7 / 6 | 2889..2891, 3677..3681 | 2890,3679 | same |
| **Civitas illa Fortis** | 67 / 13 (+10 tablets) | 1679..1683, 3131..3135 | 1681,3133 | 1735,2965 |
| Ape Atoll | 2 / 2 | 2798..2799, 2798, **level 1** | 2799,2798,1 | 2757,2779,0 |
| Paddewwa | 2 casts | 3097..3098, 9881..9884 | 3097,9882 | same |
| Kharyrll | 4 casts + 16 tablets | 3492..3494, 3471..3474 | 3493,3472 | 3494,3488 |
| Lassar | 3 tablets | 3001..3002, 3469..3471 | 3002,3470 | 3001,3477 |
| Annakarl | 1 cast + 1 tablet | 3287..3288, 3887 | 3288,3888 | same |
| Ghorrock | 1 tablet | 2975, 3874 | 2975,3874 | 2980,3920 |
| Waterbirth (+ group) | 1 cast + 1 tablet | 2545..2546, 3754..3755 | 2545,3755 | 2544,3735 |
| Ice Plateau (+ group) | 2 tablets | 2976, 3938..3939 | 2976,3938 | 2895,3628 |
| Draynor Manor | 1 cast | 3108, 3351 | 3108,3351 | 3105,3352 |
| Battlefront | 6 tablets | 1347..1348, 3738..3740 | 1348,3739 | 1348,3740 |
| Mind Altar | 2 tablets | 2979, 3509 | 2979,3509 | 2980,3512 |
| Fenkenstrain's Castle | 4 tablets | 3547..3549, 3529..3530 | 3548,3529 | 3550,3530 |
| Harmony Island | 1 tablet | 3797, 2866 | 3797,2866 | 3798,2837 |
| Cemetery | 4 tablets | 2980..2981, 3763..3764 | 2980,3763 | 1690,3789 (spell) |
| Barrows | 2 casts + 1 tablet | 3565, 3313 | 3565,3313 | 3565,3311 (spell) |

**The second destinations.** The spell components carry op1 "*" (cast),
op2 "Grand Exchange" / "Seers'" / "Yanille", op3 "*", op10 Configure. In every
recording op2 lands at the second destination and comes only with its unlock
varbit at 1 (`varrock_ge_teleport` 4585, `seers_camelot_teleport` 4560,
`yanille_teleport_location` 4548); op1 and op3 land in the town (Varrock
181/181, Camelot 60/60). Ours sent every op to the town; `teleport.rs2` now
binds `[if_button2,...]`.

The cast itself (index 4739 [23..26], the Fortis cast): `human_castteleport`
714 + `teleport_casting` 111 at 92 + `sound_area` 200 range 10 on the click, the
teleport and `[sequence] id=-1` three ticks on; runes 2 law + 1 earth + 1 fire,
+64 xp. Ours matched already; only the tile was wrong.

## Tablets and scrolls (`spells/teleport_tablet.rs2`, `teleport_scroll.rs2`)

Every recorded tablet now breaks to its spell's tile (radius 1). Newly bound
(they did nothing): all eight Ancient tablets (Desert Treasure I, as index 4461
[434] refuses Kharyll), the Lunar Waterbirth and Ice Plateau tablets, the Fortis
tablet. Ghorrock and Annakarl land in the Wilderness and break with no
"Teleport into the wilderness?" question (3909 [379], [2188]), unlike the
Arceuus Cemetery tablet (4343).

The Lumber Yard scroll: 9 reads (6 sessions) fill 3301..3303, 3486..3488, so it
lands in the 3x3 round 3302,3487; it was the fixed tile 3302,3486 (also in the
Master scroll book).

## Teleport jewellery and items

| item, option | recorded | tile | ours |
|---|---|---|---|
| Amulet of glory: Edgeville, Karamja, Draynor, Al Kharid | 23, 1, 45, 18 (exact tiles) | 3087,3496; 2918,3176; 3105,3251; 3293,3163 | same |
| Games necklace: Burthorpe, Barbarian Outpost, Tears, Wintertodt | 23, 7, 2, 2 | as ours | same |
| Ring of dueling: arena, Castle Wars, Ferox | 9, 9, 10 | as ours | same |
| Necklace of passage: Wizards' Tower | 8 | 3114,3179 | same |
| Necklace of passage: **The Outpost** | 20 / 11 in 2428..2432, 3346..3350 | 2430,3348 | 2430,3349 |
| Necklace of passage: **Eagles' Eyrie** | 11 / 4 in 3403..3407, 3155..3159 | 3405,3157 | 3405,3158 |
| Drakan's medallion: Ver Sinhaza, Darkmeyer | 13, 9 (exact) | 3649,3230; 3592,3337 | same |
| Book of the dead (Kharedst's destinations) | 1-3 each | inside ours | same |
| **Chronicle** | 3 in 3199..3202, 3353..3356 (932, 2270) | 3201,3355 | 3208,3391 |
| **Xeric's talisman: Inferno** | 1 (2270) | 1506,3819 | 1504,3815 |
| **Xeric's talisman: Honour** | 1 + a jewellery box's (4392, 725) | 1256,3564 | 1254,3560 |
| Xeric's talisman: Lookout, Glade | 1, 1 | inside ours | same |
| **Sailors' amulet: The Pandemonium** | 3057,2973 (2794), 3057,2975 (3186) | 3057,2974 | 3040,3050 (a quest's dock) |
| Hunter cape: guild, red chinchompas | 1, 1 (exact) | 1558,3046; 2556,2916 | same |

## Sweetcorn (index 4739, 1095)

`general_use/scripts/pickables.rs2`, `[oploc2,_pickable_sweetcorn]`. Recorded
(4739 [88..90], [96..98], [99..100]; 1095 [10516], [10519]): the player stays
beside the plant; walked to, the face at L+1, `human_pickuptable` 832 a tick
later, and on the next tick "You pick some sweetcorn." as spam, the plant
swapped for its `avium_cornNN_picked` form (same tile and rotation), one
sweetcorn, synth `pick` 2581. From standing the anim is on the op tick. 5/5
picks emptied the plant; it grows back 74 ticks after the swap (1095 [5882] ->
[5956], [5887] -> [5961], both seen live; every shorter gap there is a plant
first seen already picked). Ours was the 2004 port: `human_pickupfloor`, the
player stepped onto the plant, the plant deleted for 50 ticks, a game message,
no sound. The seed in its place (3 in 103) is the wiki's drop table; no
recording rolls it, so its line is unverified. Checked on scriptrun
(`test/magic/fortis_and_sweetcorn.lua`): anim on the op tick, the picked form at
rotation 3 and the synth a tick later, back 74 ticks on.

## Tests

`test/magic/spell_teleports.lua` (standard book, op1/op2/op3: 15/15),
`test/magic/teleport_tablets.lua` (20 tablets and scrolls: 80/80),
`test/magic/jewellery_teleports.lua` (42/42), `test/magic/fortis_and_sweetcorn.lua`
(9/9), all on scriptrun 2026-12-03.

## Open

- No recording lands: Watchtower op1, Senntisten, Dareeyak, Carrallangar,
  Moonclan, Barbarian, Khazard, Fishing Guild, Catherby (the spell; its tablet is
  recorded), Ourania, Arceuus Library, Salve Graveyard, West Ardougne, Ape Atoll
  Dungeon, Kourend Castle via Xeric's Heart, the ring of dueling's Fortis
  Colosseum. Those keep the wiki-derived tiles, labelled in their rows.
- Respawn Teleport (Arceuus) lands on a fixed Edgeville tile, not the player's
  respawn point.
- Recorded teleports our tree does not implement at all (missing content, not
  wrong tiles): ectophial (3658..3661, 3522; 26 uses), royal seed pod
  (2465,3495; 23), Morytania legs (3480..3484, 3228..3232; 16), burning amulet
  (3026..3030, 3840..3844), the skill and diary capes' teleports, the POH
  jewellery box and portal nexus menus (`menu:lj_layer1`), Sailors' amulet
  Port Roberts / Deepfin Point.
- The Xeric's talisman, Chronicle and Sailors' amulet fixes have no test row
  (each needs its charges set up).

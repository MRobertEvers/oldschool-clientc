# Elemental Workshop I against RSProx

**Recording:** index 4436 (2026-10-30, rev 241.1, world 369, a normal world), the whole quest from the
bookcase [574] to the scroll [1091] and the shield worn [1118]. The recorder was combat 46 and met the
quest's levels. **Also read:** index 4437 (Elemental Workshop II, straight
after, same world) for the wall, the stairs, two more rocks, two more bars and the completed journal;
4438, 4478 (worlds 369 and 629) for the rocks alone. Search finds no other session of the quest's
varbits, npcs 1367/1368 or locs. Bracketed ticks are 4436's unless 4437 is named.

**Ours:** `test/quests/elemental_workshop.lua` (171 rows) and `_elemental_workshop_branches.lua`
(130 rows), scriptrun only. Nothing here was checked in a client.

**What was wrong.** The port was a 2004 LostCity script with reworded lines: of the recording's 32
distinct quest lines (crates' "find nothing" aside) it had 10; it has all 32 now. The quest list's varbit was never written, so the list stayed red and
the journal could not be opened after the quest (`quest.journal` failed on the old pack). Mining a
rock spawned a second npc on top of it behind two invented lines, and the workbench had no Use.

## Code

| file | what |
|---|---|
| `quest_elemental_workshop/osrs243/quest_elemental_workshop.rs2` | bookcase, wall, stairs, crates, valves, levers, bellows, trough, furnace, workbench, completion, login migration, shield equip |
| `.../elemental_rock.rs2` (new) | the rock's facing, its waking, the ore elemental's turn on the player |
| `.../elemental_workshop_shield_book.rs2` | the start, the book's two spreads, the knife |
| `.../elemental_workshop_journal.rs2` | the journal |
| `.../elemental_workshop.constant`, `.varn` (new) | wall tiles, list stages, the rock's roll |
| `.../quest_elemental_workshop.npc`, `elemental_drops.rs2` | the ore elemental's sounds, respawn and drop |
| `quest_elementalworkshopii/osrs243/elem2_gather.rs2` | only the rock's and the furnace's triggers now; both call the first quest's procs |
| `quest_elementalworkshopii/osrs243/elementalworkshopii.npc` | the rock's record: still, timer 5, blocks its tile |

## Actions

| tick | action | verdict |
|---|---|---|
| [8..48] | quest list, six overviews | [40] is this quest's; its text was already ours |
| [58], [542] | Varrock and Camelot tablets | generic, audited with the tablets (`teleport_tablets.lua`); Camelot's is in the test |
| [72..531] | drops, stats, Grand Exchange, bank, iron mining, stamina | the recorder's shopping, not this content |
| [571] | the house door `kr_poordoor` | matches (L+1, sound 62) |
| [574], [603], [609] | bookcase | below |
| [579], [588] | the battered book's Read | below |
| [586], [600] | knife on the book | below |
| [607], [608] | both finds dropped | generic; matches (300 ticks, private, sound 2739) |
| [614] | `kr_opendoubledoor_r` | pressed on the way past; the walk went on, no answer recorded |
| [617], 4437 [242], [1350] | odd wall | below |
| [625], 4437 [245], [1356] | spiral stairs | below |
| [636..930] | 20 plain crates (`elem_crate_1..3`), seven marked boxes | below |
| [666], [1072..1085] | workbench | below |
| [719..759] | valves and water lever | below |
| [812], [991] | rock, Mine | [812] was cancelled by a walk click; [991] below |
| [844], [893] | air lever | below |
| [879], [891] | bellows | below |
| [942..977], [1062] | furnace | below |
| [955] | trough 3 | below |
| [998] | the fight | the swing is the recorder's scimitar; the npc's side below |
| [1042] | the ore | below |
| [1081..1083] | stamina, run orb | the recorder's kit |
| [1106], [1116], [1118] | the shield on, off, on | below |
| [1113], [1122], [1125] | pickaxe, scimitar, logout | the recorder's kit |

## Teleports

| tick | from -> to | verdict |
|---|---|---|
| [62], [547] | tablets | generic |
| [626], 4437 [247], [1357] | 2709,3498 -> 2716,9888 on the op tick | ours the same (3/3) |

No stairs up are recorded; 2709,3497 is kept from LostCity (unverified).

## State

One word, varp 299 `elemental_workshop_bits` (perm, sent), and the quest list's varbit.

| what | tick | value | ours before | now |
|---|---|---|---|---|
| `elemental_workshop_book` (bit 1) | [590] on "Yes." | 1 | on any Read, no prompt | recorded |
| `elemental_workshop_boxes` (10-12) | [590] | 1 | never | 1; see Open |
| `elementalworkshop` (13718) | [590], [1091] | 1, 2 | never written | recorded |
| `_key` (2) | [600] | 1 | ok | ok |
| bit 15, no varbit names it | [621], first pass of the wall | 1030 -> 33798 | never | `setbit` on the word (its record now allows whole read and write) |
| `_stairs` (13) | [626] | 1 | ok | ok |
| `_leather` (14) | [642] | 1 | never | recorded |
| `_gate2`, `_gate1` | [726], [730], [741], [754] | 1, 0, 1, 1 | on the press | three ticks after the turn |
| `_switch`, `_bellows`, `_bellows_switch` | [761], [880], [894] | 1 | ok | ok |
| `_fire` (7) | [974] | 1 | on the pour | four ticks after it |
| `_finished` (20) | [1091] | 1 | ok | ok |

A save that has the quest's bits but not 13718 is put right at login (`~elem1_login_migrate`).

## Sections

O is the op tick (the face). Our ticks are from the `qa` run.

### The bookcase, the book and the key

| recorded | before | now |
|---|---|---|
| [576] O: objbox "You search the bookcase and find a battered book. You take it." | a chat line | same (ours [52]) |
| [579], [588]: menu "Start the Elemental Workshop I quest?" Yes. / No.; closing it changes nothing | no prompt | same |
| [586] knife before the start: "You don't want to damage the book." | same line | same |
| [590] on "Yes.": three varbits, the start line, "The book has two parts: an introduction and an instruction section.", "You flip the book open...", seq 1350, the book | two of the lines, reworded | same tick, same order (ours [70]) |
| [590], [593]: 33 text rows over two spreads, Jagex's own breaks; "village of the Seers." | flowed, 2004 text "Seer's" | the recorded rows |
| [593] turn: 548 h92, seq 3140, pagepos 2; [595] close seq -1 | same procs | same |
| [600] two lines ("a small, old, battered key"), slashed book and key | wording | same |
| [603] "You search the bookcase but find nothing of interest." | "...nothing else of interest." | same |
| [609] both lost: `objectbox_double` "You search the bookcase and find a slashed book and a<br>battered key. You take them." | one at a time, chat lines | same |

### The odd wall (3 passes) and the stairs

| recorded | before | now |
|---|---|---|
| from beside the leaves ([621..625], 4437 [1353..1355]): O the line, sound 2410, a step onto the clicked leaf's tile; O+2 both slots `elemental_workshop_inviswall` rot 1, both open leaves one tile north (l rot 0, r rot 2), the step through; O+4 back | silent teleport, no locs | ours [100], [102], [104] |
| from a leaf's own tile (4437 [244..246]): all of it on O, back at O+2 | same | same (branches test) |
| "You use the battered key to open the doors." every pass | none | same |
| [626] teleport, varbit and, the first time only, "Now to explore this area thoroughly, to find what forgotten secrets it contains." (neutral) | no page | same |

### Crates

| recorded | verdict |
|---|---|
| box 1 [642] "You find some leather." + inv + varbit, [647] "It's empty."; box 2 [808] "You find a needle."; box 4 [652] "You find a stone bowl.": all on O | we had the bowl in 1 and the leather in 4; fixed. The wiki's pictures agree |
| boxes 5, 6, 7, 8 "It's empty." | same |
| `elem_crate_1..3`: "You search the crate but find nothing." (20/20) | crate 3 said "crates"; fixed in `elem2_repair.rs2` |

### Water, air and fire

| recorded | before | now |
|---|---|---|
| valve ([722..726], [737..741], [750..754]): O face, O+1 "You turn the handle." seq 4861 sound 1541, O+4 the varbit | "You turn the water control.", no seq, all on O | same 3/3 |
| water lever [730]: O "You pull the lever.", gate2 0, "You hear the sound of the flow gates resetting.", 1540, the pulled lever for 2 ticks; [761] "...of a water wheel starting up.", 1547 | invented lines, 3 ticks | same |
| air lever [846], bellows unmended: "The bellows pump air out of the hole.", "Looks like they need fixing. You reset the lever.", 2400 | "Nothing happens..." | same |
| bellows [880]: O the line, varbit, seq 4863, one thread and the leather; [891] "The bellows already look fixed to you." | no seq, other line | same |
| air lever [894]: "The bellows pump air down the pipe." | other line | same |
| cold furnace [945]: "This furnace is cold and useless for anything." (the wiki has "The") | other line | same |
| trough [955..958]: O face, O+1 seq 4862, O+3 "You fill the bowl with hot lava.", swap, 1537 | all on O, no seq | ours [273], [274], [276] |
| lava [970..974]: O "You empty the lava into the furnace.", swap, 1538; O+4 "The furnace bursts to life.", varbit | all on O, silent | ours [281], [285] |
| lit furnace, coal [978]: "Nothing interesting happens." | same | same |

### The rocks and the ore elemental

The rock is one npc throughout. Fights: 4436 one, 4437 two.

| recorded | before | now |
|---|---|---|
| press [995]: O rock seq 4865; O+2 becomes 1367, level 35, ops 31, "Grr... Ge'roff us!"; O+3 faces the player; O+6 first swing (3/3) | a second npc on the rock at once, "Ge'roff my rock!", "You swing your pickaxe at the rock.", a box | ours [305], [307], [308], [311] |
| attack 4868 every 6 ticks, sound 1531; defend 4869, 1533; death 4870, 1532 | all three sounds null | same |
| 10 unprayed swings taken: six 0s, then 2, 3, 4, 4 | level formula gives 4 | same |
| death [1032], gone [1037], rock back [1041] (3/3: 5 then 4 ticks) | the spawned npc vanished | same (`respawnrate=4`) |
| drops [1037]: `swamprocks1` then the ore, private, 200 ticks | `elem1_qip_rockremains` | same |
| [1042..1043] ore taken from beside the standing rock: seq 9401, sound 2582 | walked onto the tile | same, from `blockwalk=all` on the rock |

**Facing.** 1,069 `[facing]` blocks on 44 of the 47 rocks. Each keeps one way for its life and sends it
every fifth tick: 11 south, 12 east, 8 north, 13 never, none west. The same tile differs between
worlds (4478 against 4436) and between lives (2703,9894: south, east, none), so it is a roll at the
spawn. Ours: `random(4)` with the fourth unsent, a fit to those counts. The first turn after a
respawn is 3 ticks on, from one sample ([1041] -> [1044]).

### Smelting, the workbench and the end

| recorded | before | now |
|---|---|---|
| [1063..1067], 4437 [522], [531]: O "You place the elemental ore and four heaps of coal into the furnace.", seq 899, five items gone; O+4 the bar, "You retrieve a bar of elemental metal.", seq 899 again, 8 xp | one line, one seq | same 3/3 |
| bench op is **Use** (`oploc1`). [667..668]: O face, O+1 box "You don't have any suitable metals to use with this workbench." | no `oploc1` at all | same |
| [1084..1091]: O+1 seq 896 and 2721, +4 "Following the instructions in the book, you make an elemental shield."; not busy, and a second click [1085] restarted it with the bar kept | took the bar first, held the player | a weak queue: ours [409], [413] (it was a tick short until the second quest's pass) |
| completion on that tick: varbits, qp, line, jingle 152, shield 400 at 78,128, "1 Quest Point / 5,000 Crafting XP / 5,000 Smithing XP / Ability to make Elemental / Shields" | "5000 Crafting XP", four other rows, jingle by difficulty | same rows and jingle |
| Smithing's level page [1098], then Crafting's [1100] | Crafting first | same |
| shield on: spotanim 244 h92, sound 1539; off: 1539 | neither | same |

### Journal

| state | source | verdict |
|---|---|---|
| not started | [40] | matches |
| complete | 4437 [208], seven rows | matches row for row; the old one said "Seers Village" |
| every step between | LostCity's text | unverified |

## Npcs

91 types in the session; none quest-named was unscripted. Every other type is a Varrock, Grand
Exchange or Seers' Village npc or a pet.

| type | recorded | ours |
|---|---|---|
| `elemental_air` (7), `_earth` (10), `_fire` (8), `_water` (7) | wander; farthest tile 5 from the spawn row for 27 of 32, never more; no fight, face or seq | `wanderrange=5`, spawns match; unchanged |
| rock, 1368 | 228 lives, no step | was wandering by default; now still |
| 1367 | never steps in three fights | unchanged |

Block kinds: `say`, `level_change`, `transformation`, `facing`, `sequence`, `hit`, `headbar` all sent.
`enabled_ops` 31 on a respawn's add is not (engine; no visible effect).

**Stances:** `player_bas_spans.py` finds none. **Scenes:** none (row in `docs/quests/CUTSCENES.tsv`).
**Ambience:** no area sound, projectile, map or loc animation in the workshop beyond level-ups.
**Vars never sent:** only the engine's trackers (4514, 4516, 4521, 4526, 4528, 5535, 3182, 3183, the
level-up lists).

## Lines no recording has

From the wiki (Transcript:Elemental_Workshop_I, Odd_looking_wall, Bookcase, Earth_elemental): the full-pack
bookcase, one find lost, the combat-15 warning, the key dropped for want of room, the wall without a key
and with another item, the wheel and the bellows stopping, the bellows' and the coal's shortages, the tinderbox,
the bench without a hammer or a book, the ore on another furnace and under Superheat, "I told you...
Ge'roff us!". All unverified on the wire.

From LostCity, also unverified: the locked valve, the lever with the wheel still, the full bowl, lava on the
lit furnace, the furnace without air, the level refusals, the pickaxe box, the 500 ticks an unfought
elemental stays up. Ours: "You don't have enough inventory space." and the shield's equip refusal.

## Open

| what | what would settle it |
|---|---|
| Music and the multiway sign go out on the teleport's own tick; recorded a tick later (4437 [247] -> [248]), and only once the page is closed ([626] -> [631]) | an engine change to when region entry runs |
| The scroll opens one tick after the completion; recorded on it | shared, `questscroll.rs2` |
| A respawned rock faces south until its first turn; recorded, it keeps the way the elemental last faced (3/3) | an engine change to respawn facing |
| On the wall's side step our face goes out on O, recorded on O+1 ([622]) | engine face timing |
| `elemental_workshop_boxes` is 1 here and 0 in the wiki's own run (varp 299 at 6 before the wall); both had the same crates and nothing reads it. We write 1 | a third start, to see whether it is a roll |
| Two bars open the skill menu for the shield | 4437 [548] shows it for the crane claw only; a post-quest session making shields |
| The crates after the sequel (needle in the bowl's box, the bowl elsewhere) | wiki only; left to the sequel |
| Steel key ring, the hatch's box, a bucket, jug, pot or bowl on the trough (own line, text unknown) | a recording of each |
| The four roaming elementals' fights | a recorded kill of each |
| Superheat's line has no test row | scriptrun cannot cast on a backpack item |
| The multilocs (wheel, foam, bellows, furnace, valves, pipes) were not looked at | a client run |

## For Elemental Workshop II: the shared workshop

- **Rock and ore:** `~elem1_mine_rock`, `[ai_queue4]` and the drops serve both quests. The rock blocks its tile.
- **Furnace:** `~elem1_furnace(last_useitem)`; 4437 [522] and [531] match.
- **Workbench:** `[oploc1,elemental_workshop_workbench]` is in the first quest's file and calls `~elem2_make_claw`
  under the same conditions as your `[oplocu]`. 4437 [547..558] wants more: `skillmulti` mode 25, "How many would you
  like to smith?|Crane claw", then seq 896 + sound 2721, the claw 3 ticks on, "Following the instructions from the
  schematic, you make an elemental claw." The mind bar is still only in your `[oplocu]`.
- **Plain crates:** all three say "You search the crate but find nothing."
- **Wall, stairs, `elemental_workshop_lever_pulled` (2 ticks):** settled above; the first-descent page is the first quest's.
- **Vars:** varp 299 is this quest's alone. Yours has its own box roll, `elemental_quest_2_box_state`: 1 in 4437, with the medium
  cog in box 6, small in 7, pipe in 8, big in 5.
- **Shield book:** needed (slashed or battered) at the bench.

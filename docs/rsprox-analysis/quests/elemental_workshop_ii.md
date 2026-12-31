# Elemental Workshop II against RSProx

**Recording:** index 4437 (2026-10-30, rev 241.1, world 369, a normal world), start to completion. It is the only
session on the index with the quest's locs, npc or items; 1151 (Leagues VI) only has the varbit. 868 cached
sessions send the quest's words at login, which gives finished and half-finished players' values.
Bracketed ticks are 4437's. The levels at the start of the play: Smithing 33, Magic 24, combat 46.

**Ours:** `test/quests/elementalworkshopii.lua` (349 rows, the recorded flow) and
`_elementalworkshopii_branches.lua` (493 rows, every other state), scriptrun only, green as `qa`, `kx` and `zm`.
Nothing here was looked at in a client.

**What was wrong.** The port was written from Quest Helper and the wiki. The stages after 5 were invented, so
the quest list, the journal and a real save disagreed from the hatch on. The whole lower workshop was varbits
and invented chat lines: no crane, door, rack, water, hammer or cart moved, none of the levers had a sound or a
seq, and it was the shared template map, not the player's own copy. The book, the slip of paper and the
schematics had no text. Cogs only went on the right pin.

## Code (`quest_elementalworkshopii/osrs243/`)

| file | what |
|---|---|
| `elem2_shared.rs2` | the two copies, what stands in them, the cart's loop, the completion, the logout |
| `elem2_travel.rs2` | hatch, spiral stairs, gantry stairs, Mind Door, body door |
| `elem2_intro.rs2` | bookcase, book, slip of paper, machinery, hatch key |
| `elem2_repair.rs2` | schematics, claw, junction box, pipe, cogs, crates |
| `elem2_priming.rs2` | crane, cart, press, tank, wind tunnel |
| `elem2_helm.rs2` | extractor, workbench, the equips |
| `elem2_journal.rs2`, `elementalworkshopii.constant` | journal; stages, states, tiles |
| `elem2_bmp.rs2` | 119 posed pages of the old text replaced by five debug commands for the branches test |
| `elementalworkshopii.spawn` | removed: the cart belongs to the copy |

## Actions

| tick | action | verdict |
|---|---|---|
| [26], [117], [202], [1251], [1319] | Varrock and Camelot tablets, Digsite scroll | generic. Scroll: seq, map anim, sound 200, three ticks, same; the tablets are `teleport_tablets.lua`'s |
| [54..108] | bank | the recorder's kit |
| [163], [1295] | Exam Centre door | same: L+1, sound 62, the same open tile |
| [170], [1302] | bookcase | below |
| [178], [182], [187], [1308] | book, slip of paper | below |
| [208], [209], [221] | Elemental Workshop I's, this and Enlightened Journey's journals | below; the others are theirs |
| [242], [245], [1350], [1356] | odd wall, spiral stairs | the first quest's, settled there |
| [261], [263], [371], [432] | drops | generic |
| [267], [279] | machinery, hatch | below |
| [290..303], [991], [994] | schematics | below |
| [306..333], [641..652], [914..981] | crane, claw | below |
| [373..535] | rocks, ore, furnace | the first quest's, settled there |
| [407..] | Protect from Melee | the recorder's |
| [504], [509] | Miles | a random event, generic |
| [547], [1245], [1359] | workbench | below |
| [568..787] | crates | below |
| [582..629], [1184..1233] | mind corridor, Mind Door, extractor | below |
| [656..859] | gantry stairs | below |
| [667..681] | junction box | below |
| [706], [843], [1258] | potions | the recorder's |
| [817], [872..893] | pipe, cogs | below |
| [909], [922], [1176] | the bar on the crane, on the cart, off it | below |
| [980..1172] | cart, press, tank, tunnel | below |
| [1372], [1388] | scroll closed, logout | generic |

## Teleports

| tick | from -> to | verdict |
|---|---|---|
| [285], [564] | hatch -> 1955,5155,2 | same (we had 1955,5154) |
| [338], [1239] | stairs up -> 2720,9892,0 | same (2721,9890) |
| [583], [1188] | down -> 1947,5159,0 | same (1948,5158) |
| [629], [1233] | up -> 1950,5158,2 | same (1948,5157) |
| [662], [798] / [750], [859] | gantry 1950,5149,2 <-> 1948,5149,3 | same tiles, two ticks after the seq (we moved at once) |
| [600], [612], [1208], [1216] | into and out of the chair | below |
| [30], [121], [207], [247], [1254], [1323], [1357] | tablets, scroll, spiral stairs | generic, or the first quest's |

**The copies.** Six `rebuild_region`s: the hatch and both stairs build a new copy of square 30_80 each time. The
machines are its levels 2 and 3 on the copy's 0 and 1; the corridor its 0 and 1 in place. Ours the same.
Every entry places the tank's door and the crane as they stand, default or not ([285], [1233]).
"You climb down the stairs." is a tick after the move into the machines (4/4) and with it elsewhere (4/4).

## Stages and vars

| main | tick | recorded | ours before |
|---|---|---|---|
| 1 | [176] | "Yes." at the bookcase | on the search |
| 2, 3 | [178], [182] | book read, slip read | same |
| 4, 5 | [269], [280] | key, hatch | same |
| 6 | [285] | first way down the hatch | schematics taken |
| 7 | [1176] | primed bar off the cart | claw made |
| 8 | [1196] | Mind Door opened after that (not at [592], stage 6) | claw fitted |
| 9 | [1203] | bar under the gun | all repairs done |
| 10 | [1214] | the bar filled | mind bar taken |
| 11 | [1365] | helmet | same |

An old save keeps its number; every write is now "if lower", so none is stuck.

| var | recorded | now |
|---|---|---|
| `jig_state` 6 | the bar is in the tank and the cart is not drawn [1050] | written; the old 0..5 only |
| `water_door` | 0..8 in the order of the nine door locs | same (5, the hot bar out on the rack, was never written) |
| `air_state`, `earth_fixed` | the tunnel's machine [1140]; the first strike [1011] | written |
| `box_state` | 1 at the start; 1, 2, 3, 4, 6 at login in other sessions | `random(7) + 1` |
| `kandarin_achievement_diary` bit 20 | [1365], 80 -> 1048656 | saved, sent and set, with the medium count |

## Sections

O is the op tick, A the tick of the player's seq.

### Book, slip, key, hatch

| recorded | before | now |
|---|---|---|
| [174] menu "Start the Elemental Workshop II quest?"; [176] stage, line, roll, objbox "You find an old-looking book." | no menu, own text | same tick, same packets |
| [178] "The book has two parts; an introduction and an instruction section.", objbox "You find a slip of paper..."; [180] on the click "You flip the book open...", seq 1350, the book | one box | same |
| [180..192] four spreads, 84 rows | none | the recorded rows |
| [182] handwriting scroll "Down / 2 N / 2 E / 2 N / 2 E / 10 N / 4 W / Pipe 3." | a box | same |
| [269] "You find a key hidden in the third pipe." | same | same |
| [280] Open with the key held: objbox "The key fits the lock in the hatch perfectly.", sound 75 | only key on hatch, own line | same; key on hatch kept |

### Schematics

[293..303]: menu "There are two schematics here..." Crane / Lever, objbox "You take a copy of the schematic
drawing." Ours gave both at once; now the same. [991] the lever one opens interface 466, [995] the crane one is a
box; neither could be read before.

### Every lever

[307..309]: face on O, then A: seq 4909, the lever's 4904, sound 2400 delay 10; A+1 the machine. A is O+1 after a
walk, O standing. 25 pulls, all the same; ours had no seq, loc anim or sound and now has all three.

### The crane

| recorded | now |
|---|---|
| down over the track: A+1 var, 4887, 3169; A+4 the new loc (4/4) | same |
| up: 4888; with a bar taken or left the loc first at A+1, then 4888 at A+2, done at A+5 (2/2) | same |
| over the lava down 4889, up 4890; hot at A+4 of the dip (1/1 each) | same |
| turn both ways: 4892 (not 4891 on the way back), 3170 (4/4) | same |
| claw fitted on the tick the player arrives [652]: loc, 3179, box; only with the arm down over the track | same |
| the bar used on the crane [909]: "I can't reach that!" | same |

All 16 locs, both levers from every one of them, and all 24 claw x cart pairs are in the branches test.

### The cart

An npc that slides a tile a tick with `[facing] type=reset` each (56/56 recorded steps, ours the same tiles and
ticks): 15 tiles to the press, 13 to the tank, 14 to the tunnel, 14 back, from A+1, sound 3167 x12. Bar on it
[922] from two tiles, no box. Spawns facing west by a coord face ([285] and 5 more).

### Press, tank, tunnel

| recorded | now |
|---|---|
| press [1009..1013]: A+1 the hammer loc, A+2 4908, 3180, the vars, the box; the loc is gone at A+4 | same |
| door [1040..1043] and 3 more: A+1 4875 and 71, or 4876, 70 and 3185 delay 5; A+3 var and loc | same |
| rack out [1045..1047], [1096..1098]: O 4905, 4912, 4877, 3182 d10, 3184 d50; O+2 var and loc | same |
| rack in [1050..1053], [1101..1104]: O the bar changes hands, O+1 4878 and 3184 d10, O+3 | same |
| west valve open [1064..1068]: O vars, water loc, 3185; O+1 4902, 3183 x2; O+4 full, bar cool, 3168, box | same |
| east valve open on running water [1073..1076]: O 4903, 3185, 3183 x2; O+3 the running water, box; level stays 1 | same |
| west shut with the east open [1084]: all on O, level 0, water gone | same |
| fan on [1139..1142]: A+1 vars, dry bar, 4906 upper, 4896 others, "The fan starts to blow.", then "The machine starts rumbling." | same |
| fan off [1149]: 4907 x3, "The machine grinds to a standstill." | same |

### Junction box, pipe, cogs, crates

| recorded | now |
|---|---|
| spares counted up from 0 each time; 3179 a pipe; 5, 6, 13 in the first free var; shut and "I hope I got that right." a tick after the third | same |
| finished players hold 3429 (710), 3414 (92) or 1749 (66): the answer in any order | any order |
| pipe [817]: 3179, "You replace the section of broken pipe." | same |
| cogs: face on O, step to 1958,5156 (right) or 1958,5157, and the var, 3178 and the box with it (4/4; standing there already, all on O) | same; the medium one on the right pin works |
| [882] "The big cog won't fit here."; [886] "You take the medium-sized cog." | same; no take before |
| crates: chat lines, not boxes; roll 1 is big 5, medium 6, small 7, pipe 8 | same |

### The extractor (a scene; row in `docs/quests/CUTSCENES.tsv`)

Camera 1957,5143 h500 on 1959,5146 h300 at rate 100, no lock and no copy of its own.

| tick | bar under the gun [1207] | nothing under it [599] |
|---|---|---|
| +0 | step to the front, camera | camera |
| +1 | seq 4884, exact move 0..20 east, 3176 | seq 4885, the same move, 3172 |
| +2 | spotanim 807, the hat loc gone | 808, the hat gone |
| +3 | the gun's 4897, 3173 | |
| +7 | bar filled, stage 10, Magic 24 -> 4 | |
| +8 / +11 | hat back | hat back |
| +9 / +13 | exact move out 0..30 | 12..20 |
| +11 / +15 | "You feel magically weakened.", camera reset | 2 damage, camera reset |

Ours matches every row on its tick (the wire log diffs to the instance's z only). It was a line and a box before.

### Workbench and the end

| recorded | now |
|---|---|
| [548] two bars: skill menu mode 25, "How many would you like to smith?", ceiling 2; [555] 896 and 2721; [558] the claw, 20 xp | same |
| [1246] mind bar and no book: "This workbench is too complicated. You need instructions to follow." | same |
| [1361..1365] 896, four ticks, "Following the instructions in the book, you make a mind helmet.", 30 xp | same |
| the slip and the crane schematic taken, the lever one left | same |
| diary line, 7,500 Crafting and Smithing, "Ability to make Mind / Equipment", jingle 152 | same (ours played 153) |

The first quest's shield came a tick early ([1087..1091] is four ticks); fixed with this.

### Journal

Stage 3 [209] matches row for row. Every other step is ours, unverified; the wiki has no journal page.

## Npcs

| type | recorded | ours |
|---|---|---|
| `elem2_cart_npc` (6285) | above; deleted at [1050] and added at [1101] while its form is -1 | not checked on the wire; the client draws nothing either way |
| elementals, rocks | the first quest's | unchanged |
| the other 55 types | Varrock, the Digsite, Seers' Village, Miles | generic |

**Block kinds** (`npc_block_inventory.py`, the cart): `facing` only, 63 recorded, 62 ours; none missing.
**Stances:** `player_bas_spans.py` finds none. The cart's shell and forms share one stance.
**Vars never sent:** only the engine's trackers, as in the first quest.

## Lines no recording has

Wiki (Transcript:Elemental_Workshop_II, Door_(Body_room), Elemental_Workshop_II): the arm with the claw down; the
press unwired, miswired, with no cart, with no hot bar; the tank not empty; the rack behind a shut door; the
whistling valve; the sucking fan; a cog off a running machine; the missing hammer; the body door; the Exam Centre
shelf's "Earth Sciences".

Ours: every "no room" line, the owned schematic, the locked hatch, the Magic and Smithing refusals, the
elemental helmet's and mind shield's lines, the equip refusal.

## Open

| what | what would settle it |
|---|---|
| Rolls 3..7 of the crates. 1 (recorded) and 2 (Quest Helper) are both four crates in a row with the cogs turned one place; ours continues that | a start with another roll and its crates opened |
| Whether the big cog fits the lower pin with the others empty; ours never lets it | the big cog tried first |
| What the fan does with a cog missing (ours: the machine rumbles, the fan stands) and which way wrong cogs turn | the lever pulled so |
| The cart's lever while it cannot move (door open, fan on, arm down, still rolling): ours pulls and stays silent | a recording of any |
| Water let in with the door open, the rack's lever refusals, re-lifting a hot bar, Take-from on a half-made bar | a recording of each |
| `elem_press_hammer_no_cart` for an empty strike and the `no_cart_top` seqs for a tank with no cart: placed by their names | the same |
| Removing a pipe (sound 3181 by its name) and a cog's or bar's "no room" | the same |
| The shock's 2 damage | one sample; more tries |
| Which things the bench's menu lists, and in what order, with more than one book held | the same |
| The equip flashes (809..811), their height and sound | wearing the three items |
| Logging out below: ours comes back at the hatch | a logout there |
| Music and the multiway sign go out on the stairs' own tick going up, recorded a tick later; the quest scroll a tick late | engine and shared, as in the first quest |
| None of the machines' locs, the cart, the hat or the junction box were seen in a client | a client run of both tests |

# Clock Tower against RSProx

**Recording:** index 4411 ("Clocktower Quest"), 2026-10-29, rev 241.1, world 611 (normal). It holds the whole quest: Kojo [289] to the scroll [1205]. Bracketed ticks are from it. The recorder was combat 34. It is the only session of the quest: `search varp 10` finds no other write, and `search obj 21` / `loc 39` / `loc 40` find no other session.

**Also read:** index 2581 [2734..2744] (rev 229: Kojo's watch, for the Observatory), index 4410 (Kojo's wander), index 4483 (the same secret wall in the Temple of Ikov). Unrecorded text is the OSRS wiki's `Transcript:Clock_Tower` and `Transcript:Brother_Kojo`, marked unverified.

**Our run:** `test/quests/cog.lua` on scriptrun with private packs: 128 rows, 0 fail, under the names rsxq_cog_a, _b and _c. Two scratch runs covered the branches the quest route does not take (18/18: the refusal, the pages between cogs, the hot cog, the ice gloves, the refusals; 10/10: a rat killed, the watch). Not run: the live client, and the shared pack.

**Tools:** `rsprox_actions.py`, `rsprox_npc_types.py`, `content_asset_inventory.py`, `player_bas_spans.py`, `rsprox_pages.py`, `rsprox_interact.py`, `npc_timeline.py`, `npc_routes.py`, `npc_block_inventory.py`, `ticklog_npc_timeline.py`, and the scriptrun wire log.

## What was wrong (a LostCity port)

- `cogquest` carried a 16 from the poisoning on: the client was sent 20, 21 and 24. Recorded: 1, 2, 3, 4, 5, 8 and nothing else.
- Walk-throughs with no leaf, no invisible wall and no sound (the rat gate, the blue cog's wall), a two-tick wait at the gate instead of one.
- The levers played `human_leverdown` on the click with no sound; the opened gate was the wrong loc (`prisondooropen`).
- Poisoned rats never came back, and all kinds of them had the wrong corpse time; two of the three kinds were silent; they wandered 5 tiles, recorded 6.
- The white cog lay one tile off (2578 for 2577).
- Taking the hot cog with a bucket of water in the pack was refused; only use-on worked.
- 2004 page breaks, two moods, "kind sir/madam", no started line, an invented watch dialogue, the wrong scroll icon and jingle, 2004 poison lines, an invented "already reeks" line.

## Actions and verdicts

| action (first tick, count) | verdict |
|---|---|
| `opnpc1` brother_kojo [289] x2 | the quest: "Kojo" |
| `opobj3` redcog [380], blackcog [561], whitecog [878] x3, bluecog [1031] x2, rat_poison [618] x2 | the quest: "The cogs" |
| `oploct` clockpole_red [429], brokeclockpole_red [440], _black [917], _blue [1072], _white [1184] | the quest: "The spindles" |
| `oploc1` ctlevera [649] x2, ctleverb [654] x4, ctleverb2 [665] x3, ctlevera2 [720] x3, ctratgatec [680] x11, ctratgatea [738] | the quest: "The levers and the gates" |
| `oploct` ctfoodtrough [841] | the quest: "The poison" |
| `oploc1` secretdoor2 [1026] x3 | shared script, fixed: "The blue cog's wall" |
| `opnpc2` clocktower_rat [695] x3 | "The rats"; the sword's swing and its sounds are the recorder's kit |
| questlist op 2, questjournal close [327] [908] [1087] [1194] | the quest: "The journal" |
| `oploc1` ladder_cellar x9, ladder_from_cellar x9, spiralstairs x4, spiralstairsmiddle (op 1, 2, 3), spiralstairstop | shared ladders, matched: "Teleports" |
| `oploc1` poordoor x15 | shared doors, matched: face and swing at L+1, `door_open`; shut again 499 ticks later ([356] -> [855]), ours 500 |
| `oploc1` boxes2 [321] x3 | matched: "There is nothing interesting in these boxes." |
| `oploc1` range (26181) [890] x4 | no server answer; the recorder clicked on past it |
| cog, poison examine [407] [1164] | the cache's text, matched |
| rat poison dropped [1166] | engine drop, `put_down` |
| poh_tablet_varrockteleport [38], _ardougneteleport [180] | shared tablet script; both landings are inside its fitted boxes |
| stamina potion [257] x5, and its `clock_tick_1` x3 / `tol_homonculus_crying` synths with the two expiry lines | the recorder's kit |
| Grand Exchange, bank, area tasks, Big Chompy overview [216], welcome screen, logout | not this content |
| blackcog used on itself [840] | a misclick, no answer |

**Teleports.** All 22 are explained: 2 tablets, 14 ladders, 6 stairs. Ladders walked to: face L+1, `human_pickupfloor` (down) or `human_reachforladder` (up) L+2, move L+3; from standing, face and anim on the click, move a tick later ([271] [499]). The landings are the player's own tile +-6400 (2576,9655 -> 2576,3255 twice). Stairs: 2571,3241 going up, 2572,3242 coming down. Ours is the same on every one the test climbs, and the test asserts those tiles for the stairs and the cage's ladder.

**Npc types.** 112 types were added; 16 have no script of ours. Three are other players' pets (kbd, kraken, skotizo), one is the speedrunning shop, one the Carnilleans' dog, and the rest are spawned bankers, townsfolk and shopkeepers. The one "quest-named" hit (`con_contractor_ardougne`) only matched the `ct` prefix. The cache asset inventory lists nothing unused.

**Stances:** none. **Scenes:** none (no `cutscene_status`, camera line or fade).

**Ambience:** none in the cellar beyond its own monsters.

## Stages and vars

| tick | write | with |
|---|---|---|
| [300] | cogquest 0 -> 1 | the click on "Well, I'll do my best."; then "You've started a new quest: @q_mes@Clock Tower</col>", then the last page |
| [442] [918] [1074] [1187] | 1 -> 2 -> 3 -> 4 -> 5 | each cog placed, whatever its colour |
| [841] | nothing | the poisoning writes no var the client is sent |
| [1205] | 5 -> 8 | the click on the last page |

`varp_cogquest` is `scope=perm, transmit=yes`. Which cogs are placed, the cooled cog, the poisoned rats and the paid reward are the server's own `varp_torirs_cog_bits` (`perm`, not sent). A character saved with the old bit 4 keeps its stage; mid-quest, the rats have to be poisoned again.

## Kojo [289..301], [1201..1205]

| recorded | ours before | now |
|---|---|---|
| 11 start pages and the menu "Start the Clock Tower quest?" | the 2004 breaks | text, wraps and moods equal |
| "OK old monk, what can I do?" happy | neutral | happy |
| "Oh, thank you kindly!" on its own row, happy | "kind sir/madam", shock | equal |
| the started line [300] | missing | equal |
| "I have replaced all the cogs!" happy | neutral | happy |
| [1205], in order: cogquest, coins 500, qp, count, the line, disease -50/0, jingle 152, scroll with `blackcog` at 78,125, "1 Quest Point", "500 Coins" | a queue; coins icon; jingle 154 | equal, plus the XP below |

The wiki dates the 1,000 Firemaking XP to 3 November 2026, five days after the recording. We keep it, with its row after the coins; that row's place is unverified.

The watch (2581 [2736..2744]): eight pages and the item box, now verbatim; it was three invented lines. The "No." branch, "Hello again.", the pages after one, two and three cogs, and the page after the quest are the wiki's text, moods unverified.

## The cogs

| recorded | ours |
|---|---|
| a cog taken: face, `[sequence] -1`, `pick2`, at L+1 ([385] [1033] [1156]) | equal |
| a second one: "The cogs are too heavy to carry more than one at a time." ([879] [883]) | equal |
| black, water in the pack: box at L+1 [564]; on its click [567] the bucket empties in its own slot and the cog is taken | equal (it was refused) |

Unverified: the hot-cog box (wiki), the ice gloves' box (LostCity), the jug, water used on the cog, and whether a second black cog needs water again (ours, like LostCity's, does not).

## The spindles

At the op's tick: "The cog fits perfectly.", the varp, the cog gone, in that order (4 of 4). The basement's red spindle: "The cog doesn't seem to fit." [431]. Equal.

## The levers and the gates

| recorded | ours |
|---|---|
| a pull: face the tile south of the lever at O, `lever_switch_up_down` and the other lever form at O+1 (9 of 9) | equal |
| ctlevera (up): ctratgatea off 2595,9657, `inactiveprisondoor` on 2596,9657 angle 3, synth `lever` [651] [753] | equal |
| ctlevera2 (down): the reverse, synth `lever` [723] | equal |
| ctleverb, both ways: no sound, no effect (6 of 6) | equal |
| the shut gate from outside: "This door doesn't seem to open from here..." [741] | equal |
| ctratgatec before the poison: "This door does not seem to be openable." [684] [830] | equal |
| after it [870..876], [1145..1154]: box; click: step onto the gate's tile; +1 `inviswall` in the slot, `inactiveprisondoor` on 2578,9656 angle 1, `iron_door_open`, the step across; +3 both back | equal |

The gate was still open 367 ticks after its lever ([753] -> [1120]); ours holds 500 (LostCity's), unverified.

## The poison [841..881]

T is the use. Eleven rats of three types.

| | recorded | ours |
|---|---|---|
| the four lines, then the poison gone | T | T |
| all walk to the trough | T+1 | T+1 |
| turn for the western gate | T+5 | T+5 |
| `giant_rat_update_death` | T+11 x8, T+12 x2, T+13 x1 | the same three ticks, drawn 8:2:1 |
| gone | 3 after | 3 after |
| back | 24 after that | 24 |
| drops, sounds | none | none |

Two of the eight and the one at T+13 were out of view; their ticks come from their respawns. The 8:2:1 is one roll.

## The rats

| | recorded | ours before | now |
|---|---|---|---|
| wander | up to 6 from the spawn, never 7 (1,568 positions, 9 of 11 rats reach 6) | 5 | 6 |
| spawns | 11 tiles, from the respawns | the same 11 | - |
| a player's kill [709..715] | death seq, corpse 6 ticks, bones as it goes | 2, 3 or 4 ticks by type | 6 |
| attack, hit and death sounds 710, 713, 711 | on clocktower_rat | the other two types silent | all three (the other two by analogy) |

Kojo keeps within 4 by 5 tiles of 2569,3249 over 4411, 4410 and the sessions that pass him; `wanderrange=5` stands.

| npc block | recorded | ours | verdict |
|---|---|---|---|
| Kojo facing | 4 | 4 | matched |
| rat sequence, facing, hits | in the recorder's fight | in the scratch fight | same seqs in the same order |
| rat enabled_ops | 0 at a kill's death seq; 31 with `[sequence] -1` on each respawn (12) | none on respawn | engine, Open |

## The blue cog's wall [1026..1041]

Three passes, in, out and in: `inviswall` in the slot, `inactivesecretdoor2` on 2576,9631 angle 3, `scrape`, the step across, both back after two ticks. That is the Temple of Ikov's wall packet for packet, so `[oploc1,secretdoor2]` now uses it everywhere.

## The journal

Opened at 1 [327], 2 [908], 4 [1087] and 5 [1194]. Every row is equal, tags included; the test reads all four openings. One line, "of <str>Ardougne", keeps Jagex's own second tag. The finished journal is LostCity's text in the recorded shape, unverified; no recording opens the overview of this quest.

## Open

| row | what would settle it |
|---|---|
| `selftest_quest_cog` (`src/torirsserver/torirs_server_world_selftest.c`, about 33273..33360) will fail: it reads bit 4 of cogquest after the poison, wants `prisondooropen` at 2596,9657, and expects a pull to finish on its own tick | an edit of the C, outside this pass |
| Map-spawned objs come back after 88 ticks (blackcog [567] -> [655], bluecog [1033] -> [1121]; the wiki's 100, scaled); ours use `^lootdrop_duration` for all (`torirs_server_world.c`, `ToriRSServer_WorldGroundTake`) | an engine per-obj respawn rate **Fixed 2027-01-01:** a taken map spawn is back after 100 ticks less the players online (`obj_respawn_ticks`); spawn points have times of their own (torirs_server_obj_respawn.h). |
| A respawn sends no `[sequence] -1` or `enabled_ops` | engine-wide; seen in other quests too |
| Other giant rats' corpses lie 6 ticks in 19 of 20 recorded kills; 33 of our records with that death seq say 4 | a pass over the giant rat records |
| Water used on the black cog has no test: the driver has no use-on for a ground obj under scriptrun | a live client run |
| The eastern gate from inside (opens and throws the lever), its sound | a recording of it |
| How long the levers stay; the ice gloves' box; the cooled cog's memory; the full pack at the watch; poisoning twice | a recording of each |
| The finished journal, the overview, the scroll with the Firemaking row | a recording made after 3 November 2026 |

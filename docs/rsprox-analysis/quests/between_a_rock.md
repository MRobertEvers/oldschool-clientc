# Between a Rock... against RSProx

Four sessions, recorded end to end, rev 243 (index 4755..4758):

| session | ticks | what it holds |
|---|---|---|
| 4755 | 0..1300 | Dondakan's start (stage 10 at [775]), the ferries, the city boatmen, Karl, the troll room tunnel |
| 4756 | 0..310 | the Keldagrim library, the Engineer (stage 20 at [305]) |
| 4757 | 0..4370 | Rolad and the pages (30..50), the book, the gold bar (60), the golden cannonball, the shot (70), Khorvak (80), the puzzle, the cannon cutscene and the first trip into the rock (90) |
| 4758 | 0..1620 | re-entries, gold, the jump, the Being, the green and the yellow Avatar of Magic (100 at [1446]), the finish (110 at [1499]), the boots bargaining |

Content: `OSRS-Content/osrs-content/server/scripts/osrs243/quests/quest_betweenarock/`.
Test: `test/quests/betweenarock.lua`. Its last scriptrun was 179 of 179 rows,
quest complete, 3,299 ticks (`build/betweenarock_private/run13`).

## Stages

| value | constant | recorded | ours (test row) |
|---|---|---|---|
| 10 | told_of_rock | 4755 [775], on Dondakan's "Want to find out what's inside the rock?" answer | quest.stage.told_of_rock |
| 20 | engineer_confirmed | 4756 [305] | quest.stage.engineer_confirmed |
| 30 | gathering_pages | 4757 [260] | quest.stage.gathering_pages |
| 40 | book_ready | 4757 [1138], the book on "There you go..." | quest.stage.book_ready |
| 50 | returned_with_book | 4757 [1149], on the Read op | quest.stage.returned_with_book |
| 60 | gold_bar_shown | 4757 [1740] | quest.stage.gold_bar_shown |
| 70 | fired_into_rock | 4757 [2926] | quest.stage.fired_into_rock |
| 80 | assembling_schematics | 4757 [2989] | quest.stage.assembling_schematics |
| 90 | in_the_realm | 4757 [4261], the cannon cutscene's landing | quest.stage.in_the_realm |
| 100 | avatar_defeated | 4758 [1446], the kill | quest.stage.avatar_defeated |
| 110 | complete | 4758 [1499] | quest.expect_complete |

The other recorded quest varbits (300, 301, 304, 305, 306, 309, 310, 311, 313)
are all written by ours. The scroll title is Jagex's own, "You have been
Between a Rock!" (4758). The test binds it with the driver's new
`scroll_title` field, because the generic check wants the quest's name in the
title.

## Fixed in this pass

| what | recorded | ours before | now |
|---|---|---|---|
| The Avatar of Magic's cast | 4758, 51 casts over two fights. Seq + `firestrike_casting` h92 + `firestrike_cast_and_fire` area r10 on the swing tick. `firestrike_travel` from the Avatar's tile, starttime 51, endtime 51 + 10·d − 5 (56/66/96 at 1/2/5 tiles: 48/48, 3/3, 1/1), angle 16, progress 64, heights 172/124 (v2, /4 = 43/31). A hit: `firestrike_impact` h124 + `firestrike_hit` at the endtime, the splat endtime/30 ticks on. A miss or a prayed cast: `failedspell_impact` + `spellfail` and NO splat. | the seq only (`~npc_generic_magicattack` has no visuals), and a 0 splat + `human_block_1` under Protect from Magic | `~dwarfrock_avatar_magicattack`, every field. Ours matches the recorded shape cast for cast (run13 ticklog) |
| The Avatar's first cast | add+2 standing at 5 tiles ([1347] → [1349]); add+4 after four steps in ([426] → [430]) | on the add tick (taking a target zeroes the attack clock) | `npc_attackplayer` then `npc_attackdelay(2)` in `~dwarfrock_spawn_avatar`: first cast at add+2 |
| The Avatar's defend sound | `stone_armour1` (31) on every swing it takes (21/21 green, 24/24 yellow) | null (generated block) | `defend_sound` on the three mage Avatars |
| The golden cannonball's menu | `chatmenu` closed on the answer tick (4757 [2563]) | left up until the next modal | `if_close` first |
| Wander ranges | ferrymen 2, Rolad 3, Khorvak 4 (`npc_routes.py`) | 5 (generated) | stated in `betweenarock.npc` |
| Avatar tier for 6 ore | wiki: 5 or fewer is the Invincible form; 4758 [426]: green with 9 | 5 took the level-125 form | `$gold >= 6` |
| The library's ladder, Giant Dwarf done | 4756 [198]: "You don't want to climb that wobbly ladder again!" | "You have no reason to climb that very wobbly looking ladder." | `gdwarf_clothes.rs2` branches on the stage |
| Karl, Giant Dwarf done | 4755 [1239]: "And after a whole lot of running around, I finally managed to get the statue to be rebuilt." | the in-progress line | `keldagrim_npcs.rs2` branches |
| The mine guard's page | 4757 [184], wrapped by the client | forced `\|` | removed (and in the "You're welcome" line) |

Outside the content: `cachepack` refused the server pack after 79eb1b4a9
(worldentity, config 72, lands on enum's records group: idx kind + 64). Types
the server never reads now carry `CP_TYPE_NO_SERVER`, and the pack builds.

## Pages

`build/betweenarock_private/pagecheck.py` compares every distinct recorded page
(462) with our scripts, with `<br>` read as a space. Every one is present,
except for these:

- 21 menus. They are recorded joined with `|`, and ours lists each option
  separately. The order was checked by hand.
- 2 interpolations, both correct: Rolad's `<~dwarfrock_pronoun("his","her")>`
  and Dondakan's `measly <tostring($amount)> coins`.
- 3 generic lines, fixed above: Karl, the ladder and the guard.

## Npc info

`npc_block_inventory.py`, the four sessions against run9. Every kind the
recording sends to a quest npc is now also sent by ours, with two
exceptions:

| type | kind | R | ours | verdict |
|---|---|---|---|---|
| dwarf_rock_avatar_mage_green | spotanim | 26 | 0 then 26-for-26 | fixed (the cast) |
| dwarf_rock_avatar_mage_yellow | all | 23..26 | 0 | the test fights the green form (6 ore); the yellow runs the same proc and blocks |
| dwarfrock_boatman_bruv1..3 | facing | 2, 2, 3 | 0 | the test does not talk to the brothers; see Open |
| dwarf_city_boatman_mines | facing | 1 | 0 | the turn to a page; the test only uses Travel (op 3) |
| dwarfrock_fake_dondakan | say | 3 | 3 | the three lines on their ticks |

Facing counts differ with the number of talks (Dondakan 42 vs 17, Rolad 11 vs
4); every recorded face kind is one ours sends.

## Scenes

Each has its `t.cutscene.await` row in the test and passes:

- The granite kick: moveto 2817,10170, lookat 2827,10175, then reset.
- The cannon: seven keyframes, landing on 2420,4965 at stage 90.
- The leap through the flames: the camera follows to its reset at +23, as
  recorded (4758 [322..345]).
- The realm arrival: no-continue pages three ticks apart, then the helmet's
  box.

## Quest npcs and cache assets

`rsprox_npc_types.py --quest 'dwarfrock|dwarf_rock|betweenarock'` found 254
types, and none is both quest-named and unscripted.
`content_asset_inventory.py --unused` lists seven assets. None of them is in
any of the four sessions:

- `dwarf_rock_blankwall`
- `dwarf_rock_moves`
- `dwarf_rock_firewall_low`
- `dwarf_rock_explosion`
- varbits 312 `dwarfrock_gold_boatman_met` and 314 `dwarfrock_met_engineer`
- the clue-helper dbrow

## Actions

`rsprox_actions.py` lists 455 rows across the four sessions
(`build/betweenarock_private/actions_475N.txt`). Every quest-named npc op,
loc op and use-on has a binding. For the loc ops, the ones not bound by name
are bound by category or by the mining and furnace dbrows. Coins on
`dwarf_blocked_passage` (4755 [627]) is the engine's "Nothing interesting
happens.", the same as ours. The generic rows (banks, the GE, spellbook
teleports, staminas, doors, ladders, the cellar chest, the GE trapdoor, the
mine carts) are listed but not diffed in this pass.

## Open

- **The brothers** (`dwarfrock_boatman_bruv1..3`). Their lines are ported, but
  their stage gates are unrecorded and the test does not drive them.
- **The puzzle's scramble rule.** The recorded starts are reproduced. The rule
  that scrambles an unrecorded start is a fit.
- **The puzzle's music restore.** Jagex sends midi silence and then the area
  song; ours sends only the jingle.
- **Rolad at stage 80**: the branches the recording does not reach.
- **The anvil's refusals** (no hammer, too few bars): wiki text.
- **Journal stages 40 and 110**: no recording opens the journal at those
  stages.
- **Generic interactions**: the generic action rows above were not diffed.
- **The Avatar's other forms.** The warrior and archer Avatars (melee or
  ranged builds) are unrecorded. Their cast and defend sounds are still the
  generic ones.
- **Scriptrun limit**: a book's close and page buttons cannot be pressed under
  scriptrun (DEFECTS row SCRIPTRUN-CLIENTSCRIPT-BOUND-BUTTONS). The test closes
  the book with `t.ui.close_modal()`, which is the packet the live button
  sends.

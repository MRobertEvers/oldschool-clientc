# Cook's Assistant against RSProx

**Recording:** index 4339, 2026-10-23, rev 241.1, world 337 (a normal world). The quest is the talk [143..178]: the recorder was handed the three ingredients in a trade [119..139] and gave them to the Cook on the spot. Bracketed ticks are this recording's unless a session is named.

**Also used**

| session | for |
|---|---|
| index 1702 [1920..2198], [7072..7095] (rev 227, Leagues) | the same pages; the mill and the egg. Text only, no timing taken from it alone |
| index 3164 [28..5342] (rev 232, normal world) | Mill Lane Mill: hopper, lever, bin, ladders, wheat, Millie's whole menu; the Cooks' Guild mill |
| index 3162 [11607..13050] (rev 232, normal world) | the dairy cow, with and without a bucket; Gillie's menu |
| index 4381 [562..565] (rev 241), 4523 [4264..4268] (rev 242), 230 [8602] | Milk at rev 241; Milk with no bucket and nobody near; Steal-cowbell before Cold War |
| index 4132 [32], 2827 [505], 1565, 2963 | the finished journal |
| index 4400 [165..181], 4454 [429..448] | the Cook after the quest |

No session starts the quest without the ingredients, talks to the Cook while it is under way, or opens its journal or overview before completion (index searches on varp 29, npc 4626 and the wiki's lines). Those pages are the OSRS wiki's `Transcript:Cook's Assistant`, `/Journal` and `Transcript:Cook (Lumbridge)`, word for word; their moods are unverified, and the scripts mark them `[wiki]`.

**Our run:** `test/quests/cooks_assistant.lua` (the recorded flow) 76 pass, 0 fail; `test/quests/_cook_branches.lua` (everything else) 104 pass, 0 fail; each under three names, scriptrun on a private pack. No live-client check was made.

**Where it came from:** a LostCity port. Of the recorded pages, eight were already right word for word (the greeting, "What's wrong?", "Yes, I'll help you." and the five from "You've brought me everything I need!" on); the rest were 2004 text or missing.

## Code

| file | what |
|---|---|
| `quests/quest_cook/osrs243/quest_cook.rs2`, `.constant`, `.varp`, `cook_journal.rs2` | every page, the hand-over, the completion, the range, the journal |
| `general_use/osrs243/windmills.rs2`, `windmills.constant`, `hopper.varp`, `general_use.varp` (shared) | the mill |
| `general_use/osrs243/dairy_cow.rs2`, `pickables.rs2` (shared) | the cow; the wheat |
| `areas/area_lumbridge/osrs243/millie_miller.rs2` (new), `quest_deathtothedorgeshuun/osrs243/dttd_tour_npcs.rs2` (shared) | Millie's menu, and its binding |
| `ladders_stairs/osrs243/ladders.rs2` (shared) | "Climb" on a middle ladder |

## Actions in 4339

| tick | action | verdict |
|---|---|---|
| [5] | welcome screen Play | the login, not content |
| [15], [23], [29] | Misthalin Mystery's rowboats | the shape matches. The way back landed at 3238,3142 in ours; recorded 3240,3142 (2/2): fixed |
| [43] | drink a stamina potion | generic, read against `inferno_potions.rs2`: the lines match; not diffed on the wire |
| [100], [115] | world map open and close | the client's |
| [119], [136], [139] | trade with another player | generic, not compared |
| [143], [154] | Talk-to Cook | this quest |
| [175] | close the scroll | generic; the level-up follows a tick later on both sides |
| [189] | log out | generic |

Teleports: the three boat rides above. Stances (`player_bas_spans.py`): none. Scenes: none; the only fades are the boats'. Ambience in the kitchen: none.

Npc types: `rsprox_npc_types.py` lists 41; the Cook is the only one of this quest. The nine it calls unscripted are the Lumbridge tutors, fishing spots and guides that stand about town.

Cache assets (`content_asset_inventory.py`, `cooksquest|qip_cook`): none unused by its count. `qip_cook_chicken_lay_egg` (3951) is only a record: no script of ours plays it and no session on the index does either.

## The talk

Our wire log against 4339 [143..178] (`wirelog_tells.py`, compared as a set, since the reader's pace differs): every page, head, mood, menu and box matches. What is left is the player's name, the tile the Cook stood on, the recorder's stamina countdown and his client's other frame.

| recorded | ours before | now |
|---|---|---|
| [145] "What's wrong?", "You're a cook, why don't you bake me a cake?", "You don't look very happy.", "Nice hat!" | row 2 was "Well you could give me all your money!" | recorded rows |
| [158..159] two pages, scared then sad | LostCity's wording | recorded |
| [159] "Start the Cook's Assistant quest?" Yes. / No. | "Yes, I'll help you." / "No, I don't feel like it. Sorry." | recorded |
| [162] the stage and "You've started a new quest" with the Cook's page | the stage a page early, no line | recorded |
| [163..166] "I have all of those ingredients on me already!" and three more pages | missing | added |
| [167] the double box, pot of flour and bucket of milk at 400 | a plain box, "You give some milk, an egg and some flour to the cook.", at the end | recorded |
| [168] the three taken on the box's click | taken at completion | recorded |
| [173] the last page's click: stage 2, the scroll, then the xp | after the box | recorded |
| scroll: "1 Quest Point", "300 Cooking XP" | a third row about the Cook-o-matic 100 | recorded |

The Cook wanders 3207..3209, 3214..3216 (65 views in ten sessions). Ours stood still at 3209,3215; now he spawns at 3208,3215 with `wanderrange=1`.

## Stages and vars

| var | recorded | ours |
|---|---|---|
| `cookquest` (varp 29) | 0 -> 1 [162], 1 -> 2 [173] | the same; `scope=perm`, `transmit=yes` |
| `mill_flour` (varbit 4920) | 3164: +1 [1961], [2225]; -1 [3351], [3419] | was never written; its varp was `temp`, `transmit=no`. Now kept and sent |
| `mill_showflour` (varbit 5325) | 1 at [1961], 0 at [3419] | the same |
| what the Cook has been given | nothing on the wire | `varp_torirs_cook_given`, three bits, server only |

The last one is needed because the wiki's journal strikes each ingredient out as it is handed in, and the wiki's Cook takes them one at a time. It also keeps the hand-over safe if the talk is cut between the box and the completion.

## The mill (3164; O is the op's tick)

| recorded | ours before | now |
|---|---|---|
| fill [1797..1800]: O the grain goes, O+1 seq 3572, O+2 the line and synth 2576 | seq `human_pickuptable`, a shorter line, no synth | matches (ours O = 100) |
| lever [2223..2227]: O the bin shows flour, O+1 seq 3571, lever loc 24967 for two ticks, synths 2400, 2579, 2400, "You operate the hopper. The grain slides down the chute." | no loc, no synth, LostCity's line | matches (O = 105, the lever back at 108) |
| lever, empty [1385..1388]: the line on O, the rest at O+1 | no loc, no synth | matches |
| Cooks' Guild [4810..4813], [5338..5342]: the same with no loc change; the same flour count | not bound | bound |
| bin [912] empty, [3206] no pot, [3351] a pot, [3419] the last pot: four lines, synth 2584 | other lines, no synth, one pot per lever | recorded lines; the bin counts |
| use a pot on the bin: [1689] "The flour bin is empty.", [3418..3419] filled at O+1 | "You haven't ground any flour yet." | matches |
| [1270] no grain: a box with the grain | a chat line | matches |
| Millie [28..252], [766..775], [869..882]: four options | she said nothing | every page |
| wheat [1625..1627]: O+1 seq 827 and the step, O+2 grain, synth 2581, spam line; back after 19 ticks (5/5) | no synth, 20 ticks | matches |
| ladders [1142..1146]: L+1 face, L+2 seq 828, L+3 the move | the same | matches |
| [1221..1228] "Climb" on the middle floor: "Climb up or down the ladder?" | climbed up without asking | asks |

The Gwenith, Outer Fortis and Aldarin mills carry the same varbit and ops and are bound to the same script. No recording works them, so their missing loc change is taken from the Cooks' Guild.

## The dairy cow

| recorded | ours before | now |
|---|---|---|
| 3162 [11609..11611], 4381 [563..565]: O the face, O+2 seq 2305, synth 372, the milk, "You milk the cow." | all on O, another line, no synth | matches (O = 142, milk at 144) |
| 3162 [11624..11634]: ten ticks of clicking, one bucket, two ticks after the last click | one a click | a weak queue, so a click restarts it |
| 3162 [11994..12001]: no bucket with Gillie three tiles off, six pages as "Gillie Groats the Milkmaid" | one chat line | the pages |
| 4523 [4268], 230 [8602]: no bucket, nobody near: "You'll need an empty bucket to collect the milk." | another line | recorded |
| 4523 [4264]: Steal-cowbell before Cold War: a box | "Nothing interesting happens." | the box |

Gillie's own menu was already right (Ides of Milk). She and Millie wander one tile from their spawns (28 and 8 views); ours was standing still and wandering 5.

## Ground items

Permanent spawns recorded and missing from ours, added: eggs at 3173,3306, 3177,3307, 3179,3305, 3180,3302, 3185,3278, 3227,3295, 3231,3301 and 3233,3300 (each in seven sessions or more), and the kitchen's second jug at 3211,3217 (4339, 4400, 4454, 4523).

## Journal

The nine finished rows match index 4132 [32] row for row. Under way it is the wiki's text; the row breaks are ours.

## Open

| what | what would settle it |
|---|---|
| Every page marked `[wiki]`: the other opening rows, "No.", the directions, the hand-in one at a time, the advice after Recipe for Disaster. Text from the wiki, moods guessed | a recording that starts the quest with nothing in the backpack |
| The order of the page and the taking when one ingredient is handed in | the same |
| The journal under way, and the overview's start text | a recording that opens them |
| "Hey, who said you could use that?" at the range: text from the wiki, mood guessed | a click on the range before completion |
| A full bin's two lines (from a LostCity source note of the OSRS lines) and the 30 cap (the wiki) | a recording that grinds 30 loads |
| How near Gillie must be to answer (6 tiles is a guess; recorded at 3) | Milk with no bucket from 4 to 10 tiles away |
| An egg's respawn time: 5 ticks in 22 of 24 cases, nearly all of them 1702, a busy Leagues world; ours was not changed | an egg taken on a normal world |
| The rating page ours opens after the scroll (interface 983). 4339 does not send it; 33 sessions on the index do. Shared code, not changed | reading what those 33 have in common |
| ~~`quest_cook_selftest.u.h` expects the bucket a tick early~~ Updated 2026-12-23 | done |
| The Cook, the lever and the bin on the real client | the coordinator's client check |

# Murder Mystery against RSProx

**Recording:** index 4441 (rev 241.1, 2026-10-30, world 369): the whole quest, from the first visit [139] to the scroll [2308]. The recorder was combat 46. The culprit was **Anna**. Bracketed ticks are this session's.

**Passers-by at the mansion:** index 4442, 4443, 4449, 4450 (rev 241), 3126, 3129 (rev 232) and 358 (rev 230). They all finished the quest long ago, so they give npc movement and the dog only. No other session on the index plays the quest or talks to these npcs.

**Our runs** (scriptrun, private packs, 2026-12-23):

| test | what | result |
|---|---|---|
| `test/quests/murder.lua` | the recorded walk, on whichever culprit it rolls | qa 156/156, kx 147/147, zm 155/155 (rolls 3, 2, 6); also green as ab, dv, ny, ur (rolls 5, 2, 1, 6) |
| `test/quests/_murder_branches.lua` | all six culprits to the scroll, every answer, every accusation, the refusals | 1152/1152 under qa, kx, zm |

No live client was run (the coordinator's step).

**Source of the text:** 207 of the 209 distinct recorded pages and boxes are in our scripts verbatim with their mood, and 326 of 326 pages of the quest's npcs match per speaker. The two others are shared content (the range's box, the Mysterious Old Man). Everything no recording holds is the OSRS wiki's `Transcript:Murder Mystery`, marked **unverified** below and `[wiki]` in the scripts.

## Code

| file | what |
|---|---|
| `quest_murder/osrs243/murder_guard.rs2` | the guard, the roll, the two suspect menus, the case, the completion |
| `anna..frank.rs2`, `hobbes, louisa, mary, donovan, pierre, stanford.rs2`, `gossip.rs2` | the suspects and the staff |
| `quest_murder_window.rs2` | thread, flour, flypaper, dog gate, the address form |
| `quest_murder_barrels.rs2`, `_prints.rs2`, `_poisonproof.rs2` | the evidence |
| `sinclair_mansion.rs2` (new) | the walk-through front door, the drawers |
| `sinclair_guard_dog.rs2`, the `.npc` records | the bark, who wanders |
| shared: `poison_salesman.rs2`, `door_procs.rs2`, `maplink_landings.dbrow`, `questpoints.rs2`, `search_generated.rs2`, `m42_55.spawn` | see each section |

## Stages and vars

| var | recorded | ours before | now |
|---|---|---|---|
| `murdersus` (195) | 0 -> 1 with the stage [294]; 1 -> 0 with the completion [2308] | `transmit=no`, never sent | sent, same two ticks |
| `murderquest` (192) | 0 -> 1 [294], 1 -> 2 [2308], after `murdersus` both times | after the page / a queue | same tick and order |
| evidence and poison progress | nothing sent | `varp_torirs_murder_evidence`, `_poisonproof_progress` (perm, unsent) | unchanged |

Both quest varps are `scope=perm`.

## The culprit

`murdersus` holds the roll, rolled once on accepting. The recording fixes 1 = Anna. The other five follow the same alphabetical table, whose order the salesman himself recites ("Anna, Bob, Carol, David, Elizabeth and Frank", [1873]).

| roll | culprit | thread | silver item, print | poison story | untouched place |
|---|---|---|---|---|---|
| 1 | Anna | green **[587]** | necklace, a **[1631]** | the compost **[2203]** | compost heap **[2218]** |
| 2 | Bob | red | cup, b | the beehive **[2171]** | beehive |
| 3 | Carol | red | bottle, c | the drain **[2068]** | drain |
| 4 | David | green | book, d **[1728]** | the spiders **[2054]** | spiders nest |
| 5 | Elizabeth | blue | needle, e | the mosquitos **[2124]** | fountain |
| 6 | Frank | blue | pot, f | the crest **[2045]** | Sinclair Crest |

Bold is recorded. The rule reproduces every recorded instance:

- Green thread for Anna [587].
- `printa` on the unknown print matches: "The finger prints are an exact match to Anna's." [1650].
- After Anna's own answer [2203] the compost is "teeming with maggots" [2218], and David's nest, an innocent's, smells of poison [2249].
- The guard's boxes name Anna, "her" and "the compost heap" [2299..2305].

**Unverified (wiki / LostCity only):** that 2..6 are Bob..Frank in that order, the five other thread colours, the five other proof texts, the mismatch box, and every culprit's line about a thread of their own colour (the recorder was not carrying the thread when he showed it to Anna [1366]). That the six rolls are equally likely is assumed.

## Actions (`rsprox_actions.py`), every row

| action | verdict |
|---|---|
| Gossip, the guards, the twelve suspects and staff (opnpc1) | this quest, sections below |
| `murderweapon`, `murderpot2`, `murderthreadg`, `kr_clue_form` (opobj3) | the evidence |
| `murderwindow`, `murderbarrela..f`, `murdersacks`, `flourbarrel`, `murdercompost`, `murderdrain`, `murderweb` (oploc2) | the evidence |
| use-on: flour on dagger / necklace / book, paper on each, print on print | the evidence |
| `kr_mansion_double_door_l/r`, `kr_sin_poshdoor(open)`, `kr_sin_poordoor`, `murder_qip_metalgate*` | doors: fixed |
| `murder_qip_spiralstairs(top)` | stairs: landing fixed |
| `kr_sin_drawers_up/left/right` (Open) | **did nothing in our tree**: fixed |
| `kr_sin_drawers_*_open` (Search), `kr_sin_dairy_churn`, `kr_sin_range` | matched |
| `kr_sin_bookcase4a/4b/3b` | wording and timing fixed |
| drops of the pot, dagger and thread (22) | matched: synth `put_down`, private for 300 ticks |
| `poh_tablet_camelotteleport` [46], [1800]; `kr_bankbooth`, bank clicks | generic, covered by `teleport_tablets.lua`; not re-audited |
| `foresters_bartender` [1839] | generic; its pages match |
| `poison_salesman` [1862..1900] | this quest |
| `macro_mysterious_old_man` [2005] | random event, not this quest |
| `potato`, `wheat` clicks, `kr_poshdoor` [1858] | walked away or generic |
| 3dose stamina [1947], bug report, tabs, logout | the recorder's own |

**Teleports:** ten rows. Two are the Camelot tablet; the other eight are the staircase, below.

**Npc types (56):** 0 quest-named types without a script. The mansion's 15 are in the movement section. The rest are Seers' Village and road npcs, plus the Mysterious Old Man.

**Stances:** only the normal one, over the whole session. **Scenes:** none (no camera, copy, fade or `cutscene_status`); a `no` row is in `docs/quests/CUTSCENES.tsv`. **Fights:** none. **Unused cache assets:** none named after the quest.

## Sections

### Start [288..296]

| recorded | ours before | now |
|---|---|---|
| menu "Start the Murder Mystery quest?", "Yes." / "No." | "Sure, I'll help." / "You should do your own dirty work." | copied |
| [294] roll, stage, "You've started a new quest: @q_mes@Murder Mystery</col>" with "Thanks a lot!" | no line, stage before the page | copied |
| no combat-level warning | none | matched |

"No." is the wiki's text (unverified).

### Suspects and staff [304..2203]

| recorded | before | now |
|---|---|---|
| the family's first option "Who do you think **was** responsible?" (the staff's says "is") | "is" for all twelve | copied |
| the thread option stays with the thread dropped ([744], dropped [741]) | same | matched |
| the poison option after the salesman's answer ([2026], [2042]) | same | matched |
| "devestated" (Louisa [523]) | "devastated" | copied |
| Donovan "...who came to the door the other day..." [2116]; Hobbes "...would have been" [2031] | both cut off at the 200-character echo | copied |
| six moods (Hobbes twice, Louisa, Stanford twice, the salesman) | wrong | copied |
| forced line breaks | in 20-odd pages and boxes | removed |

Unrecorded, wiki text: Donovan's first three answers, David's alibi and thread, Frank's thread, Louisa's and Stanford's poison answers, Gossip's sons, daughters, house and three of his five hints.

### Guard [1318..1327], [1553..1562], [2010..2015], [2282..2307]

| recorded | before | now |
|---|---|---|
| thread only: straight to "I have proof that it wasn't any of the servants!" | same | matched |
| all three proofs: 18 pages and boxes | same but "in RuneScape and" | "in Gielinor, and" |
| [2307] on the "You hand over all the evidence." click: eleven items gone, the reward page | same | matched |

The eleven accusations and the print and poison proofs alone are wiki text (unverified).

### Completion [2308]

| recorded | before | now |
|---|---|---|
| on the reward page's click: coins, `murdersus`, `murderquest`, qp, the line | a queue, stage first | same tick, same order |
| "You have solved the Murder Mystery!", dagger at zoom 400, 78,128 | "You have completed...", a coin | copied |
| "3 Quest Points", "1,406 Crafting XP", "2,000 Coins" | "1406 Crafting XP", "2000 coins" | copied |
| jingle 153 | 154 (by difficulty) | 153 |

### Evidence

| recorded | before | now |
|---|---|---|
| dagger, pot: added with their box at L+1, the ground item stays; a dropped one can be taken again and still times out ([760], [768], [1059]) | same | matched |
| "I already have the poisoned pot." [828] | same | matched; the separate "in my bank" line (LostCity only) removed |
| window: face L+1, box L+2, thread on the click [585..587]; later "You have already taken the thread." [667] | same | matched |
| barrels, sacks: box at L+1, the item on the click or with the last box | same, broken lines | matched |
| flour barrel: three lines, the first "A barrel full of finely sifted flour." [1423] | two | three |
| "...on the murder weapon." "The murder weapon is now..." [1429] | "murderweapon" | copied |
| dusted item in the flour's slot, empty pot in the item's ([1429], [1629], [1684]) | the other way round | copied |
| any other print pairing: "Nothing interesting happens." ([1732..1742]) | same | matched |
| the address form: read on the floor, not picked up [1540], [1546] | picked up | copied |
| `kr_clue_note` on the study floor (2746,3580), in all six zone sends | absent | spawned |

Added from the wiki (unverified): Break on the window, flour on the pungent pot, the silver pot on the flour barrel, the thread falling to the ground with a full pack.

### Poison salesman [1862..1900]

After he has named his buyers, a talk opens straight on the menu ([1877], [1894]); ours greeted every time. Fitted on two talks after one greeting. Asking him again no longer resets the poison progress.

### Journal

| state | recorded | verdict |
|---|---|---|
| started | [300] | "interrogate everybody" (ours said "investigate"); the rest matched |
| thread, dagger, pot found | [1331], [1566], [1790] | matched |
| poison proof found | [2243] | matched |
| not started, complete | never opened | LostCity's text, **unverified** |

### Doors, stairs, furniture

Offsets are from L, the last step. Ours are from a scratch drive's tick log.

| recorded | before | now |
|---|---|---|
| front door (11 passes): L+1 both slots `inviswall`, the open leaves one row in, `door_open` 62, the player stepped across; back two ticks later | swung open and stayed | same tick, locs, rotations and sound |
| `kr_sin_poshdoor` 81 open (33), 80 shut (4) | 62 / 60 | 81 / 80 |
| yard gate 69 open (2), 68 shut (1) | 62 / 60 | 69 / 68 |
| `kr_sin_poordoor` 62 | 62 | matched |
| stairs: face L+1, teleport L+2, landing 2736,3580 from 2736 or 2737 (4 up, 4 down) | landed on the same x | lands on 2736; the way down from 2737 is inferred |
| drawers: L+2 `human_openchest` + synth 64, open a tick later, shut after 299 ([565] -> [864], [1077] -> [1376]) | no script | copied through the shared `open_drawers`; the four unclicked drawers by family |
| bookcases: both lines at L+2 | the second two ticks later | the shared `search_bookcase` |

### Npc movement and npc info

| npc | recorded box (steps) | before | now |
|---|---|---|---|
| Pierre | 2745..2754, 3571..3581 (379) | stood still | wanders 5; same box |
| Donovan | 2740..2747, 3575..3581 up (55) | stood still | wanders 5 |
| Stanford | 2726..2732, 3574..3582 (295) | wanders 5 | same box |
| outside guard | 2741..2742, 3557..3567 (411) | wanders 5 | same box |
| guard dog | 2748..2751, 3578..3582 (312) | wanders 5 | same box |
| Hobbes, Louisa, Mary, Gossip | inside range 5 of the spawn | wanders 5 | matched |
| the six Sinclairs, the two house guards | never move | still | matched |

- **The dog's bark:** 35 recorded "BARK"s (4441 and the passers-by). The 19 gaps seen without a break run 21 to 51 ticks. Ours had `timer=0`, so it **never barked**, and a 1..40 roll behind it. Now 21..51: 97 barks in one run, 21..51, mean 37.
- **Block kinds:** the recording sends only facing (player, reset) and the dog's say for these npcs, and ours sends the same kinds. The outside guard's facing (2 recorded) is not exercised, because the test starts from the hall guard.
- **Multinpc stances:** all seven shells are the same as their rungs.

## Open

| # | what | what would settle it |
|---|---|---|
| 1 | Everything marked unverified above: rolls 2..6, their threads, proofs and lines | a playthrough with another culprit |
| 2 | David's "poison alone" box. The wiki has "the mosquitos at the fountain" for him and nothing for Elizabeth; ours keeps LostCity's table (that box for Elizabeth, "the spiders nest" for David) | a recording of David's |
| 3 | The journal turns to "indisputable evidence" on the poison proof alone. [2243] had all three proofs, so it cannot tell that from "all three" | a journal opened with the poison proof but no print |
| 4 | The not-started and complete journals | a recording that opens them |
| 5 | Whether the salesman skips his greeting because of his answer or because of any earlier talk | a second talk without asking who bought |
| 6 | ~~Cows never moo~~ Fixed 2026-12-23 world-wide: `flavour_text/cows.rs2`, timer 70..89 ticks measured over 242 sessions, `test/quests/_cow_moo.lua` | done |
| 7 | Taking the study's `kr_clue_note` before King's Ransom uses the default pickup; nobody clicked it | a recording |
| 8 | Not run: the live client. The front door, the two wanderers and the thread shown in the pack have no photograph | the coordinator's client pass |
| 9 | In the branches run, which moves by `::tele`, Louisa never steps back onto 2734,3581 after the player was put there; in the main run, on foot, she does. It looks like the cheat leaves the tile marked occupied; not traced | an engine check of `::tele` and npc collision |

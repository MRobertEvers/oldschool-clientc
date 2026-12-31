# Jungle Potion against RSProx

**Recording:** index 4443, recorded 2026-10-30, rev 241.1, world 369 (a normal world). The whole quest: the overview [67], Trufitus [453], the start [486], the scroll [1348]. The recorder had Herblore 11 and combat 46. Bracketed ticks are 4443's unless another index is named.

**Other sessions used:**

| index | rev | used for |
|---|---|---|
| 1859 (Leagues V), 1138 (Leagues VI) | 227, 237 | snake weed farming at Herblore 99: search cadence, roll, regrowth |
| 3013 | 231 | the scorched earth on a finished account [1747..1849] |
| 211, 1830 (Leagues V), 1099 (Leagues VI) | 227, 237 | the cave's landings; 1099 also the villagers at login |
| 4504, 4573 | 242 | Trufitus after the quest; the ten villagers at login and their walking |

**Code:** `areas/area_karamja/osrs243/trufitus.rs2` (the Jungle Potion labels only), `quests/quest_junglepotion/osrs243/quest_junglepotion_locs.rs2` and `junglepotion_journal.rs2`. The Shilo Village and Tai Bwo Wannai Trio arms of Trufitus are unchanged.

**Tests** (scriptrun, private pack, 2026-12-23): `test/quests/junglepotion.lua` 165/165 and `test/quests/_junglepotion_branches.lua` 92/92, each under run names `qa`, `kx` and `zm` (three different npc seeds). `test/quests/tbwt.lua` 285/285. The live client was not run.

## Action inventory (`rsprox_actions.py`)

| action | verdict |
|---|---|
| quest list, overview and journal (19 list ops, 9 closes) | this content: "Journal" |
| opnpc1 trufitus x13 | this content: "Trufitus" |
| oploc2 `snake_vine_full` x5, `rogues_purse_cave_full` x2 | this content: "Vine and wall" |
| oploc2 `ardrigal_palm_full` x3, `sito_soil_full` x2, `volencia_moss_rock_full` x2 | this content: "Palm, earth, rock" |
| oploc2 `pothole_cave_entrance`, oploc1 `jp_caverocksout` | this content: "The cave" |
| clean the five herbs x10 | shared herblore: lines fixed, "Shared fixes" |
| `teleportscroll_taibwo` read [335] | refused; ours teleported: fixed, "Shared fixes" |
| opnpc1 `samoyed_wander_multi` x3 | A Ruff Situation's stray dog, not this quest: Open 5 |
| captain Barnaby's fare and crossing [363..375], gangplank | generic: compared by reading `captain_barnaby_ferry.rs2`; line, jingle 171, fade and the 2775,3233,1 landing agree |
| Varrock and Ardougne tablets, glory (worn op, Karamja) | generic, audited in `test/magic`; shapes here are the usual ones |
| welcome screen, doors [6..11], bank, Grand Exchange, eating, drinking, decanting, drops, prayers, equips, logout | generic; not re-audited |
| fighting jogres and harpie bug swarms | generic npcs: two sounds and one seq fixed, "Shared fixes" |

## Teleports

| tick | from -> to | cause | ours |
|---|---|---|---|
| [1142] | 2824,3120,0 -> 2830,9520,0 | the cave's second box, on its click | same (also 211 [2639], 1830 [11664], 1099 [16306]) |
| [1270] | 2830,9522,0 -> 2823,3120,0 | the climb out's box, on its click | same (also 211 [2703], 1830 [11694]) |
| [81], [252] | -> 3213,3425 / 3213,3424 | Varrock tablet | generic |
| [178] | -> 2918,3176 | glory, Karamja | generic |
| [349] | -> 2661,3301 | Ardougne tablet | generic |
| [369], [375] | -> 2775,3233,1 -> 2772,3234,0 | Barnaby, the gangplank | generic |

## Npc types, stances, scenes

- `rsprox_npc_types.py`: 145 types. This quest's are Trufitus and, from the completion on, the `tbwcu_*_multinpc` villagers (three enter view at [1348]). The rest are Varrock, Ardougne, Brimhaven and jungle residents, sailing npcs, and other players' pets.
- `content_asset_inventory.py --unused` over the quest's names: nothing unused, no switch never written. It did not catch the villagers' switches, which carry other names (`chat_*`); the completion packets did.
- Stances (`player_bas_spans.py`): none; the quest never changes one.
- Scenes: none. No `cutscene_status`, camera line or copy. The one fade is Barnaby's crossing. `docs/quests/CUTSCENES.tsv` has the row.

## Stages and vars

| var | value | goes out with |
|---|---|---|
| 175 `junglepotion` | 0->1 | "That is excellent Bwana!", with "You've started a new quest: @q_mes@Jungle Potion</col>" [486] |
| | 1->2, 3->4, 5->6, 7->8, 9->10 | the find's box [592], [781], [905], [1004], [1176] |
| | 2->3, 4->5, 6->7, 8->9, 10->11 | the hand-over box [720], [851], [966], [1063], [1336] |
| | 11->12 | the click on "Trufitus shows you some techniques" [1348] |
| | 12->13 | the last page's click after the quest (4504 [470]) |
| 892..901 `chat_sharimika` .. `chat_rion` | 0->1, all ten | the completion [1348] |
| 887 `villagers_visible` | 0->1 | the completion [1348] |

Ours now writes every row on the same packet. 175 was already `perm`, sent. **The ten villagers were missing from our game.** Each is a multinpc shell already spawned in Tai Bwo Wannai and hidden while its varbit is 0. Nothing wrote those varbits, and their base words (`tai_bwo_villagerchat`, `tai_bwo_cleanup`) were `temp`, `transmit=no`. Now both are `perm`, `transmit=yes`, and `~junglepotion_villagers_return` writes them at the completion, in `::complete`, and at login for accounts that finished earlier. All ten walk within 5 tiles of our spawn rows in the recordings (296 views across 4443, 4504, 4573 and 1099), which is what their records say.

## Trufitus

All 68 recorded pages and boxes are in the scripts verbatim with their moods (checked mechanically).

| recorded | ours before | now |
|---|---|---|
| [483] "Start the Jungle Potion quest?" straight after his third page | a 2004 menu ("Hmmm, sounds difficult..." / "It sounds like just the challenge for me.") first, then the question | the question alone |
| [486] stage and "You've started a new quest" line with the page | no line | both, same tick |
| "bring it to me. I will then give you details" [482], "grows near vines" [487] | 2004 wording | copied |
| "Greetings Bwana, have you been successful..." neutral | happy | neutral |
| "Rogue's Purse", and "You give the Rogue's Pursee to Trufitus." [1336] | "Rogues Purse" | copied, Jagex's misspelling too |
| one string per page, wrapped by the client | forced breaks in most pages | removed |
| [1346] talking again at stage 11: the box at once | same | same |

[unverified], from the wiki transcript with our moods: the "What does Bwana mean?" branch, the "No." answer, the missing-requirement box and where it falls, the combat-level box, the empty-handed, grimy, not-fresh and wrong-herb answers, and four of the five repeated clues.

## Vine and wall

The old scripts granted the herb on the op tick. The wall always succeeded; the vine showed "You find nothing this time.", which no recording sends.

| vine, from the search at T | recorded | ours |
|---|---|---|
| line (spam), walked to it | L+2, with the first search | [118], [133] |
| line, standing beside it | on the click, the search one tick later ([608], [609]) | [88], [89] |
| search: `human_openingchest_mid`, synth `search_vine` | T | T |
| roll: synth again | T+10 | T+10 |
| next search after a miss, no line | T+11 | T+11 ([133], [143], [144], [154]) |
| find | T+10: stage, box, `snake_vine_empty`, herb | same |
| ended by opening the quest list [603] | search stops, no `busy` | a weak queue; the test walks away and gets nothing |

**Rate.** Mod Ash (wiki): 4% at Herblore 1, 86% at 99. We use low 9, high 219 over 256, the wiki's own chart. Recorded: 24 of 26 rolls at 99, 3 of 9 at 11 (12% expected).

**Wall** ([1156..1176], [1184..1250]): line on L+2 with the synth twice and the seq cleared; then a roll every 4 to 11 ticks. A miss plays `human_pick_wall_middle` and the synth; the find plays `human_pick_wall_end` with no synth. The ten recorded gaps are 4, 7, 7, 8, 8, 10, 10, 10, 11, 11. Ours draws 4..11 evenly: **fitted to those ten**. The roll is the vine's: 2 of 10 recorded (Open 1).

## Palm, earth, rock

Line, box, herb and empty loc all on L+1, and always a find (6 of 6 here, plus 3013 [1750]). Ours already found every time; the line is now spam, as sent.

**Regrowth:** 99 ticks after the find for every return seen (1859 [12444] -> [12543], [12458] -> [12557], [12500] -> [12599], [12612] -> [12711]; 1138 [1867] -> [1966], [1881] -> [1980], [1896] -> [1995]; earth 3013 [1750] -> [1849]). Ours: 99 on all six in the test's tick log (it was set to 100).

## The cave

Pages, question and both landings matched before; the box texts are unchanged. "You decide to stay where you are!" is the wiki's.

## Completion [1348]

| recorded | ours before | now |
|---|---|---|
| 175 = 12, ten villager varbits, `villagers_visible`, qp, the line, scroll, jingle 153, all on the box's click | a queue; xp and scroll first, the stage last; no villagers | recorded order, same tick |
| scroll icon `marentill`, "1 Quest Point", "775 Herblore XP" | icon `coins` | copied |
| jingle 153 (`quest_complete_2`) | 154, by difficulty | 153 |

## Journal

Recorded at stages 1 [491], 2 [604], 3 [737], 5 [863], 7 [978], 9 [1069] and 11 [1342]; ours now sends those rows with Jagex's own tags. Differences found: the 2004 text wrapped its own colours, and a grimy herb kept the "I need to pick" row (Jagex sends three rows and stops [604]). Before the start the shared journal already opened the overview [67], with the recorded start text.

[unverified], from the wiki: the rows with a cleaned herb in the pack, stages 4, 6, 8 and 10, and the finished journal.

## Npc info

| | recorded | ours |
|---|---|---|
| Trufitus's block kinds | `[facing]` only | `[facing]` only; no kind missing |
| his walk | 2806..2812 x 3084..3088 (28 views, 187 steps) | `wanderrange` 5 also reached x 2805; now 3, three tiles from his spawn, which is that box |
| facing the player | from the page, reset once the player is over a tile away | engine, same |

## Shared fixes

| what | recorded | was |
|---|---|---|
| cleaning any herb | spam "You clean the Grimy snake weed." (2,294 cleans, 20 herbs) | 2004 lines, as game messages |
| cleaning below the level | "You need level 25 Herblore to clean the Grimy ranarr weed." (11) | two 2004 lines |
| jogre attack sound | `moss_giant_attack` 449 (58 swings) | 448 |
| harpie bug swarm attack | seq `slayer_harpie_hit`, synth `harpiebugswarm_attack` 2743 (9 of 9) | silent, no seq |
| Tai Bwo Wannai scroll before the Trio [335] | "You need to complete the Tai Bwo Wannai Trio quest before you can teleport to the jungle." | teleported |

## Open

1. **The wall's roll rate and gap.** Ten rolls at one level. A session searching several cavern walls, ideally at another Herblore level, settles both.
2. **Every line marked [unverified] above.** A session that takes the branch settles it: the start refused or without Druidic Ritual, each herb asked for empty-handed or grimy, and a source searched before its stage or with a full pack (those three lines are LostCity's). Also whether Trufitus keeps a herb the player did not pick.
3. **The villagers on the client.** They are sent and walk on our wire; no client run or photograph was made in this pass. Eight of the ten have no Talk-to script (Tai Bwo Wannai Cleanup content; 4573 [3587] and [4862] record two of them).
4. **The C selftest** (`src/torirsserver/torirs_server_world_selftest.c` 59538..59700 and `test/quest_junglepotion_selftest.u.h`) expects the vine's herb without the ten-tick search and names the removed `junglepotion_quest_complete` queue. It was not run and needs updating.
5. **The stray samoyed** [1049]: "@mes_hl_red@You have nowhere to send this lost dog..." (2 of 2, same session). Ours has no script for it. Which A Ruff Situation state changes the answer is not recorded here.
6. **Trufitus walking on during a page** ([1058], one step after the op): our chat stops him (engine, as in the Trio's page).
7. `zombiequeen.lua` (118 pass, 93 fail) and `zogreflesheaters.lua` (91 pass, 84 fail) fail under scriptrun. Both give the same counts and the same first failures on a pack compiled before these edits, so they are not from this change. Not investigated.

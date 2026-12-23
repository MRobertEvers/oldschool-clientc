# Druidic Ritual against RSProx

**Recordings.** Index **4376** (rev 241.1, world 631, a normal world, 2026-10-25) is the whole quest: Kaqemeex [190] to the scroll [457]. The recorder was combat 28. Other sessions used:

| index | what it adds |
|---|---|
| 3114 (rev 232) | Kaqemeex after the quest, at 99 Herblore: the lesson again and the cape, every branch of the sale [10466..12123] |
| 3232 (rev 233) | Sanfew after Eadgar's Ruse: the serum, the goutweed, "Sanfew grunts." [2421..3074] |
| 4635 (rev 242) | Sanfew's menu after the quest and before Eadgar's Ruse [3292] |
| 4421, 4464 (rev 241), 3233, 3262, 1686 | the cauldron room's door and suits |
| 20 sessions | Tegid's washing sound |

**Our run.** `test/quests/druid.lua`, scriptrun: 114/114 rows PASS under three names. It keeps a tick log. "Ours" ticks below are from the run named `rsxq_druid`. Bracketed ticks are recordings.

**Tools.** `rsprox_actions.py`, `rsprox_npc_types.py`, `player_bas_spans.py`, `content_asset_inventory.py`, `rsprox_pages.py`, `rsprox_interact.py`, `rsprox_npcinfo.py`, `npc_routes.py`, `npc_block_inventory.py --ours`, `ticklog_npc_timeline.py`, and the scriptrun wire log.

The old port was LostCity's 2004 script patched from the wiki. The stage machine was right. The words, the start, the hand-in, the reward, the door's suits and both druids' movement were not.

## Actions

| first tick | action | verdict |
|---|---|---|
| [35] | Falador tablet, Break | generic. Same shape as `teleport_tablet.rs2`; landed 2966,3378, inside its 3x3 round 2965,3378. The test uses it |
| [43] | wield adamant scimitar | the recorder's kit |
| [48..102] | bank booth, withdraw the meats and cheese, deposit cheese | generic bank; not diffed here |
| [95], [101] | quest list, opens Witch's House's overview | another quest's journal. This quest's journal is never opened |
| [145] | stamina potion | the recorder's kit |
| [167] | `membergatel` 2935,3451 | recorded as a swing; ours is still a walk-through. **Open**, engine-wide decision (merlins_crystal.md) |
| [190], [450] | Kaqemeex | "Start" and "Finish" below |
| [247], [392] | `spiralstairs` 2898,3428 | L+2 teleport, no anim. Ours the same |
| [256], [399] | Sanfew | "Sanfew" below |
| [271], [407] | `spiralstairstop` | same |
| [288], [369] | the dungeon ladder, down and up | L+2 `human_reachforladder` (828), L+3 the move, both ways. Ours the same |
| [306] | Protect from Melee | the recorder's kit |
| [310] | `taverley_dragon_jumpup` 2887,9823 | a click changed on the next tick, nothing answered |
| [312..320], [352] | the cauldron room's door | "The door" below |
| [330..348] | cheese, then the four meats on the cauldron | "The cauldron" below |
| [462] | close the scroll | generic |

**Teleports:** the tablet [39] and six ladder and stair moves [253] [274] [296] [375] [397] [409]. Every landing tile is ours.

**Stances:** `player_bas_spans.py` prints none. **Scenes:** none. There is no `cutscene_status`, camera line, fade or copy; the only modal is the scroll. `CUTSCENES.tsv` has the row.

**Npc types** (68 added in the session): the quest's are `kaqemeex`, `sanfew` and `suit_of_armour`, all scripted. The five not scripted are town dressing and two seasonal strays: `sailing_charting_mermaid_guide_3`, `xmas24_straydog_final`, `xmas24_yorkie_final`, `banker2`, `deadman_banker_grey_north`. None of them speaks or acts. `content_asset_inventory.py --unused` over the quest's own names prints 0.

## Stages

`druidquest` (varp 80) is `scope=perm`, `transmit=yes`.

| value | goes out with | ours |
|---|---|---|
| 1 | [204] the click on "Okay, I will try and help.": the stage, "You've started a new quest: @q_mes@Druidic Ritual</col>", "Excellent. ..." | same |
| 2 | [266] the click on "Each meat has to be dipped...", with the menu | same |
| 3 | [402] the click on "Thank you so much adventurer!...", with the last page and the four meats gone | same (was a click early, before the page) |
| 4 | [457] the click on the lesson's last page, with the scroll | same (was two pages and a queue later) |

## Pages

Every recorded page is compared by its text with Jagex's line breaks, by its mood and by its menu order.

| session | pages and menus | matched |
|---|---|---|
| 4376 | 35 | 35 |
| 3114, Kaqemeex | 50 | 48. The other two are "Very well, thank you." and its answer, in the script and not driven by the test |
| 3232, Sanfew | 31 | 31 |

### Start [190..205]

| recorded | before | now |
|---|---|---|
| after the lore, the menu "Start the Druidic Ritual quest?" Yes. / No. | a message box with that text, then an untitled menu | the titled menu |
| "Okay, I will try and help." | "Yes." | copied |
| "...my fellow druid, Sanfew, who is working on the purification ritual. He knows what is required to complete it." | "...my fellow Sanfew ... He knows better than I what..." | copied |
| the "started" line | none | sent |
| combat below 10 (not recorded, the recorder was 28) | an invented box with its own Yes / No | Jagex's standard box, then the one menu [unverified] |

### Sanfew [256..269], [399..409]

| recorded | before | now |
|---|---|---|
| "Actually, I don't need to speak to you." in the menus | no comma | copied |
| "Sanfew grunts." (3232 [3074]) | "Sanfew grunts" before the hand-in | the recorded line everywhere |
| hand-in: question, "Yes, I have all four now!", "Thank you so much adventurer!..." | "Well hand 'em over then lad!" between them | deleted |
| the serum talk, and the three-entry menu after Eadgar's Ruse | missing; "Have you any more work" took the goutweed | added |

### Finish [450..463]

| recorded | before | now |
|---|---|---|
| the lesson is ten pages; "Mix these ... Drink this potion to increase your Attack level." is one page | eleven, that one split in two | ten |
| the quest completes on the last page's click | "Good luck..." and "Thanks for your help." first, then a queue | on the click |
| scroll: 4 Quest Points, Access to the Herblore Skill, 250 Herblore XP; `marentill` at zoom 400, 78,128 | "250 Herblore XP" first, "The Herblore skill is unlocked", `guam_leaf` | copied |
| song 147 cut, jingle 152 | jingle by difficulty (154) | 152 |

Our completion also opens the quest-rating box (`quest_rating`, interface 983), recorded in index 4682. Index 4376 has none.

### Kaqemeex after the quest (3114)

The cape was missing. The sale is now the recorded one: no coins [12029], no room [11688], the offer refused [11792..11804], bought [12116..12122] with the coins gone and the cape and hood arriving on the last page. A player with more than one 99 gets the trimmed cape, as the recorder did. The repeated lesson ends "Good luck with your Herblore practices, and a good day to you." Which refusal comes first with neither coins nor room is a guess (coins). The menu below 99 and the replacement hood are the wiki's [unverified].

## The door [312..364]

| recorded | sessions | before | now |
|---|---|---|---|
| press 1: the suit on the pressed leaf's side wakes: south for `cauldrondoor_l`, north for `cauldrondoor` | 4376, 4421, 4464, 3233 (south); 3262 (north): 5/5 | always south | by leaf |
| "Suddenly the suit of armour comes to life!" on press 1 only | 5/5 | same | same |
| press 2: the other suit, no line; press 3 opens | 5/5 | same | same |
| the standing suit goes (`loc_del`, shape 10, rotation 1) as the npc is added on its tile, facing south | 5/5 | the statue stayed under the npc | goes |
| the statues and npcs are everyone's: 1686's recorder never pressed the door and is sent both `loc_del`s and the npcs | 1 | private to each player | public |
| both back on their stands 818 ticks on; still awake at 490 | 3233 [2678], 4421 [973] | | 500 ticks, LostCity's number, between the two |
| open: `inviswall` in both slots, inactive leaves west (rotations 3 and 1) for 2 ticks, the pressed leaf first, synth 71, the step onto the door's tile | 7/7 | fixed order | pressed leaf first |
| `[facing] type=reset` with the step | 5/5 in rev 241 | the face to the door stayed a tick longer | reset |
| out: from the door's tile to the tile west, same packets, no suit wakes | 4376 [354], 3233 [2678] | same (marked unrecorded) | same |

Ours, on the tick log: press 1 [168], press 2 [169], open [171], locs back [173], out [191].

**The suits' walk.** Each faces its waker the tick after it is added. The one standing diagonal to the player waits for the player to move, and the other steps at once (4376, 4421, 4464, 3262). Ours matches up to the door. The first suit then stops at 2887,9830 where the recorded one goes on to 2888,9830 at door+2. That is an engine defect, first in the Open list.

**Damage.** No recorded suit plays an attack or lands a hit in any of the six sessions. Ours uses the cache's levels and hits 0..3 (the wiki's max is 3). Its attack, defend and death sequences and sounds are the record's [unverified].

## The cauldron [330..349]

| recorded | before | now |
|---|---|---|
| cheese: the face and "Nothing interesting happens.", the tick after the last step | same | same |
| a meat: the face, "You dip the raw <meat> in the cauldron." and the enchanted meat **in the raw one's slot**, on one tick; no anim, no sound | removed, then added to the first free slot | `inv_setslot` |

A raw meat at any other stage answers "Nothing interesting happens." [unverified].

## Npc info

| npc | block | recorded | ours |
|---|---|---|---|
| Kaqemeex | movement | 16 lives over the 12 cached sessions that hold either npc, 61 steps, all inside 2924..2926, 3485..3487; spawn 2925,3486 | `wanderrange` 5 -> **1** |
| Sanfew | movement | 4 lives, 112 steps, 2896..2901, 3425..3431; spawn 2897,3426 | stood still -> **wander, 5** |
| both | `[facing]` | the player from the second page, `type=reset` when he leaves | same (engine) |
| suits | `[facing]` | the player from add+1 on, reset when he is gone | same |
| all three | `[say]`, `[enabled_ops]`, `[bas]`, `[transformation]` | none | none |

`npc_block_inventory.py` flags `face_pathingentity` as missing on the suits. It is the rev 234 name (index 3262) of the same face.

## Zone ambience

| recorded | ours |
|---|---|
| Tegid (`eadgar_druid_washing`, 2913,3417) washing: `sound_area` `washing` (1500), range 5, then again 2..7 ticks later. 1,381 gaps in 20 sessions: 2:208 3:229 4:265 5:205 6:248 7:226 | silent -> an `[ai_timer]` with that roll |
| music: Horizon (18) in Taverley, Splendour (77) at the circle, Courage (178) in the dungeon | the same region rows. Our run heard Splendour and Dunjun (173) there: the engine's music-area setting picks among an area's tracks. Not diffed further |

## Journal

No recording opens it. The five states are the wiki's journal transcript, wrapped at the journal's width, and the test checks the four started ones row by row [unverified]. The old stage 2 page was an invented shopping list.

## Open

1. (Fixed 2026-12-23: both opcodes now move the stamp, as a step does.) **Engine: `p_teleport` and `p_telejump` left the player's occupancy on the old tile.** `src/torirsserver/torirs_server_scripts.c`, `case SS_OP_P_TELEPORT`, writes `player->x/z` without `player_set_occupancy(player, 0)` / `(player, 1)`, which `torirs_server_world.c`'s step does (line 3319). Npcs then treat the tile as taken. Evidence: ours [171] steps the player 2888,9830 -> 2889,9830, and the suit at 2887,9830 stands blocked until the player walks over 2888,9830 again and off it [193]; recorded, it steps there at door+2 (4376 [322], 4421 [487], 3233 [1864], 4464 [2090]). It affects every walk-through door and every teleport. Settled by the engine fix; content cannot do it.
2. **`membergatel` swings** [171]: `metalgateopenl/r`, synth 71, the player walks on. The swing proc is written in `gates.rs2` and not bound, because the quest driver's `cross_gate` cannot walk through an opened gate.
3. **`test/quests/bearyoursoul.lua` row `cauldrondoor2` fails** (80 of 81), and did on the committed scripts too. The second press is silent on Jagex's wire, and the driver waits for an answer. A `settle_edge` on that press, as in `druid.lua`, settles it.
4. **`test/quests/eadgar.lua` has 14 failing rows** (the troll prison doors, food margins, the scroll title), the same 14 on the committed scripts. Not this quest.
5. **Unrecorded, from the wiki:** "Who are you?", "Did you build this?", the refusal, "Hello again, adventurer", Sanfew before the quest and without the meats, Kaqemeex's menu below 99, the hood. A recording that takes those options settles their moods.
6. **How far into Zogre Flesh Eaters** Sanfew offers the serum. The wiki says "partially completed"; ours is any started stage. A session that talks to him during that quest settles it.
7. **What Sanfew pays for spare goutweed.** Ours takes it and gives nothing, as before (Eadgar's Ruse).
8. **The journal's rows**, and the suits' combat sequences, sounds and max hit: a recording that opens the journal, and one that fights a suit.
9. **`src/torirsserver/test/quest_druid_selftest.u.h`** drives this quest in C. It was not run.

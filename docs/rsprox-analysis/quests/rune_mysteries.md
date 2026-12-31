# Rune Mysteries against RSProx

**Recordings:** rev 241.1, 2026-10-23, world 337 (a normal world, "Nightmare of Ashihama"), one player, combat 3.

| session | what it holds |
|---|---|
| index 4340 | Duke Horacio [33..49], Sedridor and the package [242..297], the Varrock tablet [331]; then the Varrock Museum's quiz ([natural_history_quiz.md](natural_history_quiz.md)) |
| index 4341 | Aubury [41..61], the necklace of passage [90], the notes, the scroll and the menu after it [119..135]; then [restless_ghost.md](restless_ghost.md) |
| index 4337 | nothing more: its transcript is the first 14,636 lines of 4340's, byte for byte. Not counted anywhere below |

**Also used:** 4338 [885..887] (Sedridor after the quest), 1677 [4229..4231] (the same with Temple of the Eye's row), 3114 [15157..15161] (Aubury's cape talk), 4454, 4523, 4556, 4635 (the Duke after the quest), 4423 (the essence teleport, [enter_the_abyss.md](enter_the_abyss.md)), 4343 [9] (the tablet's refusal), and every cached session with one of the three npcs for their wandering.

**Our run:** `test/quests/runemysteries.lua` (the recorded flow) 79 pass, 0 fail, and `test/quests/_runemysteries_branches.lua` (everything else) 97 pass, 0 fail, each under `qa`, `kx` and `zm`, scriptrun on a private pack. No live-client check was made.

**Where it came from:** LostCity's 2004 quest. OSRS rewrote it. Every recorded page of the three npcs is now in the scripts word for word with its speaker and mood: 59 of 59. Pages no recording shows are the wiki's `Transcript:Rune Mysteries` and `Transcript:Archmage Sedridor`, word for word with our moods, and carry `UNVERIFIED` in the script.

## Code

| file | what |
|---|---|
| `areas/area_wizard_tower/osrs243/sedridor.rs2` | every page of Sedridor's |
| `areas/area_varrock/osrs243/aubury.rs2` (shared) | the package, the notes, the tea; the cape talk |
| `areas/area_lumbridge/osrs243/duke_horacio.rs2` (shared) | the start, the lost talisman |
| `quests/quest_runemysteries/osrs243/` | completion, journal, Sedridor's wander range |
| `areas/area_varrock/osrs243/varrock.npc`, `areas/area_lumbridge/osrs243/lumbridge.npc`, `areas/world/osrs243/m50_50.spawn` (shared) | Aubury's and the Duke's wandering |
| `skill_magic/osrs243/spells/teleport_tablet.rs2` (shared) | the Varrock tablet's two destination ops |
| `interface_questjournal/osrs243/quest_overview_start.rs2` (shared) | the overview's start text |

## Actions

| tick | action | verdict |
|---|---|---|
| 4340 [13], [55] | `spiralstairsbottom_3` up, `spiralstairsmiddle` op3 down, at 3204,3207 | matches: face, then the teleport, no anim; landings 3205,3209,1 and 3206,3208,0 are ours |
| 4340 [28] | the Duke's `elfdoor` | matches: `loc_del`, `elfdooropen` at 3208,3222 rotation 3, synth 62 |
| 4340 [32] | Talk-to the Duke | this quest |
| 4340 [167] x3, 4341 [97] x3 | `fai_wiztower_poor_door`, outer and inner | matches, leaf, rotation and synth |
| 4340 [173], 4341 [106] | `wizards_tower_laddertop` | generic ladder, checked in restless_ghost.md |
| 4340 [180], 4341 [114] | `poordoor` of Sedridor's room | matches |
| 4340 [179], 4341 [118] | Talk-to Sedridor | this quest |
| 4340 [306..326] | a trade with another player | generic, not this quest; not diffed |
| 4340 [331] | Varrock tablet, its "Varrock" op | **was unbound, fixed** (below) |
| 4340 [359..380] | the Varrock bank | generic; not diffed |
| 4340 [407..1088] | the museum | natural_history_quiz.md |
| 4341 [27] | a stamina potion | the recorder's own |
| 4341 [36] | Talk-to Aubury | this quest |
| 4341 [71] | the notes used on themselves | the server sends nothing; ours not checked (Open) |
| 4341 [90] | necklace of passage(4), submenu 1 | matches: the line, the cast, "has three uses left." in the test |
| 4341 [132] | closing the scroll | this quest: the menu opens on that tick |
| 4341 [136] on | the Lumbridge tablet, the church | restless_ghost.md |

## Teleports

| tick | move | verdict |
|---|---|---|
| 4340 [16], [58] | the castle stairs | matched |
| 4340 [177], 4341 [110] | tower ladder, 3105,3162 to 3104,9576 | matched |
| 4340 [335] | Varrock tablet, to 3212,3423 | fixed; inside our 3x3 round 3213,3424 |
| 4341 [93] | necklace of passage, to 3114,3180 | matched |
| 4340 [410..1093] | museum stairs | natural_history_quiz.md |

**The Varrock tablet.** Break worked; "Varrock" (op 3 of the click) and "Grand Exchange" (op 4) did nothing. "Varrock" lands in the city 6 of 6 times (3212..3214,3423..3424). "Grand Exchange" without the diary answers "You must complete the medium, hard or elite tier of the Varrock achievement diary to use that option." (4343 [9]); with it, 3163,3478 and 3164,3479. Ours breaks to the spell's own Grand Exchange tile, 3163,3478.

Scenes: none (no camera, fade, copy, card or `cutscene_status`); `docs/quests/CUTSCENES.tsv` has the row. Stances: `player_bas_spans.py` lists none in either session.

## Npc types

`rsprox_npc_types.py` on both sessions: 149 types, 0 quest-named and unscripted. `content_asset_inventory.py`: one unused symbol, song 57 `rune_essence`, the mine's music, not sent in these sessions.

| type | verdict |
|---|---|
| Sedridor (5034) | recorded 3101..3105, 9569..9573 (17 views): 2 round 3103,9571. Ours was 5, now 2. Our box over 300 ticks: the same |
| Aubury (2886) | recorded 3252..3255, 3399..3404 (168 views, 2,000 steps): 3 round his row 3253,3402. Ours was 5, now 3. Our box over 300 ticks: 3252..3254, 3399..3403 |
| Duke Horacio (815) | recorded all nine tiles of 3209..3211, 3223..3225 (75 views): 1 round 3210,3224. Ours stood still at 3209,3223; now wanders, spawn row moved. Our box over 300 ticks: the same nine |
| `aide_tutor_*`, `deadman_nigel`, `fishing_boat_saltfish`, `speedrunning_shop` | generic world npcs with no spawn of ours: Open, not this quest |
| the other types | generic, scripted or spawned |

Block kinds: only `[facing]` (the turn to the player and its reset), sent by both sides; none missing. `multinpc_stance_audit.py`: 0 of 3 pairs differ.

## Stages and vars

`runemysteries` (varp 63) and `runemysteries_secondary` (varp 3404) are both `scope=perm, transmit=yes`. Ours wrote none of the varbits before.

| value | tick | goes out with | ours |
|---|---|---|---|
| 63 = 1 | 4340 [47] | the Duke's "Thank you very much", after "You've started a new quest" | matched (the line was missing) |
| `talisman` = 1 | [48] | "The Duke hands you the talisman.", the item | matched |
| `talisman_give` = 1 | [261] | the player's "Okay, here you are." | matched |
| 63 = 2 | [262] | "You hand the talisman to Sedridor.", the item gone | matched |
| `backstory` = 1 | [282] | "Would you be willing to visit him for me?" | matched |
| 63 = 3 | [290] | "He runs a rune shop..." (was: after the package box) | matched |
| `package` = 1 | [291] | "Sedridor hands you a package.", the item | matched |
| `knowname` = 1 | [296] | "Really now? I am the Archmage you know." | matched |
| 63 = 4 | 4341 [49] | "You hand the package to Aubury.", the item gone | matched |
| 63 = 5 | [55] | "Here, take these notes back..." | matched |
| `notes` = 1 | [56] | "Aubury hands you some research notes.", the item | matched |
| `notes_given` = 1 | [122] | "You hand the notes to Sedridor.", the item gone | matched |
| 63 = 6 | [130] | the click on "My pleasure!" | matched |

`tower_burning_sara_story` (13735) is on in 7 of the 317 logins that hold this quest's varbits, and off for this player, who refused the story. Ours sets it in both of Sedridor's tellings.

## Sections

### The Duke [33..49]

| recorded | before | now |
|---|---|---|
| nine pages, two talisman boxes | 2004 text, one text box | copied |
| "Start the Rune Mysteries quest?" Yes / No | "Sure, no problem." / "Not right now." | copied; no combat warning is sent |

### Sedridor and the talisman [242..297]

| recorded | before | now |
|---|---|---|
| no opening menu; he asks, the player asks "Are you Sedridor?" | a three-row menu, "I'm looking for the head wizard." | copied |
| three item boxes | text boxes | copied |
| synth 142 with "Sedridor murmurs some sort of incantation" [264] | silent | sent |
| "Go ahead." / "Actually, I'm not interested." | missing | both; the story is the wiki's |
| the name joke | missing | copied; plays once |

### Aubury [41..61]

| recorded | before | now |
|---|---|---|
| "I've been sent here with a package for you." first of three rows | last, and only with the package carried | copied; always offered at stage 3 |
| one talk from package to notes | two talks | copied |
| the tea [61]: the line, "Aaah, nothing like a nice cuppa tea!" overhead, `human_eat`, synth 2401, run energy 3638 to 10000 | missing | all on the click |

### The ending [119..135]

| recorded | before | now |
|---|---|---|
| fourteen pages, the notes box | the 2004 pages | copied |
| completion on the last page's click | queued | on the click |
| the talisman back with the scroll | with a text box before it | with the scroll |
| scroll: "1 Quest Point", "An Air Talisman", "Rune Essence Mine Access"; jingle 154 | the same with "500 Runecraft XP" | kept: the xp line and the rating box are later than rev 241 |
| the four-row menu on the tick the scroll closes [132], the player still held | missing | matched |

## After the quest

Sedridor greets with "Hello there." / "Hello again, <displayname>. What can I do for you?" and four rows (4338 [885..887]); ours had two rows of 2004 text. Aubury's cape talk now opens on his page, with no page of the player's (3114 [15159]).

## Open

| what | what would settle it |
|---|---|
| The journal at every stage and the overview's start text are the wiki's | a recording that opens either |
| Every refusal and lost-item page, Sedridor's story and his post-quest topics: the wiki's text, our moods | a recording that takes them |
| Coming back to Sedridor at stage 2: ours skips to "Would you be willing" when `backstory` is on; the wiki says the study starts over and does not say from which state | a recording that says "No, I'm busy." and returns |
| Leaving a talk between two varbits (before the talisman, after the notes are given, stage 4 at Sedridor): the resumed page is our choice | a recording that leaves there |
| `runemysteries_know_others`: ours sets it with "Who else knows"; no login of the 317 has it on | a recording of that topic |
| `runemysteries_owed_talisman`: no recording writes it and ours never does | a completion with a full backpack |
| Which menu follows the old-tower topic, and the page `tower_burning_sara_story` goes out with | a recording of that topic |
| Sedridor's rows for Temple of the Eye (after it), Desert Treasure II, While Guthix Sleeps and the elemental gems are not built | those contents' own ports; 1677 has the first menu |
| The notes used on themselves: silent in 4341 [71] | a run of ours |
| The whole quest on a real client | the coordinator's client check |

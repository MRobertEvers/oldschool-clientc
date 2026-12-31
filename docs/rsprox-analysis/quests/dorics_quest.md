# Doric's Quest against RSProx

**Recording:** index 4368, 2026-10-24, rev 241.1, world 631 (a normal world). Doric's Quest is [186..247], start to completion; the rest of the session is [Black Knights' Fortress](black_knights_fortress.md). It is the only session on the index that talks to Doric. Bracketed ticks are the recording's.

**Also used:** index 4367 [877] (labelled "Doric's Quest", but it completes Goblin Diplomacy; it opens this quest's overview), index 4451 [6] (the finished journal), index 3226 [3069..3123] (his whetstone), and 42 sessions that pass his hut (wandering).

**Our run:** `test/quests/doric.lua` (the recorded flow) 28 pass, 0 fail, and `test/quests/_doric_branches.lua` (everything else) 50 pass, 0 fail, each under three names, scriptrun on a private pack. No live-client check was made.

**Where it came from:** a LostCity port with text from the wiki. The recording walks one path through it. What the recording does not show is the wiki's `Transcript:Doric's Quest` and `Transcript:Doric`, word for word, with unverified moods; those rows say *wiki*.

## Code

| file | what |
|---|---|
| `quests/quest_doric/osrs243/quest_doric.rs2` | every page, the start, the hand-in, the anvil |
| `quests/quest_doric/osrs243/doric_journal.rs2` | the journal |
| `quests/quest_doric/osrs243/doric.npc` | wander range |
| `quests/quest_deviousminds/osrs243/deviousminds_items.rs2` (shared) | the whetstone's op 1 |
| `areas/area_falador/osrs243/falador.npc` (shared) | wander range of the guard and Jeff by the hut |

## Actions

| tick | action | verdict |
|---|---|---|
| [31..35] | Grand Exchange booth and clerk | generic. The clerk's Exchange opens `ge_offers` here |
| [55..145] | deposits, buying the ores, withdrawing | generic. Not compared packet by packet |
| [149] | Falador tablet | generic, matches: seq 4069 delay 16 + synth 965 delay 15, two ticks on 678 + 4071, two more the teleport |
| [193] | Doric's door | matches: `loc_del`, `poordooropen` at 2950,3450 rotation 3, synth 62 |
| [197] x2 | Talk-to Doric | this quest, below |
| [224] | closing the scroll | generic. The level-up follows a tick later on both sides |
| [229] | dropping the bronze pickaxe | generic, matches: 300 ticks, synth `put_down` (2739) |
| [243] | Varrock tablet | generic, matches, as the Falador one |
| [287] on | iron chainbody, cabbage, Sir Amik | Black Knights' Fortress |

Teleports in the window: [154] to 2966,3377 and [247] to 3212,3423. Both lie in the landing boxes already fitted for those tablets (`teleport_tablet.rs2`).

## Npc types, stances, scenes

- `rsprox_npc_types.py`: `doric` and the five `falador_doric_area_*` types. All are spawned and scripted. No quest-named type is unscripted, and `content_asset_inventory.py --names doric` has 0 unused symbols.
- Stances: every recorded player `[bas]` in the session is the normal one (25 of 25).
- Scenes: none in this quest. The session's one cutscene is the Black Knights' cabbage.

## Stages and vars

| tick | var | ours |
|---|---|---|
| [213] | `doricquest` (31) 0 -> 10 on the click of "Yes, I will get you the materials.", before the start line and Doric's page | same order |
| [221] | `tracking_coins_gained` (4512) +180, on the box's click | now counted (unsent here, as elsewhere in the tree) |
| [221] | `doricquest` 10 -> 100, then `qp`, the completion line, `disease` -50 and 0 | same order |

`varp_doricquest` is `scope=perm, transmit=yes`.

## Sections

### The talk [198..219]

All 17 recorded pages (16 of dialogue and the hand-in box), their moods, line heights and both menus were compared mechanically with our packets over the whole flow. They match; the only extra page is Doric's answer to "No." (below).

| recorded | ours before | now |
|---|---|---|
| [213] "You've started a new quest: @q_mes@Doric's Quest</col>" | not sent | sent with the page |
| [213] the bronze pickaxe on the page's tick | the same, but refused with an invented "You do not have room for this pickaxe." | always given; on the floor when the backpack is full (unverified) |
| [214..219] with the materials in hand: "You know, it's funny you should require those exact things!" and six more pages | three other pages ("Funny you should mention that...") | copied |
| [219] "In fact, in the exact quantities too!" is the **player's**, shocked | Doric said "And the exact amounts I asked for, too. You came prepared." | copied. Left out when the amounts are not exact (wiki) |
| [205..206] "No, hitting rocks is for the boring people, sorry." | same | same. The recorder clicked Doric again on that page's click, so his "That is your choice. Nice to meet you anyway." is the wiki's |

### The hand-in [220..221]

| recorded | ours before | now |
|---|---|---|
| [220] `human_dwarf_recieve` (3071) on the player and `dwarf_hand_over` (3072) on Doric, with an object box: copper ore, zoom 400, "You hand the clay, copper, and iron to Doric." | a chat line, no animations | copied |
| [221] the box's click: materials gone, coins in, stage 100, the scroll | on the click of another page, with "Doric hands you 180 coins." in the chat | on the box's click, no chat line |
| scroll icon `steel_pickaxe` at zoom 400, 78,128 | `coins` | copied |
| "1 Quest Point", "1,300 Mining XP", "180 Coins", "Use of Doric's Anvils" | "180 coins", "1300 Mining XP", "Use of Doric's anvils" | copied, in order |
| song 147 cut, jingle 154 | same | same |
| 1,300 Mining XP: level 15 -> 18 | same | same |

### Doric himself

Npc info in [186..247]: 7 one-tile walks, one face to the player the tick after the first page, one sequence. `npc_block_inventory.py` finds no recorded block kind we never send (facing 1/1, sequence 1/1).

| type | recorded box round our spawn row | range before | now |
|---|---|---|---|
| `doric` | 2950..2953, 3449..3453 (74 views) | 5 | 2 |
| `falador_doric_area_guard` | 2964..2970, 3449..3455 (23) | 5 | 3 |
| `falador_doric_area_man4` | 2975..2981, 3440..3446 (12) | 5 | 3 |
| `falador_doric_area_man1`, `man2`, `man3` | up to 5 tiles out (8, 9, 10) | 5 | unchanged |

Over 1,500 idle ticks our Doric kept to 2950..2953, 3449..3452, and the guard to the recorded box. The recorded row 3453 is through the back bedroom's door.

### The whetstone and the anvil

| case | source | before | now |
|---|---|---|---|
| whetstone, op 1 | index 3226 [3071], [3123]: mesbox "You don't have anything suitable to use with the whetstone." (2 of 2) | "Nothing interesting happens." | copied, on the recorded tick (the face, then the box) |
| whetstone before the quest is done | wiki: "You should probably ask before using that." | the same as above | added |
| anvil before the quest | wiki: "Hey, who said you could use that?...", with both menus | two pages, no first menu, and the quest's own start menu | copied |
| anvil while the quest is under way | LostCity: Doric asks for the materials | the "Hey" pages | as LostCity |

### Other pages, all from the wiki

These differed and are now its text: the landscape answer ("Hope you like it. I do enjoy the solitude..."), "Will do!", "Ah, fair enough.", "Where can I find those?" said by the player, the two pages below Mining 15, "Certainly, I'll be right back!", the return with the materials in one page, and "Not too bad, Doric.".

### The journal

| state | source | verdict |
|---|---|---|
| finished | index 4451 [6], 7 rows | the 7 rows with their tags, as sent |
| not started | index 4367 [877], the overview's start text | already matched (`quest_overview_start.rs2`) |
| under way | LostCity's rows, which cite a screenshot of the real journal. Its finished rows are the recorded ones word for word | **unverified** |

## Open

1. **Unrecorded talk.** Everything marked wiki or LostCity above, and its moods. A session that starts the quest without the materials settles most of it.
2. **The journal under way.** Needs a session that opens it at stage 10.
3. **A full backpack when the pickaxe is given.** Needs a session that accepts with no free slot.
4. **Extra packets at completion.** Ours also sends the recent-quest varps and interface 983. That is the shared completion code, built from a newer recording (index 4682), not this quest's.
5. **[230] music.** The area track comes back after each of the two jingles in the recording. Ours tracks one (Black Knights' Fortress, Open 5).
6. **Grand Exchange and bank.** Used in [31..145], not diffed here.

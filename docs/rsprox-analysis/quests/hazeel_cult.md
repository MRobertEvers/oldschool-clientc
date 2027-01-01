# Hazeel Cult against RSProx

**Recording:** index 4410, recorded 2026-10-29, rev 241.1, world 611 (a normal world), 1,119 ticks. It is the whole
quest from the quest list [25] to the second scroll [1100], on the **Carnillean side**: the recorder refused Clivet
[498]. The recorder was combat 34 with a rune scimitar. Bracketed numbers are its ticks.
**Passers-by**, for the household's movement: index 1678, 1682, 3983, 4349, 4372, 4411, 4463, 4650.

**No recording holds the cult's side.** Index search for varbits 14775, 14780, 14781, 14782, npc 1205 `hazeel`, npc 12094
`alomone_hazeel_cultist_cutscene` and seq 801 `hazeel_coffin`: 0 sessions each. That side is the OSRS wiki's
transcript, word for word, and is marked UNVERIFIED in the scripts.

**Our runs:** `test/quests/hazeelcult.lua` (both sides, 296 rows) and `test/quests/_hazeelcult_branches.lua` (277 rows),
scriptrun on the private pack, each PASS under three names (2026-12-23). No client run: nothing here has been
photographed.

**Before:** a LostCity (2004) port. Every page was the 2004 text, Ceril, Jones, the guard, Clivet and Alomone were
added per player by zone scripts, two scenes were told in message boxes, and `%varp_hazeelcult_secondary` was
`scope=temp`, so every sub-stage was lost at logout.

## Code

| file | what |
|---|---|
| `quest_hazeelcult/osrs243/quest_hazeelcult.rs2` | side, migration of old saves, the fade frame, both endings, cheats |
| `quest_hazeelcult/osrs243/quest_hazeelcult_locs.rs2` | cave, valves, raft, chests, cupboard, crate, wall, ladders |
| `quest_hazeelcult/osrs243/ceril_carnillean.rs2` | Ceril, the hand-in, the arrest |
| `.../clivet.rs2`, `alomone.rs2`, `butler_jones.rs2`, `claus_the_chef.rs2` (and the range), `carnillean_guard.rs2`, `hazeel_cultist.rs2`, `philipe_carnillean.rs2` (Philipe, Henryeta, Scruffy) | the talks |
| `.../hazeelcult_journal.rs2` | the journal |
| `.../quest_hazeelcult.npc`, `hazeelcult.npc` | server fields: wander ranges, Alomone's fight |
| `areas/world/osrs243/m40_51.spawn`, `m40_151.spawn` | the household, the hideout, the jailed Jones |

## Stages and vars

| value | recorded on | ours |
|---|---|---|
| varp 223 `hazeelcultquest` 0 -> 2 | [314], the click of "That's awful!", with the next page and "You've started a new quest" | same |
| 2 -> 3 | [443], the click of "...I offer you a chance to join us." | same |
| 3 -> 4, varbit 14769 `clivet_location` 0 -> 1 | [505], behind the black, 3 ticks after the box | same |
| 14771 `alomone_met`, 14770 `alomone_vis` 0 -> 1 | [867], with his last page | same |
| 4 -> 6, 14770 1 -> 2 | [905], as he is removed | same |
| 14778 `found_armour` | [912] | same |
| 14772 `given_armour` | [1002], with the armour's box; the stage stays 6 | same |
| 6 -> 7 | [1025], the click of "Jones smirks at you", with 5 coins and the scroll | same |
| 14773 `jones_cutscene`, 14774 `jones_location` 0 -> 1 | [1088], Jones's last click | same |
| 7 -> 9 | [1100], the click of Ceril's last page | same |
| 5; 14775, 14776, 14777, 14779, 14780, 14781, 14782 | the cult's side; the page each is set on is the wiki transcript's own editor's note | UNVERIFIED |
| 14783 `returned_to_ceril` | never sent | never written (Open) |

All but 223 sit on varp 3748, now `scope=perm, transmit=yes`. The old constants had the multinpc values one too high
(entrance 1, gone 2; talk 1, fight 2, dead 3): value n draws `multinpc(n+1)`. The side is `clivet_location` at stage 4
and later: 1 the Carnilleans, 0 the cult. A save from before is given its bits once, from its stage and the old side
varp (`~hazeelcult_migrate`, tested on both sides). Its sewer valves restart.

## Actions (every row of `rsprox_actions.py`)

| action | verdict |
|---|---|
| quest list overview [25], [37]; journal [635], [1009] | this quest: the overview line was already recorded text; both journals row for row, below |
| journal clicked in the fight [879]: "You can't do that right now." | Open (generic) |
| Ardougne tablet [51]; its landing | generic, matches (anim, synth, +2, +4) |
| altar [80], councillor Halgrive [91] (left mid-page), stamina potions [409], [720], [967], run orb, skill guide, logout | generic, not this quest |
| spirit trees [369], [380] | generic, already recorded from this and other sessions |
| posh doors (10 + 9 presses) | generic: `nicedoor_open` (81), leaf and rotation match |
| Philipe [126], guard [128], [337], Henryeta [207], Claus [221], [247], Ceril x7, Jones x3, Scruffy [341], Clivet [428], [825], cultists [810], [819], [831], Alomone [851], [872] | this quest, below |
| staircase [142], [200], [1049]; kitchen ladder [214], [252] | below |
| cupboard [147], [152], [1057], [1061]; bookcase wall [174]; crate 2858 [237] | below |
| drawers [156], [162], [191] ("I can't reach that!") | generic, match |
| bookcases [164], [168], [264] | generic: ours said "You search the bookcase..." and answered two ticks later. Fixed (7 of 7 at rev 241) |
| crate2 [243] | generic, matches |
| bread [226], knife [231] taken off the kitchen table | generic pickup |
| trees [534], [778] | misclicks: walked off, no answer |
| cave x5, raft x7, stairs x5, valves 3, 1, 2, 4, 5 | below |
| hideout chest [836], [908] | below |
| `questscroll` closed [1028], [1105]; Thieving level up [1106] | generic |

## Teleports

| from -> to | recorded | ours |
|---|---|---|
| staircase up from 2569,3271 / 2568,3271 | 2569,3267,1 [142] / 2568,3267,1 [1051] | both landed on 2568; the 2569 row fixed in `maplink.dbrow` (and its way down, by the same rule) |
| staircase down 2568,3267,1 | 2568,3271 [202] | same |
| kitchen ladder down / up | 2544,9695 [218] / 2570,3268 [255] | up landed on 2571,3267; fixed |
| cave in / out | 2570,9682 (5/5) / 2587,3237 (5/5) | same |
| raft: third, fourth, hideout, back | 2599,9712 [659]; 2616,9725 [737]; 2606,9692 [799]; 2567,9680 (3/3) | same |
| raft: first, second | not recorded | LostCity's tiles, UNVERIFIED (its other four are exact) |
| the arrest in / out | copy tile of 2574,3269,1 [1066] / 2566,3269 [1090] | same |

## Npc types

105 types were added in the session. The quest's fifteen:

| npc | recorded | ours before -> now |
|---|---|---|
| 11972 Ceril | wanders 2 round 2565,3271 (16 views) | added per player, 5 -> spawn, 2 |
| 11973 guard | 2 round 2570,3275 (39) | the same -> spawn, 2 |
| 11974 Jones | 1 round 2566,3269 (9) | the same -> spawn, 1 |
| 1201 Philipe, 1202 Henryeta | 2 round 2565,3273 (19); 2 round 2571,3269 (22) | 5 -> 2; Henryeta had no Talk-to at all |
| 11979 Scruffy | never moves, faces south (18) | not in the tree -> spawn 2562,3278, pet |
| 1199 Claus | 3 round 2540,9697 | 5 -> 3 |
| 11977 Clivet | stands at 2566,9685 facing north | 2566,9683, wandering -> fixed |
| 11978 Clivet in the hideout | 2 round 2602,9680 | not in the tree -> spawn |
| 11976 Alomone | 2 round 2607,9672 | added per player -> spawn, 2 |
| 1207 cultists | two: 3 round 2606,9680 and round 2607,9687 | five of them -> two |
| 12096 cultist 2 | 2 round 2610,9686 | not in the tree -> spawn, Talk-to |
| 12086, 12091, 12088 | the arrest's cast | the scene, below |

Spawn tiles are fitted from the box each npc keeps to and from the npc slots, which run in the order of the spawn
list (x, then z): 15665 Scruffy .. 15673 Henryeta, 16502 Clivet .. 16533 cultist 2. The jailed Jones (11975, 2574,9705) is
the wiki's pin; slots 16510..16512 leave room for one npc there. The other 90 types belong to Ardougne, the
battlefield, the zoo and the sewers, or are players' pets.

Stances: `player_bas_spans.py` prints none. The recorder wore nothing the quest gave.

**Npc info blocks** (`npc_block_inventory.py --ours` over both test runs): every kind the recording has for these npcs
is sent, no MISSING row. `[facing]` is the talk's turn and its reset, plus the arrest's twelve scripted ones;
`[enabled_ops]` is Alomone's death. No `[say]` in the quest.

## Pages

237 of 237 recorded pages, options and menu headers are in the scripts verbatim with their moods (checked by
script against `rsprox_pages.py`). Unrecorded branches are the wiki's text with moods we chose.

## Sections

### The cave [417..425] and the way out [522..525]

| recorded | ours before | now |
|---|---|---|
| O face; O+1 `human_longcrawl`, `climbing_loop` (2454) loops 2 delay 4; O+2 through, seq -1 | "You enter the cave." and a teleport on O | same as recorded |
| out: O face, O+1 through, nothing else | "You climb up the stairs.", teleport on O | same as recorded |

### The valves and the raft [516..806]

| recorded | ours |
|---|---|
| the menu's header names the setting: "The valve is currently turned to the right." / "Turn it to the left.", "Do nothing." | same; was "Turn left."/"Turn right." |
| valve 3 starts right, 1, 2, 4 and 5 left ([539], [585], [608], [705], [773]) | same; all five started left |
| on the answer: `drain` (2372) and the box | same |
| valve 3 alone: "The current is flowing against the raft. It won't move." [556] | same |
| 1, 2, 3 right: third island [656]; 1-4: fourth [734]; all: the end [796] | same |

Rule: the valves right from the west up to the first wrong one. It gives all five recorded boardings, and the wiki's
Sewer valve page states it. (The wiki transcript swaps the third and fourth islands; the recording decides.)

A ride (7 of 7, and Clivet's leaving [502..508] without the sound):

| tick | recorded | ours |
|---|---|---|
| T (O+1) | the box with no continue row, `fade_overlay` 0,255 -> 0,0, `drain` delay 30 | same |
| T+3 | the teleport | same |
| T+4 | the fade back, the same box with its row | same |
| the click, not before T+6 | the overlay closed | same (a queue behind the box) |

### The hideout [810..914]

| recorded | ours |
|---|---|
| chest with Alomone alive: O face, O+1 "Get away from that chest!", nobody turns | same |
| Alomone: four pages, [867] the last with the varbits, his swing at click + 2 | same |
| his swing `human_sword_slash` + `stabsword_slash` (2548) every 4; hit by the player: `human_sword_def`, `human_hit` (513) with the splat | sounds were null; same now |
| hit C, death seq and `human_death` (512) C+1, gone with bones on his tile C+3 | same |
| Talk-to in the fight [896]: "You can't do that while you're under attack!" | same |
| chest: O+1 `human_openchest` delay 10 + `chest_open` delay 10; O+2 open chest for 2 ticks, `chest_close` delay 45, `pick2`, varbit, box | same; the armour arrived on O with no anim |

Damage: 8 swings, 0 x4 and 1 x4. The cache's strength 10 gives a max of 2, as the wiki states; 8 swings cannot tell 1
from 2 (Open). His 25 hitpoints fit every headbar fill (23, 14, 13, 6, 5 of 30).

### The hand-in [999..1044]

The whole talk is on the ground floor; ours sent the player upstairs to finish it. Jones speaks from where he
stands: the player turns to him ([1021], [1023]) and he walks on. Cut off after the armour, it resumes at "Before we
send you on your way" [1018]. [1025]: stage 7, 5 coins, disease -50/0, song 147, jingle 89 `oh_dear`, a scroll titled
"You have... kind of... completed Hazeel Cult!", `sewervalve_obj` at zoom 400, "5 Coins", no completion line. Ours was a
message box.

### The arrest [1061..1094]

Was 27 pages of 2004 text and two message boxes in the bedroom. Now a scene in a copy, built as `rsprox_builds.py`
prints it: 13 x 13 zones from 2520,3216, all four levels, at copy zone (2,1).

| from T = [1064] | recorded | ours |
|---|---|---|
| T | fade out, empty box | same |
| T+2 | lock (fov 3, roofs 2, area sounds 25), copy, player at 2574,3269 facing 2570,3267, nine locs, five zero shakes, panels, 5485, 7917, minimap 2 | same |
| T+3 | `cam_moveto` 2567,3273 h1400 232/100; `cam_lookat` 2571,3268 h100 232/100 | same |
| T+4 | fade in | same |
| T+7..T+11 | Ceril at 2569,3267 facing south; steps 2570,3267 (face reset), 2571,3268, 2572,3268, 2573,3268 | same, 4/4 steps |
| T+10..T+12 | Jones the same way; steps 2570,3267 (reset), 2570,3268 | same, 2/2 |
| T+13 | Ceril faces 2574,3269, Jones 2577,3268; the first page | same |
| "Poison?" / "Jones?" | Ceril faces 2573,3264 / 2569,3268 | same |
| G = "Guard!" clicked | empty box; G+1 the guard at 2569,3267 facing south; G+2 he faces 2573,3269, the page | same |
| E = Jones's last click | both varbits, empty box, fade out | same |
| E+2 | unlock, out to 2566,3269, `cam_unlock` false, `cam_reset`, panels | same |
| E+4 / E+6 | fade in / overlay shut with "Well... It looks like I am indebted to you!" | same |

After it Ceril does not turn to the player and walks on; the player turns to him on each of his pages. A player cut
off after E hears the pages by talking to him.

### The end [1100]

Coins, stage 9, 1,500 Thieving xp, "1 Quest Point", "1,500 Thieving XP", "2,000 Coins", `sewervalve_obj`, jingle 152
`quest_complete_1`. Ours had the coins' icon, the wrong rows and jingle 3.

### The journal

[635] (stage 4) 9 of 9 rows, checked in the test; [1009] (stage 6, armour given) the current step's rows, checked in
the branch test. Its three struck paragraphs are recorded. Every other current step and the cult's side are ours,
UNVERIFIED.

### The mansion

| recorded | ours |
|---|---|
| cupboard: O face, O+1 `human_openchest` + `cupboard_open` (58), O+2 open | no sound; fixed |
| search [153]: "You search the cupboard, but find nothing of interest." on O | 2004 line; fixed |
| wall [177]: "You knock on the wall, but there doesn't seem to be anything out of the ordinary." on O | was "You can hear there is a hollow behind this wall."; fixed |
| crate [241]: "You search the crate, but find nothing of interest." | handed the key to anyone; now only to the one sent for the scroll |
| Scruffy [344]: `human_pickupfloor` and "You pet the dog..." on O | new |

## Scenes

| scene | recorded | ours | test |
|---|---|---|---|
| Clivet leaves [502..508] | fade, no move, no camera | same | `clivet.gone.line` |
| raft x7 | fade and move | same | `ride` rows |
| the arrest [1064..1094] | copy, camera | same | `arrest.cutscene` |
| Alomone's ritual (cult) | none | UNVERIFIED, below | `h.ritual.cutscene` |

The ritual plays the wiki's words in the arrest's frame, in a copy of the hideout. The cache has the cast's own types for
it (12094, 12097, 12098, `hazeel`), a coffin seq and `vfx_mahjarrat_teleport_hazeel`. The camera, the places, the beats and
the use of that spotanim are ours.

## Shared fixes

- `[opnpc1,guard_carnillean_vis]` belongs to Secrets of the North and fires before this quest's binding on the shell, so the
  guard only ever refused that quest. He is this quest's guard until that one can start.
- `search_bookcase`, `maplink.dbrow`, the quest's jingle, `::questcomplete`'s bits.

## Open

| row | what would settle it |
|---|---|
| ~~Engine: a killed map spawn can be lost until a restart~~ Fixed 2026-12-23: `npc_spawn` passes over a dead npc that is due to respawn (Alomone, dead at 484 and due at 534, had his slot 1423 taken at 518). The test's 50-tick wait is no longer needed for it | done |
| **Engine:** his second swing comes 5 ticks after the first (4/4 runs), then every 4; recorded [871], [875], [879] | the retaliation from the player's first hit re-arms the swing |
| ~~C selftest~~ Deleted 2026-12-23: `quest_hazeelcult_selftest.u.h` pinned values the recording disproves, and the two Lua tests cover more | done |
| quest list clicked in a fight [879]: "You can't do that right now." Ours opens the journal | one rule for every quest; other sessions that click it in combat **Fixed 2027-01-01:** refused for 8 ticks after an npc's swing (`~quest_list_refused`). |
| the cult's side: moods, sounds, the poison's and the scroll chest's anims, stage 7 at the scroll (the wiki's notes go 6 -> 9), the ritual | a recording that joins Clivet |
| "Ceril. How are you?" / "Oh cruel world!", a second talk the wiki lists for the same stage as "How's things?" | the same recording; left out |
| first and second islands' tiles; "You leave the valve alone."; the raft and the valves before Clivet's choice | a recording that tries them |
| Clivet's and the cultists' lines after Alomone's death (the wiki's; the recorded ones are from before) | a recording that goes back in |
| what an empty chest says; whether `returned_to_ceril` is ever set | the same |
| Alomone's max hit, 1 or 2; respawn 50 (wiki) | about 30 more swings |
| the journal's other steps | a session that opens it there |
| the arrest and the ritual have not been seen in the client | the coordinator's client check |

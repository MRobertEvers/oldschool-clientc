# Witch's Potion against RSProx

**Recording:** index 4365, 2026-10-24, rev 241.1, world 631 (a normal world). The uploader labelled it "Imp Catcher", but it holds this quest from the first page [245] to the scroll [304]. It is the only session on the index that writes varp 67 `hetty`. The recorder was combat 27 with an adamant scimitar.

**Other sessions used:** 4364 (Imp Catcher) and 4366 (Goblin Diplomacy), from the same hour, hold nothing of this quest. Hetty is in 13 sessions (467, 3258, 3259, 3263, 3281, 4365..4367, 4370, 4513, 4583..4585); they decided how the npcs of the area walk. Single-item cooks come from 230, 268, 1707 and 1842. Small-rat deaths come from 1095, 2971 and 4647.

**Our runs (scriptrun, private pack):** `test/quests/hetty.lua` 50 PASS / 0 FAIL and `test/quests/_hetty_branches.lua` 52 / 0, each under three names. Bracketed ticks are the recording's.

## Code

| file | what |
|---|---|
| `areas/area_rimmington/osrs243/hetty.rs2` | the talk, every stage |
| `quests/quest_hetty/osrs243/quest_hetty.rs2` | the cauldron, the completion, `::hettyrun` |
| `quests/quest_hetty/osrs243/hetty_journal.rs2` | the journal |
| `quests/quest_hetty/osrs243/quest_hetty.npc` | Hetty walks her house |
| `drop_tables/osrs243/rat.rs2`, `npc/osrs243/rat.npc`, `areas/area_lumbridge/osrs243/lumbridge.npc` (`rat`) | the tail, no bones, sounds, roof, respawn |
| `skill_cooking/{osrs243,torirs}/cooking.rs2` | the only one held cooks on the use |
| `skill_magic/osrs243/spells/teleport_tablet.rs2` | the house tablet's Outside |
| `areas/area_rimmington/osrs243/skippy.rs2` (new, in three `script.packsources`), `rimmington.npc` | Skippy's walk and throws; the uncerter's radius |

## Actions [28..319]

| tick | action | verdict |
|---|---|---|
| 28 | welcome screen Play | generic, not diffed |
| 55, 186 | Varrock and Lumbridge tablets, Break | generic, `teleport_tablets.lua`; the shape is ours |
| 94..174 | GE booth, bankers, clerk, offers, item dialogs, bank withdrawals and deposits | generic; ours has a script for them; not diffed here (Open 5) |
| 104 | stamina potion drunk from the bank | generic, not diffed |
| 200 | cooked meat on the castle range | **fixed**, "The burnt meat" |
| 223 | house tablet, op 4 "Outside" | **fixed**: unbound in ours |
| 236, 281 | `spookywardrobe` Open | clicked on the way and abandoned; nothing was answered |
| 239 | `poordoor` Open | matches, "The door" |
| 242, 282 | Hetty, Talk-to | this quest |
| 271 | `rat_indoors`, Attack | this quest |
| 277 | the tail, Take | this quest |
| 301 | `hettycauldron`, Drink-from | this quest |
| 307, 319 | scroll closed, logout | generic |

## Teleports

| tick | from, to | verdict |
|---|---|---|
| 60 | the Wizards' Tower to 3213,3425 | Varrock tablet, C+5; inside our 3x3 |
| 190 | the GE to 3220,3218 | Lumbridge tablet, C+4; inside our 3x3 |
| 227 | the castle kitchen to 2954,3223 | house tablet "Outside", C+4. Five breaks (4365 [227]; 4370 [1059], [1188]; 4513 [3237], [3531]) landed in 2953..2954, 3223..3225. Ours is `~poh_exit_for_location` (2953,3224), radius 1. Was unbound |

## Npc types

`rsprox_npc_types.py --quest hetty`: 81 types in the session, none quest-named without a script. The types near the quest:

| type | verdict |
|---|---|
| `hetty`, `rat_indoors` | this quest |
| `multi_skippy`, `skippy_target` | area ambience the recorder received at Hetty's; **built**, below |
| `salesman_ranging`, `rommik`, `generalshopkeeper6`, `generalassistant6` | area npcs, not used |
| `uncerter_rimmington` | area npc; its radius **fixed** |
| `hw18_boy`, `hw18_girl` | not in our base world (Open 2) |
| the other types | Varrock, the GE, Lumbridge and the Wizards' Tower: other places' content |

`content_asset_inventory.py --unused` (hetty, witch's potion, the rat, the tail, the door): one unused symbol, `100guide_hetty`, which is Recipe for Disaster's.

## Stances and scenes

`player_bas_spans.py` prints no span over the session. There is no camera line, copy, fade or minimap toggle for a scene: the quest has no cutscene (row in `docs/quests/CUTSCENES.tsv`).

## Stages

Varp 67 `varp_hetty`: `scope=perm`, `transmit=yes`.

| value | goes out with | ours before | now |
|---|---|---|---|
| 0 -> 1 | [259] the click on "What do I need?", with "You've started a new quest: @q_mes@Witch's Potion</col>" and the list page | no start line | recorded |
| 1 -> 2 | [294] the click on "Well, is it ready?", with the four items gone and "Ok, now drink from the cauldron." | the same click | the same |
| 2 -> 3 | [304] the click on the cauldron's box | a queue after it | on the click |

## Pages

Checked on the wire (`wirelog_tells.py`): every page's text, mood, head, menu and quest line in order, 54 of 54 rows for the start [245..261] and 24 of 24 for the hand-in [288..295].

| recorded | ours before |
|---|---|
| after the witch talk, a menu "I am in search of a quest." / "Goodbye." [250] | the talk ended |
| "Start the Witch's Potion quest?" "Yes." / "No." [254] | three LostCity options and a six-page "improve my magic" branch, in neither source: deleted |
| "Yes, help me become one with my darker side." | no comma |
| "Okay, I'm going to make a potion to help bring out your darker self." | "Ok I'm" |
| the player opens the hand-in: "I've been looking for those ingredients." / "So what have you found so far?" / "In fact I have everything!" [288..290] | "So have you found the things for the potion?" / "Yes I have everything!" |
| "You drink from the cauldron. It tastes horrible!`<br>`You feel yourself imbued with power." [301] | "...cauldron, it tastes horrible!..." |

From the wiki (Transcript:Witch's Potion, Transcript:Hetty, Cauldron (Witch's Potion)), moods **unverified**: "Goodbye.", "No.", none of the ingredients, the fourteen mixes of some, "Yes, I will.", the talk after the quest, the cauldron at another stage.

## Sections

### The burnt meat [200..206]

| R | ours before | now |
|---|---|---|
| L = 204, face 205, 206: `human_cooking`, synth `fry`, burnt meat in the same slot, "You deliberately burn the nicely cooked meat." (spam) | the cook three ticks later | L+2, all of it |

The rule is wider than this meat: an item used on the heat, the only one held, cooks on the op with no panel. 1707 [9467] (cooked meat), 268 [3097] (shark) and 230 [6011] (snail) at L+2; 268 [3181] (swordfish) and 1842 [20182] (spider) on the click from standing. Tutorial Island keeps its own pace.

### The door [239..241]

L = 240. 241: face, `loc_del` 2964,3206 (shape 0, rotation 2), `poordooropen` at 2965,3206 rotation 3, synth 62. Ours is the same.

### The rat and the tail [271..278]

| R | ours before | now |
|---|---|---|
| swing T, `mouse_defend` T, splat and 713 T+1, `mouse_death` and 711 with `enabled_ops 0` T+2 | no 713, 711 or 710 | same ticks; 710 is taken from `rat`, unrecorded here |
| T+4: the rat gone, `rats_tail` alone: `despawn=200, ownership=self, neverturnpublic=true` | bones as well, and a tail that turned public | the tail alone, never public |
| the take: `pick2`, `sequence -1` | same | same |

No bones, for `rat` either: five rats killed by their recorders left none (4365 [276]; 1095 [10647]; 2971 [17], [130], [507]), and the wiki says most rats have no drops. `rat` respawned after 2 ticks in 2971, 427 and others, and on the wiki; ours took 20.

### The completion [301..313]

| R | ours before | now |
|---|---|---|
| [304] stage, points, count, the line, song 147 cut, jingle 154, the scroll: `eye_of_newt` 400 at 78,128, "1 Quest Point", "325 Magic XP" | icon `coins` | the same packets |
| [308] level-up, [313] the area track back | shared code | not diffed |

Ours also mounts interface 983 with the quest's name on that tick. This rev 241 session does not have it.

### The npcs' walks

| npc | recorded | ours before | now |
|---|---|---|---|
| `hetty` | 30 lives, 1,238 steps, all under her roof (2965..2970, 3203..3208) | stood still | wanders 5, indoors; the same box |
| `rat_indoors` | 5,813 steps in 66 sessions, all roofed; none leaves Brian's open doorway | could walk out | indoors |
| `uncerter_rimmington` | 2949..2950, 3212..3213 (220 steps) | reached z 3216 | radius 1; the same box |
| `salesman_ranging`, `rommik` | inside their shops | same boxes | unchanged |

Hetty's facing: the player from the tick after the first page, a reset when the player leaves, and again as the player steps beside her ([246], [265], [289], [300], [316]). Ours matches.

### Skippy

Three throws reached the recorder ([246], [277], [308]); ours had him wandering silently.

| R | ours now |
|---|---|
| every 31 ticks: turn to 2981,3190 at T-2, standing; T a line, `human_stake2`, `vial_launch` 96, sound 1401, projectile 49 (41 -> 46 + 5 x tiles, 15, 11); T+3 sound 1400, face reset, the next step | 31, 12 of 12; same offsets |
| six lines over 98 throws: 19, 18, 17, 16, 16, 12 | `random(6)` |
| a loop 2984,3195 -> 2976,3196 -> 2974,3194 and back round 2976,3196, 30 ticks with a throw, standing 3 ticks at 2974 and 2 at 2984 | the same tiles; 29 ticks (Open 3) |

## Journal

No recording opens it. All stages are the wiki's Transcript:Witch's Potion/Journal, **unverified**, and read back in `_hetty_branches.lua`.

## Open

1. **Journal rows, and the wiki pages' moods.** A recording that opens the journal at each stage, or takes those branches, would settle them.
2. **Henja and Angel (`hw18_boy`, `hw18_girl`) are missing from Rimmington.** `seasonal/osrs243/seasonal.spawn` removes them as Halloween cast, but they stand there in recordings from February, March, April, May and August (2513, 3929, 2806, 311, 3120). Not changed: the torirs world's event places its own pair, so it needs a decision across worlds.
3. **Skippy's stand at 2984 is one tick short.** Our patrol cannot say a two-tick stand (pause 0 is one tick, pause 1 is three): `torirs_server_world.c`, the PATROL mode. An engine change would settle it.
4. **Area sounds stop at their range.** 1401 (range 5) and 1400 (range 10) reached the recorder 13 or more tiles away; our server sends only inside the range. Engine-wide, already Open in `black_knights_fortress.md`.
5. **The Grand Exchange, bank and stamina-potion clicks [94..174]** have scripts in our tree, but this pass did not diff them.
6. **The house tablet's Break and Inside** are still unbound (recorded in other sessions, for example 4370 [451]: outside, then into the house a tick later). The line without a house is a guess.
7. **The tail's gate** (none dropped while one is held or banked) is LostCity's. A second kill while holding a tail would settle it.
8. `skillmulti` batches, 710 for an indoor rat's attack: not recorded in this session.

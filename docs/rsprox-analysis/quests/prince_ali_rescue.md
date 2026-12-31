# Prince Ali Rescue against RSProx

**Recording:** index 4380, 2026-10-25, rev 241.1, world 631 (a normal world), Hassan [292] to the scroll [755]. The recorder was combat 31. No other session plays the quest. Also read: 1702 (Ned's rope), 3181 and 1678 (Aggie's dyes), 4682 and 3153 (Hassan and the prince afterwards), 4367 (the not-started overview), and every cached session with the jail's or palace's npcs in view (71 and 82).

**Ours:** `test/quests/prince.lua` (the recorded flow) 201/201 and `test/quests/_prince_branches.lua` (every other branch) 242/242, scriptrun, each under `qa`, `kx` and `zm`. Bracketed ticks are the recording's; "ours" ticks are run `qa`.

**[wiki]** is Transcript:Prince Ali Rescue and the npcs' own transcripts. Those pages' words are the wiki's; their moods are **unverified**.

The old quest was a LostCity port: 2004 text on every page of the quest, plus a wiki patch for the furnace.

## Code

| file | what |
|---|---|
| `quest_prince/osrs243/quest_prince.rs2` | wig dye, key, the rope scene, the cell door, the completion |
| `quest_prince/osrs243/{prince_journal.rs2,quest_prince.constant,quest_prince.spawn}` | journal, stages, spawns |
| `areas/area_alkharid/osrs243/{hassan,osman}.rs2` | start and end; the briefing |
| `areas/area_draynor/osrs243/{ned,aggie,lady_keli,leela,joe,prince_ali}.rs2` | the talks |
| `areas/area_draynor/osrs243/draynor.npc`, `npc/osrs243/jailguard.npc` | routes, wander ranges, guards' swing |

## Actions

| recorded | verdict |
|---|---|
| Hassan, Osman, Ned, Aggie, Keli, Leela, Joe, prince: Talk-to [292..748] | this quest, below |
| dye on wig [418]; print on furnace [618]; rope on Keli [712]; cell door [720] | this quest, below |
| Ned Trade [356], [397] | generic shop: 30 rope, as ours; not run in the test |
| `bankdoor_l` [305], `poordoor` [351], `elfdoor` and `elfdooropen` [491..665] | generic doors; opened and shut in the test; sounds 62 / 60 as recorded |
| glory submenu, Al Kharid [283] | **defect, fixed** (below) |
| glory worn ops 4, 5 [346], [630], [741] | matched already (`jewellery_teleports.lua`) |
| Varrock and Falador tablets [27], [568], [604] | matched already (`teleport_tablets.lua`, 84/84) |
| banks, Grand Exchange, empty vial, ashes [77..274], [382..437], [582..602] | preparation; generic, not diffed |
| side tabs, scroll close, logout | client |

## Teleports

| tick | landing | by | ours |
|---|---|---|---|
| [31], [572] | 3213,3424 | Varrock tablet | matched |
| [286], [745] | 3293,3163 | glory, Al Kharid | same tile |
| [349], [633] | 3105,3251 | glory, Draynor | same tile |
| [609] | 2964,3378 | Falador tablet | matched |

**Glory submenu.** Recorded: "You rub the amulet..." and the cast on the click, then on +3 the teleport, the purple charge line and the next amulet in the same slot (32 submenu uses in 17 sessions). Ours ignored the submenu's choice and opened a menu. Fixed; the plain Rub's menu now has the recorded rows (index 2492).

## Stages and vars

`varp_princequest` (273) is `scope=perm, transmit=yes`. Bits 4..6 of `varp_torirs_prince_keystatus` (perm, not sent) are ours: Ned met, Keli asked, Leela met.

| value | goes out with | ours |
|---|---|---|
| 10 | [302] click of "Of course.", with "You've started a new quest" | same |
| 20 | [333] click of "Of course, you'll need to find a way..." | same (was the last page) |
| 30 | [642] Leela's "Good work..." | same |
| 31 | [700] the first beer | same (**missing before**) |
| 40 | [705] the other two | same |
| 50 | [715] three ticks into the rope's fade | same |
| 100 | [733] three ticks into the escape's fade | same |
| 110 | [752] click of Hassan's page | same (was a queue) |
| `tracking_coins_gained` | [752] +700 | same (was missing) |

## Pages

The wire of our run against the recording, in order: speaker, mood, text, wrap and menu rows. **149 of 149 match** (113 talk pages, 25 menus, 11 boxes). One needs a hard break: Hassan's greeting breaks after "Emir of", where our wrap fits "Al" too.

| | before | now |
|---|---|---|
| Ned | "Hello again" from the first talk | "Why, hello there" first [360], "Hello again" after [401]. No sent var changes between them |
| Ned's rope | 2004 pages | 1702 [8343..8379]; the items go on the box's click |
| Aggie's menu | 2004 rows | [460]; second row is "What could you make for me?" until `gobdip_met_aggie`, then "Can you make dyes for me, please?" (3181, 11 of 11) |
| Aggie's dyes | 2004 tree | 3181 [2749..4144], both menus (with and without the ingredients) |
| Aggie's fine | paged, coins icon 250 | no-continue page, wave and `pick` at +2, box at +5, icon `coins_25` (3181 [1754..1761]) |
| paste | taken in two steps | all four things with the second box [470] |
| two-item boxes | zoom 200 | 400 (281 of 281 recorded) |

## The key [618..623]

| recorded | ours |
|---|---|
| on the op: "Create a key using the key print?" Yes / No | same (no question before) |
| C, "Yes": `human_furnace`, synth 2725, chat closed | same |
| C+1: print and bar gone, key in, 2 Crafting xp, no line | same (was a line and no xp) |

## The two scenes [712..719], [730..737]

No camera and no copy: a fade under a box.

| offset | recorded | ours |
|---|---|---|
| F | the box with nothing to click; fade out | same |
| F+3 | stage; rope, or wig + skirt + paste; the npc leaves | same, but see Open 3 |
| F+4 | fade in; the same box with its continue | same |
| click | box and overlay shut | same |

The key stays with the player until Hassan takes it [752]. Before: Keli was deleted for every player, and the prince spoke as a lady_keli head and took the key.

## The cell [720..725]

Op1 with the key in the pack, no line: O synths 2419 and 71, `inviswall` in the door's slot, `inactiveprisondoor` on 3123,3244 rotation 2, the player stepped to 3123,3243; both back at O+2. Ours is the same. Before, op1 said "The door is locked." and only the key used on it worked. The way out by hand is unrecorded (the recorder teleported).

## Completion [752]

Key out, 700 coins, stage, 3 points, jingle 153, icon `skinpaste` at 75,128, on the page's click: same. Recorded rows: "3 Quest Points", "700 Coins", "Free use of the", "Al Kharid Toll Gate". Ours adds 500 Smithing and 500 Crafting xp, which Jagex added on 3 November 2026, after this recording. Their place above the coins follows Family Crest's scroll (4682, rev 243).

## Npcs

128 types were added; the quest's are below, the rest are generic world npcs or pets. No unused cache asset carries the quest's names. `Prince Ali` was never spawned in the palace; he is now.

| npc | recorded box | ours before | now |
|---|---|---|---|
| Hassan | 3299..3303, 3160..3166 | wander 5 | 3302,3163 r3 |
| Osman | 3288..3290, 3180..3182 | stood at 3286,3180 | 3289,3181 r1 |
| Prince (palace) | 3284..3288, 3159..3163 | absent | 3286,3161 r2 |
| Leela | 3110..3114, 3260..3264 | 3113,3263 r5 | 3112,3262 r2 |
| Ned | 3098..3100, 3257..3259 | 3100,3258 r5 | 3099,3258 r1 |
| Aggie | 3083..3088, 3256..3261 | wander 5 | r3 |
| Joe | 3121..3125, 3244..3246 | wander 5 | r2 |
| Keli | 3126..3129, 3244..3246 (2 views) | wander 5 | r2; ours also reaches 3130 and z 3242 |
| Prince (jail) | 3121..3125, 3240..3243 | wander 5 | r2 |
| jailguard | 3125..3129, 3247..3250 | wander 5, hunts | r2, does not hunt |
| jailguard two / three / four | fixed routes | wander 5 | patrols, periods 104 / 162 / 98 |

**Patrols.** Share of all recorded ticks on the route: two 8,067/9,551, three 2,480/2,705, four 2,029/3,179. The misses are mostly players in the way and fights. Jagex's three-patrol jumps from 3120,3237 to 3120,3233 after 32 ticks; ours walks it, so its lap is 165.

**Guards' fight.** Four swings, all by the four-patrol: `human_blunt_pound` and synth 2567 (ours: a punch, silent), 5 ticks apart; splats 1, 0, 0, 0. It turned on the recorder at five tiles both times. The guard by the door never turned: the recorder passed on the next tile [655] and stood within three for five ticks out of combat. One clean pass is thin evidence.

**Block kinds.** `npc_block_inventory.py`: facing and sequence only, none missing on ours. Stances: every multinpc's shell and rung agree (6 of 6). Player stance: `player_bas_spans.py` lists none.

## Unrecorded, from the wiki (unverified)

Hassan's other rows, "No." and repeats; Osman before, his questions and "You again"; Keli's "never heard of you", Katrine, "Hello again!" and tying her by talking; Joe before, his bribe, one beer, drunk and after; Leela before, her plan, lost key, the guard talk and after; the prince without the disguise; Aggie without the ingredients.

**Ours, with no source:** the furnace without a bar; Osman's line when shown both print and bar; Joe on a second visit after one beer, and his menu without beer; the locked cell's line (index 4336's); the shape of "other options" menus.

## Open

1. **Journal.** No recording opens it after the start and the wiki has no transcript (Jagex rewrote it on 14 January 2026). The text is ours. A session opening it at any stage would settle that stage.
2. **Ned after Dragon Slayer.** 1702 shows a "How did you get back from Crandor?" row; not built (Dragon Slayer I's content). Neither is his Fremennik Isles rope talk.
3. **Hidden multinpcs.** Jagex sends `[del]` for Keli and the prince when the stage hides them. Ours relies on the client drawing nothing for the `-1` rung; whether our server still sends the npc, and whether it blocks the tile, was not checked. A live-client read would settle it.
4. **Player facing after the rope.** Jagex sends angle 1536 at F+1 [713]; ours sent angle 0. Engine-side; the cause was not traced.
5. **Three-patrol's blocked leg**, above: what blocks 3120,3236 for Jagex's npc is unknown.
6. **Guard aggression.** A low-level session beside the door guard would confirm that he does not hunt.
7. **Not photographed.** Everything here is scriptrun; the fades, boxes and hidden npcs have not been seen in the client.
8. The C selftest `::princerun` now walks the stages and runs the real completion. It reaches `PRINCERUN OK` under scriptrun; the C selftest itself was not run.

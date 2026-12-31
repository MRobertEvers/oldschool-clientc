# Forester's Campfire (the OSRS bonfire)

Content: `OSRS-Content/osrs-content/scripts/skill_firemaking/osrs243/forestry_campfire.rs2`
(+ the use hook in `skill_cooking/osrs243/cooking.rs2 [oplocu,_cooking_fire]`, the log
table in `skill_firemaking/osrs243/firemaking.rs2`). Engine: `loc_lifetime` /
`loc_setlifetime` (opcodes 11375 / 11376), world queue 16 -> 256.
Test: `test/skills/forestry_campfire.lua` (scriptrun, tick log).

Sources: RSProx index **4405** (rev 241, "Forrester's Fire"), **4561** (rev 242, a
willow run to the last log), smoke from 4400 / 4405 / 4500 / 4561, and the OSRS wiki
page "Forester's Campfire" (modified 16 October 2026) for the burn table, the Check
tiers and the spacing line. Before this, the campfire locs (49927..49932), the 34
`forestry_campfire_burning_*` seqs and the smoke anims were all UNUSED in our tree;
"bonfire" had been ruled out as RS3 (docs/archive/2026-08/NEAR_REALITY_CONTENT_QUEUE.md D13).

## Actions in 4405 (campfire part) and verdicts

| tick | action | verdict |
|---|---|---|
| [115..148] | tinderbox on logs -> `fire` | generic firemaking, ours (`firemaking.rs2`) |
| [152], [334] | logs on `fire` (26185) | **this content**: becomes the campfire |
| [175], [195], [223], [276] | Tend-to (op1) | **this content** |
| [177] | Check (op2) | **this content** |
| [182] | Rest (op3) | **this content** |
| [322] | take ashes | generic |
| 4500 [3488] | raw trout on a campfire: cook panel | generic cooking: both locs are category `cooking_fire` |

## Timeline (O = op tick, L = a log's tick)

| event | recorded | ours (scriptrun) | verdict |
|---|---|---|---|
| burn seq `forestry_campfire_burning_<log>` | O (4405 [152], [175], [223]; 4561 [110]) | O [25], [74] | matched |
| first log; `fire` -> `forestry_fire` same rotation, shape 10 | O+5 ([157], [339]) | O+5 [30] | matched |
| per log: `map_anim_specific forestry_campfire_burning_spotanim`, `fire_lit` x2, xp, one log | every 9 ticks ([157,166], [200..255]) | [30,39,48,57,66], [79,88,97] | matched |
| seq again | L+6 ([163], [206], [234]) | L+6 [36..63], [85,94] | matched |
| seq before the last log | `_noloop` (4561 [584]) | `_noloop` [63], [94] | matched |
| last log | one `fire_lit` + "You finish adding the Willow logs to the fire." (spam) (4561 [587]) | same | matched |
| campfire gone | start(log) + sum(added): 157 + 102 + 9x3 = [286] | 30 + 102 + 4x3 + 3x10 = [174] | matched (rule) |
| ashes | with the loc_del ([286]) | [174] | matched |
| next beat after it is gone | "The fire has burned out." ([291]) | built | not driven by the test |
| smoke | 1 of 4 anims, gap 2 or 3 (1,233 / 1,276 of 2,509) | gaps 2 / 3 | matched |
| Check | `~mesbox` on O, tier by time left (85 left -> "The flames flicker gently.", [177]) | tiers from `loc_lifetime` | matched |
| Rest | "You rest by the welcoming fire." + seq `forestry_sitting_tea` at O+2, no `[bas]` ([184]) | O+2 [72] | matched |
| level-up mid-batch | holds, closing ends the batch ([166..175]) | weak queues | by construction |

## Open (each says what would settle it)

- Tend-to from sitting sends `seq -1` instead of the burn seq ([195]); ours sends the seq.
- Two unexplained `loc_add_change` re-sends of the same campfire ([256], [283]); not sent.
- UNVERIFIED (no recording): the Make-X title for several log types ("What would you like
  to burn?"), the Tend-to line with no logs, the 5-tile spacing boundary. A recording that
  presses Tend-to holding two log types settles the first.
- Coloured campfires need coloured logs, which this tree cannot light.
- Rest refused in PvP (wiki 17 Dec 2025): line unrecorded.
- Burn times for camphor / ironwood / rosewood are "Unknown" on the wiki: fitted
  `3 + floor(level x 7 / 15)` (10 of 11 known rows).

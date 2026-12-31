# Sheep Shearer against RSProx

**Recording:** index 4362, 2026-10-24, rev 241.1, world 631 (a normal world). The quest is [5..39], start to completion, with the twenty balls of wool already in the backpack. The rest of the session is [Ernest the Chicken](ernest_the_chicken.md).

**Also used:**

| session | what it gives |
|---|---|
| index 1603, 1604, 1605 (rev 225, world 367, normal) | shearing by the menu and by use-on, no shears, a sheep already shorn, the regrow, the bleating, every wander box, The Thing |
| index 3159 (rev 232, normal) | Fred after the quest, "I'm lost.", "I've seen The Thing!" |
| index 4523 [4183] (rev 242) | Fred's menu after the quest without The Thing |
| index 4361 | the quest's overview before it is started |
| index 1702 (rev 227, Leagues V) | the whole quest again: its 19 pages are 4362's word for word (19 of 19); 28 shears of the player's own, and the spinning |
| index 206 (rev 227, Leagues V) | shearing and The Thing, other players included |

**Our run:** `test/quests/sheep.lua` (the recorded flow) 30 pass, 0 fail, and `test/quests/_sheep_branches.lua` (everything else) 78 pass, 0 fail, each under three names, scriptrun on a private pack. No live-client check was made.

**Where it came from:** a LostCity port. 6 of the recording's 21 distinct pages were in it word for word. Pages no recording shows are the wiki's `Transcript:Sheep Shearer`, word for word, with unverified moods; they carry `[wiki]` in the script.

## Code

| file | what |
|---|---|
| `quests/quest_sheep/osrs243/quest_sheep.rs2`, `.constant`, `.varp`, `sheep_journal.rs2` | the counting, the reward, the stages, the journal |
| `areas/area_lumbridge/osrs243/fred_the_farmer.rs2` | every page of Fred's |
| `general_use/osrs243/shear_sheep.rs2` | shearing |
| `general/osrs243/flavour_text/sheep.rs2` | the bleating |
| `quests/quest_coldwar/osrs243/coldwar_lumbridge.rs2` (shared) | shearing The Thing |
| `skill_crafting/osrs243/spinning/spinning.rs2` (shared) | the wheel's batch; the invented XP bonus removed |
| `interface_chat/osrs243/chat.rs2` (shared) | the chat echo keeps the space after a dash that stands alone |
| `player/osrs243/player.varp` (shared) | `tracking_coins_gained` saved and sent |
| `areas/world/osrs243/m49_51.spawn` (shared) | a bronze axe that is not there, removed |

## Actions in index 4362

| tick | action | verdict |
|---|---|---|
| [2] | welcome screen, Play | generic |
| [5] | Fred's door | matches packet for packet: face, `loc_del`, `qip_sheep_shearer_poordooropen` at 3189,3276 rotation 2, synth 62 |
| [8], [15] | Talk-to Fred | this quest |
| [38] | closing the scroll | generic; the level-up follows a tick later on both sides |
| [87] on | Veronica, fountain, fence, leprechaun, compost, stamina potion, manor doors, logout | Ernest the Chicken's session: `ernest_the_chicken.md` |

Teleports: none. Scenes: none (no camera, fade, card or `cutscene_status`); `docs/quests/CUTSCENES.tsv` has the row. Stances: `player_bas_spans.py` lists none.

## Npc types

`rsprox_npc_types.py`: 48 types, none quest-named and unscripted. `content_asset_inventory.py --names 'sheep|shear|the_thing|fred_the_farmer'`: 0 unused symbols. (`the_thing_shear`, `shear_once`, `shear_sheep`, `penguinsheep_escape` and `sheep_atmospheric1` were all unused before, apart from the generated sound table.)

| type | verdict |
|---|---|
| Fred | wanders 5 round 3189,3273, out of his door when it is open (index 1604: 3186..3191, 3276..3278); ours the same |
| 16 unshorn sheep, 4 rams, The Thing | every one of the 21 boxes in index 1603 and 1604 is 5 tiles round our spawn row, clipped by the fences; ours the same |
| `lamb1`, `duck_update_on_land_duck`, `farmer_farming_on_49_51` | generic, spawned |
| `xmas22_goose` (12605) | generic, **not spawned by us**: Open |

## Stages and vars

| tick | var | ours |
|---|---|---|
| [27] | `sheep` (179) 0 -> 1 with the start line, on the click of "Yes, okay. I can do that." | same; was written after a page that does not exist, with no start line |
| [36] | `tracking_coins_gained` (4512) 200 -> 260 | same; the var was `temp, transmit=no`. It is kept over a logout: 4363 [0] sends 260 |
| [36] | `sheep` 1 -> **21**, then `qp`, `quests_completed_count`, the line, `disease` | same; was 22, against the cache's own `endstate=21` |

A part delivery's stage (1 + balls handed in) is LostCity's counting; no recording hands in fewer than twenty. Saves that hold 22 still read as complete.

## Fred [9..36]

All 22 recorded pages and boxes, their moods, line breaks and line heights, and both menus, equal ours; so do the 19 of index 3159. Compared mechanically on our packets.

| recorded | ours before | now |
|---|---|---|
| [9] "...You're not the one who keeps leaving all my gates open and letting out all my sheep, are you?" | 2004 wording | copied |
| [21..24] "What do you mean, The Thing?" and three pages, always | one of three menu answers, with other pages | copied |
| [24] "Start the Sheep Shearer quest?" Yes. / No. | "Yes okay. I can do that." in a three-way menu | copied |
| [27..32] the wool already in the backpack: six pages | missing: Fred had to be spoken to twice | copied |
| [33] box "You give Fred 20 balls of wool.", [34] "That's the last of them.", [35] "I guess I'd better pay you then." | game line, "I have your last ball of wool." | copied |
| [36] all twenty balls leave on the last page's click | nineteen left before it | same tick |
| accepted without wool: how to shear, free shears, how to spin [wiki] | missing | added |
| under way: counts, reminders, wool not yet spun [wiki] | two pages | added |
| 3159 [79] third row "Fred! Fred! I've seen The Thing!" and its twelve pages | missing | added, once the player has sheared or talked to The Thing |

## The reward [36..39]

| recorded | ours before | now |
|---|---|---|
| scroll "1 Quest Point", "150 Crafting XP", "60 Coins", model `shears` | "60 coins", model `coins` | copied |
| 150 Crafting XP | 200 when the player had spun all twenty | always 150 |
| jingle 154; level-up a tick after the scroll closes, jingle 36 | same | same |

The wiki's "additional 50 experience if you make the balls of wool on a spinning wheel" is the spinning's own 20 x 2.5. In index 1702 the player had spun all twenty and was paid 750 at that world's x5, which is 150. They spun before accepting, so a bonus only for wool spun during the quest is not strictly excluded.

## Shearing (index 1603 [144], [325], [402], [426], [465]; 1604 [8], [1984]; 1605 [423])

8 of 8 on one shape. O is the tick the player reaches the sheep.

| tick | recorded | ours before | now |
|---|---|---|---|
| O | seq 893, synth `shear_sheep` 761 delay 10 | no sound | same |
| O+1 | the sheep faces the player | same | same |
| O+2 | "You get some wool.", the wool, the shorn type, `enabled_ops`, level 0 | same | same |
| O+3 | "Baa!", `sound_area` 2053 range 5, face reset | no bleat, reset at O+2 | same |
| O+52 | the fleece is back (50 ticks after the change, 8/8) | 100 ticks | 50 |

- **A sheep never gets away.** 365 of 365 shears of an ordinary sheep whose end was in view gave wool (277 in 1702, 81 in 206, 7 in 1603 and 1604, other players' included; the 25 without a change of their own were a second player on the same sheep, or out of view). Ours failed one in four with "The sheep manages to get away from you!", a line no recording has. Removed.
- No shears (1603 [122]): "You need a set of shears to do this." Ours said "...a pair of shears to shear this sheep."
- Shears on a shorn sheep (1605 [426]): "This sheep has already been shorn." Matches.
- Two players on one sheep both get wool (1702 [7189..7191]); ours allows it.

## The bleating

"Baa!" with `sheep_atmospheric1` (2053), range 5, on the sheep's tile, every 25..49 ticks: 1,105 gaps in index 1603, 1604, 1605 and 4362, each value 31 to 58 times. A shear's own bleat restarts the count. The permanently shorn sheep by Lumbridge Castle do it too; rams, The Thing and the Zanaris sheep never do. Ours had two timers that nothing ever started, so no sheep made a sound. All 22 sheep types now do.

## The Thing (npc 731; index 1604 [1645..1657], 1702 [7255..7260], 206 [821..829])

| tick | recorded | ours before | now |
|---|---|---|---|
| O (a tick after a walk ends) | seq 893, synth `shear_once` 760, it faces the player | no sound, no wait, no face | same |
| O+1 | seq `the_thing_shear` 3570, synth `penguinsheep_escape` 686 | missing | same |
| O+3 | "The... whatever it is... manages to get away from you!", then it runs | "The sheep manages...", on O | same |
| 5 to 8 ticks later | it turns back to wandering (6 flights: 5, 5, 6, 6, 7, 8) | ran until the player left | 5 + random(4), fitted |

Talk-to without the penguin suit (1604 [1899]): the page matches; its mood is `chatshifty`, was neutral.

## The spinning wheel

Wool spins every 3 ticks: the first ball 2 ticks after the first spin starts, then every 3 (index 1702 [7454..7474], Leagues, so only a check on the wiki's 3). Ours has the same gaps.

**Every spin batch ended after one item**, for every fibre: the queued second spin had no active loc, so its `loc_anim` aborted the script. The wheel is now found again on each spin. `_sheep_branches.lua` spins three in one batch.

## Open

| what | what would settle it |
|---|---|
| Every `[wiki]` page's mood; accepting without wool; part deliveries (the box, when the balls leave, the stage) | a recording of the quest started with fewer than twenty balls |
| The journal under way and complete: LostCity's rows. The wiki says it was reworded on 14 January 2026 | a recording that opens it |
| When Fred's "I've seen The Thing!" row first appears: ours on either a shear or a Talk-to | a recording of Fred after only one of them |
| The Thing without shears, or with the shears used on it; shearing with a full backpack ("You don't have enough inventory space.") | a recording of each |
| How long The Thing flees: 6 flights fit a 5..8 roll, not a proven rule | more flights |
| Engine: an npc in `playerescape` re-sends its player face on every step (`torirs_server_world.c:19916`, sent whenever the angle to the target changes). The Thing's recorded flights send it once | an engine fix; not made here |
| `xmas22_goose`: one goose at 3180..3185, 3290..3296, in 1702 (2025) through 4523 (2026-11). Its spawn tile is not fixed by its box, and its Pet op has no script | a session that pets it |

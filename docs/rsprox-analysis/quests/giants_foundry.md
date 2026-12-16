# Giants' Foundry (the minigame) from RSProx index 4753 and recording 96

The minigame Kovac runs after Sleeping Giants (`varbit_sleeping_giants` 30). The quest itself is
[sleeping_giants.md](sleeping_giants.md).

**Sources**

- **Index 4753** (rev 243.1, 2026-12-13): three swords end to end, the reward shop opened three times, a
  crucible fill by item use, the bucket pile and the waterfall. Transcribed default, `--bas` and `--raw`.
  The master index was spliced from 4677 (`tools/rsprox/splice_master_index.py`), with the 1.0.6 classpath.
- **Index 4754** (rev 243, 2026-12-13, the owner's "fuckups" session): two swords, the second ruined on
  purpose. It covers the wrong tool, a quality-0 hand-in, cooling to 0, the full fast tables both ways, leaving and
  re-entering with a preform, and a take from the storage. Transcribed default and `--bas`. It needed the
  1.0.6 classpath and 4753's master index spliced in (the original is kept as `idx4754.rev243mi.bin`).
- **Recording 96** (rev 227, Leagues V, numeric ids): 26 swords, mould purchases, item purchases, the
  overflow box, and the "no commission" and "no mould" lines.
- **The wiki** (Giants'_Foundry oldid 15421997; Transcript:Kovac oldid 15162322): only what no
  recording shows. Each such row is marked UNVERIFIED.

**Content**

- `OSRS-Content/.../quest_sleepinggiants/scripts/gf_minigame.rs2` (new): the commission, Kovac's ops,
  the hand-in, the timer, the reward, the sections and sweet spots, the shop, the moulds and the metals.
- `sg_commission.rs2`, `sg_refine.rs2`, `sg_repairs.rs2`, `sleepinggiants.rs2`: the quest's own code,
  extended so that every rule the quest pinned takes its minigame form after stage 30.
- **Test:** `test/minigames/giants_foundry.lua` (scriptrun, 70/70). `test/quests/sleepinggiants.lua`
  still reads 134/136 on scriptrun; the two failures are the driver's `unsupported` op-visibility reads.

## Action inventory (4753, `rsprox_actions.py`)

| first tick | action | count | verdict |
|---|---|---|---|
| 5 | welcome_screen play | 1 | the recorder's login |
| 17 | giants_foundry_chest op1 | 5 | generic: the bank (`~openbank`) |
| 23..74, 446..456, 990, 1453 | bank tabs, items, quantity X, deposit | many | generic bank; the recorder's own withdrawals |
| 34..40 | skill guide | 3 | the recorder's own |
| 81 | Varrock teleport | 1 | the recorder's own (spell) |
| 164..199 | GE clerk, GE offers, banker | many | generic; the recorder buying bars |
| 205 | worn slot 2 op 5 | 1 | generic jewellery teleport (the recorder's) |
| 305 | bankdoor_l | 1 | generic door |
| 414 | giants_foundry_entrance | 1 | **this content**: the public foundry (`~sg_enter_foundry`, stage >= 25) |
| 457 | crucible op1 | 12 | **this content**: §Crucible, §Pour |
| 470 | Kovac op4 Commission | 2 | **this content**: §Commission |
| 478 | mould jig op1 | 7 | **this content**: §Mould, §Lift |
| 482, 484, 490 | mould screen content / side_menu / set_button | 17 | **this content**: §Mould (the quest's screen, `sg_commission.rs2`) |
| 517, 518 | waterfall op2 / op1 | 15 / 20 | **this content**: §Refinement (cool fast / slow) |
| 527 | trip hammer op1 | 24 | **this content**: §Refinement |
| 592 | polishing wheel op1 | 16 | **this content**: §Refinement |
| 625, 631 | lava pool op2 / op1 | 13 / 14 | **this content**: §Refinement (heat fast / slow) |
| 811 | grindstone op1 | 18 | **this content**: §Refinement |
| 946 | Kovac op5 Shop | 3 | **this content**: §Shop |
| 948 | Kovac op3 Hand-in | 4 | **this content**: §Hand-in |
| 1458, 1464 | steel / mithril bar used on the crucible | 2 | **this content**: §Crucible (by use) |
| 1870 | my2arm_throne_room_buckets op1 | 1 | **this content**: §Buckets |
| 1885 | bucket used on the waterfall | 1 | **this content**: §Buckets |
| 1909 | logout | 2 | generic |

**Teleports:**

- [84]: Varrock teleport. The recorder's own.
- [208]: a jewellery teleport. The recorder's own.
- [432]: the cave mouth into the public foundry. The quest doc's "Into the public foundry" row; ours is
  `~sg_enter_foundry` → `p_telejump(^sg_foundry)`.

**Npc types (`rsprox_npc_types.py --unscripted`):** 59 types; none is quest-named and unscripted. The
foundry's types are the two Kovac shells, both scripted. The rest are world npcs and pets.

## Stages and vars

| var | recorded | ours |
|---|---|---|
| `varbit_sleeping_giants` | 30 throughout | the minigame runs at >= 30 (`^sg_complete`) |
| commission words 13907 / 13908 | written with the commission page, cleared on the hand-in's continue | same |
| `giants_foundry_reward_shop_points` (3436) | sent on every change: 0 → 89 → 195 → 284 | was `temp, transmit=no` in the generated block; now `perm, transmit=yes` in `sleepinggiants.varp` |
| `giants_foundry_reward_shop_selected_item` (3435) | sent (96 [12284]) | was `transmit=no`; now `transmit=yes`, temp |
| seeds 13940..13946, quality / start quality / difficulty | as below | same values on the same ticks |
| our own: `torirs_gf_start`, `_best_quality`, `_best_secs`, `_swords`, `_sweet_at` (perm), `_shop_pick` (temp) | server-only | new lines at the end of `pack/osrs243/varp.names` |

## Commission (Kovac op4)

| R (4753 [470..475]) | ours | verdict |
|---|---|---|
| words varbits, `chatmodal_unclamp` 1, the page "Make <col=ef1020>Broad Light</col> sword." (chatneu1) on one tick | same tick, same packets | matched |
| word 1 from {Broad, Heavy, Light, Narrow}, word 2 from {Flat, Heavy, Light, Spiked}, never both Heavy and Light (96 26/26, 4753 3/3) | `gf_roll_commission` | matched; the test checks it |
| a second op4: "Kovac give commission already. Go make me <col=ef1020>Narrow <col=ef1020>Heavy</col> sword." | same text | matched |
| Kovac turns to the player on page+1 ([476]) and resets when the player walks off ([479]) | was never turned; now `~gf_kovac_turn` (playerfaceclose) | fixed |

## Crucible

| R | ours | verdict |
|---|---|---|
| op1 (4753 [458..459]): face on L+1; on L+2 the skillmulti "What metal would you like to add?" with all six bars, the count at the most carried | the menu was on the face tick; `p_arrivedelay` added | fixed |
| the choice: `sg_crucible_add` sound (2725), the count varbits, the one-object box "You add 14 Mithril bars to the crucible." | same | matched |
| by use (4753 [1458], 96): "How many would you like to add?" 1, 5, X, All when 5 or more are held | same | matched |
| the overflow box (96): "Adding this item will overflow the crucible. You will lose 12 bars worth of Steel. Are you sure you want to add it?" No./Yes. | `~sg_objbox_confirm` | built; not on scriptrun |
| on the box's continue (96 [21402]): "You need to add 14 more metal bars worth of material to pour the crucible into the mould jig." | same | matched (4753 [464] closed its box with a click, so it has no line) |
| the minigame takes all six metals and scores them by the wiki formula (14 mithril + 14 steel = 65, 4753 3/3) | `gf_metal_score` | matched |
| the menu's framing (`chatmodal_unclamp`, 2379, the padded name list, `skillmulti_previousselection`) | missing in the shared make-X | DEFECTS `CONTENT-SKILLMULTI-FRAME` |

## Mould

| R | ours | verdict |
|---|---|---|
| jig op1 (4753 [478..480]): face on L+1, the screen on L+2 (2524, opensub 718, side_menu 0..63, content 0..544) | the screen was on the face tick; `p_arrivedelay` added | fixed |
| a set jig reopens the screen ([492]) | same | matched |
| "You need a commission before you can set up the mould." (96 [11268]) | same | matched |
| moulds 1..5 of each part need buying (varbits 13916..13930, structs 4297..4301 / 4308..4312 / 4319..4323) | `gf_mould_unlocked` | matched; the quest allowed only parts 6..11 |

## Pour

| R (4753 [500..507]) | ours | verdict |
|---|---|---|
| L+1 face; L+2 `human_push`, `sg_crucible_pour_start`, `loc_anim_specific giants_foundry_crucible_pour01`; +1 alloy difficulty; +6 mould 2, counts 0 | the push was on the face tick; `p_arrivedelay` added; the rest on the same ticks | fixed |
| no 10/28 count drop in the minigame (4753 3/3; the drop is the quest's, 4752) | quest only | matched |
| "I'll need to set the mould up before pouring metal into it." (96 [11850]) | same | matched |

## Lift

| R (4753 [509..511]) | ours | verdict |
|---|---|---|
| L+1 face; L+2 mould 3, difficulty, quality, start quality, the old seeds cleared and the new ones set, temperature 987..999, the mould picks cleared, mould 0, `bf_cooldown`, the hud | the lift was on the face tick (fixed with the jig's `p_arrivedelay`); the same writes | fixed / matched |
| seeds: section 0 the hammer; adjacent sections differ ([0,2,0,1,0], [0,1,0,1,2], [0,1,0,2,0]) | `gf_roll_sections` | matched (the test checks adjacency) |
| "Your Ice gloves cool the preform as you reach for it." | same; the smiths gloves (i) added (UNVERIFIED line) | matched |
| combat tab title and category text | not sent by anything | DEFECTS `CONTENT-COMBAT-TAB-TEXT-NOT-SENT` |

## Refinement

| rule | R | ours | verdict |
|---|---|---|---|
| the section's tool | seed k: 0 hammer, 1 grindstone, 2 wheel (200/200 works used it) | `gf_section_tool` (the quest keeps hammer, grindstone, wheel) | matched |
| bands | width 333 - difficulty*167/130; hammer hot, wheel cold | unchanged | matched |
| hammer beat | every hammer work on map_clock % 5 = 0, the trip hammer's own beat: 1..5 ticks after the start (4753 12/12, 4752 4/4) | was start+2 then every 5; now on the beat | fixed |
| grindstone / wheel | first work start+3, then every 2 (4753 13/13, 4752 6/6) | was start+2; now +3 | fixed |
| steps | hammer +20 / −25; grindstone +10 / +15; wheel +10 / −17 | unchanged | matched |
| mistake (out of band) | quality −5, `glassblowing`, the heat change still made, no progress, no line, the run goes on ([744], [1265]) | `gf_mistake` (the quest keeps Kovac's stop and −10) | built; test row `mistake.cost` |
| sweet spot | opens on the crossing work (6122 = 1); a click sets 2; the bonus on the run's next work: +50 gain, `bell`, 6122 = 0 | unchanged timing; positions rolled per sword (packed in `torirs_gf_sweet_at`), 2 below 6 sections, 3 from 6 | matched |
| the bonus below the start quality | +5 (capped) and "Your quick reactions allow you to repair some of the quality of your preform!"; at the start quality "...find the perfect position to work the preform!" ([868]) | same; the quest's unit stays 10 | built; the test sees 72 → 77 |
| finish | "@mes_hl_gre@You have successfully finished the sword. You should give it to Kovac for a reward.</col>", `giants_foundry_finish_sword`, `blade4_5` (4753 3/3, 96 26/26) | same (the quest keeps the player's line) | matched |
| lava at the top | the step to 1000 taken, then "The preform is already hot enough. You'll gain nothing from heating it further." in a box, the run ends ([761..762]) | `~sg_hot_enough` (was an invented one-line `mes`) | fixed; test row `lava.hot_enough` |
| slow heat / cool | −7, −8, −9, −11 on successive ticks, the preform's own −1 a separate write ([777..780]) | was the fast table × 7/27; now `gf_slow_step` | fixed; test row `slow_cool.steps` |
| fast heat / cool, the whole table | 4754 quench 960 → 0 ([639..655]): 27, 30, 33, 37, 41, 45, 49, 53, 57, 62, 67, 72, 77, 83, 89, 95, then the clamp; dunk 0 → 1000 ([672..688]) the same steps up | `sg_fast_step`, unchanged | matched (16/16 both ways) |
| the box's tick | the loop animation once more with the box (4753 [762]; 4754 [656], [689], [694]: 4/4) | the box with no animation | fixed |
| cooled to 0 | the step to 0 taken ([655]); the next tick the animation and "The preform is already cold enough. You'll gain nothing from cooling it further."; an op at 0 is the box on the op's tick, no animation ([660]) | the run ended silently | fixed; test rows `waterfall.cold_enough`, `waterfall.cold_op` |
| the wrong tool | grindstone on a hammer section ([581]), wheel ([594]), grindstone again ([620]): −5 and `glassblowing` per work, the tool's heat change (+15 / −17) still made, no progress, no line, the run goes on | `gf_mistake` | matched; test row `wrong_tool.cost` |
| ruined (quality 0) | the mistake that reaches 0 ([714]) says nothing; the loop animation on [715]; on the next work tick ([716]) "@mes_hl_red@This sword is too damaged to keep working. You should give it to Kovac and try again.</col>" and `[sequence] -1`, and the run is over | was the line in `<col=ff0000>` on the 0 tick itself | fixed; test rows `ruin.line` (two ticks after), `ruin.stopped` |
| buckets | "You take an empty bucket." with `human_pickupfloor` (10) and `pick2` ([1870]); "You fill the bucket from the waterfall." with `human_pickuptable_walkmerge` and `tap_fill` ([1885]) | the quest's invented lines replaced | fixed |

## Hand-in (Kovac op3)

| R (4753 [948..956]) | ours | verdict |
|---|---|---|
| "Hmm... sword look good. Hand over." on the op tick | same, one tick later in the test (the driver walked) | matched |
| on its continue, in order: "Kovac deposits 14,520 coins into your bank as payment.", points += quality, the six varbits cleared, the summary box (line height 17), the jingle, the hud closed | same order and packets | matched |
| `gf_perfect_sword_jingle` (ours `sword_good_hand_over_giants_foundry`) only when quality = start quality (96 19/19 and 0/7) | same | matched |
| `midi_song silence` with the jingle | missing in the engine | DEFECTS `SERVER-JINGLE-WITHOUT-SILENCE` |
| XP (q²/73 + 3q/2 + 1) × 30, coins 2 × XP (all 29 swords) | same | matched |
| the time: minutes and seconds of the clock subtracted separately, with no borrow ("4m 45s"; 96's "5m 38s" for 4m38s) | `gf_sword_minutes` / `gf_sword_seconds` | matched |
| best = highest quality, then the shorter time | same | matched |
| on the box's continue: "Total swords made in the Giants Foundry: N", then "Receive another commission?" Yes./No. | same | matched |
| `bank_add_lastslot`, `tracking_coins_gained` | engine bank bookkeeping, not sent by ours | named, not foundry content |
| Kovac turns on page+1 ([949]) | `~gf_kovac_turn` | fixed |
| ruined (4754 [723..734]): "Sword no good. Give it here."; on its continue 60 coins, the five varbits (quality already 0), the summary "at quality: 0 ... 30 Smithing XP and 60 coins.", no points, no jingle; "Total swords made..." on the box's continue | same (was the wiki's, UNVERIFIED) | matched |

## Leaving with a preform, and the storage (4754)

| R | ours | verdict |
|---|---|---|
| exit op [553], face [554] (O); O+1 busy, `if_closesub 161:8 giants_foundry_hud`, then the fade | the exit kept the preform in the hands | fixed: `~sg_hud_close` before `~sg_fade_out` |
| O+3 the teleport to 3361,3148 | same | matched |
| O+4: `giants_foundry_preform_stored` = 1, "@mes_hl_gre@You place the preform in the handy storage area. It should stay nice and warm there.", the fade back, the worn slot emptied (`human_ready` stance), the combat tab with no title, then the fade's overlay closed at once (a plain exit closes it at O+6, 4752 [870]) | same packets on the same ticks (wire log, run_x 232..235) | fixed |
| the heat kept while stored (984 → 982 after the take) | the cooling timer cleared on the store | matched; test row `exit.kept_warm` |
| entrance: face O [562], fade O+1, teleport O+3; at O+4 "@mes_hl_red@You notice your current commission is being kept warm in the preform storage." ahead of the fade back; overlay closed O+6 | the line only at login, uncoloured | fixed: `~sg_stored_line` on the arrival tick; the login keeps it (the wiki's, UNVERIFIED there) |
| storage op: face L+1, the answer L+2, every time (4752 [1382], [2194], [2223]; 4754 [577]: 4/4) | answered on the face tick | fixed: `p_arrivedelay` |
| the take ([577]): stored = 0, "You take the preform from the handy storage area. It will start to get cold now.", `human_furnace`, the preform worn (`human_elder_maul_*` stance), the combat tab titled "Preform", `if_opensub 161:8 giants_foundry_hud` | same order | matched; test row `storage.take` |
| Ice gloves on a lift ([75], [549]): "Your Ice gloves cool the preform as you reach for it." | same | matched (was from 96) |

## Shop (Kovac op5)

| R | ours | verdict |
|---|---|---|
| 4753 [946]: 2524(-1,-3), opensub 753 mainmodal, `reward_shop_init`, list 0..312 OP1-4, dropdown 0..12 OP1 | same, packet for packet | matched |
| Kovac does not turn | does not | matched |
| a mould (96 [12284]): varp 3435 = entry, the unlock varbit, 3435 = 0, the points, "Kovac hands you a mould, which you add to the library of moulds you already have stored here.", `coins_jingle_1`, 6083(1) | same | matched; test row `shop.mould` |
| an item: "Kovac hands you your reward.", the item, `coins_jingle_1` | same | matched; test row `shop.grog.have` |
| too poor: "You do not have enough Foundry Reputation to buy that." + `pillory_wrong` | same | matched; test row `shop.poor.line` |

## Npcs

| type | R | ours before | ours now |
|---|---|---|---|
| `giants_foundry_kovac_multi` (inside) | STILL on 3369,11486 in every life (4753 ×2, 4752), spawned north-west | wandered 5 tiles (the generated `defaultmode=wander`), facing south | `defaultmode=none`, `wanderrange=0`, `facing=northwest` in `sleepinggiants.npc`; generated lines deleted; spawn angle 768 |
| `giants_foundry_kovac_multi_outside` | STILL on **3361,3148**, north-west (4752) | on 3361,3147 (Quest Helper's tile), wandering | moved to 3361,3148; same fields |
| Kovac `[facing]` blocks | 18 (to the talker on page+1, reset when they leave) | 0 | 5 in the test, on the recorded ticks |

## Defects found and fixed (2026-12-13)

| what | before | after |
|---|---|---|
| the minigame | post-quest Kovac said "Good forging."; ops 3, 4 and 5 unbound; no reward, timer, points or shop | `gf_minigame.rs2` |
| Talk-to after the quest | "Good forging." | the wiki's menu (UNVERIFIED) |
| crucible | bronze and iron only | six metals, the wiki score |
| moulds 1..5 | unusable | bought in the shop |
| refinement | pinned to the quest's three sections and fixed sweet spots | the seeds and rolled sweet spots after the quest |
| tutorial gates | the crate, the crucible and the jig read the quest's tutorial varbit after the quest | quest-only, as the tool gates already were |
| timing | the pour, the crucible menu, the mould screen and the lift were all one tick early; the hammer was off its beat; the grindstone and wheel worked a tick early | as recorded (also in the quest, whose recording agrees) |
| lines | "You take a bucket from the pile.", "You fill the bucket with water from the waterfall.", "The preform is as hot as it can get." | the recorded lines |
| Kovac | wandered; one tile off outside; never turned to the player | as recorded |
| shop varps | not sent, not saved | sent; points saved |

## Open

- **Talk-to after the quest and the hand-in refusals.** No recording; the lines are Transcript:Kovac's
  (UNVERIFIED). A recording that talks to Kovac after the quest would settle them.
- **Slow steps past the fifth**: 7, 8, 9, 11, 13 are recorded (4753, 96); 4754's slow runs were two steps
  long. Past the fifth the table continues the fast table's growth (UNVERIFIED). A Heat-preform or
  Cool-preform held for six or more ticks would settle it.
- **Double ammo mould without Dwarf Cannon**: our refusal line is invented. The entry's own text states
  the requirement. 4754 bought no mould. A purchase attempt by an account without Dwarf Cannon would settle it.
- **Bars beyond the crucible's room by the menu**: the count is capped at the room (UNVERIFIED). 96's
  overflow box covers the by-use path. 4754 filled 14 + 14 by the menu ([532], [537]) and never went
  past the room. A menu pick with more bars than the crucible has room for would settle it.
- **The stored-preform line at login**: the wiki's; 4754 records it only on entering the foundry.
- **Generic gaps the audit met** (DEFECTS.tsv):
  - `SERVER-JINGLE-WITHOUT-SILENCE`
  - `CONTENT-COMBAT-TAB-TEXT-NOT-SENT`
  - `CONTENT-SKILLMULTI-FRAME`

# Sleeping Giants from RSProx index 4752 and recording 96

Two recordings play the whole quest:

- **Index 4752** (rev 243.1, world 475, 2026-12-12). The strike at tick 389,
  the scroll at 2250. It also walks out of the introduction, leaves and
  re-enters the cave, opens the journal at stages 5, 10, 15 (three tool
  states) and 25, asks about every repaired tool again, tries every public
  tool before the commission, and stores the finished sword before handing it
  in. The port was re-audited against it on 2026-12-12 (below).
- **Recording 96** (rev 227 Leagues V, 2024-11-30). The quest was first built
  against it on 2026-10-18. Its sections follow the 4752 ones.

Transcribing 4752 needs the rev-243 recipe: RSProx 1.0.6's classpath and the
spliced master index (`tools/rsprox/splice_master_index.py`), then
`rsprox_index.py get 4752 [--bas|--wire] --force`. The audit tools of this
pass are in `build/sleepinggiants_private/` (pagecheck.py, journals.py,
wikicheck.py, win.py).

## 4752: stages

| Stage | Tick | Goes out with |
|---|---|---|
| 5 | 389 | the Yes; "You've started a new quest: @q_mes@Sleeping Giants</col>" |
| 10 | 656 | the copy and the lock, T+2 after the fade |
| 15 | 851 | "We fix tools..." |
| polish 1, 2 | 926, 980 | the talk's last page; the repair |
| grind 1, 2 | 1038, 1064 | the same |
| hammer 1, 2 | 1131, 1302 | the same |
| 20 | 1335 | "Kovac agree. Ready to make sword?" |
| 25 | 1357 | "...then we can start.", with the fade |
| tutorial 5..50 | 1440..1683 | as recording 96 |
| tutorial 55, 60 | 2233, 2241 | the hand-in |
| tutorial 65, stage 30 | 2250 | the last page |

## 4752: action inventory

| First tick | Action | Verdict |
|---|---|---|
| 6..264 | bank, Grand Exchange (feathers, wool), withdraws | the recorder's own errands; generic |
| 260 | worn glory op 5 (Al Kharid), teleport at 264 | generic jewellery teleport (`amulet_of_glory.rs2`); not re-audited in this pass |
| 268 | bank door | generic door |
| 354 | Hill Giant op 1 (x3) | this content: the start, and the stage-5 re-talk at 632 |
| 627 | quest list op 2, journal close (x14) | this content: the journal, below |
| 765 | cave entrance (x2) | this content: re-entry replays the cutscene; the walk in |
| 863 | cave exit | this content: the walk out |
| 877 | quest Kovac op 1 (x11) | this content |
| 889..947 | drop oak logs, nails, chisel, hammer in the copy | this content: the drop warning |
| 965..969 | take them back | generic ground items |
| 897..1094 | the three tools (x15) | this content: talk, materials box, repair, re-inspect |
| 1150..1270 | the quest set's lava, storage, chest, jig, crucible, crate, waterfall | this content: the inspect pages |
| 1369..1416 | the public tools before the commission | this content: the refusals |
| 1425 | public Kovac op 1 (x21) | this content |
| 1458..1620 | crate, crucible (bars and use-on), count dialog, mould jig | this content, as recording 96 |
| 1693 | settings icon | the recorder's own |
| 1939, 2004 | waterfall / lava op 2 | this content: refinement |
| 2178 | worn slot 3 op 1 (x4) | this content: the preform cannot be unequipped |
| 2257 | quest rating 5 | generic (questscroll.rs2) |
| 2265 | logout | generic |

## 4752: scenes

Every fade has the same five packets: the overlay's message blanked, the
overlay (re)opened, script 948 black over 50 cycles, the health bar hidden and
emptied (2249). Ours: `~sg_fade`.

| Scene | Ticks | Shape | Ours |
|---|---|---|---|
| Introduction | 654..857 | T blank box + fade out; T+2 copy, stage 10, player 38,27 facing north, `anim(null)`, the lock; T+3 cutscene set, Kovac 40,27 (spawned south, faced to 40,28), music, cam cut; T+4 cam drift, fade in over the blank box; T+5..T+10 walk 39,28..39,33; T+17 / T+25 face 34,38 / 46,38 + `emote_think`; T+33 "Woah..." facing Kovac; its click: cam cut, walk back to 39,29 under the blank box, next page click+2 | `~sg_cutscene_intro` |
| Introduction end | 852..857 | blank box + fade on the click; +2 unlock, cutscene Kovac -> quest Kovac (faced 41,31), quest set, `cam_forceangle(250,0)`; +3 fade in, box closed; +5 overlay closed | `~sg_intro_end` |
| Walking out of the introduction | 754..760 | a floor click closes the page; A fade + blank box; A+3 unlock, outside on 3361,3148 facing 3361,3146, the copy gone; A+4 fade in, box closed; A+6 overlay closed; stage stays 10 | `[softtimer,sg_intro_watch]` + `[queue,sg_intro_abort]` |
| Cave mouth, both ways | 863..877 | O face; O+1 fade; O+3 move (in: 38,27 facing north, quest Kovac added); O+4 fade in (in: the Foundry plays); O+6 overlay closed | `[oploc1,giants_foundry_entrance/exit]` |
| Stage 10 re-entry | 765..851 | the cave op, then the whole introduction again | `@sg_follow_in` after `p_arrivedelay` |
| Into the public foundry | 1357..1362 | last page + stage 25 + blank box + fade on one tick; +1 minimap 2 / toggle 2; +2 public 3366,11495 (facing reset), quest Kovac gone, public Kovac; +3 fade in, box closed, minimap 0, music; +5 overlay closed | `~sg_into_public_foundry` |

The lock (656) and unlock (854) are Misthalin Mystery's frame with
`fov_clamp` 3 and the area sounds at 100: the five `cam_shake` clears, 6021,
the side panels, 5485 / 5487, `minimap_toggle`, `cam_unlock(false)`.

## 4752: defects found and fixed (2026-12-12)

| Defect | Was | Now |
|---|---|---|
| start line | `<col=0ab0ff>` | `@q_mes@` |
| stage-5 re-talk | "Please... follow in." only | the naming conversation again |
| fades | overlay + 948 only | the five-packet fade; scenes open the blank box |
| lock / unlock | no area-sound varps, draw distance, shakes, 6021, highlighting, toggle, cam_unlock | the recorded frame |
| cutscene Kovac | faced south | faced 40,28 |
| quest Kovac | faced 40,31 | faced 41,31 |
| intro walk | the player stood still; faced 39,29 | walks up the hall and back, faces where recorded |
| walking out of the introduction | the player was left locked in the copy | the recorded abort |
| cave mouth | bare teleports | fades on the recorded ticks; outside landing 3361,3148 (was 3361,3149) |
| after the repairs | one talk to stage 25 | stage 20 at "Kovac agree"; the stage-20 talk "Okay little one... ready to make sword now?" |
| move to the public foundry | faced the trip hammer | facing reset; blank box; minimap toggles |
| repairs | Yes/No first, then "You will need..." as a mesbox | the materials object box straight after the talk, no menu ([1131], [958], [1038]); grindstone "...to fully repair..." |
| repaired tool re-op | "The X is repaired. I should tell Kovac." (invented) | "What did this thing do again?" and Kovac's explanation |
| drop in the copy | dropped | the warning and "Select an option" |
| public tools before the commission | worked / inspected | "Maybe I should talk with Kovac first..."; lava and waterfall "You need a giant sword preform equipped to use this tool." |
| re-talks at tutorial 10 and 40 | other lines | "What was I suppose to be doing again?", "What do I need to do again?" |
| crate when taken | spam "You search the crate..." | mesbox "You've taken all you can from the crate." |
| jig when set, crucible before the pour talk | spam / pour | the recorded player lines |
| storage | invented lines | "There is nothing in the storage area to take.", the "handy storage area" lines, `human_furnace` |
| unequip the preform | invented | "You should place the preform into the preform storage if you want to unequip it." |
| hand-in with the sword stored | "Preform in storage..." (invented) | "Hmm... where is it?" branch |
| sweet spot line | `<col=229628>` | `@mes_hl_gre@` |
| reward scroll | "Access to the Giants' Foundry" | "Access to the Giants'" / "Foundry" |
| journal | invented text | the recorded rows |
| moods | 9 neutral | as recorded (quiz, sad, shock, confused) |
| intro walk's first step | north first, the diagonal last | the diagonal first ([659]: 38,27 -> 39,28), then north |
| Kovac at stage 15 | wandered 5 tiles round 40,27 (the generated `defaultmode=wander`), `maxrange=7` cut the hammer walk at 37,31 | stands; attends the tool the player goes to (below); `sleepinggiants.npc` states both Kovacs' movement |
| a caught sweet spot | the click took the tick's place in the work loop, the run saw a gap and stopped: the preform cooled, the sword never finished | the click steps the loop (`sg_use_tool`); +60 at 420 and 840 |
| the gate's sweet-spot row | could never read `varp_torirs_sg_sweet` (id 16778720 since the 12-11 rename): `DriveState_VarpContent` bounded ids by `TORIRSSERVER_VARP_COUNT` | the slot map (`ToriRSServer_VarpSlot`), varp and varbit reads, src/plugin/torirs_plugin_drive_state.c |

### Kovac's attending (stage 15)

Fitted over all 11 recorded walks ([1090..1297],
`build/sleepinggiants_private/kovac_fit.py`): every third tick (10 of the 11
start on a tick = 1 mod 3) he reads the player's tile; the target whose face
tile is nearest, within 2 (Chebyshev), becomes his and he walks to its stand;
the tick after he arrives he faces it, and again every third tick. The same
rule explains why he never moved while the player worked the wheel (37,29)
and the grindstone (36,36) before [1090]: both are 3 from every face tile.

| target | stand | face | recorded |
|---|---|---|---|
| trip hammer | 37,37 | 37,41 | [1090], [1270], [1294] |
| lava pool | 40,40 | 44,41 | [1153] |
| chest | 40,37 from the north, 41,36 from the south | 47,37 | [1186], [1204] |
| jig | 40,32 | 42,32 | [1192], [1255] |
| supply box | 41,30 | 42,27 | [1243] |
| waterfall | 38,31 | 31,33 | [1279] |
| grindstone | 38,34 | 33,35 | [1288] |

Ours (gate run 2026-12-12, tick log): to the grindstone stand 193..199, face
33,35 at 200; to the hammer stand 286..288, face 37,41 at 289; re-faced every
third tick between. Not reproduced: the two single steps with a face to the
player at [1203] and [1277..1278] (the walk starts a tick or two early, then
goes on to the stand).

## 4752: journal

Rows sent as `@qj_normal@` / `@qj_highlight@`, written as `<col=000080>` /
`<col=800000>` with Jagex's stray tags kept (`sleepinggiants_journal`).
Recorded: stage 5 [627], 10 [760], 15 with no tool looked at [859], 15 with
the wheel repaired [995], 15 with the grindstone repaired and the trip hammer
looked at [1237], 25 [1362..2200]. UNVERIFIED: the grindstone's and the
wheel's "requires" rows, stage 20 (given 25's rows), stage 30. The wiki has
no `Transcript:Sleeping Giants/Journal`.

## Open (4752)

Quest gate 2026-12-12: 136/136 (`build/quest_gate/sleepinggiants`).

- **Kovac's early steps with a face to the player** at [1203] and
  [1277..1278]: one recording, two instances, no rule found.
- **The intro's last facing** goes out with "Did you build this?" (697), two
  ticks before the recorded 699, when the walk back ends.
- **Crate before the commission** in the public foundry: never clicked;
  given the other tools' line. UNVERIFIED.
- **An unfinished sword stored at the hand-in**: given the finished sword's
  branch. UNVERIFIED.

## Recording 96

Recording 96 is a Leagues V session (rev 227, 30 Nov 2024). It plays the
whole quest, from striking the Hill Giant (tick 10026) to the reward scroll
(tick 10856). Afterwards it plays about 30 Giants' Foundry swords. The quest
in `OSRS-Content/.../quest_sleepinggiants/` was rebuilt against it on
2026-10-18.

To reproduce the timeline:

    python3 tools/cox/rsprox_fetch.py get 96          # from the NAS mirror
    <transcribe 96>                                     # see the rsprox memory note
    python3 -I tools/rsprox/rsprox_timeline.py ~/.rsprox/binary/archive/96.txt 10020 10870 > t.txt
    python3 -I tools/rsprox/rsprox_annotate.py t.txt    # names the rev-227 ids from our compacks
    python3 -I tools/rsprox/rsprox_pages.py ~/.rsprox/binary/archive/96.txt 10020 10870   # every page

Leagues relics do not touch anything below except XP. Leagues V multiplies
XP by 16: the recorded per-action 72/51/52 are the wiki's 4.5/3.2/3.3.

## Stages and bits (all recorded)

| Bit | Values |
|---|---|
| `varb13902` stage | 5 at the Yes; 10 when the copy opens; 15 at "We fix tools..."; 20 in the talk after the repairs; 25 when Kovac "gets things ready"; 30 at the end |
| repair bits 13904..13906 | 1 when the repair is offered (just before its Yes/No); 2 when repaired |
| `varb13903` tutorial | 5 words given, 10 sent to the crate, 15 crate taken, 20 first metal in, 25 full, 30 mould talk, 35 mould set, 40 pour talk, 45 poured, 50 preform, 55 handed in, 60 "Kovac take care of it", 65 done |
| alloy / difficulty | 5 for 16 bronze + 12 iron. The wiki metal score is 19, and every minigame pour later in the session matches the wiki formula (89, 130). So the quest pins it. |
| quality | alloy + mould score: 5 + 16 + 14 + 6 = 41 (Medusa ricasso, Medusa blade, saw tip on Flat Broad) |
| seeds | seed_0..2 = 0, 1, 2 (trip hammer, grindstone, polishing wheel) |
| lift temperature | 980 + random(21), over 30 lifts |

## Dialogue

- **Filling pages.** Kovac's halting lines are one page that fills in, and
  each fragment is a click. The page is padded with blank rows to the row
  count of its last fragment: `Do...<br> <br> `, then
  `Do...<br>do not...<br> `, then the full page. A fragment joins the page
  when the previous fragment ends in "...". This holds on every Kovac page,
  and on the message boxes too ("Kovac ponders your question..." / "...").
- **Chathead length variants (all dialogue).** The chathead plays the
  expression's variant for the page's row count (chatneu1..4). This holds on
  2,835 of 2,835 pages across recordings 96, 1636 and 1695.
- **Script 600 line height (all dialogue).** Recorded on both sides and on
  rev 239:

  | Box | 1 row | 2 rows | 3 rows | 4 rows |
  |---|---|---|---|---|
  | chat_left / chat_right | 16 | 28 | 20 | 16 |
  | messagebox | 0 | 31 | 24 | 17 |

  Both are now in `interface_chat/osrs243/chat.rs2` for every quest.
- **Chathead npc by phase:**
  - the Hill Giant pages and "Kovac." use `giants_foundry_kovac_multi_outside`;
  - the rest outside use `giants_foundry_kovac_fake_attack`;
  - the introduction uses `giants_foundry_kovac_quest_cutscene`;
  - the repairs and the talk after them use `giants_foundry_kovac_quest`;
  - from the commission on, `giants_foundry_kovac_multi`.
- **Menu titles:**
  - "Start the Sleeping Giants quest?"
  - "Repair the trip hammer?", "Repair the grindstone?", "Repair the polishing wheel?"
  - "Take the items?"
  - make-X: "What metal would you like to add?"
  - "How many would you like to add?" (1 / X / All)
- **Obor branch.** The hand-in branches on the Obor kill count
  (`varp_total_hillgiant_boss_kills`). The recording took the "at least 1"
  branch.

## The cutscene (T = the fade after "No... follow.")

| Tick | What happens |
|---|---|
| T | fade_overlay + script 948 (0,255,0,0,50) |
| T+2 | into the copy on local 38,27, stage 10. Lock: fov_clamp 3, cutscene_status 1, minimap 2, gravestone hide, side panels and xp drops closed. Hides npc/loc/obj ops: `hidenpcops` / `hidelocops` / `hideobjops`, so the world menu is Examine alone. |
| T+3 | cutscene loc set; cutscene Kovac on 40,27 facing south; The Foundry unlocked and played; camera to 39,31 h500, looking at 39,23 h300 (rate 232) |
| T+4 | camera to 39,36 h500 r4 / look 39,28 h280 r3; fade in |
| T+9 | camera to 41,21 h700 / look 36,37 h300, rate 4 |
| T+17 | emote_think; camera to 56,34 h700 / look 36,35 h400 |
| T+25 | emote_think; camera to 52,48 h900 / look 38,33 h400, look rate 2 |
| T+33 | "Woah...<br>What is this place?" |
| after it | camera cut to 43,37 h700 / look 40,30 h400; two ticks later the conversation goes on |
| after "We fix tools..." | fade; two ticks later the lock lifts, the cutscene Kovac becomes the quest Kovac (facing north), the player faces 41,31, the quest loc set goes down and the camera resets; the fade lifts the next tick |

Stage 25 takes the player out of the copy: fade, minimap off, two ticks, then
the player is teleported to the public foundry's 3366,11495, facing the trip
hammer, and the music plays. The public Kovac multinpc stands at 3369,11486.

## Repairs

All repairs use the same materials as the walkthrough.

| Tool | After the Yes |
|---|---|
| Polishing wheel | +1 tick `human_leather_crafting`; +3 `hosidius_plough_fix`; +4 repaired, items taken |
| Grindstone | +3 `human_pickupfloor` and `put_down` (delay 15); +4 `sg_grindstone_repair`; +5 repaired; +2 the line |
| Trip hammer | +1 `hosidius_plough_fix`; +4 repaired. Kovac walks to local 37,37 for this conversation. |

## Commission

- **Crate.** It gives 8 bronze bars, 6 iron bars, 2 bronze battleaxes, 2 iron
  longswords, 1 bronze platebody and 1 iron platebody. It plays
  `human_pickuptable` and `pick2`, then shows a two-object box (battleaxe and
  iron bar) at zoom 400.
- **Crucible.** It opens a make-X: mode 13, all six bars, with the max and the
  starting quantity both set to the most of any one bar carried. Each add
  plays `human_elem2_lever_3way_right` and `furnace`. Three ticks later comes
  the box: "You add 8 Bronze bars to the crucible." or "You add 2 Bronze
  battleaxes to the crucible, worth 4 Bronze bars."
  - Plurals just add "s" ("platelegss").
  - After a box is continued: "You need to add N more metal bars worth of
    material to pour the crucible into the mould jig." When full: "The
    crucible is now full of molten metal, it is ready to be poured into the
    mould jig."
- **Pour.** `human_push` with `sg_crucible_pour_start`. The bronze and iron
  counts drop to 10/28 (16→6, 12→4). The alloy is set the next tick, and the
  mould is poured six ticks after the push.
- **Lift.** With hands full: "You must free your hands so you can hold the
  preform." With ice gloves: "Your Ice gloves cool the preform as you reach
  for it." It plays `bf_cooldown` and opens the hud.

## Refinement

| Action | Start | Then |
|---|---|---|
| Trip hammer | `human_preform_lift_start02` on arrival, `..._loop02` every tick after | first work 2 ticks after the start, then every 5: +20 progress, −25 temperature, `sg_hammer_tool_hit` |
| Grindstone | `human_preform_lift_start`, `..._loop` | every 2 ticks: +10, +15, `sg_grindwheel_tool_grind` |
| Polishing wheel | same as grindstone | every 2 ticks: +10, −17, `sg_polishwheel_tool_polish` |
| Natural cooling | | −1 every 2 ticks, always |
| Dunk / Quench | step from the arrival tick, `100_sizzle_gloves` / `100_underwater_pick` every tick, `human_pickupfloor` / `human_pickuptable` from the second tick | per-tick steps 27, 30, 33, 37, 41, 45, 49, 53, 57, 62, 67, 72, 77, 83, 89, 95 (293 runs) |

- **Sweet spots.** Script 6122 opens a spot (1) straight after a machine
  tick. A click on the machine turns it green (2), and the next work gets +60
  instead of +10, plays `bell` and shows "<col=229628>Your quick reactions
  allow you to find the perfect position to work the preform!"; then 6122(0).
  In the quest they opened at completion 420 and 840.
- **Finish.** At 1000 the player says "Looks like the sword is finished. I
  should take it to Kovac." On the continue: `giants_foundry_finish_sword`
  and `blade4_5`.
- **Public foundry machines.** Every 2 ticks, `sg_polishwheel_loop` at 36,29
  and `sg_grindstone_loop` at 35,36 (range 12). Every 5 ticks,
  `giants_foundry_hammer01` on the trip hammer (35,40) and its belt (34,39),
  with `sg_big_hammer_hit` at 39,41 (range 15).

## Not settled by the recording

- **Heat-preform / Cool-preform.** Only one slow step was recorded (−7). The
  slow steps are the fast table scaled by 7/27.
- **Sweet spot placement** in later swords. The quest uses the recorded
  420/840 for both swords.

# Witch's House against RSProx

**Recordings.** Index 4377 (2026-10-25, rev 241.1, world 631, a normal world) holds the whole quest, [69] to [1062]: combat 28, Attack 33, Strength 30, Defence 1, 10 Hitpoints, an adamant scimitar, Protect from Melee through the fight. Index 3229 (rev 233, a player long past this quest and Grim Tales) works the same house again: the locked door, 43 box searches, the cupboard, the ladder, the piano, the garden door after the quest. Index 2947 shows another player's walk through the garden. The witch's route also uses 3232, 2944 and 4376. Bracketed ticks are 4377's unless another index is named.

**Not recorded anywhere on the index** (searched by npc 3995..4000, varp 226, the map square and the lines' text): the witch catching anyone, the Boy's "No." and "Not yet." pages, the journal, and any second session of npcs 3996..3999. Those rows are the OSRS Wiki's (Transcript:Witch's House, its /Journal, Nora T. Hagg, Witch's experiment, Gate and Boxes (witch's house), fetched 2026-12-23) and are marked [wiki], unverified.

**Our run.** `test/quests/ball.lua` (scriptrun, private packs): 163/163 under three names (`wha`, `bvq`, `czz`). `test/quests/_ball_branches.lua` (what the recording does not take): 46/46 under the same three. "Ours" ticks are the run named `rsxq_ball_a`.

**Tools.** `rsprox_actions.py`, `rsprox_npc_types.py`, `player_bas_spans.py`, `rsprox_pages.py`, `rsprox_interact.py`, `npc_routes.py`, `npc_block_inventory.py --ours`, `ticklog_npc_timeline.py`, `rsprox_player_hits.py`, `rsprox_hit_causes.py --ours`, `wirelog_tells.py`.

## Code

| file | what |
|---|---|
| `quest_ball/osrs243/quest_ball_locs.rs2` | the doors, pot, gate, cupboard, mouse, fountain, shed door, ball |
| `quest_ball/osrs243/ball_experiment.rs2` (new) | the four forms |
| `quest_ball/osrs243/witches_house_rooms.rs2` (new) | stairs, drawers, wardrobes, boxes, gramophone, music stand |
| `quest_ball/osrs243/nora_t_hagg.rs2`, `witches_house.npc` | the witch's sight and catch; her route; the forms' records |
| `quest_ball/osrs243/witches_diary.rs2`, `ball_journal.rs2`, `quest_ball.{constant,varp}` | diary, journal |
| `areas/area_taverly/osrs243/boy.rs2` | the Boy |
| `quest_grimtales/osrs243/grim_witchhouse.rs2` | the basement ladder and the piano's line |
| `game_trail/osrs243/trail_claim_bindings.rs2` | `crate`'s search line |
| `quests/osrs243/questpoints.rs2` | quest_complete_3 for this quest |

## Stages and vars

`varp_ballquest` is varp 226, `scope=perm`, `transmit=yes`. No other var is the quest's.

| value | tick | goes out with | ours |
|---|---|---|---|
| 1 | [88] | the "Yes." click: the stage, "You've started a new quest: ", the player's page | same |
| 2 | [319] | the magnet found | same |
| 3 | [397] | the magnet on the mouse | same |
| 5 | [415] | the diary read at 3; at stage 1 [164] nothing is written | same |
| 6 | [904] | the wolf deleted, 5 ticks after its death seq | same (was on the death's third tick) |
| 7 | [1052] | the click on "Thank you so much!" | same (was a queue) |

`varp_torirs_ball_shed_unlocked`, our own word for "the key has been used", is deleted: the recorder never uses the key on the shed, he presses Open with it in his pack [528].

## Actions

| recorded | verdict |
|---|---|
| Talk-to ballboy x3 | The Boy |
| witchpot x2, witchhousedoor x4, witchbackdoor x2, witchsheddoor x2 | Doors and searches |
| grim_witch_house_door x4 | swung doors, 500 ticks, door_open: ours matched already (`doors.rs2`) |
| cheese on the hole x2, cabbage on the hole ("Nothing interesting happens."), Examine witchrat, magnet on witchrat | The mouse |
| Take and Read witches_diary | The diary; the take is the generic table take, matched ([161..162]: face and `-1`, then 9401, pick2) |
| spookystairs up and down, wardrobes, drawers, gramophone, piano, boxes, music stand | The house's furniture (most had no script) |
| Take witches_doorkey upstairs | generic, matched |
| cheese and cabbage on the cauldron | "Nothing interesting happens.", generic, matched |
| ladder down and up, shockgater/shockgatel, magnetcbshut | The basement |
| Wield leather gloves | generic |
| witchfountain x3, Drop witches_shedkey | Doors and searches |
| Take ball x2, Attack x4 forms, prayerbook | The experiment; the prayer is the recorder's |
| Search crate x2 | "You search the crate but find nothing." (also 4454, 4456, 4481, 4562, 4572, 4650): was "Nothing interesting happens." |
| quest list, settings, tablet, bank, stamina, logout | outside this quest, the recorder's own evening |

## Teleports

| recorded | ours |
|---|---|
| [174], [351] stairs 2906,3468,0 -> 2906,3472,1, the tick after the last step, no anim | **no script**; now the same |
| [216], [377] back -> 2906,3468,0 | **no script**; now the same |
| [258] ladder 2906,3476 -> 2906,9876 | op, human_reachforladder at delay 25, the move at O+2: now the same (was human_pickupfloor at 0, a tick early; with Grim Tales begun, an invented line and the wrong landing) |
| [342] ladder back | same fix; 3229 [1690], [5045] are the same after both quests |
| [1136] Falador tablet | 4069 delay 16 and synth 965 delay 15, 678 and 4071, the move at C+4: the shape `teleport_tablet.rs2` is built from; not re-run here |

## Npc types, stances, scenes

- **Types.** 60 in the session. Quest-named: ballboy, nora_t_hagg, witchrat, the four forms (all scripted), grim_gnome_cage (Grim Tales' prop, spawned). The other 12 unscripted types are Falador's, Port Sarim's and the bank's.
- **Stances.** `player_bas_spans.py` finds none.
- **Scenes.** None: no `cutscene_status`, camera, fade or card from [69] to [1062]. A `no` row is in `docs/quests/CUTSCENES.tsv`.
- **Cache assets.** `content_asset_inventory.py --unused` over the quest's names: 0 unused symbols, 0 switches never written. `grim_*` was not inventoried (Grim Tales).

## The Boy [69..90], [1049..1055]

| recorded | ours before | now |
|---|---|---|
| the page about the ball as one 4-row page, chatsad4 | forced breaks | same rows |
| the level warning under 35, then "Start the Witch's House quest?" Yes./No. | a menu of "Ok, I'll see what I can do." / "Get it back yourself." | same |
| "You've started a new quest: " with the page | none | same |
| "Thanks, mister!" | "Thanks mister!" | same (the word for a woman is LostCity's) |
| completion on the last click; "6,325 Hitpoints XP"; jingle 154 | queued; "6325 Hitpoints XP"; jingle 153 | same |

All nine moods match (`chathap1, chatang1, chathap1, chatquiz1, chatsad4, chatneu1, chathap1, chatneu2, chathap1`).

## Doors and searches

Every door is walked through, never swung: `inviswall` in its slot, the inactive leaf beside it, synth 62 and the step on one tick, both locs back two ticks later. Ours teleported with no locs and no sound.

| door | leaf | recorded | verdict |
|---|---|---|---|
| front | `grim_inactiveposhdoor` 2901,3473 rot 3 | [122..124], [125..127], [133..135], [1022..1024]; 3232 [14..16] | matched, packet diff empty |
| garden | `grim_inactiveposhdoor` 2900,3466 rot 2 (it folds west) | [424..426], [1008..1010] | matched |
| shed | `inactivepoordoor` 2933,3463 rot 1 | [530..532], [920..922] | matched; on the way in the pass waits a tick after the walk [529] |
| from a tile beside | stepped onto the door's tile first | 3229 [1038..1039] | same |

| recorded | ours before | now |
|---|---|---|
| no key: "This door is locked." + `locked`, 3229 [954] | "The door is locked.", silent | same |
| pot: human_pickupfloor, key and objbox together [117] | mesbox, then the key | same |
| pot again: "You already have the key, and there's nothing else interesting here." with the anim [127], 3229 [682] | "You don't find anything interesting." | same |
| fountain again: objbox "You already have the key that was in..." [498]; key dropped, found again [505] | "There is nothing in the fountain."; a banked key blocked it | same |
| shed: Open with the key in the pack [528..530] | refused until the key was used on it | same |
| garden door after the quest: "You have already returned the boy's ball." 3229 [5480] | opened | same |

[wiki]: "It would be rude to break into this house." before the quest and after it until Grim Tales; "The shed door is locked."; "This door is locked." and the player's page; "I'd better not go in there yet... I think I can hear someone inside!" while another player is in the shed.

## The basement [250..342]

| recorded | ours before | now |
|---|---|---|
| bare hands: "As your hands touch the gate you feel a shock." + synth 575 on the op, the hit the tick after [274..275] | a mesbox "As your bare hands...", the hit at once | same |
| 2 of 10, 19 of 99 (3229 [2505]) | hp/10 + 1 (10 of 99) | 20% of current hitpoints, 2/2 |
| gloved: both leaves at once, `inacmetalgateopenr` rot 3 and `openl` rot 1, synth 71, back in 2 ticks (4 passes over both sessions) | swung open for 500 ticks | same |
| gloves: leather | leather only | leather, and the wiki's list of 28 |
| cupboard: L+2 542 + synth 58; next tick 542 at delay 5, the open loc, the magnet, the objbox, stage 2 | opened silently; a second press found it | same |
| again: "You don't find anything else that you need." 3229 [3072]; shut 541 + synth 57, then the loc [3076..3077] | another line; no anim or sound | same |
| boxes, 49 searches: nothing 30, cabbage 6, needle 4, gloves 4, thread 3, boots 2 | **no script** | same lines; weights 13/4/4/1/2/3 of 27, fitted to those pooled with the wiki's 750 (chi-square 3.3, 5 df) |
| piano: "You decide not to attract the attention of the witch by playing on the piano." | "It's an old grand piano, covered in dust." | same |

## The house's furniture

Drawers and wardrobes had no Open or Shut: now opened on the op with no anim or sound, back after 99 ticks ([247] to [346]), "You shut the drawers." / "You shut the wardrobe." (3229 [1091], [5998]). The gramophone ("The gramophone doesn't have a record on it.") and music stand ("You can't see anything of interest on the stand.") had no script.

## The mouse [144..149], [389..407]

| recorded | ours before | now |
|---|---|---|
| O 827 at delay 5; O+1 the cheese gone, synths 2739 and 710 (delay 10), the mouse on 2903,3466 facing south, the box "A mouse runs out of the hole." | all on O, no anim or sound; dropped cheese said "a hole" | same, packet diff empty |
| lured from the mouse's own tile: the player put on 2902,3466, the box a tick later [390..391] | the mouse under the player | same |
| it stands still | same | same |
| magnet: stage, magnet and mouse gone, synths 2400 (delay 10) and 2940 (delay 15), the box, all on the op | no sound | same |
| examine "Deceptively mouse-shaped." | another line | same |

How long it waits: more than 26 ticks, less than 69 ([147..173], gone by [216]); 50 kept.

## The diary [163..171], [415..421]

Until Grim Tales has begun it has seven pages, the eighth blank and no turn right ([168], [419]); ours had all sixteen. Every row was red after the first date, because our split carries a colour down the page; each date now closes its colour (`</col>`, which Jagex's rows do not have). All other rows match.

## The witch

**Route.** 2904,3463 to 2930,3463 and back, a tile a tick, no stop at either end: period 52. All 7,538 ticks seen, in 234 views over six sessions, are on it. Ours had six waypoints; now two, and the tick log turns on [207], [233], [259], [285].

**Catch: never recorded.** It also never worked here: the script suspended in an npc timer with no player to hold, so it aborted after "Stop! Thief!" and nobody was ever sent home. It now runs as the player's own queue: the line, two ticks on "Klarata... Sepptento... Valkan!" with curse's cast, bolt and impact, then the teleport beside the Boy, the shed key and ball gone, stage 3 back to 1. The lines are [wiki]; the ticks are LostCity's.

**What she sees.** Three tiles, line of sight, and no hedge between (LostCity's), plus anyone on her own row in plain view. The recordings give only where she does NOT catch: every recorded (witch, player) pair within five columns, 38 of them within three tiles, is a row of `_ball_branches.lua`, and the rule catches none. Three control places are caught.

## The experiment [530..904]

One session, so one fight: 83 swings.

| recorded | ours before | now |
|---|---|---|
| the first form added with the crossing [530], 2935,3462, facing south; it wanders | stood still | same |
| ball: "The shapeshifter glares at you...", Attack 33->31, Defence 1->0, Strength 30->28 [538]; hit 1 of 9 and the npc turns and walks at the player [539] | Strength not drained; hit on the op | same: 1 + 5% each; hit and turn the tick after |
| D: 0 hitpoints. D+1: the two lines, the old npc deleted, a NEW npc on 2935,3462, area sound 537 / 300 / 2181 there (range 10), no death seq or sound ([578], [634], [715]) | one npc changing type, no sound | same |
| the new form steps beside the player, gives him up, wanders until hit; his presses get "I'm already under attack." for 8 ticks ([580], [637], [718]; [641], [721] land) | attacked on | same |
| hit at H: face at H, first swing H+2 | | same |
| wolf: death seq 6558 + synth 911, ops 0, face reset at D+1 [899]; deleted, stage 6 and the line at D+6 [904] | `dog_update_fox_death`; 2 ticks | same |

**Records.** Swing every 4 ticks: 9, 12, 18 and 44 swings, every gap 4. Attack, defend and death seqs and sounds match the wire. The levels are the cache's.

| form | recorded swings | unprayed | prayed (Protect from Melee) | formula max |
|---|---|---|---|---|
| glob | 9 | 1: 0 | 8 of 8 zero | 2 |
| spider | 12 | 2: 0, 1 | 10 of 10 zero | 3 |
| bear | 18 | 1: 4 | 17 of 17 zero | 4 |
| wolf | 44 | 1: 1 | 43 of 43 zero | 5 |

Five unprayed swings cannot test accuracy or a maximum; nothing in them disagrees.

**Residual audit.** Every splat on the player has a cause: the 83 swings, the gate, the glare. No heals. Ours has the same keys and no others.

**Npc info.** `npc_block_inventory.py`: "kinds recorded and never sent: 0". Facing, tile and seq offsets from each add and each hit match form by form.

**After the kill.** While the quest is active each visit brings the experiment back [wiki]; with stage 6 written the ball is taken regardless.

## The journal

Rewritten to the wiki's five states, wrapped by our layout. No recording opens it, so every row is unverified. The old text was 2004's.

## Open

1. **The witch's catch and sight.** A recording of one catch would settle the range, the ticks and what is taken.
2. **An npc that steps into range acts a tick late (engine).** Jagex's glob steps and swings on one tick [544], and a new form steps and gives up on one tick ([579], [634], [715]). Ours does the second a tick later, so a new form faces the player for one tick first. The mode machine in `src/torirsserver`; not changed here.
3. **Basement music (engine).** Square 45,154 plays Courage (178) in both sessions (4377 [258], 3229 [807], [1690]). Ours plays Arabique (19), from `torirs_server_music_regions.gen.h`. **Fixed 2027-01-01:** the square table was corrected from 1,550 sessions (docs/audio/music_regions.tsv).
4. ~~The C selftest beside `::ballrun`~~ Rewritten 2026-12-23: it follows a new npc per form.
5. The "someone inside" refusal has no two-player test.
6. Grim Tales' half of the house: the gramophone's other states, "You hear an unlocking sound to your right as you enter the house." and "You sense a strange magical aura around you as you enter this room." (3229 [1039], [5480], [1149..1197]). That quest's port.
7. When the diary's later pages appear: ours shows all once Grim Tales has begun; the wiki says "upon progressing".
8. Chat history: Jagex cuts a mesbox's echo at 200 characters [397]; ours sends it whole (shared `~mesbox`).
9. The client was not run: nothing here has been looked at in a picture.

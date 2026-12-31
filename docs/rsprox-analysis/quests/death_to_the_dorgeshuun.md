# Death to the Dorgeshuun — RSProx port

Recording: RSProx index 4523 (rev 242.1, world 370, 2026-11-11), the whole quest
end to end (ticks 2590–10424), plus the H.A.M. Store-Rooms at stage 6 (7499–7556)
and the Lumbridge tour with the 2026 tutors (Cadmus, Wilfred, Feoras, Captain Harlan).
Transcripts: `rsprox_index.py get 4523` (default and `--bas`).

The previous port (`dttd_*.rs2`, 2026-08/09) was a quest-helper/wiki reconstruction:
442 of the 519 distinct recorded pages had no counterpart and its stage numbers and
store-room/mill mechanics were invented. It was rebuilt from the recording.

Files: `scripts/quests/quest_deathtothedorgeshuun/osrs243/`
- `dttd_shared.rs2` — Zanik the follower (forms, `follower_npc`/`follower_obj`, placement beside the player), no-continue pages, robes.
- `dttd_start.rs2` — Mistag after The Lost Tribe (offer, ore, way out / water mill), Dorgesh-Kaan's door, Zanik in the cellar.
- `dttd_tour.rs2` — her talk menu and remark pool, the goblins, the sun scene, the leash, the trapdoor refusal, the mark flashback.
- `dttd_tour_npcs.rs2` — Zanik with Lumbridge's people (citizens, Duke, Cook, Hans, Donie/Gee, Guide, Bob, Father Aereck, store, Fred, Millie, border guard, Urhney, candle seller).
- `dttd_tour_tutors.rs2` — Zanik with Cadmus, Wilfred, Feoras, Captain Harlan, Monlum, Finlay (the tutors' own talk: `areas/area_lumbridge/scripts/<npc>.rs2`).
- `dttd_ham.rs2` — the hideout with Zanik: guards, members, Sigmund, Johanhus, the preaching and rubble triggers, the hidden trapdoor.
- `dttd_storerooms.rs2` — the store rooms' copy (guards 1–5, Zanik's shots, capture/jail, listening, the cell door, Jimmy).
- `dttd_savezanik.rs2` — the body, Juna, the twenty tears, the revival and the meeting flashback.
- `dttd_mill.rs2` — the mill (crate, dwarf, members, cellar copy, ladder/tunnel/drill), Sigmund's escape pages, the finale and completion.
- `dttd_mill_fight.rs2` — Sigmund and the guards (separate boss-fight port).
- `dttd_journal.rs2`, `dttd_debug.rs2` (`::dttdstage n`, `::dttdrun`).

Tests (2026-12-23, scriptrun, green under three names each):
- `test/quests/deathtothedorgeshuun.lua` -- 173/173: the whole quest in recorded order, start to scroll:
  Mistag, Zanik, the robes, the sun, Hans, the mark's story, the hideout's trapdoor, the five store-room
  guards, the listening, the capture, the body, the twenty tears, the revival, the meeting, the crate,
  Sigmund's confrontation and the whole fight (the second copy, as recorded), the drill, the tunnel, the finale.
  Entered by cheat: the five tour sights, the three H.A.M. talks and the body in the pack.
- `test/quests/_deathtothedorgeshuun_branches.lua` -- 59/59: Zanik with the Cook, a man, the Duke, Donie and the
  goblins, the cellar hole and the stairs, and the captures by guards 2, 3, 4 and 5.

The first test failed 9 of 48 rows before (it chose "Yes, I'm deathtothedorgeshuun!", a name the server
cannot give). The option is matched by its fixed part now; the other eight were knock-on.

## Stages (`dttd_main` 2258), each on the recorded click

| value | name | recorded |
|---|---|---|
| 1 | find_zanik | [2838] Mistag's "Thank you!" clicked; `dttd_zanik_in_cellar` 1, the start line |
| 2 | get_robes | [2922] Zanik's "Pleased to meet you!" clicked |
| 3 | tour | [3436] "Yes, I have two sets of robes!" clicked; 7 robes taken; follower varps |
| 4 | to_ham | [5469] the mark flashback's return |
| 5 | trapdoor_found | [6243] "Over there..." clicked; `dttd_ham_trapdoor_state` 1 |
| 6 | captured | [7415] waking in the cell; `dttd_zanik_corpse` 1 |
| 7 | body_at_juna | [8618] "It's glowing now. Look." clicked |
| 8 | revived | [8906] "Uuuhhh!" clicked |
| 9 | to_mill | [8942] "Death to the Dorgeshuun!" |
| 10 | mill_fight | [9643] Sigmund's "Guards, kill them!" clicked |
| 11 | sigmund_fled | [10132] |
| 12 | drill_smashed | [10292] |
| 13 | complete | [10410]; `lost_tribe_quest` 11 → 12 (not 13 as the old port had) |

Tour varbits: sun [3613], citizens [3528], priest [3835] (first menu), shop [4028], goblins [4090], duke [5284] (menu). HAM: civilians [5756], deacon [5823], johanhus [6177].

## Rules fitted to the recording

| rule | evidence | verdict |
|---|---|---|
| Zanik moves beside the player when another npc is talked to and she is two tiles or more off: a `[teleport]` to a free tile within 2 | moved 36/36, each from 2 tiles or more; never moved from 1 | built (`~dttd_zanik_beside`; was: only from 3+, an `npc_tele` that glides) |
| Remark pool: one of five sights at random, "before" line until seen, "after" once seen | 13/13 recorded remarks | built; the six unrecorded lines [wiki] |
| Zanik's second menu row: disguise before the sun, "Have you seen enough" after | [3495] vs [3690] | built |
| Castle-cellar opener "What are we waiting for? Let's go!" | [5033] | built |
| Sun: fires on the first tick the player's pre-move tile is outside the keep | 3205,3214 inside, 3203,3214 fires [3594..3595] | built; other keep edges UNVERIFIED |
| Sun scene shape: blank box; T+1 player faces (-2,-5), Zanik on (0,+1), camera 700/300 jump, silence + `first sunshine`; T+2 camera to 3000 rate 2; guard seq on the 2nd page; varbit with the last page; `cam_reset` on its click | [3595..3615] | built; test shows the six pages in order |
| Leash: outside Lumbridge, her page and "Okay./I'm going anyway." | [4437], [4452], [4579], [4882] | built; box 3150..3265 × 3195..3315 and the 15-tick repeat UNVERIFIED |
| Citizens: first one the long piece; then 1 of 6 at random | [3513..3528]; 5 random lines recorded | built; 6th [wiki] |
| Father Aereck: menu = four rows less the last asked; wars → "How did the godwars end?" | [3835]..[3900] (6 menus) | built |
| Preaching trigger: within 6 of the lectern | one tile 3162,3634 fires; 3158,9640 doesn't | built, fitted to one tile |
| Rubble trigger: all three HAM talks done, within 3 of the trapdoor | 3169,9624 fires; 3171,9622 doesn't; repeats until finished [6214]/[6233] | built |
| Store rooms: a fresh copy of 2560,5184 per climb | raw coords differ every entry | built |
| Guard 1 warns the player on row 4 or north of it; walking past him west after the warning -> shot | 7/7 (12,4 and 13,4 fire, 13,3 does not) | built |
| Guard 2 sees (6,5..7); talked to from the north -> shot | [6351]; 4/4 | built |
| Guard 3 walks 7..15 on row 11, off 12 ticks after the climb and every 12 the other way; "Now!" works walking east | 7/7 climbs; 3/3 (fail [7091] walking west) | built (was: at once, no rests) |
| Guard 4 comes when the player is in his corridor (x 17, below him), a tile a tick, and has them once beside them; with Zanik told to wait she goes to (16,11) as he starts and shoots him past her row | [6664..6669], [6939..6940]; [7234..7239] | built (was: a 20-tick follow) |
| Guard 5 turns to a player on his corridor's row (z >= 17): shot by Zanik waiting at the other end, else he catches, a second guard two tiles south of the player | [7351..7359]; [6833..6838] | built (the mirrored west approach UNVERIFIED) |
| Caught F: overhead, fall + fade, F+4 cell, F+5 stand-up, Zanik outside, her page; open-cell seq on the click, walked out through an inviswall + inactive door | 6/6 [6352] [6439] [6669] [6834] [6940] [7095] | built (`tol_homonculus_crying` at F+3 removed: it was the recorder's prayer running out) |
| The cracked walls are one tile: an exactmove 20..25, the seq and `squeeze_thru_crack` | 8/8 | fixed in both sets of rooms (was: two tiles, no move) |
| The listening doors are put into every copy (`dttd_doorl_listenat` 11,20; `dttd_doorr_listenat` 12,20) | 7/7 climbs | fixed: without them the quest stopped here |
| Store-Rooms (minigame) open from stage 6, not only after the quest | pickpocketing/chest/cracks at stage 6 [7522..7546] | fixed in `minigame_ham_storerooms` |
| Store-room guard patrols: full corridors, a tile a tick, ~5-tick rests | all five guards [7499..7556] | fixed (legs + 17-tick timer) |
| Chest keys: SW room (the cracked one, chest 2570,5192) = bronze | [7546] + wiki table | fixed (old table had it silver) |
| Twenty tears: past Juna to the streams with the bowl in hand and its side panel; collecting per tick on a blue (+1, with its sound) / green (-1) stream; 138-tick clock sent once; "You have collected twenty tears." | [8809..8874] | built (was: the player left outside, so none could be collected) |
| Ham robe pickpocket boost during the quest | Mod Ash 2024-05-20 via OSRS Wiki "H.A.M. Member" | stages 1–2: every non-clue pocket is one of the 7 pieces (the page's 2018 footnote, ~1/4, not used) |

## Cutscenes

Every scene, card and fade of the quest window (`cutscene_status`, `cam_*`, `fade_overlay` 948, jingles,
the main modal). The other fades in it are not the quest's: the guides' walks (Mistag and Kazgar, 14 of
them, `~lost_tribe_guided`), the swamp caves' darkness overlays, and the recorder's shops, bank and book.

| scene | recorded | copy (rsprox_builds.py) |
|---|---|---|
| The sun | [3595..3615] | none |
| The mark's story | [5345..5480] | 50_148, L0 and L2 whole, L1 as nine zones, no L3 |
| The rubble | [6214..6249], twice | none |
| Guards 1 to 5 shot | [6333..6349] x7, [6548..6558] x4, [6593..6606] x3, [7239..7250], [7351..7364] | 40_81, L0 zones 0..4 x 0..6 |
| Caught, the cell | [6352..6369], six | out of the copy |
| The listening and the capture | [7390..7421] | the same copy |
| The climb out ("Zanik?") | [7619..7630], [8015..8018] | none |
| The tears' entry | [8809..8819] | none (the cave itself) |
| The revival | [8872..8921] | as the mark's |
| The meeting | [8923..8952] | 40_81, L0 zones 0..2 x 2..4 |
| Zanik into the crate | [9459..9467], [9482..9490], [9521..9529] | none |
| The confrontation | [9641..9644] | 31_79 L0 zones 0..6 x 0..5, and south of it 50_150's row of seven |
| The drill | [10286..10292] | the same |
| The finale | [10355..10424] | 51_150, L0 zones 5..7 x 0..2 |

### Wire audit of the scenes (2026-12-23)

Ours is a scriptrun (`TORIRS_SCRIPTRUN_WIRELOG` and the tick log), 4523 the `--bas` transcript; every
event is placed by (answered continue clicks, ticks since the last) and compared by value: camera op, tile,
height and both rates; fades; the lock and unlock words; the cast's adds with spawn angles, steps, faces,
sequences with delays, spotanims, says and forms; the player's steps, faces and sequences; locs, loc
anims, projectiles, sounds, songs, jingles, varbits and every page's text and head. "Same" is the
rows equal on the same tick; what is left on either side is in the last column.

| scene | same | what ours did before | left |
|---|---|---|---|
| Sun | 42 | began a tick late; Zanik `npc_tele`d and turned back to the player at once; the player never faced the speaker or the sky | the region's song after the jingle is ours' own clock |
| Mark | 138 | the young Zanik a tick early, two tiles a step, never past Juna; no sounds but the jingle; the cave's song over it; the light creatures stood; stage and first page on the fade; back beside the player already in disguise | four steps of her first walk a tile off (47..49,48..46); the streams' own random walls |
| Rubble | 16 | no camera, no walk, no point | |
| Guard 1, warning | 20 | Zanik went on following | |
| Guard 1, shot | 39 | the camera a tick late on the wrong tiles; her shot from where she stood, a page a click | |
| Guard 2 | 36 | she shot from where she stood; the camera three tiles from him; her talk opened without the walk to her | |
| Guard 3 | 27 | one bolt time (71..121) for every distance | |
| Guard 4 | 32 | a 20-tick chase with the player held | |
| Guard 5 | 32 | no page, no camera of its own | |
| Listening, capture | 75 | could not be reached (the doors above) | |
| Caught | 48 | a sound that is not the scene's; the trapdoor's varbit before the page | |
| Climb out | 7 | no camera | |
| Revival | 58 | her body never moved (the wrong loc name); the pages waited for clicks; no walk past Juna; then out to level 0 of the cave | the wiki's eight pages after [8913] |
| Meeting | 132 | no says, no `glass_chink_3`, the cast unturned, the whole square copied, the unlock with the move, then her mill talk opened by itself | her first step's side (random) |
| Crate | 22 | nothing was shown: seven ticks, then the crate in the hands | |
| Drill | 21 | the line and the stage after a wait: no swings, no breaking machine, no parts | |
| Finale | 121 | Ur-tag did the player's bow; the unlock on the scroll's tick; the player stood; the tunnel's south end was missing, so it could not be reached | |

Notes on the wire that are Jagex's own and copied: Zanik is taken out of the finale a tick after she is
added ([10360]) and speaks on; at every shot the camera is reset twice, by the script and on the
player's next step (a walktrigger here).

## How Zanik follows

Fitted on every recorded tick she is out ([3436..10355]; 1,939 with both tiles known) and built in
`dttd_shared.rs2` from her own turn; the engine's `playerfollow` takes two tiles a tick and never jumps.

| rule | recorded | before | now |
|---|---|---|---|
| Pace | one tile a tick, never two (1,441 `[walk]` steps of one tile, no `[run]`) | two a tick when behind | one |
| Step | the naive step (diagonal, else x, else z) at the tile the player ended the last tick on; a corner away she steps along x (42 of 47) | at the player's tile, stops a corner away | the same step |
| On the player's own tile | off it to a side (W 11, N 7, S 5, E 3) | stood | a random side |
| Left behind | more than 15 tiles, or another floor: gone from view, on the player's tile the next tick (40/40) | never came | the same |
| Ladders and stairs, her way blocked | on the player's tile (one beside it) on the same tick (8/8: [3450] [3560] [5039] [5215] [5653] [6061] [9084] [9363]) | stayed below | the same tick |
| Ladders and stairs, her way clear | the next tick (15/15) | stayed below | the next tick |
| The cellar hole | T+1 beside it, T+2 in (`dorgesh_zanik_pipesqueeze`), T+3 out at the player's side (4/4: [5065] [5202] [5554] [5641]) | stayed behind | the same |
| Beside the player for a talk | `[teleport]` within 2, on that page's tick; the Duke, Donie, Gee and a H.A.M. guard after their greeting | `npc_tele`, on the first page | the same |
| Facing | the player, re-sent as the angle turns; let go when told to wait, for the goblins, the sky, a shot | the player always | the same (held facings through her turn, see Open 3) |
| Her bow (`dttd_zanik_bow`) | with every "I'm Zanik of the Dorgeshuun!" (20 of 21; delay 10 for Fred; not to the goblin, [4065]), turned to the Cook and the Duke | none | the same |
| Speaker faced | the player turns to her on her pages | never | the same |
| `[bas]` | none ever sent: her types' stances | | none |
| Forms | 4508 to 4509 the tick after the mark's story ([5480]); 4508 to 4510 into the crate; 4508 to 4511 with Sigmund's page ([9642]) | 4509 at once; no 4510 | the same |

Her steps' gaps and kinds on our logs match the recording's shape (`npc_movement_audit.py paths`).

## The quest's npcs, block by block (`npc_block_inventory.py --values`, ours the two tests)

| npc | recorded kinds | before | now |
|---|---|---|---|
| Store-room guards 1..5 (4516..4520) | facing, sequence, say; add angle south | 1..5 on the generated wander record, held still by script; 3 without his rests; no face on 1's warning | every kind; guard 3's route 24/24; 2, 4 and 5 come at the player |
| The extra guard (4521) | facing, sequence | stepped a tick late | the same |
| Guards of the real rooms (4522..4526) | patrols (fitted 2026-11-11), "Stop! Thief!" | the same | not re-run (the minigame's) |
| Meeting cast (4327..4330) | facing, say, sequence, angles 1280/768/1792/256 | sequence only | every kind; also added as guard 5 falls ([7359]) |
| `dttd_zanik_ham_robes` | facing, sequence | sequence | both |
| Revival's stand-in (716 to 4324) | facing, sequence, transformation, ops | the click paced it | the same |
| Light creatures (4325) | wander, 224 steps in eight lives | none | wander over the chasm (`moverestrict=blocked`); the real cave's too |
| Mill members (6220, 6221) | a 37-tick round, two bends, two forms, `pick` at both | not built (an invisible npc stood there) | the round (`~dttd_mill_man_round`), 9/9 recorded rounds |
| Mill dwarf (6219) | wander 2; facing when talked to | stood | wander 2 |
| Zanik in the cellar (4507) | wander 4, facing, a bow | wander 5, no bow | the same |
| Mistag, Ur-tag in the finale (5328, 5326) | facing, sequence | the wrong bow | the same |
| Sigmund, his guards, Zanik in the fight | see `dttd_mill_fight.rs2` | | driven to the end in the test; the forms 992 and 993 need a ranged and a magic attack, which it does not make |

`multinpc_stance_audit.py`: 9 of 9 shells play their rung's stance.

## Journal

Every recorded opening (stages 1, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12 — 20 openings) is in
`dttd_journal.rs2` row for row, with the conditional rows (robe counts, tour sights in the
journal's own order, the cellar line, the mill line). Stage 8 and the completed journal were
never opened: UNVERIFIED (the completed text follows Ides of Milk's form).

## Rewards

Scroll [10410]: "1 Quest Point", "Access to Dorgesh-Kaan", "2,000 Thieving XP", "2,000 Ranged
XP"; model `dttd_dead_zanik`. Mistag gains the water-mill row afterwards ([10448]).

## Action inventory verdicts (quest window 2590–10460)

- **This content:** every Mistag/Kazgar/Zanik/HAM/store-room/Juna/mill/drill/tunnel op and every page above.
- **Generic content exercised, unchanged here:** Lumbridge teleport tablets, varrock tablet, glory, spiral stairs, castle doors, kitchen trapdoor and cellar ladder, Lost Tribe cellar hole/hole_2, swamp-cave stepping stone, Tears of Guthix tunnel/rocks, the HAM hideout trapdoor and ladder, banks, GE, stamina/prayer potions. Not re-audited in this pass.
- **Other npcs' own dialogue seen but out of scope:** Doomsayer, Count Check, Perdu, Gillie/Seth Groats, farming gardener, Adventurer Jon, Barfy Bill, Nardok, the cave goblins, Juna's Tears of Guthix story/start, the Freaky Forester, Cook's post-quest greeting and menu (ours differs), the Lumbridge Guide's own rows (he has no talk script).
- **Recorder's kit:** combat in the mill (weapon swaps, fire strike), alching, drops.

## Open

1. Sigmund's fight (`dttd_mill_fight.rs2`, `configs/dttd_mill.npc`, `configs/dttd_mill_fight.constant`;
   boss-fight audit 2026-11-11; since 2026-12-23 the quest test fights it to the end with a scimitar):
   recorded forms 990..994 and their prayer switches on the player's attack style (11/11 hits on a
   praying form 0), "foul goblin!" form 994 once the guards are down, the ring-of-life vanish; guards
   (max 3, 0×37 on Zanik), Zanik's bolts (every 4 ticks, land 2 ticks later as 0, 77/77), her
   retargeting K+6. The three engine gaps it found are fixed (2026-11-11, checked on a private build
   with a scratch scriptrun of the stage-9 confrontation and the stage-10 climb-in):
   - **Single-way copies.** A copied tile asks its SOURCE square: `maps/instance_singleway.csv`
     lists the source squares whose copies are single-way (`31_79`, the mill cellar: index 4523
     [9561..10142] sends multiway varbit 4605 = 0), and every other copy stays multi-way
     (`ToriRSServer_TileMultiway`; the indicator varbit and `map_multiway` read it too). Now one
     guard swings at the player at a time; the next takes over when that one dies (recorded [9684]
     death, [9686] next swing) or 8 ticks after its last swing (Sigmund [9702] = [9694] + 8);
     attacking Sigmund mid-fight answers "I'm already under attack.".
   - **Splats on Zanik.** A player bound to an npc's ai script (borrowed, or an owned npc's owner)
     is context, not the hit's dealer (`SCRIPT_PTR_CONTEXT_PLAYER`); only an npc queue a player's
     own script armed keeps that player as dealer (`hero_deals`). The guards' hits on her go out as
     13/17, as recorded; the player's own hits on the guards still credit the player.
     `.npc_damage`/`.npc_hitmark` now act on the secondary npc.
   - **Swing on the step tick.** An npc that steps into reach swings in the same turn (player and
     npc targets), as recorded at [9686] (step south + `human_sword_slash`); ours is now the same
     (guard at t50: step and swing).
   Engine selftest: the same failures as HEAD's engine (93 vs 94; the one gone is the silent-death
   check), none new.
   - **One facing per turn.** A guard waiting its turn re-took the player in its timer and was
     refused at the swing, so its face was set and reset every tick and a reset went out each time.
     Facing now goes out once per npc phase and only when it changed (the reference's
     `setFaceEntity` at the end of `Npc.turn`): one reset on the first refusal, as at [9647], then
     nothing while it stays refused ([9648..9650]). In the scratch run the waiting guard's 103 per-tick
     resets became 1, with the fight otherwise unchanged.
   Not a defect: at a stage-10 climb-in the guard Zanik shoots turns to her and stays where it is. The
   recording does the same (51499 faces her at [10053], 5 tiles off, and never steps or swings again
   before it dies at [10067]).
   `varp_dttd_temp` (the store-room guard varbits and `dttd_mill_guards_dead`) is now transmitted
   (generated block edited: `transmit=yes`), as the recording sends them.
2. `wornitems:call_follower` is bound only in the torirs_extras world: in osrs243 the Call button does nothing.
   Pressed 23 times, she came at [4224], [4350], [4431], [4687], [4744], [7325] and [10340]: the follower
   telejumps to the player's tile or beside it, or "Your follower is already close enough.". Every follower's,
   so not built here.
3. Engine (`src/torirsserver`, not edited): an owned npc with nothing to do is turned to its owner at the end of
   every turn, whatever a script faced it to (`torirs_server_world.c`, the familiar branch above
   `ToriRSServer_NpcFaceClearIfIdle`). Zanik's held facings go round it by binding her with a step pending. And
   `playerfollow` walks two tiles a tick; the one recorded follower here walks one. Another follower's
   recording (a pet) would say whether that is every follower.
4. The Tears of Guthix cave outside a copy: Jagex changes the walls themselves, one stream a tick for six ticks of
   every sixteen, for everyone; ours keeps each player's own and shows them by the overlay timers alone. It is
   the minigame's (`game_tearsofguthix`), a wiki port. Running out of the 138 ticks is unrecorded.
5. Unrecorded branches taken from the wiki are marked `[wiki]` in the code (moods unverified).
6. The Lumbridge Guide, Millie Miller and the candle seller have only Zanik's part (no own talk scripts in this tree); Feoras' shop has no stock file (cache inv `lumbridge_blacksmith` exists).
7. (fixed) Alchemy on Zanik's body refused in `skill_magic/osrs243/spells/alchemy.rs2` ([8168]).
8. Body lost at the bank ([8340] incinerated → [8371] back by the hideout): ours restores it at login and on the hideout ladder, not on the incineration itself.
9. "Make me!"/"What's down here?" answers, and guard 5 approached from the west with Zanik waiting at the east end, unrecorded.
10. Zanik, seen once and not explained: a jump to the player's side with a clear way ([3457]); a walk to the
    corridor's west end while told to wait, after the player went through a crack ([6651..6657]); her npc
    removed and added again where she stood ([4062], [4607], [5581], [5612]). In a capture her face is let go
    as she comes on ([6940]); ours keeps it.
11. The scenes were compared on the wire, not photographed: the crate's and the bowl's carried stances
    (`dttd_zanik_crate`, `tog_bowl`, now the recorded sequences) have not been seen on a client.
12. The mill copy's south row is 50_150, which `instance_singleway.csv` does not list, so the tunnel's last eight
    tiles read multi-way; the recording sends varbit 4605 = 0 there too.

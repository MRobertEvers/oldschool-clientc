# Eagles' Peak, from RSProx

> **Layout note (2026-12-15).** Parts of this page predate the current content layout: every
> record is now authored whole in one home under `server/scripts/<rev>/<area or feature>/configs/`,
> named by `pack/<world>/<type>.packsources` (docs/PACK_REVCONFIG.md, "The content layout as it is").
> Where it names a `configs/<rev>/all.<type>` export, a `*.generated.<type>` layer or a tracked
> `_unpack`, read the record in its home; a server-only param is a `server_param=` line.

Rebuilt 2026-11-30 from one session: **RSProx index 4696** (rev 243.1, world 484,
2026-11-28, the owner's own account). The whole quest is played in it end to end,
ticks [107..2670]; a box trap set by the recorder at [2521..2617] to catch a second
ferret is generic Hunter (skill_hunter), not this quest. Cites are `[tick]` in 4696
unless another index is named. 4696 is `failed` on the index server (no rev-243
prot table): its transcripts come from `rsprox_index.py get 4696` with the rsprox-c
1.0.6 classpath, names from the spliced rev-242 master index.

The content before this was a Quest Helper / LostCity-era port: every page was
invented ("Bird costumes? Unusual, but I can manage."), the arrival scene, the
kebbit's leap, the gold room's birds and gates, the lesson scene and the door's
walk-through did not exist, the rooms were the shared world (any player's lever moved
everyone's gates), the gold room asked for "all five birds" (the recorded solve
leaves two of them home), and the journal was four invented lines. Its stage
NUMBERS were right (Jagex's are 0/5/10/15/20/25/30/35/40), but not when each is
written. Everything below is from the recording unless it says UNVERIFIED (then the
source is the wiki's `Transcript:Eagles' Peak`, fetched raw 2026-11-30).

Files (`OSRS-Content/osrs-content/server/scripts/osrs243/quests/quest_eaglepeak/`):
`eaglepeak.rs2` (Charlie, the camp, the outcrop, the cavern, Nickolaus across the
chasm), `eaglepeak_books.rs2` (both books, generated from the transcript),
`asyff.rs2`, `feather_door.rs2`, `eaglepeak_rooms.rs2` (the copies and tunnels),
`bronze_room.rs2`, `silver_room.rs2`, `gold_room.rs2`, `sneak.rs2` (the guard eagle,
the nest), `camp.rs2` (the lesson), `eyries.rs2` (transport), `eaglepeak_journal.rs2`;
`configs/eaglepeak.npc` (movement), `eaglepeak.constant`. `eaglepeak_bmp.rs2` (the
old debugprocs for one-shot photographs of the invented pages) is deleted.
Test: `test/quests/eaglepeak.lua`.

## Stages and vars

`eaglepeak_quest` (varbit 2780, bits 0..5 of varp 934; varp 934 and 935 are
`scope=perm, transmit=yes` in the quest's own `.varp`, nothing in the generated block):

| value | written | with |
|---|---|---|
| 5 | [157] | the click of "Sure. Any idea where I should start looking?"; the "started" line with the next page |
| 10 | [530] | the bird book's first Read: the stage, the mesbox, the metal feather on one tick |
| 15 | [673] | the first outcrop mesbox's click; the second mesbox with it |
| 20 | [2030] | the third crystal feather (gold) in the door, with its mesbox |
| 25 | [2157] | the mesbox "You give Nickolaus..."'s click: the beak and cape taken, his page |
| 30 | [2214] | the tick after the cavern's Exit moved the player out |
| 35 | [2306] | the lesson: "You dismantle the trap.", the box trap and ferret given |
| 40 | [2667] | Charlie's last page's click: the ferret taken, the scroll |

| var | values recorded | ours |
|---|---|---|
| `eaglepeak_nickolaus_chat` 3110 (varp 935) | 1 [704] the arrival scene, 2 [719] his first menu, 3 [824] "That's a good idea...", 4 [929] Asyff's list, 5 [960] the costumes | the same writes, on the same pages |
| `eaglepeak_entered_puzzle1/2/3` 3111..3113 | 1 on each room's first entry ([1542], [1346], [1245]) | the same |
| `eaglepeak_puzzle3_nettrap` 3105, `_winch1..4` 3101..3104 (`allwinches` 3100) | net 1 [1255]; winches 3,4,1,2 [1265..1297]; net 0 with the fourth | the same |
| `eaglepeak_puzzle2_tracking` 3099 | 1 [1350], 2 [1385], 3 [1413], 4 [1422], 5 [1447], 6 [1507] | the same; the trail's multilocs draw from it |
| `eaglepeak_puzzle1_gate1..4` 3090..3093, `mechbird1..5` 3094..3098 (`puzzle1_reset` 3089 = the nine bits) | 16 writes [1574..1955], below | the rule below reproduces all 16 |
| `eaglepeak_eagledoor_feather1/3` 3107/3108 (`status` 3106) | bronze 2 [1329], gold 3 [2030] | the same |

Every word is on varp 934/935, both perm and transmitted (checked in our generated
varp block: no `scope`/`transmit` there; the quest's `.varp` states both).

## Actions (rsprox_actions.py), a verdict per row

| first tick, count | action | verdict |
|---|---|---|
| [37] x1 | welcome screen Play | generic (login) |
| [107] x5 | Talk-to Charlie | **this content**: start, again, finish (`eaglepeak.rs2`) |
| [169] x8, [171] x8 | quest list op 2 / journal close | **the journal**, below |
| [182], [972], [2384] | necklace of passage Rub > The Outpost (subop 1) | generic jewellery (`necklace_of_passage`): landing 2430,3350 / 2429,3347 / 2429,3348 and the charge lines, not checked here |
| [420] x3, [427] x3 | world map open/close | generic UI |
| [430], [1097], [1334], [1814], [2425], [2512] | stamina potion Drink | generic (drink, barbarian vial smash) |
| [486] x4 | Inspect campfire_multi | **this content**: the line at L+1 |
| [497] x10 | Climb ep_climbing_rocks01 | **this content**: both ways, exactmove shape |
| [518] x4 | Inspect books_multi | **this content**: three recorded answers by what the pack holds |
| [529] x2 | bird book Read | **this content**: stage 10 + feather + the indexed book |
| [542] x2 | indexed_book close | **this content** (the book's loop ends) |
| [559] x1 | metal feather Destroy | generic destroy; the confirm text is the obj's ("You can obtain another metal feather from the camp-site at the base of Eagles' Peak.") |
| [569] x2 | Inspect outcrop | **this content** |
| [660] x1 | drop bird book | generic drop (`obj_add_specific`, own, never public) |
| [669] x1 | yellow dye on metal feather | generic "Nothing interesting happens." |
| [670] x1 | metal feather on outcrop | **this content**: two mesboxes, stage 15; the feather stays |
| [676] x10 | Enter outcrop | **this content**: the line and the move on the op tick |
| [682] x1 | take ep_transport_book01 | generic take; the book is a ground spawn re-sent with the zone (our `m31_77.spawn` row had level 0: fixed to 3) |
| [687], [694] | Read the transport book, close | **this content**: book 392, five spreads |
| [739] x11 | Shout-to / Talk-to Nickolaus | **this content**: across the chasm (ap), in the nest |
| [746] x31 | Take giant feathers | **this content**: one a take, human_pickupfloor, no line |
| [850], [2343] | Varrock Teleport | generic spell |
| [879] x2 | Varrock east gate | generic double gate |
| [886] x2, [895] x4 | Asyff Trade / Talk-to | Trade generic (Fancy Clothes Store); Talk **this content** |
| [904], [2106] | drop eagle feather | generic |
| [932] | take eagle feather | generic |
| [964] x4, [967] x3, [1193] x2, [1228]... | wear/remove cape and beak | generic equip (synth equip_fun); the disguise check reads both slots |
| [1023], [1037] | genie random event, lamp | generic random event (not this quest) |
| [1221] x6 | Open stone door | **this content**: locked mesbox, walk-through when complete |
| [1240], [1308], [1343], [1474], [1538], [1997] | puzzle tunnels in/out | **this content**: the room copies |
| [1248] | Take-from net trap | **this content** |
| [1262..1294] | Operate winch 1..4 | **this content** |
| [1301] | Take-from bronze pedestal | **this content** |
| [1319], [1329], [1497], [1507], [2027] | feathers on the door | **this content** |
| [1350] | Inspect silver pedestal | **this content** |
| [1359] x5, [1377] x2, [1399] x4 | Inspect rocks (dummy, trail 1, trail 2) | **this content** |
| [1417] | Inspect opening | **this content**: the kebbit's leap |
| [1429] x2, [1435] | Attack / Threaten kebbit | Attack: generic combat (its sounds now set); Threaten **this content** |
| [1454] | take silver feather | generic take of the private drop |
| [1499] | destroy silver feather (cancelled) | generic |
| [1544] x33 | Take-from birdseed holder | **this content** (17 takes: one per click that reached it) |
| [1568], [1784] | seed on lever 3 | generic "Nothing interesting happens." |
| [1574..1884] | levers 1..4 | **this content** |
| [1601..1953] | seed on feeders | **this content** |
| [1976] x5 | Take-from gold pedestal | **this content** |
| [2043] x7 | Walk-past eagle | **this content**: sneak, swipe |
| [2087..2102] | eagles Quick-travel, feather on one | **this content** (refusals) |
| [2178] x2 | Open stone door (mirror leaf) | **this content** |
| [2209] x2 | Exit cavern | **this content**: stage 30 the next tick |
| [2228] x5 | Talk-to Nickolaus at camp | **this content**: menu, refusal, lesson |
| [2317] | release ferret | generic (hunting) |
| [2331] | tree | generic woodcutting (cancelled) |
| [2365..2380] | bank | generic |
| [2521..2617] | box trap lay/dismantle | generic Hunter (skill_hunter, the parent's) |
| [2616] | Ardougne Teleport | generic |
| [2670] | quest rating | generic (the scroll's rating) |
| [2680] | logout | generic |

### Teleports

| tick | from -> to | cause | verdict |
|---|---|---|---|
| [185], [975], [2387] | -> 2430,3350 / 2429,3347 / 2429,3348 | necklace of passage | generic jewellery |
| [499], [550], [643], [1150] | 2322,3502 -> 2324,3497 | rocks up | ours: exactmove 0..250 south, climbing_loop at 15, synth 13 at 15, walk_f at +7 |
| [510], [579], [2219] | 2324,3497 -> 2322,3502 | rocks down | ours: exactmove 0..240, walk_b at 7, synth at 30, climbing_down +1, stop +8 |
| [676], [1162] | 2328,3496 -> 1994,4983,3 | Enter | ours, on the op tick |
| [1245], [1346], [1542] | -> room copies | tunnels | ours: a fresh copy of 30_76, L+1 |
| [1312], [1478], [1998] | copies -> 1987,4949 / 1987,4972 / 2022,4982 | tunnels out | ours |
| [1423] | 1971,4885 -> 1971,4880 (copy) | the kebbit's leap | ours: exactmove 4885->4883 at 90..120 facing north, the stumbleback anim carries the rest |
| [2069] | 2007,4953 -> 2007,4952 | the eagle's swipe | ours: exactmove 20..46 facing north |
| [2213] | 1994,4983,3 -> 2328,3496 | Exit | ours |
| [2260], [2309] | camp <-> the lesson's copy | the lesson | ours (`~cutscene_copy_enter`) |
| [853], [2346], [2619] | spells | generic |

## Npc types (rsprox_npc_types.py) and the cache's unused assets

| type | verdict |
|---|---|
| eaglepeak_zookeeper_charlie 1495 | this content; wanders 5 round 2607,3264 (`.npc`; the generated `wanderrange=0` deleted) |
| eaglepeak_nickolaus 2023 (multinpc shout/normal/disguise by stage) | this content; wanders 3 in the nest (was 0); the arrival scene walks him |
| eaglepeak_nickolaus_campsite 2024 | this content; wanders 4 round 2318,3503 |
| eaglepeak_nickolaus_crawl 1483 | **was UNUSED**: the lesson's crawling Nickolaus, now added by `camp.rs2` |
| eaglepeak_eagle_guard 1490, _todesert 1487, _tojungle 1488, _topolar 1489 | this content; never move (were on the generated 5-tile wander); spawn tiles fixed to the recorded 2020,4958 (facing north) / 2023,4960 / 2026,4962 in `m31_77.spawn` |
| eaglepeak_uber_kebbit 1494 | this content (`silver_room.rs2`); attack/defend sounds giant_kebbit_attack/giant_kebbit_hit |
| eaglepeak_ferret_zoo 5411 (multinpc ferret at 40) | the zoo's new ferret, shown by the cache on completion |
| hunting_ferret 1505 | generic hunter npcs at the camp; one is the lesson's actor |
| tailorp 2887 | Asyff (generic shop npc, this content's talk) |
| eagle_winged 5317 | the flying eagles over the peak: generic ambience (spawned) |
| giant_eagle_winged_lasso_desert/jungle/polar 5318..5320 (UNUSED) | the transport flights: no recording; Open |
| everything else (terrorbirds, butterflies, bankers, the town crier...) | generic world npcs |

`content_asset_inventory.py --names 'eaglepeak|eaglpeak|^ep_|giant_eagle|nickolaus|charlie|asyff|eagle_winged' --unused`:
before, 52 unused. Now used: `eaglepeak_nickolaus_crawl`, `eaglepeak_mechanical_bird`,
`eaglepeak_eagle_gate_wing(_open)`, `eaglepeak_dungeon_pedestal`, `eaglepeak_gate_secure`,
`eaglepeak_stumble_fall`, `eaglepeak_winch`, the four `eaglepeak_mechbird_start_*`, two
`eaglepeak_mecheagle_spot_*`, both `eaglepeak_uberkebbit_*`, `giant_eagle_attack`,
`eaglpeak_trail_segment1_r` (a multiloc the varbit drives), `varb3089`/`varb3100`
(written through their bits). Still unused, each with a reason: `eaglepeak_feeder`
(seq; the recorded feed is `human_pickuptable`), `eaglepeak_birdfeeder_empty/full`
(locs; the feeders' own anim + `loc_anim birdfeeder_full` is what is sent),
`eaglepeak_rockslide`, `eaglepeak_cavein*`, `eaglepeak_big/small_exit`,
`eaglepeak_*_cave_wall_top5`, `eaglepeak_caveout_big_ice`, `eaglepeak_cave_entrance_multi`,
`eaglepeak_desert_boulder_push`, `giant_eagle_death`, `huntguide_giant_eagle`,
`eaglepeak_mecheagle_spot_sw/ne_180` (the recorded flights use `_ne` and `_sw_180` only),
the lasso eagles: the eyries and the transport (no recording; Open).

## Stances (--bas, player_bas_spans.py)

| span | stance | ours |
|---|---|---|
| [2046..2050], [2139..2143] | human_ready_sidestep / human_walk_sidestep x4, run -1 | the sneak north (`~bas_set`, `~update_bas` after) |
| [2063..2067], [2172..2176] | human_ready_sidestepl / human_walk_sidestepl, run -1 | the sneak south |
| [2261..2297] | human_crawling_ready / human_crawling, back/left/right/run -1 | the lesson, from the copy's C+2 to "Ha ha"'s click |
| the rest | the recorder's halberd (an insect net) | the recorder's kit |

## Scenes

| scene | ticks | copy | frame (ours the same unless noted) |
|---|---|---|---|
| arrival on the ledge | [704..716] | none | an area trigger (fitted: x <= 2007, z <= 4976 on the cavern's level 3; 2006,4974 in, 2008,4974 and the path from the mouth out): chat 1, cam moveto 2013,4966 825 / lookat 2006,4971 75, the player walked to 2004,4967; T+1 his page with no continue, the lookat pans to 2006,4964 (1/10); T+5 he walks to 2006,4961; T+8 faces the player and waves; T+9 his page again (two spaces) and cam_reset |
| the kebbit's leap | [1419..1427] | the room's | the opening's camera, the search, the line, tracking 4 + rumble, "Er..." + the stumble + the kebbit's projectile and landing spotanim, the second rumble, the kebbit and cam_reset |
| the gold room's flights | every feed | the room's | per feeder group camera (moveto/lookat), per bird the flight; cam_reset per bird after the last |
| the net trap | [1250..1256] | the room's | moveto 1968,4911 500 / lookat 1974,4915 25; cam_reset at L+7 |
| the lesson | [2259..2313] | 36_54 | below (`camp.rs2` header) |

The lesson, from the click C of "Come with me and I'll show you.": C fade out
(0,255,0,0 at 15); C+1 the lock (fov_clamp 1, cutscene_status, ops hidden, minimap 2,
area sounds override 100) and the move into the copy at 2319,3510, the hud lock; C+2
the crawl, Nickolaus crawling at 2319,3511 facing 2314,3511, the empty box trap, the
camera (2313,3506 400 / 2314,3511 25), fade in (0,0,0,255 at 50); C+4 the pan
(2317,3511, 1/15); C+9 the pages; after "Shhh"'s click the ferret (2311,3511), the
second camera (2310,3515 425 / 2312,3513 300), two steps east, +6 its approach seq,
+7 into the trap (`hunting_boxtrap_trapping_ferret_w`, area hunting_boxtrap r5), +9
the full trap (area chinchompa_trapped r5), +10 "Ha ha..."; its click: the stance
back, six tiles walked to 2314,3510, +7 face and hunting_setting_trap_small, +9 stage
35 + "You dismantle the trap." + the trap gone + box trap and ferret + synth
hunting_dismantle, +12 the unlock and the move to 2314,3510 in the world, +13 his
last page and cam_reset. Our one deviation: the fade overlay is shut with that page
(the recording shuts it three ticks after the unlock, while the page is up).

`docs/quests/CUTSCENES.tsv`: not touched (a shared file); rows to add: the ledge and
the lesson.

## Pages

Every recorded page (rsprox_pages.py, 272 rows) is in the scripts verbatim with its
mood: Charlie's four talks, Nickolaus's seven, Asyff's four, the kebbit's, the
lesson's. Heads as recorded: Nickolaus's first two pages draw `eaglepeak_nickolaus`,
the rest `eaglepeak_nickolaus_normal`, `_disguise` from stage 25, `_campsite` at the
camp, `_normal` inside the lesson. Asyff's menu while Eagles' Peak has a row in it is
4696's wording ("Okay, lets see...", "...for now thanks.", "...hunting in?"), Biohazard's
4372's otherwise. From the wiki (UNVERIFIED moods): the under-27-Hunter refusal, "So it's
not that you're trapped then?", "Amazing, but what do you intend...", "I think you're
trapped.", "I'm afraid not yet." and its two pages, Asyff's list again / another
costume / no money, the books "kicked over" line, the second winch and pedestal lines,
the silver pedestal's other two, the rocks' "Apart from...", the opening's two, the
door's two, the transport's lasso mesbox, the reset lever.

## The books

Both are generated from the transcript, every packet of every spread in Jagex's order
(`eaglepeak_books.rs2`): the bird book's four spreads ([532], [535..537]; pages 1..8,
the contents and six birds) and Arthur Artimus's journal's five ([687], [689..692]).
Turning right sends `readbook_spotanim_turnright` 92 and `human_readbook_turnright`
and pagepos +2 (recorded); left is the mirror (UNVERIFIED); the contents' entries and
the index button are never pressed (UNVERIFIED: not wired).

## The door

Locked (L+1 the mesbox + synth locked) until stage 20. Feathers go in from either
leaf; the type decides the varbit. Open from stage 20 ([2034], [2182]): a walk-through
on L+1: the clicked leaf's tile an inviswall and its `*_secure` leaf (rot 3 south,
rot 1 mirror) on the west tile for two ticks, synth stone_door, the player stepped
across to the far side of the clicked leaf.

## The rooms

Each tunnel builds a fresh copy of square 30_76 and dresses it from the varbits
(`eaglepeak_rooms.rs2`): the net trap's state (bronze), the kebbit while tracking is 4
(UNVERIFIED), the birds and the five gate pairs (gold). Leaving frees the copy; the
puzzles' state is the player's varbits, so a room comes back as it was left.

### Bronze ([1240..1312])

The net (3x3 at 1973,4914 r2): L+1 camera, L+2 face, L+3 human_pickuptable + synth
disarm_trap_failure, L+4 eaglepeak_stumble_fall + the trigger loc + synth peak_nettrap,
L+6 nettrap 1 + the line + the raised net (net_trap_active at 1974,4915), L+7
cam_reset. Winches: L+2 the bit, the line, eaglepeak_winch, synth peak_winch; the
fourth also drops the net (nettrap 0, net_trap_drop, synth peak_nettrap_reset) and two
ticks later the stone pedestal. Take-from: L+1, the empty pedestal two ticks, the
feather, synth pick.

### Silver ([1343..1478])

Pedestal (tracking 1, its mesbox on the op tick), the trail rocks (L+2 the search anim,
L+4 the answer + synth hunting_search; the dummies rock-like), the opening (the leap,
above), Threaten: "Hey, give me that!" said and paged, "The kebbit stares at you." (it
faces the player), the menu, the taunt's two lines said and paged; the kebbit glides
up the tunnel a tile a tick for four ticks from the click; on the fifth it is gone, the
feather is the player's private drop (despawn 100) where it went, tracking 5.

### Gold ([1538..1998]): the rule

Five birds, each on a straight track; its varbit is the end it stands at:

| bird | end 0 (loc, feeder) | end 1 (loc, feeder) | turn | flight end | gate on its track |
|---|---|---|---|---|---|
| 1 | 1931,4914 (1a) | 1943,4914 (1) | 3 | 180 | none |
| 2 | 1935,4898 (2a) | 1945,4898 (2) | 3 | 150 | C |
| 3 | 1945,4906 (2b) | 1945,4898 (2) | 0 | 150 | A |
| 4 | 1963,4900 (3a) | 1963,4894 (3) | 0 | 120 | none |
| 5 | 1971,4890 (4a) | 1967,4890 (4) | 1 | 120 | none |

Gates (both wings each): A (1945/1946,4901) = gate1; B (1954,4900/4901) = gate3;
C (1938,4898/4899) = gate1 == gate2; D (1929,4914/4915) = not gate3; E (1927,4914/4915)
= gate4. A lever toggles its bit; the wings whose state changed are redrawn, a
peak_eagle_door synth each.

A feeder draws its track's bird to its end; feeder 2 draws bird 3, then bird 2 if bird 3
did not take the shared end. A bird at the end already, or whose end is taken, does
nothing; a shut gate on its track sends it to the gate and back (no varbit). The
pedestal has no condition: the birds and gates are the maze.

The recorded solve, replayed through the rule (puzzle1_reset after each):

| tick | action | recorded | rule |
|---|---|---|---|
| [1574] | lever 3 | 4; B open, D shut | 4 |
| [1606] | feeder 4 | 260 (bird 5 west) | 260 |
| [1622] | feeder 3 | 388 (bird 4 south) | 388 |
| [1648] | lever 4 | 396 (E, out of view) | 396 |
| [1667] | feeder 3a | 268 (bird 4 back) | 268 |
| [1713..1719] | feeder 2 | bird 3 bounces at A; bird 2 east: 300 | 300 |
| [1744] | lever 1 | 301; C shut, A open | 301 |
| [1756] | feeder 2a | bird 2 bounces at C; 301 | 301 |
| [1800] | feeder 1 | 317 (bird 1 east) | 317 |
| [1825] | feeder 1a | 301 (bird 1 back) | 301 |
| [1854] | lever 3 | 297; B shut, D open | 297 |
| [1864] | feeder 1 | 313 | 313 |
| [1891] | lever 2 | 315; C open | 315 |
| [1934] | feeder 2a | 283 (bird 2 west) | 283 |
| [1955] | feeder 2 | 347 (bird 3 south; bird 2 stays) | 347 |
| [1983] | take | the golden feather | the same |

16/16, and the run's wire (test/quests/eaglepeak.lua, run 5, leg.gold) carries the
recorded flights one for one: 13/13 projectiles (ids, from/to tiles, 60..120/150/180 and
the bounces' 60..105..150 / 60..120..180), 22/22 start spotanims with their delays, 10
feeder anims, 11 bird removals and 11 returns, 16 wing changes (14 seen + E's 2), 16
peak_eagle_door, 11 peak_bird_move_loop, 10 peak_fill_feeder, 5 lever synths. Every
flight's shape (the tile each starts and ends on, the start spotanim's
direction, the flight's end cycle, the bounce's turn tile and cycle, the loc's removal
at S+1 and return at S+N) is the recorded one; the two bounces not recorded (bird 2
east at gate C, bird 3 north at gate A) and feeders 2b/4a's cameras are UNVERIFIED.

Every leaf (`test/quests/_eaglepeak_gold.lua`, run on `run.py --script ... --name
eaglepeak_gold`): each of the nine feeders from each state that changes its answer
(the bird there already, free, behind a shut gate; feeder 2's four bird/gate
combinations and its taken end), 25 leaves, each word as the rule says (25/25); and each
lever on and off (8/8). Feeder 4a with bird 5 at its east end cannot be reached (the
bird's 2x2 covers its approach): the maze, not a fault; the word stays.

## The guard eagle

Walk-past in the disguise (both pieces worn): L+1 the face along the path, L+2 the
sidestep stance + human_into_sidestep + synth sidestep 4, four tiles through the eagle,
L+6 the line + human_outof_sidestep, the stance back. Without it, from up to two tiles
(an ap op: [2072] fired from 2007,4952 without a step): the swipe.

## The journal

Eight recorded openings ([169] stage 5, [642] 10, [698] 15/chat 0, [858] 15/chat 3,
[1210] 15/chat 5, [2185] 25, [2390] and [2635] 35), each copied row for row
(`eaglepeak_journal.rs2`). UNVERIFIED states: chat 1-2 (as chat 0), chat 4 (the shop
paragraph current), stage 20 (as chat 5), 30 (as 25), 40 (35 struck + QUEST COMPLETE!).

## Quest test

`test/quests/eaglepeak.lua`: one run in the recorded order (start, camp, cavern, asyff,
chasm, bronze, silver, gold, nest, camp2, finish), every page prefix the recording's,
every stage and varbit checked on its recorded click. `tools/quest_gate/run.py eaglepeak
--no-publish`: 265 PASS, 0 FAIL (runs 5 and 6, 2026-11-30). `test/quests/_eaglepeak_gold.lua`
(the gold room's every leaf): 25/25 leaves + 8/8 lever checks.

Shared files this port had to touch (minimal):
- `_explicit/configs/server_fields.generated.npc`: the `defaultmode`/`wanderrange`
  (and `facing` for the desert eagle, `attack_sound`/`defend_sound` for the kebbit) lines
  of the nine quest npcs, now stated in `eaglepeak.npc`;
- `npc/configs/npc_movement.generated.npc`: Charlie's `wanderrange=0`;
- `areas/world/configs/m31_77.spawn`: the three travel eagles on their recorded tiles
  (2020,4958 / 2023,4960 / 2026,4962) and the cavern's three OBJ rows (the transport
  book and two coins) from level 0 to 3 (the recording adds them on level 3). The file
  is generated (`tools/gen_spawns.py`): a regeneration would undo both.

## Wire audit (per section)

Our side: `build/quest_gate/eaglepeak/ticklog.tsv` (run 5, marks `leg.*`), read with
`tools/rsprox/ticklog_tells.py`; the recording's with `tools/rsprox/rsprox_tells.py
--from/--to`. Counts are per action the test repeats (it does fewer of some: one dummy
rock, 11 seeds, no fight with the kebbit).

| section | R | ours | verdict |
|---|---|---|---|
| start [107..166] | 30 pages, the started line | the same pages and line (chat.play prefixes, in order) | matched |
| camp [486..676] | campfire line; rocks: climbing_loop 15 + synth 13@15 + walk_f +7, walk_b 7 + synth 13@30 + climbing_down +1; books/book mesboxes; human_readbook, turnright + spotanim 92; feather mesboxes; Enter line + teleport | the same (one climb up, one down in this leg) | matched |
| cavern [698..845] | the scene (cam moveto/lookat, the walk, the wave, chat 1), 3 talks, 10 x human_pickupfloor | the same; emote_wave on T+8; 10 pickups | matched; Nickolaus's coord face on the player during the across-the-chasm pages ([728]) is not sent (the engine turns an npc only for an adjacent op): engine-generic |
| asyff [886..961] | 4 talks, the materials and costumes on [960] | the same | matched |
| bronze [1240..1312] | net: pickuptable, disarm_trap_failure, stumble_fall, trigger, peak_nettrap, active; 4 winches + peak_winch; drop + peak_nettrap_reset; pedestal | the same; the bronze pedestal's return was a delete (a temp loc over the copy's own loc): fixed to an explicit put-back two ticks on, as recorded | fixed |
| silver [1343..1478] | searches + hunting_search; tracking 1..5; rumble x2, the leap's projectile 70..110 + spotanim 110, kebbit_appear + fall_land, stumbleback; the say lines; 4 glides; the private drop despawn 100 | the same | matched (the kebbit fight is the recorder's own, not driven) |
| gold [1538..1998] | above | above | matched 16/16 |
| door [1221..2184] | locked + synth locked; inserts + peak_place_feather (+ _rumble on the last); inviswall + *_secure + stone_door, back after 2 | the same | matched |
| nest [2043..2164] | sidestep x4 (both ways, stances), the line; swipe: stumble_back 24, giant_eagle_attack, eagle_attack, fall_land 5, the hit + human_hit_2 at 20; handover pages, stage 25 | the same; the engine's own hit synth is human_hit_4 at 20 (a second human_hit_2 of ours removed) | matched; the hit synth's variant is the engine's |
| camp2 [2228..2313] | the lesson (above) | moveto 400 / lookat 25 / moveto 425 / reset (cutscene.await), the ferret's seq, the trap's two locs and area sounds, hunting_setting_trap_small, dismantle, stage 35 | matched; the overlay shut with his last page instead of 3 ticks after the unlock |
| finish [2660..2670] | 5 pages, stage 40, the scroll (2,500 Hunter XP / Eagle Transport Access / Ability to use Box Traps, ferret model 76,128), qp +2 | the same | matched |

### Npc info (npc_block_inventory.py, run 5)

| type | kind | R | ours before | ours after | verdict |
|---|---|---|---|---|---|
| eaglepeak_eagle_guard | facing | 11 | 0 | 8 (run 6; the rest are adds the test's path does not cause) | fixed: `[ai_spawn]` faces 2008,4953 (held through every add), a swipe faces the player's tile |
| eaglepeak_eagle_guard | sequence | 2 | 1 | 1 per swipe | matched per swipe |
| eaglepeak_nickolaus | facing | 13 | 1 | 1 | adds' `type=reset` is the engine's latch; the scene's face matched; the page faces across the chasm: engine-generic (above) |
| eaglepeak_nickolaus | sequence | 2 | 1 | 1 | the wave (the test meets him once) |
| eaglepeak_nickolaus_crawl | facing | 1 | 1 | 1 | matched |
| eaglepeak_uber_kebbit | facing | 6 | 5 | 5 | the fight's face on the player not driven |
| eaglepeak_uber_kebbit | sequence / hit / headbar | 4 / 2 / 2 | 0 | 0 | the recorder's fight (Attack), not driven; its sounds are set |
| eaglepeak_zookeeper_charlie | facing | 3 | 2 | 2 | matched per talk |

## Open

- The eagle transport (the lasso flights to the desert, jungle and polar eyries, the
  boulder and the vine): no recording rides an eagle or visits an eyrie after the quest;
  the old port's moves stay, UNVERIFIED. A recording of a ride would settle it.
- The reset lever (2022,4981): wiki only.
- A logout inside a room: no recording; the generic instance backstop applies.
- `docs/quests/CUTSCENES.tsv` rows for the two scenes (shared file, not edited).

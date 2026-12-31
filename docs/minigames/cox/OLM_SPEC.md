# The Great Olm: the tick-level spec the content implements (2026-10-13)

Content: `OSRS-Content/.../minigame_cox/scripts/cox_olm.rs2`, constants in
`configs/cox_olm.constant`. Baseline: Near-Reality `greatolm/` (structure and
every cache id); refined by the sources below where they state a number.

Sources, in the order they outrank each other (ROOM_AGENT.md precedence):
- **M** Mod Ash, quoted on the wiki: style switch 1/5 (27 Jul 2020); phase attack
  1/3, 1/2 in the final phase (6 Sep 2021); phase-attack memory (23 Aug 2022);
  clench threshold 1/20 of base health (26 Aug 2020).
- **W** OSRS Wiki: Great_Olm, Chambers_of_Xeric/Strategies (Great Olm section),
  Perfect_Olm_(Solo), the CoX update log (29 Nov 2023 solo portal within 10;
  life siphon 10-attack cooldown). Raw text: `sources/wiki_Great_Olm_2026-10-13.wikitext`.
- **P** the OpenOSRS coxhelper tracker (live-client data): animation ids, 45-tick
  clench, first head action 4 ticks after the rise in P1 and 8 later.
- **G** solo guides (`sources/olm_4to1_research.md`, ~20 videos, two tile-marker
  exports in `sources/olm_tiles/`): the 4:1 loop and its tiles.
  Cited by name where one guide states a number: **SQ** Synq, **TG** the team
  guide (yt sACYyrEdD7w), **AY** AsukaYen.
- **NR** Near-Reality greatolm/ (not authoritative; its view boxes reproduce
  every wiki safespot and every guide tile, so they are used as the model).

## 1. Ids (resolved through the server, `sources/olm_cache_ids.txt`)

| what | name (id) |
|---|---|
| npcs | olm_head (7554), olm_hand_left (7555, MELEE hand), olm_hand_right (7553, MAGE hand), spawning forms 7551/7552/7550, olm_firewall_npc (7558) |
| locs (the visible body) | olm_head_spawning 29880 → olm_head 29881 → olm_head_cave 29882; olm_hand_left_spawning 29883 → olm_hand_left 29884 → _cave 29885; right 29886/29887/29888; olm_acid_pool 30032; olm_crystal_attack_small 30033 / _large 30034; olm_crystal_bomb 29766 |
| head seqs (plain / glowing) | spawn 7335/7383; idle front 7336/7374, right 7337/7376, left 7338/7375; turn right 7339/7381, right→mid 7340/7382, left 7341/7377, left→mid 7342/7378, left→right 7343/7379, right→left 7344/7380; attack front 7345/7371, right 7346/7373, left 7347/7372; death 7348 |
| left claw seqs | spawn 7354, idle 7355 (clenched 7365), signs: crystal 7356/7366, heal 7357, lightning 7358/7368, swirl 7359/7369; clench 7360, clenched 7361, unclench 7362, death 7370 |
| right claw seqs | spawn 7350, idle 7351, death 7352 |
| projectiles / graphics | magic auto 1339, ranged auto 1340; spheres 1345/1343/1341 (impacts 1346/1344/1342); acid 1354; deep burn 1349; fire wall 1347/1348; crystal bomb 1352 (explode 40); falling rock 1357, crystal explode 1358, shadow 1446, shatter 1338; lightning 1356; portal 1359; siphon spit 1355, siphon glow 1363; red aura 246 |

Two Near-Reality ids were wrong against the cache's own names and are not used:
its falling crystal flies the bomb's projectile (1352) and its bomb the falling
rock (1357); its acid projectile is Vespula's (1364).

## 2. Geometry (chamber-local: template m50_89 less (16, 8))

- Chamber x 11..21, z 26..44. Head loc (4|22, 34), claw locs z 39 / 29 on each wall
  (west angle 3, east angle 1). The left (melee) claw is NORTH on the west wall
  and SOUTH on the east. NPCs: head (6|23, 34), claws x 7|22 at the claw rows.
- **Views** (NR): SOUTH z 26..36, MIDDLE z 31..41, NORTH z 36..44 (whole chamber
  width). Turn target: count the players in each VIEW (the separating row z 36
  is in all three); a claw whose damaging hit LANDED in the 6 ticks before the
  step adds one to its side; MIDDLE wins every tie; the west wall breaks N/S
  ties north, the east south [RSProx 820: 500 of 505; NR's z < 36 / z > 36
  count and a hit since the last step, 462].
- The guides' west tiles in this frame: mid skip (12,35), thumb (12,39), ring
  finger (12,42); east column x = 21.

## 3. The clock

- Rise: the head's spawn anim, 10 ticks after the barrier (P1) or 24 after the
  fall; the claws and the risen locs 4 ticks later. First action: the tracker counts
  from the "rises with the power" message (the risen-loc swap, rise + 5): +4 in
  P1, +3 later [P], so rise + 9 (P1), rise + 8 (later). Then every 4 ticks.
- Rotation [W]: auto, empty, auto, crystal burst, auto, empty, auto, lightning,
  auto, empty, auto, teleport; the penultimate phase adds auto, empty, auto,
  left-claw protection [NR].
- A step (NR GreatOlm.attack): if nobody is in the facing view, or the step is
  not an auto and no auto is owed: an auto marks itself owed; the head turns to
  the most-players view if that differs (a special still fires if somebody is
  left in the old view); else an empty step does nothing. Otherwise the owed
  auto (if any) goes first, then the step's own auto or special. A special only
  fires with the left claw up, unclenched and not regenerating.
- The read: every step reads the tiles players ENDED the previous tick on (the
  npc phase runs first).

## 4. Attacks (numbers; [source])

| attack | rule |
|---|---|
| auto | at everyone in view; projectile (65,15), 30 + 18 + 5/tile cycles; lands max(1, (cycles - 1) // 30) ticks on [RSProx 4392: +1 at 1-2 tiles, +2 at 3-7]; max 27 P1-P2, 28 P3, 29 final [W]; accuracy (250+9)(60+64) vs the player's defence roll; the matching protect prayer READ AT LAUNCH takes 75% [RSProx 4392]; 1/5 style switch on every head attack [M, Scim.GG] |
| sphere | 1 in 12 head attacks that cast nothing else, at least 16 ticks apart [Scim.GG]; each colour with a chance of 1/2 (at least one), each at a different player in view [RSProx 820]; any protect overhead on at launch is turned off and prayer halved [W]; lands +4 [NR]: half current hp unless its prayer is on then [W] |
| phase attack | every head attack rolls 1/3 (1/2 from P3) [M] when one is eligible: off its own cooldown (10 head attacks; 6 for the spray and the bombs), off the shared 3, and not among a phase's first 3 head attacks [RSProx solo sessions' gaps, Scim.GG]; then one evenly among the eligible: the power's two in P1-P2, all six in P3 and the final stand. A fire wall with no row to wall starts no cooldown |
| acid spray | 7-10 pools in view (+ up to one a raider beyond the first), each where its spit lands, max(1, (end - 1) // 30) ticks on (+1 scuffed); pool 14 ticks [RSProx 4392]; 3-6 + poison each tick stood on [W] |
| acid drip | one player in view; to the cast's +20 (+24 from P3) [RSProx 4392] a pool (15 ticks) on every tile they walk over (a running tick pools the tile stepped through too) [TG, SQ]; standing on a pool hurts; pools poison from 2 [W] |
| deep burn | one player in view; 6 pulses 8 ticks apart [SQ, RSProx 43/43], the first as the shot lands (max(1, (end - 1) // 30)); each drains Attack, Strength, Defence, Ranged, Prayer and Magic by 2 and hits 5 the tick after [RSProx 4392], `olm_burnwithme_pl_spot` on each [W, P]; spreads to adjacent players [W] |
| fire wall | rows z±1 of one player in view, 10 tiles from the far wall; lands +1 (judged on the cast tick); a player on a wall row leaps (8-10) outward or into the gap at random [W]; the row between burns 50-65 8 ticks after the walls land ("in 5 seconds") [W]; fails without both rows open [W]; doused by water/ice spells, Humidify beside a flame, a watering can or a gourd vial [W, SQ] |
| falling crystals | one player in view, 11 crystals, one a tick (from the tick after the cry) on the tile they ended the previous tick on, each landing 2 ticks after its aim (60-cycle projectile) on whoever ended the tick before there, 10-20 on its tile only [Scim.GG; cadence and flight: Zenyte FallingCrystal]; the first throw +1 (+2 scuffed) |
| crystal bombs | 1 a cast in P1-P2, 2 from P3, one more at 8+ [RSProx 3282/3285, 4392] at tiles ≥3 apart; 7x7: 60 on it, 45 at 1, 30 at 2, 15 at 3 [owner, SQ, Scim.GG] |
| crystal burst | a seedling under every player, none on an acid pool [RSProx 820]; the burst and its shatter graphic 3 ticks later, 4 when scuffed (reads end of +2) [AY, P, RSProx 4392] shoves and hits 20-40 [RSProx low end, Scim.GG] |
| lightning | 4 + party/2 bolts, +1 in the penultimate phase [RSProx: 4/5 solo, 6/7 four-man], distinct columns x 12..21 [RSProx], each from either end at random ("they can spawn all in one side" [SQ]); the first shows on the cast tick [P], then one tile a tick, 17 tiles; on your tile: 5-15 (5-16 in P3), protect prayers off and blocked 8 ticks, bound 4 (6 in P3) [RSProx 4392, Scim.GG] |
| teleport (solo) | any chamber tile [W, RSProx]; on the raider +0,+2,+4,+6,+8, on the tile +2..+8; moved at +8 (reads end of +7), hit +9 for 5 d (5.4 d in P3) [RSProx 4392, Scim.GG; 4.3 d was a Grid Master fit] |
| teleport (party) | random pairs of the raiders in the chamber, a colour a pair (olm_playerswap_0..3), an odd one unpicked; colour on both +0..+8; the pair swap at +10, each hit +11 for the distance between them; on one tile no effect [RSProx 820] |
| protection (P3) | the left claw heals from damage for 16 ticks, "until the next special" [TG, NR; W "two of Olm's attacks" = the two autos] |
| life siphon (final) | 1 in 10 head attacks that cast no phase attack, 10-attack cooldown [Scim.GG, W patch]; two tiles in view, shine +3, at +8 everyone off them takes floor(hp / 5) + 1 and Olm heals 5x with a heal splat [RSProx 4392] |
| transition / final crystals | a 4-tick beat: a volley, (party+1)/2 a view in each view, then +2 one at a random raider; head death +6..+34, the final stand from its start [RSProx]; shadow `gargboss_debris_shadow_120` [P], lands +4 (reads end of +3): 15-25 under, 10-16 beside [Scim.GG] |

## 5. Hands, phases

- Solo HP: hands 600, head 800 (600+300f / 800+400f) [W DPS calc]. Phases: 3 hand
  phases + the final stand on the last one's wall [W]; one more per 8 players.
- Damage: off-style keeps 34% (66% mitigation) [W]; no melee on the head or the
  mage hand ("I can't reach that!") [NR].
- Clench (P1-P2, mage hand up): 1/20 of base on the left claw [M] in damage
  summed since the last even step, killing blows left out, judged at EVERY even
  step, null or special [RSProx 4392: 17 + 24, 23 + 29, 16 + 18; two on nulls].
  The step becomes a clenched null (the even list does not advance) and the
  claw is invulnerable for 44 ticks [RSProx 4392, 8/8]; generic specials stop while clenched, the
  power's phase attacks do not [W]. The mage hand's death: on Olm's next 2-tick poll
  the claw unclenches and that tick counts as clenched (the ghost clench: an
  even step on it is a clenched null) [MG].
- The head heals to full every 10th tick from the risen swap until the final stand, in one heal splat [Scim.GG; no recording of ours].
- P3: the first hand down regenerates at full after 33 ticks [Scim.GG 4/4; the
  wiki's "roughly 30 seconds" was ours] unless the other falls first; both down
  → final stand.
- Side switch: crystals fall 33 ticks from the last hand's death, the head sinks,
  rises on the other wall 24 ticks later with a new power, never the last [NR].

## 6. Rulings and open points

- Prayer on autos is read at the launch, that tick's switch included (RSProx
  4392 [4454], [4832], [5794]; 2026-12-18).
- P3 regeneration 33 ticks (Scim.GG) over NR's 34 and the wiki's 50: no
  recording of ours shows one.
- Every number's source: `python3 tools/rsprox/constant_provenance.py
  OSRS-Content/osrs-content/scripts/minigames/minigame_cox/osrs243/cox_olm.constant`;
  the 2026-12-18 pass: docs/rsprox-analysis/cox/olm.md.
- The fire wall's flames block movement (`blockwalk=all`).
- Dousing: water/ice spells (`cox_olm_douse`), the watering can and the gourd
  vial (`cox_olm_douse.rs2`), Humidify beside a flame (one tile; the reach is not
  published). Tests: cox_olm_douse, cox_olm_douse_op, cox_olm_douse_water.
- Parties: the head counts each view (the separating row in all three), a
  claw hit landed in the last 6 ticks steers, the teleport pairs, the burn
  spreads, spheres go at up to one raider a colour (docs/rsprox-analysis/cox/
  olm.md "Parties"; test/raids/cox_olm_party.lua). Olm's hitpoints and phase
  count do not scale with the party yet (`~cox_olm_party_size` is 1).
- "Scuffed" Olm (G: some effects a tick late at random) is not modelled.
- The penultimate's head-glow on the hands and the regen bar's hitbar are not
  sent. GAP (visual only).

## 7. Found by the solver (content checks, `olm_mech` / `olm_step`)

| when | finding | state |
|---|---|---|
| ol1h t1069 | later phases acted at rise + 9: `cox_olm_rise_done` armed the action clock one higher than the countdown needs | FIXED (`sub($first, ^cox_olm_rise_ticks)`); `clock` check 0/478 since |
| ol1e t185 | an acid-drip pool replaces a crystal seedling on the same tile (both layer-10 locs); the burst still comes at first sight + 3, and its cleanup deletes the pool early | OPEN: does OSRS let a pool and a seedling share a tile? |
| ol1l t855 | fire-wall flames (npc 7558) did not block movement: a trapped player walked out | FIXED: `blockwalk=all`; a water or ice spell on a flame douses that segment (`cox_olm_douse`, routed from `player_magic.rs2`; test `test/raids/cox_olm_douse.lua`). Humidify and the watering can: not yet. The burn lands 10 ticks after the walls (the wiki: "in 5 seconds"): NR's number, kept |
| ol1u t1661 | at every phase's end the dying LEFT CLAW was retyped into `olm_head_spawning`: `npc_findallany(tile, olm_head, 8)` takes no type (olm_head was read as a distance) and the last npc in range was the claw. A second "head" stood in the chamber; the final stand's head target was the ghost | FIXED: `npc_findall(tile, olm_head, 8, 0)` in `switch_side` and `final_stand`; the same untyped search in `cox_guardians.rs2` (set hp) and `cox_points.rs2` (points cap) fixed alike; check `one_head` |
| ol1f-ol1l | portal swap (first sight + 8, min(50, 5 a tile), teleport onto it), seedling burst (first sight + 3), rotation (579 actions) | match the spec |
| ol10 t692 | falling crystals: both queues were delay 0 -- all eleven fell in one tick, each judged against the tile it had just been aimed at (unmissable; 68 hp in a tick) | FIXED: one a tick, landing the next (`cox_olm_falling_tick`) |
| the end | the Olm's death left the way out shut and the chest empty: no exit crystal change, `cox_reward_roll` never called, the chest op a message, the roll only varps | FIXED: the blocking crystal (`raids_blockage_green`, chamber (16,45)) smashes and is gone at + 2; the reward crystal (17,47) is the Ancient chest (30028); every raider rolls into `raids_rewards` (inv 581) with the wiki's common table (quantity = points x max / 131,070, herbs as seeds 1 in 3, the ancient tablet replacing a roll), uniques, clue, pet, kit, dust and the dark journal; the chest opens the cache's reward interface (Take, Take-all, Bank-all, Discard). Loot beams: not yet |

| crops review | every head projectile's hit was queued under its flight (autos at flight/30 - 1: a tick for a 2.6-tick flight; the sphere's 150-cycle flight against a 3-tick hit; deep burn floor(flight/30)): the splat, and the prayer read, came before the projectile | FIXED: hit = round(flight / 30); the sphere's flight is its 4-tick landing |
| crops review | acid-spray pools were laid at once, under spits still in the air | FIXED: laid on the head's own queue (`[ai_queue6,olm_head]`) as each spit lands; the solver prices a spit's tile from its landing |
| points | the raid's points were never shown: varp6743 untransmitted, varp4609 / varbit 5431 (the raids_overlay's) never written, the overlay never mounted | FIXED in the server (`~cox_points_show`, `~cox_hud_mount`, varp4609 / 1431 / 1432 transmitted); the solver checks points = 5 x damage dealt (`points`). OPEN: the mounted overlay draws nothing (its content script's gate) |
| ol20 t1633-1653 | falling crystals: the next aim was queued FROM the queue drain at delay 1, which fires one or two ticks later by the slot it lands in -- 1, 1, 1, then every other tick: 22 ticks of crystals for eleven, the 30-cycle projectile a tick ahead of its hit | FIXED: all thirteen entries queued at the cry (entry n lands n - 2's crystal, then aims its own; tiles in a ring of three registers, ^cox_olm_v_falling0): one a tick, landing +2, the projectile 60 cycles. (The engine quirk -- a queue from inside a drain is slot-order dependent -- is C, not touched: torirs_server_scripts.c's queue drain) |
| ol1 t457 (strategy pass) | the ghost clench with the melee hand clenched: `~cox_olm_hand_down` set the clench to run out in (poll - now) ticks, but the claw's death queue runs before the head's timer, so it ran out -- and the unclench played, and the hand could be hit -- a tick before the poll (unclench 457, the clenched null 458) | FIXED: the poll tick itself ends a running clench and plays the unclench (`~cox_olm_fight_tick`, `v_ghost_anim` in both cases); check `ghost` 0/193 |
| ol5 t542, ol41 t1028 | a killing blow clenched the dying claw: the hit was recorded uncapped, and Olm learns of the death only from the death queue three ticks on, so the even step between clenched a claw at 0 hp | FIXED: a hit that kills does not count toward the clench (`~cox_olm_prepare_hit`); check `clench` 0/18447 |
| crops review | OPEN, unverified on screen: the falling-crystal target's red aura (sp_attackglow_red 246 is sent each tick); the left claw's special signs (framing); flame styling |

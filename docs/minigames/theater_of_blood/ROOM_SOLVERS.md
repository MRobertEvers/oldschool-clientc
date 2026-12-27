# The Theatre of Blood room solvers, and the Normal trio relay: THE PLAN

Since this plan: every room has a solver (`tob_<room>.lua`, and the v2 stack `tob2_<room>.lua`,
TOB2_DESIGN.md).

Status, 2026-10-09: plan. Written: the shared base module
(`script/plugins/quest_driver/tob.lua`), a first Maiden draft
(`tob_maiden.lua`, `test/raids/tob_maiden.lua`), the planner's
`watchers` constraint and the scriptrun ring asserts. One Maiden seed was run
BEFORE this plan was finished; what it showed is section 9 and it is the last
run until every room's implementation plan below is agreed.

The brief (owner, 2026-10-09):

- from-scratch solvers for Maiden, Bloat, Nylocas, Sotetseg and Xarpus, in the
  architecture of Verzik's three (`raid_solve_verzik_p1/p2/p3.lua`);
- Normal mode, a trio, every seat in the wiki's budget **Learner/Void** setup,
  with the prayer unlocks set on the player;
- one relay: the ToB lobby, the notice board's party, the six rooms, the supply
  chests, the Dawnbringer, the reward chamber, the exit back to the lobby;
- read the guides and the lessons, plan each room, THEN run the tests; do not
  thrash.

The per-room specs, written from the content with a file:line for every fact
(lesson 1), are `solver_specs/<room>.md`. `solver_lessons.md` is the checklist;
section 8 maps every lesson to where it is applied.

## 0. The run protocol (how this work avoids thrashing)

1. A room is coded IN FULL from its implementation plan (section 4) before its
   first run. No run is used to discover a fact the content or the spec states.
2. The facts the spec could NOT settle are listed per room as **probes**: each
   is a row the room test prints from the tick log on its first run (a
   measured number next to the spec's prediction), never a code path that
   guesses. The first run of a room is a probe run on ONE seed.
3. After a run, the whole tick log and every seat's trace are read before any
   edit; every finding is written down (section 9 or the room's section), and
   the fixes go in as ONE batch. Then one seed again, then 16.
4. A failure whose cause is in the content or the engine is written down and
   fixed at its source, never worked round in a solver (lesson 50, 51: read the
   content before blaming the solver, and do not "fix" real behaviour).
5. Scriptrun first, on a private build (`PLATFORM_OBJ_BASE=build_rooms`); one
   live seed per room at the end, compared row for row with `tlcmp.py`.

## 1. The architecture (every room)

One file per room, `tob_<room>.lua`, exporting
`t.raid.<room>_solve(opts) -> result, detail, S`, called by every seat at the
room's entry. Each server tick (the base module's loop, as Verzik P3):

1. **MEASURE** -- base: my tile, every npc row on the SERVER tile (26), the
   raiders by pid with names, hitpoints, prayer, lit prayers, boosted stats;
   room: its own facts keyed by what makes them distinct (20).
2. **CLOCK** -- the room's schedule in absolute ticks, anchored on the first
   animation/projectile seen; a guess before that only keeps raiders safe (4).
3. **CONTEXT** -- the schedule names the context; the context hands
   `api_drive.plan` a goal and constraints with absolute windows in the tick
   mapping of lesson 2: a decision on T reads the end of T-1; my click after
   seeing d moves me in d+1; plan step k is my tile at the end of d+k.
4. **PLAN** -- `collision_plan` in C on both lanes (24): stay or one or two
   steps a tick, forbids, zones, pulls, chasers, watchers, goal, edge.
5. **ORDER + EMIT** -- one click from the plan's first step (8, 13, 18, 21,
   47); one panel channel a tick, the prayer first (32); only what changed.

Shared choices are computed by every seat from the same view, never sent (5,
6). The barrier verbs are used only BETWEEN rooms.

### 1.1 Base-module rules every room inherits

- **The start.** The leader clicks `tob_arena_barrier` and answers "Yes, begin
  the fight." when the room's start rule says go (blocking is fine: no hazard
  runs before the start). A member crosses with a NON-blocking loc op
  (`api_drive.world_op("loc", barrier, 1)`) on the tick after it sees the
  leader inside, and re-reads its own tile (seed 1: `click_loc` waits for a
  walk, a started barrier teleports, and the wait timed out).
- **Reach is a gradient, never a flat price.** The "in reach of my target"
  term is a pull (weight x gap beyond reach) plus a small in-reach bonus, so a
  plan that cannot reach this horizon still moves toward the target (seed 1: a
  flat cost made every tile equal, the plan stood, no order went out, and the
  raider stood 300 ticks).
- **A target I cannot hit is not my target.** Every room's target rule drops a
  target with no reachable tile, and falls through to the next.
- **An attack order follows a moving npc** (47). Ranged reach is judged at the
  target's PREDICTED next tile; when the plan moves, the order is a walk.
- **Prayer timing.** A protect prayer pressed after seeing d is in force in the
  npc phase of d+1 (prayer.lua header: a press made between ticks T-1 and T is
  in force for tick T's phase_npcs). Every deadline below uses that; one probe
  row confirms it on the first run of Maiden (the storm reads at launch).
- **Supplies channel**: prayer points < 25 a restore; hitpoints < 60 food, a
  brew under 45 with no food; the boost redosed at +5; the boost prayer only
  with 40+ points.

## 2. The kit: Learner/Void, one loadout, the prayer unlocks

`sources/wiki_Theatre_of_Blood_Strategies.wikitext` "Learner" (:93-126) and the
Learner/Void example inventory (:294-330). Every seat carries the same set.

- **Worn**: `game_pest_melee_helm`, `elite_void_knight_top`,
  `elite_void_knight_robes`, `pest_void_knight_gloves`, `abyssal_tentacle`
  (`::~charge` 10000), `dragon_parryingdagger`, `zenyte_amulet_enchanted`,
  `tzhaar_cape_fire`, `dragon_boots`, `nzone_berzerker_ring`.
- **Ranged switch**: `game_pest_archer_helm`, `toxic_blowpipe_loaded`
  (`::blowpipe dragon_dart`; range 5, rate 3), `zenyte_necklace_enchanted`,
  `avas_assembler`. Two-handed: the defender goes to the pack (one free slot).
- **Mage switch**: `game_pest_mage_helm`, `toxic_tots_charged` (range 7, rate
  4; `::~charge`), `occult_necklace`, `ma2_saradomin_cape`.
- **Other**: `dragon_warhammer`, `nzone_salve_amulet_e`.
- **Supplies**: `br_4dose2restore` x5, `br_4dose2combat` x2,
  `br_4doserangerspotion` x2, `br_4dosepotionofsaradomin` x4, `anglerfish` x4;
  one slot free. Topped up at the chests (section 6).
- **Prayer unlocks** (`::setvar`, every seat): `varbit_kr_quest
  ^kr_complete` and `varbit_kr_knightwaves_state 8` (Piety, Chivalry);
  `varb5451/5452/5453_prayer_*_unlocked 1` (Rigour, Augury, Preserve);
  `varb16097/16098` (Deadeye, Mystic Vigour). Content finding: nothing in the
  content checks these yet (`[proc,prayer_checks]` gates on level only), and
  the Knight Waves value 8 is the OSRS convention, not stated in this content
  (Knight Waves is not wired: `kr_bmp.rs2:851`). Owner's call whether the
  gates should be added (section 10).

A style switch is the set's held ops in ONE tick, the attack re-pressed after
them (OPHELD clears it).

**The freezer** (Maiden; the wiki's trio has exactly one, :612 "in solo to trio
there is one freezer", and Ice Barrage is "essentially mandatory", :600): the
seat that leads the orb order (seat 1, the leader: "let the freezers lead in
orb order", :597) also carries Ancient Magicks (`::setvar varbit_spellbook
1`) and the Ice Barrage runes. The Learner inventory keeps them in a rune
pouch (:321-330); there is no pouch-loading cheat, so the runes ride loose
(`waterrune`, `deathrune`, `bloodrune`: three stacks, two supply slots fewer
on that seat). The wiki's void freezer reaches a 100% freeze at +54 magic
accuracy with Augury (:248), and "may need to take off their defender and
boots" (:249): the freezer's cast set is the mage switch with the defender
and boots removed.

## 3. Engine, content and API work BEFORE the rooms

| # | item | room | state |
|---|---|---|---|
| B1 | **Maiden respawns her 70% wave every tick** (seed 1: retype 8361->8361 and six crabs every tick from t308, 3014 crabs in 503 ticks). `~tob_maiden_thresholds` latches in an npc var (`^tob_var_spawned` via `~tob_nset`) written after `npc_changetype`; hypothesis: the engine's changetype clears npc vars (or rehydrates after the script), so the latch reads 0 next tick. Fix at the source (engine or content), with a selftest. | Maiden | found, not fixed |
| G1 | line of sight in the planner (`watchers`, the near-edge rule) | Bloat | built |
| G2 | scriptrun's map-graphic ring 256 -> 1024, full = assert; projectile ring full = assert | Bloat | built |
| G3 | `locs()` lists ground decoration changes on both lanes (Maiden trails, Sotetseg lit tiles, Xarpus exhumeds/pools) | Maiden, Sotetseg, Xarpus | scriptrun: by the specs' reading of scriptrun_core.c; a probe row per room |
| G4 | `api_drive.plan` on Sotetseg's realm (plane 3, a second instance): both lanes take `collision_maps[player level]` | Sotetseg | probe row |
| G5 | the projectile `target` field for a player on the live lane | Sotetseg, Xarpus | probe at the live run |
| G6 | **a spell cast on an npc in scriptrun**: `api_drive.spell_arm` (the spell's target mode) and the npc's "Cast" row (OPNPCT) are client verbs scriptrun answers `unsupported` (torirs_server_scriptrun.c:2219). Port both on the client's semantics (refusals included: no runes, tab hidden), so the freezer's barrage is the same press on both lanes. | Maiden | to build |
| B3 | **the content's freeze chance ignores Void and Augury.** `~tob_matomenos_freeze_chance` (tob_maiden.rs2:1985-1994) is a curve on the worn magic BONUS alone (100% at +140). The wiki (wiki_Nylocas_Matomenos.wikitext:168, :448) scales it on the magic ACCURACY ROLL, hidden bonuses included (Void, Augury): 100% at a roll of (base Magic + 9) x 204. Under the content a void freezer (about +50) freezes about 35% of casts; under the wiki, 100%. Fix the content to the wiki's roll (wiki outranks; ruling recorded), with a selftest of the void and ancestral rows of the wiki's table. | Maiden | found, not fixed |
| B2 | non-blocking member crossing (base) | all | to write |

## 4. The rooms: implementation plans

Each plan lists: the facts the code relies on (from the spec), STATE, the
CLOCK, each CONTEXT with its exact constraints (window, tier, cost), the TARGET
rule, the ORDER rule, the non-movement channels, the PROBES of the first run,
and the PASS row. Tiles are local to the room origin unless absolute is said.

### 4.1 Maiden (`solver_specs/maiden.md`) -- blocked on B1, B3, G6

Facts: body SW (26,28) size 6, centre (29,31); attack every 10 from A1 = start
+ 9; storm at the raider nearest the centre (ties to the leader), Protect from
Magic read at the throw; blood: a pool per raider tile at the end of B-1 plus
two extras a tick later, pool lands B + floor((50+15d)/30) (extras +25
cycles), hurts reading the end of the tick before for 11 ticks; trails
(`tob_maiden_blood`) live 30 ticks on each spawn tile; crabs leak into x24..32
z26..34.

- **STATE**: base origin; `pools` {tile, t0 = land-1, t1 = land_extra+9} keyed
  (tile, B); `trails` {tile, seen}; `slug_last` per slot; counters.
- **CLOCK**: A1 from the first `maiden_attack_*` seq; B = the blood seq's tick
  (the projectile's first sight when the seq was missed).
- **ROLES**: seat 1 FREEZER (leads the orb order; the guide's trio has one,
  :612); seats 2 and 3 DPS. The DPS MELEE her with the tentacle in the kit's
  worn void melee set and Piety (owner, 2026-10-09: "tentacle whip melee void
  for the dps roles"; the guide's :646 reserves melee for a scythe -- the
  owner's ruling stands), opening with a dragon warhammer special (:617-640).
  The freezer ranges her with the blowpipe from gap 5 ("the freezer(s) should
  range Maiden from a distance", :646).
- **STATIONS and the TANK**: the storm goes to the raider nearest her centre
  (29,31); every melee tile on her east and north faces is Chebyshev 3 from it,
  on her south and west faces 4. The tank melees from the east face (32,31),
  the other DPS from the south face (30,27, beside the crabs' arrival), and they
  swap every 6 storms (every seat counts the same storms). The freezer at
  (36,31), Chebyshev 7, never tanks.
- **CONTEXT PREWAVE** (the freezer, within 4% above a threshold): the cast set
  on, Augury, at (38,30) where both 1s are in spell range, no swing -- so the
  first barrage goes out at +1 (seed m2: switching and walking after the spawn
  put it at +5 and the wave leaked).
- **CONTEXT FREEZE** (the freezer, a wave up): the unfrozen crab that can still
  be saved (ticks to leak >= 2) with the fewest ticks left, ties to the biggest
  3x3 clump -- which reproduces the solo freezer's order (:653
  "hover ... S1's spawn ... clumping 3s and 4s should be prioritised over
  freezing a single S2 or N2"): freeze S1 (or N1 if no S1) on the first tick
  possible, then the 3s/4s as they clump in front of her (+11 and +16, :651),
  choosing each primary to catch the most crabs in its 3x3; then barrage the
  clump until it is dead or nearly. A crab is frozen only if the cast lands by
  its last-safe tick (spec: C+5 for the 1s, C+8 the 2s, C+12..16 the 3s/4s);
  a frozen crab is re-frozen before frozen+32. Before each cast the cast set is
  worn (mage helm, trident, occult, imbued cape, defender and boots off) and
  Augury lit; between waves the ranged switch and Rigour come back.
  Movement: a cast tile within 10 of the primary (the plan's reach pull), the
  same pool/trail/slug constraints.
- **CONTEXT CRABS** (the two DPS): "DPS roles should kill the stray nylocas
  before getting back on Maiden" (:651): BOTH on the most urgent crab the
  freezer is not covering (focus fire; seed m2: one raider alone did not kill a
  2 before its leak at +10), then the frozen clump, then her.
- **CONSTRAINTS, every context**: pools forbid [t0,t1] DAMAGE 12; trails forbid
  [seen-1, seen+28] DAMAGE 9 (nearest under the cap, within 2H+1); each slug
  within 10: zone hi 0 on its tile at now, and along its last step at now+1,
  now+2 (DAMAGE 9, then 2 at hi 1); body lethal; edge the arena box.
- **TARGET** (DPS): see CRABS; then the nearest slug within 10; then her.
  Frozen is perceived from the npc's `ice_barrage_impact` spotanim on it and
  no step since (the spec's perception table), remembered with the cast tick.
- **ORDER**: base rule, range 5, reach at the target's predicted next tile.
- **CHANNELS**: Protect from Magic always; the DPS Piety and super combats;
  the freezer Rigour (Augury while casting) and a ranging potion; a restore
  only for prayer points or a drain of 10+ (the storm drains the stat behind
  the highest attack bonus; restoring every point drank 38 doses, seed m2).
- **PROBES** (first run, one seed): (e) every barrage cast: frozen or not, and
  the freeze's ticks (one cast on a crab each wave is enough to check the B3
  fix); (a) the storm's launch tick vs my prayer bit
  (a storm on a prayed raider hits <= 18); (b) each pool's first damage tick vs
  B + floor((50+15d)/30) (spec: 170 cycles -> +5); (c) trail loc rows seen on
  the tick they are laid; (d) per crab point, spawn -> leak tick vs the spec's
  C+7/10/14/18.
- **PASS**: her death; no deaths; 0 pool and trail damage; every storm <= 18 +
  2c; leaks <= 5 (Blert median 5, max 13), every freeze cast landing; room <=
  204 ticks.

### 4.1.1 Maiden v2: two roles, a handler per spawn pattern (plan, 2026-10-09)

Owner, 2026-10-09: "two distinct roles (freezer and dps), and then special
handlers for each of the different crab spawn patterns"; "measure -> decide ->
act like the verzik solvers"; plan before running. The content is calibrated
(4.7.1), so this is solver work only. v1's generic rule ("the most urgent
savable crab") is replaced; the loop, constraints, supplies, hammer opener,
tank rotation and emit are kept.

**What real freezers and DPS do** (200 Blert rooms, 561 one-freezer waves;
tools/blert_maiden_roles.py):

- A trio wave is 6 of the 10 points, uniform: 210 possible patterns, 202 seen.
- The freezer casts on a 5-tick grid from the spawn tick: +1 (313), +6 (231),
  +11 (200), +16 (194), then +21/+26/+31 (damage on clumps). It stands at
  x=41, z 26..32 at the spawn (the one column every point is within the
  spell's 10 of: from (41,30) S1/N1/S4o/N4o are exactly 10).
- Its targets: S1 first whenever present (316 of 357); N1 almost never (31 of
  323: N1 is the DPS's); the 2s next, the 3s at +11, the 4s at +16.
- Both DPS hit the same crab first: N1 (253 waves both), N2 when N1 is absent
  (86 both). First hits N1 +4, N2 +9, then the frozen ones in thaw order: S1/S2
  +19, N3 +20, S3 +24, N4o +27, S4 +33. They stand on her north-east corner at
  the spawn ((32,33) 187, (31,34) 182).
- The pattern alone does not fix a team's order (same-pattern agreement on the
  first three freezes 0.59), so the handler is built from the geometry below
  and each handler is scored against Blert's waves of its pattern.

**The geometry that makes the slots** (our content = Blert, 4.7.1). A crab's
heal is at +7 (1s), +10 (2s), +14 (3s), +18 (4s): it reaches the leak tile at
heal-1. A barrage cast on C freezes from C+1 (1,239 of 1,241), so it saves a
crab still outside on C: cast <= +5 (1s), +8 (2s), +12 (3s), +16 (4s). The
crab steps in C's npc phase before the cast, so the solver's test on the
decision tick d = C-1 is "2+ steps outside the leak box" (v1's SAVE_ETA 2):
the 4s are 2 out at +15, the decision for the +16 cast.

| slot | cast | what it can take | why |
|---|---|---|---|
| A | +1 | S1 (36,21); else S2 (40,21); else N2 if N1 is present | only slot that saves a 1; N1 is the DPS's |
| B | +6 | S2 (35,26) or N2 (35,34), one of them | both 2s die at +8, and they are 8 apart |
| C | +11 | the 3s: N3 (34,29) and S3 (34,28) ADJACENT: one barrage takes both | |
| D | +16 | the 4s: all four on (33,28): one barrage takes every 4 present | |
| E.. | +21, +26, ... | damage: the biggest clump (a frozen crab is not re-frozen) | |

From (41,30) every slot's crab is within 10: S1 9, the 2s 6, the 3s 7, the 4s 8.

**THE WAVE TABLE** (`tob_maiden_waves.lua`, generated by
`tools/gen_maiden_wave_plans.py`, one entry per pattern, 210): the key is the
pattern's points in the order N1 N2 N3 N4i N4o S1 S2 S3 S4i S4o; the entry is
the FREEZER's slots `{ at, aim = {points, first is the primary} }` and the DPS
kill order `dps = { points }`, plus `blert = "n=<waves> slots=<agreeing>"`
for review. Rules the generator writes into every entry:

- A: S1 > S2 > N2 (only with N1 present; without N1 the DPS take N2). B: the
  first of S2, N2 not taken at A (S2 first: its spawn is the freezer's side).
  C: the 3s present. D: the 4s present. An empty slot is left out (no cast
  spent on a crab that a later slot catches in a clump).
- dps: N1, then N2 if no slot takes it, then the slots' crabs in slot order
  (= thaw order: they thaw in the order they were frozen), then anything left.
- A pattern Blert saw at least twice with a slot assignment agreeing in a
  majority, where that assignment also satisfies the deadlines, overrides the
  rule for that pattern (written with its counts).

**MEASURE** (adds to v1's): each crab's spawn POINT from its tile on its
first tick (scuffed tiles map to the same point); the WAVE: its spawn tick t0,
its key, its table entry (assert: every 6-point key is in the table), and per
slot whether it was cast and what it froze.

**DECIDE**, per role (one function each; both return target, kind, range,
station, gear set, boost, and the freezer a cast):

- `_maiden_freezer`: PREWAVE (within 4% above a threshold): the cast set on,
  Augury, station (41,30). WAVE: the pending slot; on the decision tick d with
  d + lag >= t0+at the primary is the slot's aim crab alive, unfrozen and
  1 + lag steps outside the leak box (else the next aim; none -> the slot is
  spent); reach 10 at its predicted tile; the cast when the
  barrage is ready and the set is on. Station (41,30) until slot D, then the
  damage slots on the clump with the most crabs in its 3x3. No crab left: v1's
  range-her context.
- `_maiden_dps`: WAVE: the first crab alive in the entry's `dps` order, melee
  reach (beside, no diagonal) at its predicted tile, both DPS on it; station
  (32,33) seat 2 / (31,34) seat 3 between targets. No crab: v1 (hammer
  opener, her, tank rotation).

**THE CAST LAG** (seed v2a/sa): a press decided after seeing tick d resolves
in d's player phase on scriptrun (the bot sees d's npc phase: the barrage on
the spawn tick 239, S1 frozen before its first step) and a tick later on the
live client (lesson 2). The first slot's freeze measures it (impact tick -
decision tick); every later slot uses it. Slot A saves its crab at either
value, so the clump slots (+11, +16), which need the exact tick, always run
on the measured one.

**ACT**: v1's: `_maiden_spec` (pools, trails, slugs, body, reach, station
pull) -> `_tob_plan` -> `_tob_order` -> the freezer's cast replaces an attack
order -> `_tob_emit` (prayer, gear, unequip, cast, attack or walk).

**PROBES, seed 1** (the leader's measure rows): per wave its key; per slot
the planned tick, the cast tick, the aim, the crabs that froze (impact
graphic) -- every slot cast on its tick; per point the fate (leak +tick /
killed +tick) against Blert's (N1 leaks 227 of 345, N2 186 of 347, the 3s
and 4s about 20%); the DPS first-hit offsets against +4 / +9.

**RUN**: build; one seed; read the trace and the probes; ONE batch of fixes;
then 16 seeds. PASS: her death, no deaths, every slot cast on its tick and
freezing its aim, leaks a room <= Blert's median 5, 0 pool and trail damage.

### 4.2 Bloat (`solver_specs/bloat.md`)

Facts: 5x5, walks the 5-wide ring (corners SW (24,24) SE (35,24) NE (35,35) NW
(24,35)), 1 a tick (>= 60%), 2 a tick 40-60%, alternating below 40% on every
attack; turns only when the 32-walking-tick cooldown is out, then 1 in 17 a
tick; flies every walking tick at every raider he SEES (near-edge rule),
reading the end of T-1 (and spec Q1: his own tile before or after the step);
hands every 6 (4 below 40%), shadow on D, impact D+3 reading the end of D+2;
down at T: stomp T+29 reading the end of T+28 (gap <= 3 and seen), rise T+33
(a walking tick: step + flies reading the end of T+32 + the due volley).

- **STATE**: `lap` (his SW tiles in walking order, learned before the start:
  he circles before the fight; 44 steps); his index on it, direction, speed,
  walking ticks since the last reversal; `down_at`; `shadows` {tile, land}
  keyed (tile, first sight).
- **CLOCK**: phase WALK/DOWN; down on the seq `tob_bloat_sleep`; stomp/rise
  ticks from it; turn possible when the cooldown estimate <= 0 (32 from the
  start, 32 from each seen reversal, walking ticks only); hands from first
  sight + 3.
- **PREDICTION**: his SW tile at the end of d+k for k = 0..H along the lap in
  the current direction at the current speed; the reversed branch too when a
  turn is possible; both speeds near 60/40% or below 40%.
- **CONTEXT PRE**: every seat at the entry learns the lap and the origin
  (`tob_bloat_chamber` - (30,30)). START RULE (leader): his predicted
  footprints for start..start+6 do not see the crossing tile (39,31) nor the
  first hidden tile of the east leg (by the watcher test, computed with a
  zero-move plan); members cross on the tick they see the leader in.
- **CONTEXT WALK**: watchers = his predicted footprint at d+k-1 AND d+k (Q1:
  both readings), both directions when a turn is possible, windows [d+k,d+k],
  LETHAL; shadows forbid at land-1 (middle tiles charged) LETHAL; teammates'
  tiles zone gap <= 3 SOFT (fly spread); a pull toward his predicted down site
  once the down window opens (eligible <= now + 2). H = 6.
- **CONTEXT DOWN** (T+1..T+27): goal beside his footprint (melee), the side
  nearest; the stomp: footprint gap 0..3 at the end of T+28 is LETHAL (the
  content also needs sight, but gap >= 4 alone is the simple sufficient rule;
  a run of 2 ticks covers gap 1 -> 4).
- **CONTEXT RISE** (T+28..T+33): watchers on his down footprint for
  [T+28,T+32] and his first rise steps (both directions if a turn is possible)
  at [T+32,T+33] LETHAL.
- **TARGET**: him, only in DOWN (attacks while he walks cost flies and flip his
  speed below 40%).
- **ORDER**: base, melee; the last attack press is the one whose swing still
  lets the run out (a press stands me beside him; the plan's lethal stomp zone
  from T+28 pulls me out from T+26).
- **CHANNELS**: Protect from Missiles while he walks (pressed by the decision
  after seeing T+31, in force from T+32's npc phase; the first fly after the
  rise reads at T+33); Piety in the down; super combat at +5. The tentacle is
  worn (the kit's own melee).
- **PROBES**: (a) Q1 -- every fly row's tick vs his tile at the end of T-1 and
  at the end of T (which footprint saw the raider); (b) the lap length and
  corners from the pre-fight walk (44?); (c) the stomp's reach (gap 3,
  Chebyshev?) from any stomp row; (d) the sight test vs the server's: a
  `watchers` prediction for every fly target (scriptrun's rayCastLine and the
  server's must agree on the tank's 29 blockers).
- **PASS**: 0 fly, hand and stomp hits; no deaths; <= 3 downs on 14/16; median
  room <= 160 ticks.

### 4.2.1 Bloat v1: the implementation plan (2026-10-09, after Maiden)

What Maiden changes here: the walk lag is ONE tick on both lanes (a walk
decided after seeing d moves me in d+1, seed v2a), so plan step k is my tile
at the end of d+k and Bloat's npc phase on d+k+1 reads it, from his footprint
before that tick's step (pos k) or after it (pos k+1): both are watchers on
step k (Q1 needs no answer). Every rule is measure -> decide -> act in
`tob_bloat.lua` on the shared loop (`tob.lua`); test `test/raids/tob_bloat.lua`.

- **MEASURE**: his row (`tob_bloat`, SW tile, seq `tob_bloat_sleep` and its
  tick), the boss bar permille (varbit 6448), the shadows (map graphics
  `tob_bloat_falling_flesh1..4`) keyed (tile, first-seen tick), the raiders.
- **THE LAP, learned**: from the entry, before the start, his SW tile every
  tick until it repeats with the same successor (Q2: the corner switch is
  `npc_range(corner) <= 1` on a 5x5, so the lap's corners are observed, not
  assumed). Position = index on the lap; direction = the sign of the index
  steps seen; speed = 1 or 2 indices a tick.
- **CLOCK**: phase WALK / DOWN; down = the sleep seq's tick T; stomp T+29
  (reads end of T+28); rise T+33 (reads end of T+32). Turn cooldown estimate:
  32 walking ticks from the start and from each seen reversal; when it is 0
  the prediction carries the reversed branch too. Speed both ways within 3%
  of 60% / below 40%.
- **DECIDE, WALK (hide)**: watchers (5x5, LETHAL) for each step k = 1..H
  (H 5): his predicted footprint at k and k+1, each branch; shadows: forbid
  the tile at first_seen+1..first_seen+2 LETHAL (impact D+3 reads end of D+2);
  teammates: zone gap <= 3 SOFT (the fly spread); a pull toward his
  predicted down site once the down is eligible (start+39 / rise+35). No
  target: he is not attacked while he walks.
- **DECIDE, DOWN (T+1..T+28)**: target him, melee goal beside his footprint;
  stomp zone gap 0..3 LETHAL at [T+28, T+28] (the planner's horizon walks me
  out from T+26); then RISE: watchers on his down footprint at end of T+32 and
  on his first rise steps (both directions when a turn is possible).
- **START**: every seat learns the lap first. The leader starts, and a member
  crosses, only when a plan FROM the crossing tile (39,31) with the predicted
  watchers finds a lethal-free path (the same planner, a hypothetical origin).
- **CHANNELS**: Protect from Missiles while he walks, Piety in the down (both
  lit in the down), super combat redose, anglerfish under 60.
- **KIT**: the Learner/Void kit's melee set (tentacle, void melee), as Maiden's
  DPS; every seat melee.
- **PROBES, seed 1**: fly hits (who saw whom: his tile at end of T-1 and T),
  hand hits, stomp hits, downs and their ticks against Blert's first down
  39..48 and down-to-down 68..75, the learned lap's length and corners.
- **PASS**: his death; no deaths; 0 fly, hand and stomp damage; downs
  <= 4 on 14/16 seeds. RULING (seed b1): Blert's 2-3 downs are scythes; a
  tentacle swings at most ~7 times in a 27-tick down (3 raiders ~420), so
  this kit's floor is 4 downs. The lever is arriving: seed b1's member hid on
  the far side and reached him at T+7 (5 swings a down, ~300 a down).

### 4.2.2 Bloat v1: what it took (2026-10-09)

- **THE ROOM IS SYNCED, NOT WAITED ON.** A built room's boss is live (Bloat
  patrols from the build), so the fight's opening state depended on how long
  the party took to gather, which differs by lane (live members joined 5
  ticks later on seed sa). `::tobsyncroom` (tob.rs2) respawns the unstarted
  room's boss as the build made him: a new npc life (its own random stream),
  his timers from that tick, his spawn tile. The leader types it once, after
  `::synctimers`, behind the `ready` barrier, and a `synced` barrier follows.
  The leader then answers on the first tick its crossing is unseen. That is
  the same tick on both lanes, because the boss's state is. Any room whose
  boss lives before the barrier uses the same two lines.
- **LANE IDENTITY** (seed sa, live vs scriptrun, the room's rows aligned on
  the HUD bar): 330 of 330 ticks identical. That needed the peer's drive fix:
  api_drive.tick is the last SERVER_TICK_END the client APPLIED. Before it,
  live decided a tick early: the start was 58 ticks after the respawn live,
  59 on scriptrun.
- **THE RISE PULL.** The hug-ring pull (opposite him, behind the tank) runs
  from the stomp's tick of a down to the rise, aimed at where he will be after
  the rise. Without it, a seat that attacked from his LEADING side was walked
  at when he got up (seed sl: the leader west of him at the NE corner, 37
  ticks in his sight, three flies). A longer horizon (H 12) is not the fix:
  it moved the trap to seed sj (18 flies).
- **RESULT**: 32 of 32 scriptrun seeds (sa..sp, ta..tp) kill him with 0
  damage taken by any raider, 4-5 downs.

### 4.3 Nylocas (`solver_specs/nylocas.md`)

Facts: supports exist from the start (room tick 0); waves on the 4-tick cycle
with the content's stalls and the 12/24 cap (corpses count until despawn); a
nylo's style is its npc id (`incoming`/`fighting`, small/big); flickers change
at birth+5 and +7; aggros swap to `fighting` at the lane mouth and hunt the
nearest raider (melee reach 1 diagonals included, ranged/magic 8), swing every
3 with the prayer read at the swing; every nylo detonates at birth+51 (small) /
+52 (big) on everyone within 2 of its footprint, reading the end of the tick
before, 1..18/21 unprayable; a big leaves two smalls at its despawn; ONE
wrong-style hit nulls a raider on that nylo for life (no reflect in Normal);
Vasilias lands L = first tick >= last despawn + 16 on the cycle, melee at L+2,
switches at M+9+10k to one of the other two styles, two attacks a form, reach 8,
a wrong style on her reflects and heals her.

- **STATE**: room tick r from the supports' first sight; `nylos[slot]` {birth,
  style (from the id), big, aggro, chain prediction}; my `nulled` set (from
  `tob_nylocas_shielded` on my target's tile or the "no effect" message);
  live count; boss L, M, switch ticks, colour.
- **ROLES by seat**: 1 RANGER (blowpipe, west station (27,25)), 2 MELEE
  (tentacle, south (31,21)), 3 MAGE (trident, east (36,25)). The tentacle and
  the trident hit one target: no splash, no nulling by splash.
- **TARGET** (every seat computes all three): candidates = live nylos of MY
  style at my earliest swing tick (a flicker counts by its predicted style at
  d+1), not nulled by me, in or at the box; priority aggro near a raider >
  chewer at the weakest support under 40% > nylo within 6 ticks of detonating
  within 4 of a raider > newest; ties lower slot; keep the target until it
  dies or stops being mine. Cross-help only after 3 idle ticks, the lowest pid
  helper, wield-then-attack in one tick.
- **CONTEXT WAVES/CLEANUP**: reach pull to my target; detonation zones (gap 0..2
  of the footprint at [det-1, det-1], DAMAGE 18/21) for every nylo detonating in
  the horizon; aggro melee zones (gap <= 1 on its swing ticks, DAMAGE 9) when
  my overhead is not its style; station pull 0.2; edge the box.
- **CONTEXT BOSS_DUE / BOSS**: Protect from Melee by L+1; on each predicted
  switch tick T (confirmed by the npc id at the end of T) emit in ONE tick:
  the new protect prayer, the new style's switch set, the attack; never press
  with a mismatched style; stand within my weapon's reach and within 8 of her
  so she never walks.
- **CHANNELS**: protect prayer = the style of the most aggros in reach of me
  (melee only within 1), else Melee; the boost prayer of my style; eat above 51
  when a support is low (a collapse is 1..50, room-wide).
- **PROBES**: (a) the NPC_INFO view covers every spawn tile from every station
  on the spawn tick (birth = first sight); (b) detonation ticks +51/+52 vs the
  log; (c) the flicker ticks; (d) the boss's first attack after a switch (+2/+3)
  vs my prayer bit.
- **PASS**: 0 supports lost; 0 wrong-style hits (no shielded graphic from a
  bot, no reflect, no wrong-style heal); 0 detonation hits; room <= 472 (Blert
  max, median 412); <= 120 damage a raider; no deaths.

### 4.3.1 Nylocas v1: the implementation plan (2026-10-09, after Bloat)

**Calibration first** (probe `test/raids/tob_nylocas_probe.lua`, 8 seeds,
against 302 Blert Normal trio rooms; scratchpad `nylo_cal.py`,
`nylo_walkers_by_tile.py`, `nylo_steer.py`). What players do not drive
matches Blert:
- the lane walks, every lane and size;
- the flickers at +5/+7;
- the aggro swaps at +9/+10/+11;
- detonation despawns at +52 small and +55 big;
- the in-box steering: walkers step at the support's CENTRE, 84% of Blert's
  steps (the SW tile 81%, footprint overlap 71%).

One content bug was found and fixed: **the E-lane big walker** stepped
36,24 <-> 37,24 for its whole life (16 of 16), never chewing. Its lane gate
walked it due west, and the first step at the centre was back into the lane.
It now leaves the mouth on a diagonal toward its support's row, as Blert's
491 do (37,24 at +8, 36,25 or 36,23 at +9).

Wave timing under the cap, aggro hunting, splits' pillars and Vasilias need
kills. They are calibrated from the solver's own runs (PROBES below).

The plan:
- **START**: the Bloat test's: kit, prayer unlocks, `ready` barrier,
  `::synctimers`, the leader's `::tobsyncroom`, `synced` barrier. The room has
  no hazard before the start, so the leader answers at once
  (`_tob_start(S, nil)`) and members cross when they see it inside.
- **ROLES by seat = by STYLE** (wiki trio "x1 mager, x1 melee, x1 ranger"; Blert
  76-79% own-style attacks). Every seat carries the Learner kit's three sets:
  - seat 1 RANGER: blowpipe on Rapid, Rigour, west station (27,25);
  - seat 2 MELEE: tentacle, Piety, south station (31,21);
  - seat 3 MAGE: trident (powered staff, an attack not a cast), Augury, east
    station (36,25).
  Small 8 hp, big 16 at scale 3: mostly one hit a small.
- **MEASURE**:
  - the origin from my tile, room tick r from the supports' first sight;
  - the supports' bars;
  - every nylo by slot LIFE (a slot that vanishes and reappears is a new
    nylo), with style from the npc id, big, aggro (fighting id), birth.
  - birth is the FIRST-SEEN tick. On a lane spawn tile that is the spawn
    tick; off it, minus the lane steps. A split's birth is its first sight.
  - the wave count: spawn events with r = 0 mod 4.
  - my nulled set: the shielded graphic on my target's tile, or "no effect".
- **ATTACKABLE by me**: its id's style is mine; not nulled; and settled. A
  nylo born at wave >= 16 may flicker until +7, so it is attacked only from
  age 7, seen at the end of +7, the swing at +8. In my weapon's reach from a
  box tile: melee beside it and never into a lane; ranged/magic through the
  client's route with range.
- **TARGET**, kept until it dies or stops being attackable. Priority:
  1. an aggro within 8 of any raider;
  2. a chewer at the weakest support;
  3. the nylo that reaches its support soonest (lane walkers by steps);
  4. ties to the lower slot.
  Cross-help is v1.1, only if a support falls under 50%.
- **SPEC**:
  - DETONATION zones, LETHAL (0 detonation hits is the pass): every nylo
    whose det = birth+51 (small) / +52 (big) is in the horizon, footprint
    gap 0..2 at det-1. For a walker the footprint is where it stands; for an
    aggro, grown by 1.
  - aggro melee zones (gap <= 1, soft 9) on its swing ticks when my overhead
    is not melee;
  - the box edge;
  - a station pull of 0.2;
  - reach to my target.
- **CHANNELS**: the offensive prayer of my style; protect from the style of
  the most aggros in reach of me (melee within 1), else melee; eat under 51
  when a support is under 25% (a collapse is 1..50 room-wide), else the
  shared thresholds.
- **BOSS_DUE** (after "The chamber shakes."): full hp and prayer, Protect
  from Melee, the melee set; stand on my side of her landing (30..33, 23..26).
- **BOSS**: her colour from her npc id every tick, switches predicted at
  M+9+10k (M = her melee form's first sight).
  - On seeing a new colour at T, decide in ONE tick: the protect prayer of
    her style, the set of her colour, the attack (live from T+1; her first
    swing comes at T+2 or T+3).
  - NEVER press an attack on the decision tick before a predicted switch: it
    resolves after T's retype, a wrong style, reflected and healed.
  - Stand in my weapon's reach and within 8, so she never walks.
- **PROBES, seed 1**:
  - wave 31's room tick (Blert <= 293), the cleanup end (<= 341), L - C
    (Blert 16..19), the boss phase (Blert 75..123);
  - supports' lowest hp;
  - every hit on a raider by source;
  - nulls and reflects (must be 0).
- **PASS**: supports lost 0; wrong-style 0 (no shielded graphic from a
  raider's swing, no reflect); detonation hits 0; <= 120 a raider; room
  <= 472 (Blert max); no deaths. Then 16 seeds, then the same seed live with
  identical room rows.

### 4.3.2 Nylocas v1: what it took (2026-10-09)

- **CONTENT AGAINST BLERT**: `tools/blert_nylocas_cal.py`, 102 of 102 measures
  tested (chi-square p >= 0.01 or TVD < 0.05) against 150 Normal trio rooms.
  It took five fixes:
  - an east-lane big now leaves the mouth on a diagonal;
  - each spawn's TILE is the table's own (`lx`/`lz`, generated): a lane's
    lone small and wave 30's east big were on the wrong tile;
  - player ranged hits use OSRS's tick formula, 1 + floor(d/6) thrown / 1 +
    floor((3+d)/6) other: the blowpipe was 1-2 ticks late;
  - a killed nylocas's corpse length is drawn by the killing style at Blert's
    rates (melee kills go a tick early 58/68%, the blowpipe's 13/18%);
  - small records `death_delay=0`.
- **THE SOLVER** is a state machine, entry -> waves -> cleanup -> boss_due ->
  boss, MEASURE -> DECIDE -> ACT each tick on the shared loop:
  - every nylocas is tracked by LIFE (slot, birth, age, wave on the 4-tick
    grid from spawn-tile sightings);
  - each seat scores every nylocas its own style or melee can hit as value per
    tick, in the guides' order:
    - aggros first;
    - a chewer of a pillar under 30% (x6 + 200);
    - then the newest (smalls first before the cap rises, bigs from wave 20;
      in the cleanup a big counts its splits' lives);
    - nothing within 15 ticks of detonating;
    - the cost is a switch, the running, and the hits by weapon speed;
  - help is melee only (the owner); only the mage seat barrages, and only
    with nothing non-magic in or near the splash, now or after a step;
  - an attack is pressed only with the target's weapon SEEN worn (a wield in
    the same tick swung the old weapon);
  - a flicker is never attacked before it settles;
  - the overhead is against the aggros attacking me (their `facing`); a melee
    aggro hunting me is a zone the plan steps out of unless Melee is prayed;
  - blowpipe on Rapid; every seat runs the whole room.
- **GREEN** (the owner): the room passes with no raider dead and no wrong-style
  hit. **96 of 96 seeds green**. Reported, not failed:
  - supports kept on 79% of seeds;
  - damage a raider mean 50, p90 93;
  - room median 502 (Blert 412).
- **WHY SUPPORTS STILL FALL**: Blert's 150 rooms all used the Eye of Ayak and
  149 a twisted bow; none the Learner kit's tentacle, blowpipe and trident.
  Our worst support takes ~790 parked nylocas-ticks a room against Blert's
  554 (max 756, which is a support's whole 230 hp). The collapses fall in
  the cleanup.

### 4.4 Sotetseg (`solver_specs/sotetseg.md`)

Facts: 5x5 at (13,38), never moves; an attack every 5 from start + 6; a ball
(always magic, prayer read at LANDING, flight floor((20+36+8d)/30)) that on
landing splits into one grey (Missiles) and one red (Magic) at the other two
(landing by pid: L+r if the recipient's pid is higher, L+r+1 if lower); melee
only on a target within 1 (50%); the death ball after 10 counted balls, seq
like a ball, projectile 1604, lands T+15 split among raiders within 1 of the
target (target read end of T+14, lower pids end of T+15, higher end of T+14);
mazes at <= 1998 and <= 999 hp, the runner = the lowest living pid, everyone
stunned 5, teleported on P+3; the runner sees the whole path (loc 33035 on
level 3) on P+4; a wrong grid tile rags everyone within 1; a tornado walks the
path once the runner is past row 2; the maze ends on the first tick % 4 with
nobody on either grid.

- **STATE**: origin (boss SW - (13,38)); slots; balls counted (1606 from his
  source tile); `incoming` {style, land} keyed (spotanim, target, first sight);
  `death_ball` {target pid, T}; maze {P, runner, path, tornado}.
- **ROLES**: all three on the blowpipe at stations gap 4 from him -- E (22,40),
  W (8,40), NW (9,45) -- never within 1 (no melee ever).
- **CONTEXT FIGHT**: reach pull (gap <= 5) + station pull; the footprint gap
  0..1 zone LETHAL at every slot-1 end (no melee licence).
- **CONTEXT DEATH BALL**: everyone's require-zone gap 0..1 of the target's
  tile over [T+13, T+15] LETHAL; the target holds its tile (a walk order to
  its own tile over the window, 47); disperse from T+16.
- **CONTEXT MAZE-RUNNER** (my level = 3): the path from the lit locs ordered by
  row then along each run; forbid every grid cell not on it (LETHAL, middle
  tiles charged: the wiki's no-skip rule); the tornado's predicted tile per tick
  (spawn the tick after I first end past row 2; one path tile a tick) forbid
  LETHAL with its neighbours on the path; goal the north exit row; no step
  before P+5. NEVER the south-step shortcut (section 10).
- **CONTEXT MAZE-WAITER**: forbid the arena grid LETHAL; hold at (15,20).
- **CONTEXT POST-MAZE**: back to the stations; first attack at end+1.
- **CHANNELS**: Protect from Magic always; Protect from Missiles only for a
  grey landing on me next tick with no red landing on me that tick, back to
  Magic after it; Rigour; never let a ball land unprayed (the 5-tick lock).
- **PROBES**: (a) G4 -- the runner's first plan on plane 3 answers "ok" with a
  path on the lit tiles; (b) G3 -- the lit tiles seen on P+4; (c) every
  ball/ricochet landing tick vs the formula and the pid rule; (d) the
  death-ball read ticks per pid.
- **PASS**: no deaths; 0 unprayed ball or ricochet hits; every death ball
  shared by 3 (each splat <= 41); 0 rags; 0 tornado hits; maze proc to the
  boss's return <= 35 (Blert median 28).

### 4.4.1 Sotetseg v1: the implementation plan (2026-10-09, after Nylocas)

What carries over from Maiden, Bloat and Nylocas:
- the room synced before the solve (`::synctimers`, `::tobsyncroom`);
- facts keyed on the tick they are FIRST SEEN;
- an attack pressed only with the right weapon seen worn;
- explicit phases;
- 48 seeds and a continuous measure before a rule is kept;
- GREEN = no raider dead, plus this room's own zero (no unprayed ball, no rag).

The plan:
- **KIT**: Learner/Void, every seat on the blowpipe set (Rapid) and Rigour.
  Nobody within 1 of him, so no melee is ever rolled. Protect from Magic up.
- **PHASES**:
  - **entry**: walk to the barrier at (15,17); the leader starts, members
    cross.
  - **fight**: stations gap 4 from his 5x5 footprint (x13..17, z38..42), on
    three sides: W (8,40), E (22,40), NW (9,45). The blowpipe reaches 5, and
    the projectile time is the wiki's spacing. No tile within 1 of him is
    ever an end tile.
  - **death_ball** (a 1604 launched at T on target X): every raider stands
    within 1 of X's tile over [T+13, T+15]; X holds its tile. The impact is
    split by 3: <= 40 each, never 121 alone. Back to stations from T+16.
  - **maze** (he turns 8387, everyone stunned 5, teleported on P+3):
    - **runner** (the lowest pid, level 3): the path is the 33035 locs seen
      on P+4, ordered row by row along each run. Forbid every other grid
      cell LETHAL (middle tiles charged: the wiki's no-skip rule). The
      tornado's tile per tick is predicted along the path and forbidden
      with its neighbours. Walk north to the exit row, no step before P+5,
      never the south step off the grid.
    - **waiters** (level 0): off the grid (z22..36) at (15,20), until he
      turns back.
  - **post_maze**: back to the stations; his first attack is end+1.
  - **done**: his death.
- **PRAYER**: Protect from Magic. Protect from Missiles only for a grey (1607)
  landing on me next tick with no red (1606) landing then, back after it.
  The prayer is read at LANDING, so a press seen at d is in force for
  landings from d+1.
- **CALIBRATION** (tools/blert_sotetseg_cal.py, 150 Blert Normal trio rooms):
  - the first attack; the attack gaps; the gap after a death ball;
  - balls per death ball;
  - P(melee | target adjacent);
  - maze proc ticks and hp; the path's s0, row steps and length;
  - maze proc to his return;
  - the ball and ricochet landing ticks against the formula and the pid
    rule.
- **PROBE**, seed 1:
  - the runner's plan on plane 3;
  - the lit path seen on P+4;
  - every ball landing vs prayer;
  - the death-ball read per pid.
- **PASS**: GREEN on 48 seeds, with:
  - 0 unprayed ball or ricochet hits;
  - every death ball shared by 3;
  - 0 rags;
  - 0 tornado hits.

### 4.4.2 Sotetseg v1 as built (2026-10-09): what the plan got wrong

Result: GREEN on 96 seeds (sweep so20; numbers in the commit). Blert
calibration: every content-decided measure MATCHes; tools/blert_sotetseg_cal.py
tests 9 and reports the player-driven ones. Scriptrun and live tick logs are
identical on seed sa (0 differing room ticks of 446).

Where the build left the plan:
- **Melee, not the blowpipe.** His ranged defence is 150 against 70
  stab/slash, and the probe's blowpipe missed 86%. Stations beside his faces:
  W (12,40), E (18,40), N (15,43).
  - The wiki's NW third seat (13,43) was tried: 45 of 48 green against 48,
    136 hp a raider against 127.
- **Out of his melee on his slots.** A seat that ends T-1 within 1 of him is
  meleed 1 in 2 (1..45), which cost 184 hp per raider per room. Every seat now
  ends T-1 two or more tiles from him on each predicted slot T.
  - The clock comes from his attack seq: +5, +10 after a death ball, end+1
    after a maze.
  - Mean damage fell from 250 to about 120. The wiki's "If hit, step away
    from Sotetseg" is the same move, made on every slot.
  - The death-ball target holds a tile 2+ from him, its own pushed out by one.
    Holding a station beside him under the death ball took his 45 on top of a
    31 share (so16/sx).
- **Landings from the server's own flight.** `api_drive.projectiles` now
  carries `duration`, the flight as the server sent it, on both lanes. The
  impact is `first seen + duration // 30`. A ricochet lands a tick later for a
  recipient whose pid is below the victim's: its impact queue is on the
  recipient, already processed that tick (6,031 ricochets, no exception).
  - Before this, two errors killed 4 seeds in 48: a distance read off a tile
    after the target moved, and a +/-1 window that merged a grey on T with a
    red on T+1 into one Magic press. The unprayed hit blocked protection
    prayers for 5 ticks, and the block cascaded.
  - Keeping a ball's target 3+ from the others instead was worse: 4 deaths
    in 8.
- **No ricochet onto my own landing** (Plank2g: "watch those balls split off
  and see where those balls go"). A ball on teammate V at L' reaches me at
  L' + (41+8d)//30 (+1 by pid order). While something of mine lands at L, I
  stay out of the distance band that would land it on L. At the stations every
  ricochet is 2 ticks, so this fires only while walking (so19/uj: a stacked
  run-in, a ball and a grey on one seat at t85, the cascade, a death).
- **The press that breaks a block.** An unprayed hit at B blocks protection
  until B+5 (`varp6891 > map_clock`), so a press works only from B+5. The
  double-press throttle (every other tick) put the presses on B+4 and B+6,
  and a ball every 5 ticks re-blocked: six blocks in a row, a seat dead with
  94 prayer points (so20/uj).
  - The solver now tracks the block: a protection gone dark without a press
    of its own starts one, and a landing during it (or on its last tick)
    extends it. It presses on the lifting tick, outside the throttle.
  - A press decided on d is read in d's player turn, after d's impacts. It
    covers landings from d+1, so this one is decided ON B+5.
- **The maze as teams run it** (208 Blert mazes; Plank2g; the wiki):
  - The runner holds 2 ticks on row 2. The team steps on behind it and keeps
    2 rows back, ending ticks only on tiles that have glowed. It may run
    through the runner's middle tiles: a two-tile move takes its long axis
    first, the engine's pathing and the planner's.
  - Once the glow reaches the last two rows the team leaves north, running
    through row 14 ("Off on 3": a tile run through is not judged).
  - The arena tornado now spawns every maze (team on row 3 at proc+11..14;
    Blert median 14). It has hit no one.
  - Maze length median 26 against Blert's 30. The gap is human reaction:
    Blert's first glow is at proc+6..9, ours at proc+6, the first possible
    tick.
- **Content fixes** (OSRS-Content):
  - The runner lands one tile SOUTH of the path's first tile, off the grid
    (devqhp's trainer: "your character waits 1 tile south"). Blert's first
    glow is on row 0 at proc+6 or later in 208 of 208 mazes; the old landing
    lit it at proc+4. The maze no longer ends before the runner's first step.
  - `::tobsyncroom` records its tick, and the maze's 4-tick check counts its
    phase from it. The check follows the world clock's phase, and scriptrun
    and live reach the room on different world ticks: the first maze ended 3
    ticks apart on seed sa until this.
- **Calibration fixes:**
  - His melee's target is the raider within 1 of him among those hit on t+1.
    The first row alone credited a ricochet victim.
  - The first attack is compared on Blert rooms with no barrage on him before
    it (a sceptre barrage at tick 5 moved it to 8 in 36 of 70 rooms; the
    content models no barrage delay), counted from the recorder's first row
    (7 of the 12 unbarraged "7s" were recorders a tick late).
- **Watch:** P(melee | target adjacent) is about 41% on step-out sweeps (n 94
  on fresh seeds; p 0.07, a pass) against 52% in Blert and 51.7% in the
  standing sweep sg1 (n 3,054). No mechanism found: not a side, a seat, a
  context or the read tick.

### 4.5 Xarpus (`solver_specs/xarpus.md`)

Facts: exhumeds (loc 32743) E_k = E_0 + 8k, twelve, each needing a raider on it
at the ends of E+2..E+9; stand-up U = R+117 (5x5 at (32,33)); spits S_k = U+7+4k
at a random raider (never the last) reading the end of S-1, landing S+3 (S+4
from the outer ring) with a 3x3 splash reading the end of L-1, a permanent
pool (loc 32744), and 1 then 2 chains at the other two raiders' end-of-L-1
tiles landing L+2; screech at hp <= 937, turns every 8 from it to a quadrant
not the last; a hit is judged as it LANDS (melee: the tick after the swing)
against the quadrant he faces then, so a swing on T-1 or T lands on a facing
not yet seen; from the faced quadrant it is retaliated per hitsplat (50..75+).

- **STATE**: origin (feeding SW - (33,34), combat SW - (32,33)); exhumeds {tile,
  E, owner}; landings {tile, read = L-1} keyed (tile, L); pools; the stack's
  tile sequence; Q, turn ticks, the faced quadrant.
- **CONTEXT EXHUMES**: the free raider with the fewest route steps takes a new
  exhumed (ties pid; a raider whose own still needs it stays unless the new one
  is within 2 steps); require-zone on its tile over [E+2, E+9] DAMAGE 12; idle
  raiders pull to three homes chosen before the fight to cover the floor; off
  his 3x3, and off the 5x5 by the end of U.
- **CONTEXT SPIT -- THE STACK**: all three on P_k at the end of S_k - 1, all
  three run two tiles to P_{k+1} on S_k (the decision after seeing S_k - 1);
  P_{k+1}: Chebyshev 2 from P_k, not a pool, not under him, 3..6 from his
  centre, not within 1 of a pending landing at its read tick; every seat
  computes the same sequence from the same view. Constraints: require-zone on
  P_{k+1} over [S_k, S_k+3] DAMAGE; splash zones per pending landing; pools
  forbid DAMAGE (middle tiles charged: over-cautious, accepted); footprint
  LETHAL.
- **CONTEXT SCREECH**: keep the stack; on the decision after seeing T-1 for a
  predicted turn T, no attack order (a walk to my own tile) so no swing falls
  on T+1; on seeing T, if the faced quadrant is the stack's, the stack walks
  into the nearest other quadrant during T+1 and re-presses at T+2; else
  re-press at once. Zone: the faced quadrant over [T+1, T+7] LETHAL.
- **TARGET / ORDER**: him from P2 (blowpipe, range 5 covers the stack's tiles);
  re-press after every move.
- **END**: at his death seq the leader (seat 1) searches the skeleton for the
  Dawnbringer (the relay's; the room test does it too).
- **CHANNELS**: no protect prayer matters (every hit is typeless); Rigour from
  U; ranging potion at +5.
- **PROBES**: (a) the first spit's landing vs S+3 (the spec's Chebyshev
  `distance()` assumption); (b) a pool added on L read by the sweep on L or
  L+1; (c) the screech tick vs the hit that crossed 25%; (d) a walk on T+1
  cancels a swing due on T+1 (the plan avoids needing it: no order is out).
- **PASS**: heal orbs 0 on 14/16; 0 splash, pool, stomp and retaliation hits;
  P2 <= 148 ticks (Blert max, median 108); the Dawnbringer in seat 1's pack.

### 4.5.1 Xarpus v1: the implementation plan (2026-10-09, after Sotetseg)

What carries over from Maiden, Bloat, Nylocas and Sotetseg:
- the room synced before the solve;
- facts keyed on the tick they are first seen;
- every projectile's landing from its server-sent `duration`;
- a press decided on d covers d+1;
- an attack pressed only with the weapon seen worn;
- explicit phases;
- the guides read and every mechanic Blert records calibrated;
- GREEN = no raider dead; judged on 96 seeds;
- scriptrun first, then one live run for an identical tick log.

**The weapon: the tentacle, all three seats** (void melee, Piety). This is
where the plan leaves the Learner guides, which range P2 with the blowpipe
(10Boot, Patyfatycake, Strategies S:256). Every one of them first drains his
Defence with two hammer specs and a godsword (S:841, 10Boot 1229, Patyfatycake
1175). The Learner/Void kit carries no hammer, and his ranged +160 against
Defence 250 leaves a blowpipe at about 15% accuracy. His melee bonuses are 0:
"As Xarpus has no melee defence, it is encouraged to learn how to melee Xarpus"
(S:847), and "All players should melee" (Morytania Only). The tentacle is a
4-tick weapon, so per S:851 it "can melee every cycle", and it lands one
hitsplat a swing, one retaliation risk in P3 (S:858).

**Content fix first:** his records stated no defence bonuses, so ranged read
+0. Normal and Hard now carry the wiki infobox's 0/0/0/0 and +160 ranged
(OSRS-Content tob.npc).

**PHASES:**
- **entry:** the barrier at z27; the leader starts, the members cross.
- **P1, exhumeds** (12, E_k = R+9+8k, needed at the ends of E+2..E+9). Three
  homes chosen before the fight so every arena tile is within a run of 2 ticks
  of one (the trio guides' "triangle", 10Boot 103 and S2L 895; not the wiki's
  centre). On each new exhumed the free raider with the shortest route takes
  it; ties go to the lowest pid. A raider still holding its own exhumed is not
  free. A require-zone holds the taker on the tile over [E+2, E+9]. Idle
  raiders pull home. Everyone is off his 5x5 by the end of U = R+117.
- **P2, the step-back stack** (S:851 "step back for 1 tick when Xarpus
  attacks"), all three on one tile:
  - spit k at S_k = U+7+4k aims at the stack's tile at the end of S_k-1;
  - the stack stands on B_k (2+ from his 5x5) at the end of S_k-1;
  - it stands on A_k (beside him, not a corner, Chebyshev 2+ from B_k) at the
    ends of S_k and S_k+1, and swings on S_k+1 (a walk decided on S_k-1, the
    attack on S_k);
  - it stands on B_{k+1} (Chebyshev 2+ from B_k, not a pool, not a pending
    landing's 3x3 at its read tick) at the ends of S_k+2 and S_k+3.
  - The content then gives: the spit lands on B_k at S_k+3 and its splash
    reads S_k+2 (the stack is 2+ away). The chains aim at B_{k+1} at the end
    of S_k+2 and land S_k+5 = S_{k+1}+1, their splash reading S_{k+1}, when
    the stack is on A_{k+1}, 2+ away. Spit k+1 lands on B_{k+1}, already a
    pool.
  - So: one pool a spit, all on the outer rings; no splash; the tiles beside
    him never pooled (the wiki's "marked tiles", kept for P3); one swing every
    4 ticks.
- **P3, the stare** (Q = the screech, turns T_n = Q+8n, the quadrant never the
  last). Swings only on ticks congruent to Q mod 4: on T_n a swing is free
  (W > turned fails), and the one on T_n+4 goes out from a quadrant he does not
  face. On seeing the turn at T_n, if he faces the stack's quadrant, the stack
  steps across the nearest quadrant boundary on its side of him (one or two
  tiles, beside him, never a pool). "never look in the same corner twice ...
  players should be moving to where he last looked" (S:860); "two whip hits"
  per turn (10Boot 1262, Patyfatycake 1205).
- **done:** his death seq. The leader searches the skeleton for the
  Dawnbringer (the relay's Verzik P1 needs it).

**CHANNELS:** Piety; no protection prayer matters (every hit is typeless).
Eat below 60, but "no supplies should be used in this room" (S:833): the plan
takes no splash, so none should be needed.

**BLERT** (tools/blert_xarpus_cal.py, 150 Normal trio rooms):
- tests: the first exhumed's tick; the exhumed cadence; count 12; lifetime;
  heal 12 and its tick offsets; P2 start after the last exhumed; the first
  spit at P2+7; the spit gap 4; the turn gap 8, the first at Q+8; P3's start
  hp;
- reports: heal orbs a room, P2 and P3 lengths and spits, chained splats a
  spit, the room's length.

**PROBE**, seed 1:
- exhumed rise and close ticks and the heal-orb read;
- U against R+117;
- the first spit's landing against S+3;
- a chain's aim tile and landing;
- the screech tick and his face row on each turn;
- whether a walk on T+1 cancels a swing due then (unneeded if swings keep the
  Q mod 4 phase).

**PASS:** GREEN on 96 seeds, with:
- heal orbs 0 on most seeds;
- 0 splash, pool and stomp hits and 0 retaliations;
- the Dawnbringer in seat 1's pack.

### 4.5.2 Xarpus v1 as built (2026-10-09)

96 of 96 seeds GREEN (sweep xs2): no raider died, the Dawnbringer in seat 1's
pack every time; damage per raider mean 9 (max 18); room mean 367 ticks. Live
and scriptrun tick logs identical on seed sa (0 of 405 room ticks).

**Content fixes** (OSRS-Content):
- **Defence bonuses.** His Normal and Hard records stated none, so his
  ranged read +0. They now carry the infobox's 0/0/0/0 and +160 ranged.
- **A crashing sound op.** `sound_synth` in his npc timer aborted the spawn
  between its `loc_add` and its register writes: an exhumed a tick, forever.
  Every npc-side sound is now `~sound_area`.
- **Two exhumeds on one tile.** A rise could land on an open exhumed's tile;
  the older one's close then deleted the newer loc, which healed him unseen
  (6 of 96 seeds). The tile is now rerolled.

**Calibration** (`tools/blert_xarpus_cal.py`): 9 of 11 match, against 150
Blert rooms.
- **First exhumed:** room tick 9 against Blert's 8 in 71% (9-11 in the rest).
  The content's 9 was a guess ("the middle of the band").
- **Stand-up:** 9 ticks after the last close, against Blert's 8 in 15%.
  Both are open: no mechanism found for Blert's spread.
- **Reported, not tested** (the kit's tentacle against real gear; the stack
  takes no chains): P2 150 ticks against 108; P3 70 against 50; 0 chained
  splats a spit against about 0.35.

**Lane parity:** the exit is one op on the gate's copy (the server walks the
leader to it). Waiting to see the near-side tile pressed a tick apart on the
two lanes. Scriptrun's `locs()` now names each copy (slot + 1), and
`world_op` honours it as the client does.

### 4.6 Verzik

`raid_solve_verzik_p1/p2/p3.lua` as they are, in the same kit. Relay deltas,
each a small change made and swept on its own: P1's Dawnbringer comes from the
Xarpus skeleton (held by seat 1, which P1's custody already starts with);
P2's "a poisonous hit bursts the Athanatos" is met by the blowpipe's venom
(a ranged switch on the east raider at the Athanatos) instead of the
serpentine helm. Note: the working tree currently carries another session's
uncommitted Verzik crab calibration (`tob_verzik.rs2`, `tob.constant`); P2 fails
the relay smoke against it (12-18 slams a raider, 2 deaths). Verzik work waits
for that session to land.

## 4.7 Calibration against Blert (Maiden and her crabs; the Nylocas room)

Owner, 2026-10-09: "Using blert's data, statistically analyze the behavior of
maiden and the nylocas and ensure that the behavior matches statistically."
A solver is only as right as the npc it plays against, so each room's content
is held to Blert's Normal trio rooms BEFORE its solver is judged. Method
(lessons 28, 48-54; memory: per-entity per-tick timelines, never medians):

1. **Data**: 30 Normal (mode 11) trio (scale 3) completed rooms' event streams
   per stage (Maiden 10, Nylocas 12) from blert.io, one request per 3 s,
   cached under `build/blert/<room>/<uuid>.json` (+ `.meta`), as Verzik's.
2. **Ours**: the same events from our tick logs: the 16 scriptrun seeds of the
   room test.
3. **One timeline per entity**, printed for both sides and set side by side:
   - Maiden: attack ticks from the start (first attack, cadence, the blood
     throw's share and cooldown, attacks per room), the storm's target against
     every raider's distance to her centre at T-1;
   - her crabs: per wave the spawn points used (and the scuffed shift), per
     crab its first step, every step tick, its path, its arrival/leak tick, a
     freeze's start and end (still 20+ ticks), death; the leak's heal;
   - her blood spawns: spawns per throw, every step (tick, direction, distance
     to the nearest raider -- do they walk at raiders?), the trail's lifetime
     per tile (Blert's trail runs);
   - Nylocas: wave spawn ticks against the cycle and the cap, each nylo's lane
     walk, first swing, style flips, detonation tick, split spawns; the boss's
     landing, switch ticks, attacks per form, targets.
4. **Rules from the exceptions**: every disagreement is either a content bug
   (fixed in the content with a selftest, citing Blert) or a solver choice
   (written down, as lesson 54). A room's solver work resumes only on
   calibrated content.

### 4.7.1 Maiden's crab waves, measured (2026-10-09)

200 Blert rooms (600 waves, 3,600 crabs; 30 was too few: 87 waves showed 70
distinct spawn patterns) against `tob_maiden_probe` (4 seeds: every seat melees
her, no crab is touched, every crab walks to its leak) and `tob_maiden`
(4 seeds: frozen crabs). Blert's crab path is cut the tick before a barrage's
freeze takes hold, on the target AND its 3x3 (the freeze holds from cast + 1
at every distance: 1,239 of 1,241 walking crabs).

| measure | Blert | ours |
|---|---|---|
| wave spawn tick vs the 70/50/30 crossing | same tick, 587 of 600 | same tick (her form change) |
| crabs per wave, scuffed | 6 of 10 uniform; 33/600 scuffed, never mixed | 6 of 10; 3% per spawn event |
| unfrozen path, every point | modal tile per tick | identical to the leak tile |
| untouched leak (heal tick - spawn) | N1/S1 7, N2/S2 10, N3/S3 14, N4/S4 18 | the same, the same tiles |
| heal of an untouched leak | 150 (2 x 75) | 150 |
| barrage freeze, ticks standing | plain 32 (125 of 127), sceptre 35 (645 of 645) | was 31, now 32 |
| thaw step -> heal, per frozen tile | 9 tiles | identical on all shared tiles |
| absorbed crab: death animation / freed, after the heal | gone at +2 (killed: +3 after 0 hp) | was anim +2 / freed +4; now +0 / +2 (96 of 96; killed +1 / +3) |

- **Blert's leak event is the ARRIVAL**; her hitpoints rise a tick later (451
  of 670). Ours logs the heal: compare heal ticks (arrival + 1 both sides).
- **The freeze was one tick short engine-wide**: `advance_npcs` melted
  `frozen_ticks` at the top of an npc's turn, before the step it gates, so
  `npc_freeze(32)` stood 31. The melt is now a pass at the end of the npc
  phase (torirs_server_world.c), so `npc_freeze(n)` is n ticks standing.
- **An absorbed crab despawned two ticks late, with a hitsplat.** The absorb
  ended in `npc_damage` -> the engine's queued death, whose `npc_arrivedelay`
  waits a tick because the crab stepped onto the leak tile the tick before:
  death animation heal+2, freed heal+4. The reference's absorb is
  `setHitpoints(0)` straight into `sendDeath` (no hitsplat, no queued stage):
  Blert sees it gone at heal+2 (671 of 706). New engine op `npc_die`
  (`ToriRSServer_CombatNpcDie`): hitpoints 0, the death sound and animation
  this tick, then the same corpse wait, `[ai_queue3]` and reap as a kill; the
  absorb calls it. Kills are unchanged.
- Tools: `tools/blert_fetch_tob_rooms.py` (pages back with startTime=lt),
  `tools/blert_maiden_crab_cal.py` (this table), `tools/blert_maiden_roles.py` (freezer / DPS
  per point and pattern, for 4.1's handlers).

## 5. Tests

- `test/raids/_solve_tob_<room>.lua`, on the `_solve_verzik_p1.lua` shape: the
  void kit with the unlocks, `t.raid.enter("tob", room, {mode = "normal"})`,
  the ready barrier, `::synctimers`, `t.raid.<room>_solve`, the leader's
  measures from the tick log: the room's PROBE rows and one `<room>.measure`
  row with the PASS criteria.
- `test/raids/_solve_tob_relay.lua`: section 6.
- Sweeps: `rsweep.sh` (scratchpad), one seed, then 16.

## 6. The relay (lobby to lobby)

`tob_relay.lua`, on the generic drive verbs (`t.party.form / apply
/ accept / ready / follow_in`, `t.player.click_loc`, `t.world.loc_near`):

1. **Lobby**: the trio at Ver Sinhaza in the kit; the leader forms a Normal
   party at the notice board; the members apply and are accepted; the door's
   ready check; everyone follows in.
2. **Each room**: barrier `pre`, `t.raid.<room>_solve` on every seat (it starts
   the room), barrier `post`.
3. **Between rooms**: EVERY seat walks out on its own: the cleared barrier is a
   gate, the passage (`tob_dungeon_walkway_exit_clickbox`, Xarpus'
   `tob_dungeon_xarpus_arena_door_exit`) takes the raider who walks into it, and
   only that raider, into the next room (the first one builds it, the rest
   follow, `^tob_var_next_handle`; the last out frees the old room). In the next
   room every seat walks to the room's door before the ready barrier. Rules and
   sources: ROOM_TRANSITIONS.md.
4. **Supply chests** after Bloat and after Sotetseg (`tob_midway_chest_closed`
   -> `tob_midway_stores`, a points store; `varbit_tob_midwaychest_points`):
   each seat buys restores first, then food, for the rooms ahead.
5. **Dawnbringer**: after Xarpus, seat 1 searches the skeleton.
6. **Verzik**, then the trapdoor (`tob_dungeon_verzik_throne_door_opened`), the
   reward chest opened by every seat.
7. **Exit**: the reward room's exit back to the ToB lobby; the test ends with
   every seat in Ver Sinhaza.

## 7. The order of work

1. B1 (Maiden's wave latch) and B3 (the freeze roll) at their source, each
   with a selftest; G6 (the spell cast on scriptrun, client semantics); B2
   (member crossing) and the base's reach-as-gradient rule.
2. All five room solvers and tests written from section 4 (no runs).
3. Room by room in raid order: ONE probe seed, read everything, one batch of
   fixes, one seed, 16 seeds.
4. Verzik deltas (after the other session lands its content).
5. The relay; 16 relay seeds.
6. One live relay seed against scriptrun (`tlcmp.py`).
7. What each room taught, appended to `solver_lessons.md`.

## 8. The lessons, and where each is applied

| lessons | rule | applied |
|---|---|---|
| 1 | spec from the content first | `solver_specs/*.md`, each fact cited |
| 2, 19 | the tick mapping; read ticks per queue and pid | every window in section 4; Sotetseg's ricochet and death-ball pid rule; Xarpus' L-1 reads |
| 3, 26, 31 | wake on `server_tick`; the server's tick; server tiles | base loop and measure |
| 4 | a guessed clock only keeps raiders safe | every CLOCK anchors on the first animation/projectile |
| 5, 6 | count from what everyone sees; one rule, one view | Maiden crab seats, Nylocas targets, Xarpus exhumeds and the stack, the death-ball stack |
| 7 | paths in steps, not tiles | the planner and `api_drive.route` only |
| 8, 13, 18, 21, 47 | a press moves you; an order swings from where it stands; offer "walk then attack"; a refused press stands still; an order follows a moving npc | base ORDER; reach at the predicted next tile; walk orders inside every hold |
| 9, 24 | horizon search, one planner, many contexts | `api_drive.plan` per context |
| 10, 11, 32 | IO at tick boundaries; budget headroom; a tab settles in its call | base emit, `TORIRS_SCRIPTRUN_STEP_BUDGET=200000`, pre-fight searches (Bloat's lap) |
| 12, 17 | many seeds; the tick log, not the bot; compare to Blert room by room | PASS rows from the log; 16 seeds; Blert bars per room |
| 14, 15 | zero damage is not a finish; heal windows | Maiden pools heal her; Nylocas wrong-style heals; Xarpus orbs heal |
| 16 | check the kit after every phase change | the switch sets re-checked every tick (Maiden, Nylocas boss, Sotetseg, Xarpus) |
| 20 | key on what is distinct | pools (tile, B), shadows (tile, first sight), landings (tile, L), nylos (slot, birth) |
| 22 | act on the predicted slot | Nylocas switch ticks, Xarpus turn ticks, Bloat's rise |
| 23 | make the hazard impossible for everyone | Sotetseg: nobody within 1 at a slot, so no melee |
| 25 | read the assignment, not the comment | the specs cite the code lines, not the comments |
| 27 | a standing mode is a frozen npc | Bloat's lap learned from his real walk |
| 28, 49 | measure the npc the way Blert does | PROBE rows; Maiden crab leak ticks, Bloat's lap |
| 29 | a trip is priced by its return | Bloat's last swing vs the stomp; Xarpus exhumed hand-offs |
| 30-46 | lane identity | nothing here may differ by lane: server tiles, server tick, named copies in `world_op`, no side channels |
| 48-54 | the crab calibration | Verzik only; its content is another session's |

## 9. What seed 1 showed (Maiden, run before this plan; recorded, not chased)

- B1 above: her 70% wave every tick, 3014 crabs.
- The leader started the room (t74) and took no damage; Protect from Magic held.
- The members crossed (they stood at x48, inside) but `click_loc` timed out
  waiting for a walk the teleport made: B2.
- With a crab target out of reach, every tile had the same flat reach cost,
  the plan stood and no order went out for 300 ticks: the gradient rule in 1.1.

## 10. Rulings made, and rulings for the owner

- **Sotetseg's maze shortcut**: nothing in the content stops the runner stepping
  south off the realm grid when its stun ends, which ends the maze unrun. The
  solver does NOT use it; it is a content gap (OSRS needs the portal), for the
  owner.
- **Sotetseg's run skipping**: the content checks end-of-tick tiles only; the
  wiki forbids skipping. The planner charges middles, so the solver obeys the
  wiki either way.
- **Prayer unlocks**: the kit sets them; the content does not check them. Add
  the gates (`[proc,prayer_checks]`)? Owner's call.
- **Maiden's freeze roll** (B3): the wiki's accuracy-roll rule (Void and Augury
  count) over the content's bonus-only curve -- the wiki outranks; to be fixed in
  the content with a selftest.
- **Nylocas wave 30 south**: our table spawns melee where the game spawns magic;
  the solver reads the npc id.
- **Maiden's crab walk target**: the content's SE tile; leak ticks are a probe.

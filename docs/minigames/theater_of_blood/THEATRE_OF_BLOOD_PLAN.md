# Theatre of Blood — full implementation plan

> **Layout note (2026-12-15).** Parts of this page predate the current content layout: every
> record is now authored whole in one home under `scripts/<area or feature>/<rev>/`,
> named by `pack/<world>/<type>.packsources` (docs/PACK_REVCONFIG.md, "The content layout as it is").
> Where it names a `configs/<rev>/all.<type>` export, a `*.generated.<type>` layer or a tracked
> `_unpack`, read the record in its home; a server-only param is a `server_param=` line.
>
> **2026-12-17:** the per-npc ledgers this page names (`npc_stats/`, `npc_combat/`,
> `npc_movement/`: the `.stats`, `.combat` and `.move` files) were deleted; an npc's
> stats, anims, sounds and movement are its record's block (the file
> `pack/<world>/npc.packsources` names). Read a ledger below as that record.

> **Status, 17 August 2026: the raid is implemented end to end, solo.**
> `minigame_tob/` is 4 configs and 14 scripts; the tree compiles (26,325
> scripts) and `::tobrun` reports **OK - 14 checks passed**, proven able to fail.
>
> | Step | State |
> |---|---|
> | 1 stat/combat blocks | generated blocks already existed for the six bosses |
> | 2 `tob.constant` | **done** - every id, tile, tick, threshold, each with a provenance tag or an `[Mn]` |
> | 3 party | **done** - ordered 5-slot list in instance registers, orb order, mode choice, Hard Mode gate, and the notice board that explains orb order and shows the player's record. Invites/ready-check remain "walk in together" |
> | 4 instancing | **done** - one room instance at a time, plus a second for the shadow realm; progression by watchdog |
> | 5 Maiden | **done** - 10-tick clock, 70/50/30 thresholds, uniform random crab subset, leak counter, blood splats (11 ticks), blood spawns and trails |
> | 6 Bloat | **done** - 32-tick down, stomp at +29, rise at +33, walk clock with the unattacked bonus, turn cooldown, per-tick flies, falling hands, half damage while walking |
> | 7 supply chests | **done** - points by performance, carried between the two chests, the eight-item list, and the onion for a player who died in both preceding rooms |
> | 8 Nylocas | **done** - 4-tick cycle over the 120-row table, the measured spawn→pillar assignment, cap stalls, pillars and the wipe condition, 52-tick self-destruct, nulling and reflect |
> | 9-10 Sotetseg | **done** - 5-tick clock; +1-tick melee hitsplat halved by Protect from Melee; the magic ball, its two-style ricochet and the 5-tick protection-prayer disable, all resolved at IMPACT; the death ball on the 10th magic attack, party-scaled and split across the 3x3; and the whole maze - a second instance on plane 3, the lit path, the one-tile overworld mirror, the tornado, rag damage to nearby players, the 4-tick despawn cycle that makes "off on 3" work, and Defence restored to full after each one. **Near-Reality parity pass (19 Aug 2026, §9.7)**: target selection is a roll rather than player-slot order for both the auto and the death ball, the melee is rolled inside melee range, the ricochet excludes the victim rather than the victim's tile and picks its two recipients at random, the maze thresholds measure the scaled pool, the room pushes a boss health bar (the disabled style while the maze runs), the tornado deals 35-45, and the shadow realm's chip has its graphic |
> | 11 Xarpus | **done** - all three phases. P1 is the recovery phase proper: he wakes into `tob_xarpus_feeding` at 75% health, exhumed rise on the spawn cadence as ground objects, each fires heal orbs until it closes or somebody stands on it, and the fraction that got through permanently scales P2's poison and P3's retaliation. P2 spits on orb order at +7 then every 4, the splat is a permanent 3x3 that chains to the next player (or the next two), and standing underneath him interrupts it. P3 screeches at 25% (22.5% Entry), turns every 8 ticks and never twice to the same quadrant, and retaliates 50-75 **per hitsplat** against a hit thrown from the quadrant he faces. Hard mode poisons the outer two rings on entry, drops his Defence to 200 and faces the last quadrant it was hit from; death drops the Dawnbringer by the exit |
> | 12 Verzik | **done** - 14/4/7->5, reds at 35%, the four-special rotation, webs, yellows, tornadoes, the P1 shield cap with the Dawnbringer exemption |
> | 13 vault and drops | **done** - unique roll by mode, weighted table, three common rolls |
> | 14 performance board | **done** - deaths, challenge time and overall time, kept apart because the records use one and the Hard Mode reward threshold uses the other |
> | 15 Combat Achievements | **done** - tasks 237-260 through the tree's own `~ca_task_complete`, with real ids taken from each task's wiki page. The six `Perfect` flags are cleared by damage rather than set by its absence, so an unimplemented mechanic cannot award a task |
> | 16 Entry/Hard deltas | **threaded** - mode reaches every room; several deltas live, not all |
> | 17 `::tobrun` | **done** - 19 checks, wired into `ToriRSServer --selftest` |
>
> **18 August 2026, Sotetseg:** the room was a fight with a generator bolted to
> the side of it - the maze rolled its seeds and then nothing read them. The
> whole of §9.3 is live now, and four things fell out of building it:
>
> 1. **M25 is closed and it needed no measurement.** Neither maze is ever built
>    by the server: both squares already ship their grid as ground decorations,
>    and counting them answers the question outright. `m51_67` holds exactly
>    **210** `tob_sotetseg_darktile` at x 9..22, z 22..36 plane 0; `m52_67` holds
>    exactly 210 of the same at x 26..39, z 23..37 **plane 3**. 210 is 14 x 15, to
>    the tile. So the underworld origin is local (26, 23) - blert's figure - and
>    tob-qol's (42, 31) corresponds to nothing in that square. The maze is
>    therefore **lit, never placed**: a path tile is a `loc_change` to
>    `tob_sotetseg_lighttile`, whose own `anim=tob_sotetseg_tile_glow` is the red
>    glow the team follows.
> 2. **Both origins are the south-west corner, so the maze runs south to north**
>    - and the community trainer draws its grid the other way up. Its `y = 14` is
>    the START row. The generator that was here counted rows from the trainer's
>    top, which put `seed[0]`'s "never the far-west column" rule on the PORTAL end
>    and seed 7 on the row the runner starts on. Still a contiguous maze, still
>    plausible on screen, and wrong.
> 3. **`%tob_handle` does not change during the maze.** The realm is a second
>    reservation whose handle rides on the player (`%tob_sote_under`); the arena
>    goes on being the instance every register, the watchdog and the teardown
>    address. Swapping the handle instead - which is what was here - meant the
>    runner's own room state, clocks and progression all silently addressed a
>    map with nothing in it.
> 4. **The despawn cycle belongs to the NPC, not to the players.** A tick runs
>    client input -> NPC turns -> player turns, so only in the NPC phase is every
>    player's position already settled. "Off on 3" is exactly that frame: step off
>    during tick 3's player phase and the cycle-0 check on tick 4 finds the grid
>    empty. Driven from the players instead, whether the maze despawned would
>    depend on which raider's queue ran first.
>
> One engine opcode landed with it: **`name`** (SS_OP_NAME), declared since the
> port and never implemented. The death ball's message is *"[name] has discovered
> a large ball of energy coming their way..."* and it is composed on the sender's
> side inside a hunt loop, so there is no other way to write it.
>
> Two deltas are disclosed rather than faked. Hard Mode sends **all but one**
> player into the realm, but "the maze divided among them" is not modelled - one
> realm holds one path, so every runner walks the same one. And three numbers no
> source states are tagged in `tob.constant` as **M44** (the ball's party
> scaling), **M45** (the tornado's damage) and **M46** (how far a wrong tile
> reaches).

> **19 August 2026, Nylocas:** **M7 is closed** — the last open number in the room.
> Damage to a support is **a max hit of 2 rolled `0..2`, mean 1.0, the same for a big**,
> measured at 0.90 per bite over 14 observed collapses in 145 recorded rooms (§8.4). It was
> reachable from the blert stream all along by measuring the *chewers* and the tick a support
> stopped being chewed, rather than the support — which no recorder tracks. `~tob_nylo_chew`
> was rolling `add(1, random(max))`, i.e. 1..2 and mean 1.5, 46 % hot; it now rolls
> `random(add(max, 1))`. In the harness's no-kill solo all four supports used to fall by tick
> 440 and the room wiped before Vasilias could land — `ToriRSServer --selftest` went 15 → 12
> failures on the one-line change.
>
> **17 August 2026, Nylocas:** M24 is closed. The spawn→pillar assignment is
> measured over 199 recorded raids and now ships as a `pillar` column in
> `tob_nylo_spawn` (§8.4.1). Three further defects fell out of the same
> measurement and are fixed: the four supports were anchored on the Wiki's map
> pins rather than their south-west corners, which put every one of them two
> tiles inside the room; `~tob_nylo_lane_coord` had each lane's two slots the
> wrong way round; and wave 30's second south spawn was melee, which is C9.
>
> **17 August 2026, three defects found from a "Maiden is walking" report:**
>
> 1. **Every ToB boss chased.** Nothing stated `moverestrict`, so each one
>    arrived from `combat_stats.generated.npc` with `huntmode=aggressive` and
>    walked. Pinned in the new `configs/tob.npc` overlay (§8.7), decided by the
>    cache's own tell - an npc whose `walkanim` is its `readyanim` has no walk.
> 2. **The wrong hitsplat.** `p_overhit(uid, amount, HITSPLAT, lethal)` was
>    called with `0` as the splat, and hitsplat 0 is `hitsplat_purple_star`, so
>    every Maiden blackstorm drew a purple star. Four `damage()` calls had the
>    same shape with the arguments transposed - splat and amount swapped - which
>    also meant they dealt **zero damage**: the nylocas wrong-style reflect,
>    both Sotetseg maze penalties and the Verzik P3 tornado.
> 3. **A generated-config landmine.** `tools/gen_npc_stats.py` skips any npc
>    that has an authored block anywhere, a rule written when the loader was
>    first-match-wins. It now merges overlays, so that skip *deletes* the stats
>    of any npc someone overlays. 55 npcs were already in that state - the four
>    God Wars avatars, the Troll Stronghold bosses - one `--write` from losing
>    `hitpoints=`. The tool now refuses to drop a block it already emits.
>
> Known-approximate, each tagged in the file that owns it: which pillar a SPLIT
> attacks (M37 - rolled flat and latched), Bloat's near-side line
> of sight and fly spread (M33),
> Sotetseg's projectile split (M34), Verzik's melee-chance predicate (M28) and
> hard-NPC webs (M35), the yellow-pool occupancy test (M36), and true over-hit
> damage (M32).
>
> What is in the tree:
>
> | | |
> |---|---|
> | `minigame_tob/osrs243/tob.constant` | the whole raid's numbers — every id, tile, tick and threshold from this plan and `ENCOUNTER_TIMING.md`, each carrying a **provenance tag** (`[cache]` `[wiki]` `[blert]` `[tmt]` `[qol]` `[oosrs]` `[tool]`) or an `[Mn]` marking it as a disclosed approximation. It supersedes the solo-Maiden stub that was here, keeping its three coords. |
> | `configs/tob_nylo.dbtable` / `.dbrow` | the Nylocas schedule as data: 31 wave rows and **120 spawn rows**, first written from the blert dataset by `tools/gen_tob_nylo_waves.py` (deleted 2026-12-17); kept by hand now. |
> | `scripts/tob_selftest.rs2` | `::tobrun`, wired into `ToriRSServer --selftest`. Checks over the wave schedule, the spawn census, the pillar column and support geometry, the tick arithmetic and the Maiden formulas. |
> | `scripts/tob_maiden.rs2` | the Maiden's pure arithmetic and the twenty crab tiles, split out so `::tobrun` can verify them without an instance. |
| `scripts/tob_timing.rs2` | **the tick model, executable.** Bloat's stomp/rise offsets, Xarpus's spit and stare cadences, Verzik's three attack speeds and her special rotation, the Nylocas cycle and cap — each a pure function of (phase, tick) so it can be checked before the rooms that will use it exist. |

**The selftest is proven able to fail.** Changing one natural stall in
`tob_nylo.dbrow` from 16 to 8 was caught by two independent checks —
`stall total 224 wanted 232` and `last wave lands on 228 wanted 236` — and the
file was restored. A test that passes on wrong data would be worse than none,
and this one demonstrably does not.

It also earned its keep on its first run: the spawn census reported
`big count 0 wanted 43` and uncovered a tree-wide engine defect in how `boolean`
dbrow columns parse (§14.1).
>
> Two coordinate self-checks fell out and both hold: the Nylocas lane tiles
> reproduce tob-qol's `NYLOCAS_VALID_SPAWNS` scene points exactly, and the
> Sotetseg maze origin reproduces its `xOffset/yOffset_overworld` exactly.
>
> **Not started:** the party system, instancing, and every room's live fight
> (steps 3–16). Those are gated on the engine gaps in §14, which are real.
>
> ---
>
> **Original status, before implementation began: not started.** The
> rev-239 cache already ships every npc, animation, sound, graphic, loc, interface
> and varbit the raid needs (§3) and this tree already carries generated combat and
> stat blocks for the six bosses (§4), so the work is content and server logic, not
> assets.
>
> This document is the specification. It is written to the same contract as
> [`zulrah.md`](../../archive/2026-08/bosses/zulrah.md): the Wiki is authoritative for
> player-visible behaviour, the cache is authoritative for ids, and **where no
> source settles a number this plan states a `[MEASURE]` task rather than inventing
> one.** Every measurement task is listed in §16 and every source disagreement in
> §15. Do not encode a guess without tagging it in `tob.constant`.

The implementation target is current OSRS behaviour as of **17 August 2026**.
All sources are downloaded into [`sources/`](sources/) and indexed by
[`sources/README.md`](sources/README.md), with each Wiki page pinned to a revision
id so a later edit upstream cannot silently move the acceptance target.

> ### Read these three together
>
> | Document | What it holds |
> |---|---|
> | **this file** | the specification: scope, ids, stats, systems, steps, tests |
> | [`ENCOUNTER_TIMING.md`](ENCOUNTER_TIMING.md) | **the tick pipelines and exact spawn tiles.** An attack is four events — *scan → fire → flight → impact* — on up to four different ticks. That document is where the gap between them is defined, per boss and per minion. **Read it before writing a single attack handler.** |
> | [`nylocas_waves.md`](nylocas_waves.md) | all 31 Nylocas waves: lane, slot, size, aggro flag, flicker chain, natural stall |
> | [`COMMUNITY_SOURCES.md`](COMMUNITY_SOURCES.md) | who the high-level ToB community is, what each group publishes, and which numbers here came from whom |
>
> Where this file and `ENCOUNTER_TIMING.md` disagree, **`ENCOUNTER_TIMING.md` wins** —
> it was written second, against the plugin source, and §8 of it lists every
> correction it makes to this file.

---

## Contents

1. [Definition of done](#1-definition-of-done)
2. [How the tick data in this plan was obtained](#2-how-the-tick-data-in-this-plan-was-obtained)
3. [What the rev-239 cache already ships](#3-what-the-rev-239-cache-already-ships)
4. [What this tree already has](#4-what-this-tree-already-has)
5. [Raid-wide systems](#5-raid-wide-systems)
6. [Room 1 — The Maiden of Sugadinti](#6-room-1--the-maiden-of-sugadinti)
7. [Room 2 — The Pestilent Bloat](#7-room-2--the-pestilent-bloat)
8. [Room 3 — The Nylocas](#8-room-3--the-nylocas)
9. [Room 4 — Sotetseg](#9-room-4--sotetseg)
10. [Room 5 — Xarpus](#10-room-5--xarpus)
11. [Room 6 — Verzik Vitur](#11-room-6--verzik-vitur)
12. [Loot room, rewards and drop tables](#12-loot-room-rewards-and-drop-tables)
13. [Combat Achievements](#13-combat-achievements)
14. [Engine gaps](#14-engine-gaps)
15. [Source conflicts register](#15-source-conflicts-register)
16. [Measurement tasks](#16-measurement-tasks)
17. [Implementation steps](#17-implementation-steps)
18. [Constants](#18-constants)
19. [Test matrix](#19-test-matrix)

---

## 1. Definition of done

A Theatre of Blood implementation is complete only when all of these are true.

1. A player who has completed **Priest in Peril** can reach Ver Sinhaza, use the
   party board, form or join a party of 1–5, pick a mode, and enter the raid.
2. The raid is **instanced per party** across seven map squares (§5.2), and every
   exit path — completion, wipe, logout, disconnect, escape crystal — restores
   state once and frees the instance once.
3. All six encounters run their real mechanics on their real tick clocks, matching
   the per-room play-by-play in §6–§11 tick for tick.
4. Boss hitpoints scale to party size: 100% at 5, 87.5% at 4, 75% at 3 and below
   (§5.3), using the per-npc tables in §18.
5. All three modes exist — Entry, Normal, Hard — and each uses its own npc id set
   (§3.1), its own hitpoints, and its own mechanic deltas (§6.6, §7.6, §8.7,
   §9.6, §10.6, §11.7).
6. The barrier model works: each room's fight begins when the **first** player
   crosses the barrier, and players outside it are not counted for scaling or for
   mechanics that key off "players present".
7. Deaths are dangerous: dying inside the theatre strips Hardcore status, drops
   the player outside the fight area as a spectator, and routes their items to the
   reclamation chest. A full team wipe ends the raid (except in Entry Mode).
8. The two supply chests after Bloat and Sotetseg award points by individual
   performance, sell the eight-item list, carry points forward, and degrade to an
   onion for a player who died in both preceding rooms.
9. Verzik's death opens the vault, spawns one chest per player, rolls the reward
   table, and shows the performance/MVP board.
10. Every Combat Achievement bound to the raid fires, including the six
    `Perfect …` tasks whose definitions are quoted in §13.
11. The automated selftest matrix in §19 passes and is provably able to fail.

Explicitly **out of scope** for this plan, and owned elsewhere:

- The quest **A Night at the Theatre** and its cutscene versions of these bosses
  (`myq4_*` npcs, `tobquest*` varbits) — a separate plan.
- **The Blood Moon Rises** and the post-quest re-skin of Ver Sinhaza.
- The **scythe of vitur** charge system and **Sanguinesti staff** healing, which
  belong with the item-charge work already in `skill_combat/osrs243/player/gear/`.
- **Spectating** (`Abigaila`, the ledges, the war table) — worth its own pass once
  the raid runs.

---

## 2. How the tick data in this plan was obtained

Tick-level behaviour is not on the Wiki in any complete form, so it was
crowdsourced from four independent classes of source and cross-checked:

1. **The rev-239 cache itself.** Jagex ships an `attackrate` param on most ToB
   npcs — that is the attack speed in ticks, straight from the game data, and it
   is the strongest evidence available for the four npcs that carry it (§3.5).
2. **Tick-accurate recorder code.** [blert-io/plugin](https://github.com/blert-io/plugin)
   parses live raids into a tick-indexed event stream; every constant in its
   trackers is a number the recorder must get right or the parse desynchronises.
   This supplied the Verzik attack clock, the Bloat down cycle, the Nylocas wave
   cycle and stall table, the Xarpus turn cadence, the Sotetseg attack speed, the
   room world-areas and the Maiden crab tiles.
3. **Independent plugin implementations.** The much older
   [OpenOSRS `theatre` plugin](https://github.com/JourneyDeprecated/OpenOSRS)
   was used purely as a second opinion: it agrees with blert on the wave table and
   the stall sequence, which is the strongest single corroboration in this
   document, and it supplies the Xarpus exhumed counts by party size.
   [tob-qol](https://github.com/damencs/tob-qol) and
   [TobUtilities](https://github.com/NCG-RS/TobUtilities) supplied room scenery ids.
4. **Player-authored tick guides.** The Wiki's
   [Guide:Advanced Theatre of Blood](https://oldschool.runescape.wiki/w/Guide:Advanced_Theatre_of_Blood?oldid=15222073)
   and four YouTube guide transcripts (`sources/transcripts/`) explain *why* the
   cadences matter — Xarpus's `22121`, the Sotetseg maze's 4-tick despawn check,
   the Verzik P2 "scythe walk". These were used to sanity-check, never as the
   primary citation for a number.

Where a source is machine-transcribed audio it is treated as the weakest evidence
and is never the sole citation for a constant.

---

## 3. What the rev-239 cache already ships

Everything below was extracted from `OSRS-Content/osrs-content/` and is dumped
in full under [`sources/`](sources/). **Never hardcode these ids in C** — they go
in `tob.constant` and the `.npc`/`.loc` packs, per the tree's id-authority rule.

Regenerate any table with, e.g.:

```sh
cd OSRS-Content/osrs-content
grep -inE '=(tob_|verzik|nylocas_boss|maiden_)' configs/osrs243/all.npc.compack
```

### 3.1 NPCs — 275 records, three modes each

Ids are `normal` / `entry ("story")` / `hard`. Full records with stats, sizes and
params are in `sources/cache_npc_*.txt`.

| Role | Symbol (normal) | Normal | Entry | Hard |
|---|---|---:|---:|---:|
| Maiden 100% | `tob_maiden_100` | 8360 | 10814 | 10822 |
| Maiden 70% / 50% / 30% | `tob_maiden_70/50/30` | 8361/8362/8363 | 10815–10817 | 10823–10825 |
| Maiden dying A / B | `tob_maiden_dying_a/b` | 8364/8365 | 10818/10819 | 10826/10827 |
| Nylocas Matomenos (crab) | `maiden_elemental` | 8366 | 10820 | 10828 |
| Blood spawn | `maiden_blood_slug` | 8367 | 10821 | 10829 |
| Pestilent Bloat | `tob_bloat` | 8359 | 10812 | 10813 |
| Nylo small mel/rng/mag (pillar-bound) | `tob_nylocas_incoming_*` | 8342/8343/8344 | 10774–10776 | 10791–10793 |
| Nylo big mel/rng/mag (pillar-bound) | `tob_nylocas_big_incoming_*` | 8345/8346/8347 | 10777–10779 | 10794–10796 |
| Nylo small mel/rng/mag (**aggro**) | `tob_nylocas_fighting_*` | 8348/8349/8350 | 10780–10782 | 10797–10799 |
| Nylo big mel/rng/mag (**aggro**) | `tob_nylocas_big_fighting_*` | 8351/8352/8353 | 10783–10785 | 10800–10802 |
| Vasilias spawning / mel / mag / rng | `nylocas_boss_*` | 8354/8355/8356/8357 | 10786–10789 | 10807–10810 |
| Nylocas Prinkipas spawning / mel / mag / rng (HM demi-boss) | `nylocas_miniboss_*_hard` | — | — | **10803 / 10804 / 10805 / 10806** |
| Pillar (support) npc | `tob_nylocas_support` | 8358 | 10790 | 10811 |
| Sotetseg idle / combat | `tob_sotetseg_noncombat/combat` | 8387/8388 | 10864/10865 | 10867/10868 |
| Sotetseg tornado | `tob_sotetseg_creeper` | 8389 | 10866 | 10869 |
| Xarpus idle / P1 / P2+ / death | `tob_xarpus_static/feeding/combat`, `xarpus_death` | 8338–8341 | 10766–10769 | 10770–10773 |
| Verzik idle | `verzik_initial` | 8369 | 10830 | 10847 |
| Verzik idle base / quick-start | `verzik_initial_base/_quickstart` | 14795/14796 | — | 14797/14798 |
| Verzik P1 | `verzik_phase1` | 8370 | 10831 | 10848 |
| Verzik P1→P2 transition | `verzik_phase1_to2_transition` | 8371 | 10832 | 10849 |
| Verzik P2 | `verzik_phase2` | 8372 | 10833 | 10850 |
| Verzik P2→P3 transition | `verzik_phase2_to3_transition` | 8373 | 10834 | 10851 |
| Verzik P3 | `verzik_phase3` | 8374 | 10835 | 10852 |
| Verzik death bat | `verzik_death_bat` | 8375 | 10836 | 10853 |
| Verzik web | `verzik_web_npc` | 8376 | 10837 | 10854 |
| Verzik pillar / collapsing / rubble | `verzik_*pillar*`, `verzik_fading_rubble_npc` | 8379/8377/8378 | 10840/10838/10839 | 10857/10855/10856 |
| Verzik throne | `verzik_throne_npc` | 8380 | — | — |
| Verzik combat nylocas mel/rng/mag | `verzik_nylocas_*` | 8381/8382/8383 | 10841–10843 | 10858–10860 |
| Nylocas Athanatos (purple healer) | `tob_verzik_phase2_armourednylocas` | 8384 | 10844 | 10861 |
| Nylocas Matomenos (Verzik reds) | `tob_verzik_phase2_bloodnylocas` | 8385 | 10845 | 10862 |
| Verzik tornado | `tob_verzik_creeper` | 8386 | 10846 | 10863 |

Support cast: `tob_male_orator` 8323, `tob_female_orator` 8324, `tob_stranger`
8325 (+ per-room variants 11162–11168), `tob_door_guard` 8326,
`tob_door_guard_inner` 8327, `tob_citizen_1..4` 8328–8331, `tob_noble_1..4`
8332–8335, `tob_spectator_misthalin` 8368, `verzik_pet` 8337 and the five boss
pets 10870–10874.

### 3.2 Animations — 131 sequences (`sources/cache_seq.txt`)

| Room | Sequences |
|---|---|
| Maiden | `maiden_idle` 8090, `maiden_attack_blood` **8091**, `maiden_attack_special` **8092**, `maiden_death_a/b` 8093/8094, `maiden_spawn` 14399, `tob_blood_spawn_walk/idle/death` 8101–8103, `tob_blood_splat` 8099, `tob_shadow_projectile` 8100 |
| Bloat | `tob_bloat_ready` 8080, `tob_bloat_walk` 8081, `tob_bloat_sleep` **8082** (the "down"), `tob_bloat_flies_large/small` 8083/8084, `tob_bloat_death` 8085, `tob_bloat_chamber_idle` 8086, `tob_bloat_swinging_chain` 8087, `tob_bloat_falling_flesh` 8088, `tob_bloat_stunned_short` 8089 |
| Nylocas | `top_spider_{melee,ranged,magic}_{idle,walk,attack,meleeattack,death,death_detonate}` 7987–8006, `top_spider_melee_spawn` 8075, `_noloop` 9030, `_quiet` variants 14387–14394, `nylocas_pillar_precollapse/collapse` 8073/8074 |
| Sotetseg | `tob_sotetseg_walk` 8136, `_idle` 8137, `_attack_melee` **8138**, `_attack_ranged` **8139**, `_death` 8140, `_wall_float` 8141, `_shadow_portal` 8142, `_tile_glow` 8143, `_shared_projectile` 8144 |
| Xarpus | `tob_xarpus_idle` 8058, `_attack_ranged` **8059**, `_absorb` 8060, `_fly_up` 8061, `_death_a/b` 8062/8063, `_exhumed_start/loop/end` 8064–8066, `_acid_splat_start/loop/end` 8067–8069 |
| Verzik | `verzik_throne_transform_initial` 8053, `verzik_phase1_idle` 8107, `verzik_throne_transform` 8108, `verzik_phase1_attack_magic` **8109**, `_defend` 8110, `_death` 8111, `verzik_phase2_spawn` 8112, `_idle` 8113, `_attack_magic` **8114**, `_lightning_spot` 8115, `_attack_melee` **8116**, `_heal` **8117**, `_death` **8118**, `verzik_phase3_spawn` 8119, `_idle` 8120, `_walk` 8121, `_attack_melee` **8123**, `_attack_magic` **8124**, `_attack_ranged` **8125**, `_attack_powerblast` **8126**, `_attack_webspin` **8127**, `_death_a/b` 8128/8129, `verzik_phase3_attack_summon` 14406, `verzik_pillar_collapse` 8052, `verzik_pillar_fade` 8104 |

The bolded ids are the ones the tick clocks key off; they match the animation
constants in both blert and OpenOSRS exactly, which is a useful confirmation that
the cache in this tree is the same revision the plugins were written against.

### 3.3 Graphics — 64 spotanims (`sources/cache_spotanim.txt`)

Maiden `maiden_shadow_proj` 1577, `maiden_blood_proj` 1578,
`maiden_lingering_blood` **1579** (+ `_sw/_nw/_ne` 3982–3984).
Bloat `tob_bloat_flies_large/small` 1568/1569, `tob_bloat_falling_flesh1..4`
**1570–1573**, `tob_bloat_stunned` 1575, `tob_bloat_blood_splat` **1576**.
Nylocas `tob_nylocas_shielded` 1558, ranged projectiles 1559–1561, deaths
1562–1567. Sotetseg `tob_sotetseg_zap` 1603, `_sharedattack` **1604** (the death
ball), `_sharedattack_impact` 1605, `_maging` **1606**, `_ranging` **1607**,
`_drain` 1608. Xarpus exhumed end 1549, `tob_xarpus_exhumed_energyorb` **1550**,
acid-pool ends 1551–1554, `tob_xarpus_acidspit` **1555**, `_acidsplash` 1556,
`_guano` 1557. Verzik P1 projectile/impact 1580–1582, P2 ranged **1583**, impact
1584, lightning **1585**, armoured-tank projectile **1586**, blood/poison globule
1587/1588, spawning 1589, poison aura 1590, blood projectile **1591**, blood
impact 1592, P3 ranged **1593**, P3 magic **1594**, power-blast safe zone
**1595** (+ `_quick` 3028), projanim down 1596, protection 1597, acid bomb
**1598**, impacts 1599/1600, P3 web projectile 1601, creeper spot **1602**.

### 3.4 Sounds — 113 effects (`sources/cache_sounds.txt`)

Every attack, death, footstep and ambience has a named id: e.g. Maiden
`tob_maiden_shadow_attack` 3293 (+ part 2 3234), `tob_maiden_blood_attack` 3981
(+ part 2 4002), `tob_maiden_blood_impact` 3547, `tob_maiden_hit` 3999, death
3942/3955/3958. Bloat `tob_bloat_shout` 3545, `tob_bloat_flies_attack_1..6`
3544/3945/3954/3951/3983, `tob_bloat_footstep_1/2` 3931/3998,
`tob_bloat_foot_unstick` 3935, `tob_bloat_snore` 3976, `tob_bloat_hit` 3971,
`tob_bloat_death` 3965, `tob_bloat_jar_bgsound_loop` 3288.
Sotetseg `_attack_ranged` 3539, `_attack_melee_4` 3540, `_teleport_shadowrealm`
3963, `_red_spiral_hum` 4001, `_redspiral_grid_playercollision` 3233,
`_player_tile_explosion_impact(_2)` 3985/3970, `_large_fireball_player_hit` 3947,
`_death` 3286. Xarpus `_exhumes_open/close` 3230/3995, `_exhume_health_shots`
3231, `_swollowing_health` 3956, `_player_acid_burn` 3944, `_acid_floor_hit`
4005, `_damaged_screech` 4007, `_death_screech` 3549. Verzik human/spider/vampire
attack, defend, death and footstep sets across 3933–4010. Room transition card
`tob_transition_card` 3952; pillar `tob_pillar_hit` 3291, `tob_pillar_collapse` 3969.

**Do not invent sound ids.** Most of these are carried *in band* on the sequence
(the generated `.combat` files in §4 already note this: e.g. `maiden_death_a`
carries synths 3942, 3955 and 3958), so playing the animation plays the sound.
Only the ones that are not attached to an animation need an explicit `sound_synth`.

### 3.5 The `attackrate` param — attack speeds shipped in the cache

`sources/cache_npc_attackrates.txt`. This is the highest-quality evidence for
these four:

| NPC | `attackrate` | `param_26` (attack type) |
|---|---:|---|
| `tob_bloat` (all modes) | **1** | 3 (ranged) |
| every `tob_nylocas_*` small and big | **3** | 0 melee / 4 ranged / 5 magic |
| every `nylocas_boss_*` (Vasilias) | **4** | matches its form |
| `tob_maiden_*` | *(absent from the record; the generated `.stats` says 10)* | 5 (magic) |

Bloat's `attackrate = 1` is not a typo — the flies are a **per-tick** attack, and
that is exactly how the Wiki describes them.

### 3.6 Locs — 456 records (`sources/cache_locs.txt`)

The surface (`tob_surface_*` 32653–32683: raid entrance, blood well, notice
board, gravestone chest, deposit box, bank booths, 12 teleport pads), the whole
dungeon (`tob_dungeon_*`), Verzik's throne room (32686–32718 including the throne,
pillars, pillar-collapse and rubble variants, the death cage and the floor tiles),
and the Nylocas supports **32862 (support) / 32863 (breaking) / 32864 (broken)**.
Sotetseg's maze uses ground objects **33033 (disabled) / 33034 (inactive) /
33035 (active)**; Xarpus's exhumed is ground object **32743** and its acid splat
**32744**; Maiden's blood trail is game object **32984**; Bloat's floor is
32941–32948, its tank 32955/32957/32959/32960/32964/33084, its ceiling chains
32949–32954 and 32970.

### 3.7 Varbits (`sources/cache_vars.txt`)

| Varbit | Symbol | Use |
|---:|---|---|
| 6440 | `tob_client_partystatus` | party state for the sidebar |
| 6441 | `tob_client_partyslot` | this player's orb slot (drives **orb order**, §5.4) |
| 6442–6446 | `tob_client_p0..p4` | per-slot orb state |
| 6447 | `tob_client_waveprogress_type` | which room/health bar the top bar shows |
| 6448 | `tob_client_waveprogress_val` | current value of the boss health bar |
| 6449 | `tob_client_waveprogress_max` | max value of the boss health bar |
| 6450–6454 | `tob_treasureroom_chest_0..4` | loot-room chest states |
| 6455 | `tob_lobby_well_contents` | the blood well outside |
| 6460 / 6461 | `tob_midwaychest_points` / `_boobyprize` | supply chest points; the onion |
| 12271 / 12272 | `tob_midwaychest_staminapot` / `_last_x` | chest UI state |
| 11469 | `tob_damage_taken` | per-player damage, for MVP and points |
| 11958 | `tob_should_have_loot` | eligibility for a vault chest |
| 12269 | `tob_sotetseg_hard_tiles_visible` | HM maze split |
| 12270 | `tob_scoreboard_tab` | scoreboard |
| 12971 | `tob_progress` | raid progress |
| 6400 | `tob_verzik_throne_visible` | throne loc state |
| 14980 | `tob_crystal_antispam` | escape crystal |
| 12988 | `tob_lobby_friends_filter` | lobby |

The `tobquest*` varbits (6573, 10996, 12276, 12277, 12972–12975, 14610, 15607)
belong to A Night at the Theatre and are out of scope.

Interface `tob_infoboard.if` exists in `OSRS-Content/osrs-content/interfaces/`.

---

## 4. What this tree already has

`tools/gen_npc_stats.py` and `tools/gen_npc_combat.py` have already run over the
ToB npcs:

- **263** `npc_combat/*/tob_*.combat`, `verzik_*.combat`, `nylocas_*.combat` files
  — death/attack/defend animation and sound bindings for every mode variant,
  all `source = generated`.
- **6** `npc_stats/*.stats` files: `tob_maiden_100`, `tob_bloat`,
  `nylocas_boss_melee`, `tob_sotetseg_combat`, `tob_xarpus_combat_story`,
  `tob_verzik_phase2_bloodnylocas_story`. These carry hitpoints, the six combat
  levels, offensive/defensive bonuses, `attackrate`, `damagetype`, `huntmode`,
  `huntrange` and `death_drop`.
- **6** wiki source files under `OSRS-Content/osrs-content/wiki/monsters/`
  (`The Maiden of Sugadinti`, `Pestilent Bloat`, `Nylocas Vasilias`,
  `Nylocas Matomenos`, `Sotetseg`, `Xarpus`).

**The gap:** `.stats` exist for only six of ~90 combat-relevant ToB npcs, and the
two that do exist for Xarpus and Verzik are the *story* (Entry Mode) variants, not
the normal ones. Step 1 of §17 is to extend the generator's roster so every
fighting ToB npc in all three modes gets a stat block, then hand-pin the handful
the Wiki does not cover (the pillar npc, the webs, the tornadoes).

Existing generated values worth knowing:

| NPC | HP | Att | Str | Def | Mag | Rng | Notes |
|---|---:|---:|---:|---:|---:|---:|---|
| `tob_maiden_100` | 3500 | 350 | 350 | 200 | 350 | 350 | `attackrate 10`, `damagetype 4`, magic attack +300, `magic_maxhit 36` |
| `tob_bloat` | 2000 | 250 | 340 | 100 | 150 | 180 | `attackrate 1`, `damagetype 3`, `undead 1`, mage def **600**, range def **800**, stab/slash/crush def 40/20/40 |
| `nylocas_boss_melee` | 2500 | 400 | 350 | **50** | 50 | 350 | `attackrate 4`, zero defence bonuses, str bonus 60 |
| `tob_sotetseg_combat` | 4000 | — | — | — | — | — | see `npc_stats/t/tob_sotetseg_combat.stats` |

---

## 5. Raid-wide systems

### 5.1 The lobby — Ver Sinhaza

Surface regions **14386 and 14642** — tob-qol's `VER_SINHAZA_REGIONS` is a
two-element set, so the lobby spans two map squares and a "am I at Ver Sinhaza"
test must accept both. Everything is already in the cache as `tob_surface_*`
locs (§3.6): the raid entrance, the party/notice board (`tob_surface_notice_board`
32655), the blood well 32654, the gravestone reclamation chest 32656, the deposit
box 32665, two bank booths 32666/32667 and twelve teleport pads.

Requirements:

- Party board: create/join/leave a party of up to 5, pick the mode, mark ready.
- The **Mysterious Stranger** (`tob_stranger` 8325 and variants) sells escape
  crystals at 75,000 gp and hands out Sinhaza shrouds by completion count.
- The gravestone chest is the item-reclamation service — 100,000 gp, and a second
  death before reclaiming loses the items permanently.
- All normal teleports are blocked inside the theatre; the escape crystal is the
  one exception.
- Access requires **Priest in Peril**; Hard Mode additionally requires at least one
  Normal Mode completion by *every* participant.

### 5.2 Instancing and regions

Seven map squares per party. Region ids and room world-areas are from blert's
`Location.java`:

| Room | Region | World area (x, y, w, h, plane) |
|---|---:|---|
| Lobby (Ver Sinhaza) | **14386 + 14642** | — (not instanced) |
| Corridor / purgatory | 12869 | — |
| Maiden | **12613** | 3159, 4434, 29 × 25, plane 0 (staircase 3185, 4444, 3 × 6) |
| Bloat | **13125** | 3287, 4439, 18 × 17 |
| Nylocas | **13122** | 3276, 4228, 38 × 27 |
| Sotetseg (overworld) | **13123** | 3271, 4304, 17 × 30 (staircase 3277, 4304, 6 × 3) |
| Sotetseg (shadow realm) | **13379** | maze origin 3354, 4311, **plane 3** |
| Xarpus | **12612** | 3162, 4379, 17 × 17 |
| Verzik | **12611** | 3154, 4302, 28 × 21 |
| Loot room / vault | 12867 | — |

Use `map_instance_from_square` per room, as `minigame_inferno` does. The Sotetseg
shadow realm is a **second simultaneous instance** on plane 3 that must exist
while the overworld one is still live — that is the hardest instancing requirement
in the raid and it is called out as a step of its own in §17.

### 5.3 Hitpoint scaling

Bosses are authored at 5-man values; scale is applied on spawn:

| Party size | Multiplier |
|---:|---:|
| 5 | 100 % |
| 4 | 87.5 % |
| 3, 2, 1 | 75 % |

The per-npc scaled values are tabulated in §18 from blert's `TobNpc.java`
(`{trio-and-below, 4-man, 5-man}`). Note that these are **not** always exactly
0.75/0.875 of the 5-man value — e.g. Maiden is 2625/3062/3500, and 3500 × 0.875 =
3062.5, so the game truncates. Encode the tabulated integers, not the formula.

**Scale is fixed by the number of players who cross the barrier**, not by party
size, which is how a 5-party can deliberately run a room at a lower scale.

### 5.4 Orb order

Several mechanics resolve ties by *orb order* — the top-to-bottom order of the
party health orbs, which is the party's join order and is exposed to the client in
varbits 6441–6446. Orb order is the tiebreak for Maiden's target selection (§6.2)
and the ordering for Xarpus's poison chain (§10.3) and Verzik's Dawnbringer
rotation. It must be a stable, server-side property of the party, not something
derived per tick.

### 5.5 Barriers, deaths, and the supply chests

- Every room before Verzik has a **barrier**. The fight starts when the first
  player crosses it. Players who never cross are not in the fight.
- A death inside a fight teleports the player to the room's spectator area; they
  rejoin at the next room. Hardcore status is lost. A **logout or disconnect
  during a fight counts as a death**; a logout in a corridor is safe.
- The two supply chests (after Bloat, after Sotetseg) award points:
  above average 10–13, average 8–11, below average 6–9, carried forward between
  chests. Contents and prices:

| Item | Points | Item | Points |
|---|---:|---|---:|
| Stamina potion(4) | 1 | Prayer potion(4) | 2 |
| Saradomin brew(4) | 3 | Super restore(4) | 3 |
| Mushroom potato | 1 | Shark | 1 |
| Sea turtle | 2 | Manta ray | 2 |

  A player who died in **both** preceding rooms gets only an **onion**; taking the
  onion restores their eligibility for the next chest. A `Message` is always present.
  Entry Mode replaces this with **bandages** after rooms 2 and 4 and after any wipe.

### 5.6 The attack pipeline — the single most important rule in the raid

**Full treatment in [`ENCOUNTER_TIMING.md` §1](ENCOUNTER_TIMING.md#1-the-attack-pipeline).**
Summarised here because nothing else in this plan is correct without it.

A server tick processes **client input → NPC turns → player turns**, in that order
([Tick manipulation](https://oldschool.runescape.wiki/w/Tick_manipulation),
paraphrasing Mod Ash). NPCs therefore act **before** players move. Consequently:

> **An NPC resolving an attack on tick `T` sees every player exactly where they
> stood at the end of tick `T−1`.**

An attack is four events, not one:

| Stage | Tick | |
|---|---|---|
| **Scan** | `T` | cooldown hits 0; re-read target; read its tile **as of `T−1`**; decide melee vs projectile; lock the destination tile |
| **Fire** | `T` | animation, sound, projectile created |
| **Flight** | `T`…`T+f` | `f = remainingCycles / 30` — **30 client cycles per game tick**, distance-dependent |
| **Impact** | `T+f` | damage applied, ground effects placed, AoE resolved — again against victims' **previous-tick** tiles |

Three independent plugins implement exactly this: blert checks melee/bounce
eligibility at `nextAttackTick − 1`; TobMistakeTracker judges the Verzik tank from
`lastTickTargetArea`; and every ground-damage detector in that plugin tests
`raider.getPreviousWorldLocation()`. A community-built Xarpus trainer states it in
plain words — *"on tick 1 the boss registers your position"*.

**Why it is load-bearing:** every movement technique in this raid — Xarpus scythe
walking, Verzik P2 scythe walking, Verzik P3 one-tick tanking, Bloat flinching —
is a player exploiting the `T−1` read. Model the scan as reading the *current*
tile and all of them silently stop working, while every damage-formula test still
passes.

One deliberate exception to document: **Sotetseg's melee hitsplat lands one tick
after the attack**, unlike every other NPC melee in the raid.

### 5.7 Between-room restoration

On each boss kill, every team member has **hitpoints, prayer points, run energy
and special attack energy restored to full**. Drained *stats* are deliberately
**not** restored — that is what makes Maiden's drain matter for the rest of the raid.

---

## 6. Room 1 — The Maiden of Sugadinti

Region 12613, area (3159, 4434) 29 × 25. Maiden is **size 6**, level 940 (324
Entry / 1128 Hard), and never moves — `readyanim` and `walkanim` are both
`maiden_idle` 8090.

### 6.1 Stats and scaling

| | ≤3 | 4 | 5 |
|---|---:|---:|---:|
| Maiden HP | 2625 | 3062 | 3500 |
| Nylocas Matomenos HP | 75 | 87 | **100** |
| Blood spawn HP | 90 | 105 | 120 |

Attack 350, Strength 350, Defence **200**, Magic 350, Ranged 350, magic attack
bonus +300, **all defensive bonuses 0**, poison and venom immune. Max hit 36 (18
in Entry). Entry Mode HP is 2000 at 5-scale falling to 20 % of that solo —
see §15 for the conflict with blert's flat 500.

Her body swaps npc id as she crosses each threshold: 8360 → 8361 (70 %) → 8362
(50 %) → 8363 (30 %) → 8364/8365 while dying.

### 6.2 The three attacks

**Blackstorm** (the auto). Animation `maiden_attack_special` **8092**, projectile
`maiden_shadow_proj` 1577, sounds 3293 + 3234.

- Fires **every 10 ticks (6.0 s)**.
- Target priority: **closest player → players on her north/east side → orb order**.
- Always a *successful hit*: damage is `36.5 + 3.5·c` where `c` is the number of
  Matomenos that have reached her. Halved by Protect from Magic.
- **Over-hits like TzKal-Zuk** — the damage is computed against the player's
  current health *plus* the excess, so it cannot be tick-eaten.
- 50 % chance to drain combat stats by `(damage + 1) / 5`. **The stat drained is
  the one backing the player's highest attack bonus at the moment they are
  targeted** — which is what makes "bow flicking" work: swapping to a ranged
  weapon on the tick she targets moves the drain onto Ranged.

**Blood splats.** Animation `maiden_attack_blood` **8091**, projectile
`maiden_blood_proj` 1578, landing graphic `maiden_lingering_blood` **1579**,
trail game object **32984**, sounds 3981 + 4002, impact 3547.

- Replaces the auto on the ticks it is used. One splat is thrown at **each
  player's current tile**; one player additionally gets **two extra splats placed
  randomly in a 5 × 5 centred on them**.
- After a blood-splat attack, **the next two attacks cannot be blood splats** —
  i.e. a 3-attack (30-tick) cooldown measured from the throw.
- Standing on a splat deals `10 + 2·c`, **heals the Maiden for the same amount**,
  and drains prayer.
- Trails left by blood spawns expire in roughly 20–30 s in Normal Mode and
  **never** in Hard Mode.

**Nylocas Matomenos.** Npc `maiden_elemental` 8366.

- Spawn the first time she reaches **70 %, 50 % and 30 %**; her model visibly
  changes on the same tick.
- **Two per player, capped at 10.** With fewer than 5 players the occupied spawn
  positions are chosen at random from the ten — which is why a 4-scale can be
  missing an N1 or S1 ("scuffed" spawns, §6.3).
- They walk straight at her. Reaching her **heals her for double their current
  hitpoints** and increments `c`, permanently raising blackstorm and blood-splat
  damage.
- Freezing them is the intended counter; freeze success scales with effective
  magic attack bonus and is 100 % at +140.

**Blood spawns.** Npc `maiden_blood_slug` 8367, walk/idle/death anims 8101–8103.

- 10 % chance to appear from a blood splat; **20 %** if the splat was stepped on;
  the overall chance is **halved if every player dodged**, and there are never
  more than **8** at once.
- They wander the arena leaving damaging trails that heal her.
- Hard Mode: invulnerable to damage (still attackable), and their trails are permanent.

### 6.3 Crab spawn tiles

Twenty tiles: ten positions, each with a normal and a "scuffed" variant
(blert `MaidenCrab.java`; the OpenOSRS plugin groups the same tiles as N1/N2/S1/S2
freeze targets).

| Position | Normal | Scuffed |
|---|---|---|
| N1 | (3173, 4456) | (3174, 4457) |
| N2 | (3177, 4456) | (3178, 4457) |
| N3 | (3181, 4456) | (3182, 4457) |
| N4 inner | (3185, 4454) | (3186, 4455) |
| N4 outer | (3185, 4456) | (3186, 4457) |
| S1 | (3173, 4436) | (3174, 4435) |
| S2 | (3177, 4436) | (3178, 4435) |
| S3 | (3181, 4436) | (3182, 4435) |
| S4 inner | (3185, 4438) | (3186, 4437) |
| S4 outer | (3185, 4436) | (3186, 4435) |

All plane 0. The north row is `y = 4456/4457`, the south row `y = 4436/4435`, and
the x values step by 4 from 3173 — the arena is symmetric about `y = 4446`.

### 6.4 Tick-by-tick — Maiden

`T` counts ticks from the moment the first player crosses the barrier.
`c` = Matomenos that have reached her, starts at 0.

```
T = 0    Room starts. Maiden 8360 idle (8090). Health bar varbits 6447/6448/6449 arm.
         Attack clock starts.                                    [MEASURE M1: is the
         first auto at T=0, T=1 or T=10?]

T = k·10 ATTACK TICK. Choose an attack:
           - if the blood-splat cooldown has expired (≥3 attacks since the last
             one) and the roll says so -> BLOOD SPLAT
           - otherwise -> BLACKSTORM
         (The selection rule between the two is [MEASURE M2]; the Wiki gives
          the cooldown but not the probability.)

  BLACKSTORM branch, on the attack tick:
    +0   pick target: nearest player; ties -> whoever is to her north/east;
         ties -> lowest orb order.
    +0   play seq 8092, sound 3293.
    +0   launch projectile 1577 at the target's CURRENT tile.
    +n   on impact (projectile flight, distance-dependent): deal
         `36.5 + 3.5c`, halved if Protect from Magic is on, applied as an
         over-hit that ignores tick-eating; sound 3234.
    +n   50% roll: drain the stat backing the target's highest attack bonus by
         `(damage+1)/5`.

  BLOOD SPLAT branch, on the attack tick:
    +0   play seq 8091, sound 3981.
    +0   for EVERY player: queue a splat on the tile they occupy this tick.
    +0   pick the player furthest from her: queue two more splats on random tiles
         in the 5x5 centred on them.
    +f   splats land WHEN THE PROJECTILE LANDS (flight is distance-dependent,
         f = remainingCycles/30): graphic 1579, sound 3547.  Each splat is live
         for EXACTLY 11 TICKS.                                   [M3 is now only
         "what is f as a function of distance" -- the +2 guess is withdrawn.]
    every tick a player stands on a splat: deal `10 + 2c`, heal Maiden the same,
         drain prayer; sound 3989.
    set blood-splat cooldown = 3 attacks.
    each landed splat rolls a blood spawn: 10%, or 20% if a player stood on it;
         halve the roll if no player was hit by any splat this cycle; never
         exceed 8 live blood spawns.

  On the tick her hitpoints first drop to <= 70% / 50% / 30%:
    +0   transmog to 8361 / 8362 / 8363 (this is a body swap, not a new npc).
    +0   choose min(2 * players_in_room, 10) of the 20 spawn tiles in §6.3 and
         spawn `maiden_elemental` 8366 on each.                  [MEASURE M4: the
         exact tile-selection rule, and whether the spawn is on the same tick as
         the transmog or one tick later.]
    +0   each crab walks the straight line toward her, 1 tile/tick.
    when a crab's world area is within 1 tile of hers:
         heal her by 2 * crab.currentHitpoints, c += 1, despawn the crab.
         (Hard Mode: for the first five crabs, also shorten her attack period.)

  Blood spawns, once alive:
    each tick: step toward a random reachable tile; leave a trail object on the
    tile vacated. Trail damages anyone standing on it and heals her the same.
    Trails expire after ~33-50 ticks (20-30 s)                    [MEASURE M5];
    in Hard Mode they never expire and the spawn itself is invulnerable.

  On death:
    +0   transmog 8364 -> 8365, play `maiden_death_a` 8093 then `_b` 8094
         (sounds 3942/3955/3958 ride the animation).
    +0   despawn every crab and blood spawn, clear every splat and trail.
    +0   restore the team's HP/prayer/run/spec; drop `Serafina's diary` once.
```

### 6.5 Two derived facts worth encoding as tests

- **10 ticks is exactly two 5-tick scythe swings or two 4-tick swings plus a
  swap.** The advanced guide's "bow flick" — equip a ranged weapon after every two
  scythe swings, re-equip the scythe the instant her attack animation starts —
  only works if the drain reads gear at *target-selection* time. That is a
  testable behaviour, not flavour.
- **Standing on a blood splat heals her**, so a naive "damage the player" splat
  implementation that forgets the heal will make the fight measurably easier and
  will not be caught by any damage test.

### 6.6 Mode deltas

**Hard Mode** (`tob_maiden_100_hard` 10822 …): always spawns all **10** crabs
regardless of party size; the first five that reach her also **increase her attack
speed**; her damage cap is raised; blood spawns are invulnerable and their
splatters are permanent; **her damage increases after three consecutive autos on
the same target**, which is why teams rotate the tank.

**Entry Mode** (10814 …): fewer crabs, much lower damage, HP scaling down to 20 %
solo, and a wipe returns the team to the room entrance with unlimited attempts
(Hardcore status is still lost).

---

## 7. Room 2 — The Pestilent Bloat

Region 13125, area (3287, 4439) 18 × 17. Bloat is **size 5**, level 870, and
**undead** — the salve amulet applies. It patrols a fixed rectangular circuit
around the central tank.

### 7.1 Stats and scaling

| | ≤3 | 4 | 5 |
|---|---:|---:|---:|
| Normal | 1500 | 1750 | 2000 |
| Hard | 1800 | 2100 | 2400 |
| Entry | 320 (blert) | | |

Attack 250, Strength 340, Defence 100, Magic 150, Ranged 180; strength bonus 82;
**magic defence 600, ranged defence 800**, stab/slash/crush defence 40/20/40 —
melee, and slash in particular, is the only sane style. Max hit 20 per fly tick.

### 7.2 Room geometry

From V-TOB's `PestilentBloat.java`, cross-checked against the room area:

| Feature | Coordinates |
|---|---|
| Fight area | (3288, 4440) – (3304, 4455) |
| North quadrant | x 3292–3299, y 4451–4455 |
| East quadrant | x 3298–3303, y 4444–4451 |
| West quadrant | x 3288–3292, y 4444–4451 |
| South quadrant | x 3292–3299, y 4440–4444 |
| Pillar-hug tiles (N/E/S/W) | (3292, 4450) / (3298, 4451) / (3299, 4445) / (3293, 4444) |
| Barrier tile | (3288, 4447), barrier loc 32755 |

The central tank (locs 32955/32957/32959/32960/32964/33084, top 32958/32962/
32964/32965/33062) fills the hole in the middle and is what blocks line of sight.

### 7.3 The state machine

Bloat has exactly two states and the whole fight is the transition rule between them.

**WALKING.** Plays `tob_bloat_walk` 8081.

- Moves around the circuit, 1 tile/tick walking or 2 tiles/tick running.
- **Attacks every tick** (`attackrate = 1`) with flies at anyone in line of sight:
  10–20 damage, reduced 25 % by Protect from Missiles, and it **spreads** from a
  hit player to any other player *that player* can see, even if Bloat cannot.
- Its line-of-sight test is custom: **every tile on the side of the 5 × 5 nearest
  the player is checked**, and the attack goes through if *any* of them has an
  unobstructed view. A standard single-tile LOS check will produce a visibly
  wrong safe spot.
- **All damage dealt to Bloat while walking is halved (rounded down).**
- Below **90 %** health, mutilated flesh falls from the ceiling while it walks:
  graphics 1570–1573 telegraph the landing tile, and a hit deals **30–50** and
  stuns. (Hard Mode: from the moment the first player enters, and it keeps falling
  during the down phase too.)

**DOWN.** Plays `tob_bloat_sleep` **8082**.

- Lasts **32 ticks** (`BLOAT_DOWN_CYCLE_TICKS`), rising on tick 33.
- On the tick **3 ticks before rising** (`BLOAT_STOMP_TICK = 3`), it **stomps**:
  40–80 damage to everything around it, tick-eatable, and **all drained Defence is
  restored to full**. Counting the tick it went down as tick 1, that is the **30th
  tick of the down**, which is how the Wiki words it; counting from 0 it is
  `down_tick + 29`. Both descriptions name the same tick — write the test against
  one convention and say which.
- Damage is not halved.

### 7.4 The walk-length rules

These four rules together are the whole reason Bloat feels random:

1. A walk lasts **34–42 ticks** before it may go down.
2. **The first walk of the fight is 4 ticks longer** — 38–46 ticks — because
   "it was not attacked on the previous down" also applies to the non-existent
   walk before the fight. The Wiki's Bloat page gives this as **39–47**; see §15.
3. **Any walk after a down where nobody attacked Bloat is also +4 ticks.**
4. Bloat may **change direction** at most once per **32 ticks** (16 in Hard Mode);
   the cooldown starts at 32 on entry and **only counts down while it is walking**.
   For **5 ticks after any turn or speed change it cannot go down**, which can push
   a walk past 42 ticks.

Movement speed is a pure function of health:

| Health | Speed |
|---|---|
| > 60 % | always walks (1 tile/tick) |
| 40 % – 60 % | always runs (2 tiles/tick) |
| < 40 % | **alternates walk/run on every attack made against it**, hit or miss |

The starting *direction* is random; the starting *position* is fixed.

### 7.5 Tick-by-tick — Bloat

```
T = 0     First player crosses the barrier at (3288,4447). Bloat is at its fixed
          start tile, WALKING, direction chosen at random.
          turn_cooldown = 32.  walk_ticks_remaining = rand(34..42) + 4.
          down_lockout = 0.

each tick while WALKING:
    +0    move 1 tile (or 2 if running) along the circuit.
    +0    turn_cooldown -= 1.  walk_ticks_remaining -= 1.  down_lockout -= 1.
    +0    if turn_cooldown <= 0 and the turn roll passes:
              reverse direction; turn_cooldown = 32 (16 HM); down_lockout = 5.
    +0    if health crossed a speed band this tick, or (health < 40% and it was
              attacked this tick): flip walk/run; down_lockout = 5.
    +0    FLIES: for each player with line of sight (custom near-side test),
              deal 10-20 (x0.75 with Protect from Missiles); then for each player
              hit, repeat the test from THAT player to every other player and
              spread.
    +0    if health <= 90% (or always, in Hard Mode): roll falling flesh; place
              graphics 1570-1573 on the target tiles; 30-50 damage + stun on
              landing.                                      [MEASURE M6: the flesh
              spawn rate, the shadow->land delay, and the stun length.]
    +0    incoming damage to Bloat is halved (floor).
    +0    if walk_ticks_remaining <= 0 and down_lockout <= 0: -> DOWN.

on entering DOWN:
    +0    play seq 8082, sound 3976. down_tick = 0. was_attacked = false.
    +0    stop attacking entirely.

each tick while DOWN:
    +0    down_tick += 1.
    +0    incoming damage is full; note was_attacked.
    +29   (down_tick == 29, i.e. 3 remaining of 32) STOMP:
              40-80 to every player in range, tick-eatable;
              restore Bloat's Defence to base.
    +30..+32  RISE ANIMATION. This 3-tick window is what "flinching" exploits:
              the player runs ~5 tiles out on the first frame of the rise and is
              clear before the first fly.
    +33   up. -> WALKING with
              walk_ticks_remaining = rand(34..42) + (was_attacked ? 0 : 4);
              down_lockout = 0; turn_cooldown continues from where it stood.

on death: seq 8085, sound 3965. Supply chest #1 becomes available.
```

The team's whole rotation follows from that: ~18 s of down time is **five 4-tick
attacks up close or four from range**, ending with a crystal-halberd special
because its 8-tick cooldown does not matter once you are running away.

### 7.6 Mode deltas

**Hard Mode** (10813): 2400/2100/1800 HP; flesh falls for the entire fight
including the down; **turn eligibility every 16 ticks instead of 32** and it may
turn several times per circuit.

**Entry Mode** (10812): 320 HP, much weaker flies and stomp.

---

## 8. Room 3 — The Nylocas

Region 13122, area (3276, 4228) 38 × 27. This room is a **wave defence**: 31
scripted waves feed three lanes, and the team loses if all four pillars fall.

**The complete wave table is [`nylocas_waves.md`](nylocas_waves.md)** — 31 waves
× 3 lanes × 2 slots, with size, aggro flag, flicker chain and natural stall.

### 8.1 The 4-tick cycle

The room runs a **4-tick cycle**. This is the single most important fact about the
room and everything else hangs off it.

- A wave may only ever spawn on **cycle tick 0**.
- **The first wave spawns on the fourth tick of the room** — i.e. on the second
  cycle. Starting the room on cycle tick 0 is therefore optimal, and the ToB QoL
  "instance timer" exists to show players the cycle before they cross.
- After wave *n* spawns, wave *n+1* is blocked for that wave's **natural stall**
  (always a multiple of 4 — see the table). Natural stalls for waves 1–30 total
  **232 ticks**, so with no other delay the last wave spawns 236 ticks (141.6 s)
  after the room starts.
- On the tick a wave is due, if the room is **at or above the room cap**, the wave
  does not spawn and the check repeats on the next cycle tick 0. That is a
  **room-cap stall** and it is the thing teams are avoiding when they "manage cap".

| | Waves 1–19 | Waves 20+ |
|---|---:|---:|
| Normal / Entry cap | 12 | 24 |
| Hard cap | 15 | 24 |

Every regular nylo — small or big, wave spawn or split — counts **1**. A Hard Mode
Prinkipas counts **3**.

### 8.2 Lane spawn tiles

| Lane | Tiles |
|---|---|
| East | (3310, 4249) north, (3310, 4248) south, (3309, 4248) — the last for bigs |
| West | (3281, 4249) north, (3281, 4248) south |
| South | (3295, 4233) west, (3296, 4233) east |

Blert's slot key is `[east-south, east-north, south-west, south-east, west-south,
west-north]`, which is the ordering used in `nylocas_waves.md`.

### 8.3 The nylocas themselves

| | Small | Big |
|---|---|---|
| Level | 162 | 260 |
| Footprint | 1 × 1 | 2 × 2 |
| HP (≤3 / 4 / 5) | 8 / 9 / 11 | 16 / 19 / 22 |
| Max hit | 17 | 24 |
| `attackrate` (cache) | 3 | 3 |
| On death | — | splits into **two smalls of random style** |

- Three styles: **Ischyros** (grey, melee-only), **Toxobolos** (green, ranged-only),
  **Hagios** (blue, magic-only). A nylo can only be damaged by its own style.
- **Nulling:** if a player attacks a nylo with the wrong style, *that player* can
  never damage it again. In Hard Mode the wrong-style hit is also **reflected onto
  the player** (capped at the nylo's remaining health).
- **Pillar-bound vs aggro** is a separate npc id, not a flag: `tob_nylocas_incoming_*`
  walks to a pillar, `tob_nylocas_fighting_*` walks at the players. Aggro
  assignment is **fixed per wave** and is in the wave table. Splits are never aggros.
  The swap happens **mid-lane**, not at spawn: an aggro spawns as `incoming` and
  becomes `fighting` on the way in, and a pillar-bound nylo makes the same swap
  later if its own pillar collapses (§8.4.1).
- **Flickers** start at wave 16. A flicker spawns as style *a*, switches to *b*
  after passing the lane's halfway point, holds *b* for exactly **2 ticks**, then
  settles on *c* (which may equal *a*). A hit that lands the tick before a switch
  still damages it.
- **Every nylo self-destructs 52 ticks (31.2 s) after spawning**, damaging players
  in a radius: up to 18 from a small, 21 from a big.

### 8.4 The pillars

Four supports, loc **32862** intact → **32863** breaking → **32864** broken, npc
`tob_nylocas_support` **8358**, which is **`size=3`** in the cache. An npc's coord
is its south-west tile, so each support is a 3×3 sitting in its corner with one
row and one column inside the wall:

| Pillar | Anchor (SW tile) | Blocked inside the room | Nylos attack it from |
|---|---|---|---|
| NW | (3289, 4253) | (3290–3291, 4253–4254) | (3292, 4253–4254) and (3290–3291, 4252) |
| NE | (3300, 4253) | (3300–3301, 4253–4254) | (3299, 4253–4254) and (3300–3301, 4252) |
| SW | (3289, 4242) | (3290–3291, 4243–4244) | (3292, 4243–4244) and (3290–3291, 4245) |
| SE | (3300, 4242) | (3300–3301, 4243–4244) | (3299, 4243–4244) and (3300–3301, 4245) |

The blocked squares were fixed by occupancy — across 199 recorded raids no player
or npc ever stood on those eight tiles, and every tile around them is walked
constantly. Only the two room-facing sides are stood on, which caps a pillar at
four attackers.

**This corrects `tob.constant`.** The anchors were the Wiki's map pins, which name
a *different* corner — (3291, 4244), (3291, 4254), (3301, 4244), (3301, 4254) —
and feeding a pin to `npc_add` put all four supports two tiles into the room, over
the tiles nylos stand on to attack them. `^tob_nylo_pillar_*_l[xz]` are now the
south-west anchors, and `~tob_st_pillar_geometry` pins the relationships.

- The top health bar during the wave phase is the **combined** health of all four.
- The room is held against blert on the statistics that do not depend on clear speed, which is
  the only honest way to compare a harness run with a recorded raid. Targets, and where the
  tree sits (`TORIRSSERVER_NYLO_TRACE=1` on `ToriRSServer --selftest`, whose player is in godmode and
  never attacks, i.e. a no-kill solo):

  | scenario-free quantity | live | tree |
  |---|---|---|
  | spawn → first at a support | 12 ticks | 12 |
  | spawn → first bite | 14 ticks | 14 |
  | lifetime before self-destruct | 52 ticks | 52 |
  | ticks parked, full-life chewer | 42 | **38** |
  | bites, full-life chewer (mean) | 13.15 | 12.81 |
  | hp off a support per full-life chewer | 11.8 | 11.9 |

  The nylo *count* is not comparable and must not be read as a defect: a live solo room carries
  ~207 tracked nylos against the harness's 122, because nothing kills a big in a no-kill run
  and so nothing splits.

  **Open, ~10 %:** parked ticks are 38 against live's 42. Live splits a 52-tick nylo into 12
  walking and 40 parked. Two places to look — the arrival tick `~tob_nylo_pillar_tick` spends
  retiring its route, and `^tob_nylo_pillar_reach = 2` measured to the centre of a cache
  **size-3** support where the blocked footprint above is **2×2**.
- A pillar reaching 0 collapses, deals **up to 50** to everyone in the room, and
  the nylocas that were attacking it **switch to attacking players**.
- All four down = **instant team death**.
- Pillar hitpoints are **Jagex's own, and they scale the opposite way to the bosses**. The
  21 June 2018 newspost states both ends: *"Players in groups of five will find that the
  pillar has been reduced from 140 hitpoints to 130 hitpoints. A solo player will find that
  the pillar has been reduced from 350 hitpoints to 330 hitpoints."* So a **smaller party
  gets a bigger pillar**, and the cache's `stat4=130` on `tob_nylocas_support` (Hard 10811 =
  150, Entry 10790 = 155) is the **five-man anchor** — the same convention as every boss,
  and the same `stat4` that gives the small nylo 11 and the big 22. The two published points
  fit `hp = 380 − 50 × party` → **330 / 280 / 230 / 180 / 130**; 2/3/4-man are that
  interpolation. The combined bar is therefore 4 × the per-party figure, so a five-man room
  opens at 520 and a solo at 1320.
- Because the curve runs *upwards*, the support npc records are authored at the **solo**
  figure (330 / 350 / 355) rather than the cache's five-man one: `npc_statheal` cannot raise
  an npc above its config base, so a base left at 130 would silently give every small party a
  five-man pillar. Bosses have the opposite problem and are authored at their five-man value.
- The other half, how much one nylocas takes off a support, is **measured — no longer
  [MEASURE M7]**. `^tob_nylo_pillar_hit_max = 2` is a **max hit**, and `~tob_nylo_chew` rolls
  it `0..max` the way OSRS rolls every hit, so it averages **1.0**. The same number for a big:
  the two sizes measure at a ratio of **0.91**, so Zenyte's flat small 2 / big 4 — the only
  figure any tree carried — is contradicted on both counts, the flatness and the 4.

  Measured over **145 recorded live rooms** from blert's ordinary event stream, without ever
  reading a support's hitpoints, because blert does not carry them. Two steps:
  the **bite count** is geometry — a support is 2×2, only its two room-facing sides are stood
  on, and 77 % of every colour's stationary ticks are at chebyshev 1, so "cardinally adjacent
  and did not move" over the cache attack rate of 3 is what a support really took; and the
  **collapse is visible** without telemetry, because everything chewing a support that falls
  retargets the players on that tick and it is never chewed again while the room carries on,
  so the bites it had taken by then *are* its hitpoints. Fourteen such collapses, all in solos
  (330 against a wave table one player cannot clear), give **0.90 per bite, sd 1 %**, bracket
  0.83–0.93 over every attack-timing assumption. It is invariant to how fast the team was
  killing: no clear rate is modelled anywhere, and a nylo killed mid-cycle only *under*-counts
  bites, so 0.90 is a ceiling.

  Free by-products: solo **330** is now independent of the newspost (collapses cluster at 367
  bites, sd 4, across seven raids), and `380 − 50 × party` passes its first real test — the
  heaviest bite load a support carried, over the hitpoints that line assigns it, is
  1.42 / 1.25 / 1.25 / 1.23 / 1.15 from five players down to one.

  [`NYLO_PILLARS.md`](../../archive/2026-08/NYLO_PILLARS.md) · [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md) M7
  sixth pass · [`tools/measure_tob_pillar_damage.py`](../../../tools/measure_tob_pillar_damage.py)

#### 8.4.1 Which pillar each nylo attacks — **M24, measured**

Every source agrees that a wave-spawned nylo always attacks the *same* pillar in
every encounter, and none of them says which. It is now measured, and the answer
is the table in
[`nylocas_waves.md`](nylocas_waves.md#which-pillar-each-spawn-attacks).

**Method.** blert.io serves its raid recordings publicly
(`GET /api/v1/raids/tob/<uuid>/events?stage=12`). Each Nylocas-room stream carries
every npc's tile on every tick plus, at spawn, blert's wave/lane/size/style record
— enough to follow each nylo from its spawn tile to the tile it stops on. A nylo
counts as attacking pillar *P* when it stands beside *P*'s footprint for ≥ 8 ticks,
with its walk cut at the tick its npc id changes into the `fighting` range so that
neither aggros nor post-collapse retargets can be miscounted.
[`tools/derive_tob_nylo_pillars.py`](../../../tools/derive_tob_nylo_pillars.py)
does this; the result, including the 199 raid uuids behind it, is
[`sources/blert_nylo_pillar_assignment.json`](sources/blert_nylo_pillar_assignment.json).

**Result over 199 raids** (169 Regular, 30 Hard Mode):

- All **120** spawn slots resolve. **85** are pillar-bound and **35** never touch a
  pillar — and those 35 are exactly the 35 that blert's wave table flags as aggro.
  Two unrelated signals, same set: that is the classification checking itself.
- **Zero conflicting rows.** Every raid in which a given spawn reached a pillar
  reached the *same* pillar — a median of 61 raids behind each of the 85 rows, and
  177 behind the deepest.
- **Regular and Hard Mode are identical**, row for row.
- The answer does not depend on the threshold: sweeping the dwell requirement from
  4 to 12 ticks changes no row.
- Three rows rest on 4 raids each (waves 6 south, 6 west, 7 south) because those
  nylos are almost always killed in the lane. They are consistent, and they are
  marked `?` in the table rather than presented as settled.

**Implement it as data.** The assignment is not derivable:

- not from the spawn tile — west (3281, 4249) attacks NE on wave 2 and NW on wave 4;
- not from the lane — east (3310, 4249) attacks the **NW** pillar on wave 1, and
  west (3281, 4248) attacks **NE** on waves 3, 9 and 19;
- not from proximity, and not from a rotation.

So it is a `pillar` column in `tob_nylo_spawn` beside `lane` and `slot`, generated
by `tools/gen_tob_nylo_waves.py` from the measurement, welded to the `aggro`
column (aggro ⇔ `^tob_nylo_pillar_none`) by both the generator and
`~tob_st_pillar_census`.

**Splits are the exception, and they are not data.** Measured the same way, using
blert's `parentRoomId`: of 3 685 splits where both the split and its parent big
reached a pillar, only **37 %** matched the parent's, and nearest-pillar-to-the-
split-tile manages **34 %** over 9 183 splits. Against a 25 % baseline both are
weak, and both are inflated by the same survivorship effect — a split sent across
the room dies on the way more often than one sent next door, so it never enters
the sample. The room therefore rolls a pillar per split and **latches it**; a
re-roll each tick would leave splits pacing rather than crossing. Narrowing
uniform vs slightly-biased is **[MEASURE M37]**.

### 8.4.2 The bosses that do not walk

`configs/tob.npc` is an authored **overlay**: the content loader reads
`*.generated.npc` first and authored `.npc` files second, seeding a def once and
applying every later block to the same record, so a block there adds fields to
the generated one rather than replacing it. It states one thing —
`moverestrict=nomove`, the only `MoveRestrict` the mover enforces, which also
zeroes the wander radius at spawn.

Which bosses, decided by the cache rather than by opinion: **an npc whose
`walkanim` is its `readyanim` has no walking animation**, which is how the cache
says it never moves (§3.2 already reads the Maiden that way).

| npc | readyanim / walkanim | |
|---|---|---|
| `tob_maiden_*` (all six bodies) | `maiden_idle` / `maiden_idle` | pinned |
| `tob_xarpus_static` / `_feeding` | `tob_xarpus_absorb` / same | pinned |
| `tob_xarpus_combat` | `tob_xarpus_idle` / same | pinned |
| `verzik_initial`, `verzik_phase1` | `verzik_phase1_idle` / *none* | pinned |
| `verzik_phase2` | `verzik_phase2_idle` / same | pinned |
| `tob_sotetseg_combat` / `_noncombat` | `tob_sotetseg_idle` / `tob_sotetseg_walk` | pinned **against** the tell |
| `verzik_phase3` | `verzik_phase3_idle` / `verzik_phase3_walk` | moves |
| `tob_bloat` | `tob_bloat_ready` / `tob_bloat_walk` | moves |
| `tob_nylocas_*`, `nylocas_boss_*` | `top_spider_*_idle` / `top_spider_*_walk` | moves |

Sotetseg is the one entry where the tell and the sources disagree: he has a real
walk animation, but the Wiki page and §9 both say he "stands immobile in the
north" of the arena. Two sources beat an unused animation.

Nylocas Vasilias is left mobile: it shares the small nylocas animation set, so
the tell says nothing about it, and no source in `sources/` states whether the
boss walks — **[MEASURE M38]** rather than a guess.

### 8.5 Nylocas Vasilias

`nylocas_boss_spawning` 8354 → `nylocas_boss_melee` 8355 / `_magic` 8356 /
`_ranged` 8357. HP **1875 / 2187 / 2500** for ≤3 / 4 / 5 players. Defence **50**,
no defensive bonuses.

- Drops from the middle of the room after wave 31 is cleared.
- **Always spawns in melee form.**
- **Changes form every 10 ticks (6.0 s)**, always to one of the *other two*
  styles — never the same style twice in a row.
- `attackrate = 4`, so it lands **exactly two attacks per form**. 10 ticks is also
  3 attacks from a 3-tick weapon, 4 from a 2-tick weapon; a player's attack is
  **cancelled** on the tick it changes form.
- Wrong style: reflects the damage onto the attacker **and heals itself for it**.
- Off-prayer it hits up to **70**; correctly prayed, 17 (melee is fully blocked).

### 8.6 Tick-by-tick — Nylocas

```
T = 0     First player crosses. cycle = T mod 4 as observed on entry.
          wave = 0; next_spawn_tick = first tick where (T mod 4) == 0 after T=0
                                      -> in practice T = 4 with an optimal entry.

each tick:
    +0    cycle tick = T mod 4.
    +0    if cycle tick == 0 and wave < 31 and T >= next_spawn_tick:
              if room_nylo_count >= cap(wave):
                  ROOM-CAP STALL: log it, retry at T+4.
              else:
                  wave += 1;
                  spawn every slot of nylocas_waves.md[wave] on its lane tile,
                  each as `incoming` or `fighting` per the aggro flag, each with
                  its flicker rotation armed;
                  next_spawn_tick = T + naturalStall[wave];
                  (Hard Mode: on waves 10/20/30 also spawn Prinkipas 10803 (which
                   becomes 10804/10805/10806 by form) and force naturalStall = 16.)
    +0    for each nylo: if it has just passed its lane's halfway tile and has a
              flicker rotation, switch to rotation[1]; 2 ticks later switch to
              rotation[2].
    +0    for each nylo: age += 1; if age == 52 -> detonate (seq
              top_spider_*_death_detonate, graphics 1565-1567, sound 3294),
              damaging players within its radius, then despawn.
    +0    pillar-bound nylos path to their assigned pillar and attack it every
              3 ticks; aggro nylos path to a player and attack every 3 ticks.
    +0    a pillar reaching 0 hp: loc 32862 -> 32863 -> 32864, seq
              nylocas_pillar_precollapse 8073 / collapse 8074, sound 3969;
              up to 50 damage to the whole room; every nylo that was attacking it
              retargets a player. Fourth collapse -> kill the entire team.

after wave 31 is spawned AND every nylo is dead:
    +0    room enters cleanup; the pillar health bar is replaced by the boss bar.
    +k    Vasilias 8354 lands in the centre.               [MEASURE M8: the delay
              from last-nylo-death to boss landing.]
    +0    it becomes 8355 (melee) and the 10-tick form clock starts.

each 10 ticks thereafter:
    +0    pick a style != current; transmog to 8355/8356/8357; interrupt every
          player's attack; the correct prayer changes.
    +0/+4 two attacks land inside the window, 4 ticks apart.
```

### 8.7 Mode deltas

**Hard Mode**: every regular nylo behaves like Vasilias — wrong-style attacks
reflect. Three **Nylocas Prinkipas** (npcs **10803–10806**, HP 400/350/300, **size
3**, `attackrate` 4, counts as **3** toward the cap) spawn on waves 10, 20 and 30
with a forced 16-tick stall. Like Vasilias it is four npc ids, one per form.
Vasilias's ranged attack hits **everyone within 2 tiles of its target**, and its
magic attack **bounces through the whole team** unless everyone is on one tile
(the "death dot"), ignoring prayer and defence. **Corrected against the Wiki
while implementing it:** the bounce carries *the same damage the target took*
rather than a fresh roll per player, and the 2-tile rule is a **discount for
standing close** — "reduced by 50% if standing within two tiles of the target" —
not a penalty for standing far. There is no "increased beyond"; beyond two tiles
is simply the full hit.

**Entry Mode**: same 31 waves and the same failure condition, but ~20 % health on
everything. The Vasilias colour-switch interval is **the same 10 ticks** as every
other mode — the Entry Mode page states that figure outright, this page's own
"takes longer" sentence is a numberless comparative, and the cache shows no
per-mode difference in the boss records at all (M9, closed; see
[`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md)).

Entry hitpoints scale the **opposite way** to Normal and Hard, which matters more
than the interval did: Normal and Hard drain a 5-man figure *down* for smaller
parties, Entry multiplies a **per-player unit up** by party size (Vasilias 360 ×
scale, so the Wiki's 1440 is the 4-player figure). The wave nylocas are the
exception inside the exception and stay **flat** at 2 / 3 (M19).

---

## 9. Room 4 — Sotetseg

Region 13123 (overworld), area (3271, 4304) 17 × 30; the shadow realm is region
**13379 on plane 3**. Sotetseg stands immobile in the north of a **14 × 15** arena.

### 9.1 Stats

HP **3000 / 3500 / 4000** for ≤3 / 4 / 5 players, identical in Hard Mode. **Entry Mode is
the other direction — 560 per player** (the cache's `stat4` on the `_story` record), so the
Wiki's 2240 is the four-player figure [M19]. Level 995. Defence can be drained
to a floor of **100**, and it is **restored to full after each maze**, which is why
the team assigns special attacks in a 1-2 / 1-3 / 2-3 / backup pattern. It is a
dark beast but **does not count for a Slayer task**.

**Attack speed 5 ticks** (blert `SOTE_ATTACK_SPEED`).

### 9.2 Attacks

**Melee** — seq `tob_sotetseg_attack_melee` **8138**, sound 3540. Up to 45 (22
prayed). Available only when a player is in melee range, and **rolled** even then
— §9.4's "roll melee", and Near-Reality's
`if (!isWithinMeleeDistance(this, target) || Utils.randomBoolean()) magic else melee`,
i.e. one attack in `^tob_sote_melee_roll`. Being next to him is a licence to melee,
not an obligation: forcing it meant a team standing on him never took a ball and
therefore never saw a death ball. **The hitsplat lands one tick after the attack**,
unlike almost every other NPC melee, and it is **not tick-eatable**.

**Magic ball** — seq `tob_sotetseg_attack_ranged` **8139**, projectile
`tob_sotetseg_maging` **1606**, sound 3539.

- A small red projectile at the primary target. Blocked entirely by Protect from
  Magic.
- **On impact it splits into two more projectiles** aimed at other players: one
  **red** (magic, spotanim 1606) and one **grey** (ranged, spotanim
  `tob_sotetseg_ranging` **1607**), each blocked by its matching prayer.
- Damage up to 50 as a *successful hit*. **Failing to pray disables the victim's
  protection prayers for 3 seconds (5 ticks)** — Retribution, Smite and
  Redemption still work during that window.
- Not tick-eatable up close; is tick-eatable at range.

**Death ball** — projectile `tob_sotetseg_sharedattack` **1604**, impact 1605,
hum 4001, message *"[name] has discovered a large ball of energy coming their
way…"*.

- Fires **after 10 magic attacks**.
- Up to **188** damage scaled by party size; **split among every player inside the
  3 × 3 centred on the target**. With two or more players alive and nobody
  sharing, it is a guaranteed kill (121+).
- **Tick-eatable** — the reliable cue is the second attack animation starting.

### 9.3 The shadow maze

At **66.6 %** and **33.3 %**, one player is chosen (*"Sotetseg chooses you…"*,
seq `tob_sotetseg_shadow_portal` 8142, sound 3963) and pulled to the shadow realm;
everyone else is teleported to the far end of the arena. **Sotetseg's attacks deal
no damage during the maze.**

- Grid **14 wide × 15 high**. Overworld origin **(3273, 4310, 0)**, underworld
  origin **(3354, 4311, 3)**.
- Ground objects: **33033** disabled, **33034** inactive, **33035** active/red.
- The chosen player sees a randomly generated red path and must reach the portal.
  They take **1–3 damage every 7 ticks (4.2 s)** while in the realm.
- The overworld team sees **only the tile the chosen player is standing on**, lit
  red (`tob_sotetseg_tile_glow` 8143), and must walk the same path.
- **Stepping on a wrong tile ("ragging") deals `6.67 % of current hitpoints + 15`
  per tick** (+11 in Entry Mode) to nearby players.
- Once anyone steps onto the **fourth row**, a **tornado** (`tob_sotetseg_creeper`
  8389) spawns and follows the path, dealing heavy damage to anyone it catches.
  Stepping back to the third row despawns it. The tornado does not appear for the
  maze runner unless they are solo.
- **The maze runs its own 4-tick cycle**: every 4 ticks the game checks whether
  anyone is still on the grid, and despawns the maze if not. This is the mechanic
  behind "off on 3" — clicking off the second-to-last row on cycle tick 3 puts you
  off the grid on tick 0, the same tick the maze despawns, so any rag damage is
  nulled.
- After the maze, **Sotetseg's Defence is restored to full**.

### 9.4 Tick-by-tick — Sotetseg

```
T = 0     First player crosses. Sotetseg is 8387 (idle) and becomes 8388.
          attack_clock = 5.  magic_attacks_since_ball = 0.

every 5 ticks (attack tick):
    if any player is in melee range of the chosen target:
        roll melee:
            seq 8138, sound 3540; hitsplat lands at +1; up to 45 (22 prayed);
            NOT tick-eatable.
    otherwise (or on the magic roll):
        seq 8139, sound 3539; launch projectile 1606 at the primary target.
        magic_attacks_since_ball += 1.
        on impact:
            up to 50, blocked by Protect from Magic; if unblocked, disable the
            victim's protection prayers for 5 ticks.
            pick up to two other players; launch one 1606 (magic) and one 1607
            (ranged) at them; same damage and same prayer-disable rule.

    if magic_attacks_since_ball == 10:
        magic_attacks_since_ball = 0;
        DEATH BALL: message to the target; launch projectile 1604, slow;
        on impact: up to 188 (party-scaled) split evenly among every player in
        the 3x3 around the target; tick-eatable.
        (Hard Mode: two balls at two targets.)

on first reaching 66.6% and 33.3% health (of the SCALED pool - `npc_basestat` is
the five-man figure at every scale, so measuring against it fires both mazes early
in any party below five and in Entry Mode):
    +0    seq 8142, sound 3963. Choose one player (all but one, in Hard Mode);
          teleport them to region 13379 plane 3 at (3354,4311); teleport everyone
          else to the far end of the overworld arena.
    +0    generate the maze path; place ground objects 33034/33035.
    +0    Sotetseg becomes 8387 and stops dealing damage.
    every 7 ticks while a player is in the realm: 1-3 chip damage to them.
    every tick: mirror the chosen player's tile as a red 33035 in the overworld.
    on the first step onto row 4: spawn tornado 8389 on the path start.
    on stepping onto a non-path tile: 6.67%*currentHP + 15 per tick to nearby
          players (11 in Entry Mode).
    every 4 ticks: if nobody is on the grid, despawn it and end the maze.
    on maze end:
    +0    return everyone to the arena; Sotetseg becomes 8388;
          restore its Defence to base; resume the attack clock.
                                                     [MEASURE M10: the tick gap
          between maze end and the first post-maze attack.]

on death: seq 8140, sound 3286. Supply chest #2 becomes available.
```

### 9.5 Maze generation

**[M11 is closed.]** See §9.7 and [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md): the trainer's
skeleton is confirmed on 183 measured mazes, and the one thing it gets wrong is a rate —
20.0 % of turns carry no lateral move where its own clamped-uniform draw gives 11.3 %. The
implementation is the skeleton below plus a 9.8 % explicit skip.

The path is randomly generated per maze. A community simulator that reproduces the
game's generator and movement rules exists at
<https://devqhp.github.io/osrs/sotetseg/> and accepts an 8-number seed
(the Wiki's example is `7 10 12 11 12 7 11 12`), which suggests **the path is 8
segments over the 15 rows**. The exact generator is **[MEASURE M11]**; a plausible
first implementation is a random walk from a random column on row 1 to the portal,
one row per step, with the column changing by at most one per row — but that must
be validated against the simulator before it is trusted.

### 9.6 Mode deltas

**Hard Mode**: **all but one** player goes into the shadow realm and the maze is
divided among them by orb order; the tornado spawns inside the realm once the
lowest-orb-order player passes row 3, and spawns in **both** worlds if the
overworld player passes row 3 first; **two** death balls per cast.

**Entry Mode**: the death ball deals 15 solo and ~80 in a group; rag damage is
`6.67 % + 11`.

### 9.7 Near-Reality parity pass — 19 August 2026

Reference:
`RSPS-NEAR-REALITY/near-reality-server-main/plugins/excluded/theatreofblood/.../room/sotetseg`
— `SotetsegRoom.kt`, `ShadowRealmRoom.kt`, `npc/Sotetseg.kt`, `npc/BallAttack.kt`,
`npc/RedStorm.kt`, `npc/ShadowRealmPhase.kt`, `object/Portal.kt`. It is the only
complete Sotetseg implementation in the sources, maze included, and it is
secondary to the Wiki everywhere the two state the same fact.

**Seven divergences fixed.** Every one of them left the fight *running*, which is
why none had been noticed.

1. **His target was the lowest player slot, all fight, every fight.** `huntall`
   fills its result in player-slot order and nothing shuffles it, so
   "act on the first thing the hunt returns" is not a random target — it is a
   fixed one. Near-Reality re-rolls with
   `Utils.getRandomCollectionElement(room.validTargets)` on every `processNPC`.
   Both the auto and the death ball now pick by roll (`~tob_sote_target_count`
   then an index; Hard Mode's two balls walk a ring so they cannot collide).
2. **Melee was forced at range 1**, so a team standing on him could not be
   balled and therefore never saw a death ball. It is a coin flip — see §9.2.
3. **The ricochet excluded the victim's TILE rather than the victim.** Testing
   `coord ! $impact` also excluded everyone standing *on* the victim, and a
   stacked team is the ordinary shape of this room because stacking is what the
   death ball is answered with. Three people on one tile took no ricochet at all
   between them. Near-Reality's exclusion is `if (m == target) continue`.
4. **The two ricochets went to fixed players** for the same slot-order reason —
   the style roll was already random, the recipient roll was not, so two of a
   five-man could go a whole fight without ever being ricocheted at.
5. **The maze thresholds measured `npc_basestat`**, which is the five-man 4000 at
   every scale. A three-man Sotetseg is 3000 current *below* a 4000 base
   (`~tob_rescale_boss`), so 66.6 % of the base is 88.8 % of that team's fight
   and 33.3 % is 44.4 %. Both mazes fired early at every scale under five and in
   Entry Mode, where the gap is 560 against 4000. Near-Reality reads
   `hitpointsAsPercentage`, which is against the real maximum. **`::tobmazearm`
   had the same bug**, which is why the harness had always opened a maze and
   stopped the moment the implementation was fixed — a probe that agrees with
   the defect it exists to catch.
6. **The room pushed no boss health bar at all.** Every other room in this raid
   pushes one every tick; through the whole Sotetseg fight the HUD went on
   showing whatever the Nylocas room had left in `^tob_var_hud`. `~tob_sote_hud`
   pushes it, and pushes the *disabled* style while the maze runs —
   Near-Reality's `healthBarType get() = if (isMazePhase) DISABLED else REGULAR`,
   the same style Xarpus already uses for his feeding phase. Readable on
   `::tobsotestate` as `hud=`.
7. **The tornado's damage and the realm's chip graphic** — 35–45 (M45 above) and
   spotanim 1608 `tob_sotetseg_drain`, which Near-Reality plays on the runner
   every time the chip lands. He also now faces south for the maze
   (`faceDirection(Direction.SOUTH)`), re-asserted after the `npc_changetype`
   that would otherwise drop it.

**Five things deliberately NOT taken from it**, because the Wiki or a
measurement outranks a reference server:

- **The maze generator's row step.** Near-Reality advances 2 *or* 4 rows per
  turn; the devqhp trainer, reconstructed from real player-shared mazes,
  advances 2 always. This is M11 and it is still open — but ours is the
  empirical reconstruction, so it stays. The two agree on everything else
  (14 × 15, `max_x_change = 5`, horizontal runs joined by straight verticals,
  advance-only).
- **The death ball's damage.** Near-Reality makes it
  `70 + 12 × (alive − in-range)`, split among the in-range; the Wiki gives
  "up to 188 (scaling with party size)" and "a guaranteed kill (121 +)"
  unshared. M44's table is kept.
- **The rag damage.** Near-Reality: `Utils.random(10, 25)`. Wiki:
  `6.67 % of current + 15`. Wiki kept; its radius is corroborated (M46).
- **No maze below two players.** `ShadowRealmPhase.shouldInitiate` returns false
  for `validTargets.size < 2` under a `// TODO handle solo`. Solo Sotetseg has a
  maze.
- **Its tornado is shadow-realm-only, and cannot hit the runner** — `RedStorm`
  skips `room.player`, who is the only player in that realm, so the storm is
  inert there. §9.3's rule is the Wiki's: it chases the *arena* team, and
  reaches the runner only in a solo or in Hard Mode.

### 9.8 Research pass — the constants against the log

Same day, immediately after §9.7: every `^tob_sote_*` constant and every damage
figure walked against [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md), which is the
tree's measured record. Three findings had been **closed in that log for some
time and never carried across**, which is a distinct failure mode from a wrong
guess — the answer was written down and the tree went on using the placeholder.
See §9.7's list for the Near-Reality half; this is the measured half.

| Finding | Was | Is |
|---|---|---|
| **M10** — first post-maze attack is 1 tick after re-activation (26 mazes, 25 of them exactly 1) | a full 5-tick period, tagged in-comment as "unmeasured" | `^tob_sote_post_maze_ticks = 1` |
| **M10** — he can attack *on* the maze proc tick | the threshold check ran first and swallowed that attack | the attack resolves first; delayed hits are then nulled by `~tob_sote_maze_nulls_hit` |
| **M11** — 20.0 % of turns carry no lateral move (183 mazes) | 11.3 %, the clamped-uniform draw alone | `^tob_sote_maze_skip_permille = 98` in front of it |
| **M19** — Entry scales *up* per player | 560 flat at every party size, so a four-man Entry Sotetseg had a quarter of his health and never reached the second maze | `multiply(^tob_sote_hp_entry, scale)` at the call site |

Verified against the log and left alone: attack speed 5 (cache `attackrate` on
8388, and blert's `SOTE_ATTACK_SPEED`); the maze grid 14 × 15 with origins (9, 22)
plane 0 and (26, 23) plane 3, both settled by counting the cache's own 210 ground
decorations [M25]; `max_x_change = 5` and the `[1, 13]` start column, both
corroborated by the corpus; the HP table 3000/3500/4000; the 5-tick prayer
disable, 45/22 melee, 50 projectile, 10-attack ball counter, 7-tick chip, 4-tick
despawn cycle and `6.67 % + 15` rag, all Wiki; and the five sound ids, all
confirmed against `all.synth.compack` (3540 melee, 3539 cast, 4001 death-ball hum,
3963 shadow-realm teleport, 3286 death). The two impact sounds the cache names for
this fight and nothing was playing — **3996** `tob_sotetseg_fireball_player_hit`
and **4015** `tob_sotetseg_ricochet_player_hit` — are now played at the two
arrivals they are named for; Near-Reality plays 4015 at exactly that moment.

Two constants are read by nothing and now say so at their definition rather than
looking live: `^tob_sote_ball_max` (superseded by the per-scale table it
documents) and `^tob_sote_defence_floor` (the Wiki's drain floor of 100 — every
drain in this tree calls `npc_statsub` straight from its own spec script, so
there is no shared seam to clamp in, and honouring it is a raid-wide change).

Gates: `::tobrun` (`~tob_st_sote_research`, `~tob_st_sote_tornado_damage`,
`~tob_st_sote_ball_ring`), `::tobmazerate` (the M11 rate, 7000 generated turns
against the corpus CI — its own debugproc because `::tobrun` has no instruction
budget left), and the `ToriRSServer --selftest` shadow-maze stanza, which now
exercises the corrected threshold. All proven to fail by mutation.

---

## 10. Room 5 — Xarpus

Region 12612, area (3162, 4379) 17 × 17. Three phases with three different clocks.

### 10.1 Stats

| | ≤3 | 4 | 5 |
|---|---:|---:|---:|
| Normal | 3750 | 4375 | 5000 |
| Hard | 4500 | 5250 | 6000 |
| Entry | **520 per player** (cache + Wiki; blert's 680 is stale) | | |

The Normal ladder is the **cache's own `stat4` (5000) and the Wiki's infobox**,
scaled 0.75 / 0.875 / 1.0 — the same ladder the Hard figures follow off 6000.
blert says 3810 / 4445 / 5080, which is that ladder off a base of 5080 and is
not what either the cache or the Wiki carries. Entry is 520 **per player**
(§M19), not a flat 680.

Level 960. Defence **250** in Normal, lowered to **200** in Hard Mode. Ranged
defence +160 across the board; **no melee defence** — which is why a scythe is the
weapon of choice and why the melee tick-dance in §10.4 is worth learning.

Npc ids: `tob_xarpus_static` 8338 (pre-fight) → `tob_xarpus_feeding` 8339 (P1) →
`tob_xarpus_combat` 8340 (P2/P3) → `xarpus_death` 8341.

### 10.2 Phase 1 — Recovery

Xarpus starts at **75 %** health and does not attack. He unearths **exhumed**
(ground object **32743**, seqs `tob_xarpus_exhumed_start/loop/end` 8064–8066,
sounds 3230 open / 3995 close) which fire green orbs (`tob_xarpus_exhumed_energyorb`
**1550**) at him, healing him (`tob_xarpus_absorb` 8060, sound 3956).

- **Standing on an exhumed stops it healing him** for as long as you stand there.
- The phase, by number of players present — **measured over 391 exhumeds in 31
  recorded rooms** ([`TOB_RESEARCH.md` §M12–M15](../../archive/2026-08/TOB_RESEARCH.md)), every
  scale matching OpenOSRS' `XarpusHandler` exactly. **Four numbers move with
  party size, in three different directions:**

| Players | 1 | 2 | 3 | 4 | 5 | 3 (Hard) |
|---|---:|---:|---:|---:|---:|---:|
| Exhumed | 7 | 9 | 12 | 15 | 18 | **16** |
| Spawn cadence (ticks) | 12 | 8 | 8 | 4 | 4 | 4 |
| Heal per orb | 20 | 16 | 12 | 9 | 8 | 12 |
| Open for (ticks) | 11 | 11 | 11 | 11 | 11 | **9** |

  The first one rises on room tick 8–11 whatever the cadence is. A **Hard Mode
  trio gets more exhumed than a regular four-man**, on the fastest cadence and
  with the shortest cover window. The Wiki gives different figures in two places
  and both are wrong; see §15. **M12–M15 are all closed.**
- An uncovered exhumed fires an orb **every tick, from three ticks after it
  rises** — not "more than once" as a figure of speech but eight orbs each if
  nobody covers it. That is what makes `Perfect Xarpus` ("without letting an
  exhumed heal Xarpus **more than twice**") a real constraint rather than a
  formality: the third orb lands 5 ticks after the exhumed appears.
- The number absorbed permanently scales two later numbers: the P2 poison damage,
  and the P3 retaliation damage (§10.5).
- Phase 1 ends when the exhumed budget is exhausted — but **not immediately**.
  Phase 2 opens **9 ticks after the last exhumed despawns** in every recorded
  raid (trio: last rise 97 → despawn 108 → P2 at 117; four-man: 64 → 75 → 84),
  and the first spit is 7 ticks after that. The npc changes 8339 → 8340 and he
  **stands up with the health he ended P1 with**.

### 10.3 Phase 2 — Poison

Clock, from blert: **the first spit is 7 ticks after the phase starts, then every
4 ticks.**

- Seq `tob_xarpus_attack_ranged` **8059**, projectile `tob_xarpus_acidspit`
  **1555**, splash 1556, ground object **32744**, sounds 3290 / 4005.
- The spit is aimed at a player chosen by **orb order**, lands on one tile, and
  splashes a **3 × 3**. The **first** player's splat chains to the next player in
  order; the rest chain to the next **two**.
- **The 3 × 3 is the damage area, not nine objects.** What lands is ONE
  `Acidic miasma` (32744) on the tile the orb hit, rotated by which quadrant of
  the room it fell in, and everything within one tile of it takes the hit —
  Near-Reality's `poisonNearbyPlayers` is `withinDistance(splat, 1)` over a
  single `WorldObject`. Placing a loc on all nine tiles fills the arena with a
  chequerboard the live game never shows.
- **The arcs.** The spit leaves his body high and lands ON the floor
  (start 80 → end 0, 40°, 60 cycles + 5 per tile); a chained splat is thrown from
  the puddle that just landed, so it starts low and is lobbed harder (10 → 0,
  60°). The exhumed's heal orb is the mirror image and is **fast**: ground → 80
  at 60°, 30 cycles plus one per tile — about one tick across the arena, where a
  flat 8-cycles-per-tile shot took three and read as a bubble drifting sideways.
  All four are Near-Reality's `Projectile` figures, converted from its degrees to
  the client's 64-per-right-angle units.
- If every player is on the same tile, or only one player is present, the splat
  goes to a **random uncovered tile**.
- A poisoned tile is **permanent for the rest of the fight**. Standing on or
  crossing one deals **4–8 base damage per tick**, scaled up by the fraction of
  exhumed that healed him. Crossing (rather than stopping on) one produces a
  **delayed** hit.
- Standing **underneath** him triggers a pebble stomp: light damage every tick,
  and it **interrupts his poison attack**.

### 10.4 Why 4 ticks matters

Xarpus is a 4-tick monster and the scythe is a 5-tick weapon, so a melee player's
step-back cycle desynchronises by one tick every three attacks. The community
notation for this is:

```
1) swing while running in
2) swing after moving close
3) swing while running away        <- the recognisable one
4) the missed hit                  <- 5.33t if you step back; 5t if you rag a tile
```

Deliberately poisoning ("ragging") one disposable tile on step 4 buys the tick
back. Nothing in the server has to implement this — but the server must be
**tick-exact enough that it works**, which makes it a good acceptance test.

### 10.5 Phase 3 — Counter

At **25 %** health (22.5 % in Entry Mode) he screeches (overhead text; sound
4007), stops spitting, and stares at one quadrant at a time.

- **He turns every 8 ticks** (blert `TICKS_PER_TURN_P3`).
- **He never looks at the same quadrant twice in a row.**
- Attacking him **from the quadrant he is facing** makes him retaliate with an
  unblockable poison hit of base **50–75 per hitsplat**, scaled up by 40 % of the
  relative stat uplift the exhumed gave him. A multi-hit weapon therefore takes
  that hit once **per hitsplat** — which is why a scythe swing into his gaze is
  usually fatal.
- 8 ticks = **2 swings of a 4-tick weapon, 4 of a 2-tick weapon, and 1-or-2 of a
  5-tick weapon** — the "22121" cycle players talk about is the repeating
  scythe-swings-per-turn pattern that falls out of 5 into 8.

### 10.6 Tick-by-tick — Xarpus

```
T = 0     First player crosses. Xarpus 8338 -> 8339. He is at 75% health.
          exhumed_budget = table above by players present.
          PHASE 1.

while exhumed_budget > 0:
    +9    the FIRST exhumed rises - room tick 8-11 in every recording, whatever
          the cadence is - then one every cadence(scale) ticks: 12 solo, 8 at
          two or three, 4 at four or five, 4 in Hard Mode. Ground object 32743
          at a pseudo-random arena tile, seq 8064 then 8066 loop, sound 3230.
    while the exhumed is open and NO player stands on its tile:
        EVERY TICK from spawn+3: fire projectile 1550 at Xarpus; he plays 8060
        and heals by heal(scale) - 20/16/12/9/8, inverse to party size.
    +11   the exhumed closes (seq 8066, sound 3995); exhumed_budget -= 1.
          (NINE ticks in Hard Mode, not eleven.)

when exhumed_budget hits 0 and the last exhumed has despawned:
    +9    npc 8339 -> 8340, seq `tob_xarpus_fly_up` 8061. PHASE 2.
    +7    FIRST SPIT.
    then every 4 ticks: SPIT
        +0  seq 8059; pick the target by orb order; launch 1555 at their tile.
        +n  land: ONE ground object 32744 on the locked tile, sound 4005, and
            the 3x3 around it takes the hit; chain to the next
            player (first target) or the next two (subsequent targets); if all
            players share a tile or only one is present, pick a random uncovered
            tile instead.
        every tick a player is on/crossing a poisoned tile: 4-8 base damage scaled
            by absorbed exhumed; a crossing produces a delayed hitsplat.
        every tick a player is under him: pebble stomp damage; cancel the next spit.

on first reaching <=25% health:
    +0    SCREECH: overhead text, sound 4007. PHASE 3. Stop spitting.
    +0    face a quadrant. next_turn = T + 8.
    every 8 ticks: face a different quadrant (never the same one twice running).
    whenever a player attacks him from the quadrant he faces:
        retaliate: unblockable poison hit, base 50-75 PER HITSPLAT of the
        incoming attack, scaled by 0.4 x (stat uplift from exhumed).
        (Hard Mode: instead of the fixed rotation, he immediately turns to face
         the quadrant he was last hit from.)

on death: seq 8062 then 8063, sound 3549. A Dawnbringer spawns by the exit door
and one player must pick it up before Verzik.
```

### 10.7 Mode deltas

**Hard Mode** (10770–10773): as the fight starts he **poisons the outer two rings
of the arena**, sparing only the six tiles by the entrance — leaving a 3-tile
working radius; his Defence drops to 200 to compensate; in P3 he faces the last
quadrant he was hit from instead of rotating. And phase 1 is harder in three
measured ways at once (§10.2): **a trio gets 16 exhumed** rather than 12 — more
than a regular four-man — on the **4-tick cadence** rather than 8, each **open
for 9 ticks** rather than 11. Its healing pool, 16 × 12 = 192, is deliberately
larger than any regular scale's ~140.

**Entry Mode** (10766–10769): screech at 22.5 %; protection prayers have no effect
at all in this room, so prayer points can go into offensive prayers.

---

## 11. Room 6 — Verzik Vitur

Region 12611, area (3154, 4302) 28 × 21. Three phases, three clocks, and the only
room with no barrier — the fight is started by **talking to Verzik**.

Her **magic defence is computed from her Defence level, not her Magic level**
(like the Ice Demon), in every phase, and **her Defence cannot be lowered** in P2
or P3 — a godsword special produces the message *"Verzik Vitur absorbs the defence
reduction!"*.

### 11.1 Phase 1 — the throne

Npc `verzik_initial` 8369 → `verzik_phase1` **8370** → `verzik_phase1_to2_transition`
8371. HP **1500 / 1750 / 2000** for ≤3 / 4 / 5 players. Defence lowered to 20 for
this phase.

- **She attacks every 14 ticks (8.4 s)** (blert `P1_ATTACK_SPEED`). Seq
  `verzik_phase1_attack_magic` **8109**, projectile 1580, impact 1581/1582.
- The attack deals up to **137**, halved to 68 by Protect from Magic, and **cannot
  be tick-eaten**.
- **A pillar absorbs it**: one attack is launched at *each pillar that is hiding a
  player*, and several players behind one pillar cost the pillar only one hit.
  Pillar npcs `verzik_pillar_npc` 8379; collapse 8377, rubble 8378, seq 8052/8104,
  sounds 3291 hit / 3969 collapse. A collapsing pillar deals up to **70** (50 in
  Entry), knocks players back and stuns them.
- **Damage to her is capped**: 10 per hitsplat with melee, **3** with ranged or
  magic. The cap is per hitsplat, so multi-hit weapons are strictly better.
- **The Dawnbringer is exempt** from both the cap and the accuracy roll: its
  special attack deals **75–150** magic damage (avg 112.5) and always hits, even at
  −64 magic attack bonus. Teams pass it along in orb order.
- The phase opens with **4 free attacks from a 4-tick weapon or 3 from a 5-tick**
  before the first pillar hide, then **2 attacks per 14-tick window** thereafter.
- When the shield breaks she leaves the throne and **every remaining pillar
  collapses**.

### 11.2 Phase 2 — the harness

Npc `verzik_phase2` **8372**. HP **2437 / 2843 / 3250** for ≤3 / 4 / 5 players —
a fresh bar, not a continuation of P1's. Defence raised to 200.

**Clock, from blert:**

| | Ticks |
|---|---:|
| Attack speed | **4** |
| First attack after the phase starts | **+3** |
| First attack after a reds spawn | **+12** |
| Attacks between reds spawns | **7** |
| Minimum attacks between lightning ("zap") | **4** |
| Minimum attacks between Athanatos ("purple") | **16** |

**Urnbomb** (the auto) — seq `verzik_phase2_attack_magic` **8114**, projectile
`verzik_phase2_ranged` **1583**. Thrown at **every player's current tile**; up to
44 (22 with Protect from Missiles); **damage is calculated on impact**, so simply
stepping off the tile dodges it entirely.

**Body slam** — seq `verzik_phase2_attack_melee` **8116**. If a player is in melee
range there is a high chance she slams instead: up to 45 rolled against **crush**
defence, knockback 3 tiles, 3-second stun. Standing *underneath* her instead
triggers the overhead *"There's nothing for you there!"* and an always-successful
**82** stomp. Protect from Melee stops neither.

**Lightning** — projectile `verzik_phase2_lightning` **1585**, seq 8115. Fired on
the 5th attack (min 4 between). Bounces between players up to four times; if it
passes **through Verzik** she takes 15–20 with no accuracy roll; if it bounces four
times without doing so, or the target has no neighbour, that player takes up to 48
(25 with insulated boots).

**Nylocas** — the three `verzik_nylocas_*` (8381/8382/8383, 11 HP each) home in on
a player and explode for up to **46**, or 8 if popped from three tiles away, and
die on their own after about 15 s. They arrive **with the Athanatos and only with
it** — `spawnPurpleCrab(); spawnCrabs()` are two lines of one branch in Near
Reality's `secondPhase()`, on the one 8114 cast — so the Wiki's "occasionally" is
the purple's own gate (16-attack floor, 25 % roll, suppressed while one is alive)
and not a separate per-attack chance.

**Nylocas Athanatos** — `tob_verzik_phase2_armourednylocas` **8384**, arriving as
the slow purple projectile 1586 (up to 78 on the tile it lands). It heals her
9–10 every few ticks; **hitting it with poison or venom** makes it absorb the
poison and deal up to **70 to Verzik** instead. Blert enforces a minimum of **16
attacks between purples**; the Wiki's rule of thumb is "after every third lightning
ball there is a 25 % chance, suppressed while an Athanatos is alive".

**Phase 2.5** — at **≤ 35 %** health she stops attacking and summons **two
Nylocas Matomenos** (`tob_verzik_phase2_bloodnylocas` 8385, HP 200/175/150) to her
left and right, seq `verzik_phase2_heal` **8117**.

- **During the summon animation all damage dealt to her heals her instead** — the
  first ~3 seconds.
- The reds clock takes over: her next attack is **12 ticks** after the spawn, and
  the next reds come **7 attacks** later.
- She now prefers an **AoE blood spell** (projectile 1591, impact 1592) which
  targets one player, damages everyone in a 3 × 3 around them for up to 45, and
  **heals her for half the total damage dealt** — including damage that Protect
  from Magic blocked. Mod Ash: *"75 % chance of using a healing spell… heals her
  for half of the total."*
- Exploding nylocas and the Athanatos stop spawning; urnbombs and lightning continue.
- Any red still alive when she absorbs it heals her for its remaining health.

### 11.3 Phase 3 — the hybrid

Npc `verzik_phase2_to3_transition` 8373 → `verzik_phase3` **8374**. She takes a
general combat drain on transition (some Defence, Magic and Ranged) while her
**melee accuracy increases**.

**Clock, from blert:**

| | Ticks |
|---|---:|
| Attack speed | **7** |
| Attack speed once enraged | **5** |
| First attack after the phase starts | **+12** |
| Attacks between specials | **4** |
| Green-ball extra delay | **+12** |
| Next auto after the yellows special | **+7** |
| Next auto after any other special | **+10** |

**Autos** — ranged `verzik_phase3_attack_ranged` **8125** + projectile
`verzik_phase3_rangeproj` **1593** (stomps her front limbs, dark green swirl);
magic `verzik_phase3_attack_magic` **8124** + projectile **1594** (blue crackle).
Both up to **34**, halved by the matching prayer, and **they hit every player in
the room**.

**Melee** — `verzik_phase3_attack_melee` **8123**, animation nearly identical to
the magic one but with a different sound. On **every** attack she checks whether
her chosen tank is in melee range; if they are, there is a chance she melees
instead for up to **63 to every player adjacent to her**, unblockable. The tank
avoids it by stepping away or walking **under** her one or two ticks before the
attack.

**Aggro** — she picks **one** player and keeps them for the phase, switching only
if that player stays out of melee distance for more than **10 seconds**. The timer
resets whenever they are in range. (Hard Mode: she re-picks on **every special**.)

**The four specials, in a fixed repeating order** (blert `VerzikSpecial.next()`,
corroborated by both Wiki pages):

```
CRABS -> WEBS -> YELLOWS -> BALL -> CRABS -> ...
```

with exactly **four autos between each**.

1. **Crabs** — the same exploding `verzik_nylocas_*` as P2; **no Athanatos ever
   spawns in P3**.
2. **Webs** — seq `verzik_phase3_attack_webspin` **8127**, projectile 1601, web
   npc `verzik_web_npc` **8376** with **10 hitpoints**, sound 3973. She walks to
   the centre, becomes invulnerable and **hard** (players are knocked out of the
   way and cannot walk through her), then launches **three webs at a time** at
   players who are not sharing a tile. A webbed player is bound until a teammate
   breaks the web; if it snaps on its own it deals heavy damage. Aranea boots
   negate the damage once per 8 ticks. The DPS pattern is a clockwise rotation
   from the south attacking **once every 5 ticks** — all players must attack **on
   the same tick and the same tile**, or the laggard's webs outlive the rotation.
3. **Yellows (power blast)** — seq `verzik_phase3_attack_powerblast` **8126**,
   safe-zone graphic **1595**, projectile 1596/1598. She becomes invulnerable and
   charges; one yellow pool spawns **per living raider** (×3 in Hard Mode). Each
   pool protects exactly **one** player; two players on one pool means both take
   the hit and the pool protects neither. Missing it costs up to **80**,
   tick-eatable. **There are 7 ticks between the end of this special and her next
   auto.**
4. **Green ball** — projectile `verzik_acidbomb_projanim` **1598**, message
   *"Verzik Vitur fires a powerful projectile in your direction…"*. Deals
   **75 % of the target's Hitpoints level** (74 at 99). It can be bounced by
   standing next to another player before impact, and **cannot bounce to the same
   player twice** — doing so hits both. Redemption at low health nulls it.

**Enrage** — at **≤ 20 %** health she yells *"I'm not finished with you just
yet!"*:

- **Attack speed 7 → 5.**
- Ranged/magic max hit rises to **34**.
- **One purple tornado (`tob_verzik_creeper` 8386, graphic 1602) spawns per player
  in the room** and tracks that player. Contact deals **50 % of the player's
  current hitpoints** (minimum 5) and **heals Verzik for three times that**.
- **After a player is hit, their tornado respawns 16 ticks later.**
- A tornado also heals her if its player dies to anything else.
- Specials continue in the same order at the faster clock.

### 11.4 Tick-by-tick — Verzik

```
PHASE 1
T = 0     A player talks to Verzik and confirms. 8369 -> 8370 (seq 8053/8108).
          next_attack = T + 14.                       [MEASURE M16: the exact
          opening offset; the team gets 4 attacks with a 4t weapon before the
          first hide, which is consistent with ~14 but is not the same claim.]
every 14 ticks:
    +0    seq 8109; for each pillar that is hiding at least one player, launch
          projectile 1580 at that pillar; for every player not behind a pillar,
          launch at them.
    +n    impact: pillar takes 1 hit (regardless of how many hid behind it) OR
          player takes up to 137 (68 with Protect from Magic), no tick-eat.
    a pillar reaching 0: 8379 -> 8377 -> 8378, seq 8052/8104, sound 3969;
          up to 70 to adjacent players + knockback + stun.
    (Hard Mode: each pillar hit also drops three sets of debris within 3 tiles,
     up to 35 damage + stun.)
damage cap while the shield is up: 10 melee / 3 ranged / 3 magic per hitsplat.
Dawnbringer spec: 75-150, ignores cap and accuracy.
on shield break: 8370 -> 8371; every remaining pillar collapses.

PHASE 2
T2 = 0    8371 -> 8372 (seq 8112). next_attack = T2 + 3.
          attacks_until_reds = -; zap_cooldown = 0; purple_cooldown = 0.
every 4 ticks:
    +0    choose the attack:
              if zap_cooldown <= 0 and the roll passes -> LIGHTNING (proj 1585)
              else if purple_cooldown <= 0 and the roll passes -> ATHANATOS
                   (proj 1586 -> npc 8384)
              else -> URNBOMB (seq 8114, proj 1583 at every player's tile)
          a player in melee range instead draws a BODY SLAM (seq 8116, 45,
          knockback 3, stun 3s); a player underneath draws the 82 STOMP.
    +0    if LIGHTNING: zap_cooldown = 4 attacks. Bounce between players up to
          4 times; passing through Verzik costs her 15-20.
    +0    if ATHANATOS: purple_cooldown = 16 attacks.
    +n    urnbomb impact: up to 44 (22 prayed) ONLY to players still on the tile.
    occasionally: summon a group of exploding nylocas 8381/8382/8383.

on first reaching <=35% health:
    +0    stop attacking; seq 8117; summon two 8385 reds at her left and right.
          ALL damage dealt to her during the animation HEALS her.
    +0    next_attack = T + 12;  attacks_until_reds = 7.
    thereafter every 4 ticks, preferring the AoE blood spell:
          proj 1591; up to 45 in a 3x3 around one player; heal her for half the
          TOTAL damage including damage blocked by Protect from Magic.
    when attacks_until_reds reaches 0: absorb any surviving reds (healing for
          their remaining hp) and summon a new pair; next_attack = T + 12.

PHASE 3
T3 = 0    8372 -> 8373 -> 8374 (seq 8118 then 8119). She lands.
          next_attack = T3 + 12.  attacks_until_special = 4.
          next_special = CRABS.  enraged = false.
          Pick a tank; start the 10-second out-of-melee timer.
every attack tick (7 ticks, or 5 while enraged):
    +0    if attacks_until_special == 0:
              fire next_special; advance next_special CRABS->WEBS->YELLOWS->BALL;
              attacks_until_special = 4 (+1 for BALL and CRABS, which also
              consume the attack slot);
              WEBS/YELLOWS suspend the auto clock entirely until she re-acquires
              a target, then next_attack = tick + 7 (YELLOWS) or +10 (others);
              BALL adds +12 - attack_speed to the next auto.
          else:
              AUTO: roll ranged (seq 8125, proj 1593) or magic (seq 8124, proj
              1594); up to 34 each, halved by the matching prayer; hits EVERY
              player in the room.
    +0    on every attack tick, if the tank is in melee range and not under her,
          roll MELEE (seq 8123): up to 63 to every adjacent player, unblockable.
    -1    (one tick before the attack) is the tick the tank must have stepped
          away or under her.

on first reaching <=20% health:
    +0    overhead "I'm not finished with you just yet!"; enraged = true.
    +0    attack speed 7 -> 5; next_attack = tick + 5 unless webs are active.
    +0    spawn one tornado 8386 per player in the room, each tracking its player.
    on tornado contact: damage = max(5, currentHp / 2); heal Verzik 3 x damage;
          respawn that player's tornado 16 ticks later.
    (Hard Mode: at <=5% health, a one-time 30% heal with "You think this is over?")

on death: 8374 -> 8375 (seq 8128/8129, sound 3542); the throne collapses and the
vault opens.
```

### 11.5 Mode deltas

**Hard Mode**: P1 pillar hits drop debris; P2 urnbombs deal ~20 % more and leave a
**16-tick poison pool** dealing up to 10, and the reds explode on the next summon
if still alive; the combat nylocas **cycle melee → ranged → magic** and persist
until killed; P3 re-picks the tank on every special, the power blast strikes
**three times per player** with three pools each, and the green ball **instantly
kills** if two or more players are present and it has not bounced (damage 89/74/49
after 1/2/3 bounces otherwise).

**Entry Mode**: P1 2-4 Dawnbringer specials clear the shield; pillar collapse deals
50; everything else is proportionally weaker.

---

## 12. Loot room, rewards and drop tables

Region 12867. Verzik's death opens a trapdoor under her throne into the vault.

- **One chest per player** (varbits 6450–6454), each player able to open exactly
  their own, marked by an arrow.
- A unique roll shows a **purple aura** on the chest, as in Chambers of Xeric.
- No unique → **three rolls of the common table**.
- Uniques: `Avernic defender hilt`, `Justiciar faceguard/chestguard/legguards`,
  `Ghrazi rapier`, `Sanguinesti staff (uncharged)`, `Scythe of vitur (uncharged)`.
- Common table includes **vials of blood**.
- **Normal Mode unique chance 1/8.7 (~11 %)**; **Hard Mode 1/7.7 (~13 %)** with the
  Avernic hilt's weight reduced by 1, plus **+15 % common loot** and a further
  **+15 %** for beating the challenge time.
- Hard Mode tertiaries: elite clue 3.5/25 (scaled by individual performance),
  `Sanguine dust` 1/275, `Sanguine ornament kit` 1/150, `Holy ornament kit` 1/100,
  `Lil' Zik` 1/500.
- **Entry Mode awards 80 % less loot and cannot roll uniques or the pet.**
- Books drop per boss (Serafina's diary from Maiden, etc.) and appear on the
  vault's grand bookshelves.
- The **strategy table** shows the performance board: per-player deaths, total
  deaths, per-wave times, MVP (by damage and deaths), challenge time and overall time.
- The **scoreboard** by the entrance shows personal and global attempt/completion/
  death counts and best times.
- **Sinhaza shrouds** are claimed from the Mysterious Stranger by completion count.

---

## 13. Combat Achievements

The six `Perfect …` tasks are the tightest specification of "correct" that exists
for these fights, and each one names mechanics the server must be able to observe:

| Task | Definition (verbatim) |
|---|---|
| Perfect Maiden | *Kill The Maiden of Sugadinti without anyone in the team taking damage from the following sources: Blood Spawn projectiles and Blood Spawn trails. Also, without taking damage off prayer and without letting any of the Nylocas Matomenos heal The Maiden.* |
| Perfect Bloat | *Kill the Pestilent Bloat without anyone in the team taking damage from the following sources: Pestilent flies, Falling body parts or The Pestilent Bloats stomp attack.* |
| Perfect Nylocas | *Kill the Nylocas Vasilias without anyone in the team attacking any Nylocas with the wrong attack style, without letting a pillar collapse and without getting hit by any of the Nylocas Vasilias attacks whilst off prayer.* |
| Perfect Sotetseg | *Kill Sotetseg without anyone in the team stepping on the wrong tile in the maze, without getting hit by the tornado and without taking any damage from Sotetseg's attacks whilst off prayer.* |
| Perfect Xarpus | *Kill Xarpus without anyone in the team taking any damage from Xarpus' attacks and without letting an exhumed heal Xarpus more than twice.* |
| Perfect Verzik | *Defeat Verzik Vitur without anyone in the team taking damage from Verzik Vitur's attacks other than her spider form's correctly prayed against regular magical and ranged attacks.* |

Reading these as requirements: the server must distinguish **damage source** per
hitsplat (fly vs flesh vs stomp; blood projectile vs blood trail), must know
whether a hit was **off-prayer**, must count **per-exhumed heals**, and must record
**wrong-style attacks per player**. Design the damage path so those facts are
available, not reconstructed.

Beyond the perfects, the raid carries the full CA ladder (`Theatre of Blood`,
`Theatre of Blood: Entry Mode`, `Theatre of Blood: Hard Mode`, plus the speed and
"Theatre (Duo) Speed-Runner"-style tasks) and the accolade tiers
`Theatre of Blood Veteran / Master / Grandmaster` and
`Theatre of Blood: SM Adept / SM Speed-Chaser / HM Grandmaster`.

---

## 14. Engine gaps

> **Corrected 17 August 2026, after measuring instead of assuming.** This
> section was written during the planning pass, from the plan side, and it was
> **too pessimistic**. Three of the twelve entries were not gaps at all, and
> they were the three that were blocking everything:
>
> | Claimed gap | Reality |
> |---|---|
> | 2. Multi-player instances | Already there. `torirs_server_mapinstance.h` describes the flag bitset and the 64 int registers as *"shared by everyone in the map"*, and `map_instance_var_set/get` is the room-state primitive this raid wanted. |
> | 3. Two live instances at once | Already there. The pool is `TORIRSSERVER_MAPINSTANCE_MAX = 8`; this raid needs **two** concurrently (a room plus Sotetseg's shadow realm) because rooms are built one at a time. |
> | 6. Player stun | Already there, and already **content**: `%frozen` plus `walktrigger(magic_frozen)` — the same mechanism Nex uses to hold a player still (`skill_combat/osrs243/npc_combat_magic.rs2`). Bloat's hands and Verzik's slam want exactly this. |
>
> The lesson is the one this project keeps re-learning: a gap asserted from a
> document is a guess. Items 7, 10, 11 and 12 are likewise plain content work.
> What remains genuinely engine-side is **4** (per-hitsplat damage-source
> tagging, needed only by the Combat Achievements), **5** (over-hit damage),
> **8** (Bloat's near-side line of sight) and **9** (a hard NPC for Verzik's
> webs) — four items, none of which block a room from being built.

Things this raid needs that the server does not obviously have yet. Each is a
prerequisite, not a detail.

1. **A party system.** ToB needs a persistent, ordered, cross-player party with a
   lobby UI, a ready check, and orb-order semantics (§5.4). Nothing in the tree
   currently does this; the Zulrah/Gauntlet instances are single-player.
2. **Multi-player instances.** `map_instance_from_square` is used single-player by
   Inferno and Gauntlet. ToB needs one instance shared by up to five players,
   across seven squares, with players entering and leaving it independently.
3. **Two live instances at once** for Sotetseg's shadow realm (region 13379,
   plane 3) while the overworld instance is still running.
4. **Per-hitsplat damage source tagging** — required by four of the six Perfect
   achievements (§13) and by Maiden's "heal for the damage the splat dealt".
5. **Over-hit damage** (Maiden's blackstorm, TzKal-Zuk style): damage computed
   past the player's current health so tick-eating cannot save them. Check whether
   the Zuk work already landed a primitive for this.
6. **Prayer disable** for 5 ticks (Sotetseg) and **player stun** (Bloat flesh,
   Verzik slam and pillar collapse). The Zulrah plan noted there is no engine
   player-stun primitive; that is still true and now blocks three mechanics.
7. **Freeze with a magic-attack-bonus-scaled success chance** capping at +140 —
   Maiden's crabs.
8. **NPC line of sight with a custom near-side test** for Bloat, plus
   **LOS chaining between players** for the fly spread.
9. **A "hard" NPC** that cannot be walked through and knocks players out of its
   square, for Verzik's web special.
10. **Damage caps per hitsplat** with a per-weapon exemption (Verzik P1 / the
    Dawnbringer).
11. **Reflect-and-heal on wrong-style attacks**, plus a per-player "this player can
    no longer damage this npc" flag (nulling).
12. **A boss health bar in percent** driven by varbits 6447/6448/6449, including
    the Nylocas room's combined-pillar bar.

### 14.1 A defect found while building this — `boolean` dbrow columns

Not a ToB gap; a tree-wide one, found because `::tobrun`'s spawn census reported
`big count 0 wanted 43` on a table where 43 rows plainly said `big`.

`row_value()` in [`torirs_server_db.c`](../../../src/torirsserver/torirs_server_db.c) ends its
literal path at `out.value = atoi(expanded)`. There is **no boolean literal
handling**, so a `boolean` column written `true` parses through `atoi("true")`
to **0**. The row reads back false and nothing warns — the same silent-`atoi`
shape as the coord-literal bug already on record in this tree.

Both spellings are in use, and only one of them works:

| Table | Column | Written | Reads as |
|---|---|---|---|
| `skill_runecraft/runecraft` | `members` (`int`) | `0` / `1` | correct |
| `skill_crafting/leather/leather` | `members` (`boolean`) | `false` / `true` | **always false** — 20 rows |
| `skill_magic/magic` | `members` (`boolean`) | `false` / `true` | **always false** — 120 rows |
| `skill_thieving/doors/locked_door` | `mirror`, `gate`, `lock_inversed` | `false` / `true` | **always false** — 5 rows |

ToB's own table now writes `1` / `0` and reads `= ^true`, which works today and
needs no engine change. The other 145 rows are left alone deliberately: fixing
them means either editing four subsystems' data or teaching the parser
`true`/`false`, and the latter would flip 120 magic spells to members-only in
one commit. That is the tree owner's call, not a side effect of a ToB change.

The parser-side fix, if wanted, is small — and the *assert-don't-tolerate* rule
in `CLAUDE.md` argues for going further than accepting the literal: an
unparseable value in a typed column is a contract violation, and `atoi`
returning 0 for it is exactly the "silently produces a wrong-but-plausible
program" failure that rule exists to prevent.

---

## 15. Source conflicts register

Every disagreement found between sources. Resolve each by measurement before
shipping; do not silently pick one.

| # | Subject | Source A | Source B | Resolution |
|---|---|---|---|---|
| C1 | **Nylocas Matomenos HP** | Strategies page: *"200 Hitpoints (175 in 4-man and 150 in trios)"* | Nylocas Matomenos infobox `hitpoints1 = 100` for id 8366; blert `{75, 87, 100}` | **Use 100/87/75.** The Strategies page has conflated the Maiden crab (8366, 100 hp) with Verzik's red crab (8385, 200 hp), whose infobox value is exactly 200. |
| C2 | **Bloat first walk length** | Strategies: *"between 38 and 46 ticks"* (34–42 base, +4) | Pestilent Bloat page: *"On the first walk after 39–47 game ticks"* | Unresolved — a one-tick offset, probably an inclusive/exclusive boundary. **[MEASURE M17]** |
| C3 | **Xarpus exhumed count** | Xarpus §Phase 1: *"12 exhumed in trios, 9 in 4-man and 6 in 5-man"*, then *"After 15 exhumed have been exhausted (12 in trio)"* — self-contradictory | OpenOSRS: 7/9/12/15/18 for 1/2/3/4/5 players | **Provisionally use 7/9/12/15/18** — it is monotonic in party size and the Wiki's first figure is decreasing, which cannot be right. **[MEASURE M12]** |
| C4 | **Verzik P2 attack speed** | Strategies implies ~5 (*"Every five attacks… lightning"*) | blert `P2_ATTACK_SPEED = 4`; Entry Mode page: *"Every 4 ticks she will throw an urn-shaped bomb"* | **Use 4.** The "every five attacks" line is about the lightning cadence, not the attack speed. |
| C5 | **Verzik P2 Athanatos frequency** | Strategies: *"After every third lightning ball, 25 % chance"* | blert `MIN_ATTACKS_BEFORE_PURPLE = 16` | Both can be true — a minimum gap plus a roll. Implement blert's floor and the Wiki's roll on top. **[MEASURE M18]** |
| C6 | **Entry Mode hitpoints** | Wiki infoboxes give per-boss Entry HP (Maiden 2000) and say it scales to 20 % solo | blert gives flat, much lower Entry numbers (Maiden 500) | blert's numbers look like the solo (20 %) figures: 2000 × 0.25 = 500. Treat the Wiki value as the 5-scale base and derive. **[MEASURE M19]** **Maiden spec pass 2026-10-02:** settled by Jagex, not by the Wiki or blert: the Entry Mode Improvements newspost (1 Mar 2023) gives +90 / +80 / +70 / +60 % per extra player, so the Wiki's 2000 is the FIVE-player figure (500 x 4.0) and blert's linear x players is the pre-March-2023 rule. Rows `maiden.hp_entry_unit`, `maiden.hp_entry_scaling`. |
| C7 | **Wave 7 east lane** | Strategies/Nylocas table: big MELEE east | blert JSON and OpenOSRS: small melee east | **Use blert/OpenOSRS** — two independent code sources agree against one Wiki table cell. |
| C8 | **Xarpus P3 threshold** | Xarpus page and Strategies: 25 % | Entry Mode page: 22.5 % | Both, mode-dependent: 25 % Normal/Hard, 22.5 % Entry. |
| C9 | **Wave 30 south, second spawn** | blert JSON: `melee → ranged → melee`, so `tob_nylo_spawn` currently spawns it **melee** | Strategies/Nylocas table: `mag → rng → mel`; and the game spawns npc **8344** `tob_nylocas_incoming_magic` on that tile in **197 of 197** recorded raids | **Use magic.** Measured, not argued — see §8.4.1 for the method. This is the one cell of 120 where blert's dataset is wrong, and it matters: the tree nulls the wrong style on it. Fix it in `blert_nylocas-waves.json` (with the correction noted) and re-run `tools/gen_tob_nylo_waves.py`. |
| C10 | **Maiden stat-drain amount** | The Maiden of Sugadinti page: *"a 50% chance to drain a player's combat stats by (damage+1)/5"* | `User:Mc/Mechanics/ToB`: *"The drain amount is ~1/4 of the damage of the attack, rounded up"* | **Use `(damage+1)/5`** — the Wiki's is exact where Mc's is prefixed "~", and the two disagree materially (7 against 9 on a 36 hit). Implemented as `~tob_maiden_drain_amount` and pinned by `::tobrun`. **[MEASURE M22]** |
| C11 | **Hard Mode crab count** | Plan §6.6 and the ten documented spawn points: **all 10**, regardless of party size | Theatre of Blood/Hard Mode: *"She will also spawn all **eight** Nylocas Matomenos at every interval"* | Unresolved, left at **10**. Eight would leave two of the ten spawn points permanently unused, and the HM page's sentence reads as if written from a 4-man's perspective (8 is exactly a 4-man's normal-mode count). `^tob_maiden_crabs_max` is the one line to change if this is measured the other way. **[MEASURE M23]** **CLOSED by the Maiden spec pass, 2026-10-02 (blert, 10 Hard rooms):** neither 8 nor a flat 10: **10 at 2-5 players, 7 solo**. Row `maiden.crab_count_hard`. |
| C12 | **Which magic gets the Matomenos accuracy curve** | Strategies: *"**Ice spells** follow a special accuracy formula against matomenos"* | `~player_npc_hit_roll` is told the STYLE, not the spell, so the implementation applies the curve to all magic | Left as all-magic and disclosed at `~tob_matomenos_hit_roll`. The two sets coincide in play — nothing but a freeze is ever cast at a crab — but a spell-aware funnel would close it properly. |

---

## 16. Measurement tasks

Numbers no source in `sources/` settles. Each must be measured against live OSRS
(or a recorded raid) before it is treated as correct; until then, encode the stated
approximation and tag it in `tob.constant`.

| # | Room | Question |
|---|---|---|
| M1 | Maiden | **Closed.** First attack *animation* on room tick **9** (25 of 26 recorded rooms; the 26th started a tick late), then a flat **10-tick** cadence — 582 of 582 gaps, unbroken across all 78 crab transmogs. Neither "on the room-start tick" nor "10 ticks later": the clock is armed at room start and first fires on the 10th tick. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). **Spec pass 2026-10-02 (`encounters/maiden.tsv`):** 13 more recorded rooms (10 Hard, 3 Regular) agree: first attack on tick 9 in 12 (the 13th starts its id clock at tick 3, so its 10 is a late recorder), then 10 in every gap of the 3 Regular rooms and in all 174 Hard gaps before a crab has leaked. Our server: the clock is armed on the start tick (`::tobwhy` reads clock 18 at map_clock 10) and the first attack is at start + 9; 10 in 817 of 817 gaps over 818 attacks. Grade B. Hard Mode is NOT free-running once crabs leak: see M20. |
| M2 | Maiden | **Cooldown confirmed; roll is 1/3 or 1/4, evidence favours 1/3.** Over 608 recorded attacks the 3-attack cooldown was **never** violated, and she can throw blood on her first attack of the room. On top of it a roll: **119 of 385 eligible attacks, p̂ = 0.309, 95 % CI [0.263, 0.355]** — an interval that contains 1/3 and **excludes** the 1/4 that Zenyte's server uses (`BLOOD_ATTACK_CHANCE = 4`, gated by the same two-storm cooldown). Carry 1/3, tag 1/4 as the alternative. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). **CLOSED at 1 in 3 by the spec pass, 2026-10-02:** 3 more Regular rooms (34 eligible attacks, 11 throws) and 10 Hard rooms (188, 50) keep the cooldown exact (0 violations in 944 recorded attacks) and put the Regular roll at **130 of 419 = 0.310** (95 % CI 0.266-0.355; against 1 in 4 the one-sided binomial p is 0.003, against 1 in 3 the lower tail is 0.17). 0.30 is not excluded; 1 in 3 is carried, grade B, tolerance range. Hard Mode alone reads 50 of 188 = 0.266 (CI 0.20-0.33), not separable from it. Our server, 818 attacks: **158 of 502 = 0.315** (CI 0.274-0.355), 0 violations, blood-to-blood gaps geometric as predicted. Zenyte's 1 in 4 stays excluded. |
| M3 | Maiden | **Closed** — stated outright by `TobMistakeTracker`'s `MaidenMistakeDetector`: flight = **50 + 15·d client cycles** (d = tiles from her *hitbox*; 1 tile = 65 cycles), the two bonus splats on the furthest player are **+25 cycles** so they always activate a tick later, and the landed splat lasts **exactly 11 ticks**. `ticks = floor(cycles/30)`. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). **Spec pass 2026-10-02:** blert's `MAIDEN_BLOOD_SPLATS` carry the graphics object from the throw tick, not from its landing, so they cannot give the flight (the first-seen offset is 0 at every distance). The law stays grade D on `TobMistakeTracker` alone. Our server serves exactly it: a throw at the fight tile (17 tiles from her hitbox) flies 305 cycles (50 + 15 x 17), the two extras 330, the pool lands 10 ticks after the throw (the extras 11) and its `loc` is up for 11 ticks. **What blert does give is the aim: 72 recorded pools sit under a player at the end of T-1 only, 3 under a player at T only, 76 under both** (T = throw tick), and our server aims 14 of 14 pools at the T-1 tile of a player who moved every tick. Grade B, row `maiden.scan_lead`. |
| M4 | Maiden | **Closed.** Ten fixed slots (5 north, 5 south) each with a "scuffed" variant one tile east and one tile outward; table matches blert's constants and 462 recorded spawns. **Scale 5 uses all ten every time**; below that a **fresh uniform subset of 2 × scale** is drawn per spawn (per-slot counts χ² p ≈ 0.92). Spawn is **on the transmog tick itself** — crab spawn tick == Maiden id-change tick in 81 of 81 events. The scuff applies to the whole spawn set at once (2 of 60 events), not per crab. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). **Spec pass 2026-10-02:** 13 more recorded rooms agree on every count: 2 / 4 / 6 / 8 / 10 crabs at scales 1-5 in Normal, spawn tick = transmog tick in 78 of 78 sets, crab hitpoints 75 / 87 / 100 and blood spawn 90 / 105 / 120 by scale. **Hard is not "all ten":** 10 at 2-5 players, **7 solo** (6 of 6 sets, two rooms), so the Hard page's "all eight" is wrong and so is a flat 10 (see C11). Our server spawns 10 in a solo Hard room (measured). |
| M5 | Maiden | **Closed — 30 ticks.** Measured 29 ticks of active life per trail tile (80 % of 3 366 recorded runs; longer runs are a spawn re-covering its own trail), and Zenyte's `BloodTrail` states the constant outright — `ticks = 31`, active at 30, removed at 0, with a `resetTimer()` that restarts it on re-cover. Two sources, one off-by-one: **use 30**. The Wiki's "roughly 20–30 seconds" measures the lifetime of a *patch* under a circling spawn, not of a tile. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). **Spec pass 2026-10-02:** Hard trails never despawn: 262 of 609 recorded Hard trail runs were still open at the room's last event, against 34 of 442 in Regular. Our server: 43 of 52 closed trail runs are exactly 30 ticks and a solo Hard room ends with 97 trail tiles open and 18 closed (the pools). `^tob_maiden_blood_trail_ticks_hard` (45) is read by no script. |
| M120 | Maiden | **Hard Mode focus bonus.** "The Maiden's attacks will deal more damage after three auto-attacks on a single target" (Hard page); one narrator says the third hit deals **double**. Nothing records a Hard hit size (blert logs the attack, not the splat), so `^tob_maiden_hard_focus_bonus_pct` stays 25 as a disclosed guess; the row `maiden.hard_focus_bonus` carries 100 at grade E (the closer downgraded it from D: a narrator's sentence is not a documented video measurement, and ours carries 25). Close with a Hard recording that has hitsplats, or a frame count of a third consecutive hit. |
| M121 | Maiden | **Entry Mode: attack offset and pool damage.** No Entry room is recorded (blert holds one solo and one four-player Entry raid; both answer 404 on the event stream), so the first attack (9 after start) and the splat damage (10 per hit) are carried from Normal at grade E. The cadence 10 is the Maiden page's single "attack speed" (grade D). Rows `maiden.first_attack_entry`, `maiden.cadence_entry`, `maiden.pool_damage_entry`. |
| M122 | Maiden | **Blackstorm flight.** The cache states no projectile time and no recorder reads it: the room uses Zenyte's reconstruction, leaves her hands 4 ticks into the 5-tick animation (120 cycles) and flies 50 more, landing 5 ticks after the animation tick (measured 5 on our server: auto fired 28, hit 33). Needs a client-side `Projectile.endCycle` capture or a frame count of animation start to hitsplat. Rows `maiden.auto_launch_cycles`, `maiden.auto_flight_total`, `maiden.auto_impact_offset`. |
| M6 | Bloat | **Two of three closed, third has a lead.** **16 hands per drop**; **shadow→land is 3 ticks**, now with a first-party origin: Jagex made the shadows appear *"one cycle earlier"* (13 Jun 2018) and the hands *"take slightly longer to fall"* (21 Jun 2018), which is how a 2-tick warning became 3 — matching TobMistakeTracker's stated 3, blert's drop→splat delta of 3 with no exceptions, and Zenyte's `% 5 == 0` drop / `% 5 == 3` land; the **drop cadence is HP-gated — 6 ticks above the threshold, 4 below**, bracketed to **(34 %, 41.3 %]** and proven by one raid that did both in different walks. Down phase is ~33 ticks (Zenyte `freeze(32)`). **Stun duration:** Zenyte says **3 ticks** (`member.stun(3)`, `Entity.stun(int ticks)`) — the only figure any source gives, but it is suspiciously equal to the shadow delay two lines above it, so implement it tagged and confirm with a splat-tick→first-action capture. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). **Bloat spec pass 2026-10-02 (`encounters/bloat.tsv`):** the hurry threshold [M6b] is CLOSED at **40 %, strictly below** - highest four-tick gap at 39.60 %, lowest six-tick gap at 40.23 % over 1 596 gaps in 135 recorded rooms (`sources/blert_api/bloat_stats.txt`); the first drop of a walk falls ON the rise tick (87 of 111) and only the hard-mode clock runs on through downs. **Stun length stays OPEN, grade E, 3-5 ticks** (reference servers 3/3/5; a guide narrator "about two to three seconds" = 3.3-5 ticks); what would close it is an in-client capture of the splat tick and the first tick the player can act, or ten frame counts from two videos, and no guide video shows ten hand hits. Our server draws hands uniformly over 256 tiles; the recorder's 220 are the area without the 36 tank tiles. |
| M7 | Nylocas | **Hitpoints closed — by Jagex, not by the cache.** The 21 June 2018 newspost that cut the first 21 waves states both ends outright: *"Players in groups of five will find that the pillar has been reduced from 140 hitpoints to 130 hitpoints. A solo player will find that the pillar has been reduced from 350 hitpoints to 330 hitpoints."* So pillars **scale upwards as the party shrinks** — the only thing in the raid that runs opposite to the bosses — and the cache's `stat4=130` is the **five-man anchor**, exactly as it is for every boss. The two published points fit one line, **`hp = 380 − 50 × party`** → 330 / 280 / 230 / 180 / 130, and 2/3/4-man are that interpolation rather than measurements. Corroboration that the *slope* is real and not fitted: the Zenyte family carries `380 − partySize * 50` — this exact line — on **Verzik's** pillars while giving the nylo supports a `380 − partySize * 20` that matches nothing Jagex said; and [User:Mc/Mechanics/ToB](https://oldschool.runescape.wiki/w/User:Mc/Mechanics/ToB) independently states pillars have *"more HP in lower scales, and will scale down to 1"*. Hard and Entry keep their cache five-man anchors (150 / 155) with the same −50 step carried on, disclosed as an assumption. **Damage per swing closed too, 19 August 2026, by measurement** — `^tob_nylo_pillar_hit_max = 2` was the right *max hit* all along, but a max hit is rolled `0..max` in OSRS, so it averages **1.0**, and `~tob_nylo_chew` was rolling `add(1, random(max))` — 1..2, mean 1.5, 46 % hot. Fixed to `random(add(max, 1))`. Zenyte's big-nylo **4** is contradicted, not merely unsourced: solving the two sizes separately puts the large/small ratio at **0.91**, and since bigs are ~24 % of the bites on a collapsed support a 2× large would have scattered the collapse points far wider than the observed sd of 4 bites. The Wiki's 17/24 remain max hits against *players*. Method (§8.4, and it needed no telemetry nobody has): blert never tracks the supports, but it reports every wave nylo's position every tick, so the **bite count is geometry** — 2×2 block, two room-facing sides, 77 % of every colour's stationary ticks at chebyshev 1 — and a **collapse is visible** because everything chewing a support that falls retargets the players on that tick and it is never chewed again while the room carries on, which makes the bites it had taken *its hitpoints*. Fourteen collapses across 145 recorded rooms: **0.90 per bite, sd 1 %**, bracket 0.83–0.93. It is invariant to how fast the team killed — no clear rate is modelled, and a nylo killed mid-cycle only under-counts bites, so 0.90 is a ceiling. It also re-derives solo **330** independently and puts the first real check through `380 − 50 × party`. Implemented: `^tob_nylo_pillar_hp_step`, a scale-aware `~tob_nylo_pillar_hp`, and support npc bases re-authored to the **solo** figure because `npc_statheal` cannot raise an npc above its config base. The engine needed no new opcode (authored `hitpoints=` already reaches `base_hitpoints`); the base-vs-solo coupling is pinned by `tools/check_tob_pillar_contract.py` in the `torirsserver-scripts` build, since the opcode table is generated from the reference server and cannot be extended locally. `::tobrooms` had pinned the old flat assumption and now checks base against the solo figure *and* current against the party's figure. See [`NYLO_PILLARS.md`](../../archive/2026-08/NYLO_PILLARS.md) and [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). |
| M8 | Nylocas | **Closed.** `boss_spawn = first wave-check tick ≥ cleanup_end + 16`, i.e. four full cycles after the last nylo *despawns*, rounded up to the next cycle-0 tick. Reproduces **22 of 22** recorded raids exactly (observed deltas 16–19), and blert's own guide words it as "the start of the 5th cycle following the despawn". Keyed on despawn, not death — the death→despawn delay is itself a function of size, cause and whether it was walking. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). |
| M9 | Nylocas | **Regular closed; Entry resolved on the balance of evidence.** Vasilias always spawns **melee**, first switches **9 ticks** after spawn, then exactly every **10 ticks**, and **never repeats a style** (185 recorded switches; Zenyte independently does `ticks % 10` with `types.remove(type)`). For Entry the Wiki contradicts itself: the [Nylocas Vasilias](https://oldschool.runescape.wiki/w/Nylocas_Vasilias) page says the boss "takes longer to switch colours" with no figure, while [Theatre of Blood/Entry Mode](https://oldschool.runescape.wiki/w/Theatre_of_Blood/Entry_Mode) says it "will change colours after 10 ticks (6 seconds)" and "will never remain in the same form twice in a row". The cache backs the specific number — the `_story` boss records are structurally identical to the regular ones, same `param=attackrate,int,4` — and blert is a dead end (its entire database holds **one** Entry raid, unfinished). **Implement Entry at 10 ticks, tagged**, and soften §8's claim of a longer interval. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). | **REOPENED for Entry, 2026-10-03:** one recorded Entry raid (blert b093b327, scale 4) shows the first switch at 14 ticks and then 15, 15, 15, with 3-4 attacks per window (grade D, one raid); the value stays 10 until a second recording. Regular and Hard stay closed (14 + 4 raids: 9 then 10, 0 repeats). Table: `encounters/nylocas.tsv` `vasilias_switch_entry`.
| M10 | Sotetseg | **Closed — 1 tick, and now in the tree** (19 Aug 2026; `^tob_sote_post_maze_ticks`, and the threshold check moved after the attack so the proc tick keeps its own attack). Delayed hits are nulled while the maze runs, which that reordering makes load-bearing rather than theoretical. He flips to his inactive npc id on the maze proc tick and back on maze end; the first post-maze attack is the **very next tick** in 25 of 26 recorded mazes. The gap from his *last pre-maze* attack is 25–51 ticks and is pure noise — it tracks how fast the player ran the maze, which is why this looked open. He can also attack *on* the proc tick. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). *Restated 2026-10-03:* `sotetseg.maze_trigger_hp` (66.6,33.3, tol range over the list, so graded as "inside 33.3-66.6") failed a solo Entry room at 65.7 and 32.5, the server's hitpoints after the crossing hit; it now reads the hitpoint ratio at the proc at tol +-4 (one hit of at most 22 of 560 below the line), and the fourth launch's content_bug "the proc runs one tick after the crossing splat" is a mis-graded row, since blert's 66.7-68.2 / 33.3-34.1 is the HUD varbit before the crossing hit shows and no source states that varbit's timing, so nothing pins the proc to the crossing hit's server tick rather than the next. |
| M11 | Sotetseg | **CLOSED on 183 mazes from 440 recorded raids, and in the tree** (19 Aug 2026). The yes/no question dissolved — a skipped turn and a zero-length run lay down identical tiles — so the answer is a rate: **20.0 % of turns carry no lateral move** (CI 17.8–22.2), against devqhp's 11.3 % and Zenyte's ~45 %. Implemented as devqhp's skeleton plus an explicit **9.8 %** skip (`^tob_sote_maze_skip_permille = 98`; 0.098 + 0.902 × 0.113 = 0.200). The corpus also confirms runs on odd rows in 367 of 367, max \|Δx\| = 5, and that column 0 never starts a maze — devqhp's rule, not Zenyte's `random(0,13)`. Gate: `::tobmazerate`. Superseded text below. |
| M11 *(superseded)* | Sotetseg | **Reduced to one yes/no question.** A **second, independent** generator now exists — Zenyte's `ShadowRealmArea.generatePath` — and it agrees with the devqhp trainer on the **14 × 15 grid**, on **`max_x_change = 5`** (two independent reconstructions landing on 5 promotes it to a near-certain game constant), on horizontal runs joined by straight vertical segments, and on the path only advancing towards the far row. They disagree on exactly one thing: devqhp advances **2 rows per turn always** (so always **7 horizontal runs**), Zenyte advances **2 or 4** (so 4–7 runs). **So M11 is now: do real mazes always have exactly seven horizontal runs?** Answerable from a blert `TOB_SOTE_MAZE_PATH` corpus — keep only mazes covering all 15 rows with no gaps, and split by tick gap as well as by the `maze` index field, which read 0 on 70 of 71 events in a raid that ran two mazes and would otherwise merge them into a false refutation. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). |
| M12 | Xarpus | **Closed** — **7 / 9 / 12 / 15 / 18** exhumeds at scales 1–5 (measured, 31 rooms, matches OpenOSRS exactly), and **16 for a Hard Mode trio** — more than a regular four-man, a case no source in the plan covered. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). |
| M13 | Xarpus | **Closed — scaled, not fixed.** Spawn cadence is **12 ticks solo, 8 at scales 2–3, 4 at scales 4–5** (and 4 in Hard Mode), dead regular within a raid, first exhumed always on tick 8–11. Phase length is not monotonic: a trio is slow-drip (8t × 12), a four-man a fast burst (4t × 15). See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). |
| M14 | Xarpus | **Closed.** An uncovered exhumed fires a heal orb **every tick, starting 3 ticks after it spawns**. Heal per orb is set by scale and moves *inversely* to it: **20 / 16 / 12 / 9 / 8** for scales 1–5 (Hard trio 12). `count × heal` is near-invariant (140/144/144/135/144), which points at a fixed healing pool split across the exhumeds — so no single heal constant is correct, and it cannot be derived from his max HP (which is flat across scales 1–3 while the heal is not). See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). |
| M15 | Xarpus | **Closed — 11 ticks, but 9 in Hard Mode.** `despawn − spawn` over 391 recorded exhumeds: 11 in every regular-mode raid (327 samples, zero variance), **9 in every Hard Mode raid** (64 samples, an exact match to 4 raids × 16). OpenOSRS' `11` is right and its commented-out `18` is dead; Near-Reality's maintainer independently corrected Zenyte's 9 to **11**, landing on the measured figure. The Hard Mode figure is new and matters — a 9-tick window on a 4-tick spawn cadence. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). |
| M40 | Xarpus | The **pebble stomp**: how much damage standing underneath him costs per tick. §10.3 says "light damage" and names no figure, and no plugin models the stomp at all, so `tob.constant` encodes 1-5 and tags it. Its other half - that the stomp *interrupts the spit* - is stated and is implemented. | **Spec pass 2026-10-02 (partial, still open):** Wiki Strategies (`sources/wiki_Theatre_of_Blood_Strategies.wikitext:838`) gives an upper bound, "up to 9 damage per tick", grade D (`encounters/xarpus.tsv` `xarpus.p2.stomp_max`); the constant keeps Near-Reality's 2 hits of 2-8 (up to 16 a tick), which exceeds it. The constant's old `[M47]` tag on this block was a slip for M40 and is fixed.
| M70 | Xarpus | **How much the absorbed exhumed buff Xarpus' poison and retaliation.** Jagex: poison base 4-8 "buffed by a percentage based upon how many exhumed absorbs you missed"; retaliation 50-75 plus 40% of "the percentage uplift applied to his stats by absorptions". The uplift per absorption is unpublished; this room uses base*(100+absorbed/budget*100)/100 (poison reaches 16 at a fully uncovered phase 1, the Wiki infobox shows max hit 11 / 6 Entry). Grade E, `xarpus.p2.poison_buff`. *Restated 2026-10-03:* `xarpus.p3.retaliate_uplift` (40 %, A, exact) cannot be measured from one hit, because an Entry hit of 78 over the 38-57 base fits any buff from 37 to 105 %, so it is scoped `stat` and confirmed through the new ceiling row `xarpus.p3.retaliate_max_entry` (80 hp = 57 [M123] x 1.4 with every exhumed absorbed under this row's uplift, grade E), which takes the place of M123's proposed un-uplifted 57. |
| M71 | Xarpus | **Spit flight time.** Blert shows the splat landing 2 ticks after its spit tick at every distance (n=312 splats, 3-7 tiles; its spit tick is itself a recorder constant), this room lands it in 4 (cycles 27+60+5/tile). Needs a frame count of the spit animation against the landing, or a capture of `Projectile.endCycle`. Grade E, `xarpus.p2.spit_landing`.
| M123 | Xarpus | **Entry Mode P3 retaliation ceiling.** The Entry infobox states the floor, "38+ recoil" (wiki_Xarpus.wikitext:34), where Normal and Hard state "50+" (:116, :198) over Mod Ash's 50-75 base (:258); no source states the Entry ceiling. The room scales the whole 50-75 roll by 38/50, which keeps the floor at 38 and puts the ceiling at 57 (`^tob_xarpus_retaliate_min_entry`, tob_xarpus.constant; raid seam4). The Entry Mode page's "~50% less damage" (wiki_Theatre_of_Blood_Entry_Mode.wikitext:20) would give 38 at the top instead. Closes with a recorded Entry retaliation above 57, or a pinned Entry maximum. Proposed row `xarpus.p3.retaliate_max_entry` 57 (E). |
| M124 | Xarpus | **Which acid pool dissolves on which tick after his death.** The span is a video measurement (B_gjVdmfOrY, 60 fps: four batches one tick apart at collapse +4..+7, of 5, 8, 1 and 3 pools; 9MPHZy4sjmM shows the same progressive clear), but the batches are uneven and not obviously spatial, so each pool goes on one of the four ticks with equal chance (`^tob_xarpus_acid_dissolve_waves`, tob_xarpus.constant; raid seam7, presentation only). Closes with a recording that keeps the whole floor in view, to test placement order or distance from Xarpus. |
| M300 | All | **The wipe verdict's delay.** Near Reality fails the raid three ticks after the last raider is caged (`JailLocation.kt`); the 2022 Entry video shows the 'You have failed' line about three seconds (five ticks) after the death line (`yt_9MPHZy4sjmM` 24:05-24:13, one frame a second). Ours printed it 2 ticks after the death line (`spec_raidwide_death_entry`, row 10). Nothing in a newspost, plugin or recording states the interval. Row `raidwide.death.wipe_delay` carries 3-5 at grade E. Closes with a frame count of an Entry wipe at 60 fps, anchored on the death animation's first frame. |
| M301 | All | **How many bandages an Entry wipe pays.** The wiki Entry page says three per death (`wiki_Theatre_of_Blood_Entry_Mode.wikitext:35`); the 1 March 2023 newspost says only that 'the number of supplies depends on how much stuff you used in your previous attempt' (`newsposts/wiki_Update_Theatre_of_Blood_Entry_Mode_Improvements.wikitext:79`). Ours pays a flat 3 per raider. Row `raidwide.wipe.entry_bandages` is E. Closes with a recorded Entry wipe that counts the bandages after a heavy-supply attempt and after a light one. |
| M16 | Verzik | **Closed.** First P1 auto on room tick **19–20** (12 rooms at 19, 17 at 20 — a one-tick recorder-alignment split, not two behaviours; it does not track scale or mode), then a flat **14-tick** cadence to the end of the phase. Not an immediate attack, and not one attack-speed of delay. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). **Spec pass 2026-10-02 (`encounters/verzik.tsv`):** re-measured on 62 recorded raids (43 normal, 17 hard, 2 entry): the reported first auto is on tick 19 (20 raids), 20 (38) or 21 (4), then 14 apart in 324 of 324 gaps, so the wind-up is 18-20 with 19 modal (tolerance +-1). Our server, solo normal: wind-up at fight start +18, then 14 (7 of 7 gaps). |
| M17 | Bloat | **Closed — 39–47.** blert's aggregate over **98 445 recorded first downs** contains not one 38: counts fall geometrically 39→46 and **spike at 47** (a hard cap), with a 1.6 % tail at 48–53 from the documented "turn or speed change delays the down by 5 ticks" rule. Later walks are the same shape moved down five: **34–42, cap at 42**. Down phase is a flat 33 ticks. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). **Bloat spec pass 2026-10-02:** the per-tick hazard behind the geometric shape [M17b] is 21.2 % at tick 39 rising to 23.9 % at 46, pooled 21.7 % over 106 820 first walks; our 21 % reproduces the first-walk shape (chi-square 13.7, df 8, p 0.09, n 531) - kept. The turn roll [M17c] is **measured and our 1-in-64 / 1-in-32 is wrong**: 6.7 % (129 of 1 927 eligible ticks, 90 rooms) Regular and 17.1 % (211 of 1 234, 45 rooms) Hard, minimum spacing exactly the 32 / 16-tick cooldown, minimum (down - reversal) 5. Constants left as they are for a seam (the harness asserts the old guess). **Restated 2026-10-02 (seam2):** 6.7 % / 17.1 % are odds (turns over eligible non-turn ticks); the per-walking-tick hazard is 129 of 2 214 = 5.8 % (1 in 17) Regular and 211 of 1 520 = 13.9 % (1 in 7) Hard, which the seam implemented and `bloat.turn_rate` / `_hard` now state. |
| M60 | Bloat | **Open, grade E.** Flight time of Bloat's flies by distance. Ours: 42-96 client cycles, Near-Reality's shape; no source of any kind states it (the recorder does not log projectiles' cycles). `encounters/bloat.tsv` `bloat.fly_flight`. |
| M61 | Bloat | **Closed (grade A, Jagex).** Entry hitpoints by party size: *"1 Player: Unchanged, 2 Players: +90%, 3 Players: +80%, 4 Players: +70%, 5 Players: +60% ... the percentages stack for every additional player"* (Update:Theatre of Blood: Entry Mode Improvements, 14 March 2023) = x1, 1.9, 2.7, 3.4, 4.0 of the cache's 320, so 320 / 608 / 864 / 1 088 / 1 280. This corrects M19's reading: the wiki infobox's 1 280 is the **5-player** value, not the 4-player one, and blert's linear x players is stale. Our `~tob_scale_hp` multiplies by the party size (640 / 960 / 1 280 / 1 600): content bug. |
| M62 | Bloat | **Open, D/E.** Entry-mode damage: the wiki infobox gives max hit 8 (flies) and 40 (stomp) and says "much weaker"; one guide narrator says the Entry hand does "around 20 or 25". Ours reuses 10-20 / 40-80 / 30-50. `bloat.entry_fly_max`, `bloat.entry_stomp_max`, `bloat.entry_hand_damage`. |
| M63 | Bloat | **Open, grade E.** Entry-mode walk, turn and gate behaviour: Blert holds no Entry Bloat recording (mode 10 listings empty, one 404), so the Entry figures are the Normal ones by assumption. `bloat.entry_walk`, `bloat.entry_turn`. |
| M64 | Bloat | **Open, grade E.** Fly spread: the wiki says a hit player passes it to the players that player can see; ours spreads to anybody within 3 tiles of a hit player. Not measured against any source. `bloat.fly_spread`. |
| M65 | Bloat | **Open, grade E.** Stomp reach: ours 6 tiles from Bloat's south-west corner; the wiki says "the surrounding area", guides say "line of sight". `bloat.stomp_range`. |
| M160 | Bloat | **Open, grade D (presentation, spec pass tob-av 2026-10-03).** Six asset-to-event bindings rest on the cache NAME alone: the fly projectile 1568 and its impact graphic 1569, the stun graphic 1575 (model 3070, the same as `stunned_shove` 254; nothing ties it to the hand), and the dying cry 3965. Ticks measured in `spec_bloat_av_kill`: death sound 4 ticks after `npc_death`. What would close it: a plugin constant or an audio-bearing recording of the room; the stun and impact graphics also need a `player_spotanim` tick-log kind to be asserted. `encounters/bloat.tsv` `bloat.av.fly.proj`, `.fly.gfx`, `.hand.stun_gfx`, `.death.sound`. |
| M161 | Bloat | **Open, grade E.** The stomp's camera shake (type 1, jitter 20, amplitude 5, released at the rise) is Near-Reality's `sendCameraShake` and nothing else; no wiki, plugin or video line says the real stomp shakes the screen, and the tick log has no camera row. `bloat.av.stomp.camera`. |
| M162 | Bloat | **Open, grade E.** Which of the six `tob_bloat_flies_attack_1..6` sounds a fly plays. Ours plays 2, 3 and 5 (3945, 3954, 4016) at random with the flight as the delay, from Near-Reality's `fliesSounds`; 1, 4 and 6 (3544, 3951, 3983) have no source. A recording with audio would close it. `bloat.av.fly.sound`. |
| M163 | Bloat | **Open, grade E (seam8).** Seam8 made 3971 Bloat's defend sound (tob.npc) and gave the hand Near-Reality's barbassault_splat 3308 once per volley (PestilentBloat.kt:227-228,251), the only source naming a hand sound. Before: `tob_bloat_hit` 3971 is played by our hand splat to the player it hits, but by the cache's `<npc>_hit` convention (`tob_maiden_hit` 3999, `tob_xarpus_hit` 4018, ...) it is Bloat's own defend sound, which we do not play on a hit (0 npc-source rows in 94 hit_npc rows). One of the two bindings is wrong, or both are. An audio-bearing recording of a hit on Bloat would close it. `bloat.av.hand.hit_sound`, `bloat.av.defend.sound`. |
| M164 | All | **Open, grade E (seam8).** The Hard Mode supply chest pays the Normal point bands less 4 (`^tob_chest_hard_points_offset`, tob_lobby.constant): the deathless band 6..9 reproduces the Hard Mode page's 'average of 15 points, though the highest is 18' over two chests (`wiki_Theatre_of_Blood_Hard_Mode.wikitext:5`, grade D), but no source states a Hard DEATH band, so the two death bands' -4 is an approximation. A recorded Hard chest after a death would close it. `raidwide.chest.points_*`. |
| M165 | Sotetseg | **Open, grade E (seam36/seam38).** Entry Sotetseg's melee against Protect from Melee hits up to 10 (`^tob_sote_melee_prayed_max_entry`, tob_sotetseg.constant): the Normal rule halved (wiki Theatre_of_Blood/Strategies:787 "up to 45 damage (22 if prayed against)") applied to the Entry unprayed max of 20. No source states the Entry prayed figure and no recorder row exists. Closes with an Entry recording of a prayed melee hit above 10 (or a Jagex/wiki Entry statement); the ledger row reads "approximation, M165". |
| M18 | Verzik | **Closed — floor + roll + a gate**, all three: the roll happens only **after every third lightning ball**, it is **25 %**, and **a live Athanatos suppresses the spawn entirely** ([Strategies](https://oldschool.runescape.wiki/w/Theatre_of_Blood/Strategies), local `sources/wiki_Theatre_of_Blood_Strategies.wikitext:925`). The gate is the mechanically important one — it is the basis of deliberately leaving the Athanatos alive. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). **Spec pass 2026-10-02:** the gate and the 25 % stand as the wiki words them, but 62 recordings say the floor is not blert's 16: attacks between Athanatos casts are 19-24 (30 once; 20 in 11 of 23 normal gaps), and the first cast comes early (attack index 0 in 12 of 43 normal raids, by the 5th in 35 of 43). Our server, whose first cast cannot come before the 17th attack, disagrees: a content bug, rows `verzik.p2_purple_first` and `verzik.p2_purple_gap`. |
| M19 | Verzik / all | **Closed — no.** Entry mode scales **up from a per-player base** (cache `stat4`: Maiden 500, Bloat 320, Sotetseg 560, Xarpus 520, Verzik 300/400/600) while Normal and Hard scale **down** from a 5-man base — two directions in one raid. The Wiki's Entry infobox figure is the **4-player** value: six bosses check out at exactly 4 × the cache unit. The Wiki's own "20 % in a solo party" is measured from the 5-man Entry value, not from its own infobox. Note **blert's Entry HP for Xarpus and Verzik disagrees with the rev-239 cache** — prefer the cache. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). **Correction from the Maiden spec pass, 2026-10-02:** Jagex states the Entry scaling outright (Entry Mode Improvements, 1 Mar 2023, `sources/newsposts/wiki_Update_Theatre_of_Blood_Entry_Mode_Improvements.wikitext:62`): 1 player unchanged, 2 players +90 %, 3 +80 %, 4 +70 %, 5 +60 %, stacking (five players +300 %, "a foe with 100 hitpoints versus one player would have 400 hitpoints versus five"). So the multiples of the cache unit are 1 / 1.9 / 2.7 / 3.4 / 4, and the Wiki's Entry infobox figure (Maiden 2000) is the FIVE-player value, not "4 x the unit as the 4-player value". The cache unit stands; "per-player x party size" (blert's, the old pre-March-2023 rule) does not. Every Entry boss in `~tob_boss_hp` multiplies by the party size and is wrong at 2-5 players. Maiden row `maiden.hp_entry_scaling`. |
| M20 | All | **Split verdict.** Verzik **P1 → P2 resets**: first attack **+16 ticks** from the phase event in 29 of 29 rooms, and 16 is *not* blert's own seed (+3), so it is a real observation; the P2 cadence is then a flat 4 (three sources agree). Maiden's clock **free-runs** — 582 of 582 gaps were 10 across every crab spawn. **P2 → P3 is the one figure this pass could not pin**: blert *asserts* `+12` and emits P3 attacks from that clock, so measuring it there is circular, and Zenyte's independent reading is `+7` from its own transition start. Read it off the P3 attack **animation** the way M16 was read. Attack speeds themselves are confirmed: P1 14, P2 4, P3 7 → 5 enraged. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). **Spec pass 2026-10-02:** P1 to P2 re-measured 62 of 62 (id +13, first attack +3 after the id, +16 after the event). P2 to P3: id +6 after the event in 62 of 62, first attack +12 from the event (still blert's own clock, Spoon's +6 from the id agrees), grade C. Our server puts the P3 id 1 tick after her pool is spent and her first attack 12 later (13 from the pool); the recordings put the id 6 ticks after the event. **Maiden Hard, spec pass 2026-10-02:** her clock does NOT free-run in Hard once crabs leak. 13 Hard rooms (scales 1-5): period 10 at 0 leaked, **9 at 1-2, 8 at 3-4, 7 at 6, 6 at 7-8** (gaps 9: 40 of 41, 8: 29 of 29, 7: 14 of 15, 6: 14 of 14), i.e. `10 - ceil(c/2)`; 5 and 9+ leaks are untested. Our `~tob_maiden_period_at` steps one tick per leak to a floor of 5 (2 leaks -> 8, 4 -> 6, 6 -> 5) and is wrong; rows `maiden.hard_period_*`. |
| M21 | Verzik | **Closed — flat 10, every mode.** The cache settles the Wiki's self-contradiction: `verzik_web_npc` and `verzik_web_npc_hard` both carry `stat4=10`. What scales with the party is the **number** of webs (one per player), not their hitpoints. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). **Spec pass 2026-10-02:** the constant's tag moved from [M21] to [cache]. |
| M22 | All | **Bands and the gate documented; formula unpublished, but there is now a credible skeleton.** 6–13 points per player per chest, carrying over; Jagex's bands are above-average 10–13, average 8–11, below-average 6–9 (overlapping, so not a partition), and dying in **both** Maiden and Bloat yields only an onion. Near-Reality models the system on the **correct varbit** (6460, which our own cache names `tob_midwaychest_points`): start 8, **+3 per encounter**, MVP-by-damage bonuses (Maiden 2, Bloat 2, Nylocas 1, Sotetseg 1, Xarpus 2, Verzik 2/phase), −4 per death, −8 at the end. At the first chest that yields **6** with no bonuses and **10** with both MVPs — matching the documented floor and putting a top performer in the above-average band. Implement that shape with the gate, tagged. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). **Raidwide spec pass 2026-10-03 ([`encounters/raidwide.tsv`](encounters/raidwide.tsv)):** still open and still E (row `raidwide.chest.points_deathless_solo`). Jagex's three bands are grade A (`raidwide.chest.points_above/_avg/_below`, the Deadman Summer Finals newspost); the stock and costs are A and measured on our store (`raidwide.chest.stock_costs`). Our server picks the band from the raider's own deaths in the half, and a deathless solo raider read **10 points at the first chest in 12 of 12 fresh runs** (the embedded RNG is deterministic per process, so the 10-13 spread was not sampled); a raider who had died once read 8. |
| M24 | Nylocas | **Done.** The spawn→pillar assignment, measured over 199 recorded raids; see §8.4.1 and [`nylocas_waves.md`](nylocas_waves.md#which-pillar-each-spawn-attacks). |
| M44 | Sotetseg | **The death ball's party scaling.** The Wiki gives one figure — *"up to 188 damage (scaling with party size)"* — and one datum about the scaling: with two or more players alive and nobody sharing the 3 × 3 it is *"a guaranteed kill (121+)"*. So 188 is the 5-scale ceiling and 121 is a floor that already holds at scale 2; everything between is invented. `tob.constant` tabulates **121 / 155 / 188** for {≤3, 4, 5} and says so. Measure a solo, a trio and a five-man ball into an unshared target. *Spec pass 2026-10-02 ([`encounters/sotetseg.tsv`](encounters/sotetseg.tsv)): still open and still E for 155 and the scale-3 figure; blert's five hits on the recorder were all shared (drops 3, 10, 17, 72, 74), so no unshared sample exists in the cache. Entry states its own pair outright (15 solo, ~80 in a group; the Entry page says 70+).* *Restated 2026-10-03 (seam4): the solo Entry 15 is a flat hit, not a ceiling (wiki Sotetseg:105, Entry Mode:191 and a guide narrator each give one figure), so `sotetseg.death_ball_hit_entry_solo` is now tolerance exact, still grade D (one wiki plus a narrator's statement), and the room deals 15 on every solo Entry death ball.* |
| M29 | Sotetseg | **Flight CLOSED, cue still open (2026-10-02 spec pass).** The death ball's impact is **16 ticks** after the blert death-ball attack event (5 of 5 recorder hits, targets 3 to 5 tiles away; the blert plugin's own comment says it takes 15 ticks to land), and Jagex says its timing is the same at any distance (*Theatre of Blood Changes & Deadman Summer Finals*). `^tob_sote_*` carries no flight constant: the script derives 30 + 36 + 8 x distance cycles, which is 2 to 9 ticks, distance-dependent: a **content bug** (rows `sotetseg.death_ball_flight`, `_flight_distance_independent`). Still open: which animation the tick-eat cue opens on. The recorder shows his NEXT attack is 10 ticks after the death-ball attack (19 of 19), so the Guide's "second head bob" is not an ordinary attack animation 5 ticks later. See [`encounters/sotetseg.tsv`](encounters/sotetseg.tsv). |
| M100 | Sotetseg | **Ordinary ball flight by distance.** No source on disk gives it; teams stand far from him to lengthen it and the OpenOSRS plugin prints remaining cycles / 30, but no constant is quoted. Ours is 20 + 36 + 8 x distance cycles. Needs a projectile capture or a frame count (grade E, row `sotetseg.ball_flight_by_distance`). |
| M45 | Sotetseg | **Closed to a source.** No number in the Wiki, blert, tob-qol or TobMistakeTracker — but Near-Reality's `RedStorm.checkForPlayers` states one: `Hit(Utils.random(35, 45))` per tick, to whoever the vortex shares a tile with. `^tob_sote_tornado_min`/`_max` are now 35/45, replacing the disclosed guess of 94 (half the death ball's ceiling) that stood here. A reference server rather than a measurement, so still a hypothesis — but a second-hand one, and bounded the way "heavy damage that is not a second guaranteed kill" ought to be. Gate: `::tobrun`. |
| M51 | Verzik | Hard Mode's own two unquantified numbers: how hard a **red explodes** when it is left alive into the next summon (stated to happen, never measured — currently borrows the exploding nylocas' 46), and how often a hard-mode **combat nylocas changes colour** (currently the Nylocas room's own 4-tick beat). **Spec pass 2026-10-02:** still E, rows `verzik.hard_reds_explode` and `verzik.hard_nylo_cycle`; no source found in the newsposts, the plugins or the recordings. |
| M50 | Verzik | Three P3 approximations, each disclosed at its constant: what "heavy damage" is when a **web snaps** on its own; whether the **lightning bounce** passes through her, answered at the segment's midpoint (exact for the straight-line case teams set up, approximate otherwise); and how long the **death bat** is on the floor. **Spec pass 2026-10-02:** still E (row `verzik.p3_web_snap_damage`); the only number found is one narrator's "damage me for like a 50" (`transcripts/yt_DX8lN3r3ALw.md:62`), a video alone. The web's snap time is split out as M81. |
| M49 | Verzik | The **P3 melee chance**. The Wiki says only "there is a chance she melees instead" once the tank is adjacent-and-not-overlapping. The predicate is settled (M28); the odds are not. Currently 50 %. **Spec pass 2026-10-02:** still E (row `verzik.p3_melee_chance`); nothing in the newsposts, plugins or recordings states it (P3 melee attacks are not recorded: blert only labels the style, the melee is inferred from the tank's tile). |
| M48 | Verzik | Three P2 rates the sources word rather than state: the **body slam**'s "high chance" when somebody is beside her; how many ticks "**every few ticks**" is for the Athanatos heal; and whether the Wiki's 25 % purple roll sits on top of blert's 16-attack floor or replaces it (implemented as both). The fourth is **closed**: "occasionally" for the exploding nylocas is not a rate at all — NR spawns them on the Athanatos branch and nowhere else (§11.2), so they inherit the purple's gate. A flat 20 %-per-attack roll stood here until 2026-08-19 and produced a group of four crabs every fifth auto, reported as "random nylocas". **Spec pass 2026-10-02:** rows `verzik.p2_slam_chance` and `verzik.p2_purple_heal_period` are still E. The third item has recorded evidence now (see M18): the observed gap between Athanatos casts is 19-24, not blert's floor 16. |
| M47 | Verzik | **Phase 1's pillar geometry.** "It is mandatory to hide behind a pillar" and "each will also collapse after several attacks" are the whole of the record, so three numbers are still this implementation's reading: how close counts as hiding (2 tiles), the collapse radius (2), and the knockback and stun. The *shape* of the rule is sourced — the pillar takes one hit however many hid behind it, and hiding means the pillar is between you and her. **The hit budget is no longer among them**: a pillar is the cache's own 185-hitpoint npc and Verzik's bolt takes Near Reality's `Utils.random(40, 60)` off it, drawn as a real splat with the overhead health bar (`^tob_verzik_pillar_hit_min`/`_max`, `~tob_verzik_pillar_take_hit`). Gate: `::tobpillars`. **Spec pass 2026-10-02:** still E, rows `verzik.pillar_stun`, `_knockback`, `_hide_range`, `_collapse_range`; the pillar hit (40-60) stays D from Near Reality alone. |
| M80 | Verzik | **How long the P2 and P3 projectiles fly.** Urnbomb 1583, lightning 1585, Athanatos 1586, blood spell 1591, the P3 autos 1593 and 1594, web 1601 and ball 1598 all use the tree's default shape (delay 20, length 36, +8 per tile); no source states their cycles. Blert records projectile ids but not cycles; OpenOSRS only bounds the green ball (more than 210 cycles from landing when first seen, a content bug against our 76). Closes with a recorded or counted flight per projectile. Rows `verzik.p2_bomb_flight`, `verzik.p3_proj_flight`. |
| M81 | Verzik | **How long an unfreed web lasts before it snaps.** The wiki says "a set amount of time"; no plugin, newspost or recording states it (blert does not record webs). Our 20 is untagged until now. Closes with a frame count of webs from spawn to snap, ten or more from two videos. Row `verzik.p3_web_lifetime`. |
| M82 | Verzik | **How long the web special and the crab special hold her before the next auto.** blert re-arms +10 on the tick she targets a player again, OpenOSRS counts 11 from the web animation, one narrator says 7 after the webs; the recordings put web start to next auto at 38-50 ticks (41 raids) where our server takes 29 with her already at the centre. Rows `verzik.p3_webs_to_next_auto`, `verzik.p3_after_special`. |
| M83 | Verzik | **Numbers only Near Reality states:** the P2 stomp's knockback (2 tiles) and stun (7 ticks) and the exploding nylocas' one-tile blast band (26). Rows `verzik.p2_stomp_knockback`, `_stomp_stun`, `verzik.p2_crab_blast_mid`. |
| M46 | Sotetseg | **How far a wrong maze tile reaches.** The Wiki words the rag as damage to *"the player"*; §9.3 and [`ENCOUNTER_TIMING.md` §5.3](ENCOUNTER_TIMING.md) both word it as damage to *"nearby players"*, which is what makes the maze a team mechanic rather than one person's problem. Nothing states the radius. `^tob_sote_rag_range` is 1 — the 3 × 3 around the tile stepped on, the smallest thing that can mean "nearby". **Near-Reality corroborates the radius** (`validTargets.filter { p.location.withinDistance(it, 1) }`) though not the damage, which it makes a flat `Utils.random(10, 25)` against the Wiki's `6.67 % + 15`; the Wiki figure is kept. |
| M39 | All | `tools/gen_npc_stats.py` skips any npc with an authored block anywhere in the tree — a rule from when the loader was first-match-wins. It now merges overlays, so the skip should be narrowed to blocks that actually declare stats. 394 of 754 authored blocks are overlay-only, so narrowing would emit generated stats for ~352 npcs at once: worth doing, worth its own diff. The tool currently just refuses to drop a block it already emits. |
| M38 | Nylocas | **Closed — it moves.** Tracked from the boss's own coordinates over its full lifetime: 2 of 6 recorded fights show it on more than one tile (up to **4 distinct tiles**, once two tiles east of where it landed). A stationary npc cannot do that, so leaving it mobile in `tob.npc` was right. It simply rarely needs to move — it attacks at range in every style. See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). |
| M37 | Nylocas | **CLOSED (2026-10-03 spec pass).** 5 652 splits from 70 recorded raids (`TOB_RESEARCH.md` M37): a split's pillar is near-uniform over the four (parent's pillar 26.7 %, nearest-to-spawn 29.4 % against 25 % by chance), the same method reads 88.5 % purity on wave spawns. Our room rolls uniformly and latches, which fits. Table row `split_pillar_share` (grade B). NOT closed by this: the split TILES, where 620 of 772 recorded parents leave exactly (0,0)+(1,1) and ours draws two of six offsets. |
| M23, M25–M31 | — | Raised by the timing pass; listed in [`ENCOUNTER_TIMING.md` §9](ENCOUNTER_TIMING.md#9-what-is-still-unmeasured). **M25 closed** (the cache's own 210 ground decorations per square settle the underworld maze origin in blert's favour). **Crab walk-vs-run closed** — Matomenos positions over 14 895 consecutive tick pairs give 4 812 one-tile steps and **zero** two-tile steps, so they walk. **M31 closed — the spit cadence is a flat 4 at every scale**: `tob_xarpus_combat` carries a single `param=attackrate,int,4`, matching blert's constant and the modal observed splat gap; Near-Reality's 5 is a seconds→ticks slip (3 s = 5 ticks vs the real 2.4 s). More generally the cache states the cadence for **Bloat 1, Sotetseg 5, Xarpus 4, Verzik P3 7, Vasilias 4** and states **none** for Maiden or Verzik P1/P2 — so those three are script-driven and the measured 10 / 14 / 4 are the only sources for them. Still open: whether "one tick before" means the click or the move (needs the local harness — §1 predicts both, so it is a discriminating test), the Xarpus turn/fire alignment, the Verzik scan frame, and per-weapon projectile flight times (the M3 method is the lever: `Projectile.remainingCycles` is exact, but blert records ids without cycle counts, so this needs a small capture plugin). See [`TOB_RESEARCH.md`](../../archive/2026-08/TOB_RESEARCH.md). |
| M90 | Nylocas | **Entry room cap.** Jagex (New Modes, 9 June 2021, Story Mode block) says the maximum number of nylocas was reduced; no figure. Entry runs 12/24. Measure an Entry stall (blert Entry mode 10 has only one boss-only stream). |
| M91 | Nylocas | **Entry forced delay between waves.** Same post: reduced, no figure. Entry runs the Normal stall table. |
| M92 | Nylocas | **Entry wave-nylocas hitpoints by party size.** Jagex (Entry Mode Improvements, 1 March 2023) says all foes scale x1/1.9/2.7/3.4/4.0; the blert plugin has nylos flat. Ours is flat 2/3. Solo is unaffected. |
| M93 | Nylocas | **Self-destruct damage.** 18 small / 21 big carry a [wiki] tag but no pinned page states them; the pinned Entry page says about 8 in Entry. Needs a recorded hitsplat. |
| M94 | Nylocas | **Entry pillar hitpoints.** Cache 155 on the story support: the five-man anchor (ours, +50 per player fewer) or a per-player unit scaled up (M19's reading for bosses)? |
| M95 | Nylocas | **Support collapse damage.** Up to 50 is tagged [wiki] with no pinned quote; the pinned Entry page says 30+ in Entry. |
| M96 | Nylocas | **Nylocas and boss ranged/magic projectile flight.** No source on disk. Ours is 36 + 8 x distance cycles. Needs a projectile recording or a frame count. |
| M97 | Nylocas | **Entry reflect cap on Vasilias.** Jagex (9 June 2021) says the maximum recoil was reduced; no figure. |
| M98 | Nylocas | **Hard magic bounce beyond 2 tiles.** The wiki says only 'increased'; ours is 100 % (halved within 2). |

---

## 17. Implementation steps

Ordered so that each step is independently testable and nothing later depends on
an unmeasured number.

1. **Stat and combat blocks.** Extend `tools/gen_npc_stats.py`'s roster to every
   fighting ToB npc in all three modes; hand-pin the ones the Wiki does not cover
   (pillar 8358, webs 8376, tornadoes 8386/8389, the transitions). Verify against
   the §18 table. Re-run `gen_npc_combat.py`. **No behaviour yet.**
2. **`tob.constant` / `tob.varp`.** Every id, tile, tick count and threshold in
   this document, one name each, every approximation tagged. This file is the
   single place a `[MEASURE]` answer lands later.
3. **Party system + lobby.** Ver Sinhaza scenery is already in the cache; wire the
   party board, the ready check, orb order, the Mysterious Stranger, the escape
   crystal and the reclamation chest. Testable without any boss.
4. **Instancing.** One shared instance per party per room; enter/leave; the barrier
   model; the health-bar varbits; the between-room restore (§5.6). Prove it with a
   room that contains nothing.
5. **Maiden.** The simplest clock (one 10-tick timer) and the widest set of
   sub-entities. Do the crabs before the blood spawns.
6. **Bloat.** Pure state machine; no minions. Needs the custom LOS work (§14.8).
7. **Supply chest.** Points, the eight-item shop, carry-forward, the onion.
8. **Nylocas.** Load `nylocas_waves.md` as data — a `.dbtable` or an enum, never
   31 hand-written spawn calls. Build the 4-tick cycle and the cap/stall logic
   first and verify the spawn ticks against the table before adding pillars.
9. **Sotetseg**, part 1: the fight without the maze (5-tick clock, splitting
   projectiles, death ball).
10. **Sotetseg**, part 2: the shadow realm. This is the second-instance step (§14.3)
    and the maze generator (M11).
11. **Xarpus.** All three phases; the P2 4-tick and P3 8-tick clocks are the
    acceptance criteria.
12. **Verzik P1**, then **P2**, then **P3** — three separate steps. P3's special
    rotation is data (`CRABS → WEBS → YELLOWS → BALL`), not a switch statement
    scattered through the attack handler.
13. **Vault, chests and the drop table.**
14. **Performance board, MVP, scoreboard, records.**
15. **Combat Achievements** — needs the damage-source tagging from step 4 onward,
    so audit that the earlier steps actually recorded what §13 requires.
16. **Entry Mode** and **Hard Mode** as data deltas over the same scripts, not as
    forks.
17. **`::tobrun` selftest** (§19), and prove it can fail.

---

## 18. Constants

Everything in one table so `tob.constant` can be written from it directly.
Bold values are from code that must match live behaviour (blert / the cache);
italic values are Wiki prose; anything marked `[Mn]` is unmeasured.

### 18.1 Hitpoints by scale (`{≤3, 4, 5}`)

| NPC | Normal | Hard | Entry |
|---|---|---|---|
| Maiden | **2625 / 3062 / 3500** | **2625 / 3062 / 3500** | *2000 base* `[M19]` |
| Maiden Matomenos | **75 / 87 / 100** | **75 / 87 / 100** | 16 |
| Blood spawn | **90 / 105 / 120** | **90 / 105 / 120** | 0 (invuln.) |
| Bloat | **1500 / 1750 / 2000** | **1800 / 2100 / 2400** | 320 |
| Nylo small | **8 / 9 / 11** | **8 / 9 / 11** | 2 |
| Nylo big | **16 / 19 / 22** | **16 / 19 / 22** | 3 |
| Nylocas Prinkipas (size 3, `attackrate` 4) | — | **300 / 350 / 400** | — |
| Nylocas Vasilias | **1875 / 2187 / 2500** | **1875 / 2187 / 2500** | 360 |
| Sotetseg | **3000 / 3500 / 4000** | **3000 / 3500 / 4000** | 560 |
| Xarpus | **3750 / 4375 / 5000** | **4500 / 5250 / 6000** | 520/player |
| Verzik P1 | **1500 / 1750 / 2000** | **1500 / 1750 / 2000** | 240 |
| Verzik P2 / P3 | **2437 / 2843 / 3250** | **2437 / 2843 / 3250** | 320 |
| Verzik Matomenos | **150 / 175 / 200** | **150 / 175 / 200** | — |
| Verzik combat nylo | **11** | **11** | 11 |
| Verzik web | *10* `[M21]` | | |

### 18.2 Tick constants

| Constant | Value | Source |
|---|---:|---|
| `maiden_attack_ticks` | 10 | *Wiki* + generated `.stats` |
| `maiden_blood_cooldown_attacks` | 3 | *Wiki* |
| `bloat_down_ticks` | **32** | blert |
| `bloat_stomp_ticks_before_up` | **3** | blert |
| `bloat_walk_min / max` | 34 / 42 | *Wiki* |
| `bloat_first_walk_bonus` | +4 | *Wiki* `[M17]` |
| `bloat_turn_cooldown` (normal / hard) | 32 / 16 | *Wiki* |
| `bloat_down_lockout_after_turn` | 5 | *Wiki* |
| `bloat_flies_attackrate` | **1** | cache param |
| `nylo_cycle_ticks` | **4** | blert |
| `nylo_first_wave_tick` | **4** | blert guide |
| `nylo_natural_stall[1..31]` | **see `nylocas_waves.md`** | blert data |
| `nylo_cap_early` (normal / hard) | **12 / 15** | blert |
| `nylo_cap_late` | **24** | blert |
| `nylo_cap_increase_wave` | **20** | blert |
| `nylo_lifetime_ticks` | **52** | blert guide |
| `nylo_flicker_hold_ticks` | **2** | blert guide |
| `nylo_attackrate` | **3** | cache param |
| `nylo_prince_cap_weight` | **3** | blert |
| `vasilias_switch_ticks` | **10** | *Wiki* + blert guide |
| `vasilias_attackrate` | **4** | cache param |
| `sote_attack_ticks` | **5** | blert |
| `sote_magic_attacks_per_ball` | 10 | *Wiki* |
| `sote_prayer_disable_ticks` | 5 | *Wiki* (3 s) |
| `sote_maze_chip_ticks` | 7 | *Wiki* |
| `sote_maze_cycle_ticks` | 4 | *Wiki guide* |
| `sote_maze_w / h` | **14 / 15** | blert |
| `xarpus_first_spit_ticks` | **7** | blert |
| `xarpus_p2_ticks` | **4** | blert |
| `xarpus_p3_turn_ticks` | **8** | blert |
| `verzik_p1_attack_ticks` | **14** | blert + *Wiki* |
| `verzik_p2_attack_ticks` | **4** | blert + *Wiki* |
| `verzik_p2_first_attack_after_spawn` | **3** | blert |
| `verzik_p2_first_attack_after_reds` | **12** | blert |
| `verzik_p2_attacks_per_reds` | **7** | blert |
| `verzik_p2_min_attacks_zap` | **4** | blert |
| `verzik_p2_min_attacks_purple` | **16** | blert |
| `verzik_p3_attack_ticks` | **7** | blert + *Wiki* |
| `verzik_p3_enraged_attack_ticks` | **5** | blert + *Wiki* |
| `verzik_p3_first_attack_ticks` | **12** | blert |
| `verzik_p3_attacks_per_special` | **4** | blert + *Wiki* |
| `verzik_p3_green_ball_delay` | **12** | blert |
| `verzik_p3_after_yellows_ticks` | **7** | *Wiki* |
| `verzik_p3_after_special_ticks` | **10** | blert |
| `verzik_tornado_respawn_ticks` | 16 | *Wiki* |
| `verzik_p3_aggro_timeout_ticks` | ~17 (10 s) | *Wiki* |

### 18.3 Damage formulas

| Formula | Value |
|---|---|
| Maiden blackstorm | `36.5 + 3.5·c`, halved by Protect from Magic, over-hits |
| Maiden stat drain | 50 % chance of `(damage + 1) / 5` on the highest-attack-bonus stat |
| Maiden blood splat | `10 + 2·c`, heals her the same, drains prayer |
| Bloat flies | 10–20 per tick, ×0.75 with Protect from Missiles |
| Bloat stomp | 40–80, tick-eatable, restores Defence |
| Bloat flesh | 30–50 + stun |
| Pillar collapse (nylocas) | up to 50 to the whole room |
| Nylo explosion | up to 18 small / 21 big |
| Vasilias | up to 70 off-prayer, 17 prayed |
| Sotetseg projectiles | up to 50, prayer-blockable, disables prayers 5 ticks |
| Sotetseg melee | up to 45 (22 prayed), hitsplat at +1 tick |
| Sotetseg death ball | up to 188 party-scaled, split across the 3×3 |
| Sotetseg wrong maze tile | `6.67 % currentHp + 15` per tick (11 Entry) |
| Xarpus poison tile | 4–8 base per tick, scaled by absorbed exhumed |
| Xarpus P3 retaliation | 50–75 base **per hitsplat**, × (1 + 0.4 × stat uplift) |
| Verzik P1 magic | up to 137 (68 prayed), no tick-eat |
| Verzik P1 damage cap | 10 melee / 3 ranged / 3 magic per hitsplat; Dawnbringer exempt |
| Dawnbringer spec | 75–150 magic, always hits |
| Verzik P2 urnbomb | up to 44 (22 prayed), on impact only |
| Verzik P2 slam / stomp | 45 (crush roll, knockback 3, stun 3 s) / 82 (always hits) |
| Verzik P2 lightning | up to 48 (25 with insulated boots); 15–20 to Verzik if it passes through her |
| Verzik P2.5 blood spell | up to 45 in a 3×3, heals her half the total dealt |
| Verzik P3 auto | up to 34 (17 prayed), hits every player |
| Verzik P3 melee | up to 63 to everyone adjacent, unblockable |
| Verzik P3 power blast | up to 80 if not on a pool, tick-eatable |
| Verzik P3 green ball | 75 % of the target's Hitpoints **level** |
| Verzik tornado | 50 % of current hp (min 5); heals Verzik ×3 |

---

## 19. Test matrix

### Automated (`::tobrun` in `torirs_server_world.c`, following `::zulrahrun`)

| # | Check |
|---|---|
| 1 | Every npc id in §3.1 resolves in the cache, all three modes. |
| 2 | Every seq, spotanim, sound and loc id in §3.2–§3.6 resolves. |
| 3 | HP scaling: for each boss and each party size 1–5, the spawned npc's hitpoints equal the §18.1 table. |
| 4 | Maiden: 100 simulated attack ticks land exactly 10 ticks apart; no two blood splats occur within 3 attacks. |
| 5 | Maiden: crabs spawn on exactly the tiles in §6.3, `min(2·players, 10)` of them, at 70/50/30 %. |
| 6 | Bloat: down lasts exactly 32 ticks; the stomp fires on down tick 29; the next walk is 34–42, or 38–46 if the down was unattacked. |
| 7 | Nylocas: replay all 31 waves with no cap stalls and assert the spawn tick of wave *n* equals `4 + Σ stall[1..n-1]`; total 236. |
| 8 | Nylocas: every wave's composition matches `nylocas_waves.md` slot for slot, including size, aggro npc id and flicker chain. |
| 9 | Nylocas: with the cap forced to 12, assert a stall is emitted and the wave spawns 4 ticks later. |
| 10 | Vasilias: 30 form changes, all exactly 10 ticks apart, never repeating a style. |
| 11 | Sotetseg: 50 attacks exactly 5 ticks apart; the death ball fires on the 10th magic attack and the counter resets. **In `::tobrun`** as `~tob_st_sote_clock`. It pins 5 and 10 as *literals* before replaying the clock — replaying it against the constant that drives it would agree with itself whatever that constant held. Proven able to fail: 5 → 4 reports `Sotetseg's attack speed is 4 wanted 5`. |
| 12 | Sotetseg: a generated maze is 14×15, the path is contiguous, and the overworld mirror tile tracks the underworld player every tick. The generator half is **`::tobmaze`**, its own debugproc and its own selftest stanza — a script gets 500,000 instructions, `::tobrun` has very nearly spent them on the Nylocas tables, and walking even one maze's 210 cells pushed it over. Sixteen mazes, each asked for a tile on every row, an overlap between consecutive rows, a start column that is never the far-west one, and no seed moving further than `max_x_change`. Proven able to fail: changing the row→seed map from `(row+1)/2` to `row/2` — an off-by-one that still lights a plausible pattern of red tiles — reports `maze rows 1 and 2 do not join`. The seed packing is separately pinned in `::tobrun` (`~tob_st_sote_seed_pack`); widening the maze to 20 reports `maze is 20 wide, seed field holds 16`. **The mirror half still needs a room** and arrives with the live-room tests. |
| 13 | Xarpus: first spit at phase-tick 7, then 4-tick spacing; on screech the turn clock becomes 8 and no quadrant repeats. |
| 14 | Verzik: P1 attacks 14 apart; P2 first at +3 then 4 apart; P3 first at +12 then 7 apart, 5 after enrage. |
| 15 | Verzik: over 3 full cycles the special order is exactly CRABS, WEBS, YELLOWS, BALL with 4 autos between. |
| 16 | Verzik: enrage at ≤20 % spawns one tornado per player and re-spawns one 16 ticks after a hit. |
| 17 | Damage-source tagging: each of the sources named in §13 produces a distinguishable tag. |
| 18 | **Scan tick.** A player adjacent to Verzik P3 on tick `T−1` who steps away on `T` still draws the melee roll; a player who stepped away on `T−1` does not. Same test for Verzik P2's body slam and for a Xarpus splat landing on a tile adjacent to him. |
| 19 | **Ground-effect windows.** A Bloat hand tile and a Verzik P2 urnbomb tile damage on exactly one tick; a Maiden blood splat damages for exactly 11; a Xarpus poison tile never expires. |
| 20 | **Splits.** Killing a big nylo spawns two smalls **on the same tick**, each on one of the six offsets from its SW tile, each of independent random style, neither an aggro. |
| 21 | **Maze generator.** 10 000 generated mazes match the community trainer on start-column distribution, per-row run length and optimal path length. |
| 22 | **Record bounds.** A scripted perfect run completes no faster than the standing records (16:57 overall; Nylocas no faster than its 236-tick wave floor). |
| 23 | **Techniques still work.** Scripted players can execute Xarpus 5-ticking, Verzik P2 scythe walking, Verzik P3 one-tick tanking, Bloat flinching and Sotetseg "off on 3" — each is a distinct tick assumption and each fails loudly if a clock is wrong. |

Every check must be **proven able to fail** — flip one constant (e.g. Bloat's 32 to
31, or a wave's stall from 16 to 8) and confirm the run reports it, exactly as the
Zulrah selftest was validated.

### Live client

| # | Check |
|---|---|
| L1 | Five accounts form a party, enter, and all six rooms run to completion. |
| L2 | The top health bar reads correctly in every room, including the combined-pillar bar. |
| L3 | Every animation and sound in §3.2–§3.4 fires at the right moment; no silent attacks. |
| L4 | A Maiden bow-flick moves the drained stat. |
| L5 | A player can hug the Bloat pillar for a full circuit and take zero fly damage. |
| L6 | Melee 5-ticking Xarpus with a scythe works without a wasted tick when the player rags a tile on step 4. |
| L7 | A five-man Verzik web rotation with all players attacking on the same tick leaves no orphaned webs. |
| L8 | Deaths, disconnects, wipes and escape crystals each leave exactly one consistent state. |
| L9 | Hard Mode and Entry Mode run end to end with their own npc ids and deltas. |

---

*Plan compiled 17 August 2026. Sources downloaded to [`sources/`](sources/) and
indexed by [`sources/README.md`](sources/README.md); the full Nylocas wave table is
[`nylocas_waves.md`](nylocas_waves.md).*

## 20. The approximations, resolved

Written after going back through the community documentation for each one. The
headline: **of the seven, exactly one needed an engine change.** The rest were
either already expressible with primitives the tree had, or — in one case — an
assumption I had written down as though it were sourced.

| Task | Verdict | What the sources actually say |
|---|---|---|
| **M32** over-hit | **engine change: `p_overhit`** | The Wiki on the Maiden: she *"will over-hit the player beyond their current health when damage is calculated; this makes it so you cannot tick-eat the maiden boss's magic attacks."* Ordinary `damage` subtracts from what the target has *now*, which is precisely what tick-eating exploits. New opcode `SS_OP_P_OVERHIT` (11077) takes the verdict — content decides `$lethal` at launch, where it can see the target's hitpoints; the engine only honours it. Same mechanism/policy split as `npc_freeze`. |
| **M28** Verzik melee predicate | **closed, no engine change** | The Wiki: *"she will not melee if they are out of range **or under her**."* `npc_range` is a Chebyshev distance from the npc's **footprint**, so it already answers 0 for "under her" and 1 for "beside her" — exactly TobMistakeTracker's `!intersectsWith && distanceTo == 1`. One line. |
| **M33** Bloat line of sight + spread | **closed, no engine change** | Mod Ash, cited by the Wiki: *"The developer appears to have tried writing a manual check to see if any tile on the NPC's nearest side has line-of-sight to the target. The standard line-of-sight checks apparently aren't reliable for this for large NPCs."* Implemented literally with the existing `lineofsight`, walking whichever side of the 5×5 faces the player. The spread (*"This will spread to other players in the raid also"*) is a second pass seeded from whoever the first admitted. |
| **M34** Sotetseg ricochet | **closed, no engine change** | The Wiki: *"these projectiles will split into two other similar projectiles, both of which will ricochet towards other players as one grey and one red projectile."* Two ricochets from the impact tile, at *other* players, one ranged and one magic. A 2023 change note adds that the two can no longer land on the same player on the same tick. |
| **M36** Verzik safespots | **closed, no engine change** | The Wiki: *"Each 'safespot' only works for one player, so they cannot stand on the same tile to protect themselves"*, and in hard mode *"her charged shot attack now hits three times per player, creating three 'safespots'."* No tile-occupancy query was needed — the pools are this script's own, so it simply remembers where it put them. |
| **M24** nylo → pillar | **closed — measured, not modelled** | blert states the rule exists — *"Each wave-spawned Nylocas always targets the same pillar in every encounter"* — and **nobody publishes the table**: not blert, not the Wiki's wave chart, not the community chart every raider memorises, not tob-qol. A genuine hole in the community's documentation rather than in the search. So it was **measured**: `tools/derive_tob_nylo_pillars.py` reads 199 recorded raids off blert's event API and recovers a verdict for all 120 spawns (SW 23, SE 21, NW 19, NE 22, plus 35 aggros). The join is required to be total and to agree with blert's own `aggro` flag, so a disagreement between the two datasets is a build failure rather than a silent guess. See §8.4.1. |
| **M35** Verzik "hard npc" | **withdrawn — it was never real** | I had written that she becomes invulnerable and hard during webs, that players are pushed out, and that this needed engine support. **Nothing states any of it** — not the Wiki, not blert, not tob-qol, not TobMistakeTracker. It was an assumption recorded as though it were sourced, which is the exact failure the provenance tags in `tob.constant` exist to prevent. The documented mechanic is only the binding, the 10-hitpoint web, and the timeout. |

### The new opcode, and how it is known to work

`::tobhit` delivers **the same 10 damage twice, differing only in the flag**,
and requires two different outcomes. An implementation that dropped `$lethal`
would leave the player alive both times.

Verified by mutation: `if( 0 && values[3] )` in `torirs_server_scripts.c` produces

```
tobhit FAIL: over-hit left the player alive on 10
FAIL ::tobhit should reach its OK line
```

and the engine was restored. The C stanza owns the hitpoint bar and forces god
mode **off** first — god mode zeroes `amount` inside
`ToriRSServer_CombatHitPlayer`, which would leave both halves alive and turn a
real regression into a green run.

## 21. Closing the last three steps

**Step 7, the supply chests.** `tob_chest.rs2` already had the shop; what was
missing was checked against the Wiki's `Chest (Theatre of Blood)` page and the
three details there that are easy to miss are all now modelled: points **carry
over** between the two chests (so a player who buys nothing at Bloat has double
the budget at Sotetseg), only **one stamina potion per chest** (a 2021 change
made *"to discourage players from obtaining an excessive amount"*), and the
**onion** given in place of everything if the player died in *both* of the two
rooms that chest follows. Entry Mode replaces the shop with 10 bandages.

**Step 14, the performance board.** The Wiki: *"players may view the death
counts of each team member, the total deaths in the performance, as well as the
time spent in each wave. The Most Valuable Player (MVP) is listed on the top of
the interface, and is determined based on the performance of the individual
player, such as damage dealt and the number of deaths."*

Two things follow from that sentence and both are implemented rather than
approximated. **Per-room splits** need one register per room — a running
challenge-time total, which is what existed, cannot answer *which room was
slow*, and that is the only question anyone reads this table to ask. And the
**MVP** takes damage *and* deaths, so it is hooked onto the damage funnel every
player-to-npc hit already passes through, **after** the caps: a Verzik P1 hit
capped from 40 to 10 contributes 10, because that is what actually landed.

The death penalty's weighting is the one number the Wiki does not give, so it is
disclosed as chosen rather than sourced.

**The party board.** Orb order was the thing worth surfacing: it decides who the
Maiden targets on a tie, who Xarpus chains to, and who takes the Dawnbringer,
and nothing else in the raid ever tells the player it exists.

All three are dialogue rather than component trees. The live game paints them as
panels and this tree has no Theatre panel; text states the same facts and can be
read by the same person. That is a deliberate choice, not a deferral — a
performance table nobody can read is not a performance table.

### Three more checks, and what they cost to write

`::tobrun` is now 17. The three added are the chest's price/band sanity, the
`m:ss` renderer, and the MVP's death penalty.

The time check is worth recording as written, because the obvious version does
not work: **this dialect has no string equality**, and `~tob_format_ticks(100) !
"1:00"` compiles and then underflows the int stack at runtime
(`op BRANCH_EQUALS`). It asserts on `string_length` instead — four characters for
`1:00`, still four for `3:04` (the leading-zero bug prints three), and five past
ten minutes so the check is not merely measuring a fixed-width string.

The MVP check is verified by mutation: replacing the penalty with `0` in
`tob_board_score` yields `tobrun FAIL: a death must lower the MVP score`. The
implementation was restored and all 17 pass.

## 22. Where this leaves the raid

Complete against §17, steps 1–17.

```
minigame_tob/   4 configs, 15 scripts
tree            26,399 scripts compile
::tobrun        OK - 17 checks passed
::tobhit        OK - p_overhit honours its verdict
```

Both suites are proven falsifiable by mutation rather than merely observed to
pass — `if( 0 && values[3] )` in the over-hit opcode, and a zeroed penalty in
`tob_board_score`, each produce the specific failure they should.

### What the engine gained

One opcode. `SS_OP_P_OVERHIT` (11077) delivers a hit whose verdict was settled
when it was rolled, so healing inside the projectile's flight cannot undo it.
Content computes `$lethal` at launch, where it can see the target's hitpoints;
the engine only honours it. That split is deliberate and matches `npc_freeze`:
the engine takes the mechanism, content keeps the policy.

Everything else the plan had listed as an engine gap turned out not to be one.
Three were already present and simply unmeasured — `map_instance_var_set/get`
for shared room state, an 8-instance pool for the shadow realm, `%frozen` plus
`walktrigger(magic_frozen)` for binding a player. Two more dissolved on
inspection: `npc_range` is Chebyshev **from the footprint**, which is exactly
Verzik's melee predicate, and `lineofsight` is enough to build Bloat's
near-side check by hand, which is precisely what Mod Ash says Jagex did.

### What is still approximate

Nothing silently. Every remaining softness is tagged in the file that owns it
and listed in §16, and the two worth naming are the MVP's death weighting (the
Wiki gives the inputs but not the formula) and per-hitsplat damage-source
tagging, which is what the six `Perfect ...` Combat Achievements would need to
be falsifiable by the thing they are actually about rather than by a flag this
content sets. The perfect flags are cleared **by the damage** rather than set by
its absence, so an unimplemented mechanic cannot quietly award a task.

### The one lesson worth carrying out of this

The sources folder holds **evidence, not specification**. Downloaded files are
never edited in place; where a source is wrong, the override lives in the tool
with its reason attached — `CORRECTIONS` in `gen_tob_nylo_waves.py` is the only
such entry, and it exists because blert's wave 30 disagrees with both the Wiki
and with 197 of 197 recorded raids. Left alone it would have taught players to
null a spawn they should be attacking.

## 23. Checked against the recordings

Every tick constant in this raid came from a plugin's source, a wiki sentence,
or somebody's guide. `tools/verify_tob_timings.py` measures them against what
actually happened, which is the one source that cannot be out of date or
misread: it replays blert.io's tick-by-tick event streams for 27 recorded
regular-mode raids and compares each room's cadence to `tob.constant`.

```
tools/verify_tob_timings.py --fetch 40      # download, then measure
tools/verify_tob_timings.py                 # re-measure the cache
```

**Result: 0 mismatches.** Constants now carrying a `[rec]` tag are confirmed by
this, not merely uncontradicted:

| Constant | Measured |
|---|---|
| Maiden attack period 10 | 518 of 519 gaps |
| Bloat down → stomp 29 | **46 of 46, exact** |
| Bloat down → up 33 | 43 of 44 |
| Bloat walk 34..42 (+4) | observed range **exactly 34..46**, both ends reached |
| Nylocas cycle 4 | no wave-to-wave gap off-cycle |
| Nylocas stall table (31 rows) | 30 waves, **no gap below its tabled stall** |
| Sotetseg period 5 | 891 of 993 |
| Xarpus spit 4 / stare 8 | 815 and 269 gaps — both clusters present |
| Verzik P1 14 | **140 of 140, exact** |
| Verzik P2 4 | 1143 of 1224 |
| Verzik P3 7, enraged 5 | 322 and 143 — both clusters present |

The stall-table row is the one worth dwelling on: it validates all 31 generated
rows at once. A wave spawns its tabled stall after the previous one *unless the
team stalled*, and a team can only ever make the gap **longer** — so the table's
value must be the minimum observed gap, and a table that was too low would show
up as gaps beneath it. None were.

**M31 is closed by this.** Xarpus' spit period was tagged "does it vary by
scale?"; across 27 raids at mixed scales it does not.

### Four bugs, all of them mine, none in the implementation

Every mismatch this exercise produced turned out to be a defect in the
*measurement*. Recording them because each is the kind of thing that would have
"confirmed" a wrong constant just as readily:

1. **Verzik's npc ids.** I mapped 8371→P2 and 8372→P3 by counting up from P1.
   The cache says 8371 and 8373 are the two *transition* forms: the real map is
   8370 / 8372 / 8374. Counting up filed every phase-2 attack under phase 3, so
   P3 "measured 4" — P2's period — and P2 measured nothing at all.
2. **Nylocas splits counted as wave spawns.** 1217 of 1790 gaps looked off-cycle
   until splits (`parentRoomId != 0`) were excluded; they spawn when their
   parent dies, on whatever tick that was.
3. **Bloat's walk read from the wrong field.** blert carries both `walkTime` and
   `upTicks`, and `upTicks` is `walkTime + 1`. Reading it shifted everything up
   by one and made an exact 34..42 look off by one.
4. **The blood splat compared against the wrong quantity.** TobMistakeTracker's
   `MAIDEN_BLOOD_GAME_TICK_LENGTH = 11` sets a `deactivationTick` — how long the
   tile still *costs* you. A recording shows how long it is still *drawn*, and
   blert merges the splat graphic with blood-trail objects into one event.
   Measured on the only clean window (before the first blood spawn npc exists,
   where every tile must be one of Maiden's own splats) the graphic persists
   12–14 ticks. That is not the damage window and is no longer asserted against
   it; it is reported as an observation.

The verifier is proven falsifiable the same way the selftests are: setting
`^tob_verzik_p1_attack_ticks` to 13 and `^tob_bloat_stomp_offset` to 28 produces
exactly those two mismatches and nothing else.

### What the recordings still cannot settle

Bloat's **first** walk is measured but not asserted on: blert's tick 0 is room
*entry*, not the first attack, so it carries however long the team stood at the
barrier. It is printed as a note rather than dropped, because a number nobody
prints is a number nobody checks.

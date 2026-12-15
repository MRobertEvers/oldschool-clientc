# torirs_extras gaps: handoff (2026-12-12)

> **Layout note (2026-12-15).** Parts of this page predate the current content layout: every
> record is now authored whole in one home under `server/scripts/<rev>/<area or feature>/configs/`,
> named by `pack/<world>/<type>.packsources` (docs/PACK_REVCONFIG.md, "The content layout as it is").
> Where it names a `configs/<rev>/all.<type>` export, a `*.generated.<type>` layer or a tracked
> `_unpack`, read the record in its home; a server-only param is a `server_param=` line.

Branch `wip/torirs-extras-gaps` (main and OSRS-Content). v3 already holds the
finished items (not pushed): main 2f18a1875, aa5cb7aa2, 1df531429; content
b7695b11ce, 8d967be6dc. Items 4-6: content 90d683440f + b8e9a6e71a, main
7d4bc0d1 + the commit after it.

## Items

1. **OB3 decode (DONE, main 2f18a1875).** RS2's FF FF has no trailing-flag
   block; `model_ob3_v1_has_trailing_flag` in
   3rd/rscache/src/forms/model/model_ob3_v1.c. 1126/1126 extras models
   decode; osrs243 63074 model digests unchanged; QBD and a tormented demon
   seen in a hidden client.
2. **Summoning skill guide empty (DONE, content b7695b11ce + main aa5cb7aa2).**
   The world's db rows had no dbindex of its own (gen_dbindex --world), and
   CfgStore held db row ids in 16 bits (now 32, CFGSTORE_VERSION 2).
3. **Ravenous locust stats (DONE, content 8d967be6dc + main 1df531429).**
   60/60/60/60/60, 100 hp from 2009scape npc 7330 (its other form).
4. **Client-driven summoning tests (DONE, this branch).** All nine pass on
   the private debug client against a private torirs_extras pair: phase1,
   phase4, 4c, 4d, 4e, 4f, 5b_runtime, 6b, 7d. Causes fixed:
   - tests logged in on Tutorial Island: `world.seed_save` (fresh_lumbridge
     fixture, manifest user `testc`), `TORIRSSERVER_SKIP_WELCOME=1` in
     client_env; saves are `testc.ini` (`world.save_path`), not guest.ini.
   - the manifest's `cheat=setlevel ... summoning 99` fires on every run
     without TORIRS_NET_CHEAT, so "no summoning" runs had 99:
     `torirs_extras_world.no_cheat_manifest(as_world=)` writes a cheat-free
     copy (as_world=torirs for phase1's base pair: the client refuses a
     torirs cache under the extras client revconfig).
   - the frame is 807 wide (manifest UI): side-panel clicks moved ~+42 px,
     the 3D view's Obelisk is at 505,195 standing on `world.HOME`.
   - CONTENT: the summoning orb never showed: 12004 read %var6226/6228,
     which are 243's own varps since the 241 upgrade. familiar_active and
     familiar_special are now client records 6275/6276, transmitted
     (configs/torirs_extras/varp.names + summoning.varp, server summoning.varp,
     summoning_orb_modern_init.cs2).
   - CONTENT: summoning_familiar.if onload still named 969|13 / 969|35
     (stale group); now 12000|13 / 12000|35, so the familiar tab's head
     model and points text fill (phase1). torirs_extras client cache
     differs from baseline only in that interface.
   - CONTENT: summoning scripts armed static components at slots 0..0; the
     client keys a static component at child -1 (now -1,-1 in
     summoning_tab.rs2 / summoning_infuse.rs2).
   - CLIENT: `entity_spotanim: combine` lost its id in 333396626; it now logs
     `id= element= slot= seq= frame=` per drawn graphic (src/app/app_entity_sync.c).
   - stale test pins: orb sprite hashes, iface ids 969/970 -> 12000/12001,
     EMIT kind 5 -> 6, npc-head model id, obelisk element id, menu texts
     `<op> @lre@<name>`, saves name objs/varps/containers
     (`[container.summoning_bob]`), varps by name in 5b_runtime, starter
     backpack is empty (6b gives leather_gloves), spill is now checked as a
     `Take @lre@Leather gloves` row (the rev-239 wire=80 pin is gone), tele
     cheat `tele 0_50_50_24_20`, summoning level-up leaves the points pool
     (`24 = 1 2760`, deliberate: ToriRSServer_CombatAddXp).
5. **Coordinator extras (DONE).**
   - lane wording: no lanes since worlds; comments/docs in both repos say
     world / port / torirs_extras (gen_familiar_normal_combat.py header,
     "a torirs_extras npc" in server_fields.generated.npc, check_curses_isolation
     names, tools' LANE vars, QBD shell knob LANE -> MODELS, proc
     `dhide_products_lane` -> `dhide_products_rs2012`). Kept: "XP lane",
     "damage lane", render-pass "lane", pack_names_migrate.py (documents
     the migration itself).
   - tools/check_summoning_isolation.py REWRITTEN, not deleted: the worlds
     design's isolation is folder and list membership, and the check now
     asserts exactly that (no other pack/<world>/ names a summoning file or
     a torirs_extras path; only torirs_extras' script.packsources lists
     server/scripts/torirs_extras/; every summoning_* file sits in a
     torirs_extras folder; no .rs2 outside it names a summoning_ symbol;
     bare `summoning` binds only stat 24 in the world's stat.pack). 5303
     checks on the tree; a planted leak in a scratch copy fails all four.
     The old version looked for ported/ lane paths and failed with 1504
     errors. src/makefile test-port line unchanged.
   - selftest_curses_sa_energy_scale registered (torirs_server_world_selftest.c,
     gated on the torirs_extras world like the TD probe).
6. **Gates (DONE):** gates.sh all zero; check-pack-revconfigs clean (names
   comment edits need no regeneration); osrs243 and torirs client caches
   identical to pairs/integ. 9/9 tests pass after the final pair rebuild.
   `--selftest` on the torirs_extras pair: the curses stanza passes; the
   run's other 248 FAILs are osrs243 expectations that don't hold in that
   world (skill guide 23680 vs 860, rev-239 chat literals), not from this branch.
   Not done, noted: docs/summoning_port/roster_boundary_530.json generator
   drift; tools/torirs_runelite/rldrive.c still reads `<content>/ported/`
   (empty) and not configs/<world>/*.names; tracked stale lane outputs
   server/scripts/build_{curses,summoning,summoning_curses,rs2012}/ in
   OSRS-Content.

## How to run

```sh
X=$PWD/build/extras_gaps_private
# OPT=0 client (TORIRS_LOG is compiled out under OPT=1; the tests read it).
# Linux needs libsdl2-dev libgl-dev mesa-common-dev; SDL_VIDEODRIVER=dummy.
make -C src OPT=0 PLATFORM_OBJ_BASE=build_gaps_dbg PLATFORM_TARGET=torirs_gaps_dbg \
  EMBED_SERVER=1 TORIDRAW_OPT=1 ENABLE_ASAN=0 -j2 all
# private pairs (after content/script edits)
make -C src PLATFORM_OBJ_BASE=build_gaps SERVCACHE_EXTRAS_OUT=$X/servcache/torirs_extras \
  torirsserver-servcache-torirs_extras
# regenerate the world pack after a configs/torirs_extras/*.names change
make -C src pack-revconfig-torirs_extras
# tests: prefs in $X/prefs; logs in $X/tests/<t>.log; phase1 also wants
# a torirs pair at $X/servcache/torirs (BASE_PAIR=)
$X/tools/run_tests.sh phase1 phase4 phase4c phase4d phase4e phase4f phase5b_runtime phase6b phase7d
# one hidden client run with a seeded save: RX_HOME=1 stands on world.HOME
RX_HOME=1 RX_CLIENT=src/torirs_gaps_dbg python3 $X/tools/run_extras.py <out-stem> <frames> "<clicks>" "<cheats>" K=V...
```

Scratch under build/extras_gaps_private/ (gitignored): tools/ (run_tests.sh,
run_extras.py, relane.py), servcache/ (private pairs), prefs/, shots/,
tests/, logs/.

# torirs_extras gaps: handoff (2026-12-12)

Branch `wip/torirs-extras-gaps` (main and OSRS-Content). v3 already holds the
finished items (not pushed): main 2f18a1875, aa5cb7aa2, 1df531429; content
b7695b11ce, 8d967be6dc.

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
4. **Client-driven summoning tests (IN PROGRESS, this branch).**
   Passing on the private debug client: phase4, 4c, 4d, 4e, 4f, 7d.
   Not yet passing / not run: phase6b (6 errors), phase5b_runtime, phase1.
   Causes found and fixed on this branch:
   - tests logged in on Tutorial Island: `world.seed_save` (fresh_lumbridge
     fixture, manifest user `testc`), `TORIRSSERVER_SKIP_WELCOME=1` in
     client_env; saves are `testc.ini` (`world.save_path`), not guest.ini.
   - the frame is 807 wide (manifest UI): side-panel clicks moved ~+42 px,
     the 3D view's Obelisk is at 505,195 standing on `world.HOME`.
   - CONTENT: the summoning orb never showed: 12004 read %var6226/6228,
     which are 243's own varps since the 241 upgrade. familiar_active and
     familiar_special are now client records 6275/6276, transmitted
     (configs/torirs_extras/varp.names + summoning.varp, server summoning.varp,
     summoning_orb_modern_init.cs2).
   - CONTENT: summoning scripts armed static components at slots 0..0; the
     client keys a static component at child -1, so the cache masks answered
     (orb offered all three ops + a dead target row). Now -1,-1 in
     summoning_tab.rs2 / summoning_infuse.rs2 (stats cell calls left at 0,0,
     same as the base skill guide).
   - CLIENT: `entity_spotanim: combine` lost its id in 333396626; it now logs
     `id= element= slot= seq= frame=` per drawn graphic (src/app/app_entity_sync.c).
   - stale test pins: orb sprite hashes (tool reproduces the tree), iface ids
     969/970 -> 12000/12001, EMIT kind 5 -> 6 (UITREE_EMIT_MODEL), npc-head
     model id, obelisk element id, menu text `Release @lre@Clockwork cat`,
     saves name objs and varps (4f parse_save, 7d save_varp by name).
   Next: phase6b - first run's Store menu did not open BOB (check the NPC
   right-click at 492,250 / row 492,283 and the BOB backpack slot 260,233 by
   grid-probing as done for the Obelisk); then 5b_runtime (guest.ini ->
   world.save_path + seed_save, coordinates), then phase1 (needs a private
   torirs pair as --base-pair).
5. **Coordinator extras (NOT STARTED):** reword lane comments (list in the
   coordinator brief, plus gen_familiar_normal_combat.py write_npc header and
   server_fields.generated.npc "a lane npc"); rewrite or delete
   tools/check_summoning_isolation.py (+ its test-port line in src/makefile);
   register selftest_curses_sa_energy_scale.
6. **Gates not yet run on the branch:** check-pack-revconfigs (extras pack
   regenerated here), torirsserver-scripts(-torirs, -torirs_extras),
   check-script-pack-inputs, pack_cache_compare osrs243/torirs vs HEAD,
   selftest x3, four servers --check-world. Not fixed, noted:
   docs/summoning_port/roster_boundary_530.json generator drift.

## How to run

```sh
X=$PWD/build/extras_gaps_private
# OPT=0 client (TORIRS_LOG is compiled out under OPT=1; the tests read it)
make -C src OPT=0 PLATFORM_OBJ_BASE=build_extrasgaps_dbg PLATFORM_TARGET=torirs_extrasgaps_dbg \
  EMBED_SERVER=1 TORIDRAW_OPT=1 ENABLE_ASAN=0 -j8 all
# private torirs_extras pair (after content/script edits)
make -C src PLATFORM_OBJ_BASE=build_extrasgaps PLATFORM_TARGET=torirs_extrasgaps EMBED_SERVER=1 \
  TORIDRAW_OPT=1 SERVCACHE_EXTRAS_OUT=$X/servcache/torirs_extras torirsserver-servcache-torirs_extras
# regenerate the world pack after a configs/torirs_extras/*.names change
python3 tools/pack_revconfig_init.py --content $PWD/OSRS-Content/osrs-content --name torirs_extras \
  --pure --wire osrs243 --base $PWD/cache.osrs243 --world-client configs/torirs \
  --world-client configs/torirs_extras \
  --client-revconfig $PWD/revconfig/torirs_extras/client_revconfig_torirs_extras.ini \
  --scripts $PWD/OSRS-Content/osrs-content/server/scripts/build_torirs_extras --force
# tests: TORIRS_PREFS/TORIRS_EDITOR_* in $X/prefs; logs in $X/tests/<t>.log
$X/tools/run_tests.zsh phase4 phase4c phase4d phase4e phase4f phase6b phase7d
# one hidden client run with a seeded save: RX_HOME=1 stands on world.HOME
RX_HOME=1 RX_CLIENT=src/torirs_extrasgaps_dbg python3 $X/tools/run_extras.py <out-stem> <frames> "<clicks>" "<cheats>" K=V...
```

Scratch under build/extras_gaps_private/: tools/ (run_extras.py,
run_tests.zsh), commit_paths.zsh (temp-index commit), decode/ (model
before/after digests), servcache/torirs_extras (private pair), shots/ (crops),
tests/ (logs, out_<test>/ frames). Objdirs src/build_extrasgaps* were removed;
rebuild them with the commands above.

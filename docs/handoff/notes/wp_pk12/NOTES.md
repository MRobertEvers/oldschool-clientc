# pk12 notes (area-then-world layout) -- state at the owner's stop, 2026-12-15

## Heads
- Code: claude/maped-redesign-pk12 = a4e1f57f78 (WIP), on f551c9d039. Worktree occ-maped-pk12, clean. Nothing pushed.
- Content: NO commit and no change. WSL ~/mi-pk12/OSRS-Content is clean, detached at fe3c716402 (integration's pin). No transfer ref.
- WSL ~/mi-pk12 code clone: at f551c9d039 plus untracked copies of the three tools (same text as the commit). No WSL-only commit.
- ~/pk12trial (3.8 GB; git worktrees of both WSL clones): the tool applied to a trial copy, uncommitted, made by the FAULTY tool
  (below). Throw away: trial.sh deletes and remakes it in about a minute.
- Nothing of mine is running. C: 13 GB free at the stop (19 at the start; other agents build there too), WSL 785 GB.
- Objdir build_mipk12, ports 51100-51199 (neither used yet). cache.osrs1/243 in ~/mi-pk12 are symlinks into ~/mi-pk.

## Done
- tools/content_layout.py: home(feature, world, name), split, unpack_dir, build_scripts: the ONE place a Python tool chooses a path.
- tools/scripts_move.py plan/apply/check; tools/test_scripts_move.py (0 failures on Windows; in no make target and not in
  tools/check_maped.expect yet).
- NO reader is changed. No world was built, no identity/checker/trace proof was run.

## KNOWN FAULTS in scripts_move.py (found by the last trial, not fixed)
1. Only 1 of the 4 SPLITS runs. make_plan looks for `^\[<pattern>`, and three patterns end in `$`, which never matches before `]`.
   Match the pattern against record_names() instead. Add a test that all four split; the plan must say "4 split".
2. Not idempotent: a second plan rewrites 26 mentions in 17 files, e.g. `scripts/<feature>/torirs` -> `clientscripts/<feature>/torirs`
   (the clientscript rule in Rewriter.token accepts a <placeholder> as the world). Accept only <rev>/<world>-like placeholders and
   only when what follows is not a world. The test's second-plan check did not have such a line: add one.
3. tools/organize_data/*.tsv and the tool's own files were written CRLF-unaware: on Windows run it only on an LF tree (use WSL).

## Inventory (f551c9d039 + fe3c716402; re-run after the merges)
- 26,939 files move, 3 `.revision` markers go. server/scripts: osrs243 12,965; osrs1 2,874; torirs 15; torirs_extras 155.
  configs/<world> records+notes: torirs 5, torirs_extras 424. clientscripts: 210 / 10,266 / 4 / 21.
- List lines 41,518 in 82 lists: osrs1 2,872; osrs243 12,686; torirs 12,704; torirs_extras 13,256.
- Organize tables: 680 files, 236,999 homes in folder/file columns. Mentions rewritten: 281,229 (266,447 are the two resolved.tsv).
- By hand: 902 program lines in 185 files (<plan>/hand.tsv). Not complete: a variable root plus a walk may not be in it.
- Clashes scripts/ vs configs/: 0. curses.varp and summoning.varp: two files, distinct records -> one file (JOINS; stops if a record is
  in both). Two summoning/PROVENANCE.md -> the records' one is PROVENANCE.records.md.

## Choices and main's rulings
1. Selftest ledgers -> selftest/osrs243/ at the content root: YES. Never touch the owner's Shots repository. Nothing may break for
   someone who has not moved the images: a missing screenshots folder is reported, it does not stop a selftest.
2. Feature paths accepted: areas/area_thistlewick, quests/quest_thistlewick (with thistle_den), seasonal/halloween2026,
   interface_settings_side (torirslive.enum), skill_summoning (cohorts/ for the 78 familiars), skill_prayer/<world>/curses/,
   bosses/boss_queen_black_dragon, bosses/boss_tormented_demons.
   - Halloween checked: of osrs243's records named hwNN/halloween/hween 1,258 are in seasonal, 66 in eight other folders, 0 in
     holidayevents (one file, xmas_yoyo.obj). So seasonal stands. NOT yet told to main.
   - check_summoning_isolation must run on the new layout and still mean something: its CLIENT_DIR/SERVER_DIR and part 4's walk need
     the new places (part 4: read the other worlds' script.packsources instead of walking).
3. rs2012.* split BY USE: done in the SPLITS table (inv4.py): 39 records only the Tormented Demons use (3 npc, 15 seq, 14 obj,
   7 spotanim). Both bosses or neither: stay with QBD (44 used by neither; rs2012_obj_14484/14485 used by both; rs2012_loc_40260 is
   on a map too). Ids and bytes must not move: to be proven.
4. build/scripts/<world>/ and build/serverpack/, untracked, osrs243 not special: YES.
5. scripts/_unpack/<rev>/all.<type>, untracked: YES; check_world_files must still refuse a list line naming it.
6. Path rules outside the packer all go: lists decide. Delete sscompile's --src folder mode once its callers use --sources.
7. A fast-tier check must fail on any `server/scripts/` left in src/, 3rd/, tools/, test/, with an explicit allow list for history docs.
- Spawn reload's `areas/world/configs/` boot-only rule (torirs_server_content.c ~3118): main wants to know what it protects before it
  goes. From reading: it refuses a live re-read of the generated world spawn files and reports "restart needed". It is reached only when
  the spawns came from text; a server booted from a server cache refuses earlier, and the cache reload (WorldReloadSpawnsStaged)
  applies every file alike. I found no technical reason in the code. live_reload_test.c:518 asserts the refusal. NOT yet told to main.

## Readers: all still to change
- Compiler: --src mode (ssc_main.c, ssc_service.c, ssc_build.c, ssc_compile.c collect_sources, ssc.h). Callers: src/makefile:9783,
  tools/content_selftest.py, cox_sim.sh, cox_verify.sh, cox_compile_check.sh; tests debug_dap_test.c, ssc_service_test.c,
  maped_script_check_test.sh; SSC_CompileDir in ssc_test.c and ss_wide_ids_test.c.
- Server: torirs_server_boot.c:161, content.c (walk_configs with no world, spawn reload), scripts.c scripts_scan_newer,
  packcheck.c walk_new_sources, control.c:630, pack.c prune_doors, servpack.c:50, world_selftest.c:89/99.
- rscache_serverpack.c fingerprint walk; cachepack cp_organize, cp_unpack, cp_assets.c:118 (kind folder "scripts"), cp_names.c, main.c.
- torirspack_submit.c (build_<world>), src/makefile world recipes, src/maped/{foundations,tools-panels,live-editor,check}.mk.
- src/web/script_panel.{mjs,html}, tools/websession, tools/runescript-lsp/src/world.c, the rest of hand.tsv.
- C twin of content_layout.py to write: 3rd/rscache/src/rscache_treehome.{h,c}.
- WAIT for PK8/PK10/PK11: cp_pack.c cp_walk.c cp_revconfig.c pack_revconfig_init.py src/editor/* torirs_maped_links.c (and links_wire,
  catalog, import, accounts, live: PK11 edits most of them).
- Script ids: none found in torirs_server_save.c (its `script =` is the random generator's state). Accounts, sessions and the devstore
  only lightly grepped: still to prove.

## Next steps
1. Fix faults 1 and 2 with tests: python tools/test_scripts_move.py
2. Trial: MSYS_NO_PATHCONV=1 wsl.exe -e bash -lc 'bash <this folder>/trial.sh'; the second plan must say 0 files, 0 mentions.
3. Compile each world old and new with sscompile --sources; compare scripts by name (only ids and debug paths may differ).
4. Readers outside the waiting files; wire test-scripts-move and the old-path check into the fast tier.
5. When main says PK8/PK10/PK11 are in: merge integration, re-run plan (new problems stop it), apply, full proof as in the brief
   (wp_pk6/reh/ has the build, diff, sem and official scripts).

## Traps
- spawn.packsources is in load order: never sort it. `// official-hash` notes hold a hash of the official file's BYTES: rewriting
  comments in that file changes it, so the notes need new hashes if any are left after PK8.
- sscompile numbers scripts in path order: ids renumber in a from-nothing build.
- REMAP_MARKER, the first line of rs2012.*, is read by src/engine/proctex/test/rs2012_material_bake.c: a split keeps it in the old file.
- A long heredoc is refused by the Windows shell: write files with the Write tool. WSL's /tmp was emptied once between calls.

## The owner's steps for OSRS-Content-Shots (written from selftest/quests/README.md; NOT run or tested)
The images are untracked in OSRS-Content, so a pull moves the ledgers and leaves the images behind. After pulling the move, from the
client repository's root (the Shots git directory is its sibling, ../OSRS-Content-Shots):
    C=OSRS-Content/osrs-content
    git -C ../OSRS-Content-Shots status                  # commit anything open first
    # move the images in, keeping the ledgers already there
    (cd $C/server/scripts/osrs243/selftest && tar cf - .) | (cd $C/selftest/osrs243 && tar xf -)
    git -C ../OSRS-Content-Shots config core.worktree "<absolute path of $C/selftest/osrs243>"
    git -C ../OSRS-Content-Shots status                  # expect no change: paths inside the folder are the same
    # only when that is clean: delete $C/server (old images, old build output)
To go in the content README and selftest/osrs243/quests/README.md when the move is applied; the .gitignore image lines move too.

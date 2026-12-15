# pk8 notes (revision session client = the pure client) -- keep current

## Where
- Worktree occ-maped-pk5 on branch claude/maped-redesign-pk8 (from integration 656c360414).
- WSL ~/mi-pk: code = my branch (sync.sh = committed tip); content clone ~/mi-pk/OSRS-Content branch
  claude/maped-redesign-pk8 = 7ad8cee14c (on 3c20ae2bfa); module store ref transfer/pk8-content.
- Proof: base = ~/mi-pk/build/w656 (code 656c360414, objdir build_mipk8b) on content worktree
  ~/mi-pk/build/pk8tree/base (3c20ae2bfa); new = ~/mi-pk on the clone. Pairs in ~/mi-pk/build/pk8keep/{base,new}.
- Scripts: measure.sh decode.sh keydiff.py (step 1), submit243.sh time_legacy.sh time_pair.sh time243.sh,
  build.sh sem2.sh (proof), wsync_win.sh/wsync.sh/sync.sh.

## Commits (code)
- b9ac0584ff register row-twice refusal; editor reads server_section (own = not client)
- 860abf718b every session builds its pair; seed + builder; crcs refusal names records; legacy deleted
- b4e39ce739 tools/check_maped.expect (seed test slow; cp-incremental gone) -- the one tools/ file
- 43056c614c content pin 7ad8cee14c ([npc.desc] once)
- dd4dbcf174 comments

## Step 1 (656c360414/3c20ae2bfa): 4 groups (2/6 2/9 2/10 255/2). loc category 3852 + desc 3475;
   npc desc 3107, param_14 (attackrate) DROPPED on 2305; obj category 32. Cause: PROJECTED view
   (register client=drop for attackrate; desc/category encoded native, server_section ignored).

## Timings (WSL, osrs243 revision session)
- legacy (make maped-run-build): first 19.6 s; no change 1.6; script 2.5; spawn 1.6; loc name 8.3 (built, wrong).
- pair (torirspack submit): first 51 s from nothing / 10.0 s with whole seed; no change 0.4; script 3.4;
  spawn 2.5; loc name REFUSED 4.9 s; reverted 6.1.

## Tests so far
- test-torirspack-seed 256 s passed (every case == from-nothing bytes)
- test-live-editor 294/0; editor-records 100/0; torirsmaped-embed 195/0; maped-world; torirspack-submit;
  test_band 67/0 (by hand: rscache standalone build broken pre-existing, fileno/_GNU_SOURCE)

## replaces/ (owner 2026-12-15: "The pack file specifies the file. There's no overriding or replacing")
- Root cause (no fix by me; PK10 removes every path-based distinction in cp_pack.c pack_type): pure client takes
  revision records only from origin_rank 0 files and world records only from files directly in a client-root
  folder (configs/<world>/); a server/scripts/<world>/replaces/ copy is neither -> its records leave the CLIENT
  for every type (measured 20 types: loc 37, npc 32, obj 20, overlay 497, underlay 235, enum 1, varp 1, dbrow 111,
  ...); the SERVER keeps them. Old code (656c360414) the same. Scripts: repl_all.sh, rep_decode.py, replaces.sh.
- Integration content fe3c716402: 25 replaces/ files, all .rs2; no config record file copied.
- My editor "remove an identical copy" (550b50523b) taken back in df611abe28. run.sh client part now
  path-independent (1b52abbb03): editor path + another path in the world's tree. Expected to FAIL until PK10.
- Where the editor / editor server give replaces/ (or a mirrored path) a meaning today (NOT changed):
  * src/editor/editor_host_local.c cfg_base_files (~1880-1940): a world's save of a revision-home record writes
    the world's WHOLE copy at server/scripts/<world>/replaces/<path below server/scripts/<rev>/> (whole_copy);
    cfg_world_own (~1846): configs/<world>/ or replaces/ = the world's own record file.
  * editor_host_local.c list_note_file (~818-900): a created replaces/ file takes the official file's list
    line (mirrored path server/scripts/<rev>/<rest>) with `// official-hash <h> of <official>`; its removal gives
    the official line back. editor_host_local.c:464 reads the `// official-hash` note (list text edit).
  * src/editor/editor_records.c:188 Editor_RecordsIsBase: a replaces/ file counts as a base layer (rank).
  * src/editor/panels/edpanel_record.c:~565: layer label "in <world>'s copy of <file>".
  * src/torirsmaped/torirs_maped_links.c: arrows (official -> copy) from list lines under /replaces/ (~360-420,
    official-hash read), LinksOfficialChanged (~1521, "changed upstream": official hash vs now), LinksPlanCopy /
    Make copy (~1590-1600 writes server/scripts/<world>/replaces/<p>), the world's first feature folder skips
    replaces (~1452-1461), the copy label "<world>'s copy under replaces/" (~649), compile sets (~329).
    torirs_maped_links.h:32,70,303-305,510,539.
  * src/agent/agent_verbs_links.c:661 (Make copy verb text); edpanel_triggers.c:4848 (tooltip).
  * src/editor/editor_alloc.c:1538/1591: "replaces" is a reserved world name.
  * tests: editor_lists_test.c (275-288, official-hash 203-224), editor_records_lookup_test.c (test_world),
    links_test.c (83-135, 540-577), editor_alloc_test.c:1366, live_e2e/run.sh floor part (~596-611).
  * tools: pack_revconfig_init.py:688 comment; check_world_files.py has no replaces/ rule (grep).

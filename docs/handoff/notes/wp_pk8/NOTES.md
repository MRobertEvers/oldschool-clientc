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

# STOPPED 2026-12-15 by the owner (state to resume from)
## Heads
- Code: branch claude/maped-redesign-pk8 = 85e852d77b (WIP). Below it: 36e0a838db (merge of integration f551c9d039, PK9), d34ff8c8bd (last finished commit).
  WSL ~/mi-pk is at 36e0a838db, no WSL-only commits. Code pins OSRS-Content 23d338f058 (an ancestor of the content head), NOT the content head.
- Content: ~/mi-pk/OSRS-Content branch claude/maped-redesign-pk8 = 146c16eab3 (WIP) = module store refs/heads/transfer/pk8-content.
  = 23d338f058 (merge of 7ad8cee14c [npc.desc] with fe3c716402) + the 25 scripts out of replaces/.
## Proven, and on which head
- Code through 27b634e977 + content 7ad8cee14c: four clients 0 groups differ, osrs1/osrs243 = official, checker 0 (the proof above).
- Code d34ff8c8bd + content 7ad8cee14c: test-devstore-serve-refused 6/0. Running editor (osrs243 session, the code before the crash fix): refused loc name
  says record, key, "make this change in a world"; the Record panel refuses the edit at save.
## NOT run
- After the crash fix (d34ff8c8bd) the editor itself was not driven again: only the service test covers refuse -> put back -> build.
- Anything on 36e0a838db except base builds of torirs and torirs_extras (ident/unrep_base, build/pk8keep/unrep_base). 85e852d77b was never compiled.
- The script proof of the 25-file move (unrep_base vs unrep_new): stopped in unrep_new torirs. No result.
- For pk8: WSL check-maped table, incremental quick tier, devstore codec/store/serve, Windows table, test-live-editor after d34ff8c8bd.
## Known failures
- live_e2e `client` and floor-decode parts fail until PK10's packer is in (records of a world's file left the client).
- 85e852d77b holds PK10's editor changes as they were at da39950968: they STILL use the replaces/ path.
## Next steps
1. Script proof: S=<this folder>; content 23d338f058 is the worktree ~/mi-pk/build/pk8base.
   bash $S/build.sh unrep_new ~/mi-pk/OSRS-Content/osrs-content torirs torirs_extras   (unrep_base is built)
   then diff ident/unrep_base/<w>.{client,server}.tsv with ident/unrep_new, and bash $S/sem2.sh unrep_base unrep_new torirs torirs_extras.
   Want: clients 0, checker 0, script groups differ by path and number only. Then commit non-WIP, push the ref, tell main.
2. Editor (design decided, editor_worldfile.h written, nothing uses it):
   - cfg_base_files: a listed file under the world's tree that states the record -> save into it; else Editor_WorldFile(VERSION) of the one
     listed file that states it, taking its list line (any owner's file, configs/ included); dump or export -> refuse; no file -> RECORD.
     Target already listed: append the source's blocks to it and drop the source's line. Target on disk but not listed: refuse in a sentence.
   - list_note_file: created -> the source is passed in (PK10's `replaced`); Make copy's plan tells the local host "this new file is the version of
     that one" (PLAN_COPY in torirs_maped_links_wire.c), never worked out from the path (a new Add-trigger script may have an official file's
     relative path). Removed -> read the source from the `// official-hash <h> of <path>` comment above its line.
   - editor_records.c rec_rank: revision 0, own 1, another world's 2, and 3 only for server files of an unorganized (export) tree; IsBase = rank <= 2.
   - links: arrows from the comment only; drop LINK_OWN_COPY, the /replaces/ rules in links_config_rank, LinkOrigin, the feature-folder scan
     (use BESIDE the record's file, FEATURE when given); PlanCopy = VERSION, ALREADY when the list names the copy and not the official.
   - edpanel_common.c edp_record_layers (the IsBase(path, 3) trick), edpanel_record.c:571 label, edpanel_triggers.c:4848 tooltip,
     agent_verbs_links.c:661, editor_alloc.c k_reserved and its sentence, tools/revconfig_new.py reserved names, tools/runescript-lsp world.c/.h + test.
   - move the other new-file paths onto Editor_WorldFile: editor_alloc.c:1289, builder_model.c:676, editor_shop.c:75, editor_snippets.c:690/712,
     edpanel_{encounter,npcdoc,instance,record}.c, catalog.c:5779, editor_host_local.c:1994.
   - docs: AGENT_API.md ~965-1019, PACK_REVCONFIG.md 42-46, 568, 1074-1090, 1292, 1323, 1390, ORGANIZE.md 490.
   - tests: editor_lists, editor_records_lookup, links, editor_alloc, live_e2e/run.sh floor part; new: fail when a list names `replaces/` or such a folder exists.
     PK10 puts its 8 config files at the worlds' own paths: look them up through the world's list.
3. Drive the editor (torirs session: a record and a script osrs243's files state; save, Submit, read file, list line, decoded client). Needs PK10.
4. Order of merging: PK10 with PK11's tables, then pk8. Then the merged short proof, WSL table, Windows table alone.
## Traps
- src/editor, src/torirsmaped, src/maped/test resolve to pk8's side (main told PK10 to stop there).
- PK12 moves files to scripts/<feature path>/<world>/<file>: only editor_worldfile.h may know the layout.
- The service crash came from session_free while the kept server builder pointed into the layout (resident_server_hold); any new failure path needs it too.
- WSL ptrace is blocked: for a service crash use `prlimit --pid P --core=unlimited:unlimited`, then gdb on ~/mi-pk/core.<pid>.
- Do not wsync or edit ~/mi-pk while a proof builds there. grep -r over src takes minutes on Windows: use git grep.
- Leftovers of mine to delete: ~/mi-pk/build/pk8agent and ~/mi-pk/build/pk8base (worktrees: git worktree remove), ~/mi-pk/build/sessions/osrs243@693d8add,
  ~/mi-pk/build/pk8keep. pk8agent's content has two or three test spawn rows in quidamortem.spawn: never commit from it.
- tools/ files touched: check_maped.expect, devstore_serve_check.py.

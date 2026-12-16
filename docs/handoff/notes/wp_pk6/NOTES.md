# pk6: a home for every `_unpack` record (notes, kept current)

Worktree C:\Users\mrobe\Documents\git_repos\occ-maped-pk6, branch claude/maped-redesign-pk6 (from pk5 e15c2f9fc2;
resolved.tsv identical to 605bcdc5fc). Content read ONLY from WSL ~/mi-pk/OSRS-Content/osrs-content (36cd3172ff).
Commits: 7893f31e1c (tool, resolver, tests), df70f44d90 (brief, no stay from 0500), 2f5f066d65 (final rules,
proposals, docs). Nothing pushed.

## Resume

    W=/mnt/c/Users/mrobe/Documents/git_repos/occ-maped-pk6
    S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl
    wsl -e bash -lc "python3 $W/tools/organize_unpack.py build --content ~/mi-pk/OSRS-Content/osrs-content \
      --resolved $W/tools/organize_data/resolved.tsv --out $S/wp_pk6/run1 \
      --lostcity /mnt/c/Users/mrobe/Documents/git_repos/LostCity_Server/content \
      --squares $W/tools/organize_data/squares/squares.tsv --folder-map $W/tools/organize_data/folder_map.tsv \
      --batches $S/organize/batches --first-batch 500 --key $S/organize_private/holdout_key.tsv"
    (about 50 s; deterministic; rewrites batches >= 0500 and the key rows >= 0500 only)
    then: cp run1/rules_unpack.tsv run1/rules_tables_proposed.tsv into tools/organize_data/
    check: wsl python3 $W/tools/organize_apply.py resolve --content ~/mi-pk/OSRS-Content/osrs-content --out $S/wp_pk6/resolved_with_rules.tsv
           -> 0 problems; 43,283 in _unpack (54,523 - 11,240), 6,432 follows waiting for their target
    tests: python tools/test_organize_apply.py (all pass)

Backups of what I changed in the shared scratch: wp_pk6/holdout_key.before.tsv (the key had 1,765 rows,
all kept; rows for 0500-0622 appended), PILOT_BRIEF.before.md, ANSWER_FORMAT.before.txt.

## Results (run1/report.txt = report_final.txt)

TARGET 54,523 = what the organized tree leaves in _unpack: resolved.tsv's 54,169 + 354 records resolved.tsv
gives a `fallback:absent` home that `cachepack organize --missed=effective` kept in the dump (varp 348, npc 3,
inv 3).

Outcome per record (every target exactly once, checked):
  ruled, homed now ............ 10,803  (rules_unpack.tsv)
  ruled, follows a batched rec.  6,634  (cert/placeholder/bought 584, varbit_of_varp 6,050)
  LostCity table proposal ......  1,034  (floors 729 painted overlays/underlays; idk 305)
  batched (0500-0622) ......... 27,841  (incl. 205 no-name no-user whose values name homed records)
  nothing (no name, no user) ...  8,211  (+205 batched +305 idk proposal = 8,721 strictly no name and no user)

Batches 0500-0622: 123 files, 28,579 lines (27,841 records + 738 held out, 6 a batch, no repeats).

## Rule validation (held out on records that have a home; own contribution removed; chains by a BFS
## that never passes through the record itself). Trusted = >= 90% of >= 20.
users_one_folder: loc 95.2 (14,712), obj 98.4, seq 96.2, varbit 98.8, varp 96.5, enum 98.0, struct 100,
  dbrow 99.4, inv 98.7, spotanim 96.7; npc 88.9 and param 75.5 NOT trusted.
users_one_folder_chain: varbit 100 (317), enum 100 (22), param 100 (22); obj 34, varp 60, dbrow 0 NOT.
name_prefix (>=10 homed same-type records sharing the prefix, >=95% in one folder): 97-99.7 every type.
names_one_folder (all homed records the values name in one folder): struct 93.6, obj 99.9; others NOT.
rig_one_folder (seq frame group): 93.5 (990). dbrow_table_rows: 100 (5,279).
Links on every homed record with a homed target: placeholder same folder 99.7 / same file 85.5;
cert 99.5 / 74.4; varbit with its varp 79.4 / 43.8 (the brief's "certain" rule: applied only to varbits
with NO user of their own); dbrow with its table 81.4 (not used as a rule; dbrow_table_rows instead).
LostCity spot check: of the 10,803 ruled records, 1 has a LostCity record (seq chatgoblin1: ours
interface_chat by its users, LostCity general/goblin.seq): the dump records are nearly all post-2004.
Placement as a rule: mapelement 61%, npc 40% -> hints only. lostcity_name: inv 7%, loc 88.8, seq 86.7 -> hints.

## Step 5: `_unpack` out of git (what reads or lists it once every record has a home)

1. LISTS: every `pack/<world>/<type>.packsources` names `server/scripts/<rev>/_unpack/all.<type>`:
   pack/osrs243 (20 types), pack/torirs (20, osrs243's dump), pack/torirs_extras (20, osrs243's), pack/osrs1
   (14, osrs1's own). A list naming an untracked file breaks every fresh clone. `cachepack organize` writes the
   list (cp_organize.c rewrite_list ~2214): it lists the dump only when it wrote records to it
   (outset_get on R->to_unpack ~1850) and deletes source files it emptied, so a fully homed type loses its list
   line and its dump file by itself: verify on a dry run when the answers are in.
2. THE PACKER/COMPILER read only through the lists (rscache_packsources.c; ssc_service.c varbits from
   varbit.packsources): nothing to change once no list names a dump.
3. `cachepack unpack` (cp_unpack.c cp_unpack_dump_run ~1818): writes the dump and `_unpack/.unpacked`
   (~1994). Refusal (b) reads `.unpacked` (~1488-1509). Compare mode decodes the PREVIOUS CACHE, not the
   previous dump (no dependency on a tracked dump). To change: (a) the provenance in `.unpacked` must live
   somewhere tracked if it is still wanted (e.g. pack/<rev>/unpacked.ini, or only in the commit message):
   docs/UNPACK.md says "Commit it with the dump"; (b) UNPACK.md step 9 ("re-run with --organized; git status
   shows nothing") becomes "`unpack --organized` writes nothing at all" (every record has a home): a flag that
   fails when any record would be written would make it a check; (c) step 7 (new records of a new revision
   land in `_unpack` and are moved out) works locally, but the new revision's lists must not name the dump in a
   commit: a check in check_world_files.py / the world Check ("a list names server/scripts/*/_unpack").
4. `cachepack organize` (cp_organize.c): reads the dump as a source (cache_b ~1595), writes `_unpack` homes
   (~1734, ~1850), keeps `fallback:absent` records in the dump when their block equals it (~1736-1760: the 354
   above). Once rules/answers give them homes their source is `rule:`/`answer:` and they move. After all are
   homed, a `to_unpack` record should become an error ("no home") instead of a dump write.
5. EDITOR: Editor_RecordsIsDump (src/editor/editor_records.c:163) and "organize then edit" on save
   (editor_host_local.c ~1801, Editor_RecordsHomeFor): keep (a new revision's records start in its local dump);
   no change needed for osrs243 once its lists name no dump. Fixtures naming `_unpack/all.*`:
   src/editor/test/editor_records_lookup_test.c (11), editor_cfg_test.c (3), editor_alloc_test.c (2),
   src/torirsmaped/test/catalog_test.c (4): fixtures in temp trees, keep working.
6. TOOLS: organize_apply.py (UNPACK as a home value), organize_records.py (NOT_HOME), organize_unpack.py (reads
   the dump through the lists: a transition tool), test_organize.py (fixture: organize writes and lists
   `_unpack/all.inv`, lines 340-381), test_unpack_dump.py (fixtures in scratch), content_assets.py
   (`--unpacked` = a scratch unpack tree, not the content's), gen_shop_inv_map.py:238 (skips `_unpack` paths),
   pack_client_records_compare.py:260 (old configs/_unpack/<rev> layout in a work dir), port_*.py (LostCity's
   `_unpack`). None needs the content's dump tracked. docs/ORGANIZE.md runbook (`cp -a .../_unpack`,
   `diff -r` organize's dump vs `unpack --organized`): becomes "both empty".
7. CONTENT: OSRS-Content/.gitignore gains `osrs-content/server/scripts/*/_unpack/`; `git rm -r --cached`
   server/scripts/osrs243/_unpack and osrs1/_unpack; README/docs that say "commit the dump" change.
8. osrs1: its dump holds ~59k records (loc 26,210, obj 11,686, seq 6,936, npc 6,199, varbit 3,924, varp 1,053,
   spotanim 1,181, enum 689, inv 514, param 290, idk 84, overlay 124, underlay 80, varc 50) and it has no
   mapping (`resolve --mapping none`): untracking `_unpack` repo-wide needs the same exercise for osrs1, or an
   owner decision for it. osrs243's 8,211 nothing-records (step 4) also block it until the owner rules.
9. LostCity, for contrast: it TRACKS its `scripts/_unpack/<rev>/all.<type>` (225/all.loc 2,200 locs, all.seq
   937, ...): the records nobody homed live there in git.

## Traps found
- The explicit dump states every server param at its standard value (`param=next_loc_stage,null`): every loc
  "uses" those params. Skipped (a param value of null/default/the param's default is no use).
- `_explicit/configs/varc_types.varc` (197 varcs) is a tree home; not used as a folder for evidence.
- selftest/ scripts name records (e.g. selftest/quests/quest_deserttreasure/play): ignored as users.
- 202 varbits follow fallback:absent varps: resolve sends them to general/configs/varp.varbit while organize
  keeps the varp in the dump, until the varp's batch answer lands (varps are in the batches).

## Round 4 (answers 0500-0622) and osrs1 — done 2026-12-15
Commits: e988c574a1 (round 4, resolved.tsv 0 in _unpack), e277607c75 (osrs1 mapping, batches 0700-0772).
Scripts (scratch): wp_pk6/r4/{common4,reconcile4,score}.py (copies in tools/organize_data/reconcile/
build4.py, common4.py, score4.py; they read scratch paths). Outputs r4/out/, r4/holdout_misses.tsv,
r4/resolved_r4.tsv (= committed resolved.tsv).
Re-resolve osrs243: wsl python3 $W/tools/organize_apply.py resolve --content ~/mi-pk/OSRS-Content/osrs-content --out X
osrs1: wsl python3 $W/tools/organize_apply.py resolve --rev osrs1 --mapping $W/tools/organize_data/osrs1 ...
  (osrs1 build: organize_unpack.py build --rev osrs1 --resolved wp_pk6/o1/res0.tsv --namesake tools/organize_data/resolved.tsv
   --batches organize/batches --first-batch 700 --key organize_private/holdout_key.tsv)
When answers 0700-0772 land: copy them into tools/organize_data/osrs1/answers/, re-resolve osrs1 (expect 0 _unpack).
Dry runs (deleted; logs/reports kept in WSL ~/pk6dry/keep): osrs243 7,698 files written (1,462 new), 30 deleted
(20 dumps + 10 one-record cert/placeholder files), 0 errors, 0 missed, no list names _unpack (osrs243, torirs,
torirs_extras). osrs1: 2,613 written (2,602 new), 5 dumps deleted (underlay, overlay, idk, param, varc), 0 errors.
Backups: taxonomy.before.md, PILOT_BRIEF.r4.md.

## osrs1 answers and part 3 (2026-12-15)
Commits: a43ce1e833 (osrs1 answers reconciled, osrs1/resolved.tsv 0 in _unpack), 608b2fab29 (organize refuses
_unpack homes, unpack.origin, check_world_files dump check, resolve --require-homes, tools/organize_folders.py,
docs/ORGANIZE.md part 3, UNPACK.md).
Scripts: wp_pk6/o1r/{common5,reconcile5}.py (copies in tools/organize_data/osrs1/reconcile/).
Folder-move dry runs: wp_pk6/fold/touristtrap, fold/spell3 (moves/lists/refs.tsv, report.txt).
WSL scratch: ~/pk6code (3rd + tools copy, cachepack built from this branch; tests run there),
~/pk6dry/keep (organize logs/reports). Delete both when done (not inside ~/mi-pk).
Tests run: test_organize_apply, test_organize_folders, test_check_world_files (Windows python);
test_organize.py and test_unpack_dump.py with the new cachepack (WSL ~/pk6code). NOT run: make check-maped.

## REHEARSAL of the second move (WSL, own clones) — started 2026-12-15
- Windows branch: merged integration 8436c98009 -> d8be7466b2; ea2f719a73 organize_folders constants merge.
- Code clone ~/mi-pk6 (git clone --shared ~/mi-pk, branch from bundle wp_pk6/pk6.bundle) on LOCAL branch
  rehearsal/pk6 (= d8be7466b2 at start). Content ~/mi-pk6/OSRS-Content (clone --shared ~/mi-pk/OSRS-Content),
  LOCAL branch rehearsal/content at 36cd3172ff. cache.osrs243/cache.osrs1 = symlinks to ~/mi-pk's.
  Objdir build_mipk6; ports 50800-50899; opentrace ~/mi-pk6/build/opentrace.so (pk5's opentrace.c).
- Scripts: wp_pk6/reh/{build.sh LABEL [worlds] (TRACE=1), diff.sh BASE LABEL, sem.sh BASE LABEL, apply.sh, commit.sh}.
  Pairs: ~/mi-pk6/build/keep/<label>/<world>; hashes wp_pk6/reh/ident/<label>/.
### Rehearsal stage 1 (organize + from-nothing proof) — DONE
- base: build.sh base (content 36cd3172ff, code d8be7466b2): 4 worlds rc 0 (2m39).
- apply.sh: resolve osrs243 207,422/0 _unpack, osrs1 59,025/0, both == committed tables; organize osrs243
  7698 written (1462 new) 30 deleted 0 err; osrs1 2846 (2844 new) 14 deleted 0 err; missed 0; lists naming _unpack 0.
- unpack --organized FAILED first (9 then 21 then 2 values): value_as_written lacked the trailing-space escape,
  double-escaped dbrow text, truncated >2 KB values. Fixed 4477041a60 + 889d1ee586. Then osrs243/osrs1: 0
  differences, 0 dump files, pack/<rev>/unpack.origin written, client.crcs unchanged.
- content commits (local rehearsal/content): 6d37a2faf7 organize; 8deb35973a .gitignore + rm --cached (.unpacked x2).
  (git identity set LOCALLY in both clones: Matt Evers, as on Windows.)
- build.sh applied (TRACE=1): clients 0 of 39799/121692/121697/123896 groups differ; servers differ only 32/4 +
  255/32 (the inputs list); traced opens of dump/export/generated: 0 (6.8k-24k opens logged per world).
- sem.sh base applied: 0 differences on all four servers.
- OFFICIAL caches: applied osrs243 client vs cache.osrs243: 0 of 121692 groups differ (every archive, stored
  container sha1); osrs1 vs cache.osrs1: 0 of 39799. Per-archive counts in ident/official/*.tsv.
- seed.sh applied: revision session rc 0, world session rc 0; traced dump/export/generated opens 0 / 0.
- The pk5 "4 groups": the REVISION SESSION's live client cache (maped-client-cache, live-editor.mk:58) differs from
  cache.osrs243 in 2/6 (loc), 2/9 (npc), 2/10 (obj), 255/2 -- SAME on base (base-content worktree at 36cd3172ff,
  build/sess/base2) and applied: pre-existing. Cause (decoded both, build/cmp): the session client states server
  data: loc category 3,852 and desc 3,475; npc desc 3,107 and params (+10,681/-2,342 lines); obj category 32.
  The from-nothing exact client has none of it.
- world pair warns "Defaults: 32 record(s) and param(s) rely on a value nobody stated": same on base (pre-existing).
- check_world_files (dump check active via .gitignore): 0 problems. check-content-staleness rc 0.
### Rehearsal stage 2 — (a) PASS, (b) STOPPED (checker difference), (c) not started
- Second organize run on the applied tree: 7698/2846 written, 0 new, 0 deleted, git status clean (idempotent).
  Code e05d2b3c96: the tables re-resolved on the organized tree (sources tree/override*, 0 problems).
- (a) move.sh tt osrs243/osrs1: 1 file each (78 / 19 records), 3+1 list lines, 0 mentions; spelling row in both
  mappings; re-resolve 0 problems; organize after = no change. content b056bdb4f0, code e3509ca9e7.
  build a: clients 0 diff (4 worlds); servers vs applied: 32/4 + 255/32 only (32/4 = the server cache inputs
  manifest: exactly the moved path, same content hash); checker base->a 0 differences x4.
- (b) move.sh sp osrs243 (--spelling-only): 15 folders, 276 files (88 records moved, 4 merged, 179 scripts,
  1 renamed wizard.rs2 -> wizard_wizard_tower.rs2, 4 other), 823 list lines in 42 lists; fixrefs.py rewrote 366
  mentions in 203 files (133 code files, rest content), 0 left. re-resolve 0 problems; organize after: 7694 written
  0 new. content da0418ec7b, code 9f77e250ed.
  build b: clients 0 diff; servers: osrs243 32/4 + 1,337 script groups 33/* (each script's debug info holds its
  source path: alkharid -> area_alkharid); torirs/extras also 32/0 32/5.
  CHECKER: 21 differences on osrs243, torirs, torirs_extras: `spawn npc` records compared by position; the
  multiset of spawns is identical (sorted without index: same md5), 6 spawns moved in order (12 diff lines):
  spawn.packsources is sorted by path, so renamed folders change the order spawns load (npc slot order).
  STOP per instructions; reported. Reset to (a): content git reset --hard b056bdb4f0, code e3509ca9e7.
### Rehearsal stage 2 redo (after the spawn-order ruling)
- Code 42d4d6ad56 (Windows branch): spawn.packsources ordered (revconfig_lists ORDERED + header + check,
  revconfig_new, organize_folders in-place, editor Editor_HostListTextEdit `ordered`), tests.
- Rehearsal reset to (a) (old try kept: branches rehearsal/content-b-try1, rehearsal/pk6-b-try1); code merged
  42d4d6ad56 (6c39928d88). Content cefa977a91: spawn list headers "in load order" (4 worlds).
- (b) redo: same 276 files / 823 lines / 366 mentions; spawn list order kept (diff = paths only). content
  aa0e5aa0ed, code ca6b89e4e1. build b2: clients 0 x4; checker base->b2 0 x4. osrs243 (script build state
  reused): 32/4 + 1,333 script groups, ALL equal once the renamed paths are spelled back (pathonly.py).
  torirs/extras (scripts from nothing): 32/0 32/4 32/5 + 4,926 script groups: script ids shifted.
  FRESH osrs243 from nothing (b2f): 4,926 groups differ vs base, ids shifted too.
  32/0 = build identity "layout_hash" (FNV of the revconfig's layout files, incl. the script pack); 32/5 =
  "torirs-script-dbg" (script id -> arg/label names). sscompile numbers scripts in PATH order (ssc_compile.c
  compare_paths qsort; ssc_build.c stage_order): list order does not reach it, a rename does.
- (c): 3 pairs, 38 files (6 records moved, 4 merged: trail.obj, trail.varp, trail_stash.loc,
  taverly_dungeon.npc; 1 constants merged: skotizo.constant; 27 scripts), 114 list lines in 27 lists, 27
  mentions (fixrefs2.py), spawn list untouched. content 48f1e02a6f, code 1000d4f980. build c: clients 0 x4;
  checker base->c 0 x4; servers: 32/0 32/4 32/5 + script groups (ids shift again).
- The 4-group session-client finding for the next package: build path = src/maped/live-editor.mk:56-63
  `maped-client-cache` (a revision session, no MAPED_WORLD): `cachepack pack --incremental --src <content>
  --base <cache.osrs243> --out <MAPED_LIVE_CACHE> --rev osrs243` -- the legacy client pack over a copy of the
  base cache. It re-encodes loc/npc/obj (2/6, 2/9, 2/10 and their reference table 255/2) from the record files
  and puts in what they state that Jagex's cache does not: loc category (3,852) and desc (3,475), npc desc
  (3,107) and the server-added npc params, obj category (32). The pure client (torirspack build --exact, the
  labelled revision's build; maped-world-pair for a world) encodes the keys the cache states (the
  pack/<rev>/<type>.order rows, `249[...]` keeping server-added params out) and is checked against
  client.crcs: it equals cache.osrs243 in every group.
- (old base, state c) test-devstore-serve under the open trace: 35 checks, 0 failed (1022 s); its Submits
  include a square's first copy and square/record/script submits; 434,456 opens logged, 0 of a dump, export or
  generated record file.
### SWITCH OF BASE (coordinator 2026-12-15): integration 2aca7022cb merged into pk6 (d41fe79f13, no conflicts;
  python tests green); content base 60953c828f. The rehearsal is re-run there from the start; old-base
  branches kept (rehearsal/content, rehearsal/pk6, *-b-try1). pk5's ~/mi-pk/build pairs + its objdir deleted
  (authorized; WSL 121 -> 103 GB); effective.tsv kept in ~/mi-pk6/build/apply/.
### New base, stage 1 (code rehearsal2/pk6, content rehearsal2/content from 60953c828f)
- nbase (build.sh nbase): 4 worlds rc 0; vs OFFICIAL: osrs243 0 of 121,692, osrs1 0 of 39,799 groups differ.
- apply.sh: resolve osrs243 207,422 / 0 _unpack, osrs1 59,025 / 0, both == committed tables; organize osrs243
  7,698 written (1,462 new) 30 deleted 0 err; osrs1 2,846 (2,844 new) 14 deleted 0 err; missed 0; lists naming
  _unpack 0; unpack --organized: 0 dump files, origin yes, 0 short decodes, 0 unresolved (both).
  Content d8100683f3 (organize, 5,953 files), 3a8e67d53b (.gitignore + rm --cached of both .unpacked).
- Second apply.sh: 7,698 / 2,846 written, 0 new, 0 deleted, content status clean. resolve2 0 problems; code
  d39563f0a2 (tables re-resolved: osrs243 190,079 tree + overrides/rules; osrs1 58,169 tree + overrides).
- Found: 14 test/ fixture files (test/quests, test/raids, test/waves) carried old-spelling mentions rewritten by
  the OLD (b) fixrefs run but left out of the old (b) code commit (it added src tools docs 3rd only). Reverted
  here; the new (b)/(c) code commits use `git add -u -- . ':!OSRS-Content'`, so test/ is in them.
- napplied (TRACE=1): clients 0 of 39,799/121,692/121,697/123,896; servers 32/4 + 255/32 only (x4); traced dump/
  export/generated opens 0 (x4); checker nbase->napplied 0 x4; OFFICIAL 0/121,692 and 0/39,799.
- seed.sh napplied: revision session rc 0 (17 s), world session rc 0 (55 s); opens 46,457 / 23,347, 0 of a
  dump/export/generated file. World pair "Defaults: 32 record(s)..." warning (pre-existing).
- chk.sh: check_world_files 0 problems (rc 0); check-content-staleness rc 0.
- Content d4e3cd7365: spawn.packsources headers "in load order" (4 worlds; same text as cefa977a91).
### New base, (a) (b) (c)
- (a) move.sh ntt osrs243/osrs1: 1 file each, 3 + 1 list lines, 0 mentions; spelling rows; content c544e9d104,
  code 96462ef49d. Second apply: 0 new 0 deleted, clean. build na: clients 0 x4; servers vs napplied 32/4 +
  255/32 (x4); checker nbase->na 0 x4; OFFICIAL 0/0; chk 0/rc 0; traced opens 0.
- (b) first try (kept: rehearsal2/content-b-try1, rehearsal2/pk6-b-try1): numbers as old base, BUT the second
  organize run rewrote the 4 merged records files (plantation.loc, bandit_camp.npc, king_dragon.npc,
  wizard_tower.npc): organize_folders' merge left two blank lines between the parts and no blank line at the end.
  (On the old base this was hidden: the old (b) content commit was made after an organize run.) Fixed in
  dd95fcb2ad (Windows branch; test: a merge in the organizer's form stays in it; fails on the old code).
- (b) redo on (a) + dd95fcb2ad: plan 15 pairs, 276 files (88 move, 4 merge, 179 scripts, 1 renamed, 4 other),
  823 list lines in 42 lists; fixrefs 366 mentions in 203 files, 0 left; spawn lists: 3 lines changed in place
  (osrs243, torirs, torirs_extras), osrs1 untouched. content 9f0e5667eb; second apply 7,694/2,846 written, 0 new,
  0 deleted, status CLEAN; code b269effa7b (133 files: docs 88, src 16, test 14, tools 6 + tables).
  build nb: clients 0 x4; osrs1 server 0 groups; osrs243 1,338 of 57,177 (32/4, 255/x, 1,333 scripts: ALL
  path-only per pathonly.py); torirs 4,933 of 57,288 and extras 4,881 of 58,205 (32/0 32/4 32/5 + script ids
  shifted, from-nothing script builds); checker nbase->nb 0 x4; OFFICIAL 0/0; chk 0 / rc 0; traced opens 0.
- (c) move.sh nc osrs243 (osrs1 has none of the three folders): 3 pairs, 38 files (6 moved, 4 records merged:
  trail.obj, trail.varp, trail_stash.loc, taverly_dungeon.npc; skotizo.constant merged: 13 + 4 constants, 0 in
  both; 27 scripts), 114 list lines in 27 lists; fixrefs2 27 mentions in 20 files, 0 left. content e70a1df78b;
  second apply 7,690/2,846, 0 new 0 deleted, clean; code 41feaeaf56 (13 files + tables).
  build nc: clients 0 x4; servers vs nb: osrs1 0 of 212; osrs243 295 of 57,177; torirs 56,529 of 57,288 (33:
  56,524, 32: 3, 255: 2); extras 56,431 of 58,205: area_dungeon sorts early, so nearly every later script id
  shifts in a from-nothing script build. checker nbase->nc 0 x4; OFFICIAL 0/0; chk 0 / rc 0; traced opens 0.
### Tests, first pass (state c of try2) -- and what they found
- test-devstore-serve traced (try2 state c): 35 checks, 0 failed (1014 s); 434,342 opens, 0 dump/export/generated.
- check-maped (port-base 50800), run with `bash -c` (NOT -lc): 124 targets, 116 pass, 8 UNEXPECTED:
  * test-chrome-widgets, test-editor-views-web: `node: No such file` -- my invocation (node is on the login
    PATH, ~/bin/node); not the move. all_tests.sh now runs under `bash -lc`.
  * test-editor-cfg ("every file of the revision's dump was read"), test-editor-alloc ("copy: .../_unpack/
    all.loc|npc|obj reads"), test-catalog (scratch floors copied from _unpack/all.underlay|overlay): the
    tests READ THE DUMP. Fixed on the branch, 003d926e03: read through the revision's lists (works with and
    without the dump).
  * test-editor-script, test-editor-records-panels, test-editor-links: OLD-SPELLING mentions the rehearsal
    rewriter missed: after a staged path (`/tmp/work/scripts/areas/lumbridge/`), after `osrs243/` without
    `server/scripts/`, a path ending at the folder (`"…/areas/alkharid"`, `"first areas/lumbridge"`), and
    replaces/ mirrors (`torirs_extras/replaces/areas/alkharid/`). Half-rewritten fixtures fail.
  * the incremental quick / devstore codec+store of that run are VOID: I reset the rehearsal trees for the
    redo while they still ran (my mistake); rerun below on the final state.
- REAL DEFECT found by links_test: replaces/ copies mirror the official path
  (torirs_maped_links.c:399-417 official = server/scripts/<rev>/<p>). (b) renamed the official folders
  but left torirs_extras/replaces/areas/alkharid/scripts/tanner.rs2 and .../port_sarim/scripts/thurgo.rs2
  standing for nothing (the build still compiled them: lists name every file; checker 0 -- but the editor's
  links/Make copy/"changed upstream" lost them). Fixed 7d4fb6d8f0: organize_folders moves every world's
  replaces/<old> copy with its official file (renamed with it); a list re-sorted keeps a comment below its
  header above its path (Make copy's official-hash note: none exist today, but apply would have floated
  them to the top); refs.tsv also finds staged/osrs243/replaces/quote-ended mentions. Tests added.
- Rewriter (scratch reh/fixrefs*.py) widened the same way, plus: skip */backup/ (a historical parity_state
  json named osrs239-content's areas/varrock -- not ours; reverted); fixrefs2 bare names only as paths
  (a first try rewrote "treasure trail" and spellings-table keys -- thrown away, redone).
### Final rehearsal state (try3): code rehearsal2/pk6, content rehearsal2/content
- reset to (a) (try2 kept: rehearsal2/content-bc-try2, rehearsal2/pk6-bc-try2), merged 7d4fb6d8f0 +
  003d926e03 (4608b36b26).
- (b): 15 pairs, 278 files (+2 torirs_extras copies), 825 list lines in 42 lists, refs 361 (content 93,
  tools 11, src 62, docs 195); fixrefs 384 mentions in 205 files, 0 left. content 47d2bd2999; second apply
  7,694/2,846, 0 new 0 deleted, clean; code 81a0394e75 (134 files). Build nb3 (content+code at (b)):
  clients 0 x4; osrs1 server 0/212; osrs243 1,338 of 57,177 (1,333 script groups ALL path-only);
  torirs 4,933, extras 4,928 (ids shifted); checker nbase->nb3 0 x4; OFFICIAL 0/121,692, 0/39,799;
  check_world_files 0, staleness rc 0; traced opens 0 x4.
- (c): 38 files (as before), 114 list lines in 27 lists, refs 30 (content 8, tools 5, docs 17); fixrefs2 27
  mentions in 20 files + by hand the 4 trail generators' os.path.join parts ("trail","configs" ->
  "minigames","game_trail","configs": gen_stash_locs, gen_trail_clue_drops, gen_trail_rewards,
  gen_trail_steps -- the OLD (c) left them pointing at the gone folder). content 8b9af2c34f; second apply
  7,690/2,846, 0 new 0 deleted, clean; code 6ac1de9ce0 (13 files). Build nc3: clients 0 x4; servers vs nb3
  osrs1 0, osrs243 295, torirs 56,529, extras 56,431 (scripts renumbered; 32/0 32/4 32/5); checker
  nbase->nc3 0 x4; OFFICIAL 0/0; chk 0 / rc 0; traced opens 0 x4.
- Windows branch: dd95fcb2ad (merge form), 7d4fb6d8f0 (replaces copies, list notes, refs), 003d926e03
  (editor tests via lists), ae4a6cd615 (ORGANIZE.md part 3 numbers on 60953c828f, (c), what the caches show).
### Tests on the final state (content 8b9af2c34f, code 6ac1de9ce0 + fixes), all `bash -lc`
- check-maped --port-base 50800: 124 targets, 124 pass, 0 UNEXPECTED, 50,956 checks (66 s).
- incremental quick (copy in build/inc): rc 0 in 911 s, "torirspack incremental: every case the same".
- devstore codec 51 checks 0 failed; store 71 checks 0 failed.
- test-devstore-serve under the open trace: 35 checks 0 failed (1,015 s); 434,342 opens, 0 dump/export/generated.
- slow tier one at a time: maped-live-e2e FAILED 2 (143 passed): the world's recoloured underlay_63 is no
  longer configs/torirs/underlay_63.underlay but the world's whole copy
  server/scripts/torirs/replaces/floors/configs/underlay.underlay (+ official-hash note; its list line takes
  floors/configs/underlay.underlay's) -- the editor's DESIGNED rule for a base in a revision home
  (editor_host_local.c cfg_base_files), the test assumed a dump record. Test fixed 263cac6cb4 (both cases).
  maped-live-e2e-revision FAILED 2: `$rev/areas/lumbridge/scripts/hans.rs2` in run_revision.sh, a mention the
  rewriter missed (after `$rev/`); rehearsal 194ffcdd09; organize_folders refs pattern df8d6d92f9.
  Rerun alone after the fixes: maped-live-e2e PASS (281 s), maped-live-e2e-revision PASS (60 s).
  maped-live-e2e-extras PASS 148 s, -play PASS 184 s, -accounts PASS 91 s, maped-session-play PASS 129 s.
- The branch's code (df8d6d92f9) on the UNORGANIZED base content 60953c828f (content clone checked out there,
  then back): check-maped 124/124 pass; maped-live-e2e + -revision pass (309 s). So the test fixes hold on
  the tree with the dump too.
- Checking the clone out to the base and back removed both _unpack folders entirely (a fresh clone's state):
  apply.sh again: 0 new, 0 deleted, unpack 0 dump files, status clean; chk 0/rc 0. FRESH from-nothing build
  (nfresh) with no _unpack folder at all: 4 worlds rc 0; clients 0 vs nc3 x4, OFFICIAL 0/0; checker 0 x4;
  servers: torirs/extras 32/4 + 255/32 only; osrs243 56,784 groups (script ids, from nothing vs nc3's
  incremental).
- Disk: deleted my superseded pairs (nb, nc, old sem dumps) and build_mipk6_opt/tmp (7.6 GB): WSL 111 GB.
- Windows branch, not yet pushed: 42d4d6ad56 d41fe79f13 dd95fcb2ad 7d4fb6d8f0 003d926e03 ae4a6cd615
  263cac6cb4 df8d6d92f9 b7e2b181e8.
### PROMOTION (coordinator: the rehearsal's final commits ARE the apply)
- Content: `git push <oldschool-clientc/.git/modules/OSRS-Content> rehearsal2/content:refs/heads/transfer/pk6-content`
  = 8b9af2c34f. On 60953c828f: d8100683f3 organize, 3a8e67d53b _unpack out of git, d4e3cd7365 spawn lists in
  load order, c544e9d104 (a), 47d2bd2999 (b), 8b9af2c34f (c). No checked-out branch moved.
- Code: `git push <oldschool-clientc/.git> rehearsal2/pk6:refs/heads/transfer/pk6-code` (194ffcdd09); merged into
  claude/maped-redesign-pk6 at f183266b21 (no conflict; ORGANIZE.md part 3 kept as written).
- pk7's request: 719e5d435e organize_records.parse_blocks keys `server_param=` under `param` (organize_unpack reads
  through it): typed by the param, a declared default no use. tools/test_organize_evidence.py (fails on the old
  code: 3 checks); ccce1db8a8 wires test-organize-evidence into the fast tier. (osrs243/osrs1 trees have 0
  server_param lines today, so the committed tables do not change.)
- Pin 9f7f15a401: OSRS-Content -> 8b9af2c34f. git status clean. Windows python tests: organize_apply, _folders,
  _evidence, _worlds, revconfig_lists, revconfig_new, content_cache_stale, server_scripts_stale: all pass.
- Windows content worktree: <scratch>/wp_pk6/content (git worktree of the module store, detached at
  transfer/pk6-content, 1m27s); junctions occ-maped-pk6\OSRS-Content -> it, occ-maped-pk6\cache.osrs243 ->
  occ-maped\cache.osrs243. C: 24 GB free after it. Objdir bpk6. wmake.sh here.
- Windows check-maped ALONE (code 9f7f15a401, content 8b9af2c34f; objdir bpk6, ports 50800+): build 407 s;
  124 targets: 123 pass, 0 known-fail, 1 skip (test-live-editor, as on pk5's run), 0 UNEXPECTED; 50,144 checks;
  wall 679 s. test-organize-evidence, -folders, editor cfg/alloc/catalog/links/script/records-panels all pass:
  nothing Windows-only to fix. Log: wp_pk6/win_cm.log.
- Cleanup: junctions removed with `cmd /c rd` (OSRS-Content recreated as an empty dir), content worktree removed
  (`git worktree remove --force`), occ-maped\cache.osrs243 intact. git status clean. C: 25 GB free. src/bpk6_opt
  (1.9 GB) kept.
- Unpushed on claude/maped-redesign-pk6: f183266b21 (merge of transfer/pk6-code), 719e5d435e, ccce1db8a8, 9f7f15a401.

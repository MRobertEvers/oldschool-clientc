# pk11 notes (step 5: per-world id tables) -- keep current

## Where
- Worktree C:\Users\mrobe\Documents\git_repos\occ-maped-pk11, branch claude/maped-redesign-pk11 (from 656c360414).
- WSL ~/mi-pk11 (code: local branch claude/maped-redesign-pk11; content ~/mi-pk11/OSRS-Content at 3c20ae2bfa on
  branch claude/maped-redesign-pk11). cache.osrs243 / cache.osrs1 = symlinks to ~/mi-pk's.
- Objdir build_mipk11 (WSL), bpk11 (Windows). Ports 51000-51099.
- Scripts here: measure.py (+refs.py; m1.tsv.refs), build.sh LABEL TREE [worlds] (pairs ~/mi-pk11/build/keep/LABEL),
  diff.sh BASE LABEL, sem.sh BASE LABEL, official.sh LABEL, chk.sh.

## Rulings (main, 2026-12-15)
- Table = pack/<world>/<type>.pack (LostCity's name), beside <type>.packsources. pack/osrs243/<t>.names renamed into it;
  no .names table left. One file per world and type, restating every name; pins id=name; server-only bare, in order.
- generated tables/* deleted; .order, config_<n>.bin/.memberpack, groups.pack -> pack/<rev>/; extras doc folders ->
  server/scripts/torirs_extras/<feature>/; .revision markers out of configs/; names = revision deleted; fail rules both ways.
- D7: commit A = move, ids proven identical; commit B = delete the 1,680 no-record names, shift listed old->new.
  BEFORE B: prove nothing persists a server-only id by number (saves, accounts, devstore generations/state, sessions,
  selftest ledgers, .dat/sqlite, incremental Submit across B). varc 1293/1294: check the official cache.
- D9: pack_revconfig_init.py stays (PK10 removes rank/except only): make it emit the new lines. Extras' 10 index packs +
  stat.pack: say per file whether the generator copies (then pack/torirs_extras/ file is the source) or derives.
- D10: meta.ini `[worlds] list = ...`: editor allocator mark over listed worlds' tables; check_world_files reports
  unlisted pack/<world>/ and listed-but-missing. Backstop: a restating world refuses an id or name stated twice with
  different partners (file:line both). Tests for both.
- PK10 (merges before me): deletes the 9 except() + 9 enum.names lines (torirs enum_3504, extras 8 enums).

## Step 1 results (656c360414 + 3c20ae2bfa)
- names with no record: 1,680 per osrs243-based world (dbrow 1567, varp 101, enum 4, inv 4, param 2 bare; varc 2 pinned
  1293/1294); osrs1 0; records with no name 0 everywhere. 11 mentioned only in comments.

## Plan (phases)
- Phase 1 (now, before PK10): `tables` step + every table reader; commit A; `delete` step + proofs; commit B.
- Phase 2 (after PK10's rank removal is in integration): `order` (.order/.bin/.memberpack/groups.pack -> pack/<rev>/),
  `configs` (extras index packs -> pack/<world>/own/, docs -> scripts/<feature>/<world>/, .revision out of configs/),
  roots without configs/<rev>; names = revision deleted. (Ranks read configs/<world>/.revision and roots[0] today.)

## Phase 1 progress
- Code (Windows branch WIP commits): rscache_nameids (one table, LoadTable/TablePath, refuses a name/id twice),
  packrevconfig (`pins(t)` listing; bare type-table lines numbered by the band, carried pinned+numbered),
  generator (2_configs lines `@ pins(t.pack)` / `@ t.pack`; 32_server name tables from own folder minus config types
  and varn/vars; gameval check reads table pins; osrs1: a type is a config table only if its list names files),
  cachepack (cp_tables_dir = layout folder; cp_names_load pins->packs bare->alloc; client_ours = pinned names the
  world's own record files state; cp_id_table_save appends, never rewrites; unpack prev table via loader),
  sscompile (non-digit .pack = id table via the loader; default --pack = pack/<rev> only), torirspack (inputs = layout's
  <t>.pack; compile/make-args --pack pack/<world>), server (tables from pack/<stamp world>/; refuses a stamp world with
  no folder), server packer checks.
- Content clone ~/mi-pk11/OSRS-Content: tables step APPLIED (uncommitted yet), layouts regenerated.
- a2 build (vs base): clients 0 diff x4; osrs243/osrs1 == official; servers 32/0 32/4 255/32 only (layout hash, inputs).
- FINDING: varc 1293/1294 (pinned, no record): the official cache has NO varc record there (group 19: 1595 files, holes
  at 1293/1294) but its gameval group 15 NAMES them (fletching_table_built/_scrollpos); the generator's gameval check
  needs the tree to name them. Kept in commit A; B must relax that check for ids the cache holds no record of.

## Coordinator (after compaction)
- PK9 MERGED: integration claude/maped-redesign = f551c9d039, content claude/maped-redesign = fe3c716402.
  name_ids.py kept; gen_dbindex reads rows from lists, bare-named row = server-only; check_world_files unchanged by PK9;
  cache_upgrade refuses organized tree; pack_names_migrate kept; PACK_REVCONFIG.md + content README rewritten:
  give paragraphs against the NEW text. cache familiar seqs -> general/osrs243/lore.seq.
- Merge order: PK8, PK10, then me. Re-run world_tables.py on then-current content (agreed plan).

## Progress (after compaction)
- check-maped: 123/126 then fixes -> all targeted pass (daemon/accounts fixed: pack/osrs243 mkdir).
- Fixed real bug: RSCache_TreeWorlds parsed `list =` value as empty (eq trimmed before eq+1) -> editor mark ignored other worlds.
- Loader + editor refuse bare loc/npc/obj (RSCache_NameIdsMustPin, public).
- Backstop D10: RSCache_WorldRev + RSCache_NameIdsCheckRestated (same-rev worlds), called in cp_names_load; test in torirspack_clientids_test test_restated.
- cp_revconfig fail rule deferred to commit B: saved full B version at scratch cp_revconfig.B.c (only the listed_absent hunks differ).
- ssc LoadPackDir: .compack reading removed.
- import reader: reads pack/<world>/<type>.pack directly (imp_normalise/imp_type_parse removed).
- organize_worlds: params from pack/<world>/param.pack, worlds from meta.ini list (no listdir of pack/); --rev removed.
- pack_revconfig_init: config-vs-name-table rule for osrs1 = world.ini [names] (listed_records removed).
- test_packrevconfig (3rd/rscache, not in any src suite; rscache makefile needs -D_GNU_SOURCE on Linux, pre-existing): 357 pass.
- rscache shell tests test_cachepack_{db_text,value_text,npc_recolall}.sh FAIL at base too (fixtures lack .packsources lists; pre-existing).
- paragraphs for PACK_REVCONFIG: scratch paragraphs.txt
## Later rulings
- No path rules in packer; membership from id table pins + client.crcs. rv_client_roots (mine) to go with PK10.
- No replaces/. Pack files are explicit per world, not shared/derived: commit C (index packs hand-kept, generator only for NEW worlds; check = validity; [statements] names files). Design + questions sent to main; await OK (order vs PK10).
- PK12 moves scripts/records to scripts/<feature>/<world>/, clientscripts/<world>/: leave torirs_extras doc folders alone (drop that from world_tables `configs` step); loaders must not depend on those folders.
- Go ahead with commit A on current integration base (merged f551c9d039 = 41c2659c89). Content base fe3c716402. Need: base2 build (integration code+content), tables step + enum fix on fe3c716402, proofs again.
- C ACCEPTED. [statements]: one named file per line; config_<n>.bin on world's own line file("osrs243/config_18"), its .memberpack gets its own [statements] line. Confirm list by open trace. Leave ini keys + cp_revconfig.c until PK10's version in.
- ORDER: finish A on PK9 base to green -> tell main head -> PK10 takes A in its branch, removes rv_client_roots -> reach integration together -> B -> C on top. Meanwhile may prepare C content, validity check, editor line writing.
- osrs1 hitsplat: no exemption (client group list says type is absent).

# STOPPED BY OWNER 2026-12-15: STATE AT HAND-BACK (this section overrides the above)
HEADS
- Code: branch claude/maped-redesign-pk11 = 6fecd397b3 (Windows worktree occ-maped-pk11, clean). WSL clone ~/mi-pk11 is detached at 87808943ff (older; all its commits are in the branch).
  7069b16c7e commit A squashed (old base 656c360414) > 87808943ff fixes > 825799ce4d comment sweep, old-suffix readers out > 41c2659c89 merge of PK9 integration f551c9d039 + ~80 tools converted > 6fecd397b3 tool test fixtures.
  Local branch pk11-wip-backup = the unsquashed WIP history; delete when done.
- Content: a545fc534a (2 commits on 3c20ae2bfa, the OLD base). refs/heads/transfer/pk11-content and transfer/pk11-content-a in the module store.
- MISMATCH: the code head holds PK9 but pins OLD-base content a545fc534a. The tables step has NOT been run on fe3c716402. Do not build the code head as it is and expect it to be right.
PROVEN, AND ON WHICH HEAD
- Four clients identical to base, osrs243 + osrs1 = official, behaviour checker 0 x4, open trace 0 old table opens: builds a4/a5/a6, code WIP 17/18 (= tree of 7069b16c7e or just before) + content a545fc534a.
- check-maped 126/126; maped-live-e2e, -extras, -revision, -play, -accounts, maped-session-play pass: 7069b16c7e + a545fc534a.
- check-content-staleness rc 0, test-torirspack-incremental-quick pass: 87808943ff + a545fc534a.
- test-torirspack, test-ss-symbols, test-torirsserver-wide-ids, test-pack-inputs pass on WIP 13; rscache test_packrevconfig 357 checks (WIP 15).
- Baseline base2 (f551c9d039 + fe3c716402) built rc 0 in all four worlds: hashes ident/base2, pairs ~/mi-pk11-basecode/build/keep/base2.
NOT RUN / UNKNOWN
- Nothing at all has been compiled or tested on 825799ce4d, 41c2659c89, 6fecd397b3 (only python syntax + a few tool tests on Windows).
- test-devstore-serve: failed 12 checks on 7069b16c7e (old --pack folders in torirspack_submit.c's pair path, fixed in 87808943ff). Rerun was killed on the stop order: 23 checks ok, 0 FAIL so far, not finished.
- test-devstore-codec/-store are in the fast table (pass). test-torirspack-incremental (full), Windows table, Windows compile of client/torirsmaped, editor driven by agent API: not run.
- tools/test_*.py against real content (gen_dbindex, summoning, rs2012): fixtures edited, not run.
KNOWN FAILURES NOT MINE: rscache tests test_cachepack_{db_text,value_text,npc_recolall}.sh fail: their fixtures have no .packsources lists (not verified by a run at base; inferred from the message). 3rd/rscache makefile needs CC="cc -D_GNU_SOURCE" on Linux.
NEXT, COMMIT A
1. bash newcontent.sh (syncs code, content branch to fe3c716402, world_tables.py apply --step tables, enum_680 fix). Check it prints 0 id differences. Then ccommit.sh (its messages fit) and push to transfer/pk11-content (not fast-forward: new ref name or ask main).
2. git update-index --cacheinfo 160000,<sha>,OSRS-Content in occ-maped-pk11; commit; sync.sh.
3. build.sh a7 OSRS-Content/osrs-content with TRACE=~/mi-pk11/build/opentrace11.so; diff.sh base2 a7; official.sh a7. sem.sh reads build/keep/<label> under ~/mi-pk11: copy or link base2 pairs there first. org.sh a7.
4. accept.sh + acc2.sh; tools/test_*.py on base2 vs mine. Then tell main the head: PK10 takes A into its branch and removes rv_client_roots; the two reach integration together.
NEXT, COMMIT B (after that merge): reapply the fail rule (cp_revconfig.B.c: only the listed_absent hunks), world_tables.py ids --out before/after, apply --step delete (1,680 names incl. varc 1293/1294). BEFORE it the persistence proof: saves/GE/hiscores/ledger read in code (saves by name; GE obj ids pinned; ledger write-only); STILL TO TEST: Submit after B on a session started before B (torirspack submit --pair-previous ... --session), old saves holding band numbers.
NEXT, COMMIT C: design accepted (see above). Nothing written yet. world_tables.py `configs` step still has own/ and doc-folder moves: both ruled out, delete them.
TRAPS
- sync.sh checks out in ~/mi-pk11: never run it while a build or test runs there.
- check_maped clears its log folder per run: use --logs; failures are kept in check_maped_failures/<time>.
- WSL ~/mi-pk11 was 28 GB (limit 30) before I removed 8+ GB; C: 19 GB free. cbase2 (worktree of the content clone) + ~/mi-pk11-basecode (worktree of the code clone) are mine to remove.
- meta.ini [worlds] parser bug fixed (eq trimmed before eq+1): the editor mark did not count other worlds before.

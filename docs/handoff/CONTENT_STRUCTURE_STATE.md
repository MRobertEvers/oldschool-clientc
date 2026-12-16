# Content structure: where the work stands (stopped 2026-12-15)

Work was stopped on the owner's request. This file is enough to resume from. The
per-package notes beside it (`notes/`) have the commands, proofs and traps.

## The design, in the owner's words

- "The goal is to have a well organized 'source' repo now - we will return to the map editor once we get this sorted out." Editor performance work is paused.
- "There is not path rule for the packer. The packer takes a list of packsource files. For each world, there are no overrides or replaces. They each spell out all the files they need. No exceptions."
- "Yes the replaces folder makes no sense and needs to go. Pack files can specify assets from any world. Pack files are not shared. They are explicit."
- "The script files should be in the scripts assets folder organized the same way as the other assets. E.g Scripts/area_lumbridge/osrs1." Confirmed choices: area first, then world; scripts and records move together; client `.cs2` get their own `clientscripts/` folder.
- "If we were to build the osrs243 cache from the source we have, it should match the official jagex cache exactly."
- `param=` is client and server data; `server_param=` is server only. "There should be no absent fields."
- "All files should have a home in the core folders. The _unpack files shouldn't even be checked into git." Empty and unused records go to `empty.<type>` / `unused.<type>`.
- "Yes follow lost city when able."

Do not describe a world's own file as an override, a replacement or a copy. It is the world's file, named by the world's list.

## Merged and pushed

Branch `claude/maped-redesign` in both repositories. Never merged to `v3`.

| | Commit |
|---|---|
| Code | `f551c9d039` (plus the commit that adds this file) |
| Content | `fe3c716402` |

In it: every osrs243 and osrs1 record in an area/feature file; `_unpack` out of git;
`server_param` everywhere; the worlds' 97 records whole; tools and docs on the lists.
Both labelled clients equal Jagex's caches in every group (121,692 and 39,799).

**Known wrong in the merged tree:** the packer still decides client membership and
encoding from the folder a file is in. If a world's list names a record file outside
the folders it expects, that file's records are missing from the world's client
(every type; the server keeps them). No record file is in that position in the merged
content today, but an editor save of a revision's record in a world creates one.
PK10 fixes it.

## In progress: four branches, none mergeable yet

Code branches are `claude/maped-redesign-pkN`; content branches have the same name in
the content repository. Heads are in the table at the end.

### PK10: packer without path rules (partial)
- Done: no rank merge, one encoding, membership in one function, the 8 world files at the worlds' own paths. Four clients byte-identical, official caches matched, checker shows only the 9 accepted enums.
- Left: take in PK11's commit A and read membership from `pack/<world>/<type>.pack` (pinned line = client id, and the type is in the world's client group list); delete `[sources] configs`, `client_keys` and `rv_client_roots`; tests for the refusals and for a file at an arbitrary path (all 20 types); every test table (none has been run on the rewrite); explain server differences; final grep for path rules.
- Accepted: 9 enums change on the torirs/torirs_extras servers (the old merge appended rows instead of taking the world's). No server script is affected.

### PK11: per-world id tables and explicit pack files
- Commit A (one complete table per world and type) is proven only on the old base: code `7069b16c7e` / `87808943ff` with content `a545fc534a`.
- **The branch's two heads do not match; do not build or merge them together.** The code has PK9 merged in; the content is still on the old base `3c20ae2bfa`. Next step: run the tool's `tables` step on content `fe3c716402` and prove it all again. Nothing after `87808943ff` has been compiled.
- Also missing for A: the devstore serve rerun (killed at 23 checks, 0 failed, after a fix), the Windows compile and table, the editor run.
- Commit B: delete the 1,680 table names that have no record (1,567 dbrow, 101 varp, 4 enum, 4 inv, 2 param, 2 varc). Server-only ids renumber, so first prove nothing stores one by number (saves, accounts, sessions, build store).
- Commit C: each world's asset pack files become hand-kept source. The generator stops deriving them from osrs243's; `check-pack-revconfigs` becomes a validity check; the editor writes the world's own pack line for every asset kind; `statements = ../osrs243` becomes a `[statements]` section naming each file.
- Do not merge A alone: it still holds one path rule (`rv_client_roots`) that PK10 removes.

### PK8: editor
- Done: an osrs243 session's client equals Jagex's cache; every session builds through one path; a refused client edit reaches the author as a sentence and the next Submit works.
- In progress: removing `replaces/`. The 25 world scripts are moved to `server/scripts/<world>/<p>` in its content branch, **unproven**. The editor, its tests, its docs and the script language server still use `replaces/`; `src/editor/editor_worldfile.h` (one function that chooses a new file's path) exists but nothing calls it.
- The code head has never been compiled. The last finished commit is `d34ff8c8bd`; `36e0a838db` merges PK9 on top, untested. The code pins content `23d338f058`, the parent of its content head.
- Proven: `27b634e977` with content `7ad8cee14c` (clients unchanged, official caches matched, checker 0); the refused-edit test on `d34ff8c8bd`. Never run on this package: the WSL table, the incremental quick tier, the devstore tests, the Windows table.
- Known failures until PK10 is in: the client and floor parts of `maped-live-e2e`.
- Owns all of `src/editor/`, `src/torirsmaped/`, `src/maped/test/`: on a merge conflict there, PK8's side wins over PK10's.
- Its world-edit tests need PK10's packer to pass.

### PK12: the `scripts/` layout
- Target: `scripts/<feature path>/<world>/<file>`; `clientscripts/<world>/`; `server/scripts/` gone; no records in `configs/`.
- Inventory: 26,939 files, three name pairs to settle, about 185 tools with paths in them. Tool: `tools/scripts_move.py` (plan/apply, re-runnable) and `tools/content_layout.py`.
- Told to the owner as defaults: Thistlewick in `areas/area_thistlewick`, Summoning in `skill_summoning`, curses inside `skill_prayer`, QBD in its own boss folder, Tormented Demon records split out of `rs2012.*` by use, selftest ledgers in `selftest/osrs243/`, compiled output in `build/`, a raw dump in `scripts/_unpack/<rev>/`.
- **Do not apply the tool yet: two known faults.** Only 1 of the 4 `rs2012.*` splits runs, and a second plan still rewrites 26 mentions in 17 files. Its test covers neither, and no make target runs the test.
- Not started: every reader change (compiler `--src`, server, cachepack, editor, 902 lines in 185 tools), the C twin of `content_layout.py`, the check that fails on old paths, every proof.
- Settled: Halloween 2026 goes in `seasonal/` (1,258 osrs243 records there, none in `holidayevents`); 39 `rs2012` records are used only by the Tormented Demons and move to them.
- The owner's separate `OSRS-Content-Shots` repository points into the old folder; they must re-point it after the move.

## Order to resume

1. PK11: finish commit A green on `f551c9d039`.
2. PK10: merge A into its branch, finish, run every table. Merge PK10 and A into `claude/maped-redesign` together.
3. PK8: merge that in, finish, run every table, merge.
4. PK11: B, then C.
5. PK12: merge all of that in, re-run the tool, full proof, merge.

Proof for each merge: four clients byte-identical (or every difference named); osrs243
and osrs1 equal the official caches; behaviour checker 0 or explained; WSL
`check-maped`; incremental quick tier; devstore codec/store/serve; the slow tier one
target at a time; the Windows table alone.

## Backlog, not started

- `docs/CONTRACT_FINDINGS.md`: 17 findings from the contract tools (boss damage types, 46 loc-transform varbits on untransmitted varps, the quest combat contract, and others).
- About 17,100 osrs1 records were placed by classifiers with about 74% accuracy or lower (`docs/ORGANIZE.md`).
- 206 old docs carry only a "layout has changed" note. After PK12 every layout doc needs another pass.
- `test_cache_upgrade_renames` and `test_content_assets` fail on Windows, also before this work.
- The rscache standalone build fails on `fileno` with `-std=c11` (dat2disk.c).
- Merging `claude/maped-redesign` into `v3`: conflicts expected.

## Working rules that cost time to learn

- Never build, edit or change branch in the owner's checkout `oldschool-clientc`. Worktrees only.
- Commit trailer: `Co-Authored-By: Claude <noreply@anthropic.com>`. Commits whose trailer named a model were refused.
- Do not force-push. Do not touch the owner's WSL Docker world (ports 43594/8088) or `~/occ`.
- Windows git cannot fetch a `--shared` WSL clone: push from WSL to a `transfer/*` ref in the module store.
- Remove a junction with `cmd /c rd` before deleting the folder that holds it.
- `test-live-panel`, `test-live-editor` and `test-editor-views-web` fail under load: rerun alone.
- The spawn list is in load order. Never sort it.

## Machine state

- Worktrees: `occ-maped` (integration), `occ-maped-pk5` (PK8), `occ-maped-pk10`, `occ-maped-pk11`, `occ-maped-pk12`. WSL clones: `~/mi-pk` (PK8), `~/mi-pk10`, `~/mi-pk10b` (throwaway), `~/mi-pk11`, `~/mi-pk12`, `~/mapedint-lf`.
- The WSL disk image is a 247 GB file with about half used. Compacting it needs an administrator PowerShell and shuts WSL down: `notes/compact_wsl_disk.ps1`.
- In the owner's checkout, `build\lanes\lane.ini` still names a lane that was deleted; deleting the file restores the manifest's own choice.
- The owner's checkout is far behind `origin/v3`.

## Heads at the stop

Every branch is pushed to both repositories.

| Package | Code (`oldschool-clientc`) | Content (`OSRS-Content`) | State |
|---|---|---|---|
| integration, `claude/maped-redesign` | `f551c9d039` + this handoff | `fe3c716402` | tested |
| PK8, `claude/maped-redesign-pk8` | `85e852d77b` | `146c16eab3` | WIP, never compiled |
| PK10, `claude/maped-redesign-pk10` | `651e87887e` | `938c01f11b` | WIP, builds, tables not run |
| PK11, `claude/maped-redesign-pk11` | `6fecd397b3` | `a545fc534a` | WIP, code and content do not match |
| PK12, `claude/maped-redesign-pk12` | `a4e1f57f78` | none, the tool has not been applied | WIP, the move tool only |

PK10's acceptance state before the rewrite is `b3aa930080` with content `36a75e1bd7`
(all green on the fast table, but it has the `replaces/` rule: for comparison only, never merge it).

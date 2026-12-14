# ln: "lane" inventory and proposed mapping (for approval)

Tree: claude/maped-redesign-d2 tip 42b77fb879 (worktree occ-maped-ln).
Inventory: every token matching /lane/i in `git ls-files` text files: 21,623 occurrences.
Tooling: ...\impl\wp_ln\inv.py (raw token table inv.tsv), ln_rename.py (dry run = the counts below).

## What "lane" means in this repo today (by occurrence count)

| Group | Count | Action |
|---|---|---|
| U. Unrelated words: plane/planes/texplane/near_plane (9,371), Miscellaneous/Miscellanean (204), VarClanEnable (39) | 9,614 | never touched (deny list) |
| O. OTHER senses of lane, not the editor's: platform/build lanes (win32/win64/web/Android/XP), revision/content lanes (dat1, rs2012, 2004), SIMD lanes, renderer lanes, scriptrun vs live server lanes, replay-timeline lanes, plugin/porcelain lanes, quest-driver lanes, js5 queue lanes, inv-drag lanes, deploy `lane=`, hash lanes, game content (ToB nylocas) | ~10,000 | untouched; accounted by path rule |
| H. History: docs and comments naming removed lane-era code/paths (MAPED_STATUS.md 500 lines, ROADMAP, IMPLEMENTATION, DESIGN.html, MAP_EDITOR_PLAN, NPC_EDITOR_DESIGN, serverpack.md, PACK_REVCONFIG.md, retired wire numbers, cp_walk.c / ssc.h / torirs_pack_inputs.c / torirs_server_scripts.c mirror comments) | ~650 | untouched (only still-existing identifiers inside them are renamed) |
| S. A session's build-and-launch setup (struct ToriRSMapEdLane and its API, the `lane` variable) | 338 identifiers + 513 `lane` variables | renamed (below) |
| R. The session's own records in the editor client (editor_lanerecs) | 186 + 3 files | renamed |
| W. Restart (UI says "Restart world" since 2026-12-13) | 10 identifiers + 33 "Restart lane" | renamed |
| P. Prose: comments, log and on-screen text where lane = the session | 606 (lane 598, lanes 6, Lane 1, LANE 1) | -> session/sessions |
| L. Non-session `--live-dir` working folder (e2e harness, tests; scheduled for deletion) | 94 folder refs + 15 make-target refs | renamed to "live" (or delete with the package that deletes it) |
| A. Play-account slot | accounts.ini `[lane]` (6), `label_lane` (4), default password `lane<port>run` (5) | see persisted list |
| K. Kept on purpose (old-spelling readers, ids, other senses inside editor files) | ~70 lines | kept, each line by rule |

Proposed scope of prose renames: every file under src/torirsmaped/, src/editor/, src/maped/;
docs/AGENT_API.md, docs/MAPED_HOTKEYS.md, tools/check_maped.expect, profiles/*mapeditor*.ini;
plus named lines elsewhere that mean the session today (src/app.c, src/app/app_map_editor.c,
src/engine/cache_provider.h, the three dat2 task loaders, torirs_server_control.h). 93 files change.

## S. Session setup (struct ToriRSMapEdLane)
`struct ToriRSMapEdSession` is already the per-connection wire session and
`ToriRSMapEdSessionInfo`/`ToriRSMapEdSession_*` the world session; `session` is also a local in
the same functions. So the struct becomes a SETUP, its variable `setup` (zero existing uses of
`setup` in those files; no new name below exists anywhere today).

| old | new | n |
|---|---|---|
| struct ToriRSMapEdLane | struct ToriRSMapEdSessionSetup | 59 |
| struct ToriRSMapEdLaneRev | struct ToriRSMapEdLaunchRev | 6 |
| TORIRSMAPED_LANE_PATH_MAX | TORIRSMAPED_SETUP_PATH_MAX | 91 |
| ToriRSMapEd_LaneDefaults / _LaneValid | ToriRSMapEd_SetupDefaults / _SetupValid | 14 / 7 |
| ToriRSMapEd_SetLane | ToriRSMapEd_BindSetup | 16 |
| ToriRSMapEd_LaneLaunchRev / _LanePlayAccount / _LaneWebPlayUrl / _LaneTakesMapInstances | ToriRSMapEd_Setup* (same suffix) | 9/12/9/4 |
| ToriRSMapEd_LanePorts (ports bound to the embedded server) | ToriRSMapEd_BoundPorts | 3 |
| have_lane, play_wait_lane, jobs_lane_{path_env,launchable,pair,built}, live_lane_{from_env,js5_port} | `lane` -> `setup` in each | 28,15,5,5,3,2,3,6 |
| tests: play_lane, launch_lane, dying_lane, LaneDefaults | play_setup, launch_setup, dying_setup, SetupDefaults | 19,14,7,1 |
| `lane` as a C variable/field (code only; `lane->x` inside comments too) | `setup` | 501 + 12 |
Examples: `const struct ToriRSMapEdLane* lane,` -> `const struct ToriRSMapEdSessionSetup* setup,`;
`jobs->have_lane` -> `jobs->have_setup`; `mock->lane = lane;` -> `mock->setup = setup;`

## R. Session records
editor_lanerecs.{c,h} -> editor_sessionrecs.{c,h}; src/maped/lane-records.mk -> session-records.mk;
Editor_LaneRecords_* -> Editor_SessionRecords_*; g_lanerecs, lanerecs_*, LaneRec, LaneRecMiss,
k_lanerec_types, LANEREC_* -> sessionrec(s) forms. "Lane records" -> "Session records".

## W. Restart
Editor_Live_RestartLane -> Editor_Live_RestartWorld; EDITOR_HK_FILE_RESTART_LANE ->
EDITOR_HK_FILE_RESTART_WORLD; text "Restart lane" -> "Restart world" (33, e.g. live_client.h
"Press Restart lane (Live panel, or File menu)").

## P. Prose
lane -> session, lanes -> sessions, Lane -> Session, LANE -> SESSION, in comments, strings, log
and on-screen text. Examples: "no lane is bound (torirsmaped --live-dir)" -> "no session is bound
(torirsmaped --live-dir)"; Accounts panel "%d account(s); lane %s; play account %s" -> "...;
session %s; ..."; "asking the server for its lane..." -> "...its session..."; tooltip "RUN: save
all, build, reload the lane and the play client" -> "...the session...". Test check names change
with them (counts unchanged).

## L. --live-dir working folder (harness/tests)
"$dir/lane" -> "$dir/live" (90), "--live-dir lane/" -> "--live-dir live/", "lane ready:" ->
"live dir ready:"; make targets maped-lane-seed -> maped-live-seed, maped-lane-packs ->
maped-live-packs (15 refs: live-editor.mk, src/makefile PACK_ONLY_GOALS, torirs_maped_build.c,
live_editor_test.c). If the deleting package lands first these simply vanish.

## Persisted / external spellings: proposal per item
1. accounts.ini `[lane]` play_user/play_pass (in the live dir = session folder): RENAME to
   `[session]` + READER: read [session], else [lane]; a write writes [session] and drops [lane].
   Hand patch (accounts.c) + a test that an old file still loads.
2. Default play password `lane<game port>run` (torirs_maped_live.c, websession.py, tests): KEEP.
   It is a value already in players' saves/accounts, not wording.
3. Hotkey/action id `file.restart_lane` (saved in editor_hotkeys.ini, agent `action`): KEEP as the
   stored id; `file.restart_world` is already its alias (same precedent as `file.run`/`file.submit`).
4. Scene files' `lane` segment (editor_scenes.c reads and drops it): KEEP (an old-spelling reader).
5. `[editor:boot] lane=` refusal (bootmanifest.c, `editor_lane_error`), `torirsmaped --lane`
   refusal, deploy `--lane torirslive`: KEEP (they exist to name the old spelling).
6. Make targets maped-lane-seed/-packs: RENAME, NO alias (only torirsmaped's build line and tests
   type them). Alternative: keep the old names as aliases.
7. File names editor_lanerecs.{c,h}, lane-records.mk: RENAME. Note: src/makefile includes
   $(wildcard maped/*.mk), so session-records.mk is read later; MAPED_CLIENT_SRCS order changes
   (link order only).
8. e2e scratch folder `<tmp>/lane/`: RENAME to live/ (test-private).
9. session.json / ports.ini keys, env vars, torirsmaped flags, agent verbs and reply keys: none
   contains "lane" (checked). TORIRSMAPED_LIVE_DIR / --live-dir stay.
10. Wire: retired LANE_* 81..90 / 201..210, CAP 64 / 4096 comments: KEEP (history).
11. Docs a user types from: AGENT_API.md 67-68 (`[editor:boot] lane=`, `build/lanes/<lane>`) and
   1388-1448 (`<lane>/live/...` paths) are stale instructions: KEEP the words out of the script and
   REWRITE those sentences in the patch to the session folder. QUEST_TUTORIAL.md(+_SCRIPTS) teaches
   lanes end to end: a human decision (I propose untouched + a one-line "lanes are gone, see
   docs/MAPED_SESSIONS.md" note at its top in the patch). profiles/*mapeditor*.ini comments still
   describe build/live/default: prose renamed, still stale (flag).

## Not changed, and why
- U and O above (other words and other lanes): renaming them would be wrong.
- H: history docs and comments that describe removed lane machinery (mirrors of symlinks, Lanes
  panel, build/lanes/): renaming would falsify them. Section titles quoted from MAPED_STATUS.md
  ("The live lane end to end") stay so the references still resolve.
- `editor_lane_error`, `file.restart_lane`, `lane<port>run`, the scene `lane` segment, [lane]
  (read side): items 2-5.
- `lane` in edpanel_ops.c (a noise hash's lane argument) and torirs_maped_catalog_persist.c (a
  hash's four lanes); "a sunken lane" (a road) in edpanel_ops.h; platform-lane comments inside
  editor files (editor_host_local.c, agent.mk, catalog.{c,h}, build.c "Windows lane's names").

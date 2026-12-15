# Work-package common brief (map editor redesign, step 1 "Repair")

Read this whole file, then CLAUDE.md in your worktree, then the BUILD_COOKBOOK.md beside this
file, before you change anything.

## What this effort is
The map editor ("maped": the `torirs` client on an editor manifest + the editor server
`torirsmaped`) bit-rotted when content was restructured into "worlds" (the owner also calls a
world a "revconfig"): `OSRS-Content/osrs-content/pack/<world>/` lists what a world builds
(`pack_revconfig_<world>.ini`, `server_revconfig_<world>.ini`, `scripts.sources`, name tables);
a world's own content lives in `<kind>/<world>/`, `configs/<world>/`, `server/scripts/<world>/`;
revisions (`osrs1`, `osrs243`) are Jagex's caches and are "labelled revisions" (client-side
edits refused). Worlds today: `osrs1`, `osrs243`, `torirs`, `torirs_extras`. Design docs in the
repo: docs/PACK_REVCONFIG.md, OSRS-Content/README.md, docs/SCRIPT_DEBUGGER.md,
docs/handoff/worlds_phase4.md, docs/MAPED_STATUS.md (stale in places: trust code over docs).
Step 1 of the redesign only REPAIRS what loses work today. Do not start later steps
(sessions replacing lanes, Submit queue, debugger integration, new views).

## Where things are
- Owner's main checkout: C:\Users\mrobe\Documents\git_repos\oldschool-clientc. NEVER edit it,
  build in it, or change its branch. (Its .git is the shared object store for every worktree.)
- Integration worktree: C:\Users\mrobe\Documents\git_repos\occ-maped, branch
  `claude/maped-redesign` (origin/v3 368e4e1bef + merged work packages). Do not edit or build
  in it; it holds the fetched `cache.osrs243` (gitignored) and a full OSRS-Content checkout you
  may READ.
- YOUR worktree: C:\Users\mrobe\Documents\git_repos\occ-maped-<x>, branch
  `claude/maped-redesign-<x>` (x = your package letter). Edit and commit only here.
  It has no OSRS-Content checkout and no cache (the submodule folder is empty).
- Build cookbook (measured on this machine):
  C:\Users\mrobe\AppData\Local\Temp\claude\c8d9a7b9919f0bb8\b8178dfc-e47a-5920-be15-66c9b6d8e610\scratchpad\impl\BUILD_COOKBOOK.md
  with helper scripts beside it (wmake.sh, tsuite.sh, lmake.sh, lsuite.sh, world_wsl.sh,
  boot_wsl.sh) and the baseline tables under ...\impl\tests\ (win_final.tsv, wsl_results.tsv).
- Put your own scratch files under ...\scratchpad\impl\wp_<x>\ . Never in a repo.

## How to build and test (summary; details in the cookbook)
- Windows (PowerShell or Git Bash) builds the client/editor, torirsmaped, sscompile,
  js5_server. Use a SHORT private objdir stem unique to you: `PLATFORM_OBJ_BASE=b<x>`
  (e.g. `ba`), always with `LTO_CACHE_LINK=`, one make target per invocation. The MinGW
  toolchain can be reused: set `TORIRS_TOOLCHAIN=C:\Users\mrobe\Documents\git_repos\occ-maped\toolchains\mingw64`.
- At baseline `torirsserver`, `io_server`, `cachepack`, `torirspack` do NOT compile on Windows,
  and the Windows checkout is CRLF so byte-comparing content checks fail there. Most editor
  and live tests only run fully on Linux. So: test in WSL in an LF clone of YOUR branch.
- Your WSL clone: make your own, `~/mi-<x>` (do NOT use or modify `~/mapedint-lf`, `~/occ`, or
  the owner's docker world on ports 43594/8088):
    W=/mnt/c/Users/mrobe/Documents/git_repos/oldschool-clientc
    git -c core.autocrlf=false clone -q --shared --no-checkout $W ~/mi-<x> && git -C ~/mi-<x> checkout claude/maped-redesign-<x>
    git -c core.autocrlf=false clone -q --shared --no-checkout $W/.git/modules/OSRS-Content ~/mi-<x>/OSRS-Content && git -C ~/mi-<x>/OSRS-Content checkout 4ab39796ceba6ff8228ccab5049ee8cab9cdf3e5
    cp -r ~/mapedint-lf/cache.osrs243 ~/mi-<x>/        # reading/copying from ~/mapedint-lf is fine
  To test a change: commit it in your Windows worktree (WIP commits are fine; tidy at the
  end), then `git -C ~/mi-<x> fetch $W claude/maped-redesign-<x> && git -C ~/mi-<x> checkout FETCH_HEAD`.
  Use `PLATFORM_OBJ_BASE=build_mi<x>` there. Invoke WSL from Git Bash with
  `MSYS_NO_PATHCONV=1 wsl.exe -e bash -lc '<cmd>'` or a script file.
- If a test needs TCP ports, use only your range: a 44100-44199, b 44200-44299, c 44300-44399,
  e 44400-44499, w 44500-44599, t 44600-44699, g 44700-44799.
- Stop only processes you started, by pid.

## Rules
- Follow CLAUDE.md: assert on contract violations (one condition per assert), allocation
  failure is an assert, never mutate source to prove a test fails (use a throwaway worktree),
  no `switch` inside a protothread, UI changes are checked by driving the running editor.
- Comments in this codebase say WHY in plain sentences; match the surrounding style. Keep diffs
  minimal and inside your package's scope. If you find a bug outside your scope, report it;
  do not fix it (another package may be editing that file).
- Baseline: 21 Windows and 16 WSL test targets already fail before any change (table in the
  cookbook). A baseline failure outside your scope is not yours to fix. For every test target
  that covers what you touch, record its result BEFORE and AFTER your change; you must not
  turn a pass into a fail, and you must say exactly which checks changed.
- Add or extend tests for the behaviour you change (the repo's tests are plain C programs
  with TEST_ASSERT-style checks under src/**/test and make targets in src/maped/*.mk).
- Also confirm the Windows build of every binary you touched still compiles and links
  (client `all`, `torirsmaped`), since Windows is the owner's platform.
- Commits: on YOUR branch only. Stage explicit paths (never `git add -A`). Subjects in the
  repo's style (`git log --oneline -20`): a plain sentence prefixed by the area, e.g.
  "editor: RUN on a world builds and boots the world's pair". Squash WIP commits into a few
  meaningful ones before you report. NEVER push to `origin` / GitHub. If your package changes
  the content repo, commit there on a branch `claude/maped-redesign-<x>` in your WSL content
  clone and push that branch ONLY to the local store:
  `git -C ~/mi-<x>/OSRS-Content push /mnt/c/Users/mrobe/Documents/git_repos/oldschool-clientc/.git/modules/OSRS-Content HEAD:refs/heads/claude/maped-redesign-<x>`
- If the brief disagrees with the code, trust the code, do the right thing, and say what
  differed. If you are blocked for more than ~20 minutes on one obstacle, write down what you
  tried and move on to the rest.
- Report outcomes faithfully: failing tests with their output, skipped steps as skipped.

## Report format (at most 450 words)
1. What changed and why (files).
2. Commits (hashes, subjects), in which repo and branch.
3. Tests: before/after table for the targets you ran (platform, pass/fail, check counts).
4. Windows compile/link result for the binaries you touched.
5. What you did NOT do, open risks, and bugs found outside scope.

## ADDENDUM (second round: packages g, p). This section overrides the text above where they differ.
- The integration branch `claude/maped-redesign` is now at f8bfde71f4 and contains packages
  A, B, C, E, W and the launcher change (see `git log --oneline --first-parent -10`). The content
  repo's integration branch `claude/maped-redesign` is at 292a04822d (pin recorded in the main
  repo). Use that content commit, not 4ab39796ce, when you clone or check out content.
- `torirsserver`, `torirspack`, `cachepack`, `io-server` now compile and link on Windows.
  The content repo has `.gitattributes` (`* text=auto eol=lf`), so a FRESH content checkout on
  Windows is LF and `check-pack-revconfigs` passes there. World builds work on Windows but
  are slow (torirs pair: ~1050-1640 s on Windows vs ~140 s in WSL; scripts 170 s vs 8 s).
- Baseline for comparisons is now the integration pass, not the original bring-up:
  ...\impl\wp_i\COMPARISON.md with wsl/win tables and logs beside it.
- The integration worktree has a full, LF content checkout and `cache.osrs243`; you may READ
  them and COPY from them, but do not build or run editors/servers against the integration
  worktree's folders. Make your own content checkout in your worktree when you need one:
  `git -C /c/Users/mrobe/Documents/git_repos/oldschool-clientc/OSRS-Content -c core.longpaths=true worktree add -b claude/maped-redesign-<x> /c/Users/mrobe/Documents/git_repos/occ-maped-<x>/OSRS-Content claude/maped-redesign`
  (about 90-200 s), and copy `cache.osrs243` from the integration worktree.
- Fixed ports to know about: the game server hosts a loopback account server on 127.0.0.1:8091
  and hiscores on 8093 unless told otherwise, and editor lanes use 43620-43622. Two servers at
  once on this machine collide on those: run one server at a time per platform (Windows and
  WSL have separate loopbacks only if WSL is in NAT mode: check before assuming), and
  coordinate through a lock file ...\impl\server.lock (create it with your letter while a
  server of yours runs; wait if it exists and is younger than 30 minutes).
- Package letters this round: g (ports 44700-44799), p (ports 44900-44999).

## ADDENDUM 2 (third round: package h). Overrides the above where they differ.
- Integration `claude/maped-redesign` now also contains package G (merge on top of f8bfde71f4):
  `maped-live-e2e` runs an editor on the world `torirs` end to end (63 checks, ~17 min in WSL),
  `maped-live-e2e-extras` (torirs_extras, 30 checks), `maped-live-e2e-revision` (osrs243, 10
  checks); ports via LIVE_E2E_MAPED_PORT/_GAME_PORT/_JS5_PORT; lane servers run with
  TORIRSSERVER_DEV=1 so nothing listens on 8091. Check on a world compiles its scripts.sources.
  A fresh server answers the control link before any login (torirs_server_host.c ~2054).
- Package P (Windows world-build speed) is still running on `claude/maped-redesign-p` and edits
  3rd/rscache/tools/cachepack, src/torirspack, src/serverscript, tools/pack_revconfig_init.py and
  possibly src/makefile / src/maped/live-editor.mk. Keep your edits to those files minimal and
  say exactly which lines you touched in them.
- Package letter h: ports 45000-45099, scratch ...\impl\wp_h\, WSL clone ~/mi-h, objdirs bh / build_mih.

## ADDENDUM 3 (fourth round: packages d, f, v, l, r, n). Overrides the above where they differ.
- The owner wants speed: these packages implement slices of LATER steps of the redesign in
  parallel with step 1's last two packages. The earlier line "Do not start later steps" no
  longer applies to you: implement exactly the slice your brief names, nothing wider.
- The design document is a Claude Doc. Read it once, whole, before you design anything (use
  ToolSearch "select:mcp__claude_ai_Claude_Docs__read" if the tool is not loaded):
    1. mcp__claude_ai_Claude_Docs__read  ref {"object":"project","id":"7f406126-ec65-4289-a904-77e933d6d0d0"}
    2. mcp__claude_ai_Claude_Docs__read  ref {"object":"node","id":"e2bc4ce3-14b0"}, engine "prose",
       container {"kind":"project","id":"7f406126-ec65-4289-a904-77e933d6d0d0"}, payload {"kind":"view"}
       (if complete:false, repeat with the `next` keys until you have it all).
  It is READ-ONLY for you: never write to it. Its "Decided by the owner" list is binding. Where
  the doc and the code disagree about what exists today, trust the code and report the gap.
  If you cannot read it, say so in your report and work from your brief alone.
- Integration `claude/maped-redesign` is at e9463a530a (packages A, B, C, E, W, G + launcher).
  Content branch `claude/maped-redesign` at 292a04822d. Baseline tables: ...\impl\wp_i\COMPARISON.md
  plus package G's results (maped-live-e2e 63/0, -extras 30/0, -revision 10/0 in WSL).
- Running in parallel, with the files they OWN (do not edit these; if you must, keep the hunk
  tiny and list it in your report):
    h: src/torirsmaped/torirs_maped_live.{c,h}, torirs_maped_build.{c,h}, src/maped/live-editor.mk,
       src/torirsserver/torirs_server_servcache_reload.c, torirs_server_control.{c,h},
       src/editor/live/*, src/maped/test/live_e2e/*, js5 server.
    p: 3rd/rscache/tools/cachepack/*, src/torirspack/*, src/serverscript/ssc_*.c (the compiler),
       tools/pack_revconfig_init.py, world-build recipes in src/makefile.
    d: entity handles and cleanup in src/torirsserver/torirs_server_scripts.c,
       torirs_server_world.c (npc free, logout), src/serverscript/ssvm.c (call resolution).
    f: the DAP server: src/torirsserver/torirs_server_debug.c (connections, breakpoints, events),
       torirs_server_debug_json.c, src/serverscript/ssvm_debug.{c,h}, tools/vscode-runescript.
    v: src/editor/editor_view.{c,h}, src/app/app_mapeditor_overlay.c, src/app/app_world_paint.c,
       src/world/map/collision_map.*, new collision/inspector panel files.
    l: src/editor/editor_open_cmd.h, editor_prefs.*, src/editor/panels/edpanel_triggers.c,
       editor_snippets.c, editor_script.c, src/torirsmaped/torirs_maped_catalog.c.
    r: tools/revconfig_new.py (new), world pattern targets in src/makefile (coordinate with p:
       touch only target definitions, not recipes p is optimising), tools/check_client_revconfig_twins.py.
    n: tools/runescript-lsp/*, tools/tree-sitter-runescript/* (read-only unless needed).
  src/editor/editor_hotkeys.c and docs/*.md are shared: append, do not reorder.
- Ports: d 45100-45199, f 45200-45299, v 45300-45399, l 45400-45499, r 45500-45599,
  n 45600-45699. Scratch ...\impl\wp_<x>\, WSL clone ~/mi-<x>, objdirs b<x> / build_mi<x>.
- Run lane servers with TORIRSSERVER_DEV=1 (nothing then listens on 8091). Editor lanes still
  use fixed ports 43620-43622 for RUN: only one agent may RUN a lane at a time on Windows;
  take ...\impl\server.lock for that as described above. Starting an editor WITHOUT pressing
  RUN needs no lock.
- A Windows world build still takes 8-27 minutes; avoid needing one. Prefer WSL for anything
  that builds a world (about 140 s there).
- Time-box: aim to hand back within about 90 minutes of work. Commit what is complete and
  tested, and report the rest as a precise list of what remains. Do not gold-plate: one
  before/after run of the test targets that cover what you touched, on the platform where
  they run, plus a Windows compile/link of the binaries you touched.

## ADDENDUM 4 (package q, and a notice to everyone still running)
- OWNER DIRECTIVE: feedback loops must take a few minutes at most. Do not run any single
  check that takes longer than ~5 minutes more than once in your package; prefer the fast
  targets; never run the 20-minute server-cache reload test or the 17-minute end-to-end test
  "just to be safe": run them only if you changed exactly what they cover, once, at the end.
- Windows file I/O on this machine is extremely slow per file (Defender real-time scanning is
  on; a `du` over one content worktree took >10 minutes). An elevated settings script may be
  applied during your run (...\impl\win_perf_settings.log appears when it has been). Until
  then: avoid walking or copying content trees on Windows; do content-heavy work in WSL.
- Disk on C: is at ~64 GB free. Do not create extra content checkouts or copies of the
  content tree on Windows unless your brief requires it; delete scratch outputs when done.
- Package q owns: test runner scripts/targets (new files), src/torirsserver/test/* for the
  servcache-reload test, and per-test fixes for slow tests. Ports 45700-45799.

## ADDENDUM 5 (packages x, t, y). Overrides the above where they differ.
- Integration `claude/maped-redesign` is at 93285a3c10: it now also contains F (DAP: several
  clients, reload events, per-table breakpoints), L (editor links: src/torirsmaped/torirs_maped_links.*,
  Triggers panel Links list, external editor prefs) and N (runescript-lsp `--world`, wasm
  grammar recipe `make grammars-wasm` in tools/runescript-lsp).
- Windows settings were changed by the owner (Defender exclusions for C:\Users\mrobe\Documents\git_repos\occ-maped*
  and the build tools, last-access updates off, Search indexing off for the worktree roots).
  Worktrees named occ-maped-* are covered. File I/O on Windows should now be much faster;
  if you see multi-millisecond per-file opens, report it with numbers.
- The whole test table now runs with ONE command (package q, branch claude/maped-redesign-q,
  not merged yet): `make -C src check-maped` (79 targets concurrently, ~130 s warm in WSL),
  expectations in tools/check_maped.expect. Until it is merged, cherry-pick or copy
  tools/check_maped.py, tools/check_maped.expect and src/maped/check.mk from that branch into
  your WSL clone (do not commit them) and use it for your before/after instead of running
  targets one at a time.
- Still running and their owned files: h (editor RUN, live_e2e, servcache reload, control link),
  p (packers, sscompile, world-build recipes), d (script entity handles: torirs_server_scripts.c,
  torirs_server_world.c, ssvm.c), r (tools/revconfig_new.py, world pattern targets), v (view
  state, collision view: editor_view.*, app_mapeditor_overlay.c, app_world_paint.c), q (test
  runner, servcache-reload test, slow-test fixes). New this round:
    x: web shell files (www/, public/, src/web/, src/platform/*web*.js), src/ioserver/* for a
       WebSocket bridge, new files for the browser rs2 editor.
    t: the seven known-failing test targets and whatever product file each failure is in,
       EXCEPT files owned above (report those instead).
    y: the editor's client-to-server link: src/editor/editor_host.h, editor_host_remote.c,
       src/torirsmaped/torirs_maped_net.*, torirs_maped_embed.*, and call sites that wait
       for a reply.
- Ports: x 45800-45899, t 45900-45999, y 46000-46099.
- Disk on C: is at ~58 GB. When you finish, delete your WSL clone's build outputs and any
  copies of the content tree you made (`rm -rf ~/mi-<x>/build ~/mi-<x>/src/build_mi<x>*` and
  scratch trees under /tmp), and say so in your report.

## ADDENDUM 6 (packages o, j, s). Overrides the above where they differ.
- Integration `claude/maped-redesign` is at 5b0857d6c6: it now also contains R, V, D, K, X, Y,
  M (Minimap panel), U part 1 (Tile inspector, View-menu rows, link rows on the World view's
  menu) and Z (the editor window takes its world and its links from the editor server:
  REQ_WORLD/FACT_WORLD, REQ_LINKS/FACT_LINKS; Editor_Links_Start/Take are ticket-based).
  Z merged without a build check on the merged tree: if the integration baseline does not
  compile or link in your worktree, tell the lead at once (SendMessage to "main") with the
  error, fix it in a separate small commit if it is a few lines, and carry on.
- Still running and their owned files: h (editor RUN, live_e2e, servcache reload, control link),
  p (packers, sscompile, world-build recipes), q (test runner, slow-test fixes), t (known-failing
  tests), and:
    u: src/editor/panels/edpanel_minimap.c, src/app/app_editor_minimap.c, the minimap bake,
       src/editor/panels/edpanel_tile.c, the inspect service, edpanel_menubar.c View rows,
       the World view's right-click menu. u may create src/editor/editor_pointer.h (shared
       pointer-convention helper): if it exists on branch claude/maped-redesign-u, use it
       rather than writing a second one; if not and you need one, create it with that name
       and keep it header-only so the two merge trivially.
    o: renderer selection and defaults: src/render/renderer_launch.*, torirs_renderer_kind.h,
       render_mode.*, manifests/profiles renderer keys, the depth-buffer renderers themselves.
    j: the model previewer's pointer handling and other editor views' pointer conventions
       (NOT the minimap panel, NOT the World view's collision drawing).
    s: the collision drawing, its legend and its item budget in src/app/app_mapeditor_overlay.c,
       and any new files for it.
- Ports: o 46500-46599, j 46600-46699, s 46700-46799.
- The owner is looking at screenshots and judging appearance and feel. "Works" is not the bar.
  For anything visible: take screenshots through the agent API, LOOK at them yourself (Read the
  PNG), write down what is ugly or inconsistent, fix it, and repeat until you would not be
  embarrassed to show it. Put before/after PNGs in your scratch folder and give full paths.
- Disk on C: is tight (~55 GB). Do NOT make your own content checkout: point the editor at the
  integration worktree's content and cache read-only (content_dir
  C:/Users/mrobe/Documents/git_repos/occ-maped/OSRS-Content/osrs-content, cache
  C:/Users/mrobe/Documents/git_repos/occ-maped/cache.osrs243) with your own lane via a private
  manifest copy, your own settings dir and your own binary, and save nothing.

## ADDENDUM 7 (packages pa, s part 2, o part 2). Overrides the above where they differ.
- Integration `claude/maped-redesign` is at e8b0101d41: it now also contains Q (`make -C src check-maped`:
  the whole table, ~2 min in WSL; `check-maped-fast`), T (the table is green: 90 targets pass on
  linux; keep it green: your hand-back must show 0 known-fail and 0 UNEXPECTED on linux, and add
  any new test target you create to tools/check_maped.expect), O (on Windows the client starts
  the D3D9 z-buffer renderer by default; `--soft3d` is the old one; headless stays Soft3D),
  J (pointer conventions: src/editor/editor_pointer.h; wheel up zooms in everywhere), S part 1
  (collision drawing: src/editor/editor_collision_draw.{h,c}) and U parts 2-3 (Minimap panel,
  Tile inspector).
- Run WSL commands through `bash -lc` (node is in ~/bin, on the PATH of a login shell only).
- HARD RULE, broken once already: never let the editor launch a real external editor on the
  owner's desktop. A fresh settings folder defaults the external editor to VS Code. Before you
  drive ANY link/open action (Open trigger, Open config, Open spawn row, Add trigger, hotkeys
  Ctrl+Alt+E, Ctrl+Shift+E, Alt+D, Alt+S, Ctrl+Alt+T, Ctrl+Shift+Q, or right-click link rows),
  set the external editor to a logger script as the FIRST agent call after start-up
  (`external_editor` verb), and confirm it by reading it back.
- Still running and their owned files: h (editor RUN, live_e2e, servcache reload, control link),
  p (packers, sscompile, world-build recipes), o part 2 (web build and web renderer default),
  s part 2 (collision drawing and whatever it needs in the depth renderers' draw path),
  pa (src/painters/*, the scenegrid, and the external-editor default under the agent API).
- Ports: pa 46800-46899.

## ADDENDUM 8 (packages ci, y2, gl). Overrides the above where they differ.
- Integration `claude/maped-redesign` is at b891946701: everything in addendum 7 plus P part 1
  (`torirspack build ... --previous-client/--previous-server/--previous-state`), O part 2 (web
  default verified; WebGL2 -> WebGL1 -> Soft3D fallback), S part 2 (collision drawn as
  depth-tested world triangles under the D3D9 z-buffer; x-ray toggle; regions) and PA
  (PainterIndex; a client started with --agent-port holds every external launch until the
  `external_editor` verb arms one: still make arming a LOGGER your first call).
- `make -C src check-maped` in WSL (through `bash -lc`) must be all pass, 0 known-fail,
  0 UNEXPECTED before and after your change (92 targets now); add every test target you create
  to tools/check_maped.expect.
- Still running and their owned files: h (editor RUN / pair generations: src/torirsmaped/
  torirs_maped_live.*, torirs_maped_build.*, src/maped/live-editor.mk, src/torirsserver/
  torirs_server_servcache_reload.c, torirs_server_control.*, src/editor/live/*, live_e2e tests,
  js5 server), p (3rd/rscache/tools/cachepack/*, src/torirspack/*, src/serverscript/ssc_*.c,
  world-build recipes), and this round:
    ci: the chunk import tool: new files (src/editor/editor_import*.{c,h},
        src/editor/panels/edpanel_import.c, src/torirsmaped/torirs_maped_import.{c,h}),
        its wire requests, its tests.
    y2: the editor's client-to-server link: src/editor/editor_host.h, editor_host_remote.c,
        src/torirsmaped/torirs_maped_net.*, torirs_maped_embed.*, call sites that still wait
        synchronously, and src/torirsmaped/torirs_maped_catalog.c's request path.
    gl: the GL3 and WebGL2/WebGL1 z-buffer renderers' draw paths and the world-overlay pass.
  Wire numbers: before adding a REQ_/FACT_/CAP_ number, grep the current maximums in
  src/torirsmaped/torirs_maped.h on integration AND on the other running branches
  (`git grep -n "REQ_\|FACT_\|CAP_" claude/maped-redesign-<x> -- src/torirsmaped/torirs_maped.h`)
  and take the next free one in YOUR block: ci uses REQ 30-39 / FACT 150-159, y2 uses REQ 40-49 /
  FACT 160-169 (capability bits: ci 1<<14, y2 1<<15), unless those are taken: then say so.
- Ports: ci 46900-46999, y2 47000-47099, gl 47100-47199.
- Machine load is high and disk is ~100 GB free: no private content checkout on Windows unless
  your brief says so; WSL for anything that builds a world; delete build outputs when done.

## ADDENDUM 9 (package sb). Overrides the above where they differ.
- Integration `claude/maped-redesign` is at 722c1e4a4c: package H is merged (pair generations
  `<live>/pair/<n>/{client,server,pack.state}`, control link version 2: CTL_RELOAD names the
  folders; `maped-world-pair` follows the last good generation with P's `--previous-*`; the game
  server's own pinned JS5 store serves the client cache in a world lane; Restart lane relaunches on
  the last good generation; Live-log narration lines). H's files are now free.
- Package sb owns: src/torirsmaped/torirs_maped_live.{c,h}, torirs_maped_build.{c,h},
  src/maped/live-editor.mk, src/torirsserver/torirs_server_servcache_reload.c,
  torirs_server_control.{c,h}, src/editor/live/*, the Live panel, live_e2e tests.
  p still owns the packers, sscompile and world-build recipes; ci, y2, gl as in addendum 8.
  Control-link numbers: sb takes the next free CTL_ ids and control version 3 if it needs one.
- Ports: sb 47200-47299.

## ADDENDUM 10 (package se). Overrides the above where they differ.
- Integration `claude/maped-redesign` is at 5f110144c9: also P part 2 (a following pair build
  after a script/spawn edit takes seconds; unchanged client files are hard-linked into the new
  generation; a published pair folder is NEVER modified), GL (WebGL2 and GL3 z-buffers draw the
  world overlay; test hook TORIRS_EDITOR_VIEW) and Y2 (CMD/UNDO/REDO are tickets; one send per
  frame; graceful close; catalog record requests answer BUSY with progress during the warm build:
  capability 1<<15). check-maped: 94 targets, all pass on linux.
- Still running and their owned files:
    sb: Submit queue/scopes/controlled restart: src/torirsmaped/torirs_maped_live.{c,h},
        torirs_maped_build.{c,h}, src/maped/live-editor.mk, src/torirsserver/
        torirs_server_servcache_reload.c, torirs_server_control.{c,h}, src/editor/live/*, the Live
        panel, live_e2e tests.
    p:  packers, sscompile, world-build recipes.
    ci: chunk import (new files; its wire requests).
    gl: renderers' draw paths, src/web/*.js renderer/crash detection.
    se: sessions in place of lanes: src/torirsmaped/torirs_maped_lanes*.{c,h} and what replaces
        them, the editor server's start-up/session set-up in torirs_maped.c, the editor's boot and
        world allocation (src/editor/editor_alloc.*, editor boot in src/app), the launcher
        (launch scripts, tools/ launcher, profiles/manifests keys for lanes), tools/agent/
        torirs_agent.py, CLAUDE.md's section on driving the editor, src/editor/editor_server_child.h.
- Ports: se 47400-47499.

## ADDENDUM 11 (package wc; owner decisions of 2026-12-13). Overrides the above where they differ.
- Integration `claude/maped-redesign` is at 0a0a04372e (chunk import, Y2, GL parts 1-2 merged;
  check-maped: 97 targets on linux, all pass).
- OWNER DECISIONS: (1) the map editor does NOT need to work on Android: it targets the web,
  macOS/Linux and Windows only. Do no Android work for the editor; Android keeps its GPU painter
  default and its 16-bit painter indices. (2) Wide (32-bit) painter indices on XP are fine.
  (3) On the web's run-time renderer failures the owner's instruction is "Try to fix the crash":
  the failure rule in src/web/torirs_host.js stays the owner's ("if a renderer ever fails, fall
  back to software"; package gl is restoring it), and package wc finds and fixes what makes the
  WebGL renderers fail in the first place.
- Still running and their owned files: sb (Submit; live/build/control/reload files), se (sessions;
  lanes, editor boot/alloc, launcher, agent tool, CLAUDE.md driving section), p (packers, sscompile,
  world-build recipes), ci (import files; the editor's .jm2/.jl2 parser; pack-init checks),
  gl (renderers' draw paths; the failure-rule NOTE code and notice in src/web/torirs_host.js;
  torirs_devicecheck.js), and:
    wc: web memory and crash behaviour: heap reserve and growth, abort recovery, WebGL context
        loss/restore, GPU world-buffer allocation, the web renderers' upload paths
        (src/web/*.js sections for those, src/platform/*web*, the ES3/WebGL renderer sources'
        resource handling). In torirs_host.js, gl owns the rendererMemory/note/notice block and
        wc owns everything else: keep hunks apart and say which you touched.
- Ports: wc 47500-47599.

## ADDENDUM 12 (package dg). Overrides the above where they differ.
- Integration `claude/maped-redesign` is at 1192ca6c53: package sb is merged (Submit queue in
  src/torirsmaped/torirs_maped_submit.c: REQ_SUBMIT 60 / REQ_SUBMIT_CANCEL 61 / REQ_LIVE_RESTART 62 /
  FACT_SUBMIT 181; scopes "everything" and "scripts only" on ONE build path; outcomes; CTL_RESTART
  (10) controlled restart; reload prepared on a worker, the tick only swaps: locking rule in the
  header of src/torirsserver/torirs_server_servcache_reload.c; `torirsmapedctl submit [scripts]
  [restart]`), chunk import parts 1-2, GL parts 1-2. check-maped: 99+ targets on linux, all pass.
- Still running and their owned files: se (sessions in place of lanes: session set-up, editor
  boot/alloc, launcher, agent tool, CLAUDE.md driving section; it has small hunks in
  torirs_maped_live.c/build.c and will rename struct ToriRSMapEdLane LAST), p (packers, sscompile,
  world-build recipes), gl (renderers; failure-note block of src/web/torirs_host.js), wc (web
  memory, context loss, abort recovery), and:
    dg: debugger integration: src/torirsserver/torirs_server_debug.c, torirs_server_debug_json.c,
        src/serverscript/ssvm_debug.{c,h}, tools/vscode-runescript, the debugger-facing parts of
        torirs_server_control.{c,h} and torirs_maped_submit.c (new CTL ids and the debugger's
        scripts-only request), the DAP tests.
- Until se merges, the editor still has lanes on integration: drive it as CLAUDE.md says today
  (own lane via a private manifest copy), and expect to adapt when se lands.
- Ports: dg 47600-47699.

## ADDENDUM 13 (packages se part 2, rn, y3). Overrides EVERYTHING above about lanes.
- Integration `claude/maped-redesign` is at 9e1309b82d: SESSIONS REPLACED LANES (package se) and
  debugger integration (dg) are merged. check-maped: 100 targets on linux, all pass.
- THERE ARE NO LANES ANY MORE. Every instruction above that says "own lane via a private manifest
  copy", `[editor:boot] lane=`, `build/lanes/<x>`, server.lock for fixed ports 43620-43622, or
  "RUN" is obsolete. Read docs/MAPED_SESSIONS.md and CLAUDE.md's rewritten section on driving the
  editor FIRST. In short: an editor opens a revconfig; saves go STRAIGHT to the content tree it was
  pointed at; generated files live in build/sessions/<world>[@<hash>]/; ports are allocated per
  session (no lock needed); the game server starts when the revconfig opens, with the debugger on.
  To drive the editor you need YOUR OWN CONTENT TREE: `python tools/agent/torirs_agent.py content
  <dir>` (a git worktree of OSRS-Content, about 100 s on Windows; in WSL a copy), then
  `start <manifest> --content <dir>`; or `start ... --read-only` when you only look (no saves, no
  Submit). The tool refuses any other start. NEVER start an editor against
  C:\Users\mrobe\Documents\git_repos\occ-maped\OSRS-Content or the owner's checkout with
  `--content-is-mine`. First open of a world on Windows needs `cache.osrs243` in the repo root
  (copy or junction from the integration worktree; remove a junction with `cmd /c rd`, never a
  recursive delete). Arm a logger external editor as your first agent call. "RUN" is now "Submit"
  (`submit`, `submit scripts`, `restart-world`).
- Owner decisions still binding: the map editor targets web, macOS/Linux and Windows only (no
  Android work); default renderer = the platform's depth-buffer renderer (D3D9 z-buffer on Windows:
  package se reported a WHITE screenshot from the agent `shot` under D3D9 in one run: if you see
  that, report it with the steps; use --soft3d for your shots only as a last resort and say so).
- Still running and their owned files: p (packers, sscompile, world-build recipes; fixing
  same-second same-length edits missed by incremental builds), wc (web memory, context loss, all of
  src/web/torirs_host.js, web renderers), and this round:
    se: session follow-ups: src/torirsmaped/torirs_maped_session*.{c,h}, the session set-up in
        torirs_maped.c, torirs_maped_live.{c,h} / torirs_maped_build.{c,h} / torirs_maped_submit.c
        (sb and dg are finished: these are free and se takes them), play-client launch and its
        manifests, accounts.c, the rename of struct ToriRSMapEdLane, tools/vscode-runescript,
        the launcher, tools/agent/torirs_agent.py.
    rn: revconfig management UI: src/editor/panels/edpanel_revconfig.c (Open/New/New from dialog),
        a new Changes panel file, tools/revconfig_new.py and the server request that runs it.
    y3: the editor's client-to-server link and what still waits on it: src/editor/editor_host.h,
        editor_host_remote.c, src/torirsmaped/torirs_maped_net.*, the CATALOG_* / DOC_* / SAVE call
        sites in panels, src/torirsmaped/torirs_maped_catalog.c's request path, and the panels'
        direct content reads (edpanel_triggers.c, edpanel_quest.c, editor_quest.c, editor_vars.c,
        editor_snippets.c, edpanel_shop.c, edpanel_ops.c, builder_*.c).
  Wire numbers: grep src/torirsmaped/torirs_maped*.h on integration for the current maximums
  before adding any REQ_/FACT_/CAP_; rn takes REQ 25-29 / FACT 143-149 / CAP 1<<18; y3 takes
  CAP 1<<19 and no new REQ unless free above 100 (say which).
- Ports: se 47400-47499, rn 47700-47799, y3 47800-47899.

## ADDENDUM 14 (packages lr, ws). Read ADDENDUM 13 first: it is still the rule book (no lanes).
- Integration `claude/maped-redesign` is at 3531a3ee8c: also merged since addendum 13: wc (a lost
  WebGL context is survived; test-web-gl-survive), y3 part 1 (documents/records/palette/links no
  longer wait on the editor server), rn (File > New revconfig / New from / Open with states; a
  Changes panel; REQ 25-29, FACT 143-147, CAP 1<<18). check-maped: 101 targets on linux, all pass;
  the three live e2e targets pass (the main one takes ~16 min: run it at most once, at the end,
  with CHECK_MAPED_ARGS="--only maped-live-e2e --timeout 2700").
- Known open defect: the agent `shot` verb returns a WHITE image under the default D3D9 z-buffer
  renderer in a session-mode editor on Windows (package se is on it). Until it is fixed, take
  Windows shots with `--soft3d` and say so.
- Known trap: a Submit's build may take ~100 s even for a script edit (package p is on it).
- Still running and their owned files: p (packers, sscompile, world-build recipes, pack-init),
  se (sessions, live/build/submit, play clients, the launcher, tools/agent/torirs_agent.py,
  tools/vscode-runescript, editor boot, accounts.c), y3 (the editor link, panel call sites that
  wait, the panels' direct content reads incl. edpanel_triggers.c), and this round:
    lr: more kinds reload live on the game server: src/torirsserver/torirs_server_servcache_reload.c
        and the per-kind reload functions it calls, the client's handling of the invalidation
        packets for those kinds (src/game / client cache refresh paths), world-map regeneration
        (the world map bake and its files), their tests.
    ws: the web version's server side: a session service (new files under src/websession/ or
        tools/websession/), src/ioserver/* (WebSocket bridges), src/web/ pages for the editor
        (script_panel.*, maped_wire.mjs: package X's files, free now), the web LSP and DAP relays.
        NOT torirs_host.js's renderer code, NOT src/torirsmaped/torirs_maped_session*.c (se's:
        ask through the lead if you need a change there).
- Wire numbers: lr needs none on the editor wire (control-link/server packets: take the next free
  and say which); ws takes REQ 100-109 / FACT 220-229 / CAP 1<<20 on the editor wire if needed.
- Ports: lr 47900-47999, ws 48000-48099.

## ADDENDUM 15 (package y6). Read ADDENDUM 13 first (no lanes; how to drive the editor).
- Integration `claude/maped-redesign` is at ba6c07d1d8: since addendum 14 also merged: sessions
  round two (play clients on any open world; D3D9 shots read back correctly: take shots under the
  DEFAULT renderer; the agent tool's `start` waits for readiness and `content` is fixed), y3 parts
  1-5 (the editor link is asynchronous for world load, document opens as a set, saves, Where used,
  record lookups; `edp_ensure_doc` remembers the action and runs it when the document arrives;
  agent verbs complete before answering and re-run only if they changed nothing; FILE_LIST 110 /
  FILE_READ 111 / FACT 230 / 231 / CAP 1<<19 read the content tree through the server), the web
  session service and the web editor page (tools/websession/websession.py; src/web/editor_shell.*;
  ONE WebSocket for the editor link; docs/MAPED_WEB.md). check-maped: 104+ targets, all pass.
- Still running and their owned files: p (packers, sscompile, pack-init, world-build recipes),
  se (sessions, live/build/submit, play clients, the launcher, tools/agent/torirs_agent.py,
  tools/vscode-runescript, editor boot, accounts.c; it will do ONE mechanical rename commit of
  struct ToriRSMapEdLane and "lane" wording late), lr (server reload of more kinds, client
  invalidation paths, world-map regeneration), and:
    y6: the editor's client-to-server link and everything that still waits on it:
        src/editor/editor_host.h, editor_host_remote.c (incl. the web EM_JS transport),
        src/torirsmaped/torirs_maped_net.*, torirs_maped_files*, editor.c's DOC_* paths, the panels'
        catalog call sites and content reads, src/agent*/agent_server.c's verb dispatch, the web
        browser test's assertions about synchronous reads.
- Ports: y6 48100-48199.

## ADDENDUM 16 (package fx). Read ADDENDA 13 and 15 first (no lanes; how to drive the editor).
- Integration `claude/maped-redesign` is at 9b47b9c896: since addendum 15 also merged: sessions
  round three (a second window JOINS a session; a swap relaunches and restores the view; reopen
  last revconfig; children end with their editor server; session play clients get an agent port
  when the window is agent-driven), p part 3 (a "racy file" rule: same-second edits are never
  missed; script/spawn/square edits follow in seconds through Submit; `torirspack` prints why
  something was not reused; loc and record-copy Submits still rebuild everything: p is on it),
  lr (floors, map elements, enums and params reload live; records made after boot reach clients;
  tools/worldmap_regen.py). Tests on this head: WSL check-maped 106/106 (four runs in a row,
  63-72 s warm); Windows 99 pass, 5 skip, 1 known-fail, 0 UNEXPECTED, 13 min 49 s; the three live
  e2e targets and maped-session-play pass when run with `--timeout 2700`.
- Still running and their owned files: p (packers, sscompile, pack-init, world-build recipes,
  src/maped/live-editor.mk, the incremental check, slow-tier timeouts in the runner's expect file),
  y6 (the editor link: editor_host*, editor.c DOC paths, panels' catalog call sites and content
  reads, agent_server.c verb dispatch, the web transport, tools/agent/test_verb_waits.py), and:
    fx: src/torirsmaped/torirs_maped_submit.c, torirs_maped_live.{c,h}, torirs_maped_build.{c,h},
        torirs_maped_session*.{c,h}, play-client launch, the Live panel, tools/check_maped.py (the
        runner itself, not p's timeout column), the test harness scripts of test-live-editor,
        test-live-panel, test-editor-views, test-torirsmaped-daemon, live_e2e port handling.
- Ports: fx 48200-48299.

## ADDENDUM 17 (package p5). Read ADDENDA 13, 15 and 16 first (no lanes; how to drive the editor).
- Integration `claude/maped-redesign` is at 78f57acacb: since addendum 16 also merged: y6 (the web
  makes no synchronous request; web workers get a usable cache profile; clicks waiting on the
  catalog re-run; one language server per session), fx (a waiting Submit says what holds it;
  tools/free_ports.py; the runner keeps failure logs in check_maped_failures/; the Windows table is
  ~8.5 min), p round 4 (per-group and per-index reuse of the pack layout; the Submit build is one
  make; `pack_revconfig_init.py --unchanged-stamp`; tools/worldmap_regen.py runs in the Submit
  build; test-torirspack-incremental-quick; `timeout=` per row in tools/check_maped.expect).
  WSL check-maped: 106/106.
- Still running and their owned files: y7 (the editor link, editor.c document paths, panels'
  catalog call sites and content reads, edpanel_common.h ask helpers, agent verb dispatch,
  tools/agent/test_verb_waits.py), fx (torirs_maped_submit.c, torirs_maped_live/build/session*, the
  Live panel, tools/check_maped.py, test harness scripts, the game server's boot readers and the
  editor server's catalog index for start-up caching, play-client launch), and:
    p5: the packers and compilers: 3rd/rscache/tools/cachepack/*, src/torirspack/*,
        src/serverscript/ssc_*.c, tools/pack_revconfig_init.py, world-build recipes in src/makefile,
        src/maped/live-editor.mk, tools/torirspack_incremental_check.sh and its targets.
- Ports: p5 48400-48499.

## ADDENDUM 18 (package y8). Read ADDENDA 13, 15, 16 and 17 first.
- Integration `claude/maped-redesign` is at 059ae08cf2: since addendum 17 also merged: y7 (the agent
  verb `wait until=settled` is exact except for one open case; Shop builder Open and newly copied
  records no longer wait on the window; tools/agent/test_verb_waits.py clicks each panel action
  once under a 1.5 s delay). WSL check-maped: 107/107.
- Still running and their owned files: p5 (packers, sscompile, pack-init, world-build recipes,
  src/maped/live-editor.mk, the incremental check), fx (torirs_maped_submit.c,
  torirs_maped_live/build/session*, the Live panel, tools/check_maped.py, test harness scripts,
  the game server's boot readers, the editor server's catalog index persistence, play-client
  launch, tools/websession/*), and:
    y8: the editor's client-to-server link (src/editor/editor_host.h, editor_host_remote.c incl.
        the web transport), editor.c's document paths, the panels' catalog/document call sites and
        content reads, src/editor/panels/edpanel_common.h's ask helpers, the agent server's verb
        dispatch, tools/agent/test_verb_waits.py, the browser test's link assertions.
- Ports: y8 48500-48599.

## ADDENDUM 19 (packages cx, wb). Read ADDENDA 13 and 15-18 first.
- Integration `claude/maped-redesign` is at ca806b6c05: since addendum 18 also merged: fx part 2
  (the game server starts in 4.5 s on Windows, was 127.8 s: the server pack is read whole instead
  of ~150k small reads; a killed play client is logged out promptly in a --dev world; play clients
  are started again after a revconfig swap; FindBinary takes only a regular executable;
  test-live-panel and test-editor-views run on Windows). Tests on this head: WSL check-maped
  107/107; Windows 104 pass, 1 skip, 1 known-fail, 0 UNEXPECTED (tests 2 min 45 s + shared build).
- Measured facts you can rely on: on Windows the editor shows its first square ~0.95 s after
  launch and is "settled" at ~4.3 s (the gap is the editor server's catalog index build); in a
  browser, page load to first square is 7.4-7.8 s and is bound by the wasm client's own boot
  (server answer at 4.3 s, resident tables at 6.4 s, cfgstore at 7.0 s), not by the link.
- Still running and their owned files: p5 (packers, sscompile, pack-init, world-build recipes,
  src/maped/live-editor.mk, the incremental check), y8 (the editor link, editor.c document paths,
  panels' catalog/document call sites and content reads, edpanel_common.h ask helpers, agent verb
  dispatch, tools/agent/test_verb_waits.py), and:
    cx: the editor server's catalog: src/torirsmaped/torirs_maped_catalog.{c,h} (index build,
        persistence, warm thread, request path on the SERVER side), its tests.
    wb: the web client's boot: src/web/*.js boot and loader code, the emscripten link settings in
        src/makefile for PLATFORM=web, the client's start-up sequence where it is web-specific
        (src/platform/*web*, boot phases in src/app.c behind __EMSCRIPTEN__), tools/websession/*
        serving of boot files, the browser test.
- Ports: cx 48600-48699, wb 48700-48799.

## ADDENDUM 20 (package p6). Read ADDENDA 13 and 15-19 first.
- Integration `claude/maped-redesign` is at d06896b299: since addendum 19 also merged: p5 (a record
  edit packs only its own config type: per-type units in cachepack/cp_incremental.h; index 12
  depends on configs only through the stand-in's param/dbtable hash and noted name lookups; the
  exact finish and asset compression run on a thread pool: cold Linux build 51-55 s; a following
  build stats its previous reads in parallel; the incremental check keeps each case's
  from-nothing build per content commit).
- Still running and their owned files: y8 (the editor link, editor.c document paths, panels'
  catalog/document call sites and content reads, edpanel_common.h ask helpers, agent verb dispatch,
  tools/agent/test_verb_waits.py), cx (src/torirsmaped/torirs_maped_catalog.{c,h}), wb (the web
  client's boot: src/web/*.js, PLATFORM=web link settings, tools/websession/*, the browser test),
  and:
    p6: the packers and compilers (3rd/rscache/tools/cachepack/*, src/torirspack/*,
        src/serverscript/ssc_*.c, tools/pack_revconfig_init.py), world-build recipes in
        src/makefile, src/maped/live-editor.mk, the incremental check, AND (free now) the editor
        server's build and Submit drivers: src/torirsmaped/torirs_maped_build.{c,h},
        torirs_maped_submit.c, torirs_maped_live.{c,h}, torirs_maped_session*.{c,h}, the Live
        panel, the live e2e scripts.
- Ports: p6 48800-48899.

## ADDENDUM 21 (package y9). Read ADDENDA 13 and 15-20 first.
- Integration `claude/maped-redesign` is at 68e016d9b4: since addendum 20 also merged: y8 (Open in
  editor always queues a save behind the edits already sent; Make copy saves its arrow with the
  copy; the save guard and Close square count edits in flight; no builder calls Editor_Settle;
  the NPC editor's open and New floor no longer wait; a loading outline per pending square).
  WSL check-maped 107/107. maped-live-e2e passes in under 6 minutes; every Submit after the first
  builds in under 20 s on Linux.
- Never create folders outside your worktree, your WSL clone and your scratch folder (a previous
  package left C:\b8: do not do that; if a short path is needed for a build, use a folder inside
  your worktree).
- Still running and their owned files: p6 (packers, sscompile, pack-init, world-build recipes,
  src/maped/live-editor.mk, the incremental check, torirs_maped_build/submit/live/session*, the
  Live panel, live e2e scripts), cx (src/torirsmaped/torirs_maped_catalog.{c,h}), wb (the web
  client's boot, src/web/*.js, tools/websession/*, js5 server code, the browser test), and:
    y9: the editor's client-to-server link (src/editor/editor_host.h, editor_host_remote.c),
        editor.c's document, history and unsaved-state paths, the panels' catalog/document call
        sites and content reads, edpanel_common.h ask helpers, the agent server's verb dispatch,
        tools/agent/test_verb_waits.py, src/torirsmaped/torirs_maped_files*.
- Ports: y9 48900-48999.

## ADDENDUM 22 (package ya). Read ADDENDA 13 and 15-21 first.
- Integration `claude/maped-redesign` is at 4c33e30992: since addendum 21 also merged: wb part 1
  (the web editor boots in 0.6 s on a repeat load; a boot panel; js5_server no longer drops
  pipelined requests), cx parts 1-2 (the editor server's catalog index and links index are saved
  in the session folder and served at once; a file WATCHER on the content tree: FACT_CATALOG_CHANGED
  166, REQ_CATALOG_REVALIDATE 45 / FACT 167, CAP 1<<21, CATALOG_QUERY flag WATCH = 4), y9 (a queued
  request times out from the link's last answer; Make copy / Add trigger plan against the server's
  unsaved documents; the window counts documents the server holds unsaved and checks after every
  Save all that what was written equals what was listed; `editor` reply has `history` and
  `unsaved_docs`). WSL check-maped 108/108.
- KNOWN TRAP: building the WEB target in an object folder that also holds native objects (or
  running `make web` there) links wasm objects into native servers or the reverse. ALWAYS give the
  web build its own PLATFORM_OBJ_BASE.
- Still running and their owned files: p6 (packers, sscompile, pack-init, world-build recipes,
  src/maped/live-editor.mk, src/torirspack/torirspack_submit.*, the incremental check,
  torirs_maped_build/submit/live/session*, the Live panel, live e2e scripts), wb (the web client's
  boot, src/web/*.js, tools/websession/*, js5 server code, the browser test), and:
    ya: the editor's client-to-server link (src/editor/editor_host.h, editor_host_remote.c),
        editor.c / editor_doc.c document, history and unsaved-state paths, the panels' call sites
        and content reads, edpanel_common.h ask helpers, the agent server's verbs,
        tools/agent/test_verb_waits.py, src/torirsmaped/torirs_maped_files*, the Accounts link
        (accounts_panel.c and its wire).
- Ports: ya 49000-49099.

## ADDENDUM 23 (package p7). Read ADDENDA 13 and 15-22 first.
- Integration `claude/maped-redesign` is at d8e45a43c3: since addendum 22 also merged: p6 (a
  Submit's build is ONE program: `torirspack submit` in src/torirspack/torirspack_submit.{c,h}: it
  runs sscompile, the world-map and pack-folder generators (python started only when their
  `--unchanged-stamp` does not hold: checked in C; tools/unchanged_stamp.py is the python side),
  then `build --exact` in-process; `make maped-world-pair` is the tools step under its lock plus
  the same program; the editor server runs make only for a session's first world build, then the
  driver; Windows listings instead of per-file stats in following builds, sscompile and the
  freshness check; a 30 s stop watchdog so an editor server never outlives its client).
  Measured through the real path: Windows Submits 11-22 s for nothing/script/spawn/debugger launch
  (45-260 s before), loc + floor 66 s, record copy 72 s, a world's first build 199 s at 45% load;
  WSL maped-live-e2e 272 s (first 57, script 8, spawn 7, loc 15, copy 21).
- Still running and their owned files: wb (the web client's boot, src/web/*.js,
  tools/websession/*, js5 server code, the browser test, the PLATFORM=web recipe), ya (the editor
  link, editor.c/editor_doc.c, panels' call sites and content reads, agent verbs,
  tools/agent/test_verb_waits.py, torirs_maped_files*, the Accounts link), and:
    p7: the packers and compilers (3rd/rscache/tools/cachepack/*, src/torirspack/*,
        src/serverscript/ssc_*.c, tools/pack_revconfig_init.py, tools/unchanged_stamp.py,
        tools/worldmap_regen.py), world-build recipes in src/makefile (not the PLATFORM=web
        recipe), src/maped/live-editor.mk, the incremental check, torirs_maped_build/submit/live/
        session*, the Live panel, live e2e scripts.
- Ports: p7 49100-49199.

## ADDENDUM 24 (package p8). Read ADDENDA 13 and 15-23 first.
- Integration `claude/maped-redesign` is at 618c6c4731: since addendum 23 also merged: web boot
  parts 2-3 (every object folder carries a `.built_for` stamp: a build for another platform there
  stops with one sentence; `PLATFORM=web` takes `<base>_web` itself), a test fix (the catalog test
  waits by time), p7 (per-RECORD reuse inside a config type: cachepack/cp_records.{c,h},
  `<state>.records`; `torirspack submit` answers "no change" and publishes nothing when no input
  moved: stamps kept in `<pair>/submit/`, sscompile `--unchanged-stamp`,
  `cp_prevbuild_reads_unchanged`). Tests: WSL check-maped 109/109; Windows 105 pass, 1 skip,
  1 known-fail in 6 min 22 s on a quiet machine.
- Still running and their owned files: ya (the editor link, editor.c/editor_doc.c, panels' call
  sites and content reads, agent verbs, tools/agent/test_verb_waits.py, torirs_maped_files*, the
  Accounts link, torirs_maped_watch.c's fact), and:
    p8: the packers and compilers (3rd/rscache/tools/cachepack/*, src/torirspack/*,
        src/serverscript/ssc_*.c, tools/pack_revconfig_init.py, tools/unchanged_stamp.py,
        tools/worldmap_regen.py), world-build recipes in src/makefile (not the PLATFORM=web
        recipe), src/maped/live-editor.mk, the incremental check, torirs_maped_build/submit/live/
        session*, the Live panel, live e2e scripts, and the dat2/idx READERS and WRITERS in
        3rd/rscache if the archive layout must change (say so first in your interim).
- Ports: p8 49200-49299.
- The account's weekly model budget ran out once during the last round and stopped two packages
  mid-run. Be economical: no forked helpers, no speculative side quests; commit often so a stop
  loses nothing; put your working notes in ...\impl\wp_p8\NOTES.md as you go.

## ADDENDUM 25 (packages d1, d2: the DEVELOPMENT STORE). Read ADDENDA 13 and 15-24 first.
- Integration `claude/maped-redesign` is at 800859efdc (p8's interim merged: Windows "no change"
  in about a second; the following build asks the client's reads side by side). Content pin
  c026e9a4a7. p8 is finishing a measurement only and changes no more code.
- OWNER DECISION (2026-12-14): build the development store. The owner's words: "On a modern
  device I expect things to be fast and the fact we're struggling indicates to me that we're not
  structuring the data appropriately". Design section in the doc: "Proposed: a development store
  for worlds". The measurements behind it (p8, Windows, quiet machine):
    * The torirs client cache is 121,674 groups; 121,661 (212.3 MB) are BYTE-IDENTICAL to
      cache.osrs243; 8 differ (4 config groups, 4 cs2 groups, 2.0 MB); 5 are new (map squares).
    * Server cache: 57,253 script blobs, nearly all compiled from server/scripts/osrs243 (3,432
      files, 33.5 MB); the world adds 8 script files and 11 config files.
    * A one-loc-field build is 9.0-9.6 s of which under 0.5 s belongs to the change; a
      one-script build 4.9-5.4 s (+1.5 s sscompile) of which under 0.2 s does. The rest is
      proportional to the WORLD: process start + state load 0.5, open 0.7, client folder check
      0.4-0.8 (305k reads), client indexes 2.7-3.2 (121k containers copied), exact finish 1.25
      (254 MB rewritten), server input manifest 1.1 (65k inputs + 57k blobs walked), gathering
      0.4 (40 MB read back), server cache 0.7-0.9, state/records/reads written 0.5 (137 MB).
    * After the build the game server opens the new pair and DIFFS it against the old one:
      2.1-4.8 s on Windows; applying is 0.04-0.36 s.
- THE RULE FOR THIS ROUND: work per Submit is proportional to the size of the CHANGE. Nothing on
  the Submit path may walk the content tree, list every input, re-state every group, copy the
  base cache, or diff two caches. Anything proportional to the world happens at most once per
  open of a world (and then in the background where it can), or once per base revision.
- Target (measured through the real path: editor Submit to "applied live" on the game server and
  a logged-in play client seeing it), Windows AND Linux, quiet machine: a one-script edit, a
  one-record edit (loc/npc/obj field) and a spawn edit each under 1.0 s; a map-square edit under
  1.5 s; "no change" under 0.2 s; opening a world that was built before: no build at all, game
  server up as fast as it boots; first ever open of a world whose base revision is already
  built: under 10 s. If a target cannot be met say exactly which step holds it, with numbers.
- The design, five parts:
    1. OVERLAY. A base revision (cache.osrs243 client cache; and the base's share of the server
       cache: its compiled scripts and gathered records) is built once, is read-only, and is
       shared by every world on it and every session. A world's generation is the base plus
       only the groups the world changes (content-addressed blobs) plus a small manifest per
       generation naming, per (index, group), where its bytes are. Generations are copy-on-
       write: a new one is a new manifest and the new blobs. Reference tables (index 255) and
       checksums are produced only for indexes that changed.
    2. CHANGE-DRIVEN. The editor server tells the build exactly which content files changed
       (its edit journal + torirs_maped_watch.c's watcher); the build trusts that set. What
       changed while no editor server was running is found ONCE at open (stamps), not per Submit.
    3. RESIDENT. Compiler and packer state (symbols, name tables, the gathered records, the
       previous generation) stays in memory between Submits: a long-lived build service owned
       by the editor server, not a process start per Submit.
    4. DIRECT PUSH. Each generation carries a DELTA: the list of what changed against its
       parent (client groups, and inside config groups the record ids; server records by type
       and id; scripts; squares; spawns; and whether any restart-by-nature kind moved). The
       editor server pushes the delta to the game server over the control link and to clients;
       they load exactly the listed things. No pair diff.
    5. EXACT PAIR ONLY FOR PUBLISH. `materialize` writes the ordinary packed pair from a
       generation, BYTE-IDENTICAL to a from-nothing exact build of the same content. A
       background verifier does that comparison off the Submit path and reports a mismatch
       loudly (Live panel, log, non-zero test). This is what keeps the fast path honest: it
       replaces `--verify-content`/the racy-file hashing on the Submit path.
- What must NOT change: content files and revconfig lists; the deployed cache format; what a
  deployed (non-session) server and client read; restart-by-nature kinds still restart; Submit
  queue semantics, outcomes and scopes; debugger repack-on-launch semantics; frozen zones.
- Delete the old paths once the new one is proven (owner's standing rule: no two ways to do one
  thing): pair/<n>/ full copies per Submit, `--previous-*` following builds, the per-Submit
  reads/inputs manifests, and the reload-by-diff. A full pair exists only via materialize.
- TWO PACKAGES, file ownership:
    d1 (the store, the packers): 3rd/rscache/** (readers/writers incl. dat2disk.c), 3rd/rscache/
       tools/cachepack/*, src/torirspack/*, src/serverscript/ssc_*.c and sscompile, tools/common
       cache access, tools/pack_revconfig_init.py, tools/worldmap_regen.py, tools/unchanged_
       stamp.py, world-build recipes in src/makefile (not PLATFORM=web), the incremental check,
       NEW src/devstore/** (the store library and its one public header), js5_server_cache.c
       and the client's cache readers ONLY as far as opening a generation requires.
       Ports 49300-49399. Worktree occ-maped-d1, WSL ~/mi-d1, scratch ...\impl\wp_d1\.
    d2 (the editor server, the game server, clients): src/torirsmaped/torirs_maped_build/submit/
       live/session*/watch*, the Live panel, src/torirsserver/torirs_server_servcache*.c and
       the reload code, the control link (both ends), torirs_server_debug.c's repack path, the
       client's hot-reload path (app.c / main_boot_net.c / platform io as far as reload goes),
       tools/agent/*, live e2e scripts, tools/check_maped.expect rows for the new tests.
       Ports 49400-49499. Worktree occ-maped-d2, WSL ~/mi-d2, scratch ...\impl\wp_d2\.
  A file both need (src/makefile test wiring, docs/MAPED_STATUS.md): append-only sections, say
  so in your interim. Anything else outside your list: ask main first.
- THE CONTRACT between the two is ONE header, src/devstore/devstore.h, owned by d1. d1 writes
  and commits it FIRST (before any implementation; within its first hour), with: opening a
  generation for reading (so every existing reader can go through it or through the unchanged
  dat2 reader API), the build-service request (world, session folder, the changed-file list,
  scope) and its answer (new generation id or "no change" or failure text, timings), and the
  DELTA structure of part 4 with its on-disk form. d1 also writes the reasoning in
  ...\impl\devstore\CONTRACT.md. d2 reads the header from C:\Users\mrobe\Documents\git_repos\
  occ-maped-d1\src\devstore\devstore.h, merges d1's branch into its own whenever d1 says a step
  is ready, and sends requests for changes to the contract to main (not by editing the header).
  Until d1's service exists d2 builds its halves against the header with the smallest stand-in
  it needs (e.g. a delta computed from today's diff), and removes the stand-in after.
- Order of work. d1: (a) header + CONTRACT.md; (b) the overlay store + reading a generation
  through the existing reader API + materialize byte-identical (test: materialize(torirs) ==
  today's exact pair, and == for torirs_extras, on Linux and Windows); (c) change-driven build
  writing a generation + delta from a changed list, as a one-shot command first; (d) the base
  revision built once and shared (client and server halves); (e) the resident service; (f) the
  verifier; (g) delete the old build paths. d2: (a) the changed set from journal + watcher,
  with the at-open catch-up; (b) game server applies a delta (records, scripts, squares,
  spawns) without diffing, play clients likewise; (c) Submit and debugger repack run through
  the service and the push; sessions keep generations, not pairs; (d) the verifier's status in
  the Live panel and Publish = materialize; (e) delete reload-by-diff and pair bookkeeping;
  (f) the measured table for the targets above through the real path, interleaved A/B against
  800859efdc, Windows and Linux.
- Interims: send main a SendMessage at each lettered step (what works, numbers, commit hash,
  what the other package may now merge). Commit at every working point. Keep NOTES.md current
  in your scratch folder: the budget stopped two packages mid-run once.
- Tests stay green at every interim: `make -C src check-maped` on WSL (109/109 at 800859efdc)
  and, before each hand-back, on Windows (106 pass, 1 known-fail test-pack-inputs, 1 skip).
  Add tests for: overlay read == base read for untouched groups; materialize byte-identity;
  a delta lists exactly what changed (and nothing when nothing did); a changed set that omits
  a changed file is CAUGHT by the verifier; a generation is never modified after publish;
  two sessions on one base share it; a crash mid-write leaves the previous generation usable.
- Disk: C: has about 60 GB free. Do not keep more than a few full pairs; remove your own
  scratch builds as you go. Never run `wsl --shutdown`.

## ADDENDUM 26 (packages d3, d4: the RESIDENT build service). Read ADDENDA 13, 15-25 first.
- d1 handed its code over at claude/maped-redesign-d1 head 6cd1b783df (it only runs tables now).
  BRANCH FROM THAT HEAD, not from integration (integration is still 800859efdc; d1 and d2 are
  merged to it later). d2 (editor server, game server, clients) is still running: its file
  list in ADDENDUM 25 stands, plus src/serverscript/ssvm_provider.{h,c}.
- READ ...\impl\devstore\RESIDENT_PLAN.md (d1's hand-over: every piece of state, where each
  remaining second goes, what is unfinished, traps) and ...\impl\devstore\CONTRACT.md and
  src/devstore/devstore.h before anything else. ADDENDUM 25's rule and targets stand: work per
  Submit proportional to the CHANGE; through `serve`, request to answer, a script edit, a
  record edit and a spawn edit each well under 1 s and a map square under 1.5 s INCLUDING
  d2's 0.15-0.55 s on the game-server side, so the service's own budget is about 0.3 s for
  script/record/spawn and 0.8 s for a square, Windows and Linux. Today through serve on WSL:
  npc field 2.5 s, script 3.4-3.6, spawn 1.4-1.8, square 1.6-2.0, repeated request 0 ms.
- The serve PROTOCOL and devstore.h's consumer-facing parts do not change without telling main
  first (d2 codes against them). Additions are fine; tell main the hash.
- d3 (the packer made resident). Owns: src/torirspack/*, 3rd/rscache/tools/cachepack/*,
  3rd/rscache/src/** (packbuild, dat2 readers/writers), src/devstore/* except
  devstore_scripts.c, tools/pack_revconfig_init.py, tools/worldmap_regen.py, the world-build
  recipes in src/makefile, src/maped/devstore.mk, the incremental check.
  Ports 49500-49599, worktree occ-maped-d3, WSL ~/mi-d3, scratch ...\impl\wp_d3\, objdir stems
  bd3 / build_mid3. Work, in this order, an interim with serve numbers after each:
    1. Open/build/close: the layout session, cp_rev_open's context and names tables, the
       previous units (.reads), the per-record index, the gathering, both memos, the previous
       generation's decoded tables and the blobs handle live in memory across requests; a
       request touches only what its changed list names. On disk per request: the generation
       and an append-only fsynced journal; snapshot at close or every N builds; recovery after
       a kill = snapshot + journal up to `current` (add the crash test).
    2. The configs stand-in KEPT and updated by the types that moved (0.9 s of an npc edit).
    3. Group-level inheritance on the CLIENT half and no exact finish for a generation (the
       finish belongs to materialize; materialize must stay byte-identical: the tests hold it).
       Server half: do not assemble/hash groups that did not move (index 33 from the changed
       blob list; index 34 from the changed .spawn files; record groups from moved types).
    4. Call d4's in-process compiler through its header (below) in place of the child process.
    5. `line` progress from serve (incl. "the packer changed since the last build: this build
       reads everything").
    6. The shared base (ADDENDUM 25 step d): the base revision's server half (57k script blobs,
       gathered base records) built once per base revision under build/devstore/base/<id>/ and
       shared by every world and session; a world's first generation holds only its own
       groups; first open of a world on a built base under 10 s.
    7. Pruning and blobs compaction at open under --floor; the `inputs` group gone from a
       generation (materialize computes it); the verifier reusing the shared base so a verify
       is well under 70 s; Windows import/materialize reads through a mapping, not a seek per
       group.
    8. With d2: delete the old build paths (pair/<n>, --previous-* following builds, per-Submit
       reads/inputs manifests) once d2 runs only the store path.
- d4 (the compiler made resident). Owns: src/serverscript/ssc_*.c and its headers, sscompile's
  main, NEW src/serverscript/ssc_service.{h,c}, NEW src/devstore/devstore_scripts.c (the
  index-35 per-unit scripts manifest: DevStore_ScriptsManifestUnit/Text are declared in
  devstore.h and not implemented), src/maped/*.mk rows for its tests (append-only).
  Ports 49600-49699, worktree occ-maped-d4, WSL ~/mi-d4, scratch ...\impl\wp_d4\, objdir stems
  bd4 / build_mid4. Work:
    1. FIRST, within the first hour, before implementation: commit src/serverscript/
       ssc_service.h, the one header d3 calls: open (config, scripts roots, where the previous
       build's blobs and manifest are: a generation's server half), build (the changed and
       deleted source paths; out: the changed and deleted scripts with id, name and blob bytes,
       the changed manifest rows per unit, diagnostics as today's text, and "a symbol other
       units use moved: these further units were recompiled"), close; all state inside an
       opaque handle, no globals left behind, callable many times in one process. Tell main
       the hash.
    2. Implement it: symbols and per-unit state kept in the handle; a request compiles only
       the listed units and whatever depends on a symbol that actually changed; no tree walk
       per request (the walk happens at open, or is replaced by the previous manifest); no
       pack.manifest rewritten whole; output identical, script for script and byte for byte,
       to today's sscompile on the same tree (test: after any sequence of edits the handle's
       blobs and manifest equal a from-nothing sscompile; include an edit that changes a proc's
       signature used elsewhere, a deleted script, a new file, a syntax error then its fix).
       Budget: one-unit request under 50 ms after open; open as fast as it can be made, with
       its cost reported (it is paid once per service start).
    3. The command-line sscompile keeps working unchanged for deployed builds (it becomes a
       thin caller of the same code).
    4. devstore_scripts.c: the index-35 per-unit manifest (write side called by d3's publish,
       read side for the debugger), ScriptsManifestText byte-identical to sscompile's output.
       Agree the write call's shape with d3 through main.
- Both: tests green at each interim (WSL check-maped; Windows before hand-back); measured
  interleaved A/B (sleep 2.1 s after each edit: the racy rule); NOTES.md current; commit often;
  nothing pushed; no model names anywhere; no helper agents; disk is tight (C: about 36 GB
  free): keep at most two full pairs per platform, delete scratch before writing more, never
  `wsl --shutdown`.

## ADDENDUM 27 (packages pl, ln). Read ADDENDA 13, 15-26 first.
- State: integration `claude/maped-redesign` is at 8ecce16f4a (d1's development store merged).
  STILL RUNNING, and live in their files: d2 (editor server build/submit/live/session/watch,
  game server reload, control link, clients' reload, ssvm_provider, tools/agent, e2e scripts;
  branch claude/maped-redesign-d2) and d3 (src/torirspack/*, 3rd/rscache/**, cachepack/*,
  src/devstore/*, src/serverscript/ssc_*.c + ssc_service, tools/pack_revconfig_init.py,
  tools/worldmap_regen.py, world-build recipes; branch claude/maped-redesign-d3). Both will be
  merged to integration when they hand back. You branch from d3's CURRENT branch tip (it holds
  d1 and d4) and merge d3 and d2 again before your hand-back.

- pl: "PACKS LIST EVERY FILE". The owner's ruling, in the owner's words: "Revconfigs spell out
  EVERY FILE ALWAYS". The design doc's section "Every file, always" says:
    * A revconfig's pack files spell out every file it builds. No line names a folder, and a
      pack never names two files for the same thing. To build a different script or record, a
      revconfig names a different file. Nothing is merged, ranked or replaced.
    * The asset packs already work this way (one line per group, each naming its file). Three
      inputs do not yet: (1) pack/<name>/scripts.sources: today folder lines such as
      server/scripts/osrs243/ and server/scripts/torirs/, then `<official> -> <copy>` lines
      that swap one file for another; BECOMES one line per script file; a revconfig with its
      own version of a script names that file; arrow lines go. (2) `[sources] configs` in the
      pack revconfig: today folder roots read whole, the packer builds each record key by key
      from every [name] block it finds there in rank order (cp_merge_rank_for); BECOMES the
      pack names the files that state each record, and no key is stated twice; the rank merge
      and except() go. (3) `[sources] spawns`: today folder roots; BECOMES one line per .spawn
      file.
    * A new file is in no revconfig until a pack names it; the editor adds the line to the
      open revconfig's pack when it creates the file.
    * The lists are the source: no tool walks a folder to decide what a revconfig builds.
    * Name tables follow the same rule: each revconfig's name tables restate every name it
      builds (as torirs_extras restates torirs's today); who writes them changes: New from
      copies the tables, Import adds the names it brings, the editor adds a name when it
      creates a record. Nobody keeps two tables in step by hand.
  The doc (read-only for you): https://claude.ai/artifact/GiPQFYimw1CLarpRhh917u, sections
  "The revconfig", "Every file, always", "Where an edit goes", "Edits do not ...", "New and
  New from", "Importing ...", "Finding the ...", "Where a new ...". docs/PACK_REVCONFIG.md and
  OSRS-Content/README.md describe today's rules.
  Worktree occ-maped-pl, branch claude/maped-redesign-pl (code) and a content branch of the
  same name in the content store with your own content worktree; WSL ~/mi-pl; scratch
  ...\impl\wp_pl\; ports 49700-49799; objdir stems bpl / build_mipl.
  ORDER OF WORK:
    1. INVENTORY AND PLAN FIRST, before converting anything; send it to main and WAIT for the
       answer on anything marked as a question (carry on meanwhile with what is not in
       question). From the real content at pin c026e9a4a7, for each world (osrs1, osrs243,
       torirs, torirs_extras): every folder line, arrow line, rank-merged record (how many
       records get keys from more than one file, how many keys are stated twice, how many use
       except()), every spawn root; every reader and writer of these lists in the code
       (file:function): sscompile's sources reader, cp_revconfig.c / cp_merge_rank_for,
       pack_revconfig_init.py, the editor server's revconfig/New/New from/Import/create paths,
       the catalog and links indexes, tools/revconfig_new.py, tools/check_world_files.py,
       the websession, tests. Then the proposed file formats (exact line syntax), what happens
       to a world's override of ONE record that lives in a base file holding many records
       (the ruling says a different file is named and no key is stated twice: say exactly what
       files result and how big the lists get), how the lists stay cheap for the development
       store (a Submit that adds one file changes one line; nothing re-reads a 3,440-line list
       to find it), and the migration (a converter that rewrites today's lists and files, run
       once, byte-identical build before and after for every world: that identity is your
       acceptance test).
    2. The converter + the checker (tools/check_world_files.py learns the new rule: every
       listed file exists; no file under a world's folders is unlisted without saying so; no
       two lines for one thing) + the converted content on your content branch.
    3. The readers (sscompile sources, the packers, pack_revconfig_init.py) read only the new
       form; folder lines, arrow lines, the rank merge and except() are DELETED, not kept
       beside it. These files are d3's and d3 is working in them now: confine yourself to the
       list-parsing functions, tell main which functions you are changing BEFORE you change
       them (main tells d3), and expect to merge d3's branch.
    4. The writers: the editor adds the pack line when it creates a file (record file, script,
       spawn file, a square's first copy), New from copies lists and tables, Import adds the
       files and names it brings; a file created outside the editor shows in the Changes
       panel / checker as "in no revconfig".
    5. Tests (fast tier, own section in tools/check_maped.expect), docs/PACK_REVCONFIG.md and
       OSRS-Content/README.md rewritten for the new rule, both tables, the slow-tier e2e.
- ln: THE LEFTOVER "LANE" WORDING. Lanes were replaced by sessions (ADDENDUM 13), but about
  4,000 lines still say "lane": `struct ToriRSMapEdLane`, functions, fields, comments, log and
  on-screen text, make targets, env vars, test names, docs, accounts.ini's `[lane]`. A rename
  this wide conflicts with every branch in flight, so it is done as a SCRIPT that is applied
  once on the merged head, not as a long-lived branch:
    1. Inventory: every identifier, string, file name, make target, env var, ini key and doc
       passage with "lane" in any case, grouped by what the thing actually IS today (a
       session; a session's live build state; a non-session --live-dir working folder that
       only the e2e harness and tests use and that is scheduled for deletion; a play account
       slot; unrelated words such as "plane"/"planet" that must not be touched). Send main the
       proposed MAPPING (old name -> new name, per group, with counts) and WAIT for approval
       before writing the script. On-screen and log wording says "session". Persisted names
       (accounts.ini `[lane]`, session.json keys, command-line flags) need a reader for the
       old spelling so existing files keep working: list them.
    2. The script (in ...\impl\wp_ln\, not in the repo): deterministic, idempotent, reviewable
       (it prints every replaced identifier with counts; unrelated words are excluded by an
       explicit allow/deny list, not by luck), plus the hand-written follow-ups it cannot do
       (old-spelling readers, docs sentences) as a patch.
    3. PROOF: apply it in a scratch worktree of d2's current branch tip (the most-changed
       tree): everything compiles on Windows and WSL, WSL check-maped passes, nothing in the
       repo matches the deny list afterwards. Do not commit the result anywhere; hand back the
       script, the patch and the proof. Main applies it on the merged head when d2, d3 and pl
       have landed.
  Worktree occ-maped-ln (scratch only), branch claude/maped-redesign-ln (for the patch part),
  WSL ~/mi-ln, scratch ...\impl\wp_ln\, ports 49800-49899, objdir stems bln / build_miln.
- Both: nothing pushed; no model names anywhere; no helper agents; commit often; NOTES.md
  current; disk is tight (C: about 33 GB free): no full pairs kept, delete scratch before
  writing more, never `wsl --shutdown`; stop only processes you started, by pid.

## ADDENDUM 28 (packages pk, pu: THE CONTENT SOURCE STRUCTURE). Read ADDENDA 13, 15-27 first.
- OWNER DIRECTION (2026-12-14): map editor performance work is PAUSED ("we will return to the
  map editor once we get this sorted out"). "The goal is to have a well organized 'source'
  repo now." The owner's rules, verbatim:
    1. "'all.npc' is an 'unpack' thing just to list npcs from the packed cache received from
       jagex (see how LostCity handles that)."
    2. "NPCs etc. should be organized by area/feature. See how lost city handles this in the
       LostCity Content repo."
    3. "We will differ from lostcity in that we will not have the packer scan for a file
       extension. Each pack file will have a '.packsources' file that calls out each file that
       'pack' will use to build the pack list. The packer should read the pack sources, load
       each of those files, and ingest each of the entries in those files, then build the pack
       from those entries or fail if packing is missing an entry."
    4. "For introducing a new cache from jagex, that is where the 'all.X' from 'unpacking'
       comes from. Adopt the '_unpack' process that LostCity server does."
  And: "_unpack is just the raw dump"; "Yes follow lost city when able."; earlier: "Revconfigs
  spell out EVERY FILE ALWAYS"; "A config 'pack' acts as itself a single asset file, so as with
  all assets, if the config pack changes, the revision must re-author it with the desired
  changes." LostCity checkout, READ ONLY: C:\Users\mrobe\Documents\git_repos\LostCity_Server.
- THE PLAN: ...\impl\wp_pl\PLAN2.md (sections 0-6; section 6 = the owner's answers to its seven
  questions: all yes; Q2 = `_unpack` is the raw dump, so the packer gets a per-type default
  table and unstated band fields encode as stated). READ IT WHOLE: formats in 1(c), the
  migration steps in 3, the fail rules. Package pl (which wrote it) is finished; its branches:
  code claude/maped-redesign-pl (573a283f25: tools/revconfig_lists.py convert/check, the editor
  and links/LSP/websession/revconfig_new readers and writers of the script and spawn lists,
  tools/organize_records.py, tools/organize_data/), content claude/maped-redesign-pl
  (4ac5bdaa9f: scripts.sources and spawns.sources one line per file). NOT merged to
  integration: world builds fail on that content until the readers change. Its identity
  baseline (every group's sha1 of all four worlds, before any conversion):
  ...\impl\wp_pl\ident\before\, scripts ...\impl\wp_pl\ident.sh, dat2hash.py.
- INTEGRATION claude/maped-redesign is at 5ad616d884 (pushed up to e28df3f01a; the lane ->
  session rename on top): the development store, the resident `torirspack serve` with the
  compiler in-process, deltas applied directly, the verifier; WSL check-maped 115/115 and
  Windows 113 pass + 1 skip at e28df3f01a. The editor says "session"; struct
  ToriRSMapEdSessionSetup; make targets maped-live-seed/-packs. The store packages' notes on
  where the content restructure touches their code: ...\impl\devstore\RESIDENT_PLAN.md,
  "State at the pause (d3)" (input walks in torirspack_main.c build_inputs /
  layout_lists_group; generator-output walks and record-file gating in torirspack_submit.c;
  cp_revconfig.c rv_config_type / rv_take_type; the path-keyed record index in cp_records.c;
  the trusted list in cp_prevbuild.c; the gathering lists in torirspack_server.c) and its list
  "Caches that outlive a build in serve" (do not add to it: anything you cache across builds
  in serve must be dropped or keyed correctly; the verifier and tools/devstore_serve_check.py
  must stay green).
- THE ORGANIZE MAPPING (who goes where) is DONE for every record that carries authored data and
  for all npcs: tools/organize_data/ on pl's branch and the live copies in ...\impl\organize\:
  rules.tsv (records filed by rule, rule named), final_npc.tsv, answers/0000-0050.tsv with
  reconcile/overrides.tsv + overrides2.tsv applied on top, reconcile/folders.tsv + folders2.tsv
  (new folders), reconcile/area_spellings.tsv (23 folder spellings -> canonical; apply it in
  ONE place), taxonomy.md. Everything else unorganized stays in `_unpack` (the raw dump): about
  150k records with no authored data. The owner has not yet said whether more of those get
  filed; the apply step must work with whatever mapping exists and be re-runnable when the
  mapping grows.
- pk (the packer, the compiler, the content): owns 3rd/rscache/tools/cachepack/*,
  3rd/rscache/src/rscache_packrevconfig.c, src/torirspack/*, src/serverscript/ssc_*.c +
  ssc_service.*, tools/revconfig_lists.py, tools/pack_revconfig_init.py, tools/
  check_world_files.py, tools/organize_records.py (apply side), the gen_*/generator tools,
  docs/PACK_REVCONFIG.md, OSRS-Content/README.md, the content branch, world-build recipes in
  src/makefile. Worktree occ-maped-pk, branch claude/maped-redesign-pk (from integration
  5ad616d884, then MERGE claude/maped-redesign-pl: expect conflicts where the lane rename and
  pl touched the same files (links, watch, editor host); after resolving, run the rename
  script once more so no "lane" comes back: branch claude/maped-redesign-ln-script holds
  lane_rename/ln_rename.py and APPLY.md; `--check` must print 0 NEW, 0 UNEXPECTED); content
  branch claude/maped-redesign-pk from pl's 4ac5bdaa9f; WSL ~/mi-pk (you may take over
  ~/mi-pl, which holds pl's content clone and build tree); scratch ...\impl\wp_pk\; ports
  49900-49999; objdir stems bpk / build_mipk.
  WORK = PLAN2 section 3, steps 1 to 5, IDENTITY AFTER EVERY STEP for osrs1, osrs243, torirs,
  torirs_extras (client byte-identical; server byte-identical except what a step is stated to
  change, shown byte for byte), each step its own commits (code and content), an interim to
  main after each:
    1. script.packsources / spawn.packsources (pl's lists renamed) + the readers in sscompile
       (incl. the resident service) and torirspack; folder lines and arrow lines deleted.
    2. <type>.packsources naming today's record files exactly; the packers read them; no
       folder or extension scan left in any build path (list every scan you removed).
    3. ORGANIZE applied by a cachepack command that loads a world exactly as the build does and
       writes each record's merged lines to its home per the mapping; `_unpack/all.<type>` is
       the raw dump of the Jagex cache (re-runnable from the cache: prove it by regenerating
       it and diffing); the per-type default table so unstated band fields encode as stated;
       generated files folded and their one-shot generators retired; the 14k duplicate keys
       gone (dedup list kept); packsources shrink to the homes.
    4. Rank merge, except(), cp_merge_rank_for deleted; the fail rules of PLAN2 1(c) applied,
       each with a test that makes it fire.
    5. Per-world <type>.pack id tables; world overrides by "organize then name own file"
       (torirs: enum_3504, varp_hw26, varp_hw26_2; torirs_extras: 8 enums, 4 varps).
  Then: tests (fast tier rows in your own section of tools/check_maped.expect), both tables,
  the slow-tier store and e2e targets, docs rewritten for the new rule.
- pu (the unpack process): owns 3rd/rscache/tools/cachepack/cp_unpack.c and its command line,
  tools/content_assets.py, tools/cache_upgrade.py, tools/new_revision_scripts.py,
  tools/name_ids.py, a NEW docs/UNPACK.md. Worktree occ-maped-pu, branch
  claude/maped-redesign-pu (from integration 5ad616d884); WSL ~/mi-pu; scratch ...\impl\wp_pu\;
  ports 50000-50099; objdir stems bpu / build_mipu.
  WORK = PLAN2 section 2: LostCity's `_unpack` process adopted (study tools/unpack/config/
  Unpack.ts and how its output is used): `cachepack unpack <revision> <cache> [previous
  cache]` writes server/scripts/<rev>/_unpack/all.<type> as the RAW dump of that cache (pk's
  step 3 depends on the dump's exact form: agree it with pk through main in your first
  interim: key order, `key=default` lines or not, names), registers names for new ids (from
  gamevals where the cache has them, else `type_id` placeholders) in the pack id tables,
  and in COMPARE mode against the previous revision's cache writes only what is new plus
  all.<type>.merge with old/new pairs of records that changed. Proof: unpacking cache.osrs243
  twice gives identical files; unpacking it against itself gives an empty new set and no
  merge file; a test cache with one added and one changed record gives exactly those. Docs:
  the step-by-step of introducing a new Jagex revision.
- Both: nothing pushed by you (main pushes); no model names anywhere; no helper agents;
  commit often; NOTES.md current; if a commit is refused by the permission check, stop and
  tell main (do not retry); never `wsl --shutdown`; stop only processes you started, by pid;
  C: has about 100 GB free but keep no more than two full pairs per platform.

## ADDENDUM 29 (package pk2: ORGANIZE APPLIED, steps 3-5 of the content plan). Read 28 first.
- STATE: integration claude/maped-redesign is at 1d7a1ffa3c: packages pk (steps 1-2), pl and pu
  merged, content pin b98edffef2 (content branch claude/maped-redesign-pk; the integration
  content worktree is on it). Every world's pack folder holds script.packsources,
  spawn.packsources and one <type>.packsources per config type; ONE reader
  (3rd/rscache/src/rscache_packsources.{c,h}; Python twin revconfig_lists.read_packsources);
  no world build walks a folder for its inputs; `cachepack unpack <rev> <cache> [<previous>]`
  writes the raw dump (cp_unpack.c/.h, docs/UNPACK.md, the .unpacked marker, the refusals).
  Identity after steps 1-2: all four clients byte-identical to the baseline; servers differ
  only in the stated groups (...\impl\wp_pk\step1_groups.txt, step2_groups.txt).
- READ: ...\impl\wp_pk\NOTES.md (pk's design for step 3, findings, traps), ...\impl\wp_pl\
  PLAN2.md, ADDENDUM 28 (the owner's rules; the organize mapping's files), docs/UNPACK.md.
- YOU ARE pk2: same ownership as pk plus cp_unpack.c/.h and the unpack tools. Worktree
  occ-maped-pk2, branch claude/maped-redesign-pk2 from integration 1d7a1ffa3c; content branch
  claude/maped-redesign-pk2 from b98edffef2 in your own content worktree; WSL: take over
  ~/mi-pk (pk's clone with built trees and the identity baseline scripts); scratch
  ...\impl\wp_pk2\; ports 50100-50199; objdir stems bpk2 / build_mipk2.
- WORK: PLAN2 section 3, steps 3, 4, 5, in that order; an interim to main after each
  sub-step that leaves the tree green. Step 3 in sub-steps, each ending green:
    3a. THE SEMANTIC CHECKER first (a tool, kept): load two server caches through the server's
        own decoders and compare every record's every EFFECTIVE field (what the server ends up
        with after seeding and band overrides), for every type; zero differences = same
        behaviour. pk's caution, from servercodec.h: "the client record seeds every field it
        knows, then the band overrides each field it STATES", and some seeds are engine code
        (e.g. wanderrange=5 in torirs_server_content.c): the checker must compare effective
        values, so it has to go through that same seeding. Prove it catches a real difference
        (change one field in a test world) and passes on two builds of the same content.
    3b. The packer's two changes: the pure client's rank 0 becomes "the dump plus the homes"
        (today the export alone); an absent key is completed (client: default; server: see
        the next line), not refused. THE SERVER DEFAULT QUESTION is settled by the checker, not
        by assumption: main's earlier ruling ("a per-type default table, band fields stated")
        is WITHDRAWN in favour of whichever encoding the checker shows equal for every record:
        try FIRST "absent = the engine seeds it" (no table at all: the 108k unorganized
        records that today state band fields from the generated _explicit files drop them);
        the records the checker then reports as different are exactly the ones carrying real
        data: they need homes (tell main how many beyond those the organize mapping already
        files) or keep their stated lines. Client bytes must stay identical; server bytes may
        change wherever the checker says the effective values did not.
    3c. `cachepack organize`: loads a world as the build does and writes each record's merged
        lines to its home per the mapping (rules.tsv, final_npc.tsv, answers + overrides +
        overrides2, area_spellings.tsv applied in one place, folders/folders2), keeping
        comments and merged key order; _unpack/all.<type> regenerated by `cachepack unpack
        --organized` and byte-identical to what organize left; generators' output folded and
        the one-shot generators retired; duplicate keys gone (dedup list kept); packsources
        rewritten to the homes; the 13 PARKED records (18 client keys our server overrides:
        CoX wall tops and Olm's head, nex_icicle_1, pmoon_trap_activated, two trees,
        tbwt_tamayu_multinpc_house, inferno_tzkalzuk_placeholder) stay exactly as they
        encode today by the smallest clearly marked means: the owner is deciding between a
        server-only spelling of a key and dropping the overrides.
    Acceptance of step 3: clients byte-identical; servers pass the semantic checker with zero
    differences; every byte difference in the servers listed by group with its cause; the
    build service's tests and verifier green.
  Then step 4 (rank merge, except(), cp_merge_rank_for deleted; the fail rules, each with a
  test that fires it) and step 5 (per-world <type>.pack id tables and <type>.order beside
  them: move cp_order_path and cp_config_member_index, the two seams the unpack writes
  through; world overrides by "organize then name own file"; the 23 table names with no
  record deleted), docs rewritten, tools/cache_upgrade.py and content_assets.py on the new
  unpack.
- If a sub-step turns out larger than what you have left, stop at the last green point and
  hand back with NOTES.md current; never leave a half-applied organize in a branch.
- Standing: nothing pushed by you; no model names; no helper agents; never `git commit -a`
  in the worktree (it stages the content pointer); run WSL scripts with `bash -lc` (node);
  Windows git cannot fetch from the --shared WSL clone: push from WSL to a temporary ref in
  the module store and tell main; if a commit is refused by the permission check, stop and
  tell main; never `wsl --shutdown`.

## ADDENDUM 30 (package ov: the implementation must work with Jagex's values). Read 28-29 first.
- OWNER RULES (2026-12-14), verbatim: "The client and server should never disagree. The server
  may have additional fields." / "18 keys? Are they from the official deob? If not, then our
  implementation is wrong. Our implementation should work without inventing keys." / "There
  should be no absent fields." / "Our policy is to explicitly state".
- THE 18: on 13 records of osrs243 our server files state a VALUE for a client-format key that
  Jagex's cache does not state or states differently (the key names are Jagex's own; the
  values are ours). They were added because our implementation misbehaved with Jagex's values.
  By the owner's rule the implementation is what is wrong:
    * CoX: loc blockwalk=0 on raids_wall_top_corner_inner, _corner_outer, _edge, _filled,
      _plane (cache states 1), blockrange=0 on those five and on raids_olmic_head, _head2
      (cache unstated). File comment (cox.loc, minigame_cox): the Olm chamber's landing and
      rim use raids_wall_top_* as walkable floor (shape 22); with the cache's blockwalk the tile
      the barrier drops you on is blocked and walk_to never takes a first step; "Real OSRS
      walks that platform"; blockrange because cachepack's blockwalk=0 (opcode 17) also clears
      projectiles; olmic_head: the cache's blockrange blocks line of sight into the mouth.
    * nex_icicle_1 op1=Attack (godwars.loc): the cache gives the op only to nex_icicle_2 while
      the encounter places nex_icicle_1 on the four cardinal tiles.
    * pmoon_trap_activated op1=Check (moss_lizard.loc): the cache loc has no action.
    * max_evergreen, misc_dummy_teaktree op3=hidden (trees.loc, skill_woodcutting): no comment.
    * tbwt_tamayu_multinpc_house multinpc7=tbwt_tamayu_final (tbwt_npcs.npc; cache:
      tbwt_tamayu): the cache's slot points at a form with no Trade op.
    * inferno_tzkalzuk_placeholder turnspeed=0 (inferno.npc): Zuk must not turn.
- YOUR JOB (ov): for each of the seven behaviours, find out what the OFFICIAL game does with
  Jagex's values and make OUR implementation do the same, so all 18 lines can be deleted with
  no behaviour lost. Evidence, in this order: the official client deob on this machine,
  READ ONLY: C:\Users\mrobe\Documents\git_repos\Deob (src, src_osrs239 and dated trees: how
  the client builds collision from a loc's shape, blockwalk/blockrange/active flags, how a
  floor decoration (shape 22) blocks, how multiloc/multinpc slots resolve, how ops are shown,
  how an npc turns); RuneLite (C:\Users\mrobe\Documents\git_repos\Runelite, read only);
  RSProx recordings of the real game (use the rsprox skill: what the server sends in these
  encounters: loc adds/changes, varbits that switch multiloc/multinpc forms, npc facing);
  LostCity's engine where it applies. Then our code: the client's collision build
  (src world/map/collision_map.c, engine/world_builder/world_collision.u.c), the server's
  collision and pathing, loc/npc multi resolution, npc turning (engine/
  torirs_npctype_from_rscache.c and the server side), and the scripts of those features
  under OSRS-Content server/scripts/osrs243.
- DELIVER per behaviour: what the official game does (file:line in the deob, or the
  recording); why ours needed the override; the fix in OUR implementation (engine or script;
  never a new key, never a different value for a client key; a server-only field only if the
  official server plainly has such a notion and you say why); a test that fails with Jagex's
  value before the fix and passes after; and the exact content lines to delete. If the
  official behaviour cannot be established from the evidence, say so and what recording would
  settle it; do not guess a fix.
- OWNERSHIP: engine and server code for collision, pathing, multi resolution, ops and turning;
  the scripts of those seven features. NOT yours (package pk2 is restructuring them now):
  the packers, the compiler, cachepack, the content's config record files and pack lists.
  So do NOT commit changes to config record files (*.loc, *.npc, ...): test with the 18
  lines removed in a private content worktree, and hand main the list of lines to delete;
  pk2 removes them when it organizes the records (the six "parked" entries of
  pack/osrs243/server_client_keys.txt then go too). Script files (.rs2) you may change on a
  content branch claude/maped-redesign-ov from pk2's content head 976c288de3.
- Worktree occ-maped-ov, branch claude/maped-redesign-ov from integration c620d6beda; WSL
  ~/mi-ov; scratch ...\impl\wp_ov\; ports 50200-50299; objdir stems bov / build_miov. The
  behaviour checker (make -C src servcache-semantic; tools/servcache_semantic_check.py) is on
  pk2's branch claude/maped-redesign-pk2: merge it if you need it.
- Standing rules: nothing pushed by you; no model names; no helper agents; never `git commit
  -a` in the worktree; WSL scripts via `bash -lc`; if a commit is refused, stop and tell main;
  never `wsl --shutdown`; stop only processes you started, by pid; tests green (check-maped
  on WSL; Windows before hand-back; the live e2e targets that touch pathing).

## ADDENDUM 31 (package pk3: THE ORGANIZE COMMAND, code only; step 3c part 1). Read 28-30 first.
- STATE: integration claude/maped-redesign has pk2 merged (646e97b03a + the content pointer
  b1ef900981; content 976c288de3 on content branch claude/maped-redesign-pk2 = the integration
  content worktree's commit): the behaviour checker (make -C src servcache-semantic;
  tools/servcache_semantic_check.py), the pure client of a labelled revision built from whole
  records as the cache stated them (full .order rows for loc/npc/obj with 249[param ids]), the
  dump in the explicit form (every client key incl. `key=default`; server fields from
  pack/<rev>/<type>.serverfields; the five osrs243 tables are in ...\impl\wp_pk2\tables\, not
  yet in content), the six parked contradictions in pack/osrs243/server_client_keys.txt.
- OWNER POLICY (2026-12-14), verbatim: "There should be no absent fields." / "Our policy is to
  explicitly state" / "The client and server should never disagree. The server may have
  additional fields." / "Our implementation should work without inventing keys."
- READ: ...\impl\wp_pk2\NOTES.md (the full 3c design, counts, scripts, traps), ...\impl\wp_pk\
  NOTES.md, ...\impl\wp_pl\PLAN2.md, ADDENDA 28-30, docs/UNPACK.md.
- Step 3c has outlasted two packages, so it is SPLIT. You are pk3 = PART 1: build and prove
  the machinery, and DO NOT apply it to the real content branch. Part 2 (a later package)
  applies it and runs the identity builds.
- pk3 owns: 3rd/rscache/tools/cachepack/* (a new `organize` command and what it needs),
  tools/organize_records.py's apply side or a new tools/organize_apply.py (the mapping
  resolver), tools/revconfig_lists.py, tests. Worktree occ-maped-pk3, branch
  claude/maped-redesign-pk3 from integration; content worktree on a branch of your own from
  976c288de3 for experiments only (never merged); WSL: take over ~/mi-pk (the base pairs for
  the checker are in ~/mi-pk/build/pk2keep); scratch ...\impl\wp_pk3\; ports 50300-50399;
  objdir stems bpk3 / build_mipk3.
- DELIVER, each with tests in the fast tier (your own section of tools/check_maped.expect):
    1. THE MAPPING RESOLVER: one tool that reads the whole mapping (rules.tsv; answers/
       0000-0471.tsv; reconcile/overrides.tsv, overrides2.tsv, overrides3.tsv, each over its
       own rounds; folders*.tsv; area_spellings.tsv applied last, in one place; the fallback
       homes of ...\impl\wp_pk2\fallback_homes.tsv and its script) and writes ONE resolved
       table: type, id, name, home file path from the content root (or `_unpack`), and which
       source decided it. Checks: every unorganized record of the revision appears exactly
       once; no home file path collides across types wrongly; every folder is declared; a
       record the tree already has in a feature file keeps it unless an override moves it.
       Commit the resolved table beside the mapping (tools/organize_data/resolved.tsv) and
       print its summary (records per top folder, `_unpack`, by source).
    2. `cachepack organize <world>`: loads the world exactly as the build does (the merged
       record: every listed file's lines for it, in merged order) and writes each record's
       WHOLE block (every client key incl. `key=default`, every server field) to its home per
       the resolved table; keeps a record's comments (the comment lines attached to its block
       or to its keys in any source file, each kept once, in a stable order, and say how you
       attach them); writes new files with a one-line header saying what the file holds;
       rewrites pack/<world>/<type>.packsources to the homes plus `_unpack/all.<type>`;
       deletes source files it has emptied and reports files it left with unowned lines
       (never silently drops a line: every non-blank source line is either written to a home,
       or reported with file:line and why). It must be IDEMPOTENT (a second run changes
       nothing) and RE-RUNNABLE when the mapping grows (records move from `_unpack` to homes).
       Dry-run mode writes to a scratch output tree and a report, and touches nothing else.
    3. PROOF on fixtures and on a DRY RUN of the real worlds: (a) a small fixture world
       (a few records per type: export + server files + generated file + a world override +
       comments + a duplicate key) organized, rebuilt, client byte-identical, checker zero;
       (b) dry run for osrs243, torirs, torirs_extras, osrs1 into scratch: the report (records
       moved per type, files written, lines unowned, comments kept), then build each world
       FROM THE DRY-RUN TREE in WSL scratch and compare with the kept base pairs: client
       byte-identical, checker zero. That is the whole proof of 3c without touching the
       content branch; part 2 then only has to run it for real, regenerate `_unpack` with
       `cachepack unpack --organized`, and commit.
    4. What the dry run shows about the open owner question (the 4,222 records with absent
       server fields, 661 npcs among them: the engine gives an npc with no band no def of its
       own): implement BOTH policies behind one switch so part 2 can apply whichever the owner
       chooses: `--missed=standard` (they get the table's standard values like every other
       record; the checker will list the differences: give the list and its size) and
       `--missed=keep` (they keep exactly today's lines, absent fields and all, reported as
       exceptions to the no-absent-fields rule). Default: refuse to run without the switch.
    5. The build's checksum check for a labelled revision (pk2's notes: client.crcs written
       by the unpack; the build stops naming the group) and the `unpack --organized` value
       check (a home block's client key that differs from the cache is an error naming
       file:line), with tests.
- NOT yours: applying organize to the content branch; steps 4 and 5; the engine (package ov is
  fixing the seven behaviours behind the 18 override lines and will hand main the lines to
  delete; your organize must simply carry whatever lines the source has, including those).
- If something is larger than what you have left, stop at the last green point and hand back
  with NOTES.md current. Standing rules as in ADDENDUM 29.

## ADDENDUM 32 (package ew: the editor and the lists; the live e2e is red). Read 28-31 first.
- STATE: integration claude/maped-redesign is at b1ef900981 (content 976c288de3). The fast
  tables are green on both platforms, but the SLOW live end-to-end test is not:
  `maped-live-e2e` fails 31 of 130 checks, and has since the `.packsources` steps were merged
  (main ran only the fast tables after those merges). Package ov diagnosed it from its logs
  (~/mi-ov/src/build_miov_opt/tmp/live_torirs/*.log in WSL; read them, do not write there):
  three independent causes:
    A. (check 36, "the same Check after an undo is clean": 82 errors like "'quest:displayname'
       is not a command, constant, symbol or script"): the world CHECK compiles with
       `--content-root <stage>/world_<name>` and `--component-root <tree>`
       (src/editor/builder/builder_ssc.c, Builder_SscRun's world branch, ~line 776;
       flags in src/maped/records.mk MAPED_CHECK_WORLD_ARGS) while the real build passes
       `--content-root <content>` (torirspack_submit.c ~2784). Since the per-type packsources
       name the dbtable files from the content root, under the stage root they are missing and
       no dbtable column resolves.
    B. (about 26 of the 31, from "RUN (copy) finishes every step" on): the e2e's Make copy
       (npc thistle_elder -> thistle_elder_e2e) writes configs/torirs/thistle_elder_e2e.npc
       and server/scripts/torirs/edited/thistle_elder_e2e/configs/thistle_elder_e2e.npc and
       adds the name to configs/torirs/npc.names, but adds NO line to pack/torirs/
       npc.packsources; every later build stops ("pack_revconfig_init: design gap:
       --world-client: npc.names names record(s) no file of the world states:
       thistle_elder_e2e" -> "maped-world-pair: pack/torirs did not regenerate"); the session
       stays on generation 11 and everything after fails. The local host writes the list line
       for a file it makes (editor_host_local.c list_note_file / Editor_HostListFor); the
       editor SERVER's copy path (torirs_maped.c ~2610-2690: planned copy, written at the save)
       reaches the files without it.
    C. two lone checks: "RUN (spawn) follows the previous generation and packs nothing anew"
       ("torirspack: the session not reused (every index is packed): pack/torirs/
       spawn.packsources: size changed": a list that changes makes the incremental layout
       repack everything; a changed list must invalidate only what its changed lines name);
       and "the recoloured floor was taken live: no restart, the players owed a REBUILD"
       after RUN (loc) reloaded the square (cause not traced).
- YOUR JOB (ew): make the editor and its server correct under "every pack names its sources",
  so the slow tier is green again:
    1. Fix A, B and C. For B do not patch one path: find EVERY place the editor or the editor
       server creates, copies, moves, renames or deletes a content file that a pack is built
       from (record files of every type, scripts, constants, dbtables, spawn files, a square's
       first copy, New / New from / Import / Make copy / Copy to new / revert / discard /
       delete) and make each update the right `.packsources` in the SAME save or operation, in
       sorted place, through ONE helper on each side (the local host's and the server's must
       be the same code); a removal takes the line out; a world never edits a revision's
       list. List the paths you found and what each did before.
    2. A CHECK that keeps it true: the world Check and the Changes panel report a content
       file under the world's folders that no list names ("in no revconfig") and a list line
       whose file is gone, before a build trips over it; and an e2e step that makes one of
       each kind of file through the editor and builds.
    3. The slow tier green on your final head, run one target at a time: maped-live-e2e,
       -extras, -revision, -play, -accounts, maped-session-play, servcache-reload, the devstore
       serve tests; both fast tables; tools/agent/test_verb_waits.py (its check_copy still
       asserts the old arrow line: fix the assertion to "the copy's line replaced the
       official line after the save").
    4. NOT yet (the organized layout is proven by dry run but not applied): the editor reading
       records from home files instead of configs/<rev>/all.* (editor_vars, accounts, catalog,
       links), the compiler's varbit bases, check-content-staleness. Write down, in
       ...\impl\wp_ew\AFTER_ORGANIZE.md, every reader of configs/<rev>/all.* or of a generated
       file that will break when the export goes (file:function, what it needs instead), so
       the apply package can fix them with the content move.
- OWNERSHIP: src/editor/**, src/torirsmaped/**, src/torirspack/torirspack_submit.c and
  torirspack_main.c (the reuse/stamp rule for a changed list), src/maped/*.mk, tools/agent/*,
  the e2e scripts, tools/check_world_files.py. NOT yours: 3rd/rscache/tools/cachepack/* and
  tools/organize_* (package pk3 is finishing there: if C needs cp_prevbuild.c, tell main the
  function and wait), the engine's collision/pathing and the scripts package ov touched.
- Worktree occ-maped-ew, branch claude/maped-redesign-ew from integration b1ef900981; content
  branch claude/maped-redesign-ew from 976c288de3 only if a test fixture needs it; WSL ~/mi-ew;
  scratch ...\impl\wp_ew\; ports 50400-50499; objdir stems bew / build_miew.
- Standing rules as in ADDENDUM 29 (nothing pushed by you; no model names; no helper agents;
  never `git commit -a`; WSL via `bash -lc`; a refused commit: stop and tell main; agent-driven
  editors only, never a real IDE; never `wsl --shutdown`).

## ADDENDUM 33 (package pk4: what the apply still needs on the packer side). Read 28-32 first.
- STATE: integration claude/maped-redesign is at 45d7a613d7 (pk3 merged; content 976c288de3):
  tools/organize_apply.py `resolve` + tools/organize_data/resolved.tsv (207,422 osrs243
  records: 153,259 to homes, 54,163 in `_unpack`); `cachepack organize <revconfig> --resolved F
  --missed=standard|keep [--dry-run D] [--report D] [--scripts-dir D]`; the packer's rule for
  organized types; pack/<rev>/client.crcs and the build's check; `unpack --organized`'s value
  check; docs/ORGANIZE.md. Proven by DRY RUNS only (all four worlds: clients byte-identical,
  the behaviour checker zero under --missed=keep, idempotent). NOTHING is applied to content.
  READ ...\impl\wp_pk3\NOTES.md (incl. the design of `--missed=effective`), docs/ORGANIZE.md.
- Running beside you: ew (the editor and its server under the lists; owns src/editor/**,
  src/torirsmaped/**, src/torirspack/torirspack_submit.c and torirspack_main.c, the e2e) and
  ov's last step (deleting the 18 override lines in content and merging its engine fixes:
  its list is ...\impl\wp_ov\RECORD_LINES_TO_DELETE.md). Do not touch their files.
- pk4 owns: 3rd/rscache/tools/cachepack/*, src/serverscript/ssc_*.c and ssc_service.*,
  tools/organize_apply.py, the content-staleness checks and generators under tools/ that read
  the export, docs/ORGANIZE.md. Worktree occ-maped-pk4, branch claude/maped-redesign-pk4 from
  integration; experiments' content only in dry-run trees; WSL: take over ~/mi-pk (fetch and
  check out your branch cleanly first); scratch ...\impl\wp_pk4\; ports 50500-50599; objdir
  stems bpk4 / build_mipk4.
- DELIVER (still WITHOUT applying to the content branch; proof by dry runs as pk3 did):
    1. `--missed=effective` (the policy main intends to apply): a record the one-off generator
       missed (4,442 in the keep run: loc 1,799, obj 1,330, npc 777, varp 493, inv 43) gets a
       block stating, for every server field, the value the engine EFFECTIVELY has for it
       today (from the checker's dump of the base build: cache-seeded params and requirements,
       the engine's fallbacks), in the register's existing value words. Where today's raw
       value has no value word (npc facing -1, healthbar -2, defaultmode unstated, anims -1),
       establish from the engine's code (file:function) whether a stateable value BEHAVES the
       same and use it when it does; where none does, list the field as a real difference.
       Expected and accepted: an npc that gains a def of its own now has its cache bonuses and
       attack rate seeded like every other npc: list those npcs and fields. Why not
       `standard`: it loses cache-derived data (hallowfell's levelrequire,75 -> empty; 1,330
       obj params, 728 npc params; ...\impl\wp_pk3\standard_differences.tsv). Proof: all four
       clients byte-identical; the checker's differences are exactly your list; loc, varp and
       inv zero; say for each compared field whether the checker compares raw or behaviour.
    2. THE COMPILER'S VARBIT BASES: sscompile reads them only from configs/<rev>/all.varbit
       (pk3's proof trees rebuilt that file as a marked aid). It must read varbits from the
       files varbit.packsources names (homes + `_unpack`), with the resident service keeping
       them correct across builds; the aid goes.
    3. `check-content-staleness` and the generator tools that read the export or the
       generated files (corpbane, spellbooks, godwars manifest, settings vars, the npc anim /
       combat-stat generators, gen_explicit_server_fields.py...): each either reads the
       listed files, becomes an in-place updater of a declared key list in home blocks (the
       owner's Q4: one-shot generators retired, data-driven ones updaters), or is deleted
       with its reason. List each tool and what you did.
    4. A full DRY-RUN proof with 1-3 in place and ov's 18 lines deleted (apply ov's list to
       your dry-run input): the world builds from the dry-run tree with NO export file, NO
       generated file and NO aid present; clients byte-identical; checker = your list.
    5. docs/ORGANIZE.md "part 2" rewritten as an exact runbook for the real apply (commands in
       order, what to commit when, the checks after each), including what the editor needs
       first (ew writes ...\impl\wp_ew\AFTER_ORGANIZE.md).
- Standing rules as in ADDENDUM 29; stop at the last green point if short of budget.

## ADDENDUM 34 (package er: the editor finds records through the lists). Read 28-33 first.
- STATE: integration claude/maped-redesign is at 7906724ef6 (ew merged; content 9f87b8d9d1):
  the editor keeps every `.packsources` right on every write path; the world Check and the
  Changes panel report "listed, gone" / "in no revconfig"; maped-live-e2e 146/146. NOT yet on
  integration: package pk4 (branch claude/maped-redesign-pk4 at 76295ce0fa: `--missed=
  effective`, the compiler reading varbits from varbit.packsources, the generators off the
  export, the apply runbook in docs/ORGANIZE.md): it merges with the apply because it needs one
  content line. The records are NOT organized yet: organize is proven by dry runs only; an
  organized dry-run tree of all four worlds exists in WSL at ~/mi-pk/build/pk4tree/e2 (READ
  ONLY for you; ...\impl\wp_pk4\NOTES.md says how it was made: `bash step5.sh <label>`).
- THE PROBLEM: when organize is applied, configs/<rev>/all.<type> (the export) and the
  generated record files go; a record lives in its HOME file (any file its type's
  `.packsources` names) or in server/scripts/<rev>/_unpack/all.<type>. Many editor and editor-
  server readers still assume the export's fixed path: ...\impl\wp_ew\AFTER_ORGANIZE.md lists
  each (file:function, what it reads, what it needs instead). If the apply ran today, the
  Catalog, record documents, Copy to new, the Variables index, the Accounts panel's quests and
  inventories and the links would break.
- YOUR JOB (er): make every reader in AFTER_ORGANIZE.md's EDITOR table (and the two fixture
  copies in src/maped/*.mk) answer "where is record <type>:<name>" and "which files hold
  records of <type>" from the OPEN REVCONFIG'S LISTS (the files `<type>.packsources` names,
  indexed by `[name]` header: the catalog already builds such an index; use ONE lookup on
  each side, shared by documents, panels, accounts, vars and links), never from a fixed path.
  The same code must work on BOTH layouts, because it only follows the lists:
    * today's layout (lists name the export + server-section files + world files): everything
      behaves as now; maped-live-e2e stays 146/146;
    * the organized layout (lists name home files + `_unpack/all.<type>`): the same editor
      opens, edits, copies and saves records in their homes; a record still in `_unpack` is
      edited by "organize then edit": the save moves its whole block (every field stated) to a
      home file the user picks or the default the mapping rule gives (general/configs/
      <family>.<type>, npc/configs/<family>.npc), adds the list line, and leaves `_unpack` to
      be regenerated; a world changes a revision's record by naming its own copy of the home
      file (never by editing the revision's file).
  Rules that come with it: layer labels and ranks in editor_cfg / the catalog / links stop
  assuming `all.<type>` is layer 0 and `.generated.` is rank 2 (after organize a record has
  ONE block; before it, the layers are simply the files the lists name, in merge order);
  messages and tooltips stop naming configs/<rev>/all.*.
- OUT OF SCOPE (step 5, do not touch): `.compack` id tables and `.order` files and their
  readers (editor_alloc, palette_new_record, world_record_pin_append, the `compack:` keys):
  they keep working because those files survive the apply; list them unchanged in your notes.
  Also out: the compiler, cachepack, torirspack, the generators (pk4 did those).
- PROOF: (1) today's layout: both fast tables, maped-live-e2e 146/146, test-verb-waits, the
  Catalog/record/accounts/vars/links unit tests; (2) the organized layout: an editor session
  opened on a copy of the dry-run tree (make your own copy in ~/mi-er; build it with pk4's
  branch merged into a scratch worktree of your code, since integration's compiler cannot
  build that tree yet): the Catalog lists and opens an npc, a loc, an obj, a varp and an inv
  from homes and from `_unpack`; a field edit on a home record saves in place and Submits
  live; a record in `_unpack` is organized by the save; Copy to new works; the Variables
  index and the Accounts panel load; links resolve; no file named configs/<rev>/all.* is
  opened (trace file opens or assert in a test build). Screenshots of the Catalog and a
  record document on the organized tree into ...\impl\wp_er\.
- OWNERSHIP: src/editor/**, src/torirsmaped/** (not torirs_maped_build/submit/live/session*
  unless a reader in the table is there), src/maped/*.mk fixture rows, tools/agent/*, the e2e
  scripts. Worktree occ-maped-er, branch claude/maped-redesign-er from integration; WSL
  ~/mi-er; scratch ...\impl\wp_er\; ports 50600-50699; objdir stems ber / build_mier.
- Standing rules as in ADDENDUM 29, and: end every commit message with exactly
  `Co-Authored-By: Claude <noreply@anthropic.com>` or no trailer (a trailer naming a model is
  refused by the permission check here); never rewrite commits main may have pushed.

## ADDENDUM 35 (package pk5: THE APPLY: the records are organized for real). Read 28-34 first.
- STATE: integration claude/maped-redesign is at 9a0993e4b0 (er merged; content 9f87b8d9d1):
  every pack names its sources; the editor keeps the lists right and finds records through
  them on both layouts; the 18 server overrides are gone; maped-live-e2e 146/146. NOT on
  integration: package pk4 (branch claude/maped-redesign-pk4 at 76295ce0fa): `cachepack
  organize --missed=effective`, the compiler reading varbits from varbit.packsources, the
  generators off the export, the incremental check's list helpers, and THE RUNBOOK:
  docs/ORGANIZE.md, "Applying it to the content (part 2)". pk4 could not merge alone: its
  compiler change needs one content line (runbook step 2).
- OWNER POLICY, verbatim: "all.npc is an unpack thing just to list npcs from the packed cache
  received from jagex"; "NPCs etc. should be organized by area/feature"; each pack has a
  `.packsources` naming every file; "_unpack is just the raw dump"; "Yes follow lost city
  when able."; "There should be no absent fields." / "Our policy is to explicitly state"; "The
  client and server should never disagree. The server may have additional fields."; "Our
  implementation should work without inventing keys."
- YOU ARE pk5: you own everything the apply touches: 3rd/rscache/tools/cachepack/*,
  src/torirspack/*, src/serverscript/ssc_*, tools/**, src/maped/*.mk world-build and seed
  recipes, docs, and the CONTENT. Worktree occ-maped-pk5, branch claude/maped-redesign-pk5
  from integration 9a0993e4b0, then MERGE claude/maped-redesign-pk4; content branch
  claude/maped-redesign-pk5 from 9f87b8d9d1 in your own content worktree; WSL: take over
  ~/mi-pk (pk4's proof scripts and trees: ...\impl\wp_pk4\NOTES.md "For the apply package":
  step5.sh, mk_input.sh, base.sh, explain.py, the expected tables diff_e2_<world>.tsv);
  package er's organized copy and its notes on three gaps: ~/mi-er/build/orgtree, orgwt,
  ...\impl\wp_er\NOTES.md "Gaps found" (read only); scratch ...\impl\wp_pk5\; ports
  50700-50799; objdir stems bpk5 / build_mipk5.
- PART A (before any content is organized; proven on a dry-run tree; an interim to main):
    A1. er's gap 1: a REVISION session's own first build on the organized tree fails:
        maped-live-seed/-packs still runs sscompile in --src mode (reads configs/<rev>/
        all.varbit: "29 symbol-table problem(s)") and cachepack's legacy server pack
        ("states `condop` twice ... gnome.loc"). The `--src` compiler mode and the legacy
        `cachepack pack --src` server pack are the two folder-scanning paths still in a
        build path (pk listed them as "scans that remain"): the seed and every recipe go
        through the lists; delete those two modes or confine them to tests that name what
        they scan.
    A2. er's gap 2: a world's own record written WHOLE (client keys and server fields in one
        block) fails ("npc [er_guide_copy] failed to encode"): the packer projects a world's
        record to its client keys for the client cache, exactly as a revision's is; the
        editor keeps writing whole blocks. With it, a world's existing two-file records
        (configs/<world>/x.<type> + server/scripts/<world>/.../x.<type>) can become one block:
        organize the worlds' own records too (PLAN2: torirs 41, torirs_extras 2,488).
    A3. er's gap 3: the torirs world build opens configs/osrs243/all.varc; and any other
        reader the trace shows: after A1-A3 an strace/LD_PRELOAD trace of every world's
        from-nothing build and of a session's seed on the organized tree opens NO
        configs/<rev>/all.<type> record file and no generated record file.
    A4. Small: the Record panel counts a slot key as stated when its list key is (tell main
        the file; it is the editor's: one line, you may make it).
- PART B (the apply, by the runbook, step by step; an interim after each numbered step that
  leaves a commit): the content commit before organize (curses.varp `wholewrite=allow` with
  its reason; the five pack/osrs243/*.serverfields tables from ...\impl\wp_pk2\tables\);
  resolve; the keep dry run and `organize_apply.py effective`; organize osrs243, then osrs1,
  then the worlds, with --missed=effective; `cachepack unpack --organized` for both revisions
  and the dump diff; build all four worlds from nothing; ACCEPTANCE: clients byte-identical
  to the base; the behaviour checker's differences exactly the expected table (explain.py:
  0 UNEXPECTED); the build's own client check green; check-content-staleness green; both fast
  tables; the incremental quick tier; the devstore serve tests; and the SLOW tier on the
  organized content: maped-live-e2e (146), -extras, -revision, -play, -accounts,
  maped-session-play. Commit content and code so that every commit builds (the runbook's
  step 8 says the order); never leave a half-applied organize on a branch: if a step fails
  and you cannot finish, reset the content branch to the last good commit and say so.
- THEN, if budget remains (else hand back; a later package does them): the ~60 audit tools
  that still read the export (convert to home_blocks.records() or delete, listing each);
  docs/PACK_REVCONFIG.md and OSRS-Content/README.md rewritten for the layout as it now is.
  NOT yours: step 4 (deleting the rank merge, except(), the fail rules) and step 5 (per-world
  id tables, .order moves): later packages.
- Report after A, and after each step of B, with the numbers the runbook says to expect
  beside what you got. Standing rules as in ADDENDUM 29, and: end every commit message with
  exactly `Co-Authored-By: Claude <noreply@anthropic.com>` or no trailer; never rewrite
  commits main may have pushed; Windows git cannot fetch the WSL clone: carry content through
  a transfer ref in the module store and tell main the ref.

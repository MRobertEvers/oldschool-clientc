# BUILD COOKBOOK: occ-maped integration worktree (Windows 11 + WSL)

Measured 2026-12-12 on HEAD 1d32c83048 (368e4e1bef + one tools/launcher commit
by another session), content 4ab39796ce. 32 cores. Helpers live beside this
file: `S=C:/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl`.

## 0. Read first: the gotchas that will cost you an hour each

1. **Use a SHORT objdir stem** (`PLATFORM_OBJ_BASE=bmi` -> `src/bmi_opt/`) AND
   **pass `LTO_CACHE_LINK=`** on Windows. With `build_mapedint` the client link
   died `lto_link_quiet.sh: line 22: .../gcc: Argument list too long` (MSYS sh
   expands the `@link_objs.rsp` argument mingw32-make hands it: 835 objects >
   32 KB), and ~22 panel tests that put `$(OBJS)` on the gcc line died
   `process_begin: CreateProcess(...) ... Error 87`. `bmi` fixes Error 87;
   `LTO_CACHE_LINK=` makes make exec gcc directly (harmless "ltrans cache
   without file locking" warning). The default `build_win64_opt` only just fits.
2. **The Windows checkout is CRLF** (`core.autocrlf=true` in
   `C:\Program Files\Git\etc\gitconfig`; every worktree, content included).
   Byte-comparing checks fail: `check-pack-revconfigs` says "16 of its 16
   generated file(s) differ" -> `torirsserver-scripts` (which depends on it via
   `check-content-staleness`) cannot run on this tree. On an LF checkout the
   same targets pass with zero tracked changes. **Build worlds in the WSL LF
   clone (section 4).** Do not flip autocrlf in the shared config without the
   owner: it is the owner's repo config.
3. **These do not compile with MinGW at baseline** (real portability bugs, not
   environment): `torirsserver` (`torirs_server_debug.c:3281` local named
   `near` -- a windef.h macro; `torirs_server_packcheck.c:611` `timespec_get`/
   `TIME_UTC` under msvcrt), `io-server` (`io_server.c:1788 gmtime_r`),
   `cachepack` and so `torirspack` (`cp_order.c:554 getline`,
   `cp_pack.c:209`/`cp_revconfig.c:978 realpath`). Everything that links the
   server or cachepack fails on Windows with them (dap, revconfig, live-reload,
   servcache-reload, spawn-suppress, cp-incremental, maped-live-e2e*).
4. One make target per invocation (each may use -j). Make is 4.4.1 now; the
   old `.effective_flags.tmp` race is fixed in the makefile but one-target
   keeps logs readable.
5. `tools/fetch_cache_osrs243.sh` fails under Git Bash as written (its heredoc
   python gets `/c/...` and `/tmp/...` paths). Workaround in section 3.
6. Editor `quit` replies ok and closes the window, but the process stayed
   alive (3 threads, idle) for 3+ min; stop it by its pid.
7. Editor lanes on this machine are junctions + hard links into
   `OSRS-Content` (Developer Mode off). Never delete `build/lanes/<x>` with a
   tool that follows junctions (PowerShell 5.1 `Remove-Item -Recurse`).
8. `src/makefile` says torirsmaped/torirsmapedctl are POSIX-only: stale, both
   build on win64 (`torirsmaped.exe`, `torirsmapedctl.exe`).

## 1. Toolchain and binaries (Windows)

```powershell
# PowerShell, repo root. First run extracts lib\mingw64-win64-toolchain.zip to toolchains\mingw64 (37 s).
.\make.ps1 -j16 PLATFORM_OBJ_BASE=bmi LTO_CACHE_LINK= <target>
```
```bash
# Git Bash: same thing (toolchain first on PATH, mingw32-make -C src CC=gcc LTO_CACHE_LINK=)
bash $S/wmake.sh -j16 PLATFORM_OBJ_BASE=bmi <target>      # prints "wmake: ... rc=N in Ns"
```

| Binary | Command (append to the line above) | Lands in | Clean time | Status |
|---|---|---|---|---|
| client / editor | `PLATFORM=win64 OPT=1 PLATFORM_TARGET=torirs_bmi.exe all` | `src/torirs_bmi.exe` | 56 s (-j16, LTO) | OK |
| sscompile | `sscompile` | `src/bmi_opt/sscompile.exe` | 8 s | OK |
| js5_server | `js5-server` | `src/<obj>_opt/js5_server.exe` | 11 s | OK |
| torirsmaped | `torirsmaped` / `torirsmapedctl` | `src/<obj>_opt/torirsmaped.exe` | 15 / 13 s | OK |
| torirsserver | `torirsserver` | `src/<obj>_opt/torirsserver.exe` | - | FAIL (gotcha 3) |
| io_server | `IO_SERVER_OBJ_DIR=build_mapedint_io io-server` (default objdir is the SHARED `src/build`) | `src/<dir>/io_server` | - | FAIL gmtime_r |
| torirspack | `torirspack` | `src/<obj>_opt/torirspack.exe` | - | FAIL (cachepack lib) |
| cachepack | `-C ../3rd/rscache/tools cachepack` | `3rd/rscache/tools/cachepack/cachepack.exe` (shared path; objs `3rd/rscache/tools/build`) | - | FAIL getline/realpath |

A relink with nothing changed and a warm LTO cache: ~21 s.

## 2. Unit tests (Windows) -- one target per call

```bash
bash $S/wmake.sh -j16 PLATFORM_OBJ_BASE=bmi test-ss-vm
OBJ=bmi J=16 bash $S/tsuite.sh $S/tests/my.tsv test-ssc test-ss-vm ...   # rc/seconds/log per target
python tools/test_pack_revconfig_init.py        # 23 tests, 2 s
python -m unittest tools.launcher.test_cli tools.launcher.test_profiles   # 23 tests, 6 s
```
`test-editor` is the aggregate of 73 targets (list: `$S/test_editor_members.txt`).
Full table: `$S/tests/win_final.tsv` (Windows), `$S/tests/wsl_results.tsv` (WSL).
Logs: `$S/tests/t_<target>.log`, `$S/tests_bmi/t_<target>.log`.

Baseline (W = Windows bmi, L = WSL LF clone). W: 87 targets, 60 pass, 6 SKIP,
21 fail. L: 83 targets, 67 pass, 16 fail.
Everything not listed passed on both (most 8-30 s on W, 1-15 s on L; the slow
W ones: test-builder 229 s, test-editor-script 220 s, test-catalog 145 s).

| Target | W | L | Cause |
|---|---|---|---|
| test-ssc | FAIL | pass | test shells out (`rm`/`mkdir -p` via cmd.exe: "The syntax of the command is incorrect"), then access violation |
| test-torirsserver-dap | FAIL | FAIL | W: server compile; L: `sscompile: no meta.ini above /tmp/torirs_dap_test_*/src: pass --content-root` |
| test-torirsserver-revconfig | FAIL | pass after servpack | W: server compile; L: undeclared prerequisite `torirsserver-servpack` ("no server pack at .../server/pack") |
| test-chrome-widgets, test-editor-worldmap | FAIL | FAIL | `Assertion failed: src, ui/uitree_debug_overlay_widgets.u.c:186` (dbg_note_truncation) |
| test-edit-world | FAIL | FAIL | EDIT vs STATIC rebuild: scenery unmatched (W 20 of 508 checks, L 398 elements) |
| test-editor-groups | FAIL | FAIL | access violation / segfault |
| test-editor-hotkeys | FAIL | FAIL | access violation / segfault after the "ignored:" lines |
| test-editor-vars | FAIL | FAIL | compile: `editor/editor_vars.c:584: struct RSCache_NameId has no member named 'lane'` |
| test-editor-workbench | FAIL | FAIL | golden hash: "scale 1 registry draws exactly what it drew before 6.0b" + `cannot open pack:underlay.names` |
| test-editor-catalog-finder | FAIL | pass | 27 of 240 checks (CRLF or Windows) |
| test-editor-instance-ops | FAIL | pass | "the picker has no atlas" |
| test-editor-panels-palette | pass | FAIL | segfault on Linux only |
| test-editor-alloc | FAIL | pass | test uses lstat/symlink |
| test-torirsmaped-embed | FAIL | pass | test includes sys/wait.h |
| test-cp-incremental, test-spawn-suppress | FAIL | pass | cachepack / server compile (gotcha 3) |
| test-editor-views-web | pass | FAIL | needs `node` (absent in WSL) |
| test-live-editor | SKIP | FAIL | 3 of 182: web play URL; `launch: torirsserver <port> --rev <rev>`; `js5_server ... --revision 242` |
| test-torirsmaped-daemon | SKIP | FAIL | 4 of 134: selection/tool sync across processes (watch_c1.log, sync_c1.log) |
| test-live-reload | FAIL | see 4 | W: arpa/inet.h; default cache is `cache.osrs241` (absent) |
| maped-live-e2e | FAIL | FAIL | L: 19 min; `LIVE_ATTACH ... torirsmapedctl: no answer in 90 s` then 11 checks FAIL (TEXT_SPLICE, script swap); RUN/REBUILD/config reload pass |
| maped-live-e2e-play | FAIL | FAIL | L: 3 min; RUN (C) restart, second login, stop-with-lane FAIL |
| test-accounts, -views, -live-panel, -maped-script-check | SKIP (prints SKIPPED on Windows) | pass | POSIX harness |
| python test_pack_revconfig_init | 3 F + 1 E | pass | path separators (`pack/osrs243` vs `pack\osrs243`), WinError 1314 symlink privilege |
| python launcher tests | pass | KILLS ITSELF | `RunAgainTest.test_a_process_running_a_file_is_found_by_its_full_path` SIGTERMs its own process group (rc 143) |
| check-pt-switch, check-tree-walks | pass | pass | |

## 3. The 243 cache (done: `cache.osrs243`, dat2 253905880 bytes, 30 s)

```bash
# Git Bash: give the script Windows-form paths, or its python cannot see /c/... and /tmp/...
mkdir -p $S/fetchtmp && TMPDIR=$S/fetchtmp bash tools/fetch_cache_osrs243.sh C:/Users/mrobe/Documents/git_repos/occ-maped
```
WSL clone has its own copy: `~/mapedint-lf/cache.osrs243`.

## 4. The torirs world pair (WSL, LF clone)

The clone (no Windows repo is written; objects shared read-only):
```bash
# made once, 219 s; re-point it at a new commit with git -C ~/mapedint-lf fetch/checkout
W=/mnt/c/Users/mrobe/Documents/git_repos/oldschool-clientc
git -c core.autocrlf=false clone -q --shared --no-checkout $W ~/mapedint-lf && git -C ~/mapedint-lf checkout <commit>
git -c core.autocrlf=false clone -q --shared --no-checkout $W/.git/modules/OSRS-Content ~/mapedint-lf/OSRS-Content \
  && git -C ~/mapedint-lf/OSRS-Content checkout <content commit>
cp -r /mnt/c/Users/mrobe/Documents/git_repos/occ-maped/cache.osrs243 ~/mapedint-lf/
```
To test YOUR change there: commit it in your worktree (shared object store), then
`git -C ~/mapedint-lf fetch $W <branch> && git -C ~/mapedint-lf checkout FETCH_HEAD`.

Build (from Windows: `MSYS_NO_PATHCONV=1 wsl.exe -e bash /mnt/c/.../world_wsl.sh`):
```bash
cd ~/mapedint-lf; O=PLATFORM_OBJ_BASE=build_mapedint_wsl
make -C src -j16 $O sscompile                     #   4 s
make -C src -j16 $O torirspack                    #  31 s
make -C src -j16 $O torirsserver                  #  25 s  -> src/build_mapedint_wsl_opt/torirsserver
make -C src -j16 $O check-pack-revconfigs         #  10 s  pass (fails on the CRLF tree)
make -C src -j16 $O torirsserver-scripts-torirs   #   8 s  -> OSRS-Content/osrs-content/server/scripts/build_torirs (ignored)
make -C src -j16 $O pack-revconfig-torirs         #   3 s  rewrites pack/torirs: 0 tracked changes
make -C src -j16 $O torirsserver-servcache-torirs # 143 s  -> build/servcache/torirs/{client,server,pack.state}
make -C src -j16 $O torirsserver-servpack         #  21 s  needed by test-torirsserver-revconfig
```
Follow-ups (L): after servpack `test-torirsserver-revconfig` passes ("all checks
passed"). `test-live-reload LIVE_SERVER_CACHE_DIR=$PWD/cache.osrs243`: 110 of
111, FAIL "gated: an admin player account". `test-torirsserver-servcache-reload
SERVCACHE_RELOAD_ARGS="/tmp/mi_tree /tmp/mi_tree/pack/osrs243/pack_revconfig_osrs243.ini /tmp/mi_reload"`
(after `cp -a OSRS-Content/osrs-content /tmp/mi_tree`, 44 s): PASS, "49 checks,
0 failed (1170 s)" -- 20 minutes. Note: WSL has the owner's docker world on
ports 43594 and 8088; pick other ports.
`git status --short` of both repos: empty before and after every step.
On Windows `torirspack` refuses an existing target, so a rebuild would need
`build/servcache/torirs` removed first (makefile comment; untested here).
(On the CRLF tree through /mnt/c, `torirsserver-scripts-torirs` took 373 s;
don't.)

## 5. Start / stop the server on the pair (WSL)

```bash
cd ~/mapedint-lf
TORIRSSERVER_CONTENT=$PWD/OSRS-Content/osrs-content \
TORIRSSERVER_CACHE=$PWD/build/servcache/torirs/client \
TORIRSSERVER_SERVER_CACHE=$PWD/build/servcache/torirs/server \
TORIRSSERVER_SERVER_REVCONFIG=$PWD/OSRS-Content/osrs-content/pack/torirs/server_revconfig_torirs.ini \
TORIRSSERVER_SAVES=/tmp/mapedint_saves \
  ./src/build_mapedint_wsl_opt/torirsserver 43695 > /tmp/srv.log 2>&1 &  pid=$!
# 2-3 s: "torirsserver: listening on 127.0.0.1:43695, wire osrs243 (home 3222,3218 ...)"
kill $pid
```
Without `TORIRSSERVER_SERVER_REVCONFIG` it still boots but says `wire osrs239`
(the default): wrong for this world. Scripted: `$S/boot_wsl.sh [port]`.

## 6. The map editor through the agent API (Windows)

Manifest names in docs/AGENT_API.md are stale (`manifest_osrs242_mapeditor.ini`).
The torirs editor is `manifests/manifest_torirs_mapeditor.ini` (lane=torirs);
osrs243's is `manifest_osrs243_mapeditor.ini`. A private copy already exists:
`build/manifests/manifest_torirs_mapeditor_bringup.ini` (paths `../../`, `lane=bringup`).
Make your own the same way:
```bash
sed -E 's#^(dir|content_dir|client_revconfig)=\.\./#\1=../../#; s#^repo_root=\.\.$#repo_root=../..#; s#^lane=torirs$#lane=<you>#' \
  manifests/manifest_torirs_mapeditor.ini > build/manifests/manifest_torirs_mapeditor_<you>.ini
```
Run (Git Bash, repo root):
```bash
SC=$S/editor_<you>; mkdir -p $SC        # forward slashes
export TORIRS_EDITOR_LAYOUT=$SC/editor_layout.ini TORIRS_EDITOR_HOTKEYS=$SC/editor_hotkeys.ini \
  TORIRS_EDITOR_PREFS=$SC/editor_prefs.ini TORIRS_EDITOR_RECENT=$SC/editor_recent.ini TORIRS_PREFS=$SC/preferences.ini
A="python tools/agent/torirs_agent.py --port-file $SC/agent.port"
python tools/agent/torirs_agent.py start build/manifests/manifest_torirs_mapeditor_<you>.ini \
  --window 1600x900 --exe src/torirs_bmi.exe --port-file $SC/agent.port   # ready in 6 s; prints hello + pid
$A editor            # lane "bringup", tool Select, square 50,50, writable, lane_ports game 43620 js5 43621 io 43622
$A shot $SC/shot.png
$A log               # Output console; count "cut to 63" lines
$A quit              # then confirm the pid is gone; if not: Stop-Process -Id <pid>
```
Client output: `$SC/agent.port.log`. Saves land in `build/lanes/<you>/`.
Baseline console already has one truncation line:
`chrome: Accounts tooltip cut to 63 of 65 bytes (widget 808): "Any inv of configs/osrs243/all.inv by n..."`.
Also at baseline: "plugin chrome: the embedded browser could not be created" (WebView2
SDK absent from toolchains/), harmless.

## 7. Live / daemon tests

- On Windows: `test-live-editor`, `test-live-panel`, `test-torirsmaped-daemon`,
  `test-accounts`, `test-editor-views`, `test-maped-script-check` print
  `SKIPPED on Windows: a POSIX test harness (fork, BSD sockets, /bin/sh fakes ...)`
  and return 0. `test-live-reload`, `maped-live-e2e*` fail to compile.
- In WSL (LF clone) all of them run; baseline results in the table above.
  `maped-live-e2e` takes ~19 min (most of it a 90 s no-answer wait per attach);
  `maped-live-e2e-play` ~3 min; `maped-live-e2e-accounts` exists too.
- `test-live-reload` defaults `LIVE_SERVER_CACHE_DIR=cache.osrs241`; pass
  `LIVE_SERVER_CACHE_DIR=$PWD/cache.osrs243` (result in section 4 follow-ups).
- `test-torirsserver-servcache-reload` needs
  `SERVCACHE_RELOAD_ARGS='<COPY of the tree> <copy>/pack/osrs243/pack_revconfig_osrs243.ini <scratch>'`
  (it edits the tree it is given).

## 8. What exists now (reuse it)

Windows worktree: `src/bmi_opt/` + `src/torirs_bmi.exe` (client, torirsmapedctl,
test objects; USE THIS), `src/build_mapedint_opt/` + `src/torirs_mapedint.exe`
(sscompile, js5_server, torirsmaped; long name, avoid for $(OBJS) tests),
`src/bps_opt/` (one test), `src/build_mapedint_io/` (failed io_server),
`src/build_mapedint_wsl_opt/` (Linux ELF objects built over /mnt/c),
`3rd/rscache/tools/build/` (failed cachepack), `toolchains/mingw64/`,
`cache.osrs243/`, `build/manifests/`, `build/lanes/bringup/`.
WSL: `~/mapedint-lf` (LF clone at 1d32c83048 / 4ab39796ce) with
`src/build_mapedint_wsl_opt/` (sscompile, torirspack, torirsserver, js5_server,
torirsmaped, tests) and `build/servcache/torirs/`.

## 9. The whole test table in one command (package Q, branch claude/maped-redesign-q)

```bash
# WSL (LF clone), warm objects: fast 45 s, full 100-138 s
make -C src PLATFORM_OBJ_BASE=build_mi<x> check-maped-fast   # 73 targets, no cache, no world build
make -C src PLATFORM_OBJ_BASE=build_mi<x> check-maped        # 79 targets (+ cache, server pack, daemon, cfg)
make -C src PLATFORM_OBJ_BASE=build_mi<x> check-maped CHECK_MAPED_ARGS='--port-base 45700 --only test-catalog test-builder'
# Windows (Git Bash, toolchain on PATH, short objdir): fast 193 s, full 384-543 s
mingw32-make -C src CC=gcc LTO_CACHE_LINK= PLATFORM_OBJ_BASE=b<x> check-maped
```
- Driver tools/check_maped.py; expectations tools/check_maped.expect (tier + known
  FAIL lines per platform); rows, rc, checks, seconds in src/<obj>/check_maped/results.tsv,
  logs t_<target>.log there. Exit non-zero on anything unexpected. `--print-expect`
  prints the expectation lines a run saw. Give `--port-base` from your port range.
- A cold objdir adds the shared build: ~150 s WSL, ~360 s Windows (incl. servpack).
- Tests started by the driver run with CHECK_MAPED_PREBUILT=1 OBJVERIFY_SKIP=1 (no .d
  reading: a make's parse goes from 8-10 s to 0.9 s on Windows). Use them by hand too
  after a build, for one target: `make ... CHECK_MAPED_PREBUILT=1 OBJVERIFY_SKIP=1 test-x`.
- Cold first runs on Windows: test-editor-script / test-builder stage server/scripts and
  run a full sscompile into src/<obj>/tmp (62k files): 264 s cold, 9 s warm. Keep tmp/.
- `make -C src test-torirsserver-servcache-reload` needs no args in WSL now (private
  rsync'd tree copy); 1023 s (was 1170-1220). SERVCACHE_RELOAD_REBUILD=full = old mode.

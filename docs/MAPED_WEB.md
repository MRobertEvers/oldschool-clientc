# The map editor on the web

The browser holds the editor client (the wasm build), play clients (one tab
each) and the Script panel (CodeMirror 6). **Every server runs on the host**:
the editor server (`torirsmaped`), the game server with the script debugger,
the cache server and the language server, one set per open revconfig
(docs/MAPED_SESSIONS.md). One small service on the host, the **session
service**, starts them and is the only thing the browser talks to.
Design: "The web version" in the map editor architecture redesign.

## Quick start

From the root of a checkout (Linux, macOS, WSL or Windows; Python 3):

```sh
make -C src torirsmaped js5-server torirsserver sscompile torirspack && make -C src web
python3 tools/websession/websession.py
```

It prints one line, and that line is the way in:

    websession: serving /home/me/occ/OSRS-Content/osrs-content for /home/me/occ on http://127.0.0.1:8097/?token=9f2c...

Open the URL (the token becomes a cookie). The front page lists the
revconfigs; **Open** starts a session -- `torirsmaped --revconfig <w>`, which
builds the first pair and boots the game server with its debugger -- and
**Editor** opens the map editor page. Stop the service with Ctrl+C (or
SIGTERM): it stops every session it started and says which joined ones it
left running.

**Security:** whoever has the token can write the content tree, run builds
and run the scripts they write on the game server. The service binds
127.0.0.1; for any other address it needs `--public-host` and should sit
behind HTTPS. Never expose it without its token.

## The editor page

`/s/<world>/index.html?shell=editor` (the URL Open gives). The editor canvas
fills the window under one bar (`src/web/editor_shell.{mjs,css}`):

- the revconfig and its state: building n% (the editor server's RUN
  progress), running with its pair, the last Submit's outcome, restart
  needed, failed;
- **Submit**, **Submit scripts** (REQ_SUBMIT over the bar's own link);
- **Play**: a play tab of this session (below);
- **Debugger**: attached / detached, opens the Script panel's debug pane;
- **Script**: the Script panel, docked right or bottom with a draggable
  splitter, hidden until a script opens; **Pop out** puts it in its own tab
  of the same session (the editor's links follow it there);
- **Session**: Open revconfig (the page swaps to that session; the one left
  is stopped once no page uses it, if this service started it), the Script
  panel's place, All revconfigs, Close session;
- **Developer**: the developer shell (heap line, IO log, client log, the
  plugin rail), off by default.

The renderer-failure notice sits under the bar.

### The boot

Until the first square is drawn a panel over the canvas says what the page is
doing, in plain words, with a bar: downloading the editor, starting it,
connecting to the editor server, loading the client's tables, loading the
configs, loading the map (the client's boot marks, `performance.mark
"torirs:*"`, and the session's own state: a session still building its pair
says so). A boot that cannot go on says why and what to do there: the service
does not answer, the session failed, the editor server does not answer, the
module could not start; no WebGL2 is a note (the editor then draws in
software). The page never asks the device-check question; a session's play tab
shows it without waiting for the answer.

### How fast it starts, and why

Page navigation to the editor's first square (2026-12-13, Chrome on a real
GPU, the service in WSL; "200 ms" is `--test-network-latency-ms 200`: every
HTTP answer and WebSocket chunk 200 ms each way, a normal remote link; the
full table and timelines are in the WP wb report, BOOT.md):

Measured as an interleaved A/B (the build before these changes and this
one, served side by side and booted alternately, so the machine's load --
heavy during these runs -- falls on both alike); medians, ms:

| first square | localhost before | localhost now | 200 ms each way before | 200 ms each way now |
|---|---|---|---|---|
| warm (a second load) | 1378 | 1040 | 5339 | 2837 |
| relaunch (same profile, new browser) | 1311 | 1135 | 5369 | 2959 |
| cold (empty profile) | 4960 | 4624 | 28905 | 7767 |
| play tab, its first load | 8566 | 8281 | 23720 | 12402 |

Three mechanisms carry it:

1. **A cached, compiled module.** The page names every file of its build by a
   version (`name?v=<tag>`: the service writes the build's tags into the page,
   `window.torirsAssetVersion`) and serves those names as immutable, so a
   repeat load takes the scripts, the styles and `torirs.wasm` (gzipped, 3.3
   MB) from the browser's cache with no request, and the browser keeps the
   module's compiled code. The page itself revalidates each load: a new build
   is a new page with new tags, never a mix of old and new files. index.html
   starts the module's streaming compile before anything else.
2. **Kept tables.** The client keeps the resident tables (clientscripts,
   interfaces, fonts) and the built CS2 config store as derived records in the
   browser's database, named by what they were made from (the groups' CRCs;
   the containers and the module's ETag), so a later boot reads two records
   instead of 11,000 groups and a half-second build (`TORIRS_BOOT_KEEP=0`
   turns it off). A Submit that changed one of those groups names another.
3. **One request before the module starts, and one wave after.**
   `/s/<w>/boot-start` answers in one round trip what the boot used to ask
   one after another: the manifest and its RevConfig INIs (with their ETags),
   the ETags of the plugins' files (a stored copy that matches is used without
   asking), whether the editor server answers, and the cache server's master
   index (a warm boot checks its stored reference tables without opening a
   socket). And `/s/<w>/boot-reads` keeps, per manifest, the cache groups and
   files a boot had to fetch until its first scene (the page reports them):
   the next boot that lacks them, in any browser, asks for all of them at once
   while the module starts, instead of the ~50 reads the boot's loaders make
   one after another (each learns what to read from the one before). Only
   over a slow link (the boot request's round trip 60 ms or more: near the
   host each read costs milliseconds and the wave would only compete) and
   only in a browser that has not reached a first scene of that manifest.
   The very first boot of a manifest on a service still makes them one by one
   and teaches the list; the list is kept across restarts of the service.
   The service gzips the build before it accepts a page (and a rebuild
   within seconds), and a JS5 connect that does not open or answer its
   handshake in 2 s is dropped and tried again, logged as `js5: ... did not
   open in 2000 ms`.

## The editor's link

The editor (wasm) and the server speak the maped wire over ONE WebSocket,
`/s/<world>/maped/ws?tagged=1&key=<random>`: bytes arrive in the socket's
handler between frames and nothing is polled. The editor never waits for an
answer inside a C call (a page cannot receive while one runs): the window
dials without waiting for HELLO (Editor_HostOpenMapEdDialBegin), and every
request -- documents, saves, catalog lookups, creates and copies -- is asked
and taken on a later frame. A call that would still wait is refused at once
on the web and says so once per request in the console
(`editor: web-sync-wait: <REQUEST> ... refused`); the browser test asserts
there is none, and that the page made no synchronous read. Every message
still carries its byte offset in its direction: the old synchronous read
(POST `/maped/sync` while a C call waits) is built only with
`-DTORIRS_MAPED_WEB_SYNC`, for comparison. `?maped_transport=xhr` keeps the old one-XHR-per-frame pipe, for
comparison. `--test-latency-ms N` delays every relayed editor-wire message
by N ms in each direction (a stand-in for a network);
`--test-network-latency-ms N` delays everything (every HTTP answer 2N, every
relayed WebSocket chunk N: JS5, the game, the editor wire).

Measured 2026-12-13 (headless Chromium, d3d11, 1280x800, the editor idle on
torirs after boot; 20 synthetic key presses each; frame = requestAnimationFrame
interval, input = key press to the next frame):

| link | added latency | frame mean / p95 / max (ms) | input median / p95 (ms) | sync reads in the window |
|---|---|---|---|---|
| XHR pipe | 0 | 18.2 / 33.3 / 100 | 21.5 / 54.0 | 490 |
| WebSocket | 0 | 17.3 / 16.8 / 133 | 15.1 / 49.9 | 0 |
| XHR pipe | 50 | 52.9 / 99.9 / 300 | 116.6 / 273.9 | 181 |
| WebSocket | 50 | 16.7 / 16.7 / 16.8 | 13.7 / 20.0 | 0 |
| XHR pipe | 200 | 107.7 / 299.9 / 500 | 215.7 / 319.1 | 67 |
| WebSocket | 200 | 16.7 / 16.7 / 16.8 | 15.6 / 20.4 | 0 |

With the XHR pipe every frame waits a round trip, so the frame rate falls with
the network; on the socket it does not move. (A request the editor still
waits for -- a Save, a square load -- answers a round trip later, and the
window keeps drawing meanwhile.)

## Play tabs

A play tab logs in as a session account -- the first `maped<game port>`,
each further tab its own (`maped<game port>b`, `c`, ...: a second tab as an
account still logged in got no answer) -- as the
editor server's own play client does (torirs_maped_live.c): its save is made
from `test/quests/fixtures/fresh_lumbridge.ini` on first use, so the player
is in Lumbridge at once, not on "Set display name". The tab boots
`build/websession/manifests/manifest_<w>_play.ini` (the revision's play
manifest with the world's client revconfig: the server refuses another pack
as "game updated"). After a Submit the tab takes the change live: the server
invalidates what changed, the tab's JS5 client refetches it ("cache
invalidate" lines in its log) and the scene is rebuilt; no reload.

## Running it (details)

```sh
make -C src torirsmaped js5-server torirsserver sscompile torirspack   # the session's tools
make -C tools/runescript-lsp                                           # the language server (optional)
make -C src web                                                        # build-web/ (the page, the wasm, the Script panel)
python3 tools/websession/websession.py                                 # http://127.0.0.1:8097/?token=...
```

The start line prints the URL with the token:

    websession: serving /home/me/occ/OSRS-Content/osrs-content for /home/me/occ on http://127.0.0.1:8097/?token=9f2c...

Open it once: the token becomes a cookie (HttpOnly, SameSite=Strict) and the
page drops it from the address. The front page lists the content tree's
revconfigs with their session state; **Open** starts the revconfig's session
(or joins the one running), and **Editor** / **Play** open the editor and a
play client in new tabs. **Close** stops a session this service started.

| Option | Default | |
|---|---|---|
| `--port` | 8097 | |
| `--host` | 127.0.0.1 | any other address needs `--public-host` (below) |
| `--content-dir` | `OSRS-Content/osrs-content` | the ONE content tree it serves; saves go here |
| `--repo-root` | the repository the script is in | sessions in `build/sessions/`, its own files in `build/websession/` |
| `--web-root` | `build-web` | |
| `--bin-dir` | the `src/<obj>_opt/` with the newest `torirsmaped` | `torirsmaped`, `js5_server` |
| `--lsp` | `tools/runescript-lsp/runescript-lsp` | |
| `--token` | random (or `TORIRS_WEBSESSION_TOKEN`) | |
| `--idle-minutes` | 0 (never) | stop a session it started that no browser used for N minutes |
| `--read-only` | off | every session it opens refuses saves and Submit |
| `--public-host host:port` | none | the name a browser uses when it is not on this machine |

## What runs where

| Channel | Browser | Service route | Host process (loopback) |
|---|---|---|---|
| Editor wire (maped frames) | wasm editor, Script panel | `/s/<w>/maped/{ping,open,io,close}`: XHR byte pipe, random pipe ids | `torirsmaped --revconfig <w>` |
| The editor's cache | wasm editor (IndexedDB) | `/s/<w>/js5` WebSocket, spliced | `js5_server` on `cache.<rev>` (one per revision) |
| Game and its JS5 | play tab | `/s/<w>/game` WebSocket, spliced | the session's `torirsserver` game port |
| Debugger (DAP) | Script panel | `/s/<w>/dap` WebSocket, one DAP message per frame; the service adds the session's token to `attach`/`launch` | the session's DAP port |
| Language server (LSP) | Script panel | `/s/<w>/lsp` WebSocket, one LSP message per frame | `runescript-lsp --content-root <tree> --world <w>`, one per connection |
| Boot files | the page | `/s/<w>/boot/<path>` | the repository's files (manifests, revconfigs) |
| The boot's one request | the page (index.html) | `/s/<w>/boot-start?manifest=&root=` | boot files with ETags, script-folder ETags, kept boot reads, editor server and JS5 master |
| Boot reads, learned | the page | `/s/<w>/boot-reads?key=<manifest>` (GET, POST) | `build/websession/boot_reads/<w>/` |
| Script-folder ETags | the page | `/s/<w>/boot-etags?root=` | the repository's files |
| The page | | `/s/<w>/<file>` | `build-web/<file>` |
| Control | front page | `/api/revconfigs`, `/api/sessions[/<w>[/open\|close\|files\|changes]]` | |

Opening a revconfig: if a live `session.json` of that world on this content
tree exists (its `pids.torirsmaped` runs), the service **joins** it: every
browser connection goes to that editor server, which already serves several
windows. Otherwise it starts `torirsmaped 0 --revconfig <w> --content-dir
<tree> --repo-root <repo>` (no native play client:
`TORIRSMAPED_LIVE_PLAY_BIN=`), waits for its port file, and reports the
session's state from its `session.json` (no `--parent-pid`: that editor
server would stop when its connections all close, and a browser's come and
go; a session outlives a restart of the service, which joins it again): building (with the newest log line as
progress), booting, running, failed (with the reason). An editor server refused
because another process holds the revconfig is joined instead. The editor page
boots `build/websession/manifests/manifest_<w>_mapeditor.ini`, written from the
editor manifest with the world's client revconfig. File > Open revconfig in the
web editor asks the service to open the chosen revconfig and loads its editor
(the session left behind keeps running until closed or idle).

## The Script panel (rs2 on the web)

The web's built-in editor (the desktop has none: it opens the user's own
editor). It opens from the editor page's Script button, and every editor link
(Open trigger, Open config, a Problems row) opens the file there at the line.
`src/web/script_panel.{html,mjs}`, `script_debug.mjs`, `maped_wire.mjs`.

- **Documents are the editor server's** (`rs2:` text documents changed with
  TEXT_SPLICE): dirty state and undo live in one place, which Submit and the
  debugger's repack read. A dot on a tab marks unsaved; Ctrl+S saves the file
  on the server ("saved ... on the server"); nothing is committed or pushed.
- **Files** lists what the open revconfig compiles (its `script.packsources`:
  folder lines walked, arrows' copies in place of the official files; the
  world's own first) with a filter. **New file** makes
  `server/scripts/<world>/<feature>/scripts/<name>.rs2`, the content's own
  organisation (the links' Add trigger rule), and adds its line to
  `pack/<world>/script.packsources` when no folder line covers it.
- **Official files** of a labelled revision open read-only, with Make this
  world's copy.
- **A file changed on disk since it was opened** (VS Code, git, another
  tool): Save asks the service for the file's hash first and, when it
  differs, shows Reload from the server / Overwrite instead of saving. The
  check is the panel's (client-side): the editor server's SAVE itself does
  not compare, so another client of the editor wire can still overwrite.
- **Highlighting** is tree-sitter in the browser (`build-web/script/*.wasm`;
  `make -C src script-grammars` compiles them with emcc when it is on PATH,
  else with tree-sitter-cli through npx); without the wasm the text is plain.
- **Submit scripts** and **Submit** queue the editor server's Submit
  (REQ_SUBMIT, scope scripts or everything); its progress and outcome show in
  the status line.
- **Language server** (when `runescript-lsp` is built): diagnostics as
  underlined lines with the message as tooltip, hover, F12 go to definition,
  and completion (Ctrl+Space, and after `~ @ ^ $ %`: a small popup written on
  CodeMirror's API, the autocomplete package not being vendored). Without the
  binary the service says over the socket what to build
  (`make -C tools/runescript-lsp`).
- **Debug**: Attach (DAP through the service) repacks first -- the editor
  server's scripts-only Submit with origin debugger, the design's launch
  flow; a refusal (other edits unsubmitted, a compile error) is logged with
  its rows and the button becomes Attach without repack. Breakpoints are kept
  per file for the session by the service, so every page of the session and
  a reopened file get them back; breakpoints by clicking the gutter left of the line
  numbers, Continue / Step over / in / out / Pause / Detach, the paused line
  highlighted, the stack and the top frame's variables as text. VS Code can
  attach to the same game server at the same time.

## Security

**This service can write the content tree, run builds (make, sscompile) and
run the scripts it builds on the game server. Never expose it without its
token.** What it does about that:

- It binds 127.0.0.1 unless told otherwise, and refuses a non-loopback bind
  without `--public-host` (the Host header check needs the name).
- Every request needs the token: the cookie set by the `?token=` link, or
  `Authorization: Bearer <token>`. There are no accounts: whoever has the
  token is the owner. Use a long random token (the default) and HTTPS in
  front of it (a reverse proxy) for anything but loopback.
- The Host header must name the service (a DNS-rebinding page cannot reach
  it), and an Origin header, when the browser sends one, must be the
  service's own (another site's page cannot post to it).
- File paths from the browser are resolved under their root: no `..`, no
  absolute path, no backslash, and the resolved path (symlinks followed) must
  stay inside (`resolve_under`, tested). The boot route serves the
  repository; the editor server applies its own rules to every save.
- The debugger's token stays on the host: the service adds it to the DAP
  `attach`, and session state sent to the page leaves it out.
- The game server, the debugger and the editor server listen on loopback
  only; the browser reaches them only through the service.

What it does not do (the design's hosted version, which needs the owner's
sign-off): per-user sign-in through the website's gate, a content checkout
per user, quotas and sandboxing of the session stacks.

## Not there yet

- A few rarely used native actions still wait for their server (Copy square
  with its spawns, the instance helper's creates, the Palette's New floor, a
  builder regeneration that reads a document not yet open); on the web they
  are refused with a `web-sync-wait` line instead. The builders no longer
  Settle: an action that finds edits on their way runs again when they are
  answered (edp_ensure_settled), and a refused stroke is taken back once its
  answers are in (Editor_AbandonStroke).
- Play tabs log in by name on the `--dev` server (no password check); the
  design's one-time tickets are not built.
- One content tree and one token per service; no per-user checkouts.
- A session the service started stops when the service stops, on Close, or
  after `--idle-minutes` without a browser; one it joined is left running.
- No completion in the Script panel; the debugger attaches without a repack
  (Submit scripts first); a call stack is shown as text, not a tree.

## Tests

- `make -C src test-websession` (fast, every platform): path safety, the
  token / Host / Origin gate, open, join, a dead session.json, refusal, close,
  idle stop, the maped pipe, the file-state route, the DAP relay's token.
- `make -C src test-websession-browser` (slow; SKIPPED without node,
  Playwright (`PLAYWRIGHT_DIR`), the web build or `cache.osrs243`): the whole
  flow above in headless Chromium against a real session
  (`tools/web/websession_e2e.mjs`).

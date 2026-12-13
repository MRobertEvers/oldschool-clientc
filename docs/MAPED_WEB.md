# The map editor on the web

The browser holds the editor client (the wasm build), play clients (one tab
each) and the Script panel (CodeMirror 6). **Every server runs on the host**:
the editor server (`torirsmaped`), the game server with the script debugger,
the cache server and the language server, one set per open revconfig
(docs/MAPED_SESSIONS.md). One small service on the host, the **session
service**, starts them and is the only thing the browser talks to.
Design: "The web version" in the map editor architecture redesign.

## Running it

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
- **Files** lists what the open revconfig compiles (its `scripts.sources`:
  folder lines walked, arrows' copies in place of the official files; the
  world's own first) with a filter. **New file** makes
  `server/scripts/<world>/<feature>/scripts/<name>.rs2`, the content's own
  organisation (the links' Add trigger rule), and adds its line to
  `pack/<world>/scripts.sources` when no folder line covers it.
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
  underlined lines with the message as tooltip, hover, and F12 go to
  definition. Completion is not offered yet (the vendored CodeMirror has no
  autocomplete package).
- **Debug**: Attach (DAP through the service; no repack on attach -- Submit
  scripts is the repack), breakpoints by clicking the gutter left of the line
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

- The editor's link is still synchronous XHRs (one per frame) through the
  pipe, as on io_server's `/maped/` proxy: the wasm client cannot wait on a
  WebSocket. The design's asynchronous WebSocket link needs the remaining
  waiting call sites gone (package y3).
- Play tabs log in with a throwaway name and no ticket (the game server runs
  `--dev`); the design's one-time tickets are not built.
- One content tree and one token per service; no per-user checkouts.
- A session swap in the web editor leaves the previous session running.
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

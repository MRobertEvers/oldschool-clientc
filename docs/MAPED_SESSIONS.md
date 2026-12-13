# Map editor sessions

The map editor opens one **revconfig** (a world, `OSRS-Content/osrs-content/pack/<name>/`)
per **session**. A session is the editor server (`torirsmaped`, always its own
process) serving that revconfig, plus everything it starts: the game server
with the script debugger on, and the play clients asked for. Editor lanes are
gone (removed 2026-12-13); this replaces them. Design: the "Map editor
architecture redesign" document, build-order step 2.

Code: `src/torirsmaped/torirs_maped_session.{h,c}` (folder, lock, ports, state
files), `torirs_maped_session_wire.c` (boot at open, session.json, File > Open
revconfig's list), `src/editor/editor_server_child.{h,c}` (the editor starts its
server and swaps revconfigs).

## Where things go

Saves write the content tree's authored files directly (the revconfig's own
folders and its `pack/<name>/`; see "Where an edit is written" in the design).
Nothing a build writes goes into the content tree. Everything generated lives
in the session folder:

    <repo>/build/sessions/<world>/            on the repository's own OSRS-Content
    <repo>/build/sessions/<world>@<hash>/     on any other content tree (8 hex digits
                                              of its resolved path: an agent's copy)
      session.lock     one session per revconfig per content tree
      session.json     world, content_root, pids, ports, debug {host, port, token},
                       pair_generation, server state. Removed when the session ends.
      ports.ini        the ports, one `name = port` line each
      debug.token      the debugger's token
      pair/<n>/        pair generations (client and server caches) the game server runs
      scripts/         sscompile output
      saves/ logs/ play/

### session.json (stable: the VS Code extension and package dg read it)

    {
      "version": 1,
      "world": "torirs",
      "content_root": "C:/.../OSRS-Content/osrs-content",   resolved, '/' separators
      "repo_root": "C:/...",
      "session_dir": "C:/.../build/sessions/torirs",
      "read_only": false,
      "pids": { "torirsmaped": 1234, "torirsserver": 5678 },  0 while no game server runs
      "ports": { "maped": P, "game": P, "js5": P, "io": P, "debug": P },
                       "maped" is the editor server's own port (the maped wire)
      "debug": { "host": "127.0.0.1", "port": P, "token": "<64 hex>" },
      "pair_generation": 3,                                    the pair the server runs
      "server": "building" | "booting" | "running" | "stopped" | "failed"
    }

Rewritten whole (by a rename) when a pid, the generation or the server state
changes; removed when the session ends cleanly. A file whose
`pids.torirsmaped` no longer runs was left by a crash: ignore it. What the
VS Code extension reads (tools/vscode-runescript/extension.js `sessionFor`):
`build/sessions/*/session.json` in the workspace folder and each folder above
it, newest first, skipping dead `pids.torirsmaped`; the first whose
`content_root` holds the workspace folder (or `"session": "<world>"` in the
attach configuration, matched against `world`); it takes `debug.host`,
`debug.port`, `debug.token` and `content_root` (as localRoot).

session.json and debug.token are owner-only (0600 on POSIX; on Windows the
folder's inherited ACL, the user's under their profile).

## Ports

Allocated when the session opens, never fixed: game, js5, io and debug are
bound from free loopback ports at once (so they differ) and released for the
servers to take. A test pins any of them with `TORIRSMAPED_LIVE_GAME_PORT`,
`_JS5_PORT`, `_IO_PORT`, `_DEBUG_PORT` (and `_DEBUG_TOKEN`). The game server of
a session runs `--dev` (no password checks), so it starts no account server
(8091) and no hiscores link (8093). They are reported in the editor server's
start line, in `ports.ini` / `session.json`, and over the link (FACT_WORLD's
session fields: the File menu's Session rows and the agent API's `editor`).

## Builds

A session's pair build writes `<session>/pair/<n>/` and compiles the world's
scripts into `<session>/scripts/` (maped-world-pair's MAPED_WORLD_SCRIPTS;
torirspack `--scripts-dir`, the game server's TORIRSSERVER_SCRIPTS_DIR read the
pack revconfig's `[sources] scripts` from there). Proved in WSL and on Windows:
after a Submit, `git status --porcelain --ignored` in the content checkout
lists only the files edited by hand (WSL also lists `server/pack/`, left by
the plain-make test targets, not by a session).

The sessions of one repository share its build tools (sscompile and torirspack
in the object folder). Two first builds at once relinked a tool while the other
ran it ("Text file busy"), so a session's first pair build takes
`build/sessions/.build.lock` (pid; a dead holder's lock is taken over) and
another session's waits, saying so.

## Opening

`torirsmaped --revconfig <name> [--read-only]` (the editor passes it for the
world its client revconfig names). The server:

1. resolves the session folder, allocates the ports, makes the token;
2. takes `session.lock`. A revconfig another live session holds is refused
   with one sentence naming the holder ("revconfig torirs on <tree> is held by
   pid N (...)"): stderr, `<port-file>.refused`, exit 3; the editor shows it
   and stays off. A dead holder's lock is taken over;
3. writes session.json and starts the game server: on the newest pair in the
   session folder, or -- when none is built -- after a pair build that every
   window sees as a build (the editor works meanwhile). The launch is the same
   one Submit's first boot and Restart world use (`jobs_live_launch`), with
   `--dev --debug-port <port>` and `TORIRSSERVER_DEBUG_TOKEN`.

The VS Code extension (tools/vscode-runescript) attaches to the session whose
`content_root` holds the workspace folder when a `torirs` attach configuration
names no port (`"session": "<world>"` picks one when several run).
File > Session > Copy launch.json snippet gives a configuration with the port
and token spelled out.

## Closing and swapping

Closing the editor stops its editor server (SIGTERM / the job object on
Windows; `--parent-pid` makes the server leave when the editor dies), which
stops the game server and play clients it started, releases the lock and
removes session.json.

File > Open revconfig lists the tree's revconfigs (REQ_REVCONFIG_LIST: own, or
a labelled revision such as osrs243 whose client side is read-only). Choosing
another asks about unsaved documents (Save / Discard / Cancel), then the editor
closes its session and starts again on the chosen revconfig's client revconfig
(`--revconfig-cache revconfig/<name>/client_revconfig_<name>.ini`): the new
process opens a new session and boots that revconfig's game server.

## Decided while building (where the design is silent or differs)

- **The session folder is keyed by content tree too** (`<world>@<hash>` off the
  repository's own tree). The design says `build/sessions/<name>/`; that is
  kept for the repository's own OSRS-Content, but an agent's private content
  tree under the same repository must not share a lock, ports or pairs with
  the owner's session of the same revconfig.
- **A swap always starts a new editor process**, also when the revision is the
  same (the design relaunches only across revisions): the client revconfig,
  its profile and interface are read at boot, and a fresh process is the swap
  that cannot leave a panel holding the old world. Play clients the old
  session started are closed with it; restarting them on the same accounts in
  the new session is not done yet.
- **Read-only** (`--read-only`, `[editor:boot] read_only=1`,
  `--editor-read-only`): the session still holds its lock and runs its game
  server, and refuses every save and Submit. A labelled revision (osrs243)
  is a different thing: its client side refuses saves, its server side saves.
- **No embedded fallback.** The editor server is out of process wherever one
  can be spawned. Without a `torirsmaped` beside the binary or in its object
  folder (`torirs_<stem>` finds `<stem>_opt/`), the editor stays off and says
  how to get one. `TORIRS_MAPED_SERVER=embed` keeps the server inside the
  editor over the bare tree (no session) -- the unit tests' mode, and the web's.
- **A crashed game server is not restarted** automatically yet (the design
  restarts it once); Restart world does it by hand.

## Not yet

- **Joining a held revconfig.** The design: "One lock per revconfig. A second
  window on the same revconfig joins the running editor server." Today a
  second open is refused with the holder named. Joining needs the editor to
  read the holder's session.json and dial its editor server (the daemon
  already serves several connections); left for the revconfig-management
  step.
- **Swapping in place.** The design relaunches the editor only across
  revisions and swaps in place otherwise (torirs <-> torirs_extras). Today
  every swap starts a new editor process; the layout, hotkeys and preferences
  come back from the settings files, but the World camera and the open
  documents do not. In place needs the map-editor app to close and reopen its
  session, panels and catalog inside one process
  (app_map_editor_app_close/open were written for boot and exit only).
- **Play clients carried across a swap**, restarted on the same accounts.
- **Restart once after a game-server crash.**
- **A play manifest filled from the revconfig.** The play client still boots
  `manifests/manifest_<rev>.ini`; on Windows a torirs_extras play client
  failed its JS5 prime against the extras pair (a torirs one logged in).
- **Submits of two sessions at once rebuilding a tool**: only the first pair
  build takes the build lock.
- Plain `make torirsserver-servcache-<w>` (no session) still compiles into
  `server/scripts/build_<w>/` in the tree, which tests and deploy boot from.

## Agents

An agent never edits the owner's content tree: `tools/agent/torirs_agent.py
content <dir>` makes a private tree (a git worktree of OSRS-Content, 90-200 s on
Windows, seconds in WSL; `--copy` copies with `cp --reflink=auto`), and `start
<manifest> --content <tree>` runs an editor session on it. `start` refuses an
editor on a tree that is not marked as an agent's own unless `--content-is-mine`
or `--read-only` is given. CLAUDE.md, "An editor UI change is checked by USING
the editor", has the rest.

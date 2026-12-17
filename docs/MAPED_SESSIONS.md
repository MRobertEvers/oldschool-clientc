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
A build writes one thing into the content tree: the world map's geography
of a square whose map was edited (`worldmap/geography/<world>/`) and that
square's line of `pack/<world>/18_worldmapgeography.pack`
(`tools/worldmap_regen.py`, Submit's second step). No build writes any other
pack file: they are hand-kept, and change only by an edit (a save adding or
swapping a line). Everything else a build makes lives in the session folder:

    <repo>/build/sessions/<world>/            on the repository's own OSRS-Content
    <repo>/build/sessions/<world>@<hash>/     on any other content tree (8 hex digits
                                              of its resolved path: an agent's copy)
      session.lock     one session per revconfig per content tree
      session.json     world, content_root, pids, ports, debug {host, port, token},
                       pair_generation, server state. Removed when the session ends.
      ports.ini        the ports, one `name = port` line each
      debug.token      the debugger's token
      devstore/        the world's builds (src/devstore/devstore.h):
        gen/<n>/{client,server}/   generation n's two caches, the game server runs one
        current                    the newest published generation's number
        blobs.pack, state/         the generations' bytes; the build service's state
                                   (state/scripts/: the compiled scripts)
      publish/<n>/     a generation materialized as a plain pair (Publish only)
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

A session's Submit is one request to its build service (`torirspack serve`,
started by the editor server at the first Submit and kept): it compiles what
changed into `<session>/devstore/state/scripts/` and publishes generation n as
`<session>/devstore/gen/<n>/{client,server}/`. The game server boots or reloads
a generation's two folders and reads its scripts and records from the server
half. A failed or cancelled build publishes nothing, and a Submit that changed
nothing publishes no generation ("no change since generation N"; nothing is
reloaded). The store numbers its generations (`devstore/current`, what a launch
boots) and prunes old ones itself when its service opens, never at or above the
generation the game server runs; the editor server deletes no generation
folder. An editor server over a bare tree with `--live-dir` (the web profiles'
`build/live/default`, the live end-to-end scripts) builds the same way, into
`<live>/devstore/gen/<n>/`: there is no other way an editor build publishes
(the `<live>/pair/<n>` folders and the `maped-world-pair` make target were
deleted 2026-12-17). A generation's half is an overlay on the revision's
cache, not a dat2 folder: to compare it with a cache, write it out first with
`torirspack materialize-half --half <gen>/client --out <dir>` (or
`torirspack materialize --session <live> --generation <n> --out <dir>`).
Proved in WSL and on Windows:
after a Submit, `git status --porcelain --ignored` in the content checkout
lists only the files edited by hand, and the world map's files of an edited
square (it may also list the ignored `build/`
folder, `build/serverpack/` and `build/scripts/<world>/`, left by the
plain-make targets, not by a session).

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

A Submit asked for meanwhile (the window's, `torirsmapedctl submit`, the
debugger's) is queued and waits for that first build and the launch on it,
saying so in FACT_SUBMIT, the Live panel and the Live log ("is queued: waiting
for the first build of this revconfig's pair ..."); it then starts by itself
and reloads that server live, or relaunches it on its own pair. Any waiting
Submit says what holds it (a Submit in flight, a manual BUILD, a restart), and
starts when that ends: a Submit that said only "queued" through a Windows
first build (many minutes) read as stuck.

Which revconfig a start opens: the manifest's, unless `editor_recent.ini`
(beside `editor_layout.ini`; `TORIRS_EDITOR_RECENT`) says another was open
last:

    [revconfig]
    last = torirs_extras
    reopen = 1        ; 0: always the manifest's

A last revconfig of the manifest's revision (the two client revconfigs differ
only in their `[pack] revconfig` line) opens instead, at once (the boot read
is its own); one of another revision is said in the log and left to File >
Open revconfig. With none recorded (a first run) or one no longer in the
repository, the Open revconfig picker opens with the editor -- except in a
window driven through an agent port, whose fresh settings folder would show
it on every run.

When the window is driven through an agent port, the session's play clients
are too: the window hands its editor server `TORIRSMAPED_PLAY_AGENT_FILE`, the
play client starts with `--agent-port 0 --agent-port-file <the window's port
file>.play`, and session.json says it:

    "play": { "pid": 4321, "agent_port": 55012, "agent_port_file": ".../agent.port.play" }

(the `editor` verb's `play` reads it, in a joined window too).

The VS Code extension (tools/vscode-runescript) attaches to the session whose
`content_root` holds the workspace folder when a `torirs` attach configuration
names no port (`"session": "<world>"` picks one when several run).
File > Session > Copy launch.json snippet gives a configuration with the port
and token spelled out.

## Joining

A second window that opens a revconfig with a live session JOINS it: one
editor server, one game server, both windows live (an edit in one is in the
other; either can Submit). The editor server the second window starts finds
the lock held, reads the holder's session.json (`ports.maped`, while
`pids.torirsmaped` runs), writes `join=<port>` and the holder's sentence to
`<port-file>.refused` and exits 3 without ever writing its port file; the
window dials that port. Only a second SERVER on the same world and tree is
refused. The web session service joins the same way, through session.json.

A session belongs to its windows, not to the one that started it: a window
that closes says BYE and waits up to three seconds for its server to end
itself; a server that other windows still use stays up (on Windows it is
taken out of the closing editor's job object), and it ends when its last
window closes. Its `--parent-pid` watch stops it only while no window is
attached.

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
process opens a new session and boots that revconfig's game server. The new
window opens what the old one had open: the World camera exactly (once its
square is in the scene; a minute's wait, then it stays where the revconfig
opened), the open squares and the open documents, where the new revconfig has
them (a document it does not have is refused by its server and stays closed).
They travel in `build/maped_server/swap_restore_<name>_<ms>.txt`, named to the
new process by `TORIRS_EDITOR_SWAP_RESTORE` and removed once read. The window
opens on the box the old one left (editor_layout.ini, over `--window`); the
layout, hotkeys and preferences come back from the settings files; the status
line says "Switched to <name> from <old>".

The Open list says, per revconfig, whether it is open here, open in another
session (Open joins that session), building its first pair (here or in
another session; the list asks again every two seconds while it is shown),
built (when) or not built.

## New, New from, Open (revconfig management)

Code: `src/torirsmaped/torirs_maped_revconfig.{h,c}` (the editor server's
requests: REQ 25-29, FACT 143-147, capability 1 << 18), its codec
`torirs_maped_revconfig_codec.c`, the window's `src/editor/panels/edpanel_revconfig.c`
(Open and New modals) and `edpanel_changes.c` (Changes), the agent's
`src/agent/agent_verbs_revconfig.c`. Every request answers at once; a job or
a `git status` runs on in a child process and the window asks again.

**File > Open revconfig...** lists every `pack/<name>/` of the tree with
`pack_revconfig_<name>.ini` (REQ_REVCONFIG_STATES): the name, then its kind
(`own`, or `frozen revision`: a labelled revision, which opens read-only on
the client side), its revision and its state -- `open here`, `open in another
session (pid N)` (a live `session.json` in its session folder), `built <time>`
(its newest pair) or `not built`, and `building its first pair` (here, or in
another session) while a session has no game server yet; the list asks again
every two seconds while it is shown. Find narrows the list as it is typed
(name or revision); Enter opens the row Find leaves picked; Open on a row
swaps the session as below, and on a row open in another session joins that
session. A row that cannot be opened (no client revconfig in this repository)
says why under the list. New revconfig... and
New revconfig from the picked one... open the second modal. The session's
debugger and Copy launch.json snippet are at the foot.

**File > New revconfig... / New revconfig from...** One modal:

- **Name**, checked by the editor server as it is typed (REQ_REVCONFIG_NAME;
  the window has no copy of the rule): the reason under the field in red
  (empty, too long, a bad character, `osrs<digits>` reserved for labelled
  revisions, a Windows device name, a reserved folder word, or taken: a
  folder of that name, without case, where a revconfig's folders go, or
  `revconfig/<name>/` in this repository), or "<name> is free." in green.
  The rule is `Editor_AllocWorldNameCheck` (shape) plus the server's taken
  check; `tools/revconfig_new.py check_name` is the same rule for the shell.
  Both are held to one table, `tools/revconfig_name_cases.txt`, which
  `test-revconfig-new` and `test-revconfig-manage` read.
- **Based on** (New): the revisions of the tree; only the tree's own
  (meta.ini `rev_name`, osrs243 today) can be picked -- osrs1 is listed as not
  available, because the world generator builds a world only over the tree's
  revision. **Copy of** (New from): every revconfig, the open one picked; a
  labelled revision there is New on that revision (the tool's rule).
- **What is made, and where**: `OSRS-Content/osrs-content/pack/<name>/` and
  `revconfig/<name>/client_revconfig_<name>.ini` (and `_ui.ini`) in this
  repository, and nothing else. New writes pack/<name>/ from the revision's:
  its `.packsources` lists line for line and its id tables (`<type>.pack`),
  then the generator runs once to write the world's pack files and
  revconfigs. New from
  copies every file of pack/<from>/, renamed where a file names its world.
  No content file is copied, and no folder is made under `scripts/`: the
  world's place of a feature, `scripts/<feature>/<name>/`, is made when the
  editor or a person first writes a file there. New from says "Starts
  identical to <from>: its pack files and name tables are copied, no content
  file is. Edits here will not change <from>." The new world's lists name the
  same content files until it saves a file of its own; that save writes a new
  file at the same relative path in the world's place and swaps the list line
  (a file already in the world's place is edited in place).
- **Dry run**: once the name is free and has held still for a moment, the
  server runs the tool with `--dry-run` and the modal says how many files it
  writes first and the size of the pack folder it generates.
- **Create and open**: the server runs `tools/revconfig_new.py new|new-from`
  (REQ_REVCONFIG_JOB; its output in `<session>/logs/revconfig_new.log`); the
  modal shows a bar and the tool's last line while it runs, and its refusal
  when it fails (the tool removes what it made). When it is made, the window
  opens it: the same swap as Open, so its session starts, its first pair
  builds and its game server boots, with no hand edit.

Rename and Delete of a revconfig are not built: the design does not specify
them.

**File > Changes...** (the design's Changes and Discard view, which replaces
Publish): what the open revconfig has changed against git HEAD, from
`git status --porcelain -z --untracked-files=all` over its own folders in the
content tree (`<kind>/<name>/`, `scripts/<feature>/<name>/`,
`worldmap/<x>/<name>/`) and over `revconfig/<name>/` in this repository
(REQ_REVCONFIG_CHANGES). Rows are grouped (maps, spawns, configs, scripts,
pack, other), each with git's state (new, added, modified, deleted) and "not
submitted" when the file is newer than the newest pair the session built.
`pack/<name>/` files are listed one by one like any other (they are hand-kept;
a save that adds or swaps a line changes them). A
square opens in the World view, any other content file in the external
editor. **Discard** (pressed twice: the second press names the file and there
is no undo) puts the file back as HEAD has it (`git restore --source=HEAD
--worktree`; a file HEAD lacks is removed); refused while any document holds
unsaved edits, and for any file outside the revconfig's own folders. The
editor runs no git write (no stage, commit or push). The server needs git
where it runs; without it, or on a tree that is no git checkout, the panel
says so.

## Decided while building (where the design is silent or differs)

- **The session folder is keyed by content tree too** (`<world>@<hash>` off the
  repository's own tree). The design says `build/sessions/<name>/`; that is
  kept for the repository's own OSRS-Content, but an agent's private content
  tree under the same repository must not share a lock, ports or pairs with
  the owner's session of the same revconfig.
- **A swap always starts a new editor process**, also when the revision is the
  same (the design relaunches only across revisions): see "Not yet". Play
  clients the old session started are closed with it and start again in the
  new session on the same accounts: the swap-restore file carries a `play
  <account>` line per running play client (a browser tab is the page's, not
  carried); the new process reads it before it starts its editor server, which
  it hands the account (`TORIRSMAPED_LIVE_PLAY_USER`), and presses Play once
  that session's game server answers -- after its first pair build, on a
  revconfig with none.
- **Read-only** (`--read-only`, `[editor:boot] read_only=1`,
  `--editor-read-only`): the session still holds its lock and runs its game
  server, and refuses every save and Submit. A labelled revision (osrs243)
  is a different thing: its client side refuses saves, its server side saves.
- **No embedded fallback.** The editor server is out of process wherever one
  can be spawned. Without a `torirsmaped` beside the binary or in its object
  folder (`torirs_<stem>` finds `<stem>_opt/`), the editor stays off and says
  how to get one. `TORIRS_MAPED_SERVER=embed` keeps the server inside the
  editor over the bare tree (no session) -- the unit tests' mode, and the web's.
- **New and New from are run by the editor server as tools/revconfig_new.py**
  (a child process, as the design says), not ported to C: the tool is the one
  implementation of what a revconfig is made of, also run from a shell and by
  `torirsmapedctl revconfig`. The editor server therefore needs Python 3 where
  it runs (it finds `TORIRSMAPED_PYTHON`, else `python3`/`python`); a world
  build already needs it there. The name check alone is C in the server, so
  typing never starts a process.
- **The modal's preview is the tool's own `--dry-run`**, not a second
  computation of what will be made.
- **"Not submitted"** in Changes is a file newer than the session's newest
  pair, not the Submit queue's pending list (which keeps squares only).
- **A play client that stops or dies is logged out at once.** A session's
  game server runs `--dev`, and a development world logs out a player whose
  connection closed at its next logout phase (a hold such as combat still
  defers it), where the reference keeps it in the world for the
  no-connection ticks (30 s) waiting for a reconnect: the Accounts panel's
  edits then go offline, and the next Submit starts the client again (the
  editor server also never takes a killed client's lingering player for a
  client online). The `editor` agent verb lists an exited play client too,
  with its exit status.
- **A crashed game server is restarted once**; a second death within a
  minute is reported and the server left down (Restart world brings it back).
- **What the editor server starts ends with it**, however it ends: on Linux
  its children are started with PR_SET_PDEATHSIG (SIGTERM), on Windows each
  is in a job object that ends it when the server's handle closes. macOS has
  no such call: a SIGKILLed editor server's children run on there.

## Not yet

- **Swapping in place.** The design relaunches the editor only across
  revisions and swaps in place otherwise (torirs <-> torirs_extras). Every
  swap still starts a new editor process (it carries the window box, the
  camera and the open squares and documents). Tried and backed out: the
  editor's panels are registered in the window's dev-overlay chrome
  (`app->dev_overlay->ui`, shared with the dev overlay), which can add panels
  and widgets but not remove them (Editor_UiFree frees the modules, not their
  chrome), so a second Editor_PanelInit in one process overruns it: SIGSEGV in
  Editor_SquarePicker_Register (ToriRSChrome_Graph answered -1 and the widget
  at -1 was written), from Editor_UiRegisterToolsPanels <-
  app_editor_boot_finish <- app_map_editor_side_app_frame (gdb on the OPT
  build, 2026-12-13). In place needs the chrome to drop a panel and its
  widgets, or the editor a chrome of its own.
- **A play manifest filled from the revconfig.** The play client still boots
  `manifests/manifest_<rev>.ini`. torirs_extras's models past 65535 are
  skipped by the JS5 reference tables (the owner has not chosen between wide
  JS5 groups and renumbering).
- Plain `make torirsserver-servcache-<w>` (no session) still compiles into
  `build/scripts/<w>/` in the tree, which tests and deploy boot from.

## Agents

An agent never edits the owner's content tree: `tools/agent/torirs_agent.py
content <dir>` makes a private tree (a git worktree of OSRS-Content, 90-200 s on
Windows, seconds in WSL; `--copy` copies with `cp --reflink=auto`), and `start
<manifest> --content <tree>` runs an editor session on it. `start` refuses an
editor on a tree that is not marked as an agent's own unless `--content-is-mine`
or `--read-only` is given. CLAUDE.md, "An editor UI change is checked by USING
the editor", has the rest.

# The agent control API

A way for a program to USE the client and its map editor: ask what is on
screen, press a button by its label, type into a field, click a world tile,
take a picture, and be told in a sentence when something was refused.

It is for an AI agent, a test script or a shell loop. Before it, a program
that wanted to drive the editor posted Win32 window messages at it and read
screenshots (`tools/editor_drive/drive.py`), or set one of the `TORIRS_EDITOR_*`
variables that pose a single photograph.

- The server: `src/agent/` (`agent_server.h` is the overview).
- The client for it: `tools/agent/torirs_agent.py` (a command line and a Python class).
- This file: every verb, with what it takes and what it answers.

> The exchanges in this file are written from the server's source. The member
> names and shapes are the code's; the VALUES are made up for illustration and
> were not captured from a run. `help` on a live server is the authority for
> the verb list.

Contents: [Start](#start) · [The protocol](#the-protocol) ·
[Things to know first](#things-to-know-first) · [Core verbs](#core-verbs) ·
[Editor verbs](#editor-verbs) · [Game verbs](#game-verbs) ·
[Driving the play client](#driving-the-play-client) ·
[A worked session](#a-worked-session) · [The Python client](#the-python-client) ·
[What is not built](#what-is-not-built)

---

## Start

The server is inside the client process and is off unless asked for.

| How | Meaning |
| --- | --- |
| `--agent-port <N>` | Listen on `127.0.0.1:<N>`. `0` picks a free port. |
| `--agent-port-file <path>` | Write the port (decimal, one line) to `<path>` once listening. The file is removed when the client exits cleanly. |
| `TORIRS_AGENT_PORT=<N>` | The same as the flag, when the flag is not given. |
| `TORIRS_AGENT_PORT_FILE=<path>` | The same as `--agent-port-file`. |

When it listens the client prints one line to stderr:

    agent: listening on 127.0.0.1:53127

`--agent-port` with something that is not a number 0..65535 stops the client
at once with a sentence. A bad `TORIRS_AGENT_PORT`, or a port that cannot be
bound, leaves the client running with the server off and says why on stderr
(a line that starts `agent:`). It binds to loopback only, never another
interface. There
is no password: anything on the machine that can reach the port can drive the
client, so do not forward it.

The easy way, from the repository root:

    python tools/agent/torirs_agent.py start manifests/manifest_torirs_mapeditor.ini --window 1600x900

That starts `src/torirs_win64.exe` (Windows) or `src/torirs` (elsewhere) with
`--agent-port 0 --agent-port-file <temp>/torirs_agent.port`, waits until it
listens and has booted, and prints its `hello`. The client's own output goes
to `<port file>.log`. Every later `torirs_agent.py <verb>` finds the port
through that file with no flags.

`manifest_torirs_mapeditor.ini` is the editor on the torirs world, where
content is made. `manifests/manifest_osrs243_mapeditor.ini` opens the labelled
revision osrs243 instead: it reads the same way, and refuses every edit that
would change its client (its client half is Jagex's cache). To drive either,
give it a content tree of your own first (`torirs_agent.py content <dir>`, then
`start <manifest> --content <dir>`, or `--read-only` to only look; CLAUDE.md):
saves go into that tree, and the session's build output, logs and ports into
`build/sessions/<world>@<hash>/` (docs/MAPED_SESSIONS.md).

Add client arguments after `--`:

    python tools/agent/torirs_agent.py start manifests/manifest_torirs_mapeditor.ini -- --soft3d

By hand:

    src/torirs_win64.exe --manifest manifests/manifest_torirs_mapeditor.ini --agent-port 0 --agent-port-file agent.port
    python tools/agent/torirs_agent.py --port-file agent.port hello

It needs no window focus and works with the window behind others, because
input does not go through the OS (below).

One server per session: the window that was started with the port. A panel
the editor pops out into a window of its own is another process and has no
server (the two variables are cleared once the leader listens, so the windows
it starts do not inherit them).

The one exception is the PLAY CLIENT an editor's RUN starts: an editor that
has an agent port gives that client one of its own, so the agent that built a
session can go on to play it. See [Driving the play client](#driving-the-play-client).

---

## The protocol

TCP, one JSON object per line each way, UTF-8.

    -> {"id": 7, "verb": "ui", "panel": "Catalog"}
    <- {"id": 7, "ok": true, "panels": [...]}

    -> {"id": 8, "verb": "ui_click", "label": "Nope"}
    <- {"id": 8, "ok": false, "error": "nothing that can be pressed is labelled \"Nope\": ui lists what is there"}

- A request is ONE flat object: strings, numbers, `true`/`false`, `null`, and
  arrays of those. No nested objects.
- `verb` names what to do. `id` is yours (a number or a string) and comes back
  on the reply; leave it out and the reply's is `null`. Those two names are the
  protocol's: no verb has an argument called `id` or `verb`, and a name given
  twice in one object is refused.
- Every other member is an argument of the verb. A member the verb does not
  take is refused by name (`"mouse does not take \"buton\": it takes x y action button mods"`),
  so a misspelt argument never silently does the default thing.
- A reply is `"ok": true` with the verb's members, or `"ok": false` with
  `"error"`: one sentence saying what was refused and what to do next.
- One reply per request, in the order the requests were sent on that
  connection. A verb that has to wait (frames, a click's release, a condition)
  holds its reply until it is done; the next request on the SAME connection
  waits behind it. Other connections are served meanwhile.
- Up to 8 connections. A request line is at most 1 MB.
- A blank line is ignored. Closing your sending half (`echo '{...}' | nc`) is
  fine: what you sent is still answered.

From a shell, without the Python client:

    printf '{"verb":"hello"}\n' | nc 127.0.0.1 53127

---

## Things to know first

**Frames.** The client runs a loop, 50 times a second when idle-capped. One
turn of it is a *frame*. The server is polled once per frame, before that
frame's input is handled. `hello` and several replies carry `frame`, the count
since the server started.

**Coordinates.** Every `x`, `y` and `rect` (`[x, y, w, h]`) is in SURFACE
pixels: the layout the pointer lives in, origin top-left. `hello` gives its
size. It is the window's client area when the window is not scaled, which is
how the editor runs.

**Input goes through the command bus, not the OS.** The window procedure turns
OS events into commands on a ring the client drains each frame. The input
verbs push the same commands on the same ring. So a click from here is what a
person's click is: it needs no focus, it does not move the real cursor, it
works under a headless video driver, and it is recorded and replayed with the
rest of a session.

**A click takes frames.** The pointer moves, a frame passes, the button goes
down, a frame passes, it comes up, and the reply follows two frames after the
last event, so what the click caused has been handled and drawn. A slow
consequence (a square loading, a RUN) is not finished by then: use
`wait until=idle`.

**One input script at a time.** Pointer and keyboard verbs from two
connections would interleave on one pointer, so the second waits for the
first to finish.

**Nothing an agent presses outlives the agent.** Keys and buttons held with
`key action=down` or `mouse action=down` are let go when the connection
closes. Modifiers given as `mods` are pressed for that verb only.

**Widget ids are handles, not names.** `ui` gives each widget an `id`. It
stays valid until its panel rebuilds its rows (a list refilled, a page
switched), when the number may be given to another widget. A verb that finds
its widget replaced says so. Prefer labels, and read `ui` again after anything
that changes a panel.

**The editor says what it did.** A refused action is a sentence in the status
bar and the console ("Place refused: tile 3222,3218 holds a wall of that
shape"). `action` and `world_click` return the lines said since they began;
`editor.status` is the status bar; `log` is the console.

---

## Core verbs

### hello

No arguments.

    -> {"id": 1, "verb": "hello"}
    <- {"id": 1, "ok": true, "version": 1, "mode": "editor", "ready": true, "editor": true,
        "frame": 412, "pid": 18244, "surface": {"w": 1600, "h": 900}, "chrome_scale": 1,
        "verbs": ["hello", "help", "wait", "mouse", "drag", "wheel", "key", "type", "shot", "ui",
                  "ui_click", "ui_set", "log", "quit", "editor", "actions", "action", "tile_to_screen",
                  "screen_to_tile", "world_click", "camera", "game"]}

| Member | Meaning |
| --- | --- |
| `version` | Raised when a verb's meaning changes. Read `verbs` to see what exists. |
| `mode` | `"editor"` when the client was booted with the map editor, else `"game"`. |
| `ready` | The client has booted (its interface is up). |
| `editor` | The editor's panels are up, so the editor verbs answer. |
| `surface` | The size of the space every `x`, `y` is in. |
| `chrome_scale` | The editor chrome's scale (1, 1.25, 1.5 ... 3). |
| `pid` | The client's process id. |

### help

No arguments. `{"verbs": [{"name", "args", "about", "editor_only"?}]}`: every
verb, the argument names it takes (space separated), and one line about it.

### wait

| Argument | Meaning |
| --- | --- |
| `frames` | Reply after this many frames (1..100000). |
| `until` | `"idle"`, `"settled"` or `"ready"`. Give this or `frames`, not both. |
| `timeout_ms` | With `until`: give up after this long (default 10000). |

`ready`: the client has booted and, in an editor boot, its panels are up.

`idle`: for three frames in a row the client is booted, has no loads in
flight, the world is not loading, no RUN, build or Check of the scripts is in
flight, the catalog index has been read, and no chrome panel is
waiting on its layout; and in an editor, nothing the window asked its editor
server for is unanswered: no edit, Undo or Redo, no new square or Copy to new
(still on its way or its document still opening), no document loading, no
Save all, and no action waiting for a document or a catalog record (an action
that finds one on its way runs again when it is in). Background lookups (a
panel's rows) do not count.

`settled`: the editor link alone, for three frames in a row: what an action
started is done (as `idle` says above for the editor), while a build, a RUN or
the catalog index may go on. The session's first pair build runs for minutes
after an editor starts; a script that only needs its last action finished
waits for `settled`.

`ui_click` and `ui_set` answer when the click or the typed text has been
delivered, not when the action it started has finished: a Copy to new, a
field set, a Save answer later, on another frame. Follow them with
`wait until=idle` (or `settled`) before reading what they did:

    -> {"id": 7, "verb": "ui_click", "panel": "Catalog", "label": "Copy to new"}
    -> {"id": 8, "verb": "wait", "until": "idle", "timeout_ms": 30000}
    <- {"id": 8, "ok": true, "frames": 92, "ms": 1544, "frame": 4410}

    -> {"id": 2, "verb": "wait", "until": "idle", "timeout_ms": 120000}
    <- {"id": 2, "ok": true, "frames": 318, "ms": 6371, "frame": 1204}

    <- {"id": 2, "ok": false, "error": "still waiting after 120000 ms: a RUN or a build is in flight"}

The catalog index is what an editor spends its first minute or two on: its
server reads the content tree once after it starts. Until it has,
the Catalog's lists are partial, the Square map has no atlas, the instance
dialog cannot check a destination and Save cannot place a new square. So after
`start`, wait for it before the first step that needs any of those:

    -> {"id": 2, "verb": "wait", "until": "idle", "timeout_ms": 300000}

    <- {"id": 2, "ok": false, "error": "still waiting after 10000 ms: the catalog index is still being read (37%): until it is, lists are partial and Save cannot place a new square (it takes a minute or two after the editor starts)"}

### mouse

| Argument | Meaning |
| --- | --- |
| `x`, `y` | The point. Required. |
| `action` | `"click"` (default), `"double"`, `"move"`, `"down"`, `"up"`. |
| `button` | `"left"` (default), `"right"`, `"middle"`. |
| `mods` | Any of `"shift"`, `"ctrl"`, `"alt"`, held for this verb. |

`down` leaves the button held until an `up` (or the connection closing). A
press must be on the surface; a `move` or an `up` may be off it.

    -> {"id": 3, "verb": "mouse", "x": 640, "y": 410, "button": "right"}
    <- {"id": 3, "ok": true, "x": 640, "y": 410, "frame": 1290}

### drag

| Argument | Meaning |
| --- | --- |
| `from`, `to` | `[x, y]` each. Required. |
| `steps` | Pointer moves between them, one a frame (default 12, 1..600). |
| `button`, `mods` | As `mouse`. |

Replies when the button is released: `{x, y, frame}` (where the pointer ended).

    -> {"id": 4, "verb": "drag", "from": [700, 300], "to": [900, 420], "steps": 20}

### wheel

| Argument | Meaning |
| --- | --- |
| `x`, `y` | Where the pointer is while the wheel turns. Required. |
| `notches` | -200..200, not 0. Positive is away from the user (scroll up). One notch a frame. |
| `mods` | As `mouse` (`ctrl`+wheel zooms a map well, moves the Height brush's grid). |

Each notch is what Windows sends for one: the integer wheel, and 48 px of
exact scroll beside it NOT flagged as a trackpad, so it is read as a mouse
wheel. A positive notch zooms IN on every view that zooms (the World, the
Preview's model, the Minimap, the square picker, the NPC Movement map), as a
real wheel pushed away does.

### scroll

A trackpad's two-finger scroll: exact pixels flagged as a trackpad, with no
integer notch beside them (what SDL hands a Windows precision touchpad's
fractions as).

| Argument | Meaning |
| --- | --- |
| `x`, `y` | Where the pointer is. Required. |
| `dx`, `dy` | The whole scroll in px, -4000..4000, not both 0: +dy scroll up (content down), +dx scroll right (content left). |
| `steps` | Spread over this many frames, 1..600 (default 4). |
| `mods` | As `mouse`: `ctrl` makes it a Windows touchpad's pinch. |

Over the Preview's well it orbits the model; over a map well it pans.

### pinch

A measured pinch about (`x`, `y`), as a Mac's magnify reports it.

| Argument | Meaning |
| --- | --- |
| `x`, `y` | The pinch's centre. Required. |
| `percent` | The whole pinch, 10..1000, not 100: 200 spreads the fingers to twice apart (closer), 50 closes them to half. |
| `steps` | Spread over this many frames, 1..600 (default 4). |

### key

| Argument | Meaning |
| --- | --- |
| `chord` | `[ctrl+][shift+][alt+]<key>`. Required. |
| `action` | `"tap"` (default), `"down"`, `"up"`. |
| `hold` | With `tap`: frames the key stays down (default 2). |

Key names: `a`..`z`, `0`..`9`, `f1`..`f12`, `escape`, `return` (or `enter`),
`backspace`, `delete`, `insert`, `tab`, `space`, `left`, `right`, `up`, `down`,
`pageup`, `pagedown`, `home`, `end`, `comma`, `period`, `minus`, `equals`,
`lbracket`, `rbracket`, `semicolon`, `apostrophe`, `grave`, `slash`,
`backslash`, and `shift`, `ctrl`, `alt` alone. `cmd` is `ctrl`. These are the
names the editor's hotkey file and `actions` use, so a chord read from
`actions` can be pressed here.

A key press pushes what a real one does: the key's edge, its OSRS key state
and key event, and (with no Ctrl or Alt held) the character a US keyboard
types for it. So `key chord=a` with a field focused types an `a`, and with
nothing focused runs whatever the editor binds to `A`.

    -> {"id": 5, "verb": "key", "chord": "ctrl+z"}
    <- {"id": 5, "ok": true}

To hold a key across other verbs (the camera's flight, Space for the grab
pan): `key chord=w action=down`, then later `key chord=w action=up`.

### type

| Argument | Meaning |
| --- | --- |
| `text` | What to type. Required. |

Typed into whatever has the keyboard, one character a frame. Each character
is a typed-character event with no key, so typing never fires a hotkey. A
newline is the Return key and a tab the Tab key. Characters U+0020..U+00FF;
the editor's own fields keep only U+0020..U+007E of those.

    -> {"id": 6, "verb": "type", "text": "crate"}
    <- {"id": 6, "ok": true, "characters": 5, "focus": 211}

`focus` is the widget that has the keyboard after it (-1: none, so the text
went nowhere). To fill a field, `ui_set` is one call instead of three.

### shot

| Argument | Meaning |
| --- | --- |
| `path` | Where to write. Ends in `.png` or `.bmp`. Absolute, or relative to the client's working directory (the repository root under `start`). Required. |
| `rect` | `[x, y, w, h]` of the picture to keep. |

Writes the PRESENTED frame: the game area as the window shows it, after two
more frames have been drawn so the picture includes what the last request
caused. Replies once the file exists. The folder is made when it does not
exist (and the folders above it); one that cannot be made is refused at once,
by name:

    <- {"id": 7, "ok": false, "error": "the folder \"Q:/nowhere/shots\" does not exist and could not be made (No such file or directory): give a \"path\" in a folder this client can write"}

    -> {"id": 7, "verb": "shot", "path": "C:/tmp/editor.png"}
    <- {"id": 7, "ok": true, "path": "C:/tmp/editor.png", "w": 1600, "h": 900, "format": "png",
        "surface": {"w": 1600, "h": 900}, "frame": 1410}

When `w`, `h` equal `surface` (and no `rect` was given), a pixel of the
picture is a point of the surface. They differ when the window scales or
letterboxes the frame (interface scaling, a HighDPI display).

Which windows can: Windows with the software renderer (always); SDL with the
software renderer. A window that cannot capture what it presents (D3D9, an
SDL window presenting through OpenGL, a hidden or minimised window, a locked
desktop) is photographed by the renderer's own read-back instead: the frame
before it is placed or scaled, so the reply adds `"source": "renderer"`. A
`rect` or a `.bmp` path works there too: the read-back writes a PNG beside the
file (`<path>.readback.png`), the picture is cut and written from it, and that
PNG is removed. `path` must name a folder (an absolute path is safest).

### ui

The editor's chrome as data: every panel, and in it every widget with its id,
kind, label, value and box.

| Argument | Meaning |
| --- | --- |
| `panel` | Only panels this names: a title, a module name (`catalog`), or part of a title. |
| `text` | Only widgets that hold this text (label, value, tooltip, an option, a list row), and only panels that have one. |
| `visible_only` | `true`: leave out closed panels and widgets that are not on screen. |

Without arguments every panel is listed. A CLOSED panel is listed without its
widgets (there are dozens of them); name it with `panel` to see inside. In an
open panel, a widget that is not on screen is listed with `"visible": false`
and `"why"`, and has no `rect`.

    -> {"id": 8, "verb": "ui", "panel": "catalog", "visible_only": true}
    <- {"id": 8, "ok": true, "frame": 1502, "surface": {"w": 1600, "h": 900}, "focus": -1, "modal": -1,
        "pointer": [640, 410],
        "panels": [
          {"index": 14, "title": "Catalog", "module": "catalog", "style": "window", "visible": true,
           "rect": [1280, 44, 320, 420], "scroll": 0, "scroll_max": 180,
           "widgets": [
             {"id": 211, "kind": "textinput", "label": "Find", "text": "crate", "rect": [1286, 66, 300, 18]},
             {"id": 214, "kind": "vlist", "label": "\tname\t\tshapes\tid", "value": -1, "row_count": 37,
              "first": 0, "window": 12,
              "rows": [
                {"row": 0, "text": "-\tcrate\t\t10\t355", "rect": [1286, 108, 300, 15]},
                {"row": 1, "text": "-\tcrates\t\t10\t356", "rect": [1286, 123, 300, 15]}
              ],
              "rect": [1286, 88, 300, 202]},
             {"id": 228, "kind": "textinput", "label": "New name", "text": "", "rect": [1286, 300, 300, 18]},
             {"id": 230, "kind": "button", "label": "Copy to new", "rect": [1286, 322, 140, 18]}
           ]}
        ]}

Top level:

| Member | Meaning |
| --- | --- |
| `focus` | The widget with the keyboard, or -1. |
| `modal` | The panel index of an open dialog, or -1. While one is open it takes every press. |
| `pointer` | Where the chrome last saw the pointer. |
| `stale` | Present and `true` when a panel changed since the boxes were resolved; they move next frame. |
| `dropdown` | Present while a dropdown's list is open (below). |
| `minimenu` | Present while the right-click menu is open (below). |

A panel: `index`, `title`, `module` (the registry name the View menu and the
hotkeys use), `group` (for the frame of a tab group), `style` (`window`,
`menubar`, `toolbar`, `menu`), `visible`, `rect`, and when they apply
`collapsed`, `modal`, `maximised`, `scroll` / `scroll_max` (a panel that
scrolls), `tabs` / `active_tab` (a panel with a tab strip), `widgets`.

A widget: `id`, `kind`, `rect`, and what applies of:

| Member | Meaning |
| --- | --- |
| `label` | Its caption: what a person calls it, and what `label` arguments match. |
| `text` | Its value: a field's content, a key-value label's value, a dropdown's chosen option. |
| `value` | A number: a dropdown's chosen index, a slider's value, a list's selected row, a strip's active tab. |
| `checked` | A checkbox, radio, switch row, pressed icon button, selected tree row. |
| `disabled` | Present and `true` when it cannot be used now. |
| `focused` | Present and `true` when it has the keyboard. |
| `chord` | The hotkey it wears or its menu row names. |
| `tooltip` | Its hover text. |
| `visible`, `why` | `false` and one of `panel_closed`, `panel_collapsed`, `hidden`, `other_tab` (with `tab`), `scrolled_out`, `off_window` (past the window's edge: a panel taller or wider than the window that does not scroll; a person cannot press it, so `ui_click` refuses it too), `cut_off`. |

Kinds: `label` (with `style`: `heading`, `paragraph`, `key_value`, `progress`,
`error`), `button`, `iconbutton`, `menuitem`, `checkbox`, `radio`, `listrow`,
`textinput`, `textarea`, `colorpick`, `slider` (`min`, `max`, `step`),
`dropdown` and `menu` (`options`: the first 64 labels; `option_count` when
there are more; `open`), `tabstrip` (`tabs`: `[{tab, label, rect}]`), `tree`
(`depth`, `expander`: `leaf` / `closed` / `open`), `vlist` and `code`
(`row_count`, `first`, `window`, `rows`: `[{row, text, rect}]` for the rows on
screen; a row's cells are separated by tabs), `graph`, `custom`, `modelview`.

The open dropdown:

    "dropdown": {"widget": 240, "label": "Shape", "option_count": 23, "first": 0,
                 "rows": [{"option": 0, "label": "wall", "rect": [1290, 150, 120, 14]},
                          {"option": 1, "label": "wall decor", "rect": [1290, 170, 120, 14]}]}

It shows ten options from `first`. To reach another, turn the wheel over one
of its rows. A menu's rows carry `chord` when they name one, and `disabled`.

The right-click menu (the game's, and the editor's Select / Delete rows):

    "minimenu": {"visible": true, "rect": [600, 380, 150, 64],
                 "entries": [{"index": 0, "text": "Cancel", "rect": [600, 428, 150, 15]},
                             {"index": 1, "text": "Select Wall", "rect": [600, 413, 150, 15]}]}

### ui_click

Click something by what it is rather than where it is.

| Argument | Meaning |
| --- | --- |
| `widget` | A widget's `id`. |
| `label` | Or its caption (case aside). The whole caption is tried first, then a part of it. |
| `panel` | With `label`: only in the panel this names. |
| `tab` | With a tab strip: which tab (index). A tab's title also works as `label`. |
| `row` | With a list (`vlist`): which row (absolute index). |
| `option` | An option (index) of the OPEN dropdown. An option's label also works as `label`. |
| `menu` | A row (index) of the OPEN right-click menu. A row's text also works as `label`. |
| `button`, `mods` | As `mouse`. |
| `double` | `true`: click twice. |

What it does: if the widget's row is scrolled out of its panel, the panel is
scrolled to it (a list is scrolled to the row); the pointer goes to it; the
server checks that the chrome itself has that widget, row or option under the
pointer; then it presses and releases.

A `label` is looked for where a click would land: among the open dropdown's
rows first, then the open right-click menu's, then the tabs and widgets of the
open panels.

    -> {"id": 9, "verb": "ui_click", "label": "Copy to new", "panel": "Catalog"}
    <- {"id": 9, "ok": true, "clicked": "widget", "widget": 230, "x": 1356, "y": 331,
        "panel_open": true, "focus": -1, "frame": 1560}

("Copy to new" opens no dialog: it copies the picked record to the name in
the "New name" field above it, so fill that first with `ui_set label="New
name" panel=Catalog text=my_crate`, and read `editor.status` for what it
made.) A button that does open one says so:

    -> {"id": 9, "verb": "ui_click", "label": "New square..."}
    <- {"id": 9, "ok": true, "clicked": "widget", "widget": 41, "x": 60, "y": 31,
        "panel_open": true, "focus": 251, "dialog": "New square", "frame": 1570}

The reply says what was pressed (`clicked`: `widget`, `tab`, `row`, `option`,
`menu`; `widget`; `index`; the point) and what the chrome says of it after:
`checked`, `active_tab`, `value`, `text`, `panel_open`, `focus`, `dropdown`
(a list is now open), `dialog` (a dialog is now up).

Refusals name the cause:

    "2 things are labelled \"Find\" (textinput 211 \"Find\" in Catalog; textinput 402 \"Find\" in Squares): name one by \"widget\", or narrow it with \"panel\""
    "\"Teleport to selection\" is in the panel \"Live\", which is closed: open it first (the View menu, or its view.* action)"
    "\"Rotation\" is on the tab \"Locs\" of the panel \"Catalog\", which is not the tab showing: click that tab first"
    "button 230 \"Copy to new\" in Catalog was not clicked: at its point (1356, 331) the dialog \"Save changes?\" is open and takes every press until it is answered"
    "option 17 \"roof edge\" of the open list is outside the list's window (options 0..9 of 23 show): turn the wheel over the list to bring it in, then click it"

A label is read, not pressed: `ui_click` refuses one.

### ui_set

Put text in a field.

| Argument | Meaning |
| --- | --- |
| `text` | What it should hold. Required. `""` clears it. At most 191 characters, U+0020..U+007E (a `textarea` also takes newlines). |
| `widget` or `label` (with `panel`) | The field: a `textinput`, `textarea` or `colorpick`, or a `slider`. |
| `enter` | `false`: do not press Return after (default `true`). |

A `slider` takes a whole number in its `min`..`max`, snapped to its `step`,
and is set at once, as its arrow keys set it; the reply is `{widget, value}`
(the value it holds now). Out of range or not a number is refused.

    -> {"id": 9, "verb": "ui_set", "label": "Width (half tiles)", "panel": "Terrain", "text": "6"}
    <- {"id": 9, "ok": true, "widget": 93, "value": 6}

For a text field it clicks the field, checks the field took the keyboard, holds Backspace until
it is empty, types the text, checks the field holds exactly that, and presses
Return to commit. A `textarea` is not committed (Return is a new line there).

    -> {"id": 10, "verb": "ui_set", "label": "Find", "panel": "Catalog", "text": "crate"}
    <- {"id": 10, "ok": true, "clicked": "widget", "widget": 211, "x": 1511, "y": 75, "text": "crate",
        "panel_open": true, "focus": 211, "frame": 1622}

    <- {"id": 10, "ok": false, "error": "textinput 260 \"Height\" in Terrain holds \"12\" after typing \"12x\": the field refused or cut part of it, and it was not committed"}

### log

| Argument | Meaning |
| --- | --- |
| `source` | `"console"` (the editor's Output panel; the default in an editor), `"live"` (its build and live lines), `"chat"` (the chat box; the default in a game). |
| `since` | A `cursor` from an earlier reply: only lines after it. |
| `limit` | At most this many lines, the newest (default 200, 1..2000). |

    -> {"id": 11, "verb": "log", "since": 88}
    <- {"id": 11, "ok": true, "source": "console",
        "lines": ["editor: Save all (Ctrl+S)", "saved 2 documents"], "cursor": 90}

`lines` are oldest first. `cursor` goes back in as `since`. `dropped` is how
many lines after `since` are not in `lines` (older than the console keeps, 512
lines, or past `limit`). For `live` the cursor only says whether anything is
new: an unchanged cursor gets no lines, a changed one the newest `limit`.

### quit

| Argument | Meaning |
| --- | --- |
| `discard` | `true`: quit even with unsaved documents. |

Ends the client the way closing its window does, on the next frame, after this
reply is sent. Refused while documents are unsaved, unless `discard`.

    <- {"id": 12, "ok": false, "error": "2 open documents have unsaved edits: save first (action file.save_all), or pass \"discard\": true to quit without them"}

---

## Editor verbs

Only in an editor window. Elsewhere: `"not an editor window: ..."`.

### editor

No arguments. What a person reads off the status bar and the panels.

    -> {"id": 20, "verb": "editor"}
    <- {"id": 20, "ok": true, "panels_open": true, "tool": 8, "tool_name": "Place", "level": -1,
        "workspace": "build", "revconfig": "torirs", "revision": "osrs243",
        "content_root": "C:/repo/OSRS-Content/osrs-content", "writable": true,
        "world": "torirs", "world_kind": "own", "unsaved": 1,
        "squares_open": [{"x": 50, "z": 50, "unsaved": true}],
        "selection": {"locs": 1,
                      "first_loc": {"id": 355, "x": 3222, "z": 3218, "level": 0, "shape": 10, "rotation": 1},
                      "spawns": 0},
        "pick": {"kind": "loc", "id": 355, "name": "crate"},
        "hover_tile": [3224, 3219, 0],
        "world_rect": [34, 44, 1240, 700], "scene": {"x": 3168, "z": 3168, "size": 104},
        "camera": {"x": 3222, "z": 3218, "level": 0, "yaw": 0, "pitch": 383, "zoom": 2600},
        "status": "Placed loc 355 at 3222,3218 L0", "run": "idle", "live": "detached", "console_cursor": 91}

| Member | Meaning |
| --- | --- |
| `panels_open` | The editor's panels are showing (its toggle key hides them all). |
| `tool`, `tool_name` | The armed tool: what the next world click does. |
| `level` | The edit level: -1 is Auto (the plane under the pointer), 0..3 a pinned plane. |
| `workspace` | `build`, `terrain`, `script`, `playtest`. |
| `revconfig`, `revision`, `content_root` | The revconfig the editor server serves (FACT_WORLD) and its revision, and the content tree its saves write. Absent until the server has said. |
| `writable` | The server can save. When false, `read_only_reason` says why. |
| `world`, `world_kind` | The world saves go to: the pack revconfig's own name (`""` for none) and `own` (a world, writable), `frozen` (a labelled revision, `osrs243`/`osrs1`: client saves refused), `tree` (no pack revconfig: the tree's own files) or `unmade`. |
| `unsaved` | Open documents with edits no save has taken. |
| `squares_open` | The open map squares: `x`, `z` (square numbers: tile / 64), `storage` when not the content tree's `maps/`, `unsaved`. |
| `selection` | `locs` (count), `first_loc`, `tile` `[x, z, level]`, `rect` `[x0, z0, x1, z1, level]`, `spawns` (count). |
| `pick` | The catalog's pick, what Place stamps: `kind` (`loc`, `npc`, `obj`), `id`, `name`. |
| `hover_tile` | `[x, z, level]` under the pointer; absent when it is over no tile. |
| `world_rect` | The 3D view's box on the surface. All zero while the World panel is closed. |
| `scene` | The loaded scene: its south-west tile and its size in tiles. |
| `camera` | As the `camera` verb. |
| `status` | The status bar's sentence (for 6 s after it was said), else `""`. |
| `run` | `idle`, `running`, `done`, `stopped` (the last RUN failed; `run_message` says where), `not_applied` (a world's RUN built, but its game server applied nothing and must restart on the build: Restart world; the changes stay pending). |
| `live` | The live link: `detached`, `connecting`, `attached`, `failed` (`live_message` says why). |
| `console_cursor` | A `log` cursor for now. |

### revconfigs

No arguments. The revconfigs the editor server's tree holds (every
`pack/<name>/` with its `pack_revconfig_<name>.ini`), from REQ_REVCONFIG_LIST;
the reply waits for the server's answer (never the window).

    -> {"id": 21, "verb": "revconfigs"}
    <- {"id": 21, "ok": true, "open": "torirs",
        "revconfigs": [{"name": "osrs1", "kind": "frozen", "revision": "osrs1"},
                       {"name": "osrs243", "kind": "frozen", "revision": "osrs243"},
                       {"name": "torirs", "kind": "own", "revision": "osrs243"},
                       {"name": "torirs_extras", "kind": "own", "revision": "osrs243"}]}

`kind` is `own` (the revconfig's own folders, writable) or `frozen` (a
labelled revision: its client side opens read-only).

### open_revconfig

`name` (required), `discard` (default false). File > Open revconfig: this
session ends (its game server and the play clients it started stop, unless
another window is in the session) and the editor starts again on `name`. With
unsaved documents it is refused, naming how many, unless `discard=true` (the
save guard's Don't save). The window is a new process on the same port file:
start the agent again on it. It opens with the camera, squares and documents
the old window had open (where `name` has them).

    -> {"id": 22, "verb": "open_revconfig", "name": "torirs_extras"}
    <- {"id": 22, "ok": true, "opening": "torirs_extras", "note": "this session ends: ..."}

### new_revconfig, new_revconfig_from

| Argument | Meaning |
| --- | --- |
| `name` | Typed into the modal's Name; the editor server checks it. |
| `revision` | `new_revconfig` only: the revision (default the tree's; another is refused). |
| `from` | `new_revconfig_from` only: the revconfig copied (default the open one). |
| `create` | `true`: press Create once the name is checked and free. |

File > New revconfig... / New revconfig from... (docs/MAPED_SESSIONS.md,
"New, New from, Open"). The reply waits for the server's verdict on the name
and answers the modal's state; with `create=true` the server starts
`tools/revconfig_new.py` and the window opens the result when it is made (a
new process: start the agent again on the new window's port file).

    -> {"id": 23, "verb": "new_revconfig_from", "name": "rn_probe", "create": true}
    <- {"id": 23, "ok": true, "shown": true, "mode": "new_from", "name": "rn_probe", "base": "torirs",
        "name_checked": true, "name_ok": true, "name_reason": "", "can_create": false, "creating": true,
        "job_state": "running", "job_kind": "create", "job_summary": "making rn_probe from torirs", "note": "..."}
    -> {"id": 24, "verb": "new_revconfig", "name": "osrs244"}
    <- {"id": 24, "ok": true, ..., "name_ok": false,
        "name_reason": "'osrs244' is osrs<number>, the form of a labelled revision (Jagex's cache)", ...}

A refused name is still `ok: true` (the modal shows the reason); `create=true`
with a refused name is `ok: false` with the reason.

### revconfig_new_state

No arguments. The New modal as `new_revconfig` answers it: follow a
creation with it (`job_state` `running`, then `done` or `failed` with
`job_summary` the tool's sentence or refusal).

### changes

No arguments. File > Changes...: reads git status again and answers when it
is in.

    -> {"id": 25, "verb": "changes"}
    <- {"id": 25, "ok": true, "world": "rn_probe", "state": "ready", "note": "", "more": 0,
        "files": [{"path": "maps/rn_probe/m50_50.jm2", "repo": "content", "group": "maps", "git": " M",
                   "unsubmitted": true},
                  {"path": "revconfig/rn_probe/client_revconfig_rn_probe.ini", "repo": "main",
                   "group": "pack", "git": "??", "unsubmitted": true}]}

`state` is `unavailable` (with `note`) when the server has no git or the tree
is no git checkout. Hotkey actions: `file.new_revconfig`,
`file.new_revconfig_from`, `file.changes`.

Tiles are absolute world tiles everywhere in this API.

### actions

| Argument | Meaning |
| --- | --- |
| `text` | Only actions whose id, name or group holds this (case matters). |

Every hotkey action: every menu row, tool, brush control, level button, camera
move and View-menu panel the keyboard can reach.

    -> {"id": 21, "verb": "actions", "text": "file."}
    <- {"id": 21, "ok": true, "actions": [
         {"id": "file.new", "group": "File", "name": "New square...", "chords": ["ctrl+n"], "enabled": true},
         {"id": "file.save_all", "group": "File", "name": "Save all", "chords": ["ctrl+s"], "enabled": true},
         {"id": "file.close", "group": "File", "name": "Close editor", "chords": [], "enabled": true},
         {"id": "file.run", "group": "File", "name": "Run (save, build, reload)", "chords": ["ctrl+return"],
          "enabled": true}]}

`chords` are the live bindings in `key`'s spelling (empty when unbound).
`enabled` is whether the chord would fire NOW: the action lives in a context
that is live (a loc is selected, the pointer is over the World, a rectangle is
held). `held: true` marks a key held over the World (the camera's flight, the
click accelerators): use `key action=down` / `up` for those, not `action`.

### action

| Argument | Meaning |
| --- | --- |
| `action` | An action's `id` from `actions` (`"file.save_all"`). Required. Named `action`, not `id`, because a request's `id` is the protocol's own. |

Runs it the way the command palette's row does (Ctrl+K, type its name, Enter):
where the menu bar would, or, for the ones only the app can perform (the
camera, the eyedroppers, Paste at the hovered tile), by the app's key
dispatcher on its next frame. It runs whatever `enabled` says. Replies two
frames later with what the editor said.

    -> {"id": 22, "verb": "action", "action": "file.save_all"}
    <- {"id": 22, "ok": true, "action": "file.save_all", "name": "Save all", "by": "editor",
        "status": "", "lines": ["saved m50_50 (map, locs)"], "console_cursor": 93}

    -> {"id": 23, "verb": "action", "action": "level.above"}
    <- {"id": 23, "ok": true, "action": "level.above", "name": "Show above", "by": "editor",
        "status": "Show above refused: it needs a pinned level (Alt+0..3)",
        "lines": ["Show above refused: it needs a pinned level (Alt+0..3)"], "console_cursor": 94}

`by` is who ran it: `editor` (the panels, at once) or `app` (the ones that
need the world under the pointer, a frame later).

`ok` means the action was run, not that it did what you hoped: read `status`
and `lines`. An action that works on what is under the pointer (Paste, the
eyedroppers, Place here) reads the real hover, so put the pointer there first
(`tile_to_screen`, then `mouse action=move`). The editor's panels must be open.
A side effect of an `app` one: the keyboard focus a field had is dropped.

### tile_to_screen

| Argument | Meaning |
| --- | --- |
| `x`, `z` | The tile. Required. |
| `level` | 0..3 (default: the pinned level, else 0). |
| `height` | 0..4096 fine units above the ground (128 a tile, default 0): the point of something standing on the tile. |

Where the tile's centre is on the surface, on that level's ground (or
`height` above it). It also answers in a GAME window, the play client
included, over its 3D view: there a tile outside the scene the player has
loaded is refused. To use a loc in the game, right-click its tile's point;
when the menu shows only "Walk here" the ground point missed the loc's
model, so ask again with `height=60` (a chest, a churn) or more.

    -> {"id": 24, "verb": "tile_to_screen", "x": 3222, "z": 3218}
    <- {"id": 24, "ok": true, "x": 640, "y": 410, "visible": true, "level": 0}

    <- {"id": 24, "ok": true, "x": 1420, "y": 96, "visible": false, "why": "covered", "level": 0}

`why`: `behind_camera`, `off_view` (outside the World panel), `covered` (under
a panel drawn over the World), `scene_edge` (the loaded scene's first row or
column, which is not placed). A tile outside the loaded scene is `ok: false`,
naming the square to open.

### screen_to_tile

| Argument | Meaning |
| --- | --- |
| `x`, `y` | A point of the World view. Required. |

The tile the editor hovers there: the same answer its status bar and its tools
use, on the pinned plane when a level is pinned. It MOVES THE POINTER to the
point and reads the hover three frames later.

    -> {"id": 25, "verb": "screen_to_tile", "x": 640, "y": 410}
    <- {"id": 25, "ok": true, "x": 3222, "z": 3218, "level": 0}

### world_click

| Argument | Meaning |
| --- | --- |
| `x`, `z` | The tile. Required. |
| `level` | 0..3 (default: the pinned level, else 0). |
| `button`, `mods` | As `mouse`. |
| `force` | `true`: click the tile's point even when the editor hovers another tile there. |

Clicks the tile with whatever tool is armed. The pointer goes to the tile's
point; the server waits for the editor's hover; the press goes down only when
the editor hovers THAT tile on THAT level.

    -> {"id": 26, "verb": "world_click", "x": 3222, "z": 3218}
    <- {"id": 26, "ok": true, "tile": [3222, 3218, 0], "x": 640, "y": 410,
        "status": "Placed loc 355 at 3222,3218 L0", "lines": ["Placed loc 355 at 3222,3218 L0"],
        "locs_selected": 0}

    <- {"id": 26, "ok": false, "error": "tile 3222,3218 level 1 was not clicked: the pointer at its point (640, 372) is on tile 3222,3220 level 0 -- something nearer the camera is in front, or the edit level is another; pin the level (action level.pin1), move the camera, or pass \"force\": true to click the point anyway"}

A right click opens the menu: the reply carries `"minimenu": true`, `ui` lists
its entries, and `ui_click` with the row's text presses one.

### camera

| Argument | Meaning |
| --- | --- |
| `x`, `z` | The tile to look at (together). |
| `level` | The plane that tile is on, 0..3. |
| `yaw` | 0..2047, a full turn. |
| `pitch` | Clamped to what the view allows. |
| `zoom` | The eye's distance from the tile, in fine units (128 a tile), 64..100000. |

With no arguments it reads the pose. With any, it changes those parts and
answers the pose as it landed.

    -> {"id": 27, "verb": "camera", "x": 3222, "z": 3218, "zoom": 1800}
    <- {"id": 27, "ok": true, "camera": {"x": 3222, "z": 3218, "level": 0, "yaw": 0, "pitch": 383, "zoom": 1800}}

A tile outside the loaded scene is refused, naming the square to open first.

### preview_view

The Preview panel's model camera, as data. No arguments: the pose is moved by
the pointer, as a person moves it (`drag ... button=middle` orbits,
`mods=shift` with it slides the model, `wheel` zooms, `scroll` orbits,
`pinch` zooms, `mouse ... button=middle action=double` frames it again).

    -> {"id": 30, "verb": "preview_view"}
    <- {"id": 30, "ok": true, "open": true, "well": [1255, 535, 338, 242], "middle": [1424, 656],
        "pictured": true, "yaw": 300, "pitch": 160, "zoom": 909, "pan": [0, 0], "fit_pending": false}

`well` and `middle` are surface px (absent while the panel is closed); `yaw`
0..2047; `pitch` signed, + looking down, held inside +-480; `zoom` the eye's
distance; `pan` the model's offset from the well's middle in well px.

### view

The shared view state (src/editor/editor_view_state.h): what every view of
the session draws. One state-store key, `TORIRSMAPED_STATE_VIEW_STATE` (30),
carries it between windows; this verb writes it through the same single
writer a menu row or a hotkey uses (`EditorViewStateLink_Set`), and the
window publishes it on its next frame.

| Argument | Meaning |
| --- | --- |
| `level_mode` | `all`, `active_only`, `active_and_below`, `as_in_game` (the client's roof rule from the focus tile). |
| `roof_mode` | `shown`, `hidden_above` (nothing above the active level), `as_in_game`. |
| `active_level` | 0..3. |
| `layer`, `on` | A layer by name and `true` / `false` (no `on`: toggle). Names: `terrain`, `locs`, `npcs`, `objs`, `collision` (the master switch), `tile_grid`, `chunk_grid`, `coll_walk_walls`, `coll_walk_locs`, `coll_walk_floor`, `coll_proj_walls`, `coll_proj_locs`, `coll_sight`, `coll_tile_flags`, and the reserved `halted_zones`, `waiting_changes` (carried, drawn by nothing yet). |
| `grouped` | `false` leaves the session's group (this window's state is its own), `true` rejoins and takes the group's. |
| `open_squares` | `x0,z0,x1,z1` (square numbers, at most 4x4): add those squares to the open window. Open one per call and `wait` between: two adds in one frame race the world load. |

With no arguments it reads the state.

    -> {"id": 28, "verb": "view", "layer": "collision", "on": true}
    <- {"id": 28, "ok": true, "focus": [3214, 3220], "footprint_chunks": [397, 397, 405, 405],
        "active_level": 0, "level_mode": "all", "roof_mode": "shown", "layer_bits": 927,
        "layers": ["terrain", "locs", "npcs", "objs", "collision", "coll_walk_walls", "coll_walk_locs",
        "coll_walk_floor"], "follow": true, "grouped": true, "serial": 3, "publishes": 2, "adopted": 0,
        "roof_top": 3, "level_mask": 15}

`focus` is the tile under the World camera's centre; `footprint_chunks` the
8x8-tile chunks (`tile >> 3`) the painter's draw box covers, inclusive.
`roof_top` is the client's roof rule evaluated now (3 = nothing removed) and
`level_mask` the planes the World view draws (bit n = plane n).

### collision

"Why is this tile blocked", as data: the inspector the World view's readout
shows (Alt+C), for any loaded tile.

| Argument | Meaning |
| --- | --- |
| `x`, `z` | The tile (absolute). |
| `level` | The drawn and collision level asked about; default the view's active level. |
| `action` | `toggle_block` (the Block setting of the cache level drawn there: one undoable tile edit), `select_loc`, `open_record` (contributor `index`, default 0). |
| `index` | Which contributor `select_loc` / `open_record` acts on. |

The reply: `flags` (the collision word), `explained` (the bits the contributors
and the terrain account for), `unexplained` (the set bits of the map's own,
`COLL_FLAG_BOUNDS`, nothing listed accounts for: shown, never dropped),
`window_edge` (the tile is on the loaded window's outer ring, which holds
collision_map_reset's sentinel, not the map: `unexplained` is 0 there and the
view does not draw it), `records_loading` (locs within reach whose record, or
var-driven child's, the client had not got resident: asked for, so ask again;
while it is not 0 an unexplained bit may be theirs), `link_below`, `settings_by_cache_level`,
`drawn_level_by_cache_level`, `collision_level_by_cache_level` (-1: none; on a
bridge column cache 1 is drawn and collides on 0), `cache_level`,
`terrain_block_cache_levels` (bit c: cache level c's Block setting lands
here), `contributors` (each loc whose stamp reaches the tile: `loc_id`,
`resolved_id` (the child a var-driven loc collides as; its own id for a plain
loc; `blockwalk`, `blockrange`, `active` are that record's), `name`, `at`, `shape`, `rotation`, `size_x`, `size_z`, `blockwalk`,
`blockrange`, `active`, `breakroutefinding` -1 because the client's record
does not carry it, `bridge_shifted`, `collision_level`, `bits`), the tile's
square's counts per layer twice (`square_counts_raster`, from the raster the
view draws, and `square_counts_direct`, the collision map read through
collision_map.h's masks: they must be equal; order walk walls, walk locs,
walk floor, projectile walls, projectile locs, sight, tile flags), and
`overlay`: what the last frame drew (`items`, `fills`, `strokes`, `rasters`,
`truncated` past the layers' 1,500-item share of the overlay stage,
`frame_us`, `raster_builds`, `readout_tile`). With `action`, `done` and
`message` say what happened.

    -> {"id": 29, "verb": "collision", "x": 3212, "z": 3232}
    <- {"id": 29, "ok": true, "tile": [3212, 3232, 0], "flags": 131328, "explained": 131328,
        "link_below": false, "contributors": [{"loc_id": 1278, "name": "Tree", "at": [3212, 3232, 0],
        "shape": 10, "rotation": 2, "size_x": 2, "size_z": 2, "blockwalk": 2, "blockrange": 1, "active": 1,
        "breakroutefinding": -1, "bridge_shifted": false, "collision_level": 0, "bits": 131328}], ...}

Not built: the server's collision (ROOF, occupancy) and the editor-vs-server
difference need a control-link snapshot; `EDITOR_COLL_SOURCE_SERVER` in
editor_collision_view.h is the hook.

---

## Link verbs

Editor links and jump to definition (the Triggers panel's Links section and
the hotkeys Ctrl+Alt+E, Ctrl+Shift+E, Alt+D, Alt+S, Ctrl+Alt+T,
Ctrl+Shift+Q; docs/MAPED_HOTKEYS.md "Links"). Every lookup searches only
what the open world compiles (`pack/<world>/script.packsources`, its record and
spawn roots: `ToriRSMapEd_CompileSetLoad` in
src/torirsmaped/torirs_maped_links.h). The subject is `entity=<type>:<name>`
(`npc:hans`, `loc:poordoor`, `obj:coins`, `com:<interface>:<component>`),
`tile=x,z,level`, or with neither the editor's selection. `category=` names
the entity's category when the catalog does not know it (it is read off the
merged record otherwise). `dry_run=true` answers what would be opened or
written, with the command line, and starts and writes nothing.

A row is `{header, path, line, tier, origin, effective, note}`: `tier` is
`specific` (`[t,name]`), `category` (`[t,_category]`), `global` (`[t,_]`)
or `mention` (a config block, a spawn row, a coordinate literal); `origin` is
whose the row's file is, by the save's one path rule (src/editor/
editor_worldfile.h Editor_WorldFileInPlace): `own` (in the world's place:
written in place, even when other worlds' lists name it, and they get the
change; on a labelled revision every file it lists), `official` (the
revision's file) or `inherited` (in another world's place, as torirs's files
are seen from torirs_extras: a save or Make this world's own file gives the
world a file of its own); `effective` is
the handler the engine runs for that trigger (SSVM_ProviderGetByTrigger's
order; `opheldu` never asks `[opheldu,_]`), the rest are shadowed. Config
rows carry `config_rank`, by the same rule: 1 the world's own record (a file
in its place), 2 its own server section, 3 another world's file (a save gives
the world a file of its own), 4 the revision's record (its home, shared by
every world on the revision), 5 generated (no record is any more: the layers
are folded into the homes, docs/ORGANIZE.md).

### links
`links entity=npc:hans` -> `{world, entity, category, triggers: [rows],
configs: [rows], spawns: [rows]}`. `links tile=3222,3218,0` -> the tile's
rows (as `what_is_here`). Nothing is opened.

### open_trigger, open_config, open_spawn
`open_trigger entity=loc:poordoor dry_run=true` ->
`{done, status, world, target, target_line, command, rows}`. One effective
handler opens at its header line; several fill the Triggers panel's Links
list (effective first) and `row=<n>` opens the n-th. `open_config` opens the
best `[name]` line; `open_spawn` the `.spawn` row (the one on `tile` first).

### what_is_here
`what_is_here tile=3113,3337,0` -> the `[zone,...]`/`[zoneexit,...]` triggers
of the tile's 8x8 chunk, `[mapzone,...]`/`[mapzoneexit,...]` of its square,
coordinate literals in the world's scripts and record files naming the tile
(`tile literal`), its chunk or its square, and the spawn rows on it. The
Triggers panel's Links list shows them. Coordinates computed at run time
(`movecoord`, `inzone` boxes) cannot be found.

### add_trigger
`add_trigger entity=npc:tanner trigger=opnpc3 dry_run=true` ->
`{rule, target, header, note, copy_of}`: where the header would go, by the
first rule that matches: 1 the entity's triggers already in a file of the
world's own (one in its place); 2 the world's own record -> its feature's scripts/ (the feature from
the record's file: configs/torirs/thistle.npc -> server/scripts/torirs/thistle/);
3 an official entity with no `[trigger,name]` -> server/scripts/<world>/<feature>/scripts/<feature>.rs2
(`feature=` picks it; the note says when it overrides a category); 4 an
official entity that has one -> refused, `copy_of` names the file to Make
this world's own file of; 5 `quest=<q>` with no entity ->
server/scripts/<world>/quests/quest_<q>/. On a labelled revision the note
says every world on it compiles the file. Without `dry_run` the header and
its starter body are appended through the document (one undo step) and
saved, then opened at the header line (Open in editor saves first). `trigger` defaults to
the type's first op.

### make_copy
`make_copy entity=npc:tanner dry_run=true` (or `file=<.rs2>`) ->
`{official, copy, rows}`. The button is Make this world's own file: it makes
the world a file of its own from an `.rs2` it compiles that is in another
world's place (the revision's, or another world's: Editor_WorldFileInPlace;
one in the world's place is its own and is edited, whoever else's lists
name it). The path comes from src/editor/editor_worldfile.h
(Editor_WorldFileNew, the one place that knows the layout): the file's place
in the world's tree (server/scripts/osrs243/areas/area_alkharid/scripts/
tanner.rs2 -> server/scripts/torirs/areas/area_alkharid/scripts/tanner.rs2);
when that is the file itself or is taken by a file no list names,
`<stem>_<world>.<ext>` beside it. The server is told "this new file is made
from that one" (links op MAKE_COPY, never worked out from a folder); the
save that creates the file puts its line in pack/<world>/script.packsources
in place of the other file's, under a provenance note (read only to draw the
arrow and say "changed upstream"):

    // version of server/scripts/osrs243/areas/area_alkharid/scripts/tanner.rs2 hash da5eff15e53177f9
    server/scripts/torirs/areas/area_alkharid/scripts/tanner.rs2

`hash` is the other file's FNV-1a 64 when the world's file was made: the
Triggers panel says when that file has changed since. The bytes go in
through the document (one undo step), then the world's file is saved and
opened at the same line (the user's editor reads the disk). On the web it
stays unsaved: the Script panel opens the server's document. When the list
already names the world's own file, it opens. Refused: a labelled revision
(its scripts are its own), a `.spawn`, a file that is not `.rs2`, a file in
the world's place, and a file the world does not compile. A path taken by a
file the saved list does not name is passed over for the next.

### open_quest
`open_quest dry_run=true`: the active quest's script (New quest, or Show:
File on a quest folder, sets it).

### external_editor
`external_editor` -> `{source: environment|preference|default, template,
preset, who}`. `preset=zed` (vscode, zed, jetbrains, sublime, neovim,
notepadpp) or `command="<template>"` chooses it and saves it in
editor_prefs.ini; TORIRS_EDITOR_OPEN_CMD, when set, still wins and `source`
says so. `test=true` opens OSRS-Content's README.md (on a session, which mirrors only the
content root, the root's meta.ini) at line 1 and answers the
`command` it ran (`dry_run=true`: only the command). Placeholders: `{path}`,
`{line}`, `{col}`, `{folder}`. Under WSL a template that starts a `.exe` is
handed the path resolved through symlinks and converted by `wslpath -w`.

**An agent session starts nothing until this verb arms it.** A client started
with `--agent-port` (or `TORIRS_AGENT_PORT`), or with
`TORIRS_MAPED_NO_EXTERNAL_EDITOR=1`, holds every launch: Open in editor (the
link verbs, the Triggers panel, the hotkeys), the file manager and the diff
tool build their command line, answer it as `command` with `held: true`, log
`editor: not started (an agent session: ...): <command>`, and start nothing --
a fresh settings folder defaults to VS Code, and a saved preference does not
count. `external_editor preset=...` or `command=...` in THIS session is the only
thing that arms Open in editor (the reply's `held` turns false); the file
manager and the diff tool stay held unless `TORIRS_EDITOR_REVEAL_CMD` /
`TORIRS_EDITOR_DIFF_CMD` is set. A person's interactive start is unchanged.
Still set a logger as your first call: `external_editor command="<logger> {path}:{line}"`.

### minimap

The Minimap view (View > Minimap; src/editor/editor_minimap.h) as data: the
client's own minimap of the loaded window at the view state's active level,
baked without a player through the function the game's minimap bakes with
(app_minimap_bake_level), the World view's footprint and focus over it, and
its edits.

| Argument | Meaning |
| --- | --- |
| `open` | Show (true) or hide (false) the panel. |
| `follow` | The view state's Follow: on, the well scrolls to keep the footprint in view; off, it stays where it is put. |
| `tool` | `look`, `paint`, `icon` or `recolour`: what a press in the well does. |
| `zoom` | Well pixels a tile, 1..16. |
| `center` | `[x, z]`: the tile the well is centred on (with Follow on, it moves again once the footprint leaves the well). |
| `hashes` | true: also bake the level afresh as the game would and compare. |

The reply: `open`, `tool`, `follow`, `level`, `focus`, `footprint_chunks`,
`footprint_in_view`, `zoom`, `center_x`, `center_z`, `visible_tiles`
(x0, z0, x1, z1), `window` (base x, base z, size), `blocks` (the 64-tile
pictures), `icon_count` and `icons` (`[x, z, level, loc, mapelement]` of the
open squares' marker locs: shape 22 whose type has `mapfunction=`, drawn on
the tile they stand on; the game nudges each up to 3 tiles off it),
`icons_loading`, `icon_loc` (the chosen marker), `not_on_world_map` (squares
edited this session: the world map is not regenerated from edits),
`labelled_revision`, `reach` (the sentence the panel shows for the armed
tool or the last edit), `panel_us` (the panel's tick), `last_frame_us`, and
`bake`: `full_bakes`, `tiles_redrawn` (dirty tiles redrawn alone after an
edit), `pictures_composed`, `bake_us`, `blocks_us`, and with `hashes`
`view_hash` (FNV-1a of the kept, partly redrawn bake), `client_bake_hash` (a
fresh bake of the level) and `equal`.

Levels and roofs: the client's minimap is one plane, so the view bakes the
active level (VisBelow holes and bridge decks as the client composes them);
the level mode and roof mode do not change it, and roofs never draw on it.

### minimap_click

A press on absolute tile `x`, `z` with the armed tool, as a click in the well
does. `look` writes the view state's focus there, and the World view moves
its camera to a focus it did not write (any window's, through the relay).
`dry_run` says what it would do. The reply: `message`, `result` (the count,
0 nothing, -1 refused), `refused`, `unsaved`, and `minimap` as above.

### minimap_paint

Paint the Palette's floor picks (Pick underlay / Pick overlay) on the `w` x
`h` tiles (default 1 x 1, at most 64 tiles in total) from `x`, `z` at the active level: TILE
commands on the squares' `.jm2`, one undo step. Reach: those tiles; live on
RUN. `dry_run` states the kind and reach only. A drag of the Paint tool in
the well is one undo step too.

### minimap_icon

Place marker loc `loc` (a loc type with `mapfunction=`; default the chosen
one, else the Catalog's pick) as a map icon at `x`, `z` on the active level:
a shape-22 ground decoration placed in the square's `.jl2` (the normal place
command: it is selected, and Delete selection removes it). Reach: that tile;
live on RUN. A loc without `mapfunction=` is refused with the reason.

### minimap_recolour

The floor at `x`, `z` on the active level and what recolouring it reaches:
an underlay's `colour=` or an overlay's `blendcolour=` in the record's file
(or the world's own file made from it), the count of tiles in the loaded window that use it, "and every
other tile of this world that uses it", and that floor records need a server
restart. `dry_run` defaults to true. `dry_run=false` WRITES it: `colour`
(`#rrggbb`; default the panel's "minimap colour" field) as one CFG_FIELD on
`underlay:<name>` / `overlay:<name>` (the name from pack/<world>/<type>.pack, else
the revision's index, else `<type>_<id>`), the Palette's record-edit path:
on Save, the record's file in place when it is in the world's place (other
worlds whose lists name it get the change), else a new file of the world's
own in its place with that file's blocks (editor_worldfile.h
Editor_WorldFileNew), named in its list under a `// version of` note in
place of that file (the other world's file and lists never change), one
undo step.
#000000 is refused for an underlay (the client reads it as none).

### minimap_mapscene

Scenery symbol: `mapscene=` of loc type `loc` (default: the selected loc's
type) to `mapscene` (-1: `default`, none), in the loc record's file or the
world's own file made from it (as minimap_recolour); the reply's message states the reach (the placements of that type in
the loaded window and every other one in the world; loc records reload live
on RUN). `dry_run` defaults to true.

### minimap_new_icon

New icon type: Copy to new of marker loc `from` (default: the one chosen in
the icon chooser) as `name` (a-z 0-9 _), then `mapfunction=` `element`
(default: the marker's own), which must be an existing mapelement: a new
mapelement is refused (the server will not SAVE_AS one), with the reason.
One undo step for the copy and the field.

### minimap_icons

The icon chooser: the loc types with `mapfunction=` (the catalog's: ten
queries, `mapfunction=0*` .. `9*`), as `rows` of `{loc, mapelement, name}`
(the first 32 matching `find`, a case-insensitive substring of the name,
`#<loc>` or `e<mapelement>`), `total`, `matched`, `pending` (queries still
out: ask again). `pick=<n>` chooses the n-th matching row as the marker Place
icon places, arms Place icon, and answers it in `picked`.

On a labelled revision every minimap edit is refused with the reason and the
New from... hint.

## Import a chunk

Another world's map, feature by feature, into the open world (Edit > Import
chunk..., design "Importing a chunk from another revconfig"; the rules are in
the editor docs' "Importing a chunk"). The server plans and applies it (REQ_IMPORT);
these verbs wait for its answer frame by frame, and the Import chunk panel
shows the same request and answer. An older server answers "the editor server
is older than this window and cannot import".

Arguments, shared by the three verbs:

- `source` (required): the world to copy from, any `pack/<name>/` (a labelled
  revision such as `osrs243` is a fine source; it is only read).
- `square=m50_50` (the whole square), or `x0 z0 x1 z1`: absolute tiles, the
  end excluded. Not snapped: the panel snaps to whole zones, the verbs send
  what they are given.
- `levels`: `0`, `0,1` ... (default all four).
- `dx dz`: the offset in tiles, whole zones (multiples of 8; default 0,0).
- `features`: `heights,floors,settings,locs,npcs,objs` or `all` (default all).
- `add`: the features whose merge rule is ADD (`locs,npcs`); the rest of
  locs, npcs and objs REPLACE. Terrain features always replace the tiles.
- `records`: `copy|keep|skip`, the choice for every record problem not named
  in `choice` (default: copy what is missing, keep what differs).
- `choice=<type>:<name>=<copy|keep|skip>`, comma separated
  (`loc:rs2012_table=skip,npc:guard=keep`).
- `hash` (import_apply): the `plan_hash` the plan answered; default the last
  plan's. The server refuses when the plan it computes now differs.

### import_plan

Nothing changes. The reply: `done` (the status is OK), `status`, `op`,
`sentence`, `plan_hash`, `commands` (edits the apply would make), `counts`
(per feature `{feature, added, replaced, removed, dropped}`), `problems`
(`{kind, type, name, text, count, choice, choices}`: record missing / record
differs with their choices, floor missing, overlap, straddles the edge,
source unreadable, target frozen, refused, note), `squares` (the destination
squares) and `text` (the plan as lines, for a log).

### import_apply

The same request, applied as ONE undo step (`undo` reverts it whole, `redo`
puts it back); nothing is written until `save`. The reply is import_plan's,
with `op` "apply" and a sentence naming what was imported.

### import_open

Opens Edit > Import chunk...; with a `source`, its fields are filled from the
arguments first. Asks nothing.

## Game verbs

They answer in any window that is in the game: a client started on its own,
an editor window, and the play client an editor's RUN starts (next section).

### game

| Argument | Meaning |
| --- | --- |
| `chat_lines` | How many of the newest chat lines (default 10, 0..100). |

    -> {"id": 30, "verb": "game"}
    <- {"id": 30, "ok": true, "logged_in": true, "screen": "game", "connected": true,
        "player": {"name": "asdf", "x": 3222, "z": 3218, "level": 0, "instance": false, "idle": true},
        "minimenu": {"visible": false},
        "chat": [{"type": 0, "text": "Welcome to RuneScape."}], "chat_cursor": 1,
        "dialog": {"title": "Select an Option", "options": ["Yes.", "No."]},
        "page": {"kind": "npc", "speaker": "Hans", "text": "Hello. What are you doing here?",
                 "continue": "Click here to continue"}}

| Member | Meaning |
| --- | --- |
| `logged_in` | A session is up and the gameframe is showing. |
| `screen` | `boot`, `title`, `connecting`, `game`. |
| `player` | Absent until the local player has spawned. `x`, `z` are the server's tile; `walking_to` is where the walk in progress ends. `instance` is `true` while the tile is in the server's map-instance pool (map square x >= 100, tile x >= 6400): the player stands in a runtime copy, not on the real map. |
| `minimenu` | As in `ui`. |
| `chat` | Oldest first. `log source=chat since=<chat_cursor>` continues from here. |
| `dialog` | Present while a dialogue's menu is up: its `title` and its `options`. |
| `page` | Present while the chat box shows a page of dialogue: `kind` (`npc`, `player`, `mesbox`, `objbox`), `speaker` (the name over an npc's or the player's line, a titled message box's title), `text` (what it says, on one line: a `<br>` reads as a space, other tags are dropped), and `continue` (the line that goes on, "Click here to continue", when the page has one). |

To press things in the game, use `mouse`, `key`, `ui_click` with `menu` or a
menu row's text, and `npc_click`. To go on from a `page`, press Space
(`key chord=space`), as a player does. To say something, use `chat`.

### chat

| Argument | Meaning |
| --- | --- |
| `text` | The line: what to say, or `::` and a cheat (`::tele 0_50_50_22_18`). Required. At most 500 bytes. |

Says the line the way the chat box's Enter does, without typing it: a line
that starts `::` goes to the server as a cheat (the rest of the line), any
other as public chat. Refused when the client is not in the game.

    -> {"id": 33, "verb": "chat", "text": "::tele 0_50_50_22_18"}
    <- {"id": 33, "ok": true, "sent": "cheat", "text": "tele 0_50_50_22_18", "chat_cursor": 14}

    <- {"id": 33, "ok": false, "error": "this client is not in the game (its screen is \"title\"): nothing would hear the line"}

The line leaves with that frame's packets; what the server does with it shows
a tick or two later (`game.player`, and `log source=chat since=<chat_cursor>`
for what it said). A cheat the server does not know says so in chat, or says
nothing: read the session's `[debugproc,...]` scripts for the ones it has.

`type` is still how a FIELD of the game is filled (a "Enter amount" prompt, a
search box): it types where the game's keyboard focus is. Typed into the chat
box (`type text="::telehere\n"`) a line is said only while nothing else has
the keys -- its reply's `"focus": -1` -- and a dialogue page, a prompt or a
focused field takes them first, silently. `chat` does not depend on focus:
use it to say a line or run a cheat.

### npcs

| Argument | Meaning |
| --- | --- |
| `name` | Only npcs whose name holds this (letter case aside). |
| `npc_id` | Only npcs of this type. (`id` is the request's own number, so the type is `npc_id`.) |
| `limit` | Most rows to give (default 64, 1..512). |

The npcs the client has been sent, each where it is now.

    -> {"id": 31, "verb": "npcs", "name": "pip"}
    <- {"id": 31, "ok": true, "count": 1, "npcs": [
         {"slot": 12, "id": 27410, "name": "Pip", "x": 4534, "z": 3927, "level": 0,
          "screen": [612, 344], "visible": true, "ops": ["Talk-to"]}]}

| Member | Meaning |
| --- | --- |
| `slot` | The server's slot for this copy: what tells two npcs of one type apart. |
| `id` | Its type as this client shows it (a quest form of a multi-form npc is the form). |
| `x`, `z`, `level` | Its tile. |
| `screen` | Where its body is drawn this frame. Absent when that is outside the World view. |
| `visible` | `screen` is there and nothing is drawn over it: no window of the client's, and none of the game's interfaces (the play client's chat box and side panel lie over its 3D view; a body drawn under them is not `visible`, and `npc_click` passes it by). |
| `ops` | Its menu options, as the right-click menu will list them. |
| `count` | How many matched; `truncated` is there when that is more than `limit`. |

### npc_click

| Argument | Meaning |
| --- | --- |
| `name`, `npc_id`, `slot` | Which npc: at least one. Of several that match, the one nearest the middle of the view. |
| `button`, `mods` | As `mouse`. |

An npc wanders, so a point read from a screenshot or from `npcs` is stale by
the time it is pressed. This finds the npc, rests the pointer on it for three
frames, and presses only if it is still there.

    -> {"id": 32, "verb": "npc_click", "name": "pip", "button": "right"}
    <- {"id": 32, "ok": true, "npc": {"slot": 12, "id": 27410, "name": "Pip", "x": 4534, "z": 3927, "level": 0},
        "x": 612, "y": 344,
        "minimenu": {"visible": true, "rect": [600, 380, 150, 64],
                     "entries": [{"index": 0, "text": "Talk-to Pip"}, {"index": 1, "text": "Examine Pip"}]}}

    <- {"id": 32, "ok": false, "error": "the npc walked from (612, 344) to (640, 351) before the press (nothing was clicked): ask again"}
    <- {"id": 32, "ok": false, "error": "that npc is at tile 4534,3927 level 0 but not in view (or a window covers it): walk or turn the camera to it, then ask again"}

A left click does the npc's first option, as it does for a player. The Python
`npc_click` asks again (five times) when the npc walked off first.

### telemetry

The client's telemetry (docs/TELEMETRY.md): set the master or one source, and
read every source and the self-meter.

| Argument | Meaning |
| --- | --- |
| `on` | The runtime master on or off (what the Client Settings toggle does, without saving it). |
| `source` | A source by name (`fps`, `rebuild_timing`, ...); with `source_on`. |
| `source_on` | That source on or off. |

    -> {"id": 40, "verb": "telemetry", "source": "fps", "source_on": true}
    <- {"id": 40, "ok": true, "frame": 4120, "compiled": true, "on": true, "mask": "0x000000102061c09d",
        "frames": 4120, "rated": true, "seconds": 12.1, "rated_frames": 605, "us_per_frame": 0.42,
        "hooks_per_frame": 96.3, "events_per_min": 4.9, "bytes_per_min": 812.0, "upload_bytes_per_min": 0,
        "costs_ns": {"clock": 13.2, "hook": 0.45, "byte": 2.36},
        "sources": [{"id": 4, "name": "task_runner", "class": "counter", "on": true, "wanted": true, "level": 0,
                     "hooks": 351200, "clock_reads": 0, "bytes": 0, "events": 0, "us_per_frame": 0.04,
                     "hooks_per_frame": 85.9}, ...],
        "ring": ["[fps] 50.0", ...]}

| Field | Meaning |
| --- | --- |
| `compiled` | False in a `make TELEMETRY=0` build (then `on=`/`source=` answer an error). |
| `on`, `mask` | The master and the effective mask (a source's bit is set when it is wanted and the master is on). |
| `frames` | Frames begun since boot. |
| `rated`, `seconds`, `rated_frames`, `us_per_frame`, `hooks_per_frame`, `events_per_min`, `bytes_per_min`, `upload_bytes_per_min` | The self-meter since this verb's previous call (`rated` false on the first). The time is the module's ESTIMATE: its counts priced at `costs_ns`. |
| `costs_ns` | A clock read, a hook body and a formatted byte, measured once on this machine. |
| `sources` | Every source compiled here: its bit (`on`), whether it is wanted across a master toggle, its alias level, and its counts since boot and rates since the previous call. |
| `ring` | The ring sink's newest lines (sources with the RING sink attached). |

The Client Settings page's Telemetry rows (`tel_master`, `tel_cost`,
`tel_heaviest`) are readable with `plugin_page name=client-settings`.

### plugin_page

A plugin's page as data, and opening or closing it. A window started with
`TORIRS_WINDOW_HIDDEN=1` has no rail a person could click, and `ui` reads the
developer chrome, not the plugin window: this reads the rows the plugin host
holds, which every presenter (the in-canvas page, the macOS rail, the browser's
DOM) draws from.

| Argument | Meaning |
| --- | --- |
| `name` | The plugin's id (`client-settings`). With `open`, required. |
| `open` | `true`: open its page as its rail stone does. `false`: close the plugin window as its close box does. Absent: only read. |

    -> {"id": 33, "verb": "plugin_page", "name": "client-settings", "open": true}
    <- {"id": 33, "ok": true, "frame": 38, "active": "client-settings", "shown": "", "monitor_armed": 0,
        "transport_ops": "plain", "timers": 0, "rows": [...]}

A page opened by this verb is shown a frame or two later (its layout is
published by the next panel pass): read again after a `wait`.

| Member | Meaning |
| --- | --- |
| `active` | The plugin whose page is mounted, or `""`. |
| `shown` | The plugin last told its page is shown (`on_panel_shown`), or `""`. |
| `monitor_armed` | Readers of the client monitor (the Client Settings Status page arms it while shown). |
| `transport_ops` | `plain` (the transport's own ops), `twin` (the monitor's counting ops) or `none`. Absent in a build without the monitor. |
| `timers` | With `name`: timers that plugin's Porcelain handle has armed. |
| `rows` | The page's rows: `id`, `kind` (the host's widget kind), `label`, `text`, `value`. |

    <- {"id": 33, "ok": false, "error": "no running plugin \"client-setting\" has a page; these do: client-settings"}

---

## Driving the play client

RUN (`action file.run`, the Live panel's button) saves, builds the session,
starts or reloads its servers and starts a PLAY CLIENT: a game client logged
into the session as the session's own account. That client is a second process. When
the editor was started with an agent port, the play client is started with one
too:

    <play client> ... --agent-port 0 --agent-port-file <the editor's port file>.play

(an editor listening without a port file: `<session folder>/play/agent.port`), and
the editor's `editor` reply carries it while that client runs:

    "play": {"state": "logged in", "pid": 23120, "account": "maped43620", "port": 53190,
             "port_file": "C:/tmp/agent.port.play"},
    "ports": {"game": 47410, "js5": 47411, "io": 47412}

| Member | Meaning |
| --- | --- |
| `play.state` | `starting` (spawned, not on the server yet), `logged in`, `logged out` (the process runs, the account left). Absent: no play client runs. |
| `play.pid` | Its process id. |
| `play.account` | The account it plays (the Live panel's "Teleport to selection" and Place player move this one). |
| `play.port` | Its agent port, once it listens. Absent for the first moments after RUN, and when it was started without one. |
| `play.port_file` | Where it writes that port. |
| `ports` | The ports the session's game server, JS5 server and io server listen on, for a script that wants to connect something of its own. |

Connect to `play.port` and every core and game verb works there: `hello` says
`"mode": "game"`, `game` says where the player is and what the chat box shows,
`npcs` / `npc_click` find and press an npc, `mouse` clicks the world, `chat`
says a line or runs a cheat, `shot` photographs it. The editor verbs are
refused there (it is not an editor window).

From the command line, `--play` sends a verb to the play client of the editor
the other flags name:

    A action file.run
    A wait until=idle timeout_ms=300000
    A --play game
    A --play npc_click name=hans
    A --play game                       # "page": what Hans said
    A --play key space                  # Click here to continue
    A --play chat "::tele 0_50_50_22_18"
    A --play shot C:/tmp/play.png

In Python, `agent.play(wait=20)` returns a `Client` for it (waiting up to that
long for it to listen):

```python
agent.action("file.run")
agent.wait(until="idle", timeout_ms=300000)
with agent.play(wait=30) as play:
    play.wait(until="ready", timeout_ms=120000)
    print(play.game()["player"])        # {"x": 3222, "z": 3218, "level": 0, "instance": false, ...}
```

A RUN that finds the play client already online reloads the server under it
and leaves the client running, so the port stays the same; a Restart starts a
new one on a new port, so read `editor.play.port` again after it. Restart
lane (`action file.restart_lane`) starts one too when the last play client
crashed: the login the stopped server still held for it goes with that
server.

On a WORLD (the editor's pack revconfig is a world's that meta.ini's
`[worlds] list` names: `manifests/manifest_torirs_mapeditor.ini`) RUN builds the
world's pair the way the packaged server is built -- `torirspack build
pack/<world>/pack_revconfig_<world>.ini --exact`, client cache into
the session folder's `pair/<n>/` (client and server caches), then
`torirspack stamp-check` -- and the session's server boots that server cache.
Its play client boots the world's own `revconfig/<world>/client_revconfig_<world>.ini`.
The live log (`log source=live`) carries the build; the server's log
(`<session folder>/logs/server.log`) says `booting from the server cache
.../pair/server` and that the client cache is its own. What each manifest
makes, and where it saves it, is docs/PACK_REVCONFIG.md, "What the map editor
makes, per manifest".

The moves a tester makes most:

- **Go somewhere.** In the EDITOR: arm Place player (`action tool.place_player`)
  and `world_click` the tile, or select a tile and press the Live panel's
  "Teleport to selection". Both move the play account at once, whatever the
  play client is doing. In the PLAY CLIENT: `chat text="::tele <level>_<mx>_<mz>_<lx>_<lz>"`.
- **Read where it is.** `game.player`: `x`, `z`, `level`, and `instance`.
- **Talk.** `npc_click name=...`, then `game.page` for each page and
  `key chord=space` to go on; `game.dialog.options` when a menu is up, and
  `key chord=1`..`5` to pick a row.
- **Use a loc.** `tile_to_screen` its tile (with `height=60` when the
  ground point misses the model), `mouse` on it (a right click and
  `ui_click` on the menu row's text when the first option is not the one),
  then read `game.player` again. A tile the reply calls `off_view` is too far
  for the play window: `::tele` next to it first.
- **Inside an instance.** `game.player.instance` is `true` and `x` is 6400 or
  more. A tile of the copy is the template's tile moved by the same whole
  squares: the copy's square is `x / 64`, `z / 64` of where the player
  landed, and `::tele 0_<that x square>_<that z square>_<lx>_<lz>` moves
  within it (a copy of m1_100's tile 37,26 in the copy at square 100,1 is
  `::tele 0_100_1_37_26`).

`TORIRSMAPED_PLAY_ENV_TORIRS_AGENT_PORT` (with `..._AGENT_PORT_FILE`) in the
editor's environment is the older way and still overrides this: the play
client then takes its port from those two.

---

## A worked session

Open the editor, find the Catalog's Find box, type `crate`, read the result
rows, press RUN, wait until idle, read the console. Each line is one request;
`A` is `python tools/agent/torirs_agent.py`.

**1. Start it and wait for the boot.**

    A start manifests/manifest_torirs_mapeditor.ini --window 1600x900

It prints the port, the pid, the log file and `hello`. `"editor": true` there
means the panels are up.

**2. See where things are.**

    A editor

Read `panels_open`, `world_rect`, `squares_open`, and keep `console_cursor`
(say 88) for step 8.

**3. Make sure the Catalog is open.**

    A ui panel=catalog

If its `"visible"` is `false`, open it. `view.catalog` is the View menu's row
for it (F8), and it toggles, so only run it when the panel is closed:

    A action view.catalog

**4. Type into its Find box.**

    A set Find crate panel=Catalog

That is `ui_set label=Find panel=Catalog text=crate`. The reply's `text` is
what the field holds now. Without `panel=Catalog` this is refused when two
panels have a Find box, naming both.

**5. Let the list fill, and read it.**

    A wait until=idle
    A ui panel=catalog text=crate

The `vlist` widget's `rows` are the results on screen (`row`, `text`, `rect`),
`row_count` how many there are in all. To see further down, turn the wheel
over the list (`A wheel x=1436 y=190 notches=-5`) and ask again.

**6. Pick one.**

    A ui_click widget=214 row=0

(`214` being the list's `id` from step 5.) The reply's `value` is the selected
row. `A editor` now shows it as `pick`.

**7. Press RUN.**

    A action file.run

or, when the Live panel is open, its button: `A click RUN panel=Live`.

**8. Wait for it, and read what it said.**

    A wait until=idle timeout_ms=300000
    A editor
    A log since=88

`editor.run` is `done` or `stopped` (with `run_message`). `log` gives the
console lines since step 2. The build's own output is `A log source=live`.

**9. Look at it.**

    A shot C:/tmp/after_run.png

**10. Leave.**

    A action file.save_all
    A quit

The same, as a script:

```python
import sys
sys.path.insert(0, "tools/agent")
from torirs_agent import start, AgentError

agent, info = start("manifests/manifest_torirs_mapeditor.ini", window="1600x900")
cursor = agent.editor()["console_cursor"]

catalog = agent.ui(panel="catalog")["panels"][0]
if not catalog["visible"]:
    agent.action("view.catalog")

agent.ui_set("crate", label="Find", panel="Catalog")
agent.wait(until="idle")
for panel in agent.ui(panel="catalog", text="crate")["panels"]:
    for widget in panel["widgets"]:
        for row in widget.get("rows", ()):
            print(row["row"], row["text"])

agent.action("file.run")
try:
    agent.wait(until="idle", timeout_ms=300000)
except AgentError as refusal:
    print("still busy:", refusal)
print(agent.editor()["run"])
print("\n".join(agent.log(since=cursor)["lines"]))
agent.shot("after_run.png")
```

---

## The Python client

`tools/agent/torirs_agent.py`, Python 3, standard library only.

Command line:

    python tools/agent/torirs_agent.py [--port N | --port-file F] [--timeout S] <verb> [name=value ...]

It prints the reply as JSON and exits 0, 1 when the reply is `ok: false`, or 2
for a usage or connection error. A value is JSON when it parses as JSON
(`x=120`, `visible_only=true`, `from=[10,20]`), a list of whole numbers when it
is `10,20`, and a string otherwise. `label`, `text`, `panel`, `path`, `chord`
and `id` are always strings. `mods=shift,ctrl` is a list.

Shorthands: `start <manifest>`, `click <label>`, `set <label> <text>`,
`shot <path>`, `key <chord>`, `type <text>`, `action <id>`,
`npc_click <name>`,
`select <dropdown label> <option label>`.

As a module, `Client` has one method per verb (`hello`, `help`, `wait`,
`mouse`, `drag`, `wheel`, `key`, `type`, `shot`, `ui`, `ui_click`, `ui_set`,
`log`, `quit`, `editor`, `actions`, `action`, `tile_to_screen`,
`screen_to_tile`, `world_click`, `camera`, `game`, `chat`, `npcs`, `npc_click`), and `play(wait=0)`, a
`Client` for the play client an editor's RUN started. Each returns the reply as a
dict and raises `AgentError` (its `.reply` is the reply) on `ok: false`;
`call(verb, **args)` returns the reply either way. Made of those:

| Method | What it does |
| --- | --- |
| `click(label, panel=None)` | `ui_click` by caption. |
| `select(option, widget=None, label=None, panel=None)` | Opens a dropdown and picks an option by label or index, turning the wheel over the list when the option is outside its ten rows. |
| `widgets(text=None, panel=None)` | Every on-screen widget, flat, each with its panel's title. |
| `wait_idle(timeout_ms=10000)` | `wait until=idle`. |

`start(manifest, window=None, ...)` returns `(Client, info)`.

---

## What is not built

- **The web build.** A page cannot listen on a socket; the flag is refused
  there with a sentence. Android builds the server but has no `shot`.
- **The game's own interfaces as data.** `ui` is the editor's chrome
  (`struct ToriRSChrome`, the developer overlay included). The game's
  interface tree (the inventory, the tabs, a bank) is not listed: use `shot`
  and `mouse`. `game` gives the right-click menu, chat, a dialogue's options
  and the page of dialogue showing, and nothing else of it. The plugin
  window's panel is not listed either.
- **More of the game.** No inventory, no object (loc) list, no `loc_click`
  (click a loc by point: turn the camera to it first), and no varps. The
  tree's quest driver reads those, but through the embedded server and its
  content pack, which an ordinary client build does not have.
- **Inside a drawn well.** A `graph` (the Squares picker's map, the dialogue
  graph), a `custom` well and a `modelview` are listed with their boxes and
  nothing inside them. Click in them by point.
- **Setting a checkbox or a dropdown by value.** Click a checkbox
  (`ui_click`, and read `checked` in the reply); for a dropdown click it,
  then click the option (the Python `select` does both). A slider is set by
  value with `ui_set`.
- **Scrolling the open dropdown for you.** `ui_click` on an option outside the
  list's ten rows is refused and says to turn the wheel. The Python `select`
  does that.
- **Events.** Nothing is pushed. Poll: `wait`, `log since=`, `editor`.
- **A second chord parser.** `key` takes the editor's chord spelling. A key
  the editor's key table does not name cannot be pressed.
- **Layouts other than US** for the character a key types. `type` and `ui_set`
  send the characters themselves and are not affected.
- **A password.** Loopback only, and anything local can connect.
- **`shot` of what the window adds to the frame**, where the renderer's
  read-back is used (above): letterboxing and scaling are not in the picture.
- **`action` exactly as its chord, for four actions.** It runs an action as
  the command palette does. The app's key dispatcher does a little more when
  the CHORD of one of these fires: Deselect (it first drops a drag in
  progress), Select same (it takes the loc under the pointer before the
  selected one), Level up / down (it steps from the plane under the pointer,
  not from 0), Go to tile (it prefills the tile under the pointer). For those,
  press the chord with `key`.

---

## Submit (was RUN), its queue, scopes and outcomes (2026-12-13)

RUN is called **Submit** now (design "Submit and hot reload"). For one
release the old names still work: `action file.run`, `torirsmapedctl run`
and the wire's REQ_RUN (54) are a Submit of everything.

| Agent / command line | What |
| --- | --- |
| `action file.submit` (alias of `file.run`) | Submit everything: save all, build the pair, reload; queued behind a Submit in flight |
| the Live panel's Submit scripts button (`ui` / `click`) | Submit scripts only: save the rs2 documents, build, swap the server's scripts (no hotkey action: the File group's actions are one run of the table) |
| `action file.restart_world` (alias of `file.restart_lane`) | The controlled restart (below) |
| `torirsmapedctl submit [scripts] [restart] [seconds]` | One Submit, waited for; prints every `submit #<id>: <state>` row and exits 0 when it applied (live, no change, or by a restart). `restart`: a restart-needed outcome restarts the world at once |
| `torirsmapedctl submit-cancel [id]` | Cancel a waiting Submit, or the running one until its pair is built |
| `torirsmapedctl restart-world [seconds]` | The controlled restart; exits 0 when the server is back |

**The queue.** A Submit while another runs is queued, never refused, and two
never run at once. Waiting requests collapse into one: N presses while a
build runs give exactly one more build, which saves everything saved up to
its own start (each request that was folded in reads `superseded`, with the
id that took its place). Each job has an id and a state every window and the
command line hear (FACT_SUBMIT 181): `queued`, `building` (cancellable; a
cancelled build's generation folder is removed), `applying`, `done`,
`superseded`, `cancelled`.

**The outcomes**, each ONE sentence in the Live log and the console:

| Outcome | Means |
| --- | --- |
| `applied live` | The server took the whole build ("Submit #4 (everything) applied live in 31.2 s: 3 script(s) swapped, ...; the server runs generation 7") |
| `restart needed` | Built, NOTHING applied: the server reads what changed only at boot; the sentence and its rows name it (a config kind, the field registers, a name table). The pending set is kept; Restart world applies it |
| `applied by a restart` | Restart needed, and `restart` was asked: the world restarted on the build and the players are back |
| `failed` | Save, compile, pack or reload failed; the sentence carries the tool's own first diagnostic; the world runs what it ran |
| `no change` | A scripts-only Submit found no script different from the running generation |
| `handed back` | Not run: a scripts-only Submit from a window or the debugger while other edits are saved and unsubmitted (the rows list them). From the command line or an agent the same is `failed` |

**Scripts only** saves only the rs2 documents and never carries a map, spawn,
record or interface edit: while one is saved and not submitted, or the newest
build is not the running one (a restart owed), it does not run and says why.
On a world it is the same pair build as everything (a build that follows the
running generation after script edits alone relinks the client cache and
recompiles the scripts: seconds). Only a world with a running generation
takes it.

**The controlled restart** (Restart world, or a Submit with `restart`): the
editor server sends CTL_RESTART (control frame 10); the game server says it to
every player, logs everyone out (which saves them) and exits; the session boots
on the newest built generation; the play client the editor started is started
again and logs back in at its saved tile. It ends with one line, e.g.
`restart: done in 23.4 s; generation 7 runs; 1 of 1 player(s) back, 1 at the
tile they left (maped43630 at 3222,3218,0)`. Clients the editor did not start
reconnect by their own logic, or not at all: they are counted, not driven.

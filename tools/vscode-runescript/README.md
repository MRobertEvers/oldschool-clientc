# RuneScript for VS Code

Syntax highlighting and intellisense for `.rs2` (ServerScript), `.cs2`
(ClientScript), and the content tree's declaration files — `.npc`, `.obj`,
`.loc`, `.varp`, `.enum`, `.dbrow`, `.dbtable`, `.param`, `.struct`, `.inv`,
`.if`, `.constant`, `.spawn`, and the `.alloc` / `.pack` / `.compack` ledgers.

Highlighting is driven by a tree-sitter parse resolved against a workspace
index, so `bronze_bar` colours as an obj, `%bankpin_code` as the varp
`pack/varp.alloc` allocated, and a name nothing declares stays plain. The
server behind it is [`tools/runescript-lsp`](../runescript-lsp).

---

## Install

```bash
tools/vscode-runescript/scripts/install.sh          # build + package + install
tools/vscode-runescript/scripts/install.sh --link   # symlink, for developing it
tools/vscode-runescript/scripts/install.sh --uninstall
```

Windows:

```powershell
powershell -ExecutionPolicy Bypass -File tools\vscode-runescript\scripts\install.ps1
powershell -ExecutionPolicy Bypass -File tools\vscode-runescript\scripts\install.ps1 -Link
```

Then reload the window (**Developer: Reload Window**).

To build the `.vsix` without installing it:

```bash
tools/vscode-runescript/scripts/build.sh            # -> dist/toridraw.runescript-<version>.vsix
tools/vscode-runescript/scripts/build.sh --no-server
```

`build.sh` writes the VSIX itself rather than calling `vsce`, so packaging
needs nothing from npm — just `node`, `zip`, and a compiler for the server.
The PowerShell script uses the .NET zip API and needs only PowerShell and
CMake.

---

## Settings

| setting | default | what it does |
| --- | --- | --- |
| `runescript.serverPath` | `""` | Path to `runescript-lsp`. Empty searches `tools/runescript-lsp/`, `build-lsp/`, then `PATH`. |
| `runescript.contentRoots` | `[]` | Extra directories to index, for a content tree kept outside the open folder. |
| `runescript.diagnostics.unknownSymbols` | `true` | Report a `~proc`, `@label`, `^constant`, `%var` or command nothing declares. |
| `runescript.diagnostics.unknownLocals` | `true` | Report a `$local` the script never declares. |
| `runescript.diagnostics.unknownNames` | `false` | Report a bare name that resolves to nothing. Off by default — a tree indexed without its cache packs would light up end to end. |
| `runescript.trace.server` | `"off"` | Log LSP traffic to the RuneScript output channel. |
| `runescript.codeLens.runDebug` | `true` | Show **Run** and **Debug** above each server script's header. |
| `runescript.debug.stopOnEntry` | `true` | **Debug** stops on the script's first line. Off, it runs to the first breakpoint. |

Commands: **RuneScript: Restart Language Server**, **RuneScript: Show Language
Server Output**.

### When an answer looks stale

The server binary lives inside the workspace it is serving, so `make` replaces
it while VS Code is still holding the old process open — and the answers stay
as they were, which reads as "the fix did not work" rather than "you are
talking to yesterday's build". The extension watches the binary and restarts
itself when it changes. If it ever does not, **RuneScript: Restart Language
Server** does it by hand, and **Show Language Server Output** prints the path
it launched and when that file was built.

---

## What you get

Hover a name for its namespace, id, declaring file and doc comment.
Go-to-definition on `%bankpin_code` offers the `.varp` record, the
`pack/varp.alloc` line that allocated the id, and the `configs/osrs243/all.varp.compack`
entry the cache knows it by — because which one you wanted depends on what you
were about to change. Find-all-references works across scripts and configs
alike. Completion is sigil-aware; inside a config file it offers the keys that
file type actually uses. Signature help quotes the callee's declared arguments.

## Debugging server scripts

The `torirs` debug type attaches VS Code to a running `torirsserver` started
with `--debug-port 43600`. The server is the debug adapter, so there is
nothing else to run. Press F5 in a `.rs2` file, or add a launch
configuration:

```jsonc
{ "type": "torirs", "request": "attach", "name": "ToriRS server",
  "host": "127.0.0.1", "port": 43600, "localRoot": "${workspaceFolder}" }
```

For a server started with `--debug-token T`, add `"token": "T"` (or set
`TORIRSSERVER_DEBUG_TOKEN` in VS Code's environment).

Each halted script is a thread: halt several, switch between them in Call
Stack, and step each one alone. The zones of a halted script's players,
npcs, loc and obj stop; the rest of the world runs on and cannot reach in.

- A breakpoint's **condition** is a scope: `npc:hans`, `npc:#412`,
  `player:Zezima`, `loc:3222,3218`, `zone:3222,3218,0`,
  `instance:3222,3218`, joined with `&`.
- **Function breakpoints** name a script and a scope after `@`:
  `opnpc1,*@npc:hans`, `*@player:Zezima`.
- **Hit counts** (`3`, `>3`, `%3`) and **logpoints** (`{$name}`,
  `{player}`, `{npc}`) work as in any debugger.
- The **Script errors** exception filter stops an aborting script so its
  locals can be read.

**Run** and **Debug** sit above every script's header, like a test runner's.
Clicking one attaches if needed, then asks for exactly what the trigger
runs on: the player who clicks, the npc, loc, ground item or backpack item
(only ones matching the header's subject, nearest first), the item used on
it for a `...u` trigger, and the script's own arguments. Run lets nothing
stop it; Debug stops on its first line. A picker with one choice is
skipped, and each script remembers what it was last run on.

The **ToriRS Debug** commands in the palette pause a zone, an instance or
the world, and run a trigger, stopped on its first line or not. An admin in
the game gets *Debug-break*, *Debug-pause* and *Debug-resume* rows on npcs,
players, locs and the ground. The full description is in
`docs/SCRIPT_DEBUGGER.md`.

---

## How it is put together

The extension is a language client with no npm dependencies. The usual way to
write one is `vscode-languageclient`, which would drag a `node_modules` tree
into the repo or make packaging need the network; the protocol this server
speaks is about three hundred lines of client, so `extension.js` implements it
directly — framed stdio transport, an initialize handshake, document
synchronisation, and one thin forwarder per provider.

There are TextMate grammars in `syntaxes/` as well. They are the fallback that
paints a file in the instant before the server answers, and whenever the server
is missing, so they deliberately colour only what is decidable from the text
alone. Everything that needs to know whether a name *exists* comes from the
server's semantic tokens.

If the server cannot be found you get a message saying so, and the file still
opens with the fallback colouring.

# `runescript-lsp` — language server for RuneScript and the content tree

> **Layout note (2026-12-15).** Parts of this page predate the current content layout: every
> record is now authored whole in one home under `server/scripts/<rev>/<area or feature>/configs/`,
> named by `pack/<world>/<type>.packsources` (docs/PACK_REVCONFIG.md, "The content layout as it is").
> Where it names a `configs/<rev>/all.<type>` export, a `*.generated.<type>` layer or a tracked
> `_unpack`, read the record in its home; a server-only param is a `server_param=` line.

Syntax highlighting and intellisense for the two languages this repo authors
content in, and for the declaration files they resolve against:

| what | files |
| --- | --- |
| ServerScript | `.rs2` |
| ClientScript | `.cs2` |
| records | `.npc` `.obj` `.loc` `.inv` `.enum` `.struct` `.param` `.seq` `.spotanim` `.varp` `.varc` `.varbit` `.dbtable` `.dbrow` `.dbi` `.if` `.idk` `.mesanim` `.flo` `.flu` `.hitsplat` `.healthbar` `.mapelement` `.overlay` `.underlay` |
| allocations | `pack/<ns>.alloc` |
| name indexes | `.pack` `.compack` |
| membership | `pack/<ns>.client` `pack/<ns>.server` |
| constants | `.constant` |
| spawns | `.spawn` |

The editor front end is [`tools/vscode-runescript`](../vscode-runescript);
this is the server it talks to. It also speaks plain LSP over stdio, so any
client works — Neovim, Helix, Emacs `eglot`, Zed.

---

## Building

```bash
make -C tools/runescript-lsp            # -> tools/runescript-lsp/runescript-lsp
make -C tools/runescript-lsp test       # the protocol suite
```

Windows, or anywhere you would rather use CMake:

```bash
cmake -S tools/runescript-lsp -B build-lsp
cmake --build build-lsp --config Release
```

No Node and no tree-sitter CLI are needed: both parsers are generated and
checked in. Regenerating them after a grammar edit does need Node:

```bash
make -C tools/runescript-lsp grammars
```

---

## What it knows

Two things, joined:

**Structure**, from two tree-sitter grammars —
[`tools/tree-sitter-runescript`](../tree-sitter-runescript) for `.rs2`/`.cs2`
and [`tools/tree-sitter-runeconfig`](../tree-sitter-runeconfig) for the
declaration files. Both parse 100% of this repo's corpus (11,791 scripts and
4,899 declaration files); `make -C tools/tree-sitter-runescript test` and the
parse sweeps in each grammar's README are how that is kept true.

**Names**, from an index of the workspace. Every declaration site is recorded
separately, because they answer different questions:

```
%bankpin_code
    record       configs/…/bankpin.varp   [bankpin_code]     — what it is
    allocation   pack/varp.alloc          5727=bankpin_code  — the id we gave it
    name index   configs/osrs243/all.varp.compack 5727=bankpin_code  — the id the cache knows
    membership   pack/varp.server         bankpin_code       — which half owns it
```

Go-to-definition offers all of them rather than choosing one.

### Qualified names

`fletching_table:product` is a column declared inside a table, `bankmain:items`
a component inside an interface. Clicking one reaches both halves, most
specific first:

```
fletching_table:product
    fletching.dbtable:21   column=product,namedobj,int   — the column
    fletching.dbtable:18   [fletching_table]             — the table
    pack/dbtable.alloc:43  22=fletching_table            — the table's id
```

A declaration always sorts ahead of a site that merely uses the name:
`[opheldu,bow_string]` is a handler bound to an obj, not where the obj comes
from, so go-to-definition on an obj with a dozen handlers still reaches the obj
first.

The decompiled client corpus writes `interface_774:48`, where 774 is an id and
the cache calls that interface `toa_partydetails`. `pack/3_interfaces.pack`
supplies an `interface_<id>` alias for every interface, and a qualified lookup
re-spells the left half through it before searching — so
`interface_774:48` lands on the component's line in
`interfaces/toa_partydetails.compack`.

### Built-in commands

The engine's own vocabulary comes from the tables that define it, not from a
copy: server opcode names and arity from `src/serverscript/ss_meta.c`, client
command names and typed prototypes from `3rd/rscache/src/cs2`, trigger words
from `src/serverscript/ss_trigger.h`. A command renamed in the engine is
renamed here on the next build.

Names and arity are not a signature, though — "pops 3 int" does not answer
"what does `inv_del` take?". The argument names and the descriptions come from
the reference server's own `content/scripts/engine.rs2`, which declares every
command as `[command,name](args)(returns)` with a `// info:` line above it:

> **command** `inv_del`
> ```runescript
> inv_del(inv $inv, obj $obj, int $count)
> ```
> Delete an $count of an object from an inventory
>
> `.inv_del` reads the secondary pointer.
>
> _server opcode 4307_

366 server commands, 345 of them with a description, plus 262 client-opcode
summaries taken from `tools/cs2_gen_opcodes/opcode_docs.py`. The table is
generated and checked in:

```bash
python3 tools/runescript-lsp/gen_command_docs.py [path-to-LostCity_Server]
```

A command the reference does not declare — this tree adds a few — keeps the
arity line, which is what it had before.

## What it does

| request | what you get |
| --- | --- |
| hover | the namespace, the id, the declaring file, the signature, and the `//` block above the declaration; for a built-in, the declared argument names and what the command does |
| definition / declaration | every site that declares the name, declarations before use sites; for a qualified name, the member and its container |
| references | every use, across the workspace |
| document & workspace symbols | scripts and records |
| completion | sigil-aware — `~` offers procs, `^` constants, `%` variables, `$` the locals this script declares; inside a config file, the keys that file type actually uses |
| signature help | the callee's declared arguments, with the active one counted |
| document highlight | the same name elsewhere in the file |
| folding | scripts, blocks, switch arms, records |
| semantic tokens | index-aware colouring: a name that resolves is coloured as what it resolves to, one that does not is left plain |
| diagnostics | syntax errors, and names that resolve to nothing |

### Diagnostics, and what is deliberately not reported

On by default:

- syntax errors and missing tokens, from the parse;
- a `~proc`, `@label`, `^constant`, `%var` or command that nothing declares;
- a `$local` the script never declares.

Off by default (`runescript.diagnostics.unknownNames`): a bare name that
resolves to nothing. A tree indexed without its cache packs would light up end
to end, so this is opt-in.

A `.cs2` is a different dialect and gets different rules. Decompiled client
scripts address things by id, and those spellings are not missing
declarations — there is nothing for them to declare:

- `$int0`, `$intarray0`, `$fontmetrics7` — a CS2 local's *name* states its
  bank. Locals start empty and may be read without ever being written, so the
  name is the only thing that says which stack it lives on. The type half is
  checked against the cs2 library's own prototype table.
- `%varbit6285`, `%varcint70`, `%var1356` — a variable named by its cache id.
- `~script222`, `[clientscript,script7592]` — a script named by its id.
- `^white`, `^setpos_abs_centre` — the decompiler's constant vocabulary, which
  is not in this tree's `.constant` files.
- a header's trigger word — the client's triggers are the cache's
  interface-hook vocabulary, and nothing here holds that list, so it is left
  unchecked rather than checked against the server's table.

Measured against the real corpus: 399 of 400 sampled `.rs2` files and 396 of
400 sampled `.cs2` files are diagnostic-free, and every remaining report is a
name the tree genuinely does not declare.

---

## When an answer looks stale

The server binary usually lives inside the workspace it is serving, so `make`
replaces it while the editor is still holding the old process open — and the
answers simply stay as they were, which reads as "the fix did not work".

The extension watches the binary and restarts itself when it changes, so this
should not happen. If it does:

- **RuneScript: Restart Language Server** from the command palette;
- **RuneScript: Show Language Server Output** prints the path it launched and
  when that file was built, which answers "am I running the build I just made?"

---

## Configuration

Sent as `initializationOptions`, and again on `workspace/didChangeConfiguration`:

```json
{
  "world": "auto",
  "diagnostics": {
    "unknownSymbols": true,
    "unknownLocals": true,
    "unknownNames": false
  },
  "contentRoot": "/path/to/OSRS-Content/osrs-content",
  "contentRoots": ["/path/to/another/content/tree"]
}
```

`contentRoots` indexes a tree that is not inside the open folder.
`contentRoot` names the content tree outright (initialization only).
`world` is described next; changing it on `didChangeConfiguration`
re-indexes in place, without a restart.

---

## Worlds

A world (the owner also says revconfig) is what one game server builds:
`pack/<world>/script.packsources` and the world's pack revconfig name its files.
Indexed whole, the tree holds every world's version of a script at once —
go-to-definition on `[opnpc1,tanner]` offered the official
`server/scripts/osrs243/areas/area_alkharid/scripts/tanner.rs2` and
torirs_extras's version of it, and a diagnostic could resolve a name against
a world the file never meets. With a world in force the index covers exactly
what that world compiles (`src/world.c`):

| part | read from | rule |
| --- | --- | --- |
| scripts and constants | `pack/<w>/script.packsources` | one file per line, as `sscompile --sources` reads it; a version note directly above a line (`// version of <path> hash <h>`, `src/editor/editor_worldfile.h`) says the line's file is the world's version of `<path>`, which the list does not name. No folder or path shape means anything; a folder line or `<official> -> <copy>` is the old form, said on stderr and not read |
| records and spawns | `pack/<w>/spawn.packsources` and `pack/<w>/<type>.packsources` | the record files (`.npc`, `.obj`, `.varp`, ...) and spawn files each list names, same rules |
| name tables | `pack/<w>/2_configs.{client,server}.pack` group lines, `pack/<w>/tables/`, `pack/<w>/*.pack` | plus the revision's own tables that `sscompile --pack pack/<rev>` reads (category, stat, `*.names`), less the archive indexes the world states itself |
| interfaces, client scripts | `file("...")` on `pack/<w>/3_interfaces.pack` and `12_clientscripts.pack` | the `.if`/`.compack` and `.cs2` each line packs |

Everything else is outside the workspace for definition, references, symbols
and completion. A file outside the world that is opened anyway is still parsed
and highlighted, and gets one information diagnostic at line 1 instead of name
checks: `not compiled by world torirs`, and, for a file a version note names,
`; world torirs compiles server/scripts/torirs/skill_cooking/scripts/cooking.rs2, its version of this file`
with a `relatedInformation` link to the world's file.

Which world:

- `--world <name>` on the command line, or `"world"` in the options (the
  option wins when both are given and it is not `auto`);
- `auto` (the default): the tree's own revision's world, meta.ini's
  `[cache] rev_name` (`osrs243` today), when the workspace holds a content
  tree;
- `all`: every root indexed whole, as before worlds. A folder that holds no
  content tree (no `meta.ini` at it, under `osrs-content/` or under
  `OSRS-Content/osrs-content/`) is always indexed this way — the protocol
  fixture is.

The mode in force is logged at startup (`runescript-lsp: world torirs ...:
indexed N names from M files ...`), stated in `initialize`'s
`serverInfo.version` (`0.2.0 (world torirs)`) and in
`capabilities.experimental.runescriptWorld`:

```json
{"mode": "world", "world": "torirs", "requested": "torirs",
 "contentRoot": "/.../osrs-content", "revision": "osrs243",
 "worlds": ["osrs1", "osrs243", "torirs", "torirs_extras"],
 "files": 18707, "names": 872197, "indexMs": 4900}
```

and the same object is sent as a `runescript/world` notification after
`initialized` and after every re-index.

**Re-indexing.** The world's lists — `script.packsources`, the pack revconfig,
the group files, `3_interfaces.pack`, `12_clientscripts.pack` and the tables —
are watched three ways: `workspace/didChangeWatchedFiles` (the VS Code
extension forwards its watchers; a client that offers dynamic registration is
asked for `**/pack/*/...` watchers), a save of one of them, and a stamp check
of those files at most every two seconds on whatever request arrives, for a
client that watches nothing. Any of them rebuilds the index whole. A created
or deleted `.rs2`/`.constant` also rebuilds; a changed one is re-read alone.

**Hover on a header** names the engine's lookup tier (ssvm_provider.h): a
specific subject is looked up first, then the category (`_category`), then the
global handler (`_`); the hover also names the global handler the header
shadows when the world has one. Name-addressed triggers (proc, label, queue, a
coord subject) say they are reached by name.

### Running it for one session (the browser editor)

Nothing in the server is VS Code specific: it is plain LSP 3.17 over stdio,
`Content-Length` framing, UTF-16 positions, full document sync. One process
per session, with the session's checkout and world on its command line:

```bash
runescript-lsp --content-root /srv/sessions/<user>/OSRS-Content/osrs-content --world torirs
```

then `initialize` with no workspace folders:

```json
{"processId": null, "rootUri": null, "capabilities": {},
 "initializationOptions": {"diagnostics": {"unknownSymbols": true,
   "unknownLocals": true, "unknownNames": false}}}
```

`--content-root` may name the tree (the folder holding meta.ini) or a folder
above it. `--stdio` is accepted and ignored; other unknown words are logged
and ignored. A session that switches world sends
`workspace/didChangeConfiguration` `{"settings": {"runescript": {"world":
"<name>"}}}`. The editor server writes `script.packsources` itself (Make this
revconfig's copy), and the stamp check picks that up with no watcher in the
bridge; sending `workspace/didChangeWatchedFiles` for the file makes it
immediate.

`runescript-lsp --index <root> [--world <name>]` builds the same index and
prints its size and time, without a client.

Highlighting in the browser does not wait for this server: both grammars build
to WebAssembly for `web-tree-sitter`, with
`make -C tools/runescript-lsp grammars-wasm` (Node; the tree-sitter CLI fetches
wasi-sdk itself when there is no emcc). Measured: `tree-sitter-runescript.wasm`
38,624 bytes and `tree-sitter-runeconfig.wasm` 8,442 bytes, ABI 15; with
web-tree-sitter 0.26.13 each parses a real file with no error node, and
`highlights.scm`, `locals.scm` and `injections.scm` all compile and capture.

---

## Testing

```bash
make -C tools/runescript-lsp test                        # fixture suite, 47 checks
make -C tools/runescript-lsp test-worlds                 # the two below
python3 tools/runescript-lsp/test/content_tree_test.py   # against OSRS-Content
python3 tools/runescript-lsp/test/world_test.py          # per world, against OSRS-Content
```

`world_test.py` pins which file `[opnpc1,tanner]` resolves to in each world,
the "not compiled by world" notice, a world switch by setting, and a
`script.packsources` edit picked up without a restart (on a scratch tree that
links to the real one: POSIX only), and prints each world's index size, time
and memory.

The fixture in `test/fixture/` is a miniature content tree whose scripts get
three things wrong on purpose: a test that only opens correct input cannot tell
a working diagnostic from an absent one. `content_tree_test.py` runs the same
questions against content nobody wrote for the test, and SKIPs when
`OSRS-Content/` is not present.

Both suites were checked against mutated builds — with the diagnostic settings
forced off three checks fail, and with the qualified-name split removed the
container half stops resolving — so the assertions are known to be capable of
failing.

---

## Layout

```
src/server.c            the protocol loop, and one handler per request
src/index.c             the workspace index and the engine's built-in vocabulary
src/doc.c               open documents, their trees, and the line table
src/json.c              a read-only JSON DOM, sized for request bodies
src/util.c              buffers, paths, and the UTF-8 <-> UTF-16 column conversion
src/platform.c          directory walking and binary stdio, per platform
src/world.c             a world's compile set, read from its pack folder
src/command_docs.gen.h  generated by gen_command_docs.py; do not edit
```

Two notes on things that look like choices and are not:

**UTF-16 columns.** LSP positions count UTF-16 code units; tree-sitter counts
UTF-8 bytes. This tree's comments are full of em dashes, so the two disagree on
any line carrying one — which shows up as highlighting sliding sideways for the
rest of the line. The conversion is a named function for that reason.

**The config family is scanned, not parsed.** The runeconfig grammar parses
every one of those files and drives every editor feature once one is open. But
the index reads ~55 MB of them at startup, most of it `configs/osrs243/all.*` and 1,151
`.compack` name indexes whose entire content is `id=name`. Building a syntax
tree to read a line's first field costs about ten times what reading it does,
and nothing downstream looks at the shape. Scripts *are* parsed: a header
carries a trigger, a subject, an argument list and a return list, and picking
those out with a scanner would be re-implementing the grammar one regex at a
time.

**Header dependencies are tracked, and have to be.** The Makefile compiles with
`-MMD -MP` and includes the resulting `.d` files. Without that, a header edit
rebuilds nothing: `struct RS_Symbol` grew a field once, `index.o` was rebuilt
and `server.o` was not, and a silent struct-size mismatch read as a segfault a
long way from the edit.

Indexing the full `OSRS-Content/osrs-content` tree: 16,664 files, ~800,000
names, 3.5 s, 200 MB resident.

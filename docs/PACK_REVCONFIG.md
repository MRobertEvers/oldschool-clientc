# One pack layout for the client cache and the server cache

Status: design, accepted 2026-12-10; the layout below is the tree as it is
(content 3c20ae2bfa). The later sections keep the design's reasoning and its
history ([Phases](#phases)); where one of them describes a layout this section
contradicts (an `all.<type>` export, a server section in a feature file, a
generated layer, a lane, an arrow line in a list), this section is the tree.

## The content layout as it is

- **Revisions and worlds.** A revision is a Jagex cache (`osrs1`, `osrs243`); a
  world is what a server runs and a client downloads (`osrs1`, `osrs243`,
  `torirs`, `torirs_extras`). There is no root and there are no lanes.
- **A labelled revision's client is Jagex's cache.** The osrs1 and osrs243
  clients built from the tree equal `cache.osrs1` and `cache.osrs243` in every
  archive and every group; `pack/<rev>/client.crcs` records the cache's own config
  groups and the build checks against it.
- **Every record whole, in one home.** A revision's config records are authored
  whole (the cache's fields and the server's in one `[name]` block, every field
  stated) in a home under `server/scripts/<rev>/<area or feature>/configs/`,
  LostCity's layout (`areas/area_lumbridge/configs/lumbridge.npc`,
  `quests/quest_demon/configs/quest_demon.npc`). A record no area or feature
  owns is in `general/configs/<name>.<type>`; an empty one in
  `general/configs/empty.<type>`, an unused one in `general/configs/unused.<type>`.
  How a home was chosen: docs/ORGANIZE.md. There is no `configs/<rev>/all.<type>`
  record text (`configs/<rev>/` holds the cache's id tables, `all.<type>.compack`,
  and its `.order`, `.memberpack`, `.bin` tables) and no `.generated.<type>` layer.
- **Lists, never a folder scan.** Each world's `pack/<world>/` names every file it
  builds, one path from the content root per line: `<type>.packsources` per record
  type, `script.packsources` (every `.rs2` and `.constant`), `spawn.packsources`
  (in LOAD ORDER, an npc's roster position: a new file goes at the end, a renamed
  one keeps its line, never re-sorted). There are no folder lines and no arrow
  lines; a file no list names is in no build. `tools/check_world_files.py` checks
  every line names a file and none names the dump.
- **`param` and `server_param`.** A `param=<name>,<value>` line is a param the
  world's client cache carries for that record (for a labelled revision, exactly
  what Jagex's cache states). A param only the server has is
  `server_param=<name>,<value>`: the server reads it as the record's param and no
  client body holds it. The packer refuses the wrong kind (docs/ORGANIZE.md part 4).
- **A world's own records and files.** A world's own records and name tables are
  in `configs/<world>/`, its own scripts in `server/scripts/<world>/`, its own
  assets in `<kind>/<world>/`. A world that changes an official script has its
  own version of it in its own tree, and its list names that file instead of
  the official one, with a `// version of <official path> hash <hash>` note
  directly above the line (the editor's Make copy writes both; the path is
  editor_worldfile.h's). The official file is never edited for a world. There
  is no `replaces/` folder: no folder means anything; only the list says.
- **`_unpack`: an untracked working dump.** `cachepack unpack` writes the records
  of a cache no home states into `server/scripts/<rev>/_unpack/all.<type>` and its
  origin into `pack/<rev>/unpack.origin`. It is not committed, no list names it,
  and on this tree the unpack writes nothing; it fills only while a new cache is
  being introduced, until `cachepack organize` gives those records homes
  (docs/UNPACK.md).
- **Tools read the lists.** `tools/home_blocks.py` (`listed`, `records`,
  `revision_text`) and `tools/config_text.py` (`revision_text`, `read_db`) are the
  readers; they read a `server_param` line as the record's param.


## Why

Today the client and the server agree on content by convention:

- The client cache is laid out by code. cachepack knows which index holds
  models and which group of index 2 holds varps.
- The server pack (`<content>/server/pack`) is a dat2 store with a layout
  of its own: a record's client bytes in group `type + 64`, its server
  fields in a separate "band" archive, defaults in group 192, client ids in
  group 193.
- The server reads map squares and models from a *client* cache directory
  (`TORIRSSERVER_CACHE`), and scripts from a third format
  (`script.dat` / `script.idx`, LostCity's).
- Records this tree adds share Jagex's id range. They are allocated by
  `tools/ss_allocate.py` into `pack/<type>.alloc` ledgers laid over the
  cache's `configs/all.<type>.compack`, routed by `pack/<type>.client` /
  `.server` lists, and renumbered by `tools/alloc_rebase.py` whenever a new
  OSRS revision grows into them. osrs243's varps reach 6,272; ours start at
  6,400.
- Nothing ties the client cache to the server pack at run time. The login
  block's archive CRCs are read by nothing (`torirs_server_session.c`), and
  the client does not send real ones (`login_osrs.c`).
- Player saves stored varps, objs and dbrows by **id**, so no id the tree
  assigned could ever move.

This design replaces all of that with one rule: **the pack files say what is
in each cache.** A revision, a lane or a completely custom world is a set of
pack files. There is no allocation ledger, no routing list and no layout in
code.

## The three revconfigs

Each revision has three files. For osrs243:

| File | Read by | Says |
|---|---|---|
| `pack_revconfig_osrs243.ini` | cachepack and sscompile (to build), the server and the client (to check) | what the client cache and the server cache contain, index by index, and which pack files each index is built from |
| `server_revconfig_osrs243.ini` | the game server | which pack revconfig it serves; the outbound wire format; server rules that today sit in the client's revconfig (`[logout]` clocks) |
| `client_revconfig_osrs243.ini` | the client | the client's profile (frame, camera, features, memory, lowmem, the cache bindings), with its layout half `client_revconfig_osrs243_ui.ini` and generated `client_revconfig_osrs243_roles.gen.ini` beside it; `[pack] revconfig` names the pack revconfig whose client cache it expects |

The pack revconfig and the server revconfig live with the content, in
`<content>/pack/osrs243/`. The client revconfig stays in this repository's
`revconfig/` tree for now, under its new name.

## Who knows what

rscache packs a cache from a layout and a source of bytes. It does not know
what a server is.

| Layer | Knows | Does not know |
|---|---|---|
| **rscache** (library) | The pack revconfig's file format: outputs, indexes, pack files, groups, name tables, `include`. The dat2 formats: containers, reference tables, the master index, CRCs. Build state. How to write a cache from a layout plus a **source adapter**. | "client" and "server", which ids a client can see, the server-only id range, field widths and wide ids, two-section records, scripts, map spawns, and what `[sources]`, `[ids]` and `renames` mean |
| **cachepack** (rscache's tool) | Jagex's client formats. Its source adapter turns the content tree's text and assets into client groups. | Server records |
| **The server's packer** (in `src/`, server-owned) | Everything on the right of the first row: the id policy, the server section of a record, the scripts index, map spawns, the stamp's tag. Its source adapter supplies the server output's bytes. | How a dat2 cache is written |

- **Outputs are names.** `[dat2_pack:client]` and `[dat2_pack:server]` are
  two outputs to rscache, nothing more. Each group and each name carries the
  set of outputs that list it.
- **The source adapter** is a small interface the caller implements: rscache
  asks it for the bytes of each file of each group it is about to write.
  rscache ships one adapter of its own, over files on disk laid out by index
  and group name.
- **The id policy is the caller's.** rscache assigns an unpinned name the
  next id of the class the caller's policy puts it in, and keeps the build
  state. The classes themselves (below) are the server packer's.
- **Sections rscache does not own are carried.** `[sources]`, `[ids]` and
  any `[pack]` key it does not know are handed to the caller as written, with
  the file and line they came from.

### The library's API

`rscache_packrevconfig.h` reads the layout; `rscache_packbuild.h` writes an
output.

- **`RSCache_PackRevLoad`** reads a pack revconfig, its includes, every pack
  file and every name table, and assigns ids. It answers OK, ERROR (with file
  and line) or RESTART (the build state cannot be honoured: a name's class
  changed, or its stored id is now pinned to another name).
- **The id policy** is two callbacks. `classes` gives the id classes of one
  namespace (a config type, or an index's groups): each a label, a range
  `base..limit`, and whether it starts after the highest pinned id in that
  range. `classify` puts an unpinned name in one of them; it sees the set of
  outputs that list the name. Within a class, ids follow table order then
  line order. A class with no id left is an error naming the type, the class
  and the count. rscache does not range-check pinned ids; the caller does.
- **Carried lines.** Every section other than `[pack]` and `[dat2_pack:*]`,
  and every `[pack]` key other than `revision`, `epoch` and `include`, is
  kept with its file, directory and line; included files first.
- **The layout hash** covers every revconfig, pack file and name table
  reached, each once. A file a carried line only names (the rename table) is
  not read and not hashed.
- **`RSCache_PackSource`** is the adapter: `open_group` (optional; may set
  the group's compression, version, name hash and file ids), `group`
  (optional; hands over the group's stored container whole, so a group
  carried from another cache, or one the caller encrypted, is written as
  given), `file` (the bytes of one file), `close_group`.
- **`RSCache_PackFileSourceNew(root)`** is the adapter over files on disk:
  `<root>/<index>/<group name>` is a one-file group, or a directory of files
  named by id; `<root>/<index>/<type>/<record name>` is a record.
- **`RSCache_PackBuild`** writes one output as a complete dat2 cache and
  returns its master-index CRC. Each index chooses reference-table protocol
  5, 6 or 7 (5 is 6 without the table's version: OS1's); group ids past 65,535 and, under protocol 7, file ids past 65,535
  are written. Every build writes a fresh cache: it does not update one in
  place, and it does not encrypt groups (XTEA).
- **The stamp** is the layout hash, the master-index CRC and a tag the
  caller chooses; all three must match.

### Scripts

sscompile writes each compiled script as a blob on disk, and the server's
packer packs those blobs into the scripts index. The compiler and the packer
stay separate programs, an incremental compile rewrites only the blobs that
changed, and a blob can be inspected on its own.

- **What sscompile writes**, beside `script.dat` and `script.idx`, which are
  unchanged: `blobs/<id>` (a script's body bytes exactly as they sit in
  `script.dat`), `scripts.pack` (`<id> = <name>` for every script, pinned:
  the compiler owns script ids because bytecode refers to scripts by id) and
  `scripts.info` (the script count and compiler version). A blob is
  rewritten only when its bytes differ, and removed when its script is gone.
- **Blobs are named by id, not by name.** Script names are written verbatim
  in `scripts.pack` (`4 = [if_button,tanner:tanning_a_1]`), but 1,924 of
  them hold a `:` and some differ only by case, which a file name cannot
  carry everywhere. So the packer reads them through its own source, not
  through rscache's file adapter.
- **The scripts index** (33 on osrs243) is the index whose pack file is
  sscompile's `scripts.pack`; `[sources] scripts` names the compiled-script
  directory. One group per script, group id = script id, one file each. The
  reference table gives every script its own CRC.
- **A tree with no compiled scripts** gets no scripts index: compile, then
  generate the pack revconfig.
- **What the stamp covers.** The layout hash covers `scripts.pack`, so
  adding, removing or renaming a script changes the stamp. Editing a
  script's body does not: the stamp is about what the client and the server
  must agree on, and a script body is neither's business but the server's.
  The server cache's own master index covers every script's bytes.
- **Size.** 56,000 groups each round up to a 520-byte sector, so the scripts
  index is about 34 MB on disk against 28 MB for `script.dat`.

The same adapter interface lets a compiler hand its output to the packer
directly, with no files between, if that is ever wanted.

### Map spawns

Npc and obj spawns are `.spawn` text: 1,037 files on the osrs243 tree (about
25,100 npc rows and 2,300 obj rows), most generated one per map square, plus
hand-written ones and a world's own. Loc "spawns" are not spawns: they are the
map squares of index 5.

The `.spawn` grammar is one module (`torirs_spawn_text`) that the server's
text loader and the server's packer both link; names are resolved through a
callback the caller supplies. The packer resolves them against the layout's
tables, so a spawn that names an unknown npc, obj or event, or a malformed
row, fails the build with its file and line instead of the boot.

- **`pack/<world>/spawn.packsources`** names every `.spawn` file the world packs,
  in LOAD ORDER (an npc's roster position follows it): a new file goes at the
  end, a renamed or replaced file keeps its line's place, and the list is never
  re-sorted (tools/revconfig_lists.py, tools/organize_folders.py and the editor
  keep it so). Nothing is walked.
- **The `mapspawns` index** (34 on osrs243, `34_mapspawns.pack`) has two
  groups, found by name. All integers are big-endian, names end with a 0,
  and every id is 32 bits.

  `spawns`, one file: the frame.

  ```
  u32 version (2; 1 carried a lane list and a per-file origin byte)
  u32 npc_count, obj_count          ; rows in the npc roster and the obj list
  u32 square_count, file_count
  u32 event_count (at most 32)
  u32 suppression_rows, suppressed  ; `-name` rows read, spawns they removed
  event_count x name                ; an npc row's event indexes this list
  file_count  x path                ; relative to the spawns directory it is under
                u32 npc_first, npc_count, obj_first, obj_count
  ```

  `spawn_squares`, one file per map square with at least one row, file id =
  `(x >> 6) << 8 | (z >> 6)`:

  ```
  u32 npc_count
  npc_count x u32 order, u32 npc_id, u16 x, u16 z, u8 level, u8 event (0xFF: none)
  u32 obj_count
  obj_count x u32 order, u32 obj_id, u32 count, u16 x, u16 z, u8 level
  ```

- **Load order is kept.** The server depends on the order spawns are merged
  in: an npc's roster position is its static-spawn number and decides its
  npc slot, and ground objs are added in list order, which decides stacking
  on a tile. The text loader walks each directory sorted by name, appends
  rows in line order, and applies suppressions once after the whole merge. So every row stores its `order`, its position in the
  merged list, and the reader puts each row back there. Event names are
  stored in the order the text loader interns them, and the per-file ranges
  let the reader rebuild the per-file record the reload diff uses.
- **Suppressed rows are not in the index.** A live reload therefore reloads
  the whole rebuilt index, never one file's text over it: deleting a `-name`
  row and rebuilding brings the row back (see "Live reload from the server
  cache").
- **At boot the index is the only source.** A server booted from the server
  cache reads its spawns from the index and opens no `.spawn` file. A cache
  with no `mapspawns` index refuses to boot; it never falls back to the
  text.
- **The build is stricter than the text loader** in two places: `#<id>` must
  be a record the output lists (the server accepts any id), and a tile off
  the map is an error.

## The pack revconfig

```ini
; <content>/pack/osrs243/pack_revconfig_osrs243.ini
[pack]
revision = 243
epoch = dat2

[dat2_pack:client]
master_index = 255
0  = 0_animations.pack
2  = 2_configs.pack
5  = 5_maps.pack
7  = 7_models.pack
; ... every index the client cache has

[dat2_pack:server]
master_index = 255
2  = 2_configs.server.pack     ; the same groups, plus the server's tables
5  = 5_maps.pack               ; the server reads squares from its own cache
32 = 32_server.pack            ; server only: stamp, client ids, registers, name tables
33 = ../../server/scripts/build/scripts.pack
                               ; server only: replaces script.dat / script.idx
34 = 34_mapspawns.pack         ; server only: npc and obj spawns
```

- A section is one output. `client` is the cache the client reads and JS5
  serves; `server` is the cache the game server boots from. The build
  command gives each output's directory.
- An index line names the pack file its groups come from, relative to the
  revconfig's directory.
- Index numbers are the revision's own. Server-only indexes take numbers
  the client section does not use: osrs243's client cache ends at 24
  (gamevals), and rscache's dat2 reader holds indexes up to 36, so the
  server-only ones start at 32.
- Only dat2. The server does not run dat1 revisions; the client keeps its
  existing dat1 paths, which are outside this design.

### Pack files

A pack file lists one index's groups, one per line: `id = name`
(`11 = npc/fairy2_broken_leg_head` in `7_models.pack`). The name says where
the group's asset is found in the content tree.

A config index goes one level deeper: each group is a config **type**, and
its files are that type's records. Its line names the type's **name
tables** after `@`:

```ini
; 2_configs.pack (client)
9  = npc  @ npc.compack qbd/npc.compack
16 = varp @ varp.compack

; 2_configs.server.pack (server)
9  = npc  @ npc.compack qbd/npc.compack
16 = varp @ varp.compack server/varp.compack
```

### Name tables: one format, one id rule

A name table is plain lines. Each is either pinned or not:

```
; npc.compack: generated from the cache        ; qbd/npc.compack: ours
0=hans                                          queen_black_dragon
1=man                                           tormented_demon

; server/varp.compack: ours, server only
bankpin_code
mock_zone_clock
```

- **`id=name` is pinned.** Jagex's records are pinned: their ids are facts
  of the cache.
- **`name` alone is unpinned.** The build assigns its id. Everything this
  tree adds is unpinned, so a new OSRS revision can never collide with it.
- **Side comes from the pack that lists the table, not from the file's
  name.** A table the client pack and the server pack both list is in both
  caches. A table only the server pack lists is server-only.
- **All of a type's tables are one namespace.** A name in two tables, or an
  id pinned twice, is an error. Nothing overrides anything.
- **A record is in a cache only if its name is in a table that cache's pack
  lists.** Records stay `[name]` blocks in the content tree. A listed name
  with no block is an error; a block no table names is not packed.
  *Today's tree has 23 such names* (22 in Jagex's tables with no record
  anywhere, and one npc); until they are cleaned up the build leaves them
  out, as today's bake does, and prints the count.
- **Comments.** `;`, `#` and `//` start a comment line, and ` //` after
  whitespace ends a line: Jagex-derived tables carry notes that way
  (`388=trail_item_group  // cache: param_258`).

This is the whole replacement for `.alloc`, `.client`, `.server`,
`ss_allocate.py`, the `content.ini` floors and `alloc_rebase.py`. The
existing `.alloc` files are already `id=name` tables, so the first pack
revconfig lists them pinned; they lose their ids later, once nothing on
disk holds one (see [Phases](#phases)). Two things keep them from being
listed exactly as they are, and `tools/pack_revconfig_init.py` handles
both when it writes the first pack revconfig:

- The npc, loc and obj ledgers mix names the client cache carries with
  server-only ones, so each is split by side into
  `tables/<type>.client.alloc` and `tables/<type>.server.alloc`.
- A lane's ledger repeats a few of the root ledger's lines (7 today). An
  identical repeat is dropped; a conflicting one is an error.

### How unpinned names get ids

These are the server packer's classes, given to rscache as its id policy.
Ids are 32-bit everywhere on the server. For the records of a config type:

| Names | Id |
|---|---|
| pinned | as written |
| unpinned, in a table the client pack lists | the next ids after the highest pinned id, in table order then line order |
| unpinned, server-only | `0x01000000 + n`, in table order then line order |

- The server-only range starts at 16,777,216: the first id no 24-bit client
  field can hold. Adding a client-visible record never moves a server-only
  id, "can the client see this id" is one comparison, and the server's
  32-bit paths run on every boot instead of waiting for the day a type
  outgrows 16 bits.
- Client-visible ids must fit the client's field for that type on that
  revision (16 bits for npcs, locs, objs, seqs, spotanims and inventories on
  osrs243; every other type is held below the server range until its real
  field width is written down). The build stops, naming the type and the
  count, when a type runs out, unless that type is
  [wide](#wide-ids-on-the-client). A pinned id a client pack lists is
  checked the same way.
  Locs are the tight one: Jagex uses 63,925 of 65,536. We do not expect to
  add many.
- Asset **groups** (models, map squares, scripts) are not put in the high
  range. A dat2 index file is an array by group id, so unpinned groups take
  the next ids after the highest pinned one, client-listed first, then
  server-only. Group ids past 65,535 use dat2's extended sector header,
  which rscache already reads and writes.
- The server cache's reference tables use format 7, whose file ids are
  smarts, so a group's record ids may be any 31-bit value.
- Ids may change on a clean build. They may not change under a running
  world: build state beside the outputs (not committed) keeps every
  assigned id across incremental builds and never reissues a retired one.
  When it cannot be honoured the build says a restart is needed.

### Sources and includes

```ini
[pack]
revision = 243
epoch = dat2
include = ../osrs243/pack_revconfig_osrs243.ini   ; a world built on osrs243

[sources]
content = ../..
rev     = osrs243
configs = configs/osrs243 server/scripts/osrs243
client  = pure
```

- `[sources]` is the packers' section, carried by rscache as written.
  `content` is the content tree, `configs` the directories searched for
  record blocks (a custom world names only its own), `rev` the cache
  profile, and `client` whether the client half is the base revision's
  cache (`pure`) or the merged tree's (`tree`): always stated. The cache a
  client output starts from is the build's argument (`torirspack build
  --base DIR`, the make targets' `TORIRSSERVER_CACHE_BASE`), never a path
  in a committed file.
- **The client output is the base cache plus the tree's edits.** A group
  the tree has no source for is carried from the base whole, and each
  index's table version, group versions and name flags continue from the
  base's. That is what makes the output identical to today's bake; a tree
  with no base writes only what it states.
- A group's name hash is on its own line. 19,025 groups of Jagex's
  (music, sprites, binary, clientscripts) are stored under a name hash that
  is not the hash of their name; their line says so as a tree's pack line
  does, `<id> = <name> hashname("<text>")` or `<id> = <name> hashcode(N)`
  (one grammar, `3rd/rscache/src/rscache_packline.h`). The `[name_hashes]`
  section and its `.hashes` files are gone; the loader refuses the section.
- `include` adds another pack revconfig's indexes, groups and tables to this
  one. It can only **add**: a second line for the same index or group
  appends its tables, and a duplicate name is still an error. A world built
  on a revision is a pack revconfig that includes it and lists its own
  tables (`torirs`, `torirs_extras`).

### A completely custom world

A new pack revconfig whose pack files list only that world's maps, name
tables and script directories. Nothing else in the tree is packed. The
client still needs what its own code requires (the gameframe interfaces,
fonts, clientscripts), so in practice such a world keeps Jagex's tables for
those indexes and replaces maps, npcs, locs and scripts. No code changes.

## No root: one folder per world

`pack/` holds world folders and nothing else (the owner's ruling,
2026-12-11: "There should be no root."). A world is one pack revconfig in
its own folder:

```
<content>/pack/osrs243/   the 243 client cache and the official scripts: the
                          tree's own revision (meta.ini [cache] rev_name)
<content>/pack/torirs/    osrs243 plus our content; reads osrs243's statements
<content>/pack/torirs_extras/  torirs plus summoning, QBD/Tormented Demons and
                          the Ancient Curses
<content>/pack/osrs1/     revision 1, a revision's own folder (.revision)
```

- **The tree's revision folder is its source.** `pack/osrs243/` holds the
  files that used to sit at the top of `pack/`: the 22 index packs
  (`0_animations.pack` ... `22_animayas.pack`), `category.pack`,
  `stat.pack` and our name tables (`<ns>.names`). They are edited there.
  The generator (`tools/pack_revconfig_init.py`) writes only its own files
  beside them (`pack_revconfig_osrs243.ini`, `tables/`, the
  `*.client.pack` / `*.server.pack` lists and the generated indexes 24, 32,
  33, 34); it never regenerates a source and never reads a root. In its own
  folder it lists a source pack as it is, except index 2, whose client list
  is `2_configs.client.pack`.
- **`torirs` reads osrs243's statements.** Nothing in `pack/torirs/` is
  edited by hand: the generator writes its index packs from
  `pack/osrs243/`'s (each starts `; Generated by tools/pack_revconfig_init.py
  from pack/osrs243/<file>`), its server-only name tables from
  `pack/osrs243/<ns>.names` (`tables/<ns>.server.names`), and its server
  index names `../osrs243/category.pack` and `../osrs243/stat.pack` where
  they are. What it adds is its own (`configs/torirs/`, `torirs/` asset
  folders, `tables/torirs.*`).
- **Which folder is "the tree's".** Every reader asks one place: meta.ini's
  `[cache] rev_name` gives `pack/<rev_name>/`. C: `RSCache_TreeRev` /
  `RSCache_TreePackDir` (`3rd/rscache/src/rscache_nameids.c`); cachepack:
  `cp_tree_dir` (set from the tree's meta.ini, else `--rev`, before any
  command reads a tree; with neither it stops); Python: `name_ids.tree_rev`
  / `name_ids.tree_pack`; cs2dom: `treePackDir` (`tools/cs2dom/src/pack.js`).
  A tree whose meta.ini names no revision has no pack folder, and every
  reader says so and stops: none falls back to the top of `pack/`.
- **`sscompile --pack`** defaults to the tree's folder. On a revision
  folder (one that holds a `pack_revconfig_*.ini`) its symbol walk reads
  the source packs and name tables and skips subfolders (`tables/`), the
  generated `*.client.pack` / `*.server.pack` lists and the generated
  digit packs the ContentRegister does not register (24, 32, 33, 34).
- **The server's input walk** (`RSCache_ServerPackInputs`, which the
  server cache's `inputs` group and the boot's staleness check share)
  walks each world folder under `pack/` except a `.revision` one, and
  never a file at the top of `pack/`.
- **No lanes (phases 2 and 3, 2026-12-12).** The marked-lane folder, its
  three descriptor files, the lane name tables and the seam scripts are
  gone, and so are sscompile's lane options, the server cache's lanes
  group (group 3 is `names` now), the lane manifests and profiles, the
  overlay stagers and the Makefile's lane targets. What the summoning,
  curses and QBD/TD lanes carried is the `torirs_extras` world's (below).
  A world composes nothing it does not list.
- **osrs243 names nothing of ours.** Its name tables hold the 243 cache's
  names and the official content's server-only names. `curse_table`, the
  20 `curse_*` and the `rs2012_royal_*` dbrows, `zbuffer_model`, the
  curses and summoning varps and `stat 24 = summoning` moved to
  `configs/torirs_extras/<ns>.names` and `configs/torirs_extras/stat.pack`.
  The server-only ids of the names after them in each table moved down
  (server-only ids are not wire ids; the compiled scripts and the server
  cache agree on the new ones).
- **Checks.** `make -C src check-pack-revconfigs` regenerates every
  layout and fails if a committed file differs; `tools/test_pack_revconfig_init.py`
  (`test_no_root`) holds the generator to reading nothing at the top of
  `pack/`.

## A labelled revision matches its cache exactly

A pack revconfig named for a Jagex revision (`osrs243`, `osrs1`) packs a
client cache that IS that revision's cache: every group's stored container
byte for byte (compression type, compressed bytes, version trailer) and
every reference table byte for byte, so the master index carries Jagex's
CRCs. Sector order inside `main_file_cache.dat2` is storage, not content,
and is not part of the rule. Anything that changes what a client reads is a
different world with a different name (`torirs`), never the labelled revision.

This needs no pristine cache at build time. Jagex's compression is
reproducible from the unpacked bytes: every one of 5,740 sampled gzip and
bzip2 containers of `cache.osrs1` and `cache.osrs243` comes back byte for
byte from zlib level 6 (memLevel 8, the fixed header
`1f8b0800000000000000`) or bzip2 block size 1. So the rule is
`pack(unpack(cache)) == cache`, and `cachepack exact --cache DIR --rev NAME
--src TREE` is its gate: it packs the tree with no base and fails on any
group or table that differs.

### First seen: one folder per kind, one subfolder per revision

Assets are filed by what they are, then by the first Jagex revision that had
their value: **the first file with a value gets it; every later group with
that value, in any revision and under any id, names that file.** An asset is
filed in the earliest revision whose unpack has the same value for that group
id; later revisions' pack lines just name that file, and so do a revision's
own duplicates (Jagex ships one value under several ids). Only Jagex's caches count (today `osrs1` and `osrs243`, oldest
first: `REVISIONS` in tools/content_assets.py). An asset lives in
`<kind>/<rev>/`, where `<rev>` is the earliest of them that has it, and
nothing of Jagex's sits at the top of `<kind>/`:

```
<content>/models/osrs1/                the models OS1's cache has (243 names
                                       the ones it shares with OS1 here too)
<content>/models/osrs243/              the models whose value 243 has first
<content>/models/torirs/ torirs_extras/  what the tree authors (not Jagex's)
<content>/configs/<rev>/               the cache's record ids and tables, per revision
                                       (configs/osrs243/all.npc.compack, .order, ...)
<content>/configs/torirs/ torirs_extras/  a world's own records and name tables
<content>/server/scripts/<rev>/        a revision's records (whole, in their homes),
                                       scripts and spawns, areas and features inside it
<content>/server/scripts/torirs/ ...   a world's own scripts, its versions of
                                       official ones included
<content>/pack/<rev>/                  pack_revconfig_<rev>.ini and its pack files
```

The same holds for every asset kind: `animsets/ framemaps/ interfaces/
synth/ maps/ songs/ models/ sprites/ textures/ binary/ jingles/ scripts/
fonts/ samples/ patches/ defaults/ worldmap/{geography,areas,ground}/
dbindex/ animayas/`.

- **A revision's pack file says which file is which id, always by path.**
  Every line names its files with `file("<rev>/<name>")`, relative to the
  kind's folder: `pack/osrs1/7_models.pack` names OS1's models in
  `models/osrs1/`, and `pack/osrs243/7_models.pack` names 243's in
  `models/osrs243/` and the ones it shares with OS1 in `models/osrs1/`. The
  two can name the same file under different ids. The worlds generated from
  243 (`pack/torirs/`, `pack/torirs_extras/`) carry the same file() fields
  (tools/pack_revconfig_init.py), except where a world names its own file.
  A line's name stays the record's symbol; file() is only where its bytes are.
- **One copy.** A value OS1 and 243 both have is one file, in `<kind>/osrs1/`,
  named by both revisions' packs. It is stored under the name the first
  revision to have it gave it (OS1's unpack names, `interface_223`); 243's
  line calls the same file by its own symbol (`223=peng_emote
  file("osrs1/interface_223")`). Today 243 shares 5,565 groups with OS1:
  3,772 synths, 834 sprite packs, 497 songs, 266 jingles, 136 patches, 30
  interfaces, 23 clientscripts, 5 fonts and 2 title images.
- **The value is the unpacked asset, not the cache's stored bytes.** A
  group's value is the files the unpack writes for it (each by its suffix
  after the group's stem and its content) together with the file ids the
  cache's reference table gives the group. Two caches can store one value in
  different bytes: 243 stores 29 interfaces (`48=bob_locator_amulet`,
  `62=cave_goblin_markers`, ...), 9 sprite packs (`871=ii_impling_icons_4`,
  ...) and 23 clientscripts (`25=closebutton`, ...) in its own encoding (a
  newer interface field set, the clientscript trailer, the sprite palette
  order) while unpacking to exactly OS1's files. They are OS1's files: the
  encoding is the revision's, stated in `pack/<rev>/` (`*.groups`,
  `8_sprites.encoding`), so packing the one file gives each revision's
  client its own bytes, unchanged. An XTEA-encrypted map square needs
  nothing special: the unpack decrypts it with `pack/<rev>/5_maps.xteas.json`.
- **Which unpack is compared** is what makes the rule reproducible. The
  revision being unpacked: what the run writes. An earlier revision with
  `pack/<rev>/assets.manifest` (one unpacked on its own, OS1): its manifest,
  the sha256 of each file as its unpack wrote it; each committed file is
  held to it or to `assets.curated` (an unrecorded hand edit stops the run
  rather than steering it), and a curated file is valued as its unpack. An earlier revision without one
  (one that was the tree's own, its folders holding curated text): a fresh
  unpack of its cache named by its committed pack folder, as a re-unpack
  with `--names` writes it. So the answer depends on the caches, the
  committed pack folders and the unpacker, never on text the tree wrote
  over an unpack (a curated component name, a script's locals).
- **A shared file keeps curated text.** The tree de-obfuscates what an unpack
  writes: a clientscript's header, callee names, locals and var names
  (`[clientscript,closebutton](int $parent_int0)` /
  `~closebutton_action($parent_int0, 535, 536)`), an interface's component
  names. That text packs to the same bytes, so the shared file carries it
  whichever revision had the value first and whichever revision's folder it
  was curated in: `scripts/osrs1/script_25.cs2` is 243's curated
  `closebutton` text, named by `pack/osrs1/` and `pack/osrs243/` alike, and
  it packs OS1's bytes into OS1's cache and 243's (with its trailer) into
  243's. `tools/content_assets.py` never deletes authored text: when a
  group's value matches an earlier file, or an earlier group of the same
  revision, the curated side's text goes into the shared file and only the
  copy is removed; two different curated texts for one value stay two files
  and the run lists them ("kept apart"). OS1 keeps a manifest of its unpack
  (`pack/osrs1/assets.manifest`, the value); text curated over it is recorded
  in `pack/osrs1/assets.curated` (`<sha256 of the text>  <path>`), and a hand
  edit is recorded with `--curate` rather than refused.
  - *What the packer is told.* Curated text is the same program; what can
    differ is how a name resolves in a world, and how an ambiguous spelling
    encodes. A shared script calls its callees by name in every world that
    packs it, so a revision of its own gives a script line the tree's name
    when the tree's line for the same id carries the same cache name hash
    (`26=closebutton_action hashname("[proc,closebutton_action]")` in
    `pack/osrs1/12_clientscripts.pack`: OS1's cache hashes 26 as exactly
    that; 110 of OS1's 209 scripts are named so, `31` and `153` by the same
    `hashcode()`), and `~closebutton_action` is 26 in OS1's world as in 243's.
    What a spelling cannot say, the unpack's comments state and the compiler
    reads back (cs2_compile.c): `// @rscache-frame` (the frame counts),
    `// @rscache-epilogue` (a fall-through return's defaults), and
    `// @rscache-lossless-v1 <hash>` (the original bytes, used only while the
    text above it still hashes as recorded, so curating a stamped script
    voids its stamp and its text must then compile to the bytes on its own).
    The 23 shared scripts carry none of them; the worlds' caches, byte for
    byte, are the check.
- **For that group id; another id only with the same files.** The earlier
  revision's group with the same id is asked first. A value an earlier
  revision has only under another id is that file too, the earliest
  revision's lowest such id (46 synths, 372 sprite packs, a song and a
  jingle of 243's are OS1's at another id). The unpack is not normalised
  for this: what it writes about a group is part of the value (a
  clientscript's `// 25` first line, which its lossless stamp hashes; an
  interface's comment), with one exception, the `//` note opening a sprite
  pack's `pack.meta` (`// Sprite pack 359 -- 1 sprites.`), which its reader
  skips. Identical member files under different ids (an animset's frames, a
  sprite pack's BMPs beside other geometry) are different groups and stay
  apart.
- **Within a revision too.** Two groups of one revision with one value are
  one file, the lowest id's: Jagex ships duplicates under different ids
  (OS1's sprite packs 183 and 184, 243's empty world map label groups), and
  every later one's line names the first file. Only the file is shared:
  each group keeps its own line (id, name, hash field) and is packed into
  the cache as its own group, under every id it has, so the caches are what
  they were. Its group metadata is per id in `pack/<rev>/*.groups`.
- **Category subfolders are part of the name.** `models/npc/`, `loc/`,
  `obj/`, `spot/`, `idk/` and the like are the group's name
  (`npc/goblin_head`), so they sit under the revision folder:
  `models/osrs243/npc/goblin_head.model`. A filepack's members are read
  beside the filepack (`maps/osrs243/m50_50.filepack` names
  `m50_50.jm2`, `m50_50/2.bin` in `maps/osrs243/`).
- **Unpacking a revision adds only what is new.** `tools/content_assets.py`
  (its docstring has the detail) unpacks the cache, takes every group's
  value as above, and looks it up in the earlier revisions (their caches:
  `--earlier-cache REV=CACHE`, default `cache.<rev>`, for the file ids and
  for the unpack of a revision with no manifest). A group whose value an
  earlier revision has is not written: its line names that revision's file,
  the one its own pack line's file() gives. A new group is written to the
  revision's own folder under the name the unpack gives it (or the name a
  `--names` seed gives it: the tree's curated names survive a re-unpack),
  so nothing already there is renamed or replaced.
- **The tree's own revision unpacks the same way.** `cache_upgrade.py`
  (step 5) runs `content_assets.py --own` for the new revision: only the
  asset folders and the asset packs' lines are written (the records,
  `meta.ini` and the name tables are the upgrade's other steps), its
  folders get no `.revision`, and a file already in `<kind>/<rev>/` that
  the unpack would spell differently (curated component names, script
  locals) is kept. A newer cache of the same revision passes
  `--changed-from <older cache>`, which replaces exactly the groups whose
  bytes changed (there the cache's bytes are the question: an unchanged
  group keeps the tree's curated file). A new revision is unpacked as the
  next one in `REVISIONS`, against the old as its earlier revision: what
  it shares stays where it is, and only its new values get a folder.
- **The rule is checked by reproducing it.** Re-unpacking cache.osrs1
  alone (`--stems pack/osrs1`) gives `<kind>/osrs1/` back file for file,
  its 23 curated scripts kept as `assets.curated` records them
  (2026-12-13: "osrs1 unchanged (43615 files)"); re-unpacking cache.osrs243
  with osrs1 as the earlier revision (`--names pack/osrs243 --own`) gives
  every `pack/osrs243/` asset line and every binary file back exactly, and
  writes nothing ("osrs243 unchanged (144990 files)"). What differs is text
  the tree authored on top of the unpack, which the run keeps (10,205
  files): script headers, locals and var names, 8 interfaces' component
  names, two dbindex columns.
  `tools/test_content_assets.py` (in `make -C src
  test-pack-revconfig-init`) holds the rule on a two-revision fake cache.
- **A revision inserted later (a backfill).** 184, 222 to 224 and 239 are
  not filed yet. One is added to `REVISIONS` in cache order, unpacked, and
  every later revision is then unpacked again with its committed pack
  folder as the `--names` seed: the values the inserted revision had first
  move to its folder, the later lines name them there, and the later
  folders' files no line names any more are listed for removal.
- **A file never changes under a revision that names it.** A different
  model is a different file.
- **`.revision` marks a revision's own pack and records folders, not the
  tree's.** `<kind>/osrs1/` and `pack/osrs1/` hold `.revision`, so the
  tree's walks (sscompile's, the server's) do not enter them. `<kind>/osrs243/`
  does not: 243 is the tree's own revision, and a walk over its assets (the
  interface `.compack`s, the clientscripts) must see them.
- **What is not Jagex's is a world's.** `<kind>/torirs/` and
  `<kind>/torirs_extras/` are the tree's own; no pack line of a Jagex
  revision names them. The Thistlewick Howl's den area is
  `worldmap/areas/torirs/thistle_den.wma`; an area the editor's instance
  helper writes goes to `worldmap/areas/<world>/`.
- **What stays at the top, and why.** The Thistlewick Howl's squares
  (the village `m72_56` to `m73_57`, the instance template `m0_100`) are
  the quest's, made in the editor, and live in `maps/torirs/`; the
  generator gives them torirs's groups (100, 18488, 18489, 18744, 18745),
  so torirs and torirs_extras ship them. `maps/multiway.csv` and
  `maps/instance_singleway.csv` are the server's zone data (LostCity's
  `content/maps/multiway.csv`), read by that path for every world
  (`torirs_server_content.c`); they are not a cache asset. Nothing of
  Jagex's stays at the top of `gamevals/` either: `cachepack unpack` writes the raw gameval groups and their index
  (`gamevals.filepack`) to `gamevals/<rev>/` (cp_tree_dir), `cachepack
  pack` and `pack_revconfig_init.py` read that index from the tree's
  revision's folder, and every `24_gamevals.pack` line names its group's
  file (`10 = gameval_10 file("osrs243/gameval_10")`).
- **Stale Jagex files are not kept.** Files an older cache wrote that no
  pack line of a counted revision names (three interfaces from 242 and
  earlier, 58 models from 241's unpack) were removed: their bytes are in
  no counted cache, and a backfill of the cache that had them files them
  again.
- **What Jagex's container said about a group** (its compression type,
  version and name hash) is a fact about that revision's cache, so it is
  stated in that revision's pack file, on the group's line, not beside the
  shared file.
- **Config records are per revision.** Npc 0 at revision 1 and npc 0 at 243
  are different records, so each revision's records are its own homes
  (`server/scripts/osrs1/...`, `server/scripts/osrs243/...`, each named by that
  revision's `<type>.packsources`) and its own id tables
  (`configs/osrs1/all.npc.compack`, `configs/osrs243/all.npc.compack`; meta.ini's
  `rev_name`, rscache's `RSCache_TreeConfigsDir`, tools/name_ids.py
  `tree_configs`). Nothing of Jagex's sits at the top of `configs/` or
  `server/scripts/`.

### Nothing inherits

A pack revconfig packs what its pack files name and nothing else. There is
no base world that a revision or a lane silently starts from, and no
directory that is included because it exists.

- **Assets and records:** only the lines in the revision's pack files.
- **Scripts:** the revision's scripts file lists every script source it
  compiles, by path, and `sscompile --sources <file>` compiles exactly
  that set. Scripts are filed by revision first and feature second:
  `server/scripts/osrs1/tutorial/`, `server/scripts/osrs243/tutorial/`. A
  revision's folder holds only the scripts that had to change at that
  revision, so opening it shows at a glance what changed from the one
  before. A scripts file may name any revision's version: if a script did
  not have to change between 239 and 243, the 243 list names the 239 one.
  OS1's client is a different client, so the OS1 list names its own. A new
  revision's changed files are copied into its folder by
  `tools/new_revision_scripts.py --old <rev> --new <rev> <file>...`, which
  writes the new list: every file the older list named, the changed ones
  replaced by their copies in the new folder (a list names every file; there
  are no directory or arrow lines).
- **Server tables, spawns, registers:** named the same way. If the OS1
  pack wants the skill table or a field register, a line says so.
- **The engine's own ids** (the names the server's C code looks up) are
  resolved against the names the pack lists. A name the pack does not
  have is an error at build time, with the engine feature that wants it,
  unless the pack says that feature is not part of this world.

What the tree itself authors never enters a labelled revision's client
half:

- a field no client opcode carries (`desc` on an npc, a category the scripts
  use) is in the record's whole block, and the build keeps it out of the
  client body (only the keys `configs/<rev>/all.<type>.order` and the cache state reach
  a labelled revision's client);
- a param only the server has is a `server_param=` line of the record, its
  default included; the packer refuses one stated as `param=`;
- a record or asset only the tree has, and any change to a value a client
  reads, belongs to a pack revconfig with its own name, which lists them
  explicitly. Its client cache is its own, with its own master CRC.

#### No walk of the tree enters a revision's folder

A revision keeps its own files in folders marked with `.revision`
(`configs/osrs1/`, `server/scripts/osrs1/`, `pack/osrs1/`, `interfaces/osrs1/`,
and so on; `find <content> -name .revision` lists them). Its names collide with the
tree's: `configs/osrs1/groups.pack` names the config *groups*, `5=inv`, beside
`configs/all.inv.compack`'s `93=inv`. When sscompile's pack walk entered that
folder, every untyped `inv` in a 243 compile resolved to 5. `inv_setvar` then
wrote to container 5, which nothing reads, and the selftest lost item charges
(three failures on the OS1 merge, 2026-12-11). A revision's pack names its own
folders as roots instead.

Every walker asks one function:
`ContentRegister_IsRevisionDir` (`src/content/content_register.c`), which
`ssc_revision_dir` wraps for the compiler. Two copies remain where that file
is not linked: cachepack (`3rd/rscache`, its own library) and
`torirs_spawn_text.c` (also linked into tools without the register). The walkers, as checked on 2026-12-11:

| Walker | Where | Enters a `.revision` folder? |
| --- | --- | --- |
| sscompile pack walk, `SSC_SymbolsLoadPackDir` | `src/serverscript/ssc_symbols.c:1027` | no (it did; the fault above) |
| sscompile constant walk, `SSC_SymbolsLoadConstantDir` | `src/serverscript/ssc_symbols.c:1197` | no |
| sscompile dbtable walk, `SSC_SymbolsLoadDbTableDir` | `src/serverscript/ssc_symbols.c:1412` | no (it did) |
| sscompile `.varp` declarations, `SSC_SymbolsLoadVarpDecls` | `src/serverscript/ssc_symbols.c:1817` | no (it did) |
| sscompile source walk, `walk_sources` | `src/serverscript/ssc_build.c:1337` | no |
| sscompile input listing hash, `dir_listing_hash` | `src/serverscript/ssc_build.c:1432` | no |
| sscompile `collect_sources` | `src/serverscript/ssc_compile.c:4502` | no |
| server `.constant` walk, `walk_configs` | `src/torirsserver/torirs_server_content.c:3058` | no (it did; OS1's 15 constants loaded, none sharing a name with the tree's 19,823) |
| server pack staleness, `walk_new_sources` | `src/torirsserver/torirs_server_packcheck.c:350` | no (it did: 13 "new" sources, the block printed 122 times per selftest) |
| server script staleness, `scripts_scan_newer` | `src/torirsserver/torirs_server_scripts.c:258` | no (it did) |
| server spawn text, `ToriRSSpawnText_Walk` | `src/torirsserver/torirs_spawn_text.c:365` | no (own copy) |
| pack inputs, `walk_dir` | `src/torirsserver/torirs_pack_inputs.c:498` | yes, by design: it walks only the folders a revision's own `walk` line names |
| cachepack record walk | `3rd/rscache/tools/cachepack/cp_walk.c:86` | no (own copy) |
| cachepack orphan report, `report_orphans` | `3rd/rscache/tools/cachepack/cp_assets.c:1124` | yes; it only prints a report and loads nothing |
| server-name allocator, `_files_by_extension` | `tools/ss_allocate.py` | yes, with no skip; retired: `claude/pack-names` deletes it (2ff423fc, "Rule 3: drop ss_allocate"). Until that lands it was harmless only by luck (server/scripts/osrs1 declares just `[varp_tutorial]`, already a 243 name); the first OS1-only server name would be given a 243 id |

A new walker of the content tree asks `ContentRegister_IsRevisionDir`
before it recurses. `test-ss-symbols` ("revision:") holds the compiler's
three symbol walks to it.

#### Names with two meanings

A bare name that resolves in two namespaces where the operand has no type
to choose by compiles to the lowest kind, with a warning
(`SSCOMPILE_AMBIGUOUS=all` lists every site; a build shows the first 19).
A full 243 compile at d774173f prints 53 such sites over 40 names. The
compiler's own `inv` TYPE seed (118) no longer counts as a meaning, and the
`2_configs 5` meaning is gone with the walk fix. They stay warnings, not
errors. That is a ruling, not a check: nobody has yet confirmed that each
"Compiled" column is the record its scripts mean (`hitpoints` compiling to
the param and not the stat is the first to look at):

| Name | Meanings | Compiled | Sites |
| --- | --- | --- | --- |
| `bronze_scimitar` | obj 1321 and dbrow 65809 | obj 1321 | 8 |
| `ii_jar_generator` | obj 11258 and 4_soundeffects 3726 | obj 11258 | 7 |
| `bronze_dagger` | obj 1205 and dbrow 65800 | obj 1205 | 1 |
| `bronze_full_helm` | obj 1155 and dbrow 65801 | obj 1155 | 1 |
| `bronze_kiteshield` | obj 1189 and dbrow 65802 | obj 1189 | 1 |
| `bronze_sq_shield` | obj 1173 and dbrow 65810 | obj 1173 | 1 |
| `herder_plaguesheep_1` | npc 3986 and dbrow 65584 | npc 3986 | 1 |
| `herder_plaguesheep_2` | npc 3987 and dbrow 65585 | npc 3987 | 1 |
| `herder_plaguesheep_3` | npc 3988 and dbrow 65586 | npc 3988 | 1 |
| `herder_plaguesheep_4` | npc 3989 and dbrow 65587 | npc 3989 | 1 |
| `hitpoints` | param 3009 and stat 3 | param 3009 | 1 |
| `nails` | obj 1539 and dbrow 65847 | obj 1539 | 1 |
| `npc_colossi_finalboss_01_death` | seq 10888 and spotanim 2680 | seq 10888 | 1 |
| `npc_colossi_javelin_01_artillery_fire` | seq 10899 and spotanim 2676 | seq 10899 | 1 |
| `npc_colossi_javelin_01_spearhead` | seq 10896 and spotanim 2673 | seq 10896 | 1 |
| `npc_colossi_shockwave_01_clapattack` | seq 10903 and spotanim 2679 | seq 10903 | 1 |
| `poh_costumes` | inv 637 and 3_interfaces 675 | inv 637 | 1 |
| `rune_kiteshield` | obj 1201 and dbrow 65854 | obj 1201 | 1 |
| `sailing_crew` | 3_interfaces 938 and dbtable 173 and category 2376 | 3_interfaces 938 | 1 |
| `tfa_chests` | inv 1029 and 3_interfaces 973 | inv 1029 | 1 |
| `toa_chests` | inv 811 and 3_interfaces 771 | inv 811 | 1 |
| `tob_chests` | inv 612 and 3_interfaces 23 | inv 612 | 1 |
| `trail_clue_master` | obj 19835 and category 8220 | obj 19835 | 1 |
| `vfx_npc_yama_magic_fire_spotanim01` | seq 12098 and spotanim 3246 | seq 12098 | 1 |
| `vfx_npc_yama_magic_shadow_spotanim01` | seq 12095 and spotanim 3243 | seq 12095 | 1 |
| `vfx_player_yama_magic_fire_impact01` | seq 12099 and spotanim 3247 | seq 12099 | 1 |
| `vfx_player_yama_magic_fire_impact_end` | seq 12100 and spotanim 3248 | seq 12100 | 1 |
| `vfx_player_yama_magic_shadow_impact01` | seq 12096 and spotanim 3244 | seq 12096 | 1 |
| `vfx_player_yama_magic_shadow_impact_end` | seq 12097 and spotanim 3245 | seq 12097 | 1 |
| `vfx_yama_flaming_rock_impact_01` | seq 12106 and spotanim 3255 | seq 12106 | 1 |
| `vfx_yama_flaming_rock_projectile_01` | seq 12105 and spotanim 3254 | seq 12105 | 1 |
| `vfx_yama_flaming_rock_spotanim_01` | seq 12104 and spotanim 3253 | seq 12104 | 1 |
| `vfx_yama_meteor_projectile_01` | seq 12114 and spotanim 3271 | seq 12114 | 1 |
| `vfx_yama_meteor_spotanim01` | seq 12113 and spotanim 3270 | seq 12113 | 1 |
| `vfx_yama_shadow_root_impact_01` | seq 12112 and spotanim 3261 | seq 12112 | 1 |
| `vfx_yama_shadow_root_projectile_01` | seq 12111 and spotanim 3260 | seq 12111 | 1 |
| `vfx_yama_shadow_root_spotanim_01` | seq 12110 and spotanim 3259 | seq 12110 | 1 |
| `vfx_yama_shadow_spike_projectile_01` | seq 12108 and spotanim 3257 | seq 12108 | 1 |
| `vfx_yama_shadow_spike_spotanim_01` | seq 12107 and spotanim 3256 | seq 12107 | 1 |
| `vial_empty` | obj 229 and 4_soundeffects 2610 | obj 229 | 1 |

### Where the osrs243 tree drifted (history)

*Measured before the pure client: today the osrs243 client equals `cache.osrs243`
in every group (the layout as it is, above).*

Measured on the client cache `torirspack build` writes from the osrs243
tree, against `cache.osrs243` (master CRC `a71e7de5` against `3a72b58a`):

| Cause | Size | Fix |
| --- | --- | --- |
| Containers recompressed with other settings | 115,427 of 121,768 | The container writer compresses as Jagex did |
| Config records with opcodes in another order | overlay, loc, npc, obj, seq, spotanim | The encoder writes the packer's order |
| Sprites re-encoded (palette colour 0 as 1; other row order) | 6,217 groups | The sprite encoder is exact |
| Server params (ids 3000 up) written into client obj and npc records | 680,193 lines on 33,752 objs, 19,600 on npcs | Server tables go to the server section |
| The tree's edits to Jagex records (loc categories, `desc`, names, ops) | about 7,000 locs, 3,800 npcs, 109 objs | Server section, or a lane |
| Records and assets only the tree has | 3 objs, 41 npcs, 3 locs, 3 varbits, 99 sprite groups, 10 interfaces, 7 gameval groups | Server tables, or a lane |

### The live world is its own pack revconfig: `torirs`

A labelled revision's pack revconfig names Jagex's files and nothing of
ours. Everything ToriRS adds or changes is packed by a world with its own
name, `pack/torirs/pack_revconfig_torirs.ini`, which lists every file it
packs: Jagex's, by the same names `pack/osrs243` uses, and its own.
There is no file that is merged over another revision's records, and no
switch that makes one layout pack "the tree's" client: what a client
holds is what its pack files name.

- **What is in it** (the owner's ruling, 2026-12-11): the halloween and
  thistle content, clientscript 6716 `torirs_settings_get`, and the
  `torirslive` lane (login screen, the fps-cap scripts, `enum_3504`).
  Everything else a client sees is Jagex's and is the cache's record or
  asset, with the server scripts changed to work on it: the Underground
  Pass demons stay their one cache record and are calmed by script, the
  menagerie's extra pets sit on unused bits of Jagex's own varps, the
  gauntlet interfaces are the cache's, and `herb_tar`, the retired
  `tormented_demon_protect_*` npcs and the 99 ToA sprite groups (copies
  of groups the cache already has under other ids) are deleted. Table
  names with no record behind them are deleted too.
- **A full trio.** `pack_revconfig_torirs.ini`, `server_revconfig_torirs.ini`
  and `client_revconfig_torirs.ini` (in `revconfig/torirs/`, a file of its
  own that the live manifest names). The wire and the cache profile stay
  osrs243's; nothing chains to the osrs243 files.
- **Custom is a place.** Everything of ours a client sees is under a
  `torirs/` folder of its kind: `<kind>/torirs/<name>` for an asset,
  `configs/torirs/*.<type>` for a record only we have or one we replace.
  Nothing unpacked from a cache is ever under a `torirs/` folder, and
  nothing of ours on the client side is outside one. A check proves the
  other half when the cache is present: every cache-made file a pack
  names equals what `cachepack unpack` of the revision that introduced it
  writes.
- **Assets.** The revision folder's file
  (`interfaces/osrs243/gauntlet_recipes.if`) is what the cache that first
  had those bytes shipped. A world's changed version
  sits in that world's subfolder (`interfaces/torirs/gauntlet_recipes.if`)
  and that world's pack line says `file("torirs/gauntlet_recipes")`.
- **Records only we have** (the thistle quest's locs, npcs and objs, our
  varbits, ported npcs, 99 sprite groups) are authored files that only
  `pack/torirs` names.
- **A Jagex record a world replaces** is left out of the Jagex file's
  line in that world's pack file with `except("<name>")` after the table
  it comes from, and stated whole in the world's own file. Every record a
  pack packs comes from exactly one named file; the same record in two
  named files is a build error naming both, and an `except` naming a
  record the table does not hold is one too.
- **What the compiler needs and no client reads** (a varc's `type`) is
  the record's server section, stated once for every world.
- **The cache lane** `torirslive`, which today is baked over the cache by
  three cachepack passes, becomes lines in `pack/torirs`'s pack files.
  The live package builds `pack/torirs`.

What goes away when this lands: `configs/treeedits.<type>` and
`[sources] edits`, their merge rank, `pack/osrs243_tree`,
`[sources] client = pure|tree`, the `<kind>/osrs243/` copies of assets
the tree had edited, `pure_assets.txt` and `lane_candidates.txt`.

**As built (2026-12-11).** `pack/torirs/` is generated like osrs243's
(`make -C src pack-revconfig-torirs`, checked by `check-pack-revconfigs`)
and built by `make -C src torirsserver-servcache-torirs`; `build_package.py
--server-cache` ships it (`LIVE_LAYOUTS`), and the packaged manifest names
`revconfig/torirs/client_revconfig_torirs.ini`.

**The live build command** is now `python3 tools/deploy/build_package.py
--server-cache` (`make -C src deploy DEPLOY_ARGS=--server-cache`). It
compiles `server/scripts/build` and then `build_torirs`
(`make torirsserver-scripts-torirs`), builds pack/torirs with `torirspack
build --exact` into the stage as `cache.osrs243/` and
`cache.osrs243.server/`, checks the stamp, and points `torirsd.ini` at the
server cache. `--lane torirslive`, which the live host's own build script
still passes, is read as `--server-cache` and prints a note saying so.

Both layouts build with **no base cache** (`--exact`): every group is
restated from `pack/osrs243/*.groups`, and pack/torirs reads them through
`statements = ../osrs243`. So a group the world does not change is
`cache.osrs243`'s own bytes. Measured 2026-12-11, against `cache.osrs243`
the torirs client (4a25f026) differs in 10 groups: npc, loc, obj and enum
(index 2), clientscripts 907, 3645, 3646 and 6716, and the two reference
tables. A `--base` build of the same layout (1bb708fe) decodes to the same
records, but re-compresses every one of the 121,653 groups it copies, so
it is not offered. A client holding today's live cache (`cache.osrs243`
plus the old torirslive bake, rebuilt from 085e7ce0^ and content
aa4cd368a^) downloads 25 groups, 2,681,462 bytes, when the world moves:

| index | groups | bytes | why |
| --- | --- | --- | --- |
| 2 configs | 4 | 1,958,010 | npc, loc, obj (the thistle and halloween records, new to live) and enum |
| 6 songs | 1 | 11,181 | scape_main: 2740's container there, 243's here (decoded equal) |
| 8 sprites | 8 | 25,649 | the login screen: likewise |
| 10 binary | 3 | 473,346 | likewise |
| 12 clientscripts | 4 | 5,086 | 907, 3645, 3646, and 6716 (new to live) |
| 255 | 5 | 208,190 | the reference tables of those indexes |

- **The client is what the group lines name.** There is no `[sources]
  client` key (cachepack and torirspack refuse it). A type's client records
  are exactly the names its line's client tables hold, each one's body in
  the config file beside its table: `configs/all.<type>.compack` names the
  export's records (`configs/all.<type>`), `configs/torirs/<type>.names` the
  world's (`configs/torirs/*.<type>`). pack/torirs's lines are
  `9 = npc @ ../../configs/all.npc.compack ../../configs/torirs/npc.names` and
  `8 = enum @ ../../configs/all.enum.compack except("enum_3504")
  ../../configs/torirs/enum.names`; pack/osrs243's client lines name Jagex
  tables only. A name in two tables of a line without except() is a build
  error naming both files.
- **The world's tables** are `.names` in rule 3's format (pinned
  `id=name`), beside the files that state the records; the tree's ledgers
  no longer hold those names. `configs/torirs/` carries a `.revision`
  marker, so no walk reads it unless a revconfig names it as a root.
- A record's client section is in `configs/torirs/`, its server section
  where it was (`server/scripts/seasonal/configs/halloween2026_cast.npc`,
  `server/scripts/edited/thistle_*/configs/`), stating server keys only. A
  world record with no `param` line has no client params.
  `server_param=<name>,<value>` is a param for the server's record only:
  never in a client body, the same param table on the server, and a name
  stated both as `param` and `server_param` is refused (docs/ORGANIZE.md,
  "The server's own params").
- **Assets are the pack lines.** A line of pack/torirs is pack/osrs243's,
  or carries `file("torirs/<name>")` because `<kind>/torirs/<name>` exists
  (the login screen, scripts 907, 3645, 3646, 6716). The generator writes
  the lines from the world folders and refuses a world file no group is
  named for; `PROVENANCE.md` says where the login screen came from.
- `[sources] statements = ../osrs243`: a world over a revision's cache
  reads that revision's statements (sprite encodings, long script vars);
  `tools/pack_revision_statements.py` writes them and the gameval groups.
- A clientscript whose cache-made header is the unpack's
  `[proc,script<id>]` (the name is in its bytes) is called by its pack
  line's name.
- `revconfig/torirs/client_revconfig_torirs.ini` is osrs243's but for its
  header and `[pack] revconfig = pack_revconfig_torirs.ini`;
  `tools/check_client_revconfig_twins.py` (in `check-client-revconfig`)
  fails when they differ anywhere else.
- **Deleted:** `[sources] client`, `[sources] edits`, the treeedits merge
  rank, `[pure]`, `lane_candidates.txt`, `pure_assets.txt`,
  `tools/pack_pure_split.py`, `pack/osrs243_tree`, the torirslive lane.
- **The world's server folder.** `server/scripts/torirs/` (marked
  `.revision`) holds what only the torirs world's server reads: `thistle/`
  (the thistle records' server sections, their scripts, the quest, two npc
  spawn rows) and `halloween2026/` (the trick-or-treaters' server
  sections). pack/torirs names it as a configs root and a spawns directory
  (`[sources] spawns` takes several directories); pack/osrs243 names
  neither it nor `configs/torirs`, so osrs243 packs and compiles none of
  the world's content and answers `::thistlewick` as an unknown command.
- **Script lists.** `pack/<world>/script.packsources` lists what a world
  compiles (`sscompile --sources`). A line ending in `/` names every script
  under that folder as `--src` walks it; the first such line IS the `--src`
  root, with its lanes, seams and constants, so osrs243's list is
  `server/scripts/osrs243/` and compiles exactly what
  `--src server/scripts/osrs243` does.
  A later one (`server/scripts/torirs/`) is one more root, entered although
  marked because the list names it, and its `.constant` files are read; a
  directory line never enters a `.revision` folder below it that it does
  not name. torirs's list is osrs243's plus `server/scripts/torirs/`
  (`make -C src torirsserver-scripts-torirs`, into
  `server/scripts/build_torirs`). Compiled, every script the two worlds
  share is byte-identical; torirs has the thistle and Halloween 2026
  scripts more.
- **Halloween 2026 is the torirs world's** (no lane since 2026-12-11):
  its scripts, constants, varp sections, cast and spawn rows are in
  `server/scripts/torirs/halloween2026/`. Its spawn rows sit under
  `==== NPC event=halloween2026 ====` and stand only while the world event
  is on (`TORIRSSERVER_EVENTS=halloween2026`, `::event`).
- **A world's version of an official script** (the owner's ruling,
  2026-12-12: "Duplicate and manage by hand"). There are no seams. An
  official script names nothing of ours; a world that changes it has its
  own version of the whole file in its own tree (the editor's Make copy
  puts it at the official path with the world's folder in place of the
  revision's, editor_worldfile.h Editor_WorldFileNew; and a world's save
  of a record writes in place only into a file no other revconfig's list
  names, otherwise into a new file of its own the same way, the owner's
  2026-12-15 rule), and its `script.packsources` names that file instead of the
  official one (the lists name every file, so the official one is simply
  not listed), under a version note:

  ```
  // version of server/scripts/osrs243/skill_cooking/scripts/cooking.rs2 hash 42510cd20a6204c3
  server/scripts/torirs/skill_cooking/scripts/cooking.rs2
  ```

  The note is the only thing that says which file a world's file is a
  version of (the links' arrows and the script language server read it; no
  folder does). Its `hash` (FNV-1a 64 of the official file when the version
  was made) is how the editor tells that the official file changed since
  (its links' "changed upstream"). A record file works the same way in its
  own list. A change to the official script is carried into each world's
  version by hand.
  torirs has its versions of `cooking.rs2` and biohazard's `chemist.rs2`
  (Halloween 2026's sugar and chemist); torirs_extras's list names those two
  and its own versions (below).
- **Client keys in server sections: one list, only shrinking.** *(History: the
  records are whole now, and a param the client does not get is a
  `server_param` line; see the layout as it is.)* A server
  section states server keys only. Where it still states a key the client
  reads for a record the cache holds, the (type, key, record) must be in
  `pack/osrs243/server_client_keys.txt` (`[sources] client_keys`, read by
  osrs243 and torirs; OS1 has none and stays strict). The build refuses an
  unlisted one, an entry no server section states any more, and one whose
  value is now the cache's, so the list cannot grow or go stale. A record
  only the tree has, or one a world's own client folder states, never needs
  listing. A `param` line is listed as `param:<name>`, and only where the
  cache's copy of the record states that param with another value. Measured
  2026-12-11 against `configs/all.*`, per type:

  | type | (i) param not Jagex's | (ii) Jagex param the cache copy lacks | (iii) Jagex param, other value | equal to the cache |
  | --- | --- | --- | --- | --- |
  | npc | 182,688 | 24,745 | 73 | 5,677 |
  | obj | 680,196 | 0 | 0 | 0 |
  | loc | 372,780 | 0 | 0 | 0 |
  | struct | 0 | 0 | 0 | 0 |

  (i) and (ii) never reach the client (it is the cache's record), so they
  are not listed. (ii) is the combat block `gen_npc_stats.py` writes
  (attackrate 14,114, rangedefence 1,547, ...). The equal lines are that
  same generated block restating the cache, and are left alone. The 73 in
  (iii) are listed (attackrate, the defences, strengthbonus and the rest),
  most from `combat_stats.generated.npc`, a few hand-set in quest npc files.

  Which keys count as "read by the client" is the revision's: a field the
  register marks `native` or a param, or a key the type's codec states,
  except:
  - a codec key marked `CP_KEY_TEXT_ONLY`, which no opcode carries in any
    revision (a varc's `type`, read only by the script compiler: 197 lines
    left the list by this rule);
  - a register field marked `server_section = own`, which this revision's
    client does not read from the record: loc and npc `desc` (Jagex's 243
    cache states opcode 3 on 0 of 63,926 locs and 0 of 17,004 npcs, against
    18,014 objs; examine text for locs and npcs comes from the server).
    6,582 lines left the list.

  A register field marked `server_section = adds` (loc and obj `category`)
  may be stated by a server section only for a record whose cache copy
  states none; the value reaches the server half only (the server pack's
  record body), never the client cache. Where the cache states one, the
  server's line is refused: equal is redundant, other is wrong. 3,852 loc
  and 32 obj additions left the list by this rule. `category` is compared
  as the id it resolves to: the export writes `category=684`, an authored
  section `category=door_closed`. The rule is pinned by
  `torirspack_policy_test` (`test_client_key_rules`); the pure client's
  byte-for-byte equality with the cache is the build-level proof that no
  added category reaches a client.

  One `<type> <key> <record>` per line, sorted, so it reads grouped by type
  and key. 755 entries, every one debt for the content to fix (the server
  takes the cache's value; nothing becomes a `torirs` record):

  | group | entries |
  | --- | --- |
  | category the server states differently | loc 567; obj 1 |
  | npc params the cache states otherwise | 73 `npc param:<name> <record>` |
  | param autodisable | 14 |
  | fields a player sees (`docs/osrs243_client_drift.tsv`) | 100: loc op3 41, name 13, op1 11, blockrange 7, blockwalk 5; npc op1 12, headicon1 6, size/readyanim/walkanim/turnspeed/multinpc7 1 each |

  **Rewriting the list** after fixing content is one command, and it only
  removes: `make -C src client-keys-shrink TORIRSSERVER_CONTENT_DIR=<tree>`
  builds the pure pair with `CACHEPACK_CLIENT_KEYS_WRITE` into a scratch
  folder, and `tools/client_keys_shrink.py` refuses (writing nothing) an
  entry the list does not have and any line that only restates the cache's
  value, naming each. Never edit the list by hand. When it is empty, the
  file and both `client_keys` lines are deleted and the refusal is absolute.

Gates measured on that build: the torirs client against `cache.osrs243`
differs in exactly the 40 world records, enum_3504 and scripts 907, 3645,
3646, 6716 (the 2740 login screen equals 243's own); the osrs243 pure
client is `cache.osrs243` byte for byte (3a72b58a); both servers against
the previous server pack: 207,645 records, 2 differ (enum_3504, enum_5605),
10 deleted; a real client logs in to the torirs pair
(`tools/agent/test_game_verbs.py --pair --client-revconfig`), and with the
osrs243 client revconfig the client refuses that cache before it dials.

What the 209 "tree edit" records and 17 "edited" asset groups turned out
to be (2026-12-11):

| What | Count | Where it goes |
| --- | --- | --- |
| Records only we have: `thistle_*` (3 loc, 3 npc, 2 obj), `varbit_torirs_poh_menagerie_*` (3) | 11 | Authored files named by `pack/torirs` |
| Varcs given `type=string` for the compiler | 197 | Server section; not a client value |
| `enum_5605`: values 0 to 3 point at other components than the cache's | 1 | `pack/torirs`'s own record if deliberate, deleted if drift |
| Interfaces whose `name=` lost trailing spaces in the tree's text | 7 or 8 | Not an edit: the revision folder's file becomes the cache's unpack |
| `gauntlet_recipes`, `gauntlet_overlay` (ops, click masks, names), clientscript 6716 `torirs_settings_get` | 3 | `<kind>/torirs/`, named by `pack/torirs` |
| Synths 10760 to 10765: source files byte-equal, packed group differs | 6 | Find the cause; the revision folder's file packs as the cache |

Resolved since: `enum_5605` was drift and is the cache's record again;
the eight interfaces and six synths pack as the cache (the synths packed
from stale `.memberpack` files beside the sources), so `pure_assets.txt`
went from 23 groups to 9.

**What is live today.** The client the live world serves is the pristine
`cache.osrs243` plus the `torirslive` lane and nothing else: `enum_3504`,
two fps clientscripts, and the login screen's binary, sprites and song
from OpenRS2 2740. None of the tree's own client records or assets has
ever reached a live client. So the `torirs` client is a visible change
when it ships: it adds the thistle records (3 locs, 3 npcs, 2 objs), the
32 halloween npcs and 1 clientscript of ours to the lane's content.

**Gate for the `torirs` client.** It equals the live client plus exactly
the list of moved files, group by group; every group a non-`torirs/`
line packs equals the cache's group (checked on the packed bytes, when
the cache is present).

**The server agrees with the cache (the owner's ruling, 2026-12-11).** A
server section never states a different value from the cache's for a key
the client reads, and never invents what a player would see. Three rules
follow, and the list above exists only until the content meets them:

- **Category must agree.** Where the cache's record states a category, the
  server's is that category; a server file that states another one is
  wrong and the content is fixed (the trigger is bound to the cache's
  category too, or to the record). Measured: 567 locs and 1 obj today
  (`lunar_pirate_cooking_range`: cache 529, server `cooking_oven` 687).
- **The server may add a category where the cache states none**, and that
  value stays in the server half: it is never written to the client cache.
  This is stated in the field register (`fields/<type>.ini`), as a class of
  key a server section may state only for a record whose cache copy has
  none; cachepack refuses any other use. Measured: 3,852 locs and 32 objs
  (`cooksquestrange` has no category in the cache; the server gives it
  `cooking_oven`). The pure client's byte-for-byte equality with the cache
  is the proof that none of them reaches a client.
- **No fabricated options, names, icons, sizes or animations.** Every one
  of the fields a player sees (`docs/osrs243_client_drift.tsv`) takes the
  cache's value: the server's line is deleted, and content that relied on
  an option the cache does not have is rewritten to use what the cache
  does have (the Fountain of Rune has no "Recharge-jewellery" option; the
  jewellery is used on it). None becomes a `torirs` record. The same holds
  for the 73 npc params the cache states otherwise.

**Where the content stands.** The category rule is met: no server section
states a category the cache states (568 fixed, and a new one is refused).
A script that bound to the server's old category now binds to the cache's
own category where every record of it is one kind (66 categories, named
`<kind>_<id>` in the server's index only), and by record name where
Jagex's category mixes kinds (stacked trigger headers on the one existing
body, in doors.rs2, ladders.rs2, mining.rs2, woodcut.rs2 and the maplink
files). The two leaves of a double door say which side they are with a
server-only param, `door_kind`. The list is 18 entries:

| Entries | Server states | Cache states | What it needs |
|---|---|---|---|
| CoX `raids_wall_top_*` blockwalk (5) and blockrange (5) | 0 | blocks | The server's collision for shape 22; fix it in the engine and delete the lines |
| `raids_olmic_head`, `raids_olmic_head2` blockrange (2) | 0 | blocks | A CoX recording; probably drift |
| `nex_icicle_1` op1 | Attack | none (`nex_icicle_2` has it) | A Nex recording: which icicle stands on the cardinals |
| `pmoon_trap_activated` op1 | Check | none | A Perilous Moons recording |
| `max_evergreen`, `misc_dummy_teaktree` op3 | hidden | none | Rebind the woodcutting resume to the real op |
| `tbwt_tamayu_multinpc_house` multinpc7 | `tbwt_tamayu_final` | `tbwt_tamayu` | A recording of the house after the reward |
| `inferno_tzkalzuk_placeholder` turnspeed | 0 | 32 | Deliberate; make it a server-only key |

The 43 hand-set npc combat params are gone (the owner's decision,
2026-12-12: "just match the cache"): the lines were deleted, so the server
reads the cache's own values. On 31 the wiki agreed with the cache and the
tree was out of date or mis-entered (the dragons' stab defence, the
Dagon'hai, Nex, Bork, Xarth, the armed goblin, The Kendal). On 10 the tree
matched the wiki and the cache differs: the Horror from the Deep dagannoths
977 and 978 (the cache states 150 melee and 50 magic defence, the wiki's one
row for ids 976-979 states 0) and the H.A.M. Mage's attack rate (cache 6,
wiki 10). The cache's value stands on all of them. Checked on a booted
server: its npc defs read King Black Dragon stab 40, Nex crush 35,
Dagon'hai magic attack 250, dagannoth 977 stab 150, H.A.M. Mage attack rate
6, Tolna's third form 20.

`torirs` holds the custom settings script, halloween 2026 and thistlewick,
and what the old live lane carried, which the owner confirmed stays: the
fps-cap scripts and enum_3504. The login-screen picture, sprites and song
stay on screen, but torirs no longer carries copies of them: its twelve
files were byte-identical to cache.osrs243's own groups, so it names the
shared files (pack/torirs/PROVENANCE.md).
When the list is empty the file is deleted and the refusal is absolute, as
it already is for OS1.

### The extras world: `torirs_extras`

The owner's ruling, 2026-12-11: "for summoning, qbd, and curses, create
another revconfig called torirs_extras". It is read as **torirs plus
those three**: everything torirs packs and compiles, and Summoning (the
2009scape port), the Queen Black Dragon and the Tormented Demons (the 2012
cache port) and the Ancient Curses (the 558 port). The live world stays
`torirs`; nothing of the three is in osrs243 or torirs.

```
configs/torirs_extras/            .revision; <ns>.names (one per namespace), the
                                  records (*.<type>, directly in the folder), the
                                  world's index packs (0_animations.pack ...
                                  15_musicpatches.pack: `id = name file("torirs_extras/<name>")`),
                                  stat.pack (24 = summoning); PROVENANCE notes in
                                  summoning/, curses/, rs2012_qbd_td/
<kind>/torirs_extras/<name>       its assets (models, sprites, interfaces, maps,
                                  scripts, synth, textures, ...)
server/scripts/torirs_extras/     .revision; summoning/, curses/, rs2012_qbd/,
                                  rs2012_tormented_demons/ (scripts and server
                                  sections), its versions of official scripts
                                  at their own paths, torirs_extras.constant
pack/torirs_extras/               generated: pack, server and client revconfigs,
                                  script.packsources (hand-written)
revconfig/torirs_extras/          client_revconfig_torirs_extras.ini (+ _ui), a twin
                                  of osrs243's (check_client_revconfig_twins.py)
```

- **One name table per namespace.** sscompile and the server load one
  world table per namespace (`configs/<world>/<ns>.names`), so
  `configs/torirs_extras/<ns>.names` restates torirs's names first, at the
  same ids, then its own. They are copies, kept in step by hand; the
  generator refuses a torirs name the extras table does not restate
  (`--world-client configs/torirs --world-client configs/torirs_extras`:
  the last root's tables are the world's, every earlier root's must be
  contained in them).
- **Both world folders' records are the world's.** pack/torirs_extras's
  [sources] configs lists `configs/torirs` and `configs/torirs_extras`;
  cachepack reads every `.revision` configs root holding a type's table as
  that type's world records (`configs/torirs/torirslive.enum` packs as
  enum_3504 in both worlds). A record file must sit directly in the world
  folder; the generator refuses one in a subfolder, which would otherwise
  pack as a server overlay.
- **A cache record the world adds to** (the summoning stat in enums 108,
  255, 680, 681, 1497, 1505, 5917) is excepted from the cache's table and
  stated whole in `configs/torirs_extras/summoning.enum`: the 243 record
  plus its one line. Interfaces the world extends (`stats`, `orbs`,
  `wornitems`) are likewise the 243 file plus the world's children, in
  `interfaces/torirs_extras/`. Clientscript 8950 is
  `scripts/torirs_extras/torirs_stat23_restricted.cs2`, the 243 script plus
  `case 24`.
- **Its versions of official scripts** (`script.packsources` version notes):
  `areas/area_port_sarim/scripts/thurgo.rs2`,
  `general/scripts/misc/cheat_xp.rs2`,
  `interface_skill_guide/scripts/skill_guide.rs2`,
  `minigames/minigame_gauntlet/scripts/gauntlet.rs2`,
  `minigames/minigame_templetrek/scripts/templetrek_session.rs2`,
  `player/{containers,death,login,logout}.rs2`,
  `player/scripts/{gameframe_layout,stat_restore}.rs2`,
  `skill_combat/{combat,combat_stats}.rs2`,
  `skill_combat/scripts/{npc_combat_magic,npc_combat_ranged}.rs2`,
  `skill_combat/scripts/player/{player_hit_npc_prepare,player_ranged,player_special_attack}.rs2`,
  `skill_crafting/scripts/leather/leather.rs2`,
  `skill_prayer/scripts/prayer.rs2`, and torirs's two.
- **A world record states client keys only.** The lanes' record bodies
  carried server-only params (`attackrate`, `death_drop`, ... on five npcs;
  six default-valued params on every loc); a server-only param id does not
  fit a client record, so they moved to server sections
  (`server/scripts/torirs_extras/<feature>/configs/*_server_sections.npc`)
  or, where they only restated the param's default, were deleted. A world
  record with no `param` line says `param=default`.
- **No varbit over a server-only varp.** The server pack writes varbits in
  the cache's form, whose base varp is two bytes. The curses masks are
  client records for that reason: `varp_torirs_prayer_curses_0`/`_1` are
  pinned at 6273/6274 (the first ids past 243's last varp) and transmit,
  and `configs/torirs_extras/curses.varbit` lays the two 20-bit masks over
  them at 20412/20413 for the prayer clientscripts. The server still reads
  and writes the varp whole.
- **The curses book's client UI** is 243's own prayer scripts, stated again
  by name in `scripts/torirs_extras/` with a `prayerbook = 2` arm each, so
  every caller keeps its id: `prayer_allactive_get`/`_set`,
  `prayer_active_count`, `quickprayer_selected_get`/`_set`/`_count`
  (10183-10188), `torirs_prayer_deadeye_icon` (7823, the book's enum:
  `curses_book`), `prayer_updatebutton_463` (463: repaint on the curse
  mask; Protect Item is curse 0) and `runweight_visible` (547: the curses
  glow is Ruinous's). The 239 port edited 463, 547, 6723, 7053-7055 and
  7823; in 243 the four state helpers moved to 10183-10188, which is why
  the port is by name and not by the 239 ids.
- **The QBD materials 243 took the ids of.** The 239 port numbered six rs2012
  materials 211-216, which are 243's own. Overlay textures are one byte, so
  the five the floors use moved into the top of that byte (251-255:
  materials 348, 408, 600, 616, 651), the five unreferenced materials that
  held those ids moved to 467-471, and material 57 is 472. No model names
  any of these ids; `configs/torirs_extras/rs2012.overlay` names 251-255.
- **A split table's records are the world's.** A world table that also
  names server-only records (`varp.names`, `dbrow.names` here) is split by
  the generator, and its pins become `pack/torirs_extras/tables/
  torirs_extras.<type>.client.names`, a folder with no record bodies.
  cachepack counts such a table as a world table (cp_revconfig.c), so the
  bodies in `configs/torirs_extras/*.<type>` reach the client: before, the
  curses varps 6273/6274 and the 207 summoning skill-guide dbrows were
  "listed for client but has no record" and the client's varp table ended
  at 6272, so the curses mask never arrived.
- **A cache table the world adds rows to has the world's own index.** The
  client finds rows through the cache's db table index (index 21), not by
  scanning: the 207 summoning rows reached the client's config group 38 and
  the guide still opened empty, because `skill_guide_subsections` (212) and
  `skill_features` (213) were indexed as 243 has them.
  `tools/gen_dbindex.py` derives a world's index of every table whose rows
  differ from the tree's (the tree's rows plus the `*.dbrow` files of the
  world's configs folders, at the ids its `dbrow.names` pins) into
  `dbindex/torirs_extras/dbindex_<table>.{dbi,compack}`, and the generator
  names that file on the world's line (`212 = dbindex_212
  file("torirs_extras/dbindex_212")`; `WORLD_KIND_DIRS[21] = "dbindex"`).
  The rows are 66,557..66,769, past 16 bits: the client's config store holds
  db index row ids in 32 bits (`CfgStore_DbFindInt`; it held them in 16, and
  a release build read row 66,557 as 1,021, a clue-helper row).
- **Royal dragonhide** is tanned by this world's versions of `tanner.rs2`,
  `sbott.rs2` and `leatherworker.rs2` (listed in `script.packsources` under
  version notes): interface 324 has eight cells, so a player holding
  the hide is asked first, then tans it at the dragonhide price.
- **Constants.** The server reads `.constant` files from `server/scripts/`
  and, on a world's server cache, from every later directory line of
  `pack/<world>/script.packsources` (`server/scripts/torirs/`,
  `server/scripts/torirs_extras/`), the folders sscompile compiled.
- **Commands.** `make -C src pack-revconfig-torirs_extras` (generate),
  `torirsserver-scripts-torirs_extras` (into
  `server/scripts/build_torirs_extras`), `torirsserver-servcache-torirs_extras`;
  `check-pack-revconfigs` and `check-script-pack-inputs` cover it.
- **Not carried over** (parked under `port/torirs_extras_unported/`): the
  review-only summoning cohorts and the models no pack listed. Deleted as
  superseded: summoning clientscript 393 (the 239 `stats_init` unedited;
  the world's stats tab runs its own `summoning_stats_init`, 12008), the
  sidebar enum overlay (tab-14 rows for toplevel components 161:99,
  548:96 and 164:98, which no 243 toplevel has; Summoning lives in the
  Equipment tab, `summoning_sidebar_layout`), and the lane's `orbs` copy
  (`interfaces/torirs_extras/orbs.if` is 243's orbs plus the same summoning
  orb).

#### What the map editor makes, per manifest

The editor makes content for the pack revconfig its client revconfig's
`[pack] revconfig` names (`Editor_AllocWorld`). Two manifests:

| | `manifests/manifest_torirs_mapeditor.ini` (world `torirs`) | `manifests/manifest_osrs243_mapeditor.ini` (labelled revision) |
|---|---|---|
| Copy to new (loc, npc, obj) | `configs/torirs/<name>.<type>`, pinned in `configs/torirs/<type>.names`; server fields in `server/scripts/torirs/edited/<name>/` | refused: "osrs243 matches its cache and takes no new records; make it in the torirs world" |
| New quest | `server/scripts/torirs/quests/quest_<name>/`; its varp an unpinned line of `configs/torirs/varp.names` | `server/scripts/osrs243/quests/quest_<name>/`; an unpinned line of `pack/varp.names` |
| Edit a map square | the first save moves it: `maps/torirs/m<x>_<z>.{jm2,jl2,filepack}` and its member files, the `.jl2` naming the world's locs; the group's line in `pack/torirs/5_maps.pack` gains `file("torirs/m<x>_<z>")` (as the generator writes it, `WORLD_KIND_DIRS`). The tree's `maps/` is never written | refused at save (the Console says so); the file is untouched |
| Edit a record's client section | the world's own: the record is saved where the world states it -- its own `configs/torirs/<name>.<type>`, or the world file that holds it with others (`thistle_pelt` in `configs/torirs/thistle.obj`; `world_cfg_resolve`, editor_host_local.c) -- and a cache record the world has no copy of yet becomes `configs/torirs/<name>.<type>`, read from `configs/all.<type>` until then. The Record panel's "Write to" names that file. An interface: the tree's file, as before | refused at save |
| Place a spawn | `server/scripts/torirs/areas/edited/configs/m<x>_<z>.spawn` | `server/scripts/osrs243/areas/edited/configs/` |
| Its own script, a trigger, a builder subject, an instance's trigger | `server/scripts/torirs/edited/<name>/` | `server/scripts/osrs243/edited/<name>/` |
| Shop builder | `server/scripts/torirs/shop/edited/<key>/` | `server/scripts/osrs243/shop/edited/<key>/` |
| RUN | the world's pair, as the packaged server is built (`maped-world-pair`, src/maped/live-editor.mk): `torirsserver-scripts-torirs`, `pack-revconfig-torirs`, then `torirspack build pack/torirs/pack_revconfig_torirs.ini --exact` into `<live>/cache` (client) and `<live>/pair/server`, and `torirspack stamp-check`. The lane server boots `TORIRSSERVER_SERVER_CACHE=<live>/pair/server` with `TORIRSSERVER_SERVER_REVCONFIG=<content>/pack/torirs/server_revconfig_torirs.ini` (its wire), `--rev` the pack revconfig's `[sources] rev` and js5_server's `--revision` its `[pack] revision` (a launch with either missing is refused, never guessed). Its reload is the whole pair or nothing: a RESTART_NEEDED answer (a `fields`, `category` or `stat` change, a config kind it reads at boot) ends the RUN "applied nothing" with the server's reasons and keeps every change pending, and Restart lane boots the server on that build, which applies it (the pending list clears when the restarted server answers); the play client boots `revconfig/torirs/client_revconfig_torirs[_ui].ini` (the stamp check refuses a client on osrs243's). New world squares are built like any other | the lane's packs and client cache, as before (`cachepack pack --src`) |
| Restart lane | stops and relaunches the servers on the last build, and the play client with them -- also when it had crashed and the stopped server still held its login | the same |

Server-only content is never refused on a labelled revision. Everything the
editor makes for the server goes in the folder of what is being edited
(`Editor_HostServerRoot`, src/editor/editor_host.h): the world's own
`server/scripts/<world>/`, a labelled revision's `server/scripts/<rev>/`,
and with no pack revconfig the tree's revision (meta.ini `rev_name`) --
never the bare `server/scripts/`, which no `script.packsources` lists. So a
world's edits are compiled and spawned by that world and by the worlds that
list its folder (torirs_extras lists torirs's), and by no other: a square
edited on torirs is not spawned by osrs243. A world reads the edited spawns
of exactly the folders its `[sources] spawns` names, as the packer does:
on torirs, osrs243's `areas/edited` (it lists that folder; the editor shows
its rows read-only, suppressions included) and its own (the document it
edits); never a folder it does not list. With no pack revconfig the editor
walks the tree but skips every folder holding a `.revision`, as the
server's text loader does. What was saved before worlds under the bare
`server/scripts/edited/`, `quests/` or `shop/edited/` is still found (the
catalog lists it; the Quest board, the Shop builder's Open and the Triggers
panel look there after the world's folder), but no world compiles it until
it is moved; Save in the Shop builder writes the world's.

### The pure client: how the tree says it (history)

*This was the first form of the split, an overlay over the export; the
`torirs` world above and the whole records (the layout as it is) replaced it.
Kept as the record of how the split was reached.*

Three pieces, each checkable on its own (2026-12-11):

- **`[sources] client = pure`** (written by `tools/pack_revconfig_init.py`
  for a name like `osrs243`; `--tree-client` turns it off, `--pure` turns it
  on for any name). cachepack then encodes a client record from
  `configs/all.<type>` alone (rank 0, merged on its own), only for an id the
  base cache holds, with no field-register projection, and packs index 24
  from the cache's own gameval groups the tree states:
  `pack_pure_split.py` writes each as the unpack writes a raw one
  (`gamevals/<rev>/<name>.bin`, the stored group, and `<name>.memberpack`),
  the pure layout's `24_gamevals.pack` names them, and no base is read for
  them. Which ids Jagex names, and how (`icon_sailing_docks_18x18,60`), is
  the cache's statement, which the tree's names cannot derive. The generator
  refuses a pure layout, and `check-pack-revconfigs` fails, when a stated
  varp, varbit, varc, seq, spotanim or dbrow name is not the tree's name for
  that id with its kind stripped, naming both spellings (sprites and the
  nested dbtable and interface groups are a spelling or a structure the tree
  does not keep, so they are not compared). A tree-client layout still
  writes its gamevals from the tree's names. The server half is built from the full merge
  exactly as before: its record's client section still carries the tree's
  values (a loc's category, an npc's desc), which is how the server keeps
  seeing them. The generator holds every client table and pack file to the
  base cache's inventory: an id, a config group, an asset group or a gameval
  group the base lacks is not listed for the client. Such a record stays in
  the server's tables, pinned where it was (`tables/<type>.tree.compack`, the
  ledgers' client lines, a lane's member index), and `lane_candidates.txt`
  beside the revconfig lists every one, with every asset group left out, for
  the lane that will put them back on a live client.
- **`configs/all.<type>` is the cache's unpack; `configs/treeedits.<type>` is
  the tree's difference.** `tools/pack_pure_split.py --content <tree> --cache
  <cache> --apply` regenerates the first (cachepack unpack in a scratch copy
  of the tree's names and registers) and writes the second: per record the
  lines that restore the tree's value (a scalar, a param entry, `param=default`
  and the tree's params when it dropped one, `key=default` and the tree's
  list for a list, a dbrow column whole), and every record the cache does not
  hold, whole. `treeedits.` files merge at rank 1, directly above the export
  and below `*.generated.*` (2) and authored files (3), so every authored
  overlay still wins over them as it won over all.<type>
  (`cp_merge_rank_for`; the map editor's `cat_merge_rank` agrees). The tool
  packs the server half before and after and puts the tree back unless every
  record group is equal; only the per-type client-id lists may change (a
  record only the tree has is not the client's any more). Re-run after other
  branches edit all.<type>: what they added is folded under the existing
  edits file, which keeps its precedence, so the server's view does not move.
  A block `treeedits.` declares keeps the export's provenance (its
  `origin_rank` is 0), so routing and the client-id lists read it as before.
  **`[sources] edits` names each such file: the tree's own values for the
  cache's records, merged directly above the export.** Under a pack revconfig
  only a named file merges that way, and a walked `treeedits.` file the layout
  does not name is refused; a build with no layout (`cachepack pack --src`,
  today's server pack) knows them by name. They cannot be an ordinary
  overlay: a record only the tree has is a whole export-shaped block (every
  key, `hitpoints=default` included), which collides at equal rank with the
  `*.generated.*` overlays that state its server fields, and merging the
  overlays in rank order instead of walk order changes 16 npc record groups
  of today's server pack (measured).
  A component reference the cache spells with a name the tree renamed
  (`combat_interface:0`, child 6, which the tree calls `style_slot_0`) is
  written the tree's way in the export, so the tree's encoder reads the
  cache's child back. A pure client's record also keeps every `param=` line
  of the export, whatever the register says the tree's value of that param is
  for (`[npc.attackrate] client = drop` is the cache's param 14).
- **Assets by the same rule.** With `--built <a client built from the tree>`,
  an asset group that client holds differently from the cache, and whose tree
  file differs from the cache's unpack, gets the cache's version beside the
  tree's, `<kind>/<rev>/<name>`, listed in
  `pack/<rev>/pure_assets.txt`; `pack_revconfig_init.py --pure-assets <that
  file>` (read only when named) makes the pure layout's pack files name the
  copy, a tree-client layout names the tree's file, and the tree's edit is an
  `asset` lane candidate. A source file that differs but packs the same (a
  decompiled clientscript) is left alone. A redirect stays while the tree's
  file still differs. The pure revconfig's `[pure]` section names both
  `pure_assets.txt` and `lane_candidates.txt`; no packer reads either.
- **The gate**, `tools/pack_client_records_compare.py <built client> <jagex
  cache>`: presence of every index, group and file both ways, and every config
  record decoded by cachepack and compared by id (`unpack --compare`), so
  container compression, opcode order and sector placement are ignored;
  `--assets` adds every other index on decompressed bytes, a sprite as the
  pixels it draws (its encoding is the sprite codec's gate).

**Two committed layouts, two pairs, neither the other's default.** A build
reads a committed pack revconfig and never writes one.

| layout | built by | its client |
| --- | --- | --- |
| `pack/osrs243/` | `make -C src torirsserver-servcache` | cache.osrs243 and nothing else: the tree's own records (`lane_candidates.txt`) and its 17 edited asset groups are not in it, so a world on it shows holes where our content is |
| `pack/torirs/` | `make -C src torirsserver-servcache-torirs`, and what `build_package.py --server-cache` ships | cache.osrs243 plus exactly the world's own records (`configs/torirs`) and files (`<kind>/torirs`, by pack line); built `--exact`, so every other group is cache.osrs243's bytes |

`make -C src pack-revconfig-osrs243` (`--pure --pure-assets
pack/osrs243/pure_assets.txt`), `pack-revconfig-torirs` and
`pack-revconfig-osrs1` regenerate them (then commit), and
`check-pack-revconfigs`, part of `check-content-staleness`, fails when a
committed one is not what the generator writes (`pack_revconfig_init.py
--check`, which writes nothing). Each target's first line says which pair
it builds.

Measured on the osrs243 tree (OSRS-Content 43446ccae, 2026-12-11; the same
on 84c06c28a, after the var rename, with clientscript 6716 a 17th asset
group):

| | before (tree client) | after the split (pure client) |
| --- | --- | --- |
| config records differing from cache.osrs243 | 57,810 (loc 7,611, npc 16,446, obj 33,752, enum 1) | 0 of 206,278 |
| groups / files the cache lacks | 99 sprite groups; 50 files in index 2, 6 in 4, 10,709 in 24 | 0 |
| asset groups differing (decompressed; sprites by pixels) | 10 interfaces, 6 synths (6,217 sprite groups differ only in encoding) | 0 |
| moved by `pack_pure_split.py` | | 209 records to `treeedits.<type>` (11 only the tree has, whole: 3 loc, 3 npc, 2 obj, 3 varbit; 197 varcs' `type`; 1 enum's components), 16 asset groups to `<kind>/osrs243/` |
| `lane_candidates.txt` | | 73 records (42 npc, 8 varbit, 6 mapelement, 5 struct, 3 loc, 3 obj, 2 enum, 2 varc, 1 seq, 1 spotanim), 99 sprite groups, 16 assets |
| compare-server against today's server pack | 207,655 records, 0 differ | 207,655, 0 differ; client ids differ by exactly 3 loc, 41 npc, 3 obj, 3 varbit |
| compare-scripts, compare-spawns | 56,223 scripts; 25,142 npc, 2,286 obj rows; 0 | the same, 0 |

The old-format server pack (`cachepack pack --server-only`) of the split tree
equals the unsplit tree's in every group, and its tree-client build is the
unsplit tree's client, record for record.

## A second revision: OS1

OldSchool revision 1 (the February 2013 launch build, OpenRS2 cache 241,
`cache.osrs1`) is the second revision the tree packs. Its pack revconfig
is `pack/osrs1/pack_revconfig_osrs1.ini`, in its own folder like
`pack/osrs243/`, and it follows the two rules above: its assets are in the
shared folders, and it names everything it packs.

```
<content>/pack/osrs1/                 the revision's own files:
    pack_revconfig_osrs1.ini          generated from the rest of this folder
    world.ini                         hand-written: what the world's server half names
    7_models.pack ...                 OS1's ids, each naming a file in models/ ...
    2_configs.pack                    OS1's config groups and their tables (generated)
    2_configs.server.pack             the same, plus the server's tables it names
    script.packsources                   every script source the OS1 world compiles
    meta.ini                          the cache's unpack header
    5_maps.xteas.json                 the map keys
    <n>_<x>.groups                    the cache's group lists (the unpack)
    8_sprites.encoding                how each sprite was stored
    12_clientscripts.long.vars        the clientscripts' long variables
    assets.manifest                   what the unpack wrote, for its edit check
<content>/models/osrs1/ ...           the assets OS1's cache has (first seen there)
<content>/configs/osrs1/              OS1's records, name tables and .order files
<content>/server/scripts/osrs1/tutorial/       Tutorial Island for the OS1 client
<content>/server/scripts/osrs1/<new account>/  the new-account flow for the OS1 client
```

All of it is committed, the unpack's output included: a fresh checkout
builds the OS1 pair with no unpack step.

**A pack line** in a revision's pack file reads
`548=toplevel file("osrs1/interface_548")`: the id Jagex gave the group,
the symbol scripts use, and the file under the pack's kind folder (named
on the file's first line, `// files: interfaces/`). Where the unpack has
no name for a group of a named index (OS1's sprites, songs, scripts), the
line also carries the cache's own name hash before `file()`:
`hashname("scape main")` when the text that hashes to it is known, else
`hashcode(N)` (`3rd/rscache/src/rscache_packline.h`), so the reference
table keeps Jagex's name hashes.

**The revision's names are in its own folders.** The revconfig states
`[sources] names = revision`: every reader (cachepack, torirspack,
sscompile, torirsserver) takes the pack files, member indexes, records and
`meta.ini` from `pack/osrs1/` and `configs/osrs1/` instead of the tree's
`pack/` and `configs/`. There is no build layout and no link farm: the
builds read the content tree as it is. The server cache records the
revision (its `names` group's `rev osrs1` line), and the server reads
its names from the same folders when it boots from that cache. The inputs
manifest fingerprints only `pack/osrs1/` and the revconfig's configs roots
(a `walk` line), so an edit to the 243 tree does not make the OS1 pair
stale.

**Folders a revision owns** (`<kind>/osrs1/`, `configs/osrs1/`,
`pack/osrs1/`, `server/scripts/osrs1/`) each hold a `.revision` file. No
walk of the tree (cachepack's record roots, sscompile, the server pack's
fingerprint, spawns) enters such a folder, so the osrs243 build is the
same with OS1's folders there or not. Only a pack file's line brings one of
their files in.

**Names.** OS1 has no gameval index, so its unpack names records by id
(`npc_0`, `interface_548`). `tools/content_assets.py` gives an OS1 record
the 243 name where it is plainly the same thing: a var, inv, obj, npc or
loc with the same id and the same identity (`name=`, size, base var and
bits), an npc, obj or loc whose display name is unique on both sides, an
interface whose components mostly match in type and size (its matching
components take the 243 component names too). A renamed symbol is
renamed in every OS1 text that spells it (records, interfaces,
clientscripts). The unpack prints the counts per type.

**What the OS1 world reads, all of it named in `pack/osrs1/`:**

- `script.packsources`: every script the world compiles, one path per line
  from the content root. A `.rs2` line is a script, a `.constant` line
  constants they read. `sscompile --sources <file> --content-root <tree>
  --pack pack/osrs1 --pack configs/osrs1` compiles exactly that set
  against the revision's names (no walk of `server/scripts`). A revision's folder (`server/scripts/osrs1/<feature>/`) holds
  only its own scripts; a line may name another revision's file as it is
  (OS1 names 243's `chat.constant`, `tutorial.constant` and
  `lootdrop.constant`, whose `^lootdrop_duration` the engine reads).
- `world.ini`: `[sources]` (the field registers, the engine ids file, the
  compiled scripts, and `configs`), `[names]` (server-only name tables:
  OS1's `stat`) and `[spawns]` (a directory of `.spawn` files).
- `engine_ids.ini`: which OS1 record each of the engine's built-in names
  means (`inv = inv_93`, `chatbox:chatmodal = toplevel:chatmodal`), and
  `feature:<feature> = -` for each engine feature the world does not have
  (`gameframe`: the frame is mounted by content; `dialogues`: 243's dialogue
  interfaces; `categories`, `bank`, `worldmap`, ...). Any other engine name
  that does not resolve fails `torirsserver --check-world`, which the make
  target runs last, with the feature that wants it named.
- `names.ini`: the interfaces and components no naming rule can see (OS1's
  frame 548 is `toplevel`, its slots `side0`..`side13`, its tab stones
  `stone0`..`stone13`).

**The server section of OS1's records.** A record is one record with two
sections (next section): the client section is what the cache says, the
server section is what only the server reads. OS1's client sections are
`configs/osrs1/`, the unpack. World.ini's `configs` directory (and the
revconfig's second `[sources] configs` root) holds the server section of
those same records: `varp_tutorial`'s `scope=perm`, the island fishing
spot `npc_952`'s `moverestrict=nomove` and `wanderrange=0`. It may state
server keys only. Under `names = revision` cachepack refuses a line there
that the client reads (a key in the type's client key table, a
`client = native` field, a param entry), naming the file, the record and
the key, because it would make the client cache differ from cache.osrs1.

**The client's revision differences are revconfig features.** Where the
OS1 client behaves differently from later ones, the client revconfig says
so and the code reads the feature, not the revision number: `[features]
inv_component_mirror` (1 only in `revconfig/osrs1`; every client
revconfig states it, and the client refuses one that does not).

**What the OS1 world is, for now:** Tutorial Island and the new-account
flow, ported from the tree's current scripts to OS1's interfaces, records
and names: the frame and its side panels from `[login,_]`, the design
panel (OS1's IDK_SAVEDESIGN reaches `[proc,idk_savedesign]`), dialogues on
OS1's chatbox interfaces (241-244, 64-67, 210-214, 228-234, 519), and the
whole island, from the RuneScape Guide to the Magic Instructor's
teleport to Lumbridge (3222,3218; `varp_tutorial` 1000), under
`server/scripts/osrs1/tutorial/`, listed in `pack/osrs1/script.packsources`.
A new account of either body type goes through it in the real OS1 client,
and a logout at the mine brings the account back to the same step,
inventory and tile (the save holds all three by name).

**What the 243 tutorial uses that OS1 does not have** (each is handled
as written, not left as a gap):

- No poll booth in the bank: the bank step goes straight to the door.
- No Account Guide: OS1 has the Financial Advisor (npc 947) in that room,
  and his talk is the step.
- No Ironman tutor and no Home Teleport: the Magic Instructor asks
  "Do you want to go to the mainland?" and teleports the player himself.
- No run orb: Toggle Run is the settings panel's IF1 button
  (`[if_button,settings_side:com_0]`).
- No flashing side stones: a stone is mounted when its step comes.
- No experience screen, and no smithing menu: the bar on the anvil makes
  the dagger straight away.
- No wearpos on objs and no equipment-stat params: the scripts state each
  tutorial item's slot (`gameframe.constant`) and write the equipment
  screen's (465) bonus lines from a table in `tut_combat.rs2`.
- No npc anim or attack-rate params on the server side: the rat and
  chicken scripts play the attack, block and death anims themselves, and
  the rat fight is paced with `p_delay` and `p_opnpc`.
- No hitsplat configs: the lane's `hitsplat.pack` supplies them.
- The engine's bank is 243's (`feature:bank = -` in `engine_ids.ini`).
  The OS1 bank is content: interfaces 12 and 15, inv 95, and
  `[inv_button1,...]` for deposit and withdraw.
- The engine frame is not mounted (`feature:gameframe = -`). The OS1
  frame's modal slots are aliased to the engine's
  (`toplevel_osrs_stretch:mainmodal = toplevel:mainmodal`), so the
  engine's CLOSE_MODAL closes the bank and the equipment screen.
- No quest-icon objbox on the minimap, and an objbox with two objs shows
  one.
- Game messages ("Welcome to Old School RuneScape.", "I can't reach
  that!") are shown in a click-to-continue box over the instruction box.
  This is what the 2013 client does.
- The friends and ignore panels stay on "Connecting to friendserver" and
  "Loading ignore list". The osrs1 wire sends FRIENDLIST_LOADED (empty;
  the client reads it as status 1, "connecting"). It has no
  UPDATE_FRIENDLIST and no UPDATE_IGNORELIST row: RSProt has no osrs1
  codec for them (`wire/osrs1/osrs1_prots.h`), so the server drops them
  ("osrs1 has no UPDATE_FRIENDLIST"). Status 2, "loaded", never arrives.
- Ranging the rat: the timber wall (loc 1602) south of the pen blocks the
  line of sight, as it does in 243. The shot is taken from the pen's east
  side by the gate.

Where OS1 lacks what the tree's implementation uses, the port does what
2013 did or the nearest thing OS1's client can show, and says so in the
script: no tab flashing; the instruction box (372) in the chatbox's sticky
slot and the progress overlay (371) in the floater slot; no experience
screen; a door is taken away for two ticks while the player is stepped
through (no swinging leaf); the first net cast always lands a shrimp;
an objbox with two objs shows one; the guide is OS1's RuneScape Guide.

**Committed, never written by a build.** `pack/osrs1/`, `configs/osrs1/`
and `<kind>/osrs1/` are committed: the unpack's files
(`tools/content_assets.py`, whose `assets.manifest` refuses a hand edit)
and the generator's revconfig and config packs (`make -C src
pack-revconfig-osrs1`; `make -C src check-pack-revconfigs` fails when they
are not what the generator writes). The only build output in the tree is
the compiled scripts, `server/scripts/osrs1/build/` (git-ignored): the
content tree is `git status` clean after `make -C src
torirsserver-servcache-world`.

### Commands

```sh
# regenerate the unpack (committed; prints "osrs1 unchanged" on the committed
# state; a file edited since the last run is refused without --force)
python3 tools/content_assets.py --rev osrs1 --cache cache.osrs1 --content <content>
# the first-seen check for 243, into a scratch copy of the tree (the osrs1
# folders may be hard links): every pack/osrs243 asset line and binary file
# comes back as committed; only the tree's authored text differs
python3 tools/content_assets.py --rev osrs243 --cache cache.osrs243 --content <copy> \
    --names <copy>/pack/osrs243 --earlier-cache osrs1=cache.osrs1
# the revconfig (committed; regenerating changes nothing unless its inputs
# did; make -C src check-pack-revconfigs fails when the committed pack/osrs1
# is not what the generator writes)
make -C src pack-revconfig-osrs1
# the listed scripts compiled from the tree, the pair built (torirspack
# build --exact: no base cache) and stamp-checked, then torirsserver
# --check-world (no unpack step):
make -C src torirsserver-servcache-world WORLD=osrs1 TORIRSSERVER_CONTENT_DIR=<content>
#   -> build/servcache/osrs1/{client,server}
# the client output against cache.osrs1, byte for byte (needs the compiled
# scripts above, which the revconfig's server section names):
3rd/rscache/tools/cachepack/cachepack exact --cache cache.osrs1 \
    --revconfig <content>/pack/osrs1/pack_revconfig_osrs1.ini --tmp <scratch>
# a world on the OS1 wire
TORIRSSERVER_REV=osrs1 TORIRSSERVER_CACHE=build/servcache/osrs1/client \
TORIRSSERVER_SERVER_CACHE=build/servcache/osrs1/server TORIRSSERVER_CONTENT=<content> \
    src/<objdir>/torirsserver --rev osrs1
```

Nothing in the world build reads cache.osrs1: `torirspack build --exact`
packs the client from the tree alone, and it equals cache.osrs1 group for
group, reference tables included. The cache is read by the unpack (to
regenerate) and by `cachepack exact` (to check).

### Gates

- **The client output is cache.osrs1, exactly.** `cachepack exact --cache
  cache.osrs1 --revconfig <content>/pack/osrs1/pack_revconfig_osrs1.ini`:
  every group and reference table byte for byte, and the master index.
  The world target's own client (`torirspack build --exact`) is held to
  the same: every group of every index, 255 included, is cache.osrs1's.
- **Unpacking OS1 changes nothing 243 reads.** The osrs243 pair is byte
  for byte the same whichever folder a shared asset is in.
- **The world boots clean and plays.** No unresolved engine id, a new
  account goes through Tutorial Island in the real OS1 client (driven with
  `tools/agent/torirs_agent.py` and `manifests/manifest_osrs1.ini`), and
  `make -C src test-os1-torirsserver` passes (it boots from the pair the
  world target wrote and says so when that pair is missing).

### Packaging

`tools/deploy/build_package.py --world osrs1 --server-cache` runs `make
torirsserver-servcache-world WORLD=osrs1`, stages its pair as
`cache.osrs1` and `cache.osrs1.server` (stamp-checked again in the stage),
and copies the tree files the world reads (`pack/osrs1`, `configs/osrs1`,
`content.ini`, the field registers, world.ini's roots, spawns and names
files, the `script.packsources` files and the interface compacks the pack
lines name) into `content/osrs-content`, the same tree shape the server
reads in a checkout.

**A package is built from clean.** The deployed server cache is a function
of the two commits, code and content, and of nothing a checkout has built
before. Incremental state is a developer convenience: sscompile's
`<out>/ssc.state` keeps each script's id from one build to the next, and
torirspack's `--state` keeps an unpinned name's. A tree that compiled an
older content therefore numbers a newer one differently from a fresh
checkout: the same commits gave torirs server CRC 6de327e6 in one checkout
and fb697988 in another on 2026-12-11, one operand in 1,125 scripts. So
`build_package.py` (unless `--skip-scripts`) removes every compiled pack
the package uses (`server/scripts/build`, the layout's
`server/scripts/build_<layout>`, a revision world's `[sources] scripts`)
and the pair's state (`build/servcache/<world>.state`,
`build/servcache/<world>/pack.state`) before it compiles, and refuses a
pack whose `pack.manifest` is not `generation 1` afterwards. The scripts
are then numbered in sorted source order, as every fresh checkout numbers
them. A developer build after a package compiles everything once and is
incremental again from there.

## Server records: one record, two sections

The server cache's index 2 holds one group per config type (the group id
the client cache uses) and one file per record, file id = record id. A
server record is the client record followed by a server section:

```
<client opcodes ...> 0            ; the record's client-format bytes
<u32 opcode, payload ...> u32 0   ; server fields; every id in it is 32-bit
<u32 client_length>               ; where the first section ends
```

- **The length trailer** lets a reader split a record without the type's
  client decoder: the client section is bytes `[0, L)`, the server section
  is `[L, size - 4)`. A payload may hold a 0 byte, so the terminators alone
  cannot say where the client section ends. Every record has it,
  `[default]` included, so the smallest record is the four bytes of the
  trailer alone.
- **The client section** is the record's client-format encoding byte for
  byte, its own terminating 0 included. A server-only enum or dbrow has one
  too: its values are a client-format body, it is just in no client cache.
- **A record with no client-format body** (a type with no encoder, a server
  band on a lane overlay, `[default]`) has no client section at all:
  `client_length` is 0. That is not the one-byte body `0`, which is a
  record whose client fields are all defaults. The server builds an npc or
  obj definition from a body and not from a bodiless record, so the two
  must stay apart (106 lane records on the osrs243 tree have server fields
  and no body).
- **The server section** is present only when the record states a server
  field that differs from the type's `[default]`; a record with none has no
  section, as today's pack writes no band for it. Fields are written in ascending opcode order, each at most once;
  the opcodes are the register's (`fields/<type>.ini`). All integers are
  big-endian, and every integer field is 32 bits whatever the register's
  width says:

  | Register wire | Payload |
  |---|---|
  | u1, u2, u4 | s32 |
  | string | the bytes, then 0 |
  | list | u32 tuple count, then each element in `type =` order: a string is bytes then 0, anything else s32 |

- **`[default]`** is file `0x00FFFFFF` of its type's group, for every type
  with server fields.
- Server fields on a Jagex record are written as today, in a `[name]` block
  in a server file; the encoder already knows which fields are server-side,
  so they go to the server section with no routing list.

The server-only data that is not a record lives in a server-only index
(32 on osrs243, `32_server.pack`), found by group name:

| Group | Holds |
|---|---|
| `stamp` | the build's stamp |
| `client_ids` | one file per config type: the ids of its records whose name a client pack lists. The client's array bounds come from this. It is a list, not a marker in the record, because a server-only record still has a client-format body |
| `fields` | one file per config type with server fields: its register, the bytes of `fields/<type>.ini` as the build read them. A reader decodes server sections with this, not with a file from the content tree, so it cannot read records with a different register than they were built with |
| `scripts` | the script pack's header (script count and compiler version), `script.dbg` when the pack has one, and the scripts index's number |
| `category`, `stat` | server-only name tables: one file per name, file id = its id |
| `names` | whose names this cache was built with (below) |
| `inputs` | every file the build read, so a boot can tell a stale cache (below) |

**`names`**, one text file (group 3; it was `lanes` until 2026-12-12):

```
torirs-server-cache-names 1
rev <rev>            ; only for `[sources] names = revision` (osrs1)
```

With no `rev` line the world's names are the tree's (`pack/<rev>/` and the
world's own `configs/<world>/<ns>.names`); with one they are that revision's
folders. A reload refuses a cache whose `rev` differs from the running one's:
another revision's names are a restart. It is its own group, not lines in
`stamp`, because the stamp is the library's format and must match the
client's `pack.stamp` byte for byte.

**`inputs`**, file 0, text:

```
torirs-server-cache-inputs 3
spawns <dir>... | -
blobs <dir> | -
root <..[/..]>                    ; optional: the tree the content root sits in
walk <dir>...                     ; optional: walked in place of the tree's inputs
input <size> <hash> <path>        ; sorted by path, one per file
```

It lists every file the build read: the record sources, registers, ledgers
and name tables of the content tree and of the world's own folders, every
`.spawn` file, every script blob with `scripts.info` and `scripts.pack`,
and the pack revconfig with everything it reached. A path is relative to
the content root, or absolute outside it. File 1, when the cache packs
scripts, is sscompile's own manifest as the build read it.

At boot the server checks every listed file (missing: `removed`; different
bytes: `edited`; the mtime only lets it skip hashing a file whose size and
mtime are unchanged) and walks the same directories again for files no
line names (`new`). It behaves as today's pack does when stale: it names
the files, warns and runs; `TORIRSSERVER_STALE=refuse` makes it refuse. A
cache with no manifest always refuses. The base cache named by `--base` is
not in the manifest.

This removes the server pack's separate band archives and its special
groups: `type + 64`, 192 (defaults), 193 (client ids) and 128 + n (name
tables). On the osrs243 tree the server cache, with scripts and spawns, is
39 MB against today's 101 MB server pack plus a 28 MB `script.dat`; today's
pack spends a 520-byte sector on each of 122,000 small archives.

A client field cannot hold a server-only id. The encoder refuses a client
record that references one; that reference belongs in the server section.

## 32-bit ids on the server

Server-only ids are in the band, `0x01000000 + n` (`RSCACHE_SERVER_ONLY_BAND`
in `rscache_nameids.h`, `SERVER_ONLY_BAND` in `tools/name_ids.py`). Until
cachepack's name tables stored a namespace by population they sat just past
each namespace's pinned high-water mark instead: a dense table with one id at
`0x01000000` cost about 800 MB, and the server pack build ran out of memory on
a 15 GB machine.

The server treats every content id as 32 bits:

- **Script operands.** A variable operand was a 16-bit id with the
  secondary-player flag at bit 16. The compiler now writes a 30-bit id with
  the flag at bit 30 and stamps the pack with compiler version **128**. The
  reader accepts 128 and 27 (LostCity's, and this tree's until now) and
  decodes each pack's operands by its version, so an old pack and LostCity's
  corpus still run.
- **Tables indexed by id.** Each stays dense through one mapping per
  namespace (`torirs_server_idslot.h`),
  `slot = id < 0x01000000 ? id : client_top + (id - 0x01000000)`.
  `client_top` is one past the namespace's highest client-range id; for
  varps it is never below the client's own varp count. Per-player varp
  storage is sparse and holds the full 32-bit id.
  - Every table the server loads from its pack by id is on it: varp (and
    everything keyed by a varp), varbit, varn, vars, param, obj, npc, loc
    (the info bitmaps and the scene's config table), healthbar, seq, idk.
  - The shop index and the compiler's varbit-width table keep two ranges
    (client ids by id, server-only ids by offset), because their ids do not
    arrive in order, or no server header may be included.
  - enum, struct, dbrow, dbtable and the per-record params are sparse or
    searched and needed nothing. spotanim, hitsplat, varc, overlay,
    underlay and mapelement are not loaded by the server at all.
  - A server-only id costs its offset past `0x01000000`, not one slot, so
    the packer issues them densely from the base.
- **A server-only varp cannot be transmitted.** One declared with `transmit`
  is refused at boot. 49 varps of ours said `transmit=yes` and had never
  reached a client: no client cache pins them, so they sat past the client's
  varp array and the encoder dropped every send. The migration's `tables`
  step sets `transmit=no` on each (a record states every key), which changes
  nothing a player sees. Any that was meant to reach
  a client needs a client record at a pinned id, which is new work:
  `varp_torirs_cox_mutta_style`, `varp_torirs_cox_mutta_style_lock`,
  `varp_torirs_desertrescue_map_mechanisms`,
  `varp_torirs_dttd_tear_count`, `varp_torirs_dwarfrock_puzzle_dx1`,
  `varp_torirs_dwarfrock_puzzle_dx2`, `varp_torirs_dwarfrock_puzzle_dx3`,
  `varp_torirs_dwarfrock_puzzle_dy1`, `varp_torirs_dwarfrock_puzzle_dy2`,
  `varp_torirs_dwarfrock_puzzle_dy3`,
  `varp_torirs_dwarfrock_puzzle_hidden1`,
  `varp_torirs_dwarfrock_puzzle_hidden2`,
  `varp_torirs_dwarfrock_puzzle_hidden3`,
  `varp_torirs_dwarfrock_puzzle_rot1`,
  `varp_torirs_dwarfrock_puzzle_rot2`,
  `varp_torirs_dwarfrock_puzzle_rot3`,
  `varp_torirs_dwarfrock_puzzle_select`, `varp_torirs_eadgar_bits`,
  `varp_torirs_eadgar_chickens`, `varp_torirs_eadgar_grain`,
  `varp_torirs_fightcave_wave`, `varp_torirs_legends_bits`,
  `varp_torirs_mm2_primary`, `varp_torirs_prayer_curses_0`,
  `varp_torirs_prayer_curses_1`, `varp_torirs_rag_submit`,
  `varp_torirs_ramble_trips_done`, `varp_torirs_rfd_amikvarze`,
  `varp_torirs_rfd_dwarf`, `varp_torirs_rfd_evildave`,
  `varp_torirs_rfd_finale`, `varp_torirs_rfd_lumbridgeguide`,
  `varp_torirs_rfd_monkey`, `varp_torirs_rfd_ogre`,
  `varp_torirs_rfd_pirate`, `varp_torirs_rovingelves_quest`,
  `varp_torirs_slice_ham_archer_dead`, `varp_torirs_slice_ham_mage_dead`,
  `varp_torirs_slice_sigmund_defeated`,
  `varp_torirs_summoning_familiar_active`,
  `varp_torirs_summoning_familiar_special`,
  `varp_torirs_templetrek_trips_done`, `varp_torirs_twocats`,
  `varp_torirs_twocats_lamp_kind`, `varp_torirs_twocats_lamp_pick`,
  `varp_torirs_twocats_locator_found`, `varp_torirs_venom`,
  `varp_torirs_zq_map_mechanisms`, `varp_torirs_zulrah_kills`.
- **Packed values.**
  - `table:column` is `(table << 12) | (column << 4) | tuple` in Jagex's
    form, and the server has always read 16 bits of table from it. A
    client-visible dbtable keeps that form bit for bit. A server-only
    dbtable's columns compile to a **server handle**: bit 31 set, the
    table's server-only index in bits 12 to 30, column and tuple where Jagex
    keeps them. The handle is a fixed function of the table id, so it is the
    same in every build and needs no table from the compiler.
  - `(npc type << 16) | slot` in the follower varp and
    `(interface << 16) | child` component ids are client formats and stay.
- **The wire.** A server-only id is never sent. Every packet encoder that
  writes a config record's id (varp, npc, obj, loc, inv, seq, spotanim)
  passes it to `ToriRSServer_WireClientId`, which asks that namespace where
  its server-only ids start (what the name tables' loader numbered from; a
  server booted from a server cache takes the cache's client-id bound); a
  server-only id there is counted, logged and asserted. A varp past the
  client's varp array is dropped before it (every server-only varp is past
  it). The world selftest fails if the count is not 0, and
  `test-torirsserver-wide-ids` covers it.
- **The client cache.** No client record is at a server-only id, and no
  client body carries a server-only param: cachepack leaves the param lines
  of our unpinned params out of every client record (the server's copy
  keeps them: server bodies are read and written in the forms of the
  revision widened by `param`, whose 249 key is 4 bytes,
  `RSCACHE_PARAM_KEY_U32`; nothing in the data says which). `torirspack client-ids <client cache> <content>`
  (run by `torirsserver-servcache`) decodes every client obj, npc, loc,
  struct and inv body and fails on a server-only record id or param key.
  Asset ids (models, sounds, interfaces, clientscripts) are not config
  records and are not checked.

Limits that follow from the above:

| What | Limit | Why |
|---|---|---|
| variable id in a script operand | 2^30 - 1 | the flag is at bit 30 |
| server-only varps | 4,096 | `TORIRSSERVER_VARP_SERVER_ONLY_MAX` (the tree has 1,950); raise it when needed |
| varn, vars | the npc's and the world's slot counts | checked at boot |
| varbits with quest progress | 65,536 slots | the quest-progress table |
| client-visible dbtables, on the server | 65,536 | the server reads 16 bits of table |
| server-only dbtables | 524,288, 128 columns each | the handle's 19 and 7 bits |
| interfaces | 65,536 | the component id packs the interface in 16 bits |
| npc type in the follower varp | 65,536 | client format |
| any id in a packet | that field's client width | until the type is wide (below) |

## Wide ids on the client

A feature flag lets the client read 32-bit ids where the revision's format
has a narrower field, so a client-visible type can outgrow 16 bits:

```ini
; pack revconfig                         ; client revconfig
[ids]                                    [features]
wide = loc npc                           wide_ids = loc npc
```

- It is per type (`all` for every type). Off, which is the default on every
  Jagex revision, a revision's formats are byte-for-byte Jagex's.
- On, three things change together for that type: cachepack writes the
  client records' id fields as 32-bit, the server's wire sends them as
  32-bit, and the client's decoders and packet readers read them as 32-bit.
  The codecs already carry per-revision width flags of this kind (Jagex
  made model ids 32-bit in rev 237, `REV237_INT_MODEL_IDS`); this adds ours
  beside them.
- The pack revconfig is the source. cachepack records the wide set in the
  stamp, the server takes it from the pack revconfig it serves, and the
  client refuses a cache whose stamp disagrees with its own flag.
- Every type whose ids the client carries gets a wide form: loc, npc, obj,
  seq, spotanim, inv, varp, varbit, enum, struct, param, model and the rest
  the audit finds. Where Jagex later ships the same widening for a type,
  that revision's own flag replaces ours.
- The one packed value that stays is `table:column` in clientscripts
  compiled by Jagex: its 20 bits allow 1,048,576 client-visible dbtables,
  and Jagex uses a few hundred.
- Until a type is wide, the build's "type is full" error is the guard.

### What is built (phase 9)

Wide forms exist for **loc, npc, obj, seq, varp and varbit**, on osrs243 (the
latest revision; ours sit beside its layout), and four-byte **param** keys for
the server's bodies. `[ids] wide` naming any other type is refused by the
packer (`spotanim has no wide form yet`), and `all` means exactly loc npc obj
seq varp varbit: the packer lifts only their client limit, and the stamp
records `all` as that list (`wide=loc npc obj seq varp varbit`), so a client
built with more wide forms cannot read the same word as a different set.

**The sets.** A set is a revision, and it has one name, the same everywhere:
`osrs243_<set>`, its types joined with `_` in RSCACHE_WIDE_* bit order (loc 1,
npc 2, obj 4, seq 8, varp 16, varbit 32; param 128, last, so a
server-only set reads as the client set plus `_param`). **Model has no bit:**
every osrs243 model field is already 32 bits (the cache forms since 237,
IF_SETMODEL_V2, NPC_INFO's customisation), so a model bit would change no byte.
The one narrow model field is OBJ_CUSTOMISE's (and OBJ_CUSTOMISE_SPECIFIC's),
refused past 65,535 (`ID_`); it is not sent by this server. That string is the RSProt table file
(`3rd/rsprot/spec/tables/osrs243_<set>.ini`), the cache revision
(`RSCache_ProfileByName`), the client's protocol revision
(`GameProtoRev_ByName`, `src/net/rev/osrs243_<set>/`), the server's wire
(`ToriRSServer_WireByName`) and what the stamp's `wide=` set maps to. Another
order or a repeated name is refused wherever a set is read (RSProt's
`parse_rev`, `RSCache_WideParse`, the packer), so two files can never name the
same set. The sets that exist:

| set | who takes it | what is four bytes |
| --- | --- | --- |
| `osrs243_loc_npc_obj_seq_varp_varbit` | a client (`[ids] wide = loc npc obj seq varp varbit` or `all`) | loc ids (multiloc 97/98; OPLOC*/LOC_ADD_CHANGE id), npc ids (multinpc 106/118; NPC_INFO transformation, OPNPC*, IF_SETNPCHEAD, appearance transmog), obj ids (cert/bought/placeholder links, count variants; OBJ_ADD/DEL/COUNT, inventories, IF_SETOBJECT, the obj fields of every inbound op, appearance worn objs), seq ids (loc 24/106, npc 13-17/114-117, obj 161, spotanim 2; LOC_ANIM, IF_SETANIM, the info streams' SEQUENCE and BAS, the appearance's seven anims), varp and varbit ids (the multiloc's and multinpc's varbit and varp, the conditional ops loc 101/102, npc 252/253, obj 201/202, a varbit's basevar; VARP_SMALL, VARP_LARGE, VARP_LONG) |
| `osrs243_param` | the server's bodies on an osrs243 world | opcode 249's param key in obj/npc/loc/struct/inv |
| `osrs243_loc_npc_obj_seq_varp_varbit_param` | the server's bodies on an `osrs243_loc_npc_obj_seq_varp_varbit` world | both of the above |

The wire carries exactly the client sets' layouts; `param` has no wire (its
keys never leave the server). A pack revconfig whose `[ids] wide` set has no
client revision is refused at build: `[ids] wide = loc: no revision speaks
this set; it needs 3rd/rsprot/spec/tables/osrs243_loc.ini (and its forms and
server wire)`. rscache marks which of its derived tables a client can take
(`RSCACHE_REV_OSRS243_DERIVED_CLIENT`, `RSCache_RevDerivedClient`), and
`test-wide-ids-wire` holds that to the wires and codecs that exist. The six
partial sets (loc, npc, obj alone and in pairs) were deleted: nothing used
them, and each was a codec, a wire and an executor to keep.

- **The codecs.** A wide form is a separate form (rscache's rule: forms never
  see a flag): `loc_osrs_wide_v3`, `npc_osrs_wide_v3`, `obj_osrs_wide_v3`,
  `spotanim_osrs_wide_v1` and `varbit_osrs_wide_v1`, each its osrs243 form
  with the set's id fields four bytes (v3: the set gained varp and varbit;
  v2 was the set before them, deleted with its spelling). A varp or varbit
  id's width is the form's too: `RSCache_VarIdGet` / `Put` / `Fits` take
  `enum RSCache_VarIdWidth` (`U16`, `I32`), as param keys take
  `enum RSCache_ParamKey`; a record holds -1 for "none" at either width (the
  narrow layouts spell it 65535, and still write exactly that). Their flag
  words are `RSCACHE_CONFIG_{LOC,NPC,OBJ}_DECODE_WIDE_*_IDS`, beside
  `REV237_INT_MODEL_IDS`. A profile takes a set with
  `RSCache_ProfileWiden(&profile, RSCACHE_WIDE_*)`, which points it at the
  set's static table (`src/revisions/tables/osrs243_wide.c`), osrs243 with
  those slots swapped (false for a set with no table); the identity is unchanged, nothing is allocated, and
  every caller that decodes through the profile follows.
- **Param keys (`param`, RSCACHE_WIDE_PARAM = 128).** Opcode 249's key is
  three bytes in every Jagex layout. Its width is a property of the form the
  caller decodes with, never a bit in the data: `RSCache_BufferGparams` /
  `Pparams` / `ParamsBound` take `enum RSCache_ParamKey` (`U24`, `U32`), and
  each form's 249 row names one (`<type>_params_get` / `_u32_get`). The forms
  with four-byte keys are `{obj,npc,loc}_osrs_param_v1` (osrs243's forms) and
  `*_osrs_wide_param_v1` (the wide forms), each its base's rows with 249
  replaced (`RSCACHE_OP_ROWS_REPLACE`, so nothing is copied). Tables exist for
  `osrs243_param` (128) and `osrs243_loc_npc_obj_seq_param` (143): the server's
  bodies take the client set's tables widened by `param` for every record
  (server-only params, ids from 0x01000000), and a client takes one only by
  naming `param`; `all` does not include it. A narrow form refuses a record
  whose key is past 24 bits (Encode 0); `Pparams` with `U24` aborts on one.
  Struct and inv have forms too (`struct_osrs_v1` / `struct_osrs_param_v1`,
  `inv_osrs_v1` / `inv_osrs_param_v1`, the revision's `misc.struct_config` /
  `misc.inv` slots) and profile entry points
  (`RSCache_Dat2Config{Struct,Inv}{Decode,DecodeOp,Encode,EncodeBound}Profile`);
  their entry points without a profile keep three-byte keys. Varbits have the
  same shape: `varbit_osrs_v1` / `varbit_osrs_wide_v1`, the `misc.varbit`
  slot (every table states it, dat1's too: the same stream) and
  `RSCache_Dat2ConfigVarbit{Decode,DecodeOp,Encode,EncodeBound}Profile`, which
  cachepack packs and unpacks varbits with. Mapelement still
  decodes with three-byte keys only.
- **The packer.** `cachepack`'s revconfig build (`cp_rev_open`) reads
  `[ids] wide` and encodes the client output with the widened profile; the
  base cache stays read in its own layout. A base record that survives into a
  wide type's group and holds a widened field (a multiloc, a multinpc, an obj
  link or count variant) is decoded narrow and written again wide; every other
  record keeps its bytes. `torirspack build` therefore writes both caches wide.
- **The stamp.** It names the pack revconfig the build came from (`name =
  pack_revconfig_osrs243`, the file's stem; required: a stamp without it is an
  older build's, refused with a sentence that says rebuild), and its tag is
  `wide=<types>` (RSCACHE_WIDE order), in the server cache's `stamp` group and
  the client cache's `pack.stamp`. The server prints the name at boot.
- **A wide set is a revision.** As in rscache, where a byte layout is a form
  and a revision table names the forms, the wire's wide layouts are a
  revision of their own and no codec reads a flag. RSProt has a derived
  revision `osrs243_<set>` per client set (its RsprotRev minor is the set's
  bits): `spec/tables/osrs243_<set>.ini` says
  `[table] base = osrs243`, so it inherits every prot, with a fixed size
  recomputed from the layout it gets; a packet spec gives the derived
  revisions their own `[layout]` only where an id field widens to `U4_1234`
  (rows `revs = osrs243_loc_npc_obj_seq_varp_varbit`), and every other packet
  keeps osrs243's layout; a stream (`spec/streams/npc_info.ini`) inherits
  osrs243's sections and overrides one constant
  (`[osrs243_loc_npc_obj_seq_varp_varbit:v6:constants] transformation.value`). A hand-written
  packet's range ends at `RSPROT_OSRS_DERIVED_ID(243)`, so it covers them.
  Off is osrs243 itself: no osrs243 byte changed.
- **The server** takes the set from its server cache's stamp at boot
  (`ToriRSServer_ServCacheWide`, `ToriRSServer_SetWideIds`), widens
  `ToriRSServer_CacheProfile` / `PackProfile`, and serves the derived wire
  `osrs243_<set>` in place of osrs243 (`ToriRSServer_BootWire`,
  `ToriRSServer_WireForWideIds`; `wire/osrs243/osrs243_<set>_wire.c` are the
  osrs243 shim over the derived prot table and rsprot revision, plus the
  appearance encoding). It logs `wide ids: loc npc obj` and refuses a stamp it
  cannot read and a wire with no derived revision (anything but osrs243). A
  reload whose rebuilt cache has another set is refused: restart.
- **Canonical inbound bodies.** The world handlers read one canonical body per
  packet (`wire/core/wire_in.h`, one writer each); its content ids (loc, npc,
  obj) are four bytes at every revision. Each revision's translate writes the
  id it decoded, so a wide revision needs no body of its own, and the bots,
  scripted runs and selftests build their bodies with the same writers.
- **PLAYER_INFO appearance** is a hand-written block: its encoding is a
  property of the wire (`ToriRSServerWire.appearance`, the client's
  `appearance=` in `src/net/rev/revisions.ini`). `v6_wide_obj`,
  `v6_wide_npc` and `v6_wide_npc_obj` are v5 with a worn obj written as the
  marker `0xFFFE` then `p4 obj`, and a transmog npc as `p4`.
- **The client** reads `[features] wide_ids` from its client revconfig
  (`loc npc obj`, `all`, `none`; unstated is none) and, before any profile is
  built, checks it against the cache (`app_wide_ids_settle`,
  `src/cache/cache_wide_ids.h`). **How the client learns the stamp:** it reads
  `pack.stamp` from the directory of the cache it opens (the manifest's
  `cache_dir`) -- the file torirspack writes and the server checks the client
  cache by. No file is a narrow cache (Jagex's, or one JS5 filled: JS5 does not
  serve pack.stamp). A flag that disagrees with the stamp, a wide flag on a
  cache with no pack.stamp or no directory, a stamp it cannot read, and a
  revision with no wide forms each refuse the boot with one sentence naming
  both sets; so does a stamp whose name is not the stem of the client
  revconfig's `[pack] revconfig`. Then the set picks the revisions: the
  cache revision `osrs243_<set>` (rscache's derived table, by name) and the
  protocol revision of the same name (`GameProtoRev_ByName`; its executor
  `src/net/rev/osrs243_<set>/` is generated like osrs243's, from the derived
  codecs). The game thread's profile and the decode workers' are made from
  that table (`app_provider_set_cache_profile`,
  `Platform_IO_InitCacheRevision`). The web io_server and the browser build
  do not yet.
- **The agreement, one for a cache on disk and a cache JS5 filled.** A cache
  JS5 filled has no pack.stamp, so the boot check above can only hold it to
  narrow. The login carries the rest (point 4 of "Agreement between client
  and server", below). A client that read a wide cache as narrow speaks
  osrs243 to an osrs243_<set> world and is turned away there. pack.stamp is
  not served over JS5.

Tests: `make -C 3rd/rscache BUILD=<dir> <dir>/test_wide_ids` (codecs and
profile), `make -C src test-wide-ids-wire` (every osrs243 wire against the
client's codec for the same revision, outbound and inbound: narrow rows byte
for byte osrs243's, wide rows two bytes longer per id and carrying 70,001 and
0x00FFFFFE), `make -C src test-torirsserver-wide-ids` (the appearance block
in each encoding), `make -C src test-wide-ids-stamp` (the stamp
torirspack writes against the client's check), and
`make -C src cache-wide-compare NARROW=<dir> WIDE=<dir> IDS="70000 70001"`,
which compares a narrow and a wide `torirspack` build of one tree.

On the osrs243 tree (osrs-content b73ffb883c) with `wide = loc npc obj` and
two records of each type pinned at 70000 and 70001, each naming the other in a
widened field: the narrow revconfig refuses the pins; the wide one builds
(2 min 15 s); against the narrow build of the tree without them, 121,762
groups are identical and only the loc, npc and obj config groups and three
gameval name groups changed; 4,884 loc, 2,622 npc and 25,746 obj base records
were written again wide and every record decodes to the same record; loc
70000 reads `multiloc 70001`, npc 70000 `multinpc 70001`, obj 70000
`certlink 70001 countobj1 70001`. A server booted from the pair loads every
record and serves the osrs243 wire. With the flag off the client cache is
byte for byte the base commit's (25 files).

**The client against the test world** (osrs-content 84c06c28, the same pins
at 70000/70001, `wide = loc npc obj`): the standalone server serves
`osrs243_loc_npc_obj_seq` from the wide pair (`TORIRSSERVER_REV=osrs243`,
`TORIRSSERVER_SERVER_CACHE`), and the real client (`src/torirs`, SDL dummy
video, driven through the agent API) boots on the wide client cache with
`wide_ids=loc npc obj` in its client revconfig. Written without spaces: the
revconfig reader takes the key as it stands, so `wide_ids = ...` is not the
key and the client refuses the wide cache as a narrow one, which is the stamp
check doing its job. Logged in:
`::spawn wide_test_npc` puts npc 70000 in the world, and the client lists it
as type 70001, "Tool Leprechaun" -- its own record 70000 decoded wide, its
multinpc resolved to 70001, that record's name; `::give wide_test_obj` puts
obj 70000 in the backpack, which the client draws and right-clicks as
"Cannon base" with that record's ops; Drop sends it back as a four-byte
IF_BUTTONX obj, the server matches it against the slot, and the OBJ_ADD it
answers is drawn under the player. Two server limits came out of it: an npc
type above 65,534 was refused by `npc_spawn` (TRANSFORMATION's two-byte
"none"), now the wire's `npc_type_max`, four bytes' worth on the derived npc
revisions.

### The audit: ids narrower than 32 bits

Every place a client-visible id is held in fewer than 32 bits, on osrs243.
**done**: wide when the type is; **not narrow**: already 32 bits (or
unbounded); **not yet**: still the revision's width. In the cache a narrow
field that a wide id would overflow is refused: the record does not encode and
the build fails, naming it. **On the wire**, a narrow layout's content id
is stated `ID_<prim> = field` (`RSPROT_ID`, or `RSPROT_XFORM_ID` for an
`id + 1` field): the same bytes, and on encode an id the primitive cannot hold
aborts, in every build, naming the field (`rsprot_xid`); -1, the "none"
sentinel, fits. That covers every packet in the "done" wire rows below, at
osrs243's own layouts, and the client no longer masks an obj to 16 bits before
the codec (`out_obj`, src/net/net_out.c). A "not yet" row still keeps the low
bytes (rsprot's plain writers), and so do two narrow writers that are not
packet layouts: NPC_INFO TRANSFORMATION's stream constant, and the
appearance block's tagged slot word, which draws an obj it cannot tag as an
empty slot (`Appearance_WirePack`).

**"None" is -1 in a canonical body.** A narrow layout's "no item" is its
field's all-ones (0xffff in two bytes); an inbound obj field is stated
`IDN_<prim>` (`RSPROT_ID_OR_NONE`), which writes -1 as all-ones and reads
all-ones as -1, so every revision's "no item" arrives as the one -1 and a wide
revision's obj 65535 is an obj. The hand-written forms (osrs1, osrs230, the
classic 239 decoders) map their own 0xffff the same way, and NPC_INFO's
TRANSFORMATION reads "none" as all-ones at the width the revision's constant
read (`id_or_none_width`).

Cache records (rscache forms; `get` / `put` parts in `src/forms/<area>/`):

| Record | Field | References | Width | Status |
|---|---|---|---|---|
| map `l` files | placement id (delta) | loc | extended smart | not narrow |
| loc 97/98 (77/92 decode) | multiloc ids, default | loc | u24 (u16) | **done** |
| loc 97/98 (77/92 decode) | multiloc varbit, varp | varbit, varp | u16 | **done** (test_wide_ids `loc`) |
| loc 24, 106 | anim, random anims | seq | u16 | **done** (test_wide_ids `seq`) |
| loc 60/82/107 | map function | mapelement | u16 | not yet |
| loc 61 | category | category | u16 | not yet |
| loc 68 | map scene | sprite index | u16 | not yet |
| loc 78, 79 | sounds | synth | u16 | not yet |
| loc 41 | retexture | texture | u16 | not yet |
| loc 160 | campaigns | campaign | u16 | not yet |
| loc 101/102 (npc 252/253, obj 201/202) | conditional ops | varp, varbit | u16 | **done** (test_wide_ids `var`) |
| loc/npc/obj/inv/struct 249 | param keys | param | u24 | not yet |
| npc 106/118 | multinpc ids, default | npc | u16 | **done** |
| npc 106/118 | multinpc varbit, varp | varbit, varp | u16 | **done** (test_wide_ids `npc`) |
| npc 13-17, 114-117 | stand, walk, turn, run, crawl | seq | u16 | **done** (test_wide_ids `seq`) |
| npc 18, 127 | category, bas | category, bas | u16 | not yet |
| npc 134 | movement sounds | synth | u16 | not yet |
| npc 41, 102 | retexture; head icons | texture; sprite | u16; smart | not yet |
| obj 97/98, 139/140, 148/149 | cert, bought, placeholder links and templates | obj | u16 | **done** |
| obj 100-109 | count variants | obj | u16 | **done** |
| obj 161 | seq list | seq | u16 | **done** (test_wide_ids `seq`) |
| obj 94, 41 | category; retexture | category, texture | u16 | not yet |
| seq 6/7 | left, right hand | obj | u16 | not yet |
| seq 14 | frame sounds | synth | u16 | not yet |
| spotanim 2 | anim | seq | u16 | **done** (spotanim_osrs_wide_v1; test_wide_ids `seq`) |
| varbit 1 | base varp | varp | u16 | **done** (varbit_osrs_wide_v1; test_wide_ids `var`) |
| worldentity (group 72) 25 | anim | seq | u16 | not yet (seq is in the set, but the worldentity record has no form slot and so no wide twin; no tree worldentity names a seq past 65,534) |
| hitsplat 1, 3-6, 17/18 | sprites, font; varbit, varp, variants | sprite, varbit, varp, hitsplat | u16 | not yet (varbit, varp too: hitsplat is not a set type, so its form has no wide twin; the server does not load hitsplats, and no tree hitsplat names a varp past 65,534) |
| healthbar 7/8 | sprites | sprite | u16 | not yet |
| mapelement 9/19/20 | varbit, category, varp | varbit, category, varp | u16 | not yet (varbit, varp too: mapelement has no form slot yet, it decodes through its own reader; the server does not load it) |
| idk 41, texture, frame | retexture; sprite; framemap | texture, sprite, framemap | u16 | not yet |
| component (IF3) | layer; model seq; font | component, seq, font | u16 | not yet |
| component (IF1) | layer, link; cs1 operands; seqs; font | component; varp, obj, inv; seq; font | u16 | not yet |
| models (loc, npc, obj, idk, spotanim, component) | model ids | model | i32 since 237 | not narrow |
| enum, struct, param, dbrow values | typed values | any | i32 | not narrow |
| clientscript | operands, switch keys | any | i32 | not narrow |

The wire (osrs243; server writer, then client reader, as the shared rsprot
codec unless named):

| Packet | Field | Type | Width | Status |
|---|---|---|---|---|
| LOC_ADD_CHANGE_V2 | id | loc | u16 | **done** |
| OBJ_ADD, OBJ_DEL, OBJ_COUNT, OBJ_ENABLED_OPS | id | obj | u16 | **done** |
| UPDATE_INV_FULL, UPDATE_INV_PARTIAL | slot obj (id + 1) | obj | u16 | **done** |
| NPC_INFO add record | type | npc | 12/14/17/24 bits | not narrow (holds every client id below 0x01000000) |
| NPC_INFO TRANSFORMATION | type | npc | u16 | **done** |
| OBJ_CUSTOMISE, OBJ_CUSTOMISE_SPECIFIC | obj id | obj | u16 | **done** (U4 in the set; ID_ at osrs243; not sent by this server; test-wide-ids-wire) |
| OBJ_CUSTOMISE, OBJ_CUSTOMISE_SPECIFIC | model | model | u16 | narrow, refused (ID_): every other model field is 32 bits, so `model` has no set bit; these two packets are not sent |
| LOC_ADD_CHANGE_V3, OBJ_UNCUSTOMISE, other *_SPECIFIC | id | loc, obj | u16/u24 | not yet (not sent) |
| IF_SETOBJECT | obj | obj | u16, fixed size | **done** |
| IF_SETNPCHEAD | npc | npc | u16, fixed size | **done** |
| PLAYER_INFO appearance | worn obj (obj + 0x800); transmog npc | obj, npc | u16 | **done** |
| PLAYER_INFO appearance, NPC_INFO BAS | stand/walk/... | seq | u16 | **done** (appearance: APPEARANCE_ENC_V6_WIDE, test-torirsserver-wide-ids; BAS: the stream constant, id_or_none_width) |
| LOC_ANIM, IF_SETANIM, PLAYER/NPC_INFO SEQUENCE | seq | seq | u16 | **done** (test-wide-ids-wire) |
| MAP_PROJANIM, MAP_ANIM, SCRIPTEDPROJ, *_SPOTANIM | spotanim | spotanim | u16 | not yet |
| UPDATE_INV_*, UPDATE_INV_STOPTRANSMIT | inventory | inv | u16 | not yet |
| VARP_SMALL, VARP_LARGE, VARP_LONG | varp | varp | u16 | **done** (U4 in the set; ID_ at osrs243; test-wide-ids-wire) |
| IF_OPENTOP, IF_OPENSUB; every COM field | interface | interface | u16 | not yet |
| SYNTH_SOUND, SOUND_AREA, MIDI_*, AMBIENTSOUND | sound | synth, midi | u16 | not yet |
| IF_SETMODEL_V2, IF_SETPLAYERMODEL_OBJ, RUNCLIENTSCRIPT | model, obj, script, args | -- | u32 | not narrow |
| IF_SCRIPT_TRIGGER | obj | obj | u16 | **done** (the canonical body p4) |
| UPDATE_STOCKMARKET_SLOT_V2 | obj | obj | u16 in a fixed 34-byte frame | not yet: an obj past 65,535 aborts (RSPROT_ID) |
| OPLOC1..5_V3, OPLOC6, OPLOCT, OPLOCT_V2 | loc | loc | u24 (V3); u16 | **done** (V3 already u24; the canonical body p4) |
| OPOBJ1..6, OPOBJT, OPNPCT, OPLOCT, OPPLAYERT, IF_BUTTONX/SUBOP/D/T, RESUME_P_OBJDIALOG | obj | obj | u16, fixed size | **done** |
| OPNPC6 | npc type | npc | u16, fixed size | **done** |

Totals, by table row: **done 27** (cache 12: loc multiloc ids, its varbit
and varp, loc anims, the conditional ops, npc multinpc ids, its varbit and
varp, npc anims, obj links, obj count variants, obj 161, spotanim 2, varbit
basevar; wire 15); **not narrow or narrow-refused 7** (cache 4, wire 3);
**not yet 26** (cache 20, among them the param keys' client side, hitsplat's
and mapelement's varbit and varp and worldentity 25's seq; wire 6, among them
UPDATE_STOCKMARKET_SLOT_V2).

## Names, not ids, on disk

Nothing on disk may hold an id the build assigned.

| Where | Today | After |
|---|---|---|
| save `[varps]` | `6402 = 1` | `varp_torirs_bankpin_code = 1` |
| save inventories | `<slot> = <obj_id> <count>` | `<slot> = <obj_name> <count>` |
| save item vars | `<slot> <key_obj_id> = <value>` | `<slot> <key_obj_name> = <value>` |
| save `[poh_rooms]`, `[poh_decorations]` | dbrow ids | dbrow names |
| lane map text (`.jl2`) | `0 2 12: 64459 4 3` | `0 2 12: qbd_cave_wall 4 3` |
| other content files that place or reference our records | ids | names (found by audit) |

- **A var's name is its kind and its name, with no id.** Every varp is
  `varp_<name>` and every varbit is `varbit_<name>`: today's
  `varp1672_<name>` and `varb20415_<name>` lose the number. A var that is
  not Jagex's has `torirs` after the kind: `varp_torirs_<name>`,
  `varbit_torirs_<name>`. So a name says what it is and whose it is, and
  holds no number that an upgrade could make wrong.
  - On the osrs243 tree dropping the id collides nowhere: the 6,273 Jagex
    varp names and 19,933 varbit names stay distinct, and none of our
    1,950 varps shares a spelling with one once it has `torirs`.
  - A var Jagex has not named keeps its placeholder, which holds the id as
    its name: `varp6271_varp_6271` becomes `varp_varp_6271` (2,990 varps
    and 5,989 varbits).
- **A save always writes the full spelling**, the name exactly as its name
  table has it (`varp_torirs_bankpin_code`, never `bankpin_code`), and a load
  matches only that. A name spelled any other way is a name the content
  does not have: it is looked up in the rename table and otherwise kept, as
  below. There is no matching "with or without the prefix".
- Loading a save accepts the old numeric form and resolves it through the
  tables the server booted with, so every existing save loads. The next
  write is by name. A number the tables do not have is a record the content
  lacks, and is kept like an unknown name.
  - **Our own numbers need a record of what they meant.** Jagex's numbers
    are still the cache's, but ours were handed out by the ledgers rule 3
    deleted (`pack/<ns>.alloc`) and now sit in the server-only band, so a
    save's `7501 = 1` named nothing after the migration (a returning
    player lost their Theatre of Blood completions). `port/save_old_ids.compack`
    is that record: one `<kind> <old id>=<name>` line per id of ours, for the
    four kinds a save holds by number (varp, inv, obj, dbrow; enum, struct,
    param and dbtable are never a save's key), written once by
    `tools/save_old_ids.py` from the last ledgers (OSRS-Content 34d45c9646,
    root and lanes; 1,950 varps, 86 invs, 562 objs, 9,048 dbrows, none of
    them a cache id). It is a MIGRATION RECORD, not a name table: only the
    numeric-save path reads it (`ToriRSServer_SaveId`, which
    `--migrate-saves` and the login-time conversion share), never the packer
    or the compiler, and it is never extended -- a record made after names
    has no number on disk to translate. A number that neither the cache nor
    this record names is still kept.
  - **A world names its own records.** A server cache built for a world
    (its stamp's pack revconfig, `pack_revconfig_torirs`) makes the boot
    read that world's own tables, `configs/<world>/<ns>.names`, with the
    tree's; a table the world's pack was built from and the content lacks
    refuses the boot. Without them `thistle_pelt` had no name on the torirs
    world: the save wrote `49002`, the next load held the line, and
    `::give` could not find it. `torirsserver --check-world --name
    <kind>:<name>` checks a name both ways.
  - **A save loads what it would write.** A `[varps]` line is set only if
    the content saves that varp (`scope=perm`); any other is held under its
    name in `[kept.varps]`. A checkpoint (its file has `[clock]`) sets all.
  - **Checked against the live world (2026-12-12).** Fourteen saves written
    by the live server (code 02f2dc5d, content 62cbe279c8: raid loadouts,
    the Yama kit, Theatre of Blood progress, two houses with rooms, and a
    quest save holding Thistlewick items and progress) were run through the
    torirs package, by `--migrate-saves` and by a login. All fourteen load
    with every value equal under its name. One line is held:
    `[inv] 49000` (`herb_tar`), a record removed as fabricated that no
    script hands out.
- **Existing saves are migrated once, at the world's first start.**
  `torirsserver --migrate-saves <saves dir>` rewrites each save through the
  real loader and writer: it writes the save beside the original, reloads
  that and compares the two players field for field, and only then renames
  it over the original, whose bytes are kept under
  `saves/pre-names-migration/`. A save that reads partially or whose round
  trip differs is left byte for byte as it was, which the loader still
  reads, and is listed. `saves/save-format.txt` marks the directory done, so
  every later start stops there. The package's `torirsd.ini` runs it as a
  `[before.migrate_saves]` step, before any server, so no login or save
  write happens beside it, and a failure never keeps the world down.
  `torirsctl migrate-saves [--dry-run] [--force]` runs it by hand. An
  older package cannot read name-form saves, so a rollback restores the
  kept originals or the deploy's saves backup.
- **A name the content does not have is kept, not dropped.** The loader
  holds the line and every save writes it back under `[kept.<section>]`,
  after the regular sections, which hold only what is live. A record that is
  renamed or temporarily missing costs the player nothing. The load prints
  one line saying how many lines it held and why.
- **A held line is placed by the first load that can name it**, after the
  whole file is read, so the regular sections win their slots whatever the
  order in the file:
  - An item goes to the slot it names if that is free, else to the first
    free slot, never over what a slot holds now. A stackable joins its
    existing stack. In the bank it takes its own placeholder's slot.
  - An item var is held with the item it belongs to and written as
    `<value> <owner_obj>`, so it follows that item to wherever it lands.
  - A varp gives way when the same save states a regular value for it.
  - A house (its rooms and decorations) is held and restored whole, and only
    into a house with no rooms. Held houses are numbered:
    `[kept.poh_rooms]`, `[kept.poh_rooms.1]`, and so on.
  - A line that still cannot be placed (no free slot, no such container, a
    stack that would overflow) stays held.
- **A `[kept.<section>]` for a section this server does not read** is held
  and written back unchanged.
- **Renames.** A rename table, lines of `<type> <old>=<new>`, is consulted
  before a name is called unknown; a rename can itself be renamed. It is
  `<content>/port/renames.compack`: not under `pack/`, because sscompile
  reads every `pack/*.compack` as a symbol table and the pack's freshness
  check covers `pack/`. A pack revconfig may name another
  (`renames = <file>`). The cache-upgrade tool appends a line whenever a
  Jagex record keeps its id and changes its name between revisions.
- Appearance kits (idk) and stat indexes are Jagex-fixed and stay numeric.

## Agreement between client and server

Both caches are written by one run of the server's packer (`torirspack`)
from one pack revconfig. The run stamps both with:

- the hash of the pack revconfig and of every pack file and name table it
  reaches,
- the CRC of the client cache's master index, built by one rscache function
  from the client cache's reference tables (255/255 is not on disk),
- the wide-id set.

The server cache holds the stamp in a server-only index; the client cache
gets it beside its files (`pack.stamp`).

1. The server refuses to boot when the client cache its JS5 serves does not
   match its own stamp. *Built.* It reads the stamp from its cache's `stamp`
   group and requires two things of the client cache: its `pack.stamp` has
   the same layout hash, master-index CRC and tag, and the master index
   rscache builds from its reference tables really has that CRC. There is
   no switch that skips the check.
2. A JS5 client reads the master index it is served, as now, and fetches
   every group whose CRC differs.
3. The client sends its real reference-table CRCs in the login block (today
   it sends 2004-era checksums and zeros). The server compares them with
   its client cache and answers a mismatch with the "game updated" login
   response, not a session. A client running from a local cache with no JS5
   shows that message and must be given a new package. *Built, off unless
   the server revconfig's `[login] check_crcs = 1`.* The native client reads
   the CRCs at every login from the master index rscache builds over its
   dat2 cache's reference tables (`PlatformX_IO_ArchiveCrcs`), so a JS5
   client states what it has synced by then. The browser's IO executor
   gathers them when the cache is named (`PlatformWeb_IO_ArchiveCrcs`): the
   served 255/255 lists the tables, and each states the CRC of the
   reference-table container the executor reads for it, from IndexedDB or
   the wire; a live reload re-reads its table. The block keeps 239's slot
   order at every revision (`login_osrs_block.h`): a client that states no
   CRCs (a dat1 cache, a browser whose gather has not finished, the tests)
   writes exactly the bytes it wrote before, and a check-on server answers
   it "game updated".
   The browser keeps the reference tables it stored under the manifest's
   cache `dir`, which a deploy does not change, and nothing compares a
   stored table with the served master outside a live reload. So after a
   deploy that changes the client cache, a browser that played before
   holds old tables: with the check on it is told "game updated", and a
   reload does not cure it (`?cache_reset=1` does). Without the check it
   runs on the old tables, as it did before the check existed.
   The server revconfig sits in `pack/<rev>/` but is no input of any
   cache: torirspack's input manifest and the server's freshness check
   leave `server_revconfig_*.ini` out (`TorirsPackInputs_IsCacheInput`,
   `src/torirsserver/torirs_pack_inputs.c`; rscache's walk knows no server
   file), so editing its rules does not make the server cache stale.
   The server holds the block to the master index its JS5 store serves,
   which the boot has already held to the server cache's stamp (point 1).
   The check needs a wire whose block carries the CRCs in the decrypted
   body: osrs239 and later. osrs230 and the `osrs1` login
   (`step_login_os1`, nine dat1 archive checksums in a 2013 block) are
   not checked; a server revconfig asking for the check on those wires
   refuses to boot.

4. The client and the world agree on the revision and the pack, at every
   login, whatever filled the client's cache. *Built.* The stamp names its
   pack revconfig (`name`, the file's stem); the client refuses at boot a
   `pack.stamp` whose name is not its `[pack] revconfig`'s, and a stamp with
   no name is from an older torirspack and is refused with "rebuild". A
   cache JS5 filled has no `pack.stamp` to check, so the login carries the
   check instead of JS5 serving the stamp (which would put a server-side
   file into the client's cache protocol):
   - Only a login whose subVersion is ours (`TORIRS_CONTROL_LOGIN_SUBVERSION`
     or `_FRESH`) carries it: right after the username, two `pjstr`, the
     revision its client speaks (`osrs243`, or `osrs243_<set>` when it read
     its cache wide) and the pack revconfig its cache was built from
     (`login_osrs_block.h`, "THE TORIRS AGREEMENT").
   - Both are always stated. The revision is always compared. The pack is
     compared by every world that has a stamp. A world booted from no
     server cache (the server pack beside a Jagex cache, which is how the
     live world still boots) has no stamp, states the name `none`
     (`OSRS_LOGIN_PACK_NONE`) and compares the revision alone: the client
     states what its revconfig names, and comparing that with `none`
     refused every client of such a world (found by
     `test-agent-game-verbs`, 2026-12-11). That case ends when the server
     pack does. A client whose own cache came from no pack states `none`
     and is refused by a stamped world. Each name is under 64 bytes; the writer asserts
     it, and a reader that finds a name empty, over-long or unterminated
     refuses the login (socket bytes are a runtime state, not a contract).
   - A login without our subVersion carries no names and is byte for byte
     a stock client's (`make -C src test-login-osrs-golden` holds it to
     cf1cb42b's block). A plain `osrs243` world judges it as before; a world
     on a derived revision refuses it, since a stock client cannot read the
     wide forms.
   - A refusal is answered 6, the reply the CRC mismatch uses, so every
     client already shows "game updated". The server logs one line naming
     both sides (`client said osrs243_loc_npc_obj_seq/pack_a, stamp says
     osrs243/pack_b`); our client logs `client said <rev>/<pack>` from what
     it sent, which is what its revconfig says
     (`ToriRSServer_LoginAgreementHolds`, `login_osrs.c`).
   Tests: `make -C src test-torirsserver-revconfig` (the function on every
   side, and an osrs243 world letting in a matching marked client and a
   stock one while refusing either name mismatched).

rscache owns the pack revconfig parser, the build state, the layout hash and
the master-index function. The stamp's content beyond those two numbers (the
wide-id set) and both checks are the server's and the client's, in code they
share under `src/`.

## Replacing a cache

`torirspack build` (and `client`, `server`) may write into directories that
already hold caches, including the pair a running server boots from and
reloads (`src/torirsserver/torirs_pack_lock.{h,c}`, `torirspack_main.c`).

- **Staging.** Each output is written into a sibling,
  `<parent>/.<name>.pack-tmp.<pid>`, made fresh, whose own `.pack.lock` the
  build holds exclusive from the moment it makes it. Nothing is written at
  the target while the build runs, so a reader never sees half a cache and
  a failed build leaves every target as it was (the staging directories are
  removed).
- **The swap**, only when the whole build succeeded, for all outputs of the
  run together: flush every file of every staging directory; take each
  TARGET's `.pack.lock` exclusive, server cache first, then client cache
  (the order readers take them); exchange each staging directory with its
  target, one atomic `renameat2(RENAME_EXCHANGE)` on Linux,
  `renamex_np(RENAME_SWAP)` on macOS (where neither works: target renamed
  aside, staging renamed in, back again if that fails); release the locks;
  delete the old caches, which now sit at the staging names. If any
  exchange fails, the ones already done are exchanged back while the locks
  are still held. The locks are held for the renames only, milliseconds.
- **The lock lives inside the directory it guards**, so replacing the
  directory replaces the lock file. Every take, shared or exclusive, checks
  after it is granted that the file it locked is still the one at
  `<dir>/.pack.lock` (same device and inode) and starts again if not. A
  reader that waited out a swap ends up holding the new cache's lock.
- **Readers.** A boot holds the server cache's lock shared, then the client
  cache's, for its whole read, so it reads one build's pair. Files it keeps
  open afterwards (the running cache, the world's client cache handle, the
  JS5 store) stay readable after the swap deletes the old directories: POSIX
  keeps an unlinked open file alive. Nothing re-opens a path later except
  under the locks (the reload, below).
- **Interrupted builds.** A staging directory's name carries the builder's
  pid; the next build of the same target removes every staging sibling
  whose lock it can take at once and whose pid is gone, and says so. A
  build killed before the swap leaves the targets untouched; one killed
  between the two exchanges leaves a pair from two builds, which every boot
  and reload refuses by its stamp check until the next build replaces both;
  with the two-rename fallback, a kill between the two renames of one
  target leaves no directory at the target (the old one is beside it).
- **Windows** cannot rename a directory while any file in it is open (the
  locks are open files, and a running server keeps the client cache open).
  There the staging directory is the target itself, written in place under
  its exclusive lock, and a target that already holds a cache is refused
  as before. Replacing a cache under a running server is POSIX only.

## A build that follows another

A RUN builds the same world over and over with one file changed. `torirspack
build --exact` can take the previous build's pair as an input and write a
complete new pair, byte for byte the pair a build from nothing would write
(`make -C src test-torirspack-incremental` builds an .rs2 edit, a `.spawn`
row, a map square and a record edit both ways and compares the folders):

    torirspack build pack/<world>/pack_revconfig_<world>.ini --exact \
        --client-out <new>/client --server-out <new>/server --state <new>/pack.state \
        --previous-client <old>/client --previous-server <old>/server \
        --previous-state <old>/pack.state

`<new>` is a fresh folder (a RUN's next generation); `<old>` is the previous
generation. **A published pair is never modified**: a following build only
reads `<old>`, hard-links unchanged files out of it, and aborts if it ever
opens a file under `<old>/client` or `<old>/server` to write
(cp_track_check_write); so `<old>` stays the pair a running server may still
be booted from, and a link is the bytes this build would have written. When
`<new>/pack.state` is not there yet the ids are carried over from
`<old>/pack.state`. Without the `--previous-*` flags the build is the build
from nothing it always was, except that it leaves beside its state what the
next one reads: `<state>.memo` (what the exact finish compressed),
`<state>.reads` (what it read) and `<state>.gathered` (the server's gathered
records). What is reused, each only where its inputs are provably the same:

- **The whole client output**, hard-linked (`link`, `CreateHardLinkA`; a copy
  across volumes), when every read that made it is the same: the session, every
  index and every group. An .rs2 or `.spawn` edit changes nothing the client
  reads. On Windows (NTFS, 2026-12-13): a link can be made to a file another
  process holds open, and deleting the OLD generation's name succeeds even
  while a server holds the NEW name open without FILE_SHARE_DELETE (the same
  delete of an unlinked held file fails, error 32); the new name keeps its
  bytes. So a linked generation never pins the one before it.
- **The exact finish** (`cp_exact.c`): re-stating a group is a pure function
  of its payload, compression, version trailer and key. A group whose four
  match the memo (two 64-bit hashes of the payload) takes the previous
  container, checked against the CRC the memo recorded.
- **The asset groups** (`cachepack/cp_prevbuild.h`): every file the packer
  opens, stats or lists is noted (link-time wrappers of fopen, stat and
  opendir, `torirspack_track.c`; on a linker with no `--wrap`, macOS, the
  same through `cp_track_hook.h`, force-included), with its size and mtime (a
  directory: its names). A group is taken whole from `<old>` when the
  session's reads (layout, names, statements, the ids in effect), every
  earlier index's reads, its own index's other reads and the reads under its
  own path (`<asset dir>/<file>.*`) are all the same: the size-and-mtime
  trust sscompile already gives its sources.
- **The server's gathered records** (`torirspack_server.c`): when the session
  and everything the gathering read are the same, its bodies, bands and
  defaults are read back from `<old>/pack.state.gathered`.
- **The configs index** (`rv_reuse_configs`), whole, when nothing it read and
  nothing before it moved (a map square's edit): every group's container from
  `<old>/client` with the file ids that build recorded, and the table version's
  passes (a unit of their own). Its records still go into the exact build's
  stand-in cache, committed before the entries are synced, as a fresh pack
  puts them: the scripts compile against what it holds. The client-keys check
  passed on the same reads. A reuse that cannot read a container back falls
  to packing before it has changed anything; one that fails after fails the
  build.
- **The input manifest** (`torirs_pack_inputs.h`): an input `<old>/server`'s
  inputs.stat vouches for (same size and mtime) and its manifest lists takes
  the manifest's hash unread, the boot check's own rule. On Windows the walks
  take each file's size and write time from the directory listing
  (FindFirstFileEx, large fetch), not a stat per file; the time is converted
  as msvcrt's stat converts it (through local time at today's offset and back
  at the file date's, an hour off for a summer file read in winter), so the
  manifest's mtimes stay the boot check's (0 of 367,930 files differ).
- **The server's script groups** (`torirspack_server.c` src_whole): a script
  whose blob the input manifest vouched for keeps its compressed group from
  `<old>/server` (a one-file group has no trailer: its stored bytes are the
  container a fresh pack writes).

**Why a unit was not reused** is printed, one line each: `torirspack: the
session not reused (every index is packed): <path>: <what moved>` (size,
mtime, gone, new, a directory's names, bytes under the same stamp), likewise
for an index, the server's gathering and the client folder; with
`TORIRSPACK_REUSE_WHY=1` also for every group, and why the configs index was
packed. Two things that made an editor Submit rebuild everything
(2026-12-13, the live end to end): its content tree is a mirror of one
symlink per file, and a walk asked stat() for each link's kind, which a
following build notes as a read of that file (every .rs2 became a session
read: rscache_dirkind.h now follows a link with fstatat()); and the first
spawn in a square creates a `.spawn` file in a folder whose listing the
session reads (a directory's signature leaves out `.rs2` and `.spawn` names:
no reused unit reads those by listing).

**What "unchanged" means: size, full-resolution mtime, and the racy rule.**
Every shortcut above, and sscompile's (its sources and inputs in its state,
its blobs in `blobs.stat`), takes a file as unchanged by its size and mtime,
under one rule, git's answer to its racy-clean problem:

- The mtime is full resolution: nanoseconds on POSIX (st_mtim), the FILETIME's
  100 ns on Windows (GetFileAttributesEx / FindFirstFileEx), never msvcrt's
  whole-second st_mtime. sscompile's manifest, the server pack's inputs.stat
  and the server's boot check (torirs_server_packcheck.c) state the same
  number (TorirsPackInputs_FileMtime).
- Every comparison is for inequality, never "newer than": a `git checkout`
  of an older version, `cp -p` or an unzip moves an mtime backwards.
- A file whose mtime is not 2 s older than the moment its build began (the
  margin: whole-second file systems, 2 s on FAT/exFAT) is **racy**: saved in
  the same tick the build read it, it could change again without moving
  either. It is never trusted by stat alone: torirspack hashes its bytes when
  it reads it (`CP_Read.racy`, `.content` in `<state>.reads`) and compares
  the hash next time; inputs.stat records the build's start (`built <ns>`)
  and vouches for no racy line; sscompile writes a racy mtime as -1 (git's
  "smudge"), so the next build reads the bytes; `blobs.stat` records when it
  listed the blobs, and a blob listed within the margin is read. The cost is
  a handful of files: those saved in the two seconds before a build.
- Not defended against: other bytes of the same size under an identical
  full-resolution mtime outside that window (a tool that sets the mtime on
  purpose). `torirspack build --verify-content` and `sscompile
  --verify-content` trust no size and mtime at all (torirspack: nothing of
  the previous pair but its ids and the exact memo, which is keyed by content
  hashes); `make -C src test-torirspack-incremental` runs one, and builds
  each edit kind twice under an mtime ahead of the clock, the second time
  to other bytes of the same length under the same mtime.

inputs.stat holds the build's own start time, so two builds of the same tree
write different inputs.stat files; the incremental check compares the pair
without it (it is a hint, not content).

**The layout is not one read.** The statement files (`<index>_<name>.pack`)
and the types' name tables leave the session: a group is reused only when its
statement line says what it said (`@line`: its name, file, hash, id, outputs,
type -- not where the line stands), an index only when what its statements say
beside the lines did not move (`@index`: outputs, pack files, classes,
retired names), and a name table is a read of its type's index (the configs
index). The files themselves are one unit (table -3): the client folder is
linked, and the gathering reused, only when none moved. So a world's first
copy of a square (`5_maps.pack`'s line `file("torirs/m50_50")`) builds its
one group, and a record's new name rebuilds the configs index and what reads
it, not every index.

**The editor's Submit build** is one program, `torirspack submit`
(src/torirspack/torirspack_submit.h): the scripts' compile (sscompile, a
child), the world map's and the pack folder's regeneration (the two python
generators) and the pair build with its stamp check (in its own process).
`make maped-world-pair` (src/maped/live-editor.mk) is the tools step under its
lock and then that program; the editor server runs `make` for a session's
first build only, and the program itself for every Submit after it (on
Windows make's parse, the tools' sub-make and the shell lines were ~7 s of a
one-script Submit). A Submit never builds the tools: one missing is refused in
a sentence, one older than a source it is built from is said and used. Each
generator runs under `--unchanged-stamp <session>/<name>.stamp`
(tools/unchanged_stamp.py): the run records every file it opened or stat'ed,
folder it listed and path it asked about, and the next Submit skips it when
each is as recorded, under the racy rule. The driver makes that check in C
first and starts no python when it holds (a second of python start-up each on
Windows); `make test-torirspack-submit` holds the C check, and the driver's
reading of a world's layout, to their python twins.

**No change** (2026-12-14, package p7). A Submit whose every step would read
what it read for the previous good generation publishes nothing: `torirspack
submit` prints `maped-world-pair: no change: ...` and exits 0 without making
`--pair-out`, and the editor server ends the Submit with its "no change"
outcome (no generation, no reload, the world keeps the one it runs). The
check, in C, before any step: each good build keeps in `<pair>/submit/` the
stamps it ran under (so they are that generation's, not a later failed
Submit's): its own (`submit.stamp`: the sscompile and torirspack binaries and
the scripts list), the compile's (`sscompile --unchanged-stamp`, the last
argument: every unit's source, every symbol input, every folder the source
walk listed) and the two generators'; then every file and folder read of the
pair build (`pack.state.reads`, pseudo-reads aside: they are answers made
from those files) and every input the server output's inputs.stat vouches
for (the compiled scripts aside: the compile's stamp covers them), all under
the racy rule. A file saved in the two seconds before a Submit, or one a
generator rewrote during it, is never trusted by stat, so the next Submit
builds once more. Linux: 0.6 s for the check (a script edit's build is
~3.5 s).

**The config records, type by type** (2026-12-13, package p5). An edit to a
record (the Record panel, Copy to new, a floor recoloured, a shop's stock)
moves one config type; the others are taken from the previous build:

- *What a type depends on* is its own unit (`cachepack/cp_incremental.h`,
  `CP_TypeRecord`), on the incremental server pack's model: the files of its
  kind the walk found (`@W<ext>`: a record file made for another type moves
  nothing here) and every one it read; each name or constant lookup it made
  of another type's table with the digest of its answer (`@L...`, the
  `cp_lookup_note` hooks: an npc's new name moves only a type that asked
  for that name); the tables it reads whole rather than through a lookup,
  hashed (`@P`: its own names, every asset kind it named, the params' client
  names and ledger, the categories, the interface components); the records
  the layout lists for it in the output (`@records`), and its statement line.
  Every other read made while it packed (a table loaded on first use, a
  register, a marker) is its index's, which every type depends on: the
  configs index's reads, leaving out its name tables and its record folders'
  listings (what a type used of those is in its own unit).
- *Taken*, a type's group is the previous client output's container with the
  file ids that build recorded; its records go into the stand-in from those
  bytes (decoded, not encoded again), in the order a fresh pack puts them, so
  the scripts compile against what a build from nothing would hold; then the
  commit, the raw groups' syncs (the passes) and the taken groups' syncs.
  Its client-key entries (`@K`) and counters (`@N`) are replayed, so the
  stale-entry check still sees every entry a type uses. A type that minted a
  name (`@M`) is never taken. The last type's client roots are set as its
  pack leaves them: the gathering reads them.
- *The gathering* (`<state>.gathered`) is kept per type the same way: a type
  whose unit (table -2) is the same takes its bodies, bands and default from
  the previous file; the others are gathered and recorded. The server half
  takes the client half's merge of the same files (`cp_pack.c`,
  `merge_stash_*`), noting the files as read.
- *The client scripts* (index 12) read the configs in the stand-in only
  through the cs2 compile's names, the params' value types and the dbtables'
  columns: the index states a hash of the params' and dbtables' groups
  (`@stand-env`) and one of the names (`@stand-names`), and depends on them
  and on the earlier indexes but the configs index, not on every record. A
  record field edit leaves every script as it was. When only the names moved
  (Copy to new), each script group noted the config names its compile asked
  for (`@c<table>:<name>`, found or not, through
  `RSCache_CS2_NamesObserveLookups`), and a group whose every name answers the
  same is taken (`@stand-lookups` says every group noted them).

`make -C src test-torirspack-incremental` builds a field edit of each of npc,
loc, enum and inv, Copy to new of an npc and of a loc, the copy renamed and
deleted, and a floor recoloured as the world's own underlay, both ways. It
keeps each case's build from nothing as a list of the pair's files and their
checksums, per content commit and case list (`$(OBJ_DIR)/tmp/incremental_refs`),
and the first pair whole: a second run on the same content builds nothing from
nothing (a packer change that moves what a build from nothing writes fails
against them: bump REF_EPOCH in the script when that is the intent).

**Side by side, and the floor.** The exact finish decodes, re-compresses and
checksums a batch of groups at once (`cp_exact.c`, `cp_parallel_for`: the
file reads, the memo and the writes stay in id order on one thread), and an
asset index's groups are compressed a batch at a time before they are synced
in order (the scripts' one at a time: a compile may read an earlier one back);
the torirs pair from nothing went from 139-152 s to 51-55 s on Linux. A
following build asks the file system of the previous build's ~170,000 reads
side by side before it compares them (POSIX; Windows answers from one
listing per directory already), and the server output takes the container of
a group whose payload is byte for byte the previous build's
(`<state>.servermemo`, keyed by two hashes and the size;
`RSCache_PackBuildEncodeHook`). A script Submit's torirspack went from ~4.5 s
to ~2.9 s.

**The config records, record by record** (2026-12-14, package p7;
`cachepack/cp_records.h`). An edited type no longer merges and encodes all
of its records again (a loc field edit: the 89 MB all.loc and the 11 MB
server_fields.generated.loc parsed, 64,000 locs merged and encoded twice,
~10 s on Linux). Every build keeps `<state>.records`: per type, each record
file as the build read it (a CP_Read: size, mtime, the racy rule's content
hash) with its blocks in file order (name, offset, length, a hash of the
block's bytes), what the merge learns from the export (the keys it states,
and states more than once), every record name with its id, the client-key
entries each record's lines used, the records whose server half leaves a
field to a default, and the names of its own type each record's encoding
asked for. A following build plans the type: a file the file system says is
as recorded is not read; one that moved is read whole and its blocks
compared; the records whose blocks came, went or moved, whose id moved,
whose encoding asked for one of those, and `[default]`, are "the plan's
records". A half (client or server) whose unit is the same but for the
type's own record files, its name table, its walk and its layout records
packs the plan's records alone: their blocks read from their recorded
offsets (an unchanged all.loc is never read whole), merged into a set
seeded with what the export teaches, through the same checks and encoders;
every other record's client file is the previous group's (by id) and its
server body and band the previous gathering's (by name). The traps: the
stand-in gets every record from the assembled group, as before; the
client-key check runs on exactly the blocks it ran on for the plan's
records and the other records' entries are replayed, so the stale-entry
check sees every entry; the other records' lookups (`@L`) and the tables
they named are carried into the unit, and the index's reads for them into
the index. A type whose merge learns a list key above the export (cp_merge's
remember_multi: it changes how every later record merges) is packed whole,
and a plan whose records would teach one is packed whole again. The export
moving, a file that does not parse, a type the previous build kept no index
for, or `--verify-content` (no previous index is read) pack the type whole.
`TORIRSPACK_REUSE_WHY=1` says why a type was packed whole.

A loc field edit's following build went from 16-18 s to ~7.5 s on Linux
(the loc type from ~10 s to ~0.7 s, the gathering's loc from ~3 s to 0.1 s);
the rest is what any config edit costs (the exact finish re-stating every
group, the server output, the units). A following build also keeps the
previous reads' stat answers it took side by side for the whole build
(POSIX): when the client folder cannot be linked whole, every asset group's
reads were asked again one at a time (~2 s).

Not reused yet: the server's records and spawns (re-encoded every time).

## Live reload from the server cache

With `TORIRSSERVER_SERVER_CACHE` set, the control link's RELOAD re-reads the
rebuilt pair whole (`torirs_server_servcache_reload.c`). The request's rows
(script pack, server-pack groups, squares, spawn files) are not read: the
pair is the unit. At the tick boundary:

1. **Locks.** The server cache's `.pack.lock` shared, then the client
   cache's, each waited for at most `TORIRSSERVER_RELOAD_LOCK_WAIT_MS`
   (default 5000). A build holds them only for its swap, so a reload during
   a build reads the old pair (a no-op) and one that meets the swap waits
   for it and reads the new pair. A wait that runs out is FAILED, nothing
   read.
2. **Checks**, as a boot makes them: the stamp against the client cache the
   world serves; the names (`names`), whose revision must also be the
   running world's (another revision's names are FAILED: restart); freshness (a line naming how many inputs
   changed; FAILED under `TORIRSSERVER_STALE=refuse` or without a manifest).
3. **Diff** against the running cache: the handle the world booted from (or
   last reloaded), kept open with its reference tables. Per config kind
   (index 2's group CRCs), the registers (`fields`), the `category` and
   `stat` name tables, the scripts (the `scripts` group and its index), the
   `mapspawns` groups, and the client master index. A change to what the
   world reads only at boot -- a register, a name table, a kind that today's
   reload answers with a restart (param, enum, varp, inv, idk, varbit,
   dbrow, dbtable) -- is RESTART_NEEDED and nothing is applied. Today's
   reload applies the rest in that case; this one does not, so the running
   world is always one build.
4. **Prepare** every change before applying any: each changed loc, npc or
   obj kind passes the check today's reload makes; the scripts load into a
   shadow table and pass today's checks (opcodes, the reserved queue,
   renumbering) and per-script diff; the `mapspawns` index decodes. Any failure is FAILED with the world untouched.
5. **Apply**: the JS5 store (when the client master changed; it is the one
   step that can still fail, so it goes first), the changed config kinds
   through today's per-kind loaders (npc defs re-pointed, a REBUILD owed for
   locs), the scripts at the tick boundary with the old table retired as
   today, the spawns diffed exactly as `WorldReloadSpawns` diffs the text
   (pairing by id and tile; the index has suppressions applied), the
   world's client cache handle, and the rebuilt cache becomes the running
   one. Nothing changed is a no-op that says so.

**The client side.** Today's reload knowingly takes client-visible changes
live (docs/serverpack.md, "The hot-reload contract", point 5): the editor
rewrites the client cache, clients are sent CACHE_INVALIDATE for the
rewritten archives, JS5 re-reads the directory, loc and square changes owe
a REBUILD; a stock client sees the change at its next login. The new mode
keeps that guarantee and closes the gap before the reload: the JS5 store is
opened while the boot holds the pair's locks and pinned (it no longer
re-reads the directory on its own), so a rebuilt client cache is served
only once the reload has swapped the server half in. A changed client
master index is therefore reloaded, not refused: every archive whose CRC or
version differs between the two client caches is invalidated in every
connected client, changed map squares (found by their `m`/`l` name hash)
are re-read with a REBUILD for the players who hold them, and the JS5 store
re-reads the new directory.

## What goes away

- `pack/<type>.alloc`, `pack/<type>.client`, `pack/<type>.server`
- `tools/ss_allocate.py`, the `content.ini` floors, `tools/alloc_rebase.py`'s
  id step, and the id in every var name (`varp1672_x` becomes `varp_x`,
  `varb20415_x` becomes `varbit_x`, ours `varp_torirs_x`)
- the server pack's groups 64+, 192 and 193, and its band archives
- `rscache_serverpack.{h,c}`: the server's layout leaves the library
- `script.dat` / `script.idx` as the server's format (the LostCity reader
  stays, for the corpus tests)
- `TORIRSSERVER_CACHE` as a second source of map squares and models: the
  server reads its own cache

## Phases

*The record of the work, phase by phase, as it was done; the layout it reached is
"The content layout as it is" at the top.*

1. **Saves by name.** *(done)* varps, inventories, item vars, poh dbrows.
   Old numeric saves load and convert on their next write.
   **1b. Unknown names are kept**, and the rename table. Before phase 1 is
   deployed.
   **1c. The one-shot save migration** at the world's first start. *(done)*
2. **rscache: the pack revconfig and the pack engine.** *(done.)*
   The generic parser (outputs by name, pinned and unpinned lines,
   `include`, carried sections), id assignment by a caller's policy, build
   state, the layout hash, the master-index function, the source adapter
   interface, the file adapter, and the function that writes an output.
3. **cachepack and the server's packer build from a pack revconfig.** The
   first osrs243 pack revconfig lists today's files as they are (`.alloc`
   tables pinned). cachepack supplies the client output through its
   adapter; the server's packer (new, under `src/`) holds the id policy.
   *(done.)* `tools/pack_revconfig_init.py` writes the pack revconfig;
   `cachepack pack --revconfig` and `torirspack client` build the client
   output, the second in one process with the server's id policy;
   `tools/pack_cache_compare.py` is the gate. Against today's bake of the
   same tree: the master-index CRC, all 23 reference tables and all 121,768
   group containers are identical. The `.dat2` file is not, and should not
   be: today's bake copies the base and appends every rewritten group
   (519 MB); the new build writes each group once (265 MB).
   The pack revconfig is generated, not yet committed to the content tree,
   and today's `cachepack pack` stays the path every live build uses.
4. **32-bit ids on the server.** *(done.)* Script operands, the
   id-to-slot mapping on every table the server loads by id, column
   handles, sparse varp storage, the packed-value audit and the wire
   asserts. Tested with synthetic server-range ids while the server still
   boots from today's pack.
5. **The server cache.** The server's packer writes it through its adapter.
   - *Records, the stamp and the scripts index: done.* `torirspack build`
     writes both caches from one load and stamps both;
     `torirspack compare-server` and `compare-scripts` are the gates.
     On the osrs243 tree, against today's server pack and `script.dat` built
     from the same content: 207,655 records over 20 config types, 0 differ;
     56,223 scripts, 0 differ, same compiler version (128); the client
     output is identical to today's bake (0 of 121,768 containers differ,
     same master-index CRC). The server cache with scripts is 38 MB, against
     today's 101 MB pack plus a 28 MB `script.dat`.
   - *Map spawns: done.* One `.spawn` parser for the server and the
     packer; `torirspack build` writes the `mapspawns` index and
     `torirspack compare-spawns` is the gate. On the osrs243 tree: 1,037
     files, 25,142 npc and 2,286 obj rows in 1,059 squares, 0 differ from
     the text loader's tables, in the same order.
   - *The server boots from it: done, behind a switch.*
     `TORIRSSERVER_SERVER_CACHE=<dir>` makes the server read every config
     record, `[default]`, the client-id sets, the name tables and every
     script from the server cache, after the stamp check. Unset, the server
     boots from today's pack exactly as before, and that is still what
     every live build does. With the switch on and off, the selftest gives
     the same result (706 passes, the same 114 failure lines), and a direct
     comparison of what the server holds after loading through each path
     finds no difference (385,702 checks: every record, default, bound,
     name and script, and two whole boots).
   - *Spawns at boot and the build lock: done.* In the new mode the
     spawns come from the `mapspawns` index and no `.spawn` file is opened;
     a cache with no index refuses to boot.
     `torirspack client`, `server` and `build` hold `<dir>/.pack.lock`
     exclusive on every directory they write, and the server holds the
     server cache's shared for the whole read, so a boot that meets a build
     says so and waits. The lock is one module (`torirs_pack_lock`) that
     the server and the packer both link.
   - *Lanes and freshness: done.* The server cache records its lanes
     (`lanes`) and every input the build read (`inputs`). A new-mode boot
     loads exactly the recorded lanes, refuses a cache whose records,
     spawns and scripts disagree on them, and names the files that changed
     since the build. On the osrs243 tree with `scape2009_summoning` and
     `rs558_ancient_curses`, the cache matches today's lane pack and
     scripts (208,983 records and 56,778 scripts, 0 differ) and the
     selftest is the same in both modes.
   - *Replacing a cache and live reload: done.* `torirspack` builds into
     staging directories and swaps both outputs into place under their
     locks ("Replacing a cache"); a server booted from the server cache
     reloads the rebuilt pair whole, all or nothing ("Live reload from the
     server cache"). `make -C src test-torirsserver-servcache-reload` runs
     a world on today's pack and one on the server cache side by side
     through the same edits (an npc's server field, a script body, a
     `.spawn` row added and removed, a suppression row, nothing at all):
     after each RELOAD the two worlds' dumps are identical (442,098 lines:
     every record table, script and spawn row, every live npc and ground
     obj); and the refusals (another composition, a stamp that no longer
     matches, a build holding the lock past the wait) leave the world as
     it was.
   - *The package: done, opt-in.* `tools/deploy/build_package.py
     --server-cache` builds one composition end to end: the scripts
     `make torirsserver-scripts` compiles (no `--lane`: the base tree and
     every `default=on` lane), the pack revconfig generated with no
     `--lane` (the same lanes by the same rule; torirspack refuses a pair
     whose records and scripts disagree) into `<content>/pack/<world>/`,
     then `torirspack build` into the stage: `cache.<world>/` (the client
     cache the world's JS5 and io_server serve) and `cache.<world>.server/`,
     with `TORIRSSERVER_SERVER_CACHE` in `torirsd.ini` and the stamp checked
     before the package is written. The revconfig and the scripts sit
     inside the content root, so the input manifest names them by paths
     relative to it and the staged content, which already carries `pack/`
     and `server/scripts/build`, holds every input: a fresh package boots
     "fresh" (also under `TORIRSSERVER_STALE=refuse`). sscompile's symbol
     walk and `tools/server_scripts_stale.py` skip a directory holding a
     `pack_revconfig_*.ini`, and the generator leaves a file whose bytes
     are unchanged alone, so a revconfig left in the tree changes neither
     the next compile nor the next build (before, a revconfig in `pack/`
     changed 26 compiled scripts: `inv` resolved to `2_configs.server.pack`'s
     5). `--server-cache --lane <lane>` is refused: a cache lane is baked
     over the cache by cachepack passes no pack revconfig states. `make -C src torirsserver-servcache-tree` is the same
     pair for a developer (the package builds the committed
     `pack/osrs243_tree/`; `torirsserver-servcache` is the pure osrs243
     pair, see "The pure client"). On the osrs243 tree (no lane `default=on`, so
     the composition is no lanes): the staged pair against the same
     build's server pack and script pack, and against a default package's
     built before any revconfig existed, is 207,655 records, 56,223
     scripts and 25,142 npc and 2,286 obj spawn rows with 0 differences;
     the world's JS5 serves 255/255 with the stamp's CRC; two builds in one
     tree give byte-identical pairs. What differs from the default package
     is the client cache: it is the content tree's build (today's bake),
     not the pristine `cache.<world>` the default package ships, so
     115,427 of 121,768 groups decode the same but nearly every container
     is re-encoded, 6,242 groups differ decoded (8 config archives, 10
     interfaces, 6,217 sprites, 7 gameval groups) and 99 sprites are new.
     The live deploy's command since 2026-12-11 (`--lane torirslive` is
     read as it; see "The live build command").
     Windows cannot replace a cache under a running server (see
     "Replacing a cache").
   **5a. Exact packing.** `pack(unpack(cache)) == cache` with no base
   cache: containers compressed as Jagex compressed them, reference
   tables restated, each config record's stored opcode order and each
   sprite's stored encoding carried by the unpack, XTEA squares packed
   with their keys, and `cachepack exact` as the gate. For `cache.osrs1`
   first, then `cache.osrs243`.
     *Done for both caches.* `cachepack unpack --assets` then `cachepack
     exact --cache DIR --rev NAME --src TREE`, with cachepack built from
     the merge commit: `cache.osrs1` passes with 39,783 groups and 16 of
     16 reference tables (master index CRC `60165520`); `cache.osrs243`
     passes with 121,669 groups and 23 of 23 tables (`1926c88c`). A
     separate group-by-group compare of both packed outputs against the
     source caches agrees. What the unpack states beside a revision's
     pack files: `<stem>.groups` (the reference table and each group's
     container), `8_sprites.encoding`, `12_clientscripts.long.vars`,
     `5_maps.xteas.json`, and `configs/<rev>/all.<type>.order` for opcode
     order.
     The container writer is `3rd/rscache/src/container_exact.c` on the
     vendored zlib 1.3.1 and bzip2 1.0.8; it is tool code and is not in
     the library's unity build.
     The tree build changed in one place: the gameval groups (index 24
     groups 3, 4, 9 and 12) no longer carry a placeholder name for an
     entry the tree does not name, and group 12 keeps the separator in
     its names. Every other group of the 243 pair is unchanged.
     *The statements live with the revision.* One place: `pack/<rev>/`,
     beside `pack_revconfig_<rev>.ini` and the revision's `.pack` files
     (name hashes on their lines); an unpacked tree writes them there too (`<rev>` is
     meta.ini's `rev_name`), and the config record orders go to
     `configs/<rev>/all.<type>.order`. The sprite palette is one of those
     statements: `8_sprites.encoding` states it per revision (sprite 871
     is stored with another palette in osrs1 than in osrs243), `pack.meta`
     no longer carries one, and it is not read for one while the revision
     states any sprite.
     *Exact needs no base.* `pack --revconfig --exact` and `cachepack
     exact --revconfig` read neither `[sources] base` nor `--base`: the
     build starts from an empty cache and every group and table is stated
     from `pack/<rev>/`. Both caches pass with the base path pointing at a
     directory that does not exist.
     *One spelling for a shared file.* A pack line names the group, and
     `file("<path>")` at its end says where its files are under the kind's
     folder (`232=npc_232_head file("osrs1/npc/npc_232_head")`); a line
     without it keeps the name as the place. cachepack and the revconfig
     loader both read it, and unpack keeps it; the `/name` form is gone.
     *torirspack too.* `torirspack build --exact` (and `client --exact`)
     refuses `--base`, builds the client from an empty stand-in, runs the
     exact finish over it and reads the stamp's master crc back from the
     finished cache; `make torirsserver-servcache` builds that way, and its
     client is `cache.osrs243` byte for byte (master `3a72b58a`).
     *One grammar for the fields after a name.* `hashname("<text>")` or
     `hashcode(N)`, then `file("<path>")` last, read by one parser
     (`3rd/rscache/src/rscache_packline.h`) for a tree's pack line and a
     revconfig group line alike; a group declared in two outputs states
     one name hash.
   **5b. The labelled revision's client half is its cache.** The osrs243
   tree's own edits to Jagex records, its server params and the records
   and assets only it has leave the client half: `configs/all.<type>`
   becomes the pure unpack again and the differences are stated in a
   server-side file the split tool writes. Gate: the pair's client cache
   against `cache.osrs243`, group by group and record by record.
   *Done at the record and asset level* (0 of 206,278 records and 0
   asset groups differ from `cache.osrs243`), but in an interim form:
   the tree's differences sit in `configs/treeedits.<type>` merged over
   the cache's records, and the live client is a second layout,
   `pack/osrs243_tree`. Both are replaced by the `torirs` world ("The
   live world is its own pack revconfig").
   **5b-2. The `torirs` world.** `pack/torirs` lists Jagex's files and
   ours explicitly, takes over the `torirslive` cache lane, and is what
   the package builds. `treeedits`, `[sources] edits`, `client =
   pure|tree` and `pack/osrs243_tree` are deleted. Gates: `pack/osrs243`'s
   client is `cache.osrs243`; `pack/torirs`'s client is today's live
   client (`cache.osrs243` plus the `torirslive` lane) plus exactly the
   custom content moved under `torirs/` folders, and the report names
   every group it adds or changes; server records, scripts and spawns 0
   differ.
   *Replacing a Jagex record:* a world that states its own version of a
   record its revision's table holds puts `except("<name>")` after that
   table on the group line, and states the record in a later table:
   `9 = npc @ ../osrs243/tables/npc.names except("goblin") torirs/npc.names`.
   Several names are several `except()` fields; a name the table does not
   hold is an error; every listing of one table (client and server) names
   the same set; and a name in two of a type's tables without it is an
   error naming both files and the line to put the `except()` on.
   **5c. Shared asset folders and explicit pack files.** One folder per
   kind of asset for every revision; a revision's pack files give Jagex's
   ids to files in those folders; unpacking a revision adds only the
   assets whose value no earlier revision's unpack had (first seen). Nothing inherits: scripts, server tables,
   spawns and registers are packed only where a pack file names them, and
   an engine id the pack cannot resolve is a build error. The osrs243
   pack revconfig is rewritten to name its scripts explicitly, with the
   same compiled output as today.
   **5d. The OS1 world.** `pack/osrs1/` in its own folder, OS1's assets
   unpacked into the shared folders, and Tutorial Island and the
   new-account flow ported from the tree's current scripts to OS1's
   client. Gates: the client cache is `cache.osrs1` exactly; the osrs243
   pair does not change; a new account plays through Tutorial Island in
   the real OS1 client.
6. **Content migration.** Lane map text and any other id-holding content
   file move to names; our tables lose their ids and become unpinned; the
   `.alloc`, `.client` and `.server` files, the allocator and the rebase
   step are deleted. Every varp and varbit name loses its id: Jagex's
   become `varp_<name>` and `varbit_<name>`, ours `varp_torirs_<name>`
   (`varp6402_bankpin_code` becomes `varp_torirs_bankpin_code`). The
   rename reaches every script and config that spells one, the code that
   reads an id out of a name (the editor's var parser, sscompile's
   allocator, the hiscores quest-point name), and the cache-upgrade tool
   that names new Jagex vars. The migration writes a rename line for each
   so a save holding the old spelling loads.
   *(done.)*
   `tools/pack_names_migrate.py --content <tree> --cache <cache> --step all
   --write` is the migration, idempotent, so it is re-run over content added
   later; `tools/pack_names_compare_scripts.py` is its scripts gate. On the
   osrs243 tree it renamed 29,773 vars (varp 6,273 Jagex and 1,953 ours,
   varbit 19,943 and 7, varc 1,597; an unnamed Jagex var is `varp_<id>`),
   229,446 references in 6,815 files, wrote 28,176 rename lines to
   `port/renames.compack`, and made 22 map squares place their locs by name
   (55,190 lines). Compiled scripts before and after: 56,223, 56,207
   identical, 16 differing only where a string literal quotes a var name.
   The tree-built client cache changes in the three gameval groups that hold
   var names and nowhere else. 22 names sit on an id the cache holds whose
   gameval does not give that name (older revisions' names, three of them
   on ids Jagex has since renamed); they are classed as Jagex's unless
   listed in `tools/pack_names_ours.txt`.
   The name tables followed: `.alloc`, `.client`, `.server`,
   `tools/ss_allocate.py` and `tools/alloc_rebase.py` are deleted, a
   namespace's tables are `pack/<ns>.names` ("Name tables: one format, one id
   rule"), and server-only ids are in the band from `0x01000000`.
   The packer's name tables now cost memory by count, not by highest id:
   `struct LC_Pack` keeps its names in 64-id pages behind a sorted
   directory and is reached only through accessors (`lc_pack_name`,
   `LC_PACK_FOR_EACH`), so a server pack with 11,754 ids moved into the
   `0x01000000` band peaks at 1,110 MB, the same as the unmodified tree
   (it was 10,299 MB, and died with params banded too). That removes the
   reason unpinned server-only names sat just past each type's pinned
   high-water mark; the id policy is one function and moves to the band
   with rule 3. Still in the way of banded params: a param id above 24
   bits cannot be written into a record's param field, so a server param
   is never written into a client record, and the server encoding takes
   the wide key.
7. **`server_revconfig`.** *(done.)* The pack revconfig it serves, the wire format,
   `[logout]`. The client sends real CRCs and the server checks them.
   `server_revconfig_<rev>.ini` (`src/torirsserver/torirs_server_revconfig.h`
   has the grammar) is written beside the pack revconfig by
   `tools/pack_revconfig_init.py`: `[server] pack_revconfig`, `wire`;
   `[logout] no_connection_ticks`, `no_response_ticks` (copied from the
   client revconfig's `[logout]`, the only server rule the client profiles
   held); `[login] check_crcs = 0`. An unknown section or key is an error.
   `TORIRSSERVER_SERVER_REVCONFIG` names it; the server then boots only
   from a server cache (`TORIRSSERVER_SERVER_CACHE`) whose stamp carries
   the layout hash of the pack revconfig it names, its wire beats `--rev`,
   and its `[logout]` keys beat the client revconfig's. Unset, nothing
   changes. `build_package.py --server-cache` stages it and points
   torirsd.ini at it. Tested by `make -C src test-torirsserver-revconfig`.
8. **`client_revconfig` rename** and its pack revconfig reference.
   *(done.)* `revconfig/<rev>/` holds `client_revconfig_<rev>.ini`, the
   entry a manifest names once (`[ui:boot] client_revconfig=`; it was
   `<rev>_dat2_cache.ini` / `_dat1_cache.ini`), `client_revconfig_<rev>_ui.ini`,
   the layout half a world picks for itself (`client_revconfig_ui=`; rs289lc
   boots rs245_2lc's), and `client_revconfig_<rev>_roles.gen.ini`, chained by
   name from the entry. Renamed with `git mv`, content unchanged. The old keys
   (`revconfig_cache=`, `revconfig_ui=`) and file names are refused, the
   message naming the new ones (`BootManifest_ClientRevconfigName`; the
   `--revconfig` flags too). The entry's `[pack] revconfig =
   pack_revconfig_<rev>.ini` (osrs243, osrs1) is a file name, not a path; the
   client states it at boot and holds it in `RevConfigProfile.pack_revconfig`
   for the stamp agreement, and does nothing else with it yet. The server's
   `[logout]` fallback, `pack_revconfig_init.py` and
   `revconfig_roles_from_pack.py` read the new names. `make -C src
   check-client-revconfig` loads every manifest and profile and fails on a
   revconfig file that does not resolve.
9. **Wide ids on the client.** *(done.)* `[ids] wide` in the pack
   revconfig and `[features] wide_ids` in the client revconfig, both
   always stated (`none` or a set; a missing one is refused by torirspack,
   cachepack, the client's boot and the checks). Built: loc, npc, obj, seq,
   varp and varbit (the set `osrs243_loc_npc_obj_seq_varp_varbit`), the
   codecs' and the wire's wide forms, the stamp both ways ("Wide ids on the
   client", "What is built"). The server's varp id-to-slot map knows which
   ids its pack declares; a varp that says `transmit=yes` with no client
   record stops the boot. The client holds varps by slot, fixed at
   install: a packet, a cs2 operand or a client write naming a varp the
   cache does not declare is one error line and is dropped. The three
   worlds ship `wide = none`.

10. **A labelled revision matches its cache.** *(done.)* `pack/osrs243`
    packs back to `cache.osrs243` byte for byte (client master index
    `3a72b58a`), with no base cache.
11. **The live world is `torirs`.** *(done.)* Its own trio, built from
    nothing (`4a25f026`): 40 world records, enum_3504, four clientscripts,
    and the Halloween 2026 and Thistlewick scripts and spawns.
12. **A second revision: OS1.** *(done.)* `pack/osrs1` packs back to
    `cache.osrs1` (`ca24afcf`); a new account walks Tutorial Island to
    Lumbridge in the real OS1 client. Open: the friends and ignore panels.
13. **The server agrees with the cache.** *(done but for 18 lines.)* The
    rule and its check are in and the content is fixed; the 18 left in
    `pack/osrs243/server_client_keys.txt` each need a recording or engine
    work ("Where the content stands").

Each phase builds, passes its tests and can be deployed on its own. Phases
1 to 4 change nothing a player can see.

## Open points

- The 243 loc and npc forms (`src/forms/loc/loc_osrs_v4.c`,
  `src/forms/npc/npc_osrs_v8.c`, `npc_osrs_v9.c`) still accept opcode 3
  (`desc`), which the official client does not read for locs and npcs:
  Jagex's 243 cache states it on 0 of 63,926 locs and 0 of 17,004 npcs
  (objs: 18,014 of 35,077). The register rules it `server_section = own`
  (fields/loc.ini, fields/npc.ini); the forms are unchanged.

- The `[default]` record's file id (`0x00FFFFFF`) only has to be outside
  both the client range and the server range.
- One group per config type means changing one npc rewrites the whole npc
  group. Measured: writing every group of the server cache takes 0.7 s,
  against 23 s to collect the records from the tree, so there is nothing to
  gain by splitting a type. The largest group is obj (855 KB stored, 8.6 MB
  uncompressed).
- Whether the client revconfig should move into the content tree with the
  other two.
- The server cache's master index CRC is not a property of the sources. Its
  `inputs` group holds each input file's modification time, and sscompile's
  `pack.manifest` (stored byte for byte) holds a generation counter that goes
  up on every full compile. So two builds of one commit have different server
  CRCs: seen on 2026-12-11, when a rebuilt compiler moved the osrs243 server
  CRC while `script.dat`, `script.idx` and every blob stayed byte-identical.
  Nothing reads that CRC to agree on anything (login compares the pack
  revconfig's name and the client CRCs), and a server cache is compared with
  `torirspack compare-server`, `compare-scripts` and `compare-spawns`, never by
  its CRC. To make it reproducible the times and the counter would move to a
  file beside the cache, outside the indexed groups.

## Creating a world

A world (the editor says revconfig) is made by one tool, never by hand:
`tools/revconfig_new.py` (`torirsmapedctl revconfig ...` runs the same tool).
Both commands take `--dry-run`, which prints every path it would write with
its size and the generator command, and writes nothing; a run that fails
removes everything it made.

```sh
python3 tools/revconfig_new.py check-name <name>         # the name rule, alone
python3 tools/revconfig_new.py new <name> --revision osrs243 [--wide loc|none|...]
python3 tools/revconfig_new.py new-from <name> --from torirs
python3 tools/revconfig_new.py list                       # revision, own folders, id headroom
make -C src torirsserver-servcache-<name>                 # build it: no makefile edit
```

- **A name** is lowercase a-z, digits and `_`, starts with a letter, 2 to 40
  characters; not `osrs<number>` (a labelled revision), not a Windows device
  name, not `build`, `tables` or `edited`, and no folder of a
  world or asset kind (`pack/`, `configs/`, `server/scripts/`, every
  `<kind>/`, `revconfig/`) has it, compared without case.
  `revconfig_new.check_name()` is the same rule, for the editor.
- **`new`** over the tree's revision writes `pack/<name>/script.packsources`
  (the revision's folder line and `server/scripts/<name>/`),
  `configs/<name>/.revision`, empty `configs/<name>/{enum,loc,npc,obj,varp}.names`,
  `server/scripts/<name>/.revision`, and `revconfig/<name>/client_revconfig_<name>.ini`
  and `_ui.ini` in this repository (the revision's, with `[pack] revconfig =
  pack_revconfig_<name>.ini`), then runs the generator. The name tables start
  empty: a world on a revision restates none of the revision's names, which
  are the revision's own tables the generated lines name (the generator
  refuses a world pin with no record of the world's behind it).
- **`new-from`** copies the source world's pack files under the new name (the
  owner's ruling: there is no linked form): its `script.packsources` with the new
  world's folder after the last directory line, the source's own name tables
  (the last root's `*.names`, which restate every earlier root's), and its
  client revconfig. No content file is copied. The new pack's roots are the
  source's followed by `configs/<name>`, so the generator writes the same
  lines; the tool then checks every generated file against the source's,
  renamed, and stops (removing the world) if the new pack names anything the
  source's does not. `new-from` a labelled revision is `new` on it.
- **Building.** `pack-revconfig-<name>`, `torirsserver-scripts-<name>` and
  `torirsserver-servcache-<name>` are pattern targets; `pack-revconfigs`,
  `check-pack-revconfigs` and `check-script-pack-inputs` take every world
  under `pack/` that is not a labelled revision. What differs per world is
  read from its own files (`revconfig_new.py make-args`): `[sources] rev` and
  the `configs/<x>` roots of `[sources] configs`, or, before the first
  generation, the directory lines of `script.packsources`. A world compiles its
  scripts against every root it lists (a copy of torirs_extras needs
  `configs/torirs_extras/stat.pack` and its index packs).
- `tools/check_client_revconfig_twins.py` finds the worlds itself (every
  `revconfig/<w>/` naming `pack_revconfig_<w>.ini`), so a new world is
  checked with no edit.
- Folder lines remain in what the tool writes until packs list every file:
  `script.packsources` directory lines (`server/scripts/<rev>/`,
  `server/scripts/<name>/`, and the source's), and the generator's
  `[sources] configs` and `spawns` roots.

### In the editor: New, New from, Open

File > New revconfig... and New revconfig from... are this tool, run by the
editor server (docs/MAPED_SESSIONS.md, "New, New from, Open"): the window
asks the server whether a name may be used as it is typed (the rule above,
held to the same table, `tools/revconfig_name_cases.txt`), shows the tool's
`--dry-run` count of what it will write, and on Create the server runs
`tools/revconfig_new.py --content <its tree> --repo <its repository> new|new-from
...` and the window opens the result. So the editor server needs Python 3
where it runs, as every world build already does.

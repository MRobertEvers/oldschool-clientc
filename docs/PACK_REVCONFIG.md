# One pack layout for the client cache and the server cache

Status: design, accepted 2026-12-10. Implementation in progress (see
[Phases](#phases)).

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
- Server-only records share Jagex's id range. They are allocated by
  `tools/ss_allocate.py` into `pack/<type>.alloc` ledgers laid over the
  cache's `configs/all.<type>.compack`, routed by `pack/<type>.client` /
  `.server` lists, and renumbered by `tools/alloc_rebase.py` whenever a new
  OSRS revision grows into them. osrs243's varps reach 6,272; ours start at
  6,400.
- Nothing ties the client cache to the server pack at run time. The login
  block's archive CRCs are read by nothing
  (`torirs_server_session.c`).
- Player saves store varps, objs and dbrows by **id**, so no id the server
  assigned can ever move.

This design replaces all of that with one file per revision that says what
both caches contain, and with names, not ids, in everything saved to disk.

## The three revconfigs

Each revision has three files. For osrs243:

| File | Read by | Says |
|---|---|---|
| `pack_revconfig_osrs243.ini` | cachepack (both outputs), the server (to check), the client (to check) | the layout of the client cache and of the server cache, index by index, and which pack files each index is built from |
| `server_revconfig_osrs243.ini` | the game server | which pack revconfig it serves; the outbound wire format; server rules that today sit in the client's revconfig (`[logout]` clocks) |
| `client_revconfig_osrs243.ini` | the client | today's `revconfig/osrs243/osrs243_*.ini` (frame, camera, features, lowmem), renamed; names the pack revconfig whose client cache it expects |

The pack revconfig and the server revconfig live with the content, in
`<content>/pack/osrs243/`. The client revconfig stays in this repository's
`revconfig/` tree for now, under its new name.

A server with entirely custom content is a new pack revconfig and new pack
files. It needs no code changes.

## The pack revconfig

```ini
; <content>/pack/osrs243/pack_revconfig_osrs243.ini
[pack]
revision = 243
epoch = dat2

[dat2_pack:client]
master_index = 255
0  = 0_animations.pack
1  = 1_skeletons.pack
2  = 2_configs.pack
3  = 3_interfaces.pack
5  = 5_maps.pack
7  = 7_models.pack
; ... every index the client cache has

[dat2_pack:server]
master_index = 255
2  = 2_configs.server.pack     ; the same groups, server records
5  = 5_maps.pack               ; the server reads squares from its own cache
7  = 7_models.pack
23 = 23_mapspawns.pack         ; server only
24 = 24_scripts.pack           ; server only: replaces script.dat / script.idx
```

- A section is one output. `client` is the cache the client and JS5 serve;
  `server` is the cache the game server boots from. A manifest or the
  build command gives each output's directory (`client_dest=`,
  `server_dest=`). Nothing about the layout lives in code.
- An index line names the pack file its groups come from, relative to the
  revconfig's directory. Two sections may name the same pack file; the
  index is then built once and written to both.
- Index numbers are the revision's own. Server-only indexes take numbers the
  client section does not use. The server section has its own master index
  and reference tables.
- Only dat2. The server does not support dat1 revisions; the client keeps
  its existing dat1 paths, which are outside this design.

### Pack files, and the nested config index

A pack file is the existing `id=name` table (`pack/7_models.pack`:
`11=npc/fairy2_broken_leg_head`), where each line is a group, and the name
says where the group's asset is found.

Index 2 is one level deeper: each group is a config **type**, and its files
are that type's records. A group line says so with `@` and the name tables
the records come from:

```ini
; 2_configs.pack (client)
16 = varp  @ varp.compack
9  = npc   @ npc.compack
10 = obj   @ obj.compack

; 2_configs.server.pack (server)
16 = varp  @ varp.compack varp.server.compack
9  = npc   @ npc.compack npc.server.compack
10 = obj   @ obj.compack obj.server.compack
```

- `<type>.compack` is the type's client+server name table: every record
  the client cache holds, `id=name`, Jagex's ids, names that carry the id
  (`1672=varp1672_blah`). It is what `configs/all.<type>.compack` is today.
- `<type>.server.compack` is the server-only name table: one name per line,
  **no ids** (`bankpin_code`), and no id-carrying prefix.
- The names a group lists form **one namespace**. A name in two tables is an
  error, never an override.
- Records themselves are unchanged: `[name]` blocks, found anywhere in the
  content tree (`configs/all.<type>` for Jagex's, `server/scripts/**/configs/*.<type>`
  for the server's).

### Server ids: a 32-bit band

Records named in a `.server.compack` get their ids at build time, in a band
no client field can hold:

```
id = 0x01000000 + ordinal          ; 16,777,216 and up
```

- Every client config field that carries an id is 16 or 24 bits wide
  (params' keys are u24). A server id cannot be written into one, so the
  encoder refuses a Jagex record that references a server-only record
  through a client field. That reference belongs in the record's server
  section (below).
- The server cache's reference tables use format 7, whose file ids are
  smarts; a group's file ids may be any 31-bit value. Group ids stay small
  (one group per type), so the dat2 index files do not grow with the band.
- The ordinal is stable across incremental builds (kept in build state
  beside the outputs, as `ssc.state` keeps script ids) and deterministic on
  a clean build (sorted by name). It is not committed anywhere, because
  nothing on disk stores it.
- The script VM's variable operands widen to carry these ids. The
  secondary-player flag moves from bit 16 to bit 30, keyed on the script
  pack's compiler version, so LostCity's corpus still decodes.
- Per-player varp storage becomes two arrays: the client range
  (`0 .. client bound`) and the server band (`base .. base + count`).

### Server records: one record, two sections

The server cache's index 2 holds one file per record, the same as the
client's. A server record is the client record followed by a server section:

```
<client opcodes ...> 0            ; exactly the client cache's bytes
<u16 opcode, payload ...> u16 0   ; server fields; ids in it are 32-bit
```

A record with no server fields ends after the first terminator. A
server-only record has an empty client section (a single 0). This removes
the server pack's separate band archives and its special groups:
`type + 64`, 192 (defaults) and 193 (client ids). A type's `[default]`
record becomes server file id `0x00FFFFFF` of the type's group.

## Names, not ids, on disk

Every id a save stores becomes the name the compacks give it:

| Save section | Today | After |
|---|---|---|
| `[varps]` | `6402 = 1` | `bankpin_code = 1` |
| inventories | `<slot> = <obj_id> <count>` | `<slot> = <obj_name> <count>` |
| item vars | `<slot> <key_obj_id> = <value>` | `<slot> <key_obj_name> = <value>` |
| `[poh_rooms]`, `[poh_decorations]` | dbrow ids | dbrow names |

- Loading accepts the old numeric form and resolves it through the tables
  the server booted with, so every existing save loads. The next write is
  by name. That is the one-time conversion, done with no separate tool.
- A name the content no longer has is reported (`save: <account>: varp
  'x' is not in this content; dropped`) and skipped. It is never loaded into
  whatever record now holds the old id.
- Appearance kits (idk) and stat indexes are Jagex-fixed and stay numeric
  for now.

With saves by name, no id outside the client range is permanent, so the
server band can be renumbered on every clean build.

## Agreement between client and server

Both caches are written by one cachepack run from one pack revconfig.
The run stamps both:

- a `stamp` group in a server-only index of the server cache holds the pack
  revconfig's hash and the CRC32 of the client cache's `255/255` master
  index;
- the client cache gets the same two values beside it
  (`<client_dest>/pack.stamp`).

Then:

1. The server refuses to boot when the client cache its JS5 serves does not
   hash to the stamp.
2. The client reads the master index it is served through JS5, as now, and
   fetches every group whose CRC differs.
3. The server checks the archive CRCs in the login block against its
   client cache, and answers a mismatch with the "game updated" login
   response, not a session.

rscache owns the pack revconfig parser, the stamp format and both checks,
so cachepack, the server and the client share one implementation.

## What goes away

- `pack/<type>.alloc` (folded into `.server.compack`, ids dropped)
- `pack/<type>.client` / `.server` routing lists (a record's side is its
  pack table; its server half is its server section)
- `tools/ss_allocate.py`, the `content.ini` floors, `tools/alloc_rebase.py`'s
  id step, and the `varpNNNN_` prefix on names the server assigned
- the server pack's groups 64+, 192 and 193, and its band archives
- `script.dat` / `script.idx` as the server's format (the LostCity reader
  stays, for the corpus tests)
- `TORIRSSERVER_CACHE` as a second source of map squares and models: the
  server reads its own cache

## Phases

1. **Saves by name.** *(done)* varps, inventories, item vars, poh dbrows. Old numeric
   saves load and convert on their next write.
2. **rscache: the pack revconfig.** *(done: `3rd/rscache/src/rscache_packrevconfig.{h,c}`,
   `test/test_packrevconfig.c`)* Parser, nested `@` groups, namespace
   checks, server-band id assignment, the stamp format. Library and tests;
   nothing switches to it yet.
3. **cachepack writes both caches from a pack revconfig.** Client output
   byte-identical to today's; server output in the new layout, with
   two-section records and the scripts index.
4. **The server boots from the server cache.** `server_revconfig` (pack
   revconfig, wire format, `[logout]` moves here), the boot stamp check,
   login CRC check, 32-bit variable operands and split varp storage.
5. **Content migration.** `.alloc` → `.server.compack`, routing lists and
   the allocator deleted, server names lose their id prefixes.
6. **Client revconfig rename** and its pack revconfig reference.

Each phase builds, passes its tests and can be deployed on its own. Phases
1 and 2 change nothing a player can see.

## Open points

- The `[default]` record's file id (`0x00FFFFFF`) is a placeholder. It only
  has to be an id outside both the client range and the server band.
- Whether the client revconfig should move into the content tree with the
  other two. Today the client reads it from this repository's `revconfig/`.

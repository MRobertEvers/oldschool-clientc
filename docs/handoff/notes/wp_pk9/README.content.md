# OSRS-Content

Game content for [3d-raster](https://github.com/MRobertEvers/3d-raster), kept in a
repository of its own so the client and server sources stay a code checkout.

Mounted there as a submodule at `OSRS-Content/`.

```
osrs-content/   OldSchool's caches unpacked (OS1 and 243 today), each asset filed
                   under the first revision that had it; every config record of a
                   revision authored whole in an area or feature folder; the worlds'
                   own content; and one pack folder per world that lists every
                   file that world builds
```

There is one content tree. A new cache revision is added to it, never copied
beside it (the parent repo's `docs/UNPACK.md` and `docs/ORGANIZE.md`). The parent's
`docs/PACK_REVCONFIG.md` is the whole design; this page is the map.

---

## The design in six rules

1. **Revisions and worlds.** A *revision* is a Jagex cache (`osrs1`, `osrs243`).
   A *world* is what a server runs and a client downloads: `osrs1` and `osrs243`
   are the official worlds of those caches; `torirs` (the live world: osrs243 plus
   Thistlewick and Halloween 2026) and `torirs_extras` (torirs plus Summoning, the
   Ancient Curses, QBD and the Tormented Demons) are worlds on the 243 cache.
   There is no root.
2. **A labelled revision's client IS Jagex's cache.** Built from this tree, the
   `osrs1` and `osrs243` clients equal `cache.osrs1` and `cache.osrs243` in every
   archive and every group. `pack/<rev>/client.crcs` records the cache's own
   config groups and the build checks against it.
3. **Every record whole, in one home.** A revision's config records (npc, loc, obj,
   seq, varp, varbit, enum, struct, param, dbrow, ...) are `[name]` blocks of
   `key=value` lines in files under `server/scripts/<rev>/<area or feature>/configs/`,
   LostCity's layout: `areas/area_lumbridge/configs/lumbridge.npc`,
   `quests/quest_demon/configs/quest_demon.npc`, `skill_farming/configs/...`.
   Each record is stated once, whole: the cache's fields and the server's in one
   block. A record no area or feature owns is in `general/configs/<name>.<type>`;
   one the cache has with nothing set is in `general/configs/empty.<type>`, one
   nothing uses in `general/configs/unused.<type>` (the owner's ruling).
4. **Nothing is found by a folder scan.** Each world's `pack/<world>/` lists every
   file it builds, one path from the content root per line: `<type>.packsources`
   for each record type, `script.packsources` for its scripts and constants, and
   `spawn.packsources` for its spawns, which is in LOAD ORDER (an npc's roster
   position): a new file goes at the end, a renamed one keeps its line. A file no
   list names is in no build.
5. **First seen.** Every Jagex asset lives in `<kind>/<rev>/`, where `<rev>` is
   the earliest revision with the same value for that group: a model 243 still
   ships unchanged from 2013 is in `models/osrs1/`, and a later revision's pack
   line names that file. Nothing of Jagex's sits at the top of a kind's folder.
6. **A world's own content is in its folder.** `configs/<world>/` holds a world's
   own records and name tables, `<kind>/<world>/` its own assets,
   `server/scripts/<world>/` its own scripts. A world that changes an official
   script keeps a whole copy under `server/scripts/<world>/replaces/<the official
   path below server/scripts/<rev>/>` and its list names the copy instead of the
   official file (with an `// official-hash` note of the file it was copied from);
   the official file is never edited for one world.

## Params: `param` and `server_param`

A record's param lines come in two kinds, and the packer refuses the wrong one:

- `param=<name>,<value>`: a param the world's CLIENT cache carries for that record.
  For a labelled revision that is exactly what Jagex's cache states.
- `server_param=<name>,<value>`: a param only the server has (combat numbers, drop
  tables, `death_drop`, ...). The server reads it as the record's param; no
  client body ever holds it.

The parent's `docs/ORGANIZE.md` (part 4) is the conversion that put every server-only
param under its own key.

## `_unpack`: a working dump, not part of the tree

`server/scripts/<rev>/_unpack/` is where `cachepack unpack` writes the records of a
cache that no home states yet (`all.<type>`), and `pack/<rev>/unpack.origin` says
which cache it was made from. It is never committed (`.gitignore`), no list names it,
and on today's tree the unpack writes nothing into it: every record has a home. It
fills only while a NEW cache is being introduced, until `cachepack organize` gives
those records homes (`docs/UNPACK.md`, `docs/ORGANIZE.md`).

## `osrs-content/` — the tree

| Path | What it is |
|---|---|
| `meta.ini` | the tree's own revision (`[cache] rev_name = osrs243`) |
| `pack/<world>/` | one folder per world (`osrs1`, `osrs243`, `torirs`, `torirs_extras`); nothing at the top of `pack/` |
| `pack/<world>/<type>.packsources`, `script.packsources`, `spawn.packsources` | every file the world builds (rule 4) |
| `pack/<world>/<n>_<index>.pack` | `id = name file("<folder>/<name>")`: the asset groups, their names, and the file each is built from |
| `pack/<world>/*.names` | our record names (`id=name` pinned: a record a client cache holds; a bare `name`: server-only) |
| `pack/<rev>/client.crcs`, `pack/<rev>/unpack.origin` | the cache's own config groups (the build checks against them), the dump's origin |
| `pack/<world>/pack_revconfig_<world>.ini`, `server_revconfig_<world>.ini` | what the world's client and server caches contain, index by index (generated by `tools/pack_revconfig_init.py` in the parent) |
| `configs/<rev>/all.<type>.compack` | the cache's own record ids and names (`id=name`), plus `.order`, `.memberpack` and `.bin` tables; there is no `all.<type>` record text |
| `configs/<world>/` | a world's own records and name tables (`thistle.npc`, `npc.names`, ...) |
| `server/scripts/<rev>/<area or feature>/configs/` | the revision's records, whole (rule 3) |
| `server/scripts/<rev>/<area or feature>/scripts/` | its RuneScript (`.rs2`) and constants |
| `server/scripts/<world>/` | a world's own scripts and records, and its copies of official scripts under `replaces/` |
| `<kind>/<rev>/`, `<kind>/<world>/` | a revision's assets (first seen), a world's own assets |
| `maps/multiway.csv`, `maps/instance_singleway.csv` | the server's zone data, read by that path for every world; not a cache asset |

The asset kinds, each with `osrs1/` and `osrs243/` (and a world folder where the
world authors any): `models/`, `animsets/`, `framemaps/`, `animayas/`,
`sprites/`, `textures/`, `fonts/`, `songs/`, `jingles/`, `synth/`, `samples/`,
`patches/`, `maps/`, `worldmap/{areas,geography,ground}/`, `interfaces/`,
`scripts/` (clientscripts), `binary/`, `dbindex/`, `defaults/`, `gamevals/`.
A kind a revision's cache does not have has no folder for it (OS1 has no
gamevals, dbindex, animayas or world map).

### Building a world

```sh
# From the parent (3d-raster) repo root.
make -C src pack-revconfigs             # regenerate every world's pack folder
make -C src check-pack-revconfigs       # the committed pack folders match
make -C src torirsserver-scripts-torirs # compile the world's script.packsources
make -C src torirsserver-servcache-torirs   # the world's client + server caches
python3 tools/check_world_files.py --content OSRS-Content/osrs-content   # every list line names a file; no list names the dump
```

Every world has the same three targets, `pack-revconfig-<world>`,
`torirsserver-scripts-<world>` and `torirsserver-servcache-<world>`, with no
makefile edit. The server runs a world on its revision's wire: torirs and
torirs_extras use `TORIRSSERVER_REV=osrs243`.

### Creating a world

A world is made by a tool in the parent repo, never by hand
(`docs/PACK_REVCONFIG.md`, "Creating a world"):

```sh
python3 tools/revconfig_new.py new <name> --revision osrs243   # a world over the cache
python3 tools/revconfig_new.py new-from <name> --from torirs   # a copy of a world's pack files
python3 tools/revconfig_new.py list                            # every world and its id headroom
```

### Reading records from a tool

A tool reads a revision's or a world's records through its lists, never by walking
folders: `tools/home_blocks.py` (`records`, `revision_text`, `listed`) and
`tools/config_text.py` (`revision_text`, `read_db`) in the parent. They read a
`server_param` line as the record's param.

### Five kinds are decoded into something readable

| kind | form |
|---|---|
| `maps/<rev>/*.jm2` | LostCity's map format — `==== MAP ====` tiles, `==== LOC ====` scenery |
| `worldmap/areas/<rev>/*.wma`, `*.wmc` | world map areas and their composite region lists |
| `interfaces/<rev>/*.if` | one `[com_<id>]` block per component |
| `textures/<rev>/*.texture` | a text record (an OldSchool texture is a record, not a bitmap) |
| `scripts/<rev>/*.cs2` | decompiled CS2 source |
| `sprites/<rev>/<name>/*.bmp` | images, with `pack.meta` for palette and geometry |

Everything else keeps its cache-native payload. A record a decoder cannot handle
falls back to its raw form under a different extension (`.bin`, `.cs2b`). A script
has one form, never two: `<id>.cs2` only for a script proved to compile back,
`<id>.cs2b` otherwise.

### Names are the cache's own

An OldSchool cache ships table 24, the gameval index: the content team's names for
objs, npcs, locs, seqs, spotanims, invs, varps, varbits and db rows/tables. Where the
cache names a record, that name wins (npc 3254 is `guard1`); where it names nothing,
the record is `<type>_<id>`. Unpacking a cache again does not rename anything already
named: names are what scripts are written against. A var's name carries its kind
(`varp_`, `varbit_`, `varc_`); its id is the cache's table's
(`configs/<rev>/all.<kind>.compack`) or our name table's. A world's names for its own
records are in `configs/<world>/` and `pack/<world>/`.

### What round-trips

`cachepack verify` measures the config text against the cache in front of you; the
text layer loses nothing the library's own codecs do not. Assets: unpack -> pack ->
unpack returns the tree byte-identical except decompiled clientscripts, which
re-encode to equivalent bytecode. The labelled revisions' clients are checked
group by group against Jagex's caches (rule 2).

## `server/` — the server's half

| Path | What it is |
|---|---|
| `server/scripts/<rev or world>/**/scripts/*.rs2` | RuneScript server scripts |
| `server/scripts/<rev or world>/**/configs/*.spawn` | npc and obj spawns, per map square |
| `server/scripts/<rev or world>/**/configs/*.<type>` | whole records (`.npc`, `.loc`, `.varp`, `.enum`, `.param`, ...) and `.constant` |
| `server/scripts/build_<world>/` | a world's compiled scripts (build output) |

`TORIRSSERVER_CONTENT_DIR=<dir>` overrides the tree the build reads; the default is
`OSRS-Content/osrs-content` relative to the parent repo's root. See
`docs/PACK_REVCONFIG.md` and `docs/torirs_server_content.md` in the parent repo.

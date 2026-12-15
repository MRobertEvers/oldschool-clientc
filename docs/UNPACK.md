# `_unpack`: introducing a new Jagex cache

The owner's rules: "For introducing a new cache from jagex, that is where the
'all.X' from 'unpacking' comes from. Adopt the '_unpack' process that LostCity
server does." and "_unpack is just the raw dump".

**The dump is not kept by git** (the owner, 2026-12-15: "54k files should not stay
in _unpack. All files should have a home in the core folders. The _unpack files
shouldn't even be checked into git."). `server/scripts/<rev>/_unpack/` is ignored by
the content repository: every record of a committed revision has a home, no
committed `.packsources` names a dump (tools/check_world_files.py fails on one once
the dump is ignored), `cachepack organize` refuses a record resolved to `_unpack`
(`--allow-unpack` only for a mapping in progress, never for a commit), and what a
revision was unpacked from is written to the tracked `pack/<rev>/unpack.origin`.
A new revision's dump exists only in the working tree of whoever introduces it,
until its records have homes. Unlike LostCity, which keeps its `_unpack` in git.

This page is the step-by-step for a new revision (say `osrs244` over `osrs243`),
then the reference: the command, the exact form of what it writes, and the traps.

## What LostCity does (and what we copy)

LostCity's `engine/tools/unpack/config/Unpack.ts <revision>` reads the new cache
and the one the server currently builds, and for each config type:

- registers a placeholder `type_id` name in `content/pack/<type>.pack` for every
  id the pack file has no name for (existing names are never changed);
- writes `content/scripts/_unpack/<revision>/all.<type>` holding ONLY the records
  that are new in this cache;
- writes `all.<type>.merge` holding, for each record that CHANGED, a
  `// --------` line, the new block and the old block, for a person to merge into
  the record's home by hand.

A developer then renames records and moves them out of `_unpack` into the area or
feature folder they belong to (`content/scripts/<area>/configs/<x>.<type>`). What
is left in `_unpack/<rev>/` is what nobody has organized yet. The `.merge` files
are a review queue: none are committed.

Ours differs in four ways, all forced by our tree:

| | LostCity | ours |
|---|---|---|
| where | `scripts/_unpack/<rev>/all.<type>` | `server/scripts/<rev>/_unpack/all.<type>` (each revision's records live under its own `server/scripts/<rev>/`) |
| names for new ids | always `type_id` | the cache's own gameval name when it has one, else `<type>_<id>` |
| id tables | one `pack/<type>.pack` for the world | one per world and type, `pack/<world>/<type>.pack` (a revision is a world: `pack/osrs243/npc.pack`); each restates every name its world packs, and a new revision's starts as a copy of the previous one's |
| a revision's first dump | (none: LostCity is one world) | a full dump of every record, when a revision is unpacked on its own (osrs243 today) |

And one rule LostCity has by accident: our dump holds only what the cache states.
LostCity's block grows server keys once a developer edits it in place; ours stays
the raw dump, and a record that gets authored data is moved to a home first.

## Step by step: a new revision

Throughout, `T=OSRS-Content/osrs-content` (your own content worktree, never the
owner's checkout) and `cachepack=3rd/rscache/tools/cachepack/cachepack`.

1. **The cache.** Fetch it byte for byte (the openrs2 archive; see
   `tools/fetch_cache_osrs243.sh` for the shape) to `cache.osrs244/`. It is never
   edited.

2. **The codec.** The revision needs a table in the rscache registry
   (`3rd/rscache/src/revisions/tables/osrs244.c`, listed in
   `3rd/rscache/include/rscache_revs.h`), or every command says
   `Unknown revision profile: osrs244`. Start from the previous revision's table and
   change what Jagex changed (new opcodes, new fields). `cachepack verify --cache
   cache.osrs244 --rev osrs244 --src <scratch>` round-trips every record and
   reports what does not.

3. **Assets, first seen.** `python3 tools/content_assets.py --rev osrs244 --cache
   cache.osrs244 --content $T` files the models, maps, sprites, ... the new cache
   adds under `<kind>/osrs244/`, and writes `pack/osrs244/<n>_<index>.pack` whose
   lines name the earlier revision's file for every unchanged group.

4. **The config `_unpack`.**

   ```sh
   $cachepack unpack osrs244 cache.osrs244 cache.osrs243 --src $T
   ```

   The previous revision is the tree's own (`meta.ini`'s `rev_name`) unless you say
   `--previous-rev <rev>`. It writes, under `$T/server/scripts/osrs244/_unpack/`:

   - `all.<type>`: the records new in osrs244 (ids osrs243's cache does not hold);
   - `all.<type>.merge`: each record both caches hold whose dump block differs:
     `// --------`, the osrs244 block, the osrs243 block;
   - `all.<type>.removed`: `id=name` of each record osrs243 had and osrs244 drops;

   and a file is written only when it has something in it. It also writes the
   revision's id table, `pack/osrs244/<type>.pack` (osrs243's names for every id
   osrs244 still holds, plus a name for every new id: the cache's gameval name,
   else `<type>_<id>`), comparing against osrs243's `pack/osrs243/<type>.pack`, and the
   stored opcode order of every record (`configs/osrs244/all.<type>.order`, which
   moves beside the id table with it). The run prints, per type, `N new, N
   changed, N removed`.

5. **Names.** The unpack never renames an id that has a name. Where Jagex renamed
   one (a gameval that changed for the same id), or a placeholder should get a real
   name, rename it in the id table AND in every file that names it (scripts,
   records, lists) in one change. `tools/cache_upgrade_names.py` does the
   three-way merge of whole name tables (base = the old cache's names, theirs =
   the new cache's) when many moved at once.

6. **Changed records (`.merge`).** For each pair: find the record's home (the
   feature file that states it, or osrs243's `_unpack/all.<type>`). A config file
   is an asset: osrs244 does not edit osrs243's file, it names its OWN copy
   ("if the config pack changes, the revision must re-author it with the desired
   changes"). Copy the home file to the same path under `server/scripts/osrs244/`,
   name the copy in place of the original in `pack/osrs244/<type>.packsources`
   (`tools/new_revision_scripts.py` does this copy-and-swap for scripts and
   spawns), and change the copy's block to the new keys, keeping its authored
   server keys. A record that still lives in osrs243's `_unpack/all.<type>`: move
   it to a home of osrs243 first (a no-op for osrs243's build), then copy as
   above. Delete the `.merge` file when every pair is done; no build reads it.

7. **New records (`all.<type>`).** While you work, the new revision's
   `pack/osrs244/<type>.packsources` names `server/scripts/osrs244/_unpack/all.<type>`
   (in your working tree only: git does not keep it). Every one must get a home
   before anything is committed (an area, quest, minigame or skill folder; the
   mapping and `tools/organize_unpack.py` build the evidence and the classifier
   batches, `tools/organize_apply.py resolve --require-homes` must report 0 in
   `_unpack`, and `cachepack organize` moves them: docs/ORGANIZE.md). Nothing is
   ever added to a block in `_unpack`.

8. **Removed records (`.removed`).** osrs244's lists must not name a file that
   states one: copy the home as in step 6 without that block. Scripts that name it
   fail to compile, which is the list of what to change. Delete `.removed` when
   done.

9. **Check the dump is still the raw dump.** Re-run the unpack with the
   revision's own list:

   ```sh
   $cachepack unpack osrs244 cache.osrs244 cache.osrs243 --src $T \
       --organized $T/pack/osrs244/<type>.packsources
   git -C OSRS-Content status --short     # nothing: the dump regenerates exactly
   ```

   With every record homed it writes no `all.<type>` at all: that is the check that
   nothing was left behind. (While records are still in the dump:) a record a listed
   file (other than the dump itself) states is left out, so the
   regenerated `all.<type>` equals what organize left, byte for byte. Any
   difference is an edit made inside `_unpack`, or a record moved without being
   listed.

10. **Build.** The revision's exact build must give the cache's own bytes for every
    group the tree did not change on purpose (`cachepack exact --cache
    cache.osrs244 --revconfig $T/pack/osrs244/pack_revconfig_osrs244.ini`), and the
    worlds that move to osrs244 build and boot.

## A revision unpacked on its own (the base revision)

```sh
$cachepack unpack osrs243 cache.osrs243 --src $T
```

writes `server/scripts/osrs243/_unpack/all.<type>` with EVERY record of the cache
(minus those `--organized` lists name), the id table only if an id lacked a name,
and the stored order. On cache.osrs243 at content c026e9a4a7 (before every record
had a home): 197,622 records in 20 files, 3.8 s on Linux; each file was byte for
byte the old export `configs/osrs243/all.<type>` without its header comment; the
`.order` files and the id tables come out unchanged. On today's tree, with every
`.packsources` given as `--organized`, it writes no `all.<type>` at all.

## The command

```
cachepack unpack <rev> <cache> [<previous cache> [--previous-rev <rev>]] --src <content root>
                 [--types a,b] [--organized <packsources>]... [--redump] [--warn N]
```

- `<rev>` names the revision: its codec (the rscache registry), its folders
  (`server/scripts/<rev>/`, its id table and order file), whatever revision the
  tree's `meta.ini` names. `meta.ini` is not written.
- With `<previous cache>`: the comparison (only new records, `.merge`,
  `.removed`). The previous cache's records are decoded with the previous
  revision's codec; both blocks are spelled with `<rev>`'s names, so a pair differs
  only where the records do. `--previous-rev` defaults to `meta.ini`'s `rev_name`.
- `--organized FILE` (repeatable): a `<type>.packsources` list (paths from the
  content root; `//`, `;`, `#` comment lines). Every listed file except the dump
  itself is read for its `[name]` headers only; a record named there is left out
  of `all.<type>` (by type: the file's extension says which).
- `--types`: only these config types.
- `--redump`: replace a dump that was made from something else (refusal (b)
  below), on purpose.
- Writes NOTHING else: no `configs/<rev>/all.<type>` export, no server pack, no
  assets, no gamevals, no raw groups, no `meta.ini`. The flag form
  `cachepack unpack --cache DIR --rev NAME --src DIR [--compare DIR]` is the old
  whole-tree export into a scratch folder (used by `tools/content_assets.py` and
  `tools/pack_client_records_compare.py`), unchanged. `tools/cache_upgrade.py`, which
  patched a tree through that export, refuses an organized tree: a new cache comes in
  by the steps above.

## The form of `_unpack/all.<type>`

Agreed with the packer (package pk), which reads it as records like any other
file; its regeneration proof diffs it byte for byte, so any change to this form,
to cp_text.c's escaping or to the key order is announced first.

- One file per config type: underlay overlay idk inv loc enum npc obj param seq
  spotanim varbit varp varc hitsplat healthbar struct mapelement dbrow dbtable.
- No header, no comment: blocks only. LF line endings on every platform (the file
  is written binary). Blocks in ascending id order; the id is not in the block (the
  id table has it).
- A block: `[name]`, then EVERY key of the type, then one blank line (the
  owner: "There should be no absent fields. Our policy is to explicitly state"):
  - each client key: the cache's value, or `key=default` where the cache states
    nothing (a list stated with no entries is `key=empty`), exactly as the
    export (`configs/<rev>/all.<type>`) writes it, without its header;
  - each server field: the value in the revision's server-field table,
    `pack/<rev>/<type>.serverfields` (one `key=value` per field, a field the
    register spells as a param as `param=<name>,<value>`; the one-shot
    generator's common values, server_fields.generated.<type>, retired into
    it). A table param joins the record's param map where its params are,
    replacing a `param=default` marker, and never overrides a param the cache
    stores. A revision with no table states each server field `key=default`.
  A block that would leave a field of the type unstated is not written (the run
  fails naming the record): the table must state every server field. A record
  whose server fields differ from the table's carries authored data and lives
  in a home with every field stated, not in the dump.
- Key order: `name`, `desc`; then `model*`, `shape*`, `head*`; then `recol*`,
  `retex*`; then every other key in the decoder's order (cp_unpack.c `reorder`).
- Values: cp_text.c's escaping (`\default` / `\empty` for a string that IS a
  marker, `\n`, `\r`, `/\/` for `//`, a leading `\[`, a trailing `\ `). Text is the
  cache's bytes (Latin-1 strings stay Latin-1).
- Names, in the block header and in every value that names another record: the
  revision's id table; for an id it lacks, the cache's gameval name (uniquified),
  else `<type>_<id>`. A component is spelled `interface:child` with the child's
  name from the revision's `interfaces/<file>.compack` where the tree names it
  (`combat_interface:style_slot_0`), else the cache's. No table line is ever
  written for an id the cache does not hold (a value that names a missing record
  keeps its placeholder spelling and the run says how many).

`.merge`: for each changed record, `// --------`, then the new block, then the old
block, each in the form above. `.removed`: `id=name` per line, the name the
previous revision's table gave it.

A file with nothing in it is not written, and a stale one from an earlier run is
deleted: a run leaves exactly what a first run would.

`_unpack/.unpacked` records what the folder's dump was made from:

```
// What this folder's dump was made from (cachepack unpack, docs/UNPACK.md).
// Tool state, not a record: no pack list names it and no build reads it.
rev = osrs243
cache = 253905880 956c7122
previous = none
```

(`cache` is the dat2's size and crc32; `previous` is `<rev> <size> <crc32>` for a
comparison.) It holds nothing authored or generated about a record, nothing that
varies between two runs of one command, and no list names it, so the folder's
records are still the raw dump. The same text is written to `pack/<rev>/unpack.origin`,
which IS committed (the dump folder is not); `.unpacked` stays beside a local dump
for refusal (b).

## Refusals

Before writing or deleting anything, a run stops with one sentence when:

- **(a)** the previous cache is the same cache as the one unpacked (same dat2
  bytes, whatever the path): a revision is compared against the revision it is
  introduced over, never itself. Nothing overrides this.
- **(b)** the folder's `.unpacked` says its dump was made from something else
  (another cache, another previous revision, a full dump where this run is a
  comparison or the other way round), or this run is a comparison and the folder
  holds a dump with no `.unpacked`. `--redump` replaces it on purpose.
- **(c)** no `--organized` was given and the revision's
  `pack/<rev>/<type>.packsources` names a file outside `_unpack` (organized
  records): the dump would state those records a second time. Pass the list as
  `--organized`.

## Proofs (tools/test_unpack_dump.py, `make -C src test-unpack-dump`, fast tier)

Two tiny caches packed from text in a scratch folder (no Jagex cache):

1. a full dump states exactly the cache's keys in the form above; a second run
   writes identical files;
2. a cache whose records are all unchanged (a different cache: the same npcs plus
   an inv), compared with the previous one, writes no dump file at all (`0 new,
   0 changed, 0 removed`); a cache against itself, or against a byte copy of
   itself, is refused (a);
3. a cache with one record added and one changed gives exactly that record in
   `all.npc` (under its placeholder name, added to the new revision's table, which
   carries the previous one's names) and exactly that change in `.merge`;

plus `.removed`, no table line for an absent id, `--organized` leaving records out
and deleting a dump with nothing left, a missing listed file failing, and each
refusal ((a) twice, (b) four ways and `--redump`, (c)) changing nothing on disk.
On the real cache (cache.osrs243): unpack twice = identical (`diff -r`); against
itself = refused, nothing changed; the full dump = the old export minus its
default lines and header, type by type.

## Traps

- `--redump` is the one way past (b), and a comparison over a full dump deletes
  that dump's `all.<type>` files (a comparison writes new records only). Use it
  for a deliberate re-dump, then check `git status`.
- The revision's codec must exist before anything else (step 2).
- The Windows checkout is CRLF (`core.autocrlf=true`); the dump is written LF and
  git stores LF, so `git status` shows no change, but a byte compare against the
  checked-out file on Windows does. Compare in the WSL LF clone.
- A placeholder name (`npc_14872`) is a real name until renamed: scripts can use it,
  and renaming later means every reference too (step 5).
- The id table and the order file are reached through one function each
  (`cp_config_member_index`, `cp_order_path`); when they move to
  `pack/<rev>/<type>.pack` / `.order` this tool follows without change.

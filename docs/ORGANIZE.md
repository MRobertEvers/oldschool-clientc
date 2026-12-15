# Organize: a revision's records whole, in their homes

The owner's rules: records are authored WHOLE in area/feature files (LostCity's
layout), every field stated ("There should be no absent fields. Our policy is to
explicitly state"); `server/scripts/<rev>/_unpack/all.<type>` is only the raw dump
of the Jagex cache (docs/UNPACK.md). Organize is the step that gets a revision
there from the old layering (the export `configs/<rev>/all.<type>`, server
sections in feature files, generated layers), and keeps working as the mapping
grows.

Two tools, run in this order.

## 1. The mapping, resolved: `tools/organize_apply.py resolve`

```sh
python3 tools/organize_apply.py resolve --content <tree> --rev osrs243 \
    --out tools/organize_data/resolved.tsv [--folder-renames <tsv>]
```

Reads the whole mapping of `tools/organize_data/` and the revision's lists, and
writes ONE table, `type id name home source`, a line per record the revision's
lists state. Its docstring has the precedence and every check; in short: an
override of its own round, then the record's one feature file in the tree (the
area file over an aspect file), then the answer, then rules.tsv, then a fallback
home for a record that cannot stay in the dump, else `_unpack`. Folder spellings
(`area_spellings.tsv`) apply last, to mapping homes only, and never make a second
folder for a place the tree already has under the old spelling. `--mapping none`
gives the table of a revision with no mapping (osrs1: every record keeps its tree
file or stays in the dump). Re-run it whenever the mapping or the tree changes;
`make -C src test-organize-apply` holds its rules.

## 2. The move: `cachepack organize`

```sh
cachepack organize <tree>/pack/<world>/pack_revconfig_<world>.ini \
    --resolved tools/organize_data/resolved.tsv --missed=keep|standard \
    [--dry-run <dir>] [--report <dir>] [--scripts-dir <dir>]
```

- Opens the world as its exact build does and merges each config type exactly as
  the build merges it, from the files of the world's lists that are its
  REVISION's (`configs/<rev>/`, `server/scripts/<rev>/`). A world's own files are
  never touched.
- Writes each record WHOLE to its home: the merged lines in merged order, every
  client key (`key=default` where unstated), every server field. A record whose
  home is `_unpack` is written as its dump block (`cachepack unpack`'s own code),
  and only when that block says what the merged record says; otherwise it is an
  error naming the difference (the record carries data and needs a home).
- Comments: a run directly above a key line belongs to that key; one directly
  below a record's last line (then a blank line) to the record's end; any other
  run after the first header to the next header (its lead); runs before the first
  header that a blank line follows are the file's header. A kept line keeps its
  trailing `// comment`; a dropped line's becomes a comment above its key. Each is
  written once per record and place. The dump holds none: a comment of a record
  whose home is the dump is reported.
- The six PARKED contradictions (`pack/<rev>/server_client_keys.txt`): the home
  block holds the cache's value, and `<home>.parked.<type>` the server's (rank 3
  over the home, as the server section was over the export), until the owner rules.
- `--missed`: a record that leaves a server field the revision's table
  (`pack/<rev>/<type>.serverfields`) states unstated (`key=default` or no line).
  `keep` writes today's lines (listed in `organize.missed.tsv` as exceptions to
  the no-absent-fields rule); `standard` writes the table's value, like every other
  record (behaviour changes where the engine seeded something else: the checker
  lists them). Without the switch the command refuses.
- Lists: every world whose `<type>.packsources` names the same files of the
  revision gets the revision's new files (homes, parked files, the dump) in their
  place; its own lines stay. A world naming another set of the revision's files is
  an error (it overrides by naming its own copy: step 5).
- Never drops a line silently: every non-blank line of every file it read is
  written, or listed in `organize.lines.tsv` (`file:line`, why: superseded by the
  merge, restated with the same value, a comment kept once, a comment of a dump
  record, the header of a file it deletes). Files left with no record are deleted
  (`organize.deleted`).
- A real run stages everything under `<report>/stage` first and moves it into the
  tree only when every type organized. `--dry-run DIR` writes the same files under
  `DIR/tree/` and the reports into DIR, and touches nothing else. A second run on
  its own output changes nothing.
- `--scripts-dir`: where sscompile wrote the world's `scripts.pack` (the pack
  revconfig names it; a world's scripts are compiled outside the tree).

## What the packer does with an organized type

A type is ORGANIZED in a world when its list names no export
(`configs/<rev>/all.<type>`). Then every file under `server/scripts/<rev>/` is the
revision's layer, rank 0 (a `.parked.` file rank 3), each record stated once; the
labelled revision's pure client takes the revision's records from the ids in
`pack/<rev>/client.crcs` (the homes hold the server's own records too). The old
layering still applies to a type that is not organized, so a tree can be
organized type by type and world by world.

`pack/<rev>/client.crcs` is written by `cachepack unpack <rev> <cache>`: per group
of the cache's config index, the crc32 of its stored container and the record ids
it holds. The revision's OWN build (the world named for its revision) checks its
packed config groups against it and fails naming the group; `cachepack unpack
--organized` names the home block (`file:line`) whose client key says other than
the cache.

## Applying it to the content (part 2)

1. Commit the serverfields tables (`pack/osrs243/<type>.serverfields`).
2. `organize_apply.py resolve` (osrs243; osrs1 with `--mapping none`).
3. `cachepack organize` the revision's world first, then each world over it
   (`--scripts-dir` for a world whose scripts compile outside the tree), with the
   owner's `--missed` choice.
4. `cachepack unpack <rev> <cache> --src <tree> --organized pack/<rev>/<type>.packsources...`
   (every list): writes client.crcs and must leave `_unpack` byte for byte as
   organize wrote it (osrs1's `all.enum`: the old export spells 19 component values
   as numbers, the unpack by name; commit the unpack's).
5. Build every world; clients identical, the behaviour checker zero.
6. What still reads the export (fix before or with the content commit):
   sscompile's varbit bases (`ssc_symbols.c` reads only `configs/<rev>/all.varbit`),
   the content staleness checks (`check-content-staleness`: their generators read
   the export and the generated files organize folds), the editor's readers
   (`editor_vars.c`, `torirs_maped_accounts.c`, `torirs_maped_catalog.c`,
   `torirs_maped_links.c`).

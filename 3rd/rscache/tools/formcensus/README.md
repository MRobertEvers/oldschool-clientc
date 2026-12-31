# formcensus — every real record, old build against new

One line per record of a real cache, printed by the same source compiled
against two trees of rscache, so `diff` names every record the two decode or
encode differently.

```
<type> <id> size=<bytes> dec=<ok|fail> cons=<consumed|-> dh=<decode hash|-> eh=<encode hash|-> ew=<bytes written|-> ex=<re-encode == source>
```

Types: every opcode-stream config type through `RSCache_OpcodeCodec` (obj npc
loc seq spotanim idk underlay overlay enum struct param mapelement dbrow
dbtable varbit varp varc inv hitsplat healthbar; `--types config` is all of
them), `bas` (RS2), `model`, `mapterrain`, `maplocs`, `component`,
`clientscript`, `sound`, `song`, `jingle`, `patch`. `dh` hashes a dump of the
decoded struct for model, terrain, locs, song and patch; elsewhere `eh` (the
re-encoded bytes) stands for the decode. An encoder that asserts on a record
prints `ew=-1` and the census carries on.

One-record-per-archive types (model, clientscript, sound, music) take file 0
when the archive is a group: 239+ sound effects pair the synth program with a
BCV sample. A sample-only archive prints `sampleblob`; a pre-237 locs square
with no XTEA key prints `nokey`. `cons=-` means the type has no consumption
measure (models, clientscripts, songs, locs).

The current tree is told apart by `src/forms/parts/opstream.h`; the few API
renames (profile-taking model decode, clientscript trailer forms, the BAS
profile encoder) are `#if CENSUS_NEW`.

## Old against new

```sh
# a pre-forms tree, built with its own tools objects
git worktree add --detach /tmp/fc/old 2ca10299
make -C /tmp/fc/old/3rd/rscache/tools cachepack
make -C 3rd/rscache/tools cachepack
make -C 3rd/rscache/tools/formcensus RSCACHE=/tmp/fc/old/3rd/rscache OUT=/tmp/fc/fc_old
make -C 3rd/rscache/tools/formcensus OUT=/tmp/fc/fc_new

/tmp/fc/fc_old --cache cache.osrs239 --rev osrs239 > old.txt
/tmp/fc/fc_new --cache cache.osrs239 --rev osrs239 > new.txt
diff old.txt new.txt                      # empty: every record decodes and encodes alike
/tmp/fc/fc_new --cache cache.osrs239 --rev osrs239 --dump loc:43   # hex of one record
```

Name the same layout on both sides: before the tables, "osrs184" meant the
Kronos profile, so compare old `osrs184` with new `osrs184_kronos`.

## Does each record fit the form its table names?

Current tree only.

```sh
fc_new --cache cache.osrs239 --rev osrs239 --forms | grep '^form '
fc_new --cache cache.osrs239 --rev osrs239 --allforms 2>/dev/null | grep '^allforms'
```

`--forms` decodes every record of every type whose table names an
opcode-stream form (obj npc loc seq bas idk hitsplat underlay overlay
spotanim) with that form through `RSCache_OpStreamDecode`, the form's
`unknown` hook wrapped so an unlisted code is counted even when the hook skips
it: `fit=1` is "ended on its terminator at its last byte, no unlisted code, no
short read". It also prints, per model, the form and provenance (faceZ gate,
tail bytes, OB3 version byte), per terrain square the bytes after the tile
stream, and per component whether IF1/IF3 consumed the file.

`--allforms` tries every form any table names for a type on this cache's
records and prints how many fit (`*` marks the table's own). The table's form
must fit 100%; an earlier form that also fits 100% means the cache does not
prove that boundary.

## Corpus

`cache.osrs<N>` from OpenRS2 (`tools/fetch_cache_osrs.sh <N>`), the newest
live dump of each build, keys saved as `xteas.json` below 237.

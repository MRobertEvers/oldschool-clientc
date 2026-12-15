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
    --resolved tools/organize_data/resolved.tsv --missed=effective --effective <tsv> \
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
  `effective` (the policy the apply uses) writes the value the engine EFFECTIVELY
  has for it today, from `--effective <tsv>` (below): nothing invented, nothing of
  the cache's lost; a missed field the file gives no line is an error. `keep`
  writes today's lines (listed in `organize.missed.tsv` as exceptions to the
  no-absent-fields rule); `standard` writes the table's value, like every other
  record (it loses cache-derived data: an obj's requirement params, npc params).
  Without the switch the command refuses. Under `effective` and `standard` a
  record the fallback homed only for its absent fields stays in the dump when its
  block then says what the dump says.

### The effective values: `tools/organize_apply.py effective`

```sh
python3 tools/organize_apply.py effective --content <tree> --rev osrs243 \
    --dump <the behaviour checker's a.dump of the revision's build> \
    --missed <organize.missed.tsv of a --missed=keep dry run> --out effective.tsv
```

One row per line to write, `type name field line why`. The value is read from
what the engine holds (the checker's dump, src/torirsserver/test/
servcache_semantic.c: the npc def, the params as the script ops answer them, the
obj requirements, the varp and inv defs) and spelled in the register's words
(fields/<type>.ini `values`, the id tables' names). Where today's raw value has
no word, the word that BEHAVES the same is written and `why` names the engine
code: an npc's facing -1 spawns south (npc_spawn); an unset healthbar is the bar
of the npc's size (npc_headbar_id); an unstated defaultmode is the one its radius
derives (ToriRSServer_WorldNpcDefaultMode); a -1 anim is `null`; a param with no
row is its declared default (what npc_param/oc_param answer); the npc def's
damagetype field has no reader (npc_param's answer is kept). An npc that had no
def gets one (every field stated makes a band): its cache bonuses and attack
rate are then seeded like every other npc's (`gains a def`).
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

## Applying it to the content (part 2): the runbook

Proven by dry runs (package pk4, content 9f87b8d9d1): every world built from
the organized tree has its client byte for byte the base's, and the behaviour
checker's differences are exactly the list in "What the checker shows" below.
`W` is a scratch folder outside the tree; `T` the content worktree being
organized (a branch of its own, never the owner's checkout); every command runs
from the repository root, in WSL or on Linux (a Windows tree organizes the same,
but the proof builds ran in WSL).

**0. Before you start.**
- The code is merged: `cachepack organize --missed=effective`,
  `tools/organize_apply.py effective`, sscompile reading varbit.packsources,
  tools/home_blocks.py and the generators on it.
- The editor no longer reads the export or the generated files: every row of
  package ew's `AFTER_ORGANIZE.md` (scratch `impl/wp_ew/`) that is not marked
  step 5 is done, or the editor's record panels open the wrong files after
  step 7. The editor server's Submit must also recompile scripts when a
  `.varbit` file or `varbit.packsources` changes (torirspack_submit.c, the
  `trusted_scripts_same` test beside `.varp` / `varp.packsources`).
- `cache.osrs243` and `cache.osrs1` are at the repository root.

**1. Build the base and keep it.** From `T` as it is (`make -C src
torirsserver-servcache-world WORLD=<w>` per world, or the four steps of its
recipe): keep each world's pair (`client/`, `server/`) in `W/base/<w>`. Then the
checker's dump of the revision's own pair:

```sh
make -C src servcache-semantic
TORIRSSERVER_SERVER_REVCONFIG=$T/pack/osrs243/server_revconfig_osrs243.ini \
  python3 tools/servcache_semantic_check.py W/base/osrs243 W/base/osrs243 \
  --content $T --out W/sem_base       # 0 differences; W/sem_base/a.dump is the dump
```

**2. The content changes the code needs, as their own content commit.**
- `server/scripts/torirs_extras/curses/configs/curses.varp`, block
  `[varp_torirs_prayer_curses_0]`: `wholewrite=allow` with the comment
  "curses.varbit lays varbit_torirs_prayer_allactive_curses (bits 0-19) over this
  varp for the prayer clientscripts, so it is a carrier; every write here is
  curse_set's setbit/clearbit of one curse's own bit". sscompile now reads the
  world's own `.varbit` files (varbit.packsources), so `curses.rs2:44` is a whole
  write of a carrier and torirs_extras does not compile without it. Before, the
  compiler never saw that varbit (3,060 carrier varps; 3,062 with it).
- The serverfields tables: `pack/osrs243/{loc,npc,obj,varp,inv}.serverfields`
  (scratch `impl/wp_pk2/tables/`).
- Rebuild torirs_extras: its server differs from the base only in varp 6273's
  `wholewrite` (the checker: `varp 6273 ww 0 -> 1`).

**3. Resolve the mapping** (commit the tables with the code if they changed):

```sh
python3 tools/organize_apply.py resolve --content $T --rev osrs243 --out tools/organize_data/resolved.tsv
python3 tools/organize_apply.py resolve --content $T --rev osrs1 --mapping none --out W/resolved.osrs1.tsv
```

Both must end `0 problem(s)`. On content 9f87b8d9d1 the osrs243 table is the one
committed (207,422 records).

**4. The missed records and their effective values.** A `--missed=keep` dry run
names them, the base dump gives their values:

```sh
3rd/rscache/tools/cachepack/cachepack organize $T/pack/osrs243/pack_revconfig_osrs243.ini \
  --resolved tools/organize_data/resolved.tsv --missed=keep --dry-run W/keep
python3 tools/organize_apply.py effective --content $T --rev osrs243 \
  --dump W/sem_base/a.dump --missed W/keep/organize.missed.tsv --out W/effective.tsv
```

Expect 4,442 records (loc 1,799, obj 1,330, npc 777, varp 493, inv 43), 65,813
lines, 545 npcs that gain a def, `0 problem(s)`.

**5. Organize, the revision first, then each world over it.** A world whose
scripts compile outside the tree needs them first (`make -C src
torirsserver-scripts-<w> WORLD_SCRIPTS_OUT=W/scripts_<w>`):

```sh
for w in osrs243 torirs torirs_extras; do
  3rd/rscache/tools/cachepack/cachepack organize $T/pack/$w/pack_revconfig_$w.ini \
    --resolved tools/organize_data/resolved.tsv --missed=effective --effective W/effective.tsv \
    --report W/report_$w $( [ $w = osrs243 ] || echo --scripts-dir W/scripts_$w )
done
3rd/rscache/tools/cachepack/cachepack organize $T/pack/osrs1/pack_revconfig_osrs1.ini \
  --resolved W/resolved.osrs1.tsv --missed=effective --effective W/effective.tsv --report W/report_osrs1
```

Each must end `0 error(s)`; no `*.parked.*` file may appear (the parked list is
empty). osrs243 writes 6,266 files (4,943 new) and deletes 46; the two worlds
write the same files again (nothing changes: they follow the revision); osrs1
writes 16 and deletes 14. Read `W/report_*/organize.lines.tsv`: every line not
written is there with its reason.

**5b. The worlds' own records** (`tools/organize_worlds.py`): a world's record
of its own written in layers (its client keys in `configs/<world>/`, a
generated layer, its server fields in a feature file) becomes ONE block in its
`configs/<world>/` file, exactly what the packer merged; emptied server and
generated files are deleted and taken out of every list. A param the client
layer stated stays `param`; a param only a server or generated layer stated
becomes `server_param` (below), so the world's client stays the same bytes; a
block whose client layer had no param line states `param=default`. Where the
client and the server disagree today (a param with two values, a client field
a server layer states otherwise) the tool writes nothing and lists each, to be
settled by hand:

```sh
python3 tools/organize_worlds.py --content $T --world torirs
python3 tools/organize_worlds.py --content $T --world torirs_extras
python3 tools/organize_worlds.py --content $T --world torirs_extras --check   # 0 split
```

The apply (content 36cd3172ff) made 56 records whole with the rule of the day
(only those whose server layers stated nothing a client could hold); the other
97 (torirs 3, torirs_extras 94) were made whole with `server_param` after two
disagreements were settled with the server's values (rs2012_obj_24338
`attackrate` 5, rs2012_obj_24339 `rangeattack` 0). A second run changes nothing.

### The server's own params: `server_param`

`param=<name>,<value>` is cache data: packed into the client and the server.
`server_param=<name>,<value>` is the same param for the SERVER only ("The client
and server should never disagree. The server may have additional fields."): the
server's record holds it exactly as a `param` line (one param table for the
engine and the scripts), and no client body ever carries it. It merges by param
name like `param`; one name stated both ways in a record is refused, naming the
record. An unknown name or a wrong value type is the same error as for `param`.
Since part 4 the rule has no exception (the owner: "Yes the server only param
lines become server_param"): every `param=` line of a record is in that world's
client cache, and the packer refuses the others at file:line: a server-only
param (a bare name of the world's `param.names`) stated `param` ("is server
only: write server_param"), and, for a labelled revision, a Jagex param the
record's `.order` row does not list in `249[...]` ("Jagex's cache does not state
it on this record: write server_param"). The row is no longer a filter; it is
the cache's stored order and this check.
`param=default` keeps saying the client gets no params, so a block whose params
are all the server's states `param=default` beside its `server_param` lines;
there is no `server_param=default`. The key is declared in the packer's list-key
handling (cachepack.h `CP_KEY_SERVER_PARAM`, cp_merge.c), not in
`fields/<type>.ini`: a register field is a required server key, which would put
a marker on every record. It works for every type that carries params (npc,
obj, loc, inv, struct, ...). The editor's Record panel shows its rows as
`server_param:<name>`; `make -C src test-server-param` holds the rule.

**6. Regenerate the dump from the cache** (it writes `client.crcs` and checks
every home block's client keys against the cache):

```sh
for rev in osrs243 osrs1; do
  cp -a $T/server/scripts/$rev/_unpack W/unpack_by_organize_$rev
  3rd/rscache/tools/cachepack/cachepack unpack $rev cache.$rev --src $T \
    $(for f in $T/pack/$rev/*.packsources; do case $f in */script.*|*/spawn.*) ;; *) echo --organized $f;; esac; done)
  diff -r W/unpack_by_organize_$rev $T/server/scripts/$rev/_unpack
done
```

`0 value differences` each; osrs243's dump the same bytes as organize's; osrs1's
differs in `all.enum` only (the old export spells 19 component values as numbers,
the unpack by name): commit the unpack's.

**7. Build every world from `T` and check.** The recipes as they are, the
staleness checks included (`make -C src check-content-staleness` must pass: its
generators read the lists and update their home blocks in place since package
pk4). Then, per world, `tools/servcache_semantic_check.py W/base/<w> <new pair>`
(the explained list: scratch `impl/wp_pk4/explain.py` sorts every difference
into the rows below and names any other UNEXPECTED). Expected:
- clients: all four byte-identical to the base;
- servers: osrs1 differs in 32/4 (the inputs list) and its reference table only;
  osrs243, torirs, torirs_extras in 2/5, 2/6, 2/9, 2/10, 2/16 (inv, loc, npc,
  obj, varp: the bands now state every field), 32/4 and 255/2, 255/32;
- the checker: exactly the list below.

Every world's from-nothing build and a session's first build (`maped-run-build`
on osrs243, `maped-world-pair` on torirs) open no `configs/<rev>/all.<type>` and
no `*.generated.<type>` file (an LD_PRELOAD open trace: scratch
`impl/wp_pk5/opentrace.c`, `seed.sh`). The `.compack` and `.order` files beside
the export stay until step 5 of the content plan.

**8. Commit, in this order, on the content branch:** step 2's changes; then the
organized tree (homes, deleted files, rewritten `.packsources`, `_unpack`,
`client.crcs`, the worlds' whole records of step 5b) as ONE commit naming this
runbook. Then the code repository's
pointer, with resolved.tsv if it changed. Never a half-organized tree: a world
whose list names no export but whose homes are missing does not build.

**9. Afterwards**: `make -C src check-maped` on Linux and Windows; the devstore
serve tests; the slow live e2e targets (the editor reads homes now).

### What the checker shows (content 9f87b8d9d1; the same in osrs243, torirs and torirs_extras)

Each line names the field, how the checker compares it, and why the difference
is not a change of behaviour, or that it is one:

| field | records | compared | what |
|---|---|---|---|
| npcdef `face` -1 -> 6 | 682 | raw | same behaviour: npc_spawn faces `facing < 0` south (6); the only reader |
| npcdef `hb` -2 -> the bar of the npc's size | 682 | raw | same behaviour: npc_headbar_id turns UNSET into healthbar_for_size(npc->size) |
| npcdef `mode` 0/0 -> 1/1 (678), 0/1 (2) | 680 | raw | same behaviour: an unstated mode is wander when (nomove ? 0 : wanderrange) > 0, else none |
| npcdef `dt` 2 -> 0 | 682 | raw | same behaviour: the def's damagetype is bound and never read; npc_param answers the declared default 0 as before |
| npcdef `bonus` | 16 | behaviour | accepted: the npc gains a def, so its cache bonuses are seeded (npc_def_seed_from_cache) |
| eparam npc 16777221 (attackrange) absent -> 1 | 681 | behaviour | real, unobserved: npc_param(attackrange) answers the engine's 1 instead of the declared 0; its only readers (elvarg.rs2, cox_minions.rs2, fightcave_selftest.rs2) ask their own npcs, none of these |
| varp 6273 `ww` 0 -> 1 (torirs_extras) | 1 | behaviour | step 2's content change |

loc, varp, inv and obj records: no difference. Every other field the checker
compares (the anims, the drop, the sounds, the attack rate, the xp multiplier,
the obj params and requirements) is the base's.

## Part 4: server_param everywhere (the runbook)

The owner's rule without exception: a record's `param=` line is in its world's
client cache; every other param line is `server_param=`. `tools/server_param_convert.py`
rewrites a tree to it, in place: (a) a server-only param (a bare name of
`pack/<rev>/param.names` or of a world root's `param.names`), (b) a labelled
revision's Jagex param its `.order` row does not list, (c) a param of a
revision record no client holds (`pack/<rev>/client.crcs`); a world's own Jagex
param stays `param` (its client carries it today). It keeps every line's
position, value and comment; states `param=default` where a block is left with
only server params (every key stated: the client gets none); converts
`pack/<rev>/*.serverfields`; and stops, writing nothing, on a record that would
state one name both ways or a world-only record stating a Jagex param.

Re-run it on any organized tree (pk6's second organize included), then prove:

```sh
# W: scratch; B: pairs of the tree BEFORE (scratch impl/wp_pk7/build.sh), T: the tree
python3 tools/server_param_convert.py --content $T --check            # what would change (exit 1)
python3 tools/server_param_convert.py --content $T --report W/counts.tsv
python3 tools/server_param_convert.py --content $T --check            # 0 change(s): idempotent
for rev in osrs243 osrs1; do                                           # the dumps: the writer agrees
  cp -a $T/server/scripts/$rev/_unpack W/u_$rev
  3rd/rscache/tools/cachepack/cachepack unpack $rev cache.$rev --src $T \
    $(for f in $T/pack/$rev/*.packsources; do case $f in */script.*|*/spawn.*) ;; *) echo --organized $f;; esac; done)
  diff -r W/u_$rev $T/server/scripts/$rev/_unpack                     # nothing but .unpacked
done
make -C src check-content-staleness TORIRSSERVER_CONTENT_DIR=$T
# the four worlds from nothing (the recipes' steps), then per world:
#   clients: 0 groups differ from B; osrs243 and osrs1 equal cache.osrs243 / cache.osrs1 in every group
#   servers: only 32/4 (the inputs manifest) and 255/32 differ
#   tools/servcache_semantic_check.py B/<w> <new pair>: 0 differences
```

On content 60953c828f (package pk7): 1,306,279 lines converted (osrs243 npc
190,320 (a) + 25,330 (b), obj 706,781, loc 383,627, struct 163; torirs loc 18,
obj 40; torirs_extras and osrs1 0; (c) 0), 96,831 `param=default` stated, 38
serverfields lines; 8.5 s; no stop. All four clients 0 groups differ, osrs243
0 of 121,692 and osrs1 0 of 39,799 against the official caches, servers 32/4
and 255/32 only, the checker 0 on all four; the dumps regenerated identical;
check-content-staleness passes; osrs243 from nothing 51 s (52 s before).

Commit the converted tree as ONE content commit, then the code's pin. The
packer refuses the old form, so code at or after the commit "server_param
everywhere" builds only converted content: merge them together.


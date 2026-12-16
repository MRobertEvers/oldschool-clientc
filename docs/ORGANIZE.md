# Organize: a revision's records whole, in their homes

## State now (content 3c20ae2bfa, integration 656c360414)

Parts 1-4 below are runbooks of what was done; they are kept as the record. The tree
today:

- Every record of osrs243 (207,422) and osrs1 (59,025) is authored whole in one
  home under `server/scripts/<rev>/<area or feature>/configs/`; a record no area or
  feature owns is in `general/configs/`, an empty one in `general/configs/empty.<type>`,
  an unused one in `general/configs/unused.<type>`.
- Every world's `pack/<world>/<type>.packsources` names its files; nothing is found by
  a folder scan. `spawn.packsources` is in load order and never re-sorted.
- There is no `configs/<rev>/all.<type>` export and no `.generated.<type>` layer.
  `server/scripts/<rev>/_unpack/` is an untracked working dump: `cachepack unpack`
  writes nothing into it on this tree, and fills it only while a new cache is being
  introduced (docs/UNPACK.md), until `cachepack organize` gives those records homes.
- A `param=` line is a param the world's client cache carries; a server-only param
  is `server_param=<name>,<value>`, and the packer refuses the wrong kind (part 4).
- The osrs1 and osrs243 clients built from the tree equal `cache.osrs1` and
  `cache.osrs243` in every archive and group.
- Tools read records through the lists (`tools/home_blocks.py`, `config_text.py`);
  the one-shot generators that wrote the old layers are retired. The reconcile scripts
  that produced the overrides are not kept; their TSVs are
  (`tools/organize_data/reconcile/README.md`).

### How far to trust osrs1's homes

Records with a name osrs243 also has take osrs243's home (the namesake rule) and are
as good as osrs243's. The rest of osrs1 (classifier answers, batches 0700-0772) is
measured by the held-out rows: 438 records the namesake rule homes were put in the
batches unmarked. The classifiers agreed with the rule on 350 of them (79.9%); the
answers that cite a name, stem, family or LostCity match were 83% right, the 145 that
cite none 74%. A held-out row is a NAMED record, the easy case; an unnamed osrs1
record has nothing to cite, so its home is right about 74% of the time or less. Read
the home of a classifier-placed, unnamed osrs1 record as a best guess, and move it
when its use says otherwise. (osrs243's round 4, by the same measure: 647 of 738
held-out answers agreed, 87.7%.)

## The owner's rules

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

The records the first rounds left in the dump (the owner, 2026-12-15: "54k files
should not stay in _unpack. All files should have a home in the core folders.")
are placed by `tools/organize_unpack.py build` from the ORGANIZED tree: it builds
who uses each dump record (config records by their typed values, server scripts,
clientscripts, interfaces, map squares, spawn files, the world map; a clientscript,
interface or unhomed record takes its folders from its own users, through any
chain) and writes `tools/organize_data/rules_unpack.tsv` (rules.tsv's format; each
rule applied only for a type where it gives the home records already have in at
least 90% of held-out cases), the classifier batches from 0500 (no `stay` there),
`rules_tables_proposed.tsv` (LostCity's filing of floors and identity kits, for the
owner) and the remainder (no name and no user). In resolve, a `rules_unpack.tsv`
line homes a record the rest of the mapping leaves in `_unpack`, a `stay` answer
included; a home `=<type>:<name>` follows that record (a cert or placeholder form
its item's file; a varbit with no user of its own the file of its varp's name,
`x.varp` -> `x.varbit`), resolved after every other record. Answers of batch 0500 on
are round 4 (`reconcile/overrides4.tsv`).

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
- There are no parked contradictions any more: the six of
  `pack/<rev>/server_client_keys.txt` went with the 18 server lines package ov's
  engine fixes made unnecessary, and the list with them. A home block holds the
  cache's value for every client key.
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

## Every record homed; `_unpack` out of git (part 3): the runbook

The owner (2026-12-15): "54k files should not stay in _unpack. All files should have
a home in the core folders. The _unpack files shouldn't even be checked into git."
and "you need to organize osrs1 as well. For empty or unused, put them in an empty.X
or unused.X". The mapping that does it is committed: osrs243 `tools/organize_data/`
(rules_unpack.tsv, rules_lostcity_tables.tsv, rules_unused.tsv + unused_home.tsv,
answers 0500-0622, reconcile/overrides4.tsv) and osrs1 `tools/organize_data/osrs1/`
(the osrs243 namesake rule, its own evidence rules, answers 0700-0772). Proven by
dry runs on content 36cd3172ff (package pk6): the numbers below. `T` and `W` as in
part 2; the tree is the content branch AFTER part 2 and the worlds' whole records
(a branch of its own).

**0. Before you start.** This code (the resolver's rule files, `cachepack organize`
refusing `_unpack` homes, `unpack` writing `pack/<rev>/unpack.origin`,
check_world_files' dump check) is built: `make -C 3rd/rscache/tools cachepack`.
Base pairs of all four worlds kept as in part 2 step 1 (`W/base/<w>`), the
checker's dump `W/sem_base`.

**1. Resolve both revisions; nothing may stay in `_unpack`:**

```sh
python3 tools/organize_apply.py resolve --content $T --rev osrs243 --require-homes \
    --out W/resolved.osrs243.tsv
python3 tools/organize_apply.py resolve --content $T --rev osrs1 --require-homes \
    --mapping tools/organize_data/osrs1 --out W/resolved.osrs1.tsv
```

Expected: osrs243 207,422 records, 207,422 to homes, `0 problem(s)`; osrs1 59,025,
59,025 to homes, `0 problem(s)`. Each table equals the committed one
(`tools/organize_data/resolved.tsv`, `tools/organize_data/osrs1/resolved.tsv`); if
the tree moved under it (a record renamed or added since), commit the new table
with the code, and any problem stops the run.

**2. Organize osrs243 (its worlds' lists follow), then osrs1:**

```sh
3rd/rscache/tools/cachepack/cachepack organize $T/pack/osrs243/pack_revconfig_osrs243.ini \
  --resolved W/resolved.osrs243.tsv --missed=effective --effective W/effective.tsv --report W/r243
3rd/rscache/tools/cachepack/cachepack organize $T/pack/osrs1/pack_revconfig_osrs1.ini \
  --resolved W/resolved.osrs1.tsv --missed=effective --effective W/effective.tsv --report W/r1
```

(`W/effective.tsv`: part 2 step 4's; the dry runs missed no field, so no row of it
is read.) Expected (dry runs on 36cd3172ff): osrs243 `7698 file(s) written (1462
new), 30 deleted, 0 error(s)`: the 20 dumps and 10 one-record cert/placeholder
files whose forms now follow their item; `organize.missed.tsv` empty; every
`pack/torirs*/<type>.packsources` "follows". osrs1 `2846 file(s) written (2844 new),
14 deleted, 0 error(s)`: its 14 dumps. Then:

```sh
grep -l _unpack $T/pack/*/*.packsources            # nothing
ls $T/server/scripts/osrs243/_unpack $T/server/scripts/osrs1/_unpack   # .unpacked only
```

**3. The cache has nothing left to dump.** The unpack with every list as
`--organized` (part 2 step 6's loop) writes no `all.<type>` for either revision
(`0 value differences`; every cache record is stated by a home), rewrites
`client.crcs` unchanged, and writes `pack/<rev>/unpack.origin`.

**4. Build every world from `T` and check** (part 2 step 7, the same commands):
- clients: all four byte-identical to the base, and the build's own check against
  `pack/<rev>/client.crcs` green;
- the behaviour checker (`tools/servcache_semantic_check.py W/base/<w> <new pair>`):
  0 differences for osrs243, torirs and torirs_extras (no record changes a value:
  records move between files only), and for osrs1;
- `make -C src check-content-staleness`; `python3 tools/check_world_files.py
  --content $T` (with step 5's `.gitignore` it also fails on any list line naming a
  dump); both fast tables;
- the open trace (part 2: scratch `impl/wp_pk5/opentrace.c`, `seed.sh`) of every
  world's from-nothing build and of a session's first build opens no
  `server/scripts/<rev>/_unpack/` file.

**5. Commit, in this order, on the content branch:**
1. the organized tree (homes, deleted dumps and files, rewritten lists,
   `pack/<rev>/unpack.origin`, `client.crcs` if it changed) as ONE commit naming
   this runbook;
2. `_unpack` out of git, its own commit:
   ```sh
   echo 'osrs-content/server/scripts/*/_unpack/' >> $T/../.gitignore
   git -C $T rm -r --cached --quiet server/scripts/osrs243/_unpack \
       server/scripts/osrs1/_unpack     # ($T is osrs-content/; the .unpacked markers stay on disk)
   ```
3. then the code repository's pointer (and the two resolved tables if step 1
   changed them).
Never a half-organized tree: a list naming a dump git no longer has breaks every clone.

**6. The moves told to the owner ((a), (b), and the merges (c)), each its OWN commit
after 5, each droppable.**
All use `tools/organize_folders.py` (plan touches nothing; apply performs the
plan; `make`-free, tested by tools/test_organize_folders.py). Run the plan on the
tree AFTER step 5 (organize adds homes to these folders), read `refs.tsv`, then:
change every mention it lists in the move's commit, except this part 3 (it names
the old folders on purpose) and the recorded history under `test/**/backup/`; a
fixture half rewritten fails its test (a staged path `/tmp/work/scripts/areas/x/`
and its expected `areas/area_x/` must change together).

(a) Tourist Trap under LostCity's name (`quest_touristtrap` -> `quest_desertrescue`):
```sh
python3 tools/organize_folders.py plan --content $T --rev osrs243 \
    --from quests/quest_touristtrap --to quests/quest_desertrescue --repo . --out W/f_tt
python3 tools/organize_folders.py apply --content $T --plan W/f_tt
```
Dry run on 36cd3172ff: 1 file (configs/touristtrap.loc, 78 records) moved, 3 list
lines (osrs243, torirs, torirs_extras loc lists), 0 other mentions. Add the row
`quests/quest_touristtrap  quests/quest_desertrescue` to `reconcile/area_spellings.tsv`
of BOTH mappings, re-resolve both (osrs1: its 19 records of that folder go to
`quest_desertrescue`), re-organize osrs1 (its tree has the folder from step 2),
and check as in 4.

(b) The old-spelling osrs243 folders to the canonical spelling osrs1 already uses:
```sh
python3 tools/organize_folders.py plan --content $T --rev osrs243 \
    --spellings tools/organize_data/reconcile/area_spellings.tsv --spelling-only --repo . --out W/f_sp
python3 tools/organize_folders.py apply --content $T --plan W/f_sp
```
Rehearsed on 60953c828f (after steps 1-5 and (a)): 15 folders (`areas/alkharid`,
`ardougne_east`, `barbarian_village`, `draynor`, `edgeville`, `entrana`,
`heroes_guild`, `karamja`, `lumbridge`, `monastery`, `port_sarim`, `rimmington`,
`varrock`, `wilderness`, `wizard_tower` -> `areas/area_<name>`), 278 files (179
scripts moved, 1 renamed for a same-named script in the target:
`areas/wizard_tower/scripts/wizard.rs2` ->
`areas/area_wizard_tower/scripts/wizard_wizard_tower.rs2`; 88 record files moved, 4
merged into the target's file of the same name; 4 other files; torirs_extras' 2
copies under `replaces/` (`tanner.rs2`, `thurgo.rs2`) moved with their official
folders), 825 list lines in 42 lists, and 361 other mentions to change in the same
commit (`refs.tsv`: 62 in src/ (editor tests and snippets, servcache tests, the world
selftest), 11 in tools/, 195 in docs/, 93 in the content: comments in scripts and
selftest INTERACTIONS ledgers). The spawn lists change line for line in place (their
order is load order). After apply, re-resolve osrs243 (the tree folders now have
the canonical names; the resolver stops keeping the old spellings by itself), run
step 2's organize again (it must write nothing new and leave `git status` clean),
and check as in 4.

(c) The three folder MERGES the spellings table also lists, approved as their own
commit:
```sh
python3 tools/organize_folders.py plan --content $T --rev osrs243 \
    --from trail --to minigames/game_trail --from bosses/boss_skotizo --to minigames/minigame_skotizo \
    --from areas/taverly/dungeon --to areas/area_dungeon --repo . --out W/f_c
python3 tools/organize_folders.py apply --content $T --plan W/f_c
```
Rehearsed on 60953c828f (after (b)): 38 files (27 scripts and 6 record files moved; 4
record files merged: `trail.obj`, `trail.varp`, `trail_stash.loc`,
`taverly_dungeon.npc`; `skotizo.constant` merged: 13 + 4 constants, none defined in
both, so nothing to reconcile), 114 list lines in 27 lists, 30 other mentions
(`refs.tsv`: content 8, tools 5, docs 17). Not in `refs.tsv`, change too: the trail
generators spell the path as `os.path.join` parts (`"osrs243", "trail", "configs"`
in `tools/gen_stash_locs.py`, `gen_trail_clue_drops.py`, `gen_trail_rewards.py`,
`gen_trail_steps.py`). osrs1 has none of the three folders. Re-resolve, organize
again (nothing changes), check as in 4.

What the checks show after (b) and (c): the clients of all four worlds stay
byte-identical (and equal to the official caches); the behaviour checker shows 0
differences; the server caches differ in 32/4 (the inputs manifest: the paths), the
reference tables, and the scripts (archive 33): each script's debug info holds its
source path, and sscompile numbers scripts in PATH order (ssc_compile.c
`compare_paths`, ssc_build.c `stage_order`), so a build of the scripts from nothing
gives every script after a renamed path a new id. A world whose ids shift also
differs in 32/0 (`layout_hash`, over the layout files, the script pack among them)
and 32/5 (`torirs-script-dbg`, script id -> argument and label names). After (c)
that is about 56,500 of the torirs scripts (`area_dungeon` sorts early). An
incremental script build keeps the ids: its 1,333 differing script groups after (b)
are equal once the renamed paths are spelled back.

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


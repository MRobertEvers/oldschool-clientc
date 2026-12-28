# Server packs: incremental builds, staleness, and the reload contract

The server boots from two packs per world, built out of `OSRS-Content/osrs-content`:

| pack | built by | where | what |
|---|---|---|---|
| the world's script pack | `sscompile --sources pack/<world>/script.packsources --content-root <content>` | `build/scripts/<world>/` | `script.dat` + `script.idx`: every script the world's list names |
| the server pack | `cachepack pack --revconfig pack/<world>/pack_revconfig_<world>.ini --server-only` | `build/serverpack/` | a dat2 store of every config record the server reads, from the files the world's lists name |

One command builds both, full or incremental — they are the same command:

```sh
make -C src torirsserver-packs        # what tools/tob_build_packs.sh runs
PACKS_ARGS=--verbose ./tools/tob_build_packs.sh               # every unit's line
PACKS_ARGS="--explain tob_maiden.rs2" ./tools/tob_build_packs.sh   # why is it stale?
```

`make torirsserver-scripts`, `torirsserver-scripts-<world>` and `torirsserver-servpack`
still work and are incremental too (they call the same tools).

## Measured (2026-10-09, the owner's Mac, a frozen snapshot of the tree)

This section is a record: then there were two script packs (a base and a world's)
and an id allocator (`ss_allocate.py`). Both are gone.

| | before | after |
|---|---|---|
| base script pack, full | 28.9 s | 2.7 s |
| world script pack (torirs_extras), full | 26.5 s | 2.7 s (in parallel with the base) |
| server pack, full | 114 s (124 s via make) | 12.6 s |
| **all three, full** (`make torirsserver-packs`, no state) | ~170 s sequential | **14.0 s** wall |
| one `.rs2` body edit (`tob_verzik.rs2`) | 60 s (`tob_build_packs.sh`) | **1.1 s** (1 unit per script pack) |
| one config record (`[verzik_initial_story] hitpoints`) | 124 s | **4.6 s** (npc repacked, 1 archive changed) |
| a `.constant` only scripts read | 60 s + 124 s | ~1 s (its users recompile, 0 types repacked) |
| no-op rebuild | 60 s + a fingerprint walk | **0.27 s** (0.45 s through make) |
| change detection alone | — | sscompile 0.14–0.17 s, cachepack 0.08 s, allocator 0.05 s |

Every full build here is byte-identical to the old tools' output (the server pack
except `stamp.txt`'s `writer` line, which is the binary's identity). The script
packs are byte-identical when given the same path spelling — a script embeds its
source path, and the old makefile passed absolute paths as the new one does.

Where the time went (sampled with `sample`):

- **sscompile**: 66% re-sorting the 250,000-entry symbol table (every lookup after
  an add `qsort`ed it — dbtable columns, builtins and constants all interleave adds
  with lookups); 11% a linear duplicate-name scan per declaration (quadratic in
  the tree); `stat()` on every one of the ~50,000 selftest screenshots under
  `scripts`. Now a hash index, a hashed script-name table, and `d_type`.
- **cachepack**: linear `lc_pack_find` (every name lookup scanned every id, ~3 per
  record × 62,000 locs), linear key-table and register lookups per merged line,
  a quadratic duplicate-block check per config file, `cp_walk_find` copying and
  re-sorting all 54,000 walked files per call and then searching each match back
  linearly, and a whole-tree fingerprint walk that `stat`ed every screenshot.
- **ss_allocate.py**: one `os.walk` of the 54,000 files per namespace (a dozen).

## Units and what they depend on

### Script packs (src/serverscript/ssc_build.c)

A unit is one `.rs2` file. What it compiled to depends on:

1. its own text — size, mtime and a 64-bit content hash (`ssc_hash.h`);
2. every question it asked while compiling, each recorded with a digest of the
   answer: symbol lookups (`SSC_SymbolsFind`, `FindValue`, `ValueKinds`, the
   varbit-carrier table) and script lookups (a callee's id and signature —
   argument counts, return counts, the declared parameter kinds);
3. the configuration: the compiler binary's bytes, the format version, the pack
   tables, the content root, every file the world's `script.packsources` names, and
   each listed `.constant` file's size and mtime (`config` in the manifest).

A build stats every unit (hashing only those whose size or mtime moved), re-asks
every recorded question against the new tables (~100,000 distinct questions,
10 ms), and recompiles exactly the units whose text or answers moved. A proc
whose signature changed recompiles its callers and nothing else; a constant
whose value changed recompiles the files that expand it. Everything else is
reused byte for byte from `<out>/ssc.state`.

The symbol table's own inputs — every file the loaders opened, and every
directory they listed — are recorded too. When neither those nor any unit moved,
the build stops before loading the symbol table at all (the no-op path). A
directory counts as changed only when the set of its subdirectories and
loader-relevant files (`.pack .compack .constant .dbtable .varp .varbit`,
`all.*`) changed — not its mtime, which packs, logs and selftest screenshots move
all day.

Declarations (names and signatures) are a pure function of a file's text, so a
reused unit's declarations are reused too; only the registration against the
whole pack (the duplicate rules) runs every build.

### Server pack (3rd/rscache/tools/cachepack/cp_incremental.c)

A unit is one config type (npc, loc, varp, …, plus the stat/category name
tables). A type is packed whole (keys are learned type-wide), so a group cannot
be repacked without re-reading its type; the type is the unit and the group is
what changes inside it. A type's output depends on:

1. its own files: every `*.<type>` file the world's `<type>.packsources` names,
   the world's id table `pack/<world>/<type>.pack`, and for `dbrow` every listed
   `*.dbtable` (its schemas);
2. its recorded lookups: names (`cp_name_find`, `_find_alloc`, `_get`) and constants (`cp_resolve_caret`, `cp_value_constant_text`), each
   with a digest of the answer — so adding a varp to `pack/<world>/varp.pack`, or editing
   a `.constant`, repacks only the types that looked it up;
3. the global key — what no encoder's lookups can be traced through: `fields/`,
   `content.ini`, `meta.ini`, the asset/stat/category packs, the interface member
   indexes, the param-type table, this binary. Any change there repacks
   every type (12.6 s).

A type that mints a name while packing (`cp_name_ensure`) changes what later
types see; it is recorded as such and never reused. None does today.

The store is written whole, in the order a full build writes it, from each
type's archives (reused ones verbatim). It is 12 MB and takes milliseconds, and
it is why an incremental build and a full one produce identical files. When no
archive changed the store is not touched.

### Ids

There is no id-allocation step. Every reader computes a name's id from the
world's `pack/<world>/<type>.pack` (`rscache_nameids.h`); a pinned line there is
a client id.

## Stable ids

**Script ids** live in `ssc.state`: a name keeps the id it was first given for as
long as the state lives; a new name takes the next unused id; a removed script
leaves an empty slot (size 0 in `script.idx`, which is how the format has always
recorded a retired id) and its id is never handed to another name. A name that
comes back gets its old id. A build with no state numbers the tree in sorted
path order, exactly as the old compiler did. `sscompile --renumber` forgets the
ids and numbers afresh (the output then equals the old compiler's again).

**Config ids** are stable: an archive's key is the record id from the world's
id table (`pack/<world>/<type>.pack`), never a position.

## The manifests

Both are text, written atomically beside the pack, and are what the server checks
staleness against and what a reload diffs. Paths are relative to the content
root (absolute when outside it). Hashes are `ssc_hash_bytes` (64-bit, in both
tools and the server).

`build/scripts/<world>/pack.manifest`:

```
torirs-script-pack 1
config <hex>                    the configuration key (binary, listed files)
generation <n>                  +1 whenever script.dat or script.idx changes
output script.dat <size> <hash>
output script.idx <size> <hash>
input <size> <mtime_ns> <hash> <path>          a file the symbol table was read from
ids <type> <last> <sum> <path>                 the ids of ours in one id table: the highest, and a sum
                                               over (name, id) (rscache_nameids.h)
unit <size> <mtime_ns> <hash> <rev> <path>     a source file and its revision
script <id> <hash> <rev> <unit> <name>         a compiled script: blob hash, revision
retired <id> <name>                            an id whose script is gone
```

`build/serverpack/pack.manifest`:

```
torirs-server-pack 1
config <hex>                    the global key
generation <n>
output main_file_cache.dat2 <size> <hash>
input <size> <mtime_ns> <hash> <path>          every file the pack is built from
ids <type> <last> <sum> <path>                 as the script pack's, for the packed world's tables
unit <type> <key> <rev> <archives>             a config type
archive <index> <archive> <hash> <rev> <type>  every archive in the store
```

A revision (`rev`) moves only when the thing's bytes did: a script's when its
encoded blob changed, an archive's when its payload did, a unit's when it was
rebuilt with a different result.

## Staleness (the server)

`src/torirsserver/torirs_server_packcheck.c`, at boot, for each pack with a
manifest:

- every `input` and `unit` is `stat`ed; one whose size or mtime moved is hashed,
  and only a different hash makes it stale (a touch is not an edit);
- the world's lists (`script.packsources`, and the `dbtable`, `varp` and `varbit`
  lists beside it) are read for `.rs2`, `.constant`, `.dbtable`, `.varp` and
  `.varbit` files the build never saw; nothing is walked;
- every stale unit is **named**, in one banner, with the server-pack unit it feeds:

```
torirsserver: ------------------------------------------------------------
torirsserver: the script pack was built before these change(s) to its sources:
torirsserver:   edited   scripts/skill_afk/osrs243/afk.rs2
torirsserver: 1 stale; the pack at …/build runs as it was built.
torirsserver: Rebuild (incremental, seconds): make -C src torirsserver-packs
```

**The pack still runs.** Another session's edit to a file this run never touches
is no reason to refuse it, and an edit of your own shows up in the list by name.
One thing is refused always: a pack whose `ids` rows are not this server's
(`ToriRSServer_PackIdsCheck`, at boot and on a reload). A name of ours that left
its table moved the ids after it, and the pack would write them into players'
saves under other names. A name added at the end moves nothing and is fine.
`TORIRSSERVER_STALE=refuse` restores the refusal (exit 1 with the old
`STALE SCRIPT PACK` / `the server pack at … is STALE` lines the gates grep for).

A pack without a manifest — built before this change — is held to the old rules
(the script pack's mtime walk, the server pack's whole-tree stamp), and every
build still refreshes `script.dat`'s mtime and rewrites `stamp.txt` when an input
moved, so a server binary from before this change still accepts the new packs.

Both builds hold `<pack>/.pack.lock` exclusive while they write; the server holds
it shared while it reads the pack (`ToriRSServer_PackLockShared`), so it never
loads a `script.dat` from one build with a `script.idx` from another. Outputs are
written to a temporary and renamed into place.

## The hot-reload contract

What a reload may rely on, and (after each point) how it is implemented.

There are two kinds of server, and a reload reaches each its own way:

- **An editor session's game server** boots from a pair: a server cache and a
  client cache, generation n of the session's development store,
  `build/sessions/<world>[@<hash>]/devstore/gen/<n>/server` and `.../client`
  (`TORIRSSERVER_SERVER_CACHE`; docs/MAPED_SESSIONS.md; a bare tree's editor
  server with `--live-dir` the same under `<live>/devstore/gen/<n>/`). A
  Submit's RUN (torirsmaped `jobs_*`, `src/torirsmaped/torirs_maped_live.c`
  `jobs_run_reload`) has the session's build service publish generation n+1
  and sends one CTL_RELOAD naming the new pair (a Submit that changed nothing
  publishes none and sends no reload). The server re-reads that pair whole, under its locks, diffs it
  against the running one and applies what changed all or nothing at a tick
  boundary, or answers RESTART_NEEDED and applies nothing
  (`src/torirsserver/torirs_server_servcache_reload.c`; docs/PACK_REVCONFIG.md,
  "Live reload from the server cache").
- **A server on a script pack and a server pack** (`build/scripts/<world>/`,
  `build/serverpack/`) takes a CTL_RELOAD piece by piece: the script pack's
  manifest, server-pack groups, map squares and spawns
  (`ToriRSServer_Reload`, `src/torirsserver/torirs_server_control.c`). It
  refuses a CTL_RELOAD that names a pair.

Either way the clients are told with the CACHE_INVALIDATE control frame
(`src/net/torirs_control.h`, through the control escape on the game
connection) and, where placed state carries a record, a REBUILD after it. The
RUN then checks the session's play client against the server's player list
(CTL_PLAYERS -> CTL_FACT_PLAYERS: every login the process took, and per player
the account, display name, pool slot, login generation and tile): a client still
listed took the reload live (no relog -- the same (slot, generation)); one that
is gone is started again. A session whose game server is not up when RUN
reaches the reload is launched on the pair the RUN just built instead, so
nothing is owed a reload.

The points below are the contract for the second kind; the pair reload keeps
the same guarantees with the pair as its unit.

1. **Diff, don't reload.** Read the new manifest; a script whose `script` line's
   hash differs from the loaded one changed; a missing line is a retired id; a new
   id is a new script. For the server pack, an `archive` line whose hash differs is
   the only thing to re-read, by (index, archive) — dat2 reads one archive without
   touching the rest.

   *Implemented:* scripts are diffed by the server against the script pack's
   manifest (`ToriRSServer_ScriptsReload`). Server-pack groups come in reload
   rows `(255, group)` (`TORIRSSERVER_RELOAD_SERVPACK_INDEX`), a group once
   however many of its archives moved. The editor collects the rows its builds
   name (`jobs_build_sink_archive`, `src/torirsmaped/torirs_maped_build.c`) and
   sends every row still owed with the next RUN's reload.
2. **Ids are stable**, so every compiled gosub, queue and timer reference in the
   *unchanged* scripts still points at the right script after a reload. A reload
   never renumbers; `--renumber` is a cold-boot-only operation.
3. **Take the pack lock shared** while reading the new files, and check the
   manifest's `output` hashes against what was read before swapping anything in.

   *Implemented:* `ToriRSServer_ServPackReloadGroups` holds the server pack's
   lock shared and keeps one `RSCache_ServerPack` open for the whole reload, so
   every archive it reads comes from one build.
4. **Swap at a tick boundary.** A suspended or queued script instance keeps the
   script object it started on until it finishes (refcount the old one); new
   invocations, queue arms and trigger lookups use the new one. A signature change
   is safe because the build recompiles every caller in the same pack, and the
   reload applies the whole manifest diff at once.
5. **A changed config archive** replaces that group's records in the type's table
   at the same tick boundary. Entities hold type ids, not record pointers, so they
   see the new record on their next lookup.

   *Implemented* per config KIND (the build's unit is the type, so the whole
   kind is replaced, records and bands, never single fields):
   `ToriRSServer_ServPackReloadGroups` maps the named groups to kinds and calls
   `ToriRSServer_ReloadConfigKind` once per kind, which answers 1 (replaced),
   0 (restart, with the reason) or -1 (refused: the running table is kept).

   | kind | how | world-held copies handled |
   |---|---|---|
   | seq, healthbar, struct | the boot loader again (frees first) | none: looked up by id |
   | loc | `ToriRSServer_ContentReloadLocs`: `ToriRSServer_LocInfoLoad` (names, footprints, categories, params, ops), the scene's raw client records and decoded CLOCK ring, the loc defs from the bands, their categories, the scene's op overlays | every player is owed a REBUILD (`ToriRSServer_WorldReloadOweRebuild`) so clients re-place scenery from the new records |
   | npc | `ToriRSServer_ContentReloadNpcs`: `ToriRSServer_NpcInfoLoad`, `[default]` in place, the npc defs into a new array | the old def array is retired; every `npc->def` (TORIRSSERVER_NPC_MAX slots, once per reload) is re-pointed by type, then the old array is freed |
   | obj | `ToriRSServer_ContentReloadObjs`: `ToriRSServer_ObjInfoFree` + `Load`, the bands' requirement rows | none: inventories, stacks and worn slots hold ids |
   | underlay, overlay (floors) | nothing: the server reads no floor record | every player is owed a REBUILD: a client bakes floor colours, textures and blending into its terrain and minimap at scene build |
   | mapelement (35) | nothing: the server keeps no map element table | none: a client resolves an icon's element when it draws it |
   | enum, param | `ToriRSServer_ContentReloadEnums` / `...Params`: loaded into new tables, then swapped (the old kept whole if the pack does not load) | the two tables derived from enums (quest progress, settings) key on an enum generation too; a NEW enum or param name is still a restart (names are read at boot), refused by the reload's classification with the record named |

   Each of the three checks the whole kind against the open pack FIRST (every
   client record decodes with the client codec, every band decodes whole against
   this boot's `fields/` register, npc's `[default]` too) and touches nothing when
   it does not; having passed, the loaders cannot refuse the same bytes, so no
   tick ever sees half a kind. A band that applies with a content error is
   replaced anyway and the line says so. The answer lines read
   `config: loc 1 of 1 group(s) replaced: 1 player(s) owed a REBUILD`, or
   `config: loc 0 of 1 group(s) replaced: <why>; the running table is kept`.

   Still restart-only (answer 0, reason in the restart row, which names the
   kind and the changed records): varp, inv, idk (read at boot with the
   content symbols), varbit (the bank's ranges
   and the varp layout are derived from it), dbrow/dbtable (loaded once with the
   symbols), the name tables (128+), and every other kind the server keeps no
   table of.
   A RESTART_NEEDED answer finishes the editor's RUN (status 1 with restart rows
   is done, not failed) and clears its pending rows.

   Not re-derived live: collision already stamped into loaded squares from the
   old loc records (a changed `blockwalk`/footprint applies to squares loaded
   afterwards, or after a square reload); per-instance npc state taken from the
   def at spawn (hitpoints, wander radius) until the npc respawns.

   *Clients:* the editor's client-cache rows `(2, kind)` reach every ToriRS client
   as the CACHE_INVALIDATE control frame (`src/net/torirs_control.h`, run by
   `exec_control` in `src/game/rs_gameproto_exec.c`), and the chain is:

   - `CacheProvider_InvalidateArchive` (`src/engine/cache_provider.c`) evicts
     every resident loctype / npctype / objtype for 2/6, 2/9, 2/10, every
     floor for 2/1 and 2/4 (with dat2's decoded copy of the group) and every
     map element for 2/35 (retired, not freed: a parked task, a scene build or
     the CS2 host may hold the pointer) and the
     dat2 split-group LRU's copy (vtable `InvalidateArchive` →
     `Dat2GroupCache_Evict`);
   - its archive hook, registered in `src/main.c` after `App_Init`
     (`PlatformX_IO_ArchiveInvalidateHook`), drops the decompressed-archive LRU
     slot (`PlatformX_IO_InvalidateArchive`, `src/platform/platform_x_io.c`)
     and calls `PlatformXIOJs5Cache_Invalidate` → `Js5ClientInvalidateArchive`
     (`src/js5/js5.c`): a fresh 255/255, then 255/<index> when its entry moved,
     then every stored group re-validated against the new table, so a rewritten
     group no longer matches its sparse copy and is fetched and overwritten;
   - `js5_server` (and torirsserver's own JS5) re-checks its snapshot of the
     cache on every 255/255 request (`Js5ServerCacheLoad`), not only on its
     one-second reactor refresh: the client asks within milliseconds of the
     repack, and the stale master would validate the old tables;
   - the handler sets `net_force_rebuild` on a map (5) row or an evicting
     config row, so the REBUILD the server owes after it is not skipped by the
     same-zone early-out (`task_gameproto_exec.c`), and the rebuilt scene
     re-decodes every placed loc from the fetched group.

   `TORIRS_CACHE_INVALIDATE_DEBUG=1` prints each step (`cache invalidate: index
   2, …`, `io 2/6: …`, `js5 fetched 255/255 / 255/2 / 2/6`), and
   `TORIRS_LOC_CFG=<id>` prints the loc's decoded ops (`loc_cfg 1187 decoded: …
   ops [] [] [Smell] [] []`), both surviving an optimized build. The scriptrun
   bot drops its decoded loc configs on the 2/6 row
   (`ScriptrunCore_LocConfigsInvalidate`).

   *The web client* takes the same chain from the provider down; only the
   hook's half differs. `src/main.c` registers
   `PlatformWeb_IO_ArchiveInvalidateHook` (`src/platform/platform_web_api.c`) on
   the emscripten build, which calls the JS library's
   `PlatformWeb_IO_InvalidateArchive` (`src/platform/platform_web_io.js`): the
   decoded-archive LRU entry is released, the resident container and the
   index's reference-table memo dropped (the owned decode retired, not freed),
   and the table's generation moved so a read already in flight keeps nothing it
   fetched and reads again. The page's host then re-primes
   (`torirs_hostio.js` `invalidateArchive` -> `torirs_js5.js`
   `invalidateArchive`): the index's outstanding JS5 requests and the master are
   parked (the socket reopened when one was on the wire, so no old answer lands
   on a re-asked key), a fresh 255/255, 255/<index> when the IndexedDB copy no
   longer matches the master, then every stored group of the index checked by
   its container CRC against the new table (decoded by rscache,
   `ToriRS_WebApi_ReferenceTableArchiveCrc`) and only the rewritten ones fetched
   and overwritten; the new table is stored last. Reads of the index wait for
   the re-prime, and re-primes run one at a time. The same debug lines print to
   the browser console with `?env=TORIRS_CACHE_INVALIDATE_DEBUG%3D1` (and
   `&env=TORIRS_LOC_CFG%3D<id>`).
6. **Not reloadable**: `.spawn` files, `.constant` values the server reads as text
   at boot (`torirs_server_content.c`), map squares (read from the cache), and the
   symbol tables of the content loader — those need a boot. Spawns are text read
   at boot and need no build; a spawn hot-reload would be a separate world feature.

   (Since written: map squares and the edited world's spawns ARE reloaded by
   CTL_RELOAD — `ToriRSServer_WorldReloadSquares`, `ToriRSServer_WorldReloadSpawns`,
   and in a pair reload `ToriRSServer_WorldReloadSpawnsStaged`.)

`src/game/content_test.c`'s `reload` (a full `ScriptsFree` + `ScriptsLoad` that
re-binds queues and timers by name) is the existing, coarse form; the manifest
diff is what makes a fine-grained one possible.

## Logs

Every tool prints one line per unit it rebuilt, with the reason, and a summary
with each phase's time; every unit's line (built, reused, removed) goes to
`pack.log` beside the pack. Warnings are printed in full every build (the
ambiguous-name family is cut at 20 as before, `SSCOMPILE_AMBIGUOUS=all` for
every one). `build_packs.py` prints each tool's whole output under a header and a
last summary line:

```
== script pack -> …/build/scripts/osrs243
compiled  scripts/minigames/minigame_tob/osrs243/tob_verzik.rs2 — edited
compiled  scripts/player/osrs243/containers.rs2 — answer changed: constant ^if_event_worn_slot (now "1031")
sscompile: 2 compiled, 3016 reused, 0 removed; 43572 scripts in 43572 ids (0 new, 0 retired) -> …/script.dat
  phases: walk 0.08s, symbols 0.34s, declare 0.01s, check 0.01s, compile 0.01s, write 0.05s; total 0.50s
== server pack -> …/build/serverpack
cachepack: repacked npc — its files changed
Server pack: 1 type(s) repacked, 20 reused; 1 of 15935 archive(s) changed [inputs 0.05s, types 3.86s, write 0.52s; total 4.45s]
== packs: ok [script pack 0.56s, server pack 4.05s; wall 4.57s]
```

`sscompile … --explain FILE` (or `PACKS_ARGS="--explain FILE"`) prints why a unit
is stale — edited, new, or which recorded answers moved and what they are now —
and builds nothing:

```
stale     scripts/interface_bank/osrs243/bank_worn.rs2 — 1 of 98 recorded answer(s) changed
            answer changed: constant ^if_event_worn_slot (now "1030")
```

`sscompile --dry-run` prints that for every unit.

## What is not incremental, and why

- **A server-pack type is the unit, not a record or a group.** A type is packed
  whole (keys learned per type), so an edit to one npc repacks all 16,000 npcs
  (4 s); only the archives whose bytes changed get a new revision.
- **Global inputs repack every type** (12.6 s): `fields/`, `content.ini`,
  `meta.ini`, the asset and interface indexes, the param types. They are rare
  edits and the encoders read them in ways a lookup record cannot trace.
- **The symbol table is reloaded whenever any of its inputs moved** (~0.35 s);
  the replay then decides which units actually recompile. Loading it is cheaper
  than tracking which loader read what.
- **Each world's script pack is compiled separately.** Each has its own ids, so
  their bytecode differs.
- **A changed compiler or cachepack binary rebuilds everything**, by design: its
  hash is part of the configuration key.

## Files

- `src/serverscript/ssc_build.{c,h}` — the incremental script build; `ssc_hash.h`
- `src/serverscript/ssc_compile.c` — `SSC_ScanDeclarations` / `SSC_DeclarePrepare` /
  `SSC_DeclareAt` (the declare pass split so it can be cached), the query observer
- `src/serverscript/ssc_symbols.c` — the hashed symbol index, input and query observers
- `3rd/rscache/tools/cachepack/cp_incremental.{c,h}` — the incremental server pack
- `src/torirsserver/torirs_server_packcheck.{c,h}` — the server's per-unit check and pack lock
- `tools/build_packs.py`, `tools/tob_build_packs.sh`, `src/makefile` `torirsserver-packs`
- `src/torirsserver/torirs_server_control.c` `ToriRSServer_Reload` / `ToriRSServer_ReloadConfigKind`,
  `torirs_server_servpack.c` `ToriRSServer_ServPackReloadGroups`, `torirs_server_content.c`
  `ToriRSServer_ContentReload{Locs,Npcs,Objs}` — the live config reload
- `src/torirsmaped/torirs_maped_build.c` `ToriRSMapEd_BuildServPackDiff` — the editor's manifest diff
- `src/engine/cache_provider.c` `CacheProvider_InvalidateArchive`, `src/js5/js5.c`
  `Js5ClientInvalidateArchive` — the client half

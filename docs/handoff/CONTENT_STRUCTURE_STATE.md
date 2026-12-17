# Content structure: where the work stands (finished 2026-12-16)

The content structure work is finished and merged into `claude/maped-redesign` in
both repositories. It has not been merged into `v3`. The per-package notes beside
this file (`notes/`) have the commands, proofs and traps.

## The design, as built

In the owner's words: "There is not path rule for the packer. The packer takes a list
of packsource files. For each world, there are no overrides or replaces. They each
spell out all the files they need. No exceptions." And: "If we were to build the
osrs243 cache from the source we have, it should match the official jagex cache
exactly."

- **Lists say which files are read.** `pack/<world>/<kind>.packsources` names every
  file a world is built from, one path from the content root per line. A list may
  name a file of any world. `spawn.packsources` is in load order; the others are
  sorted.
- **`pack/<world>/<type>.pack` gives ids, names and membership.** Each world has its
  own complete table per type. A pinned line is a client id. Pack files are never
  shared between worlds.
- **No folder rules.** No build, packer or server reads meaning from a path. There
  are no overrides, no `replaces/` and no overlays.
- **Layout.** Scripts and records together in `scripts/<area or feature>/<world>/`
  (for example `scripts/areas/area_lumbridge/osrs243/`). Client scripts in
  `clientscripts/<world>/`. Assets in `<asset>/<world>/`. Compiled output in
  `build/`. A raw cache dump goes to `scripts/_unpack/<rev>/` and is not in git.
  Selftest ledgers are in `selftest/osrs243/`.
- **The editor's save rule** (`src/editor/editor_worldfile.h`, the one place the
  editor knows the layout):
  - A file in this world's place is edited in place, whoever else's lists name it.
  - A file in another world's place gets a new file at the same relative path in
    this world's place. The list line is swapped for the new file's, under
    `// version of <path> hash <h>`. The note is provenance only; no build reads it.
  - Copy to new writes one whole record.
- **The editor server's own writes are not "outside" changes.** Its file host says
  every file, temporary and folder it writes; the watcher leaves those events out
  while the file is as the server left it. A real outside edit still shows
  (`src/torirsmaped/torirs_maped_watch.c`, tested in `test-catalog-persist`).

- **What a build reads beside the lists is stated too.** A raw config group is the
  `file("<folder>/<name>")` on its `2_configs.pack` line; a raw gameval group the
  `file()` on its `24_gamevals.pack` line; member lists and stored opcode orders are
  `[statements]` lines (`config_18.memberpack = ../../configs/osrs243/...`,
  `all.loc.order = ../../configs/osrs243/all.loc.order`). No tool finds
  `configs/<rev>/`, `gamevals/<rev>/` or `binary/idx<N>/` by a revision's name.
  `cachepack unpack` writes the lines and statements with the files.
- **`minted`** (a record content made, not the cache): a bare row, or a pinned row
  the world's stated gameval table does not name. Not read for varp, varbit and
  dbrow: Jagex's table names fewer of those than its cache holds and nothing else
  lists them, so their pinned rows read as the cache's.

Never describe a world's own file as an override, a replacement or a copy. It is the
world's file, named by the world's list.

## Heads

| | Code (`oldschool-clientc`) | Content (`OSRS-Content`) |
|---|---|---|
| `claude/maped-redesign` | `2a05c25f28` | `b2456b361c` |
| `claude/maped-redesign-pk12` | the watcher fix, `config_complete`, and no folder found by a revision's name (`cachepack`, the new-world tools, `minted`), on `2a05c25f28` (not merged) | `749b906eab` |

All pushed to GitHub. The content commits are also in the module store as
`transfer/pk12-content` and `transfer/pk12-content2`.

## Proof

On `claude/maped-redesign-pk12` with content `749b906eab` (2026-12-16):

- Four worlds built from nothing: clients 0 differences from the previous proof's
  build (b1) in osrs1, osrs243, torirs and torirs_extras; osrs1 and osrs243 equal
  Jagex's caches in every group; the behaviour checker finds 0 differences from b1
  in all four.
- `make -C 3rd/rscache test-exact`: cache.osrs1 16 of 16 tables identical,
  cache.osrs243 23 of 23.
- WSL `check-maped`: 130 of 130 pass, 0 unexpected (51,561 checks).
- Windows table, alone: 128 pass, 1 skip (`test-live-editor`, POSIX only), 0
  unexpected (50,727 checks); `test-catalog-persist` (the watcher on
  ReadDirectoryChangesW) passes in it.

On `2a05c25f28` + `b2456b361c`:

- Clients: 0 differences from the reference build (pk11's c7) in all four worlds
  (osrs1, osrs243, torirs, torirs_extras: 39,799 / 121,692 / 121,697 / 123,896 groups).
- osrs243 and osrs1 built from source equal Jagex's caches in every group.
- Behaviour checker: 0 differences in all four worlds.
- WSL `check-maped`: 130 of 130 pass, 0 unexpected (51,551 checks).
- Slow tier, one at a time: `maped-live-e2e` 155/0, `-extras` 49/0, `-revision` 17/0,
  `-play` pass, `-accounts` pass, `maped-session-play` pass, servcache-reload 78/0.
- Windows table: 128 pass, 1 skip (`test-live-editor`, POSIX only), 0 unexpected.
- Editor drive on a torirs session: a first save of osrs243's Hans made
  `scripts/areas/area_lumbridge/torirs/lumbridge.npc` and swapped the list line under
  the version note; Submit rebuilt and the play cache had the new name.

## What is left

1. **Merge `origin/v3` into `claude/maped-redesign`.** A dry run found 13 code
   conflicts (in `src/app`, the taskworker, the renderer and `js5_server_conn.c`) and
   6 v3 content commits that touch old-layout paths: Giants' Foundry, sheep, Daddy's
   Home, the sawmill, and jingles. Their files must be put in the new places and
   named by the lists.
2. **The owner's items.**
   - Re-point the separate `OSRS-Content-Shots` repository at `selftest/osrs243/`.
   - Compact the WSL disk image (needs an administrator PowerShell and shuts WSL
     down): `notes/compact_wsl_disk.ps1`.
   - Optional: check old saves with `torirsserver --migrate-saves <dir> --dry-run`.
3. **`make torirsserver-cache` (fixed in the v3 merge).** It used to run
   `cachepack pack --base`, which wrote tree fields Jagex's client never carried
   (npc `desc`, loc `category`) into osrs243's config groups 6, 9 and 10, and the
   labelled-revision check refused it. It now runs `torirspack client --exact`,
   as a world's pair is built, and on osrs243 gives the official cache (0 of
   121,692 groups differ). No deploy path uses it; `run-live.sh` and `run-live.ps1`
   bake with it only for a manifest that names `cache.<rev>.baked`, and none does.

## Backlog, not started

- `docs/CONTRACT_FINDINGS.md`: 17 findings from the contract tools.
- About 17,100 osrs1 records were placed by classifiers with about 74% accuracy or
  lower (`docs/ORGANIZE.md`).
- Many old docs still describe the old layout and need a pass.
- The rscache standalone build fails on `fileno` with `-std=c11` (`dat2disk.c`),
  and on `S_IFDIR` (`rscache_serverpack.c`). `make -C 3rd/rscache tools` stops
  there; the `src` makefile's builds, which use `gnu11`, are not affected.
- `content_assets.py --rev osrs1 --names pack/osrs1 --force` on a clean tree
  does not reproduce it: it rewrites 59 osrs1 client scripts and 4 interfaces
  (`interface_548:88` becomes `toplevel:88`), seven `pack/osrs1/*.pack` files and
  deletes `assets.curated`. `--check` passes; only a rerun of the unpack differs.
  Without `--names` it renames about 4,300 asset files.

## Working rules that cost time to learn

- Never build, edit or change branch in the owner's checkout `oldschool-clientc`.
  Use worktrees.
- Commit trailer: `Co-Authored-By: Claude <noreply@anthropic.com>`. Commits whose
  trailer named a model were refused.
- Do not force-push. Do not touch the owner's WSL Docker world (ports 43594/8088) or
  `~/occ`.
- Windows git cannot fetch a `--shared` WSL clone: push from WSL to a `transfer/*`
  ref in the module store.
- The Windows checkout is CRLF; build and byte-compare worlds in a WSL LF clone.
- Remove a junction with `cmd /c rd` before deleting the folder that holds it.
- `test-live-panel`, `test-live-editor` and `test-editor-views-web` fail under load:
  rerun alone.
- The spawn list is in load order. Never sort it.

## Machine state

- Worktrees: `occ-maped` (`claude/maped-redesign`), `occ-maped-pk12`
  (`claude/maped-redesign-pk12`). The pk5, pk10 and pk11 worktrees are gone.
- WSL clones: `~/mi-pk12a` (the final heads, for building and testing), `~/mi-pk`,
  and reference outputs in `~/pk12keep`.
- In the owner's checkout, `build\lanes\lane.ini` still names a lane that was
  deleted; deleting the file restores the manifest's own choice.

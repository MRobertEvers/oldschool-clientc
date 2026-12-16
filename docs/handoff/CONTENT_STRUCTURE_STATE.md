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

Never describe a world's own file as an override, a replacement or a copy. It is the
world's file, named by the world's list.

## Heads

| | Code (`oldschool-clientc`) | Content (`OSRS-Content`) |
|---|---|---|
| `claude/maped-redesign` | `2a05c25f28` | `b2456b361c` |
| `claude/maped-redesign-pk12` | the watcher fix and this file, on `2a05c25f28` (not merged) | `b2456b361c` |

All pushed to GitHub. The content commit is also in the module store as
`transfer/pk12-content`.

## Proof (on `2a05c25f28` + `b2456b361c`)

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
3. **Small leftovers** (checked against the code on 2026-12-16):
   - `cachepack pack --binary` and `--gamevals` still find folders by the revision's
     name: `binary/idx<N>/`, `configs/<rev>/<name>.bin` and `gamevals/<rev>/`
     (`cp_binary.c`, `cp_names.c` through `cp_tree_dir`). Only `make
     torirsserver-cache` (the old baked cache) and `test-exact` use these modes; no
     world build does. The tree's `binary/` now has `osrs1/` and `osrs243/` and no
     `idx<N>/`, so `--binary` packs nothing from it.
   - The tools for importing a new cache or starting a new world still find
     `pack/<rev>/` or `configs/<rev>/` themselves: `content_assets.py`,
     `pack_revconfig_init.py`, `pack_revision_statements.py`, `world_tables.py`.
   - The `minted` flag: a pinned id is "minted" when the world's stated gameval
     member pack does not name it. The gamevals name fewer varps, varbits and dbrows
     than the cache holds (3,271 of 6,273; 13,930 of 19,925; 15,762 of 17,249), so
     those cache ids read as minted. The only reader is the world selftest's loc
     category check, so nothing behaves differently today.

## Backlog, not started

- `docs/CONTRACT_FINDINGS.md`: 17 findings from the contract tools.
- About 17,100 osrs1 records were placed by classifiers with about 74% accuracy or
  lower (`docs/ORGANIZE.md`).
- Many old docs still describe the old layout and need a pass.
- The rscache standalone build fails on `fileno` with `-std=c11` (`dat2disk.c`).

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

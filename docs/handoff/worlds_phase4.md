# Handoff: worlds restructure, phase 4 (first-seen layout)

State on 2026-12-12. Read docs/PACK_REVCONFIG.md ("No root: one folder per world",
the torirs_extras section) and CLAUDE.md first.

## The owner's design (decided 2026-12-11/12)
- No root, no lanes, no seams. Each world is one pack revconfig under `pack/<world>/`:
  - osrs243: exactly the 243 client cache, plus the official OSRS scripts.
  - torirs (the live world): osrs243 plus thistle and Halloween 2026.
  - torirs_extras: torirs plus summoning, QBD/TD and curses.
  - osrs1: the OS1 cache plus the scripts written for osrs1.
- A world that changes an official script keeps its own copy, maintained by hand:
  a `scripts.sources` line `<official> -> <copy>`.
- **First seen.** Each Jagex asset is stored in `<asset>/<rev>/`, where `<rev>` is
  the earliest Jagex cache the bytes appeared in. Pack files select from wherever
  the asset lives, and nothing sits at the top of `<asset>/`. Unpacking a new cache
  dedupes against the earlier revisions' folders and stores only new bytes.
- **Authored content.** Content not in the client cache (rs2 scripts, map spawns,
  server sections) goes in the earliest OSRS revision folder it applies to if it is
  official, or in its world's folder (torirs, torirs_extras) if it is custom.
- **New revisions.** When a revision changes a file, copy the newest version into
  the new revision's folder and apply the change there. Unchanged files stay where
  they are, and the new world's lists name them.
- **Revisions in scope.** Only osrs1, osrs243 and the torirs flavors count for now.
  Older caches on disk (184, 222-224, 239, ...) will be backfilled later.

## Done (v3)
- **Phase 1, no root `pack/`:** main f4a3811fd, content 22d0762e53.
- **Phase 2, the torirs_extras world:** main 55d50b887, content a22f4a8ad3.
- **Defect fixes:** main 69eba7ddf, 714a6f279 and 88ab27534; content 4cd4cc2645,
  c53610bc89 and b80d72d8b1.
- **Phase 3, no lanes:** main 7679ac61f and 588105672; content 6d251d6172 and
  c3769c468d.

- **Gaps fixed:**
  - main 2f18a1875: the .ob3 decode; all 675 torirs_extras models now decode.
  - main aa5cb7aa2 and content b7695b11ce: the summoning skill guide's db rows.
  - main 1df531429 and content 8d967be6dc: ravenous_locust's stats.

Pushed to origin and nas: up to main 55d50b887 and content a22f4a8ad3.

Not pushed to v3: everything after that, up to main 1df531429 and content
8d967be6dc. It is on branch `wip/worlds` in both repos. Fast-forward v3 to it
once it has been checked:
- main: v3 = 1df531429, plus this handoff commit
- content: v3 = 8d967be6dc

## In progress: branch `wip/torirs-extras-gaps`
See `docs/handoff/torirs_extras_gaps.md` on that branch, if the gaps agent got as
far as pushing it. If it did not, assume these items are still open:
- the client-run summoning tests (phase1, 4, 4c-f, 5b_runtime, 6b, 7d), using
  manifests/manifest_torirs_extras.ini
- stale lane comments
- tools/check_summoning_isolation.py
- the unregistered selftest_curses_sa_energy_scale

## Phase 4, not started: the first-seen layout
1. **Assets.** In every `<asset>/` folder (models, maps, synth, framemaps, interfaces,
   songs, jingles, samples, patches, fonts, binary, textures, sprites groups), move:
   - bytes OS1 also has to `<asset>/osrs1/`
   - bytes new in 243 to `<asset>/osrs243/`
   Leave torirs and torirs_extras as they are. Rewrite every world's pack files.
   All client caches must come out byte-identical (tools/pack_cache_compare.py).
2. **Dedupe tool.** Add the first-seen dedupe to the cache-upgrade unpack: hash each
   asset against the earlier revisions' folders, and write only new bytes to
   `<asset>/<newrev>/`. Document it in OSRS-Content docs/CACHE_UPGRADE.md.
3. **Authored content.**
   - Move official scripts and spawns from `server/scripts/` to
     `server/scripts/osrs243/`.
   - Move the authored files at the top of `configs/` to the osrs243 folder.
   - Update torirs' and torirs_extras' `scripts.sources`, including their
     `-> copy` lines.
4. **New-revision tool.** Copy each script or spawn file a revision changes into the
   new revision's folder, and make the new world's lists name it.
5. **Docs.** Rewrite the PACK_REVCONFIG.md rule "243 at the pool top" to the
   first-seen rule.

Gates:
- check-pack-revconfigs passes for all four worlds.
- torirsserver-scripts / -torirs / -torirs_extras and check-script-pack-inputs pass.
- All client caches are identical to before.
- All four servers boot (`--check-world` 0 errors, "listening").

How to work:
- Use a private PLATFORM_OBJ_BASE.
- Commit through a temp index; never use the shared index.
- Push only on the owner's word.
- Use Opus agents to implement (owner's instruction).

## Phase 4 step 1: done (assets, first-seen layout)

Branch `wip/worlds-phase4` in both repos. The rule is written up in
docs/PACK_REVCONFIG.md, "First seen: one folder per kind, one subfolder per
revision".

Decisions:
- **Which revisions count.** Only osrs1 and osrs243 (oldest first; `REVISIONS` in
  tools/content_assets.py). A group is in `<kind>/osrs1/` if OS1's cache has its
  bytes, else `<kind>/osrs243/`.
- **One copy.** Bytes OS1 and 243 share are one file in `<kind>/osrs1/`, named by
  both packs. The name it is stored under: an `osrs1/` group that already had those
  bytes (the OS1 unpack's), else 243's name, else OS1's. So the 30 interfaces 243
  shares with OS1 are `interfaces/osrs1/interface_<id>` (OS1's unpack named them),
  named `bob_locator_amulet` etc. by both packs' lines.
- **Category subfolders** (`models/npc/`, `loc/`, `obj/`, `spot/`, `idk/`, ...) are
  part of the group's name, so they go under the revision folder:
  `models/osrs243/npc/...`.
- **Every pack line says file().** pack/osrs243/*.pack (a source) names every
  group's files: `id=name file("osrs243/name")`. pack/torirs and
  pack/torirs_extras inherit it (tools/pack_revconfig_init.py keeps a source
  line's file()); pack/osrs1 comes from tools/content_assets.py, whose pool is now
  only `<kind>/<r>/` for the revision and those before it.
- **`.revision`.** `<kind>/osrs243/` has none (243 is the tree's own revision; the
  tree's walks must see its interfaces and clientscripts). `<kind>/osrs1/` keeps its.
- **Filepack members** are read beside the filepack (cachepack's generic split
  path). The four torirs_extras QBD squares' filepacks now name
  `../osrs243/m<x>_<z>/<n>.bin`.
- **Left at the top** (no pack names them; not Jagex's, or not placeable):
  interfaces displayname, hosidius_strip_rewards, mourning_deathalter_list;
  maps m0_100, m72_56, m72_57, m73_56, m73_57 (custom squares) and the server's
  multiway.csv / instance_singleway.csv; 58 unnamed models (model_5xxxx,
  loc/waves_*, ...); worldmap/areas/thistle_den.wma. gamevals/ was already
  per revision and is untouched.

Counts (groups; "shared" = OS1/243 duplicates collapsed into the one osrs1 file):

| folder | osrs1/ | osrs243/ | shared, dup removed | stale top copies removed |
|---|---|---|---|---|
| animsets | 0 | 11432 | 0 | 0 |
| framemaps | 0 | 2799 | 0 | 0 |
| interfaces | 0 | 964 | 30 | 0 |
| synth | 3623 | 9911 | 670 | 9593 |
| maps | 0 | 2964 | 0 | 0 |
| songs | 496 | 402 | 104 | 396 |
| models | 0 | 63074 | 0 | 183 |
| sprites | 0 | 8829 | 0 | 0 |
| textures | 0 | 1 | 0 | 0 |
| binary | 2 | 2 | 0 | 0 |
| jingles | 265 | 50 | 140 | 174 |
| scripts (clientscripts) | 0 | 10289 | 0 | 0 |
| fonts | 5 | 16 | 0 | 0 |
| samples | 0 | 612 | 0 | 0 |
| patches | 136 | 56 | 0 | 0 |
| defaults | 0 | 2 | 0 | 0 |
| worldmap/geography | 0 | 2115 | 0 | 0 |
| worldmap/areas | 0 | 54 | 0 | 0 |
| worldmap/ground | 0 | 2115 | 0 | 0 |
| dbindex | 0 | 156 | 0 | 0 |
| animayas | 0 | 1059 | 0 | 0 |

"osrs1/" counts 243's groups moved there plus OS1's own top-level files that
belonged there. "Stale top copies" were top-level files byte-identical to a file
already in `<kind>/osrs1/` (left by the earlier OS1 unpack's pooling).

Readers changed to find assets through the pack line's file(), or the tree's
`<kind>/<rev>/`: cachepack (filepack members, interface compacks, `details`,
clientscript bytecode check), torirsserver (component compacks), the editor and
torirsmaped (squares, interfaces, clientscripts, the catalog roots), cs2dom,
runescript-lsp, entity_viewer, rldrive, and the Python tools (name_ids.py gained
`asset_files`, `asset_path`, `tree_asset_dir`, `tree_asset_paths`). A pack line's
name is its first word: readers that took the rest of the line now stop at the
first space.

Not done:
- The editor catalog lists `interfaces/<rev>/` only, so the 30 shared interfaces
  in `interfaces/osrs1/` are not in its interface list.
- 3rd/rscache/tools/map_port and the cache_upgrade unpack still write
  `maps/m<x>_<z>.*` at the top (step 2's dedupe tool owns the unpack).
- A pack line's `file()` is part of pack.stamp's layout_hash and of the server
  pack's input list, so those two files differ from before; every dat2/idx is
  byte-identical.

## Phase 4 steps 3-4: done (authored content, new-revision tool)

Branch `wip/worlds-phase4-p4b` in both repos.

Moved (git renames, 6689 files):
- `server/scripts/<x>` to `server/scripts/osrs243/<x>`: all 113 top-level items,
  6605 files (3432 .rs2, 1035 .spawn, 532 .constant, 422 .varp, 345 .inv,
  203 .npc, the rest the other server sections). Nothing official is left at the
  top; `server/scripts/` now holds only the revision and world folders (osrs1,
  osrs243, torirs, torirs_extras) and the untracked build output.
- `configs/<file>` to `configs/osrs243/<file>`: the 84 authored files
  (20 all.<type>, their 20 .compack indexes, 42 raw config groups,
  examine.loc and examine.npc). `configs/` now
  holds only osrs1, osrs243, torirs and torirs_extras.
- Deleted, not moved: `server/scripts/.skill_construction_compile.lock` and the
  tracked compiled output of four retired worlds
  (`build_{curses,rs2012,summoning,summoning_curses}/script.{dat,idx}`).

Decisions:
- **Everything official is 243's.** No official script, spawn or record was
  checked against OS1: osrs1 compiles its own `server/scripts/osrs1/`. The
  first-seen rule for scripts starts at 243.
- **osrs243 has no `.revision`.** It is the tree's revision; its folders are
  walked like the old top level. Readers find the tree's records through
  meta.ini `[cache] rev_name` (C: `RSCache_TreeConfigsDir`; Python:
  `name_ids.tree_configs`), never a literal `configs/`.
- **Keys under server/scripts keep their root.** Editor document keys and
  overlay keys stay relative to `server/scripts/`, so an official file is now
  `osrs243/areas/...`. The editor's spawn files (`osrs243/areas/edited/`) and
  new quests (`osrs243/quests/<dir>`) land in osrs243 as they used to land in
  every world's walk.
- **Copies.** Every `<official> -> <copy>` line names the official side under
  `server/scripts/osrs243/`. The copies did not move (they are a world's own).
  torirspack's mapspawns now honours `.spawn -> copy` lines read from the
  scripts.sources beside the layout (it ignored them before).
- **New-revision tool:** `tools/new_revision_scripts.py --content <root> --old
  <rev> --new <rev> <path>...` copies each named script or spawn the new
  revision changes into `server/scripts/<new>/`, at its path below its revision
  folder, and writes `pack/<new>/scripts.sources` from the old world's list with
  a dir line for the new folder (after the last revision line) and
  `<every older version> -> <copy>` lines. It refuses (exit 2, nothing written)
  a file the old world does not compile, a non-script, a path outside
  server/scripts, or old == new. A second run extends the list it wrote. Test:
  tools/test_new_revision_scripts.py, run by `test-pack-revconfig-init`.
  Documented in OSRS-Content docs/CACHE_UPGRADE.md, "3b. The new revision's
  scripts, spawns and records".

Not done:
- **Editor-made scripts are compiled by no world.** The editor writes new
  subjects to `server/scripts/edited/<x>/` and shops to
  `server/scripts/shop/edited/`; the old `server/scripts/` dir line compiled
  them, and no list names those folders now. They belong in the active world's
  folder (the editor should write `<world>/edited/...`); that is an editor
  change, not made here.
- The server's text spawn loader (`--spawns` from text) ignores `.spawn ->`
  lines; only torirspack's packed mapspawns honour them.
- Literal `osrs243` remains in C where the editor writes (spawns, new quests)
  and in comments; they should come from the tree's rev_name.
- Python tools that join `server/scripts` with a relative path were fixed where
  a test or audit reads them (gen_dbindex, pack_names_migrate,
  agility_xp_audit, check_quest_journal_banner); the rest were
  not audited.
- The editor was not driven through the agent API for this change; only its
  headless tests were run.

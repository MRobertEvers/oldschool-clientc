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
  a `script.packsources` line `<official> -> <copy>`.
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
   - Move official scripts and spawns from `scripts/` to
     `scripts/<feature>/osrs243/`.
   - Move the authored files at the top of `configs/` to the osrs243 folder.
   - Update torirs' and torirs_extras' `script.packsources`, including their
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

## Phase 4 steps 2 and 5: done (dedupe tool, docs) and step 1's leftovers

Branch `wip/worlds-phase4-p4c` in both repos.

Decisions:
- **The dedupe key is the cache's bytes, not the unpacked text.** A group is
  keyed by the sha256 of its decompressed payload plus the file ids its
  reference table lists (two multi-file groups with one payload and other ids
  are different); an XTEA-encrypted map square is decrypted with
  `pack/<rev>/5_maps.xteas.json` first, and a group that still does not
  decompress falls back to its unpacked files. Text was tried first and was
  wrong both ways: it depends on names (interface components, script
  locals/callees), on the sprite `pack.meta` format and on the decompiler.
  So `tools/content_assets.py` reads the earlier revisions' CACHES
  (`--earlier-cache REV=CACHE`, default `cache.<rev>` in the repo root); an
  earlier revision's file for a group is what its own pack line's file()
  names.
- **Within a revision too** (superseded the earlier "no folding"; see "Curated
  text and one file per value" below). Jagex ships duplicate groups under
  different ids; the first file with a value gets it and every later group
  names it, each keeping its own line and cache group.
- **Seeds.** `--names PACKDIR` takes the committed lines' names (curated
  names survive a re-unpack); `--stems PACKDIR` keeps only where a group is
  filed (OS1, whose text must keep the unpack's names). Only the asset packs
  (`name_ids.ASSET_PACKS`) are read from a seed.
- **Own mode** (`--own`, assumed when `--rev` is meta.ini's rev_name): asset
  folders and asset pack lines only; no `.revision`, no manifest; a file the
  unpack would spell differently is the tree's text and is kept (listed)
  unless `--force`; `--changed-from <older cache>` replaces exactly the groups
  whose bytes changed (a newer cache of the same revision).
- **cache_upgrade.py step 5** is `step_first_seen_assets`: a new revision gets
  `pack/<new>/` (the merged names), `pack/<old>/` is put back as it was,
  meta.ini's rev_name moves, the records are unpacked without `--assets`, and
  the assets go through `content_assets.py --own --names pack/<new>
  --earlier-cache <old>=<old cache>` (same revision: `--changed-from`).
  The CS2 step and the removed-scripts step read scripts through pack
  file(); an unchanged script whose name changed gets a copy in
  `clientscripts/<new>/` and its line is repointed. Hermetic test:
  `tools/test_cache_upgrade_first_seen.py`. Not run end to end: there is no
  cache newer than 243.
- **map_port** (`3rd/rscache/tools/map_port`) `--apply` now needs `--world
  NAME` and writes `maps/<world>/m<x>_<z>.*` with `pack/5_maps.pack` lines
  `file("<world>/m<x>_<z>")`; a base square is found through the base tree's
  `pack/<rev>/5_maps.pack` file(). It builds; it was not run (it needs an
  RS2 rev-727 cache, which this machine does not have).
- **Backfill** (184, 222-224, 239): add to `REVISIONS` in cache order, unpack
  it, then re-unpack every later revision with its committed pack folder as
  `--names` seed. Written up in content_assets.py's docstring and
  PACK_REVCONFIG.md.

Step 1 corrected (the payload key found these):
- 29 interfaces step 1 filed in `interfaces/osrs1/` read the same as OS1's
  but are different bytes: moved back to `interfaces/osrs243/<243 name>`.
  Only `223=peng_emote file("osrs1/interface_223")` is shared.
- 825 sprite packs 243 shares with OS1 by bytes are named in place in
  `sprites/osrs1/` (their 1,884 `sprites/osrs243/` copies deleted); the 8,004
  `sprites/osrs243/*/pack.meta` are the current unpack's format (the palette
  is `pack/osrs243/8_sprites.encoding`, unchanged).
- 9 stale worldmap files (geography 12691, ground 12691/12946) removed.

Reproduction (the strong check):
- cache.osrs243 re-unpacked with osrs1 as the earlier revision, into a
  scratch copy (`--names` the committed pack/osrs243, `--own`): every line of
  all 21 asset packs identical; every file identical except text the tree
  authored on top of the unpack: scripts (headers, locals, var names), 8
  interfaces' component names (barrows_puzzle, boardgames_challenge,
  combat_interface, huntsmans_kit, lunar_contact_npc,
  sailing_boat_cargohold, sailing_sidepanel, slayer_rewards) and two dbindex
  compacks' authored columns. Shared with osrs1: synth 3,772, sprites 825,
  songs 497, jingles 266, patches 136, fonts 5, binary 2, interfaces 1.
- cache.osrs1 re-unpacked alone (`--stems` pack/osrs1): 43,767 of 43,767
  files identical except `interfaces/osrs1/interface_223.{if,compack}` and
  its line: the one interface 243 shares carries 243's curated component
  names, which an OS1-only run cannot know.

Step 1's leftovers:
- interfaces displayname, hosidius_strip_rewards, mourning_deathalter_list
  (ids 589/236/227 in 241-242 caches, renamed or replaced since): Jagex bytes
  no counted cache has, named by no pack, read by nothing. Removed.
- 58 models (8 `model_5xxxx`, 47 `loc/waves_*`, 3 `obj/*manwear*`): named by
  241's pack only, bytes in neither counted cache, read by nothing. Removed.
- The Thistlewick Howl's squares m0_100 and m72_56..m73_57: authored in the
  editor, torirs's content. No 5_maps.pack had ever named them, so they never
  reached a cache. Moved (owner's call, 2026-12-13) to `maps/torirs/`; the
  generator gives them torirs groups (100 = m0_100, 18488/18489/18744/18745),
  so the torirs and torirs_extras client caches gain these five squares.
- `worldmap/areas/thistle_den.wma` (the instance helper's): moved to
  `worldmap/areas/torirs/`. The editor now writes a world's areas to
  `worldmap/areas/<world>/`.
- `maps/multiway.csv`, `maps/instance_singleway.csv`: the server's zone data,
  read by that path for every world (torirs_server_content.c). Left.
- `gamevals/gameval_*` and `gamevals/gamevals.filepack` at the top (242's
  bytes; gameval_10.memberpack differed from 243's): deleted. The raw-group
  index is now `gamevals/osrs243/gamevals.filepack` (243's groups 10, 11,
  14, 16-19); cachepack (cp_tree_dir "gamevals": unpack's export, the
  non-revconfig emit, `exact --src`) and pack_revconfig_init's
  gameval_groups read and write `gamevals/<rev>/`, and every
  `24_gamevals.pack` line is `<id> = <name> file("<rev>/<name>")`
  (was `<id> = osrs243/<name>`). The top of gamevals/ holds only revision
  folders.

Editor: the catalog lists a world's interfaces and clientscripts from its
pack files (pack/<world>/3_interfaces.pack, 12_clientscripts.pack; the
tree's pack/<rev>/ when no world is active; a tree with neither lists
`<kind>/<rev>/` and the top, as before), walking the kind folder
recursively and keeping only the files a line's file() names, each under
the line's name (`interfaces/osrs1/interface_223` is listed as peng_emote);
an interface or script opens through the active world's pack line
(`Editor_DocTreeAssetPath` takes the world). Checked by driving the
torirs-world editor (private binary, settings and lane, under Xvfb) through
the agent API: Kind interface lists 994 (the world's pack lines), Find
peng_emote finds it (id 223), interface_3 (an OS1-only file) and the
removed hosidius_strip_rewards find nothing; Kind cs2 finds the world's own
torirs_settings_get (clientscripts/torirs/, not listed before). No chrome
truncation lines. Interfaces are not opened from the Catalog, so the open
path was not driven; the instance helper's world folder for `.wma` was not
driven either. `editor_if_test` read `interfaces/` (after step 1 only the
three stale files at its top): it reads the tree revision's folder now, 993
interfaces round-tripped, 0 failed.

## Phase 4 steps 3-4: done (authored content, new-revision tool)

Branch `wip/worlds-phase4-p4b` in both repos.

Moved (git renames, 6689 files):
- `scripts/<feature>/<x>` to `server/scripts/osrs243/<x>`: all 113 top-level items,
  6605 files (3432 .rs2, 1035 .spawn, 532 .constant, 422 .varp, 345 .inv,
  203 .npc, the rest the other server sections). Nothing official is left at the
  top; `scripts/` now holds only the revision and world folders (osrs1,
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
  checked against OS1: osrs1 compiles its own `scripts/<feature>/osrs1/`. The
  first-seen rule for scripts starts at 243.
- **osrs243 has no `.revision`.** It is the tree's revision; its folders are
  walked like the old top level. Readers find the tree's records through
  meta.ini `[cache] rev_name` (C: `RSCache_TreeConfigsDir`; Python:
  `name_ids.tree_configs`), never a literal `configs/`.
- **Keys under scripts keep their root.** Editor document keys and
  overlay keys stay relative to `scripts/`, so an official file is now
  `osrs243/areas/...`. The editor's spawn files (`areas/edited/osrs243/`) and
  new quests (`osrs243/quests/<dir>`) land in osrs243 as they used to land in
  every world's walk.
- **Copies.** Every `<official> -> <copy>` line names the official side under
  `scripts/<feature>/osrs243/`. The copies did not move (they are a world's own).
  torirspack's mapspawns now honours `.spawn -> copy` lines read from the
  script.packsources beside the layout (it ignored them before).
- **New-revision tool:** `tools/new_revision_scripts.py --content <root> --old
  <rev> --new <rev> <path>...` copies each named script or spawn the new
  revision changes into `scripts/<feature>/<new>/`, at its path below its revision
  folder, and writes `pack/<new>/script.packsources` from the old world's list with
  a dir line for the new folder (after the last revision line) and
  `<every older version> -> <copy>` lines. It refuses (exit 2, nothing written)
  a file the old world does not compile, a non-script, a path outside
  scripts, or old == new. A second run extends the list it wrote. Test:
  tools/test_new_revision_scripts.py, run by `test-pack-revconfig-init`.
  Documented in OSRS-Content docs/CACHE_UPGRADE.md, "3b. The new revision's
  scripts, spawns and records".

Not done:
- ~~Editor-made scripts are compiled by no world.~~ Done (2026-12-13): the
  editor writes into the folder of what is edited (`Editor_HostServerRoot`:
  `server/scripts/<world>/edited/<x>/`, `<world>/quests/`,
  `<world>/shop/edited/`, `<world>/areas/edited/`; a labelled revision's or
  the tree's revision folder otherwise), and Thistlewick's sheep
  (`m73_56.spawn`) moved from osrs243's edited spawns to torirs's.
- The server's text spawn loader (`--spawns` from text) ignores `.spawn ->`
  lines; only torirspack's packed mapspawns honour them.
- Literal `osrs243` remains in C where the editor reads official files
  (torirs_maped_accounts.c: quest_cheat.rs2, appearance.enum) and in comments;
  the editor's writers take theirs from the tree's rev_name now.
- Python tools that join `scripts` with a relative path were fixed where
  a test or audit reads them (gen_dbindex, pack_names_migrate,
  agility_xp_audit, check_quest_journal_banner); the rest were
  not audited.
- The editor was not driven through the agent API for this change; only its
  headless tests were run.

## Phase 4: first seen by value, not by bytes

Branch `wip/worlds-first-seen-value` in both repos.

The owner's rule, now the tool's: **an asset is filed in the earliest
revision whose unpack has the same value for that group id; later revisions'
pack lines just name that file.** The value is the unpacked asset (the files
the unpack writes for a group), not the cache's stored bytes. The old key was
the sha256 of the decompressed payload, which filed 29 interfaces and 9 sprite
packs in `osrs243/` although they unpack to exactly OS1's files (git blobs
equal), because 243 stores them in its own encoding.

- **The key** (tools/content_assets.py `group_value`, `earlier_values`,
  `first_seen`): the group's file ids from the reference table, plus each file
  the unpack writes for it (its suffix after the stem, its sha256). The
  earlier revision's group with the same id is asked first. Failing that, the
  earliest revision's lowest group with the same value is used (as before:
  46 synths, 372 sprite packs, a song and a jingle of 243's are OS1's at
  another id). Within a revision, later duplicates name the first file
  (see "Curated text and one file per value" below).
- **Which unpack is compared, and why it is reproducible.** The revision being
  unpacked: what the run writes. An earlier revision with
  `pack/<r>/assets.manifest` (OS1): its committed files, which ARE its unpack.
  Each is held to the manifest, so a hand edit stops the run instead of
  steering the dedupe. An earlier revision with no manifest (the old revision
  of a cache upgrade, whose folders hold curated text) is unpacked again from
  its cache, named by its committed pack folder (`--earlier-cache`;
  `--earlier-unpacked REV=DIR` reuses one), and compared with that. The
  answer depends on the caches, the committed pack folders and the unpacker,
  never on text the tree wrote over an unpack. The alternative, comparing
  committed text after normalising names, was rejected: 243's own folders
  carry authored headers, locals and component names that no normaliser can
  tell from a real difference.
- **No normalising, with one exception.** What the unpack writes about a group
  is part of its value: a clientscript's `// <id>` line is inside the text its
  lossless stamp hashes (cs2_compile.c), and an interface's header comment
  names it. The exception is the `//` note opening a sprite `pack.meta`
  (`// Sprite pack <id> -- n sprites.`). The sprite reader skips it, and
  without the exception the 372 sprite packs shared at another id (step 1's
  825) would have come back as copies.
- `--changed-from` (a newer cache of the same revision) still compares the
  cache's bytes (`group_keys`): there the question is which groups Jagex
  changed, and an unchanged group keeps the tree's curated file.

Refiled (the new key found these and nothing else):
- interfaces 29 (`48=bob_locator_amulet file("osrs1/interface_48")`,
  `62=cave_goblin_markers`, ...), sprites 9 (`871=ii_impling_icons_4
  file("osrs1/sprite_871")`, ...), clientscripts 23 (`25=closebutton
  file("osrs1/script_25")`, the closebutton/scrollbar/swapper/inv-drag
  helpers). 243 stores these scripts with the newer trailer, but they
  decompile to OS1's exact text. Their `osrs243/` copies are deleted (99
  files). The 23 scripts' curated text in `clientscripts/osrs243/` (headers such as
  `[clientscript,closebutton]`, callee names, `$parent_*` locals) went with
  them; it is in git history. The lines keep their curated names.
- sprites 56 more lines now name OS1's file of the SAME id instead of a lower
  OS1 duplicate with the same value (`192=miscgraphics2_7
  file("osrs1/sprite_192")`, was `sprite_183`). The bytes are the same file
  content.
- pack/osrs243, pack/torirs and pack/torirs_extras regenerated (`make -C src
  pack-revconfigs`). 243 now shares 5,565 groups with OS1.
- No exception: every refiled group packs back to 243's exact bytes, because
  the encoder is the revision's.

Checks:
- Client caches byte-identical to /home/user/w/pairs/p4v for all four worlds
  (`diff -rq`: only pack.stamp of osrs243, torirs and torirs_extras, which
  differs only in `layout_hash`; osrs1's is identical too;
  `tools/pack_cache_compare.py`: levels 1-3 IDENTICAL).
- Reproduction: cache.osrs243 re-unpacked fresh, with osrs1 as the earlier
  revision (manifest-verified), into a scratch copy of the tree
  (`--names pack/osrs243 --own`): "osrs243 unchanged (148784 files)". Every
  asset pack line and file came back; 10,199 files were kept as the tree's
  authored text.
- `make -C src test-pack-revconfig-init`: test_content_assets.py gained the
  value cases (different bytes with the same unpack are folded; its own id
  first; a shared member file beside other metadata is another group; the
  pack.meta note; a hand-edited earlier file stops the run; an earlier
  revision with no manifest is unpacked fresh). It fails 3 of 12 on the old
  tool.

## Curated text and one file per value (2026-12-13)

The owner's rule, completed: **the first file with a value gets it; every
later group with that value, in any revision and under any id, names that
file.** Only the file is shared: every group keeps its own pack line and is
packed as its own group. And **a shared file keeps curated text.**

- **Restored.** The 23 clientscripts the value refile moved to osrs1 had
  lost the de-obfuscated text of their deleted `clientscripts/osrs243/` copies.
  `clientscripts/osrs1/script_<id>.cs2` now carries it (`[clientscript,closebutton]`,
  `~closebutton_action`, `$parent_*` / `$scrollbar_component0` locals ...),
  carried by the tool itself: content_assets.py run with 243's old seed
  lines and the restored files moved each text into the shared file. All 23
  are one text for both revisions; none needed two files and none carries
  an `@rscache-*` comment. The other refiled groups (29 interfaces, 9 sprite
  packs, and every interface/sprite shared since b670bad360) were compared
  with their deleted copies in git: identical (the deleted `pack.meta`s
  differ only in the palette, which moved to `8_sprites.encoding`). The 8
  interfaces with curated component names are 243-only and untouched.
- **Names in OS1's world.** A shared script calls callees by name, so
  `pack/osrs1/12_clientscripts.pack` gives 110 lines the tree's name where
  the tree's line for the same id has the same cache name hash
  (`26=closebutton_action hashname("[proc,closebutton_action]")`; 31 and 153
  by equal `hashcode()`). The unpack does it (content_assets.py
  `read_idents`), so it reproduces.
- **OS1's manifest and curated text.** `pack/osrs1/assets.manifest` keeps
  the unpack's sha256 (the value every comparison uses);
  `pack/osrs1/assets.curated` records the 23 curated files' own sha256. The
  check accepts either; an unrecorded edit still stops the run, and
  `--curate` records hand edits. Chosen over keying the manifest on the
  compiled bytes because it needs nothing but the unpack and is exact.
- **Within-revision duplicates.** osrs1 sprites 120 groups; osrs243 models
  740, sprites 655, worldmap ground 626, framemaps 347, synth 273, worldmap
  geography 245, animsets 95, worldmap areas 49, samples 8, animayas 5,
  songs 1 now name the lowest id's file (osrs1's framemaps, synth, maps,
  models, samples and songs duplicates already shared one by seed). 152
  osrs1 and 3,788 osrs243 files removed; no duplicate needed to stay apart.
- **Checks.** Client caches: osrs1 and osrs243 identical to p4v (only
  pack.stamp's layout_hash differs); torirs and torirs_extras differ only by
  index 5 groups 100, 18488, 18489, 18744, 18745 (`pack_cache_compare.py`)
  plus pack.stamp. Reproduction: osrs1 `--stems` "unchanged (43615 files)",
  osrs243 `--names --own` "unchanged (144990 files)", 10,205 curated files
  kept. gates.sh all 0; `make -C src test-pack-revconfig-init` passes
  (test_content_assets.py: 15 tests; the new ones fail on the old tool).

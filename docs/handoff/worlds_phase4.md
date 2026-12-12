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

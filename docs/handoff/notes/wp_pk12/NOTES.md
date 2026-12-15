# pk12 notes (area-then-world layout) -- keep current

## Where
- Worktree C:\Users\mrobe\Documents\git_repos\occ-maped-pk12, branch claude/maped-redesign-pk12 (from f551c9d039, content fe3c716402).
- WSL ~/mi-pk12 (code clone of the branch; content ~/mi-pk12/OSRS-Content --shared from the module store, detached fe3c716402;
  cache.osrs1/cache.osrs243 symlinks to ~/mi-pk's). Objdir build_mipk12. Ports 51100-51199.
- Scratch here. tryplan.sh = copy the tool into WSL and plan on the real tree into /tmp/pk12plan (30 s).

## Tools (worktree tools/)
- content_layout.py: home(feature, world, name), split, unpack_dir, build_scripts: the ONE place a path is chosen (Python).
  C twin to write: 3rd/rscache/src/rscache_treehome.{h,c}.
- scripts_move.py plan/apply/check. Tables in it: OWN (worlds' server features), OWN_RECORDS (configs/<world>/ files), TOP (root
  files), SPLITS (rs2012.npc / rs2012.spotanim: the TD records), JOINS (curses.varp, summoning.varp: distinct records).
  refs.tsv = mentions it rewrites; hand.tsv = program lines it cannot (902 lines / 185 files on f551c9d039).

## Step 1 facts (f551c9d039 + fe3c716402)
- 26,939 files move (2 join), 3 .revision markers go, 41,518 list lines in 82 lists, 0 unresolved collisions.
- scripts/ vs configs/ collisions inside one feature+world: 0 (also case-insensitive).
- Saves: no script id by number (save.c `script =` is the RNG's state).

## Waiting on
- PK8, PK10, PK11 merges (main says when). Files not to touch until then: cp_pack.c cp_walk.c cp_revconfig.c
  pack_revconfig_init.py src/editor/* torirs_maped_links.c.

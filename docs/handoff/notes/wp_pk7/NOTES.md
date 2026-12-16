# pk7 notes (server_param everywhere) -- keep current

## Where
- Worktree occ-maped-pk5 now on branch claude/maped-redesign-pk7 (from integration 2aca7022cb). Pin stays 60953c828f.
- WSL ~/mi-pk: code = my branch (sync.sh); content clone branch claude/maped-redesign-pk7 = 999846c5ac
  (SCRATCH: 60953c828f + the conversion; local only + module-store ref transfer/pk7-scratch-converted;
  NOT for the shared line: the conversion is re-run on pk6's tree).
- Scripts: build.sh (pairs in ~/mi-pk/build/pk7keep/<label>), sem2.sh, one.sh, wmake.sh, drive.py, agent_start.sh.
- Base pairs: pk7keep/base (60953c828f), converted: pk7keep/conv; trees build/pk7tree/{base,conv}.

## Commits
- ef06596aab converter + packer refusals + writers (dump, organize slot, effective) + tests
- 8dbb48722a godwars manifest reads server_param; d04265dfee docs part 4;
  0698935615 + 6d51ab271d Record panel picks the kind of a new param.

## Results (60953c828f converted)
- Converter 8.5 s: (a) osrs243 npc 190,320 obj 706,781 loc 383,627 struct 163; torirs loc 18 obj 40;
  (b) osrs243 npc 25,330; (c) 0; param=default stated 96,831; serverfields 38; total 1,403,148 in 2,887 files.
  Second run 0. No stops.
- Clients 0 diff vs 60953c828f builds (all four); osrs243/osrs1 == official; servers 32/4 + 255/32 only;
  checker 0 x4; dumps regenerated identical; staleness green; osrs243 build 52 s -> 51 s.
- Row refusal shown on the real tree: thug, misthalin_underground.npc:122 attackrate -> "Jagex's cache does not
  state it on this record: write server_param".
- WSL check-maped 124/124; e2e 145/0; -extras 49/0; -revision 11/0; -play 0 failed. Windows: running.
- Editor live: greyfang `param:next_loc_stage` -> "server only (no client cache holds it): written as server_param";
  `param:magicdamage` (Jagex, world record) -> param.

## Not done / for others
- pk6's branch readers: tools/organize_unpack.py, tools/organize_records.py (read param= as evidence: must read
  server_param as the record's param too).
- The code at/after ef06596aab builds only converted content (the packer refuses the old form): merge with the
  re-run conversion.
- Windows check-maped (6d51ab271d + 999846c5ac, alone): 123 targets, 122 pass, 1 skip, 0 UNEXPECTED. Worktree removed. HANDED BACK.

## The real conversion (on pk6's 8b9af2c34f)
- Code: 79815444ef merge of integration 24185b89c4 (clean); 599a6fd762 pin -> content 3c20ae2bfa (on 8b9af2c34f),
  module-store ref transfer/pk7-content. Counts identical to the scratch (1,403,148 changes; 3,046 files).
- Proof vs 8b9af2c34f built with 24185b89c4: clients 0 diff x4; osrs243/osrs1 == official; servers 32/4 + 255/32;
  checker 0 x4; converter 2nd run 0; resolve --require-homes 0 problems == committed; organize osrs243 7690 written
  0 new 0 deleted, osrs1 2846, git clean; organize_folders plan 0; unpack --organized 0 value diffs, nothing written;
  check_world_files 0; staleness 0; trace 0 (export/generated/_unpack) in 4 builds + 2 session seeds.
- Tests: WSL check-maped 126/126; quick tier every case the same (881 s); devstore codec 51/0, store 71/0;
  serve 35/0; e2e 145/0; -extras 49/0; -revision 11/0; -play, -accounts, session-play 0 failed.
- Windows check-maped (alone, content worktree wp_pk7/content at 3c20ae2bfa): 125 targets, 124 pass, 1 skip
  (test-live-editor, as before), 0 UNEXPECTED, 50144 checks. Worktree removed, OSRS-Content empty dir again.
  WSL 87 GB used (home 77 GB); C: 23.9 GB free. HANDED BACK.

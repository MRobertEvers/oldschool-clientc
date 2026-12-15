# PK10 notes: STOPPED ON THE OWNER'S ORDER, 2026-12-15. PARTIAL, NOT MERGEABLE.
(Older notes: NOTES_before_rewrite.md. They describe the replaces/ rule, which is ruled out.)

## Heads
- Code: claude/maped-redesign-pk10 = 651e87887e0f0fd9880c1fa74676417fe046712a (Windows worktree occ-maped-pk10). Its tree = 1f77bbc85a + the content pin.
  WSL clone ~/mi-pk10 is at 1f77bbc85a; nothing exists only there. Its untracked
  manifests/manifest_torirs_extras_mapeditor_pk10.ini is a scratch manifest, not work.
- Content: 938c01f11b21aa901b9163a47fea847fac609577 (pk10b in ~/mi-pk10/OSRS-Content) = refs/heads/transfer/pk10-content
  in the module store. On fe3c716402: 4df834c6b6, 36a75e1bd7, 938c01f11b.
- Merged base: integration f551c9d039.

## The design in force (owner)
A world's lists name its files, whole, from any world. No overrides, no replaces, NO path rule in the packer, no
exceptions. Membership = cp_pack.c client_member (one function). One encoding (client_view_finish, cp_order).
No edits in src/editor, src/torirsmaped, src/maped/test: PK8 owns them (took 31c7a2c0f7 and a35efbdbc4).

## Proven on 1f77bbc85a + content 938c01f11b (accept.sh n6, output n6.txt)
- 4 worlds build from nothing. Clients vs base2: 0 of 39799 / 121692 / 121697 / 123896 differ.
- osrs243 and osrs1 clients equal the OFFICIAL caches (0 differ).
- Behaviour checker 0 / 0 / 1 / 8 = the 9 accepted enums. check_world_files 0 problems, staleness rc 0,
  check-pack-revconfigs rc 0.
- Server groups that differ from base2: osrs1, osrs243: 32/0 32/4 255/32; torirs, extras: + 2/8 255/2.
  Same groups as before the rewrite; NOT re-explained group by group on this head.
- Refusal count (measured earlier with integration's tools, content 36a75e1bd7): osrs243 loc category 3852,
  loc desc 3475, npc desc 3107, obj category 32, all server-routed; osrs1 0; any other key 0.

## Proven only BEFORE the rewrite (b3aa930080 + 36a75e1bd7): must be run again
WSL check-maped 126/126; devstore serve 35/0, codec 51/0, store 71/0. Slow tier (6 rows) passed even earlier, pre-merge.

## Not run on the rewrite
check-maped, incremental quick, devstore, slow tier, Windows table (never run at all), editor driving,
the arbitrary-path experiment, any test of the new refusals.

## Known failures and things now wrong in the tree
- tools/test_world_copies.sh: last run 12 of 23 failed (relative scratch path, since fixed, not re-run). It tests
  replaces/ copies and has an expected-fail line in tools/check_maped.expect: to be replaced (step 1).
- tools/torirspack_incremental_check.sh: the quick tier failed on the floor case; cases rewritten in 97be3dac95,
  never re-run, and it still points at replaces/ paths (colosseum.enum, underlay).
- src/maped/test/live_e2e/run.sh also points at replaces/ paths: PK8's file, "waits for PK8".
- A save of enum_3504 or varp_hw26 on torirs may write a second statement: the editor only knows
  configs/<world>/ and replaces/ as the world's own. "waits for PK8" (parts of maped-live-e2e).
- docs/PACK_REVCONFIG.md: the "*Temporary:* ... replaces/ ... PK12" note is wrong. src/Makefile's
  test-world-copies comment too.
- src/torirspack/torirspack_policy.c:493,565 still accepts/lists client_keys; torirspack_main.c:714 still names
  server_client_keys.txt: delete both.
- Fixtures test_organize.py, test_server_param.py, unpack tests: not run against the new membership.
- organize/unpack's choice of a new file's path is not in one function yet.

## Next three steps
S = this folder. Commands run in WSL: wsl.exe -e bash -lc '...'
1. Replace test_world_copies.sh with tools/test_world_files.py + target test-world-files. Measured: a config+asset
   `cachepack pack --revconfig <tree>/pack/torirs/pack_revconfig_torirs.ini --output client --out D --exact` takes
   35 s alone (86 s cpu), no sscompile needed: an EMPTY server/scripts/build_torirs/scripts.pack in the scratch tree
   is enough. That is over the fast tier's "seconds alone": either a [dat2_pack:client] reduced to index 2, or a
   small fixture. Cases: each type's first server/scripts/osrs243 file moved to an arbitrary path (PK8's
   experiment), every listed file moved, at least one under server/scripts/areas/area_x/torirs/ -> client identical;
   name, op and param edit on a loc, npc, obj reach the world's client; osrs243 with an unstated key and param ->
   refused with file:line; a listed file removed -> the backstop names the record.
2. Fix the list above, then: bash $S/sync.sh; bash $S/cm.sh r1 (check-maped, ports 50900); then the quick,
   devstore and slow rows as in $S/final.sh (edit its test names and labels; slow.sh one at a time).
3. When PK11's commit A is green on claude/maped-redesign-pk11: merge code + content, switch client_member to the
   pinned lines of pack/<world>/<type>.pack, delete [sources] configs (cp_revconfig.c ~331-399, torirspack_policy.c
   ~467, torirspack_submit.c ~794, revconfig_new.py, pack_revconfig_init.py, the inis; torirs_maped_import.c:444 and
   torirs_maped_links.c:321 are in src/torirsmaped: ask main/PK8) and the last .revision reads. Then
   bash $S/accept.sh n7, all tests again, the Windows table alone, the final grep (replaces, configs/,
   server/scripts/, .revision, client_roots, organized, rank) with every hit accounted for, squash the WIP commits.

## Traps
- accept.sh/build.sh need a NEW label (build/keep/<label> must not exist). base2 is the reference: do not delete it.
- A server-routed key the cache row lacks must become `=default` in the client view, not vanish (1f77bbc85a).
- Do not encode keys one at a time to find opcodes: loc sound/ground keys validate together.
- wsl.exe fails with 0x8007274c when the machine is loaded: wait and retry; never wsl --shutdown.
- Never git add -A / commit -a in the worktree.
- OSRS-Content and cache.osrs243 in the Windows worktree are JUNCTIONS (content worktree $S/content/repo, now at
  938c01f11b; occ-maped/cache.osrs243). Remove with cmd /c rd, never a recursive delete; then recreate the empty
  OSRS-Content dir and git worktree remove the content worktree.
- Still to delete in WSL: ~/mi-pk10b (throwaway worktree), ~/mi-pk10/build/{pk10agent,sessions,inc*,cnt,keep/n4}.

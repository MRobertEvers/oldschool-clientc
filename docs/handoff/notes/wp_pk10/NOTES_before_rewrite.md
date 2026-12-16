# pk10 notes (delete the rank merge) -- keep current

## Where
- Worktree C:\Users\mrobe\Documents\git_repos\occ-maped-pk10, branch claude/maped-redesign-pk10 from 656c360414.
- WSL ~/mi-pk10 (code branch claude/maped-redesign-pk10 local; content ~/mi-pk10/OSRS-Content branch pk10 from 3c20ae2bfa).
  caches copied from ~/mi-pk. Objdir build_mipk10. Ports 50900-50999.
- Scratch: this folder. measure.py <content> [worlds] = step-1 measurement (measure1.txt).

## Step 1 (sent to main)
- 15 records in two listed files: torirs 3 (enum_3504, varp_hw26, varp_hw26_2), extras 12 (7 summoning enums +
  enum_3504; 2 own varps + hw26 x2). osrs1/osrs243 0. Proposal: all to replaces/ whole-file copies. Waiting.
- Main accepted (a)(b). Content 306326f9a2 (branch pk10 in ~/mi-pk10/OSRS-Content): 8 copies; clients 0 diff;
  servers 2/8 32/0 32/4 255/2 255/32; checker: 9 enums (record bytes). enumrows.py decodes 2/8 from a server cache:
  3504 old 11 rows first-match 0=15fps..; new 6 rows 0=5fps. 8 summoning enums: first-match maps EQUAL, row count
  49->25 (1497: 19->10). Server readers: enum_681 (diary_varrock, clientofkourend, xmarksthespot, quest_xp_lamps,
  macro_genie: enum(int,stat,enum_681,slot)), enum_680 (pest_shop.rs2 enum(stat,string,...)); no enum_getoutputcount
  on any of the nine; enum_3504 read only by client CS2 (scripts/torirs/torirs_fps_cap_*.cs2). No script fix needed.
- Code so far (Windows branch): packer refusal (cp_merge.c), walk revision flag + copy sort (cp_walk.c), arity/
  rank_multi gone (cp_records.c, format TRPRECS3), membership dead code gone, client_keys debt list + writer + parked
  organize gone, except() refused (rscache_packrevconfig.c), tools (revconfig_lists, pack_revconfig_init, revconfig_new, LSP).
- Scripts: build.sh LABEL CODE OBJ [worlds]; diff.sh; sem.sh; enumrows.py; cm.sh LABEL; move15.py; names_fix.py.
  Pairs: ~/mi-pk10/build/keep/{base,n0,n1}. Base code worktree ~/mi-pk10b (656c360414).

## State (after editor + docs)
- Content: 306326f9a2 (8 copies), 64aa176c8f (client_keys lines + server_client_keys.txt gone; 4 revconfigs regenerated).
- Code WIP commits on claude/maped-redesign-pk10 (squash at the end). WSL check-maped 126/126 (cm_e).
- Editor rule (cfg_base_files): on a world a revision record saves to server/scripts/<world>/replaces/<same path>
  (copy of the revision file or of another world's copy the list names; list line takes that file's, official-hash
  note); dump record refused on a world; a record no file states -> configs/<world>/. world_record_pin and
  Editor_HostCfgWorldRecord deleted. Editor record layers (Record panel tabs, generated label) left as UI.
- Tests changed: test_organize (fixture single statements + refusals 8: stated twice pack+organize, client_keys,
  except()), test_server_param (fixture), test_packrevconfig (except refused), test_pack_revconfig_init (world table
  naming revision record refused), editor_records_lookup_test (final rule), minimap_edits_test (organized homes, copies).
- Resume: bash accept.sh <label> (builds 4 worlds, diff vs base, checker, official, cwf, staleness);
  editor/prep.sh then editor/start.sh <label> <manifest>, editor/drive.py <label> open npc goblin ...

## Commits (squashed, Windows branch claude/maped-redesign-pk10)
3337d3d7df cachepack; 13986d49c4 tools; 31c7a2c0f7 editor; 981d4a11b8 docs; a9ef76d7bd content pin -> 64aa176c8f.
Content transfer ref: module store refs/heads/transfer/pk10-content = 64aa176c8f (306326f9a2, 64aa176c8f on 3c20ae2bfa).
## Acceptance n2 (code = these commits' tree, content 64aa176c8f)
clients 0 x4; official 0/121692, 0/39799; servers osrs1/osrs243 32/0 32/4 255/32 (ini regenerated, server_client_keys.txt
not read); torirs/extras 2/8 32/0 32/4 255/2 255/32; checker 0,0,1(enum 3504),8 (the nine enums); cwf 0; staleness 0;
check-pack-revconfigs 0. WSL check-maped 126/126.
## Editor driven (WSL offscreen, agent): torirs t1: 3 records open from copies ("torirs's own record"); hans wanderrange
5->7 saved -> server/scripts/torirs/replaces/areas/area_lumbridge/configs/lumbridge.npc whole copy, list line swapped
with official-hash note; Submit applied in 9 s (1 config group reloaded, generation 2). extras x1: 12 records open from
copies (torirs's two labelled "torirs's, which torirs_extras's list names"); varp_hw26 protect (torirsmapedctl cfg-set +
Save all) -> torirs_extras/replaces/seasonal/configs/halloween.varp copied from torirs's copy (diff = protect line),
list line took torirs's copy's line, note kept; Submit: build ok, "needs Restart world" (varp, boot-only).

## MERGE with integration f551c9d039 (PK9) and re-made content
- Code: 2baef0b2cb merge (PACK_REVCONFIG.md: PK9's rewrite + my deletions re-applied; "Server records: one record,
  two sections" KEPT -- it is the server cache's binary record format, my earlier deletion of it was a mistake).
- Content re-made on fe3c716402 with the merged tools (move15.py, names_fix.py, regen 4 packs): 4df834c6b6 (the
  worlds' 8 files, names, except() out), 36a75e1bd7 (client_keys gone, revconfigs regenerated). transfer/pk10-content
  = 36a75e1bd7 (force-pushed over the old 64aa176c8f). Pin b3aa930080.
- Owner ruling (via main): NO path rules. The replaces/ marking stays as the ONE temporary path rule (comment at
  cp_walk.c listed_push, line in PACK_REVCONFIG.md), removed by PK12. Don't call the worlds' files copies.

## PK12 brief: path rules still in the packer (file:line at a35efbdbc4/b3aa930080)
- cp_walk.c:86-115 listed_push: `revision` = file under <rank0_root>/ (configs/<rev>/, the export folder) or, for an
  organized type, under server/scripts/<rev>/ or server/scripts/<w>/replaces/ (THE replaces rule); copy_tail sort
  (cp_walk.c:177-200 sort_path/compare: revision files first, replaces files sorted as server/scripts/<rev>/<p>).
- cp_walk.c:255 cp_walk_revision (pointer lookup of that flag); callers: cp_pack.c:3156 (pack_type merge),
  3823 (missing), 3929 (server half), cp_organize.c:1581, config/cp_db.c:771.
- cp_merge.h CP_MergedRecord.revision (from the above). Readers: cp_pack.c:1104 record_is_client; 1282-1318
  routing_client_member (rank0/organized clauses); 1723 params_defaults_check; 1887 server band defaults_note;
  3344-3365 pure client revision branch (`!rec->revision` skip; cp_merge_organized + client.crcs held).
- cp_pack.c:3250-3300 pure client's world records: files directly in ctx->client_roots (realpath of the file's
  folder vs the client-root folders), loaded into the second set `pure`, encoded CP_VIEW_AS_WRITTEN.
- cp_revconfig.c:955-1060 rv_client_roots: client-root folders = folders of the type's client tables plus
  `.revision`-marked configs roots (path + marker file); also decides `world_output`.
- cp_merge_organized (cp_merge.c, set by cp_pack.c:94, cp_revconfig.c:510/530): "the list names no export" (a path
  test of configs/<rev>/all.<type>), selecting client.crcs membership vs export-rank-0 membership.
- cp_organize.c:1537-1557, 2189-2190: organize reads only revision files by prefix (configs/<rev>/, server/scripts/
  <rev>/) -- organize is a revision tool writing homes; arguably fine (it chooses which files to rewrite), but list it.
- Not packer: editor cfg_base_files writes the world's file under server/scripts/<world>/replaces/<same path>
  (editor_host_local.c) and links classify replaces/ (torirs_maped_links.c) -- waiting on the owner's folder ruling.
## PK12 design (sketch)
1. Membership by id tables + client.crcs, never by folder: a record is in a world's client iff the layout's client
   tables name it AND (it is a world pin -- a name in the world's own client table -- OR the revision's client.crcs
   says the cache holds its id). Labelled revision: client.crcs only. One record set; delete `pure`, client_roots.
2. One encoding: view = the block's client keys and `param=` lines (server fields and server_param out). Where the
   record's id has a stored .order row: keys the row has in the row's order and form, any other stated key after
   (cp_order_apply with stated_only=0); `server_section` keys (loc/npc desc, loc/obj category) the row lacks go to
   the server half only. No stated_only drop.
3. Labelled revision refusal: at order_rearrange's unnamed opcodes (the tokens of the encoded record the row does not
   name) -- refuse unless the opcode is a server_section key's. Needs an opcode->key map for the message and the
   exemption: take it from the codec's key tables (cp_<type>.c encoders) or record per-opcode key names in the
   order row at unpack; NOT from encoding one key alone: the loc encoder validates whole records (ambient sound
   keys soundid/soundmintick/..., contourground/contourgroundtype) and refuses a lone key (tried: e7fe25cbc9,
   reverted d1853f4fc0; osrs243 and torirs then failed to build).
4. Count first on osrs243/osrs1 (expected 0 besides server_section keys: unpack --organized holds home blocks to
   the cache); stop and list if not 0.
5. Then: record_is_client / routing_client_member / params_defaults_check / defaults_note get their "is this the
   cache's record" answer from client.crcs or the base cache, not `rec->revision`; re-prove the SERVER half byte for
   byte (these feed it). Fixtures with an export layout (test_organize before organize, editor fixtures) need the
   same id-table membership (no client.crcs there: the base cache's substrate).
6. Proof: tools/test_world_copies.sh (slow tier) -- the `elsewhere` case is declared an expected FAIL in
   tools/check_maped.expect and must turn green (drop the fail line); WORLD_COPIES_ADD=1 turns on the op/param
   cases (a key the cache lacks reaches the world's client).

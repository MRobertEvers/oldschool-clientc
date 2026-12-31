# Server cheats / quest selftests / instances

Repo researched: /Users/matthewevers/Documents/git_repos/3draster-quest-driver
(NOT /Users/matthewevers/Documents/git_repos/3draster — untouched.)
That was the lane-quest-driver worktree, since merged into `v3` and retired; read
its paths as paths in this checkout. Line numbers are of the time of research.

## A. Cheat dispatch path

Client (typed `::foo`):
- src/game/rs_chat.c:825-843 — chat input widens the allowed typed-char range
  to 126 only when the line already starts with `::` (lets `~`,`{`,`|`,`}`
  through), reference behaviour.
- src/app/app_frame.c:1836-1861 — on Enter, if input starts with `::`:
  special-cased `::clientdrop` (local disconnect sim), else the `::` is
  stripped and the remainder is sent via `net_out_client_cheat(...)`
  (src/net/net_out.c:1746) as packet **PKTOUT_NAME_CLIENT_CHEAT**.
  Also reachable via `App_SendCommand` (src/app/app_net.c:53-73), used by
  `TORIRS_SIM_CMD` (src/main.c:3128), `TORIRS_NET_CHEAT` boot cheats
  (src/app/app_tick.c:100-200+), and CmdBus EXEC_TEXT
  (src/app/app_frame.c:1827-1839). `app_client_cheat` (app_net.c:22-51)
  intercepts ONLY the purely client-local `lootkill` cheat before anything
  is sent to the server.

Server:
- Packet table: `{ PKTOUT_NAME_CLIENT_CHEAT, handle_cheat_packet }`
  (src/torirsserver/torirs_server_world.c:11432) -> `handle_cheat_packet`
  (:9788) -> `handle_cheat` (:9503).
- `handle_cheat` (:9503) now does two things only: read the
  newline-terminated body off the wire (`::` already stripped by the client;
  a leading `~` server-side namespace escape stripped here), then call
  `cheat_dispatch` (:9406) and say "Unknown command" when it answers NONE
  (:9521).
- `cheat_dispatch` (:9406) is THE dispatch, and the only one:
  1. **Content first**: `ToriRSServer_ScriptsRunDebugproc(srv, text)` (:9444)
     looks up `[debugproc,<name>]` in the RuneScript tree. RAN -> return
     (content owned it). FAILED -> `say` an error and return FAILED.
     NONE (no such debugproc) -> falls through.
  2. **Then the C ladder**: `ToriRSServer_RunCheatLadder(srv, player, text)`
     (:9459), defined at :7855 -- the `strncmp`/`sscanf` ladder lifted whole
     out of the old `handle_cheat` body, now returning a verdict instead of
     `void`. It ends in three bare `sscanf` fallbacks with no `strncmp` guard
     (`item %d %d` :9409, `tele %d %d [%d]` :9430, `npc %d` :9441) and then
     TORIRSSERVER_TRIGGER_NONE.
  - The dispatch order is explicit in `cheat_dispatch`'s own banner
    (:9416-9426): "content first, exactly as `[if_button]` is dispatched...
    a cheat writable without touching the engine... LostCity has no C-side
    cheat that a debugproc could not replace."
  - `cheat_dispatch` is shared by the packet handler and by
    `ToriRSServer_RunCheatForTest` (:9477) "so the two can never drift -- a
    test that reaches a cheat through a different dispatch order is testing a
    program nobody runs" (:9397-9399). §B below is that path.

### Complete engine (C) ladder -- every strncmp/sscanf literal in `ToriRSServer_RunCheatLadder`

Line numbers are torirs_server_world.c, current as of 2026-09-19; the ladder
moved out of `handle_cheat` into `ToriRSServer_RunCheatLadder` (:7855) and
every line below shifted with it.

| literal | line | meaning |
|---|---|---|
| `checkpoint` | 8520 | `::checkpoint <leg>` -- quest-harness only (seam30; docs/quest_authoring/relay.md "Checkpoints"): writes the player through the save serialiser in checkpoint mode (every non-zero varp of any scope plus a `[random]` section with the player's streams) to `<TORIRSSERVER_SAVES>/checkpoints/<leg>.ini`. FAILED, naming why, while a dialogue or interface is open, a script is parked on the player, or combat runs on either side |
| `clockskip` | 8603 | `::clockskip <minutes>` -- a GRIND FAST-FORWARD for a real-time wait (seam33; see the fast-forward list below): moves the world's wall clock forward by `minutes` (1-10080 per call, a year in all), `srv->clock_skip_minutes`, added to every CLOCK_REALTIME read content sees (`date_minutes`, `date_runeday`, through `ToriRSServer_WorldRealtimeMs`). Writes `%date_minutes` (varp 3078) at once and answers `Clock skipped N minute(s): date_minutes M, T minute(s) ahead of real time.` Zero, negative, malformed or out-of-bounds -> FAILED (a backward clock would read every `date_minutes - stamp` negative). World state, never saved or checkpointed: a relog re-boots the embedded server and the clock is real again. Driven as `t.clock.skip(minutes)` (quest_driver/world.lua) |
| `setvar ` | 7878 | `::setvar <varp\|varbit> <int\|^constant>` (the name spelled with its kind and id, `varp_qp`, `varbit_anma_main`: OSRS-Content/docs/VAR_NAMES.md) writes one named var through the same setter the `%var =` opcode uses (transmit + listeners). Resolves the name via the varp pack then the varbit pack (`cheat_varp_from_name` :7526, `cheat_varbit_from_name` :7546, `^constant` :7557); a varp that carries varbits is refused by name (:7929), an unknown name is FAILED (:7953). **First in the ladder on purpose** (:7871-7876): the three bare `sscanf` fallbacks at the bottom match on SHAPE, not on a name, so a branch added after them can be swallowed by a mistyped argument |
| `transmog` | 8766 | `::transmog <npc_symbol>` / `::transmog off` (seam34) -- draws the caller as that npc, or as himself again: exactly what `p_transmogrify` does (sets `transmog_npc` and raises the appearance mask, so the appearance block carries the 0xffff entry and the npc id). The ladder twin of LostCity's content `[debugproc,transmogrify](npc $npc)` (quest_mm `ape_atoll_dungeon.rs2:182`), reaching any npc for any quest or minigame that transmogs the player. Answers `Transmogrified into <name> (npc N).` / `Transmog cleared.`; an unknown npc or no argument -> FAILED (with suggestions). The body only: the stance stays what content set. Selftest stanza `::transmog draws the caller as an npc`; conformance `seam.transmog_draws_the_npc` |
| `kill ` | 7957 | `::kill <npc_symbol> [radius]` -- lethal damage to the nearest matching npc through the normal death path, so `npc_death_step` reaches CORPSE and the npc's `[ai_queue3,...]` fires. A radius, not the whole world (:7973). No match -> FAILED |
| `passive` | 8214 | `::passive <npc_symbol>` -- that npc TYPE stops STARTING fights for the rest of the session, and the single-way claim its live npcs hold is dropped on both sides; `::passive off <npc_symbol>` restores one, `::passive off` restores all, bare `::passive` lists what is held. A TEST AFFORDANCE for the quest suite: see §F. No match / no such type held -> FAILED |
| `talk` | 8045 | `::talk <slot\|name> [op]` fires `[opnpc<op>]` on an npc without a right-click |
| `setting ` | 8112 | `::setting <varbit> <value>` mirrors an All Settings row write |
| `minimap ` | 8152 | `::minimap <0..5>` forces a native minimap state |
| `ifhide ` | 8161 | `::ifhide <uid> <0\|1>` toggles a component's hidden flag |
| `layout ` | 8171 | `::layout <0\|1\|2>` Fixed/Resizable Classic/Modern, via a synthesized IF_BUTTON |
| `style` | 8219 | `::style <0-3>` sets attack style (accurate/aggressive/defensive/controlled) |
| `setlevel` | 8244 | `::setlevel <stat> <level>` sets a stat's level (base + xp to threshold) |
| `wield ` | 8273 | `::wield <item_name\|objid>` (resolved like `::give`) runs the real OPHELD-equip path on a backpack item; every miss answers FAILED naming it (seam29), and run.py's setup loop reads the worn container back |
| `equipstats` | 8316 | `::equipstats` opens the equipment bonus screen |
| `run` | 8324 | `::run [0\|1]` toggles the run-energy option -- SHADOWED: content's `[debugproc,run]` (general/osrs243/misc/cheat_run.rs2) answers first and SETS run energy to N%, so no cheat turns the orb off; use a fixture with `run_toggle = 0` (seam35) |
| `god` | 8338 | `::god [0\|1]` player invulnerability; heals to full on enable |
| `bank` | 8363 | `::bank` opens the bank |
| `fight` | 8372 | `::fight [slot]` engages an npc (nearest attackable if no slot given) |
| `useon` | 8422 | `::useon <a> <b>` synthesizes OPHELDU on two named items (giving them first if absent) |
| `give` | 8525 | `::give <name> [count]` adds an item to the backpack by display/gameval name |
| `spawn` | 8592 | `::spawn <npc_name\|id> [count]` spawns npcs by name (capped at 20), `despawns_on_death=1` |
| `vesselgoto` | 8685 | teleport under a name content doesn't own (`::tele` is claimed by `[debugproc,tele]`, see below) |
| `vesselwater` | 8717 | ASCII-dump sailable tiles around the caller |
| `vesselspawnat` | 8771 | spawn a boat at an exact tile |
| `vesselspawn` | 8897 | find real ocean and build a sailing instance |
| `vesselsail` | 9035 | crew/sail state debug |
| `vesselboard` | 9077 | board the lowest live hull |
| `vesselop` | 9147 | vessel op debug |
| `vesselseq` | 9194 | vessel animation debug |
| `helm` | 9231 | take the helm |
| `sails` | 9271 | sail state |
| `speedup`/`speeddown` | 9290 | vessel speed debug |
| `reverse` | 9313 | vessel reverse debug |
| `vesselstep` | 9335 | `::vesselstep <dx> <dz>` walks the caller a few tiles (deck-rider testing) |
| `goto` | 9388 | `::goto <x> <z> [level 0-3, default 0]` -- an ABSOLUTE tile through `ToriRSServer_WorldTeleport`, under a word content does not own. This is the movement cheat a quest test uses (`t.player.goto_tile`, quest_driver/pointer.lua): a Quest Helper `WorldPoint` has no name in `tele_destinations.rs2`, and `::tele <x> <z>` cannot carry one -- see the `[debugproc,tele]` note below. A level outside 0-3 prints `::goto - level must be 0-3, not N.` and moves nobody (a typo earns a message, never an assert). |
| `item %d %d` (sscanf, no strncmp) | 9409 | `::item <objid> [count]` -- id-keyed twin of `::give` |
| `tele %d %d [%d]` (sscanf) | 9430 | `::tele <x> <z> [level]` -- **unreachable in this content pack**: `[debugproc,tele]` claims the word and answers `::tele - nowhere called 2951` for a coordinate (measured 2026-09-19). Kept, and given `::goto`'s optional plane and messages, so the two spellings cannot disagree; the plane defaults to 0, not to the caller's current plane. Use `::goto`. |
| `npc %d` (sscanf) | 9441 | `::npc <id>` -- id-only ancestor of `::spawn`, spawns onto level 3 (a known long-standing quirk) |

Verdicts: every branch lifted out of `handle_cheat` answers RAN, including
the ones that print "Usage: ..." -- the command exists and was understood
well enough to refuse. Only `::setvar` and `::kill`, the two branches the
split added, answer FAILED, which is what lets a test tell "no such
variable" from "it worked" (:7838-7849). Falling off the end is NONE, and
the caller owns "Unknown command".

### Not in the C ladder: content debugprocs and the grind fast-forwards

Not in the C ladder at all: `die`, `killall`, `hit`, `heal`, `xp`,
`pray`, `quest`, `stage`, `skip`, `invincible`. Where these exist they are
**content debugprocs**, resolved by `cheat_dispatch`'s content-first step:
- `[debugproc,tele]`, `[debugproc,telefind]` --
  OSRS-Content/osrs-content/scripts/general/osrs243/misc/cheat_tele.rs2:51+
  -- a `string` cheat (coord literal or curated name, see §E) that answers
  the packet BEFORE the C ladder's own `tele %d %d`/`vesselgoto` ever see the
  word "tele".
- `[debugproc,xp]`, `[debugproc,xpdrop]`, `[debugproc,xpqueue]` --
  .../general/scripts/misc/cheat_xp.rs2:13+ -- `::xp <stat> <amount>` calls
  `stat_advance`.
- `[debugproc,pray]` -- .../skill_prayer/scripts/cheat_prayer.rs2:19 --
  `::pray <0-N>` toggles a prayer through the same `~prayer_toggle` the
  prayer book uses, auto-granting the required level.
- `[debugproc,die]` -- .../player/death.rs2:419 -- `::die` runs the *whole*
  death sequence via `~player_death_trigger` -> `queue(player_death,...)`.
- `[debugproc,twocats_growpotatoes]`, `[debugproc,mortton_repairtemple]`,
  `[debugproc,misc_earnapproval]` --
  .../quest_atailoftwocats/scripts/twocats.rs2:890,
  .../game_mortton/scripts/flamtaer_temple.rs2:498 and
  .../quest_misc/scripts/misc_debug.rs2 -- the three GRIND
  fast-forwards, and the shape every future one copies: each walks the
  quest's own advance body in a guarded loop and skips only the WAITING,
  never the logic. `::mortton_repairtemple` needs `^mortton_ulsquire_temple`,
  Crafting 20 and a hammer; it spends the player's real swamp paste,
  limestone bricks and timber beams through the real `~add_temple_resources`,
  is resumable, and prints either `The temple is repaired after N repair(s).`
  or `Temple repair stopped at N% after M repair(s) - bring more limestone
  bricks, wooden planks and swamp paste.` -- 150 repair actions a driven run
  has no budget for (QUEST_AUTHORING.md trap: ~2,000 server ticks per run).
  `::misc_earnapproval` (seam10, 2026-09-23) is Throne of Miscellania's 75%
  support: `^MISC_APPROVAL_75_PERCENT` is 96 of 127
  (managing_miscellania.constant), one point per successful rake, coal ore,
  maple or catch inside the kingdom (OSRS wiki Throne of Miscellania /
  Managing Miscellania; Quest Helper `get75Support`). It needs
  `%misc_quest = ^misc_king_signed_treaty` (the stage Ghrim offers the work
  and Vargas checks it), the player standing INSIDE the kingdom zone (the
  intercept reads the player's own coord -- beside Leif's maples at
  2550,3866, where the test has just chopped for real), Woodcutting 45 and
  an axe (`~woodcutting_axe_checker`; the reputation tool Ghrim asks for).
  Each swing rolls the maple row's own `stat_random` for that axe and every
  success runs the real `~leif_intercept_wood` (approval +1, real Woodcutting
  xp, the log to Leif), until 96; it skips only the 4-tick swing cadence and
  the maple's regrowth. Each guard writes nothing and says why; at or above
  75% it answers `The people of Miscellania already support you (N%).`;
  otherwise `You worked for the kingdom: S swing(s), L maple log(s) for Leif,
  support A -> B of 127 (P%).` (build/quest_gate/seam10_misc_ff3 row 20:
  rune axe/WC 60, 344 swings, 3 -> 96; seam10_misc_bronze: bronze/WC 45,
  1520 swings, 0 -> 96, loop guard 4000). The test chops a few maples for
  real with `click_loc("mapletree")` first (real chops measured ~9-40 ticks
  per point), then calls it -- read its line with `t.msg.expect`, not
  `t.msg.await`: `t.cheat` has already consumed the reply.
- `::clockskip <minutes>` (C ladder, seam33) is the fast-forward for a wait
  measured in REAL minutes -- the only cheat class a test may use for a wait.
  Content that reads `date_minutes` (Forgettable Tale's kelda patch and
  brew, forget_farming.rs2 / forget_brewing.rs2; every farming patch; the
  Home Teleport cooldown, home_teleport.rs2; the fight cave rotation and
  wilderness sword day) compares it against a deadline it stored, so a
  sixteen-minute kelda patch could not finish inside one run's frame budget
  (run.py MAX_FRAMES_CEILING, ~12.5 wall minutes). The skip moves ONLY the
  clock: the quest's own catch-up (`[proc,forget_kelda_catchup]`, run by its
  `forget_tick` softtimer every 100 ticks or by the next patch op) does the
  work, so the test reads the QUEST's effect back, never the cheat's. Test
  shape: `t.exec("waitForKelda-skip", t.clock.skip, 16)` then
  `t.exec("waitForKelda", t.var.await, "forget_farming", 8, 110)`
  (build/quest_gate/s33clock_new: the skip row `date_minutes 29846673 ->
  29846689 (+16 skipped, ...)`, then `forget_farming = 8 ... after 88
  tick(s)`). Ordinary farming re-arms from NOW, not from the deadline
  (farming_hops.rs2 `[proc,farming_advance_hops]`), so one skip advances a
  crop ONE stage per catch-up: skip one stage's minutes, await the stage,
  repeat. Prefer it to a quest's own "set the result" debugproc
  (`::forget_growkelda`, section H), which writes the outcome instead of
  letting the quest compute it.
- `setvar`/`varp`/`varbit` and `kill` used to be listed here as absent
  everywhere. They are C ladder branches now (:7878, :7957) -- that was the
  point of §B's fix. Still absent as debugprocs, which does not matter any
  more: the ladder is reachable.


## B. `t.cheat` reaches the ladder -- FIXED (phase 1)

This section used to read "confirmed: `t.cheat` cannot reach the engine
ladder". It can now, and the split is what §A above describes.

- `DriveCore_Cheat` (src/plugin/torirs_plugin_drive.c:329-368), which backs
  the Lua verb `t.cheat`, called `ToriRSServer_RunDebugprocForTest` -- the
  content half alone. It calls `ToriRSServer_RunCheatForTest(srv, text)`
  (torirs_plugin_drive.c:367) now, and its own comment at :362 names the
  reason: the old call "reaches only content".
- `ToriRSServer_RunCheatForTest` (torirs_server_world.c:9477, declared
  torirs_server.h:6518) strips the same one `~` the packet path strips, calls
  the shared `cheat_dispatch` (:9496), and says "Unknown command" itself on
  NONE (:9497-9498). The dispatch is byte-for-byte the packet path's.
- `ToriRSServer_RunDebugprocForTest` (:7816, torirs_server.h:6488) still
  exists and is still the content half alone -- nothing in the quest driver
  calls it any more. Its banner at :7833 records why: calling it alone "meant
  every command below -- `::give`, `::setlevel`, `::spawn`, `::wield`,
  `::tele <x> <z>` -- answered `no_row` and did nothing at all to a test that
  asked for it".
- So from `t.cheat`: `::give`, `::setlevel`, `::spawn`, `::setvar`, `::kill`,
  `::passive`,
  `::wield`, `::god`, `::fight`, `::useon`, `::run`, `::style`, `::bank`,
  `::layout`, `::minimap`, `::ifhide`, `::equipstats`, `::talk`, `::item`,
  `::npc <id>`, `::goto <x> <z> [level]`, every `::vessel*` -- all
  reachable. The content debugprocs
  (`::tele`, `::xp`, `::pray`, `::die`, the per-quest reset procs) still
  answer first, unchanged.
- Result mapping, unchanged: RAN -> `ok`, FAILED -> `refused`, NONE ->
  `no_row`. `no_row` now means what it says -- *nothing in the server
  understood this line* -- so `run.py`'s setup loop turns a `no_row` from a
  setup cheat into a FAIL row named `setup.<cheat text>` and stops the run.
  A setup line that silently does nothing is the bug the split exists to kill.
- Evidence: `test/quests/_cheats.lua` + `make -C src test-quest-cheats` --
  one row per ladder command reached through `t.cheat` (`::give`,
  `::setlevel`, `::setvar <varp> ^constant`, `::kill <npc>`, `::passive <npc>`, `::tele`), plus
  a bogus `::nosuchcheat` that must answer `no_row`. Green 2026-09-19; 19/19 again 2026-09-22 with the six
  `::passive` rows (build/quest_gate/cheats_passive/ledger.tsv).

## C. Server-side quest selftest harness

Structure (using src/torirsserver/test/quest_cook_selftest.u.h as the
template, 509 lines):
- Included from src/torirsserver/torirs_server_world_selftest.c via
  `#include "test/quest_cook_selftest.u.h"` (and 24 siblings, see list
  below, all `#include`d around torirs_server_world_selftest.c:3086-3105).
  `.u.h` = "unity header", textually spliced into one translation unit —
  these are NOT separately compiled files, they share statics/macros with
  the file that includes them.
- Each defines `static void selftest_quest_<name>(struct ToriRSServer* srv,
  struct ToriRSServerPlayer* player)`, which:
  1. Loads scripts if not already loaded (`ToriRSServer_ScriptsLoad`).
  2. Resolves every content symbol it needs by NAME via
     `ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_{NPC,OBJ,LOC,VARP,STAT,...}, "name")`
     and `SELFTEST_CHECK`s that they all resolved (cook: cook_type, cookquest
     varp, qp varp, cooking stat, milk/egg/flour/bucket/pot/grain objs,
     several locs — quest_cook_selftest.u.h:189-220).
  3. Resets world/player state directly (clears inventory, zeroes the quest
     varp, teleports via `ToriRSServer_WorldTeleport`) — quest_cook_selftest.u.h:222-230.
  4. Drives the ACTUAL trigger functions directly in C — no packet, no UI:
     `ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_OPNPC1, cook_type, -1, cook_slot)`,
     `ToriRSServer_ScriptsRunTriggerOnLoc(srv, SS_TRIGGER_OPLOC1/_OPLOCU, ...)`,
     ticking the world with `selftest_tick(srv)` (torirs_server_world_selftest.c:465-469,
     which acks the scene barrier then calls `ToriRSServer_WorldTick`) to
     drain SSVM_SUSPENDED scripts and resume dialogue pages
     (`cook_selftest_resume_pages`/`cook_selftest_drain_rewards`, both
     quest-file-local helpers).
  5. Asserts directly on `player->varps[cookquest]` (the raw server struct,
     no read indirection) via `SELFTEST_CHECK(cond, fmt, ...)`
     (macro at torirs_server_world_selftest.c:547-553: counts every check,
     logs "FAIL <msg>\n(<expr> at <file>:<line>)" to stderr on failure, and
     if `g_selftest_evidence` is open also TSV-logs every PASS).
  6. Emits a per-checkpoint human-readable stderr line on success, in a
     quest-local convention, e.g. cook: `"COOK PASS: %s trigger=%s
     observable=%s\n"` (quest_cook_selftest.u.h:250,261,278,...); most other
     quests use a shared local helper like `bio_pass`/`ghostsahoy_pass`/... that
     prints `"PASS <questname> <step> trigger=<trigger> <observable>\n"`
     (grep hit in animalmagnetism, anothersliceofham, biohazard, cog,
     demon, eaglepeak, entertheabyss, ghostsahoy, hazeelcult, imp,
     junglepotion, mcannon, deathplateau selftests, each near line 10-17 of
     its file). doric/druid/blackknight use their own spellings
     ("DORIC PASS", "quest_druid PASS", "BKF PASS").

How it's run:
- Entry point `int ToriRSServer_WorldSelftest(void)`
  (torirs_server_world_selftest.c:3110), invoked by
  `./src/<objdir>/torirsserver --selftest` (torirs_server_main.c:92-94,252).
  It heap-allocates one `struct ToriRSServer` (~5MB, static one-shot pointer,
  never freed — see the long comment at :3110-3132 on why not stack/BSS),
  memsets it fresh, and runs the ENTIRE selftest suite (sailing, ToB, GWD,
  every quest, tutorial island, etc.) as one linear sequence of stanzas in
  one process. Final line: `"ToriRSServer selftest: all checks passed\n"` or
  `"ToriRSServer selftest: %d failure(s)\n"`, exit code =
  `g_selftest_failures` (torirs_server_world_selftest.c:57649-57656).
- Make target: `make test-torirsserver` (src/makefile:5659-5660):
  ```
  test-torirsserver: torirsserver torirsserver-scripts torirsserver-servpack check-crystal-set-contract check-gauntlet-contract
      cd $(REPO_ROOT) && ./src/$(OBJ_DIR)/torirsserver --selftest
  ```
  (rebuilds the binary AND the compiled script pack AND the servpack first —
  a long comment at :5649-5657 explains this was fixed after a stale-script
  false-green: the C-side selftest tests `.rs2` behaviour only insofar as
  `script.dat` was rebuilt from today's source).
  Related: `make check-selftest-registration` runs
  `tools/check_selftest_registration.py`, which enumerates every
  `[proc,selftest_*]`/`[debugproc,*]` in content and fails the build if a
  stanza with assertions in it is never actually reached from C (written
  after a real incident: an unregistered stanza reported green and survived
  a mutation — tools/check_selftest_registration.py:1-33).

Quests with a C-side `.u.h` selftest (21, all included from
torirs_server_world_selftest.c, files in src/torirsserver/test/):
doric, imp, cook, druid, gobdip, blackknight, fluffs, cog, haunted, demon,
fishingcompo, hazeelcult, biohazard, junglepotion, mcannon, deathplateau,
animalmagnetism, anothersliceofham, entertheabyss, eaglepeak, ghostsahoy.
(Plus a non-quest sibling `tutorial_island_selftest.u.h`, and four sailing
siblings — `sailing_lifecycle/_multiplayer/_server/_stale_queues_selftest.u.h`
— which are not quests.) `selftest_quest_imp` is called separately, at the
very end of the suite (torirs_server_world_selftest.c:57635), the other 20
are called together at :36473-36494.

What a C selftest proves vs. the client-driven test (`make test-quests`,
tools/quest_gate/run.py + gate.py, driving `test/quests/<quest>.lua`
through the real embedded client):
- Only **2** quests currently have a client-driven Lua test:
  `test/quests/cooks_assistant.lua` and `test/quests/hans.lua` — a small
  fraction of the 21 with a C selftest.
- The C selftest calls trigger/proc functions directly in C
  (`ToriRSServer_ScriptsRunTrigger`, `ToriRSServer_ScriptsRunDebugproc`) and
  reads `player->varps[]` straight out of the live struct — it proves the
  **content logic** (script correctness, varp transitions, drop tables,
  reward math) runs correctly, with zero UI/rendering/click/packet path
  exercised.
- The client-driven test (`cooks_assistant.lua`) proves the **whole stack**:
  real dialogue navigation (`t.chat.drain/choose/continue_`), real clicks
  (`t.player.talk_to`), the reward-scroll UI (`t.scroll.title/rewards/close`),
  screenshots, and — importantly — **client/server sync races that the C
  selftest cannot see at all**, because the C selftest reads the server
  struct directly with no client in between. `cooks_assistant.lua`'s own
  comments say this explicitly (lines 173-181): "the reference server
  selftest (quest_cook_selftest.u.h) has no such gap because it reads the
  server's own player struct directly; this is a client-visibility race" —
  and works around it with a bounded `t.await` on `t.var.server(...)`
  rather than a fixed sleep, because a fixed-tick guess was observed to read
  pre-commit state live.

## D. Boss fights: npc death reaching content, and varp-by-name

Death pipeline (src/torirsserver/torirs_server_combat.c):
- A killing blow arms `npc->death_tick` and `npc->death_stage =
  TORIRSSERVER_DEATH_QUEUED` (combat.c:1382, :2601...).
- `npc_death_step` (combat.c:2582-2751) is a 4-tick state machine mirroring
  LostCity's `[proc,npc_death]`: QUEUED (stop/face-none) → ARRIVE (death
  sound + animation, once per life) → CORPSE (drop table + `npc_del`) →
  REAP. Comment at :2546-2581 spells out the exact tick ledger.
- In the CORPSE stage it calls `ToriRSServer_WorldNpcDied(srv, slot)`
  (combat.c:2697), which is where content is reached:
  ```c
  void ToriRSServer_WorldNpcDied(struct ToriRSServer* srv, int slot)
  {
      struct ToriRSServerNpc* npc = &srv->npcs[slot];
      ToriRSServer_ScriptsRunTrigger(srv, SS_TRIGGER_AI_QUEUE3, npc->type,
                                  ToriRSServer_NpcCategory(npc->type), slot);
      ToriRSServer_ScriptsRunProcOnNpc(srv, "[proc,slayer_on_npc_kill]", slot);
  }
  ```
  (torirs_server_world.c:11206-11226.) `[ai_queue3,<type>|<category>|_]`
  is an **exclusive** trigger — exact type first, then npc category, then
  the `_` catch-all — which is where drop tables AND quest-boss varp
  advancement both hang. A quest typically advances its varp inside its own
  `[ai_queue3,<boss_name>]` handler (e.g. `%questvarp = <next_stage>;`),
  the same trigger every drop table binds to.

Is there an engine cheat to kill an npc / set a varp by name?
- **No `::kill`/`::killall`/`::hit` anywhere** — confirmed by the exhaustive
  strncmp/sscanf ladder listing in §A and by grepping content for any
  `[debugproc,kill]`/`[debugproc,killall]`/`[debugproc,hit]` (no hits).
  The only place `ToriRSServer_WorldNpcDied` is called with a spawned test
  npc to *prove* a death-drop binding is the C selftest itself
  (torirs_server_world_selftest.c has ~20 call sites, e.g. :47395,:53372-53465,
  used for content-contract checks like the `rat_indoors` drop-table gap
  documented in quest_hetty.rs2:24-33) — never from a live-reachable cheat.
- **No `::setvar`/`::varp`/`::varbit` by name** exists either (confirmed:
  no such debugproc anywhere in OSRS-Content, no such strncmp branch in the
  C ladder). Instead, per-quest "skip"/"pass" debugprocs exist that write
  the specific varp(s) a quest needs directly, e.g.
  `[debugproc,biohazard_pass_mourner]`
  (OSRS-Content/osrs-content/scripts/quests/quest_biohazard/osrs243/quest_biohazard.rs2:85-90):
  ```
  [debugproc,biohazard_pass_mourner]
  if (%biohazard = ^biohazard_poisoned_stew) {
      if (~obj_gettotal(mournerkeytw) = 0) { ~biohazard_give(mournerkeytw); }
      mes("PASS biohazard boss=mournerstew2 CHEAT-SKIP");
  }
  ```
  driven from the biohazard selftest at
  src/torirsserver/test/quest_biohazard_selftest.u.h:498-505 as a
  "cheat-skip (no boss AI)". Similar per-quest skip debugprocs exist for
  hazeelcult (`boss=alomone CHEAT-SKIP`, quest_hazeelcult_selftest.u.h:491)
  and ghostsahoy (`boss=giant_lobster CHEAT-SKIP`, quest_ghostsahoy_selftest.u.h:504).
  These are all quest-scoped, hand-authored, and only settable through their
  own quest's script — there is no generic mechanism.
- **Where a `cheat_varp_from_name` would go**: alongside `cheat_obj_from_name`
  / `cheat_npc_from_name` (torirs_server_world.c:7498-7523), both thin
  wrappers over the shared 4-rung resolver `cheat_id_from_name`
  (:7412-7496 — numeric literal → exact gameval via
  `ToriRSServer_ContentSymbol(kind, wanted)` → underscored display-name exact
  match → unique substring). Varps have NO "display name" table (rungs 3/4
  need a `display_name(id)` callback and a `record_count`, which objs/npcs
  have and varps don't), but rung 1 (numeric) and, crucially, **rung 2
  already works for varps as-is**: `ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARP,
  "cookquest")` is exactly how the cook selftest and combat code already
  resolve varps by name (quest_cook_selftest.u.h:190-191,
  torirs_server_vessel_lifecycle.u.h:95). So the smallest hook is:
  ```c
  int cheat_varp_from_name(const char* arg, char* suggest, size_t suggest_size)
  {
      return cheat_id_from_name(TORIRSSERVER_PACK_VARP, 0 /* no display-name rung */,
                                NULL, arg, suggest, suggest_size);
  }
  ```
  (with `cheat_id_from_name` tolerating a NULL `display_name`/0 `record_count`
  by skipping rungs 3, or trivially extended to substring-match over
  `ToriRSServer_ContentSymbolWalk(TORIRSSERVER_PACK_VARP, ...)` gamevals the
  same way rung 4 already does for objs/npcs), then a `setvar` branch in the
  C ladder:
  ```c
  if (strncmp(text, "setvar ", 7) == 0) {
      /* sscanf "setvar %63s %d", write player->varps[id] = value via
         ToriRSServer_WorldSetVarpOn (see :9179-9181 for the existing call shape) */
  }
  ```
- **`ToriRSServer_Ids()`/gameval table for varp names**: `ToriRSServer_Ids()`
  (torirs_server_ids.h:41+/:419-420) is a struct of specific, hand-declared
  engine-known symbol ids (interfaces, components, container ids, etc.) —
  NOT a generic varp-name table. The actual generic gameval table for varp
  names is the content-symbol pack `TORIRSSERVER_PACK_VARP`
  (torirs_server_content.h:65-73, `ToriRSServer_ContentSymbol` /
  `_ContentSymbolName` / `_ContentSymbolWalk`, torirs_server_content.h:144-193),
  already loaded from `pack/varp.pack` and already used throughout the
  engine and content by name (`"cookquest"`, `"qp"`, `"map_instance_handle"`,
  etc.) — this is the table a `cheat_varp_from_name` would walk.

### Two-player partner affordances (parity1b, 2026-09-23)

Some quests are genuinely two-player in the original game and the OSRS wiki
documents no single-player route. This server drives one account, so the
partner's half is a named, quest-scoped debugproc that performs exactly the
partner's action and nothing else; the player still drives every real
trigger on their own side. Never fold such a grant into ordinary dialogue.

| cheat | quest | what the partner does | gate | then drive for real |
|---|---|---|---|---|
| `::hero_partner` | Heroes' Quest (Phoenix route) | hands over `misc_key` (Grip's key, from a Black Arm partner) | `%phoenixgang >= ^phoenixgang_joined` and `%heroquest >= ^hero_phoenix_talked_charlie`; refuses a second key | `use_on(misc_key, pete_sidedoor)` -- `[oplocu,pete_sidedoor]` |
| `::hero_partner_lure` | Heroes' Quest (Phoenix route) | searches Grip's drinks cabinet: exactly `[label,summon_grip]` case 1 on Grip (`npc_setmode(none)`, `npc_walk` to 2777,3198, "Stay out of my drinks cabinet!", 6-tick hold, `npc_setmode(null)`); no damage, door or item | as `::hero_partner`; refuses if Grip is not within 12 tiles of the player | from the secret room (2780..2782 x 3197..3198), `t.player.attack("grip")` with ranged/magic through `snipable_wall` 2780,3198, then `npc.await_dead_engaged`; `[ai_queue3,grip]` writes `^hero_phoenix_killed_grip`. A Grip that had wandered south may not reach the cabinet room in the 6-tick hold: search again (the real cabinet stays searchable) |
| `::hero_partner_candlestick` | Heroes' Quest (Phoenix route) | trades one `petecandlestick` (QH getCandlestick; the partner takes Grip's keyring in the mansion, loots the chest, gives one to the killer) | `%phoenixgang >= ^phoenixgang_joined` and `%heroquest == ^hero_phoenix_killed_grip` (your own kill credit); refuses if `~obj_gettotal(petecandlestick) >= 1` | Straven, "I have a candlestick now." |
| `::blackarmgang_partner` | Shield of Arrav (either route) | drops, on the player's own tile and theirs alone, what the other player would hand over next: `phoenixkey2` at `%blackarmgang` 2, `arravcertificate_lft` for a Black Arm member, `arravcertificate_rht` for a Phoenix one | the stage; only what is not already held | take it (`click_obj`), then the store's door or the certificate's Inspect |
| `::soagive` | Shield of Arrav, two players | runs `~soa_give_to_player`, the script the "Use" on a player runs, on the nearest other player within 3 tiles, for the key or a spare half-certificate | holding one to give | `test/quests/_blackarmgang_party.lua` |

Why the solo Phoenix player needs both Heroes' Quest affordances: the cabinet (2775,3196), Grip's keyring
(dropped on his own tile) and the treasure room are all inside the mansion behind `garvdoor`, which only a
Black Arm player at `^hero_blackarm_mansion_unlocked` passes (`garv.rs2`); LostCity's
`[oplocu,pete_treasuredoor]` accepts only `%heroquest >= ^hero_blackarm_id_papers_given`, and the chest
gives "one for you, and one for the person who killed Grip for you". Proof:
the green `test/quests/hero.lua` rows `inSecretRoom`..`getCandlestick` (125/125 to the scroll).

Sources: `quest_hero/osrs243/quest_hero.rs2` `[debugproc,hero_partner]`,
`[debugproc,hero_partner_lure]`, `[debugproc,hero_partner_candlestick]`,
`quest_blackarmgang/osrs243/quest_blackarmgang.rs2`
`[debugproc,blackarmgang_partner]`; briefs `docs/archive/2026-09/quests/shield_of_arrav.md`.
The C selftest pins the Heroes' Quest door to the LostCity form (op1 from the
north stays locked, `misc_key` via oplocu walks through).

## E. Instances

There is a full instance manager: src/torirsserver/torirs_server_mapinstance.h
(comment header :1-57). Six content-facing ops (alloc/setchunk/build/coord/
free/find, `ss_opcode.h` 11009..11014), a fixed pool
(`TORIRSSERVER_MAPINSTANCE_MAX 32`, :64), terrain/loc copied zone-by-zone
with rotation from a scanned pool of unused cache map squares
(`mapinstance_scan_pool`, x≥`MAPINSTANCE_SCAN_X0`, comment :38-44), a
per-instance owner/flag/128-int register file (`TORIRSSERVER_MAPINSTANCE_VARS`,
:84-104, used e.g. by the Theatre of Blood's 6 rooms), and a default 60s
"linger" auto-teardown once empty (`TORIRSSERVER_MAPINSTANCE_LINGER_DEFAULT`,
:110-124, `ToriRSServer_WorldMapInstanceFree`). This is engine-only —
LostCity ships no equivalent (:29-34).

Could a skip command simply set the post-boss varp and teleport out? — Yes
for the varp, but teleporting into/out of an instance needs care, evidenced
directly by tools/tele_extra_destinations.tsv (curated `::tele` name table,
consumed by `[debugproc,tele]`'s `~tele_resolve`, cheat_tele.rs2):
- Lines 37-44 (Fight Caves): "The cave interior is INSTANCED: fightcave.constant
  says every tile inside is a local offset into a private reservation and 'a
  coord that reaches the world without passing through ~fightcave_coord is a
  coord in the wrong cave'. There is therefore no `^fightcave_centre` or
  `^fightcave_entry` to name... `fight_caves -> ^fightcave_exit` (outside the
  cave; the interior is instanced)."
- Same rule stated again for Chambers of Xeric (lines 84-90, commented out
  entirely: "cox.constant declares only template-relative offsets, never an
  absolute staging or room coord") and for Zulrah (lines 62-65: "instanced
  and its configs declare no coord constant at all... no entry beats a
  guessed one").
- Header rule (lines 24-30): rows here take precedence over the automatic
  destination sources, bosses with no coord constant in the tree are
  **deliberately absent** rather than guessed ("a guessed coord is worse
  than no entry — it teleports you somewhere confidently wrong").
- `^respawn_coord` example (lines 34-35, 113-120): `home`/`respawn`/`lumbridge`
  all resolve to the single `^respawn_coord` constant content already
  declares, explicitly "the same one `::die` uses" — i.e. the curation
  discipline is: never invent a literal coord, always point at a constant
  the real content already stands a player on (entrances/exits/templates
  only for instanced content).
- Practical implication for a "skip" cheat: it can safely (a) write the
  post-boss varp directly (per-quest, as biohazard/hazeelcult/ghostsahoy's
  `..._pass_*`/CHEAT-SKIP debugprocs already do), and (b) teleport the
  player to the instance's known EXIT/entrance absolute coord (e.g.
  `^fightcave_exit`), exactly like `fight_caves` in the tsv — but it must
  NOT synthesize an interior coordinate, and for content whose only
  addressing is instance-relative (CoX, Zulrah) there is currently no
  absolute coord to land on at all; that content has no skip-by-teleport
  option today. `ToriRSServer_WorldTeleport` (torirs_server_world.c:9166-9202)
  already handles leaving a boat/instance correctly (clears
  `map_instance_handle` varp when the destination instance differs,
  :9176-9183), so the C teleport primitive itself is instance-aware — the
  gap is purely "no generic per-quest-boss skip cheat", not an engine
  limitation.

## F. `::passive` -- taking a wandering aggressive npc out of a test's way

`::passive <npc_symbol>` holds an npc TYPE passive for the rest of the
session: no npc of that type will START a fight with a player again, by
aggression or by retaliation. `::passive off <npc_symbol>` restores one type,
`::passive off` restores every held type, and bare `::passive` lists what is
held. Unknown name, or `off` on a type that was not held -> FAILED
(`refused`), the same way a misspelled `::setvar` is refused: a cheat that
silently held nothing would be a setup line that did nothing.

**What it does not touch.** A passive npc is still attackable, still answers
Talk-to and every other op, still takes damage, still dies and still drops.
The only thing it stops doing is turning on the player.
A script that puts one on a player deliberately -- `npc_setmode(opplayer2)`
out of a quest's own `[ai_*]` or `[opnpc*]` -- is NOT blocked, and must not be:
that is content staging a fight the quest is about, not an npc wandering into
one. Only the engine's two unprompted paths are gated.

**Why it exists.** Shades of Mort'ton's shade hunt is five kills on a street
that four aggressive Afflicted types wander (`mort_afflicted_man`, `_man2`,
`_woman`, `_woman2` -- `huntmode=aggressive`, `param=huntrange,5`, level 34,
31 spawn rows in `maps`/`m54_51.spawn`). Mort'ton is SINGLE-WAY -- OldSchool
agrees, and `maps/multiway.csv` is right to have no zone row for it -- so one
Afflicted that aggresses claims the player for eight ticks past each of her
swings (`TORIRSSERVER_SINGLEWAY_COMBAT_TICKS`) and every Attack on a Loar
Shadow inside that window is refused by the engine's own rule with "I'm
already under attack.". The hunt landed 2 kills of 5 in twenty rounds and the
chat pane was eight copies of that line
(`build/quest_gate/mortton/ledger.tsv` row 23).

A real player has two answers to her and the driver has neither: he walks
round her (the driver's pathing aims at a tile, not at a street), or he is
over combat level 68, where `maybe_aggress`'s `level * 2` rule makes every
Afflicted in town ignore him -- and levelling a fixture character past the
quest's own difficulty to dodge a wandering npc would be a test that no
longer tests the fight it is driving.

**Where it is read.** `ToriRSServer_WorldNpcTypeIsPassive`
(torirs_server_world.c) over `srv->passive_npc_types`, at the only two places
in torirs_server_combat.c where an npc takes a player as a target:
`maybe_aggress` (who STARTS a fight) and the retaliation latch inside
`ToriRSServer_CombatHitNpc` (who fights BACK). A session that never typed the
cheat pays one compare against a zero count.

**A TYPE, not an npc**, because the npc pool is a window: static spawns are
stood up around a player's zone window and retired when it moves, so a setup
line run at the fixture's Lumbridge spawn would find no Mort'ton npc to flag,
and the Afflicted would walk back in aggressive when the test arrived. And
deliberately not `huntmode`: `npc_sethuntmode` is content's opcode, and an npc
it had touched would be overwritten by this or this by it, with no way to tell
which.

**Enabling it breaks off what is already happening**, on both sides: the live
npcs of that type drop their target, and the single-way claim they hold is
dropped on the npc AND on the player (the half that refuses him his next
target), along with the player's own interaction -- otherwise his next swing
would re-stamp the claim the cheat just dropped. The reply says how many
fights it ended: `Afflicted (1294) is passive (1 fight(s) broken off).`

**Proved by** `test/quests/_cheats.lua`'s six `cheats.passive*` rows -- an
Afflicted spawned beside the player in Lumbridge (single-way too) engages
her, an Attack on a second npc is `refused` with the engine's own sentence,
`::passive` frees it, and hitpoints do not move for twenty ticks with her
standing there -- and by the seam's A/B on Shades of Mort'ton, the same file
and the same binary with only the four `::passive` setup lines differing:
`shade.hunt FAIL 625 ... 20 round(s) ... shade_bones1 in backpack: 2` ->
`shade.hunt PASS 320 ... 7 round(s) ... shade_bones1 in backpack: 5`, and
`%morttonquest` 25 -> 40.

## G. Completed-quest stderr line, and `t.var.server`

- No single universal "QUEST ... PASS" line. Instead each quest selftest
  emits its OWN per-checkpoint stderr lines, all sharing the convention
  `PASS <questname> <step> trigger=<trigger> <observable>\n` (a local
  `*_pass()` helper defined near the top of most `quest_*_selftest.u.h`
  files, e.g. quest_biohazard_selftest.u.h:17, quest_ghostsahoy_selftest.u.h:14,
  quest_hazeelcult_selftest.u.h:17, quest_animalmagnetism_selftest.u.h:14,
  quest_cog_selftest.u.h:11 as `PASS clocktower ...`); a few spell it
  slightly differently (`"COOK PASS: %s ..."` in quest_cook_selftest.u.h:250 etc.,
  `"DORIC PASS %s\n"`, `"quest_druid PASS %s\n"`, `"BKF PASS %s\n"` for
  Black Knight's Fortress). Boss/AI-skip steps specifically read
  `PASS <quest> boss=<npc> CHEAT-SKIP` (biohazard :505, ghostsahoy :504,
  hazeelcult :491). At suite end, one final summary line:
  `"ToriRSServer selftest: all checks passed\n"` or
  `"ToriRSServer selftest: %d failure(s)\n"`
  (torirs_server_world_selftest.c:57649-57652), exit code =
  `g_selftest_failures`. Individual `SELFTEST_CHECK` failures print
  `"  FAIL %s\n       (%s at %s:%d)\n"` (selftest_check,
  torirs_server_world_selftest.c:183-185).

- `t.var.server(name)` (plugin-side quest-driver export):
  script/plugins/quest_driver/state.lua:81-90:
  ```lua
  function QD.var.server(name)
      local kind, id, fail_result, fail_name = QD._var_resolve(name)  -- tries varbit then varp by content symbol
      if not kind then return fail_result, fail_name end
      if kind == "varbit" then return api_drive.varbit_server(id) end
      return api_drive.var_server(id)
  end
  ```
  `api_drive.var_server`/`api_drive.varbit_server` are the C thunks
  `lua_drive_var_server`/`lua_drive_varbit_server`
  (src/plugin/torirs_plugin_drive_state.c:340-372), registered in
  `LUA_DRIVE_STATE_FNS` (:513-520) as `var_server`/`varbit_server`. They
  call `DriveState_VarpServer`/`DriveState_VarbitServer`
  (torirs_plugin_drive_state.c:92-146), which read
  **`app->varps.var_serv[varp_id]`** — the CLIENT's own mirrored record of
  the last server-confirmed value (kept in sync by
  `VarPManager_ApplySync/ApplySmall/ApplyLarge`), explicitly a *second,
  independent array* from `app->varps.var[]` (comment :103-106): "so this
  must be a second, independent read, never the same array GetVarp reads."
  It does **not** reach directly into the embedded server's
  `srv->active_player->varps[]` struct — it reads the client-side shadow of
  the server's last-sent value, which is why `QD.var.expect` (state.lua:113-136)
  compares client (`t.varp`/`t.varbit`) AND server-mirror
  (`t.var_server`/`t.varbit_server`) reads and calls it `refused` (not `ok`)
  on any mismatch between the two, or against the expected value.

## H. Quest-authored debugprocs: A Forgettable Tale of a Drunken Dwarf

`[debugproc,...]` scripts in `quest_forgettabletale/osrs243/` run as `::<name>`
(no ladder branch). All three are test affordances; the real waits are game
time, so a client run drives the real step and uses these only to skip the wait.
Both waits are `date_minutes` deadlines, so a quest test uses `t.clock.skip`
(`::clockskip`, section A) instead: the quest's own catch-up then advances the
patch and the vat, where these two write the outcome directly.

| cheat | file | effect |
|---|---|---|
| `::forget_growkelda` | forget_farming.rs2 | sets the kelda hop patch to fully grown (`forget_farming` = 8), the growth wait of the farming step |
| `::forget_ferment` | forget_brewing.rs2 | marks the vat's kelda as finished fermenting (skips the brewing wait) |
| `::forgetrun` | forget_debug.rs2 | server selftest: the nine puzzle routes, the stone counters and the finale gate; prints `forgetrun OK: ...` |

## `::complete <quest row>` -- the only way a test stages a prerequisite quest

`[debugproc,complete](dbrow $quest)` in
`OSRS-Content/.../quests/scripts/quest_cheat.rs2`: the argument is the cache's
`quest` DBROW name (`all.dbrow.compack`), not the script folder
(`quest_trollstronghold`, not `quest_troll`). `~quest_cheat_complete` has one
arm per quest, each writing the progress var the quest's own completion script
writes, to its own `^*_complete` constant; the wrapper then pays the row's
`quest:questpoints` through `~quest_award_points`. It prints `<Name> complete.`,
`<Name> is already complete.` (pays nothing), or `::complete has no arm for
that quest.` -- read that line before trusting a prerequisite. No XP, items or
scroll (those belong to the completion script).

Arms added by seam33 (`complete_cheat_arms`, 2026-09-30), each from the
quest's own completion site:

| row | writes | source |
|---|---|---|
| `quest_touristtrap` | `%desertrescue = ^desertrescue_complete` (30) | quest_desertrescue.rs2 `[queue,desertrescue_complete]` |
| `quest_templeofikov` | `%ikov = ^ikov_completed_armadyl` (80) + `~ikov_lucien_sync` | ikov_lucien2.rs2 `[queue,ikov_lucien_defeated]` (the Lucien ending writes 90; 80 is the lower ending and the cache endstate, so every `>=` gate opens) |
| `quest_trollstronghold` | `%troll_quest = ^troll_complete` (50) | quest_troll.rs2 `[queue,troll_quest_complete]` |

Fixed in the same pass: `quest_wanted` is dbrow 156 AND varp 571 (Wanted!'s
carrier), and sscompile resolves an untyped bare name by namespace sort order,
so `if ($row = quest_wanted)` compiled to `$row = 571` and the arm never
matched (`::complete quest_wanted` said "has no arm" and `wanted_main` stayed
0; Devious Minds' monk refused). The arm now spells the row through
`~quest_cheat_row(quest_wanted)`, a `dbrow`-typed proc argument. The same
collision still miscompiles `interface_questjournal/osrs243/quest_journal.rs2`
(`$row = quest_wanted`) and the generated
`skill_construction/osrs243/poh_quest_status_generated.rs2`; run
`SSCOMPILE_AMBIGUOUS=all` sscompile and grep `dbrow` to find any other.

### Arms added by parity3g (2026-10-01)

`quest_undergroundpass` (`%upass =
^upass_complete`, 10; king_lathas.rs2 `upass_quest_complete`) and
`quest_treegnomevillage` (`%treequest = ^tree_complete`, 9; king_bolren.rs2
`[queue,tree_quest_complete]`).

### Arms added by seam35 (`complete_cheat_arms_for_every_quest_row`, 2026-10-01)

Every row that a completion site passes to `~quest_complete_rewards` now has an
arm. Each arm writes what that site writes, including the site's own side
resets:

| row | writes | source |
|---|---|---|
| `quest_bigchompybirdhunting` | `%chompybird = ^chompybird_complete` (65), `%chompybird_kills = 0` | quest_chompybird/osrs243/rantz.rs2 `[queue,quest_chompybird_complete]` |
| `quest_eadgarsruse` | `%eadgar_quest = ^eadgar_complete` (110) | area_taverly/osrs243/sanfew.rs2 `[label,sanfew_eadgar_turnin]` |
| `quest_elementalworkshop1` | varbit `%elemental_workshop_finished = 1`, plus book/key/fire/bellows/bellows_switch/switch = 1 | quest_elemental_workshop.rs2 `[proc,elem1_make_shield]`. The side bits are the set EW2's own EW1-complete stage writes (elem2_bmp.rs2 `[proc,elem2bmp_ew1]`), so the bookcase's lost-key branch behaves as it does after a real finish |
| `quest_familycrest` | `%crestquest = ^crest_complete` (11), `%crest_spells_levers_gauntlets = 0` | quest_crest/osrs243/crest_dimintheis.rs2 (crest hand-in) |
| `quest_fightarena` | `%arenaquest = ^arena_complete` (14) | quest_arena/osrs243/lady_servil.rs2. The General-killed ending writes 15; 14 is the lower ending and the cache endstate, so every `>=` gate opens |
| `quest_horrorfromthedeep` | `%horrorquest = ^horror_complete` (10) | quest_horror/osrs243/horror_encounter.rs2 `[queue,horror_quest_complete]` |
| `quest_insearchofthemyreque` | `%routequest = ^routequest_complete` (105) | quest_routequest/osrs243/routequest_hideout.rs2 `[queue,routequest_complete]` |
| `quest_lostcity` | `%zanaris = ^zanaris_complete` (6) | quest_zanaris/osrs243/leprechaun_tree.rs2 `[queue,zanaris_quest_complete]` |
| `quest_onesmallfavour` | `%onesmallfavour = ^osf_complete` (285) | area_shilo/osrs243/yanni_salika.rs2 (mahogany hand-in) |
| `quest_regicide` | `%regicide_quest = ^regicide_complete` (15) | area_ardougne_east/osrs243/king_lathas.rs2 (Iorwerth's message) |
| `quest_scorpioncatcher` | `%scorpcatcher = ^scorpcatcher_complete` (6) | quest_scorpcatcher/osrs243/scorpcatcher_scorpions.rs2 `[queue,scorpcatcher_quest_complete]` |
| `quest_seaslug` | `%seaslugquest = ^seaslug_complete` (12) | ardougne_east/scripts/caroline.rs2 `[queue,seaslug_quest_complete]` |
| `quest_shadesofmortton` | `%morttonquest = ^mortton_quest_complete` (85) | quest_mortton/osrs243/quest_mortton.rs2 `[queue,mortton_quest_complete]` |
| `quest_shilovillage` | `%zombiequeen = ^zombiequeen_complete` (15) | quest_zombiequeen/osrs243/quest_zombiequeen.rs2 `[queue,zombiequeen_quest_complete]` |
| `quest_tribaltotem` | `%totemquest = ^totem_complete` (5) | area_brimhaven/osrs243/kangai_mau.rs2 `[proc,totem_finish_quest]` |
| `quest_witchshouse` | `%ballquest = ^ball_complete` (7) | area_taverly/osrs243/boy.rs2 `[queue,ball_quest_complete]` |

None of these sixteen names is also a varp, varbit or constant, so the bare
`$row = <name>` compare compiles to the dbrow (`SSCOMPILE_AMBIGUOUS=all` prints
nothing for quest_cheat.rs2). Rows: `seam.complete_cheat_arms` (now with upass
and treegnomevillage) and `seam.complete_cheat_arms.<row>`, one per new arm.
Each reads the var and `%qp` back from the server.

The `quest` rows with no completion anywhere in content still answer
`::complete has no arm for that quest.` That is the honest answer, because
there is no completion for an arm to copy. They are the miniquests
(barcrawl, curseoftheemptylord, daddyshome, enchantedkey, familypest,
generalsshadow, lairoftarnrazorlor, magearena1/2, skippyandthemogres,
frozendoor, hopespearswill, intothetombs, hisfaithfulservants,
barbariantraining, valetotems) and fairytale1/2, ragandboneman2, the
recipefordisaster overview row, existentialcrisis, impendingchaos,
burialatsea, learningtheropes and bloodmoonrises. When one of these quests
gets ported, it needs an arm in the same change. A test that needs one as a
prerequisite is a seam for this file, not a `::setvar`.

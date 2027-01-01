---
name: rsprox-content
description: Implement or correct OSRS content (RuneScript in OSRS-Content) from RSProx recordings — loc/npc/obj ops and ap triggers, ladders/stairs/maplinks, doors and loc adds/changes, projectiles, area sounds and synths, spotanims and anims, interface packets (open/close/hide/move/text/highlights/hint arrows), npc info (movement, facing, transforms, ops), dialogues, cutscenes and cameras (instance copies built from the recorded build area's zones and levels, the lock/unlock frame, cam_moveto/cam_lookat/cam_shake/cam_reset, fades, the cast's walks and seqs; tools/rsprox/rsprox_cutscene.py drafts them), loc/obj/inventory interaction shapes (pickups, searches, use-on, locked and walk-through doors, ground items, notes), area-triggered scenes, player facing/movement/teleports/exactmove, damage (splats on the player, accuracy, max hits, prayer); and the step-by-step procedure for porting a whole QUEST or any session recorded end to end (every action and teleport in the recording given a verdict incl. teleport tablets and other generic interactions, stages and varp transmit, the start confirm and completion, every page, every op, the zone ambience, the quest journal, rewards). Trigger on "port/rebuild/correct <quest> from RSProx", "implement X from RSProx", "make this match the recording", "port this content from RSProx", or any content work where a recording shows the behaviour.
---

# Implementing content from RSProx recordings

**Finding and transcribing sessions is the `rsprox` skill** (`tools/rsprox/rsprox_index.py`): run
it first. This skill covers what comes after: reading what Jagex sent for an interaction, and
writing RuneScript that sends the same thing on the same tick.

**[PACKETS.md](PACKETS.md) explains every packet kind**: its fields, units, revision variants, and
the script command that emits it. Keep it open.

## Porting a quest (or anything recorded end to end): do every step, in order

**The scope is the RECORDING, not the files you were pointed at.** Tree Gnome Village
(2026-10-27, index 4394) was rebuilt from its quest's npcs and locs, and went to commit with
the same session's three teleport-tablet breaks unbound in our tree (Break did nothing), its ten
ladder climbs, chopping, drinking, drops and pickups never looked at, the battlefield's
npc-vs-npc fight found only by accident, and the journal never checked. Every one was in the
recording. A quest is done when every row of steps 1-3 (1b included: every npc type added and
every UNUSED cache asset) and every recorded npc-info block kind (step 12) has a verdict, not
when the quest gate is green.

1. **Inventory every action the recorder took.**
   `python3 tools/rsprox/rsprox_actions.py <idx.txt>` lists each distinct op (npc, loc, obj,
   held item, use-on, interface button, objdialog answer) with its first tick and count, and
   every player `[teleport]` with the action before it. Copy both lists into the analysis doc
   and give EVERY row a verdict:
   - **this content** -> its own section, built and audited below;
   - **generic content the session exercises** (teleport tablets and spells, ladders, stairs,
     doors, banks, shops, woodcutting, drinking, eating, equipping, dropping, picking up,
     prayers) -> find our script for it and diff that one interaction (§1b, §2, §12), once;
     a click our tree has no binding for is a defect even if it is "not the quest";
   - **the recorder's own kit** (their weapon's swing, their autocast) -> say so.
   Never filter inventory clicks (`if_buttonx com=inventory`) or `opheld` out of an event
   list: that is exactly where the tablets were.
1b. **Every npc TYPE the server added, in every session, and everything the cache names after
   the content: not only the ones the recorder clicked.** Step 1 lists the recorder's clicks.
   Content that comes TO the player is not in it: an assassin a carried item calls, an npc that
   spawns on a timer, a random attacker, a messenger. Desert Treasure I (rebuilt 2026-11-21) shipped without the
   Stranger, npc 685 `fourdiamonds_assasin`. He spawned in index 4628 [2962] ("That Ice Diamond is
   mine, thief!"), fought the recorder for 200 ticks and set a quest varbit on his death. It
   happened in a Grand Exchange stretch that no section's tick window covered. Our only trace was
   two constants nothing read. Run all three checks, before any section work:
   - `python3 tools/rsprox/rsprox_npc_types.py <every session's txt> --quest '<the quest's
     internal prefixes>' --unscripted` lists every type added, with its first add, any
     `[say]` on the add, and whether our content scripts it (`SCRIPTED` / `SPAWNED` / only
     `GENERATED` stats / `NONE`). Give every row a verdict in the doc: this content (a
     section), a generic world npc, another player's follower or pet, or the recorder's own.
     A quest-named type (`<-- quest`) that is not `SCRIPTED` is a missing mechanic until shown
     otherwise. Read its recorded life (loop step 3) and the wiki page for the npc.
   - `python3 tools/rsprox/content_asset_inventory.py --names '<the quest's internal prefixes,
     npcs and places>' --unused` for EVERY port, whatever it was ported from (LostCity,
     2009scape, the wiki, nothing). Find the internal prefixes in the cache: DT1's are
     `fourdiamonds_`, `fd_`, `deserttreasure_`, not the quest's title. At DT1's commit the
     Stranger's only mention was the generated stats block, which this tool does not count:
     it would have printed `UNUSED 685 fourdiamonds_assasin`. It was not run, because §16
     asked for it only on LostCity ports.
   - Grep the content's own files for names declared and never read (`^\^` constants, `.varn`,
     `.varp`, procs). `^dt_stranger_interval` sat in `deserttreasure.constant` with no reader:
     a declaration with no use is unfinished work, so find what it was for.
   Then read the wiki page of every npc the quest's page names, including its "random" or
   "may appear" encounters, and match each against the type list.
1c. **Every stance the player was put in, over the WHOLE recording.** The default transcript
   prints no player `[bas]`, so a crawl, a seat, a cart, wading or a carried prop is invisible
   in it and in every tool that reads it. Transcribe every session with `--bas`
   (`rsprox_index.py get <id> --bas`; the home-wire transcript has it too), then
   `python3 tools/rsprox/player_bas_spans.py <bas txt>` lists each stance that is not the
   normal one as `[on..off] ready=.., walk=.., walkleft=.., run=..`. Copy every span into the
   doc and give it a verdict: which op, room or scene puts it on and which takes it off, ours
   (`~bas_set` with `null` for every `-1` slot, `~update_bas` to restore) on the same ticks,
   and the test row that checks it. Do this BEFORE explaining any recorded pace or movement:
   `run=-1` is why a player walks with run on, `walk=-1` why they cannot move. Forgettable
   Tale (2026-11-23) shipped with its listening room and last-scene gallery upright
   (4646 [3365..3580], [4712..4857]: `human_crawling`, `run=-1`); the walk pace was then
   "fixed" with an invented no-run rule (`p_runblock`) until the owner asked "Did you miss
   the BAS?". The span list was one command away the whole time.
2. **Every move.** Each TELEPORTS row: what caused it, the shape (§2 ladders: face L+1, anim
   L+2, move L+3; from standing, anim on C, move C+1), the landing tile (copy it; check
   `maplink.dbrow` / `maplink_landings.dbrow` and the spell rows' `tele_coord`), and ours from
   a tick log. Teleport tablets, all recorded breaks the same: C `poh_smash_magic_tablet` (4069)
   delay 16 + synth `poh_tablet_break_teleport` (965) delay 15; C+2 `poh_absorb_tablet_magic`
   (678) + `poh_absorb_tablet_teleport` (4071), the tablet gone; C+4 the teleport
   (`scripts/skill_magic/osrs243/spells/teleport_tablet.rs2`). Every teleport ITEM (jewellery, tablets,
   scrolls, capes, books) and every maplink is captured from the recordings like any other
   content: §2b.
2b. **Every cutscene. REQUIRED: find them all, port each one (§12b).** A quest port that has not
   listed its scenes has not looked. Over EVERY session of the recording:
   `grep -n "cutscene_status (542)\|cam_moveto\|cam_lookat\|cam_shake\|cam_reset\|fade_overlay (948\|minimap_toggle\|midi_jingle\|hidenpcops\|mainmodal" <txt>`,
   then one row per scene in the doc: session, T..E, what starts it, whether it is a copy
   (the `--raw` teleport) and, if it is, its build (`rsprox_builds.py <index> --from T --to E`:
   source zones, source and copy levels), the cast (types, tiles, spawn angles), every camera
   line, the pages, the tick the stage is written, verdict.
   - **A scene need not set `cutscene_status`.** These are scenes too, and each is ported:
     a card or title interface opened in the main modal with a jingle (Monkey Madness I's
     chapter and "Meanwhile..." cards are interface `mm_message` 225, not message boxes); a
     fade with a move inside it (a guide's journey, a capture, a jailing, a trapdoor, a boat);
     a camera pull-back on an arrival; a `cam_shake`.
   - **Every fade is a recorded frame.** Tabulate each black fade as offsets from the fade:
     the move, the fade back, the overlay's close, any line or box, the `busy` varbit
     (12393) going back to 0. Fit one proc per shape and use it at every call site (step 8).
     Monkey Madness I has 93: the long one (move T+4, lift T+5 in 66, the overlay shut at
     T+9 in 46 of those), the short boat (T+3, T+4, T+6: 12), the trapdoor (T+2, T+3, T+5: 3),
     the knockout (move, lift and box together at T+3: 6).
   - **"Narrated as dialogue", a stand-in actor, a template tile where Jagex makes a copy, a
     camera rate of 100 where the recording says 232, a card written as a mesbox: each is a
     defect**, however the file's header explains it. Monkey Madness I (2026-11-13) passed its
     gate with all five, from a LostCity port in which 862 of the recording's 1,092 distinct
     strings were already verbatim.
   - Done when each scene has a `t.cutscene.await` row in the test (op and height in a copy),
     a row in `docs/quests/CUTSCENES.tsv`, its table in the doc, a copy built from the
     recorded zones and levels (§12b "Build the copy Jagex builds"), AND its cast-movement diff
     (§12b "The cast moves"): every recorded npc walk, facing and spawn angle, and the
     player's own walks, matched tick for tick on our tick log.
3. **The zone's ambience is content.** Count what happens near the player that the player did
   not cause: `sound_area`, `map_projanim`, npc seqs/says/hits between npcs, `loc_anim`,
   `map_anim`. `rsprox_npcinfo.py --match '<area prefix>'` per npc type; a type with attack
   seqs and splats but no player target is fighting something (the TGV battlefield: 568 arrows,
   a catapult every 10 ticks, 130 soldiers we had standing still). Spawned types with no script
   wander on their records' default (step 3 of the loop).
4. **Stages and every var.** A table of every quest varp/varbit write: value, the page or
   click it goes out with, tick. For every base varp a quest varbit sits on, check the
   record's `scope`/`transmit` (its block in the `.varp` file `pack/osrs243/varp.packsources`
   names: `grep -rn '^\[<varp>\]' scripts --include=*.varp`): TGV's
   five varbits sat on `varp_awarded_points`, `temp, transmit=no` -- never sent, lost at
   logout. Read BOTH fields for EVERY word the quest writes, sent or not: only `scope=perm`
   is saved. Monkey Madness I (2026-11-14) kept all four of its state words (varps 371..374)
   `temp`, so every sub-stage was dropped at logout, and the unsent one hid an npc's op: a
   multinpc's form is picked on the CLIENT, so a `transmit=no` word under its `multivarbit`
   means the op the recording presses (Waydar's Travel) is never offered. State the fields
   in the varp's own record (every field is stated there, once). A varbit set once to an odd value at a stage (`ballista` = 2) is a per-player ROLL:
   find what reads it (a riddle, an answer) and roll it there with `random(n)`.
5. **The start and the end.** Recorded rev 241 quests start: the combat-level warning mesbox
   ("Before starting this quest, be aware that your combat level is lower than the recommended
   level of N.") when below, `~p_choice2_header("Yes.", 1, "No.", 2, "Start the <Quest> quest?")`,
   then the stage and `mes("You've started a new quest: @q_mes@<Quest></col>")` going out with
   the next page. The completion (stage, `~quest_complete_rewards` with the recorded scroll
   lines) goes out on the recorded click, usually the last page's -- never queued at the start
   of a closing scene (TGV completed before its ceremony began).
6. **Every page** (§10): `tools/rsprox/rsprox_pages.py <txt>`, then check mechanically that each
   recorded page's text (`<br>` -> space) is in our scripts verbatim with its mood. Our layout
   wraps where the client does: delete every forced `|`; keep Jagex's double spaces; write a
   coloured aside with Jagex's own breaks (`"...to be<br><col=ffffff>singing.)"`). Menu option
   ORDER is recorded too.
7. **Every op the cache gives each npc and loc.** A multinpc rung's ops (`elkoy_2ops`: Talk-to,
   Follow) bind on the parent (`[opnpc3,elkoy]`); a recorded op with no binding (Elkoy's
   Follow) is a defect. ap vs op from the player's tile when the answer comes (§1): a page
   opened from two tiles is `[apnpc1]` + `p_aprange(2)`.
8. **Recurring frames.** A shape that repeats (a guide's fade-teleport-page, a scene lock) is
   one proc copied from the recording packet for packet, and checked once on a
   `TORIRSSERVER_TRACE_OUT=2` run (the tick log has no interface rows).
9. **The quest journal.** Its text is NOT in the cache and is sent ONLY when the player opens
   it, so only a recording that opens it at a stage can verify that stage's text. The packets:
   - The quest list's op sets varp `latest_quest_journal` (3679) to the quest's id.
   - Not started (index 4332 [35]): `questjournal_overview` (782) opens. Its title is an
     `if_settext`. Clientscript `questjournal_overview_setup` (6821) gets the quest's dbrow and
     one server string, the start text ("talking to <col=800000>Brundt the Chieftain...").
   - Started (index 3437): title `if_settext questjournal:title (119:5)`, `quest_journal_reset`
     (5240), one `if_settext questjournal:qjN` per line, then `if_opensub questjournal (119)`.
     The server wraps each line with Jagex's own `<col>` tags. Copy them verbatim.
   - The cache's `quest` dbtable holds only metadata: name, start npc/loc/coord,
     requirements, quest points, xp, `unstartedstate`/`endstate`. The overview and the quest
     list draw from it. The list's colour compares the quest varp against those states, so our
     stage numbers must equal Jagex's. The varp and varbits go out whenever they change,
     journal open or not: any recording shows the stage it was at.

   - The text is wrapped to **350 px of p12_full** (`^questjournal_text_width`). That is
     narrower than the 415 px qj components: 1,460 recorded rows all fit 350, and every
     mid-sentence break falls at 351 or more.
   - Two formats. In current journals (Ides of Milk, 4381) every finished step is a
     paragraph whose EVERY row starts `<str>`, with no blank rows between paragraphs. The
     current step is unstruck in `<col=000080>`, with names in `<col=800000>`, and its
     wording can differ from its struck form. At the end: a blank row, then
     `<col=ff0000>QUEST COMPLETE!`. Older journals (Pirate's Treasure, 4378) start with a
     blank row and separate paragraphs with blank rows, every row reopening its colour.
   - Write a struck paragraph with `~journal_struck(text)`, never `^journal_done` before a
     long string: the engine's split carries colour across a wrap but not the strike.
   - A recording of the COMPLETED journal gives every finished step's text verbatim. The wiki
     has per-state journal transcripts for 26 quests (`Transcript:<Quest>/Journal`), with the
     current step's wording; key each state to the recorded stage values.

   Search for a recording that opens it (`rsprox_index.py search interface 119`, `... 782`,
   then `grep -n "questjournal" <txt>` for the quest's title or dbrow). Read the stage varp at
   that tick, and diff every row for that stage. Rows compared as plain text check the wraps:
   `test/quests/_journals.lua` does this, row for row against 4381 and 4378. A stage no
   recording opens is UNVERIFIED in the doc: a LostCity `*_journal.rs2` is 2004 text (§16).
   The test's `quest.journal` row only checks that a title exists.
10. **The rewards' features.** What the scroll grants must work: TGV's "Spirit Tree Access"
    is the spirit trees' menu (`menu` 217 "Spirit Tree Locations", recorded in 311 and 3976).
11. **Fights** get one agent each (owner rule: Opus 5.5, max effort, sequential): §13, §13b,
    §9 for every encounter, including npcs that attack on sight in a quest area.
12. **Npc info is part of the port, not only its audit.** Every `[facing]`, `[say]` and
    `[enabled_ops]` block the recording sends for the content's npcs is written in the content
    on its recorded tick: `npc_facedir`/`npc_faceangle`, `npc_facesquare`, `npc_facenpc`,
    `npc_faceplayer`, `npc_facereset`, `npc_say`, `npc_setops` (§9). Only the turn to the
    player on a page comes from the engine.
    - Build it from `npc_block_inventory.py <txt>... --ours <ticklog.tsv> --values`, the same
      pass as the pages and ops, never after them. Every other MISSING kind (`transformation`,
      `level_change`, `[bas]`, ...) is built too, or gets a named reason.
    - Count npc rows only: a transcript's `[facing]` lines include the player's own.
    - Find what triggers each kind (a spawn pose, a scene's setup, a page, the end of a walk).
    - `[say]`: every recorded speaker says their lines. A crowd's lines sent through one
      member is a defect.
    - The test must reach it: a block that only fires in a fight or scene the test leaves
      early has not been compared. Stay in it (win branch included), then re-run the inventory.
    - The doc gets one table per block kind: recorded count, ours before and after, verdict.

    Death on the Isle (2026-11-08) passed 181/181 rows with 2,949 lines of script, one
    `npc_facereset` and no other face command against 439 recorded npc faces, no `npc_setops`
    against 112 `enabled_ops`, and its crowd's lines coming from one spectator.
13. **The test follows the recorded flow**, waits out no-continue boxes and fades before
    reading the next page, and stands where the recording stood (a wandering npc behind bars
    read from 3 tiles instead of 2 made the route leave the room).
14. **Write the doc as you go**: one table per section (R / ours / verdict), the action and
    teleport inventories with a verdict per row, and an Open list. A row with no verdict means
    the port is not done.
15. **Build every branch of a mechanism, not the recorded ones. The Open list is not a
    place to park work the recording can decide.** A recording shows some instances of a
    system (some cart rides, some puzzle layouts, some dialogue branches, some loot rolls, a
    few fares); the content must handle every instance the system allows. So:
    - **Model, validate, then generate.** Fit the rule from the recorded instances (the
      geometry the server sends -- loc builds, interface layouts, enums -- plus the movement
      each instance produced), write it as a script or generator, and prove it reproduces
      EVERY recorded instance packet for packet (tile by tile, tick by tick) before trusting
      it. Then build the unrecorded instances from the same rule, and label only the values
      the rule had to guess. A generator writes the content's first version only: the file
      is kept by hand from then on, its header says `First written by tools/<x> (<date>);
      kept by hand.`, and no check compares it with the generator (docs/PACK_REVCONFIG.md,
      "Generators").
    - **Test every branch**: a generated test that drives each leaf (every dead end, every
      empty switch, every destination), not only the path the quest needs.
    - **"The recorded path works, the rest jumps to the end" is a shortcut, not a port.**
      Forgettable Tale (2026-11-22) first shipped its tunnel puzzle as "the first three moves,
      then a teleport to where the route ends", a hand-copied route table, the track region
      shared by all players and nine of 80 ride outcomes reachable. The recording already held
      every track piece of all three junction groups (the server's `loc_add_change` build of
      the region, ~600 per group), and its 20 rides fixed the movement rules. Rebuilt: three
      generated junction trees (8, 12, 19 switches, numbered breadth-first, one recorded
      exception), every ride reproduced 20/20, all 80 leaves tested
      (`test/quests/forgettabletale_tracks.lua`), each group in the player's own copy.
    - **"Reproduces every recorded instance" means every FIELD, not the one you checked.**
      That "20/20" compared landing tiles only. The packet-level audit afterwards found the
      step delays (90 before a turn, with a tick's wait after) and every step's angle wrong:
      `p_exactmove`'s last argument is `^exact_north..^exact_west` (0..3), and the recorded
      1536 went out as north on every Keldagrim cart. Validate delays, gaps, angles and
      sounds as well as positions (`tools/rsprox/forgettable_tale/delays.py`), then diff the
      running content's wire against the recording (below).
    - **Audit each scene on the wire, not from the transcript.** Drive the scene under
      scriptrun with `TORIRS_SCRIPTRUN_WIRELOG=<file>` (a scratch driver that sets the stage
      and the state with `::setvar` when scriptrun cannot press the interface on the way),
      then `tools/rsprox/wirelog_tells.py --rec <txt> --rfrom/--rto --ours <file> --anchor-r
      --anchor-o --xlate <copy offset> --only-diff`, per scene, until each left line has a
      named reason. In Forgettable Tale this found, after the scenes were "ported": eight
      hops through the copy before every tunnel landing, three pans with one timing, a room's
      song, Jagex's fuller panel lock, overhead lines said in 184-px pieces with the head
      animating for the pieces, five missing sounds and the kebab taken 160 ticks early.
    - **`wirelog_tells.py` reads only the PLAYER's own packets. It is blind to the cast.**
      The same Forgettable Tale audit diffed "to nothing" while the last scene's ten chaos
      dwarves, the emissary, the director, Grimsson and Grunsh were all added on their ticks
      and never moved, and the player stood where Jagex walks them ten tiles (owner, 2026-11-23:
      "the spying scene failed to show the chaos dwarves marching"). The doc's Open list even
      said "npc info not yet run" while the scenes were reported done. Run §12b's cast diff
      for every scene as part of this audit; a scene is not audited until it has run.
    - **A copy is built from zones: read its rebuild_region before believing a "jump".** The
      default transcript translates every copied tile back to its template tile, so a copy
      composed from zones of different planes reads as plane changes and far teleports that
      never happened. Forgettable Tale's tunnels are the template's planes 0-1 with the
      platforms' plane-2/3 zones copied in past each mouth; the transcript showed every cart
      "jumping" to plane 3, and the port jumped. Transcribe with every filter on
      (`~/.rsprox-index-cache/home-wire`, for `rebuild_region` and its `build_area` zone list)
      and read the moves in the `--raw` transcript (copy coordinates); build the copy zone by
      zone (`map_instance_alloc` + `map_instance_setchunk`), including the zones Jagex leaves
      OUT (the pub's plane-1 zone over the chair, so its camera sees in).
    - **Before writing an Open row, ask what in the recordings decides it.** Index the other
      sessions too (`rsprox_index.py search`), the `--bas` and `--raw` variants, the zone
      builds, the interface packets. "Library: the book shows no text" was open while the
      recording carried every row of the book and both letters; "the beer's stats are not
      ported" while its `update_stat_v2` lines and the bases 1,400 ticks earlier decided the
      formula. An Open row is for what no recording, cache entry or validated rule can settle,
      and it says which recording would settle it.

## The loop

1. **Find the interaction.** Transcribe with `--bas` too (`rsprox_index.py get <id> --bas`)
   whenever the content hands the player anything wieldable or changes their look: the
   default transcript has no player `[bas]` or `[equipment]` (§1b, §11). `--bas` itself still
   hides the BODY: `[identkit]`, `[interface_identkit]` and `[colours]` print only in a
   home-wire transcript (below, "A prop that is not an obj"); read one whenever the player's
   look changes. Search by the loc/npc/obj/interface id, then
   `python3 tools/rsprox/rsprox_interact.py <txt> --list` to count every click in the session.
   Prefer a normal-world session (activity `-` or a place name). Use rev 238+ when facing matters.
2. **Trace it.** `rsprox_interact.py <txt> --op '<regex on the click line>' --max 5`. It prints
   every tick around the click, labelled `C+n` (from the click) and `L+n` (from the player's last
   step). Clock varps, other npcs' wandering and zone re-sends are filtered out. `--npc <word>`
   keeps an npc, `--all` keeps everything, and `--from T --to T` prints a plain window. Read
   **several** occurrences: one recording shows one roll.
3. **Unpack the npc info. Never skip it.** `rsprox_interact.py` and `rsprox_tells.py` filter
   other npcs' movement and most ext-info out, so a timeline built only on them has never seen
   how an npc moves, faces, transforms or leaves. For every npc type the content touches, run
   `python3 tools/rsprox/rsprox_npcinfo.py <txt>... --match '<npc name regex>' --raw-dir
   ~/.rsprox-index-cache/home-raw/.rsprox/binary/archive` and write its per-life record (§9):
   spawn angle and add-tick ext-info, movement kind and tiles per tick, facing kinds, sequences
   with delays (and which ones never appear, e.g. no defend seq), transformations, level_change,
   enabled_ops, headicons, hit and headbar ids, and death seq to `[del]`. Then compare each line
   with the npc's config and scripts (defaultmode, wanderrange, huntmode/huntrange, attackrange,
   death_delay, defend_anim, the forms' headicons). Most npc records still carry the seed
   values `hitpoints=10`, `attack=1`, null sounds and `huntmode=none`: assume they are wrong
   until the content has set them from a recording.

   **Then take the block-kind inventory, before any per-block diff:**
   `python3 tools/rsprox/npc_block_inventory.py <txt>... --ours <ticklog.tsv> --match '<regex>'
   --values`. It lists EVERY npc-info block kind each npc type gets on the wire (`[bas]`,
   `[body_customisation]`, `[headicon_customisation]`, `[transformation]`, `[transparency]`,
   `[exact_move]`, ...), with our count and the distinct values on both sides, and flags a kind
   the recording has and ours never sends. The timeline tools print a CHOSEN set of blocks:
   `npc_timeline.py` and `rsprox_tells.py` never show `[bas]` or `[body_customisation]`, so an
   audit built on them cannot see a kind is missing. Ezekiel's finale passed three "every
   block" audits that way and shipped with no stances or models: the fence swords played their
   type's animated template forever, the V swords drew nothing so the lightning struck bare
   floor, the death sword showed over him as he died (2026-10-22). Every MISSING row and
   every value only one side has is a defect or a named reason (the raiders' kit: a
   `windsurge_impact` on a sword is a raider's spell).

   **Then every MULTINPC's stance, which rides in no packet:**
   `python3 tools/rsprox/multinpc_stance_audit.py <txt>... [--match '<regex>']`. A multinpc
   goes out as its shell (`id=`) and is drawn as the rung its varbit picks (`multinpc=`).
   Size, turn speed and the whole stance set are the SHELL's, and only the model, name and ops
   are the rung's (deob `Statics.method4320`; ours `ToriRS_NpcEntityFacts`). A shell that sits
   up in bed over a rung standing in `human_ready` sends no `[bas]`, so the block inventory
   above correctly shows nothing. The Corsair Curse's sick crew passed every block audit that
   way while our client stood all four up beside their beds (2026-10-25). For every DIFFERS
   row, read the client's pose (`t.npc.pose(sym)` -> `set ready N` must be the shell's) and
   photograph the npc where the player meets it.

   **Then the movement of EVERY npc type the content spawns -- not only the monsters.** Nearly
   every npc record states `defaultmode=wander, wanderrange=5`, so a type nobody has set up
   wanders on top of whatever its script does with it. Hazards, modifier
   objects, gibs, decoration and lobby extras are npcs too, and they are the ones nobody
   thinks to path-check:
   - `python3 tools/rsprox/npc_movement_audit.py defaults <content dir>` lists every type the
     content spawns or names, with the `defaultmode`/`wanderrange`/`moverestrict` its record
     states, and flags each `WANDERS`. Every flagged type needs a recording that shows it
     wandering; otherwise set `defaultmode=none, wanderrange=0` in its record.
   - `python3 tools/rsprox/npc_movement_audit.py paths --rec <txt|@list>... --ours
     <ticklog.tsv>...` prints per type: lives, steps per life, the gap between steps (1 =
     a tile a tick, 2 = a crawl or a two-tick script), the recorded move kinds (walk / run /
     crawl / teleport), and for ours the diagonal and undo shares (a wanderer's signature).
     Every type is a row; a type with steps on one side only, or a different gap histogram,
     is a defect.
   The Colosseum (2026-10-24) passed a pathing audit of all eleven monster types and Sol
   while its solar flares -- scripted to crawl a 5x5 square round a pillar, a tile every 2
   ticks -- ran on the generated `wander` default and came out as one-tick diagonal steps
   off the square; the five gib types had the same default. The audit had looked at the
   npcs that attack.

   **Then work out each moving npc's ROUTE, not only that it moves.** A gap histogram
   cannot tell a guard walking one fixed loop from a wanderer five tiles round its spawn;
   the tiles can. `python3 tools/rsprox/npc_routes.py <txt>... --match '<regex>'` reads
   every view of each npc slot, pooled on absolute ticks (an npc that leaves view and comes
   back kept walking), and per type prints:
   - the class: `STILL`, `WANDER`, `PATROL` (a period found: the slot's tile at t equals
     its tile at t + P on >= 90% of the ticks seen), or `SCRIPTED` (a few bursts of steps);
   - for a route: `ROUTE ... period P` with the `patrolN=<coord>,<pause>` lines for the
     content's `.npc`, fitted as the fewest waypoints our patrol retraces exactly
     (`npc_take_step`: diagonal first, then x, then z), each stand's pause in OUR units (an
     npc that arrives on t and steps on t+g has pause g-2; a stand of 2 cannot be said and
     is flagged), "our engine retraces N/P", and the share of every recorded tick on the
     route at its best phase per view, with the runs off it (a catch, a fight, a player in
     the way) listed by tick;
   - for a wanderer: the box it keeps to, the tiles per walk and the ticks between walks;
     the `wanderrange` is the farthest recorded tile from the SPAWN ROW, not the box's size
     (compute it against the `.spawn` row; a first-seen tile is not the spawn).
   Then change the npc's own record (`defaultmode=patrol` + `patrolN=`, or `wanderrange=`).
   Every record states every field once, and nearly every npc carries `defaultmode=wander`,
   `wanderrange=5` until someone sets it; a field stated twice fails the servpack. Check the result on OUR tick log (`npc_tile` rows of the type) and say what
   the route fit could not express: a recorded TELEJUMP inside a loop (Jagex's patrol gives
   up on a blocked leg and jumps; ours walks round), a guard seen too briefly to fit (fit
   its mirror twin and score the mirrored route against its few views). Interrupts are
   behaviour too: a guard that stops to catch the player, then resumes on a new phase.

   Ratcatchers (2026-11-22, index 4650) had ten mansion guards on the generated 5-tile
   wander; the recording shows ten fixed loops (40 to 240 ticks, mirror images about
   x = 2847.5), 99%+ of every view on the fitted route, and 41 catches whose geometry fits
   "within 6 tiles with a line of sight" -- a stealth section whose whole puzzle is the
   routes' timing. Its quest npcs wandered 2 or 3 where ours wandered 5, and Jimmy Dazzler,
   who walks, was generated standing still.
4. **Write the timeline down** in the analysis doc as `L+1 face; L+2 seq 827, busy=1; L+3
   teleport`, citing session and tick (`index 4286 [38]`).
5. **Find our side.** Grep `OSRS-Content/osrs-content/scripts` for the trigger (by name,
   or by `_category` from the loc's `.loc` config). If its header says it was ported from
   LostCity, do §16 first: none of it is OSRS until shown. Check the shared procs first:
   - `~climb*` / `~maplink_try` in `scripts/ladders_stairs/osrs243/`
   - door procs in `scripts/doors/osrs243/`
   - `~chatnpc` / `~chatplayer` / `~mesbox` / `~objbox` / `~p_choice*` in `scripts/interface_chat/osrs243/chat.rs2`
6. **Implement**, mapping each recorded line to its command with PACKETS.md.
   Where the files are: a feature's scripts and records sit together in
   `scripts/<area or feature>/<world>/` (`scripts/quests/quest_cook/osrs243/`). A build reads
   only the files its world's lists name, `pack/<world>/<kind>.packsources` (an `.rs2` or
   `.constant` in `script.packsources`, an `.npc` in `npc.packsources`, a `.spawn` in
   `spawn.packsources`). So a NEW file needs its line in the list of every world that should
   have it (osrs243, and torirs and torirs_extras, which name osrs243's files): the lists are
   sorted by path, except `spawn.packsources`, which is in load order. A NEW record needs its
   name in each such world's `pack/<world>/<type>.pack` too (a bare `name` line at the end;
   `id=name` only for an id a client cache holds). A record is whole: every field once, client
   and server in one block, server-only params as `server_param=`. osrs243 must equal Jagex's
   cache, so change only server fields of its records; a client-visible change goes in the
   torirs world's own file (`scripts/<feature>/torirs/`, same name, its list line swapped).
7. **Verify on our wire, not in our heads.** Run a scriptrun test (`test/<area>/<name>.lua`,
   `t.ticklog.start()`), then compare in two ways:
   - **Event timing:** `tools/rsprox/ticklog_tells.py` and `tools/rsprox_tells.py --anchor ... --ours`.
   - **Packet-exact checks:** `TORIRSSERVER_TRACE_OUT=1` (2 adds the bodies) prints our every
     packet with the tick. Count `SERVER_TICK_END` to line ticks up.

   Remember the tick log has no message/interface rows (see the `rsprox` skill's §5).
8. **The wire audit is REQUIRED, and nothing is done without it** (step 7 made concrete; see
   "The wire audit" below). Copying recorded numbers into a script and a green test are NOT
   parity: a quest gate checks that the quest completes, never what it sounded or looked like.

## The wire audit (required before calling any content done)

A Night at the Theatre (2026-10-20) went green on its quest gate with every dialogue page matching
the recording -- and every vyrewatch in the tree silent (attack/defend/death sounds `null` in the
npc records), a coffin splat missing, and a defend animation the recording never plays.
Nobody had asked our server what it sent. Do this for EVERY section of the content (each room,
fight, cutscene, interaction), before reporting it finished:

1. **Record ours.** The test calls `t.ticklog.start()` (quest tests: once, in the first leg run in
   the process, with a `t.ticklog.mark("leg.<name>")` per leg) and keeps
   `build/quest_gate/<run>/ticklog.tsv`.
2. **Print both sides as the same timeline**, per section window:
   `python3 tools/rsprox/rsprox_tells.py <txt> --from T0 --to T1 --timeline` (recording) and
   `python3 tools/rsprox/ticklog_tells.py <ticklog.tsv> --from t0 --to t1` (ours; filter to the
   content kinds: `sound npc_anim npc_spotanim player_anim player_spotanim map_spotanim projectile
   loc_set loc_anim music jingle npc_spawn npc_death hit_*`). Align on an event both have (the
   op, a spawn, the music change), never on the click.
3. **Walk every row of the recording and give it a verdict**: matched, fixed, the recorder's own kit
   (their weapon's swing seq and sound, their spec, their teleport out), or engine-generic (named,
   then checked once in a second session). Then walk every row of OURS the recording lacks:
   delete it, or explain it. Check, field by field:
   - **Music:** `midi_song_v2`'s whole envelope (our tick log's music row carries it: c..f), not just the id.
   - **Sounds:** every `synth_sound` (id, loops, delay) and every `sound_area` (id, loops, delay,
     range, tile). Name each id in our cache, rev 242 (`OSRS-Content/osrs-content/pack/osrs243/4_soundeffects.pack`).
     Npc attack/defend/death sounds come from the npc config's `attack_sound`/`defend_sound`/
     `death_sound` params (`server_param=` lines in the npc's record), and nearly every record
     sets them to `null`: a fight is silent until content sets them.
   - **Animations:** every npc and player seq with its `delay`, and which ticks it is ABSENT on
     (an npc that never plays its defend seq in the recording must not play one here).
   - **Spotanims:** id, height, delay, and whose (npc/player/map tile).
   - **Projectiles:** every field -- source tile, target, id, `starttime`, `endtime`, `angle`,
     `progress`, start and end height -- against a fit across many shots (section 4).
   - **Locs, music, jingles, varbits, npc spawns (tile, angle), npc deaths and despawn delay.**
   - **The PLAYER's appearance, EVERY field of the block:** every `[bas]` and `[equipment]`
     the recorder's appearance block carries across the section (an equip of an item the
     content gave, a transform, a stance), against the obj's `*_baseanim` params, AND every
     `[identkit]` / `[interface_identkit]` / `[colours]` change, which only a home-wire
     transcript prints. The default transcript and `ticklog_tells` show none of it, and
     `--bas` none of the kits. Misthalin Mystery passed its audit with the killer's knife on
     the plain `human_*` stance (index 4336 [1924]); every Keldagrim and Tourist Trap mine
     cart shipped without its cart, which is feet kit 82 (index 4494 [2820]).
   - **Every number: values, delays, durations, counts, cooldowns, and each constant's
     session** (§13c, `constant_provenance.py`). A tells match is not a numbers match.
   - **Damage, every attack** (§13): the splats on the player per cause, prayed and not --
     zero rate, max, the prayed distribution -- against ours, and the npc's levels against
     the cache.
   - **EVERY SPLAT AND EVERY HEAL HAS A CAUSE** (§13b): run `tools/rsprox/rsprox_hit_causes.py`
     over every session of the room and our tick logs; no leftover (`none`, REC-ONLY) and no
     heal on either side may go unexplained. Matching each attack's values is not this: the
     Ezekiel audit matched every attack's range and never asked what hit on the other ticks
     (a second star beat, the melee under him: 2026-10-22).
   - **EVERY INTERFACE THE SECTION OPENS: the whole opening tick** (§8b):
     `rsprox_openings.py show <interface>`, and `make -C src check-screen-openings` passes.
   - **WHAT THE TOOL DID NOT LIST.** Both `rsprox_tells.py` end with a line naming the packet
     kinds they read and did not print, with counts. Each kind there needs a look with another
     tool (`wirelog_tells.py` has clientscripts, interfaces and vars) or a reason. They dropped
     `runclientscript` without a word until 2026-12-31.
   - **WHAT REACHED THE CLIENT, not what the server wrote.** The tick log records every
     varp write whether or not it is sent; most varp records say `transmit=no`. The
     Colosseum wrote its wave clock, glory and modifier ranks on the recorded ticks for three
     audits and sent none of them (2026-10-24). Run `tools/rsprox/varp_transmit_audit.py
     <transcripts>`: every row is a recorded var we never send. Then diff the scriptrun
     wirelog (`TORIRS_SCRIPTRUN_WIRELOG`; its `pkt` lines name every packet) against the
     transcript per packet kind: VARPs, clientscripts (3932 after every song), interface
     packets, `busy` (varbit 12393, the engine's), and every interpolated string's TEXT (a
     `<name(..)>` the compiler did not know went out as literal text).
   - **NPC INFO, EVERY BLOCK, EVERY TICK -- never skipped.** Start from the per-type, per-life
     summary (`tools/rsprox/rsprox_npcinfo.py --match <regex>`, step 3 of the loop: movement kind
     and tiles per tick, wander vs standing, headicon frames per form, hitsplat and headbar ids,
     death seq to `[del]`), then diff tick by tick. Everything an npc does is in the
     npc info packet, and the inventory tools see only part of it: `rsprox_tells.py --ours` counts
     seqs and spotanims per window and **never compares facing**, and ticklog_tells prints no
     facing at all. For every npc the content drives (the boss above all), diff its whole
     per-tick npc-info stream against ours: `[sequence]` (id AND delay, on the same tick),
     `[spotanim]` (slot, id, height, delay), **`[facing]`** (`coord=`, `player=`/entity,
     `type=reset`, `angle=`), `[say]`, `[transformation]`, `level_change`, `enabled_ops`,
     `[headbar]`, `[transparency]`, `exact_move`, and the movement kind and steps -- of
     EVERY type the content spawns, hazards and gibs included (`npc_movement_audit.py`,
     step 3). Align on the
     section's own anchor (the form change, the spawn), not on the fight's start, and count
     matched / recording-only / ours-only per block kind. Ocellus (2026-10-21) passed a tells
     inventory with his facing never sent (0 of 28 faces in phase 1, 0 of 72 in phase 4) and
     half his phase-1 seqs off by ticks; `docs/rsprox-analysis/guthixian_archive/tools/
     oc_stream.py` is the template for this diff. Our tick log's `npc_face` rows: a coord row
     from `npc_facesquare`, and `x = -1, z = target` for an entity face or its reset (`-1`),
     written at the end of the tick the block goes out.
   - **WHAT THE CACHE DRAWS, on our client.** A multinpc/multiloc the content leaves "to the
     cache" (a stage varbit picks the sick crew, the burning driftwood, a hidden bed) is a
     claim about OUR client, not about Jagex's data. For each one: a client read
     (`t.npc.pose`, the loc's id) and a photograph in EVERY state the content passes
     through, INSIDE the scenes as well. A quest test that photographs a scene only before
     and after it has not seen what the scene shows. The Corsair Curse doc said "the cache
     does the rest" and no shot was ever taken of a sick crew member from inside a hut or of
     the burning driftwood (2026-10-25).
4. **Write it down**: one table per section in the analysis doc (`R`, ours, verdict), citing the
   recording ticks, and the counts behind each rule ("6/6"). A section without a table is not
   audited.
5. **Report what is still open** -- a mismatch you could not fix is a named gap in the doc and in
   your reply, not silence.

## The timing model (measure everything from here)

- **C** = the click line's tick. It jitters ±1 (the proxy files it when it saw it). Never time from C.
- **L** = the player's last movement step on the way to the target. The tool finds it.
- **An op on a loc/npc the player walked to fires at L+1.** The engine holds ops for a player who
  moved. That tick carries the **face** (`face_angle` ≤237, `[facing] coord=..[, sizex, sizez]`
  238+) and the op's first packets. **Already in reach (no walk): it fires on C**, often with no
  face packet.
- **Script time from the op tick O:** `p_arrivedelay` waits one tick if the player moved (O+1).
  `p_delay(n)` resumes at **now + 1 + n**: `p_delay(0)` is the next tick.
- A dialogue click (`resume_pausebutton`) is answered on its own tick (the next page arrives with it).
- Recorded examples, cite them:
  - **Ladder down** (rsprox.net 1102 [13855..]):
    - L+1 face
    - L+2 seq `human_pickupfloor` 827, `busy`=1
    - L+3 `teleport` to the plane below, `busy`=0

    That is `p_arrivedelay; anim(..); p_delay(0); teleport`. Ladder up uses `human_reachforladder` in our reference (no recording checked yet).
  - **Spiral stairs** (index 4286 [36..39]): L+1 `[facing] coord=` the stairs; L+2 `teleport`, no anim. From a standing start ([41]), the teleport comes on C.
  - **Door** (rsprox.net 3216 [651..656]): at L+1, `face_angle`, then `loc_del` of the closed door, then `loc_add_change` of `*_open` on the neighbouring tile with the rotation turned one step, then `synth_sound` 62 `door_open`.
  - **Double gate** (rsprox.net 3226 [5513]): both leaves at L+1. `synth_sound` 67 opens it and 66 closes it.

## 1. Loc interactions: op vs ap

- **op** (`[oploc<N>,x]`): fires when the player is *adjacent* to (has reached) the loc, at L+1.
- **ap** (`[aploc<N>,x]`): fires as soon as the player is within the ap range **and** has line of
  sight, possibly mid-walk. The default range is 10 (`TORIRSSERVER_AP_RANGE_DEFAULT`, the
  reference's PathingEntity value). The script narrows it with `p_aprange(n)`; the engine
  re-tries and the script runs again when within n. If an ap trigger runs and never calls
  `p_aprange`, the interaction ends. The engine order is in `interaction_try`
  (`src/torirsserver/torirs_server_world.c`).
- **Read it from the recording:** the tick of the server's first answer, and the player's tile then.
  - The walk ends adjacent and the answer comes at L+1: **op**.
  - The walk stops short (the player halts at distance d) and the answer comes then: **ap** with `p_aprange(d)`.
- **Unreachable locs need ap.** A loc ringed by blocking scenery (the Wintertodt braziers' `wint_inviswall`) can never be "reached": plain oploc never fires. Use `[aploc1,..]` + `p_aprange(1)`.
- An op on a moving npc (Lara walking) re-paths. The recording shows the `opnpc` line repeated each time the client re-sent it.
- Check `enabled_ops` / `hidelocops` / `opflags` (rev 241) when an op should be unclickable for a while.

## 1b. Loc, obj and inventory interactions: the recorded shapes

Every interaction is a few packets on fixed ticks from the op tick O (the face). Read each one's
O-relative shape with `rsprox_interact.py --op` and copy it; these recur (Misthalin Mystery,
index 4336, cites in `docs/rsprox-analysis/quests/misthalin_mystery.md`):

| interaction | O | O+1 | O+2.. |
|---|---|---|---|
| take an item off a loc ("You take the knife from the table.") | `human_pickuptable`/`_pickupfloor` + synth `pick` (2581) | the line + `inv_add` | |
| search that finds an item | anim + `pick` + `inv_add` + objbox, all on O | | (some sit O+2: `p_delay(1)` first; the painting [836]) |
| use an item on a loc that works | the stage + anim + mesbox/objbox | after the click: **"Nothing interesting happens."** (the script falls through to the default) | |
| locked door | synth `locked` (2402) + mesbox "The door is securely locked." | | |
| wrong key | `locked` + mesbox "The key doesn't fit." | | |
| key in a door | (O+1 after `p_arrivedelay` when walked) the line, `inv_del`, the stage, synth `unlock`/`ds_big_door_unlock`, a step onto the door's tile | the door: `inviswall` in its slot + its `*_inactive` leaf on the far tile for 2 ticks, synth `creakydoor_open` (56), the step across | the door back (temp `loc_add(.., 2)`) |
| a light/fuse attempt | the line + `human_createfire` | | O+3: `[sequence] id=-1` + the page |

- **Walk-through doors** are not swings: nothing stays open. The closed door becomes an
  invisible wall and the leaf a non-interactive loc on the far tile for two ticks while the
  player is stepped across (`p_teleport` of one tile goes out as a walk step). Both leaves of a
  double door change together. Copy each leaf's tile and rotation from the `loc_add_change` lines.
- **Ground items:** a take is `opobj3` -> `obj_del_specific` + synth `pick2` (2582) + `[sequence] id=-1`
  (engine); a drop is `obj_add_specific ... despawn=300, ownership=self` + synth `put_down` (2739);
  an equip is the appearance block + the weapon category varbit + synth `equip_*`. A quest's
  private item (`ownership=self, neverturnpublic=true`) is `obj_add` in a copy, `obj_add_private` in
  the world. A permanent prop that every zone re-send repeats (`obj_add_specific` with no
  `despawn`) is a spawn: an `==== OBJ ====` row in the content's `.spawn`.
- **Every item the content hands out that can be wielded: read its equip in a `--bas`
  transcript.** The default transcript drops the `[appearance]` block, so a quest item's own
  stance is invisible there. Misthalin Mystery shipped with the killer's knife walking like
  bare hands: wielding it (index 4336 [1924]) sends `[bas] ready=elid_choc_ice_seller_ready
  (2911), walk=walkback=hween16_knife_walk (7327), run=human_toadcannon_running (2322)`.
  `grep -n "wearpos=\|\[bas\]" idx<N>.txt` in the `--bas` transcript lists every equip and
  stance. Ours: the obj's `ready_baseanim`, `turnonspot_baseanim`, `walk_{f,b,l,r}_baseanim`
  and `running_baseanim` params (`server_param=` lines). Nearly every obj record states
  `human_*`, so put the recorded ones in the obj's own record
  (`scripts/quests/quest_misthalinmystery/osrs243/misthalinmystery.obj`). Check the same equip's `combat_weapon_category` (357) and the combat
  tab's `title`/`category` text too.
- **A prop that is not an obj: the body kit.** When a stance looks like it is missing a prop
  (sitting with nothing to sit in, holding nothing), no loc, npc, spotanim or obj follows the
  player, and the worn tab empties a slot for no visible reason, the prop is a BODY KIT. The
  appearance block swaps one of the player's identkits for a hidden one (`notselectable=yes`
  in its `.idk` record, `scripts/general/osrs243/general.idk`, its `model1` the prop). The mine cart is the case that taught this:
  Keldagrim's and the Tourist Trap's rides send feet kit 42 -> `idk_82` (model 7117) with
  `human_minecart_anim`, in both kit lists, colours unchanged, and 42 again on landing
  (4494 [2820] / [2838], 4531 [9262] / [9293]). The boots come off first (worn slot 10 into
  `minecart_temp_inv`) because worn boots fill the feet slot and the kit would not draw. That
  emptied slot is the tell. The first port read only `--bas`, concluded "Jagex sends no cart",
  and shipped a player squatting on the rails.
  - **Read it** in a home-wire transcript (every RSProx filter on): link the session's `.bin`
    (`~/.rsprox-index-cache/bin/idx<N>.bin`, fetched by any `rsprox_index.py get <N>`) into
    `H=~/.rsprox-index-cache/home-wire`'s `.rsprox/binary/archive/`, then run
    `cd $H && java -Duser.home=$H -cp "$(cat ~/rsprox-index-data/rsprox-c.classpath)" net.rsprox.proxy.cli.TranscribeCommandKt -name archive/idx<N>`.
    Then `grep -n "wearpos=<part>, id=" $H/.rsprox/binary/archive/idx<N>.txt | awk -F'id=' '{print $2}' | sort | uniq -c`
    lists every kit that part ever wore. A kit seen on only a few ticks is a prop: print
    the ticks it starts and stops on.
  - **Build it** with `setidkit(idk_<n>, <that part's colour>)`, the colour from
    `~design_colour_index` so nothing recolours. Put the body back from the design varps
    (`~design_apply_kit(^design_part_<part>, %varp..._design_kit_<part>)`), never from a value
    you remember, because there is no `getidkit`. The kit is SAVED with the character, so a
    swap a disconnect can cut short needs a temp varp and a `[logout]` entry that undoes it.
    `scripts/general/osrs243/minecart_seat.rs2` is the worked example (`~minecart_seat` /
    `~minecart_unseat` / `~minecart_on_logout`). Body type B has its own kit (bodypart + 7:
    the cart's twin is `idk_83`).
  - **Check it in the client**, not under scriptrun: scriptrun drops appearance packets, so
    only a photograph from a client running the private pack shows the prop.
- **Inventory ops:** `if_buttonx com=inventory:items op=N` is the obj's iop N-1 (`op=2` = Read /
  Drink = `[opheld1,..]`; `op=3` Wield; `op=7` Drop).
- **Notes and letters** are not mesboxes: `letterscroll` (interface 70) is filled line by line
  (`lj1..lj100`, `%varp_pagepos` counting each one, every count sent), then
  `toplevel_mainmodal_open` (2524) and `if_opensub mainmodal`. Write the stage before the scroll.
- **A scene with no op line in front of it is an area trigger.** Find the first answer (the fade,
  the varbit) and the player's tiles before it: it fires on the first tick the player's tile *read
  before that tick's movement* is inside the area (one tick after the step that entered it).
  Check every recorded tile in and out, and the tiles the player stood on earlier at the same
  stage (a zone-sized area that would have fired earlier is wrong). Ours: a `[timer]` armed by
  `[mapzone,..]` that tests rectangles (timers run before movement); `[zone,..]` fires the tick
  after a crossing but is 8x8. Label the fitted area with the tiles it is fitted to.
- **The op swallowed by a scene:** the op that walked the player there still fires (its face is
  on the wire); make it do nothing at that stage.

## 2. Maplinks: stairs, ladders, trapdoors, cave mouths

- The shape is fixed (see the timing model). The **destination** is the `newcoord` of the
  `teleport` line. A plane change is always `teleport`; there is no anim for stairs, rocks or vines.
- Ours: categories bind every climb loc (`scripts/ladders_stairs/osrs243/ladders.loc`,
  `ladders.rs2` beside it). `~climb(delta)` is ±1 plane on the same tile, unless
  `~maplink_try` finds a row in `maplink.dbrow` (same folder).
  - Its rows came from an import of the map; treat them as data, and do not hand-fix them
    one by one.
  - A destination the recording proves goes in `maplink_landings.dbrow`. Cite the session and tick.
- **Check the anim tick and the teleport tick against ours with a tick log.**
  `~climb_ladder_anim` does `anim(...); p_delay(1)`, but the recording puts the teleport one tick
  after the anim (`p_delay(0)` after an arrivedelay). Confirm before changing it: the op-tick
  hold and `p_arrivedelay` both shift it.
- After a plane change, the zone is re-sent (`obj_add_specific`/`loc_add_change` bursts). That is not content.

## 2b. Teleport items and maplinks: captured from the recordings, every one

Every way the recorder moves is content to capture from the recordings: maplinks (§2),
jewellery (glory, games necklace, ring of dueling, necklace of passage, ...), tablets, scrolls,
capes and books. That holds for every route to each destination: the backpack's Rub menu, its
right-click submenu, the worn tab's ops. "Ported from LostCity" or "from the wiki" never
counts as captured. On 2026-10-29, the 27 sessions of that day (index 4404..4430) used 9
tablets and 4 jewellery items. The audit found the games necklace and ring of dueling still
2004 ports: a menu instead of the submenu's destination, Burthorpe Games Rooms and Duel Arena
only, "Your Games Necklace has 4 uses left." The worn dueling ring's Castle Wars did nothing,
the worn games necklace said "Nothing interesting happens.", Battlefront teleported with the
spell cast instead of the tablet break, and every tablet scattered over 5x5 where Jagex lands
in 3x3.

1. **Find every use, by every route.** Run `rsprox_actions.py` over each session. Its TELEPORTS
   list names the click before each teleport. Read three click kinds:
   - `[if_subop] com=inventory:items ... op=6, subop=N`: the right-click submenu (Rub >
     Castle Wars). Ours gets it as `[opheld4,obj]` with `last_subop` = N + 1, the obj's
     1-based `subaction=4,<N+1>,<name>` entry. Read the dispatch from `last_subop`, never a menu.
   - `[if_buttonx] com=wornitems:slotK ... op=N`: a worn op. Ops 2..5 are the obj's
     `param_451..454` labels. Ours: `[inv_buttonN,wornitems:slotK]` when the slot has one
     (slot 2's dispatchers are in `amulet_of_glory.rs2` and `twocats.rs2`: add the item there).
     Otherwise the engine falls through to `[opheldN,obj]`, and the item tells the worn op from
     Wear (2), Rub (4) and Drop (5) by `last_com = wornitems:slotK` (`ring_of_dueling.rs2`).
     The engine stops worn ops at 5: a sixth worn destination never reaches content.
   - `[if_buttonx] com=inventory:items ... op=N`: the backpack op (op 2 = `opheld1`, tablets;
     op 6 = `opheld4`, plain Rub). A plain Rub opens a chatmenu: copy its title and its options
     (games necklace, index 4349 [970]: "Where would you like to teleport to?", five entries,
     no "Nowhere.", locked ones `<str>`).
2. **Pool landings from every cached session, not one.** One landing is one roll. Grep all of
   `~/.rsprox-index-cache/home-default/.rsprox/binary/archive/idx*.txt` for the item and
   tabulate each destination's landings. Fit the tile and radius to the box they fill
   (`map_findsquare(tile, 0, r, ^map_findsquare_lineofwalk)`): tablets are radius 1 (Varrock
   82/82 inside 3x3), jewellery radius 2. The tile is often not the spell's `tele_coord`
   (Ardougne's tablet 2661,3302 vs the spell's 2661,3301; Mind Altar 2979,3509 vs 2980,3512).
   The wiki's tile can be wrong: Wintertodt Camp is 1631,3940 r4 on the wiki, and both recorded
   landings are 1623..1624,3938. A destination no session reaches is taken from the wiki and
   written UNVERIFIED.
3. **Copy the shape and the lines.** Jewellery: the cast (`human_castteleport` 714 +
   `teleport_casting` 111 at 92 + `sound_area` 200 range 5, `~player_teleport_normal`) on the
   click, "You rub the necklace..." as spam on submenu and Rub routes only, then at C+3 the
   purple charge line with the count in WORDS ("Your games necklace has four uses left.") and the
   teleport, the item swapped for its next charge in the same slot (worn or backpack). Tablets:
   the break above, wilderness ones after a "Teleport into the wilderness?" "Yes|No" chatmenu
   (Cemetery, 4343). Scrolls: `teleport_scroll_open`, three ticks.
4. **Test every recorded route** (`test/magic/jewellery_teleports.lua`, `teleport_tablets.lua`):
   `t.player.inv_op(obj, 4, { subop = N })` for a submenu, `t.ui.invoke(<wornitems:slotK>, op)`
   for a worn op. Check the landing inside the fitted box, the line, and the next charge.

## 3. Loc changes and adds

- `loc_add_change` = a loc appears in a slot (coord + shape layer) or replaces the one there.
  `loc_del` = the slot empties. Shapes: 0-3 walls, 4-8 wall decor, 9 diagonal wall, 10/11
  centrepieces, 12-21 roofs, 22 ground decor. Rotation 0-3.
- Doors are `loc_del` (old tile) + `loc_add_change` (open id, neighbouring tile, rotation turned) in one
  tick. Our door procs do this. Copy the recorded tile and rotation, never derive them.
- Temporary locs: `loc_add(coord, loc, rot, shape, duration)` or `loc_del(duration)` revert
  after `duration` ticks (≤0 = permanent). Measure the duration from the recording (the tick the
  original comes back).
- **Room entry locs:** diff every `loc_add_change` at E+0..3 of a room against ours (ToA was missing statues, traps and blockers).
- CoX room locs carry **fixed** rotations, not room-turned ones.
- `loc_anim` plays on whatever loc is in the slot. Send it after the `loc_add`.
- Our `loc_add` makes the new loc the active loc, so a following `loc_coord` names it.
- `loc_merge` (player merged into a loc for start..end cycles): `p_locmerge`.

## 4. Projectiles

- Copy **every** field, per shooter: `starttime`, `endtime`, `angle`, `progress`, `startheight`,
  `endheight`, and the `[source]` tile.
- Script: `projanim_pl/npc/map(src, target, spot, startheight, endheight, starttime, endtime, angle, progress)`.
  **Heights depend on the recorded packet's version.** Our server sends the old packet: one byte
  per height, which the client multiplies by 4 (`projanim_*` writes its argument as that byte,
  torirs_server_encode.c). `map_projanim_v1` (recordings up to rev ~233) printed that same byte:
  **use it as printed**. `map_projanim_v2` / `projanim_specific_v3` (rev 234+) carry the raw height
  in 2 bytes: **divide by 4**. Read the packet name on the line before converting. (2026-10-20: the
  Hespori's rev-226 v1 heights 85 -> 39 were divided by 4 by mistake and flew 4x too low.)
  `npc_projanim_*` launches from the active npc.
- `endtime` usually grows with distance. Fit `endtime = a + b*tiles`, with tiles = Chebyshev
  from the `[source]` tile to the `[target]` tile, across many shots
  (`tools/rsprox_tells.py --kind proj` prints the fit).
- **Source tile:** a size-N npc fires from its centre (sw + N//2) unless the recording says otherwise. Maiden's flights are from her centre tile.
- **Shared projectile ids:** attribute each shot by the shooter's attack seq on that tick, using ticks where only one type attacked.
- **Impacts:** the target's spotanim `delay` and the impact `sound_area` `delay` equal the projectile's `endtime` (all in cycles). The hit lands on tick `(endtime + 15) // 30` after the throw.
- The recorder's own projectiles carry the recorder's kit: a dragon arrow is not npc content.

## 5. Area sounds

- `sound_area(synth, delay, coord, range)`, or `sound_area_size(..., size)` when the recording has `size=`.
- **Only players within `range` receive one**, so a quiet recording may just mean the recorder was far away. Grep other sessions before concluding there is no sound.
- Pair each sound with its event: `tools/cox/rsprox_sound_pairs.py <txt>` (same tick, same tile).
- Defend sounds go only to the dealer. Every red splat on a player has a `human_hit` synth.

## 6. Synths

- `synth_sound` is for the recorder alone, at full volume: own equips, doors, gates, UI, a hit taken.
- `sound_synth(synth, loops, delay)`; loops and delay are as printed (cycles).
- Do not turn a recorded synth into an area sound, or the reverse. Which packet Jagex used is the decision.

## 7. Spotanims and anims

- Npc: `npc_anim(seq, delay)` and `spotanim_npc(spot, height, delay)`; `_slot` variants for a non-zero `slot=`; `spotanim_npc_slot_loop` when the line ends `loop=true` (rev 241: the client replays it until the slot is sent again; a clear sent with `loop=true` is the same command with `null`).
- Player: `anim(seq, delay)` and `spotanim_pl(...)`.
- Tile: `spotanim_map(spot, coord, height, delay)`.
- Heights are raw (92 chest, 124 head) and delays are in cycles.
- `id=-1` stops (`anim(null, 0)`).
- **Check each seq id's name in our cache** (rev 242; an old recording's chathead seq can be an axe special in it).
- An npc type with no anim block inherits `human_*`. Give it its own death/defend anims from the recording's npc record.
- `npc_setdeathanimnow` puts the death seq on the killing tick.
- Rev 234+ player cast seqs are the walkmerge forms.

## 8. Interface packets

- Open/close: `if_opensub(com, iface, modal|overlay)` / `if_closesub(com)`. Frame-slot names
  (`toplevel_osrs_stretch:mainmodal`) depend on the client mode. The **subcomponent slot** is
  what to copy.
- Each `if_sethide`, `if_settext` (keep the `<br>`/`<col>` exactly), `if_setevents` (slot range and event set), `if_setanim`, `if_setobject` and `if_setposition` line maps to the command of the same name.
- **Highlights and tutorial UI are clientscripts.** Copy the clientscript and its argument list as printed:
  - `ui_highlight_update` 8478 `(3, 1, com, -1, dbrow style, 0)` / `ui_highlight_clear` 8484
  - `inv_highlight_item_on` 8461 `(obj, style, n)` / `inv_highlight_clear_all` 8465
  - `mesoverlay` 1974 (the instruction box)
  - `toplevel_sidebutton_switch` 915 (select a tab)
  - `tutorial_overlay_hint` 2584
  - `fade_overlay` 948 (screen fades: `0,255,0,0,50` out, `0,0,0,255,50` in)
- Tab flash = varbit `flashside` (3756).
- Hint arrows: `hint_npc` / `hint_pl` (the active entity), `hint_coord(position, coord, height)`, `hint_stop`.
- Jagex often sends the same setup **twice in one tick**. Copy it once.
- The `busy` varbit (12393) marks a held player.
- The hp hud's `if_setcolour` spam is not content.

## 8b. Opening a screen: the whole tick, not just the mount (REQUIRED for every interface)

The bank was 331 px tall for five months (2026-07-29 to 2026-12-31) with 656 recorded sessions on
this machine showing it tall. Every one sends `toplevel_mainmodal_background(-1, -2)` just before
the mount. Ours sent nothing; the bank "worked", so every audit looked at booths and bankers and
nobody read the opening. 20 more screens had the same hole.

For every interface the content opens:

1. **Read what its openings send:** `python3 tools/rsprox/rsprox_openings.py show <interface>`. It
   counts, over every recorded opening, each clientscript, synth, inventory and `if_set*` of that
   tick. What is in all of them belongs to the screen; copy every row.
2. **Its shape comes first.** `(colour, trans)` of `toplevel_mainmodal_background` (917) or
   `toplevel_mainmodal_open` (2524), whichever the recording has, on the line before the mount:
   ```
   runclientscript*(^clientscript_toplevel_mainmodal_open)(-1, -3);
   if_openmain(sailing_boat_selection);
   ```
   `trans` -1 is the 512x334 slot, -2 as tall as the game view, -3 the whole view; 0 or more is a
   backdrop of that colour. The client keeps the last one, so a mount without one would take the
   previous screen's: the server sends `(-1, -1)` for a script that names none. Nearly every
   screen has ONE shape in all its openings.
3. **Arm what it arms:** every `if_setevents` with its range and ops. A button nobody armed looks
   right and does nothing.
4. **Run `make -C src check-screen-openings`.** It must pass. It fails on a screen whose shape is not
   the recorded one, and on any packet at least 80% of the openings send that nothing of ours
   names. Fix the gap. Only what you really leave gets a row in
   `tools/rsprox/screen_openings_known.tsv` (`open` = we lack it), and you say so in your reply.
   The rows there now are open work: when you touch one of those screens, close its rows.
5. **After new recordings are transcribed:** `rsprox_openings.py gather` (15 s), then the check again.

The check reads source text: it finds what is never named, not a wrong value or a wrong tick.
Diff one real opening with `wirelog_tells.py` too, and look at a picture of the screen in a
window taller and wider than 765x503, where a wrong shape shows.

## 9. Npc info (analyse in detail; REQUIRED, see the loop's step 3)

Sessions have skipped the npc_info packet and shipped npcs with default stats, no hunting, a
defend seq the recording never plays and the wrong death timing (the Gauntlet, 2026-10-21). For
each npc type, build the **per-life record** (spawn to despawn) with
`tools/rsprox/rsprox_npcinfo.py --match <regex>` (`tools/rsprox_nylocas.py`'s parser also handles
index reuse):

- **Spawn:** the `[add]` tick, `spawnangle` (our `npc_facedir`), `creationcycle`, and the first seq/spotanim (spawn anim on the add tick).
- **Movement kind per tick:**
  - `walk` / `run` / `crawl` carry steps.
  - `teleport` is a jump-clear shift that **the client walks** (glide; Bloat, Vasa, jugs).
  - `telejump` snaps.
  - Ours: `npc_walk` / modes give steps, `npc_tele` ≤2 tiles glides, and further moves are a `telejump` (removed and re-added under the same client index in one packet, as Jagex sends it). A boss that vanishes and reappears also fades: `npc_transparency` (Ocellus: `30, 45, 0, 255` out, `0, 20, 255, 0` in, `-1, -1, 0, 255` to stay unseen through a jump).
  - Count tiles per tick to get the speed.
  - Our npcs are stopped by players. A scripted walk Jagex sends onto the player's tile (Sir
    Prysin to Silverlight's case and back, index 4375 [1126], [1152]) needs
    `npc_setpassthru(true)` on that npc for the walk, and `false` after; the type keeps its own
    `moverestrict`.
  - A click is answered BEFORE the npc phase: an `npc_queue(.., 1)` from a dialogue's continue
    steps on that same tick; use 2 for a step on click+1 (Prysin's walks).
- **Facing (in npc info: diff it tick by tick, section "The wire audit" 3):**
  - Record **every** `[facing]` line the npc gets: when it turns to a tile, when it faces a raider,
    when it resets, and what it does across an attack (Ocellus: `type=reset` as each volley starts,
    `coord=` the arena's middle 6 and 10 ticks later, `angle=` turns between his phase-1 corners).
    A fight whose facing is never compared is not audited, however well its seqs line up.
  - **Entity** (`face_pathingentity` / `[facing] player=..., fallbackangle=`) is the npc's target; it comes from modes (`npc_setmode(opplayer2)`, `playerfaceclose`) and clears on `entity=null` / `type=reset`.
  - **Square** (`face_coord` / `[facing] coord=`) is `npc_facesquare`.
  - `instant=true` on a coord face is `npc_facesquareinstant`; on an angle, `npc_faceangle(a, true)`; on a player, `npc_faceplayerinstant` (sent even when the latch already names them: Moia's blinks).
  - An entity face with no mode is dropped on the npc's next idle phase, so a script face re-set every tick goes out every tick and a one-off face sends a reset a tick later. Hold it with `npc_setmode(playerface)` beside the face, and `npc_setmode(none)` before a `npc_facereset` (Moia, 2026-10-21: 122 of 124 ticks re-sent).
  - **Npc entity** (`[facing] npc=`) with no fight is `npc_facenpc(uid)`, held until a mode or a reset.
  - A mode set from a player-phase script (a room tick, a loc op) latches a tick late: when the
    recording faces on the very tick, add `npc_faceplayer` beside `npc_setmode(playerface)`.
  - Many npcs `[facing] type=reset` with their first step after an angle face (Armacus, the
    Guardians): `npc_facereset` on that tick.
  - **Angle** is `npc_facedir`.
  - **An `[add]` restates the npc's facing, and the engine does it (not content; `face_add_latch`).** Two per-npc latches, rev 238+: an entity held is sent; else a coord standing is sent; else `type=reset` once a reset has cleared a coord; else nothing. A reset clears the entity and turns a standing coord into the reset latch; a reset with no coord behind it (player, reset) leaves the add empty; an angle clears the coord/reset latch. Fit on 5 sessions (index 4448, 4451, 4452, 4486, 4487): 3441/3441 after one refinement. Held out on 175 other sessions (rev 238, 239, 241, 242): 34717/35074 (none 30809/31032, reset 1591/1651, coord 1150/1165, player 978/1026, npc 189/197, angle 0/3); the misses are mostly npcs whose facing changed while out of view (gap <= 30 ticks: 13869/13970). Not a type property: 71 npc types add both with and without reset (cook 19/16). Klenter's 22 adds are all `type=reset`.
  - Note **when** it re-faces (every attack? only on target change?).
  - Several bosses swing with the facing **held** into the swing (Tekton).
  - `playerface` drops past the npc's `maxrange` from spawn (default 7).
- **A multinpc's stance is its SHELL's, with no packet at all.** The client takes size, turn
  speed and the stance set off the type the wire named (`id=` in the transcript), never off
  the rung (`multinpc=`): deob `Statics.method4320` reads `class86.field1237`, the
  untransformed type, and `transform()` is used only for the model, name and ops. A shell
  stating no readyanim FREEZES the npc (the Recipe for Disaster council's
  `hundred_*_frozen`). Run `tools/rsprox/multinpc_stance_audit.py` and check each DIFFERS
  row on the client (loop step 3). A multiloc is the same: its anim is the placed loc's
  (`Statics.method8559` reads `field4946` off the untransformed id).
- **Stances (`[bas]`) and models (`[body_customisation]`) -- read them on EVERY add and form:**
  - `[bas] ready=.., walk=.., turnleft=.., turnright=..` replaces the type's stance set (an
    empty `[bas]` is the reset to the type's): `npc_basready`, `npc_baswalk`, `npc_basturn`,
    `npc_basreset`. A vfx npc's TYPE often idles on an animated template (the Ezekiel fence:
    `vfx_ezekiel_fence_template`, 13 frames) that Jagex always overrides on the add; without
    the `[bas]` it animates for ever.
  - `[body_customisation] [model] id=N` draws model N in place of the type's:
    `npc_bodymodel(N)`; `id=-1` in the list is HIDDEN (`npc_bodyhide`), and a later bare
    `[body_customisation]` with no model line is the reset (`npc_bodymodel(-1)`). The
    transcript prints the V3 block and a second one (V2/V4) both as `[body_customisation]`;
    ours sends V3. Per-life values matter: the same npc type can take a different model and
    stance per copy (Ezekiel's V: 62639 / 62641 / 62642).
  - Which variant (drop seq, idle, model) a copy gets is often fixed by WHERE it is: tabulate
    variant x tile across every session before assuming loop order or random (the fence's
    seven drops are fixed per arena cell, 4300 and 4301 agree on every shared cell).
- **Transforms:**
  - `transformation` + `level_change` on every form change (`npc_changetype`), and Jagex re-sends `enabled_ops 0b11111`.
  - On death start, `enabled_ops 0b00000` (`npc_setops`).
- **Hits/headbars:** the hitsplat type is the dealer's view (16 damage_me, 17 damage_other, 12/13 block). `headbar` fill is out of the bar's width. Read the healthbar id (bosses use wider ones) and our `npc_setheadbarreserve`.
- **Ext-info timing:** the seq and spotanim `delay=` on the same tick as a projectile are the impact.
- **Npc vars survive slot reuse:** reset them on spawn.
- `npc_approach` both steps in-script and queues (2 tiles a tick).
- A tell that repeats every 2 ticks in a seasonal session may be the recorder's attack rate (see the `rsprox` skill).

## 10. Dialogues

Every page (index 4286 [464..474]) is:

```
message_game type=dialogue "Name|text"            (the chat-history echo)
runclientscript toplevel_chatbox_resetbackground 2379
if_opensub chatbox:chatmodal (162:568) <- chat_left 231 (npc) | chat_right 217 (player) | messagebox 229 | objectbox 193 | chatmenu 219
if_setnpchead / if_setplayerhead, if_setanim chat<mood><rows> (e.g. chathap3 = happy, 3 lines)
if_settext name, text (server-wrapped with <br>), runclientscript if_settextalign 600 (1,1,lineheight 16/20/..)
if_setevents continue -1..-1 [PAUSEBUTTON], if_settext continue "Click here to continue"
```

- **Options:**
  - Opening the menu sends `if_opensub chatmenu` + `chatbox_multi_init 58 ("Select an option", "a|b|c")` + `if_setevents options 1..n`.
  - The answer is `resume_pausebutton chatmenu:options sub=k`.
  - The **chosen line is then said by the player** as a `chat_right` page (often reworded: "Can you teach me" became "Could you teach me").
- **Close:** `if_closesub chatbox:chatmodal` on the last continue.
- **The `busy` varbit:** goes 1 while the dialogue runs and back to 0 after.
- **Mesbox:** `message_game type=mesbox` + messagebox 229.
- **Ours:** `~chatnpc` / `~chatplayer` / `~mesbox` / `~objbox` / `~p_choice2..5` (`scripts/interface_chat/osrs243/chat.rs2`) already send this layout.
  - Content supplies the text and the **mood**.
  - Copy every page's text verbatim (strip the `<br>`, which our layout re-inserts) and its mood from the anim name.
  - `tools/rsprox/rsprox_pages.py` lists every page.
  - Where the recording has no line, write none.
  - **"Verbatim" never includes the recorder's name.** Every page that names the player ("Welcome back, Blurite Rock.", "Blurite Rock's doing", an `npc_say` overhead) is written `<displayname>` (`<displayname>'s`). OSRS writes the space in a display name as a non-breaking space (U+00A0), so a copied name is invisible to a plain grep for it; `lint_quest.py` flags any NBSP in the quest's own `.rs2` (While Guthix Sleeps, 2026-10-24: 28 lines greeted every player as the recorder).
- **Facing:**
  - The player gets `[facing] coord=` the npc's tile on each page.
  - The npc turns to the player (`[facing] player=`) when it is not walking. A wandering npc may keep walking for a page or two (Lara, 4286 [466..471]).
  - Ours freezes the npc for the whole dialogue (`playerfaceclose`). Check that against the recording for wanderers.
  - **When the face ends** (measured 2026-12-01 over every cached session's Talk-to turns):
    the npc's `[facing] player=` goes out the tick after the first page, stays through the
    talk and after it closes, and resets on the first tick the player STARTS more than a
    tile away (1,832 of 1,920 resets on that exact tick) -- `playerfaceclose`'s leash.
  - **Across a counter the face holds.** Bankers and Grand Exchange clerks used from two
    tiles turn and never reset while the player stands there (4634 [2947]; 8 of 9 such
    talks). Ours: `~npc_face_across_counter` (`playerface`, which the chat pages keep)
    at the top of the counter npc's talk. Other npcs talked to from two tiles drop it at
    once, so this is per content, not a distance rule.
  - **Ops that turn the npc without a page:** GE clerk Exchange (390/426, the tick after the
    offers open), slayer master Rewards (10/10), a FAILED pickpocket (467/476; a success
    never turns it), Shear (25/26), Tease (the animal attacks). Bank (op3) never turns a
    banker (17/1278), and neither do Trade-without-a-page, Harvest, Poke, Charge or Collect.

## 11. Player facing and player info

- **Face after an op:** the face to the loc/npc at the op tick.
  - It is a square face (`facesquare`, engine-automatic for loc ops).
  - Sizes >1 show `sizex/sizez` in 238+.
  - It is reset by a teleport (`[facing] type=reset`).
- **Entity facing** while talking or fighting comes from the interaction, not from script.
- **Anims** (`[sequence]`): note the `delay=` and the stop (`id=-1`).
- **Graphics** (`[spotanim]`): note the `slot=`.
- **Other player-info lines:** `tinting` is `p_tint`; `say` is `say`.
- **BAS and worn equipment** are filtered out of default transcripts. Use `rsprox_index.py get <id> --bas` for stances.
  Any content that changes the player's stance needs one: a wielded quest item
  (the killer's knife, §1b), a transform, a carried object, a greegree. A default
  transcript that shows no `[bas]` has not been checked.
- **Other players** are filtered out too. Use `--all-players`, and never conclude a graphic is private from a default transcript.

## 12. Player movement, teleports, forced walks

| recorded | meaning | ours |
|---|---|---|
| `[walk]`/`[run]` steps | the route, at the move-speed state | click routes, `p_walk(coord)` (server walk: Jagex walks the player to a stand tile before canoe shaping, for example) |
| `[teleport]` far or across planes | snap | `p_telejump(coord)` / `p_teleport(coord)` |
| `[teleport]` with ≤2 tiles on one plane, or a walk-looking 1-2 tile shift during an action | **glide** | `p_teleport` (≤2 tiles same plane glides on our wire) |
| `[exactmove] to1, delay1, to2, delay2, angle` | forced slide (agility, knockback, push) | `p_exactmove(start, end, startcyc, endcyc, dir)`, then move the real tile with `p_teleport`. Copy all five numbers. |
| `[crawl]` | speed-0 movement (tightropes, balancing) | the obstacle's walk with crawl speed |
| a `walk` while the route says `run` | server-forced walk pace | `p_walk` with run suppressed |

- Line up **every step tick** with ours: a teleport one tick late is the common bug. Canoes found client input handled a tick late engine-wide (fixed 2026-10-19).
- A teleport usually comes with `if_opensub fade_overlay` and fade clientscripts, `minimap_toggle`, `cam_*`, and music. Those are part of the same content.

## 12b. Cutscenes and cameras

Recorded twice end to end: the canoe ride (index 4286, `scripts/canoes/osrs243/canoe_cutscene.rs2`) and
the seven scenes of Misthalin Mystery (index 4336, `scripts/quests/quest_misthalinmystery/osrs243/
mist_cutscenes.rs2`); A Night at the Theatre's memories (`natt_memory.rs2`) are the same frame.

**Find them.** `varbit cutscene_status (542)` 0->1 and back, `minimap_toggle 2/0`,
`hide{npc,loc,obj}ops`, `cam_*` lines and the fade clientscript `fade_overlay (948)`:
`grep -n "cam_\|cutscene_status\|minimap_toggle\|fade_overlay (948" <txt>`.

**Is it a copy?** Read the lock tick in the `--raw` transcript: a player `teleport` to a tile far
outside the map (x/z > 6400, e.g. 1615,4828 -> 11855,8155), the static npcs `[del]`eted, the cast
`[add]`ed with high indices. The default transcript translates that back to the template, so it
looks like a one-tile move. Jagex makes a NEW copy for every scene (and for every re-entry of a
room); ours goes into `%varp_torirs_map_instance_handle`, tiles as offsets from the square's SW tile
(`~mist_at(dx, dz)`), the old copy freed after the move.

**Build the copy Jagex builds: the same zones, the same LEVELS.** REQUIRED for every scene and
every instanced room. Read it with `tools/rsprox/rsprox_builds.py <index> --from T --to E`
(the `rebuild_region` `build_area`, which the default transcript hides; the tool reads
`rsprox_index.py get <id> --wire`). Per build it prints each (source level -> copy level)
group of zones and the `~map_instance_copy_area` line that builds it with every zone at its
place in the square, so your `~X_at(dx, dz)` offsets do not change. Write the copy from those
lines: `map_instance_alloc(^map_instance_square_zones, ^map_instance_square_zones)`, one
`~map_instance_copy_area` (or `map_instance_setchunk` per zone, for a level move or a turn)
per row, `map_instance_build`. **`~map_instance_from_square` and `~cutscene_copy_enter` copy all
four levels of the whole square**; use them only when the build really is `L0..L3` of the whole
square. Its "levels over the copy" line counts the locs and floor tiles on the levels Jagex left
out, inside the zones it copied: anything there is a floor, roof or furniture your whole-square
copy draws and Jagex's does not. The client does not hide it: a scripted camera more than 800
above the ground draws all four levels (deob `Statics.method7854`), so "the roofs are removed in
the real game" is a build-area difference (or the varbit below); the client has no cutscene
roof rule to fix. Black Knights' Fortress
(index 4368 [723], nine zones, level 0 only) showed the fortress's upper floor and roof over the
witch's room until 2026-12-01. Jagex also copies a level onto a different one (Soulsbane [938]:
50_53 level 0 into copy level 2; the Myreque inn: level 1 into level 0); copy those as recorded.
The test's `t.cutscene.await` row passes either way, so check the build by reading the copy,
not by a green test. Hidden roofs can also come from the server:
`option_hide_rooftops_override` (varbit 17775) = 2 hides them (cache script 3647); copy that
varbit when the recording sends it, never add it when it does not.

**The frame** (identical in all 7 + 1 recorded; copy it whole, per scene only the tiles change):

| tick | packets | ours |
|---|---|---|
| T | fade out: `if_settext fade_overlay:message ""`, `if_opensub overlay_atmosphere fade_overlay`, `948(0,255,0,0,50)`, hp bar hidden + `cc_deleteall` | `~mist_fade_out` / `~canoe_fade(255,0)` |
| T+2 | the lock: `fov_clamp` 1, `cutscene_status` 1, ops hidden, `minimap_state` 2, `gravestone_tli_hide` 1, `option_areasounds_override` (25 here, 100 canoes), `areasounds_override` 1, `draw_distance_max_override` 1; the teleport; the cast; `cam_shake` x5 zeros; xp drops and sides 0-6, 11, 12 closed; `settings_set_draw_distance` (6021); `highlighting_off` (5485); `minimap_toggle 2` | `~mist_cutscene_lock` + copy + cast + `~mist_cutscene_hud_lock` |
| T+3 | `cam_moveto`/`cam_lookat` at rate 232/232 (a jump), fade in `948(0,0,0,255,50)` | |
| ... | the scene; the fade overlay stays mounted throughout | |
| E | fade out; the last page's chat closed | `~mist_fade_out_close` |
| E+2 | the unlock (ops, varbits back), the teleport out, cast gone, xp drops, draw distance, `cam_unlock false`, `cam_reset`, sides re-opened, `highlighting_on`, `cam_reset` again, fade in, `minimap_toggle 0` | `~mist_cutscene_end` |
| E+4 | `if_closesub overlay_atmosphere` | |

How the scene starts varies and must be read per scene: an op (fade at O or O+1), an area
trigger (fade on the trigger tick, the lock two ticks on: `queue(scene, 1, 0)`), or the last
tick of a fight (the lock without a move, a new copy two ticks later).

**Draft the body with the tool, then read it against the transcript:**
`python3 tools/rsprox/rsprox_cutscene.py <txt> <from> <to> --origin <template SW x,z> --name <prefix>`
prints the scene as RuneScript in recorded order: the cast's adds (base type, spawn angle), every
walk run (one `npc_walk` per straight run, on its first step tick), faces, seqs (with delay),
spotanims (slot), transforms, says, telejumps, exactmoves, `loc_add`/`loc_del`/`loc_anim`, map
anims, projectiles (with source/target), sounds, ground items, varbits, camera lines with every
number, fades, and every page as the chat proc with its speaker, chathead and mood, then the
click tick it waited for. It reads both transcript formats (`id=NAME (N)` with `multinpc=` and
the older `NAME (id=N)`).
- A page blocks until its click and the script resumes ON the click tick: everything the draft
  lists after a page with no `p_delay` happens on that click. `p_delay(n)` resumes at now+1+n.
- Moods come from the page's `if_setanim` (`chatsad3` = `^chat_sad`; the proc picks the rows).
- Copy the camera exactly: eye and look tiles (copy offsets), heights, `rate`/`rate2` (232/232
  jumps, 5..20 pans; see PACKETS.md). Re-aims mid-scene are separate `cam_moveto`/`cam_lookat`
  lines on their own ticks: keep each on its tick.
- The cast never wanders: `npc_add(.., duration)` + `npc_setmode(none)`; act through the uid
  (`npc_finduid`). A cast member that must stay after the scene (the fight's mirror) is added the
  same way with a long duration.
- Copy-only props the scene needs (a wardrobe opening, a door the cast walks through, an item on
  the floor) are temp `loc_add`/`obj_add` in the copy; the island's own state comes with the copy.
- A scene that writes the quest stage writes it on the recorded tick, inside the scene.
- No line, mesbox or message the recording lacks: a wiki transcript's "The killer stabs Mandy."
  boxes were not sent; the scene showed it.

**Test it** with `t.cutscene.mark()` / `t.cutscene.await(name, {since=, expect={{op="moveto",
height=..}, {op="lookat", height=..}, {op="reset"}}})`. In a copy the camera tiles are the
copy's, so match op and height, not a template `coord`. An area-triggered scene is reached by
walking, and the walk is cut short by the teleport: call `t.player.walk_to` without `t.exec`,
then await the first page.

**The cast moves. REQUIRED per scene, and the check that is easiest to skip.** A scene can match
on camera, pages, sounds, interfaces and the player's packets while every npc in it stands
still: adds land on their ticks, so nothing looks missing unless the moves are diffed.
1. Recording: `python3 tools/rsprox/npc_timeline.py <txt> --match '<cast regex>' --from T --to E`
   per cast type (moves, facings, seqs, says), plus the player's `[walk]`/`[run]`/`[teleport]`
   lines and their `[move_speed]`/`[temp_move_speed]` (`grep -E "player=|speed"` over the window),
   AND every stance span in the window (`player_bas_spans.py <--bas txt> --from T --to E`,
   porting step 1c). A scene that sneaks, crawls, sits, wades or rides changes the stance;
   the default transcript never shows it.
   List every walk run (first-step tick, tiles, end tile), every `[facing]` (coord, entity,
   reset) and every add's `spawnangle`.
2. Ours: play the scene by itself under scriptrun (a `[debugproc,<name>]` that sets the stage and
   calls the scene proc, e.g. `::forgetlastscene`; a test of `t.ticklog.start()`, the cheat,
   `t.ticks(n)`), then `python3 tools/rsprox/ticklog_npc_timeline.py <ticklog.tsv> --ids <cast ids>`
   and the `player_tile` rows of the tick log.
3. Align on the scene's first add and walk the recording's rows: every step on its tick and tile,
   every facing and spawn angle (`npc_facedir` for the angle an add carries, `npc_facesquare`
   only where the recording has a `[facing]` line). The player walks a recorded walk even with
   run on (`p_runblock(n, "")`), and the first step's direction matters (a diagonal first: walk
   to that tile, then on). An npc with no recorded move stands; one with a recorded move walks
   with `npc_walk` issued the tick before its first step. The player's stance goes on and off on
   its recorded ticks (`~bas_set` with `null` for every `-1` slot, `~update_bas` to restore).
Forgettable Tale's last scene (2026-11-23, docs/rsprox-analysis/quests/forgettable_tale.md "The
last scene's cast moves") shipped with none of this, behind a wire audit that "diffed to nothing".

**Audit it** with the tick log against `rsprox_tells.py --from T --to E+4 --timeline` like any
section, plus the cast diff above, plus the camera lines (the tick log has no camera rows: diff
`TORIRSSERVER_TRACE_OUT=1` output for `CAM_*`) and the lock/unlock varbits. The unlock's
`cam_unlock false` is `cam_unlock(false)` (in `~mist_cutscene_hud_unlock` and
`~canoe_cutscene_hud_unlock`).

**A dialogue scene is paced by its reader.** The recorder and the driver click "continue" at
different times, so absolute ticks drift by 2-6 and every event reads as a SHIFT. Place each
event by (continue clicks since the cast spawned, ticks since the last click) instead: the
transcript's `[resume_pausebutton]` lines, the tick log's `input` rows for RESUME_PAUSEBUTTON
(packet 81 at rev 241). Misthalin Mystery's six scenes went from 3 of 13 "matched" to 103 of
104 that way (docs/rsprox-analysis/quests/misthalin_mystery.md, "Wire audit"). A recorded
event with no answer may be the recorder's own (a stamina running out, a drink, a drop):
read its tick in the transcript before building it.

## 13. Damage: splats on the player, and the damage pattern behind them

A green fight with the right animations can still hit twice as hard, never miss, or let a
prayer through ten times too much. ToA (2026-10-21) had all three: Akkha's max 40 (the
recordings say 22), no accuracy roll on any attack, 15% through his prayer (9%), Quiet Prayers
as 50% through (10%), and 74 of its npcs fighting at level 1. Do this for every fight.

**Where the splats are.** A hit on a player rides in that player's player-info block: `[hit]
id=.., value=..` under `[player_info]` -> `[walk|run|idle] player=(index=N, ...)`. The type is
the VIEWER's: on the recorder 16 `hitsplat_damage_me`, 12 `hitsplat_block_me` (a zero: a miss, a
0 roll, or a fully prayed hit), 43 `_damage_max_me`, 65 `_poison_me`, 18 `_shield_me`; 17/13 are
another player's. Ours sends the generic `hitsplat_damage` (28) / `hitsplat_block` and the
server picks the viewer's variant (`torirs_server_combat.c`).

**The tool.** `tools/rsprox/rsprox_player_hits.py <txt>...` prints every splat on the recorder
(`--player NAME` on an `--all-players` transcript) with its cause and the protection prayer up;
`--summary` groups by cause x prayer (n, zeros, max, mean); `--ours <ticklog.tsv>` gives the
same view of our tick log. Attribution, in order:
- `proj`: a projectile aimed at the player, landing on throw + `(endtime + 15) // 30` (Akkha:
  30 -> +1, 48/54/60 -> +2; 14, 6, 7 of them), the splat's tick or one either side. This
  window ATTRIBUTES a splat. The hit tick to implement is measured per attack (§13c.2), and
  Olm's is `max(1, (endtime - 1) // 30)`;
- `swing`: an npc attack sequence (an `attack` name) on the splat's tick or the one before, by
  an npc whose last face was the player;
- `tile`: a map spotanim on the player's tile; else `none` (poison, recoil, typeless, unseen).

Prayers: varbit 4101 `prayer_allactive`, which every revision sends: bit 12 Protect from Magic
(4096), 13 Missiles (8192), 14 Melee; checked against the named varbits 4116/4117 (rev 241).
Our tick log: `raider.prayers` (varp 83, same bits); a projectile row's `target` is the wire's
(-(pid + 1) a player, slot + 1 an npc, 0 a tile).

**The damage pattern: compute these, per attack, from every session (§ `rsprox` skill).**
1. **Group** by cause x (prayed against its style | not) x raid/level band x the modifiers that
   change damage (Quiet Prayers, a weapon special). Zebak fires mage and ranged with one
   sequence: attribute by projectile, never by sequence.
2. **Normalise** each value by the content's own scaling (ToA: x min(raid + path factor, 250%)),
   so sessions at different levels pool into one base-equivalent distribution.
3. **Accuracy test.** Unprayed, P(0) of a pure 0..max roll is 1 / (max + 1). Far above it means
   the attack rolls accuracy (ToA: Zebak's magic 16% of 116, the scarabs' shots 81% of 442,
   ours 0-4% before the fix). A dodge-based area hit (a slam, a fireball) is not a miss: leave
   those out.
4. **Max test.** The largest unprayed value bounds the base max; it takes ~30 accurate hits.
   Check the npc's own formula too (melee: floor(0.5 + (str + 8) x (strbonus + 64) / 640)).
5. **Through prayer.** At a fixed level, histogram the prayed nonzero values. `floor(roll x t /
   100)` over 0..max gives values 1..k with the top one rare unless t is tuned; fit t on the
   top value's share (Akkha at the cap, max 55: 1/2/3/4 at 34/37/33/33 of 242 -> t = 9).
6. **Seasonal sessions** (Leagues, Grid Master) change the recorder's damage taken. A ratio
   inside one session (prayed max / unprayed max, Quiet Prayers / not) cancels it; absolute
   maxima need a normal-world session.
7. **Expected zeros from the recorder's own gear.** A `--bas` transcript carries the worn
   inventory (`update_inv_* id=worn (94)`); defence bonuses are the cache obj's params
   (`stabdefence`, `magicdefence`, `rangedefence`, ...), levels `update_stat_v2`, prayer boosts
   their varbits. Defence roll = (level x prayer + 8) x (bonus + 64) (magic: 0.7 magic + 0.3
   defence); the npc's roll from the cache's `stat1..6` and attack params, x the content's
   accuracy scaling; P(hit) = 1 - (D + 2) / (2(A + 1)) if A > D, else A / (2(D + 1)). Sum the
   predicted zeros per model and compare (index 4292 Akkha, prayed magic: 17 recorded, 15.8 for
   max 22 / t 9, 11.9 for 40 / 15; prayed ranged: 20, 20.5, 17.9).
8. **Check the npc's levels are ours.** The cache's npc record states `stat1..6` (attack,
   defence, strength, hitpoints, ranged, magic) and the server levels (`attack=`, `defence=`,
   ... `magic=`) in the same block. Many npcs once sat at the engine's seed
   (attack/defence/strength 1, ranged/magic 0) instead of the cache's levels (fixed for all
   3,784 on 2026-10-21); check the record you fight. Print the defence roll
   (`::toabossdef` is the pattern): Zebak's 2240 = (1 + 9) x (160 + 64) was a Defence of 1.

Write the table per attack in the analysis doc: recorded n, zero %, max, base-equivalent max,
prayed distribution, ours from the test's tick log, verdict. A zero rate or a max that matches
only one band is not a match.

## 13b. Every splat and every heal: the residual audit (REQUIRED per room)

§13 fits the attacks you know about. This finds the ones you don't. Ezekiel passed
§13 with his star's second beat and his melee under him missing; the Guardian's
enrage blast was 50% too high with no prayer; Dreadnoth's landing ate jellies and
healed by them; Xarth absorbed corpses and capped burns -- none of it in ours,
all of it in recordings already on the index (2026-10-22, `docs/rsprox-analysis/
guthixian_archive/hit_causes_audit.md`).

1. **Transcribe every session of the room with `--all-players --bas`**
   (`rsprox_index.py get <ids> --all-players --bas`): every raider's splats AND their
   overhead (`[status] overheadicon=` in the appearance block: 0 melee, 1 missiles,
   2 magic). An absent overhead is UNKNOWN, not "none": B0aty's 27 hits in 4314 were
   all prayed and no overhead was ever sent for him.
2. **Run** `python3 tools/rsprox/rsprox_hit_causes.py --npc '<the room's npcs>'
   <transcripts> --ours <the room's tick logs> --by-prayer`. Each splat gets ONE cause,
   judged on the raider's tile at the end of the tick before:
   `type:` (poison, burn, ...), `kit:` (the raider's own: a killerwatt shock's 10, ruby
   bolts), `proj:` (a projectile landing on them), `spot:` (a spotanim landing on them;
   a launch with no delay on their own swing is their weapon's), `sweep:` (a room npc
   jumping across them: Ezekiel's swords), `loc:` (a hazard loc the room laid: blood,
   fire), `tile:<id>@d` (a map anim on their tile sent d ticks before: d separates
   beats), `npc:<id>:<seq>@k:<under|adj|near|far>` (the nearest room-npc seq k ticks
   before, and where the raider stood against its footprint), else `none`. On the room's
   npcs: `heal:` splats, and `hit:<npc>:content` -- damage no raider dealt.
3. **Read every row**, recorded against ours, per prayer:
   - `none` and every REC-ONLY key with more than a couple of splats: a missing
     mechanic, or a stance our bots never take. `--show '<key>'` lists the ticks; read
     the transcript there. A cluster that repeats (same seq offset, same `where`) is a
     rule: count the hits AND the misses for it (Ezekiel under his 3x3: 7/8 hit).
   - a key on both sides with different values per prayer: a wrong roll or a prayer
     ignored (Bork's slams 14..48 under Protect from Melee, recorded 18..33).
   - OURS-ONLY: something Jagex never showed, or our bot standing where raiders don't.
   - heals on both sides: every recorded heal splat needs ours as a SPLAT (a silent
     `npc_statheal` is a mismatch: `npc_hitmark(hitsplat_heal, n)` beside it).
   - `hit:<npc>:content`: boss-side damage from the room (batteries, swords, a fall).
4. **Decide coverage with a test, not a guess.** A REC-ONLY cause our solo bot cannot
   produce (a raider under him, a party-only rule) gets a targeted test that stands
   there (`test/guthixian_archive/tfa_ezekiel_under.lua`, two raiders), failing on the
   old pack and passing on the new.
5. **Write the per-room table** (fixed / matched / kit / open) in the analysis doc.

Our tick log for this: `hit_npc` rows carry the trigger>script that dealt them
(`[ai_queue2,X]>[proc,npc_default_damage]` a raider's attack; `[queue,..]>[proc,..]`
the room's); `npc_hitmark` splats are rows too (`hitmark ..`); `npc_heal` labels are
trigger>script (a cheat is `[debugproc,..]`); `heal_player` rows are heal splats on
a raider. A cheat that sets health is not a heal; content a cheat starts still counts.

## 13c. Every number in the content: its value, its tick, its session (REQUIRED per fight)

The Great Olm (2026-12-18, `docs/rsprox-analysis/cox/olm.md` "Why the RSProx port missed
these") was ported, "fitted on RSProx", and given a parity pass on a normal-world kill, and
still shipped eight wrong numbers and rules that the same recordings disproved. Its tells
matched: the right seqs, sounds, locs and projectiles on the right ticks. A tells inventory
(`rsprox_tells.py`, `--ours`) compares WHAT was sent, never HOW MUCH or HOW LONG. Do all of
this before calling a fight done:

1. **Run `python3 tools/rsprox/constant_provenance.py <content>.constant`.** It reads each
   constant's comment, looks up every session it cites and prints `normal`, `SEASONAL`
   (cited only from Leagues or Grid Master) or `NO-REC` (no recording cited). A damage value,
   a max hit or a heal that is SEASONAL is wrong until a normal-world session confirms it: the
   Grid Master recorder takes about x0.86, so Olm's teleport fitted at 4.3 a tile (5 x 0.86),
   its bombs at 13 a ring (15) and its crystals low. A NO-REC number is the wiki's or
   Near-Reality's: label it *unverified* in its comment, or measure it. "RECORDED" in a comment
   is a claim, and this tool checks it.
2. **Measure the numbers, not just the events.** For every attack and effect, from every
   session, with counts:
   - **damage**: §13, per attack, normal-world sessions for absolute values;
   - **every delay from cause to effect**: a projectile's launch to its hit, a pulse to its
     splat, a cast to its pool, a seedling to its burst. Measure each per distance and do not
     derive it from the projectile's `endtime`. The SERVER picks the hit tick, and the
     projectile is cosmetic. Olm's autos land at `max(1, (end - 1) // 30)` (+1 at 1-2 tiles,
     +2 at 3-7, 4392), while Akkha's 48-cycle shot lands at +2. §13's `(endtime + 15) // 30`
     only attributes a splat; it is not a rule to implement;
   - **every duration**: a loc's add to its del (Olm's pools: 15 for a drip, 14 for a spray,
     not the wiki's 16), a stun to its release anim (the clench: 44, not 45), a prayer
     lockout to the first re-enable (lightning: 8, not 5), a drain's stats (deep burn drains
     Prayer too);
   - **every count and cooldown**: per cast (bombs: 1 a cast in phases 1-2, 2 from the
     penultimate) and between casts. For a rule that picks attacks, print the gaps between two
     casts of the same attack and of any two attacks, and read the minimum. Olm's "not one
     already used this phase" let a drip return after 3 head attacks, but no recording shows
     one sooner than 14.
3. **Test every trigger rule against every recorded instance, its counterexamples first.** A
   rule from the wiki's prose ("one heavy hit clenches it", "between the null and the
   special") is a hypothesis. List every recorded firing, with what the rule says should
   cause it, and every place the rule says it should fire and it did not. Olm's 4392 had
   three clenches with no single hit of 30 (17 + 24, 23 + 29, 16 + 18) and two on null steps.
   Both disproved the rule we shipped, and both sat in the transcript.
4. **A variant timing applies to every delayed effect.** When one effect shows two timings in
   one session (Olm's "scuffed" stretches: walls, bombs and bursts a tick late), check every
   other delayed effect in the same stretches. Do not fix only the one you were looking at;
   Olm's burst ignored it for two months.
5. **Never move a hit tick to fix a visual.** A splat that shows before its projectile is a
   client-delay matter (memory `projectile-hitsplat-client-delay`). Olm's crops review moved
   every auto a tick late and broke 59 of 62 recorded landings.
6. **One normal-world sample that disagrees decides it.** If a fitted constant disagrees with a
   normal-world sample, the constant is wrong until shown otherwise. Do not mark the ledger row
   "fixed (one sample)" for the presentation while the number it disproves stays. A
   discrepancy written in an analysis doc's prose is not a finding until it has a ledger row
   (memory `found-is-not-fixed-write-the-row`): Olm's 44-vs-45 clench sat in `olm.md` prose
   for two months.

## 14. Tile hazards, random placements and the player's own reactions

A rule that matches the recording's shapes can still be wrong in WHEN and WHICH TILE.
Ezekiel's dodges (2026-10-21) and Dreadnoth's blood (2026-10-22) both passed shape audits.
- **Which tile a hazard judges.** For every hazard that hits a raider by tile (a band, a
  pool, a landing, a swing's reach), split the raiders who MOVED on its tick: hit by the tile
  they left, or the one they reached? `docs/rsprox-analysis/guthixian_archive/tools/
  dn_phase.py` is the template (start/end tile x hit, per mechanic). Then check ours judges
  the same: a room tick runs from a raider's queue, BEFORE every raider moves; an npc timer
  before that; a roll (`p_dodgewindow`) lands at the click, before both. Recorded: walks are
  judged on the start tile, rolls after the roll (Ezekiel's swords, 20/20 vs 6/6).
- **Something new this tick** (blood laid, a pool spawned) usually hurts from the NEXT tick:
  check a raider standing still when it appears (Dreadnoth: 48/48 hit at +1) and one stepping
  off that tick (47/47 never). Anything that adds it before the room's check (an npc's death
  in the npc phase) must defer the add.
- **Repeat cadence:** the first hit's offset from stepping on, the gap, and the hit the tick
  after stepping off (dn_bloodrule.py). Simulate ours against every recorded raider-tick.
- **Random placements and counts** (blood tiles, spawn tiles, how many): fit, don't eyeball.
  Count per event against the state before it (existing hazards, walls), compare models by
  likelihood and EM over the number of tries (dn_boxmodels.py, dn_jellyblood_fit.py), and look
  for what NEVER happens (no tile twice, never the middle, never over an existing one, never
  off the floor: 9/9, 0/63, 0/1162).
- **A death cancels what is in flight, selectively:** list every pending landing/shot at each
  recorded death and what still arrived (Dreadnoth: the heavy shot never lands, the light shot's
  hit still does, a landing due on the death tick does).
- **The raider's own reaction to a hit:** the defend seq on every hit the content deals
  (`anim(%varp_torirs_com_defendanim)`), unless an attack takes the slot; measure it per room
  (dn_block.py: Dreadnoth 2167/2167, Ezekiel 202/203, but two other Archive rooms mostly
  not). A spectated recording shows every raider's seqs: use `--all-players`.

## 15. When the wire matches and it still looks wrong: the client

The owner's visual complaint is real. If our packets now match the recording block for block
(the inventory above, every value), the remaining cause is in what the client does with them.
Do not close a visual complaint on a wire diff alone (Ezekiel's facing: wire matched since
2026-10-21, the client still faced him away, found 2026-10-22).
- **Read the client's own state first**: the live driver's npc rows (`t.npc.tiles(sym)` third
  return) carry `yaw`, `dst_yaw`, `face_x/z`, `ready_anim`, `walk_anim`, `pose_anim`,
  `body_model` per tick. Log them through the section (a `t.note` per tick) and compare with
  what the wire told it (Ezekiel: face at the cage north, `yaw 0 dst 0` for 180 ticks).
- **Then the deob for the client rule** (`~/Documents/git_repos/Deobfuscator/
  src_osrs239_rl1_12_33/deob`, never Client-TS): Ezekiel's coord face is held by the deob
  (`class105.method3531` clears only the instant flag), ours consumed it on an exact move's
  last cycle.
- **Photographs when needed** (live client, private everything): build the client with
  `make -C src OPT=1 EMBED_SERVER=1 PLATFORM_OBJ_BASE=build_<x> PLATFORM_TARGET=torirs_<x>`,
  compile the content into a private pack, and run the test through a wrapper that imports
  `tools/quest_gate/run.py` with `ensure_scripts` / `ensure_server_pack` stubbed (they rebuild
  the SHARED pack from a tree others are editing) under `QUEST_BINARY=` and
  `TORIRSSERVER_SCRIPTS=`. `t.shot` re-aims away from "occluders" (a cage's blocking locs):
  set `t.drive._shot_plan = function() return nil, nil, "fixed" end` and
  `t.drive.camera(yaw, pitch, zoom)` (a SMALLER zoom is closer); crop with PIL. The npc seed is
  the run name: rerun under the same name to compare two packs on one fight.

## 16. Content first ported from LostCity (2004): treat every line as unverified

LostCity is RuneScape 2 as it was in 2004. OSRS is the 2007 game plus everything since, and
Jagex rewrote a lot of 2004 content in between ("Varrock's New Look", 29 May 2007, rewrote
Romeo & Juliet completely). A LostCity port compiles, runs and passes its quest gate, because the
gate checks the stage machine, not the words, the scenes or the sounds. Romeo & Juliet
(2026-10-24, `docs/rsprox-analysis/quests/romeo_and_juliet.md`) passed for two months like that:
- every page was the 2004 text, and none of the recording's 189 pages matched it;
- both cutscenes were "narrated as dialogue";
- the quest's per-player berry bush was coded "always empty", from the wiki;
- Juliet never left her balcony, and the Apothecary, who walks his shop in 39 sessions, stood still;
- Romeo never approached anyone, the congregation never snored, and no page had a heart;
- the Apothecary's menus had the wrong shape;
- two npcs were "condensed to one representative line per state".

1. **Recognise it.** The file header says "Ported from LostCity", "Era: `<p,expr>` → chat*_anim",
   or names a `LostCity_*` path; or the quest's wiki page lists a rewrite after 2004. Then every
   page, mood, branch, stage write and mechanic in it is UNVERIFIED. "It matches LostCity" says
   nothing about OSRS.
2. **Inventory the cache before anything else.**
   `python3 tools/rsprox/content_asset_inventory.py --names '<quest|npc|place names>'` lists every
   cache symbol named after the content and whether our files use it. Read each UNUSED row as a
   missing piece until shown otherwise: a jingle named after the quest, a seq or spotanim
   carrying an npc's name, quest-named locs, an npc type nothing spawns, a varbit. Read each
   carrier whose switch is NEVER WRITTEN as a form the player can never see change (the tailored
   bush, Juliet's balcony). Pass the npcs' names and the area's prefix too (`fai_varrock_*`):
   Jagex names assets after the npc, the place or the update. This step is not only for LostCity
   ports. Every port runs it (step 1b of "Porting a quest"): a 2009scape/wiki port of Desert
   Treasure I skipped it and shipped without the Stranger.
3. **Find recordings by content, not by completion.**
   - Search the quest varp, every npc in the cast (`search npc ... --any`), its items and locs.
   - Look for a queued upload in `latest 30`; the indexer may be down. Index 4361, the only
     Romeo & Juliet playthrough, sat `queued` and invisible to search, so "no completion recorded"
     was wrong.
   - Sessions that only pass by give the post-quest lines and the npcs' movement (Romeo in index
     1647; Juliet, Phillipa and Draul in 3196; Father Lawrence in 3203).
4. **Rebuild every talk page by page** (§10) from the recording, and from the OSRS wiki transcript
   where no recording reaches (label those moods unverified).
   - Never keep a 2004 line because no recording contradicts it: the OSRS transcript replaces it.
   - A line in neither source is deleted.
   - Take the page text, not the echo: the echo stops at 200 characters. The page's `<br>`
     keeps the space before it, so `<br>` -> " " gives back the source string, double spaces
     included.
5. **Close every disclosed shortcut.** `grep -n
   "approximation\|condensed\|narrates\|representative\|disclosed" <the content's files>`: each hit
   is a gap someone wrote down, not a decision.
6. **A wiki mechanics page can be wrong where a recording exists.** The "always empty"
   south-west bush gave a berry at 4361 [391]. Check the claim against the transcript before
   coding it.
7. **Ledger the scenes.** A quest with a scene needs a `docs/quests/CUTSCENES.tsv` row and
   `cutscene:` rows in its test (`t.cutscene.await`). `cutscene_sweep.py` grades a LostCity quest
   against LostCity: when neither side scripts a camera it reads NONE, and it only reads
   WIKI_MISSING if a CUTSCENES.tsv row says the wiki has a scene. Rows were only ever written for
   quests LostCity lacks, so a scene OSRS added later is invisible. Romeo & Juliet read NONE with
   two scenes missing, and on 2026-10-24 51 LostCity quests read NONE with no row. For the quest
   you touch, read its wiki transcript for scenes and write the row
   (`python3 tools/quest_gate/cutscene_sweep.py | grep " NONE "` lists the rest).

## Traps that have each cost a wrong fix

- **A scene whose cast is added but never walks passes every check except the cast diff**
  (§12b "The cast moves"). `wirelog_tells.py` and the camera/page rows cannot see it.
- **The player walking with run on is a stance before it is a rule** (porting step 1c,
  `player_bas_spans.py`). Forgettable Tale's
  listening room (4646 [3412..3422]) walked a tile a tick with run on and full energy; I built
  a "no-run room" with `p_runblock` and shipped it. The room's `[bas]` at [3365] was a crawl
  (`human_crawling`, `run=-1`): the player never crawled in ours (owner, 2026-11-23: "Did you
  miss the BAS?"). Read the window's `[bas]` before explaining any pace, and never invent a
  movement rule a stance explains.

- **"It walks" is not its route.** Fit every moving npc's route or radius with
  `tools/rsprox/npc_routes.py` (loop step 3) and state it in the content's `.npc`: the
  Ratcatchers mansion guards walked fixed loops the stealth puzzle depends on, while ours
  wandered 5 tiles on the generated default (2026-11-22).

- **Every branch, not the recorded path** (step 15): fit the mechanism's rule from the
  recorded instances, prove it reproduces all of them, generate the rest and test every leaf.
  The Forgettable Tale tunnels shipped "three moves then jump to the end" for 80 rides while the
  recording held all their track (2026-11-22).
- **A forced move then a far teleport: the client lands at the move's end.** Our encoder sends
  `p_exactmove` relative to the player's tile after the jump, so `p_exactmove` + `p_telejump`
  across a plane (a tunnel mouth) carries the player off on the far side. Jump without the move.

- **A quest's cutscenes are part of the port, always** (step 2b): list every scene, card, fade
  and camera move in every session before writing a line, and port each from its packets. A
  scene "narrated" in message boxes is not ported (Monkey Madness I, 2026-11-13).
- **The scope is the recording, not the files.** Run `rsprox_actions.py` before anything and
  give every action and every teleport a verdict; a click that is "not the quest" (a tablet
  break) still has to work (Tree Gnome Village, 2026-10-27: no standard tablet had a Break).
- **Content that comes to the player is in no click list, and it falls between sections.** Run
  `rsprox_npc_types.py` over every session and `content_asset_inventory.py --unused`, whatever
  the port came from (step 1b). Desert Treasure I's Stranger was recorded in full (4628
  [2962..3170]) in a Grand Exchange stretch no section covered, and shipped missing
  (2026-11-21). A constant nothing reads is a mechanic someone started and never built.
- **Every teleport and maplink is captured from the recordings, by every route** (§2b): the
  submenu (`if_subop`), the worn tab and the backpack op of each item, landings pooled across
  sessions. The games necklace and ring of dueling were still 2004 ports on 2026-10-29.
- **The varp under a varbit decides whether it is sent.** A quest varbit on a `temp,
  transmit=no` base varp never reaches the client (TGV's 598-602 on varp 279).
- **A journal nobody opened in a recording is unverified**, however green `quest.journal` is.
- One recording = one roll. Count across sessions and quote counts ("37/37").
- Recorded ids are from that session's revision. Name them in our cache (rev 242) first.
- A seasonal recorder (Leagues, Grid Master) changes damage, attack rate and party scaling.
- Instance tiles are template-translated. Measure player-to-npc distances on `--raw`.
- Do not invent lines, messages or sounds the recording lacks. Do not drop ones it has.
- A behaviour no recording shows is labelled *unverified* in the write-up, with its source (wiki/reference).
- **A matched value range is not a matched mechanic.** Ask what hit on every other tick:
  the residual audit (§13b) is the only check that finds an attack you never built.
- **A tool's silence is not the wire's.** Before trusting "matched" from any timeline tool, check
  it prints the block kind at all (`npc_block_inventory.py`); `[bas]` and `[body_customisation]`
  were invisible to every audit of Ezekiel.
- **An npc the content spawns and never sets up WANDERS** (nearly every record states
  `defaultmode=wander, wanderrange=5`). "Check all npc pathing" means every spawned type --
  hazards, modifier objects, gibs, lobby extras -- not the monsters:
  `npc_movement_audit.py defaults` then `paths` (step 3). The Colosseum's solar flares.
- **A test lane's account is never the owner's.** Every automated lane starts from a fresh
  fixture; the Scripts tab's Play with "Reset character" runs on the owner's long-lived
  account. When a watched run fails and the lanes pass, rerun on a copy of
  `build/quest_gate/watch_saves/<name>.ini` (`run.py --script <test> --fixture
  $PWD/<copy>`) and grep its `client.log` for `abort` (the Colosseum's entry aborted on a
  full per-player inv table, 2026-10-24).
- **A LostCity port is 2004 content.** It passes its quest gate with every OSRS page, scene
  and per-player state missing. Run §16 (start with `content_asset_inventory.py`) before
  auditing any single interaction (Romeo & Juliet, 2026-10-24).
- **No packet is not no stance.** The wire carries a stance only when the server overrides it
  (`[bas]`); a multinpc's comes from its shell in the cache, and only the client shows it.
  "The cache does the rest" in an analysis doc is an unverified claim until `t.npc.pose` and
  a photograph say so (the Corsair Curse's sick crew, 2026-10-25).
- **"Matched" on counts per window is not matched per life:** a value the recording varies per
  copy (models, stances, drop variants) needs the per-life table.
- **"It works" is not "it matches", and the oldest content is the least checked.** The bank was
  written from reference servers before we had recordings, and nobody went back because nothing
  looked broken. Whatever a player uses every day (bank, shop, equipment, settings, skill guide)
  gets the same opening audit as a new quest (§8b).
- **One screen's odd packet is a question about ALL of them.** `(-1, -2)` was copied for the
  Archive's party list and `(-1, -3)` for the Giants' Foundry without asking who else sends it.
  When a recording shows a packet the content never sent before, count it over every session by
  what it goes with, and compare all of ours at once. Then make that comparison a check.
- **Matching tells is not matching numbers** (§13c). The Great Olm passed a tells parity pass
  on a normal-world kill with its clench rule, eight timings and four damage values wrong,
  each disproved by that same kill (2026-12-18). Run `constant_provenance.py` and measure
  every value, delay, duration and count.
- **Never mutate shared source to test** (CLAUDE.md). Build private (`PLATFORM_OBJ_BASE=build_<x>`). If another session broke the shared pack, use the private packs recipe from memory.

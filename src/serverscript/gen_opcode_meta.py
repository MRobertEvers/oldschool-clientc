#!/usr/bin/env python3
"""Generate the ServerScript opcode/trigger tables from the LostCity engine.

    python3 src/serverscript/gen_opcode_meta.py [path-to-LostCity_Server]

Outputs (checked in; this never runs at build time):

    ss_opcode.h        SS_OP_* ids, SS_OPCODE_MAX, SS_OPCODE_COUNT
    ss_trigger.h       SS_TRIGGER_* ids, SS_TRIGGER_MAX
    ss_meta.gen.h      opcode-name table, opcode-meta table, trigger-name table
    ss_trigger_subject.gen.h  what each trigger's [trigger,subject] names

Sources, all inside the reference server:

    engine/src/engine/script/ScriptOpcode.ts          opcode id <-> name
    engine/src/engine/script/ServerTriggerType.ts     trigger id <-> name
    engine/src/engine/script/ScriptOpcodePointers.ts  require / require2
    content/scripts/engine.rs2                        arity and argument types
and one from the reference's compiler (second argument, default ../RuneScriptTS):
    src/runescript/trigger/ServerTriggerType.ts       each trigger's subjectMode

engine.rs2 is the authoritative signature file: every command the language can
call is declared there as `[command,name](args)(returns)`, so the arity table is
derived rather than hand-typed. That matters because a wrong arity is not a
crash — it silently pops the wrong number of values and corrupts the stack for
everything after it.

Modeled on src/cs2vm2/gen_opcode_stack.py, including its convention that manual
overrides live in a dict up top and each carries a comment saying why.
"""

import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
DEFAULT_REF = HERE.parent.parent.parent / "LostCity_Server"
DEFAULT_COMPILER_REF = HERE.parent.parent.parent / "RuneScriptTS"

# ---------------------------------------------------------------------------
# Manual overrides
# ---------------------------------------------------------------------------

# Opcodes with no `[command,...]` entry in engine.rs2. Two kinds:
#
#   - core language ops (0..46), whose arity is structural rather than declared;
#   - a handful of commands the reference implements but never declared.
#
# (int_in, str_in, int_out, str_out). Anything absent here AND absent from
# engine.rs2 gets known=0 and dispatches to the loud stub.
MANUAL_META: dict[str, tuple[int, int, int, int]] = {
    # --- core language (ids 0..46) -----------------------------------------
    # Operand-carrying pushes take nothing off the stack.
    "PUSH_CONSTANT_INT": (0, 0, 1, 0),
    "PUSH_CONSTANT_STRING": (0, 0, 0, 1),
    "PUSH_VARP": (0, 0, 1, 0),
    "POP_VARP": (1, 0, 0, 0),
    "PUSH_VARN": (0, 0, 1, 0),
    "POP_VARN": (1, 0, 0, 0),
    "PUSH_VARS": (0, 0, 1, 0),
    "POP_VARS": (1, 0, 0, 0),
    "PUSH_VARBIT": (0, 0, 1, 0),
    "POP_VARBIT": (1, 0, 0, 0),
    "PUSH_INT_LOCAL": (0, 0, 1, 0),
    "POP_INT_LOCAL": (1, 0, 0, 0),
    "PUSH_STRING_LOCAL": (0, 0, 0, 1),
    "POP_STRING_LOCAL": (0, 1, 0, 0),
    "POP_INT_DISCARD": (1, 0, 0, 0),
    "POP_STRING_DISCARD": (0, 1, 0, 0),
    "BRANCH": (0, 0, 0, 0),
    "BRANCH_NOT": (2, 0, 0, 0),
    "BRANCH_EQUALS": (2, 0, 0, 0),
    "BRANCH_LESS_THAN": (2, 0, 0, 0),
    "BRANCH_GREATER_THAN": (2, 0, 0, 0),
    "BRANCH_LESS_THAN_OR_EQUALS": (2, 0, 0, 0),
    "BRANCH_GREATER_THAN_OR_EQUALS": (2, 0, 0, 0),
    "SWITCH": (1, 0, 0, 0),
    # RETURN pops nothing: the callee's return values are already on the stack
    # and the caller reads them there.
    "RETURN": (0, 0, 0, 0),
    # GOSUB/JUMP pop the script id (they are declared in engine.rs2 as taking a
    # proc/label, but the operand is the dot flag, not the id).
    "GOSUB": (1, 0, 0, 0),
    "JUMP": (1, 0, 0, 0),
    # GOSUB_WITH_PARAMS/JUMP_WITH_PARAMS carry the script id as the operand and
    # pop as many args as the callee declares, which is only knowable at run
    # time. Handled structurally by the VM; the table must not claim an arity.
    "GOSUB_WITH_PARAMS": (0, 0, 0, 0),
    "JUMP_WITH_PARAMS": (0, 0, 0, 0),
    # JOIN_STRING pops `operand` strings. Variadic on the operand, not on a type
    # string, so it gets its own handling in the VM.
    "JOIN_STRING": (0, 0, 0, 1),
    # Arrays: the reference throws 'unimplemented' on all three and the corpus
    # never emits them. Declared so the verifier's depth model stays honest.
    "DEFINE_ARRAY": (1, 0, 0, 0),
    "PUSH_ARRAY_INT": (1, 0, 1, 0),
    "POP_ARRAY_INT": (2, 0, 0, 0),

    # --- commands the reference implements but never declared ---------------
    # Read straight off their handlers; engine.rs2 has no entry for any of them.
    "STAT_TOTAL": (0, 0, 1, 0),   # PlayerOps.ts: sums baseLevels -> int
    "MAP_LOC": (1, 0, 1, 0),      # ServerOps.ts: any active loc covers coord
    "NC_VISLEVEL": (1, 0, 1, 0),  # NpcConfigOps.ts: npc -> vislevel
    "TEXT_SWITCH": (1, 2, 0, 1),  # StringOps.ts: (int, str, str) -> str
    #
    # LC_OP, OC_IOP and OC_OP are deliberately absent: the reference declares
    # the opcode ids but implements no handler, so their arity is genuinely
    # unknown. Leaving them known=0 routes them to the loud stub, which is the
    # correct outcome — guessing an arity here would silently corrupt the stack.
}

# ---------------------------------------------------------------------------
# Commands this engine has and the reference does not
# ---------------------------------------------------------------------------
#
# LostCity's engine speaks the 2004 protocol, where every interface component
# the cache marks as a button is clickable the moment it is drawn. At rev 230
# the opposite holds: **nothing is clickable until the server says so**, per
# component and per op, with IF_SETEVENTS. Without it no content script can arm
# a widget, and every "clicking it does nothing" in the gameframe is this.
#
# The reference does not implement these, so `parse_engine_rs2` finds no
# signature to derive. It is worth being exact about what it *does* have, since
# "absent" and "commented out" are different claims:
#
#   engine.rs2:1042  // [command,if_setevents](component, int, int, boolean,
#                    //                        int, int, int, boolean, boolean)
#
# — a commented-out nine-argument form, carried over from a later RuneScript
# dialect that spells the mask out as separate flags. It is NOT the shape used
# here. The wire packet is (component, start_slot, end_slot, events-bitmask),
# and that is what this declares, matching what OpenRune's `ifSetEvents` and
# xrsps's `set_flags_range` both send. Reproducing the nine-argument form would
# be reproducing a declaration the reference never wired to anything, against a
# packet that does not have those fields.
#
# Ids live at 11000+, one band past the reference's highest (10003), so a
# future LostCity opcode can never collide with one of these. Format matches
# MANUAL_META: name -> (id, int_in, str_in, int_out, str_out).
EXTRA_OPCODES: dict[str, tuple[int, int, int, int, int]] = {
    # if_setevents(component, from_slot, to_slot, events)
    #
    # `from`/`to` are the sub-id range for a grid (an inventory's 28 slots);
    # a plain component uses 0,0. `events` is the rev-230 bitmask: bit 0 is
    # the op-less click, bits 1..10 are ops 1..10, and the high bits are the
    # drag/target flags.
    "IF_SETEVENTS": (11000, 4, 0, 0, 0),

    # if_opensub(component, interface, type)
    #
    # Mount an interface *inside* a component of an already-open one. The
    # reference's if_openmain / if_openside / if_openoverlay are the 2004
    # vocabulary — a handful of fixed slots named by the command — and at rev
    # 230 that is not enough vocabulary: the gameframe alone has 24 slots, and
    # panels nest (the side journal's five tabs all mount into 629:43). The
    # target is an ordinary component, so it is an argument.
    #
    # `type` is the reference's: 0 modal, 1 overlay, 3 side-modal.
    "IF_OPENSUB": (11001, 3, 0, 0, 0),

    # if_closesub(component)
    #
    # The inverse of the above, and it needs to be a separate command for the
    # same reason if_opensub does: the slot is an argument. The reference's
    # `if_close` (2033) closes "the interface", singular, because a 2004
    # gameframe has one modal slot; at rev 230 a panel that mounted itself into
    # a named component has to name that component again to come out, and this
    # server's IF_CLOSE is specialised to the chatbox modal (the dialogue
    # unmount) — every `[if_close]` caller in the tree wants exactly that, so it
    # cannot be generalised in place.
    #
    # No require mask: the encoder writes to `srv->active_player`, which is the
    # same access if_opensub has.
    "IF_CLOSESUB": (11005, 1, 0, 0, 0),

    # if_opentop(interface)
    #
    # Open a gameframe root (rev-230 IF_OPENTOP) and remount the HUD/tabs from
    # the content `gameframe.enum` block named after that interface. LostCity
    # has no equivalent — rev 254 is fixed-only. OpenRune's ifOpenTop +
    # GameframeLoader.mount is the shape.
    "IF_OPENTOP": (11006, 1, 0, 0, 0),

    # if_movesub(component, component)
    #
    # Move a mounted sub from one gameframe slot to another (rev-230
    # IF_MOVESUB). Args are source then destination (declaration order); the
    # wire encodes destination then source.
    "IF_MOVESUB": (11007, 2, 0, 0, 0),

    # runclientscript_ss(clientscript, string, string)
    #
    # Run a clientscript with two string arguments. The 2004 protocol has no
    # RUNCLIENTSCRIPT at all, so the reference has nothing to port here either.
    #
    # It exists for one shape the rev-230 UI has and 2004 does not: an interface
    # whose contents are *built by a clientscript* rather than shipped as
    # components. The multi-choice dialogue is the case that forced it —
    # `chatmenu` (219) has exactly two components, a root and an empty layer, and
    # its option rows are `cc_create`d by `chatbox_multi_init(title, options)`.
    # There is nothing for `if_settext` to address, so without this the server
    # cannot put a choice on screen at all.
    #
    # The clientscript id is an ARGUMENT, not baked into the command name: it is
    # a cache id, and the engine holding one is the arrangement this server is
    # organised against. Content names it (see interface_chat/osrs243/chat.constant).
    "RUNCLIENTSCRIPT_SS": (11002, 1, 2, 0, 0),

    # runclientscript*(clientscript)(args...) — the general form of the above.
    #
    # RUNCLIENTSCRIPT_SS is fixed at one int and two strings because the one
    # caller it was written for (chatbox_multi_init) takes exactly that. The
    # wire is not: RUNCLIENTSCRIPT carries a per-argument type string, and
    # `ToriRSServer_SendRunClientscriptMixed` has taken one since it was written.
    # Everything else in the rev-230 UI needs other shapes — the skill guide's
    # clientscript 1902 takes four ints — and there is no way to spell that
    # with the _SS form.
    #
    # So: the vararg form, in the reference's own vararg convention.
    # `queue*(queue, delay)(args...)` compiles to QUEUEVARARG (2094) with the
    # declared arguments first, the vararg values next, and a type string on
    # top describing them; `parse_command` builds that type string from the
    # static type of each vararg expression. The arity below counts only the
    # fixed part — the script id — exactly as QUEUEVARARG's {2,0,0,0,1,1,...}
    # counts only `queue, delay`. The variadic flag is what says the rest is on
    # the stack, and it is why the VM refuses to *stub* this rather than
    # popping a wrong number of values (unimplemented_stub in ssvm.c).
    #
    # RUNCLIENTSCRIPT_SS stays. It is spelled by content already, and a command
    # that can be written without the star is the cheaper thing to read.
    "RUNCLIENTSCRIPTVARARG": (11003, 1, 0, 0, 0),

    # runclientscript_long*(clientscript)(ints...) -- the same, with every argument
    # sent as a long (type 0xCF). A client script that takes longs reads nothing from
    # an int: the trade window's prices (1216 and 1217, 28 longs each, RSProx 4345
    # [478]) and the price checker's (785).
    "RUNCLIENTSCRIPT_LONGVARARG": (11391, 1, 0, 0, 0),

    # p_countdialog_noprompt — park the script for a number, WITHOUT opening the
    # engine's own "Enter amount" prompt.
    #
    # `p_countdialog` (2071) is two things at once: it writes PCountDialog and
    # it sets ScriptState.COUNTDIALOG (PlayerOps.ts, and this engine copies it
    # exactly). At 2004 those are inseparable, because the chatbox prompt is the
    # only thing that can produce a number.
    #
    # At rev 230 it is not. `resume_countdialog` is a plain CS2 opcode (3104),
    # so ANY interface can answer a parked script, and the cache ships one that
    # does: the bank PIN keypad (213) assembles four clicked digits and sends
    # the whole number itself. Calling `p_countdialog` to wait for it would pop
    # the chatbox prompt over the keypad — which echoes the digits as they are
    # typed and so defeats the exact thing the keypad exists for.
    #
    # The reference offers no design: `p_countdialog` is the only shape it has,
    # and there is no bank PIN anywhere in it (zero hits, content or engine).
    # So this is PORTING_GUIDE §5.1 — the client already implements the
    # feature, and the server's job is to drive it. The split is the smallest
    # one that says so: the packet stays with `p_countdialog`, and the *wait*
    # becomes something content can ask for on its own.
    #
    # Same require mask as 2071 (see EXTRA_POINTERS): it parks the active
    # player's script, so it needs protected access to that player.
    "P_COUNTDIALOG_NOPROMPT": (11004, 0, 0, 0, 0),

    # if_getmain()(interface)
    #
    # Which interface is mounted in the gameframe mainmodal slot, or null.
    # LostCity has no reader for this — its content never needed to ask which
    # modal was up, only whether *a* modal was (`busy`). At rev 230 the bank
    # embeds equipment-bonus rows inside bankmain while the worn tab opens a
    # separate equipment interface; content that repaints those rows on a worn
    # change has to know which view is mounted, and inventing a content-side
    # flag beside the encoder's own `mainmodal_group` would drift. Returns the
    # same id `if_openmain` / `if_openmain_side` wrote, or null when nothing is
    # mounted (the encoder stores 0 on close; this maps that to null).
    "IF_GETMAIN": (11008, 0, 0, 1, 0),

    # ---- map instances (11009..11014) -------------------------------------
    #
    # A private copy of a piece of the map, assembled out of 8x8 zones taken
    # from anywhere in the cache: the POH, the Pest Control island, a Barrows
    # tunnel, a cutscene set. Six commands, and the reason there are six rather
    # than one is that both behaviour references agree on the same four steps
    # plus two queries — 2009scape `DynamicRegion` and Kronos `DynamicMap`:
    #
    #   allocate            reserveArea(8,8) / new DynamicMap()
    #   fill, zone by zone  replaceChunk(z,x,y,chunk,from) / DynamicChunk.pos()
    #   commit + show       spec.build() + updateSceneGraph() / map.build()
    #   address a tile      base.transform(dx,dz) / map.convertX/convertY
    #   release             flagInactive() / map.destroy()
    #   which instance?     RegionManager.forId(id) is DynamicRegion
    #
    # LostCity has NONE of this, and that is measured rather than assumed:
    # `engine.rs2` declares no map-allocation command (its only near misses are
    # the commented-out `region_findbycoord` / `controller_*` block at
    # engine.rs2:1051-1060, wired to nothing in Engine-TS), `BuildArea.ts`
    # always writes RebuildNormal, and there is no construction content in the
    # tree at all. So there is no reference name to port and no reference
    # signature to copy — which is exactly why these sit in the EXTRA band
    # rather than being invented into the reference's own 1000+ map band.
    #
    # PORTING_GUIDE §2.4 item 4 is the whole justification for the shape: the
    # 2009scape port of the POH and of Pest Control cannot be written as content
    # without a way to *say* "give me a private map", and the alternative on the
    # table was a C house-builder. The engine gets the mechanism (reserve, copy
    # zones, encode the scene), content keeps the policy (which zones, which
    # rotation, where the player lands, when it is released).

    # map_instance_alloc(int $zone_w, int $zone_h)(int)
    #
    # Reserve an unused rectangle of the map, `$zone_w` x `$zone_h` zones, and
    # return a handle — or -1 when the pool is exhausted, which content must
    # check (an instance is a resource, not a coordinate). Zones rather than
    # tiles or map squares because a zone is the unit the fill step and the wire
    # both work in; the allocator rounds up to whole map squares itself, since
    # that is the granularity the cache's own archives come in.
    "MAP_INSTANCE_ALLOC": (11009, 2, 0, 1, 0),

    # map_instance_setchunk(int $handle, int $level, int $zone_x, int $zone_z,
    #                       coord $src, int $rotation)
    #
    # Copy one 8x8 zone of the cache into one zone of the instance, turned
    # `$rotation` quarter-turns clockwise. `$level`/`$zone_x`/`$zone_z` are
    # instance-relative (0-based); `$src` is any coord inside the source zone
    # and its plane is the source plane, so content can name a source with
    # `movecoord` off a landmark instead of doing shift arithmetic.
    #
    # A zone nothing sets stays void, which is what makes an empty house floor
    # empty rather than a copy of whatever the pool's previous tenant put there.
    "MAP_INSTANCE_SETCHUNK": (11010, 6, 0, 0, 0),

    # map_instance_build(int $handle)
    #
    # Commit the zones set so far: rebuild the server's collision over the
    # instance and re-send the scene to anyone standing in it. Separate from
    # setchunk because a house is dozens of zones and rebuilding collision
    # per zone would be quadratic — and because a half-assembled instance is
    # not a thing a player should ever be shown.
    "MAP_INSTANCE_BUILD": (11011, 1, 0, 0, 0),

    # map_instance_coord(int $handle, int $dx, int $dz, int $level)(coord)
    #
    # The instance-relative offset as an absolute coord. Content cannot compute
    # this: the base is whatever the allocator handed out. Kronos spells the
    # same thing `map.convertX(absX)` / `convertY`, 2009scape
    # `region.getBaseLocation().transform(dx, dz, 0)`. Returns null for a dead
    # handle rather than a coord in the void.
    "MAP_INSTANCE_COORD": (11012, 4, 0, 1, 0),

    # map_instance_free(int $handle)
    #
    # Release the reservation. Not automatic on the last player leaving —
    # 2009scape's 50-tick `checkInactive` pulse is a *policy* about when a
    # minigame is over, and policy is content's (a Pest Control lander that
    # empties for one tick has not ended). Freeing an instance a player is
    # still standing in is content's bug and the engine will not cover it.
    "MAP_INSTANCE_FREE": (11013, 1, 0, 0, 0),

    # map_instance_spawnnpcs(int $handle)
    #
    # Stand up, in the instance, every static spawn of the map the instance was
    # copied from: each `.spawn` row whose tile lies in a copied source zone,
    # on the matching tile of the copy (the zone's rotation applied). Jagex's
    # copy of Varrock for Children of the Sun carries the square's own people
    # -- the shopkeepers, the bankers, the wandering men (RSProx index 4408
    # [318]); most instances (raids, houses) carry none, so this is content's
    # call to make. They go with the instance's release, as every npc in it.
    "MAP_INSTANCE_SPAWNNPCS": (11320, 1, 0, 0, 0),

    # stockmarket_slot(int $slot, int $status, obj $obj, int $price, int $count,
    #                  int $completedcount, int $completedgold)
    #
    # UPDATE_STOCKMARKET_SLOT: one Grand Exchange offer slot, replaced whole
    # (status 0 empties it). RSProx index 4426 [97..106].
    "STOCKMARKET_SLOT": (11321, 7, 0, 0, 0),

    # ge_offer_place(int $slot, int $sell, obj $obj, int $price, int $count)(int)
    # ge_offer_abort(int $slot)(int)
    # ge_offer_get(int $slot, int $field)(int)
    # ge_offer_collect(int $slot, int $items, int $coins)
    #
    # The active player's Grand Exchange offers in the server-wide book
    # (torirs_server_ge.c): place one and match it against other players' at
    # once, abort one, read a field, take proceeds off it. Players only.
    "GE_OFFER_PLACE": (11322, 5, 0, 1, 0),
    "GE_OFFER_ABORT": (11323, 1, 0, 1, 0),
    "GE_OFFER_GET": (11324, 2, 0, 1, 0),
    "GE_OFFER_COLLECT": (11325, 3, 0, 0, 0),

    # send_varp_long(int $varp, int $value)
    #
    # VARP_LONG: a client varp holding a long, written from an int. The server
    # keeps the value itself where content needs it.
    "SEND_VARP_LONG": (11326, 2, 0, 0, 0),

    # p_orientation()(int)
    #
    # Which way the active player stands, as the client draws them: 0 south,
    # 512 west, 1024 north, 1536 east. The direction of the last step taken;
    # a square or angle faced while standing still; while an npc or player is
    # faced, the way to it. Animal Magnetism's magnet is made only facing due
    # north: 18 hammer tries in RSProx index 4513 [3329..3734], made after a
    # north step 2/2, after any other step (diagonals included) 0/16.
    "P_ORIENTATION": (11327, 0, 0, 1, 0),

    # map_instance_find(coord $coord)(int)
    #
    # The handle of the instance containing `$coord`, or -1. This is the query
    # that makes a handle in a varp safe to distrust: a handle is per-session,
    # a varp outlives the session, and "am I in a house?" has to be answerable
    # from where the player actually is. 2009scape asks it as
    # `RegionManager.forId(location.getRegionId()) instanceof DynamicRegion`.
    "MAP_INSTANCE_FIND": (11014, 1, 0, 1, 0),

    # npc_setrespawn(int $delay)
    #
    # Arm (or clear) the active npc's respawn clock. LostCity has no command for
    # this — God Wars minion sync is a 2009scape Java field write
    # (`NPC.setRespawnTick`). Content needs it to say "this dead minion comes
    # back with the boss", which is policy, not a C boss table.
    #
    # `$delay` is ticks from *now*: negative means "respawn on the next pass"
    # (2009scape `setRespawnTick(-1)` when the boss returns). While the npc is
    # still in its death animation, a pre-set clock survives the despawn step
    # instead of being overwritten by `NpcType.respawnrate`.
    "NPC_SETRESPAWN": (11015, 1, 0, 0, 0),

    # npc_freeze(int $ticks)
    #
    # Stop the active npc MOVING for `$ticks`. It keeps attacking anything
    # already in reach, keeps retaliating and keeps draining its queues — which
    # is what OldSchool's Ice spells do, and the reason this is not `npc_delay`
    # (2511), whose `delayed_until` gates the queue drain and would quietly stop
    # a frozen npc fighting as well.
    #
    # LostCity has no such command, and the shape of its absence is the whole
    # justification. Its freeze is content: `%npc_stunned` (a **varn**) holds
    # the expiry and `npc_walktrigger` arms a script that vetoes the step. That
    # is the better design and it is not portable here yet, because
    # `content.ini` declares no varn namespace — so content has nowhere to put
    # the expiry and no amount of script can say "this npc cannot move".
    #
    # So the engine takes the mechanism and content keeps the policy, the same
    # split map_instance_alloc records below: how long a freeze lasts comes from
    # the spell's `freeze_time` column, which spell freezes comes from content,
    # and all the engine knows is a tick count and that a frozen npc does not
    # step. When a varn namespace lands, this should move back to the
    # reference's walktrigger shape and this entry should go.
    "NPC_FREEZE": (11018, 1, 0, 0, 0),

    # npc_frozen()(int) — ticks of freeze the active npc has left, 0 if none.
    #
    # The read-back half of npc_freeze, and it is not optional decoration: the
    # rule OldSchool actually has is that a frozen target cannot be re-frozen,
    # and without a way to ask, content spamming Barrage would re-up the timer
    # every cast and hold an npc still for ever. The refusal is the content's
    # (it is the reference's `~pvm_freeze_allowed`); this is only how it asks.
    "NPC_FROZEN": (11019, 0, 0, 1, 0),

    # npc_freeze_immune()(int) — ticks left of the active npc's immunity after a
    # freeze ended (the engine's `freeze_immune_ticks`, 5 for every freeze), 0 if
    # none. `npc_freeze` already refuses inside that window, silently; this is how
    # `~pvm_freeze_allowed` asks first, so the cast itself is refused with Jagex's
    # line ("Your target is currently immune to that spell.", RSProx 4626 [770]:
    # a Snare recast on Damis as his bind from [751] ran out). Not folded into
    # npc_frozen, which content reads as the freeze's own ticks (the frostmoon
    # spear, gear_selftest).
    "NPC_FREEZE_IMMUNE": (11374, 0, 0, 1, 0),

    # npc_bind(int $ticks)
    #
    # npc_freeze for a bind that renews: the active npc stops moving for at
    # least `$ticks` from the next tick, frozen or immune or not. The scorching
    # bow's Scorching shackles bind Dreadnoth again on a second spec while the
    # first still holds him -- he steps 13 ticks after the second's landing, 2/2
    # (RSProx 4303 [2680], [2757]) -- where a barrage on a frozen npc is ignored
    # (4/4 on him; Blert's crabs). The thaw sets the usual immunity.
    "NPC_BIND": (11250, 1, 0, 0, 0),

    # ---- inv slot vars (11016..11017) ------------------------------------
    #
    # Per-item ints on an inventory slot, keyed by an obj id. LostCity declares
    # both signatures commented-out in engine.rs2 (same band as region_find /
    # controller_* — never wired in Engine-TS). OSRS content needs them for
    # crystal / ethereum / wilderness weapon charges: a player-scoped varp
    # cannot track two bracelets. Shape is transcription of the LC comments:
    #
    #   inv_setvar(inv, slot, obj, value)
    #   inv_getvar(inv, slot, obj)(int)
    #
    # Empty slot or missing key → get returns 0. Clearing the slot clears vars.
    "INV_SETVAR": (11016, 4, 0, 0, 0),
    "INV_GETVAR": (11017, 3, 0, 1, 0),

    # ---- bank placeholders (11020..11021) --------------------------------
    #
    # oc_placeholder(obj)(obj) / oc_unplaceholder(obj)(obj)
    #
    # The note pair's twin. The reference has `oc_cert` / `oc_uncert` and no
    # placeholder equivalent for the plain reason that its era has no
    # placeholders — the feature arrives in OldSchool years after rev 254 — so
    # there is nothing to transcribe and these are allocated here rather than
    # squeezed into the reference's numbering.
    #
    # The *client* already has both as CS2 commands 4208/4209, and
    # `bankmain_drawitem` decides a cell is a placeholder with exactly
    # `oc_unplaceholder($obj) ! $obj`. Naming them the same thing on this side
    # means the server's test for "is this slot a placeholder" is the client's
    # test, character for character, rather than a second spelling that can
    # drift.
    #
    # Both return the input unchanged when the obj has no other form, which is
    # what `oc_cert` / `oc_uncert` do and what every caller branches on.
    "OC_PLACEHOLDER": (11020, 1, 0, 1, 0),
    "OC_UNPLACEHOLDER": (11021, 1, 0, 1, 0),

    # ---- owner-bound runtime npcs (11022..11024) --------------------------
    #
    # A familiar is a world npc with one engine relation content cannot encode:
    # the exact player login it belongs to. The generation is intentionally not
    # exposed; it is the engine's stale-handle guard, not gameplay state.
    "NPC_SETOWNER": (11022, 0, 0, 0, 0),
    "NPC_OWNER": (11023, 0, 0, 1, 0),
    "NPC_FINDOWNED": (11024, 0, 0, 1, 0),

    # ---- script-owned per-npc runtime state (11025..11026) ---------------
    #
    # Varps belong to players and NPC config params belong to a type. Boss and
    # encounter scripts need the third kind: a few integers belonging to one
    # live NPC instance, preserved when that instance changes type and cleared
    # when it respawns. The slot namespace is deliberately small and engine
    # defined; content gives each slot its own named constant.
    "NPC_VAR_GET": (11025, 1, 0, 1, 0),
    "NPC_VAR_SET": (11026, 2, 0, 0, 0),

    # ---- player action lock (11027..11028) -------------------------------
    #
    # A boss mechanic may temporarily reject the player's own movement and
    # action packets without making the player `busy`: busy/canAccess is the
    # queue and timer gate, while a time-stop must keep delayed damage and
    # queued encounter scripts moving. The lock owns only input/pathing state;
    # content owns its duration and calls the inverse explicitly.
    "PLAYER_LOCK": (11027, 0, 0, 0, 0),
    "PLAYER_UNLOCK": (11028, 0, 0, 0, 0),

    # ---- content-owned per-step movement policy (11029) -----------------
    #
    # walkstep_coord()(coord)
    #
    # The destination tile of the step for which the active player's armed
    # `[walktrigger,...]` is currently running, or null outside that hook.
    # LostCity's controller `checkWalkStep(lastX,lastY,nextX,nextY)` gives
    # encounter content this coordinate before *each* tile, but RuneScript's
    # ordinary `coord` command only exposes the tile the player still occupies.
    # The engine supplies geometry; the hook remains content-owned policy and
    # can veto by doing the reference-standard `p_walk(coord)`.
    "WALKSTEP_COORD": (11029, 0, 0, 1, 0),

    # npc_findcombat()(boolean)
    # Resolve the active player's live NPC combat target and make it the active
    # NPC. Summoning specials use this instead of opening a cursor when their
    # source behavior says "current combat target".
    "NPC_FINDCOMBAT": (11030, 0, 0, 1, 0),

    # npc_setfollower()
    # Declare the active NPC to be the active player's FOLLOWER (familiar/pet),
    # not merely an npc they own.
    #
    # `npc_setowner` answers a different question -- "this npc is private to
    # this player" -- and a minigame that spawns private npcs (the QBD arena)
    # uses it for exactly that. Sharing one flag between the two meanings is
    # what let `npc_findowned` hand the Queen Black Dragon back as the player's
    # familiar: she was owned, and she was the lowest-numbered owned npc, so a
    # `call familiar` teleported HER to the player. A follower is a single,
    # explicit link, so it gets its own op and its own storage.
    #
    # Implies ownership: a follower is by definition private to its owner.
    "NPC_SETFOLLOWER": (11042, 0, 0, 0, 0),

    # npc_findfollower()(boolean)
    # Resolve the active player's FOLLOWER (familiar/pet) and make it the active
    # NPC. The explicitly-named counterpart to `npc_setfollower`, and what new
    # content should call.
    #
    # `npc_findowned` is the LostCity-compatible spelling and resolves the same
    # link, because every existing use of it means "my familiar" -- but its name
    # says "owned", and ownership is a different and broader fact (see
    # NPC_SETFOLLOWER). Prefer this one where the intent is the follower.
    "NPC_FINDFOLLOWER": (11043, 0, 0, 1, 0),

    # trigger_decline()
    #
    # "This script does not handle the current interaction — try the next rung."
    #
    # The reference's dispatch stops at the FIRST binding it finds, so a script
    # bound to one family consumes a click even when it does not recognise the
    # other half of it, and the binding that WOULD have answered never runs. That
    # is not a hypothetical: gem-tipped bolts above bronze were dead in both click
    # orders because `[opheldu,_bolts]` (weapon poison) and `[opheldu,bolt]`
    # (bronze bolt tipping) each swallowed one order. There is no way for content
    # to fix that inside a single script — the two halves belong to different
    # lanes, and a lane cannot enumerate every family it might meet.
    #
    # So the resolver keeps walking when a script says it declined, and stops at
    # the first one that does not. Outside a chained dispatch there is no rung
    # below, so it degrades to exactly what `~displaymessage(^dm_default)` did:
    # the engine says "Nothing interesting happens".
    #
    # Contract: call it INSTEAD of doing anything, not after. A script that has
    # already changed the world and then declines has handed a half-finished
    # interaction to the next rung.
    "TRIGGER_DECLINE": (11044, 0, 0, 0, 0),

    # npc_facing_coord(coord)(boolean)
    #
    # Whether the active NPC's persistent 8-way facing direction points into
    # the half-plane containing the supplied tile. Content can already test
    # sight and walking reach, but neither answers the Storerooms rule that a
    # patrolling guard only notices a door while looking toward it.
    "NPC_FACING_COORD": (11045, 1, 0, 1, 0),

    # ---- durable Player-owned House storage (11046..11056) ---------------
    #
    # Construction policy remains RuneScript and cache DB data. These commands
    # expose only the versioned player record which content cannot represent in
    # temp varps: room rows, hotspot furniture rows, and durable house settings.
    "POH_STATE_RESET": (11046, 0, 0, 0, 0),
    "POH_STATE_GET": (11047, 1, 0, 1, 0),
    "POH_STATE_SET": (11048, 2, 0, 1, 0),
    "POH_ROOM_ADD": (11049, 6, 0, 1, 0),
    "POH_ROOM_COUNT": (11050, 0, 0, 1, 0),
    "POH_ROOM_GET": (11051, 2, 0, 1, 0),
    "POH_DECOR_SET": (11052, 5, 0, 1, 0),
    "POH_DECOR_GET": (11053, 3, 0, 1, 0),
    # Atomic whole-player write after content has committed inventory, varp,
    # and house mutations in one non-suspending script turn.
    "POH_STATE_COMMIT": (11054, 0, 0, 1, 0),
    "POH_ROOM_SET": (11055, 3, 0, 1, 0),
    "POH_ROOM_REMOVE": (11056, 1, 0, 1, 0),

    # ---- house advertisement board (world-shared, session-only) ---------
    #
    # The board lists houses advertised by online players across the world
    # (https://oldschool.runescape.wiki/w/House_advertisement). Content
    # computes every column and the duration; the engine only holds the rows,
    # keyed by the active player's name, and drops a row once its tick passes.
    # poh_board_add(location, level, altar, nexus, jewellery, pool, spellbook,
    #               armour, duration_ticks)(int) -- replaces this player's row.
    "POH_BOARD_ADD": (11121, 9, 0, 1, 0),
    # poh_board_remove()(int) -- 1 when this player had a row.
    "POH_BOARD_REMOVE": (11122, 0, 0, 1, 0),
    # poh_board_count()(int) -- live rows, oldest first.
    "POH_BOARD_COUNT": (11123, 0, 0, 1, 0),
    # poh_board_get(int $row, int $field)(int) -- fields 0..7 as added,
    # 8 = ticks remaining, 9 = 1 when the row is the active player's.
    "POH_BOARD_GET": (11124, 2, 0, 1, 0),
    # poh_board_name(int $row)(string)
    "POH_BOARD_NAME": (11125, 1, 0, 0, 1),
    # The last house this player entered from a portal or a board, for the
    # board's Visit-Last. Session-only, like the board itself.
    "POH_VISIT_LAST_SET": (11126, 0, 1, 0, 0),
    "POH_VISIT_LAST_GET": (11127, 0, 0, 0, 1),
    # p_namedialog_wait -- suspend for RESUME_P_NAMEDIALOG like p_namedialog,
    # but open no chat prompt: the reply comes from an interface's own
    # clientscript (the house board's row click, poh_board_send_name).
    "P_NAMEDIALOG_WAIT": (11128, 0, 0, 0, 0),

    # map_instance_owner(int $handle)(player_uid)
    #
    # The live player who allocated the reservation. A handle/coordinate says
    # where an instance is but not whose persistent state backs it; POH guest
    # interactions (tips first, then friend entry and host controls) need that
    # identity without making the generic instance registry Construction-aware.
    "MAP_INSTANCE_OWNER": (11062, 1, 0, 1, 0),

    # npc_respawn_remaining(coord, npc, range)(int)
    #
    # Remaining ticks on the nearest matching dead NPC's absolute respawn
    # clock, or -1 when there is no such actor. Ordinary npc_find deliberately
    # excludes dead actors; encounter dependants still need this one piece of
    # lifecycle state to synchronize with their controller (2009scape's God
    # Wars minions copy boss.getRespawnTick()). Geometry and the clock are
    # engine mechanism; which encounter shares them remains content policy.
    "NPC_RESPAWN_REMAINING": (11063, 3, 0, 1, 0),

    # map_instance_flag_get(int $handle, int $mask)(boolean)
    # map_instance_flag_set(int $handle, int $mask, boolean $enabled)(boolean)
    #
    # Session-local state shared by everyone inside one dynamic map. The engine
    # owns only the bitset lifetime; content assigns meanings to masks. This is
    # intentionally not durable POH storage: challenge mode ends with the house
    # visit, applies to guests as well as the owner, and a reused handle must
    # begin clear.
    "MAP_INSTANCE_FLAG_GET": (11064, 2, 0, 1, 0),
    "MAP_INSTANCE_FLAG_SET": (11065, 3, 0, 1, 0),

    # last_step_coord()(coord)
    #
    # The tile occupied before the active player's most recent successful step.
    # Unlike WALKSTEP_COORD this remains readable after movement, so an
    # underfoot loc can knock a player back to the side from which they entered.
    "LAST_STEP_COORD": (11066, 0, 0, 1, 0),

    # map_instance_var_get(int $handle, int $slot)(int)
    # map_instance_var_set(int $handle, int $slot, int $value)(boolean)
    #
    # A bounded register file with the same lifetime as the flag bitset above.
    # Content owns the schema; the engine supplies only shared integer storage
    # for dynamic-map phases, player uids, scores, clocks and prize balances.
    "MAP_INSTANCE_VAR_GET": (11067, 2, 0, 1, 0),
    "MAP_INSTANCE_VAR_SET": (11068, 3, 0, 1, 0),

    # p_namedialog(string $prompt); last_string()(string)
    #
    # Revision 239 removed the old server packet but retained the generic
    # meslayer clientscript and RESUME_P_NAMEDIALOG reply. Keep the reference's
    # wait/read split (the same shape as P_COUNTDIALOG/LAST_INT) while letting
    # current content state its own prompt.
    "P_NAMEDIALOG": (11069, 0, 1, 0, 0),
    "LAST_STRING": (11070, 0, 0, 0, 1),

    # p_findmutualfriend(string $display_name)(boolean)
    #
    # Resolve an online player on this world only when both accounts list one
    # another as friends, then grant protected access to that player. This is
    # generic group-instance mechanism; Nex and POH content keep ownership,
    # admission, fee and capacity policy in RuneScript.
    "P_FINDMUTUALFRIEND": (11071, 0, 1, 1, 0),

    # p_overhit(player_uid $uid, int $amount, int $type, boolean $lethal)
    #
    # Damage a player with a hit that was already decided. `$lethal` is the
    # caller's answer to "was this enough to kill them WHEN IT WAS ROLLED", and
    # when it is true the player dies however much they healed in between.
    #
    # This is the Theatre of Blood's "over-hit", and the Inferno's: the OSRS
    # Wiki says of the Maiden that she "will over-hit the player beyond their
    # current health when damage is calculated; this makes it so you cannot
    # tick-eat the maiden boss's magic attacks", and TzKal-Zuk does the same.
    #
    # It is a separate opcode rather than a flag on `damage` because the two
    # are different questions. `damage` asks "subtract this much"; a projectile
    # that has already been rolled asks "did this kill you", and the answer was
    # settled on the tick it launched. Content computes `$lethal` there, where
    # it knows the target's hitpoints; the engine only honours it. Same split
    # as npc_freeze above - engine takes the mechanism, content keeps the policy.
    "P_OVERHIT": (11077, 4, 0, 0, 0),

    # npc_setmovespeed(int $speed)
    #
    # How many tiles the active NPC takes off its queued route per tick: 0 for
    # a walk, 1 for a run. The reference has no such command and could not have
    # one -- `Npc.defaultMoveSpeed()` returns `MoveSpeed.WALK` unconditionally,
    # so every LostCity npc walks and nothing in its content ever needed to ask.
    #
    # OldSchool bosses do ask. The Pestilent Bloat's speed is a pure function of
    # its health -- it walks above 60%, RUNS between 40% and 60%, and alternates
    # below 40% on every attack made against it (OSRS Wiki: Pestilent Bloat) --
    # and the band it is in is what decides whether a team can keep behind a
    # pillar. There is no way to express that from content: `npc_walk` queues a
    # waypoint and the npc phase drains exactly one tile from it.
    #
    # The engine already renders the two-tile step; only the switch was missing.
    # `ToriRSServerNpc.run_dir` is NPC_INFO's second direction and `playerfollow`
    # has filled it since familiars landed, so this reuses that path rather
    # than inventing one. Speed is engine mechanism; which health band means
    # which speed stays content policy, in tob_bloat.rs2.
    "NPC_SETMOVESPEED": (11078, 1, 0, 0, 0),

    # map_instance_findflag(int $required_flags)(int)
    #
    # The first live reservation carrying every requested content-owned flag,
    # whoever owns it, or 0. The join-side counterpart to
    # `map_instance_find_owner`, which answers a different question and
    # deliberately refuses `player_uid <= 0`: it finds an instance you already
    # own, and a player trying to JOIN one does not know whose it is.
    #
    # That is not a hypothetical shortfall. The Theatre of Blood's second
    # player has no way to reach the first player's raid: every entrant ran
    # `map_instance_from_square` and got a private copy of the room with a
    # private boss, so a "party" was five simultaneous solo raids. The
    # Pestilent Bloat's flies "spread to other players in the raid", and its
    # line of sight is a custom near-side test whose whole purpose is the
    # pillar a teammate hides behind -- both of those are mechanics about a
    # SECOND PLAYER, and neither could ever fire.
    #
    # The engine supplies only "a live instance carries this bitmask". Which
    # mask means "a raid", whether a joiner is admitted, party size, mode
    # agreement and orb order all stay content policy, exactly as the flag
    # bitset's own contract says.
    "MAP_INSTANCE_FINDFLAG": (11079, 1, 0, 1, 0),

    # inv_transmit_from(player_uid $owner, inv $inventory, component $component)(boolean)
    #
    # Paint a live owner's private inventory on the active viewer's component.
    # Mutation remains ordinary owner-context RuneScript; this is the generic
    # read-only mechanism needed by guest-visible POH collections.
    "INV_TRANSMIT_FROM": (11072, 3, 0, 1, 0),

    # p_findvisibleplayer(string $display_name)(boolean)
    #
    # Resolve an online player whom the active player's social relationship is
    # allowed to see, then grant protected access to that player.  Unlike the
    # mutual-friend command this preserves the three-way private-chat policy
    # (off/friends/on), including the target's ignore list.  House portals use
    # it because the cache's own contract is "private chat set so that you can
    # message them", not "both players must have added each other".
    "P_FINDVISIBLEPLAYER": (11073, 0, 1, 1, 0),

    # p_isfriend(player_uid $other)(boolean)
    #
    # One-way friend-list membership for the active player.  Current POHs may
    # be entered while their online owner is elsewhere only by a player the
    # owner has added; mutual friendship is a stricter and different rule.
    "P_ISFRIEND": (11074, 1, 0, 1, 0),

    # map_instance_find_owner(player_uid $owner, int $required_flags)(int)
    #
    # Find a live reservation owned by a player and carrying every requested
    # content-owned flag.  A zero mask matches any owned instance.  This lets
    # content resume a shared house after its owner walked out without treating
    # the owner's generic %map_instance_handle as a global registry.
    "MAP_INSTANCE_FIND_OWNER": (11075, 2, 0, 1, 0),

    # map_instance_playercount(int $handle)(int)
    #
    # Count live players whose coordinates are inside the reservation.  The
    # engine supplies geometry only; content decides whether zero means free,
    # a delayed shutdown, or a session that remains joinable.
    "MAP_INSTANCE_PLAYERCOUNT": (11076, 1, 0, 1, 0),

    # loc_add_op(coord, loc, int angle, locshape shape, int duration,
    #            int opslot, string optext)
    #
    # `loc_add`, plus the one thing LOC_ADD_CHANGE_V2 can say and `loc_add`
    # cannot: this PLACEMENT's right-click menu is a single option, `optext` on
    # slot `opslot`, whatever the loctype declares.
    #
    # The reference has no equivalent and could not: at rev 254 a loc's menu is
    # a property of its type, full stop, so the only way to change one is to
    # become a different type — which is exactly what LostCity's doors do, via
    # `loc_param(next_loc_stage)` and a second cache record per door. This
    # cache does not have that second record for 182 of its placed doors (see
    # docs/archive/2026-08/DOORS_GATES_QUEUE.md), and OldSchool does not need one: since rev 228
    # the add packet carries an opFlags mask and a list of replacement labels,
    # and the 239 gamepack applies both per scene loc (deob class69/class108).
    # One record can therefore be "Open" on the tile the map put it on and
    # "Close" on the tile it swung to.
    #
    # Narrow on purpose. The wire can replace all five slots independently and
    # a general form would be eleven arguments, ten of which every call site
    # would pass empty; "this placement offers exactly one thing" is the whole
    # of what content has to say, and it says it without a sentinel.
    "LOC_ADD_OP": (11057, 6, 1, 0, 0),

    # ---- player-scoped remote map view (11058..11059) --------------------
    #
    # remote_view_start(coord $at, int $ticks) / remote_view_end()
    #
    # Temporarily rebuild one player's client around a normal-world coord
    # without moving the authoritative player. This is the protocol mechanism
    # used by Construction's scrying pool: content owns the destination,
    # camera, overlay and duration; the engine owns keeping scene-local packets
    # away from the temporary WorldView and rebuilding the player's real
    # (possibly instanced) scene afterwards.
    #
    # There is no LostCity reference command because its rev-254 content tree
    # predates player-owned-house scrying. A normal teleport is not equivalent:
    # it would run zone/map triggers, expose the player at the destination and
    # remove them from their house. The separate start/end pair makes the
    # temporary-view lifetime explicit and lets modal-close cleanup end it
    # early; `$ticks` is also a fail-safe if a suspended content script is
    # cancelled before calling the inverse.
    "REMOTE_VIEW_START": (11058, 2, 0, 0, 0),
    "REMOTE_VIEW_END": (11059, 0, 0, 0, 0),

    # stat_xp(stat)(int) — raw experience in RuneScript's tenths-of-XP unit.
    # The mock already stores the exact value for persistence and level-up
    # calculations; exposing a read is needed for content rules keyed to the
    # 200,000,000 XP cap (notably Wintertodt's Phoenix modifier).
    "STAT_XP": (11060, 1, 0, 1, 0),

    # hitmark(uid, hitsplat, amount) — show a player hitsplat without changing
    # Hitpoints or invoking combat/death. Alternate resources such as
    # Wintertodt Warmth still need the ordinary player update mask, but must
    # not fake the effect by adding and subtracting real Hitpoints.
    "HITMARK": (11061, 3, 0, 0, 0),

    # npc_hitmark(hitsplat, amount) — the active NPC's cosmetic hitsplat, and
    # the overhead health bar that rides with it. Changes no hitpoints and
    # provokes no retaliation.
    #
    # `hitmark` above is the player-side twin and cannot serve: it resolves its
    # uid through `player_by_uid` and aborts on anything else. `npc_damage` is
    # not it either — that one subtracts hitpoints and starts a fight, which is
    # the wrong direction for the case this exists for.
    #
    # That case is a splat the server wants SEEN without an HP change it owns
    # separately: Xarpus absorbing an exhumed's orb shows a purple heal splat
    # over him for the amount, and the heal itself is `npc_statheal`. Without a
    # splat there is no NPC_INFO hitmark block, and without that block the
    # encoder sends no HEADBAR either — so his overhead bar stayed dark for the
    # whole of phase one while the raid HUD tracked him correctly.
    "NPC_HITMARK": (11080, 2, 0, 0, 0),

    # p_stun(ticks) / p_stunned()(int) — OldSchool's stun as player state.
    #
    # There was no primitive for it. Content approximated with `%action_delay`,
    # an ordinary varp that only gates the scripts choosing to read it, so a
    # "stunned" player still walked and still attacked. A stun stops movement
    # and world interaction and deliberately leaves the inventory, equipment
    # and prayer book alone — see `stun_ticks` in torirs_server.h.
    #
    # `ticks <= 0` clears; otherwise the longer stun wins, as `npc_freeze` does.
    "P_STUN": (11081, 1, 0, 0, 0),
    "P_STUNNED": (11082, 0, 0, 1, 0),

    # map_canstep(coord, dx, dz)(boolean) — can a size-1 actor on `coord` take
    # one step by (dx, dz)?
    #
    # `map_blocked` answers "is that tile blocked", which cannot see a wall
    # between two open tiles nor the corner rule on a diagonal. Anything
    # resolving where a shove or a slide comes to rest needs the step question,
    # and approximating it with `map_blocked` pushes actors through walls.
    #
    # Terrain only: npcs and players are not collision here, which is what a
    # knockback wants.
    "MAP_CANSTEP": (11083, 3, 0, 1, 0),

    # map_instance_setlinger(int $handle, int $ticks) /
    # map_instance_linger(int $handle)(int) /
    # map_instance_setlingergroup(int $handle, int $group)
    #
    # How long a reservation survives once its linger group has been empty of
    # players — the engine's abandoned-encounter reclaim. Every alloc starts at
    # the 100-tick default; `setlinger(h, 0)` opts out and hands the lifetime
    # back to content. The getter exists so the [logout] backstop can tell a
    # lingering instance (leave the character standing in it for a resumable
    # login) from an opted-out one (teleport out and free, as it always did).
    # Groups make emptiness a raid-wide question: a ToA Nexus is legitimately
    # empty for the whole fight and must live as long as the room its party is
    # actually in.
    "MAP_INSTANCE_SETLINGER": (11084, 2, 0, 0, 0),
    "MAP_INSTANCE_LINGER": (11085, 1, 0, 1, 0),
    "MAP_INSTANCE_SETLINGERGROUP": (11086, 2, 0, 0, 0),

    # npc_setmaxhp(max) — the active npc's hitpoint POOL, not its current hp.
    #
    # Sets `base_hitpoints` and `max_hitpoints` together and clamps current
    # hitpoints into the new range, so `npc_basestat(hitpoints)` and the engine
    # agree on one number.
    #
    # It exists because a scaled raid boss has no way to say how big it is. The
    # config `hitpoints=` is authored at one scale (5-man for every boss in the
    # Theatre), and a party below that gets its real pool by SETTING current
    # hitpoints lower — which leaves the base, and therefore the engine, still
    # holding the 5-man figure. Two things read that base and get it wrong:
    # `npc_statheal` clamps a heal at 3500 for a Maiden whose party will only
    # ever see 2625, and the NPC_INFO HEADBAR encoder divides by it, so the
    # overhead bar drew 75% of the truth at every point of the fight including
    # full health. The raid HUD was right throughout because content tracks the
    # scaled maximum itself (`~tob_boss_hp_max_here`) — this is how that number
    # reaches the engine instead of living only in a content var.
    "NPC_SETMAXHP": (11087, 1, 0, 0, 0),

    # vessel_spawn(config, size_x, size_z, coord, angle)(int)
    #
    # The sailing hulls (docs/archive/2026-08/SAILING_PLAN.md S1). LostCity predates sailing by
    # two decades, so like the map-instance band above these are engine-only
    # commands: the engine gets the mechanism (a hull that turns, moves and
    # collides against water), content keeps the decisions (which boat, where,
    # how fast). `size_x`/`size_z` are the hull footprint in tiles — a config-72
    # reader is S3's; until then content states the footprint it authored.
    # `coord` is the tile the hull centers on; `angle` is yaw in 2048-space.
    # Returns the vessel handle, or 0 when the deck-instance pool is exhausted —
    # the same "check your handle" contract as map_instance_alloc.
    "VESSEL_SPAWN": (11088, 5, 0, 1, 0),

    # vessel_settarget(handle, coord)
    # Sail toward the center of a tile, re-deriving the 16-point heading every
    # tick; the hull parks on arrival or on a blocked step.
    "VESSEL_SETTARGET": (11089, 2, 0, 0, 0),

    # vessel_setheading(handle, heading)
    # Sail on a 16-point compass heading (0..15, heading*128 in angle space)
    # until told otherwise.
    "VESSEL_SETHEADING": (11090, 2, 0, 0, 0),

    # vessel_setspeed(handle, tier)
    # Speed tier 1..4 -> 64/128/192/256 fine units per tick (0.5..2 tiles).
    "VESSEL_SETSPEED": (11091, 2, 0, 0, 0),

    # vessel_pos(handle)(coord)
    # The tile the hull currently centers on, as a packed coord; coord 0 for a
    # dead handle — the same "nowhere" map_instance_coord answers with.
    "VESSEL_POS": (11092, 1, 0, 1, 0),

    # vessel_free(handle)
    # Release the hull and its deck instance.
    "VESSEL_FREE": (11093, 1, 0, 0, 0),

    # vessel_here()(int)
    # The handle of the vessel whose deck reservation contains the active
    # player's feet, or 0 ashore — the aboard test every deck-facility op
    # starts from.
    "VESSEL_HERE": (11094, 0, 0, 1, 0),

    # vessel_sails(handle, set)(int)
    # Hoist (1), furl (0) or toggle (-1) the sails — the launch model's sail
    # gate: a hull with sails set advances on its heading each tick. Returns
    # the resulting state so one op can both act and report.
    "VESSEL_SAILS": (11095, 2, 0, 1, 0),

    # vessel_facility(handle, slot, option)
    # Record which option a hull's facility slot holds (0 sail, 1 helm,
    # 2 hull; option is the 1-based pick into that column, 0 = empty). The
    # sidepanel's Facilities tab renders exactly this.
    "VESSEL_FACILITY": (11102, 3, 0, 0, 0),

    # Authoritative helm throttle: toggle, lower/reverse, raise, or stop.
    "VESSEL_CONTROL": (11103, 2, 0, 1, 0),
    # Resolve the owning captain's persistent, per-boat cargo inventory.
    "VESSEL_CARGO": (11104, 1, 0, 2, 0),
    # Transfer slot contents between a rider and the captain cargo, safely bounded.
    "VESSEL_CARGO_TRANSFER": (11105, 5, 0, 1, 0),
    # vessel_furnish(int $handle)(int $status, int $config, int $slot, coord $base, coord $src)
    #
    # The engine half of furnishing a spawned hull: the owned-boat slot, the
    # deck terrain, the instance. $status 0 is refused; otherwise content's
    # half runs next, [proc,sailing_deck_furnished] with these five (through
    # ~sailing_furnish). It ran those procs itself, inside this command.
    "VESSEL_FURNISH": (11106, 1, 0, 5, 0),
    "VESSEL_INFO": (11107, 1, 0, 2, 0),
    "VESSEL_GETFACILITY": (11108, 2, 0, 1, 0),
    # Set/read native hull stats; value -1 is a query.
    "VESSEL_STAT": (11109, 3, 0, 1, 0),
    "VESSEL_OWNED": (11110, 1, 0, 1, 0),
    "VESSEL_RECOVER": (11111, 2, 0, 1, 0),
    "VESSEL_SLOT": (11112, 2, 0, 1, 0),
    # Project a verified vessel deck tile into its current root-world position.
    "VESSEL_PROJECT": (11113, 2, 0, 1, 0),
    # vessel_berth(handle, coord, angle)(boolean)
    # Stand an unoccupied owned hull in a DRY berth: centred on that tile at
    # that angle, with no ocean test -- the Shipyard holds a visiting boat in a
    # walled basin whose water is scenery, which vessel_recover's clear-ocean
    # search would never pick. False for a dead/foreign handle or a rider aboard.
    "VESSEL_BERTH": (11129, 3, 0, 1, 0),

    # vessel_hp(handle)(int)
    # The hull's integrity, and its maximum as the second return — the pair
    # the sailing sidepanel's bar shows. 0,0 for a dead handle.
    "VESSEL_HP": (11100, 1, 0, 2, 0),

    # vessel_damage(handle, amount)(int)
    # Take `amount` off the hull (negative repairs), clamped to 0..max, and
    # answer the resulting integrity. Content owns what costs what.
    "VESSEL_DAMAGE": (11101, 2, 0, 1, 0),

    # vessel_nearest(coord, range)(int)
    # The live hull nearest that coord within `range` tiles, or 0 — the "is
    # there a boat at this dock?" question a gangplank asks.
    "VESSEL_NEAREST": (11097, 2, 0, 1, 0),

    # vessel_board(handle)(boolean)
    # Stand the active player on that hull's deck (its walkable plane, the
    # deck box's centre). False for a hull with no built deck.
    "VESSEL_BOARD": (11098, 1, 0, 1, 0),

    # vessel_disembark()(boolean)
    # Put an aboard player ashore on the nearest walkable ground beside the
    # hull. False when there is none — a boat at sea has no shore.
    "VESSEL_DISEMBARK": (11099, 0, 0, 1, 0),

    # vessel_helm(handle)(int)
    # Put the active player at the hull's helm (handle 0, or the helm they
    # already hold, releases it). While helming, ground clicks steer and the
    # speed/sails ops act on this hull — the state `::helm` toggles. Returns
    # 1 engaged, 0 released.
    "VESSEL_HELM": (11096, 1, 0, 1, 0),

    # ---- interface model pose (11114..11115) ------------------------------
    # The rev-230 IF_SETANGLE / IF_SETROTATESPEED packets. LostCity speaks
    # the 2004 IF1 protocol and has neither command (engine.rs2 and
    # ScriptOpcode.ts carry no angle/rotate op), so the wire half already
    # existed -- ToriRSServer_SendIfSetangle / _SendIfSetrotatespeed,
    # osrs239_encode_if_setangle (3rd/rsprot/packets/if_setangle.c) and the
    # client's UITree_ApplyModelAngle -- with no script able to send it.
    # Argument order follows this dialect's if_setposition: the component
    # first, then the values in the order the client's IF_SETANGLE handler
    # applies them.
    #
    # if_setangle(component, xan, yan, zoom)
    # Pose a type-6 model component: pitch, yaw (0..2047 client angle units)
    # and zoom. Between a Rock's schematic pieces are such models
    # (interfaces/dwarf_rock_schematics.if modelxan/modelyan/modelzoom).
    "IF_SETANGLE": (11114, 4, 0, 0, 0),

    # if_setrotatespeed(component, xspeed, yspeed)
    # Spin a model component continuously; 0,0 stops it.
    "IF_SETROTATESPEED": (11115, 3, 0, 0, 0),

    # ---- interface script triggers (11116) --------------------------------
    # last_trigger_int(int $index)(int)
    #
    # The typed values of the IF_SCRIPT_TRIGGER that started this
    # `[if_button1,...]` script, 0-based in the order the clientscript pushed
    # them. A rev-239 interface whose state lives client-side reports it with
    # `if_script_trigger(crc, component, child, values..., signature)` rather
    # than an op: the jigsaw (interface 922, torirs_jigsaw_piece_drop.cs2 /
    # torirs_jigsaw_piece_rot.cs2) sends piece, x, y and rotation on
    # `jigsaw:pieces`. torirs_server_world.c handle_if_script_trigger decodes
    # the routes it knows the signature of (the crc names it; the wire does
    # not carry it) and enters IF_BUTTON1 on the component with the child in
    # `last_slot`; this is the read side for everything after the child.
    # LostCity speaks the 2004 protocol and has no such packet, so there is no
    # reference name. An index past what the trigger carried aborts the
    # script: it is the content's bug, never a value to default.
    "LAST_TRIGGER_INT": (11116, 1, 0, 1, 0),

    # ---- the overhead bar's reserve, the HUD check, the absorb (11117..11119) -
    # npc_setheadbarreserve(reserve)
    # Hitpoints the active npc holds for LATER PHASES, which its overhead bar
    # (NPC_INFO HEADBAR) and the enemy health overlay do not count: they draw
    # (hitpoints - reserve) / (max - reserve). Verzik's three phase pools sit end
    # to end on one npc (tob_verzik.rs2 `~tob_verzik_fresh_pool`); in the game
    # each phase is its own npc with its own bar, so a bar over the stacked total
    # drew P1 at 2/3 full and disagreed with the room's HUD. 0 (the spawn value)
    # is "no reserve".
    "NPC_SETHEADBARRESERVE": (11117, 1, 0, 0, 0),

    # npc_hudbar_check(cur, max)
    # The room HUD is about to show cur/max for the active npc: the engine
    # compares it with the overhead bar it draws for that npc, writes a `hudbar`
    # tick log row with both fills, and prints a line when they differ by more
    # than one step of the bar. The raid gate turns the rows into a ledger row
    # (tools/quest_gate/gate.py `hudbar_check`). Pure observation.
    "NPC_HUDBAR_CHECK": (11118, 2, 0, 0, 0),

    # npc_die
    # The active npc dies NOW: hitpoints 0 with no hitsplat, its death sound and
    # animation this tick, then the corpse wait (`death_delay`) and the reap
    # every death ends in. The reference's `setHitpoints(0)` straight into
    # `sendDeath()`, for an npc that ends without being killed -- the Maiden's
    # Matomenos absorbed on reaching her (Zenyte `absorb()`). A killing blow
    # still goes through the queued death and `npc_arrivedelay`: an absorbed
    # crab, which stepped onto its tile the tick before, waited that extra tick
    # and was freed two ticks after Blert sees it gone (heal + 4 against
    # heal + 2; ROOM_SOLVERS.md 4.7.1).
    "NPC_DIE": (11119, 0, 0, 0, 0),

    # npc_maxhit_rolled(damage)
    # The active player's damage roll against the active npc just came up on
    # its own maximum, `damage`. The engine notes it and marks the hit carrying
    # that damage when it lands on this npc, which is what setting 279's max-hit
    # splat is sent for. Called by content's roll funnels
    # (`~player_npc_damage_roll`, `~player_npc_damage_range`,
    # `~fang_damage_roll`), the only code that knows the max of THIS roll -- a
    # spell's, a powered staff's, a special's, a scaled bow's. The encoder used
    # to compare the landed number with `%com_maxhit`, the melee/ranged max,
    # and so flagged coincidences and missed every other max. LostCity's 2004
    # protocol has no max-hit splat, so there is no reference name.
    "NPC_MAXHIT_ROLLED": (11120, 1, 0, 0, 0),

    # npc_findowned2()(boolean)
    # Resolve the active player's familiar into the secondary NPC context. A
    # targeted trigger can retain its primary target while `.npc_*` addresses
    # the familiar actor.
    "NPC_FINDOWNED2": (11031, 0, 0, 1, 0),

    # obj_add_private(coord, obj, count, duration, private_ticks)
    #
    # The familiar foragers create owner-only floor loot before it becomes
    # public.  OBJ_ADD cannot express that receiver window; assigning it to the
    # engine rather than publishing drops and trying to hide them in content
    # keeps the ownership check on every packet and take path.
    "OBJ_ADD_PRIVATE": (11032, 5, 0, 0, 0),

    # npc_defend
    #
    # The active npc's defend animation, sent on the attack tick and delayed to
    # the landing of the projectile sent at it this tick (0 for none). Its swing
    # queued this tick wins. docs/rsprox-analysis/combat/defend_timing.md.
    "NPC_DEFEND": (11131, 0, 0, 0, 0),

    # sound_area(synth $sound, int $delay, coord $coord, int $range)
    #
    # One SOUND_AREA zone packet at a tile, heard within `range` with the
    # client's own distance falloff - what Jagex sends for a boss's area noise
    # (docs/rsprox-analysis/tob/verzik.md). The content proc `~sound_area` used
    # to stand in for it by sending SYNTH_SOUND to each player in range, which
    # plays at full volume however far off the player stands.
    "SOUND_AREA": (11132, 4, 0, 0, 0),

    # sound_area_size(synth $sound, int $delay, coord $coord, int $range, int $size)
    #
    # sound_area with the packet's drop-off byte (`dropOffRange`, RSProx's
    # `size`): full volume within $size tiles, falling off to $range. The
    # Tormented Demon's summon sounds are range 7, size 5 (236 of 236 in 3312,
    # docs/rsprox-analysis/tormented_demons).
    "SOUND_AREA_SIZE": (11154, 5, 0, 0, 0),

    # sound_area_loops(synth $sound, int $loops, int $delay, coord $coord, int $range)
    #
    # sound_area with the packet's loop count: the Varrock Museum's display
    # cases loop their area sounds 2-4 times (RSProx 4340).
    "SOUND_AREA_LOOPS": (11284, 5, 0, 0, 0),

    # npc_projanim_pl / npc_projanim_npc / npc_projanim_map: projanim_pl /
    # projanim_npc / projanim_map with the ACTIVE NPC named as the projectile's
    # source (MAP_PROJANIM `sourceIndex`), same arguments. The client then
    # starts the shot from where that npc stands on the cycle it launches,
    # not from the tile the packet names (rev-239 class50.method940). Jagex
    # names a source for some npcs' shots and not others -- the Tormented
    # Demon's fireball, rib shard and bomb, Yama's, the Infernal Mage's
    # (tools/rsprox_tells.py `proj_source`) -- so it is the script's choice.
    "NPC_PROJANIM_PL": (11155, 9, 0, 0, 0),
    "NPC_PROJANIM_NPC": (11156, 9, 0, 0, 0),
    "NPC_PROJANIM_MAP": (11157, 9, 0, 0, 0),

    # spotanim_map_specific(spotanim $spotanim, coord $coord, int $height, int $delay)
    #
    # spotanim_map seen by the ACTIVE PLAYER alone: Jagex's MAP_ANIM_SPECIFIC
    # (rev 239 prot 90), a build-area tile with no zone header. The ToA Path of
    # Apmeken's sight warnings arrive this way (docs/rsprox-analysis/toa/
    # apmeken.md). A revision without the packet gets the zone MAP_ANIM
    # addressed to that player only (the zone event's receiver_pid).
    "SPOTANIM_MAP_SPECIFIC": (11158, 4, 0, 0, 0),

    # p_tint(int $start_cycle, int $end_cycle, int $hue, int $saturation,
    #        int $lightness, int $weight)
    #
    # The active player's PLAYER_INFO tinting block (PlayerTintingEncoder):
    # client cycles relative to arrival, then the HSL target and its weight
    # out of 128. A colour of -1 (255 on the wire) leaves that channel alone;
    # weight 0 clears. Recorded (ToA Apmeken corruption): set
    # (0, 600, 0, 6, 24, 112), cleared with (0, 0, 255, 255, 255, 0).
    "P_TINT": (11159, 6, 0, 0, 0),

    # p_faceangle(int $angle, boolean $instant)
    #
    # The active player turns to an angle (0 south, 512 west, 1024 north,
    # 1536 east): PLAYER_INFO's FACING block, angle kind (deob class64
    # method1691 kind 2; RSProx `[facing] angle=..[, instant=true]`). Raiders
    # land in a Fractured Archive room turned into it (`angle=512` / 1536,
    # nexus_plan.md §6). Rev 241's writer only.
    "P_FACEANGLE": (11280, 2, 0, 0, 0),

    # p_facereset
    #
    # The active player's FACING block, reset kind (RSProx `[facing]
    # type=reset`): whatever the player faced -- an angle, a square, an
    # entity -- is let go. Recorded where the engine's own rules give none:
    # Forgettable Tale's first hop into the tunnels after the secret cart's
    # ride, whose last step held an angle (4646 [2798], [2967]).
    "P_FACERESET": (11372, 0, 0, 0, 0),

    # if_resumebutton(component)
    #
    # Register `component` as the open page's resume button and send nothing.
    # if_addresumebutton does the same and also arms the component's events,
    # which Jagex does per page with the page's own range: -1..-1 on a
    # continue line, 1..N on the chatmenu's N options, 0..1 on an objbox,
    # 0..22 on the xp lamp (index 4300-4699, 1155 transcripts), and nothing at
    # all on the level-up box. A page that needs a range sends its own
    # if_setevents and registers with this.
    "IF_RESUMEBUTTON": (11373, 1, 0, 0, 0),

    # p_transparency(int $start_cycle, int $end_cycle, int $from, int $to,
    #                boolean $usestart)
    #
    # The active player's body fades from `$from` to `$to` (0 opaque .. 255
    # gone) between two client cycles after arrival: PLAYER_INFO's
    # TRANSPARENCY block (deob class81, flag 0x10000; class17.method328).
    # `$usestart` false starts the fade from the alpha shown now. The Ocellus
    # door: (30, 60, 0, 255, false) as the raider walks through, (0, 30, 255,
    # 0, false) on arrival (RSProx 4308 [1453], [1459]). Rev 241's writer only.
    "P_TRANSPARENCY": (11281, 5, 0, 0, 0),

    # p_dodgezone(seq $roll, seq $strafe, int $from, int $to, coord $sw, coord $ne)
    #
    # `p_dodgewindow` held only where the player stands: a move click handled
    # on a tick in [$from, $to] dodges if the player's tile is inside the
    # rectangle $sw..$ne (inclusive) as it is handled. A player holds up to
    # eight; `p_dodgewindow` with `$to` below `$from` closes them all.
    # Ezekiel's flying swords, a zone for each sword's path on its flight
    # tick (RSProx 4300..4315: 22/22 dodges in a path, none outside one).
    "P_DODGEZONE": (11282, 6, 0, 0, 0),

    # p_dodgetick()(int)
    #
    # The tick (map_clock) the active player's last dodge landed on, -1 for
    # none. A dodge lands as its click is handled, before the npcs and the
    # room ticks, so a hazard judged this tick asks `p_dodgetick = map_clock`.
    # Ezekiel gives back special attack energy for a dodge that clears a hit.
    "P_DODGETICK": (11283, 0, 0, 1, 0),

    # npc_tint(int $start_cycle, int $end_cycle, int $hue, int $saturation,
    #          int $lightness, int $weight)
    #
    # The active npc's NPC_INFO tinting block (NpcTintingEncoder, flag 0x100):
    # p_tint's six fields on an npc. Recorded (ToA Akkha's immunity, held by a
    # send every tick): (0, 600, 0, 0, 106, 40), cleared (0, 0, 255, 255, 255, 0).
    "NPC_TINT": (11162, 6, 0, 0, 0),

    # hitmark_bar(int $uid, hitsplat $self, hitsplat $other, int $amount,
    #             int $healthbar, int $fill)
    #
    # `hitmark` for a resource that is not hitpoints. The victim sees `$self`,
    # every other viewer `$other`, and the bar that rides with the splat is
    # `$healthbar` at `$fill` (the bar's own units), not the hitpoints bar.
    # Recorded (RSProx 3254/3262/732, Wintertodt's cold since the 23 April 2025
    # update): hitsplat 75 / 76 and healthbar 79 at 1 + warmth * 29 / 1000.
    "HITMARK_BAR": (11170, 6, 0, 0, 0),

    # npc_facedir(coord $coord)
    #
    # The active npc's persistent 8-way direction -- the spawn angle an
    # NPC_INFO add carries -- pointed at `$coord`, with no mask and no turn.
    # Recorded: each wint_fire is added facing its path, each pyromancer
    # facing the storm; a spawn row has no facing column.
    "NPC_FACEDIR": (11171, 1, 0, 0, 0),

    # npc_setblockwalk(int $blockwalk)
    #
    # The active npc's `blockwalk` from now on -- 0 none, 1 npc, 2 all, 3
    # player, the type's own field -- with its occupancy taken off the map at
    # the old mask and put back at the new one. The type's value is stamped at
    # spawn and kept through a change type; this is content changing it for a
    # mechanic: Verzik blocks raiders (2, all) while she throws her webs.
    "NPC_SETBLOCKWALK": (11172, 1, 0, 0, 0),

    # cam_moveto_cycles(coord $coord, int $height, int $cycles,
    #                   int $ignore_terrain, int $easing)
    # cam_rotateto_coordinate(coord $coord, int $height, int $cycles, int $easing)
    #
    # The eased, cycle-timed camera: CAM_MOVETO_CYCLES_V3 moves the eye to
    # `coord` at `height` over `cycles` client cycles on easing curve `easing`
    # (0 linear, 1 ease-in sine, 2 ease-out sine, ... RSProx
    # CameraEaseFunction); CAM_ROTATETO_COORDINATE_V3 turns the camera to face
    # `coord` the same way (0 cycles: at once). The Guthixian Archive's intro
    # cutscene opens on both (RSProx 4293 [174], [190]).
    "CAM_MOVETO_CYCLES": (11220, 5, 0, 0, 0),
    "CAM_ROTATETO_COORDINATE": (11221, 4, 0, 0, 0),

    # cam_unlock(boolean $unlock)
    #
    # CAM_UNLOCK: the client's camera pitch limits widened (true) or put back
    # (false) -- deob client.java `field758 = g1 == 1`, read by
    # class112.method3876/3877. Every recorded cutscene sends `false` on its
    # unlock tick, before the first cam_reset (RSProx 4286, the canoes; 4336,
    # all seven of Misthalin Mystery's scenes).
    "CAM_UNLOCK": (11285, 1, 0, 0, 0),

    # npc_approached(coord $coord)(boolean)
    #
    # The active npc's ranged reach to `$coord`, cast BACKWARDS from that tile
    # to the npc's footprint (ToriRSServer_NpcRangedApproached: LostCity's
    # PathingEntity.inApproachDistance, the engine's own ranged-npc check).
    # `lineofsight` is a 1x1 ray the other way. Recorded (RSProx, the Colosseum,
    # 2026-10-23): where the two disagree the backward cast decides whether a
    # due ranged monster fires -- 52 attacks against 4 holds (javelin, shaman).
    "NPC_APPROACHED": (11286, 1, 0, 1, 0),

    # projanim_map_raw / projanim_pl_raw / projanim_npc_raw: projanim_* with the
    # start and end heights in the raw units a rev 234+ MAP_PROJANIM_V2 carries
    # (the plain commands take raw / 4). Jagex's are not all multiples of 4:
    # RSProx, the Colosseum's shots 163 > 146, 172 > 146, 200 > 138, 300 > 50.
    "PROJANIM_MAP_RAW": (11287, 9, 0, 0, 0),
    "PROJANIM_PL_RAW": (11288, 9, 0, 0, 0),
    "PROJANIM_NPC_RAW": (11289, 9, 0, 0, 0),

    # p_headbar_clear(healthbar $bar)
    #
    # The active player's bar removed: PLAYER_INFO's HEADBARS entry with end
    # time 0x7FFF (RSProx `[headbar] id=0, removed=true`). Jagex sends it with
    # every death respawn and a cutscene's lock (Sol, index 3268 [13015]).
    "P_HEADBAR_CLEAR": (11290, 1, 0, 0, 0),

    # npc_setpassthru(boolean $passthru)
    #
    # The active npc's own steps from now on ignore entity occupancy, as
    # `moverestrict=passthru` does for a type, while its type keeps its own
    # restriction (indoors, ...). For a scripted walk Jagex sends through the
    # player: Sir Prysin to Silverlight's case and back (RSProx index 4375
    # [1126], [1152]: onto the player's tile both ways). Cleared by false and
    # by a respawn.
    "NPC_SETPASSTHRU": (11291, 1, 0, 0, 0),

    # adventure_log(int $kind, int $amount, string $label)
    #
    # One line of the active player's adventure log on the account site
    # (torirs_server_hiscoreslog.h): `kind` says what happened (1 = a quest
    # completed, `amount` its quest points, `label` its name). Content decides
    # what is worth a line; the engine only records it, and only on a world
    # whose accounts mean something (one that checks passwords).
    "ADVENTURE_LOG": (11292, 2, 1, 0, 0),

    # displayname_check(string $name)(int)
    #
    # May the active player take `name` as its display name? 0 available,
    # 1 taken (another account shows it, logs in with it or has set it),
    # 2 not a name (ToriRSServer_WorldDisplayNameCheck). Tutorial Island's
    # "Look up name" (tutorial_displayname, 558; RSProx index 4289 [18..20]).
    "DISPLAYNAME_CHECK": (11293, 0, 1, 1, 0),

    # displayname_set(string $name)(boolean)
    #
    # Give the active player the display name `name`: reserved for its
    # account under <saves>/names/, shown in the appearance block, the friend
    # service's key, written to the save at once. False, with nothing
    # changed, when the name is no longer available (4289 [24..26]).
    "DISPLAYNAME_SET": (11294, 0, 1, 1, 0),

    # worldmap_open
    #
    # Open the world map exactly as its minimap orb does
    # (torirs_server_worldmap.c): the marker, the floater mount and the key's
    # toggles on a desktop, and on a phone the switch to toplevel_display
    # around them. Content that shows a place on the map -- the quest
    # overview's "Show on Map" -- opens it with this, so every open, its close
    # and the marker's refresh clock are one path.
    "WORLDMAP_OPEN": (11295, 0, 0, 0, 0),

    # mes_typed(int $type, string $text)
    #
    # MESSAGE_GAME of an explicit type. Every dialogue page is echoed into the
    # chat history as type 114 ("Name|text"), every mesbox as 115 (RSProx 4293
    # [214], [147]); `mes` is type 0 and `mes_spam` 105.
    "MES_TYPED": (11222, 1, 1, 0, 0),

    # mes_from(int $type, string $name, string $text)
    #
    # The same, naming the player the line is about: the client drops it when that
    # player is ignored, hides it by the trade filter, and offers "Accept trade" on it.
    # A trade request is type 101 (RSProx 3038 [288], `type=tradereq, name=`).
    "MES_FROM": (11390, 1, 2, 0, 0),

    # p_runblock(int $ticks, string $text)
    #
    # The active player walks, whatever the run orb or a temporary run says,
    # for `$ticks`, and the first route that would have run is answered with
    # `$text` once. The Archive Guardian's mushrooms make a raider drowsy for
    # 17 ticks ("You're too drowsy to run!", RSProx 4297 [455..472]).
    "P_RUNBLOCK": (11223, 1, 1, 0, 0),

    # loc_add_opflags(coord $coord, loc $loc, int $angle, locshape $shape, int $duration, int $opflags)
    #
    # `loc_add` with LOC_ADD_CHANGE_V2's opFlags given: bit 0 shows op1 ...
    # bit 4 op5, the rest hidden; the loctype's own labels. The Fractured
    # Archive's exit is re-added with 0 while its room fights (`opflags=0b0`,
    # RSProx 4297 [131]) and with 1 when the guardian dies (4294 [1431]).
    "LOC_ADD_OPFLAGS": (11224, 6, 0, 0, 0),

    # npc_transparency(int $start_cycle, int $end_cycle, int $from, int $to)
    #
    # The active npc's rev-241 NPC_INFO transparency block (flag 0x8000): it
    # fades from `$from` to `$to` (0 opaque .. 255 gone) between the two
    # client cycles after arrival. The Fractured Archive fades almost every
    # npc in or out with it: (0, 30, 255, 0) on an add, (210, 270, 0, 255)
    # on Ezekiel's death (RSProx 4301 [42], [263]).
    "NPC_TRANSPARENCY": (11225, 4, 0, 0, 0),

    # npc_headbar_timed(healthbar $bar, int $startfill, int $endfill, int $endtime)
    #
    # One headbar on the active npc that the client runs itself: `$startfill`
    # at arrival sliding to `$endfill` over `$endtime` client cycles, in the
    # bar's own width units. Ezekiel's Animated Swords show their 13-tick
    # charge this way: healthbar 87, 60 -> 0 over 390 (RSProx 4301 [81]).
    "NPC_HEADBAR_TIMED": (11226, 4, 0, 0, 0),

    # npc_faceangle(int $angle, boolean $instant)
    #
    # The active npc turned to an angle on the wire: the FACING block's angle
    # kind, `[facing] angle=..[, instant=true]`. Ocellus turns a quarter each
    # beat at the arena's middle (RSProx 4301 [994..1018]); `npc_facedir` is
    # only the spawn direction and sends nothing.
    "NPC_FACEANGLE": (11227, 2, 0, 0, 0),

    # npc_facereset
    #
    # The active npc's facing cleared on the wire, `[facing] type=reset`
    # (Ocellus as each phase-1 walk starts, RSProx 4301 [917], [949]).
    "NPC_FACERESET": (11228, 0, 0, 0, 0),

    # npc_basready(seq $seq)
    #
    # The active npc's stance set replaced on the wire, its ready anim `$seq`
    # and every other stance its type's own: the rev-241 NPC_INFO BAS_CHANGE
    # block (flag 0x400000, `[bas] ready=..`). Held, and sent again to an
    # observer the npc comes into view of, until `npc_basreset`. The Archive
    # Guardian takes `ground_idle01` the tick after each landing (RSProx 4297
    # [239], [502], [971]; every landing of ten sessions at L+1).
    "NPC_BASREADY": (11260, 1, 0, 0, 0),

    # npc_basreset
    #
    # The active npc's stance set back to its type's own: an empty BAS_CHANGE
    # (`[bas]`), as the Guardian lifts (4297 [536], [1005]).
    "NPC_BASRESET": (11261, 0, 0, 0, 0),

    # npc_scriptedproj_pl(coord $from, player_uid $to, spotanim $spotanim,
    #     int $fromHeight, int $toHeight, int $delay, int $duration,
    #     int $curve_h, int $curve_a, int $curve_t)
    #
    # A rev-241 SCRIPTEDPROJ_ADD from the active npc to a player: the flight
    # is not an arc but three clientscripts the client runs every cycle on the
    # progress (0..65535) -- `$curve_h` sideways, `$curve_a` up, `$curve_t`
    # along -- deob class56.method1439. Heights are raw (not x4). Ocellus's
    # strike, "Embrace... annihilation...", is 10024/10018/10017 (RSProx 4301
    # [1140]).
    "NPC_SCRIPTEDPROJ_PL": (11262, 10, 0, 0, 0),

    # npc_telejump(coord $coord)
    #
    # `npc_tele` that never glides: the npc removed and re-added on the tile in
    # one packet with the jump bit (`telejump`), however short the move.
    # Ezekiel's two-tile leap beside the cage (RSProx 4301 [204], 4300 [1068]).
    "NPC_TELEJUMP": (11263, 1, 0, 0, 0),

    # npc_basturn(seq $left, seq $right)
    #
    # The turn anims of the BAS_CHANGE block, beside `npc_basready` and held
    # with it until `npc_basreset` (`[bas] turnleft=.., turnright=..`): Ezekiel
    # weakened (RSProx 4301 [95], 4314 [563]).
    "NPC_BASTURN": (11264, 2, 0, 0, 0),

    # npc_teleslide(coord $coord)
    #
    # The npc removed and re-added on the tile with the jump bit clear
    # (`[teleport]`, a set bit being `[telejump]`): the client moves the npc it
    # has rather than placing it. Ezekiel's sword flights (RSProx 4301 [95]).
    "NPC_TELESLIDE": (11265, 1, 0, 0, 0),

    # npc_baswalk(seq $seq)
    #
    # The walk anim of the BAS_CHANGE block, beside `npc_basready` and held
    # with it until `npc_basreset` (`[bas] walk=.., ready=..`): the finale's
    # side swords, which never walk (RSProx 4301 [212], 4300 [1076]).
    "NPC_BASWALK": (11266, 1, 0, 0, 0),

    # npc_bodyhide
    #
    # The body customisation with one model, -1: the npc drawn as nothing
    # until `npc_bodymodel(-1)` resets it (`[body_customisation] [model]
    # id=-1`): Ezekiel's death sword, hidden as he dies (RSProx 4301 [263]).
    "NPC_BODYHIDE": (11267, 0, 0, 0, 0),

    # npc_setlevel(int $level)
    #
    # The active npc's drawn combat level, NPC_INFO's LEVEL_CHANGE now and on
    # every re-add (a party-scaled boss, RSProx 4297..4308).
    "NPC_SETLEVEL": (11229, 1, 0, 0, 0),

    # npc_facewalktype(int $type)
    #
    # The walk type the active npc's FACING blocks carry: 0 cancel-on-walk,
    # 1 turn-on-walk (the Smorks, RSProx 4308 [532..]).
    "NPC_FACEWALKTYPE": (11230, 1, 0, 0, 0),

    # npc_facesquareinstant(coord $coord)
    #
    # npc_facesquare with the client snapping to the tile instead of turning,
    # `[facing] coord=..., instant=true` (Xarth's corpses as they rise,
    # RSProx 4301 [748]).
    "NPC_FACESQUAREINSTANT": (11231, 1, 0, 0, 0),

    # npc_facenpc(npc_uid $uid)
    #
    # The active npc faces another npc, held until a mode or a face reset
    # replaces it, `[facing] npc` (Xarth's corpses walking to him, RSProx 4301
    # [749]). No fight: npc_attacknpc is the one that fights.
    "NPC_FACENPC": (11232, 1, 0, 0, 0),

    # npc_faceplayer
    #
    # The active npc faces the active player on this tick's NPC_INFO. A mode
    # set from a player-phase script latches on the next npc phase; Xarth turns
    # to his raider on the very tick of the bar and of each attack (RSProx
    # 4301 [636], [642]), so the face goes now and the mode holds it.
    "NPC_FACEPLAYER": (11233, 0, 0, 0, 0),

    # npc_faceplayerinstant
    #
    # npc_faceplayer with the client snapping to the player instead of
    # turning, `[facing] player=..., instant=true`, sent even when the latch
    # already names that player (Moia on every blink, 24/24, RSProx 4314/4315).
    "NPC_FACEPLAYERINSTANT": (11234, 0, 0, 0, 0),

    # p_dodgewindow(seq $roll, seq $strafe, int $from, int $to)
    #
    # The active player dodges instead of walking: a move click handled on a
    # tick in [$from, $to] (map_clock) takes up to three steps of its route at
    # once as an exact move -- `$roll` over 15 cycles for two or three tiles,
    # `$strafe` over 8 for one -- and the rest of the route walks on from the
    # next tick. The Blood Moon Rises' Drakan combo and the Fractured
    # Archive's Ezekiel (RSProx 4262, 4300..4315). `$to` below `$from` closes it.
    "P_DODGEWINDOW": (11235, 4, 0, 0, 0),

    # spotanim_npc_slot_loop(spotanim $spotanim, int $height, int $delay, int $slot)
    #
    # spotanim_npc_slot with rev 241's loop byte set: the client replays the
    # graphic until the slot is sent again (Moia's binders' empower glow,
    # `loop=true`, RSProx 4314/4315).
    "SPOTANIM_NPC_SLOT_LOOP": (11236, 4, 0, 0, 0),

    # npc_setbasestat(npc_stat $stat, int $level)
    #
    # The active npc's BASE level in one non-hitpoint stat until it dies or
    # changes type (`ToriRSServerNpc.base_level`); npc_basestat, npc_stat and
    # every heal/drain/boost clamp follow it. Chambers of Xeric scaling: a
    # monster's levels are a function of the party, set when the raid starts,
    # and a boost would decay back to the authored level. Hitpoints refuse --
    # their base is the pool, npc_setmaxhp's.
    "NPC_SETBASESTAT": (11180, 2, 0, 0, 0),

    # loc_add_revert(coord $coord, loc $loc, int $angle, locshape $shape,
    #                int $duration, loc $revert, int $revert_angle)
    #
    # loc_add whose timer ends on a REPLACEMENT loc instead of a removal: after
    # $duration ticks $revert stands on the tile (same shape, $revert_angle).
    # Jagex ends a timed ToA venom pool with loc_add_change of
    # invisible_type8_nonblocking (shape 10, rotation 0), not a loc_del.
    "LOC_ADD_REVERT": (11160, 7, 0, 0, 0),

    # loc_lifetime(coord $coord, locshape $shape)(int)
    #
    # The ticks left before the tile's timed loc (a loc_add / loc_del / loc_change
    # with a duration) reverts; 0 when nothing on the tile is timed. The timer IS
    # the state of a Forester's Campfire: tending re-adds the loc with a longer
    # duration (up to 300), Check reads the tier from what is left, and the tile's
    # one lifecycle (WorldLocRevertQueue) puts back what was there before -- a
    # permanent fire, or nothing.
    "LOC_LIFETIME": (11375, 2, 0, 1, 0),

    # loc_setlifetime(coord $coord, locshape $shape, int $ticks)
    #
    # Moves the tile's pending revert to $ticks from now and sends nothing: the
    # loc on the tile does not change, so no client needs a packet (Jagex sends
    # none per log tended -- RSProx index 4405 [166..255], eight logs, no
    # loc_add_change). A tile with no timed loc is a contract violation.
    "LOC_SETLIFETIME": (11376, 3, 0, 0, 0),

    # vessel_restore_owned(int $handle)(boolean)
    #
    # A reconstructed owned hull takes back what its owner's save holds: HP,
    # name, anchor, the motes and each facility's resources. True when the save
    # held this hull -- the facilities then need their appearances redrawn
    # (~sailing_facilities_restore), which content does; the engine used to run
    # that proc from in here.
    "VESSEL_RESTORE_OWNED": (11377, 1, 0, 1, 0),

    # npc_routeapproach(coord $coord)
    #
    # npc_approach routed with the real route finder over the npc's WHOLE
    # footprint (the BFS players walk, with a mover size): a 5x5 Ba-Ba walks
    # AROUND a 3x3 blocking loc to stand beside the tile, where the naive
    # line stops against it. The route becomes the npc's waypoints, drained
    # at its own move speed. No route, no move.
    "NPC_ROUTEAPPROACH": (11161, 1, 0, 0, 0),

    # midi_hold(int $ticks)
    #
    # Region music starts no track for the next $ticks ticks: a scripted
    # sequence that owns the music (the Inferno's jump-in, silent from the
    # landing until its own midi_song) keeps the region's track from starting
    # under it. 0 releases a hold.
    "MIDI_HOLD": (11133, 1, 0, 0, 0),

    # midi_song_here()
    #
    # The track of where the active player stands starts now, cut (fades
    # 0/0/0/0), and any midi_hold is released: what Jagex sends as a scene's
    # last card is shut and the player is free again (RSProx index 4563 [5182]
    # Find My Way, 4565 [1626] Anywhere). Where the scene left the player in
    # another music area than the one last heard, the region's own send
    # (0/60/60/0) follows on the same tick (4562 [3863]: Island Life twice).
    # A square with no track sends nothing.
    "MIDI_SONG_HERE": (11137, 0, 0, 0, 0),

    # world_event(string $name)(boolean)
    #
    # Whether the named world event is switched on (srv->world_events): holiday
    # content ships in every pack and asks this before it does anything. Set
    # from TORIRSSERVER_EVENTS at boot and by world_event_set. Needs no active
    # entity.
    "WORLD_EVENT": (11138, 0, 1, 1, 0),

    # world_event_set(string $name, boolean $on)
    #
    # Switch a world event for the whole world, now. The static spawn roster is
    # re-run on the spot, so `.spawn` rows under `==== NPC event=<name> ====`
    # stand up or go on this tick. Who may switch it is content's question
    # (the `::event` cheat asks staffmodlevel).
    "WORLD_EVENT_SET": (11139, 1, 1, 0, 0),

    # spotanim_npc_slot(spotanim $spot, int $height, int $delay, int $slot)
    #
    # `spotanim_npc` into one of the rev-239 npc's numbered graphic slots: the
    # npc wears one graphic per slot, and a send replaces only its own. A
    # Tormented Demon's shield loop (slot 4) under its attack graphics (slot 2)
    # and its accuracy debuff (slot 5); docs/rsprox-analysis/tormented_demons.
    "SPOTANIM_NPC_SLOT": (11134, 4, 0, 0, 0),

    # spotanim_pl_slot(spotanim $spot, int $height, int $delay, int $slot)
    #
    # `spotanim_pl` into one of the rev-239 player's numbered graphic slots,
    # replacing only that slot's. Jagex sends a ranged launch graphic in slot 1
    # and the ToA Kephri dung marker in slot 0 on one tick; both draw
    # (docs/rsprox-analysis/toa/kephri.md). Numbered clear of the running
    # 111xx block so two sessions adding commands do not collide.
    "SPOTANIM_PL_SLOT": (11210, 4, 0, 0, 0),

    # npc_headicon(int $slot, int $group, int $index)
    #
    # Headicon customisation: overhead slot `slot` draws frame `index` of
    # sprite group `group` instead of the type's icon; group -1 clears it. A
    # Tormented Demon's protection prayer is this, on its one type.
    "NPC_HEADICON": (11135, 3, 0, 0, 0),

    # npc_bodymodel(int $model)
    #
    # Body customisation with one model, drawn in place of the type's models;
    # -1 resets. A defenceless Tormented Demon loses its flames this way.
    "NPC_BODYMODEL": (11136, 1, 0, 0, 0),

    # hidenpcops(boolean $hidden) / hidelocops / hideobjops
    #
    # The active player's world menu offers only Examine for that kind while
    # set: HIDENPCOPS / HIDELOCOPS / HIDEOBJOPS, one boolean byte each (RSProt
    # HideNpcOpsEncoder and twins). A cutscene's frame sends all three
    # (RSProx recording 96, the Sleeping Giants foundry reveal).
    "HIDENPCOPS": (11150, 1, 0, 0, 0),
    "HIDELOCOPS": (11151, 1, 0, 0, 0),
    "HIDEOBJOPS": (11152, 1, 0, 0, 0),

    # npc_approach(coord $coord)
    #
    # The active npc walks to stand beside $coord (its whole footprint edge-on,
    # never a corner) the way the engine's own pursuit does: the reference's
    # naive path (findNaivePath, then a step: diagonal, else X, else Z). An
    # npc that closes to melee from a script needs this rather than npc_walk
    # at the tile, whose line differs for a big npc -- and the line is what
    # corner-traps a Skeletal Mystic on a rock (docs/rsprox-analysis/cox/mystics.md).
    "NPC_APPROACH": (11153, 1, 0, 0, 0),

    # npc_setops(int $shown)
    #
    # Which of the active npc's five right-click options its menu offers, as a
    # mask (bit 0 = op1; 31 = the type's own menu, 0 = none). NPC_INFO's
    # visible-ops block, persistent like a transformation. The engine already
    # hides all five when a death starts and restores them on a transform, as
    # Jagex does; this is content's own say (docs/rsprox-analysis/tob/nylocas.md).
    "NPC_SETOPS": (11140, 1, 0, 0, 0),

    # mes_spam(string $text)
    #
    # `mes` as the filterable kind (MESSAGE_GAME type 105, which the chatbox's
    # "Game: Filtered" hides). Jagex sends routine lines this way: potion
    # doses, eating, Vasilias' wrong-style "absorbed" line
    # (docs/rsprox-analysis/tob/nylocas.md). `mes` is always type 0.
    "MES_SPAM": (11141, 0, 1, 0, 0),

    # midi_song_envelope(int $id, int $out_delay, int $out_speed, int $in_delay, int $in_speed)
    #
    # `midi_song` with the MIDI_SONG_V2 envelope stated (client cycles), where
    # `midi_song` always sends script9630's default 0/60/60/0. Jagex sends some
    # songs with no ramp at all - a ToB room's completion song 147 and the room
    # track after it, 0/0/0/0 in every recording (docs/rsprox-analysis/tob/maiden.md).
    "MIDI_SONG_ENVELOPE": (11142, 5, 0, 0, 0),

    # npc_setdeathtype(npc $type)
    #
    # The type the active npc becomes on the tick its death starts - the
    # killing hit - a tick before `[ai_queue3]` can run; null clears it. The
    # death keeps the identity it started with: `[ai_queue3]`, loot credit and
    # the corpse wait are the old type's. Jagex's Maiden is in her first dying
    # form on her killing hit's tick (docs/rsprox-analysis/tob/maiden.md).
    "NPC_SETDEATHTYPE": (11143, 1, 0, 0, 0),

    # npc_setdeathanimnow(boolean $now)
    #
    # The active npc's death animation plays on the killing hit's own tick, as
    # Jagex sends the Pestilent Bloat's (docs/rsprox-analysis/tob/bloat.md),
    # rather than at the engine's death step a tick later.
    "NPC_SETDEATHANIMNOW": (11144, 1, 0, 0, 0),

    # npc_exactmove(coord $start, coord $end, int $start_cycle, int $end_cycle, int $direction)
    #
    # NPC_INFO's EXACT_MOVE block on the active npc (rev 239): drawn sliding
    # from start to end over the two client cycles. It does not move the npc;
    # Jagex rolls Zebak's jugs and Ba-Ba's boulders with an `npc_tele` and this
    # in the same tick (docs/rsprox-analysis/toa/zebak.md).
    "NPC_EXACTMOVE": (11145, 5, 0, 0, 0),

    # npc_headbar_from(int $hp)
    #
    # A bar-only update on the active npc when its drawn fill differs from the
    # fill $hp drew: the hitpoints a script just took away with npc_statheal
    # (which sends no bar on a loss). Jagex's lux grub drain sends its bar
    # each time the drawn step falls, ~4.2 ticks a step at 1 hp a tick, and
    # its sting's drop to 56% (docs/rsprox-analysis/cox/vespula.md).
    "NPC_HEADBAR_FROM": (11146, 1, 0, 0, 0),

    # hpbar_hud_npc(npc_uid $npc)
    #
    # The active player's health overlay (`hpbar_hud`) shows this npc for as
    # long as it lives, ahead of their combat target; -1 hands the overlay back
    # to combat. Jagex's Path of Crondis keeps the palm's water on every
    # raider's overlay from the start of the room, through their fights with
    # the crocodiles (docs/rsprox-analysis/toa/crondis.md).
    "HPBAR_HUD_NPC": (11147, 1, 0, 0, 0),

    # obj_ironman_blocked()(boolean)
    #
    # Would the ironman rule refuse the active player the active obj: they are
    # on an iron account and it is another player's drop, or loot from a kill
    # several players were credited with. Ownership is engine state on the
    # ground obj (who dropped it, whose kill it came from) that outlives the
    # private window, and content has no other way to read it. `obj_takeitem`
    # aborts on the same answer, so content asks first to say why.
    "OBJ_IRONMAN_BLOCKED": (11130, 0, 0, 1, 0),

    # npc_poison(int $severity)
    #
    # Apply an owner-attributed poison timer to the active NPC. The reference
    # keeps this in an entity timer: it replaces a weaker timer, carries its
    # attacker for credit, and ticks every 30 game ticks. This host has no NPC
    # varn/timer namespace for content to express that state.
    "NPC_POISON": (11033, 1, 0, 0, 0),

    # npc_venom()
    #
    # Envenom the active NPC, credited to the active player: 6 on the first hit
    # 30 ticks later, 2 more each hit to 20, and never wearing off (wiki Venom).
    # It shares npc_poison's entity timer -- an npc carries one or the other --
    # and leaves an npc that is already envenomed alone. Immunity is content's
    # question (`param=venom_immune`), as poison's is. Numbered clear of the
    # running 111xx block so two sessions adding commands do not collide.
    "NPC_VENOM": (11200, 0, 0, 0, 0),

    # ---- npcs fighting things (11034..11036) -----------------------------
    #
    # npc_attacknpc(npc_uid $target)
    # npc_attackplayer()
    # npc_hastarget()(boolean)
    #
    # An npc's combat target is engine state — it decides facing, pathing, the
    # attack clock and which trigger fires — and content had no way to read or
    # write it. Two consequences, both of which this tree hit:
    #
    #   * a monster could only ever be made to fight a *player*, because the
    #     target was a pid. An encounter whose monsters attack scenery (the
    #     Inferno's adds and the Ancestral Glyph) had to drive the fight from
    #     `[ai_timer]` and carry its own clock, facing and reach beside the
    #     engine's, which is two combat systems racing each other on one npc.
    #   * "and now fight this player normally" could only be spelled
    #     `npc_setmode(applayer2)`, which fires one AP handler and falls back to
    #     `none`, so content had to re-arm it every single tick.
    #
    # `npc_attacknpc` fires `[ai_opnpc2,<attacker>]` with the target armed as
    # the secondary npc. NPC_FINDCOMBAT is the same question asked from the
    # player's end.
    "NPC_ATTACKNPC": (11034, 1, 0, 0, 0),
    "NPC_ATTACKPLAYER": (11035, 0, 0, 0, 0),
    "NPC_HASTARGET": (11036, 0, 0, 1, 0),

    # npc_attackdelay(int $ticks)
    #
    # "My next swing is N ticks away" — the combat attack clock, which content
    # could not reach. The only word it had for a cadence was `npc_delay`, and
    # that means something else: `Npc.isValid()` goes false for the whole turn,
    # so the npc runs no timers, no modes and — the part that bites — no QUEUE.
    #
    # In this tree an npc's queue is where every hit the player lands arrives
    # (`npc_queue(2, $damage, 0)`), so a monster that paced itself on
    # `npc_delay(4)` took one turn in five and its hitsplats were 0-4 ticks late
    # and bunched four-to-a-tick past the client's hitmark ceiling. 51 sites in
    # 13 boss files did exactly that, because there was no other way to say it.
    #
    # The distinction is real and worth two commands: `npc_delay` is "I am
    # running a scripted sequence, leave me alone", `npc_attackdelay` is "my
    # weapon is on cooldown". Only the first should stop damage landing.
    "NPC_ATTACKDELAY": (11037, 1, 0, 0, 0),

    # last_subop()(int)
    #
    # Which entry of an obj's `subaction=<op>,<slot>,<name>` Rub-style submenu
    # was clicked (Giantsoul amulet's "Bryophyta"/"Obor"/"Branda and Eldric",
    # Xeric's talisman's five Kourend destinations, and others) — the same
    # "an index selecting among sub-options had no path into a script" shape
    # IF_BUTTON1..10 above already describes for a component's op index, just
    # for a submenu's slot index instead.
    #
    # The wire already carries it (wire_if_inbound.c decodes
    # `button.subop`) and torirs_server_world.c already stores it
    # (`player->last_subop`), same as `last_slot`/`last_item` — this command
    # is only the missing read side. LostCity's reference predates rev-239's
    # Rub submenu convention entirely: ScriptOpcode.ts has no subop/subaction
    # entry to port (checked directly, not assumed), so — like the map-
    # instance band above — there is no reference name and no reference
    # signature, which is exactly why this sits in the EXTRA band.
    "LAST_SUBOP": (11039, 0, 0, 1, 0),

    # ---- a helper joining its owner's fight (11040..11041) ----------------
    #
    # npc_combatplayer()(boolean)
    # combat_assist_singles()(boolean)
    #
    # NPC_FINDCOMBAT answers "who is the player fighting". These two answer the
    # other half of the same question, and a summoned helper needs both.
    #
    # `npc_combatplayer` is the npc's own side: is the ACTIVE npc's combat
    # target the ACTIVE player? Those are not the same question in single-way
    # combat, where a player can be swinging at something that has turned on
    # somebody else, and the difference is the whole of the rule OldSchool's
    # thralls follow — a thrall attacks its owner's target and never generates
    # aggression of its own, so it may only ever join a fight its owner is
    # already in. Content could ask the player's side and not the npc's, so
    # "the fight I am joining is my owner's" was not expressible.
    #
    # `combat_assist_singles` is the server policy flag those helpers are gated
    # on: may a player's helper swing in a single-way area at all. It is engine
    # state rather than a content constant because it is a server-operator
    # decision — one live world may run pre-EoC-faithful (multiway only) and
    # another may run the thrall rule — and a content constant can only be
    # answered by rebuilding both script packs.
    "NPC_COMBATPLAYER": (11040, 0, 0, 1, 0),
    "COMBAT_ASSIST_SINGLES": (11041, 0, 0, 1, 0),

    # ambientsound(int $soundscape)
    #
    # The region's background bed: `AMBIENTSOUND_START` when the argument is
    # >= 0, `AMBIENTSOUND_STOP` when it is negative. The id names a config
    # group-15 soundscape record — a set of continuous loops plus timed random
    # sets — not a sound effect, so this is not a spelling of `sound_synth`.
    #
    # The reference has no such command because at its revision the type does
    # not exist (group 15 is an OldSchool 231+ addition). But a place whose
    # ambience is carried some *other* way still has to be able to say so, and
    # the QBD arena is exactly that place: it is a foreign rev-727 region whose
    # cave noise comes entirely from loc ambient emitters on its own scenery,
    # so an OldSchool bed underneath it is a second, wrong soundscape playing
    # over the authored one.
    #
    # `midi_song` is the model, down to -1 meaning stop, because the two
    # answer the same question about the same square.
    "AMBIENTSOUND": (11038, 1, 0, 0, 0),

    # Friends chat: the active player's own channel, as the chat-channel setup
    # panel (interface 94) reads and changes it. The channel itself is the
    # engine's (src/torirsserver/torirs_server_friendchat.h): it outlives the
    # owner's session and answers joins from other players, so content asks it
    # rather than keeping a copy in varps. Ranks are the wire's (-1 anyone, 0
    # friends, 1..6 Recruit..General, 7 only the owner).
    #
    # The setters return what the change did, for content to word: 0 nothing
    # to say, 1 a 100-tick window opened ("Changes will take effect on your
    # friends channel in the next 60 seconds."), 2 the channel was enabled now
    # (RSProx index 753 [25], [75], [753]).
    #
    # friendchat_prefix()(string) -- "Test Fc Name", "" if never set
    "FRIENDCHAT_PREFIX": (11360, 0, 0, 0, 1),
    # friendchat_enabled()(int)
    "FRIENDCHAT_ENABLED": (11361, 0, 0, 1, 0),
    # friendchat_enterrank()(int), friendchat_talkrank()(int), friendchat_kickrank()(int)
    "FRIENDCHAT_ENTERRANK": (11362, 0, 0, 1, 0),
    "FRIENDCHAT_TALKRANK": (11363, 0, 0, 1, 0),
    "FRIENDCHAT_KICKRANK": (11364, 0, 0, 1, 0),
    # friendchat_setenterrank(int)(int), friendchat_settalkrank(int)(int),
    # friendchat_setkickrank(int)(int)
    "FRIENDCHAT_SETENTERRANK": (11365, 1, 0, 1, 0),
    "FRIENDCHAT_SETTALKRANK": (11366, 1, 0, 1, 0),
    "FRIENDCHAT_SETKICKRANK": (11367, 1, 0, 1, 0),
    # friendchat_setprefix(string)(int) -- also enables the channel
    "FRIENDCHAT_SETPREFIX": (11368, 0, 1, 1, 0),
    # friendchat_disable()(int)
    "FRIENDCHAT_DISABLE": (11369, 0, 0, 1, 0),
    # friendchat_rejoinname()(string) -- the owner whose channel the player
    # was in at logout ("" for none), for clientscript chatchannel_login
    "FRIENDCHAT_REJOINNAME": (11370, 0, 0, 0, 1),
    # friendchat_current()(string) -- the owner of the channel the player is
    # in now, "" for none
    "FRIENDCHAT_CURRENT": (11371, 0, 0, 0, 1),

    # player_active()(boolean)
    #
    # Is there an active player at all? An npc's queue runs under the player who
    # armed the entry and with none when an npc did, or when that player has
    # logged out since, and `[ai_queue2,_]` has work that is only a player's.
    # `finduid(uid)` cannot ask it: `uid` itself needs the player. No require
    # mask, for the same reason.
    "PLAYER_ACTIVE": (11378, 0, 0, 1, 0),

    # report_ready(int $kind)(boolean)
    #
    # Would a report from the active player be kept now? `kind` 0 is a bug
    # report, 1 an abuse report (torirs_server_report.h). False says why in the
    # player's chatbox: asked before a report window opens.
    "REPORT_READY": (11379, 1, 0, 1, 0),

    # report_sent(int $kind)(boolean)
    #
    # Did the client send a report of `kind` since this was last asked? It
    # sends none for a description it finds too short, and says "submitted"
    # all the same (clientscript bugreport_submit).
    "REPORT_SENT": (11380, 1, 0, 1, 0),
}

# ---------------------------------------------------------------------------

# Triggers with no entry in the reference's ServerTriggerType.ts, allocated
# above its highest id (167) for the same reason EXTRA_OPCODES sits at 11000:
# the reference's numbering is an enum this port reproduces exactly, so
# rev-230-only surface goes strictly outside it.
#
# IF_BUTTON1..IF_BUTTON10 — *which op* was clicked on an interface button.
#
# The reference has one IF_BUTTON (147) because a 2004 interface component has
# one action. A rev-230 component has up to ten and the packet says which:
# IF_BUTTON1..IF_BUTTON10 are ten distinct opcodes on the wire
# (src/torirsserver/wire/osrs230/packetout.h), all ten of which this server collapsed
# into the single trigger. Content could not tell "View <skill> guide" (op 2)
# from "Toggle <skill> XP" (op 1) on the *same* component, and there is no
# `last_verb` command in the reference to read the index out of either — the
# op index simply had no path into a script.
#
# The reference names this shape itself, in ClientGameProt.ts:71-75:
#
#     INV_BUTTON1 = new ClientGameProt(181, 6);
#         // NXT has "IF_BUTTON1" but for our interface system, this makes
#         // more sense
#
# i.e. the numbered form of this family *is* IF_BUTTON<n> at the revision this
# client speaks, and LostCity renamed it INV_BUTTON<n> because the only
# multi-op components its interface system has are inventories. Those five
# triggers exist here already (149..153) and already dispatch per op. This is
# the same mechanism for the other half of the family, under the wire's name.
EXTRA_TRIGGERS: dict[str, int] = {
    "IF_BUTTON1": 168,
    "IF_BUTTON2": 169,
    "IF_BUTTON3": 170,
    "IF_BUTTON4": 171,
    "IF_BUTTON5": 172,
    "IF_BUTTON6": 173,
    "IF_BUTTON7": 174,
    "IF_BUTTON8": 175,
    "IF_BUTTON9": 176,
    "IF_BUTTON10": 177,
    # Rev-230 nested mounts (OpenRune onIfOpen). LostCity stops at IF_CLOSE —
    # its three fixed slots never needed an open-side twin. At rev 230 a panel
    # mounts into an arbitrary component of another panel, so content that
    # fills a nested slot (side_journal's tab_container → account_summary)
    # has to run *when that parent opens*, not from [login] a tick later: the
    # child's IF_OPENSUB otherwise races the parent's bake on the client.
    "IF_OPEN": 178,
    # Rev-230 friend presence. LostCity's client derived "X has logged in."
    # from UPDATE_FRIENDLIST world-id transitions; at rev 230 that derivation
    # is gone and the sentence is a server MESSAGE_GAME — so the engine names
    # the event and content words it (`[friendlogin,_]` / `[friendlogout,_]`).
    "FRIENDLOGIN": 179,
    "FRIENDLOGOUT": 180,
    # Engine detects HP hitting 0; content's [playerdeath,_] queues the
    # sequence. LostCity has no death trigger — content wrappers queue after
    # damage — but raw SS_OP_DAMAGE / C hit paths still need an event name.
    "PLAYERDEATH": 181,
    # A floor loc may react when a player finishes movement on its footprint.
    # This is deliberately a final-tile event, rather than another walktrigger:
    # running across a one-tile hazard without finishing on it must not fire it.
    "LOCSTEP": 182,
    # An aggressive npc about to take a player: `[ai_hunt,<npc>]` runs with
    # that npc and the player both active, and declines by clearing the target
    # (`npc_setmode(wander)`). LostCity's hunt configs decide this with
    # check_inv/check_obj/check_var rows; content states it here instead.
    # Darkmeyer's guards leave a player in the vyre noble disguise alone
    # (RSProx 1621 [5297]..[5850]) and take one without it [wiki].
    "AI_HUNT": 183,
    # "Report" on another player. LostCity's player ops end at 5; the client has
    # had eight since. The clicked player is active_player2, and nobody walks:
    # the form opens in the tick of the click (RSProx 4548 [4312]).
    "OPPLAYER8": 184,
}

# The subject of each trigger RuneScriptTS does not declare: (mode, type,
# category, global), the same four facts its SubjectMode carries. Every
# EXTRA_TRIGGERS entry needs one, and the run fails if one is missing -- an
# undeclared subject is exactly how `[advancestat,fishing]` came to be keyed by
# the music track `fishing` (2026-12-09).
EXTRA_TRIGGER_SUBJECTS: dict[str, tuple[str, str, bool, bool]] = {
    # The npc taking the step; LostCity_Server dispatches it by npc type
    # (Npc.ts), but RuneScriptTS has no entry for it.
    "AI_WALKTRIGGER": ("type", "npc", True, True),
    # The interface component clicked, as IF_BUTTON (147).
    **{f"IF_BUTTON{n}": ("type", "component", False, False) for n in range(1, 11)},
    # The interface that opened, as IF_CLOSE (148) names the one that closed.
    "IF_OPEN": ("type", "interface", True, True),
    # About the player, not a config: `[friendlogin,_]`.
    "FRIENDLOGIN": ("none", "", False, True),
    "FRIENDLOGOUT": ("none", "", False, True),
    "PLAYERDEATH": ("none", "", False, True),
    # The floor loc stepped on.
    "LOCSTEP": ("type", "loc", True, True),
    # The hunting npc, as every other ai_ trigger.
    "AI_HUNT": ("type", "npc", True, True),
    # As OPPLAYER1..5: a player has no type.
    "OPPLAYER8": ("none", "", False, True),
}

# Opcodes whose operand is the script id / an index rather than the dot flag.
# The VM needs this to know when NOT to treat the operand as a pointer select.
NON_DOT_OPERAND = {
    "PUSH_VARP", "POP_VARP", "PUSH_VARN", "POP_VARN", "PUSH_VARS", "POP_VARS",
    "PUSH_VARBIT", "POP_VARBIT", "GOSUB_WITH_PARAMS", "JUMP_WITH_PARAMS",
    "JOIN_STRING", "SWITCH", "PUSH_INT_LOCAL", "POP_INT_LOCAL",
    "PUSH_STRING_LOCAL", "POP_STRING_LOCAL",
}

# JOIN_STRING and GOSUB/JUMP_WITH_PARAMS pop a count the table cannot express.
STRUCTURAL_VARIADIC = {
    "JOIN_STRING", "GOSUB_WITH_PARAMS", "JUMP_WITH_PARAMS",
    # Declared in EXTRA_OPCODES rather than engine.rs2, so there is no `*` in a
    # signature file for parse_engine_rs2 to notice.
    "RUNCLIENTSCRIPTVARARG",
    "RUNCLIENTSCRIPT_LONGVARARG",
}

# Var access is runtime-typed for the same reason the *_param family is: the
# variable's declared type decides which stack it touches. CoreOps.ts branches
# on `varpType.type === ScriptVarType.STRING` and pushes a string or an int
# accordingly. Most varps are ints, so MANUAL_META describes that case, but the
# flag has to say the type is not statically known — otherwise a static model
# silently mis-tracks every string varp.
RUNTIME_TYPED_VARS = {
    "PUSH_VARP", "POP_VARP", "PUSH_VARN", "POP_VARN", "PUSH_VARS", "POP_VARS",
}

# ScriptPointer enum order, from engine/src/engine/script/ScriptPointer.ts.
# The names on the left are what ScriptOpcodePointers.ts writes.
POINTER_BITS = {
    "active_player": 0,
    "active_player2": 1,
    "p_active_player": 2,   # ProtectedActivePlayer
    "p_active_player2": 3,  # ProtectedActivePlayer2
    "active_npc": 4,
    "active_npc2": 5,
    "active_loc": 6,
    "active_loc2": 7,
    "active_obj": 8,
    "active_obj2": 9,
}

# Pointer requirements for EXTRA_OPCODES. `parse_pointers` reads the reference's
# ScriptOpcodePointers.ts, which by definition says nothing about an opcode the
# reference does not have, so every extra lands with an empty mask unless it is
# named here.
#
# Only P_COUNTDIALOG_NOPROMPT is listed, and only because it is the first extra
# with a reference twin that carries a mask: P_COUNTDIALOG is
# `ProtectedActivePlayer`, so matching it is transcription rather than a new
# judgement. The other four extras are deliberately left alone — giving them
# masks is a decision about opcodes this change does not touch.
EXTRA_POINTERS: dict[str, tuple[int, int]] = {
    # Same mask as their IF_SETPOSITION / IF_SETMODEL twins (ActivePlayer):
    # the packet goes to the active player, and without one it has nowhere
    # to go.
    "IF_SETANGLE": (1 << POINTER_BITS["active_player"], 0),
    "IF_SETROTATESPEED": (1 << POINTER_BITS["active_player"], 0),
    "P_COUNTDIALOG_NOPROMPT": (1 << POINTER_BITS["p_active_player"], 0),
    "STOCKMARKET_SLOT": (1 << POINTER_BITS["active_player"], 0),
    "GE_OFFER_PLACE": (1 << POINTER_BITS["active_player"], 0),
    "GE_OFFER_ABORT": (1 << POINTER_BITS["active_player"], 0),
    "GE_OFFER_GET": (1 << POINTER_BITS["active_player"], 0),
    "GE_OFFER_COLLECT": (1 << POINTER_BITS["active_player"], 0),
    "SEND_VARP_LONG": (1 << POINTER_BITS["active_player"], 0),
    "NPC_SETRESPAWN": (1 << POINTER_BITS["active_npc"], 0),
    # Freezing needs an npc to freeze; without the mask `npc_freeze` in a script
    # with no active npc is a null deref rather than a refusal.
    "NPC_FREEZE": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_FROZEN": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_FREEZE_IMMUNE": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_SETOWNER": (
        (1 << POINTER_BITS["active_npc"]) | (1 << POINTER_BITS["p_active_player"]),
        0,
    ),
    "NPC_OWNER": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_FINDOWNED": (1 << POINTER_BITS["p_active_player"], 0),
    "NPC_VAR_GET": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_VAR_SET": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_SETMOVESPEED": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_SETMAXHP": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_SETHEADBARRESERVE": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_DEFEND": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_SETOPS": (1 << POINTER_BITS["active_npc"], 0),
    "MES_SPAM": (1 << POINTER_BITS["active_player"], 0),
    "MES_TYPED": (1 << POINTER_BITS["active_player"], 0),
    "MES_FROM": (1 << POINTER_BITS["active_player"], 0),
    "FRIENDCHAT_PREFIX": (1 << POINTER_BITS["active_player"], 0),
    "FRIENDCHAT_ENABLED": (1 << POINTER_BITS["active_player"], 0),
    "FRIENDCHAT_ENTERRANK": (1 << POINTER_BITS["active_player"], 0),
    "FRIENDCHAT_TALKRANK": (1 << POINTER_BITS["active_player"], 0),
    "FRIENDCHAT_KICKRANK": (1 << POINTER_BITS["active_player"], 0),
    "FRIENDCHAT_SETENTERRANK": (1 << POINTER_BITS["active_player"], 0),
    "FRIENDCHAT_SETTALKRANK": (1 << POINTER_BITS["active_player"], 0),
    "FRIENDCHAT_SETKICKRANK": (1 << POINTER_BITS["active_player"], 0),
    "FRIENDCHAT_SETPREFIX": (1 << POINTER_BITS["active_player"], 0),
    "FRIENDCHAT_DISABLE": (1 << POINTER_BITS["active_player"], 0),
    "FRIENDCHAT_REJOINNAME": (1 << POINTER_BITS["active_player"], 0),
    "FRIENDCHAT_CURRENT": (1 << POINTER_BITS["active_player"], 0),
    "P_RUNBLOCK": (1 << POINTER_BITS["active_player"], 0),
    # Their handlers read or send to the player outright: without a mask, an
    # npc's script (which runs with none) that reached one wrote through NULL.
    "CAM_MOVETO_CYCLES": (1 << POINTER_BITS["active_player"], 0),
    "CAM_ROTATETO_COORDINATE": (1 << POINTER_BITS["active_player"], 0),
    "CAM_UNLOCK": (1 << POINTER_BITS["active_player"], 0),
    "IF_CLOSESUB": (1 << POINTER_BITS["active_player"], 0),
    "IF_GETMAIN": (1 << POINTER_BITS["active_player"], 0),
    "IF_MOVESUB": (1 << POINTER_BITS["active_player"], 0),
    "IF_OPENSUB": (1 << POINTER_BITS["active_player"], 0),
    "IF_OPENTOP": (1 << POINTER_BITS["active_player"], 0),
    "IF_SETEVENTS": (1 << POINTER_BITS["active_player"], 0),
    "LAST_SUBOP": (1 << POINTER_BITS["active_player"], 0),
    "LAST_TRIGGER_INT": (1 << POINTER_BITS["active_player"], 0),
    "RUNCLIENTSCRIPTVARARG": (1 << POINTER_BITS["active_player"], 0),
    "RUNCLIENTSCRIPT_LONGVARARG": (1 << POINTER_BITS["active_player"], 0),
    "RUNCLIENTSCRIPT_SS": (1 << POINTER_BITS["active_player"], 0),
    "STAT_XP": (1 << POINTER_BITS["active_player"], 0),
    "MIDI_SONG_ENVELOPE": (1 << POINTER_BITS["active_player"], 0),
    "NPC_SETDEATHTYPE": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_SETDEATHANIMNOW": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_EXACTMOVE": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_HEADBAR_FROM": (1 << POINTER_BITS["active_npc"], 0),
    "HPBAR_HUD_NPC": (1 << POINTER_BITS["active_player"], 0),
    "MIDI_HOLD": (1 << POINTER_BITS["active_player"], 0),
    "MIDI_SONG_HERE": (1 << POINTER_BITS["active_player"], 0),
    "SPOTANIM_NPC_SLOT": (1 << POINTER_BITS["active_npc"], 0),
    "SPOTANIM_PL_SLOT": (1 << POINTER_BITS["active_player"], 0),
    "NPC_HEADICON": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_BODYMODEL": (1 << POINTER_BITS["active_npc"], 0),
    "HIDENPCOPS": (1 << POINTER_BITS["active_player"], 0),
    "HIDELOCOPS": (1 << POINTER_BITS["active_player"], 0),
    "HIDEOBJOPS": (1 << POINTER_BITS["active_player"], 0),
    "NPC_APPROACH": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_PROJANIM_PL": (1 << POINTER_BITS["active_npc"], 0),
    "SPOTANIM_MAP_SPECIFIC": (1 << POINTER_BITS["active_player"], 0),
    "P_TINT": (1 << POINTER_BITS["active_player"], 0),
    "P_ORIENTATION": (1 << POINTER_BITS["active_player"], 0),
    "P_FACEANGLE": (1 << POINTER_BITS["active_player"], 0),
    "P_FACERESET": (1 << POINTER_BITS["active_player"], 0),
    "IF_RESUMEBUTTON": (1 << POINTER_BITS["active_player"], 0),
    "P_HEADBAR_CLEAR": (1 << POINTER_BITS["active_player"], 0),
    "P_TRANSPARENCY": (1 << POINTER_BITS["active_player"], 0),
    "NPC_TINT": (1 << POINTER_BITS["active_npc"], 0),
    "HITMARK_BAR": (0, 0),
    "NPC_FACEDIR": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_SETBLOCKWALK": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_SETPASSTHRU": (1 << POINTER_BITS["active_npc"], 0),
    "ADVENTURE_LOG": (1 << POINTER_BITS["active_player"], 0),
    "REPORT_READY": (1 << POINTER_BITS["active_player"], 0),
    "REPORT_SENT": (1 << POINTER_BITS["active_player"], 0),
    "DISPLAYNAME_CHECK": (1 << POINTER_BITS["active_player"], 0),
    "DISPLAYNAME_SET": (1 << POINTER_BITS["active_player"], 0),
    "NPC_SETBASESTAT": (1 << POINTER_BITS["active_npc"], 0),
    "LOC_ADD_REVERT": (0, 0),
    "LOC_LIFETIME": (0, 0),
    "LOC_SETLIFETIME": (0, 0),
    "NPC_ROUTEAPPROACH": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_APPROACHED": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_PROJANIM_NPC": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_PROJANIM_MAP": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_HUDBAR_CHECK": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_DIE": (1 << POINTER_BITS["active_npc"], 0),
    # Asks about the active obj on behalf of the active player: OBJ_TAKEITEM's mask.
    "OBJ_IRONMAN_BLOCKED": (
        (1 << POINTER_BITS["active_player"]) | (1 << POINTER_BITS["active_obj"]),
        0,
    ),
    "NPC_MAXHIT_ROLLED": (
        (1 << POINTER_BITS["active_player"]) | (1 << POINTER_BITS["active_npc"]),
        0,
    ),
    "NPC_FACING_COORD": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_ATTACKNPC": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_ATTACKPLAYER": (
        (1 << POINTER_BITS["active_npc"]) | (1 << POINTER_BITS["active_player"]),
        0,
    ),
    "NPC_HASTARGET": (1 << POINTER_BITS["active_npc"], 0),
    # Both halves of the question have to be in scope: the npc whose target is
    # being read, and the player it is being compared against.
    "NPC_COMBATPLAYER": (
        (1 << POINTER_BITS["active_npc"]) | (1 << POINTER_BITS["active_player"]),
        0,
    ),
    "NPC_ATTACKDELAY": (1 << POINTER_BITS["active_npc"], 0),
    "PLAYER_LOCK": (1 << POINTER_BITS["p_active_player"], 0),
    # Deliberately no PLAYER_UNLOCK mask. A player-bound softtimer has no
    # protected pointer, yet it is the emergency activity-cleanup context that
    # must be able to release a stale action lock after an external teleport.
    # The mock host command addresses the session's active player directly,
    # like IF_CLOSESUB above; it does not dereference an SSVM entity pointer.
    "WALKSTEP_COORD": (1 << POINTER_BITS["p_active_player"], 0),
    "NPC_FINDOWNED2": (1 << POINTER_BITS["p_active_player"], 0),
    "NPC_POISON": (
        (1 << POINTER_BITS["active_npc"]) | (1 << POINTER_BITS["p_active_player"]),
        0,
    ),
    "NPC_VENOM": (
        (1 << POINTER_BITS["active_npc"]) | (1 << POINTER_BITS["p_active_player"]),
        0,
    ),
    "POH_STATE_RESET": (1 << POINTER_BITS["p_active_player"], 0),
    "POH_STATE_GET": (1 << POINTER_BITS["p_active_player"], 0),
    "POH_STATE_SET": (1 << POINTER_BITS["p_active_player"], 0),
    "POH_ROOM_ADD": (1 << POINTER_BITS["p_active_player"], 0),
    "POH_ROOM_COUNT": (1 << POINTER_BITS["p_active_player"], 0),
    "POH_ROOM_GET": (1 << POINTER_BITS["p_active_player"], 0),
    "POH_DECOR_SET": (1 << POINTER_BITS["p_active_player"], 0),
    "POH_DECOR_GET": (1 << POINTER_BITS["p_active_player"], 0),
    "POH_STATE_COMMIT": (1 << POINTER_BITS["p_active_player"], 0),
    "POH_ROOM_SET": (1 << POINTER_BITS["p_active_player"], 0),
    "POH_ROOM_REMOVE": (1 << POINTER_BITS["p_active_player"], 0),
    "POH_BOARD_ADD": (1 << POINTER_BITS["p_active_player"], 0),
    "POH_BOARD_REMOVE": (1 << POINTER_BITS["p_active_player"], 0),
    "POH_BOARD_GET": (1 << POINTER_BITS["p_active_player"], 0),
    "POH_VISIT_LAST_SET": (1 << POINTER_BITS["p_active_player"], 0),
    "POH_VISIT_LAST_GET": (1 << POINTER_BITS["p_active_player"], 0),
    "MAP_INSTANCE_OWNER": (0, 0),
    "MAP_INSTANCE_FLAG_GET": (0, 0),
    "MAP_INSTANCE_FLAG_SET": (0, 0),
    "LAST_STEP_COORD": (1 << POINTER_BITS["p_active_player"], 0),
    "MAP_INSTANCE_VAR_GET": (0, 0),
    "MAP_INSTANCE_VAR_SET": (0, 0),
    "P_NAMEDIALOG": (1 << POINTER_BITS["p_active_player"], 0),
    "P_NAMEDIALOG_WAIT": (1 << POINTER_BITS["p_active_player"], 0),
    "LAST_STRING": (0, 0),
    "P_FINDMUTUALFRIEND": (1 << POINTER_BITS["p_active_player"], 0),
    "P_OVERHIT": (0, 0),
    "INV_TRANSMIT_FROM": (1 << POINTER_BITS["p_active_player"], 0),
    "P_FINDVISIBLEPLAYER": (1 << POINTER_BITS["p_active_player"], 0),
    "P_ISFRIEND": (1 << POINTER_BITS["p_active_player"], 0),
    "MAP_INSTANCE_FIND_OWNER": (0, 0),
    "MAP_INSTANCE_PLAYERCOUNT": (0, 0),
    # None, and that matches LOC_ADD (3000), whose require mask is 0x000: the
    # command names its own coord and needs no active anything. Listed rather
    # than omitted so the assert in the writer stays a whitelist.
    "LOC_ADD_OP": (0, 0),
    "LOC_ADD_OPFLAGS": (0, 0),
    "NPC_TRANSPARENCY": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_HEADBAR_TIMED": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_FACEANGLE": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_FACERESET": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_BASREADY": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_BASRESET": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_SCRIPTEDPROJ_PL": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_TELEJUMP": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_BASTURN": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_TELESLIDE": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_BASWALK": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_BODYHIDE": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_SETLEVEL": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_FACEWALKTYPE": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_FACESQUAREINSTANT": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_FACENPC": (1 << POINTER_BITS["active_npc"], 0),
    "NPC_FACEPLAYER": ((1 << POINTER_BITS["active_npc"]) | (1 << POINTER_BITS["p_active_player"]), 0),
    "NPC_FACEPLAYERINSTANT": ((1 << POINTER_BITS["active_npc"]) | (1 << POINTER_BITS["p_active_player"]), 0),
    "NPC_BIND": (1 << POINTER_BITS["active_npc"], 0),
    "P_DODGEWINDOW": (1 << POINTER_BITS["p_active_player"], 0),
    "P_DODGEZONE": (1 << POINTER_BITS["p_active_player"], 0),
    "P_DODGETICK": (1 << POINTER_BITS["p_active_player"], 0),
    "SPOTANIM_NPC_SLOT_LOOP": (1 << POINTER_BITS["active_npc"], 0),
    "REMOTE_VIEW_START": (1 << POINTER_BITS["p_active_player"], 0),
    "REMOTE_VIEW_END": (1 << POINTER_BITS["p_active_player"], 0),
    # The splat needs somebody to appear over. NPC_DAMAGE (2509) carries
    # `active_npc | active_npc2` for the same reason, so this is transcription
    # from its reference twin rather than a new judgement.
    "NPC_HITMARK": (
        1 << POINTER_BITS["active_npc"],
        1 << POINTER_BITS["active_npc2"],
    ),
    # Stunning needs somebody to stun. `map_canstep` is a pure map query and
    # correctly takes no pointer at all.
    "P_STUN": (1 << POINTER_BITS["active_player"], 0),
    "P_STUNNED": (1 << POINTER_BITS["active_player"], 0),
    # Registry bookkeeping addressed by handle, like the rest of the
    # map_instance family: no active anything.
    "MAP_INSTANCE_SETLINGER": (0, 0),
    "MAP_INSTANCE_LINGER": (0, 0),
    "MAP_INSTANCE_SETLINGERGROUP": (0, 0),
    # The map opens on the active player's screen.
    "WORLDMAP_OPEN": (1 << POINTER_BITS["active_player"], 0),
}

# ScriptVarType: every type except `string` lives on the int stack. `any` means
# the command decides at run time what it pushes.
STRING_TYPES = {"string"}
# Return types meaning "the data decides". `any` is what the declared commands
# use; `dynamic` only shows up in the commented-out `enum` signature, and
# missing it there costs the whole runtime_typed flag for the one command whose
# return type varies most.
RUNTIME_TYPES = {"any", "dynamic"}


# ---------------------------------------------------------------------------
# Parsers
# ---------------------------------------------------------------------------

def parse_opcodes(path: Path) -> dict[str, int]:
    """Parse the `const enum ScriptOpcode` block.

    TypeScript enum members without an explicit `= N` take the previous value
    plus one, so this has to be a running counter — a regex for `NAME = N`
    alone would silently miss the ~340 implicit members.
    """
    text = path.read_text(encoding="utf-8")
    start = text.index("enum ScriptOpcode {")
    body = text[start:]
    body = body[: body.index("\n}")]

    out: dict[str, int] = {}
    nxt = 0
    member = re.compile(r"^\s*([A-Z][A-Z0-9_]*)\s*(?:=\s*(-?\d+))?\s*,?\s*(?://.*)?$")
    for line in body.split("\n")[1:]:
        stripped = line.strip()
        if not stripped or stripped.startswith("//") or stripped.startswith("/*"):
            continue
        m = member.match(line)
        if not m:
            continue
        name, explicit = m.group(1), m.group(2)
        value = int(explicit) if explicit is not None else nxt
        out[name] = value
        nxt = value + 1
    return out


def parse_triggers(path: Path) -> dict[str, int]:
    text = path.read_text(encoding="utf-8")
    start = text.index("enum ServerTriggerType {")
    body = text[start:]
    body = body[: body.index("\n}")]

    out: dict[str, int] = {}
    nxt = 0
    member = re.compile(r"^\s*([A-Z][A-Z0-9_]*)\s*(?:=\s*(\d+))?\s*,?\s*(?://.*)?$")
    for line in body.split("\n")[1:]:
        m = member.match(line)
        if not m:
            continue
        value = int(m.group(2)) if m.group(2) is not None else nxt
        out[m.group(1)] = value
        nxt = value + 1
    return out


def split_params(text: str) -> list[str]:
    """Split `int $a, coord $b` into ['int', 'coord'].

    Returns are declared without a `$name`, arguments with one; taking the first
    whitespace-separated token handles both.
    """
    text = text.strip()
    if not text:
        return []
    return [part.strip().split()[0] for part in text.split(",") if part.strip()]


def parse_engine_rs2(path: Path) -> dict[str, dict]:
    """Parse `[command,name](args)(returns)` declarations.

    Three shapes appear:
        [command,cam_reset]                       no parens at all
        [command,map_clock]()(int)                empty args, one return
        [command,stat](stat $stat)(int)           the common case

    A leading `.` marks the secondary-pointer variant, which shares the base
    name's opcode and only contributes has_dot. A trailing `*` marks the vararg
    form, which is a *separate* opcode named <BASE>VARARG — `queue*` is
    QUEUEVARARG (2094), not QUEUE (2093). Merging them would both mislabel QUEUE
    as variadic and leave QUEUEVARARG with no signature at all.
    """
    decl = re.compile(
        r"^\[command,(\.?)([a-z0-9_]+)(\*?)\]"
        r"(?:\(([^)]*)\))?"
        r"(?:\(([^)]*)\))?"
    )
    # A bare `[command,x]` normally means genuinely zero-arity (cam_reset,
    # if_close, p_pausebutton...). But at least one entry parks its real
    # signature in a trailing comment:
    #
    #     [command,enum] // (type $input, type $output, enum $enum, dynamic $key)(dynamic)
    #
    # Reading that as zero-arity is not a harmless approximation: `enum` pops
    # four values and pushes one, so the stack silently slides by five for
    # everything after it. Recovering the signature from the comment keeps this
    # self-maintaining — if upstream un-comments it, nothing here changes.
    commented = re.compile(r"//\s*\(([^)]*)\)\s*(?:\(([^)]*)\))?")

    out: dict[str, dict] = {}
    for line in path.read_text(encoding="utf-8").split("\n"):
        m = decl.match(line.strip())
        if not m:
            continue
        dot, name, star, args_s, rets_s = m.groups()

        if args_s is None:
            recovered = commented.search(line)
            if recovered:
                args_s, rets_s = recovered.group(1), recovered.group(2)
        args = split_params(args_s or "")
        rets = split_params(rets_s or "")

        key = name.upper() + ("VARARG" if star else "")
        entry = out.setdefault(key, {
            "int_in": 0, "str_in": 0, "int_out": 0, "str_out": 0,
            "has_dot": 0, "variadic": 0, "runtime_typed": 0,
        })
        if dot:
            entry["has_dot"] = 1
        if star:
            # The vararg form pops a type string on top of its declared args and
            # decides from that string's characters what to pop next, so the
            # declared arity is only a lower bound. Callers must not use it.
            entry["variadic"] = 1
        # The base declaration wins; the `.dot` one only contributes has_dot.
        if dot and entry["int_in"] + entry["str_in"] + entry["int_out"] + entry["str_out"]:
            continue

        entry["int_in"] = sum(1 for t in args if t not in STRING_TYPES)
        entry["str_in"] = sum(1 for t in args if t in STRING_TYPES)
        entry["int_out"] = sum(1 for t in rets if t not in STRING_TYPES)
        entry["str_out"] = sum(1 for t in rets if t in STRING_TYPES)
        if any(t in RUNTIME_TYPES for t in rets):
            entry["runtime_typed"] = 1
    return out


def parse_pointers(path: Path, opcodes: dict[str, int]) -> dict[str, tuple[int, int]]:
    """Extract require / require2 masks per opcode.

    `set`, `corrupt` and `conditional` are deliberately ignored: they are
    semantic (npc_find only sets active_npc when it actually found one), so they
    stay handler responsibilities. Only `require` is table-drivable.
    """
    text = path.read_text(encoding="utf-8")
    entry = re.compile(
        r"\[ScriptOpcode\.([A-Z0-9_]+)\]:\s*\{(.*?)\n    \}", re.DOTALL
    )
    out: dict[str, tuple[int, int]] = {}
    for m in entry.finditer(text):
        name, body = m.group(1), m.group(2)
        if name not in opcodes:
            continue

        def mask_of(field: str) -> int:
            fm = re.search(rf"\b{field}\s*:\s*\[(.*?)\]", body, re.DOTALL)
            if not fm:
                return 0
            mask = 0
            for ptr in re.findall(r"'([a-z_0-9]+)'", fm.group(1)):
                # find_* / last_* are compiler-side validation concepts with no
                # ScriptPointer bit; the runtime cannot check them.
                if ptr in POINTER_BITS:
                    mask |= 1 << POINTER_BITS[ptr]
            return mask

        out[name] = (mask_of("require"), mask_of("require2"))
    return out


# ---------------------------------------------------------------------------
# Emitters
# ---------------------------------------------------------------------------

BANNER = """/*
 * Generated by src/serverscript/gen_opcode_meta.py from the LostCity reference
 * server. Do not edit by hand — re-run the generator.
 */
"""


def emit_opcode_h(opcodes: dict[str, int], out: Path) -> None:
    ordered = sorted(opcodes.items(), key=lambda kv: (kv[1], kv[0]))
    hi = max(opcodes.values())
    lines = [
        BANNER,
        "#ifndef SRC_SERVERSCRIPT_SS_OPCODE_H",
        "#define SRC_SERVERSCRIPT_SS_OPCODE_H",
        "",
        "/* ServerScript opcode ids (LostCity ScriptOpcode.ts).",
        " *",
        " * Ranges: core language 0-46, server 1000+, player 2000+, npc 2500+,",
        " * loc 3000+, obj 3500+, npc/loc/obj config 4000+, inv 4300+, enum 4400+,",
        " * string 4500+, number 4600+, struct 4700+, db 7500+, debug 10000+. */",
        "",
    ]
    last_band = None
    for name, value in ordered:
        band = value // 500
        if last_band is not None and band != last_band:
            lines.append("")
        last_band = band
        lines.append(f"#define SS_OP_{name} {value}")
    lines += [
        "",
        f"/** One past the highest opcode id; the size of any opcode-indexed table. */",
        f"#define SS_OPCODE_MAX {hi + 1}",
        f"/** Opcodes the reference actually defines (the table is sparse). */",
        f"#define SS_OPCODE_COUNT {len(opcodes)}",
        "",
        "#endif",
        "",
    ]
    out.write_text("\n".join(lines), encoding="utf-8")


def emit_trigger_h(triggers: dict[str, int], out: Path) -> None:
    ordered = sorted(triggers.items(), key=lambda kv: (kv[1], kv[0]))
    hi = max(triggers.values())
    lines = [
        BANNER,
        "#ifndef SRC_SERVERSCRIPT_SS_TRIGGER_H",
        "#define SRC_SERVERSCRIPT_SS_TRIGGER_H",
        "",
        "/* ServerScript trigger ids (LostCity ServerTriggerType.ts).",
        " *",
        " * A script's lookup key is trigger | (kind << 8) | (subject << 10); see",
        " * SSVM_LookupKey in ss_meta.h. The op form of an interaction trigger is",
        " * always the ap form + 7 (APNPC1 3 -> OPNPC1 10, APLOC1 59 -> OPLOC1 66),",
        " * which is why the engine stores the ap id and adds 7 rather than",
        " * carrying both. */",
        "",
    ]
    for name, value in ordered:
        lines.append(f"#define SS_TRIGGER_{name} {value}")
    lines += [
        "",
        f"/** One past the highest trigger id. */",
        f"#define SS_TRIGGER_MAX {hi + 1}",
        "",
        "/** Distance from an ap trigger to its matching op trigger. */",
        "#define SS_TRIGGER_AP_TO_OP 7",
        "",
        "#endif",
        "",
    ]
    out.write_text("\n".join(lines), encoding="utf-8")


# RuneScriptTS's subject types, as this compiler names them.
SUBJECT_TYPES = {
    "ScriptVarType.NPC": "npc",
    "ScriptVarType.NAMEDOBJ": "obj",
    "ScriptVarType.LOC": "loc",
    "ScriptVarType.COMPONENT": "component",
    "ScriptVarType.INTERFACE": "interface",
    "ScriptVarType.STAT": "stat",
    "PrimitiveType.MAPZONE": "mapzone",
    "PrimitiveType.COORD": "coord",
}


def parse_trigger_subjects(path: Path) -> dict[int, tuple[str, str, bool, bool]]:
    """trigger id -> (mode, type, category, global), from each `new
    ServerTriggerType({...})` in RuneScriptTS. A trigger with no subjectMode is
    Name-addressed (TriggerType's constructor default)."""
    text = path.read_text(encoding="utf-8")
    out: dict[int, tuple[str, str, bool, bool]] = {}
    for block in re.finditer(r"new ServerTriggerType\(\{(.*?)\}\);", text, re.S):
        body = block.group(1)
        trigger_id = int(re.search(r"\bid:\s*(\d+)", body).group(1))
        mode = re.search(r"subjectMode:\s*SubjectMode\.(\w+)(?:\(([^)]*)\))?", body)
        if not mode or mode.group(1) == "Name":
            row = ("name", "", False, False)
        elif mode.group(1) == "None":
            row = ("none", "", False, True)
        elif mode.group(1) == "Type":
            args = [a.strip() for a in mode.group(2).split(",")]
            assert args[0] in SUBJECT_TYPES, f"trigger {trigger_id}: subject type {args[0]} is not mapped"
            category = args[1] != "false" if len(args) > 1 else True
            global_ = args[2] != "false" if len(args) > 2 else True
            row = ("type", SUBJECT_TYPES[args[0]], category, global_)
        else:
            raise AssertionError(f"trigger {trigger_id}: unknown SubjectMode.{mode.group(1)}")
        # INV_BUTTONn and IF_BUTTONn share an id; they must agree.
        assert out.get(trigger_id, row) == row, f"trigger {trigger_id} declared twice, differently"
        out[trigger_id] = row
    return out


def emit_trigger_subject_h(
    triggers: dict[str, int],
    subjects: dict[int, tuple[str, str, bool, bool]],
    out: Path,
) -> None:
    hi = max(triggers.values())
    by_id = {value: name for name, value in sorted(triggers.items(), key=lambda kv: kv[0])}
    lines = [
        BANNER,
        "#ifndef SRC_SERVERSCRIPT_SS_TRIGGER_SUBJECT_GEN_H",
        "#define SRC_SERVERSCRIPT_SS_TRIGGER_SUBJECT_GEN_H",
        "",
        "/* What the subject of `[trigger,subject]` names, per trigger: RuneScriptTS's",
        " * SubjectMode (src/runescript/trigger/ServerTriggerType.ts), and",
        " * EXTRA_TRIGGER_SUBJECTS in the generator for the triggers it does not have.",
        " * The compiler resolves a subject in its trigger's type and nowhere else. */",
        "",
        "enum SS_SubjectMode",
        "{",
        "    SS_SUBJECT_UNDEFINED = 0, /* no trigger has this id */",
        "    SS_SUBJECT_NAME,          /* part of the script's name: [proc,x], [queue,x] */",
        "    SS_SUBJECT_NONE,          /* only `_`: [login,_] */",
        "    SS_SUBJECT_TYPE,          /* a config of `type`, a `_category`, or `_` */",
        "};",
        "",
        "enum SS_SubjectType",
        "{",
        "    SS_SUBJTYPE_NONE = 0,",
    ]
    order = ["npc", "obj", "loc", "component", "interface", "stat", "mapzone", "coord"]
    lines += [f"    SS_SUBJTYPE_{t.upper()}," for t in order]
    lines += [
        "};",
        "",
        "struct SS_TriggerSubject",
        "{",
        "    unsigned char mode;     /* enum SS_SubjectMode */",
        "    unsigned char type;     /* enum SS_SubjectType */",
        "    unsigned char category; /* `_name` allowed */",
        "    unsigned char global;   /* `_` allowed */",
        "};",
        "",
        f"static const struct SS_TriggerSubject g_ss_trigger_subjects[{hi + 1}] = {{",
    ]
    for trigger_id in range(hi + 1):
        if trigger_id not in by_id:
            continue
        mode, type_, category, global_ = subjects[trigger_id]
        lines.append(
            f"    [{trigger_id}] = {{ SS_SUBJECT_{mode.upper()}, SS_SUBJTYPE_{(type_ or 'none').upper()}, "
            f"{int(category)}, {int(global_)} }}, /* {by_id[trigger_id].lower()} */"
        )
    lines += ["};", "", "#endif", ""]
    out.write_text("\n".join(lines), encoding="utf-8")


def emit_meta_gen_h(
    opcodes: dict[str, int],
    triggers: dict[str, int],
    sigs: dict[str, dict],
    pointers: dict[str, tuple[int, int]],
    out: Path,
) -> tuple[int, int]:
    op_max = max(opcodes.values()) + 1
    trig_max = max(triggers.values()) + 1
    by_id = {v: k for k, v in opcodes.items()}
    trig_by_id = {v: k for k, v in triggers.items()}

    known = 0
    rows: list[str] = []
    for value in sorted(by_id):
        name = by_id[value]
        sig = sigs.get(name)
        manual = MANUAL_META.get(name)
        extra = EXTRA_OPCODES.get(name)

        if extra is not None:
            manual = extra[1:]

        if manual is not None:
            int_in, str_in, int_out, str_out = manual
            is_known = 1
        elif sig is not None:
            int_in = sig["int_in"]
            str_in = sig["str_in"]
            int_out = sig["int_out"]
            str_out = sig["str_out"]
            is_known = 1
        else:
            int_in = str_in = int_out = str_out = 0
            is_known = 0
        known += is_known

        variadic = 1 if name in STRUCTURAL_VARIADIC else (sig["variadic"] if sig else 0)
        runtime_typed = 1 if name in RUNTIME_TYPED_VARS else (sig["runtime_typed"] if sig else 0)
        has_dot = sig["has_dot"] if sig else 0
        req, req2 = pointers.get(name, (0, 0))

        rows.append(
            f"    [{value}] = {{ {int_in}, {str_in}, {int_out}, {str_out}, "
            f"{is_known}, {variadic}, {runtime_typed}, {has_dot}, "
            f"0x{req:03x}, 0x{req2:03x} }}, /* {name} */"
        )

    lines = [
        BANNER,
        "/* Included by exactly one translation unit: ss_meta.c. */",
        "",
        "/* Opcode names, for traces and the loud stub's report. */",
        f"static const char* const g_ss_opcode_names[{op_max}] = {{",
    ]
    for value in sorted(by_id):
        lines.append(f'    [{value}] = "{by_id[value]}",')
    lines += ["};", ""]

    lines += [
        "/* Per-opcode stack signature and runtime-safety metadata.",
        " *",
        " * Fields, in order: int_in, str_in, int_out, str_out, known, variadic,",
        " * runtime_typed, has_dot, require, require2. See struct SSVM_OpcodeMeta.",
        " *",
        " * known == 0 means neither engine.rs2 nor MANUAL_META declared this",
        " * opcode, so its arity is unknown and it must not be executed. */",
        f"static const struct SSVM_OpcodeMeta g_ss_opcode_meta[{op_max}] = {{",
    ]
    lines += rows
    lines += ["};", ""]

    lines += [
        "/* Trigger names, for script-name parsing and diagnostics. */",
        f"static const char* const g_ss_trigger_names[{trig_max}] = {{",
    ]
    for value in sorted(trig_by_id):
        lines.append(f'    [{value}] = "{trig_by_id[value].lower()}",')
    lines += ["};", ""]

    out.write_text("\n".join(lines), encoding="utf-8")
    return known, len(opcodes)


# ---------------------------------------------------------------------------

def main() -> int:
    ref = Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_REF
    compiler_ref = Path(sys.argv[2]) if len(sys.argv) > 2 else DEFAULT_COMPILER_REF
    subject_source = compiler_ref / "src/runescript/trigger/ServerTriggerType.ts"
    script_dir = ref / "engine/src/engine/script"
    for required in (
        script_dir / "ScriptOpcode.ts",
        script_dir / "ServerTriggerType.ts",
        script_dir / "ScriptOpcodePointers.ts",
        ref / "content/scripts/engine.rs2",
        subject_source,
    ):
        if not required.exists():
            print(f"missing input: {required}", file=sys.stderr)
            print(f"usage: {sys.argv[0]} [path-to-LostCity_Server] [path-to-RuneScriptTS]",
                  file=sys.stderr)
            return 1

    opcodes = parse_opcodes(script_dir / "ScriptOpcode.ts")
    # Both halves of the collision, because the tables are keyed by NAME and
    # emitted by ID: a duplicate id passes the name check, then silently
    # overwrites the earlier opcode's row in every generated array. The C
    # compiler catches it only if both cases are in one switch, and only then.
    taken = {opcode_id: name for name, opcode_id in opcodes.items()}
    for extra_name, extra_row in EXTRA_OPCODES.items():
        assert extra_name not in opcodes, f"{extra_name} collides with a reference opcode"
        assert extra_row[0] not in taken, (
            f"{extra_name} id {extra_row[0]} is already {taken[extra_row[0]]}"
        )
        taken[extra_row[0]] = extra_name
        opcodes[extra_name] = extra_row[0]
    triggers = parse_triggers(script_dir / "ServerTriggerType.ts")
    for extra_trigger, extra_id in EXTRA_TRIGGERS.items():
        assert extra_trigger not in triggers, f"{extra_trigger} collides with a reference trigger"
        assert extra_id not in triggers.values(), f"{extra_trigger} collides with trigger id {extra_id}"
        triggers[extra_trigger] = extra_id
    sigs = parse_engine_rs2(ref / "content/scripts/engine.rs2")
    pointers = parse_pointers(script_dir / "ScriptOpcodePointers.ts", opcodes)
    # The owner is an explicit UID argument; only the receiving player must
    # already be selected (with the same alternate context for the dot form).
    pointers["INVOTHER_TRANSMIT"] = (1 << POINTER_BITS["active_player"],
                                      1 << POINTER_BITS["active_player2"])
    # The reference asks for the PROTECTED player. This engine asks only for
    # the player: content's hit funnel (player/damage.rs2 `~player_damage`)
    # re-arms the combat logout hold on every hit, and an npc's own script --
    # a soft timer, an ai trigger that found its target with a hunt -- deals
    # hits with a borrowed player, as it may `damage`, `stat_sub` and `queue`.
    # The hold suspends nothing and touches no route: it is a number on the
    # player, which is all a borrowed pointer is barred from protecting.
    # (LostCity never meets this: its npcs hit through a player queue.)
    pointers["P_PREVENTLOGOUT"] = (1 << POINTER_BITS["active_player"],
                                    1 << POINTER_BITS["active_player2"])
    # The reference asks for a player and these two do not use him: a drop's
    # owner is the kill's credit (`loot_credit_owner`), and the projectile's
    # target is a uid argument. With the mask, a chicken's timer never laid its
    # egg (`[ai_timer,_chicken]`, which runs with no player).
    pointers["OBJ_ADD"] = (0, pointers["OBJ_ADD"][1])
    pointers["PROJANIM_PL"] = (0, pointers["PROJANIM_PL"][1])
    # What the click left on the player. The reference keeps these on the
    # script's state and gives them no mask; here they are the player's fields.
    for name in ("LAST_COM", "LAST_ITEM", "LAST_SLOT", "LAST_TARGETSLOT", "LAST_USEITEM",
                 "LAST_USESLOT"):
        assert pointers.get(name, (0, 0)) == (0, 0), name
        pointers[name] = (1 << POINTER_BITS["active_player"], 0)
    for extra_name, extra_mask in EXTRA_POINTERS.items():
        assert extra_name in EXTRA_OPCODES, f"{extra_name} is not an extra opcode"
        assert extra_name not in pointers, f"{extra_name} already has a reference mask"
        pointers[extra_name] = extra_mask

    emit_opcode_h(opcodes, HERE / "ss_opcode.h")
    emit_trigger_h(triggers, HERE / "ss_trigger.h")
    subjects = parse_trigger_subjects(subject_source)
    for name, trigger_id in triggers.items():
        if name in EXTRA_TRIGGER_SUBJECTS:
            assert trigger_id not in subjects, f"{name} is declared by RuneScriptTS too"
            subjects[trigger_id] = EXTRA_TRIGGER_SUBJECTS[name]
        assert trigger_id in subjects, (
            f"trigger {name} ({trigger_id}) has no subject: add it to EXTRA_TRIGGER_SUBJECTS")
    emit_trigger_subject_h(triggers, subjects, HERE / "ss_trigger_subject.gen.h")
    known, total = emit_meta_gen_h(opcodes, triggers, sigs, pointers, HERE / "ss_meta.gen.h")

    unmatched = sorted(set(sigs) - set(opcodes))
    print(f"opcodes   {total} defined, {known} with a known signature")
    print(f"triggers  {len(triggers)}")
    print(f"pointers  {len(pointers)} opcodes carry a require mask")
    print(f"engine.rs2 {len(sigs)} commands, {len(unmatched)} with no matching opcode")
    if unmatched:
        print(f"           {', '.join(unmatched)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

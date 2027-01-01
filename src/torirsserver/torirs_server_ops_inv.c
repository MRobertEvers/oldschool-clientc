/*
 * The inv domain's *moves* — one container to another, and a container to the
 * floor.
 *
 * Sixth of the per-domain opcode files (torirs_server_ops_db.c is the first and its
 * header states the contract): `ToriRSServer_ScriptCommand` offers each domain the
 * opcode in turn and each returns 1 when it handled it.
 *
 * Where LostCity puts it: engine, `engine/src/engine/script/handlers/InvOps.ts`
 * over `Player.invMoveFromSlot` / `invDel` / `invAdd`
 * (`engine/src/engine/entity/Player.ts:1679`). Primitives, there and here —
 * the *rule* that uses them (`~equip`, `~try_equip`, `~dropslot`) is content
 * in both trees.
 *
 * ------------------------------------------------------------------
 * What is here and what is deliberately not
 * ------------------------------------------------------------------
 *
 * `inv_moveitem` and its `_cert` / `_uncert` siblings moved here from
 * torirs_server_scripts.c's switch **unchanged in their three bank arms**, and grew a
 * fourth: a generic container-to-container move. The three bank arms come
 * first, byte for byte, so that no bank behaviour can change by this file
 * existing; the generic arm is what they used to fall past into
 *
 *     torirsserver: inv_moveitem %d -> %d is not modelled
 *
 * which is a printf and a silent no-op, and which every reference equip and
 * unequip path walks straight into (`inv_moveitem(inv, worn, …)`,
 * `inv_moveitem(worn, inv, …)`). Worth being precise about why that gap was
 * invisible: the opcode has a `case` label, so `gen_opcode_coverage.py` counted
 * it **covered**. Coverage is a question about labels, not about arms.
 *
 * The rest of the family — `inv_add`, `inv_del`, `inv_delslot`, `inv_getobj`,
 * `inv_itemspace`, `inv_movetoslot`, `inv_size`, `inv_total` … — stays in
 * torirs_server_scripts.c. They predate the split and moving them is a second change
 * wearing this one's clothes; `torirs_server_ops_obj.c` says the same about `oc_name`.
 * New inv opcodes land here.
 *
 * ------------------------------------------------------------------
 * Overflow goes on the floor, and that is ported rather than chosen
 * ------------------------------------------------------------------
 *
 * All three moves below can be asked to put more into a container than fits.
 * `InvOps.ts:339-348`, `:522-530` and `:245-253` all answer it the same way and
 * this is a port of that answer: whatever did not fit becomes a ground obj at
 * the player's own tile — **singly** for an unstackable obj (one pile per unit,
 * which is what makes twelve dropped bones twelve piles) and as one pile
 * otherwise.
 *
 * The duration is the reference's literal `200` in two of the three. Here it is
 * `ToriRSServer_Ids()->lootdrop_duration`, which is content's `^lootdrop_duration`
 * and is 200 — the same number, resolved through the pack rather than restated
 * in C, which is PORTING_GUIDE §2.4 item 2. `inv_dropslot` takes its duration
 * as an argument in both trees and does not need it.
 */

#include "torirs_server.h"
#include "torirs_server_bank.h"
#include "torirs_server_container.h"
#include "torirs_server_ids.h"
#include "torirs_server_shop.h"

#include "ss_opcode.h"
#include "ssvm.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

/**
 * Put `count` of `obj_id` on the floor under the player, the way `InvOps.ts`
 * does it: one pile per unit for an unstackable obj, one pile otherwise.
 *
 * Returns the ground slot of the **last** pile, or -1. `inv_dropslot` makes
 * that its active obj, which is the reference's `state.activeObj = floorObj`
 * inside the same loop — the last write wins there too.
 */
static int
spill_to_floor(
    struct ToriRSServer* srv,
    int obj_id,
    int count,
    int duration)
{
    struct ToriRSServerPlayer* player = srv->active_player;
    int last = -1;

    if( count <= 0 )
        return -1;
    if( !ToriRSServer_ObjInfo(obj_id)->stackable && count > 1 )
    {
        for( int i = 0; i < count; i++ )
            last = ToriRSServer_WorldObjAddOwned(srv, TORIRSSERVER_GROUND_OWNER_PLAYER,
                                                 player->name37, obj_id, 1, player->x, player->z,
                                                 player->level, duration);
        return last;
    }
    return ToriRSServer_WorldObjAddOwned(srv, TORIRSSERVER_GROUND_OWNER_PLAYER, player->name37,
                                         obj_id, count, player->x, player->z, player->level,
                                         duration);
}

/*
 * One floor add out of a container, owned by the player the container belongs
 * to (`row->owner`), so an ironman cannot take what somebody else dropped. A
 * world row has no owner and drops for nobody.
 */
static int
floor_add_from(
    struct ToriRSServer* srv,
    const struct ToriRSServerContainer* row,
    int obj_id,
    int count,
    int32_t coord,
    int duration)
{
    return ToriRSServer_WorldObjAddOwned(
        srv, row->owner ? TORIRSSERVER_GROUND_OWNER_PLAYER : TORIRSSERVER_GROUND_OWNER_NONE,
        row->owner ? row->owner->name37 : 0, obj_id, count, ToriRSServer_CoordX(coord),
        ToriRSServer_CoordZ(coord), ToriRSServer_CoordLevel(coord), duration);
}

/** The container `inv_id` names, aborting the script having said so. */
static struct ToriRSServerContainer*
container(
    struct SSVM_State* state,
    int32_t inv_id,
    int opcode)
{
    struct ToriRSServer* srv = (struct ToriRSServer*)state->env->host.user;
    struct ToriRSServerPlayer* player =
        (struct ToriRSServerPlayer*)SSVM_Active(state, SSVM_ENT_PLAYER);
    struct ToriRSServerContainer* row =
        srv ? ToriRSServer_ContainerResolve(srv, player ? player : srv->active_player, inv_id) : NULL;

    if( !row )
        SSVM_Abort(state, "%s on unknown container %d", SSVM_OpcodeName(opcode), (int)inv_id);
    return row;
}

/** Take up to `count` of `obj_id` out, first matching slot first, and say how
 *  much came out. `Player.invDel` without its slot hint, which no caller here
 *  passes. */
static int
container_del(
    struct ToriRSServerContainer* row,
    int obj_id,
    int count)
{
    int remaining = count;

    for( int i = 0; i < row->slots && remaining > 0; i++ )
    {
        if( row->items[i].obj_id != obj_id )
            continue;
        if( row->items[i].count > remaining )
        {
            ToriRSServer_ContainerSet(row, i, obj_id, row->items[i].count - remaining);
            remaining = 0;
        }
        else
        {
            remaining -= row->items[i].count;
            /* Not `set(row, i, -1, 0)`: a shop's baseline slot empties to a
             * count of 0 and stays. This is the path a buy takes
             * (`inv_moveitem_uncert(%shop, inv, $obj, 1)`). */
            ToriRSServer_ContainerClearSlot(row, i);
        }
    }
    return count - remaining;
}

int
ToriRSServer_OpsInv(
    struct SSVM_State* state,
    int opcode,
    int dot)
{
    struct ToriRSServer* srv = (struct ToriRSServer*)state->env->host.user;

    (void)dot; /* SSVM_Active selects the dotted slot from state->dot. */

    switch( opcode )
    {
    /*
     * `[command,inv_movefromslot](inv $from_inv, inv $to_inv, int $from_slot)`
     * — engine.rs2:861. Three ints in, nothing out.
     *
     * `Player.invMoveFromSlot` (Player.ts:1679): empty the from-slot, add all
     * of it to the to-container, spill what did not fit.
     *
     * The reference **throws** on an empty from-slot rather than returning, and
     * that is ported as an abort rather than softened: `~try_equip` calls this
     * only inside `if (inv_getobj(inv, $inv_slot) ! null)`, so reaching it with
     * an empty slot means the caller's own test disagreed with the container,
     * and silently doing nothing there is how a swap half-happens.
     *
     * Note the reference's own use is `inv_movefromslot(inv, inv, $inv_slot)` —
     * from a container to *itself*. That is not a mistake and it is why the
     * body must delete before it adds: it is "move this to the first free slot
     * of the same container", which is what makes a stackable item that landed
     * in a swapped-out cell merge onto the stack it belongs to.
     */
    case SS_OP_INV_MOVEFROMSLOT:
    {
        int32_t from_inv;
        int32_t to_inv;
        int32_t from_slot;
        struct ToriRSServerContainer* from;
        struct ToriRSServerContainer* to;
        int obj_id;
        int count;
        int moved;

        if( !SSVM_PopInt(state, &from_slot) || !SSVM_PopInt(state, &to_inv) ||
            !SSVM_PopInt(state, &from_inv) )
            return 1;
        from = container(state, from_inv, opcode);
        to = container(state, to_inv, opcode);
        if( !from || !to )
            return 1;
        if( from_slot < 0 || from_slot >= from->slots )
        {
            SSVM_Abort(state, "inv_movefromslot: invalid from slot %d", (int)from_slot);
            return 1;
        }
        obj_id = from->items[from_slot].obj_id;
        count = from->items[from_slot].count;
        if( obj_id < 0 )
        {
            SSVM_Abort(state, "inv_movefromslot: slot %d is empty", (int)from_slot);
            return 1;
        }
        {
            /* A single unstackable unit carries its vars to wherever it
             * lands — see ToriRSServer_ItemVarsCopy. Snapshot before the source
             * slot is cleared; container_set would otherwise wipe them. */
            struct ToriRSServerItem saved = from->items[from_slot];
            int landed_slot = -1;

            ToriRSServer_ContainerSet(from, (int)from_slot, -1, 0);
            moved = ToriRSServer_ContainerAddOutSlot(to, obj_id, count, 0, &landed_slot);
            spill_to_floor(srv, obj_id, count - moved, ToriRSServer_Ids()->lootdrop_duration);
            if( landed_slot >= 0 )
                ToriRSServer_ItemVarsCopy(&to->items[landed_slot], &saved);
        }
        return 1;
    }

    /*
     * `[command,inv_dropslot](inv $inv, coord $coord, int $slot, int $duration)`
     * — engine.rs2:837. Four ints in, nothing out.
     *
     * `InvOps.ts:213`. Empty the slot and put what was in it on the floor at
     * `$coord`, singly for an unstackable obj, then make the last pile the
     * active obj so the caller can keep acting on it.
     *
     * Two halves of the reference are deliberately absent and both are data
     * this tree does not have: the `wealth_event` log (no such log), and the
     * `invType.protect` / `scope` access check (Phase 6a's inv field declares
     * only cache-native size; server policy remains deferred).
     * Neither changes what the drop does; both are stated so that a tree which
     * grows `inv.ini` knows this is one of the places that has to learn.
     *
     * `$coord` is honoured rather than assumed to be the player's tile: the
     * reference reads it, `~dropslot` passes `coord`, and a drop that ignored
     * it would be indistinguishable from a correct one until the first script
     * that drops somewhere else.
     */
    case SS_OP_INV_DROPSLOT:
    {
        int32_t inv_id;
        int32_t coord;
        int32_t slot;
        int32_t duration;
        struct ToriRSServerContainer* row;
        int obj_id;
        int count;
        int last = -1;

        if( !SSVM_PopInt(state, &duration) || !SSVM_PopInt(state, &slot) ||
            !SSVM_PopInt(state, &coord) || !SSVM_PopInt(state, &inv_id) )
            return 1;
        row = container(state, inv_id, opcode);
        if( !row )
            return 1;
        if( slot < 0 || slot >= row->slots )
        {
            SSVM_Abort(state, "inv_dropslot: invalid slot %d", (int)slot);
            return 1;
        }
        obj_id = row->items[slot].obj_id;
        count = row->items[slot].count;
        if( obj_id < 0 )
        {
            SSVM_Abort(state, "inv_dropslot: slot %d is empty", (int)slot);
            return 1;
        }
        ToriRSServer_ContainerSet(row, (int)slot, -1, 0);
        /* A floor add that fails is loud, not a deleted stack. This used to
         * empty the slot and ignore the -1 from ToriRSServer_WorldObjAdd, so a
         * full ground table made the stack vanish while the script carried on
         * as if it had been dropped. The slot gets back whatever did not land,
         * then the script aborts naming the drop. (Seam
         * matthew-mbp-m4-b63-seam1 noted_essence_drop_leaves_no_ground_obj: the
         * noted essence it was opened for DID land on the server -- the lost
         * half was the client's, app_obj_stack_build_model -- but nothing here
         * could have said so.) */
        if( !ToriRSServer_ObjInfo(obj_id)->stackable && count > 1 )
        {
            for( int i = 0; i < count; i++ )
            {
                last = floor_add_from(srv, row, obj_id, 1, coord, (int)duration);
                if( last < 0 )
                {
                    ToriRSServer_ContainerSet(row, (int)slot, obj_id, count - i);
                    SSVM_Abort(state,
                               "inv_dropslot: the floor refused obj %d (%d of %d not dropped) at "
                               "%d,%d,%d",
                               obj_id, count - i, count, ToriRSServer_CoordX(coord),
                               ToriRSServer_CoordZ(coord), ToriRSServer_CoordLevel(coord));
                    return 1;
                }
            }
        }
        else
        {
            last = floor_add_from(srv, row, obj_id, count, coord, (int)duration);
            if( last < 0 )
            {
                ToriRSServer_ContainerSet(row, (int)slot, obj_id, count);
                SSVM_Abort(state, "inv_dropslot: the floor refused obj %d x%d at %d,%d,%d", obj_id,
                           count, ToriRSServer_CoordX(coord), ToriRSServer_CoordZ(coord),
                           ToriRSServer_CoordLevel(coord));
                return 1;
            }
        }
        /* `state.activeObj = floorObj; state.pointerAdd(ActiveObj)` — the last
         * pile, because the reference's loop assigns on every iteration. The
         * handle rather than the slot, for the reason torirs_server_ops_obj.c's
         * header gives. Every add above landed, so `last` is a live slot. */
        assert(last >= 0);
        SSVM_SetActive(state, SSVM_ENT_OBJ, SSVM_PRIMARY,
                       (void*)ToriRSServer_WorldObjHandle(srv, last));
        return 1;
    }

    /*
     * `[command,inv_dropitem_delayed](inv $inv, coord $coord, obj $obj,
     * int $count, int $duration, int $delay)` — engine.rs2:847. Six ints in,
     * nothing out. `InvOps.ts:188`.
     *
     * Take the obj out of the container now, put it on the floor `$delay` ticks
     * from now, and let it lie there for `$duration`. The delay is the whole
     * reason the opcode exists: `player_ranged.rs2` fires it on the tick the
     * shot is loosed with the projectile's own flight time, so the arrow that
     * missed appears under the target as the arrow arrives. `inv_dropitem` would
     * put it there first and the projectile would then fly to a pile already
     * lying on the ground.
     *
     * Removing it now and landing it later is the reference's order too, and it
     * is what makes the quiver read correctly to a script running in between.
     *
     * Three differences from the reference, all the pre-existing gaps its
     * neighbours above already name: no `wealth_event`, no `invType.protect` /
     * scope check (only cache-native inv size is declared), and no receiver on the resulting pile
     * (`ToriRSServer_WorldObjAdd` has no receiver, so the drop is public — the same
     * gap `obj_find` states).
     *
     * Unlike `inv_dropslot` this does *not* make the pile the active obj: the
     * reference cannot, because at the point it returns there is no pile yet.
     */
    case SS_OP_INV_DROPITEM_DELAYED:
    {
        int32_t values[6];
        struct ToriRSServerContainer* row;
        int removed;

        for( int i = 5; i >= 0; i-- )
        {
            if( !SSVM_PopInt(state, &values[i]) )
                return 1;
        }
        row = container(state, values[0], opcode);
        if( !row )
            return 1;
        if( values[2] < 0 || values[3] <= 0 )
            return 1;

        /* Nothing is scheduled for an obj the container did not have. The
         * reference returns on `completed == 0` for the same reason: the drop
         * describes items that left an inventory, and none did. */
        removed = container_del(row, (int)values[2], (int)values[3]);
        if( removed <= 0 )
            return 1;
        ToriRSServer_WorldObjDelayedQueue(srv, row->owner, (int)values[5], (int)values[4],
                                        (int)values[2], removed, ToriRSServer_CoordX(values[1]),
                                        ToriRSServer_CoordZ(values[1]),
                                        ToriRSServer_CoordLevel(values[1]));
        return 1;
    }

    /*
     * `[command,inv_dropall](inv $inv, coord $coord, int $duration)` —
     * engine.rs2:929. `InvOps.ts` INV_DROPALL: empty every occupied slot onto
     * the floor at `$coord`. Wealth logging is omitted (no wealth log here).
     */
    case SS_OP_INV_DROPALL:
    {
        int32_t inv_id;
        int32_t coord;
        int32_t duration;
        struct ToriRSServerContainer* row;
        int last = -1;

        if( !SSVM_PopInt(state, &duration) || !SSVM_PopInt(state, &coord) ||
            !SSVM_PopInt(state, &inv_id) )
            return 1;
        row = container(state, inv_id, opcode);
        if( !row )
            return 1;
        for( int slot = 0; slot < row->slots; slot++ )
        {
            int obj_id = row->items[slot].obj_id;
            int count = row->items[slot].count;

            if( obj_id < 0 || count <= 0 )
                continue;
            ToriRSServer_ContainerSet(row, slot, -1, 0);
            if( !ToriRSServer_ObjInfo(obj_id)->stackable && count > 1 )
            {
                for( int i = 0; i < count; i++ )
                    last = floor_add_from(srv, row, obj_id, 1, coord, (int)duration);
            }
            else
            {
                last = floor_add_from(srv, row, obj_id, count, coord, (int)duration);
            }
        }
        if( last >= 0 )
            SSVM_SetActive(state, SSVM_ENT_OBJ, SSVM_PRIMARY,
                           (void*)ToriRSServer_WorldObjHandle(srv, last));
        return 1;
    }

    /*
     * inv_moveitem / _cert / _uncert — engine.rs2:873, :869, :871.
     * `(inv $from, inv $to, obj $obj, int $count)`, nothing out.
     *
     * The three bank arms below are what this opcode has always done and are
     * moved here unchanged. The cert pair is what makes a bank hold one stack
     * of an item rather than two: depositing un-notes on the way in, and
     * withdrawing notes on the way out only if the caller asked for it. Both
     * directions go through ToriRSServer_Bank, which owns the space checks and their
     * three messages.
     *
     * The generic arm is appended **after** them, so the bank cannot change
     * behaviour by this arm existing. It is `InvOps.ts:499`: delete from the
     * source, add what actually came out to the destination, spill the rest.
     * Deleting first is the reference's order and it matters for
     * `inv_moveitem(worn, inv, …)` on a full backpack — take the item off the
     * body, fail to place it, and it lands at your feet rather than being
     * duplicated or destroyed.
     *
     * `_cert` / `_uncert` fall into the generic arm too, and there they DO
     * convert — see the note-link block inside it. They did not, once, and the
     * shop sell path is what that cost: `inv_moveitem_uncert(inv, %shop, ...)`
     * moved the noted id onto the shelf, so content had to uncert the obj
     * before calling, and then the delete looked for an item the backpack had
     * never held. Both forms are identity for an obj with no other form, so
     * every equip, unequip and non-noted move is unchanged.
     */
    case SS_OP_INV_MOVEITEM:
    case SS_OP_INV_MOVEITEM_CERT:
    case SS_OP_INV_MOVEITEM_UNCERT:
    {
        int32_t from_inv;
        int32_t to_inv;
        int32_t obj_id;
        int32_t count;

        if( !SSVM_PopInt(state, &count) || !SSVM_PopInt(state, &obj_id) ||
            !SSVM_PopInt(state, &to_inv) || !SSVM_PopInt(state, &from_inv) )
            return 1;
        if( from_inv == ToriRSServer_Ids()->inv_bank )
        {
            int slot = -1;

            for( int i = 0; i < srv->active_player->bank.size; i++ )
                if( srv->active_player->bank.slots[i].obj_id == obj_id )
                    slot = i;
            if( slot < 0 )
                return 1;
            /* The opcode decides the form, not the bank's own note toggle:
             * `inv_moveitem_cert` means "as a note" wherever it is called
             * from. Set the flag, move, put it back. */
            {
                int saved = srv->active_player->bank.note_mode;

                srv->active_player->bank.note_mode = opcode == SS_OP_INV_MOVEITEM_CERT;
                ToriRSServer_BankWithdraw(srv, slot, (int)count);
                srv->active_player->bank.note_mode = saved;
            }
            return 1;
        }
        if( to_inv == ToriRSServer_Ids()->inv_bank && from_inv == ToriRSServer_Ids()->inv_backpack )
        {
            for( int i = 0; i < TORIRSSERVER_INV_SLOTS && count > 0; i++ )
            {
                if( srv->active_player->inv[i].obj_id != obj_id )
                    continue;
                count -= ToriRSServer_BankDeposit(srv, i, (int)count);
            }
            return 1;
        }
        if( to_inv == ToriRSServer_Ids()->inv_bank && from_inv == ToriRSServer_Ids()->inv_worn )
        {
            /* Straight off the body and into the bank, which is what the
             * deposit-worn button is. Going via the backpack would need a free
             * slot the player may not have. */
            for( int i = 0; i < TORIRSSERVER_WORN_SLOTS && count > 0; i++ )
            {
                if( srv->active_player->worn[i].obj_id != obj_id )
                    continue;
                count -= ToriRSServer_BankDepositWorn(srv, i, (int)count);
            }
            return 1;
        }
        {
            struct ToriRSServerContainer* from = container(state, from_inv, opcode);
            struct ToriRSServerContainer* to = container(state, to_inv, opcode);
            int taken;
            int moved;
            struct ToriRSServerItem saved;
            int carry_vars = 0;
            int landed_slot = -1;
            int dest_obj = (int)obj_id;

            if( !from || !to )
                return 1;
            /*
             * `_cert` / `_uncert` change the *form* on the way across, and
             * outside the bank that is the whole point of the two extra
             * opcodes: `inv_moveitem_uncert(inv, %shop, $obj, $n)` is how a
             * shop takes a **noted** item off the player and puts the real one
             * on its shelf. This used to fall into the plain move, which meant
             * the shop had to be handed an already-uncerted id — and then
             * `container_del` looked for an obj the backpack was not holding,
             * took nothing, and the whole sale was a click that did nothing.
             *
             * The link itself is the same one `oc_cert` / `oc_uncert` read
             * (torirs_server_scripts.c): a note record names the item it stands for,
             * and `cert_id` is the reverse index. Both are identity for an obj
             * with no other form, so every non-noted move — every equip,
             * unequip and ordinary sale — is byte for byte what it was.
             */
            {
                const struct ToriRSServerObjInfo* info = ToriRSServer_ObjInfo((int)obj_id);

                if( opcode == SS_OP_INV_MOVEITEM_UNCERT && info->noted_template >= 0 &&
                    info->noted_id >= 0 )
                    dest_obj = info->noted_id;
                else if( opcode == SS_OP_INV_MOVEITEM_CERT && info->cert_id >= 0 )
                    dest_obj = info->cert_id;
            }
            /* A move of exactly one unstackable unit — every equip/unequip
             * call is this shape — carries that slot's vars to wherever it
             * lands (ToriRSServer_ItemVarsCopy). Snapshot before container_del
             * clears the source; container_del picks the same first matching
             * slot this loop does, so the snapshot and the deletion agree on
             * which slot. */
            if( count == 1 && !ToriRSServer_ObjInfo((int)obj_id)->stackable )
            {
                for( int i = 0; i < from->slots; i++ )
                {
                    if( from->items[i].obj_id == (int)obj_id )
                    {
                        saved = from->items[i];
                        carry_vars = 1;
                        break;
                    }
                }
            }
            taken = container_del(from, (int)obj_id, (int)count);
            if( taken <= 0 )
                return 1;
            moved = ToriRSServer_ContainerAddOutSlot(to, dest_obj, taken, 0, &landed_slot);
            spill_to_floor(srv, dest_obj, taken - moved, ToriRSServer_Ids()->lootdrop_duration);
            if( carry_vars && landed_slot >= 0 )
                ToriRSServer_ItemVarsCopy(&to->items[landed_slot], &saved);
        }
        return 1;
    }

    /*
     * `[command,both_moveinv](inv $from, inv $to)` — everything in the script's player's
     * `$from` into the second player's `$to`; `.both_moveinv` the other way round.
     * `InvOps.ts` BOTH_MOVEINV.
     *
     * One difference, on purpose. The reference puts what does not fit on the floor;
     * here it stays where it was, with its giver. Content asks for the room first
     * (trade.rs2), so neither happens in a trade, and if it ever did nothing is lost.
     *
     * Both are marked to be saved when the tick ends (`save_after_exchange`).
     */
    case SS_OP_BOTH_MOVEINV:
    {
        struct ToriRSServerPlayer* giver = (struct ToriRSServerPlayer*)SSVM_ActiveSlot(
            state, SSVM_ENT_PLAYER, dot ? SSVM_SECONDARY : SSVM_PRIMARY);
        struct ToriRSServerPlayer* taker = (struct ToriRSServerPlayer*)SSVM_ActiveSlot(
            state, SSVM_ENT_PLAYER, dot ? SSVM_PRIMARY : SSVM_SECONDARY);
        struct ToriRSServerContainer* from;
        struct ToriRSServerContainer* to;
        int32_t from_inv;
        int32_t to_inv;

        if( !SSVM_PopInt(state, &to_inv) || !SSVM_PopInt(state, &from_inv) )
            return 1;
        if( !giver || !taker || giver == taker )
        {
            SSVM_Abort(state, "both_moveinv needs two players");
            return 1;
        }
        from = ToriRSServer_ContainerResolve(srv, giver, from_inv);
        to = ToriRSServer_ContainerResolve(srv, taker, to_inv);
        if( !from || !to )
        {
            SSVM_Abort(
                state, "both_moveinv on unknown container %d or %d", (int)from_inv, (int)to_inv);
            return 1;
        }
        for( int slot = 0; slot < from->slots; slot++ )
        {
            struct ToriRSServerItem const item = from->items[slot];
            int landed_slot = -1;
            int moved;

            if( item.obj_id < 0 || item.count <= 0 )
                continue;
            moved = ToriRSServer_ContainerAddOutSlot(to, item.obj_id, item.count, 0, &landed_slot);
            if( landed_slot >= 0 )
                ToriRSServer_ItemVarsCopy(&to->items[landed_slot], &item);
            if( moved >= item.count )
                ToriRSServer_ContainerSet(from, slot, -1, 0);
            else if( moved > 0 )
                ToriRSServer_ContainerSet(from, slot, item.obj_id, item.count - moved);
        }
        giver->save_after_exchange = 1;
        taker->save_after_exchange = 1;
        return 1;
    }

    /*
     * `[command,inv_changeslot](inv $inv, namedobj $find, namedobj $replace,
     * int $replace_count)` — engine.rs2:829 (and `.inv_changeslot` at :831).
     * Four ints in, nothing out.
     *
     * `InvOps.ts:86`: walk the container from slot 0 and turn the **first** slot
     * holding `$find` into `$replace` × `$replace_count`. The reference
     * `return`s out of its own loop on the first match, and that is the whole
     * behaviour rather than an optimisation — `desert_heat.rs2` fires once a
     * tick and degrades *one* container of water per tick, so a body that
     * changed every match would empty a pack of four waterskins in one go.
     *
     * In place, and not `inv_del` + `inv_add`: the point of the opcode is that
     * the obj stays in the cell it was in, so a waterskin degrades where it lies
     * instead of jumping to the front of the backpack. That is exactly
     * `SS_OP_INV_SETSLOT`'s body, so this is a scan plus that one call, and the
     * registry's own mutator owns the dirty flag for both.
     *
     * A container that holds no `$find` is not an error — the reference's loop
     * simply ends — and it is not one here. What *is* an abort is an unknown
     * container, matching the reference's `throw new Error('inv is null')`.
     *
     * The two gaps its neighbours above already name apply here too and are not
     * re-stated per case: no `invType.protect` / scope check (the Phase-6a inv
     * field intentionally has no server policy), and `$find` / `$replace` are not validated against
     * `ObjTypeValid` because `ToriRSServer_ObjInfo` answers for every id.
     */
    case SS_OP_INV_CHANGESLOT:
    {
        int32_t values[4];
        struct ToriRSServerContainer* row;

        /* Call is inv_changeslot(inv, find, replace, replace_count) — pop into
         * values[0..3]. */
        for( int i = 3; i >= 0; i-- )
        {
            if( !SSVM_PopInt(state, &values[i]) )
                return 1;
        }
        row = container(state, values[0], opcode);
        if( !row )
            return 1;
        if( values[3] < 0 )
        {
            SSVM_Abort(state, "inv_changeslot replace count %d in container %d", values[3],
                       values[0]);
            return 1;
        }
        for( int slot = 0; slot < row->slots; slot++ )
        {
            /* The reference skips an empty cell before it compares, so an empty
             * cell can never match however `$find` is spelled. Empty is -1
             * here, so the guard is not redundant with the compare. */
            if( row->items[slot].obj_id < 0 )
                continue;
            if( row->items[slot].obj_id != (int)values[1] )
                continue;
            /* A zero replace count releases the cell rather than parking an obj
             * at a count no free-slot scan will reuse; `ToriRSServer_ContainerSet`
             * owns that rule and the two containers it does not apply to
             * (`zero_count_is_meaningful`). */
            ToriRSServer_ContainerSet(row, slot, (int)values[2], (int)values[3]);
            return 1;
        }
        return 1;
    }

    /*
     * `[command,inv_stockbase](inv $inv, obj $obj)(int)` — the shop half of
     * the inv namespace (docs/SHOPS_PLAN.md §3.2). `%shop`'s price formula
     * (`~price_mod` / `adjusted_item_cost_buying`/`_selling`) looks this up to
     * move price with distance from baseline stock; -1 means `$obj` has no
     * declared baseline in this shop's `.inv` definition, which `~price_mod`
     * reads as "no adjustment" rather than as an error — the general stores'
     * `allstock=yes` slots are exactly that case.
     *
     * A pure read off the definition table `torirs_server_shop.c` parsed at content
     * load; it does not touch the container, so an inv with no shop
     * definition at all (every non-shop container) simply answers -1.
     */
    case SS_OP_INV_STOCKBASE:
    {
        int32_t inv_id;
        int32_t obj_id;

        if( !SSVM_PopInt(state, &obj_id) || !SSVM_PopInt(state, &inv_id) )
            return 1;
        SSVM_PushInt(state, ToriRSServer_ShopStockbase(inv_id, obj_id));
        return 1;
    }

    /* `[command,inv_allstock](inv $inv)(boolean)` — whether `$inv` is a
     * general-store-style shop where a non-baseline slot decays to 0 rather
     * than staying wherever a sale left it (docs/SHOPS_PLAN.md §3.4). */
    case SS_OP_INV_ALLSTOCK:
    {
        int32_t inv_id;

        if( !SSVM_PopInt(state, &inv_id) )
            return 1;
        SSVM_PushInt(state, ToriRSServer_ShopAllstock(inv_id));
        return 1;
    }

    default:
        return 0;
    }
}

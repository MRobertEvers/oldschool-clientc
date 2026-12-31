#include "rs_cs2_dispatch.h"
#include "mem/torirs_mem.h"

#include "game/cs2_call.h"
#include "game/cs2_transmit.h"
#include "ui/uitree_layout.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void
RS_CS2_SetEventMouse(
    struct RS_CS2Host* host,
    int x,
    int y)
{
    assert(host);
    host->event_mouse_x = x;
    host->event_mouse_y = y;
}

void
RS_CS2_SetEventKey(
    struct RS_CS2Host* host,
    int key_typed,
    int key_pressed)
{
    assert(host);
    host->event_key_typed = key_typed;
    host->event_key_pressed = key_pressed;
}

void
RS_CS2_SetEventOp(
    struct RS_CS2Host* host,
    int op_index,
    int op_subindex)
{
    assert(host);
    host->event_op_index = op_index;
    host->event_op_subindex = op_subindex;
}

void
RS_CS2_SyncKeyState(
    struct RS_CS2Host* host,
    struct LibToriRS_Input const* input)
{
    assert(host);
    assert(input);
    memcpy(host->osrs_key_held, input->osrs_key_held, sizeof(host->osrs_key_held));
    memcpy(host->osrs_key_pressed, input->osrs_key_pressed, sizeof(host->osrs_key_pressed));
}

void
RS_CS2_SyncMouseState(
    struct RS_CS2Host* host,
    struct LibToriRS_Input const* input)
{
    int mx;
    int my;

    assert(host);
    assert(input);
    mx = input->curr.mouse_x;
    my = input->curr.mouse_y;
    /* Off-canvas reads as (-1,-1): scripts test mouse_getx() = -1 to decide the
     * pointer left the client and tear their hover chrome down. */
    if( mx < 0 || my < 0 || mx >= UITREE_LAYOUT_ROOT_W || my >= UITREE_LAYOUT_ROOT_H )
    {
        mx = -1;
        my = -1;
    }
    host->mouse_x = mx;
    host->mouse_y = my;
}

void
RS_CS2_SetEventDragTarget(
    struct RS_CS2Host* host,
    struct UITree const* tree,
    int target_id)
{
    assert(host);
    assert(tree);
    host->event_drag_target_id = target_id;
    host->event_drag_target_child_index = -1;
    if( target_id >= 0 )
    {
        int32_t tidx = UITree_FindByComponentId(tree, target_id);
        if( tidx >= 0 && UITree_CompDynamic(tree, tidx) )
        {
            int32_t const parent = UITree_CompParent(tree, tidx);
            host->event_drag_target_child_index = UITree_CompDynamicChildIndex(tree, tidx);
            /* A runtime child has no independent gamepack component address:
             * event_drop is its owner's packed component id and
             * event_dropsubid is the dynamic index, exactly like event_com /
             * event_comsubid (cs2_int_argument).  The C-only allocated node id must
             * never leak into CS2 or same-container reorder hooks return early. */
            if( parent >= 0 && (uint32_t)parent < tree->component_count )
                host->event_drag_target_id = UITree_CompComponentId(tree, parent);
        }
    }
}

void
RS_CS2_DispatchNodeHook(
    struct RS_CS2Host* host,
    int component_id,
    struct UITree const* tree,
    int32_t node,
    enum UITreeHookKind kind)
{
    struct UITreeRuntimeScriptHook hook;

    assert(host);
    assert(tree);
    hook = UITree_Hook(tree, node, kind);
    RS_CS2_DispatchHook(host, component_id, &hook);
}

int
RS_CS2_HookIsSet(
    int component_id,
    struct UITreeRuntimeScriptHook const* hook)
{
    return hook && hook->script_id > 0 && component_id >= 0;
}

void
RS_CS2_DispatchHook(
    struct RS_CS2Host* host,
    int component_id,
    struct UITreeRuntimeScriptHook const* hook)
{
    struct RS_CS2Call call;
    char const* strs[UITREE_HOOK_STR_ARG_MAX];
    int ints[UITREE_HOOK_ARG_MAX];

    assert(host);
    /* An unset hook (NULL, or no script) is the dozens of dispatch sites'
     * common case: tested once, here. */
    if( !RS_CS2_HookIsSet(component_id, hook) )
        return;
    call = RS_CS2_CallMake(hook->script_id, component_id);
    UITree_HookStrArgv(hook, strs, UITREE_HOOK_STR_ARG_MAX);
    call.count = UITree_HookArgsCopy(hook, ints, UITREE_HOOK_ARG_MAX);
    call.ints = ints;
    call.str_mask = hook->str_mask;
    call.strs = strs;
    call.str_count = hook->str_argc;
    RS_CS2_Raise(host, &call, NULL);
}

int
RS_CS2_RaiseResizes(struct RS_CS2Host* host)
{
    int raised = 0;

    assert(host);
    assert(host->tree);
    while( host->resizes.count > 0 )
    {
        int32_t const node =
            UITree_ResolveRef(host->tree, *(struct UITreeNodeRef const*)RS_CS2Records_Head(&host->resizes));

        RS_CS2Records_Drop(&host->resizes);
        if( node < 0 )
            continue;
        RS_CS2_DispatchNodeHook(
            host, UITree_CompComponentId(host->tree, node), host->tree, node, UITREE_HOOK_ON_RESIZE);
        raised++;
    }
    return raised;
}

static struct RS_CS2Call
rs_cs2_script_call(
    int script_id,
    int const* int_args,
    int arg_count,
    uint64_t str_mask,
    char const* const* str_args,
    int str_arg_count)
{
    struct RS_CS2Call call = RS_CS2_CallMake(script_id, -1);

    call.ints = int_args;
    call.count = arg_count;
    call.str_mask = str_mask;
    call.strs = str_args;
    call.str_count = str_arg_count;
    return call;
}

void
RS_CS2_RunScript(
    struct RS_CS2Host* host,
    int script_id,
    int const* int_args,
    int arg_count,
    uint64_t str_mask,
    char const* const* str_args,
    int str_arg_count)
{
    struct RS_CS2Call const call =
        rs_cs2_script_call(script_id, int_args, arg_count, str_mask, str_args, str_arg_count);

    assert(host);
    /* No such script in this cache's role table: the caller asks for one by
     * role, and a role may name none. */
    if( script_id <= 0 )
        return;
    RS_CS2_Raise(host, &call, NULL);
}

void
RS_CS2_RunScriptLong(
    struct RS_CS2Host* host,
    int* join,
    int script_id,
    int const* int_args,
    int arg_count,
    uint64_t str_mask,
    char const* const* str_args,
    int str_arg_count,
    uint64_t long_mask,
    int64_t const* long_args)
{
    struct RS_CS2Call call =
        rs_cs2_script_call(script_id, int_args, arg_count, str_mask, str_args, str_arg_count);

    assert(host);
    if( script_id <= 0 )
        return;
    call.long_mask = long_mask;
    call.longs = long_args;
    RS_CS2_Raise(host, &call, join);
}

void
RS_CS2_RunScriptAsSubject(
    struct RS_CS2Host* host,
    int script_id,
    struct RS_ClientOpContext const* subject)
{
    struct RS_CS2Call call = RS_CS2_CallMake(script_id, -1);

    assert(host);
    assert(subject);
    if( script_id <= 0 )
        return;
    call.subject = subject;
    RS_CS2_Raise(host, &call, NULL);
}

/*
 * Every dirty flag RS_CS2_PumpTransmits consumes, in ONE place.
 *
 * There used to be two enumerations of these — the early-return guard at the
 * top of the pump, and the clear-down at the bottom — and they drifted. The
 * clear-down listed `stat_transmit_dirty`; the guard did not. Its branch landed
 * after the guard was written, and the two flags added later (misc, friend)
 * were each appended to the guard while stat stayed missing.
 *
 * What that cost: a stat-only tick — UPDATE_STAT with no varp, no container and
 * no run-energy change, which is exactly what an xp gain is — took the early
 * return. The dispatch never ran AND the flag was never cleared (the clear-down
 * is past the return), so it sat set until some unrelated change happened to
 * open the guard, and then fired once for everything piled up behind it.
 * Measured before the fix: 447 consecutive ticks held on one `::setlevel`, and
 * two stat changes delivered as a single dispatch. For the XP-drop panel that
 * is not a late drop, it is a merged one, and interface 122 drew nothing at all
 * — which read for a long time as a CS2 VM bug in script 1004 rather than as
 * four missing characters here.
 *
 * So the guard is no longer a hand-written condition list. It is this table,
 * and a flag added here is a guard key automatically. The pump also asserts the
 * table is empty on the way out, which catches the dual defect: a flag that
 * gains a guard key but not a clear-down re-dispatches on every tick forever.
 */
#define RS_CS2_DIRTY_FLAG_CAP 16

static size_t
rs_cs2_dirty_flags(
    struct RS_CS2Host* host,
    int** out)
{
    size_t n = 0;

    out[n++] = &host->widgets_loaded_dirty;
    out[n++] = &host->var_transmit_dirty;
    out[n++] = &host->inv_transmit_dirty;
    out[n++] = &host->stat_transmit_dirty;
    out[n++] = &host->misc_transmit_dirty;
    out[n++] = &host->friend_transmit_dirty;
    out[n++] = &host->chat_transmit_dirty;
    out[n++] = &host->clan_transmit_dirty;
    out[n++] = &host->stock_transmit_dirty;
    out[n++] = &host->active_offers_transmit_dirty;
    out[n++] = &host->clan_settings_transmit_dirty;
    out[n++] = &host->clan_channel_transmit_dirty;
    assert(n <= RS_CS2_DIRTY_FLAG_CAP);
    return n;
}

size_t
RS_CS2_TransmitDirtyFlagCount(void)
{
    int* flags[RS_CS2_DIRTY_FLAG_CAP];
    struct RS_CS2Host probe;

    /* Only the count is wanted, and rs_cs2_dirty_flags takes addresses rather
     * than dereferencing, so nothing here is read. A real (zeroed) host rather
     * than a NULL one because member offsets off NULL are UB by the letter. */
    memset(&probe, 0, sizeof(probe));
    return rs_cs2_dirty_flags(&probe, flags);
}

int
RS_CS2_TransmitsPending(struct RS_CS2Host* host)
{
    int* flags[RS_CS2_DIRTY_FLAG_CAP];
    size_t count;
    size_t i;

    assert(host);
    count = rs_cs2_dirty_flags(host, flags);
    for( i = 0; i < count; i++ )
    {
        if( *flags[i] )
            return 1;
    }
    return 0;
}

/* The channels with no trigger lists: every widget that holds the hook runs
 * when the channel's flag is up, in this order. Gated on a real change and not
 * on an unhide, because a listener rebuilds a whole list. A line of chat is the
 * client's own and has no server repaint behind it: this pass is the only thing
 * that draws it. */
static void
rs_cs2_raise_unlisted(struct RS_CS2Host* host)
{
    struct
    {
        int dirty;
        enum UITreeHookKind hook;
    } const channels[] = {
        { host->misc_transmit_dirty,          UITREE_HOOK_ON_MISC_TRANSMIT          },
        { host->friend_transmit_dirty,        UITREE_HOOK_ON_FRIEND_TRANSMIT        },
        { host->chat_transmit_dirty,          UITREE_HOOK_ON_CHAT_TRANSMIT          },
        { host->clan_transmit_dirty,          UITREE_HOOK_ON_CLAN_TRANSMIT          },
        { host->stock_transmit_dirty,         UITREE_HOOK_ON_STOCK_TRANSMIT         },
        { host->active_offers_transmit_dirty, UITREE_HOOK_ON_ACTIVE_OFFERS_TRANSMIT },
        { host->clan_settings_transmit_dirty, UITREE_HOOK_ON_CLAN_SETTINGS_TRANSMIT },
        { host->clan_channel_transmit_dirty,  UITREE_HOOK_ON_CLAN_CHANNEL_TRANSMIT  },
    };

    for( size_t i = 0; i < sizeof(channels) / sizeof(channels[0]); i++ )
        if( channels[i].dirty )
            RS_CS2_RaiseTreeHooks(host, channels[i].hook, 1);
}

/* Down before anything runs: a listener's own changes are the next round's. */
static void
rs_cs2_clear_dirty(struct RS_CS2Host* host)
{
    int* flags[RS_CS2_DIRTY_FLAG_CAP];
    size_t const count = rs_cs2_dirty_flags(host, flags);

    for( size_t i = 0; i < count; i++ )
        *flags[i] = 0;
    host->var_changed_count = 0;
    host->var_changed_all = 0;
    host->inv_changed_count = 0;
    host->inv_changed_all = 0;
    host->stat_changed_count = 0;
    host->stat_changed_all = 0;
}

void
RS_CS2_PumpTransmits(struct RS_CS2Host* host)
{
    assert(host);
    assert(host->main_queue);
    if( !RS_CS2_TransmitsPending(host) )
        return;
    /* A settle is owed even when nothing below finds a listener. */
    host->main_queue->frame_settle_pending = 1;

    /*
     * The three channels with lists. A change runs the listeners that name it;
     * an unhide runs those that noted a change while hidden, and only those.
     * The skills are the one channel told what changed: the XP drop panel's
     * listener has no list and compares the experience it was armed with
     * against the present (script1003, script1004).
     */
    if( host->inv_transmit_dirty )
        RS_CS2_RaiseTransmit(host, RS_CS2_TRANSMIT_INV, 0, NULL, 0);
    if( host->widgets_loaded_dirty )
        RS_CS2_RaiseTransmit(host, RS_CS2_TRANSMIT_INV, 1, NULL, 0);
    if( host->var_transmit_dirty )
        RS_CS2_RaiseTransmit(
            host,
            RS_CS2_TRANSMIT_VAR,
            0,
            host->var_changed_ids,
            host->var_changed_all ? 0 : host->var_changed_count);
    if( host->widgets_loaded_dirty )
        RS_CS2_RaiseTransmit(host, RS_CS2_TRANSMIT_VAR, 1, NULL, 0);
    if( host->stat_transmit_dirty )
        RS_CS2_RaiseTransmit(
            host,
            RS_CS2_TRANSMIT_STAT,
            0,
            host->stat_changed_ids,
            host->stat_changed_all ? 0 : host->stat_changed_count);
    if( host->widgets_loaded_dirty )
        RS_CS2_RaiseTransmit(host, RS_CS2_TRANSMIT_STAT, 1, NULL, 0);
    rs_cs2_raise_unlisted(host);

    rs_cs2_clear_dirty(host);
    assert(!RS_CS2_TransmitsPending(host));
}

/*
 * Who listens to what, and who is due. The listeners are in two places, and both are v3's: its
 * script host has tables of those that name varps, inventories and stats, and marks what has
 * changed; every other is a hook of a node of the interface. Here the marks become calls, in the
 * reference's order.
 */
#include "game/core.h"
#include "game/cs2_records.h"
#include "game/cs2_transmit.h"
#include "game/interface_changes.h"
#include "game/rs_clientop.h"
#include "game/rs_cs2_host.h"
#include "game/rs_worldmap.h"
#include "game/scripts_changes.h"
#include "interface/hooks.h"
#include "interface/interface.h"
#include "interface/item_cells.h"
#include "interface/nodes.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

/* The listeners of one channel, looked at one by one: the script of one can register and clear
 * others. */
struct ListenerPass
{
    struct UITreeNodeRef* listeners;
    int cap;
    int count;
    int at;
    int channel;   /* enum RS_CS2TransmitChannel */
    bool unhidden; /* only those that were hidden when it changed */
};

struct Listeners
{
    struct RS_CS2Records queued_operations; /* struct QueuedOperation */
    struct RS_CS2Records due_calls;         /* struct DueCall, in the order in which they run */
    struct ListenerPass pass;               /* the one that is under way */
    int stats[RS_CS2_HOST_VAR_CHANGED_MAX]; /* that changed, for the pass; none: any */
    int stat_count;

    /* Of the call that was given out last. */
    int ints[RS_CS2_CALL_ARGS_MAX];
    char const* strs[RS_CS2_CALL_STRS_MAX];
    struct RS_ClientOpContext subject;
};

void
GameCore_CreateListeners(struct GameCore* core)
{
    core->listeners = ToriMem_Calloc(ToriMem_Script(), 1, sizeof(*core->listeners));
    assert(core->listeners);
}

void
GameCore_FreeListeners(struct GameCore* core)
{
    RS_CS2Records_Free(&core->listeners->queued_operations);
    RS_CS2Records_Free(&core->listeners->due_calls);
    ToriMem_Free(ToriMem_Script(), core->listeners->pass.listeners);
    ToriMem_Free(ToriMem_Script(), core->listeners);
    core->listeners = NULL;
}

void
GameCore_ClearDueListeners(struct GameCore* core)
{
    RS_CS2Records_Clear(&core->listeners->due_calls);
    core->listeners->pass.at = core->listeners->pass.count = 0;
}

bool
GameCore_FindHook(
    struct GameCore* core,
    int32_t node,
    int kind,
    struct RS_CS2Call* out)
{
    struct InterfaceHook hook;

    assert(out);
    if( !Interface_FindHook(core->interface, node, (enum UITreeHookKind)kind, &hook) )
        return false;
    *out = RS_CS2_CallMake(hook.script, hook.component);
    out->ints = hook.ints;
    out->count = hook.count;
    out->str_mask = hook.strings;
    out->strs = hook.texts;
    out->str_count = hook.text_count;
    return true;
}

enum DueCallKind
{
    DUE_HOOK, /* of a node, with the arguments that it has now: a script can set it anew before its
                 turn */
    DUE_PASS, /* the listeners of a channel */
    DUE_SUBJECT_SCRIPT, /* a script about somebody or some place */
};

struct DueCall
{
    int kind;
    int script_or_channel; /* the channel; the script */
    bool unhidden;
    struct UITreeNodeRef node;
    struct RS_CS2Call call; /* DUE_HOOK's: its ints and then its strings are behind the record */
    struct RS_ClientOpContext subject; /* DUE_SUBJECT_SCRIPT's */
};

static struct DueCall*
add_due_call(
    struct GameCore* core,
    enum DueCallKind kind,
    int what,
    size_t behind)
{
    struct DueCall* const d = RS_CS2Records_Push(&core->listeners->due_calls, sizeof(*d) + behind);

    d->kind = kind;
    d->script_or_channel = what;
    return d;
}

static void
add_due_hook(
    struct GameCore* core,
    int32_t node,
    enum UITreeHookKind kind)
{
    struct RS_CS2Call call;
    size_t ints;
    size_t strings = 0;
    struct DueCall* d;
    char* at;

    if( !GameCore_FindHook(core, node, kind, &call) )
        return;
    ints = (size_t)call.count * sizeof(int);
    for( int i = 0; i < call.str_count; i++ )
        strings += strlen(call.strs[i]) + 1;
    d = add_due_call(core, DUE_HOOK, 0, ints + strings);
    d->node = Interface_NodeRef(core->interface, node);
    d->call = call;
    at = (char*)(d + 1);
    memcpy(at, call.ints, ints);
    at += ints;
    for( int i = 0; i < call.str_count; i++ )
    {
        size_t const length = strlen(call.strs[i]) + 1;

        memcpy(at, call.strs[i], length);
        at += length;
    }
}

/* The record goes, but what it points to stays until the next one is noted: the script has read it
 * by then. */
static bool
take_due_hook(
    struct GameCore* core,
    struct DueCall const* d,
    struct RS_CS2Call* out)
{
    char const* at = (char const*)(d + 1);

    if( Interface_ResolveNode(core->interface, d->node) < 0 )
        return false;
    *out = d->call;
    out->ints = (int const*)(void const*)at;
    at += (size_t)out->count * sizeof(int);
    out->strs = core->listeners->strs;
    for( int i = 0; i < out->str_count; i++ )
    {
        core->listeners->strs[i] = at;
        at += strlen(at) + 1;
    }
    return true;
}

/* ---- who is due ---- */

void
GameCore_QueueSubjectScript(
    struct GameCore* core,
    int script,
    struct RS_ClientOpContext const* subject)
{
    assert(core);
    assert(subject);
    assert(script > 0);
    /* Of a tile once, however often it is told. */
    for( struct DueCall const* d =
             subject->kind == RS_CLIENTOP_TILE && core->listeners->due_calls.count
                 ? RS_CS2Records_Head(&core->listeners->due_calls)
                 : NULL;
         d;
         d = RS_CS2Records_Next(&core->listeners->due_calls, d) )
        if( d->kind == DUE_SUBJECT_SCRIPT && d->script_or_channel == script &&
            d->subject.kind == RS_CLIENTOP_TILE && d->subject.coord == subject->coord )
            return;
    add_due_call(core, DUE_SUBJECT_SCRIPT, script, 0)->subject = *subject;
}

/* ---- the marks become calls ---- */

/* The channels without a list of ids: every component that is shown and has the hook. */
static void
add_due_hooks(
    struct GameCore* core,
    int* mark,
    enum UITreeHookKind kind)
{
    int32_t node = -1;

    if( !*mark )
        return;
    *mark = 0;
    while( (node = Interface_NextListener(core->interface, kind, node)) >= 0 )
        add_due_hook(core, node, kind);
}

/* `mark`: something changed. `unhidden`: components are shown again, and those that slept through a
 * change are due. */
static void
add_due_pass(
    struct GameCore* core,
    int* mark,
    bool unhidden,
    enum RS_CS2TransmitChannel channel)
{
    if( *mark )
        add_due_call(core, DUE_PASS, channel, 0);
    *mark = 0;
    if( unhidden )
        add_due_call(core, DUE_PASS, channel, 0)->unhidden = true;
}

/* if_callonresize: once the layout is made, as the reference queues them behind its scripts. */
static void
add_due_resize_hooks(struct GameCore* core)
{
    struct RS_CS2Host* const h = core->cs2;

    while( h->resizes.count > 0 )
    {
        int32_t const node = Interface_ResolveNode(
            core->interface, *(struct UITreeNodeRef*)RS_CS2Records_Head(&h->resizes));

        if( node >= 0 )
            add_due_hook(core, node, UITREE_HOOK_ON_RESIZE);
        RS_CS2Records_Drop(&h->resizes);
    }
}

bool
GameCore_CollectDueListeners(struct GameCore* core)
{
    struct RS_CS2Host* const h = core->cs2;
    bool unhidden;

    assert(core);
    assert(!h->script_running);
    add_due_resize_hooks(core);

    unhidden = h->widgets_loaded_dirty;
    h->widgets_loaded_dirty = 0;
    if( h->stat_transmit_dirty )
    {
        core->listeners->stat_count = h->stat_changed_all ? 0 : h->stat_changed_count;
        memcpy(core->listeners->stats, h->stat_changed_ids, sizeof(core->listeners->stats));
        h->stat_changed_count = h->stat_changed_all = 0;
    }
    h->var_changed_count = h->var_changed_all =
        0; /* the rings say it, to each listener by itself */
    h->inv_changed_count = h->inv_changed_all = 0;
    add_due_pass(core, &h->inv_transmit_dirty, unhidden, RS_CS2_TRANSMIT_INV);
    add_due_pass(core, &h->var_transmit_dirty, unhidden, RS_CS2_TRANSMIT_VAR);
    add_due_pass(core, &h->stat_transmit_dirty, unhidden, RS_CS2_TRANSMIT_STAT);
    add_due_hooks(core, &h->misc_transmit_dirty, UITREE_HOOK_ON_MISC_TRANSMIT);
    add_due_hooks(core, &h->friend_transmit_dirty, UITREE_HOOK_ON_FRIEND_TRANSMIT);
    add_due_hooks(core, &h->chat_transmit_dirty, UITREE_HOOK_ON_CHAT_TRANSMIT);
    add_due_hooks(core, &h->clan_transmit_dirty, UITREE_HOOK_ON_CLAN_TRANSMIT);
    add_due_hooks(core, &h->stock_transmit_dirty, UITREE_HOOK_ON_STOCK_TRANSMIT);
    add_due_hooks(core, &h->active_offers_transmit_dirty, UITREE_HOOK_ON_ACTIVE_OFFERS_TRANSMIT);
    add_due_hooks(core, &h->clan_settings_transmit_dirty, UITREE_HOOK_ON_CLAN_SETTINGS_TRANSMIT);
    add_due_hooks(core, &h->clan_channel_transmit_dirty, UITREE_HOOK_ON_CLAN_CHANNEL_TRANSMIT);
    return core->listeners->due_calls.count > 0;
}

/* In the order of the reference's walk through the interface: a timer reads what those before it
 * wrote in this cycle. That of a hidden component does not run. */
void
GameCore_BeginListenerCycle(struct GameCore* core)
{
    int32_t node;
    int at = 0;

    assert(core);
    RS_CS2Host_Tick(core->cs2);
    (void)RS_WorldMap_Cycle(core->cs2->worldmap); /* it glides, and what is searched for flashes */
    while( (node = Interface_NextTimer(core->interface, &at)) >= 0 )
        add_due_hook(core, node, UITREE_HOOK_ON_TIMER);
}

/* ---- one pass over a channel ---- */

struct ListenerTable
{
    struct RS_CS2TransmitHook* hooks;
    int count;
    uint32_t serial;
    int const*
        ring; /* what the last changes were; NULL for stats, which are told by Listeners.stats */
};

static struct ListenerTable
get_listener_table(
    struct RS_CS2Host* h,
    int channel)
{
    if( channel == RS_CS2_TRANSMIT_INV )
        return (struct ListenerTable){ h->inv_transmit_hooks,
                                       h->inv_transmit_hook_count,
                                       h->inv_change_serial,
                                       h->inv_changed_ring };
    if( channel == RS_CS2_TRANSMIT_VAR )
        return (struct ListenerTable){ h->var_transmit_hooks,
                                       h->var_transmit_hook_count,
                                       h->var_change_serial,
                                       h->var_changed_ring };
    assert(channel == RS_CS2_TRANSMIT_STAT);
    return (struct ListenerTable){
        h->stat_transmit_hooks, h->stat_transmit_hook_count, h->stat_change_serial, NULL
    };
}

static void
begin_pass(
    struct GameCore* core,
    struct DueCall const* d)
{
    struct ListenerTable const table = get_listener_table(core->cs2, d->script_or_channel);
    struct ListenerPass* const p = &core->listeners->pass;

    if( table.count > p->cap )
    {
        p->cap = table.count * 2;
        p->listeners =
            ToriMem_Realloc(ToriMem_Script(), p->listeners, (size_t)p->cap * sizeof(*p->listeners));
        assert(p->listeners);
    }
    for( int i = 0; i < table.count; i++ )
        p->listeners[i] = table.hooks[i].ref;
    p->count = table.count;
    p->at = 0;
    p->channel = d->script_or_channel;
    p->unhidden = d->unhidden;
}

static bool
is_same_node(
    struct UITreeNodeRef a,
    struct UITreeNodeRef b)
{
    return a.tree_instance == b.tree_instance && a.index == b.index &&
           a.incarnation == b.incarnation;
}

/* It stood at `at` when the pass began; others may have gone since. NULL: it has gone itself. */
static struct RS_CS2TransmitHook*
find_listener(
    struct ListenerTable const* table,
    struct UITreeNodeRef node,
    int at)
{
    if( !node.incarnation )
        return NULL;
    if( at < table->count && is_same_node(node, table->hooks[at].ref) )
        return &table->hooks[at];
    for( int i = 0; i < table->count; i++ )
        if( is_same_node(node, table->hooks[i].ref) )
            return &table->hooks[i];
    return NULL;
}

/* Has something in its list changed since it last looked? */
static bool
has_new_changes(
    struct GameCore const* core,
    struct ListenerTable const* table,
    struct RS_CS2TransmitHook const* hook)
{
    if( table->ring )
        return hook->last_seen_serial < table->serial && RS_CS2_TransmitHookDue(
                                                             hook->trigger_ids,
                                                             hook->trigger_count,
                                                             hook->last_seen_serial,
                                                             table->serial,
                                                             table->ring);
    if( hook->last_seen_serial >= table->serial )
        return false;
    if( core->listeners->stat_count == 0 || hook->trigger_count <= 0 )
        return true;
    for( int i = 0; i < core->listeners->stat_count; i++ )
        if( RS_CS2_TriggersContain(
                hook->trigger_ids, hook->trigger_count, core->listeners->stats[i]) )
            return true;
    return false;
}

static bool
is_listener_due(
    struct GameCore const* core,
    struct ListenerTable const* table,
    struct RS_CS2TransmitHook* hook)
{
    if( core->listeners->pass.unhidden ? !hook->pending_unhide
                                       : !has_new_changes(core, table, hook) )
    {
        /* One that looked and found nothing has looked. The stats have no ring to look in later. */
        if( !core->listeners->pass.unhidden && table->ring )
            hook->last_seen_serial = table->serial;
        return false;
    }
    if( Interface_IsHiddenByGame(core->interface, hook->component_id) )
    {
        if( !core->listeners->pass.unhidden )
        {
            hook->pending_unhide = 1;
            hook->last_seen_serial = table->serial;
        }
        return false;
    }
    hook->last_seen_serial = table->serial;
    hook->pending_unhide = 0;
    return hook->script_id > 0;
}

static bool
next_pass_call(
    struct GameCore* core,
    struct RS_CS2Call* out)
{
    struct ListenerPass* const p = &core->listeners->pass;

    while( p->at < p->count )
    {
        struct ListenerTable const table = get_listener_table(core->cs2, p->channel);
        struct UITreeNodeRef const node = p->listeners[p->at];
        struct RS_CS2TransmitHook* const hook = find_listener(&table, node, p->at);

        p->at++;
        if( !hook || Interface_ResolveNode(core->interface, node) < 0 ||
            !is_listener_due(core, &table, hook) )
            continue;
        /* Copied: its script may write to the table. */
        *out = RS_CS2_CallMake(hook->script_id, hook->component_id);
        out->count = hook->int_arg_count;
        memcpy(core->listeners->ints, hook->int_args, sizeof(hook->int_args));
        out->ints = core->listeners->ints;
        out->str_mask = hook->str_arg_mask;
        for( int i = 0; i < hook->str_arg_count; i++ )
            core->listeners->strs[i] = hook->str_args[i]; /* read before the script begins */
        out->strs = core->listeners->strs;
        out->str_count = hook->str_arg_count;
        return true;
    }
    return false;
}

bool
GameCore_NextDueListener(
    struct GameCore* core,
    struct RS_CS2Call* out)
{
    assert(core);
    assert(out);
    while( !next_pass_call(core, out) )
    {
        struct DueCall const* d;
        bool found = true;

        if( core->listeners->due_calls.count == 0 )
            return false;
        d = RS_CS2Records_Head(&core->listeners->due_calls);
        if( d->kind == DUE_PASS )
        {
            begin_pass(core, d);
            found = false;
        }
        else if( d->kind == DUE_HOOK )
            found = take_due_hook(core, d, out);
        else
        {
            core->listeners->subject = d->subject;
            *out = RS_CS2_CallMake(d->script_or_channel, -1);
            out->subject = &core->listeners->subject;
        }
        RS_CS2Records_Drop(&core->listeners->due_calls);
        if( found )
            return true;
    }
    return true;
}

/* ---- what a script picked, for its end ---- */

struct QueuedOperation
{
    struct UITreeNodeRef node;
    int obj;
    int op;
};

void
GameCore_QueueOperation(
    struct GameCore* core,
    int32_t node,
    int op)
{
    struct QueuedOperation* const p =
        RS_CS2Records_Push(&core->listeners->queued_operations, sizeof(*p));

    assert(node >= 0);
    p->node = Interface_NodeRef(core->interface, node);
    p->obj = Interface_DescribeNode(core->interface, node).obj;
    p->op = op;
}

/* What the server is told of the component is read before its script runs, which may delete it. */
bool
GameCore_TakeQueuedOperations(
    struct GameCore* core,
    struct TriggeredOperation* out)
{
    assert(out);
    while( core->listeners->queued_operations.count > 0 )
    {
        struct QueuedOperation const p =
            *(struct QueuedOperation const*)RS_CS2Records_Head(&core->listeners->queued_operations);
        int32_t const node = Interface_ResolveNode(core->interface, p.node);
        struct InterfaceCell on;

        RS_CS2Records_Drop(&core->listeners->queued_operations);
        if( node < 0 )
            continue;
        memset(out, 0, sizeof(*out));
        out->component = Interface_DescribeNode(core->interface, node).component;
        on = Interface_FindItemCell(core->interface, out->component);
        out->reported_component = on.component;
        out->sub = on.sub;
        out->obj = p.obj;
        out->op = p.op;
        if( !GameCore_FindHook(core, node, UITREE_HOOK_ON_OP, &out->call) )
            out->call.script_id = 0;
        return true;
    }
    return false;
}

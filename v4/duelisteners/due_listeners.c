/*
 * The listeners are in two places, and both are v3's: its script host has tables of those that name
 * varps, inventories and stats, and marks what has changed; every other is a hook of a node of the
 * interface. Here the marks become calls, in the reference's order.
 */
#include "duelisteners/due_listeners.h"

#include "game/cs2_records.h"
#include "game/cs2_transmit.h"
#include "game/rs_clientop.h"
#include "game/rs_cs2_host.h"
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

struct DueListeners
{
    struct Interface* interface;
    struct RS_CS2Host* host;
    struct RS_CS2Records operations;        /* struct QueuedOperation */
    struct RS_CS2Records due;               /* struct DueCall, in the order in which they run */
    struct ListenerPass pass;               /* the one that is under way */
    int stats[RS_CS2_HOST_VAR_CHANGED_MAX]; /* that changed, for the pass; none: any */
    int stat_count;

    /* Of the call that was given out last. */
    int ints[RS_CS2_CALL_ARGS_MAX];
    char const* strs[RS_CS2_CALL_STRS_MAX];
    struct RS_ClientOpContext subject;
};

struct DueListeners*
DueListeners_New(
    struct Interface* interface,
    struct RS_CS2Host* host)
{
    struct DueListeners* const d = ToriMem_Calloc(ToriMem_Script(), 1, sizeof(*d));

    assert(d);
    assert(interface);
    assert(host);
    d->interface = interface;
    d->host = host;
    return d;
}

void
DueListeners_Free(struct DueListeners* d)
{
    if( !d )
        return;
    RS_CS2Records_Free(&d->operations);
    RS_CS2Records_Free(&d->due);
    ToriMem_Free(ToriMem_Script(), d->pass.listeners);
    ToriMem_Free(ToriMem_Script(), d);
}

void
DueListeners_Clear(struct DueListeners* d)
{
    assert(d);
    RS_CS2Records_Clear(&d->due);
    d->pass.at = d->pass.count = 0;
}

/* Without arguments. */
static struct RS_CS2Call
make_call(
    int script,
    int component)
{
    return (struct RS_CS2Call){ .script_id = script,
                                .component_id = component,
                                .dot_component_id = component };
}

bool
DueListeners_FindHook(
    struct DueListeners* d,
    int32_t node,
    int kind,
    struct RS_CS2Call* out)
{
    struct InterfaceHook hook;

    assert(out);
    if( !Interface_FindHook(d->interface, node, (enum UITreeHookKind)kind, &hook) )
        return false;
    *out = make_call(hook.script, hook.component);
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
    DUE_SCRIPT, /* DueListeners_AddScript's */
};

struct DueCall
{
    int kind;
    int what; /* the channel; the script */
    bool unhidden;
    struct UITreeNodeRef node;
    struct RS_CS2Call call; /* DUE_HOOK's: its ints and then its strings are behind the record */
    struct RS_ClientOpContext subject; /* DUE_SCRIPT's */
};

static struct DueCall*
push_due(
    struct DueListeners* d,
    enum DueCallKind kind,
    int what,
    size_t behind)
{
    struct DueCall* const due = RS_CS2Records_Push(&d->due, sizeof(*due) + behind);

    due->kind = kind;
    due->what = what;
    return due;
}

static void
push_hook(
    struct DueListeners* d,
    int32_t node,
    enum UITreeHookKind kind)
{
    struct RS_CS2Call call;
    size_t ints;
    size_t strings = 0;
    struct DueCall* due;
    char* at;

    if( !DueListeners_FindHook(d, node, kind, &call) )
        return;
    ints = (size_t)call.count * sizeof(int);
    for( int i = 0; i < call.str_count; i++ )
        strings += strlen(call.strs[i]) + 1;
    due = push_due(d, DUE_HOOK, 0, ints + strings);
    due->node = Interface_NodeRef(d->interface, node);
    due->call = call;
    at = (char*)(due + 1);
    memcpy(at, call.ints, ints);
    at += ints;
    for( int i = 0; i < call.str_count; i++ )
    {
        size_t const length = strlen(call.strs[i]) + 1;

        memcpy(at, call.strs[i], length);
        at += length;
    }
}

/* The record goes, but what it points to stays until the next one is pushed: the script has read it
 * by then. */
static bool
take_hook(
    struct DueListeners* d,
    struct DueCall const* due,
    struct RS_CS2Call* out)
{
    char const* at = (char const*)(due + 1);

    if( Interface_ResolveNode(d->interface, due->node) < 0 )
        return false;
    *out = due->call;
    out->ints = (int const*)(void const*)at;
    at += (size_t)out->count * sizeof(int);
    out->strs = d->strs;
    for( int i = 0; i < out->str_count; i++ )
    {
        d->strs[i] = at;
        at += strlen(at) + 1;
    }
    return true;
}

void
DueListeners_AddScript(
    struct DueListeners* d,
    int script,
    struct RS_ClientOpContext const* subject)
{
    assert(d);
    assert(subject);
    assert(script > 0);
    if( subject->kind == RS_CLIENTOP_TILE && d->due.count > 0 )
        for( struct DueCall const* due = RS_CS2Records_Head(&d->due); due;
             due = RS_CS2Records_Next(&d->due, due) )
            if( due->kind == DUE_SCRIPT && due->what == script &&
                due->subject.kind == RS_CLIENTOP_TILE && due->subject.coord == subject->coord )
                return;
    push_due(d, DUE_SCRIPT, script, 0)->subject = *subject;
}

/* ---- the marks become calls ---- */

/* The channels without a list of ids: every component that is shown and has the hook. */
static void
push_hooks(
    struct DueListeners* d,
    int* mark,
    enum UITreeHookKind kind)
{
    int32_t node = -1;

    if( !*mark )
        return;
    *mark = 0;
    while( (node = Interface_NextListener(d->interface, kind, node)) >= 0 )
        push_hook(d, node, kind);
}

/* `mark`: something changed. `unhidden`: components are shown again, and those that slept through a
 * change are due. */
static void
push_pass(
    struct DueListeners* d,
    int* mark,
    bool unhidden,
    enum RS_CS2TransmitChannel channel)
{
    if( *mark )
        push_due(d, DUE_PASS, channel, 0);
    *mark = 0;
    if( unhidden )
        push_due(d, DUE_PASS, channel, 0)->unhidden = true;
}

/* if_callonresize: once the layout is made, as the reference queues them behind its scripts. */
static void
push_resizes(struct DueListeners* d)
{
    struct RS_CS2Host* const h = d->host;

    while( h->resizes.count > 0 )
    {
        int32_t const node = Interface_ResolveNode(
            d->interface, *(struct UITreeNodeRef*)RS_CS2Records_Head(&h->resizes));

        if( node >= 0 )
            push_hook(d, node, UITREE_HOOK_ON_RESIZE);
        RS_CS2Records_Drop(&h->resizes);
    }
}

bool
DueListeners_AddChanged(struct DueListeners* d)
{
    struct RS_CS2Host* const h = d->host;
    bool unhidden;

    assert(d);
    assert(!h->script_running);
    push_resizes(d);

    unhidden = h->widgets_loaded_dirty;
    h->widgets_loaded_dirty = 0;
    if( h->stat_transmit_dirty )
    {
        d->stat_count = h->stat_changed_all ? 0 : h->stat_changed_count;
        memcpy(d->stats, h->stat_changed_ids, sizeof(d->stats));
        h->stat_changed_count = h->stat_changed_all = 0;
    }
    h->var_changed_count = h->var_changed_all =
        0; /* the rings say it, to each listener by itself */
    h->inv_changed_count = h->inv_changed_all = 0;
    push_pass(d, &h->inv_transmit_dirty, unhidden, RS_CS2_TRANSMIT_INV);
    push_pass(d, &h->var_transmit_dirty, unhidden, RS_CS2_TRANSMIT_VAR);
    push_pass(d, &h->stat_transmit_dirty, unhidden, RS_CS2_TRANSMIT_STAT);
    push_hooks(d, &h->misc_transmit_dirty, UITREE_HOOK_ON_MISC_TRANSMIT);
    push_hooks(d, &h->friend_transmit_dirty, UITREE_HOOK_ON_FRIEND_TRANSMIT);
    push_hooks(d, &h->chat_transmit_dirty, UITREE_HOOK_ON_CHAT_TRANSMIT);
    push_hooks(d, &h->clan_transmit_dirty, UITREE_HOOK_ON_CLAN_TRANSMIT);
    push_hooks(d, &h->stock_transmit_dirty, UITREE_HOOK_ON_STOCK_TRANSMIT);
    push_hooks(d, &h->active_offers_transmit_dirty, UITREE_HOOK_ON_ACTIVE_OFFERS_TRANSMIT);
    push_hooks(d, &h->clan_settings_transmit_dirty, UITREE_HOOK_ON_CLAN_SETTINGS_TRANSMIT);
    push_hooks(d, &h->clan_channel_transmit_dirty, UITREE_HOOK_ON_CLAN_CHANNEL_TRANSMIT);
    return d->due.count > 0;
}

/* In the order of the reference's walk through the interface: a timer reads what those before it
 * wrote in this cycle. That of a hidden component does not run. */
void
DueListeners_AddTimers(struct DueListeners* d)
{
    int32_t node;
    int at = 0;

    assert(d);
    while( (node = Interface_NextTimer(d->interface, &at)) >= 0 )
        push_hook(d, node, UITREE_HOOK_ON_TIMER);
}

/* ---- one pass over a channel ---- */

struct ListenerTable
{
    struct RS_CS2TransmitHook* hooks;
    int count;
    uint32_t serial;
    int const*
        ring; /* what the last changes were; NULL for stats, which are told by DueListeners.stats */
};

static struct ListenerTable
get_table(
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
    struct DueListeners* d,
    struct DueCall const* due)
{
    struct ListenerTable const table = get_table(d->host, due->what);
    struct ListenerPass* const p = &d->pass;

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
    p->channel = due->what;
    p->unhidden = due->unhidden;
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

/* The reference's rule for varps and inventories (rev-239 class415.method9488, lines 876-1010): a
 * hook without a list listens for everything, and one that last looked longer ago than the ring
 * goes back is due in any case. So one that never looked runs once. */
static bool
has_change_in_ring(
    struct ListenerTable const* table,
    struct RS_CS2TransmitHook const* hook)
{
    if( hook->trigger_count <= 0 ||
        table->serial - hook->last_seen_serial > RS_CS2_HOST_CHANGE_RING )
        return true;
    for( uint32_t n = hook->last_seen_serial + 1; n != table->serial + 1; n++ )
    {
        int const id = table->ring[n & (RS_CS2_HOST_CHANGE_RING - 1)];

        if( id < 0 || RS_CS2_TriggersContain(hook->trigger_ids, hook->trigger_count, id) )
            return true;
    }
    return false;
}

/* Has something in its list changed since it last looked? */
static bool
has_changes(
    struct DueListeners const* d,
    struct ListenerTable const* table,
    struct RS_CS2TransmitHook const* hook)
{
    if( hook->last_seen_serial >= table->serial )
        return false;
    if( table->ring )
        return has_change_in_ring(table, hook);
    if( d->stat_count == 0 || hook->trigger_count <= 0 )
        return true;
    for( int i = 0; i < d->stat_count; i++ )
        if( RS_CS2_TriggersContain(hook->trigger_ids, hook->trigger_count, d->stats[i]) )
            return true;
    return false;
}

static bool
needs_to_run(
    struct DueListeners const* d,
    struct ListenerTable const* table,
    struct RS_CS2TransmitHook* hook)
{
    if( d->pass.unhidden ? !hook->pending_unhide : !has_changes(d, table, hook) )
    {
        /* One that looked and found nothing has looked. The stats have no ring to look in later. */
        if( !d->pass.unhidden && table->ring )
            hook->last_seen_serial = table->serial;
        return false;
    }
    if( Interface_IsHiddenByGame(d->interface, hook->component_id) )
    {
        if( !d->pass.unhidden )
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
find_next_in_pass(
    struct DueListeners* d,
    struct RS_CS2Call* out)
{
    struct ListenerPass* const p = &d->pass;

    while( p->at < p->count )
    {
        struct ListenerTable const table = get_table(d->host, p->channel);
        struct UITreeNodeRef const node = p->listeners[p->at];
        struct RS_CS2TransmitHook* const hook = find_listener(&table, node, p->at);

        p->at++;
        if( !hook || Interface_ResolveNode(d->interface, node) < 0 ||
            !needs_to_run(d, &table, hook) )
            continue;
        /* Copied: its script may write to the table. */
        *out = make_call(hook->script_id, hook->component_id);
        out->count = hook->int_arg_count;
        memcpy(d->ints, hook->int_args, sizeof(hook->int_args));
        out->ints = d->ints;
        out->str_mask = hook->str_arg_mask;
        for( int i = 0; i < hook->str_arg_count; i++ )
            d->strs[i] = hook->str_args[i]; /* read before the script begins */
        out->strs = d->strs;
        out->str_count = hook->str_arg_count;
        return true;
    }
    return false;
}

bool
DueListeners_TakeCall(
    struct DueListeners* d,
    struct RS_CS2Call* out)
{
    assert(d);
    assert(out);
    while( !find_next_in_pass(d, out) )
    {
        struct DueCall const* due;
        bool found = true;

        if( d->due.count == 0 )
            return false;
        due = RS_CS2Records_Head(&d->due);
        if( due->kind == DUE_PASS )
        {
            begin_pass(d, due);
            found = false;
        }
        else if( due->kind == DUE_HOOK )
            found = take_hook(d, due, out);
        else
        {
            d->subject = due->subject;
            *out = make_call(due->what, -1);
            out->subject = &d->subject;
        }
        RS_CS2Records_Drop(&d->due);
        if( found )
            return true;
    }
    return true;
}

/* ---- operations that a script chooses ---- */

struct QueuedOperation
{
    struct UITreeNodeRef node;
    int obj;
    int op;
};

void
DueListeners_AddOperation(
    struct DueListeners* d,
    int32_t node,
    int op)
{
    struct QueuedOperation* const queued = RS_CS2Records_Push(&d->operations, sizeof(*queued));

    assert(node >= 0);
    queued->node = Interface_NodeRef(d->interface, node);
    queued->obj = Interface_DescribeNode(d->interface, node).obj;
    queued->op = op;
}

/* What the server is told of the component is read before its script runs, which may delete it. */
bool
DueListeners_TakeOperation(
    struct DueListeners* d,
    struct DueOperation* operation)
{
    assert(d);
    assert(operation);
    while( d->operations.count > 0 )
    {
        struct QueuedOperation const queued =
            *(struct QueuedOperation const*)RS_CS2Records_Head(&d->operations);
        int32_t const node = Interface_ResolveNode(d->interface, queued.node);
        struct InterfaceCell cell;

        RS_CS2Records_Drop(&d->operations);
        if( node < 0 )
            continue;
        memset(operation, 0, sizeof(*operation));
        operation->component = Interface_DescribeNode(d->interface, node).component;
        cell = Interface_FindItemCell(d->interface, operation->component);
        operation->target = cell.component;
        operation->sub = cell.sub;
        operation->obj = queued.obj;
        operation->op = queued.op;
        if( !DueListeners_FindHook(d, node, UITREE_HOOK_ON_OP, &operation->call) )
            operation->call.script_id = 0;
        return true;
    }
    return false;
}

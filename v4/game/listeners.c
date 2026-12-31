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
#include "game/scripts_part.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "ui/uitree.h"
#include "ui/uitree_if_events.h"

#include <assert.h>
#include <string.h>

/* The listeners of one channel, looked at one by one: the script of one can register and clear
 * others. */
struct Pass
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
    struct RS_CS2Records picked;            /* struct PickedOp */
    struct RS_CS2Records due;               /* struct Due, in the order in which they run */
    struct Pass pass;                       /* the one that is under way */
    int stats[RS_CS2_HOST_VAR_CHANGED_MAX]; /* that changed, for the pass; none: any */
    int stat_count;

    /* Of the call that was given out last. */
    int ints[RS_CS2_CALL_ARGS_MAX];
    char const* strs[RS_CS2_CALL_STRS_MAX];
    struct RS_ClientOpContext subject;
};

void
GameCore_OpenListeners(struct GameCore* core)
{
    core->listeners = ToriMem_Calloc(ToriMem_Script(), 1, sizeof(*core->listeners));
    assert(core->listeners);
}

void
GameCore_CloseListeners(struct GameCore* core)
{
    RS_CS2Records_Free(&core->listeners->picked);
    RS_CS2Records_Free(&core->listeners->due);
    ToriMem_Free(ToriMem_Script(), core->listeners->pass.listeners);
    ToriMem_Free(ToriMem_Script(), core->listeners);
    core->listeners = NULL;
}

void
GameCore_ClearDueListeners(struct GameCore* core)
{
    RS_CS2Records_Clear(&core->listeners->due);
    core->listeners->pass.at = core->listeners->pass.count = 0;
}

bool
GameCore_FindHook(
    struct GameCore* core,
    int32_t node,
    int kind,
    struct RS_CS2Call* out)
{
    struct UITree const* const tree = core->cs2->tree;
    struct UITreeRuntimeScriptHook const hook = UITree_Hook(tree, node, (enum UITreeHookKind)kind);
    int const component = UITree_CompComponentId(tree, node);

    assert(out);
    if( hook.script_id <= 0 || component < 0 )
        return false;
    *out = RS_CS2_CallMake(hook.script_id, component);
    out->count = UITree_HookArgsCopy(&hook, core->listeners->ints, RS_CS2_CALL_ARGS_MAX);
    out->ints = core->listeners->ints;
    out->str_mask = hook.str_mask;
    UITree_HookStrArgv(&hook, core->listeners->strs, RS_CS2_CALL_STRS_MAX);
    out->strs = core->listeners->strs;
    out->str_count = hook.str_argc;
    return true;
}

enum DueKind
{
    DUE_HOOK,  /* of a node, with the arguments that it has now: a script can set it anew before its
                  turn */
    DUE_PASS,  /* the listeners of a channel */
    DUE_ABOUT, /* a script about somebody or some place */
};

struct Due
{
    int kind;
    int what; /* the channel; the script */
    bool unhidden;
    struct UITreeNodeRef node;
    struct RS_CS2Call call; /* DUE_HOOK's: its ints and then its strings are behind the record */
    struct RS_ClientOpContext subject; /* DUE_ABOUT's */
};

static struct Due*
due(
    struct GameCore* core,
    enum DueKind kind,
    int what,
    size_t behind)
{
    struct Due* const d = RS_CS2Records_Push(&core->listeners->due, sizeof(*d) + behind);

    d->kind = kind;
    d->what = what;
    return d;
}

static void
due_hook(
    struct GameCore* core,
    int32_t node,
    enum UITreeHookKind kind)
{
    struct RS_CS2Call call;
    size_t ints;
    size_t strings = 0;
    struct Due* d;
    char* at;

    if( !GameCore_FindHook(core, node, kind, &call) )
        return;
    ints = (size_t)call.count * sizeof(int);
    for( int i = 0; i < call.str_count; i++ )
        strings += strlen(call.strs[i]) + 1;
    d = due(core, DUE_HOOK, 0, ints + strings);
    d->node = UITree_RefAt(core->cs2->tree, node);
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
take_hook(
    struct GameCore* core,
    struct Due const* d,
    struct RS_CS2Call* out)
{
    char const* at = (char const*)(d + 1);

    if( UITree_ResolveRef(core->cs2->tree, d->node) < 0 )
        return false;
    *out = d->call;
    out->ints = (int const*)(void const*)at;
    at += (size_t)out->count * sizeof(int);
    for( int i = 0; i < out->str_count; i++ )
    {
        core->listeners->strs[i] = at;
        at += strlen(at) + 1;
    }
    return true;
}

static bool
shown(
    struct UITree const* tree,
    int32_t node)
{
    int const component = UITree_CompComponentId(tree, node);

    return component >= 0 && !UITree_ComponentOrAncestorHidden(tree, component);
}

/* ---- who is due ---- */

void
GameCore_QueueScriptAbout(
    struct GameCore* core,
    int script,
    struct RS_ClientOpContext const* subject)
{
    assert(core);
    assert(subject);
    assert(script > 0);
    /* Of a tile once, however often it is told. */
    for( struct Due const* d = subject->kind == RS_CLIENTOP_TILE && core->listeners->due.count
                                   ? RS_CS2Records_Head(&core->listeners->due)
                                   : NULL;
         d;
         d = RS_CS2Records_Next(&core->listeners->due, d) )
        if( d->kind == DUE_ABOUT && d->what == script && d->subject.kind == RS_CLIENTOP_TILE &&
            d->subject.coord == subject->coord )
            return;
    due(core, DUE_ABOUT, script, 0)->subject = *subject;
}

/* ---- the marks become calls ---- */

/* The channels without a list of ids: every component that is shown and has the hook. */
static void
due_hooks(
    struct GameCore* core,
    int* mark,
    enum UITreeHookKind kind)
{
    struct UITree* const tree = core->cs2->tree;

    if( !*mark )
        return;
    *mark = 0;
    UITREE_SCAN_METER(tree);
    for( int32_t i = 0; i < (int32_t)tree->component_count; i++ )
        if( !UITree_CompFreed(tree, i) && UITree_Hook(tree, i, kind).script_id > 0 &&
            shown(tree, i) )
            due_hook(core, i, kind);
}

/* `mark`: something changed. `unhidden`: components are shown again, and those that slept through a
 * change are due. */
static void
due_pass(
    struct GameCore* core,
    int* mark,
    bool unhidden,
    enum RS_CS2TransmitChannel channel)
{
    if( *mark )
        due(core, DUE_PASS, channel, 0);
    *mark = 0;
    if( unhidden )
        due(core, DUE_PASS, channel, 0)->unhidden = true;
}

/* if_callonresize: once the layout is made, as the reference queues them behind its scripts. */
static void
due_resizes(struct GameCore* core)
{
    struct RS_CS2Host* const h = core->cs2;

    while( h->resizes.count > 0 )
    {
        int32_t const node =
            UITree_ResolveRef(h->tree, *(struct UITreeNodeRef*)RS_CS2Records_Head(&h->resizes));

        if( node >= 0 )
            due_hook(core, node, UITREE_HOOK_ON_RESIZE);
        RS_CS2Records_Drop(&h->resizes);
    }
}

bool
GameCore_AddListener(struct GameCore* core)
{
    struct RS_CS2Host* const h = core->cs2;
    bool unhidden;

    assert(core);
    assert(!h->script_running);
    due_resizes(core);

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
    due_pass(core, &h->inv_transmit_dirty, unhidden, RS_CS2_TRANSMIT_INV);
    due_pass(core, &h->var_transmit_dirty, unhidden, RS_CS2_TRANSMIT_VAR);
    due_pass(core, &h->stat_transmit_dirty, unhidden, RS_CS2_TRANSMIT_STAT);
    due_hooks(core, &h->misc_transmit_dirty, UITREE_HOOK_ON_MISC_TRANSMIT);
    due_hooks(core, &h->friend_transmit_dirty, UITREE_HOOK_ON_FRIEND_TRANSMIT);
    due_hooks(core, &h->chat_transmit_dirty, UITREE_HOOK_ON_CHAT_TRANSMIT);
    due_hooks(core, &h->clan_transmit_dirty, UITREE_HOOK_ON_CLAN_TRANSMIT);
    due_hooks(core, &h->stock_transmit_dirty, UITREE_HOOK_ON_STOCK_TRANSMIT);
    due_hooks(core, &h->active_offers_transmit_dirty, UITREE_HOOK_ON_ACTIVE_OFFERS_TRANSMIT);
    due_hooks(core, &h->clan_settings_transmit_dirty, UITREE_HOOK_ON_CLAN_SETTINGS_TRANSMIT);
    due_hooks(core, &h->clan_channel_transmit_dirty, UITREE_HOOK_ON_CLAN_CHANNEL_TRANSMIT);
    return core->listeners->due.count > 0;
}

/* In the order of the reference's walk through the interface: a timer reads what those before it
 * wrote in this cycle. That of a hidden component does not run. */
void
GameCore_BeginListenerCycle(struct GameCore* core)
{
    struct UITree* const tree = core->cs2->tree;
    int32_t const* nodes = NULL;
    int count;

    assert(core);
    RS_CS2Host_Tick(core->cs2);
    (void)RS_WorldMap_Cycle(core->cs2->worldmap); /* it glides, and what is searched for flashes */
    count = UITree_TimerWalkOrder(tree, &nodes);
    for( int i = 0; i < count; i++ )
        if( shown(tree, nodes[i]) )
            due_hook(core, nodes[i], UITREE_HOOK_ON_TIMER);
}

/* ---- one pass over a channel ---- */

struct Table
{
    struct RS_CS2TransmitHook* hooks;
    int count;
    uint32_t serial;
    int const*
        ring; /* what the last changes were; NULL for stats, which are told by Listeners.stats */
};

static struct Table
table_of(
    struct RS_CS2Host* h,
    int channel)
{
    if( channel == RS_CS2_TRANSMIT_INV )
        return (struct Table){ h->inv_transmit_hooks,
                               h->inv_transmit_hook_count,
                               h->inv_change_serial,
                               h->inv_changed_ring };
    if( channel == RS_CS2_TRANSMIT_VAR )
        return (struct Table){ h->var_transmit_hooks,
                               h->var_transmit_hook_count,
                               h->var_change_serial,
                               h->var_changed_ring };
    assert(channel == RS_CS2_TRANSMIT_STAT);
    return (struct Table){
        h->stat_transmit_hooks, h->stat_transmit_hook_count, h->stat_change_serial, NULL
    };
}

static void
begin_pass(
    struct GameCore* core,
    struct Due const* d)
{
    struct Table const table = table_of(core->cs2, d->what);
    struct Pass* const p = &core->listeners->pass;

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
    p->channel = d->what;
    p->unhidden = d->unhidden;
}

static bool
same_node(
    struct UITreeNodeRef a,
    struct UITreeNodeRef b)
{
    return a.tree_instance == b.tree_instance && a.index == b.index &&
           a.incarnation == b.incarnation;
}

/* It stood at `at` when the pass began; others may have gone since. NULL: it has gone itself. */
static struct RS_CS2TransmitHook*
listener(
    struct Table const* table,
    struct UITreeNodeRef node,
    int at)
{
    if( !node.incarnation )
        return NULL;
    if( at < table->count && same_node(node, table->hooks[at].ref) )
        return &table->hooks[at];
    for( int i = 0; i < table->count; i++ )
        if( same_node(node, table->hooks[i].ref) )
            return &table->hooks[i];
    return NULL;
}

/* Has something in its list changed since it last looked? */
static bool
has_news(
    struct GameCore const* core,
    struct Table const* table,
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
listener_is_due(
    struct GameCore const* core,
    struct Table const* table,
    struct RS_CS2TransmitHook* hook)
{
    if( core->listeners->pass.unhidden ? !hook->pending_unhide : !has_news(core, table, hook) )
    {
        /* One that looked and found nothing has looked. The stats have no ring to look in later. */
        if( !core->listeners->pass.unhidden && table->ring )
            hook->last_seen_serial = table->serial;
        return false;
    }
    if( UITree_ComponentOrAncestorHidden(core->cs2->tree, hook->component_id) )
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
next_of_pass(
    struct GameCore* core,
    struct RS_CS2Call* out)
{
    struct Pass* const p = &core->listeners->pass;

    while( p->at < p->count )
    {
        struct Table const table = table_of(core->cs2, p->channel);
        struct UITreeNodeRef const node = p->listeners[p->at];
        struct RS_CS2TransmitHook* const hook = listener(&table, node, p->at);

        p->at++;
        if( !hook || UITree_ResolveRef(core->cs2->tree, node) < 0 ||
            !listener_is_due(core, &table, hook) )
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
    while( !next_of_pass(core, out) )
    {
        struct Due const* d;
        bool found = true;

        if( core->listeners->due.count == 0 )
            return false;
        d = RS_CS2Records_Head(&core->listeners->due);
        if( d->kind == DUE_PASS )
        {
            begin_pass(core, d);
            found = false;
        }
        else if( d->kind == DUE_HOOK )
            found = take_hook(core, d, out);
        else
        {
            core->listeners->subject = d->subject;
            *out = RS_CS2_CallMake(d->what, -1);
            out->subject = &core->listeners->subject;
        }
        RS_CS2Records_Drop(&core->listeners->due);
        if( found )
            return true;
    }
    return true;
}

/* ---- what a script picked, for its end ---- */

struct PickedOp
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
    struct PickedOp* const p = RS_CS2Records_Push(&core->listeners->picked, sizeof(*p));

    assert(node >= 0);
    p->node = UITree_RefAt(core->cs2->tree, node);
    p->obj = UITree_CompItemId(core->cs2->tree, node);
    p->op = op;
}

/* What the server is told of the component is read before its script runs, which may delete it. */
bool
GameCore_TakeQueuedOperations(
    struct GameCore* core,
    struct ScriptsPicked* out)
{
    struct UITree const* const tree = core->cs2->tree;

    assert(out);
    while( core->listeners->picked.count > 0 )
    {
        struct PickedOp const p =
            *(struct PickedOp const*)RS_CS2Records_Head(&core->listeners->picked);
        int32_t const node = UITree_ResolveRef(tree, p.node);

        RS_CS2Records_Drop(&core->listeners->picked);
        if( node < 0 )
            continue;
        memset(out, 0, sizeof(*out));
        out->component = UITree_CompComponentId(tree, node);
        UIIfEventTable_ButtonTarget(tree, out->component, &out->target, &out->sub);
        out->obj = p.obj;
        out->op = p.op;
        if( !GameCore_FindHook(core, node, UITREE_HOOK_ON_OP, &out->call) )
            out->call.script_id = 0;
        return true;
    }
    return false;
}

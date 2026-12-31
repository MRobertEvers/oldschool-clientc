#include "game/cs2_transmit.h"

#include "game/cs2_call.h"
#include "game/rs_cs2_host.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "telemetry/telemetry.h"
#include "torirs_env.h"
#include "ui/uitree.h"

#include <assert.h>
#include <string.h>

/* ---- which listeners are due ---------------------------------------------- */

/*
 * The reference's rule, one component at a time (rev-239 class415.method9488,
 * lines 876-1010): a component whose own last-seen count is behind the client's
 * is due when it has no trigger list, when it is more than a ring's length
 * behind, or when one of the changes SINCE ITS OWN LAST LOOK is in its list.
 * Either way it has then looked, and its count moves up (the caller's job).
 *
 * A component that has never looked (count 0) is always more than a ring
 * behind: a freshly opened interface's listeners each run once.
 */
int
RS_CS2_TransmitHookDue(
    int const* trigger_ids,
    int trigger_count,
    uint32_t last_seen_serial,
    uint32_t serial,
    int const* ring)
{
    assert(ring);
    assert(serial > last_seen_serial);
    if( trigger_count <= 0 )
        return 1;
    assert(trigger_ids);
    if( serial - last_seen_serial > RS_CS2_HOST_CHANGE_RING )
        return 1;
    for( uint32_t n = last_seen_serial + 1; n != serial + 1; n++ )
    {
        int const id = ring[n & (RS_CS2_HOST_CHANGE_RING - 1)];

        if( id < 0 || RS_CS2_TriggersContain(trigger_ids, trigger_count, id) )
            return 1;
    }
    return 0;
}

/* Does one of `ids` stand in the hook's list? No ids, or no list: any change. */
static int
transmit_names_one(
    struct RS_CS2TransmitHook const* hook,
    int const* ids,
    int id_count)
{
    if( id_count <= 0 || hook->trigger_count <= 0 )
        return 1;
    for( int i = 0; i < id_count; i++ )
        if( RS_CS2_TriggersContain(hook->trigger_ids, hook->trigger_count, ids[i]) )
            return 1;
    return 0;
}

/* The lists name VARPS. A varbit write is reported as its varp's, so the same
 * number read as a varbit would only ever match by accident. */
int
RS_CS2_VarTransmitTriggersMatch(
    struct RS_CS2TransmitHook const* hook,
    int const* var_ids,
    int var_count)
{
    assert(hook);
    return transmit_names_one(hook, var_ids, var_count);
}

/* ---- one pass over a channel's table --------------------------------------- */

struct TransmitTable
{
    struct RS_CS2TransmitHook* hooks;
    int count;
    uint32_t serial;
    /* What the last changes were; NULL for a channel that is told instead. */
    int const* ring;
};

/* Read afresh at every step: a listener's script registers and clears others. */
static struct TransmitTable
transmit_table(
    struct RS_CS2Host* host,
    enum RS_CS2TransmitChannel channel)
{
    if( channel == RS_CS2_TRANSMIT_INV )
        return (struct TransmitTable){ host->inv_transmit_hooks, host->inv_transmit_hook_count,
                                       host->inv_change_serial, host->inv_changed_ring };
    if( channel == RS_CS2_TRANSMIT_VAR )
        return (struct TransmitTable){ host->var_transmit_hooks, host->var_transmit_hook_count,
                                       host->var_change_serial, host->var_changed_ring };
    assert(channel == RS_CS2_TRANSMIT_STAT);
    return (struct TransmitTable){ host->stat_transmit_hooks, host->stat_transmit_hook_count,
                                   host->stat_change_serial, NULL };
}

static int
transmit_same_node(
    struct UITreeNodeRef a,
    struct UITreeNodeRef b)
{
    return a.tree_instance == b.tree_instance && a.index == b.index && a.incarnation == b.incarnation;
}

/* Where the listener of node `ref` stands now, or -1. `hint` is where it stood
 * when the pass began, and only a table that was compacted since moved it. */
static int
transmit_slot(
    struct TransmitTable const* table,
    struct UITreeNodeRef ref,
    int hint)
{
    if( !ref.incarnation )
        return -1;
    if( hint < table->count && transmit_same_node(ref, table->hooks[hint].ref) )
        return hint;
    for( int i = 0; i < table->count; i++ )
        if( transmit_same_node(ref, table->hooks[i].ref) )
            return i;
    return -1;
}

/* TORIRS_VAR_HOOK_DEBUG and TORIRS_STAT_DEBUG: every listener a pass looked at
 * and what became of it. A listener that never runs and one that runs and
 * paints nothing look the same from outside. */
static int
transmit_trace_on(enum RS_CS2TransmitChannel channel)
{
    static int var = -1;
    static int stat = -1;

    if( var < 0 )
    {
        var = torirs_env_var_hook_debug() != NULL;
        stat = ToriTelemetry_DebugEnv("TORIRS_STAT_DEBUG") != NULL;
    }
    return channel == RS_CS2_TRANSMIT_VAR ? var : channel == RS_CS2_TRANSMIT_STAT && stat;
}

static void
transmit_trace(
    enum RS_CS2TransmitChannel channel,
    struct RS_CS2TransmitHook const* hook,
    int unhidden_only,
    int const* ids,
    int id_count,
    char const* what)
{
    if( !transmit_trace_on(channel) )
        return;
    TORIRS_LOG(
        "%s com=0x%08x script=%d unhide_only=%d triggers=%d[",
        channel == RS_CS2_TRANSMIT_VAR ? "VARHOOK" : "statdisp:",
        (unsigned)hook->component_id,
        hook->script_id,
        unhidden_only,
        hook->trigger_count);
    for( int i = 0; i < hook->trigger_count; i++ )
        TORIRS_LOG("%s%d", i ? "," : "", hook->trigger_ids[i]);
    TORIRS_LOG("] changed=%d[", id_count);
    for( int i = 0; i < id_count; i++ )
        TORIRS_LOG("%s%d", i ? "," : "", ids[i]);
    TORIRS_LOG("] %s\n", what);
}

/* Is there something for this listener since it last looked? One that looks and
 * finds nothing in its list has looked. */
static int
transmit_has_news(
    struct TransmitTable const* table,
    struct RS_CS2TransmitHook* hook,
    int const* ids,
    int id_count)
{
    if( !table->ring )
        return transmit_names_one(hook, ids, id_count);
    if( hook->last_seen_serial >= table->serial )
        return 0;
    if( RS_CS2_TransmitHookDue(
            hook->trigger_ids, hook->trigger_count, hook->last_seen_serial, table->serial, table->ring) )
        return 1;
    hook->last_seen_serial = table->serial;
    return 0;
}

/* What becomes of one listener; "run" leaves it marked as having looked. A
 * hidden one notes what it missed, and the pass after it is shown again runs
 * exactly those. */
static char const*
transmit_judge(
    struct RS_CS2Host const* host,
    struct TransmitTable const* table,
    struct RS_CS2TransmitHook* hook,
    int unhidden_only,
    int const* ids,
    int id_count)
{
    if( unhidden_only ? !hook->pending_unhide : !transmit_has_news(table, hook, ids, id_count) )
        return "no-news";
    if( hook->script_id <= 0 )
        return "no-script";
    if( UITree_ResolveRef(host->tree, hook->ref) < 0 )
    {
        hook->last_seen_serial = table->serial;
        hook->pending_unhide = 0;
        return "not-in-tree";
    }
    if( UITree_ComponentOrAncestorHidden(host->tree, hook->component_id) )
    {
        if( !unhidden_only )
        {
            hook->pending_unhide = 1;
            hook->last_seen_serial = table->serial;
        }
        return "hidden";
    }
    if( !unhidden_only && hook->last_seen_serial >= table->serial )
        return "seen";
    hook->last_seen_serial = table->serial;
    hook->pending_unhide = 0;
    return "run";
}

static void
transmit_call(
    struct RS_CS2Host* host,
    struct RS_CS2TransmitHook const* hook)
{
    struct RS_CS2Call call = RS_CS2_CallMake(hook->script_id, hook->component_id);
    char const* strs[CS2VM_SETON_STR_ARG_MAX];

    for( int i = 0; i < CS2VM_SETON_STR_ARG_MAX; i++ )
        strs[i] = hook->str_args[i];
    call.ints = hook->int_args;
    call.count = hook->int_arg_count;
    call.str_mask = hook->str_arg_mask;
    call.strs = strs;
    call.str_count = hook->str_arg_count;
    RS_CS2_Call(host, &call);
}

void
RS_CS2_TransmitPass(
    struct RS_CS2Host* host,
    enum RS_CS2TransmitChannel channel,
    int unhidden_only,
    int const* ids,
    int id_count)
{
    struct TransmitTable table;
    struct UITreeNodeRef* listeners;
    int count;

    assert(host);
    assert(id_count == 0 || ids);
    table = transmit_table(host, channel);
    count = table.count;
    if( count == 0 )
        return;
    listeners = ToriMem_Alloc(ToriMem_Script(), (size_t)count * sizeof(*listeners));
    assert(listeners);
    for( int i = 0; i < count; i++ )
        listeners[i] = table.hooks[i].ref;
    for( int i = 0; i < count; i++ )
    {
        char const* what;
        int slot;

        table = transmit_table(host, channel);
        slot = transmit_slot(&table, listeners[i], i);
        if( slot < 0 )
            continue;
        what = transmit_judge(host, &table, &table.hooks[slot], unhidden_only, ids, id_count);
        transmit_trace(channel, &table.hooks[slot], unhidden_only, ids, id_count, what);
        if( strcmp(what, "run") == 0 )
            transmit_call(host, &table.hooks[slot]);
    }
    ToriMem_Free(ToriMem_Script(), listeners);
}

/* ---- the hooks a widget holds --------------------------------------------- */

static void
transmit_raise_or_call(
    struct RS_CS2Host* host,
    int component_id,
    struct UITreeRuntimeScriptHook const* hook,
    int raise)
{
    struct RS_CS2Call call = RS_CS2_CallMake(hook->script_id, component_id);
    char const* strs[UITREE_HOOK_STR_ARG_MAX];
    int ints[UITREE_HOOK_ARG_MAX];

    UITree_HookStrArgv(hook, strs, UITREE_HOOK_STR_ARG_MAX);
    call.count = UITree_HookArgsCopy(hook, ints, UITREE_HOOK_ARG_MAX);
    call.ints = ints;
    call.str_mask = hook->str_mask;
    call.strs = strs;
    call.str_count = hook->str_argc;
    if( raise )
        RS_CS2_Raise(host, &call, NULL);
    else
        RS_CS2_Call(host, &call);
}

void
RS_CS2_RaiseTreeHooks(
    struct RS_CS2Host* host,
    enum UITreeHookKind kind,
    int shown_only)
{
    struct UITree* tree;

    assert(host);
    assert(kind >= 0);
    assert(kind < UITREE_HOOK_KIND_COUNT);
    tree = host->tree;
    if( !tree )
        return;
    UITREE_SCAN_METER(tree);
    for( uint32_t i = 0; i < tree->component_count; i++ )
    {
        struct UITreeRuntimeScriptHook hook;

        if( UITree_CompFreed(tree, i) )
            continue;
        hook = UITree_Hook(tree, (int)i, kind);
        if( hook.script_id <= 0 )
            continue;
        if( shown_only && UITree_ComponentOrAncestorHidden(tree, UITree_CompComponentId(tree, i)) )
            continue;
        transmit_raise_or_call(host, UITree_CompComponentId(tree, i), &hook, 1);
    }
}

struct SubChangeHook
{
    struct UITreeNodeRef ref;
    int component_id;
    struct UITreeRuntimeScriptHook hook;
};

/* The hooks are noted before the first one runs: one of them may rebuild the
 * widgets another stands on. */
void
RS_CS2_CallSubChangeHooks(struct RS_CS2Host* host)
{
    struct UITree* tree;
    struct UITreeNodeSet const* set;
    struct SubChangeHook* noted;
    int count = 0;

    assert(host);
    tree = host->tree;
    assert(tree);
    set = &tree->sub_change_hooks;
    if( set->count == 0 )
        return;
    noted = ToriMem_Alloc(ToriMem_Script(), (size_t)set->count * sizeof(*noted));
    assert(noted);
    for( int i = 0; i < set->count; i++ )
    {
        int32_t const node = set->slots[i];
        struct UITreeRuntimeScriptHook hook;

        assert(node >= 0);
        assert((uint32_t)node < tree->component_count);
        if( UITree_CompFreed(tree, node) )
            continue;
        hook = UITree_Hook(tree, node, UITREE_HOOK_ON_SUB_CHANGE);
        if( hook.script_id <= 0 )
            continue;
        noted[count].ref = UITree_RefAt(tree, node);
        noted[count].component_id = UITree_CompComponentId(tree, node);
        UITree_HookInitCopy(&noted[count].hook, &hook);
        count++;
    }
    for( int i = 0; i < count; i++ )
    {
        if( UITree_ResolveRef(tree, noted[i].ref) >= 0 )
            transmit_raise_or_call(host, noted[i].component_id, &noted[i].hook, 0);
        UITree_HookClear(&noted[i].hook);
    }
    ToriMem_Free(ToriMem_Script(), noted);
}

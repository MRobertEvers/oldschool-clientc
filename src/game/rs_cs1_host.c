/*
 * CS1VM game host: a flat dispatch over the request kinds, each answered from
 * memory, and the pass that evaluates every value script of the tree.
 */

#include "rs_cs1_host.h"

#include "inv/inv_manager.h"
#include "log/torirs_log.h"
#include "telemetry/telemetry.h"
#include "ui/uitree.h"
#include "varp/varp_manager.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

void
RS_CS1Host_Init(
    struct RS_CS1Host* host,
    struct UITree* tree,
    struct CacheProvider* provider,
    struct InvManager* invs,
    struct VarPManager* varps,
    struct RS_PlayerStats* stats)
{
    assert(host);

    memset(host, 0, sizeof(*host));
    host->tree = tree;
    host->provider = provider;
    host->invs = invs;
    host->varps = varps;
    host->stats = stats;

    CS1VM_Init(&host->vm);
    CS1VM_BindHost(&host->vm, host, RS_CS1Host_Exec);
}

/* The node `component_id` names in host->tree, or -1. */
static int
rs_cs1_node(
    struct RS_CS1Host* host,
    int component_id)
{
    assert(host);

    if( !host->tree )
        return -1;
    return UITree_FindByComponentId(host->tree, component_id);
}

/** The inv container a component draws from, or -1 if it is not an inv widget. */
static int
rs_cs1_component_inv_source(struct UITree const* tree, int component)
{
    assert(component >= 0);

    switch( UITree_CompType(tree, component) )
    {
    case UIELEM_RS_INV:
        return UITree_CompRsInv(tree, component)->inv_source_id;
    case UIELEM_RS_INV_TEXT:
        return UITree_CompRsInvText(tree, component)->inv_source_id;
    case UIELEM_BUILTIN_SIDEBAR:
        return UITree_CompSidebar(tree, component)->inv_source_id;
    default:
        return -1;
    }
}

/** The container an inventory opcode's component counts from, or -1: a component
 *  that draws none, or that does not exist, counts 0. */
static int
rs_cs1_inv_container(
    struct RS_CS1Host* host,
    int component_id)
{
    int component = rs_cs1_node(host, component_id);
    int source_id;

    /* The reference reads the component from its group, decoded then and there
     * (Statics.method4840 op 4: method7918 on (a << 16) + b). */
    if( component < 0 && host->mount_group && host->mount_group(host->mount_user, component_id) )
        component = rs_cs1_node(host, component_id);
    if( component >= 0 )
        source_id = rs_cs1_component_inv_source(host->tree, component);
    else
        /* Without a mount: an inventory the server sends to a component that is
         * not open is kept under that component's id. */
        source_id = host->mount_group ? -1 : component_id;
    return source_id >= 0 ? InvManager_ContainerForSource(host->invs, source_id) : -1;
}

static int
rs_cs1_exec_inv(
    struct RS_CS1Host* host,
    struct CS1VM_HostRequest const* request)
{
    int const obj_id = request->u.inv.obj_id;
    int container_id;
    int total;

    if( request->u.inv.component_id < 0 || obj_id < 0 || !host->invs )
        return 0;
    container_id = rs_cs1_inv_container(host, request->u.inv.component_id);
    if( container_id < 0 )
        return 0;
    /* Containers store real obj ids (INV_MANAGER_EMPTY_OBJ_ID, -1, = empty
     * slot; obj 0 is a real item), so the script's obj id is compared as-is --
     * no +1 offset like the reference client's linkObjType. */
    total = InvManager_Total(host->invs, container_id, obj_id);
    if( request->kind == CS1VM_HOST_REQUEST_INV_CONTAINS )
        return total > 0 ? CS1VM_VALUE_INFINITY : 0;
    return total;
}

static int
rs_cs1_exec_stat(
    struct RS_CS1Host const* host,
    struct CS1VM_HostRequest const* request)
{
    assert(host);
    assert(request);

    int skill = request->u.stat.skill;
    bool in_range = skill >= 0 && skill < RS_PLAYER_STATS_SKILL_COUNT;

    /* Level defaults to 1 (a fresh account) so level-gated interfaces render
     * sensibly before any stat sync exists; xp defaults to 0. */
    switch( request->kind )
    {
    case CS1VM_HOST_REQUEST_STAT_LEVEL:
        return (host->stats && in_range) ? host->stats->current_level[skill] : 1;
    case CS1VM_HOST_REQUEST_STAT_BASE_LEVEL:
        return (host->stats && in_range) ? host->stats->base_level[skill] : 1;
    case CS1VM_HOST_REQUEST_STAT_XP:
        return (host->stats && in_range) ? host->stats->xp[skill] : 0;
    case CS1VM_HOST_REQUEST_STAT_XP_REMAINING:
        return host->stats ? RS_PlayerStats_XpRemaining(host->stats, skill) : 0;
    default:
        return 0;
    }
}

static int
rs_cs1_host_answer(
    struct RS_CS1Host* host,
    struct CS1VM_HostRequest const* request)
{
    assert(host);
    assert(request);

    switch( request->kind )
    {
    case CS1VM_HOST_REQUEST_STAT_LEVEL:
    case CS1VM_HOST_REQUEST_STAT_BASE_LEVEL:
    case CS1VM_HOST_REQUEST_STAT_XP:
    case CS1VM_HOST_REQUEST_STAT_XP_REMAINING:
        return rs_cs1_exec_stat(host, request);

    case CS1VM_HOST_REQUEST_INV_COUNT:
    case CS1VM_HOST_REQUEST_INV_CONTAINS:
        return rs_cs1_exec_inv(host, request);

    case CS1VM_HOST_REQUEST_VARP:
        return host->varps ? VarPManager_GetVarp(host->varps, request->u.varp.varp_id) : 0;

    case CS1VM_HOST_REQUEST_VARBIT:
        return host->varps ? VarPManager_GetVarbit(host->varps, request->u.varbit.varbit_id) : 0;

    case CS1VM_HOST_REQUEST_COMBAT_LEVEL:
        return host->stats ? host->stats->combat_level : 3;

    case CS1VM_HOST_REQUEST_TOTAL_LEVEL:
        return host->stats ? RS_PlayerStats_TotalLevel(host->stats) : 0;

    case CS1VM_HOST_REQUEST_RUNENERGY:
        return host->stats ? host->stats->run_energy : 100;

    case CS1VM_HOST_REQUEST_RUNWEIGHT:
        return host->stats ? host->stats->run_weight : 0;

    case CS1VM_HOST_REQUEST_COORD_X:
        return host->stats ? host->stats->coord_x : 0;

    case CS1VM_HOST_REQUEST_COORD_Z:
        return host->stats ? host->stats->coord_z : 0;
    }

    return 0;
}

void
RS_CS1Host_Exec(
    struct CS1VM* vm,
    struct CS1VM_HostRequest* request)
{
    struct RS_CS1Host* host = (struct RS_CS1Host*)CS1VM_USER(vm);

    assert(host);
    assert(request);
    request->out_value = rs_cs1_host_answer(host, request);
}

/** Borrowed view of a component's CS1 arrays, as stored by UITree_SetBehavior. */
static void
rs_cs1_component_scripts(
    struct UITree const* tree,
    int component,
    struct CS1VM_ComponentScripts* out)
{
    assert(component >= 0);
    assert(out);

    memset(out, 0, sizeof(*out));
    out->scripts_count = UITree_CompScriptsCount(tree, component);
    out->scripts = UITree_CompScripts(tree, component);
    out->scripts_lengths = UITree_CompScriptsLengths(tree, component);
    out->comparator_count = UITree_CompComparatorCount(tree, component);
    out->comparator = UITree_CompScriptComparator(tree, component);
    out->operand = UITree_CompScriptOperand(tree, component);
}

bool
RS_CS1Host_ComponentActive(
    struct RS_CS1Host* host,
    int component)
{
    struct CS1VM_ComponentScripts set;

    assert(host);
    assert(component >= 0);
    if( UITree_CompScriptsCount(host->tree, component) <= 0 )
        return false;
    rs_cs1_component_scripts(host->tree, component, &set);
    return CS1VM_EvalActive(&host->vm, &set);
}

int
RS_CS1Host_ComponentValue(
    struct RS_CS1Host* host,
    int component,
    int script_index)
{
    struct CS1VM_ComponentScripts set;

    assert(host);
    assert(component >= 0);
    if( UITree_CompScriptsCount(host->tree, component) <= 0 )
        return 0;
    rs_cs1_component_scripts(host->tree, component, &set);
    return CS1VM_EvalValue(&host->vm, &set, script_index);
}

/* ---- the pass ------------------------------------------------------------ */

/** True when the component's text carries a %N placeholder. */
static bool
rs_cs1_text_has_placeholder(
    struct UITree const* tree,
    int component)
{
    char const* text;
    char const* active;

    if( UITree_CompType(tree, component) != UIELEM_RS_TEXT )
        return false;
    text = UITree_CompRsText(tree, component)->text;
    active = UITree_CompRsText(tree, component)->text_active;
    return (text && strchr(text, '%')) || (active && strchr(active, '%'));
}

static void
rs_cs1_trace(
    struct UITree const* tree,
    int component,
    char const* what,
    int value)
{
    if( ToriTelemetry_DebugEnv("TORIRS_TRACE_NATIVE_UI") )
        TORIRS_REPORT(
            "NATIVE_CS1 com=%d incarnation=%" PRIu64 " %s=%d\n",
            UITree_CompComponentId(tree, component),
            UITree_CompIncarnation(tree, component),
            what,
            value);
}

static bool
rs_cs1_eval_component(
    struct RS_CS1Host* host,
    int component)
{
    struct UITree* tree = host->tree;
    int const active = RS_CS1Host_ComponentActive(host, component) ? 1 : 0;
    bool changed = false;

    if( UITree_CompCs1Active(tree, component) != active )
    {
        (void)UITree_SetCS1ActiveAt(tree, component, active);
        rs_cs1_trace(tree, component, "active", active);
        changed = true;
    }
    if( !rs_cs1_text_has_placeholder(tree, component) )
        return changed;
    for( int i = 0; i < UITREE_CS1_VALUE_MAX; i++ )
    {
        int const value = RS_CS1Host_ComponentValue(host, component, i);
        char what[16];

        if( UITree_CompCs1Values(tree, component)[i] == value )
            continue;
        (void)UITree_SetCS1ValueAt(tree, component, i, value);
        snprintf(what, sizeof(what), "value[%d]", i);
        rs_cs1_trace(tree, component, what, value);
        changed = true;
    }
    return changed;
}

bool
RS_CS1Host_EvalTree(struct RS_CS1Host* host)
{
    struct UITreeNodeSet const* scripted;
    bool changed = false;

    assert(host);
    assert(host->tree);
    /* The set, not the tree: an if3 tree of thousands of nodes has none. A mount
     * an opcode makes adds to it, and those are evaluated in the same pass. */
    scripted = &host->tree->cs1_scripts;
    for( int32_t i = 0; i < scripted->count; i++ )
        changed |= rs_cs1_eval_component(host, scripted->slots[i]);
    return changed;
}

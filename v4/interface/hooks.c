#include "interface/hooks.h"

#include "interface/interface_internal.h"
#include "interface/nodes.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdlib.h>

bool
Interface_FindHook(
    struct Interface* ui,
    int32_t node,
    enum UITreeHookKind kind,
    struct InterfaceHook* hook)
{
    struct UITreeRuntimeScriptHook const found = UITree_Hook(ui->tree, node, kind);
    int const component = UITree_CompComponentId(ui->tree, node);

    assert(hook);
    if( found.script_id <= 0 || component < 0 )
        return false;
    *hook = (struct InterfaceHook){
        .script = found.script_id,
        .component = component,
        .ints = ui->hook_ints,
        .count = UITree_HookArgsCopy(&found, ui->hook_ints, UITREE_HOOK_ARG_MAX),
        .strings = found.str_mask,
        .texts = ui->hook_texts,
        .text_count = found.str_argc,
    };
    UITree_HookStrArgv(&found, ui->hook_texts, UITREE_HOOK_STR_ARG_MAX);
    return true;
}

static bool
has_hook(
    struct Interface const* ui,
    int32_t node,
    enum UITreeHookKind kind)
{
    return UITree_Hook(ui->tree, node, kind).script_id > 0;
}

static bool
is_visible_to_scripts(
    struct Interface const* ui,
    int32_t node)
{
    int const component = UITree_CompComponentId(ui->tree, node);

    return component >= 0 && !Interface_IsHiddenByGame(ui, component);
}

int32_t
Interface_NextListener(
    struct Interface const* ui,
    enum UITreeHookKind kind,
    int32_t node)
{
    struct UITree const* const tree = ui->tree;

    if( node < 0 )
        UITREE_SCAN_METER(tree);
    for( node++; node < (int32_t)tree->component_count; node++ )
        if( !UITree_CompFreed(tree, node) && has_hook(ui, node, kind) &&
            is_visible_to_scripts(ui, node) )
            return node;
    return -1;
}

int32_t
Interface_NextTimer(
    struct Interface* ui,
    int* at)
{
    int32_t const* nodes = NULL;
    int const count = UITree_TimerWalkOrder(ui->tree, &nodes);

    assert(at);
    while( *at < count )
    {
        int32_t const node = nodes[(*at)++];

        if( is_visible_to_scripts(ui, node) )
            return node;
    }
    return -1;
}

void
Interface_ListResizeListeners(
    struct Interface const* ui,
    struct InterfaceResized* listeners)
{
    struct UITreeResizeHookSnapshot of[INTERFACE_MAX_RESIZE_LISTENERS];

    assert(ui);
    assert(listeners);
    listeners->count = UITree_SnapshotResizeHooks(ui->tree, of, INTERFACE_MAX_RESIZE_LISTENERS);
    for( int i = 0; i < listeners->count; i++ )
        listeners->components[i] = of[i].component_id;
}

/* ---- of a slot that is another one's now ---- */

struct SlotListeners
{
    struct Interface const* ui;
    int* components; /* that are slots, that listen, or in which a script made one that listens; in
                        the order of their numbers */
    int component_count;
    struct UITreeNodeRef* found;
    int count;
};

static void
add_listener(
    struct SlotListeners* to,
    int32_t node)
{
    if( has_hook(to->ui, node, UITREE_HOOK_ON_SUB_CHANGE) )
        to->found[to->count++] = UITree_RefAt(to->ui->tree, node);
}

/* What scripts made in it, each behind what they made in that. */
static void
add_dynamic_listeners(
    struct SlotListeners* to,
    int32_t node)
{
    struct UITree const* const tree = to->ui->tree;

    for( int32_t in = UITree_CompFirstChild(tree, node); in >= 0;
         in = UITree_CompNextSibling(tree, in) )
        if( UITree_CompDynamic(tree, in) )
        {
            add_dynamic_listeners(to, in);
            add_listener(to, in);
        }
}

/* In the reference's order (rev-239 class415.method9509): the components of an interface as its
 * file has them, which is by their numbers, and of each what scripts made in it, then what is open
 * in it, then itself. */
static void
add_group_listeners(
    struct SlotListeners* to,
    int group)
{
    for( int i = 0; i < to->component_count; i++ )
    {
        int const component = to->components[i];
        int32_t node;
        int inside;

        if( component >> 16 != group || (i > 0 && component == to->components[i - 1]) )
            continue;
        node = Interface_FindNode(to->ui, component);
        if( node < 0 )
            continue;
        add_dynamic_listeners(to, node);
        inside = Interface_GroupInSlot(to->ui, component);
        if( inside >= 0 )
            add_group_listeners(to, inside);
        add_listener(to, node);
    }
}

static int
compare_ints(
    void const* a,
    void const* b)
{
    int const x = *(int const*)a;
    int const y = *(int const*)b;

    return (x > y) - (x < y);
}

int
Interface_CountSlotListeners(struct Interface const* ui)
{
    assert(ui);
    return ui->top < 0 ? 0 : ui->tree->sub_change_hooks.count;
}

/* A look at every node took a phone 2 ms, and a login changes thirty slots. */
int
Interface_ListSlotListeners(
    struct Interface const* ui,
    struct UITreeNodeRef* listeners)
{
    struct UITree const* const tree = ui->tree;
    struct UITreeNodeSet const* const hooks = &tree->sub_change_hooks;
    struct SlotListeners to = { .ui = ui, .found = listeners };

    assert(ui->top >= 0);
    assert(listeners);
    to.components = ToriMem_Alloc(
        ToriMem_Ui(),
        (size_t)(tree->interface_parent_count + hooks->count) * sizeof(*to.components));
    assert(to.components);
    for( int i = 0; i < tree->interface_parent_count; i++ )
        to.components[to.component_count++] = tree->interface_parents[i].container_uid;
    for( int i = 0; i < hooks->count; i++ )
    {
        int32_t node = hooks->slots[i];

        while( node >= 0 && UITree_CompDynamic(tree, node) )
            node = UITree_CompParent(tree, node);
        if( node >= 0 )
            to.components[to.component_count++] = UITree_CompComponentId(tree, node);
    }
    qsort(to.components, (size_t)to.component_count, sizeof(*to.components), compare_ints);
    add_group_listeners(&to, ui->top);
    ToriMem_Free(ToriMem_Ui(), to.components);
    assert(to.count <= hooks->count);
    return to.count;
}

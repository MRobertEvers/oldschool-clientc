/* What is open and where, the server's events, layout and the list. The components are v3's
 * (ui/uitree.h). */
#include "interface/interface.h"

#include "interface/interface_internal.h"
#include "interface/nodes.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "ui/uitree_host.h"
#include "ui/uitree_if_events.h"
#include "ui/uitree_layout.h"
#include "ui/uitree_scroll.h"

#include <assert.h>

enum
{
    /* A gameframe with its tabs. It grows. */
    INITIAL_NODES = 2048
};

static int
get_group(int component)
{
    return component >> 16 & 0xffff;
}

/* v3's rs_iface. */
static void
add_top_layer(struct Interface* ui)
{
    ui->top = -1;
    ui->top_layer = UITree_Push(
        ui->tree,
        -1,
        &(struct UITreeNodeSpec){
            .type = UIELEM_RS_LAYER,
            .component_id = -1,
            .has_position = 1,
            .position = { .kind = UIPOS_XY },
        });
    assert(ui->top_layer >= 0);
}

struct Interface*
Interface_New(
    int width,
    int height)
{
    struct Interface* const ui = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*ui));

    assert(ui);
    assert(width > 0);
    assert(height > 0);
    ui->tree = UITree_New(INITIAL_NODES);
    UITree_LayoutSetRootSize(width, height);
    UITree_EmitBufferInit(&ui->list);
    ui->world_entry = -1;
    add_top_layer(ui);
    Interface_ResetGameframe(ui);
    return ui;
}

void
Interface_Free(struct Interface* ui)
{
    if( !ui )
        return;
    Interface_ResetGameframe(ui);
    UIIfEventTable_Free(&ui->events);
    UITree_EmitBufferFree(&ui->list);
    UITree_Free(ui->tree);
    ShownAssets_Free(&ui->assets);
    ToriMem_Free(ToriMem_Ui(), ui->item_covers.rows);
    ToriMem_Free(ToriMem_Ui(), ui->item_covers.first);
    ToriMem_Free(ToriMem_Ui(), ui->children);
    ToriMem_Free(ToriMem_Ui(), ui->unpacking.assets);
    ToriMem_Free(ToriMem_Ui(), ui->requests);
    ToriMem_Free(ToriMem_Ui(), ui);
}

void
Interface_FreeUnusedMemory(struct Interface* ui)
{
    assert(ui);
    UITree_Trim(ui->tree);
    ui->list_is_stale = true;
}

void
Interface_Clear(struct Interface* ui)
{
    assert(ui);
    ui->tree->interface_parent_count = 0;
    UITree_Clear(ui->tree);
    UIIfEventTable_Clear(&ui->events);
    ui->assets.scan_is_due = true;
    ui->unpacking.group = 0;
    Interface_ResetGameframe(ui);
    add_top_layer(ui);
}

struct UITree*
Interface_GetTree(struct Interface* ui)
{
    assert(ui);
    return ui->tree;
}

void
Interface_AttachGroup(
    struct Interface* ui,
    int group,
    int32_t parent)
{
    struct UITreeNodeSet const* const nodes = UITree_GroupNodes(ui->tree, group);

    for( int i = 0; nodes && i < nodes->count; i++ )
    {
        int32_t const node = nodes->slots[i];
        int32_t const above = UITree_CompParent(ui->tree, node);

        if( above >= 0 && UITree_CompComponentId(ui->tree, above) >= 0 &&
            get_group(UITree_CompComponentId(ui->tree, above)) == group )
            continue;
        (void)UITree_SetMountHiddenAt(ui->tree, node, parent < 0);
        if( above != parent )
            (void)UITree_Reparent(ui->tree, node, parent);
    }
}

bool
Interface_IsUnpacked(
    struct Interface const* ui,
    int group)
{
    assert(ui);
    return UITree_GroupPresent(ui->tree, group);
}

/* ---- what is open ---- */

int
Interface_TopGroup(struct Interface const* ui)
{
    assert(ui);
    return ui->top;
}

int
Interface_GroupInSlot(
    struct Interface const* ui,
    int slot)
{
    int at;

    assert(ui);
    at = UITree_InterfaceParentFind(ui->tree, slot);
    return at < 0 ? -1 : ui->tree->interface_parents[at].group_id;
}

void
Interface_ListSlots(
    struct Interface const* ui,
    struct InterfaceSlots* slots)
{
    assert(ui);
    assert(slots);
    slots->count = ui->tree->interface_parent_count;
    for( int i = 0; i < slots->count; i++ )
    {
        slots->slots[i].component = ui->tree->interface_parents[i].container_uid;
        slots->slots[i].group = ui->tree->interface_parents[i].group_id;
        slots->slots[i].type = ui->tree->interface_parents[i].type;
    }
}

static int
find_filled_slot_in(
    struct UITree const* tree,
    int group)
{
    for( int i = 0; i < tree->interface_parent_count; i++ )
        if( get_group(tree->interface_parents[i].container_uid) == group )
            return tree->interface_parents[i].container_uid;
    return -1;
}

/* First what is open in it. */
static void
unload_group(
    struct Interface* ui,
    int group,
    struct InterfaceClosed* closed)
{
    int inner;

    while( (inner = find_filled_slot_in(ui->tree, group)) >= 0 )
        (void)Interface_Close(ui, inner, closed);
    UITree_ReclaimInterfaceGroup(ui->tree, group);
    ui->assets.scan_is_due = true;
    assert(closed->count <= UITREE_INTERFACE_PARENT_MAX);
    closed->groups[closed->count++] = group;
}

/* What is in the slot leaves it. Its events go with that; its components too, unless it is what
 * comes in (rev-239 class415.method9520). */
static bool
empty_slot(
    struct Interface* ui,
    int slot,
    int incoming,
    struct InterfaceClosed* closed)
{
    int const group = Interface_GroupInSlot(ui, slot);

    if( group < 0 )
        return false;
    UIIfEventTable_DropGroup(&ui->events, group);
    UITree_InterfaceParentClear(ui->tree, slot);
    /* A server of 2004 counts on it that what he has put on a component stays there for the
     * session, open or not: in that client all of them are always there. */
    if( group != incoming && ui->gameframe.is_built )
        Interface_AttachGroup(ui, group, -1);
    else if( group != incoming )
        unload_group(ui, group, closed);
    Interface_UpdateChatSlots(ui, slot);
    return true;
}

bool
Interface_Close(
    struct Interface* ui,
    int slot,
    struct InterfaceClosed* closed)
{
    assert(ui);
    assert(closed);
    /* Any answer to "Please wait..." is one (v3: the reference clears it at each open and
     * close). */
    UITree_SetPausePending(ui->tree, -1);
    return empty_slot(ui, slot, -1, closed);
}

/* What is open in the group, its slots being there again. */
static void
attach_inner_groups(
    struct Interface* ui,
    int group)
{
    struct UITree const* const tree = ui->tree;

    for( int i = 0; i < tree->interface_parent_count; i++ )
        if( get_group(tree->interface_parents[i].container_uid) == group )
            Interface_AttachGroup(
                ui,
                tree->interface_parents[i].group_id,
                UITree_FindByComponentId(tree, tree->interface_parents[i].container_uid));
}

/* v3's table has a fixed size: one whose slot is not there is forgotten when it is full. */
static void
fill_slot(
    struct Interface* ui,
    int slot,
    int group,
    int type,
    struct InterfaceClosed* closed)
{
    struct UITree* const tree = ui->tree;

    for( int i = 0; tree->interface_parent_count == UITREE_INTERFACE_PARENT_MAX &&
                    i < UITREE_INTERFACE_PARENT_MAX;
         i++ )
        if( UITree_FindByComponentId(tree, tree->interface_parents[i].container_uid) < 0 )
        {
            TORIRS_ERR(
                "interface: too many are open; %d is closed\n",
                tree->interface_parents[i].group_id);
            (void)empty_slot(ui, tree->interface_parents[i].container_uid, -1, closed);
        }
    (void)UITree_InterfaceParentSet(tree, slot, group, type);
    Interface_AttachGroup(ui, group, UITree_FindByComponentId(tree, slot));
    attach_inner_groups(ui, group);
    Interface_UpdateChatSlots(ui, slot);
}

/* ---- sizes ---- */

static void
copy_listener_sizes(
    struct UITree const* tree,
    struct ListenerSizes* sizes)
{
    assert(tree->resize_hooks.count <= INTERFACE_MAX_RESIZE_LISTENERS);
    sizes->count =
        UITree_SnapshotResizeHooks(tree, sizes->listeners, INTERFACE_MAX_RESIZE_LISTENERS);
}

/* `slot` -1: anywhere. Else those in it. */
static void
list_resized(
    struct Interface* ui,
    struct ListenerSizes const* before,
    int slot,
    struct InterfaceResized* resized)
{
    struct UITree const* const tree = ui->tree;
    int32_t const inside = slot < 0 ? -1 : UITree_FindByComponentId(tree, slot);
    int const count = UITree_CollectResizedHookIds(
        tree,
        before->listeners,
        before->count,
        1,
        resized->components,
        INTERFACE_MAX_RESIZE_LISTENERS);

    resized->count = 0;
    for( int i = 0; i < count; i++ )
    {
        int32_t node = UITree_FindByComponentId(tree, resized->components[i]);

        while( node >= 0 && node != inside )
            node = UITree_CompParent(tree, node);
        if( node == inside )
            resized->components[resized->count++] = resized->components[i];
    }
}

/* The old top goes. What is open in it stays, and what was open in the new one is back. */
static void
replace_top(
    struct Interface* ui,
    int group,
    struct InterfaceClosed* closed)
{
    struct UITreeInterfaceParent stay[UITREE_INTERFACE_PARENT_MAX];
    int const count = ui->tree->interface_parent_count;

    Interface_UpdateLayout(ui);
    copy_listener_sizes(ui->tree, &ui->last_top_sizes);
    for( int i = 0; i < count; i++ )
    {
        stay[i] = ui->tree->interface_parents[i];
        if( get_group(stay[i].container_uid) == ui->top )
            Interface_AttachGroup(ui, stay[i].group_id, -1);
    }
    if( ui->top >= 0 )
    {
        /* It would take them with it. */
        ui->tree->interface_parent_count = 0;
        unload_group(ui, ui->top, closed);
        for( int i = 0; i < count; i++ )
            (void)UITree_InterfaceParentSet(
                ui->tree, stay[i].container_uid, stay[i].group_id, stay[i].type);
    }
    ui->top = group;
    Interface_AttachGroup(ui, group, ui->top_layer);
    attach_inner_groups(ui, group);
}

void
Interface_Open(
    struct Interface* ui,
    int slot,
    int group,
    int type,
    struct InterfaceClosed* closed)
{
    assert(ui);
    assert(closed);
    assert(UITree_GroupPresent(ui->tree, group));
    UITree_SetPausePending(ui->tree, -1);
    if( slot < 0 )
    {
        if( group != ui->top )
            replace_top(ui, group, closed);
        return;
    }
    (void)empty_slot(ui, slot, group, closed);
    fill_slot(ui, slot, group, type, closed);
}

bool
Interface_MoveToSlot(
    struct Interface* ui,
    int from_slot,
    int to_slot,
    struct InterfaceClosed* closed,
    struct InterfaceResized* resized)
{
    struct UITreeInterfaceParent moved = { .group_id = -1 };
    struct ListenerSizes before;
    int at;
    bool emptied;

    assert(ui);
    assert(closed);
    assert(resized);
    resized->count = 0;
    if( from_slot == to_slot )
        return false;
    if( UITree_FindByComponentId(ui->tree, from_slot) >= 0 )
    {
        Interface_UpdateLayout(ui);
        copy_listener_sizes(ui->tree, &before);
    }
    else
        before = ui->last_top_sizes;
    at = UITree_InterfaceParentFind(ui->tree, from_slot);
    if( at >= 0 )
    {
        moved = ui->tree->interface_parents[at];
        UITree_InterfaceParentClear(ui->tree, from_slot);
    }
    UITree_SetPausePending(ui->tree, -1);
    emptied = empty_slot(ui, to_slot, moved.group_id, closed);
    if( at < 0 )
        return emptied;
    fill_slot(ui, to_slot, moved.group_id, moved.type, closed);
    Interface_UpdateLayout(ui);
    if( UITree_FindByComponentId(ui->tree, to_slot) >= 0 )
        list_resized(ui, &before, to_slot, resized);
    return true;
}

/* ---- events ---- */

void
Interface_SetEvents(
    struct Interface* ui,
    int component,
    int from,
    int to,
    int events)
{
    assert(ui);
    UIIfEventTable_Set(&ui->events, component, from, to, events);
}

unsigned
Interface_GetEvents(
    struct Interface const* ui,
    int component)
{
    assert(ui);
    return UIIfEventTable_Effective(&ui->events, ui->tree, component);
}

void
Interface_ClearEvents(struct Interface* ui)
{
    assert(ui);
    UIIfEventTable_Clear(&ui->events);
}

/* ---- layout and the list ---- */

void
Interface_UpdateLayout(struct Interface* ui)
{
    assert(ui);
    UITree_EnsureLayout(ui->tree);
}

void
Interface_InvalidateLayout(struct Interface* ui)
{
    assert(ui);
    UITree_LayoutInvalidate(ui->tree);
}

/* At the right edge from top to bottom, and of a width of its own. */
static bool
is_right_strip(
    struct UITree const* tree,
    int32_t node)
{
    return UITree_CompWidthMode(tree, node) == 0 && UITree_CompHeightMode(tree, node) == 1 &&
           UITree_CompXMode(tree, node) == 2 && UITree_CompAbsX(tree, node) > 0 &&
           UITree_CompAbsX(tree, node) + UITree_CompAbsW(tree, node) == UITREE_LAYOUT_ROOT_W &&
           UITree_CompAbsH(tree, node) >= UITREE_LAYOUT_ROOT_H - 2;
}

/* (v3's UITree_MeasureRightChromeStripWidth looks at the slot alone. With the strip switched off in
 * the settings that is 300 wide and what is in it is hidden: v3's window grew by that at a login.)
 */
int
Interface_MeasureRightStrip(struct Interface const* ui)
{
    int width = 0;

    assert(ui);
    for( int i = 0; i < ui->tree->interface_parent_count; i++ )
    {
        int const group = ui->tree->interface_parents[i].group_id;
        int32_t const slot = Interface_FindNode(ui, ui->tree->interface_parents[i].container_uid);
        int32_t const inside = Interface_FindNode(ui, group << 16);

        if( slot >= 0 && inside >= 0 && is_right_strip(ui->tree, slot) &&
            UITree_CompAbsW(ui->tree, slot) > width &&
            !UITree_ComponentHiddenOrOrphaned(ui->tree, inside) )
            width = UITree_CompAbsW(ui->tree, slot);
    }
    return width;
}

bool
Interface_FindFocusedTextRows(
    struct Interface const* ui,
    int* top,
    int* bottom)
{
    struct UITree const* const tree = ui->tree;
    int32_t const node = UITree_ResolveRef(tree, tree->caret_text);
    int x;
    int width;
    int height;

    if( node < 0 || UITree_NodeOrAncestorDisplayHidden(tree, node) ||
        !UITree_NodeDrawnBounds(tree, node, &x, top, &width, &height) )
        return false;
    *top -= tree->layout_resolved_root_y;
    *bottom = *top + height;
    return true;
}

bool
Interface_EndScanMeterFrame(
    struct Interface const* ui,
    struct UITreeScanMeterReport* report)
{
    assert(ui);
    return UITree_ScanMeterEndFrame(ui->tree, report) != 0;
}

void
Interface_SetCanvasSize(
    struct Interface* ui,
    int width,
    int height,
    struct InterfaceResized* resized)
{
    struct ListenerSizes before;

    assert(ui);
    assert(width > 0);
    assert(height > 0);
    assert(resized);
    resized->count = 0;
    if( width == UITREE_LAYOUT_ROOT_W && height == UITREE_LAYOUT_ROOT_H )
        return;
    copy_listener_sizes(ui->tree, &before);
    UITree_LayoutSetRootSize(width, height);
    UITree_LayoutInvalidate(ui->tree);
    Interface_UpdateLayout(ui);
    list_resized(ui, &before, -1, resized);
}

struct UITreeEmitBuffer*
Interface_BuildDrawList(
    struct Interface* ui,
    struct UITreeHost* host,
    int hovered,
    enum InterfaceListChange* change)
{
    bool made;

    assert(ui);
    assert(host);
    assert(change);
    assert(ui->requests_taken == ui->request_count);
    Interface_UpdateLayout(ui);
    made =
        Interface_TakeGameframeChanged(ui) || ui->list_is_stale ||
        ui->list.volatile_unrefreshable ||
        !UITree_EmitRetainGateQuiet(ui->tree, host, &ui->list, hovered, &ui->list_stamp) ||
        !UITree_EmitRetainGateRefreshVolatile(ui->tree, host, &ui->list, &hovered, &ui->list_stamp);
    if( made )
    {
        ui->list.count = 0;
        ui->list_is_stale = false;
        UITree_EmitWalk(ui->tree, host, &ui->list, hovered);
    }
    UITree_EmitRetainGateCapture(ui->tree, &ui->list, hovered, &ui->list_stamp);
    if( made )
    {
        ShownAssets_ResolveList(ui);
        *change = INTERFACE_LIST_NEW;
    }
    else
        *change =
            ShownAssets_ResolvePending(ui) ? INTERFACE_LIST_SPRITES_CHANGED : INTERFACE_LIST_SAME;
    return &ui->list;
}

struct UITreeEmitDesc const*
Interface_GetWorldEntry(struct Interface const* ui)
{
    assert(ui);
    return ui->world_entry < 0 ? NULL : &ui->list.cmds[ui->world_entry];
}

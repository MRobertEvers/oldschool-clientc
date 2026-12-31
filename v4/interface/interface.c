/* What is open and where, the server's events, layout and the list. The components are v3's
 * (ui/uitree.h). */
#include "interface/interface.h"

#include "interface/interface_own.h"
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
    NODES_AT_FIRST = 2048
};

static int
group_of(int component)
{
    return component >> 16 & 0xffff;
}

/* v3's rs_iface. */
static void
make_top_place(struct Interface* ui)
{
    ui->top = -1;
    ui->top_place = UITree_Push(
        ui->tree,
        -1,
        &(struct UITreeNodeSpec){
            .type = UIELEM_RS_LAYER,
            .component_id = -1,
            .has_position = 1,
            .position = { .kind = UIPOS_XY },
        });
    assert(ui->top_place >= 0);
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
    ui->tree = UITree_New(NODES_AT_FIRST);
    UITree_LayoutSetRootSize(width, height);
    UITree_EmitBufferInit(&ui->list);
    ui->world_entry = -1;
    make_top_place(ui);
    Frame_Clear(ui);
    return ui;
}

void
Interface_Free(struct Interface* ui)
{
    if( !ui )
        return;
    Frame_Clear(ui);
    UIIfEventTable_Free(&ui->events);
    UITree_EmitBufferFree(&ui->list);
    UITree_Free(ui->tree);
    ShownAssets_Free(&ui->assets);
    ToriMem_Free(ToriMem_Ui(), ui->covers.rows);
    ToriMem_Free(ToriMem_Ui(), ui->covers.first);
    ToriMem_Free(ToriMem_Ui(), ui->children);
    ToriMem_Free(ToriMem_Ui(), ui->unpacking.wanted);
    ToriMem_Free(ToriMem_Ui(), ui->requests);
    ToriMem_Free(ToriMem_Ui(), ui);
}

void
Interface_Clear(struct Interface* ui)
{
    assert(ui);
    ui->tree->interface_parent_count = 0;
    UITree_Clear(ui->tree);
    UIIfEventTable_Clear(&ui->events);
    ui->assets.closed = true;
    ui->unpacking.group = 0;
    Frame_Clear(ui);
    make_top_place(ui);
}

struct UITree*
Interface_Tree(struct Interface* ui)
{
    assert(ui);
    return ui->tree;
}

void
Interface_Hang(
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
            group_of(UITree_CompComponentId(ui->tree, above)) == group )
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
        slots->of[i].component = ui->tree->interface_parents[i].container_uid;
        slots->of[i].group = ui->tree->interface_parents[i].group_id;
        slots->of[i].type = ui->tree->interface_parents[i].type;
    }
}

static int
slot_inside(
    struct UITree const* tree,
    int group)
{
    for( int i = 0; i < tree->interface_parent_count; i++ )
        if( group_of(tree->interface_parents[i].container_uid) == group )
            return tree->interface_parents[i].container_uid;
    return -1;
}

/* First what is open in it. */
static void
unload(
    struct Interface* ui,
    int group,
    struct InterfaceClosed* closed)
{
    int inner;

    while( (inner = slot_inside(ui->tree, group)) >= 0 )
        (void)Interface_Close(ui, inner, closed);
    UITree_ReclaimInterfaceGroup(ui->tree, group);
    ui->assets.closed = true;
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
    if( group != incoming && ui->frame.made )
        Interface_Hang(ui, group, -1);
    else if( group != incoming )
        unload(ui, group, closed);
    Frame_HandleSlot(ui, slot);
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
hang_inside(
    struct Interface* ui,
    int group)
{
    struct UITree const* const tree = ui->tree;

    for( int i = 0; i < tree->interface_parent_count; i++ )
        if( group_of(tree->interface_parents[i].container_uid) == group )
            Interface_Hang(
                ui,
                tree->interface_parents[i].group_id,
                UITree_FindByComponentId(tree, tree->interface_parents[i].container_uid));
}

/* v3's table has a fixed size: one whose slot is not there is forgotten when it is full. */
static void
put_in_slot(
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
    Interface_Hang(ui, group, UITree_FindByComponentId(tree, slot));
    hang_inside(ui, group);
    Frame_HandleSlot(ui, slot);
}

/* ---- sizes ---- */

static void
take_sizes(
    struct UITree const* tree,
    struct Sizes* sizes)
{
    assert(tree->resize_hooks.count <= INTERFACE_LISTEN_MOST);
    sizes->count = UITree_SnapshotResizeHooks(tree, sizes->of, INTERFACE_LISTEN_MOST);
}

/* `slot` -1: anywhere. Else those in it. */
static void
tell_resized(
    struct Interface* ui,
    struct Sizes const* before,
    int slot,
    struct InterfaceResized* resized)
{
    struct UITree const* const tree = ui->tree;
    int32_t const inside = slot < 0 ? -1 : UITree_FindByComponentId(tree, slot);
    int const count = UITree_CollectResizedHookIds(
        tree, before->of, before->count, 1, resized->components, INTERFACE_LISTEN_MOST);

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
change_top(
    struct Interface* ui,
    int group,
    struct InterfaceClosed* closed)
{
    struct UITreeInterfaceParent stay[UITREE_INTERFACE_PARENT_MAX];
    int const count = ui->tree->interface_parent_count;

    Interface_Layout(ui);
    take_sizes(ui->tree, &ui->seen);
    for( int i = 0; i < count; i++ )
    {
        stay[i] = ui->tree->interface_parents[i];
        if( group_of(stay[i].container_uid) == ui->top )
            Interface_Hang(ui, stay[i].group_id, -1);
    }
    if( ui->top >= 0 )
    {
        /* It would take them with it. */
        ui->tree->interface_parent_count = 0;
        unload(ui, ui->top, closed);
        for( int i = 0; i < count; i++ )
            (void)UITree_InterfaceParentSet(
                ui->tree, stay[i].container_uid, stay[i].group_id, stay[i].type);
    }
    ui->top = group;
    Interface_Hang(ui, group, ui->top_place);
    hang_inside(ui, group);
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
            change_top(ui, group, closed);
        return;
    }
    (void)empty_slot(ui, slot, group, closed);
    put_in_slot(ui, slot, group, type, closed);
}

bool
Interface_Move(
    struct Interface* ui,
    int from_slot,
    int to_slot,
    struct InterfaceClosed* closed,
    struct InterfaceResized* resized)
{
    struct UITreeInterfaceParent moved = { .group_id = -1 };
    struct Sizes before;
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
        Interface_Layout(ui);
        take_sizes(ui->tree, &before);
    }
    else
        before = ui->seen;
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
    put_in_slot(ui, to_slot, moved.group_id, moved.type, closed);
    Interface_Layout(ui);
    if( UITree_FindByComponentId(ui->tree, to_slot) >= 0 )
        tell_resized(ui, &before, to_slot, resized);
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
Interface_Events(
    struct Interface const* ui,
    int component)
{
    assert(ui);
    return UIIfEventTable_Effective(&ui->events, ui->tree, component);
}

void
Interface_ForgetEvents(struct Interface* ui)
{
    assert(ui);
    UIIfEventTable_Clear(&ui->events);
}

/* ---- layout and the list ---- */

void
Interface_Layout(struct Interface* ui)
{
    assert(ui);
    UITree_EnsureLayout(ui->tree);
}

void
Interface_LayOutAnew(struct Interface* ui)
{
    assert(ui);
    UITree_LayoutInvalidate(ui->tree);
}

/* At the right edge from top to bottom, and of a width of its own. */
static bool
is_strip(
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

        if( slot >= 0 && inside >= 0 && is_strip(ui->tree, slot) &&
            UITree_CompAbsW(ui->tree, slot) > width &&
            !UITree_ComponentHiddenOrOrphaned(ui->tree, inside) )
            width = UITree_CompAbsW(ui->tree, slot);
    }
    return width;
}

bool
Interface_FindCaretRows(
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
Interface_EndMeterFrame(
    struct Interface const* ui,
    struct UITreeScanMeterReport* report)
{
    assert(ui);
    return UITree_ScanMeterEndFrame(ui->tree, report) != 0;
}

void
Interface_Resize(
    struct Interface* ui,
    int width,
    int height,
    struct InterfaceResized* resized)
{
    struct Sizes before;

    assert(ui);
    assert(width > 0);
    assert(height > 0);
    assert(resized);
    resized->count = 0;
    if( width == UITREE_LAYOUT_ROOT_W && height == UITREE_LAYOUT_ROOT_H )
        return;
    take_sizes(ui->tree, &before);
    UITree_LayoutSetRootSize(width, height);
    UITree_LayoutInvalidate(ui->tree);
    Interface_Layout(ui);
    tell_resized(ui, &before, -1, resized);
}

struct UITreeEmitBuffer*
Interface_List(
    struct Interface* ui,
    struct UITreeHost* host,
    int hovered,
    enum InterfaceListChange* change)
{
    bool made;

    assert(ui);
    assert(host);
    assert(change);
    assert(ui->requests_given == ui->request_count);
    Interface_Layout(ui);
    made = Frame_TakeChanged(ui) || ui->list.volatile_unrefreshable ||
           !UITree_EmitRetainGateQuiet(ui->tree, host, &ui->list, hovered, &ui->listed) ||
           !UITree_EmitRetainGateRefreshVolatile(ui->tree, host, &ui->list, &hovered, &ui->listed);
    if( made )
    {
        ui->list.count = 0;
        UITree_EmitWalk(ui->tree, host, &ui->list, hovered);
    }
    UITree_EmitRetainGateCapture(ui->tree, &ui->list, hovered, &ui->listed);
    if( made )
    {
        ShownAssets_FillList(ui);
        *change = INTERFACE_LIST_NEW;
    }
    else
        *change = ShownAssets_FillLate(ui) ? INTERFACE_LIST_FILLED : INTERFACE_LIST_SAME;
    return &ui->list;
}

struct UITreeEmitDesc const*
Interface_WorldEntry(struct Interface const* ui)
{
    assert(ui);
    return ui->world_entry < 0 ? NULL : &ui->list.cmds[ui->world_entry];
}

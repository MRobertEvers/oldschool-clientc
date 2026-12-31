#include "interface/item_cells.h"

#include "engine/torirs_types.h"
#include "interface/interface_internal.h"
#include "ui/uitree_component_options.h"
#include "ui/uitree_host.h"
#include "ui/uitree_input.h"
#include "ui/uitree_obj_cell.h"
#include "ui/uitree_scroll.h"

#include <assert.h>

enum
{
    BUTTON_TYPE_SPELL = 2 /* the cache of 2004 says it */
};

int
Interface_GetSlotEvents(
    struct Interface const* ui,
    int component,
    int sub)
{
    assert(ui);
    return sub >= 0 ? UIIfEventTable_At(&ui->events, component, sub)
                    : (int)Interface_GetEvents(ui, component);
}

struct InterfaceCell
Interface_FindItemCell(
    struct Interface const* ui,
    int component)
{
    struct InterfaceCell cell = { .obj = -1 };

    assert(ui);
    UIIfEventTable_ButtonTarget(ui->tree, component, &cell.component, &cell.sub);
    return cell;
}

int32_t
Interface_FindShownNode(
    struct Interface* ui,
    int component)
{
    int32_t const node = component < 0 ? -1 : UITree_FindByComponentId(ui->tree, component);

    return node < 0 || UITree_NodeOrAncestorDisplayHidden(ui->tree, node) ? -1 : node;
}

void
Interface_ToComponentPosition(
    struct Interface const* ui,
    int32_t node,
    int* x,
    int* y)
{
    int box_x = 0;
    int box_y = 0;
    int scroll_x = 0;
    int scroll_y = 0;

    assert(ui);
    assert(x);
    assert(y);
    UITree_LayoutGetBounds(ui->tree, node, &box_x, &box_y, NULL, NULL);
    UITree_AccumScrollOffset(ui->tree, node, &scroll_x, &scroll_y);
    *x -= box_x - scroll_x;
    *y -= box_y - scroll_y;
}

bool
Interface_GetSpellTarget(
    struct Interface const* ui,
    int component,
    struct InterfaceTarget* target)
{
    struct UITree const* const tree = ui->tree;
    int32_t const node = UITree_FindByComponentId(tree, component);

    assert(target);
    if( node < 0 )
        return false;
    *target = (struct InterfaceTarget){
        .target_mask = (int)UITree_CompTargetMask(tree, node),
        .verb = UITree_MenuTargetVerb(tree, node).text,
        .name = UITree_MenuOption(tree, node).text,
    };
    if( UITree_CompButtonType(tree, node) == BUTTON_TYPE_SPELL )
    {
        target->name_in_verb = true;
        target->name = UITree_MenuTargetBase(tree, node).text;
    }
    /* One that a script made has its kinds of target from the server alone. */
    if( UITree_CompIf3(tree, node) )
        target->target_mask |=
            (int)((Interface_GetEvents(ui, component) >> TORIRS_TARGET_MASK_IF3_SHIFT) &
                  TORIRS_TARGET_MASK_IF3_BITS);
    return true;
}

static bool
is_inside_box(
    int x,
    int y,
    int left,
    int top,
    int width,
    int height)
{
    return x >= left && y >= top && x < left + width && y < top + height;
}

bool
Interface_IsWorldUncovered(
    struct Interface* ui,
    struct UITreeHost const* host,
    struct UITreeEmitDesc const* view,
    int x,
    int y)
{
    int32_t hit = -1;
    int blocks = 0;

    assert(ui);
    assert(view);
    if( view->kind != UITREE_EMIT_WORLD ||
        !is_inside_box(x, y, view->x, view->y, view->w, view->h) ||
        !is_inside_box(x, y, view->clip.x, view->clip.y, view->clip.w, view->clip.h) )
        return false;
    /* In 2004 an overlay takes no clicks; and a modal covers the world wherever it is drawn, which
     * the caller asks (Client.java: mainModalId). */
    if( ui->gameframe.is_built )
        return true;
    UITree_PointQuery(ui->tree, host, x, y, &blocks, &hit);
    return !blocks && hit < 0;
}

/* ---- an item in a cell ---- */

static int
find_grid_item(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int32_t node,
    int sub)
{
    struct UIInvSlotData in_it = { .obj_id = -1 };
    struct UITreeHostRequest asked = {
        .kind = UITREE_HOST_GET_INV_SOURCE_SLOT,
        .u.get_inv_source_slot = { .source_id = UITree_CompRsInv(tree, node)->inv_source_id,
                                  .slot = sub,
                                  .out = &in_it },
    };

    return UITree_Host(host, &asked) ? in_it.obj_id : -1;
}

/* -1: it is no grid, or not there. */
static int32_t
find_grid_node(
    struct Interface const* ui,
    int component)
{
    int32_t const node = UITree_FindByComponentId(ui->tree, component);

    return node >= 0 && UITree_CompType(ui->tree, node) == UIELEM_RS_INV ? node : -1;
}

int
Interface_FindItemInSlot(
    struct Interface* ui,
    struct UITreeHost const* host,
    int component,
    int sub,
    int32_t* node,
    bool* grid)
{
    int obj = -1;

    assert(ui);
    assert(host);
    assert(node);
    assert(grid);
    *node = find_grid_node(ui, component);
    *grid = *node >= 0;
    if( *grid )
        return find_grid_item(ui->tree, host, *node, sub);
    (void)UITree_ObjCellDynamicAtSlot(ui->tree, component, sub, node, &obj, NULL);
    return obj;
}

/* An empty one of a grid, too. */
static bool
find_cell_at(
    struct Interface* ui,
    struct UITreeHost const* host,
    int x,
    int y,
    struct UITreeObjCell* out)
{
    if( !UITree_ObjCellAt(ui->tree, host, x, y, out) )
        return false;
    UITree_ObjCellApplyEvents(out, UIIfEventTable_At(&ui->events, out->component_id, out->slot));
    if( out->kind == UITREE_OBJ_CELL_GRID )
        out->obj_id = find_grid_item(ui->tree, host, out->node_index, out->slot);
    return true;
}

bool
Interface_FindItemAt(
    struct Interface* ui,
    struct UITreeHost const* host,
    int x,
    int y,
    struct UITreeObjCell* out)
{
    assert(ui);
    return find_cell_at(ui, host, x, y, out) && out->obj_id >= 0;
}

/* It is hidden: so each component that the server armed for drops is asked for its cell there. */
static bool
find_empty_cell_at(
    struct Interface* ui,
    int x,
    int y,
    struct InterfaceCell* out,
    int32_t* out_node)
{
    for( int i = 0; i < ui->events.count; i++ )
    {
        struct UIIfEventRange const* const range = &ui->events.ranges[i];
        int32_t node = -1;
        int slot;

        if( !(range->events & UITREE_FLAG_DRAG_ON) ||
            Interface_FindShownNode(ui, range->com_id) < 0 )
            continue;
        slot = UITree_ObjCellDynamicSlotNodeAt(ui->tree, range->com_id, x, y, &node);
        if( slot < 0 || node < 0 ||
            (range->from >= 0 && range->to >= 0 && (slot < range->from || slot > range->to)) )
            continue;
        *out = (struct InterfaceCell){ range->com_id, slot, UITree_CompItemId(ui->tree, node) };
        *out_node = node;
        return true;
    }
    return false;
}

bool
Interface_FindDropTarget(
    struct Interface* ui,
    struct UITreeHost const* host,
    int x,
    int y,
    struct InterfaceCell* out,
    int32_t* out_node)
{
    struct UITreeObjCell cell;

    if( !find_cell_at(ui, host, x, y, &cell) || !cell.can_drop )
        return find_empty_cell_at(ui, x, y, out, out_node);
    *out = (struct InterfaceCell){ cell.component_id, cell.slot, cell.obj_id };
    *out_node = cell.node_index;
    return true;
}

/* ---- the menu ---- */

int32_t
Interface_FindMenuOptionNode(
    struct Interface* ui,
    struct UIMinimenuPick const* pick)
{
    int32_t node = -1;

    if( pick->id < 0 ||
        (pick->kind != UI_MINIMENU_PICK_UI && pick->kind != UI_MINIMENU_PICK_INV_SLOT) )
        return -1;
    if( pick->kind == UI_MINIMENU_PICK_INV_SLOT )
    {
        node = find_grid_node(ui, pick->id);
        if( node < 0 )
            (void)UITree_ObjCellDynamicAtSlot(
                ui->tree, pick->id, pick->secondary_id, &node, NULL, NULL);
        return node;
    }
    return UITree_FindByComponentId(ui->tree, pick->id);
}

static uint32_t
get_row_events(
    struct Interface const* ui,
    struct UIMinimenuPick const* pick)
{
    return (uint32_t)Interface_GetSlotEvents(
        ui, pick->id, pick->kind == UI_MINIMENU_PICK_INV_SLOT ? pick->secondary_id : -1);
}

void
Interface_StampMenuOptions(
    struct Interface* ui,
    struct UIMinimenu* menu)
{
    for( int i = 0; i < menu->option_count; i++ )
    {
        struct UIMinimenuPick* const pick = &menu->options[i].pick;
        int32_t const node = Interface_FindMenuOptionNode(ui, pick);

        if( node < 0 )
            continue;
        UITree_StampMenuPick(ui->tree, node, pick);
        pick->has_native_events = 1;
        pick->native_events = get_row_events(ui, pick);
    }
}

bool
Interface_IsMenuOptionValid(
    struct Interface* ui,
    struct UITreeHost const* host,
    struct UIMinimenuPick const* pick)
{
    int32_t node;
    bool grid;

    if( pick->kind != UI_MINIMENU_PICK_UI && pick->kind != UI_MINIMENU_PICK_INV_SLOT )
        return true;
    if( !pick->has_node_identity )
        return pick->id < 0;
    /* What a plugin has made has no component id: its node alone says which it is. */
    node = pick->id < 0 ? pick->node_index : Interface_FindMenuOptionNode(ui, pick);
    if( node < 0 || node != pick->node_index || !UITree_MenuPickCurrent(ui->tree, pick) ||
        UITree_NodeOrAncestorDisplayHiddenEx(ui->tree, node, pick->allow_plugin_hidden) ||
        (pick->has_native_events && get_row_events(ui, pick) != pick->native_events) )
        return false;
    if( pick->kind == UI_MINIMENU_PICK_UI || pick->tertiary_id < 0 )
        return true;
    /* Not another item in the same cell. */
    return Interface_FindItemInSlot(ui, host, pick->id, pick->secondary_id, &node, &grid) ==
           pick->tertiary_id;
}

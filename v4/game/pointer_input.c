/*
 * The pointer, a mouse or a finger, over the interface: the menu that is open, what is armed ("Use
 * ... with", a spell), the item that is held, and the mark of a click (core.h). Which hook runs and
 * what is sent is in click.c and menu.c.
 *
 * AN ITEM IN A CELL is held from the press on. The release says what it was: moved far and long
 * enough, it is dropped on another cell; else it is a click on the cell that was pressed.
 */
#include "game/core.h"
#include "game/interface_changes.h"
#include "game/settings_part.h"
#include "interface/cells.h"
#include "interface/interface.h"
#include "interface/nodes.h"
#include "revision/revision.h"
#include "ui/uitree.h"
#include "ui/uitree_obj_cell.h"

#include <assert.h>

/* v3's nodes for the mark, and the menu over all else: in every new tree, after the others. */
void
GameCore_InitPointerInput(struct GameCore* core)
{
    struct UITree* const tree = Interface_Tree(core->interface);
    int const font = Revision_FindFont(core->revision, "b12");
    int const menu_font = GameCore_FontForComponent(core, font);
    struct UITreeNodeSpec mark = {
        .type = UIELEM_BUILTIN_CROSS,
        .component_id = -1,
        .width = 16,
        .height = 16,
        .has_position = 1,
        .position = { .kind = UIPOS_XY },
        .always_dirty = 1,
    };
    struct UITreeNodeSpec menu = {
        .type = UIELEM_BUILTIN_MINIMENU,
        .component_id = -1,
        .has_position = 1,
        .position = { .kind = UIPOS_XY },
        .always_dirty = 1,
        .u.minimenu.font_id = menu_font,
    };

    UIInteraction_Init(&core->pointer);
    UITargetSelect_Reset(&core->armed);
    UIInvDrag_Reset(&core->held);
    UICross_Reset(&core->click_mark);
    UIMinimenu_Reset(&core->left_click);
    (void)GameCore_LoadFont(core, font); /* that the menu is measured with */
    if( core->phone.fingers )            /* a finger's tap has another mark than a click */
    {
        mark.type = UIELEM_BUILTIN_INKWELL;
        mark.width = mark.height = 64;
        mark.u.inkwell.scene_id = mark.u.inkwell.style = -1;
        mark.u.inkwell.walk_color = mark.u.inkwell.interact_color = -1;
    }
    else
        mark.u.sprite.scene_id = -1;
    (void)UITree_Push(tree, -1, &mark);
    GameCore_PushPickersNode(core);
    (void)UITree_Push(tree, -1, &menu);
    core->pointer.minimenu.font_id = menu_font;
    core->left_click.font_id = menu_font;
}

/* v3's walk gives NULL for what it does not ask. */
static void
answer_with(
    int* out,
    int value)
{
    if( out )
        *out = value;
}

bool
GameCore_AnswerTreePointer(
    struct GameCore* core,
    struct UITreeHostRequest* request,
    int* answer)
{
    switch( request->kind )
    {
    case UITREE_HOST_GET_CROSS_ACTIVE:
        *answer = UICross_IsActive(&core->click_mark);
        return true;
    case UITREE_HOST_GET_CROSS_ATLAS_FRAME:
        *answer = UICross_AtlasFrame(&core->click_mark);
        return true;
    case UITREE_HOST_GET_CROSS_POSITION:
        answer_with(request->u.get_cross_position.out_x, core->click_mark.x);
        answer_with(request->u.get_cross_position.out_y, core->click_mark.y);
        *answer = 1;
        return true;
    case UITREE_HOST_GET_MINIMENU_VISIBLE:
        *answer = core->pointer.minimenu.visible;
        return true;
    case UITREE_HOST_GET_MINIMENU_STATE:
        *request->u.get_minimenu_state.out = &core->pointer.minimenu;
        if( request->u.get_minimenu_state.out_other )
            *request->u.get_minimenu_state.out_other = NULL;
        *answer = 1;
        return true;
    case UITREE_HOST_GET_INV_DRAG:
        *answer = UIInvDrag_Ghosting(&core->held, UI_INV_DRAG_LANE_PER_CELL);
        if( !*answer )
            return true;
        answer_with(request->u.get_inv_drag.out_source_id, core->held.source_id);
        answer_with(request->u.get_inv_drag.out_slot, core->held.from_slot);
        answer_with(request->u.get_inv_drag.out_dx, core->held.dx);
        answer_with(request->u.get_inv_drag.out_dy, core->held.dy);
        answer_with(request->u.get_inv_drag.out_component_id, core->held.component_id);
        return true;
    case UITREE_HOST_GET_INV_SELECTION:
        *answer = core->armed.obj.active;
        if( !*answer )
            return true;
        answer_with(request->u.get_inv_selection.out_component_id, core->armed.obj.component_id);
        answer_with(request->u.get_inv_selection.out_slot, core->armed.obj.slot);
        return true;
    default:
        return false;
    }
}

void
GameCore_PickUpItem(
    struct GameCore* core,
    int x,
    int y)
{
    struct UITree* const tree = Interface_Tree(core->interface);
    struct UITreeObjCell cell;
    struct UIInvDragPress press;

    if( !Interface_FindItemAt(core->interface, &core->tree_asks, x, y, &cell) )
        return;
    press = (struct UIInvDragPress){
        .component_id = cell.component_id,
        .node_index = cell.node_index,
        .node_incarnation = Interface_NodeRef(core->interface, cell.node_index).incarnation,
        .can_drag = cell.can_drag != 0,
        .slot = cell.slot,
        .inv_source_id = -1,
        .obj_id = cell.obj_id,
        .dead_zone = (uint8_t)UITree_CompDragDeadZone(tree, cell.node_index),
        .dead_time = (uint8_t)UITree_CompDragDeadTime(tree, cell.node_index),
    };
    UIInvDrag_Arm(&core->held, &press, x, y);
    tree->anti_drag = 1; /* no component under it takes the same press for a drag of its own */
}

bool
GameCore_StillHoldsItem(struct GameCore* core)
{
    struct UIInvDrag const* const held = &core->held;
    struct UITree* const tree = Interface_Tree(core->interface);
    int32_t node = -1;
    int obj = -1;

    return UITree_ObjCellDynamicAtSlot(
               tree, held->component_id, held->from_slot, &node, &obj, NULL) &&
           node == held->node_index &&
           Interface_IsSameNode(core->interface, node, held->node_incarnation) &&
           obj == held->obj_id && Interface_IsNodeShown(core->interface, node);
}

void
GameCore_DropHeldItem(struct GameCore* core)
{
    UIInvDrag_Reset(&core->held);
    Interface_Tree(core->interface)->anti_drag = 0;
}

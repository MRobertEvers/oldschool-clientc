#include "pointer/pointer.h"

#include "input/torirs_input.h"
#include "interface/interface.h"
#include "interface/item_cells.h"
#include "interface/nodes.h"
#include "ui/uitree.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_host.h"
#include "ui/uitree_obj_cell.h"

#include <assert.h>
#include <string.h>

enum
{
    STEP_MS = 20,
    /* v3's, as the mouse's middle button turns the camera. */
    YAW_A_PIXEL = 4,
    PITCH_A_PIXEL = 2,
    CROSS_SIZE = 16,
    TAP_SIZE = 64,
    HOVER_TEXT_X = 4, /* from the corner of the world */
    HOVER_TEXT_Y = 2
};

/* ---- its nodes ---- */

void
Pointer_Reset(
    struct Pointer* p,
    int menu_font)
{
    assert(p);
    UIInteraction_Init(&p->interaction);
    UITargetSelect_Reset(&p->armed);
    UIInvDrag_Reset(&p->held);
    UICross_Reset(&p->click_mark);
    UIMinimenu_Reset(&p->left_click);
    p->interaction.minimenu.font_id = menu_font;
    p->left_click.font_id = menu_font;
}

void
Pointer_AddMarkNode(
    struct Interface* ui,
    bool by_finger)
{
    struct UITreeNodeSpec mark = {
        .type = by_finger ? UIELEM_BUILTIN_INKWELL : UIELEM_BUILTIN_CROSS,
        .component_id = -1,
        .width = by_finger ? TAP_SIZE : CROSS_SIZE,
        .height = by_finger ? TAP_SIZE : CROSS_SIZE,
        .has_position = 1,
        .position = { .kind = UIPOS_XY },
        .always_dirty = 1,
    };

    if( by_finger )
    {
        mark.u.inkwell.scene_id = mark.u.inkwell.style = -1;
        mark.u.inkwell.walk_color = mark.u.inkwell.interact_color = -1;
    }
    else
        mark.u.sprite.scene_id = -1;
    (void)UITree_Push(Interface_GetTree(ui), -1, &mark);
}

void
Pointer_AddMenuNode(
    struct Pointer const* p,
    struct Interface* ui)
{
    struct UITreeNodeSpec const menu = {
        .type = UIELEM_BUILTIN_MINIMENU,
        .component_id = -1,
        .has_position = 1,
        .position = { .kind = UIPOS_XY },
        .always_dirty = 1,
        .u.minimenu.font_id = p->interaction.minimenu.font_id,
    };

    assert(p);
    (void)UITree_Push(Interface_GetTree(ui), -1, &menu);
}

/* v3's walk gives NULL for what it does not ask. */
static void
store_answer(
    int* out,
    int value)
{
    if( out )
        *out = value;
}

bool
Pointer_AnswerTree(
    struct Pointer* p,
    struct UITreeHostRequest* request,
    int* answer)
{
    assert(p);
    assert(request);
    assert(answer);
    switch( request->kind )
    {
    case UITREE_HOST_GET_CROSS_ACTIVE:
        *answer = UICross_IsActive(&p->click_mark);
        return true;
    case UITREE_HOST_GET_CROSS_ATLAS_FRAME:
        *answer = UICross_AtlasFrame(&p->click_mark);
        return true;
    case UITREE_HOST_GET_CROSS_POSITION:
        store_answer(request->u.get_cross_position.out_x, p->click_mark.x);
        store_answer(request->u.get_cross_position.out_y, p->click_mark.y);
        *answer = 1;
        return true;
    case UITREE_HOST_GET_MINIMENU_VISIBLE:
        *answer = p->interaction.minimenu.visible;
        return true;
    case UITREE_HOST_GET_MINIMENU_STATE:
        *request->u.get_minimenu_state.out = &p->interaction.minimenu;
        if( request->u.get_minimenu_state.out_other )
            *request->u.get_minimenu_state.out_other = NULL;
        *answer = 1;
        return true;
    case UITREE_HOST_GET_INV_DRAG:
        *answer = UIInvDrag_Ghosting(&p->held, UI_INV_DRAG_LANE_PER_CELL);
        if( !*answer )
            return true;
        store_answer(request->u.get_inv_drag.out_source_id, p->held.source_id);
        store_answer(request->u.get_inv_drag.out_slot, p->held.from_slot);
        store_answer(request->u.get_inv_drag.out_dx, p->held.dx);
        store_answer(request->u.get_inv_drag.out_dy, p->held.dy);
        store_answer(request->u.get_inv_drag.out_component_id, p->held.component_id);
        return true;
    case UITREE_HOST_GET_INV_SELECTION:
        *answer = p->armed.obj.active;
        if( !*answer )
            return true;
        store_answer(request->u.get_inv_selection.out_component_id, p->armed.obj.component_id);
        store_answer(request->u.get_inv_selection.out_slot, p->armed.obj.slot);
        return true;
    default:
        return false;
    }
}

/* ---- over the interface ---- */

void
Pointer_UpdateInterface(
    struct Pointer* p,
    struct Interface* ui,
    struct UITreeHost* asks,
    struct LibToriRS_Input* input,
    uint64_t now_ms,
    uint64_t step,
    bool by_finger,
    struct UIInteractOut* out)
{
    assert(p);
    assert(out);
    p->interaction.touch_scroll = by_finger;
    p->interaction.client_cycle = step; /* onMouseRepeat goes with the timers of that step */
    UITree_InteractFrame(&p->interaction, Interface_GetTree(ui), asks, input, now_ms, out);
    UIInteraction_Publish(&p->interaction, out);
}

bool
Pointer_BeginScriptDrag(
    struct Pointer* p,
    struct Interface* ui,
    struct UITreeHost* asks,
    struct LibToriRS_Input* input,
    struct UIInteractOut* out)
{
    struct UITree* const tree = Interface_GetTree(ui);
    int32_t node;

    assert(p);
    assert(out);
    if( !tree->pending_drag_pickup )
        return false;
    node = Interface_ResolveNode(ui, tree->pending_drag_pickup_ref);
    if( node >= 0 && Interface_IsNodeShown(ui, node) )
        return UITree_InteractConsumePendingDragPickup(&p->interaction, tree, asks, input, out) > 0;
    tree->pending_drag_pickup = 0;
    return false;
}

static bool
is_node_shown(
    struct Interface const* ui,
    int32_t node,
    uint64_t incarnation)
{
    return Interface_IsSameNode(ui, node, incarnation) && Interface_IsNodeShown(ui, node);
}

bool
Pointer_IsIntentValid(
    struct Interface* ui,
    struct UIIntent const* intent)
{
    assert(intent);
    if( intent->has_node_identity ? !is_node_shown(ui, intent->node_index, intent->node_incarnation)
                                  : Interface_FindShownNode(ui, intent->component_id) < 0 )
        return false;
    if( !intent->has_drag_target || intent->drag_target_id < 0 ) /* over nothing: that is one too */
        return true;
    return intent->has_drag_target_identity
               ? is_node_shown(
                     ui, intent->drag_target_node_index, intent->drag_target_node_incarnation)
               : Interface_FindShownNode(ui, intent->drag_target_id) >= 0;
}

void
Pointer_RemoveClickIntents(
    struct UIInteractOut* out,
    int component)
{
    int kept = 0;

    assert(out);
    for( int i = 0; i < out->intent_count; i++ )
        if( !out->intents[i].is_click || (component >= 0 && out->intents[i].component_id >= 0 &&
                                          out->intents[i].component_id != component) )
            out->intents[kept++] = out->intents[i];
    out->intent_count = kept;
}

static struct InterfaceCell
find_component_cell(
    struct Interface* ui,
    int component)
{
    struct InterfaceCell cell = Interface_FindItemCell(ui, component);

    cell.obj = Interface_DescribeNode(ui, Interface_FindNode(ui, component)).obj;
    return cell;
}

struct ResolvedIntent
Pointer_ResolveIntent(
    struct Interface* ui,
    struct UIIntent const* intent)
{
    struct ResolvedIntent deed = {
        .op = intent->op_index > 0 ? intent->op_index : 1,
        .from = { .component = -1 },
        .to = { .component = -1, .sub = -1 }
    };

    assert(intent);
    if( Interface_FindNode(ui, intent->component_id) >= 0 )
        deed.from = find_component_cell(ui, intent->component_id);
    if( intent->has_event_mouse )
    {
        deed.x = intent->event_mouse_x;
        deed.y = intent->event_mouse_y;
    }
    if( intent->has_drag_target && intent->drag_target_id >= 0 )
        deed.to = find_component_cell(ui, intent->drag_target_id);
    deed.drops = intent->is_drag_complete && intent->drag_target_id >= 0 &&
                 intent->drag_target_id != intent->component_id &&
                 (Interface_GetEvents(ui, intent->drag_target_id) & UITREE_FLAG_DRAG_ON);
    return deed;
}

bool
Pointer_FocusClickedField(
    struct Interface* ui,
    struct UITreeHost* asks,
    struct UIInteractOut const* out,
    int* lost)
{
    struct UITree* const tree = Interface_GetTree(ui);
    int const field = out->clicked_com_id >= 0
                          ? UITree_InputHitTest(tree, asks, out->clicked_x, out->clicked_y)
                          : -1;

    assert(lost);
    *lost = -1;
    if( out->clicked_com_id < 0 && out->clicked_node < 0 && !out->left_click_miss )
        return false;
    *lost = UITree_InputSetFocusId(tree, field);
    if( *lost == field )
        *lost = -1;
    return field >= 0;
}

int
Pointer_FindFocusedField(struct Interface* ui)
{
    return UITree_InputFocusId(Interface_GetTree(ui));
}

int32_t
Pointer_FindClickHook(
    struct Interface* ui,
    int32_t node)
{
    int component = -1;
    struct UITreeRuntimeScriptHook const hook =
        UITree_ResolveClickHook(Interface_GetTree(ui), node, &component);

    return hook.script_id > 0 ? Interface_FindNode(ui, component) : -1;
}

/* ---- the item that is held ---- */

/* The item in the cell there, if there is one. */
static void
hold_item_at(
    struct Pointer* p,
    struct Interface* ui,
    struct UITreeHost* asks,
    int x,
    int y)
{
    struct UITree* const tree = Interface_GetTree(ui);
    struct UITreeObjCell cell;
    struct UIInvDragPress press;

    if( !Interface_FindItemAt(ui, asks, x, y, &cell) )
        return;
    press = (struct UIInvDragPress){
        .component_id = cell.component_id,
        .node_index = cell.node_index,
        .node_incarnation = Interface_NodeRef(ui, cell.node_index).incarnation,
        .can_drag = cell.can_drag != 0,
        .slot = cell.slot,
        .inv_source_id = cell.inv_source_id,
        .obj_id = cell.obj_id,
        .dead_zone = (uint8_t)UITree_CompDragDeadZone(tree, cell.node_index),
        .dead_time = (uint8_t)UITree_CompDragDeadTime(tree, cell.node_index),
    };
    UIInvDrag_Arm(&p->held, &press, x, y);
    tree->anti_drag = 1; /* no component under it takes the same press for a drag of its own */
}

/* The cell is there, and has that item still. */
static bool
is_held_item_valid(
    struct Pointer const* p,
    struct Interface* ui,
    struct UITreeHost* asks)
{
    struct UIInvDrag const* const held = &p->held;
    int32_t node;
    bool grid;
    int const obj =
        Interface_FindItemInSlot(ui, asks, held->component_id, held->from_slot, &node, &grid);

    return node >= 0 && node == held->node_index && obj == held->obj_id &&
           is_node_shown(ui, node, held->node_incarnation);
}

enum HeldItem
Pointer_UpdateHeldItem(
    struct Pointer* p,
    struct Interface* ui,
    struct UITreeHost* asks,
    struct LibToriRS_Input* input,
    bool taken)
{
    assert(p);
    assert(input);
    if( !UIInvDrag_Armed(&p->held) && !taken && !p->interaction.minimenu.visible &&
        LibToriRS_Input_IsMouseDown(input, TORIRSM_LEFT) )
        /* Where the button went down: the pointer may have moved on in the same frame. */
        hold_item_at(
            p, ui, asks, input->press_origin_x[TORIRSM_LEFT], input->press_origin_y[TORIRSM_LEFT]);
    if( !UIInvDrag_Armed(&p->held) )
        return HELD_ITEM_NONE;
    /* Else what comes into the cell next would hang on the pointer. */
    if( !is_held_item_valid(p, ui, asks) )
        return HELD_ITEM_GONE;
    if( !input->curr.mouse_button_up[TORIRSM_LEFT] &&
        LibToriRS_Input_IsMouseHeld(input, TORIRSM_LEFT) )
    {
        (void)UIInvDrag_Hold(&p->held, input->curr.mouse_x, input->curr.mouse_y);
        return HELD_ITEM_DRAGGING;
    }
    return UIInvDrag_Promoted(&p->held) ? HELD_ITEM_DROPPED : HELD_ITEM_CLICKED;
}

void
Pointer_ReleaseHeldItem(
    struct Pointer* p,
    struct Interface* ui)
{
    assert(p);
    UIInvDrag_Reset(&p->held);
    Interface_GetTree(ui)->anti_drag = 0;
}

bool
Pointer_FindItemDrop(
    struct Pointer const* p,
    struct Interface* ui,
    struct UITreeHost* asks,
    int x,
    int y,
    struct ItemDrop* drop)
{
    struct UIInvDrag const* const held = &p->held;
    int32_t node;

    assert(p);
    assert(drop);
    *drop = (struct ItemDrop){
        .from = { held->component_id, held->from_slot, held->obj_id },
        .place = Interface_FindNode(ui, held->component_id),
        .x = x,
        .y = y,
    };
    if( !Interface_FindDropTarget(ui, asks, x, y, &drop->to, &node) ||
        (drop->to.component == drop->from.component && drop->to.sub == drop->from.sub) )
        return false;
    Interface_ToComponentPosition(ui, drop->place, &drop->x, &drop->y);
    drop->target = Interface_FindItemCell(ui, Interface_DescribeNode(ui, node).component);
    return true;
}

/* ---- the camera ---- */

struct CameraDrag
Pointer_ReadCameraDrag(
    struct Pointer* p,
    struct LibToriRS_Input* input,
    bool over_world,
    bool may_turn,
    bool may_wheel)
{
    struct CameraDrag hand = { .wheel = over_world && may_wheel ? input->curr.mouse_wheel_y : 0 };

    assert(p);
    /* The press has to be on the world; the drag may leave it. */
    if( may_turn && input->curr.mouse_button_down[TORIRSM_MIDDLE] && over_world )
        p->turns_camera = true;
    else if( may_turn && p->turns_camera )
        hand = (struct CameraDrag){
            .turns = true,
            .yaw = (input->curr.mouse_x - input->prev.mouse_x) * YAW_A_PIXEL,
            .pitch = (input->curr.mouse_y - input->prev.mouse_y) * PITCH_A_PIXEL,
            .wheel = hand.wheel,
        };
    if( !may_turn || !LibToriRS_Input_IsMouseHeld(input, TORIRSM_MIDDLE) ||
        input->curr.mouse_button_up[TORIRSM_MIDDLE] )
        p->turns_camera = false;
    return hand;
}

/* ---- what it leaves behind ---- */

bool
Pointer_AdvanceClickMark(struct Pointer* p)
{
    assert(p);
    if( !UICross_IsActive(&p->click_mark) )
        return false;
    UICross_Tick(&p->click_mark, STEP_MS);
    return true;
}

bool
Pointer_WriteHoverText(
    struct Pointer* p,
    struct UIMinimenu const* menu,
    struct UITreeEmitClip const* world)
{
    struct UIHoverText* const hover = &p->hover_text;
    struct UIHoverText const was = *hover;

    assert(p);
    assert(world);
    hover->visible = false;
    hover->text[0] = '\0';
    if( menu )
        UIHoverText_Compose(menu, hover);
    hover->x = world->x + HOVER_TEXT_X;
    hover->y = world->y + HOVER_TEXT_Y;
    hover->w = world->w - HOVER_TEXT_X;
    return was.visible != hover->visible || strcmp(was.text, hover->text) != 0;
}

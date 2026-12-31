/*
 * What the player did in this frame (player_input.h). v3's walk over the tree
 * (UITree_InteractFrameWithPointerOwner) finds which components that concerns, and answers with
 * intents; here they become scripts to run and packets to send, in the order in which he did it:
 * the menu, the map, a text field, the default row of what was clicked, the world; then the
 * components' other hooks, the keys, and the item that is held.
 *
 * A script may take away what the next one was for: so each is looked at again before it runs.
 */
#include "game/core.h"
#include "game/interface_changes.h"
#include "game/old_buttons.h"
#include "game/plugin_changes.h"
#include "game/rs_cs2_dispatch.h"
#include "game/rs_cs2_host.h"
#include "interface/cells.h"
#include "interface/frame.h"
#include "interface/interface.h"
#include "interface/nodes.h"
#include "net/net_out.h"
#include "render/world_camera_orbit.h"
#include "revision/revision.h"
#include "scripts/scripts.h"
#include "session/session.h"
#include "ui/uitree_obj_cell.h"

#include <assert.h>

/* v3's, as the mouse's middle button turns the camera. */
#define YAW_A_PIXEL 4
#define PITCH_A_PIXEL 2
/* A step of the game (step.c). */
#define STEP_MS 20

/* ---- hooks ---- */

/* False: it has none. */
static bool
run_hook(
    struct GameCore* core,
    int32_t node,
    enum UITreeHookKind kind,
    struct ScriptsEvent const* event)
{
    struct RS_CS2Call call;

    if( node < 0 || !GameCore_FindHook(core, node, kind, &call) )
        return false;
    GameCore_RunEvent(core, &call, event);
    return true;
}

static bool
is_there(
    struct GameCore const* core,
    int32_t node,
    uint64_t incarnation)
{
    return Interface_IsSameNode(core->interface, node, incarnation) &&
           Interface_IsNodeShown(core->interface, node);
}

static bool
intent_stands(
    struct GameCore* core,
    struct UIIntent const* intent)
{
    if( intent->has_node_identity
            ? !is_there(core, intent->node_index, intent->node_incarnation)
            : Interface_FindShownNode(core->interface, intent->component_id) < 0 )
        return false;
    if( !intent->has_drag_target || intent->drag_target_id < 0 ) /* over nothing: that is one too */
        return true;
    return intent->has_drag_target_identity
               ? is_there(
                     core, intent->drag_target_node_index, intent->drag_target_node_incarnation)
               : Interface_FindShownNode(core->interface, intent->drag_target_id) >= 0;
}

static void
send_drag(
    struct GameCore* core,
    struct InterfaceCell const* from,
    struct InterfaceCell const* to)
{
    SESSION_SEND(
        core->session,
        net_out_inv_buttond(
            net->rev,
            net->random_out,
            buf,
            sizeof(buf),
            from->component,
            from->obj,
            from->sub,
            to->component,
            to->obj,
            to->sub,
            0));
}

/* The server hears of it behind the script, which shows it already. */
static void
run_intent(
    struct GameCore* core,
    struct UIIntent const* intent)
{
    struct ScriptsEvent event = { .op = intent->op_index > 0 ? intent->op_index : 1,
                                  .key_code = -1,
                                  .drop_component = -1,
                                  .drop_child = -1 };
    bool const drops =
        intent->is_drag_complete && intent->drag_target_id >= 0 &&
        intent->drag_target_id != intent->component_id &&
        (Interface_Events(core->interface, intent->drag_target_id) & UITREE_FLAG_DRAG_ON);
    struct InterfaceCell from = { .component = -1 };
    struct InterfaceCell to = { .component = -1 };
    int32_t const node = Interface_FindNode(core->interface, intent->component_id);

    if( node >= 0 )
    {
        from = Interface_FindItemCell(core->interface, intent->component_id);
        from.obj = Interface_DescribeNode(core->interface, node).obj;
    }
    if( intent->has_event_mouse )
    {
        event.mouse_x = intent->event_mouse_x;
        event.mouse_y = intent->event_mouse_y;
    }
    if( intent->has_drag_target && intent->drag_target_id >= 0 )
    {
        to = Interface_FindItemCell(core->interface, intent->drag_target_id);
        to.obj = Interface_DescribeNode(
                     core->interface, Interface_FindNode(core->interface, intent->drag_target_id))
                     .obj;
        event.drop_component = to.component;
        event.drop_child = to.sub;
    }
    if( intent->has_hook )
        (void)run_hook(core, intent->hook_node, intent->hook_kind, &event);
    if( drops )
        send_drag(core, &from, &to);
    /* The key of an operation is that operation. */
    if( intent->is_op_key && node >= 0 &&
        (Interface_Events(core->interface, intent->component_id) & (1u << event.op)) )
        GameCore_SendOperation(
            core,
            &(struct ScriptsPicked){
                .target = from.component, .sub = from.sub, .obj = from.obj, .op = event.op });
}

static void
run_intents(
    struct GameCore* core,
    struct UIInteractOut const* out)
{
    for( int i = 0; i < out->intent_count; i++ )
        if( intent_stands(core, &out->intents[i]) )
            run_intent(core, &out->intents[i]);
}

/* A script that a press ran took hold of its component (cc_dragpickup): the drag begins with the
 * first frame behind it. */
static void
begin_picked_up_drag(struct GameCore* core)
{
    struct UITree* const tree = Interface_Tree(core->interface);
    struct UIInteractOut out;
    int32_t node;

    if( !tree->pending_drag_pickup )
        return;
    node = Interface_ResolveNode(core->interface, tree->pending_drag_pickup_ref);
    if( node < 0 || !Interface_IsNodeShown(core->interface, node) )
        tree->pending_drag_pickup = 0;
    else if(
        UITree_InteractConsumePendingDragPickup(
            &core->pointer, tree, &core->tree_asks, core->device.input, &out) > 0 )
        run_intents(core, &out);
}

/* ---- the item that is held ---- */

static void
drop(
    struct GameCore* core,
    int x,
    int y)
{
    struct UIInvDrag const held = core->held;
    int32_t const place = Interface_FindNode(core->interface, held.component_id);
    struct InterfaceCell const from = { held.component_id, held.from_slot, held.obj_id };
    struct ScriptsEvent event = { .op = 1, .key_code = -1, .mouse_x = x, .mouse_y = y };
    struct InterfaceCell to;
    struct InterfaceCell target;
    int32_t node;

    if( !Interface_FindDropTarget(core->interface, &core->tree_asks, x, y, &to, &node) ||
        (to.component == from.component && to.sub == from.sub) )
        return;
    Interface_FindPlaceIn(core->interface, place, &event.mouse_x, &event.mouse_y);
    target = Interface_FindItemCell(
        core->interface, Interface_DescribeNode(core->interface, node).component);
    event.drop_component = target.component;
    event.drop_child = target.sub;
    if( held.source_id >= 0 )
    {
        GameCore_MoveOldItem(core, &from, &to);
        return;
    }
    if( !run_hook(core, held.node_index, UITREE_HOOK_ON_DRAG_COMPLETE, &event) )
        (void)run_hook(core, place, UITREE_HOOK_ON_DRAG_COMPLETE, &event); /* some have it there */
    send_drag(core, &from, &to);
}

static void
hold(
    struct GameCore* core,
    bool taken)
{
    struct LibToriRS_Input* const in = core->device.input;

    if( !UIInvDrag_Armed(&core->held) && !taken && !core->pointer.minimenu.visible &&
        LibToriRS_Input_IsMouseDown(in, TORIRSM_LEFT) )
        /* Where the button went down: the pointer may have moved on in the same frame. */
        GameCore_PickUpItem(
            core, in->press_origin_x[TORIRSM_LEFT], in->press_origin_y[TORIRSM_LEFT]);
    if( !UIInvDrag_Armed(&core->held) )
        return;
    UITree_HostInputsChanged(
        &core->tree_asks,
        UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_POINTER) |
            UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_INVENTORY));
    /* It was used up or taken, or its interface is gone: else what comes into the cell next would
     * hang on the pointer. */
    if( !GameCore_StillHoldsItem(core) )
    {
        GameCore_DropHeldItem(core);
        return;
    }
    if( !in->curr.mouse_button_up[TORIRSM_LEFT] && LibToriRS_Input_IsMouseHeld(in, TORIRSM_LEFT) )
    {
        (void)UIInvDrag_Hold(&core->held, in->curr.mouse_x, in->curr.mouse_y);
        return;
    }
    if( UIInvDrag_Promoted(&core->held) )
        drop(core, in->curr.mouse_x, in->curr.mouse_y);
    else
        (void)GameCore_RunDefaultRow(core, core->held.grab_x, core->held.grab_y, false);
    GameCore_DropHeldItem(core);
}

/* ---- the clicks ---- */

/* The caret goes into the field that was clicked; any other click takes it away. */
static bool
click_field(
    struct GameCore* core,
    struct UIInteractOut const* out)
{
    struct UITree* const tree = Interface_Tree(core->interface);
    struct ScriptsEvent const event = { .op = 1, .key_code = -1 };
    int const field =
        out->clicked_com_id >= 0
            ? UITree_InputHitTest(tree, &core->tree_asks, out->clicked_x, out->clicked_y)
            : -1;
    int lost;

    if( out->clicked_com_id < 0 && out->clicked_node < 0 && !out->left_click_miss )
        return false;
    lost = UITree_InputSetFocusId(tree, field);
    if( lost >= 0 && lost != field )
        (void)run_hook(
            core,
            Interface_FindNode(core->interface, lost),
            UITREE_HOOK_ON_INPUT_FOCUS_CHANGED,
            &event);
    return field >= 0;
}

/* The row ran the component's hook: its intent must not run it once more. */
static void
leave_out_clicks(
    struct UIInteractOut* out,
    bool all)
{
    int kept = 0;

    for( int i = 0; i < out->intent_count; i++ )
        if( !out->intents[i].is_click || (!all && out->intents[i].component_id >= 0 &&
                                          out->intents[i].component_id != out->clicked_com_id) )
            out->intents[kept++] = out->intents[i];
    out->intent_count = kept;
}

static void
route_clicks(
    struct GameCore* core,
    struct UIInteractOut* out)
{
    struct LibToriRS_Input const* const in = core->device.input;
    bool const menu_free = !out->minimenu_closed && out->minimenu_select < 0;
    bool const holds = UIInvDrag_Armed(&core->held);
    bool const on_component = out->clicked_com_id >= 0 || out->clicked_node >= 0;
    struct UITreeObjCell cell;
    bool on_item;

    if( out->minimenu_select >= 0 )
        GameCore_RunShownMenuRow(core, out->minimenu_select, in->curr.mouse_x, in->curr.mouse_y);
    if( out->right_click )
        GameCore_OpenMenu( /* v3's right_click_x is where the mouse is by now: pick.c */
            core, in->press_origin_x[TORIRSM_RIGHT], in->press_origin_y[TORIRSM_RIGHT]);
    if( out->minimap_click && menu_free )
    {
        GameCore_ClickMiniMap(core, out->minimap_click_x, out->minimap_click_y);
        GameCore_ClearTarget(core);
    }
    on_item = out->clicked_com_id >= 0 &&
              Interface_FindItemAt(
                  core->interface, &core->tree_asks, out->clicked_x, out->clicked_y, &cell);
    if( menu_free && !click_field(core, out) && !holds && !on_item && on_component &&
        GameCore_RunDefaultRow(core, out->clicked_x, out->clicked_y, false) )
        leave_out_clicks(out, false);
    if( out->left_click_miss && menu_free && !holds )
    {
        int const x = out->left_click_miss_x;
        int const y = out->left_click_miss_y;

        if( GameCore_IsPointerOverWorld(core, x, y) )
            (void)GameCore_RunDefaultRow(core, x, y, true);
        else if( Interface_HasFrame(core->interface) )
            (void)GameCore_RunDefaultRow(core, x, y, false); /* a line of its chat box */
        else
            GameCore_ClearTarget(core);
    }
    if( holds || on_item )
        leave_out_clicks(out, true);
}

/* ---- the keys ---- */

static void
run_key(
    struct GameCore* core,
    struct UIInteractOut const* out,
    int bit,
    enum UITreeHookKind kind,
    int code,
    int character)
{
    for( int i = 0; i < out->key_target_count; i++ )
    {
        struct UIKeyTarget const* const target = &out->key_targets[i];
        struct ScriptsEvent const event = { .op = 1,
                                            .mouse_x = out->key_mouse_x - target->abs_x,
                                            .mouse_y = out->key_mouse_y - target->abs_y,
                                            .key_code = code,
                                            .key_char = character };

        if( (target->hooks & bit) && is_there(core, target->node_index, target->node_incarnation) )
            (void)run_hook(core, target->node_index, kind, &event);
    }
}

/* A key into the field that has the caret. False: none has, or nobody sees it. */
static bool
type_into_field(
    struct GameCore* core,
    struct LibToriRS_KeyEvent const* key)
{
    struct UITree* const tree = Interface_Tree(core->interface);
    struct ScriptsEvent const event = { .op = 1, .key_code = -1 };
    struct RS_CS2Host* const host = core->cs2;
    int const field = UITree_InputFocusId(tree);
    bool const enter = key->key_typed == TORIRS_OSRSKEY_ENTER;
    struct TaskRunner no_queue = { 0 };
    bool taken;
    bool listens;

    if( field < 0 )
        return false;
    /* v3 writes down which listeners are due, and tells its queue. Here they run at once. */
    host->main_queue = &no_queue;
    taken = RS_CS2_InputKey(host, &core->tree_asks, key->key_typed, key->key_pressed) != 0;
    host->main_queue = NULL;
    if( !taken )
        return false;
    listens = host->raised.count > 0;
    while( host->raised.count > 0 )
        RS_CS2Records_Drop(&host->raised);
    if( !listens )
        return true;
    if( UITree_InputFocusId(tree) == field )
        (void)run_hook(
            core, Interface_FindNode(core->interface, field), UITREE_HOOK_ON_INPUT_UPDATE, &event);
    else
    {
        if( enter )
            (void)run_hook(
                core,
                Interface_FindNode(core->interface, field),
                UITREE_HOOK_ON_INPUT_SUBMIT,
                &event);
        (void)run_hook(
            core,
            Interface_FindNode(core->interface, field),
            UITREE_HOOK_ON_INPUT_FOCUS_CHANGED,
            &event);
    }
    return true;
}

/* A key that no field takes goes to every component that listens: whose it is, is the scripts'
 * affair. */
static void
route_keys(
    struct GameCore* core,
    struct UIInteractOut const* out)
{
    bool const taken = GameCore_GivePluginsKeys(core);

    for( int i = 0; !taken && i < out->key_event_count; i++ )
        if( !type_into_field(core, &out->key_events[i]) )
            run_key(
                core,
                out,
                UI_KEY_HOOK_TYPED,
                UITREE_HOOK_ON_KEY,
                out->key_events[i].key_typed,
                out->key_events[i].key_pressed);
    for( int i = 0; i < out->key_down_count; i++ )
        run_key(core, out, UI_KEY_HOOK_DOWN, UITREE_HOOK_ON_KEY_DOWN, out->key_down_codes[i], 0);
    for( int i = 0; i < out->key_up_count; i++ )
        run_key(core, out, UI_KEY_HOOK_UP, UITREE_HOOK_ON_KEY_UP, out->key_up_codes[i], 0);
}

/* ---- the camera ---- */

/* CAM_MODE 1, the orb of oculus: the keys move what the camera looks at, and Escape gives it back.
 * (The real client: Statics.method1034, method6646.) */
static void
steer_free_camera(struct GameCore* core)
{
    struct CamScript* const server = &core->camera.server;
    struct Device const* const device = &core->device;

    if( !CamScript_FreeCamera(server) )
        return;
    CamScript_OculusKeys(
        server,
        Device_IsKeyHeld(device, TORIRSK_W),
        Device_IsKeyHeld(device, TORIRSK_S),
        Device_IsKeyHeld(device, TORIRSK_A),
        Device_IsKeyHeld(device, TORIRSK_D),
        Device_IsKeyHeld(device, TORIRSK_R),
        Device_IsKeyHeld(device, TORIRSK_F),
        Device_IsKeyHeld(device, TORIRSK_SHIFT));
    if( !Device_IsKeyHeld(device, TORIRSK_ESCAPE) )
        return;
    SESSION_SEND(core->session, net_out_exit_freecam(net->rev, net->random_out, buf, sizeof(buf)));
    CamScript_ExitFreeCamera(server);
}

static void
turn_camera(
    struct GameCore* core,
    bool over_world,
    bool wheel_free)
{
    struct GameCamera* const camera = &core->camera;
    bool const by_server = CamScript_IsScripted(&camera->server);
    struct LibToriRS_Input* const in = core->device.input;
    int const controls = core->rules.camera.controls;
    bool const arrows = controls & REVCONFIG_CAMERA_CONTROL_ARROW_KEYS;

    camera->keys = (struct WorldCameraKeys){
        .left = arrows && Device_IsKeyHeld(&core->device, TORIRSK_LEFT),
        .right = arrows && Device_IsKeyHeld(&core->device, TORIRSK_RIGHT),
        .up = arrows && Device_IsKeyHeld(&core->device, TORIRSK_UP),
        .down = arrows && Device_IsKeyHeld(&core->device, TORIRSK_DOWN),
    };
    steer_free_camera(core);
    /* The revision's list is of a desktop's controls. A finger has no other. */
    if( by_server || !(core->phone.fingers || (controls & REVCONFIG_CAMERA_CONTROL_MMB)) )
        core->turning = false;
    else
    {
        /* The press has to be on the world; the drag may leave it. */
        if( in->curr.mouse_button_down[TORIRSM_MIDDLE] && over_world )
            core->turning = true;
        else if( core->turning )
            GameCore_DragCamera(
                core,
                (in->curr.mouse_x - in->prev.mouse_x) * YAW_A_PIXEL,
                (in->curr.mouse_y - in->prev.mouse_y) * PITCH_A_PIXEL);
        if( !LibToriRS_Input_IsMouseHeld(in, TORIRSM_MIDDLE) ||
            in->curr.mouse_button_up[TORIRSM_MIDDLE] )
            core->turning = false;
    }
    if( in->curr.mouse_wheel_y != 0 && over_world && wheel_free && !by_server )
        GameCore_WheelCamera(core, in->curr.mouse_wheel_y);
}

/* ---- */

/* Nobody at it for as long as the revision says: the server is told, and ends the session. */
static void
watch_idle(struct GameCore* core)
{
    struct Device* const d = &core->device;
    struct RS_CS2Host* const host = core->cs2;

    bool const by_script = host->client.last_input_ms > (int64_t)d->idle.last_input_ms;

    if( FrameClockIdle_Note(
            &d->idle, by_script, d->now_ms, (uint64_t)host->client.idle_timeout_ms) &&
        Session_IsInGame(core->session) )
    {
        /* He leaves by it: a server that just closes the link is not dialled again (v3; rev-239
         * client.java:9616 opens the same 250 cycles as the button does). */
        Session_Logout(core->session);
        SESSION_SEND(
            core->session, net_out_idle_timer(net->rev, net->random_out, buf, sizeof(buf)));
    }
    host->client.last_input_ms = (int64_t)d->idle.last_input_ms;
}

void
GameCore_StepInput(struct GameCore* core)
{
    if( !core->interface )
        return;
    GameCore_StepPhone(core);
    if( !UICross_IsActive(&core->click_mark) )
        return;
    UICross_Tick(&core->click_mark, STEP_MS);
    UITree_HostInputsChanged(&core->tree_asks, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_POINTER));
}

/* The scripts that he ran just now have made others due, and one may have taken hold of its
 * component: a press beside the thumb of a scrollbar brings it under the pointer in this
 * picture. */
static void
settle(
    struct GameCore* core,
    uint64_t runs)
{
    if( core->scripts.runs == runs || core->step_part != STEP_ENDED )
        return;
    GameCore_SettleScripts(core);
    begin_picked_up_drag(core);
    GameCore_SettleScripts(core);
}

static void
play(struct GameCore* core)
{
    uint64_t const runs = core->scripts.runs;
    struct LibToriRS_Input* const in = core->device.input;
    struct RS_CS2Host* const host = core->cs2;
    int const x = in->curr.mouse_x;
    int const y = in->curr.mouse_y;
    struct UIInteractOut out;
    bool points;

    assert(core->interface);
    GameCore_CloseStaleMenu(core);
    RS_CS2_SyncKeyState(host, in);
    GameCore_TellScriptsPointer(core);
    begin_picked_up_drag(core);
    core->pointer.touch_scroll = core->phone.fingers; /* a finger moves the list itself */
    core->pointer.client_cycle = core->steps; /* onMouseRepeat goes with the timers of that step */
    UITree_InteractFrame(
        &core->pointer,
        Interface_Tree(core->interface),
        &core->tree_asks,
        in,
        core->device.now_ms,
        &out);
    UIInteraction_Publish(&core->pointer, &out);
    if( out.need_redraw || out.minimenu_closed )
        UITree_HostInputsChanged(
            &core->tree_asks, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_POINTER));
    points = Device_HasPointer(&core->device) && !core->pointer.minimenu.visible;
    GameCore_BuildHoverText(core, x, y, points);
    if( out.chat_button_filter >= 0 )
        GameCore_PressChatButton(core, out.chat_button_filter);
    route_clicks(core, &out);
    run_intents(core, &out);
    if( !GameCore_HandleChatBoxInput(core, &out) )
        route_keys(core, &out);
    settle(core, runs);
    turn_camera(
        core,
        points && !core->pointer.minimenu.visible && GameCore_IsPointerOverWorld(core, x, y),
        !out.wheel_consumed);
    hold(core, out.minimenu_consumed_pointer != 0);
    GameCore_DragWorldMap(core, out.minimenu_consumed_pointer != 0);
    watch_idle(core);
}

void
GameCore_Input(struct GameCore* core)
{
    assert(core);
    core->device.ignored = false;
    if( Title_IsShown(&core->title) )
        GameCore_HandleTitleInput(core);
    else if( !Title_IsOpen(&core->title) && core->cs2 && Interface_TopGroup(core->interface) >= 0 )
        play(core);
    else
        core->device.ignored = true;
}

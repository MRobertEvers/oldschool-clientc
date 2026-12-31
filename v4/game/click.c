/*
 * What the player did in this frame (pointer_changes.h). Pointer finds which components that
 * concerns, and answers with intents; here they become scripts to run and packets to send, in the
 * order in which it was done: the menu, the map, a text field, the default row of what was clicked,
 * the world; then the components' other hooks, the keys, and the item that is held.
 *
 * A script may take away what the next one was for: so each is looked at again before it runs.
 */
#include "duelisteners/due_listeners.h"
#include "game/chat_changes.h"
#include "game/component_buttons_2004.h"
#include "game/core.h"
#include "game/interface_changes.h"
#include "game/plugin_changes.h"
#include "game/rs_cs2_dispatch.h"
#include "game/rs_cs2_host.h"
#include "game/settings_changes.h"
#include "interface/client_nodes.h"
#include "interface/drawn_values.h"
#include "interface/gameframe.h"
#include "interface/interface.h"
#include "interface/item_cells.h"
#include "interface/nodes.h"
#include "interface/pointer_input.h"
#include "net/net_out.h"
#include "render/world_camera_orbit.h"
#include "revision/revision.h"
#include "scripts/scripts.h"
#include "session/session.h"
#include "ui/uitree_obj_cell.h"

#include <assert.h>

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

    if( node < 0 || !DueListeners_FindHook(core->due_listeners, node, kind, &call) )
        return false;
    GameCore_RunScriptWithEvent(core, &call, event);
    return true;
}

static bool
is_node_shown(
    struct GameCore const* core,
    int32_t node,
    uint64_t incarnation)
{
    return Interface_IsSameNode(core->interface, node, incarnation) &&
           Interface_IsNodeShown(core->interface, node);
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
            net->opcode_cipher,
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
    struct ResolvedIntent const deed = Pointer_ResolveIntent(core->interface, intent);
    struct ScriptsEvent const event = { .op = deed.op,
                                        .mouse_x = deed.x,
                                        .mouse_y = deed.y,
                                        .key_code = -1,
                                        .drop_component = deed.to.component,
                                        .drop_child = deed.to.sub };

    if( intent->has_hook )
        (void)run_hook(core, intent->hook_node, intent->hook_kind, &event);
    if( deed.drops )
        send_drag(core, &deed.from, &deed.to);
    /* The key of an operation is that operation. */
    if( intent->is_op_key && deed.from.component >= 0 &&
        (Interface_GetEvents(core->interface, intent->component_id) & (1u << deed.op)) )
        GameCore_SendComponentOperation(
            core,
            &(struct DueOperation){ .target = deed.from.component,
                                    .sub = deed.from.sub,
                                    .obj = deed.from.obj,
                                    .op = deed.op });
}

static void
run_intents(
    struct GameCore* core,
    struct UIInteractOut const* out)
{
    for( int i = 0; i < out->intent_count; i++ )
        if( Pointer_IsIntentValid(core->interface, &out->intents[i]) )
            run_intent(core, &out->intents[i]);
}

/* With the first frame behind the script that wants it. */
static void
begin_picked_up_drag(struct GameCore* core)
{
    struct UIInteractOut out;

    if( Pointer_BeginScriptDrag(
            &core->pointer, core->interface, &core->tree_host, core->device.input, &out) )
        run_intents(core, &out);
}

/* ---- the item that is held ---- */

static void
drop_held_item(
    struct GameCore* core,
    int x,
    int y)
{
    struct UIInvDrag const held = core->pointer.held;
    struct ItemDrop at;
    struct ScriptsEvent event;

    if( !Pointer_FindItemDrop(&core->pointer, core->interface, &core->tree_host, x, y, &at) )
        return;
    if( held.source_id >= 0 )
    {
        GameCore_MoveItem2004(core, &at.from, &at.to);
        return;
    }
    event = (struct ScriptsEvent){ .op = 1,
                                   .key_code = -1,
                                   .mouse_x = at.x,
                                   .mouse_y = at.y,
                                   .drop_component = at.target.component,
                                   .drop_child = at.target.sub };
    if( !run_hook(core, held.node_index, UITREE_HOOK_ON_DRAG_COMPLETE, &event) )
        (void)run_hook(
            core, at.place, UITREE_HOOK_ON_DRAG_COMPLETE, &event); /* some have it there */
    send_drag(core, &at.from, &at.to);
}

static void
update_held_item(
    struct GameCore* core,
    bool taken)
{
    struct LibToriRS_Input* const in = core->device.input;
    struct Pointer* const pointer = &core->pointer;
    enum HeldItem const is =
        Pointer_UpdateHeldItem(pointer, core->interface, &core->tree_host, in, taken);

    if( is == HELD_ITEM_NONE )
        return;
    Interface_NotifyPointerChanged(&core->tree_host);
    Interface_NotifyInventoriesChanged(&core->tree_host);
    if( is == HELD_ITEM_DRAGGING )
        return;
    if( is == HELD_ITEM_DROPPED )
        drop_held_item(core, in->curr.mouse_x, in->curr.mouse_y);
    else if( is == HELD_ITEM_CLICKED )
        (void)GameCore_RunDefaultOption(core, pointer->held.grab_x, pointer->held.grab_y, false);
    Pointer_ReleaseHeldItem(pointer, core->interface);
}

/* ---- the clicks ---- */

static bool
focus_text_field(
    struct GameCore* core,
    struct UIInteractOut const* out)
{
    struct ScriptsEvent const event = { .op = 1, .key_code = -1 };
    int lost;
    bool const is_field = Pointer_FocusClickedField(core->interface, &core->tree_host, out, &lost);

    if( lost >= 0 )
        (void)run_hook(
            core,
            Interface_FindNode(core->interface, lost),
            UITREE_HOOK_ON_INPUT_FOCUS_CHANGED,
            &event);
    return is_field;
}

static void
route_clicks(
    struct GameCore* core,
    struct UIInteractOut* out)
{
    struct LibToriRS_Input const* const in = core->device.input;
    bool const menu_free = !out->minimenu_closed && out->minimenu_select < 0;
    bool const holds = UIInvDrag_Armed(&core->pointer.held);
    bool const on_component = out->clicked_com_id >= 0 || out->clicked_node >= 0;
    struct UITreeObjCell cell;
    bool on_item;

    if( out->minimenu_select >= 0 )
        GameCore_RunShownMenuOption(core, out->minimenu_select, in->curr.mouse_x, in->curr.mouse_y);
    if( out->right_click )
        GameCore_OpenMenu(core, out->right_click_x, out->right_click_y);
    if( out->minimap_click && menu_free )
    {
        GameCore_ClickMiniMap(core, out->minimap_click_x, out->minimap_click_y);
        GameCore_ClearSelectedTarget(core);
    }
    on_item = out->clicked_com_id >= 0 &&
              Interface_FindItemAt(
                  core->interface, &core->tree_host, out->clicked_x, out->clicked_y, &cell);
    if( menu_free && !focus_text_field(core, out) && !holds && !on_item && on_component &&
        GameCore_RunDefaultOption(core, out->clicked_x, out->clicked_y, false) )
        /* The row ran the component's hook: its intent must not run it once more. */
        Pointer_RemoveClickIntents(out, out->clicked_com_id);
    if( out->left_click_miss && menu_free && !holds )
    {
        int const x = out->left_click_miss_x;
        int const y = out->left_click_miss_y;

        if( GameCore_IsPointerOverWorld(core, x, y) )
            (void)GameCore_RunDefaultOption(core, x, y, true);
        else if( Interface_HasGameframe(core->interface) )
            (void)GameCore_RunDefaultOption(core, x, y, false); /* a line of its chat box */
        else
            GameCore_ClearSelectedTarget(core);
    }
    if( holds || on_item )
        Pointer_RemoveClickIntents(out, -1);
}

/* ---- the keys ---- */

static void
run_key_hooks(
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

        if( (target->hooks & bit) &&
            is_node_shown(core, target->node_index, target->node_incarnation) )
            (void)run_hook(core, target->node_index, kind, &event);
    }
}

/* A key into the field that has the caret. False: none has, or nobody sees it. */
static bool
send_key_to_field(
    struct GameCore* core,
    struct LibToriRS_KeyEvent const* key)
{
    struct ScriptsEvent const event = { .op = 1, .key_code = -1 };
    struct RS_CS2Host* const host = core->cs2;
    int const field = Interface_GetFocusedTextField(core->interface);
    bool const enter = key->key_typed == TORIRS_OSRSKEY_ENTER;
    struct TaskRunner no_queue = { 0 };
    bool taken;
    bool listens;

    if( field < 0 )
        return false;
    /* v3 writes down which listeners are due, and tells its queue. Here they run at once. */
    host->main_queue = &no_queue;
    taken = RS_CS2_InputKey(host, &core->tree_host, key->key_typed, key->key_pressed) != 0;
    host->main_queue = NULL;
    if( !taken )
        return false;
    listens = host->raised.count > 0;
    while( host->raised.count > 0 )
        RS_CS2Records_Drop(&host->raised);
    if( !listens )
        return true;
    if( Interface_GetFocusedTextField(core->interface) == field )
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
    bool const taken = GameCore_SendKeysToPlugins(core);

    for( int i = 0; !taken && i < out->key_event_count; i++ )
        if( !send_key_to_field(core, &out->key_events[i]) )
            run_key_hooks(
                core,
                out,
                UI_KEY_HOOK_TYPED,
                UITREE_HOOK_ON_KEY,
                out->key_events[i].key_typed,
                out->key_events[i].key_pressed);
    for( int i = 0; i < out->key_down_count; i++ )
        run_key_hooks(
            core, out, UI_KEY_HOOK_DOWN, UITREE_HOOK_ON_KEY_DOWN, out->key_down_codes[i], 0);
    for( int i = 0; i < out->key_up_count; i++ )
        run_key_hooks(core, out, UI_KEY_HOOK_UP, UITREE_HOOK_ON_KEY_UP, out->key_up_codes[i], 0);
}

/* ---- the camera ---- */

/* CAM_MODE 1, the orb of oculus: the keys move what the camera looks at, and Escape gives it back.
 * (The real client: Statics.method1034, method6646.) */
static void
update_free_camera(struct GameCore* core)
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
    SESSION_SEND(
        core->session, net_out_exit_freecam(net->rev, net->opcode_cipher, buf, sizeof(buf)));
    CamScript_ExitFreeCamera(server);
}

static void
turn_camera(
    struct GameCore* core,
    bool over_world,
    bool wheel_free)
{
    struct Camera* const camera = &core->camera;
    bool const by_server = CamScript_IsScripted(&camera->server);
    int const controls = core->rules.camera.controls;
    bool const is_typing = GameCore_IsTextFieldFocused(core);
    bool const arrows = !is_typing && (controls & REVCONFIG_CAMERA_CONTROL_ARROW_KEYS);
    /* The revision's list is of a desktop's controls. A finger has no other. */
    bool const by_hand = core->phone.has_touch || (controls & REVCONFIG_CAMERA_CONTROL_MMB);
    struct CameraDrag hand;

    camera->keys = (struct WorldCameraKeys){
        .left = arrows && Device_IsKeyHeld(&core->device, TORIRSK_LEFT),
        .right = arrows && Device_IsKeyHeld(&core->device, TORIRSK_RIGHT),
        .up = arrows && Device_IsKeyHeld(&core->device, TORIRSK_UP),
        .down = arrows && Device_IsKeyHeld(&core->device, TORIRSK_DOWN),
    };
    if( !is_typing )
        update_free_camera(core);
    hand = Pointer_ReadCameraDrag(
        &core->pointer,
        core->device.input,
        over_world,
        by_hand && !by_server,
        wheel_free && !by_server);
    if( hand.turns )
        GameCore_DragCamera(core, hand.yaw, hand.pitch);
    if( hand.wheel != 0 )
        GameCore_ZoomCamera(core, hand.wheel);
}

/* ---- */

/* Nobody at it for as long as the revision says: the server is told, and ends the session. */
static void
check_idle_timeout(struct GameCore* core)
{
    struct Device* const d = &core->device;
    struct RS_CS2Host* const host = core->cs2;

    bool const by_script = host->client.last_input_ms > (int64_t)d->idle_clock.last_input_ms;

    if( FrameClockIdle_Note(
            &d->idle_clock, by_script, d->now_ms, (uint64_t)host->client.idle_timeout_ms) &&
        Session_IsInGame(core->session) )
    {
        /* That is a logout: a server that just closes the link is not dialled again (v3; rev-239
         * client.java:9616 opens the same 250 cycles as the button does). */
        Session_Logout(core->session);
        SESSION_SEND(
            core->session, net_out_idle_timer(net->rev, net->opcode_cipher, buf, sizeof(buf)));
    }
    host->client.last_input_ms = (int64_t)d->idle_clock.last_input_ms;
}

void
GameCore_StepInput(struct GameCore* core)
{
    if( !core->interface )
        return;
    GameCore_StepPhone(core);
    if( Pointer_AdvanceClickMark(&core->pointer) )
        Interface_NotifyPointerChanged(&core->tree_host);
}

/* The scripts that ran just now have made others due, and one may have taken hold of its
 * component: a press beside the thumb of a scrollbar brings it under the pointer in this
 * picture. */
static void
run_scripts_due_now(
    struct GameCore* core,
    uint64_t runs)
{
    if( core->scripts.run_count == runs || core->step_phase != STEP_ENDED )
        return;
    GameCore_RunDueScripts(core);
    begin_picked_up_drag(core);
    GameCore_RunDueScripts(core);
}

static void
handle_game_input(struct GameCore* core)
{
    uint64_t const runs = core->scripts.run_count;
    struct LibToriRS_Input* const in = core->device.input;
    struct RS_CS2Host* const host = core->cs2;
    int const x = in->curr.mouse_x;
    int const y = in->curr.mouse_y;
    struct UIInteractOut out;
    bool points;

    assert(core->interface);
    GameCore_CloseStaleMenu(core);
    GameCore_TranslateKeysBesideChat(core);
    RS_CS2_SyncKeyState(host, in);
    GameCore_NotifyScriptsPointer(core);
    begin_picked_up_drag(core);
    Pointer_UpdateInterface(
        &core->pointer,
        core->interface,
        &core->tree_host,
        in,
        core->device.now_ms,
        core->step_count,
        core->phone.has_touch,
        &out);
    if( out.need_redraw || out.minimenu_closed )
        Interface_NotifyPointerChanged(&core->tree_host);
    points = Device_HasPointer(&core->device) && !core->pointer.interaction.minimenu.visible;
    GameCore_BuildHoverText(core, x, y, points);
    if( out.chat_button_filter >= 0 )
        GameCore_PressChatButton(core, out.chat_button_filter);
    route_clicks(core, &out);
    run_intents(core, &out);
    if( !GameCore_HandleChatBoxInput(core, &out) )
        route_keys(core, &out);
    run_scripts_due_now(core, runs);
    turn_camera(
        core,
        points && !core->pointer.interaction.minimenu.visible &&
            GameCore_IsPointerOverWorld(core, x, y),
        !out.wheel_consumed);
    update_held_item(core, out.minimenu_consumed_pointer != 0);
    GameCore_HandleWorldMapMouse(core, out.minimenu_consumed_pointer != 0);
    check_idle_timeout(core);
}

void
GameCore_HandleInput(struct GameCore* core)
{
    assert(core);
    core->device.ignore_held_buttons = false;
    if( Title_IsShown(&core->title) )
        GameCore_HandleTitleInput(core);
    else if( !Title_IsOpen(&core->title) && core->cs2 && Interface_TopGroup(core->interface) >= 0 )
        handle_game_input(core);
    else
        core->device.ignore_held_buttons = true;
}

/* The menu is over all else, and so the last. */
void
GameCore_AddPointerNodes(struct GameCore* core)
{
    int const font = Revision_FindFont(core->revision, "b12");

    Pointer_Reset(&core->pointer, GameCore_LockComponentFont(core, font));
    (void)GameCore_LoadFont(core, font); /* that the menu is measured with */
    /* What marks a tap is a picture of the newer caches, which their scripts name. */
    Interface_AddClickMarkNode(
        core->interface, core->phone.has_touch && !GameCore_Is2004Interface(core));
    Interface_AddSettingsPickersNode(core->interface);
    Interface_AddMenuNode(core->interface, core->pointer.interaction.minimenu.font_id);
}

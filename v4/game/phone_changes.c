/* GameCore's side of the module phone/: whom each thing concerns (phone_changes.h). */
#include "game/phone_changes.h"

#include "cmd/cmdbus.h"
#include "cs2vm2/cs2vm2_runtime.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/gameframe_changes.h"
#include "game/interface_changes.h"
#include "game/plugin_changes.h"
#include "game/rs_cs2_host.h"
#include "interface/hooks.h"
#include "interface/interface.h"
#include "pointer/menu.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "session/session.h"
#include "toridraw_font.h"
#include "ui/uitree_layout.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* The platform told it once, perhaps before there were scripts. */
static void
push_device_facts_to_scripts(struct GameCore* core)
{
    struct Phone const* const phone = &core->phone;
    struct ToriRS_CmdSafeArea const* const area = &phone->safe_area;
    struct RS_CS2Host* const host = core->cs2;

    if( !host )
        return;
    host->safe_area_px[0] = area->left;
    host->safe_area_px[1] = area->top;
    host->safe_area_px[2] = area->right;
    host->safe_area_px[3] = area->bottom;
    host->safe_area_window_w = area->width;
    host->safe_area_window_h = area->height;
    if( phone->has_status )
        RS_CS2Host_SetDeviceStatus(
            host,
            phone->status.battery_percent,
            phone->status.battery_charging,
            phone->status.network_kind);
}

void
GameCore_NotifyScriptsRendererChoice(struct GameCore* core)
{
    struct RendererFeatures const* const r = &core->features.renderer;

    if( core->cs2 && r->available )
        RS_CS2Host_SetRendererStatus(
            core->cs2, r->kind, r->available, r->rejected_choice, r->default_kind, r->is_forced);
}

/* ---- who it is ---- */

void
GameCore_ChooseClientType(struct GameCore* core)
{
    struct GameConfig const* const c = &core->config;
    struct BootManifest const* const manifest = &core->revision->manifest;
    struct RevConfigFeaturesItem const* const features = &core->revision->profile.features;
    struct ClientTypeSources const facts = {
        .is_phone = core->features.is_phone,
        .has_touch = core->features.has_touch,
        .revision_type = features->clienttype,
        .revision_mobile = features->on_mobile,
        .manifest_type = manifest->clienttype,
        .manifest_mobile = manifest->on_mobile,
        .recorded_type = c->recorded_client_type,
        .recorded_mobile = c->recorded_on_mobile,
    };
    struct SessionClient client;

    Phone_ChooseClientType(&core->phone, &facts);
    client = (struct SessionClient){
        .type = core->phone.client_type,
        .platform = Phone_FindLoginPlatform(&core->phone),
        .low_memory = core->revision->lowmem.login_flag,
    };
    Session_SetClient(core->session, &client);
}

void
GameCore_InitScriptsClientType(struct GameCore* core)
{
    struct BootManifest const* const manifest = &core->revision->manifest;
    struct RS_CS2Host* const host = core->cs2;
    bool const mobile = core->phone.mobile;
    int const mode =
        manifest->window_mode ? manifest->window_mode : core->config.recorded_window_mode;

    host->vms->client_type = core->phone.client_type;
    host->vms->on_mobile = mobile;
    push_device_facts_to_scripts(core);
    GameCore_NotifyScriptsRendererChoice(core);
    /* Its scripts have no layout for a fixed window. */
    if( mobile )
        host->window_mode = host->default_window_mode = CS2VM_WINDOW_MODE_RESIZABLE;
    if( mode )
        host->window_mode = host->default_window_mode = mode;
    /* Whatever was said: the frame of 2004 has the one size, and nothing lays it out anew. */
    if( GameCore_Is2004Interface(core) )
        host->window_mode = host->default_window_mode = CS2VM_WINDOW_MODE_FIXED;
    /* The battery's sake: the player may choose another in the settings. */
    if( mobile &&
        RS_CS2Host_GetOption(host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_FPS_CAP) <= 0 )
    {
        RS_CS2Host_SetOption(
            host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_FPS_CAP, RS_CS2_MOBILE_DEFAULT_FPS_CAP);
        RS_CS2Host_SetOption(
            host,
            RS_CS2_OPTION_DEVICE,
            RS_CS2_DEVICEOPTION_FPS_CAP_BACKGROUND,
            RS_CS2_MOBILE_DEFAULT_FPS_CAP);
    }
}

int
GameCore_GetMaxFps(struct GameCore const* core)
{
    struct RevConfigFrameItem const* const frame = &core->revision->profile.frame;
    int chosen = 0;

    if( core->config.max_fps > 0 )
        return core->config.max_fps;
    if( !core->cs2 )
        return 0;
    if( frame->cap_source == REVCONFIG_FRAME_CAP_CS2 )
        chosen = RS_CS2Host_FrameRateCapFps(core->cs2);
    return chosen > 0 ? chosen : frame->cap_fps;
}

/* ---- fingers ---- */

bool
GameCore_IsPointOnInterface(
    struct GameCore* core,
    int x,
    int y)
{
    struct UIMinimenu const* const menu =
        core->interface ? &core->pointer.interaction.minimenu : NULL;

    assert(core);
    if( !menu )
        return true;
    /* An open one is dragged to see its other rows. */
    return (menu->visible && x >= menu->x && y >= menu->y && x < menu->x + menu->width &&
            y < menu->y + menu->height) ||
           !GameCore_IsPointerOverWorld(core, x, y);
}

/* ---- what the platform tells ---- */

static void
request_relayout(struct GameCore* core)
{
    if( !core->interface )
        return;
    Interface_InvalidateLayout(core->interface);
    if( Title_IsOpen(&core->title) )
        Title_InvalidateLayout(&core->title);
    core->picture_dirty = true;
}

static void
update_safe_area(struct GameCore* core)
{
    struct InterfaceResized listeners;

    if( !core->cs2 )
        return; /* they read it when they come */
    push_device_facts_to_scripts(core);
    /* No size changes; but whoever listens for one had asked where it ends. */
    Interface_ListResizeListeners(core->interface, &listeners);
    GameCore_QueueResizeHooks(core, listeners.components, listeners.count);
    request_relayout(core);
}

bool
GameCore_HandlePhoneCommand(
    struct GameCore* core,
    int type,
    void const* payload,
    int length)
{
    struct Phone* const phone = &core->phone;
    struct ToriRS_CmdKeyboardInset covered;

    assert(core);
    if( type == TORIRS_CMD_KEYBOARD_INSET )
    {
        assert(length >= (int)sizeof(covered));
        memcpy(&covered, payload, sizeof(covered));
        if( !Phone_SetKeyboardHeight(phone, covered.bottom) )
            return true;
        UITree_LayoutSetSafeBottomInset(covered.bottom);
        request_relayout(core);
    }
    else if( type == TORIRS_CMD_SAFE_AREA )
    {
        assert(length >= (int)sizeof(phone->safe_area));
        memcpy(&phone->safe_area, payload, sizeof(phone->safe_area));
        update_safe_area(core);
    }
    else if( type == TORIRS_CMD_DEVICE_STATUS )
    {
        assert(length >= (int)sizeof(phone->status));
        memcpy(&phone->status, payload, sizeof(phone->status));
        phone->has_status = true;
        push_device_facts_to_scripts(core);
    }
    else
        return false;
    return true;
}

/* ---- the on-screen keyboard ---- */

bool
GameCore_TakeKeyboardRequest(
    struct GameCore* core,
    bool* shown)
{
    assert(core);
    return core->features.has_screen_keyboard &&
           Phone_TakeKeyboardRequest(
               &core->phone,
               Title_HasFocusedField(&core->title) || GameCore_IsTypingToPlugins(core),
               shown);
}

/* Where what is typed into is, without the lift that it has now. */
static bool
find_focused_field_rows(
    struct GameCore const* core,
    int* top,
    int* bottom)
{
    if( Title_IsOpen(&core->title) )
        return Title_FindFocusedFieldRows(&core->title, top, bottom);
    return core->interface && Interface_FindFocusedTextRows(core->interface, top, bottom);
}

void
GameCore_ScrollAboveKeyboard(struct GameCore* core)
{
    int lift = 0;
    int top;
    int bottom;

    /* The page of the plugins ends above the keyboard by itself. */
    if( Phone_IsKeyboardUp(&core->phone) && !GameCore_IsTypingToPlugins(core) &&
        find_focused_field_rows(core, &top, &bottom) )
        lift = Phone_ComputeKeyboardLift(top, bottom, UITree_LayoutSafeBottomEdge());
    if( UITree_LayoutSetPanY(lift) )
        request_relayout(core);
}

/* ---- the mark of a tap ---- */

void
GameCore_StepPhone(struct GameCore* core)
{
    bool const has_tap = Phone_AdvanceTapMark(&core->phone);
    bool const has_row = core->interface && Pointer_AdvanceSelectedRowFade(&core->pointer);

    if( !has_tap && !has_row )
        return;
    UITree_HostInputsChanged(&core->tree_host, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_POINTER));
    core->picture_dirty = true;
}

/* Which sprite it is the cache's own script says, by the toplevel. NULL: it is not here, or there
 * is none. */
static union SceneData const*
find_tap_sprite(
    struct GameCore* core,
    SceneId* id)
{
    *id = GameCore_LoadSprite(core, core->cs2->client.feedback_sprite);
    return *id ? Scene_GetAsset(core->scene, *id) : NULL;
}

int
GameCore_AnswerTreeTapRequest(
    struct GameCore* core,
    struct UITreeHostRequest* request)
{
    struct RS_CS2ClientState const* const client = &core->cs2->client;
    SceneId id;
    union SceneData const* const data = find_tap_sprite(core, &id);
    struct PhoneTapSprite tap;

    if( !client->show_mouse_cross || !data ||
        !Phone_FindTapSpriteFrame(&core->phone, data->sprite.count, client->feedback_fade, &tap) )
        return 0;
    *request->u.get_inkwell.out_x = tap.x;
    *request->u.get_inkwell.out_y = tap.y;
    *request->u.get_inkwell.out_atlas_index = tap.frame;
    *request->u.get_inkwell.out_scene_id = id;
    *request->u.get_inkwell.out_size = data->sprite.frames[0]->width;
    *request->u.get_inkwell.out_trans = tap.trans;
    return 1;
}

/* In the menu's colours. */
void
GameCore_DrawTapText(struct GameCore* core)
{
    static int const edges[3] = { 0x5d5447, 0x000000, 0x5d5447 };
    struct RS_CS2ClientState const* const client = &core->cs2->client;
    SceneId const id = GameCore_LoadFont(core, Revision_FindFont(core->revision, "b12"));
    union SceneData const* const font = Scene_GetAsset(core->scene, id);
    SceneId sprite_id;
    union SceneData const* const data = find_tap_sprite(core, &sprite_id);
    struct UITreeEntityOverlay words = { .kind = UITREE_ENTITY_OVERLAY_TEXT,
                                         .font_id = id,
                                         .color = 0xffffffffu };
    char const* const text = Phone_FindTapText(&core->phone);
    struct PhoneTapTextBox at;

    if( !text || !font || !client->show_mouse_cross || !client->feedback_popup_text )
        return;
    at = Phone_LayOutTapText(
        &core->phone,
        ToriDraw2D_MeasureString(font->font, text),
        data ? data->sprite.frames[0]->width : 0,
        core->config.canvas_width,
        client->feedback_fade);
    for( int i = 0; i < 3; i++ )
        Overlays_AddOnTop(
            &core->overlays,
            &(struct UITreeEntityOverlay){ .kind = UITREE_ENTITY_OVERLAY_RECT,
                                           .x = at.x + i,
                                           .y = at.y + i,
                                           .w = at.width - 2 * i,
                                           .h = at.height - 2 * i,
                                           .color = 0xff000000u | (uint32_t)edges[i],
                                           .trans = at.trans });
    words.x = at.text_x;
    words.y = at.text_y;
    words.trans = at.trans;
    snprintf(words.text, sizeof(words.text), "%s", text);
    Overlays_AddOnTop(&core->overlays, &words);
}

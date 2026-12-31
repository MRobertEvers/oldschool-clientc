/* All that is another on a phone, but for the menu's and the swipe's single lines in menu.c and
 * click.c (phone_part.h). The numbers are v3's, which has them of the real mobile client. */
#include "cmd/cmdbus.h"
#include "cs2vm2/cs2vm2_runtime.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/interface_part.h"
#include "game/minimap_part.h"
#include "game/rs_cs2_host.h"
#include "interface/interface.h"
#include "net/net.h"
#include "platform/device_caps.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "session/session.h"
#include "title/title.h"
#include "toridraw_font.h"
#include "ui/torirs_chrome_inkwell.h"
#include "ui/uitree_layout.h"
#include "ui/uitree_scroll.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum
{
    CLIENT_TYPE_PHONE = 7,
    CLIENT_TYPE_IPHONE = 8,
    CLIENT_TYPE_DESKTOP = 10,
    PLATFORM_ANDROID = 2, /* in the login block */
    PLATFORM_APPLE = 3,
    CYCLE_MS = 20,

    /* The mobile toplevel (601) puts a window beside its side panel. In fewer columns than PANEL it
     * has no room for that; a tablet gets as many as Jagex's app has on a phone. */
    COLUMNS_PANEL = 859,
    COLUMNS_FULL = 1092,
    TABLET_POINTS = 600, /* so high on its side, a device is no phone */

    FIELD_MARGIN = 8, /* between what is typed into and the keyboard */

    TAP_TEXT_CYCLES = 40,
    TAP_TEXT_FADES_AT = 20,
    TAP_TEXT_HEIGHT = 18,
    TAP_TEXT_BASELINE = 13
};

/* The platform told it once, perhaps before there were scripts. */
static void
tell_scripts(struct GameCore* core)
{
    struct PhonePart const* const phone = &core->phone;
    struct ToriRS_CmdSafeArea const* const area = &core->features.safe_area;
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
GameCore_TellScriptsRendererChoice(struct GameCore* core)
{
    struct RendererFeatures const* const r = &core->features.renderer;

    if( core->cs2 && r->available )
        RS_CS2Host_SetRendererStatus(
            core->cs2, r->kind, r->available, r->refused, r->usual, r->named);
}

/* ---- who it is ---- */

void
GameCore_ChooseClientType(struct GameCore* core)
{
    struct GameConfig const* const c = &core->config;
    struct BootManifest const* const manifest = &core->revision->manifest;
    struct RevConfigFeaturesItem const* const features = &core->revision->profile.features;
    struct ToriRS_Network* const net = Session_Network(core->session);
    bool mobile = core->features.is_phone;
    int type = mobile ? CLIENT_TYPE_PHONE : CLIENT_TYPE_DESKTOP;

    if( features->clienttype >= 0 )
        type = features->clienttype;
    if( features->on_mobile >= 0 )
        mobile = features->on_mobile;
    if( manifest->clienttype > 0 )
        type = manifest->clienttype;
    if( manifest->on_mobile )
        mobile = manifest->on_mobile > 0;
    if( c->recorded_client_type )
        type = c->recorded_client_type;
    if( c->recorded_on_mobile )
        mobile = c->recorded_on_mobile > 0;

    core->phone.client_type = type;
    /* The server opens the toplevel by it. */
    net->client_type = type;
    net->platform_type = !mobile                      ? 0
                         : type == CLIENT_TYPE_IPHONE ? PLATFORM_APPLE
                                                      : PLATFORM_ANDROID;
    net->lowmem = core->revision->lowmem.login_flag;
    core->phone.mobile = mobile;
    core->phone.fingers = DeviceCaps_TouchUiRule(type, mobile, core->features.fingers, NULL) != 0;
    TextInputGate_Reset(&core->phone.keyboard);
}

void
GameCore_TellScriptsClientType(struct GameCore* core)
{
    struct BootManifest const* const manifest = &core->revision->manifest;
    struct RS_CS2Host* const host = core->cs2;
    bool const mobile = core->phone.mobile;
    int const mode =
        manifest->window_mode ? manifest->window_mode : core->config.recorded_window_mode;

    host->vms->client_type = core->phone.client_type;
    host->vms->on_mobile = mobile;
    tell_scripts(core);
    GameCore_TellScriptsRendererChoice(core);
    /* Its scripts have no layout for a fixed window. */
    if( mobile )
        host->window_mode = host->default_window_mode = CS2VM_WINDOW_MODE_RESIZABLE;
    if( mode )
        host->window_mode = host->default_window_mode = mode;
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
GameCore_MaxFps(struct GameCore const* core)
{
    struct RevConfigFrameItem const* const frame = &core->revision->profile.frame;
    int chosen = 0;

    if( core->config.most_fps > 0 )
        return core->config.most_fps;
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
    struct UIMinimenu const* const menu = core->interface ? &core->pointer.minimenu : NULL;

    assert(core);
    if( !menu )
        return true;
    /* An open one is dragged to see its other rows. */
    return (menu->visible && x >= menu->x && y >= menu->y && x < menu->x + menu->width &&
            y < menu->y + menu->height) ||
           !GameCore_IsPointerOverWorld(core, x, y);
}

/* ---- the canvas ---- */

/* As many rows as the toplevel is made for, over the whole height of the glass, however fine that
 * is; and as many columns as that leaves, but never too few for its panel. (v3 adds a strip at the
 * right edge, if there is one when a script sets the scale: which at a login is a column of the
 * welcome screen, and all is smaller by it from then on.) */
void
GameCore_ChoosePhoneCanvasSize(
    struct GameCore const* core,
    int* width,
    int* height)
{
    int const rows = core->revision->profile.frame.canvas_h;
    int const w = core->window_width;
    int const h = core->window_height;
    int columns = COLUMNS_FULL;
    int percent;

    assert(core->features.density_percent > 0);
    if( h * 100 / core->features.density_percent < TABLET_POINTS )
        columns = w * rows / h;
    if( columns > COLUMNS_FULL )
        columns = COLUMNS_FULL;
    if( columns < COLUMNS_PANEL )
        columns = COLUMNS_PANEL;
    percent = w * 100 / columns;
    if( h * 100 / rows < percent )
        percent = h * 100 / rows;
    if( percent < 1 )
        percent = 1;
    *width = w * 100 / percent > columns ? w * 100 / percent : columns;
    *height = h * 100 / percent > rows ? h * 100 / percent : rows;
}

/* ---- what the platform tells ---- */

static void
lay_out_anew(struct GameCore* core)
{
    if( !core->interface )
        return;
    UITree_LayoutInvalidate(Interface_Tree(core->interface));
    core->seen_changed = true;
}

void
GameCore_UpdateSafeArea(struct GameCore* core)
{
    struct UITreeResizeHookSnapshot listeners[INTERFACE_LISTEN_MOST];
    int count;

    if( !core->cs2 )
        return; /* they read it when they come */
    tell_scripts(core);
    /* No size changes; but whoever listens for one had asked where it ends. */
    count = UITree_SnapshotResizeHooks(
        Interface_Tree(core->interface), listeners, INTERFACE_LISTEN_MOST);
    for( int i = 0; i < count; i++ )
        GameCore_RunComponentsResized(core, &listeners[i].component_id, 1);
    lay_out_anew(core);
}

bool
GameCore_HandlePhoneCommand(
    struct GameCore* core,
    int type,
    void const* payload,
    int length)
{
    struct PhonePart* const phone = &core->phone;
    struct ToriRS_CmdKeyboardInset covered;

    assert(core);
    if( type == TORIRS_CMD_KEYBOARD_INSET )
    {
        assert(length >= (int)sizeof(covered));
        memcpy(&covered, payload, sizeof(covered));
        if( !TextInputGate_SetKeyboardInset(&core->phone.keyboard, covered.bottom) )
            return true;
        UITree_LayoutSetSafeBottomInset(covered.bottom);
        lay_out_anew(core);
    }
    else if( type == TORIRS_CMD_DEVICE_STATUS )
    {
        assert(length >= (int)sizeof(phone->status));
        memcpy(&phone->status, payload, sizeof(phone->status));
        phone->has_status = true;
        tell_scripts(core);
    }
    else
        return false;
    return true;
}

/* ---- the on-screen keyboard ---- */

void
GameCore_RequestKeyboard(
    struct GameCore* core,
    bool shown)
{
    TextInputGate_SetScriptRequest(&core->phone.keyboard, shown);
    GameCore_RepeatKeyboardRequest(core);
}

void
GameCore_RepeatKeyboardRequest(struct GameCore* core)
{
    TextInputGate_Invalidate(&core->phone.keyboard);
}

bool
GameCore_TakeKeyboardRequest(
    struct GameCore* core,
    bool* shown)
{
    struct Title const* const title = core->title.title;
    int on = 0;
    bool taken;

    assert(core);
    assert(shown);
    if( !core->features.screen_keyboard )
        return false;
    taken = TextInputGate_Take(
                &core->phone.keyboard,
                TextInputGate_Wanted(&core->phone.keyboard, title && Title_HasFocusedField(title)),
                &on) != 0;
    if( taken )
        *shown = on != 0;
    return taken;
}

/* Where what is typed into is, without the lift that it has now. */
static bool
field_rows(
    struct GameCore const* core,
    int* top,
    int* bottom)
{
    struct UITree const* const tree = core->interface ? Interface_Tree(core->interface) : NULL;
    int32_t field;
    int x;
    int width;
    int height;

    if( core->title.title )
    {
        if( !Title_Field(core->title.title, top, bottom) )
            return false;
        *top += UITree_LayoutPanY;
        *bottom += UITree_LayoutPanY;
        return true;
    }
    field = tree ? UITree_ResolveRef(tree, tree->caret_text) : -1;
    if( field < 0 || UITree_NodeOrAncestorDisplayHidden(tree, field) ||
        !UITree_NodeDrawnBounds(tree, field, &x, top, &width, &height) )
        return false;
    *top -= tree->layout_resolved_root_y;
    *bottom = *top + height;
    return true;
}

void
GameCore_KeepFieldInSight(struct GameCore* core)
{
    int lift = 0;
    int top;
    int bottom;

    if( TextInputGate_KeyboardInset(&core->phone.keyboard) > 0 && field_rows(core, &top, &bottom) )
    {
        lift = bottom + FIELD_MARGIN - UITree_LayoutSafeBottomEdge();
        lift = lift > top ? top : lift; /* but not over the upper edge */
        lift = lift < 0 ? 0 : lift;
    }
    if( UITree_LayoutSetPanY(lift) )
        lay_out_anew(core);
}

/* ---- the mark of a tap ---- */

void
GameCore_ShowTapFeedback(
    struct GameCore* core,
    char const* words,
    int x,
    int y)
{
    assert(words);
    UIInk_Show(
        &core->phone.ink,
        words[0] ? TORIRS_INKWELL_RED : TORIRS_INKWELL_YELLOW,
        core->phone.fingers,
        x,
        y);
    UIInk_SetText(&core->phone.ink, words);
}

void
GameCore_StepPhone(struct GameCore* core)
{
    struct UIMinimenu* const menu = core->interface ? &core->pointer.minimenu : NULL;
    bool const fades = menu && UIMinimenu_AfterimageActive(menu);

    if( !UIInk_IsActive(&core->phone.ink) && !fades )
        return;
    UIInk_Tick(&core->phone.ink, CYCLE_MS);
    if( fades )
        UIMinimenu_AfterimageTick(menu, CYCLE_MS);
    UITree_HostInputsChanged(&core->tree_asks, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_POINTER));
    core->seen_changed = true;
}

/* A yellow run of pictures, then a red one of the same length: two cycles each, a tap's one. Which
 * sprite it is the cache's own script says, by the toplevel. */
int
GameCore_AnswerTreeTap(
    struct GameCore* core,
    struct UITreeHostRequest* request)
{
    struct RS_CS2ClientState const* const client = &core->cs2->client;
    struct UIInk const* const ink = &core->phone.ink;
    SceneId const sprite = GameCore_LoadGraphic(core, client->feedback_sprite);
    union SceneData const* const data = sprite ? Scene_Get(core->scene, sprite) : NULL;
    int run;
    int life_ms;

    if( !UIInk_IsActive(ink) || !client->show_mouse_cross || !data || data->sprite.count < 2 )
        return 0;
    run = data->sprite.count / 2;
    life_ms = (run * 2 > 20 ? run * 2 : 20) * CYCLE_MS / (ink->halve ? 2 : 1);
    if( ink->cycle >= life_ms )
        return 0;
    *request->u.get_inkwell.out_x = ink->x;
    *request->u.get_inkwell.out_y = ink->y;
    *request->u.get_inkwell.out_atlas_index =
        (ink->colour == TORIRS_INKWELL_RED ? run : 0) + ink->cycle * run / life_ms;
    *request->u.get_inkwell.out_scene_id = sprite;
    *request->u.get_inkwell.out_size = data->sprite.frames[0]->width;
    *request->u.get_inkwell.out_trans = client->feedback_fade ? 255 * ink->cycle / life_ms : 0;
    return 1;
}

/* Beside the tap, on the side where there is room: what it did, in the menu's colours. */
void
GameCore_DrawTapText(struct GameCore* core)
{
    static int const edges[3] = { 0x5d5447, 0x000000, 0x5d5447 };
    struct RS_CS2ClientState const* const client = &core->cs2->client;
    struct UIInk const* const ink = &core->phone.ink;
    int const cycle = ink->cycle / CYCLE_MS;
    int const name = RevConfigRefs_FontCacheId(&core->revision->refs, "b12", false);
    SceneId const id = GameCore_LoadFont(core, name);
    union SceneData const* const font = Scene_Get(core->scene, id);
    union SceneData const* const sprite =
        client->feedback_sprite < 0
            ? NULL
            : Scene_Get(core->scene, GameCore_LoadGraphic(core, client->feedback_sprite));
    struct UITreeEntityOverlay words = { .kind = UITREE_ENTITY_OVERLAY_TEXT,
                                         .font_id = id,
                                         .color = 0xffffffffu };
    int const half = sprite ? sprite->sprite.frames[0]->width / 2 : 0;
    int width;
    int left;

    if( !UIInk_IsActive(ink) || !ink->text[0] || cycle >= TAP_TEXT_CYCLES || !font ||
        !client->show_mouse_cross || !client->feedback_popup_text )
        return;
    if( client->feedback_fade && cycle > TAP_TEXT_FADES_AT )
        words.trans = 255 * (cycle - TAP_TEXT_FADES_AT) / (TAP_TEXT_CYCLES - TAP_TEXT_FADES_AT);
    width = ToriDraw2D_MeasureString(font->font, ink->text) + 6;
    left = ink->x <= core->config.canvas_width / 2 ? ink->x + half : ink->x - half - width;
    for( int i = 0; i < 3; i++ )
        Overlays_AddOnTop(
            &core->overlays,
            &(struct UITreeEntityOverlay){ .kind = UITREE_ENTITY_OVERLAY_RECT,
                                           .x = left + i,
                                           .y = ink->y + i,
                                           .w = width - 2 * i,
                                           .h = TAP_TEXT_HEIGHT - 2 * i,
                                           .color = 0xff000000u | (uint32_t)edges[i],
                                           .trans = words.trans });
    words.x = left + width / 2;
    words.y = ink->y + TAP_TEXT_BASELINE;
    snprintf(words.text, sizeof(words.text), "%s", ink->text);
    Overlays_AddOnTop(&core->overlays, &words);
}

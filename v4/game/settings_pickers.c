/* The windows in which a colour and a number of "All settings" are chosen
 * (settingspickers/settings_pickers.h): when they open, what they are drawn with, and what becomes
 * of the choice. */
#include "settingspickers/settings_pickers.h"

#include "game/client_sprites.h"
#include "game/core.h"
#include "game/rs_cs2_host.h"
#include "game/settings_changes.h"
#include "interface/interface.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "toridraw_sprite.h"
#include "ui/torirs_chrome_skin.h"
#include "ui/uitree.h"

#include <assert.h>
#include <string.h>

void
GameCore_AddSettingsPickersNode(struct GameCore* core)
{
    struct UITreeNodeSpec windows = {
        .type = UIELEM_BUILTIN_DEBUG_OVERLAY,
        .component_id = -1,
        .has_position = 1,
        .position = { .kind = UIPOS_XY },
        .always_dirty = 1,
    };

    memset(&windows.u.debug_overlay, -1, sizeof(windows.u.debug_overlay)); /* no font, no picture */
    (void)UITree_Push(Interface_Tree(core->interface), -1, &windows);
}

static SceneId
font(
    struct GameCore* core,
    char const* name)
{
    return GameCore_LoadFont(core, Revision_FindFont(core->revision, name));
}

/* v3 measures with a copy of these three. */
static void
put_fonts(struct GameCore* core)
{
    UITree_DebugOverlaySetFontIds(
        Interface_Tree(core->interface), font(core, "p11"), font(core, "b12"), font(core, "p12"));
}

static SceneId
lock_picture(
    struct GameCore* core,
    int slot)
{
    struct ToriRSChromeSkin_Sprite const* const from = ToriRSChromeSkin_ForSlot(slot);
    size_t size;
    uint32_t* pixels;
    struct ToriDraw_Sprite* sprite;

    assert(from);
    size = (size_t)from->w * (size_t)from->h * sizeof(*pixels);
    pixels = TORIDRAW_MALLOC(size);
    assert(pixels);
    memcpy(pixels, from->argb, size);
    sprite = ToriDraw_SpriteNewFromArgbOwned(pixels, from->w, from->h);
    sprite->alpha_channel = 1; /* soft edges */
    return Scene_LockMade(core->scene, sprite);
}

/* Each is locked once, for good: they are small, and few. */
static void
give_pictures(struct GameCore* core)
{
    SceneId* const pictures = core->picker_pictures;
    int slot = -1;

    while( (slot = SettingsPickers_NextMissingPicture(core->settings_pickers, slot)) >= 0 )
    {
        if( !pictures[slot] )
            pictures[slot] = lock_picture(core, slot);
        if( !Scene_Get(core->scene, pictures[slot]) )
            continue;
        SettingsPickers_SetPicture(core->settings_pickers, slot, pictures[slot]);
        UITree_HostInputsChanged(
            &core->tree_asks, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_OVERLAYS));
    }
}

void
GameCore_OpenSettingsPickers(struct GameCore* core)
{
    struct RS_CS2SettingsColourRequest colour;
    struct RS_CS2SettingsNumberRequest number;
    bool const wants_colour = RS_CS2Host_TakeSettingsColourRequest(core->cs2, &colour);
    bool const wants_number = RS_CS2Host_TakeSettingsNumberRequest(core->cs2, &number);

    if( wants_colour || wants_number )
    {
        put_fonts(core);
        if( !core->settings_pickers )
            core->settings_pickers = SettingsPickers_New();
    }
    if( wants_colour )
        SettingsPickers_OpenColour(
            core->settings_pickers, Interface_Tree(core->interface), &colour);
    if( wants_number )
        SettingsPickers_OpenNumber(
            core->settings_pickers, Interface_Tree(core->interface), &number);
    if( wants_colour || wants_number )
        UITree_HostInputsChanged(
            &core->tree_asks, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_OVERLAYS));
    if( core->settings_pickers )
        give_pictures(core);
}

void
GameCore_HandleSettingsPickersInput(struct GameCore* core)
{
    struct SettingsPickersTaken taken;
    int varp;
    int value;

    if( !core->settings_pickers || !core->interface )
        return;
    taken = SettingsPickers_HandleInput(
        core->settings_pickers,
        Interface_Tree(core->interface),
        core->device.input,
        core->device.now_ms);
    if( taken.pointer )
        Device_HidePointer(&core->device);
    if( taken.keys )
        Device_HideKeys(&core->device);
    /* The row's own scripts listen for it, and what the setting is for. */
    while( SettingsPickers_TakeChoice(core->settings_pickers, &varp, &value) )
        RS_CS2Host_ScriptWriteVarp(core->cs2, varp, value);
    if( taken.changed )
        UITree_HostInputsChanged(
            &core->tree_asks, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_OVERLAYS));
}

int
GameCore_AnswerTreeSettingsPickers(
    struct GameCore* core,
    struct UITreeHostRequest* request)
{
    struct UITreeDebugOverlayConfig const* const drawn = UITree_DebugOverlay(
        Interface_Tree(core->interface), Interface_Tree(core->interface)->debug_overlays.slots[0]);

    /* The fonts are here as soon as anything of the interface is; but nothing waits for them. */
    if( !core->settings_pickers || drawn->font_id_small <= 0 ||
        !Scene_Get(core->scene, drawn->font_id_small) ||
        !Scene_Get(core->scene, drawn->font_id_menu) ||
        !Scene_Get(core->scene, drawn->font_id_body) )
        return 0;
    return SettingsPickers_List(core->settings_pickers, request->u.get_debug_overlay.out_prims);
}

/* The windows in which a colour and a number of "All settings" are chosen
 * (settingspickers/settings_pickers.h): when they open, what they are drawn with, and what becomes
 * of the choice. */
#include "settingspickers/settings_pickers.h"

#include "game/client_sprites.h"
#include "game/core.h"
#include "game/rs_cs2_host.h"
#include "game/settings_changes.h"
#include "interface/client_nodes.h"
#include "interface/drawn_values.h"
#include "interface/interface.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "toridraw_sprite.h"
#include "ui/torirs_chrome_skin.h"
#include "ui/uitree.h"

#include <assert.h>
#include <string.h>

static SceneId
get_font_id(
    struct GameCore* core,
    char const* name)
{
    return GameCore_LoadFont(core, Revision_FindFont(core->revision, name));
}

/* v3 measures with a copy of these three. */
static void
set_picker_fonts(struct GameCore* core)
{
    Interface_SetSettingsPickersFonts(
        core->interface,
        (struct SettingsPickersFonts){ .small = get_font_id(core, "p11"),
                                       .menu = get_font_id(core, "b12"),
                                       .body = get_font_id(core, "p12") });
}

static void
provide_missing_sprites(struct GameCore* core)
{
    int slot = -1;

    while( (slot = SettingsPickers_NextMissingSprite(core->settings_pickers, slot)) >= 0 )
    {
        SceneId const picture = GameCore_LoadChromeSprite(core, slot);

        if( !Scene_GetAsset(core->scene, picture) )
            continue;
        SettingsPickers_SetSprite(core->settings_pickers, slot, picture);
        Interface_NotifySettingsPickersChanged(&core->tree_host);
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
        set_picker_fonts(core);
        if( !core->settings_pickers )
            core->settings_pickers = SettingsPickers_New();
    }
    if( wants_colour )
        SettingsPickers_OpenColour(
            core->settings_pickers, Interface_GetTree(core->interface), &colour);
    if( wants_number )
        SettingsPickers_OpenNumber(
            core->settings_pickers, Interface_GetTree(core->interface), &number);
    if( wants_colour || wants_number )
        Interface_NotifySettingsPickersChanged(&core->tree_host);
    if( core->settings_pickers )
        provide_missing_sprites(core);
}

void
GameCore_HandleSettingsPickersInput(struct GameCore* core)
{
    struct SettingsPickersInput taken;
    int varp;
    int value;

    if( !core->settings_pickers || !core->interface )
        return;
    taken = SettingsPickers_HandleInput(
        core->settings_pickers,
        Interface_GetTree(core->interface),
        core->device.input,
        core->device.now_ms);
    if( taken.pointer )
        Device_BlockPointer(&core->device);
    if( taken.keys )
        Device_BlockKeys(&core->device);
    /* The row's own scripts listen for it, and what the setting is for. */
    while( SettingsPickers_TakeChoice(core->settings_pickers, &varp, &value) )
    {
        RS_CS2Host_ScriptWriteVarp(core->cs2, varp, value);
        GameCore_HandleVarpChanges(core);
    }
    if( taken.changed )
        Interface_NotifySettingsPickersChanged(&core->tree_host);
}

int
GameCore_AnswerTreeSettingsPickers(
    struct GameCore* core,
    struct UITreeHostRequest* request)
{
    struct SettingsPickersFonts const fonts = Interface_GetSettingsPickersFonts(core->interface);

    /* The fonts are here as soon as anything of the interface is; but nothing waits for them. */
    if( !core->settings_pickers || fonts.small <= 0 || !Scene_GetAsset(core->scene, fonts.small) ||
        !Scene_GetAsset(core->scene, fonts.menu) || !Scene_GetAsset(core->scene, fonts.body) )
        return 0;
    return SettingsPickers_GetDrawList(
        core->settings_pickers, request->u.get_debug_overlay.out_prims);
}

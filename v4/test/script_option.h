#ifndef V4_TEST_SCRIPT_OPTION_H
#define V4_TEST_SCRIPT_OPTION_H

/* A script sets an option of the client, with v3's op code and what GameCore does behind it
 * (game/script_host.c), but without the script. */
#include "cs2vm2/cs2vm2_host.h"
#include "game/core.h"
#include "game/rs_cs2_host.h"
#include "game/settings_changes.h"
#include "settings/settings.h"

static inline void
set_option_as_script(
    struct GameCore* core,
    enum RS_CS2OptionKind kind,
    int option,
    int value)
{
    RS_CS2Host_SetOption(core->cs2, kind, option, value);
    Settings_NoteScriptRequest(
        core->settings,
        kind == RS_CS2_OPTION_GAME ? CS2VM_HOST_REQUEST_GAMEOPTION_SET
                                   : CS2VM_HOST_REQUEST_DEVICEOPTION_SET);
    GameCore_HandleSettingsChanges(core);
}

#endif

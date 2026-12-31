#ifndef V4_SETTINGS_SETTINGS_INTERNAL_H
#define V4_SETTINGS_SETTINGS_INTERNAL_H

/* The files of settings/ alone. */
#include "game/rs_cs2_host.h"
#include "game/rs_prefs.h"
#include "game/rs_save_debounce.h"
#include "settings/settings.h"

struct Settings
{
    struct RS_CS2Host* v3; /* the values are in there. NULL: Settings_AreInUse */
    struct RS_Prefs saved; /* as the file has them, or is about to */
    bool may_be_unsaved;   /* somebody has written one since they were last compared with `saved` */
    bool has_changed[SETTINGS_CHANGE_COUNT];
    bool has_chosen_renderer; /* in this run */
};

int
Settings_GetOption(
    struct Settings const* settings,
    enum RS_CS2OptionKind kind,
    int option);
void
Settings_SetOption(
    struct Settings* settings,
    enum RS_CS2OptionKind kind,
    int option,
    int value);

#endif

#include "settings/saved_settings.h"

#include "settings/settings_internal.h"

#include <assert.h>

struct RS_Prefs*
Settings_GetSavedRows(struct Settings* settings)
{
    assert(settings);
    return &settings->saved;
}

void
Settings_ApplySavedRows(struct Settings* settings)
{
    assert(settings);
    assert(settings->v3);
    for( int kind = 0; kind < RS_CS2_OPTION_KIND_COUNT; kind++ )
        for( int option = 0; option < RS_CS2_OPTION_MAX; option++ )
            Settings_SetOption(
                settings,
                (enum RS_CS2OptionKind)kind,
                option,
                settings->saved.options[kind][option]);
    Settings_SetWindowMode(settings, settings->saved.default_window_mode);
    /* Nobody has heard of them yet, whatever they are. */
    settings->has_changed[SETTINGS_VOLUMES] = true;
    settings->has_changed[SETTINGS_WORKER_THREAD] = true;
    settings->has_changed[SETTINGS_BRIGHTNESS] = true;
}

/* True: they were not the same. */
static bool
update_saved_rows(struct Settings* settings)
{
    struct RS_CS2Host const* const v3 = settings->v3;
    bool has_changed = false;

    if( !settings->may_be_unsaved )
        return false;
    settings->may_be_unsaved = false;
    for( int kind = 0; kind < RS_CS2_OPTION_KIND_COUNT; kind++ )
        for( int option = 0; option < RS_CS2_OPTION_MAX; option++ )
        {
            int const value = Settings_GetOption(settings, (enum RS_CS2OptionKind)kind, option);

            has_changed |= settings->saved.options[kind][option] != value;
            settings->saved.options[kind][option] = value;
        }
    /* The manifest's mode is not what the player wants for every run. */
    if( v3->default_window_mode_from_script &&
        settings->saved.default_window_mode != v3->default_window_mode )
    {
        settings->saved.default_window_mode = v3->default_window_mode;
        has_changed = true;
    }
    return has_changed;
}

void
Settings_StartSaving(struct Settings* settings)
{
    assert(settings);
    assert(settings->v3);
    (void)update_saved_rows(settings);
    RS_SaveDebounce_Clear(&settings->saved.save);
}

bool
Settings_IsSaveDue(
    struct Settings* settings,
    uint64_t step)
{
    assert(settings);
    assert(settings->v3);
    if( update_saved_rows(settings) )
    {
        RS_SaveDebounce_Mark(&settings->saved.save, step);
        return false;
    }
    if( !RS_SaveDebounce_Due(&settings->saved.save, step, APP_PREFS_SAVE_SETTLE_TICKS) )
        return false;
    RS_SaveDebounce_Clear(&settings->saved.save);
    return true;
}

bool
Settings_TakeUnsavedChange(struct Settings* settings)
{
    assert(settings);
    assert(settings->v3);
    return RS_SaveDebounce_Take(&settings->saved.save, update_saved_rows(settings));
}

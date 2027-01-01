#include "settings/settings.h"

#include "cs2vm2/cs2vm2_host.h"
#include "features/features.h"
#include "mem/torirs_mem.h"
#include "settings/settings_internal.h"

#include <assert.h>

enum
{
    VOLUME_FULL = 100,
    FPS_UNLIMITED = 250 /* the row "Unlimited" sets 999, and no screen shows as many as this */
};

struct Settings*
Settings_New(void)
{
    struct Settings* const settings = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*settings));

    assert(settings);
    return settings;
}

void
Settings_Free(struct Settings* settings)
{
    ToriMem_Free(ToriMem_Process(), settings);
}

void
Settings_ConnectToScripts(
    struct Settings* settings,
    struct RS_CS2Host* host)
{
    assert(settings);
    settings->v3 = host;
}

bool
Settings_AreInUse(struct Settings const* settings)
{
    assert(settings);
    return settings->v3 != NULL;
}

/* ---- what has changed ---- */

bool
Settings_TakeChange(
    struct Settings* settings,
    enum SettingsChange* change)
{
    assert(settings);
    assert(change);
    for( int i = 0; i < SETTINGS_CHANGE_COUNT; i++ )
        if( settings->has_changed[i] )
        {
            settings->has_changed[i] = false;
            *change = (enum SettingsChange)i;
            return true;
        }
    return false;
}

static void
note_brightness_request(struct Settings* settings)
{
    settings->may_be_unsaved = true;
    settings->has_changed[SETTINGS_BRIGHTNESS] |= settings->v3->brightness_dirty;
    settings->v3->brightness_dirty = false;
}

static void
note_option_request(struct Settings* settings)
{
    note_brightness_request(settings);
    settings->has_changed[SETTINGS_VOLUMES] |= settings->v3->audio_settings_dirty;
    settings->has_changed[SETTINGS_WORKER_THREAD] = true; /* perhaps */
    settings->v3->audio_settings_dirty = false;
}

void
Settings_NoteScriptRequest(
    struct Settings* settings,
    int request)
{
    assert(settings);
    assert(settings->v3);
    switch( (enum CS2VM_HostRequestKind)request )
    {
    case CS2VM_HOST_REQUEST_SETVOLUMEMUSIC:
    case CS2VM_HOST_REQUEST_SETVOLUMESOUNDS:
    case CS2VM_HOST_REQUEST_SETVOLUMEAREASOUNDS:
    case CS2VM_HOST_REQUEST_CLIENTOPTION_SET:
    case CS2VM_HOST_REQUEST_GAMEOPTION_SET:
    case CS2VM_HOST_REQUEST_DEVICEOPTION_SET:
        note_option_request(settings);
        break;
    case CS2VM_HOST_REQUEST_SETBRIGHTNESS:
        note_brightness_request(settings);
        break;
    /* These set one that is saved, and that nobody has to be told of. */
    case CS2VM_HOST_REQUEST_SETREMOVEROOFS:
    case CS2VM_HOST_REQUEST_SETHIDEUSERNAME:
    case CS2VM_HOST_REQUEST_SETTITLESCREENSOUND:
    case CS2VM_HOST_REQUEST_SETDRAWDISTANCE:
    case CS2VM_HOST_REQUEST_UIZOOM_SET:
    case CS2VM_HOST_REQUEST_UIZOOM_RESET:
    case CS2VM_HOST_REQUEST_SETDEFAULTWINDOWMODE:
        settings->may_be_unsaved = true;
        break;
    /* The varbit of "All settings", for its row of the gameframe. */
    case CS2VM_HOST_REQUEST_POP_VARBIT:
        settings->may_be_unsaved |= settings->v3->client_layout_dirty;
        break;
    default:
        break;
    }
}

/* ---- what is heard ---- */

static struct
{
    enum RS_CS2OptionKind kind;
    int option;
} const k_volume_options[VOLUME_COUNT] = {
    [VOLUME_MASTER] = { RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME },
    [VOLUME_MUSIC] = { RS_CS2_OPTION_GAME,   RS_CS2_GAMEOPTION_MUSIC_VOLUME    },
    [VOLUME_EFFECTS] = { RS_CS2_OPTION_GAME,   RS_CS2_GAMEOPTION_SOUND_VOLUME    },
    [VOLUME_AREA] = { RS_CS2_OPTION_GAME,   RS_CS2_GAMEOPTION_AREA_VOLUME     },
};

int
Settings_GetVolume(
    struct Settings const* settings,
    enum SettingsVolume volume)
{
    assert(volume >= 0);
    assert(volume < VOLUME_COUNT);
    return Settings_GetOption(
        settings, k_volume_options[volume].kind, k_volume_options[volume].option);
}

void
Settings_SetVolume(
    struct Settings* settings,
    enum SettingsVolume volume,
    int percent)
{
    assert(volume >= 0);
    assert(volume < VOLUME_COUNT);
    Settings_SetOption(
        settings, k_volume_options[volume].kind, k_volume_options[volume].option, percent);
    settings->has_changed[SETTINGS_VOLUMES] = true;
}

bool
Settings_IsTitleMusicOn(struct Settings const* settings)
{
    return !Settings_GetOption(
        settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TITLE_MUSIC_DISABLED);
}

bool
Settings_IsTitleMusicAudible(struct Settings const* settings)
{
    return Settings_IsTitleMusicOn(settings) && Settings_GetVolume(settings, VOLUME_MASTER) > 0 &&
           Settings_GetVolume(settings, VOLUME_MUSIC) > 0;
}

void
Settings_ToggleTitleMusic(struct Settings* settings)
{
    bool const turns_off = Settings_IsTitleMusicAudible(settings);

    Settings_SetOption(
        settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TITLE_MUSIC_DISABLED, turns_off);
    if( turns_off )
        return;
    if( Settings_GetVolume(settings, VOLUME_MASTER) <= 0 )
        Settings_SetVolume(settings, VOLUME_MASTER, VOLUME_FULL);
    if( Settings_GetVolume(settings, VOLUME_MUSIC) <= 0 )
        Settings_SetVolume(settings, VOLUME_MUSIC, VOLUME_FULL);
}

/* ---- what is seen of the world ---- */

int
Settings_GetDrawDistance(struct Settings const* settings)
{
    int const tiles =
        Settings_GetOption(settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_DRAW_DISTANCE);

    return tiles >= TORIRS_PAINTER_DRAW_DISTANCE_MIN && tiles <= TORIRS_PAINTER_DRAW_DISTANCE_MAX
               ? tiles
               : 0;
}

bool
Settings_AreRoofsHidden(struct Settings const* settings)
{
    return Settings_GetOption(settings, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_HIDE_ROOFS) != 0;
}

int
Settings_GetBrightness(struct Settings const* settings)
{
    return Settings_GetOption(settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_BRIGHTNESS);
}

/* ---- the picture ---- */

int
Settings_GetPictureFilter(struct Settings const* settings)
{
    int const chosen = Settings_GetDisplayOption(settings, DISPLAY_PICTURE_FILTER);

    return chosen == RS_CS2_OUTPUT_FILTER_SAME_AS_INTERFACE
               ? Settings_GetDisplayOption(settings, DISPLAY_INTERFACE_FILTER)
               : chosen - 1;
}

bool
Settings_IsPercentOfPoints(
    struct Settings const* settings,
    bool by_default)
{
    int const chosen = Settings_GetDisplayOption(settings, DISPLAY_HIGH_DPI);

    return chosen == RS_CS2_HIGH_DPI_AUTO ? by_default : chosen == RS_CS2_HIGH_DPI_WINDOW_POINTS;
}

int
Settings_GetMaxFps(struct Settings const* settings)
{
    int const fps = Settings_GetOption(settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_FPS_CAP);

    return fps > 0 && fps < FPS_UNLIMITED ? fps : 0;
}

/* Both are set by one row, and scripts read them back. */
void
Settings_SetMaxFps(
    struct Settings* settings,
    int fps)
{
    assert(fps > 0);
    Settings_SetOption(settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_FPS_CAP, fps);
    Settings_SetOption(settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_FPS_CAP_BACKGROUND, fps);
}

void
Settings_LimitFpsOnPhone(struct Settings* settings)
{
    if( Settings_GetOption(settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_FPS_CAP) <= 0 )
        Settings_SetMaxFps(settings, RS_CS2_MOBILE_DEFAULT_FPS_CAP);
}

int
Settings_GetRendererChoice(
    struct Settings const* settings,
    bool is_forced)
{
    if( is_forced && !settings->has_chosen_renderer )
        return RS_CS2_RENDERER_LAUNCH_DEFAULT;
    return Settings_GetOption(settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_RENDERER);
}

void
Settings_ChooseRenderer(
    struct Settings* settings,
    int choice)
{
    Settings_SetOption(settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_RENDERER, choice);
    settings->has_chosen_renderer = true;
}

/* ---- the window ---- */

int
Settings_GetWindowMode(struct Settings const* settings)
{
    assert(settings);
    assert(settings->v3);
    return settings->v3->window_mode;
}

int
Settings_GetDefaultWindowMode(struct Settings const* settings)
{
    assert(settings);
    assert(settings->v3);
    return settings->v3->default_window_mode;
}

bool
Settings_IsWindowFixed(struct Settings const* settings)
{
    return Settings_GetWindowMode(settings) == CS2VM_WINDOW_MODE_FIXED;
}

void
Settings_SetWindowMode(
    struct Settings* settings,
    int mode)
{
    assert(settings);
    assert(settings->v3);
    settings->v3->window_mode = settings->v3->default_window_mode = mode;
}

void
Settings_ChooseStartWindowMode(
    struct Settings* settings,
    struct WindowModeSources const* sources)
{
    assert(sources);
    if( sources->is_mobile )
        Settings_SetWindowMode(settings, CS2VM_WINDOW_MODE_RESIZABLE);
    if( sources->given_mode )
        Settings_SetWindowMode(settings, sources->given_mode);
    if( sources->has_one_size )
        Settings_SetWindowMode(settings, CS2VM_WINDOW_MODE_FIXED);
}

/* v3's op code looks at the same mark, and refuses a script by it. */
void
Settings_LockPictureSize(
    struct Settings* settings,
    int width,
    int height)
{
    struct RS_CS2Host* v3;

    assert(settings);
    assert(settings->v3);
    assert(width > 0);
    assert(height > 0);
    v3 = settings->v3;
    v3->window_mode_locked_fixed = true;
    Settings_SetWindowMode(settings, CS2VM_WINDOW_MODE_FIXED);
    if( v3->client_layout_mode != 0 )
    {
        v3->client_layout_mode = 0;
        v3->client_layout_dirty = true;
    }
    Settings_SetOption(settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MAX_PIXEL_WIDTH, width);
    Settings_SetOption(
        settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MAX_PIXEL_HEIGHT, height);
}

void
Settings_UnlockPictureSize(struct Settings* settings)
{
    assert(settings);
    assert(settings->v3);
    settings->v3->window_mode_locked_fixed = false;
}

bool
Settings_TakeRefusedWindowMode(struct Settings* settings)
{
    bool refused;

    assert(settings);
    assert(settings->v3);
    refused = settings->v3->window_mode_refused;
    settings->v3->window_mode_refused = false;
    return refused;
}

bool
Settings_TakeLayoutChoice(
    struct Settings* settings,
    int* layout)
{
    assert(settings);
    assert(settings->v3);
    assert(layout);
    if( !settings->v3->client_layout_dirty )
        return false;
    settings->v3->client_layout_dirty = false;
    *layout = settings->v3->client_layout_mode;
    return true;
}

void
Settings_NoteLayoutScript(
    struct Settings* settings,
    int script,
    int layout)
{
    struct RS_CS2Host* v3;

    assert(settings);
    assert(settings->v3);
    v3 = settings->v3;
    if( v3->script_settings_client_mode <= 0 || script != v3->script_settings_client_mode ||
        layout < 0 || layout > 2 || (layout > 0 && v3->window_mode_locked_fixed) )
        return;
    v3->client_layout_mode = layout;
    v3->client_layout_dirty = true;
}

/* ---- the client itself ---- */

/* Both are kept the other way round, so that a new client has them on. */
bool
Settings_IsWorkerThreadAllowed(struct Settings const* settings)
{
    return !Settings_GetOption(
        settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF);
}

void
Settings_SetWorkerThreadAllowed(
    struct Settings* settings,
    bool is_allowed)
{
    Settings_SetOption(
        settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF, !is_allowed);
    settings->has_changed[SETTINGS_WORKER_THREAD] = true;
}

bool
Settings_IsTelemetryOn(struct Settings const* settings)
{
    return !Settings_GetOption(settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TELEMETRY_OFF);
}

void
Settings_SetTelemetryOn(
    struct Settings* settings,
    bool is_on)
{
    Settings_SetOption(settings, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TELEMETRY_OFF, !is_on);
}

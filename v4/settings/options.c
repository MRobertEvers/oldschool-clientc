/* v3's two tables of options, which are its numbers in the file and in the scripts: what each may
 * be. v3's op code has the same rules for what a script sets (RS_CS2Host_SetOption), but in a file
 * that needs most of v3; test/settings_alone_test.c compares the two. */
#include "settings/settings_internal.h"

#include <assert.h>
#include <stddef.h>

_Static_assert(
    RENDERER_CHOICE_MAX == RS_CS2_RENDERER_MAX,
    "v3 knows as many renderers");

/* Those that may not be any number. */
struct OptionLimits
{
    enum RS_CS2OptionKind kind;
    int option;
    enum
    {
        LIMIT_TO_NEAREST,
        LIMIT_TO_DEFAULT, /* one outside is not known here: it is 0 */
        LIMIT_TO_SWITCH   /* all but 0 is 1 */
    } how;
    int min;
    int max;
    int least_size; /* less than that is too small to be seen, but for 0 */
};

/* clang-format off */
static struct OptionLimits const k_limits[] = {
    { RS_CS2_OPTION_GAME,   RS_CS2_GAMEOPTION_MUSIC_VOLUME,        LIMIT_TO_NEAREST, 0, 100, 0 },
    { RS_CS2_OPTION_GAME,   RS_CS2_GAMEOPTION_SOUND_VOLUME,        LIMIT_TO_NEAREST, 0, 100, 0 },
    { RS_CS2_OPTION_GAME,   RS_CS2_GAMEOPTION_AREA_VOLUME,         LIMIT_TO_NEAREST, 0, 100, 0 },
    { RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MASTER_VOLUME,     LIMIT_TO_NEAREST, 0, 100, 0 },
    { RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_BRIGHTNESS,        LIMIT_TO_NEAREST, 0, 100, 0 },
    { RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_UI_SCALE,          LIMIT_TO_NEAREST, RS_CS2_UI_SCALE_MIN, RS_CS2_UI_SCALE_MAX, 0 },
    { RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_UI_SCALE_MODE,     LIMIT_TO_NEAREST, RS_CS2_UI_SCALE_MODE_NEAREST, RS_CS2_UI_SCALE_MODE_BICUBIC, 0 },
    { RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_CLIENT_FIT,        LIMIT_TO_NEAREST, 0, RS_CS2_CLIENT_FIT_MAX, 0 },
    { RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MAX_PIXEL_WIDTH,   LIMIT_TO_NEAREST, 0, RS_CS2_MAX_PIXEL_WIDTH_MAX, RS_CS2_MAX_PIXEL_WIDTH_MIN },
    { RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MAX_PIXEL_HEIGHT,  LIMIT_TO_NEAREST, 0, RS_CS2_MAX_PIXEL_HEIGHT_MAX, RS_CS2_MAX_PIXEL_HEIGHT_MIN },
    { RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_OUTPUT_FILTER,     LIMIT_TO_NEAREST, 0, RS_CS2_OUTPUT_FILTER_MAX, 0 },
    { RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_HIGH_DPI,          LIMIT_TO_NEAREST, RS_CS2_HIGH_DPI_AUTO, RS_CS2_HIGH_DPI_MAX, 0 },
    { RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_RENDERER,          LIMIT_TO_DEFAULT, 0, RENDERER_CHOICE_MAX, 0 },
    { RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_DUAL_CORE,         LIMIT_TO_SWITCH,  0, 1, 0 },
    { RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF, LIMIT_TO_SWITCH,  0, 1, 0 },
    { RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_TELEMETRY_OFF,     LIMIT_TO_SWITCH,  0, 1, 0 },
};

static int const k_display_options[DISPLAY_OPTION_COUNT] = {
    [DISPLAY_INTERFACE_PERCENT] = RS_CS2_DEVICEOPTION_UI_SCALE,
    [DISPLAY_INTERFACE_FILTER]  = RS_CS2_DEVICEOPTION_UI_SCALE_MODE,
    [DISPLAY_FIT]               = RS_CS2_DEVICEOPTION_CLIENT_FIT,
    [DISPLAY_MAX_WIDTH]         = RS_CS2_DEVICEOPTION_MAX_PIXEL_WIDTH,
    [DISPLAY_MAX_HEIGHT]        = RS_CS2_DEVICEOPTION_MAX_PIXEL_HEIGHT,
    [DISPLAY_PICTURE_FILTER]    = RS_CS2_DEVICEOPTION_OUTPUT_FILTER,
    [DISPLAY_HIGH_DPI]          = RS_CS2_DEVICEOPTION_HIGH_DPI,
};
/* clang-format on */

static struct OptionLimits const*
find_limits(
    enum RS_CS2OptionKind kind,
    int option)
{
    for( size_t i = 0; i < sizeof(k_limits) / sizeof(k_limits[0]); i++ )
        if( k_limits[i].kind == kind && k_limits[i].option == option )
            return &k_limits[i];
    return NULL;
}

static int
limit_value(
    struct OptionLimits const* limits,
    int value)
{
    if( limits->how == LIMIT_TO_SWITCH )
        return value != 0;
    if( limits->how == LIMIT_TO_DEFAULT )
        return value < limits->min || value > limits->max ? 0 : value;
    if( value > limits->max )
        return limits->max;
    if( value > 0 && value < limits->least_size )
        return limits->least_size;
    return value < limits->min ? limits->min : value;
}

int
Settings_GetOption(
    struct Settings const* settings,
    enum RS_CS2OptionKind kind,
    int option)
{
    assert(settings);
    assert(settings->v3);
    assert(option >= 0);
    assert(option < RS_CS2_OPTION_MAX);
    return kind == RS_CS2_OPTION_GAME ? settings->v3->game_options[option]
                                      : settings->v3->device_options[option];
}

void
Settings_SetOption(
    struct Settings* settings,
    enum RS_CS2OptionKind kind,
    int option,
    int value)
{
    struct OptionLimits const* const limits = find_limits(kind, option);
    struct RS_CS2Host* v3;

    assert(settings);
    assert(settings->v3);
    assert(option >= 0);
    assert(option < RS_CS2_OPTION_MAX);
    v3 = settings->v3;
    if( limits )
        value = limit_value(limits, value);
    if( kind == RS_CS2_OPTION_DEVICE )
        v3->device_options[option] = value;
    else
        v3->game_options[option] = value;
    /* v3 has these three twice, for GETVOLUMEMUSIC and the like. */
    v3->volume_music = v3->game_options[RS_CS2_GAMEOPTION_MUSIC_VOLUME];
    v3->volume_sounds = v3->game_options[RS_CS2_GAMEOPTION_SOUND_VOLUME];
    v3->volume_area_sounds = v3->game_options[RS_CS2_GAMEOPTION_AREA_VOLUME];
    settings->may_be_unsaved = true;
}

int
Settings_GetDisplayOption(
    struct Settings const* settings,
    enum SettingsDisplayOption option)
{
    assert(option >= 0);
    assert(option < DISPLAY_OPTION_COUNT);
    return Settings_GetOption(settings, RS_CS2_OPTION_DEVICE, k_display_options[option]);
}

bool
Settings_SetDisplayOption(
    struct Settings* settings,
    enum SettingsDisplayOption option,
    int value)
{
    assert(option >= 0);
    assert(option < DISPLAY_OPTION_COUNT);
    assert(settings->v3);
    if( settings->v3->window_mode_locked_fixed &&
        (option == DISPLAY_MAX_WIDTH || option == DISPLAY_MAX_HEIGHT) )
        return false;
    Settings_SetOption(settings, RS_CS2_OPTION_DEVICE, k_display_options[option], value);
    return true;
}

int
Settings_GetDisplayOptionNumber(enum SettingsDisplayOption option)
{
    assert(option >= 0);
    assert(option < DISPLAY_OPTION_COUNT);
    return k_display_options[option];
}

void
Settings_SetLockedOption(
    struct Settings* settings,
    int number,
    int value)
{
    /* It comes from a server: one that is no option of the picture is none of its answers. */
    for( int i = 0; i < DISPLAY_OPTION_COUNT; i++ )
        if( k_display_options[i] == number )
            Settings_SetOption(settings, RS_CS2_OPTION_DEVICE, number, value);
}

void
Settings_GetDisplayOptionRange(
    enum SettingsDisplayOption option,
    int* min,
    int* max)
{
    struct OptionLimits const* limits;

    assert(option >= 0);
    assert(option < DISPLAY_OPTION_COUNT);
    assert(min);
    assert(max);
    limits = find_limits(RS_CS2_OPTION_DEVICE, k_display_options[option]);
    assert(limits);
    *min = limits->min;
    *max = limits->max;
}

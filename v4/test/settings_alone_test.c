/*
 * The settings without a game: `make -C v4 test-settings_alone`. What each may be is compared with
 * v3's rule for a script that sets it, for every option.
 */
#include "cs2vm2/cs2vm2_host.h"
#include "game/rs_cs2_host.h"
#include "game/rs_prefs.h"
#include "mem/torirs_mem.h"
#include "platform/client_scale.h"
#include "settings/saved_settings.h"
#include "settings/settings.h"
#include "settings/settings_internal.h"
#include "settings/settings_panel.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )
#define OK(what) printf("ok: %s\n", what)
#define COUNT(list) (sizeof(list) / sizeof((list)[0]))

/* Of the cache of revision 243: [clientscript,settings_client_mode], which sets the gameframe. */
#define LAYOUT_SCRIPT 3998

/* As v3 begins (RS_CS2Host_Init, which wants a component tree). */
static struct RS_CS2Host*
new_host(void)
{
    struct RS_CS2Host* const host = calloc(1, sizeof(*host));

    CHECK(host);
    for( int option = 0; option < RS_CS2_OPTION_MAX; option++ )
    {
        host->game_options[option] = RS_CS2Host_OptionDefault(RS_CS2_OPTION_GAME, option);
        host->device_options[option] = RS_CS2Host_OptionDefault(RS_CS2_OPTION_DEVICE, option);
    }
    host->volume_music = host->volume_sounds = host->volume_area_sounds = 100;
    host->window_mode = host->default_window_mode = CS2VM_WINDOW_MODE_RESIZABLE;
    host->script_settings_client_mode = LAYOUT_SCRIPT;
    return host;
}

static struct Settings*
new_settings(struct RS_CS2Host* host)
{
    struct Settings* const settings = Settings_New();

    CHECK(!Settings_AreInUse(settings));
    Settings_ConnectToScripts(settings, host);
    CHECK(Settings_AreInUse(settings));
    return settings;
}

static void
set_as_script(
    struct Settings* settings,
    struct RS_CS2Host* host,
    int option,
    int value)
{
    RS_CS2Host_SetOption(host, RS_CS2_OPTION_DEVICE, option, value);
    Settings_NoteScriptRequest(settings, CS2VM_HOST_REQUEST_DEVICEOPTION_SET);
}

static bool
takes_change(
    struct Settings* settings,
    enum SettingsChange want)
{
    enum SettingsChange change;
    bool is_there = false;

    while( Settings_TakeChange(settings, &change) )
        is_there |= change == want;
    return is_there;
}

static void
test_same_limits_as_v3(void)
{
    static int const values[] = { INT_MIN, -1000, -1,   0,    1,    2,    3,      4,
                                  20,      23,    24,   25,   90,   99,   100,    101,
                                  150,     359,   360,  361,  400,  401,  639,    640,
                                  641,     999,   4320, 4321, 7680, 7681, INT_MAX };
    struct RS_CS2Host* const ours = new_host();
    struct RS_CS2Host* const theirs = new_host();
    struct Settings* const settings = new_settings(ours);

    for( int kind = 0; kind < RS_CS2_OPTION_KIND_COUNT; kind++ )
        for( int option = 0; option < RS_CS2_OPTION_MAX; option++ )
            for( size_t i = 0; i < COUNT(values); i++ )
            {
                Settings_SetOption(settings, (enum RS_CS2OptionKind)kind, option, values[i]);
                RS_CS2Host_SetOption(theirs, kind, option, values[i]);
                CHECK(
                    memcmp(ours->game_options, theirs->game_options, sizeof(ours->game_options)) ==
                    0);
                CHECK(
                    memcmp(
                        ours->device_options,
                        theirs->device_options,
                        sizeof(ours->device_options)) == 0);
                CHECK(ours->volume_music == theirs->volume_music);
                CHECK(ours->volume_sounds == theirs->volume_sounds);
                CHECK(ours->volume_area_sounds == theirs->volume_area_sounds);
                CHECK(Settings_GetMaxFps(settings) == RS_CS2Host_FrameRateCapFps(theirs));
            }
    Settings_Free(settings);
    free(ours);
    free(theirs);
    OK("every option may be what v3 lets a script set");
}

static void
test_volumes(void)
{
    struct RS_CS2Host* const host = new_host();
    struct Settings* const settings = new_settings(host);

    CHECK(!takes_change(settings, SETTINGS_VOLUMES));
    Settings_SetVolume(settings, VOLUME_AREA, 130);
    CHECK(Settings_GetVolume(settings, VOLUME_AREA) == 100);
    CHECK(takes_change(settings, SETTINGS_VOLUMES));
    CHECK(!takes_change(settings, SETTINGS_VOLUMES));
    set_as_script(settings, host, RS_CS2_DEVICEOPTION_MASTER_VOLUME, 40);
    CHECK(Settings_GetVolume(settings, VOLUME_MASTER) == 40);
    CHECK(takes_change(settings, SETTINGS_VOLUMES));
    set_as_script(settings, host, RS_CS2_DEVICEOPTION_DRAW_DISTANCE, 60);
    CHECK(!takes_change(settings, SETTINGS_VOLUMES));

    /* The button of the title: its first press in a client without a volume makes it heard. */
    Settings_SetVolume(settings, VOLUME_MASTER, 0);
    CHECK(Settings_IsTitleMusicOn(settings) && !Settings_IsTitleMusicAudible(settings));
    Settings_ToggleTitleMusic(settings);
    CHECK(
        Settings_IsTitleMusicAudible(settings) &&
        Settings_GetVolume(settings, VOLUME_MASTER) == 100);
    Settings_ToggleTitleMusic(settings);
    CHECK(!Settings_IsTitleMusicOn(settings) && Settings_GetVolume(settings, VOLUME_MASTER) == 100);
    Settings_Free(settings);
    free(host);
    OK("the volumes, a script's too, and the music of the title");
}

static void
test_brightness(void)
{
    struct RS_CS2Host* const host = new_host();
    struct Settings* const settings = new_settings(host);

    CHECK(Settings_GetBrightness(settings) == 40);
    while( takes_change(settings, SETTINGS_BRIGHTNESS) )
        ;
    /* The slider's script, and the older operation that says the same. */
    set_as_script(settings, host, RS_CS2_DEVICEOPTION_BRIGHTNESS, 75);
    CHECK(takes_change(settings, SETTINGS_BRIGHTNESS));
    CHECK(Settings_GetBrightness(settings) == 75);
    RS_CS2Host_SetOption(host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_BRIGHTNESS, 101);
    Settings_NoteScriptRequest(settings, CS2VM_HOST_REQUEST_SETBRIGHTNESS);
    CHECK(takes_change(settings, SETTINGS_BRIGHTNESS));
    CHECK(Settings_GetBrightness(settings) == 100);
    /* The same again, and another option. */
    set_as_script(settings, host, RS_CS2_DEVICEOPTION_BRIGHTNESS, 100);
    set_as_script(settings, host, RS_CS2_DEVICEOPTION_DRAW_DISTANCE, 60);
    CHECK(!takes_change(settings, SETTINGS_BRIGHTNESS));
    Settings_Free(settings);
    free(host);
    OK("the brightness: a change is said once");
}

static void
test_picture(void)
{
    struct RS_CS2Host* const host = new_host();
    struct Settings* const settings = new_settings(host);
    int min;
    int max;

    CHECK(Settings_GetDisplayOption(settings, DISPLAY_INTERFACE_PERCENT) == 100);
    Settings_GetDisplayOptionRange(DISPLAY_INTERFACE_PERCENT, &min, &max);
    CHECK(min == 100 && max == 400);
    Settings_SetDisplayOption(settings, DISPLAY_FIT, CLIENT_SCALE_FIT_INTEGER);
    CHECK(Settings_GetDisplayOption(settings, DISPLAY_FIT) == CLIENT_SCALE_FIT_INTEGER);
    Settings_SetDisplayOption(settings, DISPLAY_INTERFACE_FILTER, CLIENT_SCALE_FILTER_BICUBIC);
    CHECK(Settings_GetPictureFilter(settings) == CLIENT_SCALE_FILTER_BICUBIC);
    Settings_SetDisplayOption(settings, DISPLAY_PICTURE_FILTER, 1 + CLIENT_SCALE_FILTER_LINEAR);
    CHECK(Settings_GetPictureFilter(settings) == CLIENT_SCALE_FILTER_LINEAR);
    CHECK(
        Settings_IsPercentOfPoints(settings, true) && !Settings_IsPercentOfPoints(settings, false));
    Settings_SetDisplayOption(settings, DISPLAY_HIGH_DPI, RS_CS2_HIGH_DPI_DEVICE_PIXELS);
    CHECK(!Settings_IsPercentOfPoints(settings, true));
    Settings_SetDisplayOption(settings, DISPLAY_HIGH_DPI, RS_CS2_HIGH_DPI_WINDOW_POINTS);
    CHECK(Settings_IsPercentOfPoints(settings, false));
    Settings_SetDisplayOption(settings, DISPLAY_MAX_HEIGHT, 12);
    CHECK(Settings_GetDisplayOption(settings, DISPLAY_MAX_HEIGHT) == 360);

    CHECK(Settings_GetDrawDistance(settings) == 0);
    set_as_script(settings, host, RS_CS2_DEVICEOPTION_DRAW_DISTANCE, 24);
    CHECK(Settings_GetDrawDistance(settings) == 0);
    set_as_script(settings, host, RS_CS2_DEVICEOPTION_DRAW_DISTANCE, 90);
    CHECK(Settings_GetDrawDistance(settings) == 90);

    CHECK(Settings_GetMaxFps(settings) == 0);
    Settings_LimitFpsOnPhone(settings);
    CHECK(Settings_GetMaxFps(settings) == 20);
    Settings_SetMaxFps(settings, 30);
    Settings_LimitFpsOnPhone(settings);
    CHECK(Settings_GetMaxFps(settings) == 30);
    set_as_script(settings, host, RS_CS2_DEVICEOPTION_FPS_CAP, 999); /* "Unlimited" */
    Settings_LimitFpsOnPhone(settings);
    CHECK(Settings_GetMaxFps(settings) == 0);

    /* The command line's renderer holds until the player chooses one. */
    set_as_script(settings, host, RS_CS2_DEVICEOPTION_RENDERER, 5);
    CHECK(Settings_GetRendererChoice(settings, false) == 5);
    CHECK(Settings_GetRendererChoice(settings, true) == 0);
    Settings_ChooseRenderer(settings, 12);
    CHECK(Settings_GetRendererChoice(settings, true) == 12);

    CHECK(Settings_IsWorkerThreadAllowed(settings));
    (void)takes_change(settings, SETTINGS_WORKER_THREAD);
    set_as_script(settings, host, RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF, 1);
    CHECK(takes_change(settings, SETTINGS_WORKER_THREAD));
    CHECK(!Settings_IsWorkerThreadAllowed(settings));
    Settings_Free(settings);
    free(host);
    OK("the picture, the frame rate, the renderer, the background thread");
}

static void
test_window(void)
{
    struct RS_CS2Host* const host = new_host();
    struct Settings* const settings = new_settings(host);
    int layout;

    Settings_ChooseStartWindowMode(
        settings, &(struct WindowModeSources){ .given_mode = CS2VM_WINDOW_MODE_FIXED });
    CHECK(Settings_IsWindowFixed(settings));
    CHECK(Settings_GetDefaultWindowMode(settings) == CS2VM_WINDOW_MODE_FIXED);
    Settings_ChooseStartWindowMode(settings, &(struct WindowModeSources){ .is_mobile = true });
    CHECK(!Settings_IsWindowFixed(settings));
    Settings_ChooseStartWindowMode(
        settings,
        &(struct WindowModeSources){
            .is_mobile = true, .given_mode = CS2VM_WINDOW_MODE_RESIZABLE, .has_one_size = true });
    CHECK(Settings_IsWindowFixed(settings));

    CHECK(!Settings_TakeLayoutChoice(settings, &layout));
    Settings_NoteLayoutScript(settings, LAYOUT_SCRIPT - 1, 2);
    Settings_NoteLayoutScript(settings, LAYOUT_SCRIPT, 3);
    CHECK(!Settings_TakeLayoutChoice(settings, &layout));
    Settings_NoteLayoutScript(settings, LAYOUT_SCRIPT, 2);
    CHECK(Settings_TakeLayoutChoice(settings, &layout) && layout == 2);
    CHECK(!Settings_TakeLayoutChoice(settings, &layout));

    /* A machine that is too slow. */
    Settings_SetWindowMode(settings, CS2VM_WINDOW_MODE_RESIZABLE);
    CHECK(Settings_SetDisplayOption(settings, DISPLAY_MAX_WIDTH, 1600));
    Settings_LockPictureSize(settings, 765, 503);
    CHECK(Settings_IsWindowFixed(settings));
    CHECK(Settings_GetDisplayOption(settings, DISPLAY_MAX_WIDTH) == 765);
    CHECK(Settings_GetDisplayOption(settings, DISPLAY_MAX_HEIGHT) == 503);
    CHECK(Settings_TakeLayoutChoice(settings, &layout) && layout == 0);
    CHECK(!Settings_SetDisplayOption(settings, DISPLAY_MAX_HEIGHT, 1000));
    CHECK(Settings_GetDisplayOption(settings, DISPLAY_MAX_HEIGHT) == 503);
    CHECK(Settings_SetDisplayOption(settings, DISPLAY_INTERFACE_PERCENT, 150)); /* it is free */
    Settings_NoteLayoutScript(settings, LAYOUT_SCRIPT, 2);
    CHECK(!Settings_TakeLayoutChoice(settings, &layout));
    CHECK(!Settings_TakeRefusedWindowMode(settings));
    host->window_mode_refused = true; /* v3's SETWINDOWMODE */
    CHECK(Settings_TakeRefusedWindowMode(settings) && !Settings_TakeRefusedWindowMode(settings));
    Settings_SetLockedOption(settings, Settings_GetDisplayOptionNumber(DISPLAY_MAX_HEIGHT), 700);
    CHECK(Settings_GetDisplayOption(settings, DISPLAY_MAX_HEIGHT) == 700);
    Settings_UnlockPictureSize(settings);
    CHECK(Settings_SetDisplayOption(settings, DISPLAY_MAX_HEIGHT, 1000));
    Settings_NoteLayoutScript(settings, LAYOUT_SCRIPT, 2);
    CHECK(Settings_TakeLayoutChoice(settings, &layout));
    Settings_Free(settings);
    free(host);
    OK("the window's mode at the start, the choice of a gameframe, and a slow machine's lock");
}

static void
test_panel(void)
{
    struct RS_CS2Host* const host = new_host();
    struct Settings* const settings = new_settings(host);
    int row;
    int value;

    CHECK(!Settings_TakePressedRow(settings, &row, &value));
    CHECK(!Settings_TakeColourRequest(settings) && !Settings_TakeNumberRequest(settings));
    for( int i = 0; i < 3; i++ ) /* the interface's size, the layout, a button */
    {
        host->settings_action_id[i] = (int const[]){ 79, 12, 343 }[i];
        host->settings_action_value[i] = (int const[]){ 150, 2, -1 }[i];
    }
    host->settings_action_count = 3;
    CHECK(Settings_TakePressedRow(settings, &row, &value) && row == 79 && value == 150);
    CHECK(Settings_TakePressedRow(settings, &row, &value) && row == 12 && value == 2);
    CHECK(Settings_TakePressedRow(settings, &row, &value) && row == 343 && value == -1);
    CHECK(!Settings_TakePressedRow(settings, &row, &value));
    host->settings_colour_request.colour = 0x00ffff;
    host->settings_colour_pending = true;
    CHECK(Settings_TakeColourRequest(settings)->colour == 0x00ffff);
    CHECK(!Settings_TakeColourRequest(settings));
    host->settings_number_request.value = 20000;
    host->settings_number_pending = true;
    CHECK(Settings_TakeNumberRequest(settings)->value == 20000);
    CHECK(!Settings_TakeNumberRequest(settings));
    Settings_Free(settings);
    free(host);
    OK("the rows of \"All settings\", in their order and once");
}

/* How many steps from `step` on it takes until the file is to be written. */
static int
count_steps_to_save(
    struct Settings* settings,
    uint64_t step)
{
    for( int i = 0; i < 1000; i++ )
        if( Settings_IsSaveDue(settings, step + (uint64_t)i) )
            return i;
    return -1;
}

static void
test_saved(void)
{
    static char const text[] =
        "[preferences]\nversion=1\ndefault_window_mode=1\n\n[game_options]\n7=12\n\n"
        "[device_options]\n6=85\n19=55\n27=150\n36=12\n";
    struct RS_CS2Host* host = new_host();
    struct Settings* settings = new_settings(host);
    void* written;
    int size;

    CHECK(RS_Prefs_Decode(Settings_GetSavedRows(settings), text, (int)strlen(text)));
    Settings_ApplySavedRows(settings);
    CHECK(takes_change(settings, SETTINGS_VOLUMES));
    CHECK(Settings_GetBrightness(settings) == 85);
    CHECK(Settings_GetVolume(settings, VOLUME_MUSIC) == 12);
    CHECK(Settings_GetVolume(settings, VOLUME_MASTER) == 55);
    CHECK(Settings_GetDisplayOption(settings, DISPLAY_INTERFACE_PERCENT) == 150);
    CHECK(Settings_GetRendererChoice(settings, false) == 12);
    CHECK(Settings_IsWindowFixed(settings));

    /* What the client chooses at its start is not the player's. */
    Settings_SetWindowMode(settings, CS2VM_WINDOW_MODE_RESIZABLE);
    Settings_StartSaving(settings);
    CHECK(count_steps_to_save(settings, 1) == -1);
    CHECK(!Settings_TakeUnsavedChange(settings));

    Settings_SetVolume(settings, VOLUME_MUSIC, 13);
    CHECK(count_steps_to_save(settings, 2000) == APP_PREFS_SAVE_SETTLE_TICKS);
    CHECK(count_steps_to_save(settings, 3000) == -1);
    /* Back to what it was before anybody looked. */
    Settings_SetVolume(settings, VOLUME_MUSIC, 50);
    Settings_SetVolume(settings, VOLUME_MUSIC, 13);
    CHECK(count_steps_to_save(settings, 4000) == -1);
    set_as_script(settings, host, RS_CS2_DEVICEOPTION_DRAW_DISTANCE, 77);
    CHECK(Settings_TakeUnsavedChange(settings));
    CHECK(!Settings_TakeUnsavedChange(settings));
    host->default_window_mode = CS2VM_WINDOW_MODE_RESIZABLE; /* v3's SETDEFAULTWINDOWMODE */
    host->default_window_mode_from_script = true;
    Settings_NoteScriptRequest(settings, CS2VM_HOST_REQUEST_SETDEFAULTWINDOWMODE);
    CHECK(Settings_TakeUnsavedChange(settings));

    CHECK(RS_Prefs_Encode(Settings_GetSavedRows(settings), &written, &size));
    Settings_Free(settings);
    free(host);
    host = new_host();
    settings = new_settings(host);
    CHECK(RS_Prefs_Decode(Settings_GetSavedRows(settings), written, size));
    Settings_ApplySavedRows(settings);
    CHECK(Settings_GetVolume(settings, VOLUME_MUSIC) == 13);
    CHECK(Settings_GetVolume(settings, VOLUME_MASTER) == 55);
    CHECK(Settings_GetDrawDistance(settings) == 77);
    CHECK(Settings_GetBrightness(settings) == 85);
    CHECK(!Settings_IsWindowFixed(settings));
    ToriMem_Free(ToriMem_Process(), written);
    Settings_Free(settings);
    free(host);
    OK("a file of v3's: read, changed, due half a second after the last change, and read again");
}

int
main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    ToriMem_Init();
    test_same_limits_as_v3();
    test_volumes();
    test_brightness();
    test_picture();
    test_window();
    test_panel();
    test_saved();
    printf("settings_alone_test: PASS\n");
    return 0;
}

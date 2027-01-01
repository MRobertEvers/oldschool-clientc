/*
 * The settings of this machine: `make -C v4 test-settings`. The game as it is, up to the title,
 * with a file of the test's own.
 */
#include "game/core.h"
#include "game/device_lock.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/rs_highlight.h"
#include "game/rs_prefs.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/torirs_control.h"
#include "platform/platform_x_io.h"
#include "playerdata/variables.h"
#include "revision/revision.h"
#include "scripts/scripts.h"
#include "settings/settings.h"
#include "test/run_frame.h"
#include "test/script_option.h"
#include "toridraw_brightness.h"
#include <sys/stat.h>
#include <sys/wait.h>

#include <rscache.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MANIFEST "manifests/manifest_osrs243_replay.ini"
#define CACHE "cache.osrs243"
#define SETTLES APP_PREFS_SAVE_SETTLE_TICKS

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

static struct PlatformX_IO* g_px;
static struct GameCore* g_core;
static char g_file[300];
static int g_writes;
static int g_frame;

static void
service_io(
    void* user,
    struct ToriRS_IODoor* door)
{
    for( int i = 0; i < door->active_count; i++ )
        g_writes += door->active[i]->kind == TORIRS_IOK_FILE_WRITE;
    PlatformX_IO_Process(g_px, door);
}

static IoServer g_serves = service_io;

static uint64_t
no_clock(void* user)
{
    CHECK(!"a frame-locked run reads no clock");
    return 0;
}

static struct GameHost g_host = { .now_us = no_clock };

static void
frames(int count)
{
    for( ; count > 0; count-- )
    {
        uint64_t const at = 1 + (uint64_t)g_frame++ * 20000;

        run_frame(g_core, at, at + 20000);
    }
}

static struct Revision* g_revision;
/* What the page of a browser says before the start. 0: nothing. */
static int g_device_score_tenths;
static int g_chosen_max_fps;
static int g_chosen_renderer;

static struct Settings*
start(char const* recorded)
{
    struct GameConfig config = {
        .canvas_width = 1066,
        .canvas_height = 523,
        .frame_locked = true,
        .settings = g_file,
        .is_recording = recorded != NULL,
        .device_score_tenths = g_device_score_tenths,
        .chosen_max_fps = g_chosen_max_fps,
        .chosen_renderer = g_chosen_renderer,
    };

    g_revision = Revision_Load(
        (struct RevisionSource){ .manifest_path = MANIFEST, .recorded_protocol = recorded });
    config.revision = g_revision;
    g_writes = 0;
    g_core = GameCore_New(&config, &g_host);
    for( int i = 0; i < 2000 && g_core->starting; i++ )
        frames(1);
    CHECK(!g_core->starting);
    return g_core->settings;
}

static void
stop(void)
{
    free_game(g_core);
    Revision_Free(g_revision);
    g_core = NULL;
}

/* The file as v3 reads it. False: there is none. */
static bool
read_file(struct RS_Prefs* out)
{
    static char text[65536];
    FILE* const file = fopen(g_file, "rb");
    size_t size;

    if( !file )
        return false;
    size = fread(text, 1, sizeof(text), file);
    fclose(file);
    CHECK(RS_Prefs_Decode(out, text, (int)size));
    return true;
}

/* As the slider's script does. */
static void
set_music(int volume)
{
    set_option_as_script(g_core, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_MUSIC_VOLUME, volume);
}

static void
test_kept(void)
{
    static struct RS_Prefs is;
    struct Settings* settings = start(NULL);

    /* A client that is new has nothing to say. */
    frames(SETTLES * 3);
    CHECK(g_writes == 0);
    CHECK(!read_file(&is));

    /* A slider that is drawn. */
    for( int i = 1; i <= 60; i++ )
    {
        set_music(i);
        frames(1);
    }
    frames(SETTLES - 1);
    CHECK(g_writes == 0);
    frames(2);
    CHECK(g_writes == 1);
    CHECK(read_file(&is));
    CHECK(is.options[RS_CS2_OPTION_GAME][RS_CS2_GAMEOPTION_MUSIC_VOLUME] == 60);
    frames(SETTLES * 3);
    CHECK(g_writes == 1);

    /* The brightness is that of the picture at once. */
    CHECK(ToriDraw_IsBrightnessDefault());
    set_option_as_script(g_core, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_BRIGHTNESS, 100);
    CHECK(ToriDraw_GetBrightness() == 100);

    /* What was set in the last moment. */
    set_option_as_script(g_core, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_DRAW_DISTANCE, 77);
    g_core->cs2->default_window_mode = 1; /* as SETDEFAULTWINDOWMODE does */
    g_core->cs2->default_window_mode_from_script = true;
    Settings_NoteScriptRequest(settings, CS2VM_HOST_REQUEST_SETDEFAULTWINDOWMODE);
    stop();
    CHECK(g_writes == 2);
    CHECK(ToriDraw_IsBrightnessDefault());

    settings = start(NULL);
    CHECK(ToriDraw_GetBrightness() == 100); /* from the first picture of the game on */
    set_option_as_script(g_core, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_BRIGHTNESS, 40);
    CHECK(Settings_GetVolume(settings, VOLUME_MUSIC) == 60);
    CHECK(Settings_GetDrawDistance(settings) == 77);
    CHECK(Settings_GetWindowMode(settings) == 1 && Settings_GetDefaultWindowMode(settings) == 1);
    /* The slider is where the volume is. */
    CHECK(PlayerData_GetVarp(g_core->player_data, RS_CS2_VARP_MUSIC_VOLUME) == 60);
    frames(SETTLES * 3);
    stop();
    CHECK(g_writes == 1); /* the brightness */
    printf("ok   settings: one write for a slider, one at the end; all there at the next start\n");
}

/* With what v4 has not yet. */
static void
test_of_v3(void)
{
    static struct RS_Prefs is;
    FILE* const file = fopen(g_file, "w");
    struct Settings* settings;

    CHECK(file);
    fprintf(
        file,
        "[preferences]\nversion=1\n\n[game_options]\n7=12\n\n[device_options]\n%d=150\n%d=22\n",
        RS_CS2_DEVICEOPTION_UI_SCALE,
        RS_CS2_DEVICEOPTION_RENDERER);
    fclose(file);
    settings = start(NULL);
    CHECK(Settings_GetVolume(settings, VOLUME_MUSIC) == 12);
    CHECK(Settings_GetDisplayOption(settings, DISPLAY_INTERFACE_PERCENT) == 150);
    CHECK(Settings_GetRendererChoice(settings, false) == 22);
    set_music(13);
    stop();
    CHECK(read_file(&is));
    CHECK(is.options[RS_CS2_OPTION_GAME][RS_CS2_GAMEOPTION_MUSIC_VOLUME] == 13);
    CHECK(is.options[RS_CS2_OPTION_DEVICE][RS_CS2_DEVICEOPTION_UI_SCALE] == 150);
    CHECK(is.options[RS_CS2_OPTION_DEVICE][RS_CS2_DEVICEOPTION_RENDERER] == 22);
    printf("ok   v3's file: read, and written with what v4 does not use\n");
}

static void
test_recording(void)
{
    struct Settings* const settings = start("osrs243");

    CHECK(Settings_GetVolume(settings, VOLUME_MUSIC) == 13);
    set_music(99);
    frames(SETTLES * 3);
    stop();
    CHECK(g_writes == 0);
    printf("ok   what a recording sets is not written\n");
}

/* Killed at any moment while it writes: the file is an old one or a new one, whole. */
static void
test_killed(void)
{
    enum
    {
        ROUNDS = 40
    };
    static struct RS_Prefs prefs;
    static struct RS_Prefs is;
    int seen[2] = { 0, 0 };

    RS_Prefs_Defaults(&prefs);
    for( int round = 0; round < ROUNDS; round++ )
    {
        pid_t const child = fork();

        CHECK(child >= 0);
        if( child == 0 )
            for( int i = 0;; i++ )
            {
                struct ToriRS_IOItem item = { .kind = TORIRS_IOK_FILE_WRITE };
                void* data;

                /* All the options, or one: a file cut short would be another. */
                for( int id = 0; id < RS_CS2_OPTION_MAX; id++ )
                    prefs.options[RS_CS2_OPTION_DEVICE][id] = i % 2 ? 1234 : 0;
                prefs.options[RS_CS2_OPTION_DEVICE][39] = 4321;
                CHECK(RS_Prefs_Encode(&prefs, &data, &item.data_size));
                item.data = data;
                snprintf(item.u.file.path, sizeof(item.u.file.path), "%s", g_file);
                CHECK(PlatformX_IO_LoadItem(g_px, &item) == 0);
                ToriMem_Free(ToriMem_Process(), data);
            }
        usleep(2000 + round * 137);
        CHECK(kill(child, SIGKILL) == 0);
        CHECK(waitpid(child, NULL, 0) == child);
        CHECK(read_file(&is));
        if( round == 0 && is.options[RS_CS2_OPTION_DEVICE][39] != 4321 )
            continue; /* it had not come to its first */
        CHECK(is.options[RS_CS2_OPTION_DEVICE][39] == 4321);
        CHECK(is.options[RS_CS2_OPTION_DEVICE][14] == is.options[RS_CS2_OPTION_DEVICE][3]);
        seen[is.options[RS_CS2_OPTION_DEVICE][14] == 1234]++;
    }
    CHECK(seen[0] > 0 && seen[1] > 0);
    printf("ok   killed %d times while it wrote: always a whole file\n", ROUNDS);
}

/* "Clear your highlighted tiles", and the same for npcs. */
static void
test_clear_buttons(void)
{
    enum
    {
        NPC = 3106,
        COORD = 3222 << 14 | 3218
    };
    struct Settings const* const settings = start(NULL);
    struct RS_CS2Host* const host = g_core->cs2;
    struct RS_HighlightState* const marks = &host->tables->highlight;
    struct RevConfigRefs const* const refs = &g_core->revision->refs;
    int const group = RS_HIGHLIGHT_GROUP_TILE_MARKERS;

    CHECK(Settings_AreInUse(settings));
    CHECK(group == RS_HIGHLIGHT_GROUP_NPC_TAGS);
    RS_HighlightSetup(marks, RS_HIGHLIGHT_TILE, group, 1, 1, 1, 1);
    RS_HighlightSetup(marks, RS_HIGHLIGHT_NPC, group, 1, 1, 1, 1);
    CHECK(RS_HighlightOn(marks, RS_HIGHLIGHT_TILE, group, COORD, COORD, 0));
    CHECK(RS_HighlightOn(marks, RS_HIGHLIGHT_NPC, group, NPC, 0, 0));
    host->settings_action_id[0] = RevConfigRefs_Get(refs, "setting", "clear_tile_markers");
    CHECK(host->settings_action_id[0] >= 0);
    host->settings_action_count = 1;
    frames(1);
    CHECK(!RS_HighlightGet(marks, RS_HIGHLIGHT_TILE, group, COORD, COORD));
    CHECK(RS_HighlightGet(marks, RS_HIGHLIGHT_NPC, group, NPC, 0));
    host->settings_action_id[0] = RevConfigRefs_Get(refs, "setting", "clear_npc_tags");
    host->settings_action_count = 1;
    frames(1);
    CHECK(!RS_HighlightGet(marks, RS_HIGHLIGHT_NPC, group, NPC, 0));
    stop();
    printf("ok   the settings' two buttons: the tiles' marks go, then the npcs'\n");
}

/* The frame of our own server says it, as it comes out of its packet. */
static void
apply_policy(bool locked)
{
    uint8_t payload[TORIRS_CONTROL_DEVICE_POLICY_BYTES];
    struct TorirsControlFrame frame = { .type = TORIRS_CONTROL_DEVICE_POLICY, .payload = payload };

    frame.length =
        torirs_control_device_policy_encode(locked, locked ? 765 : 0, locked ? 503 : 0, payload);
    CHECK(GameCore_HandleDeviceLockFrame(g_core, &frame));
}

static void
test_device_check(void)
{
    static struct RS_Prefs is;
    uint8_t payload[TORIRS_CONTROL_SETTING_VERDICT_BYTES];
    struct TorirsControlFrame verdict = { .type = TORIRS_CONTROL_SETTING_VERDICT,
                                          .payload = payload };
    struct Settings* settings;

    (void)unlink(g_file);
    g_chosen_max_fps = 30;
    g_chosen_renderer = 9;
    settings = start(NULL);
    CHECK(Settings_GetMaxFps(settings) == 30);
    CHECK(Settings_GetRendererChoice(settings, true) == 9);
    CHECK(!Settings_IsWindowFixed(settings));
    frames(SETTLES + 2);
    CHECK(g_writes == 1);
    stop();
    g_chosen_max_fps = g_chosen_renderer = 0;
    settings = start(NULL);
    CHECK(Settings_GetMaxFps(settings) == 30);
    CHECK(Settings_GetRendererChoice(settings, false) == 9);
    stop();
    printf("ok   what was chosen before the start is kept\n");

    g_device_score_tenths = 49;
    settings = start(NULL);
    CHECK(Settings_IsWindowFixed(settings)); /* before any server has said so */
    CHECK(Settings_GetDisplayOption(settings, DISPLAY_MAX_WIDTH) == 765);
    CHECK(!Settings_SetDisplayOption(settings, DISPLAY_MAX_WIDTH, 1920));
    GameCore_RequestLockedOption(g_core, DISPLAY_MAX_WIDTH, 1920); /* nobody is there to ask */
    g_core->cs2->window_mode_refused = true; /* a script wanted another window */
    frames(1);
    CHECK(!g_core->cs2->window_mode_refused); /* the chat has it */
    apply_policy(false);
    CHECK(Settings_SetDisplayOption(settings, DISPLAY_MAX_WIDTH, 1920));
    apply_policy(true);
    CHECK(Settings_GetDisplayOption(settings, DISPLAY_MAX_WIDTH) == 765);
    verdict.length =
        torirs_control_setting_verdict_encode(RS_CS2_DEVICEOPTION_MAX_PIXEL_WIDTH, 700, 0, payload);
    CHECK(GameCore_HandleDeviceLockFrame(g_core, &verdict));
    CHECK(Settings_GetDisplayOption(settings, DISPLAY_MAX_WIDTH) == 765);
    verdict.length =
        torirs_control_setting_verdict_encode(RS_CS2_DEVICEOPTION_MAX_PIXEL_WIDTH, 700, 1, payload);
    CHECK(GameCore_HandleDeviceLockFrame(g_core, &verdict));
    CHECK(Settings_GetDisplayOption(settings, DISPLAY_MAX_WIDTH) == 700);
    stop();
    CHECK(read_file(&is));
    CHECK(is.options[RS_CS2_OPTION_DEVICE][RS_CS2_DEVICEOPTION_MAX_PIXEL_HEIGHT] == 503);
    printf("ok   a machine that is too slow: the fixed window, until the server says otherwise\n");
}

/* As the row "Mark tile" does, clientscript 4762, of a tile of Lumbridge's yard. */
static struct RS_HighlightState*
get_highlights(void)
{
    return &g_core->cs2->tables->highlight;
}

static bool
is_yard_marked(void)
{
    return RS_HighlightGet(
        get_highlights(),
        RS_HIGHLIGHT_TILE,
        RS_HIGHLIGHT_GROUP_TILE_MARKERS,
        -1,
        RS_HIGHLIGHT_COORD(0, 3222, 3218));
}

static void
set_yard_marked(bool is_marked)
{
    int const group = RS_HIGHLIGHT_GROUP_TILE_MARKERS;
    int const yard = RS_HIGHLIGHT_COORD(0, 3222, 3218);

    RS_HighlightSetup(get_highlights(), RS_HIGHLIGHT_TILE, group, 0x00ff00, 2, 50, 90);
    if( is_marked )
        CHECK(RS_HighlightOn(get_highlights(), RS_HIGHLIGHT_TILE, group, -1, yard, 1));
    else
        RS_HighlightOff(get_highlights(), RS_HIGHLIGHT_TILE, group, -1, yard);
}

static void
test_marked_tiles(void)
{
    g_device_score_tenths = 0;
    (void)unlink(g_file);
    start(NULL);
    CHECK(!is_yard_marked());
    set_yard_marked(true);
    frames(SETTLES / 2);
    CHECK(g_writes == 0);
    frames(SETTLES);
    CHECK(g_writes == 1);
    stop();
    CHECK(g_writes == 1);

    start(NULL);
    CHECK(is_yard_marked());
    frames(SETTLES * 3);
    CHECK(g_writes == 0);
    set_yard_marked(false); /* in the last moment */
    stop();
    CHECK(g_writes == 1);

    start("osrs243"); /* what a recording's player marks is not this one's */
    CHECK(!is_yard_marked());
    set_yard_marked(true);
    stop();
    CHECK(g_writes == 0);
    start(NULL);
    CHECK(!is_yard_marked());
    stop();
    printf("ok   a marked tile is there at the next start, one that is unmarked is not\n");
}

int
main(void)
{
    struct RSCache const profile =
        RSCache_ProfileForIdentity(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 243, 0);
    struct RSCache_Dat2Disk* disk;
    char temporary[310];
    char folder[250];

    setvbuf(stdout, NULL, _IONBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    disk = RSCache_Dat2DiskNewFromDirectoryLazyTables(CACHE);
    CHECK(disk);
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(g_px, disk);
    PlatformX_IO_InitConfigPath(g_px, "config");
    PlatformX_IO_InitScriptPath(g_px, "script");
    snprintf(folder, sizeof(folder), "%s/v4_settings_%d", getenv("TMPDIR"), (int)getpid());
    CHECK(mkdir(folder, 0700) == 0);
    snprintf(g_file, sizeof(g_file), "%s/preferences.ini", folder);
    snprintf(temporary, sizeof(temporary), "%s.tmp", g_file);
    (void)unlink(g_file);

    test_kept();
    test_clear_buttons();
    test_of_v3();
    test_recording();
    test_killed();
    test_device_check();
    test_marked_tiles();

    (void)unlink(temporary);
    (void)unlink(g_file);
    snprintf(temporary, sizeof(temporary), "%s/marked_tiles.ini", folder);
    CHECK(unlink(temporary) == 0);
    CHECK(rmdir(folder) == 0);
    PlatformX_IO_Free(g_px);
    RSCache_Dat2DiskFree(disk);
    printf("settings_test: PASS\n");
    return 0;
}

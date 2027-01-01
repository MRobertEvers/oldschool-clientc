#include "platform/config.h"

#include "game/protocol_table.h"
#include "game/rs_accounts.h"
#include "game/rs_cs2_host.h"
#include "game/rs_prefs.h"
#include "mem/torirs_mem.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rsprox_recording.h"
#include "net/system_random.h"
#include "platform/renderer_run.h"
#include "plugin/plugin_boot_config.h"
#include "plugin/task_plugin_io.h"
#include "revision/revision.h"
#include "ui/canvas_scale.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char const k_usage[] =
    "torirs4 --manifest <boot.ini> [--replay <recording.bin>] [--window WxH] [--renderer "
    "gl3|gles3|d3d9|soft|null]\n"
    "        [--user NAME [--password TEXT | --resume KEY]] [--unlocked] [--frames N] "
    "[--present-bmp "
    "PATH[@FRAME]]\n"
    "        [--digest] [--replay-from TICK] [--turn-camera]\n"
    "        [--worker 0|1] [--slower N] [--seconds N] [--zoom N] [--play INPUT [--sent FILE]]\n"
    "        [--mobile WxH@D[,L,T,R,B]] [--fingers FILE] [--low-memory] [--show]\n"
    "        [--agent-port N [--agent-port-file FILE]]\n"
    "  --show           a recording, or a run that ends by itself, is neither seen nor heard "
    "without this\n"
    "  --resume         goes on with NAME's session of an earlier run, by the key that this one "
    "kept; "
    "no password\n"
    "  --unlocked       one step of the game a frame, as fast as the machine goes\n"
    "  --frames N       stop after N\n"
    "  --present-bmp    what is on the screen after that frame (at the end, if none is named)\n"
    "  --replay-from    of a replay: quickly up to that server tick, and by the clock from there\n"
    "  --seconds        stop after N seconds by the clock\n"
    "  --zoom           how far back the camera sits (600; far out: 2160)\n"
    "  --worker         0: all is done on the game's own thread\n"
    "  --low-memory     low memory mode, as the player's own switch (TORIRS_LOW_MEMORY=1)\n"
    "  --fps            at most so many pictures a second, whatever the settings say (50: no cap)\n"
    "  --slower         as on a machine that is N times slower: the client's clock runs N times "
    "faster\n"
    "  --play           what a player did and his server sent, as v3 recorded it "
    "(TORIRS_CMD_RECORD);\n"
    "                   --sent gets what this client sends; --play-phase: 0..19 ms that v3's clock "
    "was "
    "into a step;\n"
    "                   --live: only what the player did, with a real server\n"
    "  --mobile         as on a phone with a glass of WxH pixels, D of them a point; L,T,R,B at "
    "its\n"
    "                   edges are not to be used. The mouse is a finger\n"
    "  --fingers        made-up ones (platform/touch.h)\n"
    "  --agent-port N   a program on this machine plays it over 127.0.0.1:N "
    "(platform/agent_port.h). "
    "0: any;\n"
    "                   --agent-port-file gets the number\n"
    "  --turn-camera    all the time, as if its key were held\n"
    "  --digest         of a replay: the state after every server tick, for v4/tools/compare.py; "
    "--unlocked\n"
    "  --digest-by-clock  the same without --unlocked: with the background thread "
    "(v4/tools/by_clock.py)\n";

/* The whole of a file of settings, and a 0 behind it. For ToriMem_Free. NULL: there is none. */
static char*
read_text_file(
    char const* path,
    int* size)
{
    enum
    {
        MOST = 64 * 1024
    };
    FILE* const file = path ? fopen(path, "rb") : NULL;
    char* text;

    *size = 0;
    if( !file )
        return NULL;
    text = ToriMem_Alloc(ToriMem_Process(), MOST + 1);
    assert(text);
    *size = (int)fread(text, 1, MOST, file);
    text[*size] = '\0';
    fclose(file);
    text = ToriMem_Realloc(ToriMem_Process(), text, (size_t)*size + 1); /* the plugins' stays */
    assert(text);
    return text;
}

int
PlatformConfig_ReadSavedOption(int option)
{
    struct RS_Prefs* const saved = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*saved));
    int size;
    char* const text = read_text_file(RS_Prefs_Path(), &size);
    int value;

    assert(saved);
    (void)RS_Prefs_Decode(saved, text ? text : "", size); /* of nothing: the defaults */
    value = saved->options[RS_CS2_OPTION_DEVICE][option];
    ToriMem_Free(ToriMem_Process(), saved);
    ToriMem_Free(ToriMem_Process(), text);
    return value;
}

static bool
read_window(
    char const* text,
    struct GameConfig* game)
{
    return sscanf(text, "%dx%d", &game->canvas_width, &game->canvas_height) == 2 &&
           game->canvas_width >= APP_CANVAS_MIN_W && game->canvas_height >= APP_CANVAS_MIN_H;
}

static bool
read_mobile(
    char const* text,
    struct PlatformConfig* config)
{
    struct GameConfig* const game = &config->game;
    struct ToriRS_CmdSafeArea* const safe = &config->mobile.safe_area;
    int density = 0;
    int const read = sscanf(
        text,
        "%dx%d@%d,%d,%d,%d,%d",
        &game->canvas_width,
        &game->canvas_height,
        &density,
        &safe->left,
        &safe->top,
        &safe->right,
        &safe->bottom);

    safe->width = game->canvas_width;
    safe->height = game->canvas_height;
    config->mobile.density_percent = density * 100;
    return (read == 3 || read == 7) && game->canvas_width > 0 && game->canvas_height > 0 &&
           density >= 1 && density <= 4;
}

static bool
read_count(
    char const* text,
    uint64_t* out)
{
    char* end = NULL;

    *out = strtoull(text, &end, 10);
    return end != text && *end == '\0' && *out > 0;
}

static bool
read_bmp(
    char const* text,
    struct PlatformConfig* config)
{
    char const* const at = strrchr(text, '@');
    size_t const length = at ? (size_t)(at - text) : strlen(text);

    if( length == 0 || length >= sizeof(config->bmp_path) )
        return false;
    memcpy(config->bmp_path, text, length);
    config->bmp_path[length] = '\0';
    return !at || read_count(at + 1, &config->bmp_frame);
}

/* It speaks its own protocol, a phone's being another than the desktop's, and names the types of
 * its own revision's cache: `from` is told both. */
static bool
open_recording(
    struct PlatformConfig* config,
    char const* path,
    struct RevisionSource* from)
{
    struct RsproxRecording* const recording =
        ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*recording));
    char why[256] = "";

    assert(recording);
    config->recording = recording;
    if( RsproxRecording_OpenFile(recording, path, why, sizeof(why)) != 0 )
    {
        fprintf(stderr, "torirs4: %s: %s\n", path, why);
        return false;
    }
    from->recorded_protocol = RsproxRecording_RevName(recording);
    from->recorded_revision = recording->revision;
    if( !from->recorded_protocol )
        fprintf(
            stderr,
            "torirs4: %s is of revision %d, which nothing here reads\n",
            path,
            recording->revision);
    return from->recorded_protocol != NULL;
}

/* Once the revision is there: its packets are looked through. */
static bool
apply_recording(
    struct PlatformConfig* config,
    char const* path)
{
    struct RsproxRecording* const recording = config->recording;
    struct GameProtoRevTable const* const rev = RsproxRecording_Rev(recording);
    char why[256] = "";

    if( RsproxRecording_Index(recording, rev, why, sizeof(why)) != 0 )
    {
        fprintf(stderr, "torirs4: %s: %s\n", path, why);
        return false;
    }
    config->game.is_recording = true;
    config->game.recorded_client_type = recording->client_type;
    config->game.recorded_on_mobile = RsproxRecording_Mobile(recording) ? 1 : -1;
    if( !RsproxRecording_Mobile(recording) ) /* a phone's is always resizable */
        config->game.recorded_window_mode = RsproxRecording_WindowModeBefore(recording, rev, 0);
    config->game.user = "replay";
    config->game.password = "replay";
    config->game.session_key = NULL;
    return true;
}

/* A run that nobody is to see or hear. `is_check`: it plays a recording or ends by itself, so it is
 * a program's and not a player's, and stays out of the way of whoever sits at this machine without
 * being told. The variables, for SDL and v3's window read them. On a phone the app is the
 * screen. */
static void
read_visibility(
    struct PlatformConfig* config,
    bool is_check)
{
#ifndef __ANDROID__
    if( is_check )
    {
        setenv("TORIRS_WINDOW_HIDDEN", "1", 0);
        setenv("SDL_AUDIODRIVER", "dummy", 0);
    }
#endif
    char const* const driver = getenv("SDL_VIDEODRIVER");
    char const* const hidden = getenv("TORIRS_WINDOW_HIDDEN");
    char const* const heard = getenv("TORIRS_HEADLESS_AUDIO");

    config->no_screen =
        driver && (strcmp(driver, "dummy") == 0 || strcmp(driver, "offscreen") == 0);
    config->hidden = config->no_screen || (hidden && hidden[0] == '1');
    if( config->hidden )
        setenv("TORIRS_WIN32_HIDDEN", "1", 0); /* v3's window for Windows knows it by this name */
    config->silent = heard ? heard[0] != '1' : config->hidden || config->game.frame_locked;
}

/* Of [client:args], which is v3's command line, the one argument that is v4's. */
static char const*
find_report_address(struct BootManifest const* manifest)
{
    for( int i = 0; i + 1 < manifest->client_arg_count; i++ )
        if( strcmp(manifest->client_args[i], "--report-to") == 0 )
            return manifest->client_args[i + 1];
    return NULL;
}

static int
read_env_number(char const* variable)
{
    char const* const text = getenv(variable);

    return text ? atoi(text) : 0;
}

/* "C:/..." is Windows'. */
static bool
is_absolute_path(char const* path)
{
    return path[0] == '/' || path[0] == '\\' || (path[0] && path[1] == ':');
}

/* What v3 reads `plugins=none` as (APP_PLUGINS_NONE, app.h). */
#define MANIFEST_NO_PLUGINS (-2)

/* `recorded`: what was played once is watched again. The person at this machine has settings of his
 * own in the working folder, with plugins on that take pictures: a run that only looks takes
 * neither them nor his folder, unless it is told to.
 *
 * As v3: TORIRS_PLUGINS, else the manifest's plugins=. That none is switched on by itself is the
 * settings' affair. */
static void
choose_plugin_settings(
    struct PlatformConfig* config,
    bool recorded)
{
    struct PluginBootConfig decided = { 0 };
    int const said = config->revision->manifest.plugins;
    char const* path = PluginPrefs_Path();
    char const* const asked = getenv("TORIRS_PLUGINS");
    char const* const window = getenv("TORIRS_CHROME_EXECUTOR");
    size_t length;
    int size;

    PluginBootConfig_Decide(
        &decided, said == MANIFEST_NO_PLUGINS, said >= 0, recorded && !asked ? "0" : asked, 0);
    if( recorded && !getenv("TORIRS_PLUGIN_PREFS") )
        path = NULL;
    config->game.plugins = decided.none           ? GAME_PLUGINS_NONE
                           : decided.user_plugins ? GAME_PLUGINS_ALL
                                                  : GAME_PLUGINS_CLIENT_ONLY;
    config->game.has_plugin_manifest = getenv("TORIRS_PLUGIN_MANIFEST") != NULL;
    /* As in v3: another than "native" is none. What is played again keeps the canvas that it had.
     */
    config->plugin_window = config->game.plugins == GAME_PLUGINS_ALL &&
                            (window && window[0] ? strcmp(window, "native") == 0 : !recorded);
    if( !path )
        return;
    /* A browser's folder is "/", and its files have v3's names, without it. */
    if( !is_absolute_path(path) &&
        (!getcwd(config->plugin_settings, sizeof(config->plugin_settings) / 2) ||
         strcmp(config->plugin_settings, "/") == 0) )
        config->plugin_settings[0] = '\0';
    length = strlen(config->plugin_settings);
    snprintf(
        config->plugin_settings + length,
        sizeof(config->plugin_settings) - length,
        "%s%s",
        length ? "/" : "",
        path);
    config->game.plugin_settings = config->plugin_settings;
    config->plugin_settings_text = read_text_file(config->plugin_settings, &size);
    config->game.plugin_settings_text = config->plugin_settings_text;
}

/* A browser's page asks the player before the client starts (platform/web/device_check.js) and says
 * in v3's variables what they chose. */
static void
read_device_check(struct PlatformConfig* config)
{
    int const score = read_env_number("TORIRS_DEVICE_SCORE");
    int const fps = read_env_number("TORIRS_DEVICE_CHECK_FPS");
    int const renderer = read_env_number("TORIRS_DEVICE_CHECK_RENDERER");

    config->game.device_score_tenths = score > 0 ? score : 0;
    config->has_flat_colours = read_env_number("TORIRS_COMPAT") == 1;
    if( config->has_flat_colours )
    {
        config->game.plugins = GAME_PLUGINS_NONE;
        config->plugin_window = false;
        if( !config->renderer )
            config->renderer = &Renderer_Soft;
    }
    if( fps > 0 )
        config->game.chosen_max_fps = fps;
    if( renderer > 0 && renderer <= RS_CS2_RENDERER_MAX && !config->renderer ) /* it wins */
        config->game.chosen_renderer = renderer;
}

static bool
load_revision(
    struct PlatformConfig* config,
    struct RevisionSource from)
{
    struct BootManifest const* manifest;

    config->revision = Revision_Load(from);
    config->game.revision = config->revision;
    manifest = &config->revision->manifest;
    if( GameCore_FindTransportKind(config->revision) < 0 )
    {
        fprintf(
            stderr,
            "torirs4: %s: [net:boot] rev=%s is no protocol that this client has\n",
            from.manifest_path,
            config->revision->protocol);
        return false;
    }
    config->game.user = manifest->user;
    config->game.password = manifest->pass;
    if( manifest->window_w > 0 && manifest->window_h > 0 )
    {
        config->game.canvas_width = manifest->window_w;
        config->game.canvas_height = manifest->window_h;
    }
    return true;
}

bool
PlatformConfig_ReadCommandLine(
    struct PlatformConfig* config,
    int argc,
    char** argv)
{
    struct RevisionSource from = { .manifest_path = NULL };
    char const* replay = NULL;
    char const* window = NULL;
    char const* mobile = NULL;
    char const* user = NULL;
    char const* password = NULL;
    bool show = false;

    assert(config);
    memset(config, 0, sizeof(*config));
    config->game.canvas_width = APP_CANVAS_MIN_W;
    config->game.canvas_height = APP_CANVAS_MIN_H;
    config->clock_divisor = 1;
    config->worker = true;
    for( int i = 1; i < argc; i++ )
    {
        char const* const name = argv[i];
        char const* value;
        bool good = true;

        if( strcmp(name, "--unlocked") == 0 || strcmp(name, "--digest") == 0 )
        {
            config->game.frame_locked = true;
            config->digest |= strcmp(name, "--digest") == 0;
            continue;
        }
        if( strcmp(name, "--digest-by-clock") == 0 )
        {
            config->digest = true;
            continue;
        }
        if( strcmp(name, "--live") == 0 )
        {
            config->play_input_only = true;
            continue;
        }
        if( strcmp(name, "--low-memory") == 0 )
        {
            setenv("TORIRS_LOW_MEMORY", "1", 1); /* v3's RevConfig reads it there */
            continue;
        }
        if( strcmp(name, "--show") == 0 )
        {
            show = true;
            continue;
        }
        if( strcmp(name, "--turn-camera") == 0 )
        {
            config->game.camera_turns_always = true;
            continue;
        }
        value = i + 1 < argc ? argv[++i] : NULL;
        if( !value )
            good = false;
        else if( strcmp(name, "--manifest") == 0 )
            from.manifest_path = value;
        else if( strcmp(name, "--replay") == 0 )
            replay = value;
        else if( strcmp(name, "--window") == 0 )
            window = value;
        else if( strcmp(name, "--user") == 0 )
            user = value;
        else if( strcmp(name, "--password") == 0 )
            password = value;
        else if( strcmp(name, "--resume") == 0 )
            config->game.session_key = value;
        else if( strcmp(name, "--frames") == 0 )
            good = read_count(value, &config->frames);
        else if( strcmp(name, "--seconds") == 0 )
            good = (config->seconds = atoi(value)) > 0;
        else if( strcmp(name, "--zoom") == 0 )
            good = (config->game.camera_distance = atoi(value)) > 0;
        else if( strcmp(name, "--worker") == 0 )
        {
            good = strcmp(value, "0") == 0 || strcmp(value, "1") == 0;
            config->worker = value[0] == '1';
        }
        else if( strcmp(name, "--fps") == 0 )
            good = (config->game.max_fps = atoi(value)) > 0;
        else if( strcmp(name, "--slower") == 0 )
            good = (config->clock_divisor = atoi(value)) > 0;
        else if( strcmp(name, "--replay-from") == 0 )
            good = (config->replay_from = atoi(value)) > 0;
        else if( strcmp(name, "--renderer") == 0 )
            good = (config->renderer = Renderer_FindByName(value)) != NULL;
        else if( strcmp(name, "--play") == 0 )
            config->play_path = value;
        else if( strcmp(name, "--play-phase") == 0 )
            good = (config->play_phase = atoi(value)) >= 0 && config->play_phase < 20;
        else if( strcmp(name, "--mobile") == 0 )
            mobile = value;
        else if( strcmp(name, "--fingers") == 0 )
            config->touch_script_path = value;
        else if( strcmp(name, "--sent") == 0 )
            config->sent_path = value;
        else if( strcmp(name, "--agent-port") == 0 )
            config->agent_port = value;
        else if( strcmp(name, "--agent-port-file") == 0 )
            config->agent_port_file = value;
        else if( strcmp(name, "--present-bmp") == 0 )
            good = read_bmp(value, config);
        else
            good = false;
        if( !good )
        {
            fprintf(stderr, "torirs4: %s %s?\n%s", name, value ? value : "", k_usage);
            return false;
        }
    }
    if( config->bmp_path[0] && !config->bmp_frame )
        config->bmp_frame = config->frames;
    if( !from.manifest_path || (config->digest && !replay) )
    {
        fputs(k_usage, stderr);
        return false;
    }
    config->game.steps_by_clock = config->play_path != NULL && !config->play_input_only;
    config->game.frame_locked |= config->game.steps_by_clock;
    config->game.settings = config->game.frame_locked ? NULL : RS_Prefs_Path();
    /* v3's RevConfig reads a phone's [..@mobile] sections by the machine that it was built for. */
    if( mobile )
        setenv("TORIRS_REVCONFIG_PLATFORM", "mobile", 1);
    if( (replay && !open_recording(config, replay, &from)) || !load_revision(config, from) )
        return false;
    choose_plugin_settings(config, replay != NULL || config->play_path != NULL);
    read_device_check(config);
    if( user )
        config->game.user = user;
    if( password )
        config->game.password = password;
    if( window && !read_window(window, &config->game) )
    {
        fprintf(
            stderr,
            "torirs4: --window %s: at least %dx%d\n",
            window,
            APP_CANVAS_MIN_W,
            APP_CANVAS_MIN_H);
        return false;
    }
    if( mobile && !read_mobile(mobile, config) )
    {
        fprintf(stderr, "torirs4: --mobile %s: WxH@D or WxH@D,L,T,R,B; D is 1 to 4\n", mobile);
        return false;
    }
    read_visibility(
        config,
        !show && (replay || config->play_path || config->frames || config->seconds ||
                  config->bmp_path[0]));
    if( !replay && !config->play_path )
    {
        SystemRandom_FillBytes(config->game.random_words, sizeof(config->game.random_words));
        config->game.has_random_words = true;
    }
    config->game.strict_lookups = read_env_number("TORIRS_SCAN_METER_STRICT") == 1;
    config->renderer_failed = read_env_number("TORIRS_RENDERER_FAILED") == 1;
    config->low_memory = config->revision->low_memory;
    config->percent_of_points =
        config->revision->manifest.hidpi < 0 && read_env_number("TORIRS_HIDPI") != 1;
    config->report_to = find_report_address(&config->revision->manifest);
    config->account_server = getenv("TORIRS_AUTH_URL");
    config->gate_ticket = getenv("TORIRS_GATE_COOKIE");
    config->game.accounts = RS_Accounts_Path();
    config->runs_dir = getenv("TORIRS_V4_RUNS");
    if( !config->runs_dir && !config->hidden )
        config->runs_dir = "logs/v4";
    config->dump_path = getenv("TORIRS_DIGEST_DUMP");
    config->dump_tick = read_env_number("TORIRS_DIGEST_DUMP_TICK");
    config->last_tick = read_env_number("TORIRS_DIGEST_LAST_TICK");
    return !replay || apply_recording(config, replay);
}

void
PlatformConfig_Free(struct PlatformConfig* config)
{
    assert(config);
    if( config->recording )
        RsproxRecording_Free(config->recording);
    ToriMem_Free(ToriMem_Process(), config->recording);
    ToriMem_Free(ToriMem_Process(), config->plugin_settings_text);
    Revision_Free(config->revision);
    config->recording = NULL;
    config->plugin_settings_text = NULL;
    config->revision = NULL;
    config->game.revision = NULL;
}

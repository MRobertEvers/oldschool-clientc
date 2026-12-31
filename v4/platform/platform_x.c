#include "platform/platform_x.h"

#include "bmp.h"
#include "game/game_host.h"
#include "game/picture.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/net.h"
#include "platform/config.h"
#include "platform/crash_report.h"
#include "platform/features.h"
#include "platform/frame_report.h"
#include "platform/input_replay.h"
#include "platform/io.h"
#include "platform/mouse_points.h"
#include "platform/net_replay.h"
#include "platform/platform_memory.h"
#include "platform/platform_window.h"
#include "platform/plugin_window.h"
#include "platform/renderer_run.h"
#include "platform/screenshot.h"
#include "platform/sound.h"
#include "platform/touch.h"
#include "platform/wire.h"
#include "platform/worker.h"
#include "revision/revision.h"
#include "scene/commands.h"
#include "telemetry/telemetry.h"
#include "ui/canvas_scale.h"

#include <assert.h>
#include <stdio.h>

/* A step that is due so shortly before the next picture is done with it. */
#define STEP_BEFORE_PICTURE_US 3000u
/* While it hurries, of so many pictures one is drawn. */
#define HURRY_DRAWS_ONE_OF 50

struct PlatformX
{
    struct PlatformConfig const* config;
    struct GameHost host;
    struct PluginWindow* plugin_window; /* NULL: none is wanted */
    struct PlatformFeatures features;   /* as they are now */
    struct PlatformIo* io;
    struct PlatformWindow* window;
    struct NetTransport* wire; /* or */
    struct InputReplay* played;
    bool loading;                             /* the last picture was the loading bar */
    struct ToriPlatform_WorkerThread* worker; /* NULL: it has none */
    struct PlatformSound* sound;              /* NULL: it is silent */
    struct MixerCommands* mixer_commands;
    struct ToriRS_CmdBus* bus;
    int fixed_width; /* the window is held to the picture's size; 0: it is the user's */
    int fixed_height;
    bool followed;   /* the canvas is as large as the window from here on */
    bool introduced; /* the network was told of this machine */
    struct Touch* touch;
    bool keyboard; /* of --mobile: it covers a part of the window */
    int last_keyboard_height;
    uint64_t slept_ms; /* all in all */
    bool away;         /* a phone's glass is another app's */
    bool came_back;    /* and the renderer missed something */

    struct RendererRun drawer; /* the renderer that runs now */
    bool new_features;         /* that the game has not been told yet */

    uint64_t frame;        /* over so far */
    uint64_t began_us;     /* this frame */
    uint32_t late_wake_us; /* platform/features.h */
    uint64_t next_us;      /* when the next one is to begin. 0: at once */
    bool hurries;
    uint64_t since_us;   /* by the clock */
    uint64_t hurried_us; /* waits that were left out: the clock went on without them */
    bool drew;
    int shown_width; /* of the last picture; 0: none yet */
    int shown_height;
    int filled_width; /* the renderer's pixels for it */
    int filled_height;
};

static uint64_t
now_us(struct PlatformX const* px)
{
    return PlatformWindow_TicksUs() * (uint64_t)px->config->slower + px->hurried_us;
}

static uint64_t
host_now_us(void* user)
{
    return now_us(user);
}

static bool
open_window(struct PlatformX* px)
{
    struct PlatformConfig const* const config = px->config;
    /* A phone that is only made up, and a session that was recorded, have the window's points for
     * pixels. */
    bool const made_up =
        config->mobile.density_percent > 0 || (config->play_path && !config->play_live);

    PlatformWindow_SetWantHighDPI(
        Features_OfThisMachine().all_pixels ? !made_up : config->revision->manifest.hidpi > 0);
    px->window = PlatformWindow_New();
    assert(px->window);
    px->drawer.commands = SceneCommands_New();
    return RendererRun_Open(&px->drawer, px->window, px->config);
}

/* What goes with the renderer that runs now. */
static void
use_renderer(struct PlatformX* px)
{
    struct RendererRun const* const drawer = &px->drawer;

    RendererRun_FillFeatures(drawer, &px->features.renderer);
    if( px->features.worker.signal )
        Worker_AttachRenderer(px->worker, drawer->renderer, drawer->self);
}

static void
write_bmp(struct PlatformX* px);

struct PlatformX*
PlatformX_Open(struct PlatformConfig const* config)
{
    struct PlatformX* const px = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*px));

    assert(px);
    assert(config);
    px->config = config;
    px->loading = true;
    px->io = PlatformIo_New(&config->revision->manifest, config->game.frame_locked);
    if( px->io )
        PlatformIo_SetAccountServer(px->io, config->account_server, config->gate_ticket);
    if( config->play_path )
        px->played = InputReplay_Open(config->play_path, config->sent_path, config->play_phase);
    if( !config->play_path || config->play_live )
        px->wire = Wire_New(config);
    if( !px->io || !open_window(px) || (!px->wire && !px->played) )
    {
        PlatformX_Close(px);
        return NULL;
    }
    px->touch = Touch_New(
        px->window,
        config->mobile.density_percent > 0 && !config->play_path, /* what is played was fingers */
        config->fingers_path);
    if( !px->touch )
    {
        PlatformX_Close(px);
        return NULL;
    }
    px->slept_ms = PlatformWindow_AsleepMs();
    px->features = Features_OfThisBuild();
    px->late_wake_us = Features_OfThisMachine().late_wake_us;
    px->worker = Worker_Start(config, &px->features.worker);
    px->mixer_commands = MixerCommands_New();
    px->sound = !config->silent ? PlatformSound_Open(px->mixer_commands) : NULL;
    px->features.sound = px->sound != NULL;
    px->features.fetches = config->revision->manifest.js5_enabled > 0 ||
                           config->revision->manifest.cache_on_demand > 0;
    px->features.density_percent = PlatformWindow_DisplayDensityPercent(px->window);
    px->features.scales_points = Features_OfThisMachine().all_pixels && config->scales_points;
    if( config->mobile.density_percent > 0 )
    {
        px->features.is_phone = px->features.fingers = px->features.screen_keyboard = true;
        px->features.density_percent = config->mobile.density_percent;
        px->features.safe_area = config->mobile.safe_area;
    }
    px->plugin_window = config->plugin_window ? PluginWindow_OpenSurfaces(px->window) : NULL;
    px->features.plugin_window = px->plugin_window != NULL;
    px->host = (struct GameHost){
        .user = px,
        .now_us = host_now_us,
        .worker = px->worker,
        .cache_dir = config->revision->manifest.cache_dir,
        .store = PlatformIo_Store(px->io),
        .renderer_commands = px->drawer.renderer->handle ? px->drawer.commands : NULL,
        .mixer_commands = px->sound ? px->mixer_commands : NULL,
    };
    use_renderer(px);
    px->host.features = px->features;
    TORI_TELEM_LINE(
        PACER,
        "pacer: %s, renderer %s\n",
        config->game.frame_locked ? "none (one step of the game a frame)" : "50 fps",
        px->drawer.renderer->name);
    return px;
}

void
PlatformX_EndOutput(struct PlatformX* px)
{
    assert(px);
    if( px->drawer.renderer && px->config->bmp_path[0] && !px->config->bmp_frame )
        write_bmp(px);
    RendererRun_Close(&px->drawer);
    PlatformSound_Close(px->sound);
    px->sound = NULL;
}

void
PlatformX_Close(struct PlatformX* px)
{
    if( !px )
        return;
    PlatformX_EndOutput(px);
    SceneCommands_Free(px->drawer.commands);
    MixerCommands_Free(px->mixer_commands);
    PluginWindow_Free(px->plugin_window);
    NetTransport_Free(px->wire);
    InputReplay_Close(px->played);
    Touch_Free(px->touch);
    PlatformWindow_Free(px->window);
    PlatformIo_Free(px->io);
    Worker_Stop(px->worker);
    ToriMem_Free(ToriMem_Process(), px);
}

/* The window may have been drawn onto another display: no event says so. */
static void
check_display(struct PlatformX* px)
{
    int const density = PlatformWindow_DisplayDensityPercent(px->window);

    if( px->config->mobile.density_percent > 0 || density == px->features.density_percent )
        return;
    px->features.density_percent = density;
    px->new_features = true;
}

struct PlatformFeatures const*
PlatformX_TakeChangedFeatures(struct PlatformX* px)
{
    assert(px);
    check_display(px);
    if( px->worker && Worker_TakeDied(px->worker, &px->features.worker) )
        px->new_features = true;
    if( !px->new_features )
        return NULL;
    px->new_features = false;
    return &px->features;
}

bool
PlatformX_SwitchRenderer(
    struct PlatformX* px,
    int choice)
{
    struct RendererRun* const drawer = &px->drawer;
    int const refused = drawer->refused;
    bool another;

    assert(px);
    /* Without a glass none can start; the first picture is what has a size. */
    if( px->away || px->shown_width == 0 )
        return false;
    another = RendererRun_Switch(drawer, choice, px->shown_width, px->shown_height);
    if( another )
        use_renderer(px);
    else if( drawer->refused != refused )
        RendererRun_FillFeatures(drawer, &px->features.renderer);
    px->new_features |= another || drawer->refused != refused;
    return another;
}

void
PlatformX_GiveUpRenderer(struct PlatformX* px)
{
    assert(px);
    RendererRun_GiveUp(&px->drawer);
}

struct GameHost const*
PlatformX_GetHost(struct PlatformX const* px)
{
    assert(px);
    return &px->host;
}

bool
PlatformX_IsRunning(struct PlatformX const* px)
{
    assert(px);
    if( px->config->frames && px->frame >= px->config->frames )
        return false;
    if( px->config->seconds && px->since_us &&
        now_us(px) - px->since_us > (uint64_t)px->config->seconds * 1000000u )
        return false;
    /* A recording that is over: the game has had its last packet in the last GameCore_Step. */
    if( px->played && InputReplay_IsOver(px->played) )
        return false;
    if( px->wire && NetReplay_IsReplay(px->wire) && NetReplay_Ended(px->wire) )
        return false;
    return !PlatformWindow_QuitRequested(px->window);
}

/* What the login block says of this machine, when it is known: before startup ends. */
static void
attach_network(
    struct PlatformX* px,
    struct ToriRS_Network* network)
{
    uint32_t sums[TORIRS_NET_ARCHIVE_CRC_MAX];

    if( px->introduced || PlatformIo_CheckedPercent(px->io) < 100 )
        return;
    network->peer_remote = px->wire ? NetTransport_PeerRemote(px->wire) : 0;
    ToriRS_Network_SetArchiveCrcs(
        network, sums, PlatformIo_ArchiveSums(px->io, sums, TORIRS_NET_ARCHIVE_CRC_MAX));
    px->introduced = true;
}

/* --mobile makes this desktop window behave like a phone's. On a real phone Android reports how
 * many rows of the canvas the on-screen keyboard covers; here nobody does, so it is reported from
 * here. */
static void
push_simulated_keyboard_height(
    struct PlatformX* px,
    struct ToriRS_CmdBus* bus)
{
    /* Android's keyboard takes about 45 % of the height of a phone in landscape. */
    int const covered = px->keyboard ? px->shown_height * 45 / 100 : 0;

    if( px->config->mobile.density_percent == 0 )
        return;
    if( covered != px->last_keyboard_height )
        (void)CmdBus_PushKeyboardInset(bus, covered);
    px->last_keyboard_height = covered;
}

/* A frame has other things to do than the network, but for those of the loading bar. */
static void
pump_cache_download(struct PlatformX* px)
{
    PlatformIo_PumpCacheDownload(px->io, px->loading ? 8000 : 1000);
}

void
PlatformX_PumpIO(
    struct PlatformX* px,
    struct IoQueue* io)
{
    assert(px);
    PlatformX_ReadCommands(px);
    PlatformIo_PumpIO(px->io, io);
    RendererRun_DoUploads(&px->drawer, io);
}

void
PlatformX_ReadCommands(struct PlatformX* px)
{
    assert(px);
    RendererRun_ReadCommands(&px->drawer);
    PlatformSound_ReadCommands(px->sound);
}

void
PlatformX_DrawPluginWindow(
    struct PlatformX* px,
    struct PluginWindowContent const* shown)
{
    assert(px);
    if( px->plugin_window )
        PluginWindow_Draw(px->plugin_window, px->bus, shown);
}

/* A run that nobody watches opens nothing on somebody's screen. */
void
PlatformX_OpenPage(
    struct PlatformX* px,
    char const* url)
{
    assert(px);
    assert(url);
    TORIRS_LOG("page: %s\n", url);
    if( !px->config->hidden && !px->config->game.frame_locked )
        (void)PlatformWindow_OpenUrl(px->window, url);
}

uint64_t
PlatformX_MemoryUsed(void)
{
    uint64_t bytes = 0;

    return PlatformMemory_FootprintBytes(&bytes) ? bytes : 0;
}

uint64_t
PlatformX_NowUs(struct PlatformX const* px)
{
    assert(px);
    return now_us(px);
}

static void
collect_plugin_window(
    struct PlatformX* px,
    struct ToriRS_CmdBus* bus)
{
    if( px->plugin_window )
        PluginWindow_CollectInput(px->plugin_window, bus);
}

uint64_t
PlatformX_CollectInput(
    struct PlatformX* px,
    struct ToriRS_CmdBus* bus,
    struct ToriRS_Network* network,
    uint64_t cycle)
{
    uint64_t began_us;

    assert(px);
    assert(bus);
    px->bus = bus;
    px->began_us = now_us(px);
    ToriTelemetry_FrameBegin(px->began_us);
    if( px->played && !px->wire )
    {
        attach_network(px, network);
        pump_cache_download(px);
        began_us =
            InputReplay_NextFrame(px->played, Touch_InputBus(px->touch, bus), network, px->loading);
        Touch_PushInput(px->touch, bus, began_us / 1000u, px->loading);
        collect_plugin_window(px, bus);
        return began_us;
    }
    if( !px->followed )
        PlatformWindow_SetCanvasFollowsWindow(
            px->window, bus, true, APP_CANVAS_MIN_W, APP_CANVAS_MIN_H);
    px->followed = true;
    push_simulated_keyboard_height(px, bus);
    MousePoints_Begin(px->window);
    PlatformWindow_PollCommands(px->window, Touch_InputBus(px->touch, bus));
    MousePoints_End(px->window);
    if( px->played && !px->loading )
        InputReplay_PushInput(px->played, bus, px->began_us);
    Touch_PushInput(px->touch, bus, PlatformWindow_Ticks64(), px->loading);
    if( network )
    {
        attach_network(px, network);
        Wire_Poll(px->wire, network, bus, cycle);
    }
    collect_plugin_window(px, bus);
    pump_cache_download(px);
    return px->next_us > 0 && px->began_us < px->next_us + px->late_wake_us ? px->next_us
                                                                            : px->began_us;
}

static void
write_bmp(struct PlatformX* px)
{
    int const width = px->filled_width;
    int const height = px->filled_height;
    size_t const count = (size_t)width * (size_t)height;
    int* pixels;

    if( count == 0 )
    {
        TORIRS_ERR(
            "torirs4: --present-bmp: nothing was drawn by frame %llu\n",
            (unsigned long long)px->frame);
        return;
    }
    pixels = ToriMem_Calloc(ToriMem_Process(), count, sizeof(*pixels));
    assert(pixels);
    if( px->drawer.renderer->read(px->drawer.self, pixels, width, height) )
        bmp_write_file(px->config->bmp_path, pixels, width, height);
    else
        TORIRS_ERR(
            "torirs4: --present-bmp: the %s renderer has nothing to read\n",
            px->drawer.renderer->name);
    ToriMem_Free(ToriMem_Process(), pixels);
}

/* Screenshots that plugins asked for. */
static void
keep_shots(
    struct PlatformX* px,
    struct Picture const* picture)
{
    size_t const count = (size_t)picture->width * (size_t)picture->height;
    int* pixels;

    if( picture->shot_count == 0 )
        return;
    pixels = ToriMem_Calloc(ToriMem_Process(), count, sizeof(*pixels));
    assert(pixels);
    if( px->drawer.renderer->read(px->drawer.self, pixels, picture->width, picture->height) )
        for( int i = 0; i < picture->shot_count; i++ )
            (void)Screenshot_Write(picture->shots[i].path, pixels, picture->width, picture->height);
    ToriMem_Free(ToriMem_Process(), pixels);
}

bool
PlatformX_ReadPicture(
    struct PlatformX const* px,
    int* pixels,
    int width,
    int height)
{
    assert(px);
    assert(pixels);
    return px->drawer.renderer->read(px->drawer.self, pixels, width, height);
}

/* As large as the picture wants it, as far as the display has room. */
static void
size_window(
    struct PlatformX* px,
    struct Picture const* picture)
{
    int const width = picture->fixed ? picture->window_width : 0;
    int const height = picture->fixed ? picture->window_height : 0;

    if( width != px->fixed_width || height != px->fixed_height )
        PlatformWindow_SetCanvasFollowsWindow(
            px->window,
            px->bus,
            !picture->fixed,
            picture->fixed ? width : APP_CANVAS_MIN_W,
            picture->fixed ? height : APP_CANVAS_MIN_H);
    px->fixed_width = width;
    px->fixed_height = height;
    if( !picture->fixed && picture->window_width > 0 )
        PlatformWindow_SetGameAreaFloor(px->window, picture->window_width, picture->window_height);
}

/* How many pixels the renderer has filled: --present-bmp has them all. */
static void
note_shown_size(
    struct PlatformX* px,
    struct Picture const* picture)
{
    struct ClientScalePresent placed;
    int width = 0;
    int height = 0;

    px->shown_width = picture->width;
    px->shown_height = picture->height;
    PlatformWindow_GameAreaPixels(px->window, &width, &height);
    ClientScale_Present(&picture->scaling, picture->width, picture->height, width, height, &placed);
    px->filled_width = placed.render_w;
    px->filled_height = placed.render_h;
}

/* Android takes the window of an app that is left, and gives another one later. */
static bool
has_window(struct PlatformX* px)
{
    bool const away = !PlatformWindow_CanPresent(px->window);

    if( away != px->away && px->drawer.renderer->show &&
        !px->drawer.renderer->show(px->drawer.self, !away) )
        px->came_back = true;
    px->away = away;
    return !away;
}

static bool
is_loading_picture(struct Picture const* picture)
{
    return picture->loading_percent >= 0 || picture->loading_words;
}

void
PlatformX_Present(
    struct PlatformX* px,
    struct Picture const* picture)
{
    assert(px);
    PlatformX_ReadCommands(px);
    px->drew = has_window(px) && picture != NULL &&
               (is_loading_picture(picture) || RendererRun_KnowsScene(&px->drawer)) &&
               (!px->hurries || px->frame % HURRY_DRAWS_ONE_OF == 0);
    if( px->drew )
    {
        size_window(px, picture);
        /* A click is of the picture's own places, whatever the window's size: the window finds them
         * by the same rules as the renderer. */
        PlatformWindow_SetClientScaling(px->window, &picture->scaling);
        PlatformWindow_SetLayoutSize(px->window, picture->width, picture->height);
        px->drawer.renderer->draw(px->drawer.self, picture);
        note_shown_size(px, picture);
        keep_shots(px, picture);
        Touch_SetWorld(
            px->touch,
            picture->view.x,
            picture->view.y,
            picture->view.kind == UITREE_EMIT_WORLD ? picture->view.w : 0,
            picture->view.h);
    }
    else if( px->drawer.renderer->rest )
        px->drawer.renderer->rest(px->drawer.self);
    if( picture )
        px->loading = picture->loading_percent >= 0;
    /* To a person's browser, never from a recording. */
    if( picture && picture->open_url && !px->config->recording && !px->config->play_path )
        (void)PlatformWindow_OpenUrl(px->window, picture->open_url);
    px->frame++;
    if( px->config->bmp_path[0] && px->frame == px->config->bmp_frame )
        write_bmp(px);
}

void
PlatformX_SetTouchHitTest(
    struct PlatformX* px,
    int (*is_on_interface)(
        void* user,
        int x,
        int y),
    void* user)
{
    assert(px);
    Touch_SetHitTest(px->touch, is_on_interface, user);
}

void
PlatformX_ShowKeyboard(
    struct PlatformX* px,
    bool shown)
{
    assert(px);
    px->keyboard = shown;
    PlatformWindow_SetTextInput(px->window, shown || px->config->mobile.density_percent > 0);
}

uint64_t
PlatformX_TakeSleptMs(struct PlatformX* px)
{
    uint64_t const all_ms = PlatformWindow_AsleepMs();
    uint64_t const ms = all_ms > px->slept_ms ? all_ms - px->slept_ms : 0;

    px->slept_ms = all_ms;
    return ms;
}

bool
PlatformX_TakeResumed(struct PlatformX* px)
{
    bool const is = px->came_back;

    px->came_back = false;
    return is;
}

/* macOS lets a program in the background sleep a quarter longer than it asked: 20 ms were 24. So
 * never all of what is left, but for the last millisecond. */
static void
sleep_until(
    struct PlatformX const* px,
    uint64_t when_us)
{
    for( uint64_t now = now_us(px); now < when_us; now = now_us(px) )
    {
        uint64_t const part_ms = (when_us - now) / (uint64_t)px->config->slower * 3 / 4000;

        /* The sleep's clock is another than the frame's: only a length passes between them. */
        PlatformWindow_SleepUntil(PlatformWindow_Ticks64() + (part_ms > 0 ? part_ms : 1));
    }
}

void
PlatformX_SetFastForward(
    struct PlatformX* px,
    bool hurries)
{
    assert(px);
    if( !hurries && (px->hurries || px->since_us == 0) )
    {
        px->since_us = now_us(px);
        TORI_TELEM_LINE(PACER, "pacer: by the clock from here\n");
    }
    px->hurries = hurries;
}

bool
PlatformX_SleepBriefly(
    struct PlatformX* px,
    struct IoQueue* io,
    uint64_t when_us)
{
    assert(px);
    if( px->config->game.frame_locked ||
        now_us(px) + 2000u * (uint64_t)px->config->slower >= when_us )
        return false;
    PlatformWindow_SleepUntil(PlatformWindow_Ticks64() + 1);
    pump_cache_download(px);
    PlatformX_PumpIO(px, io);
    return true;
}

bool
PlatformX_WaitForStep(
    struct PlatformX* px,
    struct ToriRS_CmdBus* bus,
    struct ToriRS_Network* network,
    uint64_t cycle,
    uint64_t when_us,
    uint64_t next_us)
{
    assert(px);
    if( px->hurries || !network || when_us >= next_us ||
        next_us - when_us < STEP_BEFORE_PICTURE_US )
        return false;
    sleep_until(px, when_us);
    Wire_Poll(px->wire, network, bus, cycle);
    return true;
}

void
PlatformX_EndFrame(
    struct PlatformX* px,
    uint64_t next_us)
{
    uint64_t const end_us = now_us(px);

    assert(px);
    ToriTelemetry_FrameWorkEnd(end_us);
    FrameReport_Add(px->began_us, end_us, px->drew);
    /* What the frame said, in one write, out of the wait's time. */
    CrashReport_FlushStderr();
    PlatformSound_Frame(px->sound);
    if( px->config->game.frame_locked )
        return;
    px->next_us = next_us;
    if( px->hurries && end_us < next_us )
        px->hurried_us += next_us - end_us;
}

void
PlatformX_WaitUntil(
    struct PlatformX* px,
    uint64_t when_us)
{
    PlatformX_EndFrame(px, when_us);
    if( !px->config->game.frame_locked )
        sleep_until(px, when_us);
}

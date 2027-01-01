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
#include "platform/mouse_scale.h"
#include "platform/net_replay.h"
#include "platform/platform_memory.h"
#include "platform/platform_window.h"
#include "platform/plugin_window.h"
#include "platform/renderer_run.h"
#include "platform/screenshot.h"
#include "platform/sound.h"
#include "platform/status_report.h"
#include "platform/title_bar.h"
#include "platform/touch.h"
#include "platform/transport.h"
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
    struct NetTransport* transport; /* or */
    struct InputReplay* input_replay;
    bool loading;                             /* the last picture was the loading bar */
    struct ToriPlatform_WorkerThread* worker; /* NULL: it has none */
    struct PlatformSound* sound;              /* NULL: it is silent */
    struct MixerCommands* mixer_commands;
    struct StatusReport* status_report; /* NULL: no page shows it */
    struct ToriRS_CmdBus* bus;
    int fixed_width; /* the window is held to the picture's size; 0: it is the user's */
    int fixed_height;
    bool safe_area_is_pushed;   /* --mobile's */
    bool canvas_follows_window; /* the canvas is as large as the window from here on */
    bool network_is_described;  /* the network was told of this machine */
    struct Touch* touch;
    bool keyboard_is_open; /* of --mobile: it covers a part of the window */
    int last_keyboard_height;
    uint64_t reported_sleep_ms; /* all in all */
    bool in_background;         /* a phone's glass is another app's */
    bool needs_resend;          /* and the renderer missed something */

    struct RendererRun renderer_run; /* the renderer that runs now */
    bool features_changed;           /* that the game has not been told yet */

    uint64_t frame_count;       /* over so far */
    uint64_t began_us;          /* this frame */
    uint32_t max_wake_delay_us; /* platform/features.h */
    uint64_t next_frame_us;     /* when the next one is to begin. 0: at once */
    bool fast_forward;
    uint64_t clock_start_us;  /* by the clock */
    uint64_t skipped_wait_us; /* waits that were left out: the clock went on without them */
    bool has_drawn;
    int picture_width; /* of the last picture; 0: none yet */
    int picture_height;
    int rendered_width; /* the renderer's pixels for it */
    int rendered_height;
    struct ClientScaleRect picture_rect; /* where it is, in the window's pixels */
};

static uint64_t
now_us(struct PlatformX const* px)
{
    return PlatformWindow_TicksUs() * (uint64_t)px->config->clock_divisor + px->skipped_wait_us;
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
        config->mobile.density_percent > 0 || (config->play_path && !config->play_input_only);

    PlatformWindow_SetWantHighDPI(
        Features_GetMachineDefaults().has_full_pixel_density
            ? !made_up
            : config->revision->manifest.hidpi > 0);
    px->window = PlatformWindow_New();
    assert(px->window);
    TitleBar_InstallInWindow(px->window);
    px->renderer_run.commands = SceneCommands_New();
    return RendererRun_Open(&px->renderer_run, px->window, px->config);
}

/* What goes with the renderer that runs now. */
static void
apply_renderer(struct PlatformX* px)
{
    struct RendererRun const* const drawer = &px->renderer_run;

    RendererRun_GetFeatures(drawer, &px->features.renderer);
    if( px->features.worker.helps_renderer )
        Worker_AttachRenderer(px->worker, drawer->renderer, drawer->self);
}

static void
write_final_bmp(struct PlatformX* px);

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
        px->input_replay =
            InputReplay_Open(config->play_path, config->sent_path, config->play_phase);
    if( !config->play_path || config->play_input_only )
        px->transport = Transport_Open(config);
    if( !px->io || !open_window(px) || (!px->transport && !px->input_replay) )
    {
        PlatformX_Close(px);
        return NULL;
    }
    px->touch = Touch_New(
        px->window,
        config->mobile.density_percent > 0 && !config->play_path, /* what is played was fingers */
        config->touch_script_path);
    if( !px->touch )
    {
        PlatformX_Close(px);
        return NULL;
    }
    px->reported_sleep_ms = PlatformWindow_AsleepMs();
    px->features = Features_GetBuildDefaults();
    px->max_wake_delay_us = Features_GetMachineDefaults().max_wake_delay_us;
    px->worker = Worker_Start(config, &px->features.worker);
    px->mixer_commands = MixerCommands_New();
    px->sound = !config->silent ? PlatformSound_Open(px->mixer_commands) : NULL;
    px->features.has_sound = px->sound != NULL;
    px->features.has_cache_download = config->revision->manifest.js5_enabled > 0 ||
                                      config->revision->manifest.cache_on_demand > 0;
    px->features.density_percent = PlatformWindow_DisplayDensityPercent(px->window);
    px->features.percent_of_points =
        Features_GetMachineDefaults().has_full_pixel_density && config->percent_of_points;
    if( config->mobile.density_percent > 0 )
    {
        px->features.is_phone = px->features.has_touch = px->features.has_screen_keyboard = true;
        px->features.density_percent = config->mobile.density_percent;
    }
    px->plugin_window = config->plugin_window ? PluginWindow_OpenSurfaces(px->window) : NULL;
    px->features.has_plugin_window = px->plugin_window != NULL;
    px->host = (struct GameHost){
        .user = px,
        .now_us = host_now_us,
        .worker = px->worker,
        .cache_dir = config->revision->manifest.cache_dir,
        .renderer_commands =
            px->renderer_run.renderer->handle_command ? px->renderer_run.commands : NULL,
        .mixer_commands = px->sound ? px->mixer_commands : NULL,
    };
    apply_renderer(px);
    px->host.features = px->features;
    TORI_TELEM_LINE(
        PACER,
        "pacer: %s, renderer %s\n",
        config->game.frame_locked ? "none (one step of the game a frame)" : "50 fps",
        px->renderer_run.renderer->name);
    return px;
}

void
PlatformX_StopRendererAndSound(struct PlatformX* px)
{
    assert(px);
    if( px->renderer_run.renderer && px->config->bmp_path[0] && !px->config->bmp_frame )
        write_final_bmp(px);
    StatusReport_Stop(px->status_report); /* it asks both */
    px->status_report = NULL;
    RendererRun_Close(&px->renderer_run);
    PlatformSound_Close(px->sound);
    px->sound = NULL;
}

void
PlatformX_Close(struct PlatformX* px)
{
    if( !px )
        return;
    PlatformX_StopRendererAndSound(px);
    SceneCommands_Free(px->renderer_run.commands);
    MixerCommands_Free(px->mixer_commands);
    PluginWindow_CloseSurfaces(px->plugin_window);
    NetTransport_Free(px->transport);
    InputReplay_Close(px->input_replay);
    Touch_Free(px->touch);
    PlatformWindow_Free(px->window);
    TitleBar_Close();
    PlatformIo_Free(px->io);
    Worker_Stop(px->worker);
    ToriMem_Free(ToriMem_Process(), px);
}

/* The window may have been drawn onto another display: no event says so. */
static void
update_display_density(struct PlatformX* px)
{
    int const density = PlatformWindow_DisplayDensityPercent(px->window);

    if( px->config->mobile.density_percent > 0 || density == px->features.density_percent )
        return;
    px->features.density_percent = density;
    px->features_changed = true;
}

struct PlatformFeatures const*
PlatformX_TakeChangedFeatures(struct PlatformX* px)
{
    assert(px);
    update_display_density(px);
    if( px->worker && Worker_CheckDied(px->worker, &px->features.worker) )
        px->features_changed = true;
    if( !px->features_changed )
        return NULL;
    px->features_changed = false;
    return &px->features;
}

bool
PlatformX_SwitchRenderer(
    struct PlatformX* px,
    int choice)
{
    struct RendererRun* const drawer = &px->renderer_run;
    int const refused = drawer->rejected_choice;
    bool another;

    assert(px);
    /* Without a glass none can start; the first picture is what has a size. */
    if( px->in_background || px->picture_width == 0 )
        return false;
    another = RendererRun_ApplyChoice(drawer, choice, px->picture_width, px->picture_height);
    if( another )
        apply_renderer(px);
    else if( drawer->rejected_choice != refused )
        RendererRun_GetFeatures(drawer, &px->features.renderer);
    px->features_changed |= another || drawer->rejected_choice != refused;
    return another;
}

void
PlatformX_MarkRendererFailed(struct PlatformX* px)
{
    assert(px);
    RendererRun_MarkFailed(&px->renderer_run);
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
    if( px->config->frames && px->frame_count >= px->config->frames )
        return false;
    if( px->config->seconds && px->clock_start_us &&
        now_us(px) - px->clock_start_us > (uint64_t)px->config->seconds * 1000000u )
        return false;
    /* A recording that is over: the game has had its last packet in the last GameCore_Step. */
    if( px->input_replay && InputReplay_HasEnded(px->input_replay) )
        return false;
    if( px->transport && NetReplay_IsReplay(px->transport) && NetReplay_HasEnded(px->transport) )
        return false;
    return !PlatformWindow_QuitRequested(px->window);
}

/* What the login block says of this machine, when it is known: before startup ends. */
static void
describe_client_to_network(
    struct PlatformX* px,
    struct ToriRS_Network* network)
{
    uint32_t sums[TORIRS_NET_ARCHIVE_CRC_MAX];

    if( px->network_is_described || PlatformIo_GetCheckedPercent(px->io) < 100 )
        return;
    network->peer_remote = px->transport ? NetTransport_PeerRemote(px->transport) : 0;
    ToriRS_Network_SetArchiveCrcs(
        network, sums, PlatformIo_ListChecksums(px->io, sums, TORIRS_NET_ARCHIVE_CRC_MAX));
    px->network_is_described = true;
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
    int const covered = px->keyboard_is_open ? px->picture_height * 45 / 100 : 0;

    if( px->config->mobile.density_percent == 0 )
        return;
    if( covered != px->last_keyboard_height )
        (void)CmdBus_PushKeyboardInset(bus, covered);
    px->last_keyboard_height = covered;
}

/* Likewise what of the screen is under a notch, once. */
static void
push_simulated_safe_area(
    struct PlatformX* px,
    struct ToriRS_CmdBus* bus)
{
    if( px->config->mobile.density_percent == 0 || px->safe_area_is_pushed )
        return;
    (void)CmdBus_PushSafeArea(bus, &px->config->mobile.safe_area);
    px->safe_area_is_pushed = true;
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
    RendererRun_DoUploads(&px->renderer_run, io);
}

void
PlatformX_ReadCommands(struct PlatformX* px)
{
    assert(px);
    RendererRun_ReadCommands(&px->renderer_run);
    PlatformSound_ReadCommands(px->sound);
}

void
PlatformX_DrawPluginWindow(
    struct PlatformX* px,
    struct PluginWindowContent const* shown)
{
    assert(px);
    if( px->plugin_window )
        PluginWindow_DrawContent(px->plugin_window, px->bus, shown);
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

struct StatusReport*
PlatformX_RecordStatus(
    struct PlatformX* px,
    bool is_shown)
{
    assert(px);
    if( !is_shown )
    {
        if( px->status_report )
            StatusReport_Stop(px->status_report);
        return px->status_report = NULL;
    }
    if( !px->status_report )
        px->status_report = StatusReport_Start(&(struct StatusSources){
            .transport = px->transport,
            .worker = px->worker,
            .sound = px->sound,
            .is_silent = px->config->silent,
            .renderer_run = &px->renderer_run,
        });
    StatusReport_AddFrame(px->status_report, px->began_us, now_us(px), px->has_drawn);
    return px->status_report;
}

uint64_t
PlatformX_MeasureMemory(void)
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
collect_plugin_window_input(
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
    push_simulated_safe_area(px, bus);
    if( px->input_replay && !px->transport )
    {
        describe_client_to_network(px, network);
        pump_cache_download(px);
        began_us = InputReplay_PlayFrame(
            px->input_replay, Touch_GetInputBus(px->touch, bus), network, px->loading);
        Touch_PushInput(px->touch, bus, began_us / 1000u, px->loading);
        collect_plugin_window_input(px, bus);
        return began_us;
    }
    if( !px->canvas_follows_window )
        PlatformWindow_SetCanvasFollowsWindow(
            px->window, bus, true, APP_CANVAS_MIN_W, APP_CANVAS_MIN_H);
    px->canvas_follows_window = true;
    push_simulated_keyboard_height(px, bus);
    MouseScale_Begin(px->window);
    PlatformWindow_PollCommands(px->window, Touch_GetInputBus(px->touch, bus));
    MouseScale_End(px->window);
    if( px->input_replay && !px->loading )
        InputReplay_PushInput(px->input_replay, bus, px->began_us);
    Touch_PushInput(px->touch, bus, PlatformWindow_Ticks64(), px->loading);
    if( network )
    {
        describe_client_to_network(px, network);
        Transport_PumpNetwork(px->transport, network, bus, cycle);
    }
    collect_plugin_window_input(px, bus);
    pump_cache_download(px);
    return px->next_frame_us > 0 && px->began_us < px->next_frame_us + px->max_wake_delay_us
               ? px->next_frame_us
               : px->began_us;
}

static void
write_final_bmp(struct PlatformX* px)
{
    int const width = px->rendered_width;
    int const height = px->rendered_height;
    size_t const count = (size_t)width * (size_t)height;
    int* pixels;

    if( count == 0 )
    {
        TORIRS_ERR(
            "torirs4: --present-bmp: nothing was drawn by frame %llu\n",
            (unsigned long long)px->frame_count);
        return;
    }
    pixels = ToriMem_Calloc(ToriMem_Process(), count, sizeof(*pixels));
    assert(pixels);
    if( px->renderer_run.renderer->read_pixels(px->renderer_run.self, pixels, width, height) )
        bmp_write_file(px->config->bmp_path, pixels, width, height);
    else
        TORIRS_ERR(
            "torirs4: --present-bmp: the %s renderer has nothing to read\n",
            px->renderer_run.renderer->name);
    ToriMem_Free(ToriMem_Process(), pixels);
}

/* Screenshots that plugins asked for. */
static void
save_screenshots(
    struct PlatformX* px,
    struct Picture const* picture)
{
    size_t const count = (size_t)picture->width * (size_t)picture->height;
    int* pixels;

    if( picture->screenshot_count == 0 )
        return;
    pixels = ToriMem_Calloc(ToriMem_Process(), count, sizeof(*pixels));
    assert(pixels);
    if( px->renderer_run.renderer->read_pixels(
            px->renderer_run.self, pixels, picture->width, picture->height) )
        for( int i = 0; i < picture->screenshot_count; i++ )
            (void)Screenshot_WritePng(
                picture->screenshots[i].path, pixels, picture->width, picture->height);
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
    return px->renderer_run.renderer->read_pixels(px->renderer_run.self, pixels, width, height);
}

bool
PlatformX_SaveScreenshot(
    struct PlatformX const* px,
    char const* path,
    int* width,
    int* height)
{
    size_t const count = (size_t)px->rendered_width * (size_t)px->rendered_height;
    int* pixels;
    bool saved;

    assert(path);
    assert(width);
    assert(height);
    if( count == 0 )
        return false;
    pixels = ToriMem_Calloc(ToriMem_Process(), count, sizeof(*pixels));
    assert(pixels);
    *width = px->rendered_width;
    *height = px->rendered_height;
    saved =
        px->renderer_run.renderer->read_pixels(px->renderer_run.self, pixels, *width, *height) &&
        Screenshot_WritePng(path, pixels, *width, *height);
    ToriMem_Free(ToriMem_Process(), pixels);
    return saved;
}

struct PlatformWindow*
PlatformX_GetWindow(struct PlatformX const* px)
{
    assert(px);
    return px->window;
}

/* As large as the picture wants it, as far as the display has room. */
static void
apply_window_size(
    struct PlatformX* px,
    struct Picture const* picture)
{
    int const width = picture->window_is_fixed ? picture->window_width : 0;
    int const height = picture->window_is_fixed ? picture->window_height : 0;

    if( width != px->fixed_width || height != px->fixed_height )
        PlatformWindow_SetCanvasFollowsWindow(
            px->window,
            px->bus,
            !picture->window_is_fixed,
            picture->window_is_fixed ? width : APP_CANVAS_MIN_W,
            picture->window_is_fixed ? height : APP_CANVAS_MIN_H);
    px->fixed_width = width;
    px->fixed_height = height;
    if( !picture->window_is_fixed && picture->window_width > 0 )
        PlatformWindow_SetGameAreaFloor(px->window, picture->window_width, picture->window_height);
}

/* How many pixels the renderer has filled: --present-bmp has them all. */
static void
record_picture_size(
    struct PlatformX* px,
    struct Picture const* picture)
{
    struct ClientScalePresent placed;
    int width = 0;
    int height = 0;

    px->picture_width = picture->width;
    px->picture_height = picture->height;
    PlatformWindow_GameAreaPixels(px->window, &width, &height);
    ClientScale_Present(&picture->scaling, picture->width, picture->height, width, height, &placed);
    px->rendered_width = placed.render_w;
    px->rendered_height = placed.render_h;
    px->picture_rect = placed.output;
    px->picture_rect.y += PlatformWindow_TitleBarHeight(px->window);
}

bool
PlatformX_GetPictureRect(
    struct PlatformX const* px,
    int* x,
    int* y,
    int* width,
    int* height)
{
    int const density = PlatformWindow_DisplayDensityPercent(px->window);

    assert(x);
    assert(y);
    assert(width);
    assert(height);
    if( px->picture_width == 0 )
        return false;
    *x = px->picture_rect.x * 100 / density;
    *y = px->picture_rect.y * 100 / density;
    *width = px->picture_rect.w * 100 / density;
    *height = px->picture_rect.h * 100 / density;
    return true;
}

/* Android takes the window of an app that is left, and gives another one later. */
static bool
update_window_visibility(struct PlatformX* px)
{
    bool const away = !PlatformWindow_CanPresent(px->window);

    if( away != px->in_background && px->renderer_run.renderer->set_window_available &&
        !px->renderer_run.renderer->set_window_available(px->renderer_run.self, !away) )
        px->needs_resend = true;
    px->in_background = away;
    return !away;
}

/* False: the window is minimized, and Windows gives it no size meanwhile. Nothing is drawn for
 * nobody; the game goes on. */
static bool
has_window_area(struct PlatformX* px)
{
    int width = 0;
    int height = 0;

    PlatformWindow_GameAreaPixels(px->window, &width, &height);
    return width > 0 && height > 0;
}

/* For a screenshot, --present-bmp or the agent port. When a run ends is not always known, nor when
 * the port asks. */
static bool
is_picture_read_later(
    struct PlatformX const* px,
    struct Picture const* picture)
{
    struct PlatformConfig const* const config = px->config;
    bool const is_for_bmp =
        config->bmp_path[0] && (config->bmp_frame == 0 || px->frame_count + 1 == config->bmp_frame);

    return picture->screenshot_count > 0 || is_for_bmp || config->agent_port;
}

static bool
is_loading_screen(struct Picture const* picture)
{
    return picture->loading_percent >= 0 || picture->loading_text;
}

void
PlatformX_PresentPicture(
    struct PlatformX* px,
    struct Picture const* picture)
{
    assert(px);
    PlatformX_ReadCommands(px);
    px->has_drawn = update_window_visibility(px) && has_window_area(px) && picture != NULL &&
                    (is_loading_screen(picture) || RendererRun_HasScene(&px->renderer_run)) &&
                    (!px->fast_forward || px->frame_count % HURRY_DRAWS_ONE_OF == 0);
    if( px->has_drawn )
    {
        apply_window_size(px, picture);
        /* A click is of the picture's own places, whatever the window's size: the window finds them
         * by the same rules as the renderer. */
        PlatformWindow_SetClientScaling(px->window, &picture->scaling);
        PlatformWindow_SetLayoutSize(px->window, picture->width, picture->height);
        if( is_picture_read_later(px, picture) && px->renderer_run.renderer->keep_next_picture )
            px->renderer_run.renderer->keep_next_picture(px->renderer_run.self);
        px->renderer_run.renderer->draw(px->renderer_run.self, picture);
        record_picture_size(px, picture);
        save_screenshots(px, picture);
        if( px->plugin_window )
            PluginWindow_KeepHandleClear(px->plugin_window, picture);
        Touch_SetWorldView(
            px->touch,
            picture->world_entry.x,
            picture->world_entry.y,
            picture->world_entry.kind == UITREE_EMIT_WORLD ? picture->world_entry.w : 0,
            picture->world_entry.h);
    }
    else if( px->renderer_run.renderer->skip_frame )
        px->renderer_run.renderer->skip_frame(px->renderer_run.self);
    if( px->renderer_run.renderer->take_needs_resend )
        px->needs_resend |= px->renderer_run.renderer->take_needs_resend(px->renderer_run.self);
    if( picture )
        px->loading = picture->loading_percent >= 0;
    /* To a person's browser, never from a recording. */
    if( picture && picture->open_url && !px->config->recording && !px->config->play_path )
        (void)PlatformWindow_OpenUrl(px->window, picture->open_url);
    px->frame_count++;
    if( px->config->bmp_path[0] && px->frame_count == px->config->bmp_frame )
        write_final_bmp(px);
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
    px->keyboard_is_open = shown;
    PlatformWindow_SetTextInput(px->window, shown || px->config->mobile.density_percent > 0);
}

uint64_t
PlatformX_TakeSleptMs(struct PlatformX* px)
{
    uint64_t const all_ms = PlatformWindow_AsleepMs();
    uint64_t const ms = all_ms > px->reported_sleep_ms ? all_ms - px->reported_sleep_ms : 0;

    px->reported_sleep_ms = all_ms;
    return ms;
}

bool
PlatformX_TakeNeedsResend(struct PlatformX* px)
{
    bool const is = px->needs_resend;

    px->needs_resend = false;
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
        uint64_t const part_ms = (when_us - now) / (uint64_t)px->config->clock_divisor * 3 / 4000;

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
    if( !hurries && (px->fast_forward || px->clock_start_us == 0) )
    {
        px->clock_start_us = now_us(px);
        TORI_TELEM_LINE(PACER, "pacer: by the clock from here\n");
    }
    px->fast_forward = hurries;
}

bool
PlatformX_SleepAndPump(
    struct PlatformX* px,
    struct IoQueue* io,
    uint64_t when_us)
{
    assert(px);
    if( px->config->game.frame_locked ||
        now_us(px) + 2000u * (uint64_t)px->config->clock_divisor >= when_us )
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
    if( px->fast_forward || !network || when_us >= next_us ||
        next_us - when_us < STEP_BEFORE_PICTURE_US )
        return false;
    sleep_until(px, when_us);
    Transport_PumpNetwork(px->transport, network, bus, cycle);
    return true;
}

void
PlatformX_FinishFrame(
    struct PlatformX* px,
    uint64_t next_us)
{
    uint64_t const end_us = now_us(px);

    assert(px);
    ToriTelemetry_FrameWorkEnd(end_us);
    FrameReport_AddFrame(px->began_us, end_us, px->has_drawn);
    /* What the frame said, in one write, out of the wait's time. */
    CrashReport_FlushStderr();
    PlatformSound_Update(px->sound);
    if( px->config->game.frame_locked )
        return;
    px->next_frame_us = next_us;
    if( px->fast_forward && end_us < next_us )
        px->skipped_wait_us += next_us - end_us;
}

void
PlatformX_WaitUntil(
    struct PlatformX* px,
    uint64_t when_us)
{
    PlatformX_FinishFrame(px, when_us);
    if( !px->config->game.frame_locked )
        sleep_until(px, when_us);
}

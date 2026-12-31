#include "game/game_core.h"

#include "chat/word_filter.h"
#include "cmd/cmdbus.h"
#include "configs/configs.h"
#include "game/accounts.h"
#include "game/background_tasks.h"
#include "game/core.h"
#include "game/game_host.h"
#include "game/plugin_changes.h"
#include "game/protocol_table.h"
#include "game/revision_rules.h"
#include "game/rs_cs2_host.h"
#include "game/scene_loads.h"
#include "game/settings_changes.h"
#include "game/world_changes.h"
#include "mem/torirs_mem.h"
#include "net/proto/proto_adapt.h"
#include "painter/world_painter.h"
#include "painters/painters.h"
#include "pluginwindow/plugin_page.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"
#include "settingspickers/settings_pickers.h"
#include "sound/sound.h"
#include "telemetry/telemetry.h"
#include "toridraw_model.h"
#include "world/appearance_cache.h"
#include "world/entities.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* [frame] work_slice_*: the owner's, by revision. */
static void
apply_frame_tiers(
    struct FrameTiming* timing,
    struct WorkSliceRule const* rule)
{
    struct FrameTierSettings tiers = FrameTier_GetDefaultSettings();

    assert(rule->step_count <= FRAME_TIER_MAX);
    tiers.fps_count = rule->step_count;
    for( int i = 0; i < rule->step_count; i++ )
        tiers.fps[i] = rule->step_fps[i];
    tiers.free_percent = rule->free_percent;
    FrameTiming_SetTiers(timing, &tiers);
}

struct GameCore*
GameCore_New(
    struct GameConfig const* config,
    struct GameHost const* host)
{
    struct GameCore* const core = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*core));
    struct SessionServer server;

    assert(core);
    assert(config);
    assert(config->revision);
    assert(host);
    core->config = *config;
    core->revision = config->revision;
    core->rules.features = core->revision->features;
    core->rules.camera = core->revision->profile.camera;
    core->window_width = config->canvas_width;
    core->window_height = config->canvas_height;
    core->host = host;
    core->features = host->features;
    core->bus = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*core->bus));
    assert(core->bus);
    CmdBus_Init(core->bus);
    FrameTiming_Init(&core->timing, config->frame_locked, config->steps_by_clock);
    apply_frame_tiers(&core->timing, &core->revision->profile.frame.work_slice);
    core->loading_percent = -1;
    core->picture_dirty = true;

    core->scheduler = GameCoreScheduler_New(GameHost_ForScheduler(host), config->frame_locked);
    core->background = Background_New(core->scheduler, host->worker, config->frame_locked);
    core->main_strand = Strand_New(core->scheduler, "main", STRAND_BEFORE_FRAME);
    core->startup_strand = Strand_New(core->scheduler, "startup", STRAND_NO_GUARANTEE);
    core->save_strand = Strand_New(core->scheduler, "saves", STRAND_NO_GUARANTEE);

    core->cache_reader = CacheReader_New(
        &core->revision->cache,
        RevisionRules_CacheLimits(&core->revision->profile),
        GameCoreScheduler_GetTaskQueue(core->scheduler),
        Background_Workers(core->background));
    core->cache_reader->has_worker_thread =
        Background_HasThread(core->background) && GameCore_HasRoomForTwoMaps(core);
    CacheReader_SetLowMemoryRules(core->cache_reader, &core->revision->lowmem);
    core->configs = Configs_New(core->cache_reader->provider);
    core->protocol = GameCore_FindProtocolTable(core->revision);
    server = RevisionRules_MakeSessionServer(core->revision, core->protocol);
    core->session = Session_New(&server);
    GameCore_InitLogin(core);
    VarPManager_Init(&core->varps);
    VarCManager_Init(&core->varcs);
    RS_PlayerStats_Init(&core->stats);
    InvManager_Init(&core->invs);
    RS_Chat_Init(&core->chat, config->user);
    RS_Social_Init(&core->friends);
    LootStore_Init(&core->loot);
    RS_InteractionMode_Reset(&core->interaction_modes);
    MiniMap_Reset(&core->minimap);
    Overlays_Init(&core->overlays);
    HighlightSnapshots_Init(&core->highlights);
    Device_Init(&core->device);
    core->world = GameWorld_New();
    core->actors = Actors_New();
    core->painter = WorldPainter_New();
    GameWorld_SetRules(core->world, RevisionRules_MakeWorldRules(&core->rules.features));
    MapLoading_Init(&core->map_loading, GameCore_GetDeferredPacketSize());

    if( core->features.has_plugin_window ) /* before the platform has said anything of it */
        core->plugin_page = PluginPage_New();
    core->tasks_stopped = TASKS_IDLE;
    core->sound_random_state = 0x9e3779b9u;
    core->starting = true;
    Strand_PostTask(core->startup_strand, CreateTask_Startup(core));
    return core;
}

static void
print_run_summary(struct GameCore const* core)
{
    struct FrameTiming const* const t = &core->timing;
    uint32_t const turns = GameCoreScheduler_GetTurnCount(core->scheduler);

    if( core->config.frame_locked )
        TORI_TELEM_LINE(
            PACER, "run: %u frames without a clock, %u turns of Tasks\n", t->frames, turns);
    else
        TORI_TELEM_LINE(
            PACER,
            "run: %u frames, the longest %.1f ms, %u later than their length, %u turns of Tasks, "
            "%u tier changes, steps during long frames %u times, %d fps at the end\n",
            t->frames,
            (double)t->longest_frame_us / 1000.0,
            t->late_frames,
            turns,
            t->tier_changes,
            t->steps_between_frames,
            FrameTiming_GetTierFps(t));
    if( ToriTelemetry_Level(TORI_TELEM_SRC_PACER) > 0 )
    {
        GameCoreScheduler_PrintWorkCosts(core->scheduler);
        Background_PrintJobCounts(core->background);
    }
    if( ToriTelemetry_Level(TORI_TELEM_SRC_SCAN_METER) > 0 )
        TORI_TELEM_LINE(
            SCAN_METER,
            "scan_meter: %u frames in the world in which nothing of the interface changed\n",
            core->steady_frames);
}

void
GameCore_SaveLastChanges(struct GameCore* core)
{
    assert(core);
    GameCore_SavePendingSettings(core);
    GameCore_SavePendingToken(core);
    GameCore_SavePendingPluginSettings(core);
    /* And whatever else can go on has a turn. */
    GameCoreScheduler_BeginGuaranteedTurns(core->scheduler);
}

bool
GameCore_IsEverythingSaved(struct GameCore const* core)
{
    assert(core);
    return Strand_CountTasks(core->save_strand) == 0;
}

void
GameCore_Free(struct GameCore* core)
{
    if( !core )
        return;
    print_run_summary(core);
    GameCore_PrintUnhandledPackets(core);
    TORI_TELEM_LINE(
        MEM, "run: %.1f MB held at its end\n", (double)ToriMem_LiveTotal() / (1024.0 * 1024.0));
    GameCore_FreePlugins(core); /* they let go of what they hold, everywhere */
    PluginPage_Free(core->plugin_page);
    GameCore_StopMapLibrary(core);
    GameCoreScheduler_FreeTasks(
        core->scheduler); /* the Tasks first: they point into all the rest */
    Background_Free(core->background);
    Strand_Free(core->save_strand);
    Strand_Free(core->startup_strand);
    Strand_Free(core->main_strand);
    GameCore_DestroyLogin(core);
    GameCore_FreeMapLibrary(core);

    GameCore_FreeScripts(core);
    GameCore_CloseTitle(core);
    SettingsPickers_Free(core->settings_pickers);
    GameCore_FreeInterface(core);
    GameCore_FreeLoadingBox(core);
    Sound_Free(core->sound);
    MiniMap_Free(&core->minimap);
    GameCore_FreeClientSprites(core);
    GameCore_FreeWorldMap(core);
    Overlays_Free(&core->overlays);
    GameCore_FreePainterMaps(core);
    GameWorld_Free(core->world);
    AppearanceCache_Free(core->appearance_cache);
    WordFilter_Free(core->word_filter);
    Actors_Free(core->actors);
    ServerMapList_Free(&core->server_maps);
    SceneLoads_FreeScene(core->scene); /* the renderer lets go of all it was told */
    ToriDraw_NormalsPoolDrain();       /* that lighting left for the next model */
    painter_buffer_free(core->world_paint_order);
    WorldPainter_Free(core->painter);
    EntityInfoScratch_Free(&core->info_lists);
    RS_Chat_Free(&core->chat);
    LootStore_Free(&core->loot);
    InvManager_Free(&core->invs);
    VarPManager_Free(&core->varps);
    VarCManager_Free(&core->varcs);
    Session_Free(core->session);
    ProtoAdapt_FreePools(); /* what the protocol's table has read packets in */
    Device_Free(&core->device);
    Configs_Free(core->configs);
    CacheReader_Free(core->cache_reader);

    GameCoreScheduler_Free(core->scheduler);
    ToriMem_Free(ToriMem_Session(), core->sequence_items);
    ToriMem_Free(ToriMem_Session(), core->pending_spotanims);
    ToriMem_Free(ToriMem_Process(), core->accounts);
    ToriMem_Free(ToriMem_Process(), core->settings);
    ToriMem_Free(ToriMem_Process(), core->bus);
    ToriMem_Free(ToriMem_Process(), core);
}

void
GameCore_WriteStatus(
    struct GameCore const* core,
    char* to,
    size_t size)
{
    struct World const* const map =
        GameWorld_HasMap(core->world, WORLDVIEW_ROOT) ? GameWorld_GetRootMap(core->world) : NULL;

    assert(to);
    snprintf(
        to,
        size,
        "%s, step %llu, server tick %d, map at zone %d,%d%s, %d Tasks, %d fps, %.0f MB",
        core->starting               ? "startup"
        : Title_IsOpen(&core->title) ? "title"
        : core->connection_lost      ? "the link is lost"
                                     : "in the game",
        (unsigned long long)core->step_count,
        core->server_tick_count,
        map ? map->_base_tile_x >> 3 : -1,
        map ? map->_base_tile_z >> 3 : -1,
        core->map_tasks[WORLDVIEW_ROOT] ? " and another on its way" : "",
        GameCoreScheduler_CountTasks(core->scheduler),
        FrameTiming_GetTierFps(&core->timing),
        (double)ToriMem_LiveTotal() / (1024.0 * 1024.0));
}

struct ToriRS_CmdBus*
GameCore_CommandBus(struct GameCore* core)
{
    assert(core);
    return core->bus;
}

struct ToriRS_Network*
GameCore_GetNetwork(struct GameCore* core)
{
    assert(core);
    return Session_Network(core->session);
}

uint64_t
GameCore_GetCycle(struct GameCore const* core)
{
    assert(core);
    return core->step_count;
}

struct Picture const*
GameCore_GetPicture(struct GameCore const* core)
{
    assert(core);
    return core->was_painted ? &core->picture : NULL;
}

uint32_t
GameCore_FrameDurationUs(struct GameCore const* core)
{
    assert(core);
    return FrameTiming_FrameDurationUs(&core->timing, GameCore_GetMaxFps(core));
}

void
GameCore_SetMemoryUsed(
    struct GameCore* core,
    uint64_t bytes)
{
    assert(core);
    core->memory_used = bytes;
}

char const*
GameCore_TakePageToOpen(struct GameCore* core)
{
    static char page[sizeof(core->page_to_open)];

    assert(core);
    if( !core->page_to_open[0] )
        return NULL;
    memcpy(page, core->page_to_open, sizeof(page));
    core->page_to_open[0] = '\0';
    return page;
}

void
GameCore_AddSleepTime(
    struct GameCore* core,
    uint64_t ms)
{
    assert(core);
    Session_AddSleepTime(core->session, ms);
}

void
GameCore_ResendToRenderer(struct GameCore* core)
{
    assert(core);
    if( !core->scene )
        return; /* it will be told all as it comes */
    GameCoreScheduler_StartTask(core->scheduler, CreateTask_SceneResend(core->scene));
    GameCore_RecheckInterfaceAssets(core);
    core->picture_dirty = true;
}

int
GameCore_GetRendererChoice(struct GameCore const* core)
{
    assert(core);
    return core->cs2 && core->features.renderer.available ? RS_CS2Host_RendererRequest(core->cs2)
                                                          : -1;
}

void
GameCore_SetLoadingPercent(
    struct GameCore* core,
    int percent)
{
    assert(core);
    assert(percent >= -1);
    assert(percent <= 100);
    core->loading_percent = percent;
    if( percent < 0 )
        core->loading_text[0] = '\0';
    core->picture_dirty = true;
}

void
GameCore_ShowTextScreen(
    struct GameCore* core,
    char const* words)
{
    assert(core);
    assert(words);
    snprintf(core->loading_text, sizeof(core->loading_text), "%s", words);
    core->picture_dirty = true;
}

/* The startup Task: on its own strand, for it waits. */
#include "game/accounts.h"
#include "game/background_tasks.h"
#include "game/cache_reader.h"
#include "game/core.h"
#include "game/music_2004.h"
#include "game/paint.h"
#include "game/settings_changes.h"
#include "game/sound_changes.h"
#include "game/startup_cache.h"
#include "mem/torirs_mem.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "scheduler/io_queue.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Of the bar. */
enum
{
    CACHE_WEIGHT = 5,
    CONFIGS_WEIGHT = 60,
    INTERFACES_WEIGHT = 20,
    REST_WEIGHT = 15
};

struct Task_Startup
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk io_request;
    struct pt pt;
    struct GameCore* core;
};

static bool
is_dat1_cache(struct GameCore const* core)
{
    return core->revision->cache.epoch != RSCACHE_EPOCH_DAT2;
}

static int
get_interfaces_percent(struct GameCore const* core)
{
    return is_dat1_cache(core) ? GameCore_GetDat1InterfacesPercent(core)
                               : GameCore_GetDat2InterfacesPercent(core);
}

int
GameCore_GetStartupPercent(struct GameCore const* core)
{
    assert(core);
    return (core->cache_check.percent * CACHE_WEIGHT +
            core->cache_reader->configs_percent * CONFIGS_WEIGHT +
            get_interfaces_percent(core) * INTERFACES_WEIGHT +
            core->final_startup_percent * REST_WEIGHT) /
           100;
}

/* What is being loaded: a row of the revision's [preload:], by its archive, and how much of it is
 * there. Which files, and when, v4 decides itself: a type or a picture is loaded when it is first
 * shown. */
static char const*
get_startup_stage(
    struct GameCore const* core,
    int* percent)
{
    struct StartupWords const* const words = is_dat1_cache(core) ? &k_words_dat1 : &k_words_dat2;

    *percent = core->cache_check.percent;
    if( *percent < 100 )
        return ""; /* the lists of all */
    *percent = core->cache_reader->configs_percent;
    if( *percent < 100 )
        return words->configs;
    *percent = get_interfaces_percent(core);
    if( *percent < 100 )
        return words->interfaces;
    *percent = core->final_startup_percent;
    return core->final_startup_percent < STARTUP_FONTS_LOADED ? words->fonts
           : core->final_startup_percent < STARTUP_MAP_LOADED ? words->map
                                                              : words->sprites;
}

void
GameCore_ShowStartupProgress(struct GameCore* core)
{
    int percent;
    char const* const archive = get_startup_stage(core, &percent);
    struct RS_PreloadStep const* step = NULL;
    char const* words = NULL;

    for( int i = 0; i < core->revision->preload.count; i++ )
    {
        step = RS_Preload_At(&core->revision->preload, i);
        if( !archive[0] || strcmp(step->archive, archive) == 0 )
            break;
        step = NULL;
    }
    if( step )
        words = RS_LoginReplies_String(
            &core->revision->texts, archive[0] && step->fill_say[0] ? step->fill_say : step->say);
    core->loading_text[0] = '\0';
    if( words && words[0] )
        snprintf(core->loading_text, sizeof(core->loading_text), "%s - %d%%", words, percent);
    GameCore_SetLoadingPercent(core, GameCore_GetStartupPercent(core));
}

static void
finish_startup(struct GameCore* core)
{
    core->starting = false;
    TORI_TELEM_LINE(PACER, "startup: it took %u frames\n", core->timing.frames);
    GameCore_CreateMapLibrary(core);
    GameCore_ChooseClientType(core);
    GameCore_CreateScene(core);
    GameCore_CreateSound(core);
    SailingHelm_Reset(&core->sailing_helm, &core->revision->refs);
    GameCore_CreateInterface(core);
    GameCore_AddWorldLayer(core);
    GameCore_AddPointerNodes(core);
    GameCore_InitScripts(core);
    GameCore_InitPlugins(core);
    GameCore_SetLoadingPercent(core, -1);
    GameCore_OpenAccounts(core);
    if( GameCore_ResumeEarlierSession(core) )
        return;
    if( core->config.user && core->config.user[0] && !core->accounts )
        GameCore_LogIn(core, core->config.user, core->config.password);
    else
        GameCore_ShowTitle(core);
    GameCore_PlayTitleSong(core);
}

static enum ToriRS_TaskStep
startup_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_Startup* const self = (struct Task_Startup*)task;
    struct GameCore* const core = self->core;

    PT_BEGIN(&self->pt);
    /* Nothing is read of a cache that is out of date. */
    core->cache_check.changed_table = -1;
    IoQueue_PutV4Request(pass->door, &self->io_request, IO_CHECK_CACHE, &core->cache_check);
    TASK_AWAIT_READ(self, &self->io_request);
    ToriRS_IO_ClearItem(&self->io_request.item);
    GameCore_ShareCacheWithWorker(core);
    TASK_AWAIT_TASK(self, CreateTask_ReadConfigs(core->cache_reader, core->configs));
    TASK_AWAIT_TASK(
        self, is_dat1_cache(core) ? CreateTask_ReadDat1(core) : CreateTask_ReadDat2(core));
    TASK_AWAIT_TASK_IF(self, GameCore_CreateSettingsLoadTask(core));
    TASK_AWAIT_TASK_IF(self, GameCore_CreateMarkedTilesLoadTask(core));
    core->final_startup_percent = STARTUP_MAP_LOADED;
    TASK_AWAIT_TASK(self, CreateTask_ClientSprites(core));
    finish_startup(core);
    PT_END(&self->pt);
}

static void
startup_free(struct ToriRS_Task* task)
{
    ToriRS_IO_Drop(&((struct Task_Startup*)task)->io_request, task->completed);
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_TaskVTable const k_startup = { .step = startup_step, .free = startup_free };

struct ToriRS_Task*
CreateTask_Startup(struct GameCore* core)
{
    struct Task_Startup* const self = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_startup;
    snprintf(self->task.name, sizeof(self->task.name), "Startup");
    self->core = core;
    PT_INIT(&self->pt);
    return &self->task;
}

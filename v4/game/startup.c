/* The startup Task: on its own strand, for it waits. */
#include "configs/configs.h"
#include "game/accounts.h"
#include "game/background.h"
#include "game/core.h"
#include "game/old_music.h"
#include "game/paint.h"
#include "game/revision_rules.h"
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
    CACHE_PART = 5,
    CONFIGS_PART = 60,
    INTERFACES_PART = 20,
    REST_PART = 15
};

struct Task_Startup
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct GameCore* core;
};

static bool
has_old_cache(struct GameCore const* core)
{
    return core->revision->cache.epoch != RSCACHE_EPOCH_DAT2;
}

static int
interfaces_percent(struct GameCore const* core)
{
    return has_old_cache(core) ? GameCore_Dat1InterfacesPercent(core)
                               : GameCore_Dat2InterfacesPercent(core);
}

int
GameCore_StartupPercent(struct GameCore const* core)
{
    assert(core);
    return (core->cache_check.percent * CACHE_PART +
            Configs_StartupPercent(core->configs) * CONFIGS_PART +
            interfaces_percent(core) * INTERFACES_PART + core->startup_rest * REST_PART) /
           100;
}

/* What is being loaded: a row of the revision's [preload:], by its archive, and how much of it is
 * there. Which files, and when, v4 decides itself: a type or a picture is loaded when it is first
 * shown. */
static char const*
stage(
    struct GameCore const* core,
    int* percent)
{
    struct StartupWords const* const words = has_old_cache(core) ? &k_words_dat1 : &k_words_dat2;

    *percent = core->cache_check.percent;
    if( *percent < 100 )
        return ""; /* the lists of all */
    *percent = Configs_StartupPercent(core->configs);
    if( *percent < 100 )
        return words->configs;
    *percent = interfaces_percent(core);
    if( *percent < 100 )
        return words->interfaces;
    *percent = core->startup_rest;
    return core->startup_rest < STARTUP_FONTS_HERE ? words->fonts
           : core->startup_rest < STARTUP_MAP_HERE ? words->map
                                                   : words->sprites;
}

void
GameCore_ShowStartup(struct GameCore* core)
{
    int percent;
    char const* const archive = stage(core, &percent);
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
            &core->revision->words, archive[0] && step->fill_say[0] ? step->fill_say : step->say);
    core->loading_words[0] = '\0';
    if( words && words[0] )
        snprintf(core->loading_words, sizeof(core->loading_words), "%s - %d%%", words, percent);
    GameCore_SetLoading(core, GameCore_StartupPercent(core));
}

static void
finish(struct GameCore* core)
{
    core->starting = false;
    TORI_TELEM_LINE(PACER, "startup: it took %u frames\n", core->timing.frames);
    GameCore_OpenLibrary(core);
    GameCore_ChooseClientType(core);
    GameCore_OpenScene(core);
    GameCore_OpenSound(core);
    SailingHelm_Reset(&core->sailing_helm, &core->revision->refs);
    GameCore_StartInterface(core);
    GameCore_OpenOverlays(core);
    GameCore_InitPointerInput(core);
    GameCore_OpenScripts(core);
    GameCore_OpenPlugins(core);
    GameCore_SetLoading(core, -1);
    GameCore_OpenAccounts(core);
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
    IoQueue_PutOwn(pass->door, &self->ask, IO_CHECK_CACHE, &core->cache_check);
    TASK_AWAIT_READ(self, &self->ask);
    ToriRS_IO_ClearItem(&self->ask.item);
    GameCore_ShareCacheWithWorker(core);
    TASK_AWAIT_TASK(
        self,
        CreateTask_ConfigsStartup(
            core->configs,
            &core->revision->cache,
            RevisionRules_ConfigsKeep(&core->revision->profile)));
    TASK_AWAIT_TASK(
        self, has_old_cache(core) ? CreateTask_ReadDat1(core) : CreateTask_ReadDat2(core));
    TASK_AWAIT_TASK_IF(self, GameCore_ReadSettings(core));
    core->startup_rest = STARTUP_MAP_HERE;
    TASK_AWAIT_TASK(self, CreateTask_ClientSprites(core));
    finish(core);
    PT_END(&self->pt);
}

static void
startup_free(struct ToriRS_Task* task)
{
    ToriRS_IO_Drop(&((struct Task_Startup*)task)->ask, task->completed);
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

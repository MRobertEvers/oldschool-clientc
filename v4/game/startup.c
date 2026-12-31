/* The startup Task: on its own strand, for it waits. */
#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_resident.h"
#include "engine/dat2/dat2_tasks.h"
#include "game/account_part.h"
#include "game/background_part.h"
#include "game/core.h"
#include "game/game_host.h"
#include "game/paint_part.h"
#include "game/revision_rules.h"
#include "game/settings_part.h"
#include "game/sound_part.h"
#include "mem/torirs_mem.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Of the bar. */
enum
{
    REVISION_PART = 5,
    CACHE_PART = 10,
    CONFIGS_PART = 45,
    INTERFACES_PART = 25,
    REST_PART = 15
};
/* Of the rest: GameCore.startup_rest. */
enum
{
    FONTS_HERE = 50,
    MAP_HERE = 80
};

struct Task_Startup
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    int fonts;   /* that are not here yet */
    size_t held; /* before the fonts, for the telemetry */
};

static struct Dat2ResidentTable const*
table_of(
    struct GameCore const* core,
    enum RSCache_Dat2Table table)
{
    return ((struct Dat2BuildCache const*)Configs_Provider(core->configs))->resident[table];
}

static struct Dat2ResidentTable const*
fonts_of(struct GameCore const* core)
{
    return table_of(core, RSCACHE_DAT2_TABLE_FONTS);
}

static int
cache_percent(struct GameCore const* core)
{
    return core->host->cache_percent ? core->host->cache_percent(core->host->user) : 100;
}

/* All interface files and all scripts. */
static int
interfaces_percent(struct GameCore const* core)
{
    struct Dat2ResidentTable const* interfaces;
    struct Dat2ResidentTable const* scripts;

    if( core->startup_rest > 0 )
        return 100;
    if( Configs_StartupPercent(core->configs) < 100 )
        return 0;
    interfaces = table_of(core, RSCACHE_DAT2_TABLE_INTERFACES);
    scripts = table_of(core, RSCACHE_DAT2_TABLE_CLIENTSCRIPT);
    if( !interfaces || !scripts )
        return 0;
    return (interfaces->held_groups + scripts->held_groups) * 100 /
           (interfaces->id_count + scripts->id_count);
}

int
GameCore_StartupPercent(struct GameCore const* core)
{
    assert(core);
    if( core->revision->percent < 100 )
        return core->revision->percent * REVISION_PART / 100;
    return REVISION_PART +
           (cache_percent(core) * CACHE_PART +
            Configs_StartupPercent(core->configs) * CONFIGS_PART +
            interfaces_percent(core) * INTERFACES_PART + core->startup_rest * REST_PART) /
               100;
}

/* What is being loaded: a row of the revision's [preload:], by its archive, and how much of it is
 * there. Which files, and when, v4 decides itself: a type or a picture is loaded when it is first
 * shown. NULL: the revision is not read yet. */
static char const*
stage(
    struct GameCore const* core,
    int* percent)
{
    *percent = cache_percent(core);
    if( core->revision->percent < 100 )
        return NULL;
    if( *percent < 100 )
        return ""; /* the lists of all */
    *percent = Configs_StartupPercent(core->configs);
    if( *percent < 100 )
        return "configs";
    *percent = interfaces_percent(core);
    if( *percent < 100 )
        return "interfaces";
    *percent = core->startup_rest;
    return core->startup_rest < FONTS_HERE ? "fontmetrics"
           : core->startup_rest < MAP_HERE ? "worldmap"
                                           : "sprites";
}

void
GameCore_ShowStartup(struct GameCore* core)
{
    int percent;
    char const* const archive = stage(core, &percent);
    struct RS_PreloadStep const* step = NULL;
    char const* words = NULL;

    for( int i = 0; archive && i < core->revision->preload.count; i++ )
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

/* NULL: the cache has none by this number, or it is here. */
static struct ToriRS_Task*
load_font(
    struct GameCore const* core,
    int id)
{
    return Dat2Resident_Has(fonts_of(core), id)
               ? CreateTask_Dat2FontLoad(Configs_Provider(core->configs), id)
               : NULL;
}

/* [frame] work_slice_*: the owner's, by revision. */
static void
take_tiers(struct GameCore* core)
{
    struct WorkSliceRule const* const rule = &core->revision->profile.frame.work_slice;
    struct FrameTierSettings* const settings = &core->tier_settings;

    assert(rule->step_count <= FRAME_TIER_MAX);
    settings->fps_count = rule->step_count;
    for( int i = 0; i < rule->step_count; i++ )
        settings->fps[i] = rule->step_fps[i];
    settings->free_percent = rule->free_percent;
    settings->loading_box = rule->loading_bar != 0;
    settings->near_ms = rule->near_ms;
    FrameTier_Init(&core->tier, settings);
}

static void
finish(struct GameCore* core)
{
    core->starting = false;
    TORI_TELEM_LINE(PACER, "startup: it took %u frames\n", core->tally.frames);
    GameCore_OpenLibrary(core);
    GameCore_ChooseClientType(core);
    GameCore_OpenScene(core);
    GameCore_OpenSound(core);
    GameCore_OpenSailing(core);
    GameCore_StartInterface(core);
    GameCore_OpenOverlays(core);
    GameCore_InitPointerInput(core);
    GameCore_OpenScripts(core);
    GameCore_OpenWorldMap(core);
    GameCore_OpenPlugins(core);
    GameCore_SetLoading(core, -1);
    GameCore_OpenAccounts(core);
    if( core->config.user && core->config.user[0] && !core->accounts )
        Session_Login(core->session, core->config.user, core->config.password);
    else
        GameCore_ShowTitle(core);
}

static enum ToriRS_TaskStep
startup_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_Startup* const self = (struct Task_Startup*)task;
    struct GameCore* const core = self->core;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(self, CreateTask_RevisionStartup(core->revision));
    take_tiers(core);
    GameWorld_SetRules(core->world, RevisionRules_World(&core->revision->features));
    if( core->revision->protocol )
        Session_SetRevision(
            core->session,
            core->revision->protocol,
            core->revision->manifest.client_version,
            core->revision->pack);
    /* Nothing is read of a cache that is out of date. */
    while( cache_percent(core) < 100 )
        TASK_AWAIT_NEXT_FRAME(self, core->scheduler);
    GameCore_ShareCacheWithWorker(core);
    TASK_AWAIT_TASK(
        self,
        CreateTask_ConfigsStartup(
            core->configs,
            &core->revision->cache,
            RevisionRules_ConfigsKeep(&core->revision->profile)));
    /* Varps first: their types make the values anew. */
    TASK_AWAIT_TASK(self, CreateTask_Dat2VarpLoad(Configs_Provider(core->configs), &core->varps));
    TASK_AWAIT_TASK(self, CreateTask_Dat2VarbitLoad(Configs_Provider(core->configs), &core->varps));
    /* All interface files and all scripts: neither of them ever waits. */
    TASK_AWAIT_TASK(self, CreateTask_Dat2ResidentLoad(Configs_Provider(core->configs)));
    /* And the fonts. Without one v3 unpacks its widths anew each time that a script measures a
     * text: 7 ms of the login's one GameCore_Step. */
    self->held = ToriMem_LiveTotal();
    core->startup_rest = 1;
    for( int font = 0; font < fonts_of(core)->id_count; font++ )
        (void)Task_Spawn(task, load_font(core, font), &self->fonts);
    TASK_AWAIT_TASKS(self, self->fonts);
    TORI_TELEM_LINE(
        MEM,
        "startup: %d fonts hold %.0f KB\n",
        fonts_of(core)->held_groups,
        (double)(ToriMem_LiveTotal() - self->held) / 1024.0);
    /* The world map's areas, which scripts ask about, and its icons and picture (v3: a script that
     * opens it may list them at once). */
    core->startup_rest = FONTS_HERE;
    TASK_AWAIT_TASK_IF(self, CreateTask_WorldMapAreasLoad(Configs_Provider(core->configs)));
    TASK_AWAIT_TASK_IF(self, CreateTask_WorldMapLoad(Configs_Provider(core->configs)));
    TASK_AWAIT_TASK_IF(self, GameCore_ReadSettings(core));
    core->startup_rest = MAP_HERE;
    TASK_AWAIT_TASK(self, CreateTask_ClientSprites(core));
    finish(core);
    PT_END(&self->pt);
}

static void
startup_free(struct ToriRS_Task* task)
{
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

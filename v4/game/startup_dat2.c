/* What startup reads of an Old School cache (dat2) once the configs are there. */
#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_resident.h"
#include "engine/dat2/dat2_tasks.h"
#include "game/cache_reader.h"
#include "game/core.h"
#include "game/startup_cache.h"
#include "mem/torirs_mem.h"
#include "playerdata/player_data.h"
#include "playerdata/variables.h"
#include "task/asyncio.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <stdio.h>

static struct Dat2ResidentTable const*
get_resident_table(
    struct GameCore const* core,
    enum RSCache_Dat2Table table)
{
    return ((struct Dat2BuildCache const*)Configs_Provider(core->configs))->resident[table];
}

static struct Dat2ResidentTable const*
get_font_table(struct GameCore const* core)
{
    return get_resident_table(core, RSCACHE_DAT2_TABLE_FONTS);
}

/* All interface files and all scripts. */
int
GameCore_GetDat2InterfacesPercent(struct GameCore const* core)
{
    struct Dat2ResidentTable const* interfaces;
    struct Dat2ResidentTable const* scripts;

    if( core->final_startup_percent > 0 )
        return 100;
    if( core->cache_reader->configs_percent < 100 )
        return 0;
    interfaces = get_resident_table(core, RSCACHE_DAT2_TABLE_INTERFACES);
    scripts = get_resident_table(core, RSCACHE_DAT2_TABLE_CLIENTSCRIPT);
    if( !interfaces || !scripts )
        return 0;
    return (interfaces->held_groups + scripts->held_groups) * 100 /
           (interfaces->id_count + scripts->id_count);
}

/* NULL: the cache has none by this number, or it is here. */
static struct ToriRS_Task*
create_font_load(
    struct GameCore const* core,
    int id)
{
    return Dat2Resident_Has(get_font_table(core), id)
               ? CreateTask_Dat2FontLoad(Configs_Provider(core->configs), id)
               : NULL;
}

struct Task_ReadDat2
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    int fonts;   /* that are not here yet */
    size_t held; /* before the fonts, for the telemetry */
};

static enum ToriRS_TaskStep
startup_dat2_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_ReadDat2* const self = (struct Task_ReadDat2*)task;
    struct GameCore* const core = self->core;

    PT_BEGIN(&self->pt);
    /* Varps first: their types make the values anew. */
    TASK_AWAIT_TASK(
        self,
        CreateTask_Dat2VarpLoad(
            Configs_Provider(core->configs), PlayerData_GetV3Data(core->player_data).varps));
    core->plain_speech_varp =
        PlayerData_FindVarpByClientCode(core->player_data, CLIENT_CODE_PLAIN_SPEECH);
    TASK_AWAIT_TASK(
        self,
        CreateTask_Dat2VarbitLoad(
            Configs_Provider(core->configs), PlayerData_GetV3Data(core->player_data).varps));
    /* All interface files and all scripts: neither of them ever waits. */
    TASK_AWAIT_TASK(self, CreateTask_Dat2ResidentLoad(Configs_Provider(core->configs)));
    /* And the fonts. Without one v3 unpacks its widths anew each time that a script measures a
     * text: 7 ms of the login's one GameCore_Step. */
    self->held = ToriMem_LiveTotal();
    core->final_startup_percent = 1;
    for( int font = 0; font < get_font_table(core)->id_count; font++ )
        (void)Task_Spawn(task, create_font_load(core, font), &self->fonts);
    TASK_AWAIT_TASKS(self, self->fonts);
    TORI_TELEM_LINE(
        MEM,
        "startup: %d fonts hold %.0f KB\n",
        get_font_table(core)->held_groups,
        (double)(ToriMem_LiveTotal() - self->held) / 1024.0);
    /* The world map's areas, which scripts ask about, and its icons and picture (v3: a script that
     * opens it may list them at once). */
    core->final_startup_percent = STARTUP_FONTS_LOADED;
    TASK_AWAIT_TASK_IF(self, CreateTask_WorldMapAreasLoad(Configs_Provider(core->configs)));
    TASK_AWAIT_TASK_IF(self, CreateTask_WorldMapLoad(Configs_Provider(core->configs)));
    PT_END(&self->pt);
}

static void
startup_dat2_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Process(), task);
}

struct ToriRS_Task*
CreateTask_ReadDat2(struct GameCore* core)
{
    static struct ToriRS_TaskVTable const k_read = { .step = startup_dat2_step,
                                                     .free = startup_dat2_free };
    struct Task_ReadDat2* const self = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_read;
    snprintf(self->task.name, sizeof(self->task.name), "ReadDat2");
    self->core = core;
    PT_INIT(&self->pt);
    return &self->task;
}

struct StartupWords const k_words_dat2 = {
    .configs = "configs",
    .interfaces = "interfaces",
    .fonts = "fontmetrics",
    .map = "worldmap",
    .sprites = "sprites",
};

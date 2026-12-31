/* What startup reads of a cache of 2004 (dat1) once the configs are there: what is left are the
 * variables' types, and the fonts and pictures that RevConfig names: the frame round the game, and
 * what the client itself draws with. There are no scripts and no world map. */
#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/dat1/dat1_tasks.h"
#include "engine/store_read.h"
#include "engine/uitree_builder/uitree_builder_manifest.h"
#include "game/cache_reader.h"
#include "game/chat_lines_2004.h"
#include "game/core.h"
#include "game/rs_social.h"
#include "game/startup_cache.h"
#include "mem/torirs_mem.h"
#include "playerdata/player_data.h"
#include "revision/revision.h"
#include "session/session.h"
#include "task/asyncio.h"

#include <assert.h>
#include <stdio.h>

enum
{
    FIRST_WORLD = 10, /* what the servers call it */
    SUMS = 9          /* the first is of the list itself */
};

struct Task_ReadDat1
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    int at;
    struct StoreRead sums;
};

/* A server of 2004 lets nobody in whose archives are not its own: the login says their sums. They
 * are the server's own list, or the manifest's for a cache on the disk. */
static void
set_login_checksums(struct Task_ReadDat1* self)
{
    struct BootManifest const* const said = &self->core->revision->manifest;
    int32_t sums[SUMS] = { 0 };
    int size = 0;
    uint8_t const* const bytes = (uint8_t const*)StoreRead_Dat1(&self->sums, &size);

    for( int i = 0; i < SUMS; i++ )
        if( said->jag_crc_set )
            sums[i] = said->jag_crc[i];
        else if( size >= SUMS * 4 )
            sums[i] = (int32_t)((uint32_t)bytes[i * 4] << 24 | (uint32_t)bytes[i * 4 + 1] << 16 |
                                (uint32_t)bytes[i * 4 + 2] << 8 | bytes[i * 4 + 3]);
    Session_SetChecksums(self->core->session, sums);
}

/* Who is on this world comes first, then who is on another; else as they came. */
static void
init_friend_order(struct RS_Social* friends)
{
    friends->node_id = FIRST_WORLD;
    RS_Social_SortReset(&friends->friend_sort);
    RS_Social_SortAppend(&friends->friend_sort, RS_SOCIAL_SORT_ONLINE_WORLD, true);
    RS_Social_SortAppend(&friends->friend_sort, RS_SOCIAL_SORT_ONLINE_STATUS, true);
}

static enum ToriRS_TaskStep
startup_dat1_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_ReadDat1* const self = (struct Task_ReadDat1*)task;
    struct GameCore* const core = self->core;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_STORE(
        self,
        Configs_Provider(core->configs),
        &self->sums,
        TaskArchiveBytes_SpaceKey(TASK_ARCHIVE_DAT1, RSCACHE_DAT1_DISK_TABLE_CONFIGS, 0));
    set_login_checksums(self);
    init_friend_order(&core->friends);
    TASK_AWAIT_TASK(self, CreateTask_LoadWordFilter(core));
    /* Varps first: their types make the values anew. */
    TASK_AWAIT_TASK(
        self,
        CreateTask_Dat1VarpLoad(
            Configs_Provider(core->configs), PlayerData_GetV3Data(core->player_data).varps));
    TASK_AWAIT_TASK(
        self,
        CreateTask_Dat1VarbitLoad(
            Configs_Provider(core->configs), PlayerData_GetV3Data(core->player_data).varps));
    core->final_startup_percent = 1;
    for( self->at = 0; self->at < core->revision->gameframe.font_count; self->at++ )
        TASK_AWAIT_TASK_IF(
            self,
            CreateTask_FontLoadByName(
                Configs_Provider(core->configs),
                core->revision->gameframe.fonts[self->at].font_name,
                core->revision->gameframe.fonts[self->at].cache_font_id));
    core->final_startup_percent = STARTUP_FONTS_LOADED;
    /* The title loads its own (title_requests.c). */
    for( self->at = 0; self->at < core->revision->gameframe.sprite_count; self->at++ )
        if( !core->revision->gameframe.sprites[self->at].group[0] )
            TASK_AWAIT_TASK_IF(
                self, CreateTask_NamedSprite(core, &core->revision->gameframe.sprites[self->at]));
    PT_END(&self->pt);
}

static void
startup_dat1_free(struct ToriRS_Task* task)
{
    StoreRead_End(&((struct Task_ReadDat1*)task)->sums);
    ToriMem_Free(ToriMem_Process(), task);
}

struct ToriRS_Task*
CreateTask_ReadDat1(struct GameCore* core)
{
    static struct ToriRS_TaskVTable const k_read = { .step = startup_dat1_step,
                                                     .free = startup_dat1_free };
    struct Task_ReadDat1* const self = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_read;
    snprintf(self->task.name, sizeof(self->task.name), "ReadDat1");
    self->core = core;
    PT_INIT(&self->pt);
    return &self->task;
}

/* They are among the configs' archives. */
int
GameCore_GetDat1InterfacesPercent(struct GameCore const* core)
{
    return core->cache_reader->configs_percent == 100 ? 100 : 0;
}

struct StartupWords const k_words_dat1 = {
    .configs = "config",
    .interfaces = "interface",
    .fonts = "title",
    .map = "title",
    .sprites = "media",
};

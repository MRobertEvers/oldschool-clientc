#include "engine/player_appearance.h"
#include "torirs_env.h"
#include "mem/torirs_mem.h"

#include "asyncio.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

int
PlayerAppearance_ResolveDefaultMale(
    struct CacheProvider* provider,
    struct PlayerAppearance* out)
{
    int found = 0;
    assert(provider && out);

    out->gender = 0;
    for( int i = 0; i < PLAYER_APPEARANCE_PARTS; i++ )
        out->kits[i] = -1;
    for( int i = 0; i < PLAYER_APPEARANCE_COLORS; i++ )
        out->colors[i] = 0;

    for( int id = 0; id < PLAYER_IDK_SCAN_MAX && found < PLAYER_APPEARANCE_PARTS; id++ )
    {
        struct ToriRS_Idk* idk;
        int part;
        if( !CacheProvider_IdkHas(provider, id) )
            continue;
        idk = CacheProvider_IdkGet(provider, id);
        if( !idk || idk->not_selectable )
            continue;
        part = idk->body_part_id;
        if( part >= 0 && part < PLAYER_APPEARANCE_PARTS && out->kits[part] < 0 )
        {
            out->kits[part] = id;
            found++;
        }
    }
    return found;
}

/* --- async prefetch of the default appearance's idk configs + models --- */

struct Task_PlayerAppearanceLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct CacheProvider* provider;
    /* NULL: load directly (see CreateTask_PlayerAppearanceLoad). */
    struct Assets* assets;
    int scan_i;
    int found;
    int kits[PLAYER_APPEARANCE_PARTS];
    int model_part;
    int model_i;
    /* Model loads counted on this task (Assets_Await). */
    int pending;
};

static void
player_try_record_kit(struct Task_PlayerAppearanceLoad* self, int id)
{
    struct ToriRS_Idk* idk;
    int part;
    if( !CacheProvider_IdkHas(self->provider, id) )
        return;
    idk = CacheProvider_IdkGet(self->provider, id);
    if( !idk || idk->not_selectable )
        return;
    part = idk->body_part_id;
    if( part >= 0 && part < PLAYER_APPEARANCE_PARTS && self->kits[part] < 0 )
    {
        self->kits[part] = id;
        self->found++;
    }
}

/* Sync helpers so the load loops keep no idk pointer live across a yield. */
static int
player_kit_model_count(struct CacheProvider* provider, int kit_id)
{
    struct ToriRS_Idk* idk;
    if( kit_id < 0 )
        return 0;
    idk = CacheProvider_IdkGet(provider, kit_id);
    return idk ? idk->model_ids_count : 0;
}

static int
player_kit_model_id(struct CacheProvider* provider, int kit_id, int i)
{
    struct ToriRS_Idk* idk;
    if( kit_id < 0 )
        return -1;
    idk = CacheProvider_IdkGet(provider, kit_id);
    if( !idk || i < 0 || i >= idk->model_ids_count )
        return -1;
    return idk->model_ids[i];
}

static enum ToriRS_TaskStep
Task_PlayerAppearanceLoad_Step(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct Task_PlayerAppearanceLoad* self = (struct Task_PlayerAppearanceLoad*)base;
    assert(self->provider);

    PT_BEGIN(&self->pt);

    /* Load every identity kit and record the first selectable one per body
     * part. The whole table is needed, not just the seven defaults: the design
     * screen's arrows step kit ids one at a time over the full IdkType table
     * (reference clientButton CC_CHANGE_*), so a kit that is not loaded is a
     * kit the player cannot cycle onto.
     *
     * Kit ids are contiguous from 0, so the first id the cache does not hold
     * is the end of the table. The table is ONE load (ASSET_CONFIG_IDK_TABLE:
     * the group is one archive, decoded whole), awaited once. Awaiting each
     * kit in turn made a chain of loads as long as the table -- 307 links on
     * rev 242, each a pump of the parallel queue and a step of this task --
     * and on the deferred queue each link was an idle round of the frame's
     * deferred pass, past the bound those rounds are held to. */
    (void)Assets_Await(
        self->assets, AssetKey_Make(ASSET_KIND_CONFIG, 0, ASSET_CONFIG_IDK_TABLE), &self->pending);
    TASK_AWAIT_ASSETS(&self->task, &self->pt, self->pending);
    for( self->scan_i = 0; self->scan_i < PLAYER_IDK_SCAN_MAX; self->scan_i++ )
    {
        if( !CacheProvider_IdkHas(self->provider, self->scan_i) )
            break;
        player_try_record_kit(self, self->scan_i);
    }

    if( torirs_env_anim_debug() )
        TORIRS_LOG("PlayerAppearanceLoad: scanned=%d found=%d kits=[%d,%d,%d,%d,%d,%d,%d]\n",
            self->scan_i,
            self->found,
            self->kits[0],
            self->kits[1],
            self->kits[2],
            self->kits[3],
            self->kits[4],
            self->kits[5],
            self->kits[6]);

    /* Every model the chosen kits name, asked of the table together: all on
     * the wire at once, rather than one awaited round trip per model. */
    for( self->model_part = 0; self->model_part < PLAYER_APPEARANCE_PARTS; self->model_part++ )
    {
        for( self->model_i = 0;
             self->model_i < player_kit_model_count(self->provider, self->kits[self->model_part]);
             self->model_i++ )
        {
            int const model_id =
                player_kit_model_id(self->provider, self->kits[self->model_part], self->model_i);
            if( model_id >= 0 )
                (void)Assets_Await(
                    self->assets, AssetKey_Make(ASSET_KIND_MODEL, model_id, 0), &self->pending);
        }
    }
    TASK_AWAIT_ASSETS(&self->task, &self->pt, self->pending);

    PT_END(&self->pt);
}

static void
Task_PlayerAppearanceLoad_Free(struct ToriRS_Task* base)
{
    struct Task_PlayerAppearanceLoad* self = (struct Task_PlayerAppearanceLoad*)base;
    /* Freed while it waits on the table: it must not count on a join that is
     * gone. */
    if( self->pending > 0 )
        Assets_Unjoin(self->assets, &self->pending);
    ToriMem_Free(ToriMem_Assets(), base);
}

static struct ToriRS_TaskVTable Task_PlayerAppearanceLoad_VTable = {
    .step = Task_PlayerAppearanceLoad_Step,
    .free = Task_PlayerAppearanceLoad_Free,
};

struct ToriRS_Task*
CreateTask_PlayerAppearanceLoad(struct CacheProvider* provider)
{
    struct Task_PlayerAppearanceLoad* task;
    assert(provider);
    assert(provider->assets);
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_PlayerAppearanceLoad_VTable;
    strncpy(task->task.name, "PlayerAppearanceLoad", sizeof(task->task.name) - 1);
    task->provider = provider;
    task->assets = provider->assets;
    for( int i = 0; i < PLAYER_APPEARANCE_PARTS; i++ )
        task->kits[i] = -1;
    PT_INIT(&task->pt);
    return &task->task;
}

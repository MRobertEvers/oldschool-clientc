#include "telemetry/telemetry.h"
#include "asyncio.h"
#include "mem/torirs_mem.h"
#include "cache/rscache_io.h"
#include "engine/cache_provider.h"
#include "engine/dat1/dat1_buildcache.h"
#include "engine/dat1/dat1_tasks.h"
#include "engine/torirs_component_from_rscache.h"
#include "engine/torirs_types.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/*
 * A dat1 ComponentPack: the requested subtree decoded from the encoded
 * interfaces store and converted, and its sprite refs resolved against the
 * media jagfile.
 *
 * Both sources are the boot's (task_dat1_preload.c, the profile's
 * [preload:interface] and [preload:media] steps): the preload decompresses
 * the two jagfiles and indexes the interfaces "data" file (ui/ifstore.h) on
 * the main queue under the loading bar, before the boot bakes anything. So
 * this task, on the provider's asset queue (the parallel queue; app.h, THE
 * FRAME CONTRACT), only decodes and converts the subtree and resolves its
 * sprite refs, in the pump it is first stepped in. It reads nothing and hands
 * nothing to another queue.
 *
 * Every host that reaches it preloads: the client (and so the map editor and
 * the web and phone builds) through its boot, and test-uitree-builder-dat1 by
 * running the same preload task before its build. A store that is not resident
 * is a boot that skipped its preload or a profile without the two steps, and
 * is asserted.
 */
struct Task_Dat1ComponentPackLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat1BuildCache* bc;
    /* Dat1 "iface_id" is the root component id of the requested subtree. */
    int iface_id;
};

/* Resolve dat1 sprite name refs into provider sprite ids. Runs after conversion
 * (the converter stays IO-free); the media jagfile is resident by then so every
 * decode is synchronous. */
static void
dat1_pack_resolve_sprite_refs(
    struct Dat1BuildCache* dat1_buildcache,
    struct ToriRS_ComponentPack* pack)
{
    for( int i = 0; i < pack->component_count; i++ )
    {
        struct ToriRS_Component* component = &pack->components[i];

        if( component->sprite_ref[0] != '\0' )
        {
            component->graphic =
                dat1_buildcache_sprite_ref_acquire(dat1_buildcache, component->sprite_ref);
            if( component->graphic < 0 && ToriTelemetry_DebugEnv("TORIRS_IF_DEBUG") )
                TORIRS_LOG("dat1 pack: sprite ref '%s' unresolved (com %d)\n",
                    component->sprite_ref,
                    component->id);
        }
        if( component->sprite_active_ref[0] != '\0' )
            component->graphic_active =
                dat1_buildcache_sprite_ref_acquire(dat1_buildcache, component->sprite_active_ref);
        /* A component that is not an inventory has no slot columns at all. */
        for( int slot = 0; component->inv_slots && slot < TORIRS_INV_SLOT_MAX; slot++ )
        {
            if( component->inv_slots->sprite_ref[slot][0] == '\0' )
                continue;
            component->inv_slots->graphic_id[slot] = dat1_buildcache_sprite_ref_acquire(
                dat1_buildcache, component->inv_slots->sprite_ref[slot]);
        }
    }
}

/*
 * The provider's ComponentPackDecode for dat1: the same conversion as the task
 * below, on the calling thread. The interfaces store and the media jagfile are
 * resident from the boot's preload (the header above), so this reads nothing.
 * NULL when the store has no such subtree, or the preload has not run.
 */
struct ToriRS_ComponentPack*
Dat1_ComponentPackDecodeResident(
    struct CacheProvider* provider,
    int iface_id)
{
    struct Dat1BuildCache* bc = (struct Dat1BuildCache*)provider;
    struct ToriRS_ComponentPack* pack;

    assert(provider);
    if( !dat1_buildcache_get_interfaces_store(bc) || !dat1_buildcache_get_media_2d_graphics_jagfile(bc) )
        return NULL;
    pack = ToriRS_ComponentPackFromRSCacheDat1(dat1_buildcache_get_interfaces_store(bc), iface_id);
    if( !pack )
        return NULL;
    dat1_pack_resolve_sprite_refs(bc, pack);
    return pack;
}

static enum ToriRS_TaskStep
Task_Dat1ComponentPackLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat1ComponentPackLoad* task = (struct Task_Dat1ComponentPackLoad*)task_base;
    struct ToriRS_ComponentPack* torirs_pack = NULL;

    (void)io;

    PT_BEGIN(&task->pt);

    /* The boot's preload left both (see the header). Component GRAPHIC/INV
     * sprite refs decode from the media jagfile; the subtree decodes from
     * the interfaces store. */
    assert(dat1_buildcache_get_media_2d_graphics_jagfile(task->bc));
    assert(dat1_buildcache_get_interfaces_store(task->bc));

    torirs_pack = ToriRS_ComponentPackFromRSCacheDat1(
        dat1_buildcache_get_interfaces_store(task->bc), task->iface_id);
    if( !torirs_pack )
    {
        TORIRS_ERR("Failed to convert dat1 component pack %d (store count=%d: no such record)\n",
            task->iface_id,
            IfStore_Count(dat1_buildcache_get_interfaces_store(task->bc)));
        PT_EXIT(&task->pt);
    }

    dat1_pack_resolve_sprite_refs(task->bc, torirs_pack);

    CacheProvider_ComponentPackAdd(&task->bc->base, task->iface_id, torirs_pack);

    PT_END(&task->pt);
}

static void
Task_Dat1ComponentPackLoad_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat1ComponentPackLoad_VTable = {
    .step = Task_Dat1ComponentPackLoad_Step,
    .free = Task_Dat1ComponentPackLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat1ComponentPackLoad(
    struct CacheProvider* provider,
    int iface_id)
{
    struct Dat1BuildCache* dat1_buildcache;
    struct Task_Dat1ComponentPackLoad* task;

    assert(provider);

    dat1_buildcache = (struct Dat1BuildCache*)provider;
    if( CacheProvider_ComponentPackHas(provider, iface_id) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat1ComponentPackLoad_VTable;
    strcpy(task->task.name, "Dat1ComponentPackLoad");
    task->bc = dat1_buildcache;
    task->iface_id = iface_id;
    PT_INIT(&task->pt);
    return &task->task;
}

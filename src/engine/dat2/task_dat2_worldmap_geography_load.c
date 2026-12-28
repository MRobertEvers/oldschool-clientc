#include "coop/bridge/coop_bridge.h"
#include "coop/kinds/coop_worldmap_region.h"
#include "telemetry/telemetry.h"
#include "mem/torirs_mem.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_types.h"

#include "asyncio.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/*
 * One map surface region's tiles (cache table 18), decoded by a sealed task
 * (coop/kinds/coop_worldmap_region.h). Nobody waits for one: the map draws its
 * background where a region has not come.
 *
 * A region either comes whole from a single compositemap record, or is stitched
 * from up to 64 chunk records. The whole region is one task: the renderer cannot
 * draw a half-decoded region, and the caller has one thing to wait on.
 */
/*
 * Where a record's tiles live.
 *
 * Up to OSRS 237 the compositemap record names its geography group and file
 * outright. From 238 the pair is gone (worldmap_icons_v2), and the group is
 * addressed by the destination region: table 18 is a sparse array indexed by
 * (dst_region_x << 8) | dst_region_y, one file per group. Verified against
 * cache.osrs239 / compositemap.wmc: every kind=1 group's file holds exactly
 * 64 * record_count tiles when keyed by dst region (0 mismatches); keying by
 * src region leaves 46 mismatched groups and 29 missing. The reference client
 * (class184.method5887) loads the same key from the display region's own
 * coords.
 *
 * The file *content* at that address is a headerless tile stream (EXCEPTIONS.md
 * B21): loc ids are plain u32, not BigSmart — see dat2_worldmap_geography.c's
 * worldmap_read_tile.
 */
static int
worldmap_geography_group(struct ToriRS_WorldMapRegionSource const* source)
{
    if( source->group_id >= 0 )
        return source->group_id;
    return ((source->dst_region_x & 0xFF) << 8) | (source->dst_region_y & 0xFF);
}

/*
 * Which file inside the geography group to read.
 *
 * Named composemap records (pre-238) carry file_id outright. Derived addressing
 * (OSRS >= 238, group_id < 0) used to hardcode 0, which only works for the main
 * map (area id 0): every other area's single-file group stores the *area id* as
 * the file id, so want=0 skipped the only file, Decode never ran, and the
 * renderer baked a solid background_colour — black. Measured:
 *   braindeath (area 4) -> skip file_id=4 want=0
 *   ancient_cavern (area 1) -> skip file_id=1 want=0
 */
static int
worldmap_geography_file(
    struct ToriRS_WorldMapRegionSource const* source,
    int area_id)
{
    if( source->file_id >= 0 )
        return source->file_id;
    return area_id & 0xFF;
}

struct Task_Dat2WorldMapGeographyLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    int key;
    int source_count;
    struct CoopWorldMapSource* sources;
    struct CoopJob job;
};

/*
 * An empty read, judged: is it the cache's answer, or a failure?
 *
 * Geography is a sparse table, so "no group" is ordinary -- an ocean region has
 * none, and publishing that region empty is what keeps the renderer from asking
 * every frame. But a group the table DOES list that came back empty is a read
 * that failed (a dropped JS5 socket, a browser storage error), and publishing
 * it empty baked a grey region that was marked complete and never asked for
 * again. No resident table cannot tell the two apart, and is taken as a
 * failure: asking again costs a read after the renderer's pause, deciding
 * "absent" costs the region for the session.
 */
static bool
worldmap_read_failed(
    struct Dat2BuildCache* bc,
    enum RSCache_Dat2Table table_id,
    int group)
{
    struct RSCache_ReferenceTable* table;

    assert(bc);
    if( !dat2_buildcache_reference_table_has(bc, table_id) )
        return true;
    table = dat2_buildcache_reference_table_get(bc, table_id);
    assert(table);
    return RSCache_ReferenceTableHasArchive(table, group);
}

/* What came of it, unless a read of it failed: then nothing is published, and
 * the renderer asks again. A region with no tiles is published empty, so that it
 * is drawn once as background and not asked for every frame. */
static void
publish(
    struct Task_Dat2WorldMapGeographyLoad const* task,
    struct CoopParcel const* part)
{
    struct CoopWorldMapRegionOut const* const out = COOP_PARCEL_READ_ROOT(part, struct CoopWorldMapRegionOut);
    bool failed = out->ground_missing >= 0 &&
                  worldmap_read_failed(task->bc, RSCACHE_DAT2_TABLE_WORLDMAP_GROUND, out->ground_missing);

    for( int i = 0; i < out->missing_count; i++ )
        failed |= worldmap_read_failed(task->bc, RSCACHE_DAT2_TABLE_WORLDMAP_GEOGRAPHY, out->missing[i]);
    if( ToriTelemetry_DebugEnv("TORIRS_WORLDMAP_DEBUG") )
        TORIRS_LOG("worldmap geography: key 0x%08x: %d of %d record(s) decoded, %d group(s) missing, %d tile(s) with locs\n",
            task->key, out->decoded, task->source_count, out->missing_count, out->tile_count);
    if( failed )
        TORIRS_ERR("worldmap geography: key 0x%08x read failed; not published\n", task->key);
    else if( !CacheProvider_WorldMapGeographyHas(&task->bc->base, task->key) )
        CacheProvider_WorldMapGeographyAdd(&task->bc->base, task->key, CoopWorldMapRegion_Open(part));
}

static enum ToriRS_TaskStep
Task_Dat2WorldMapGeographyLoad_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_Dat2WorldMapGeographyLoad* task =
        (struct Task_Dat2WorldMapGeographyLoad*)task_base;
    struct CoopParcel* part;

    (void)pass;
    PT_BEGIN(&task->pt);
    CoopJob_Start(task->bc->base.coop, &task->task, &task->job, COOP_KIND_WORLDMAP_REGION,
        (uint64_t)(uint32_t)task->key + 1u,
        CoopWorldMapRegion_In(CacheProvider_Profile(&task->bc->base), (task->key >> 24) & 0xFF, task->sources,
            task->source_count));
    COOP_AWAIT_PART(&task->pt, &task->job);
    part = CoopJob_TakePart(&task->job);
    assert(part);
    publish(task, part);
    CoopParcel_Free(part);
    PT_END(&task->pt);
}

static void
Task_Dat2WorldMapGeographyLoad_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2WorldMapGeographyLoad* task =
        (struct Task_Dat2WorldMapGeographyLoad*)task_base;

    CoopJob_End(&task->job);
    ToriMem_Free(ToriMem_Assets(), task->sources);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable Task_Dat2WorldMapGeographyLoad_VTable = {
    .step = Task_Dat2WorldMapGeographyLoad_Step,
    .free = Task_Dat2WorldMapGeographyLoad_Free,
};

/* `source` as the task takes it. From OldSchool 238 on a record names no group,
 * and its file has no header. */
static struct CoopWorldMapSource
source_in(
    struct ToriRS_WorldMapRegionSource const* source,
    int area_id)
{
    return (struct CoopWorldMapSource){ .group = worldmap_geography_group(source),
        .file = worldmap_geography_file(source, area_id),
        .headerless = source->group_id < 0,
        .kind = source->kind,
        .planes = source->planes,
        .region_x = source->dst_region_x,
        .region_y = source->dst_region_y,
        .zone_x = source->dst_chunk_x,
        .zone_y = source->dst_chunk_y };
}

struct ToriRS_Task*
CreateTask_Dat2WorldMapGeographyLoad(
    struct CacheProvider* provider,
    int key,
    struct ToriRS_WorldMapRegionSource const* sources,
    int source_count)
{
    struct Task_Dat2WorldMapGeographyLoad* task;

    assert(provider);

    if( source_count <= 0 )
        return NULL;
    assert(sources);
    if( CacheProvider_WorldMapGeographyHas(provider, key) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    task->task.vtable = &Task_Dat2WorldMapGeographyLoad_VTable;
    strcpy(task->task.name, "Dat2WorldMapGeographyLoad");
    task->bc = (struct Dat2BuildCache*)provider;
    task->key = key;
    task->source_count = source_count;
    task->sources = ToriMem_Alloc(ToriMem_Assets(), (size_t)source_count * sizeof(*task->sources));
    assert(task->sources);
    for( int i = 0; i < source_count; i++ )
        task->sources[i] = source_in(&sources[i], (key >> 24) & 0xFF);
    PT_INIT(&task->pt);
    return &task->task;
}

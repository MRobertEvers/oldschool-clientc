#include "mem/torirs_mem.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_types.h"
#include "engine/torirs_worldmap_from_rscache.h"
#include "coop/bridge/coop_bridge.h"
#include "coop/kinds/coop_worldmap_decode.h"

#include "asyncio.h"
#include "cache/rscache_io.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/*
 * The world map lives in three archives of table 19: "details" holds one file
 * per map area, "compositemap" holds that area's surface (which geography
 * regions make it up) and its map element icons, and "compositetexture" holds
 * the overview-pane PNG (clientCode 1401). The three list the same file ids,
 * so an area's composite attaches by id.
 *
 * It loads in the reference's two halves (struct ToriRS_WorldMapAreas):
 *
 *   THE AREAS, Task_Dat2WorldMapAreasLoad: "details" only, decoded inline,
 *   at boot -- the reference's boot state class78.field658 builds its world
 *   map and parses every area definition in one call (Statics.java:38805-
 *   38823, class652.method13748), so its scripts never find an area missing.
 *   A cheap decode: names, an origin and a handful of sections an area.
 *
 *   THE COMPOSITE, Task_Dat2WorldMapLoad (the assets table's
 *   ASSET_CONFIG_WORLDMAP): "compositemap" and "compositetexture", decoded
 *   by a sealed task (coop/kinds/coop_worldmap_decode.h) a file a part, because
 *   reading and decoding them is 10-13 ms on osrs243. The load fills the
 *   areas already on the provider IN PLACE in its last step (an area record
 *   never moves: struct ToriRS_WorldMapAreas). A provider with no areas yet (a
 *   host that did not boot: the editor's own load, a test) has them loaded
 *   first, by the areas task, awaited.
 *
 * The client's boot awaits the composite right after the areas (app_boot.c,
 * the reference's "Loading world map" step), so a booted client has it before
 * any script shows the map. No client script waits for it: one that reads the
 * map before it is loaded answers what the reference answers then, and the
 * World Map continuation (app/app_tasks_scripts.c) asks for it
 * (test-worldmap-load).
 */

/* ---- shared: the table and its archives ----------------------------------- */

static int
task_dat2_worldmap_resolve_archive_id(
    struct RSCache_ReferenceTable* table,
    char const* name,
    int unnamed_fallback_id)
{
    int name_hash;

    assert(table);

    name_hash = RSCache_ArchiveNameHashDat2((char*)name);
    for( int i = 0; i < table->archive_count; i++ )
    {
        if( RSCache_ReferenceTableIdentifier(table, i) == name_hash )
            return i;
    }
    /* OSRS 238+: details/compositemap/compositetexture may be unnamed; fall
     * back to archive id. */
    if( unnamed_fallback_id >= 0 && unnamed_fallback_id < table->archive_count &&
        RSCache_ReferenceTableHasArchive(table, unnamed_fallback_id) )
        return RSCache_ReferenceTableHasArchive(table, unnamed_fallback_id)
                   ? unnamed_fallback_id
                   : -1;
    return -1;
}

/* ---- Task_Dat2WorldMapAreasLoad: the areas half --------------------------- */

struct Task_Dat2WorldMapAreasLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    struct RSCache_Dat2DiskArchive* details;
};

/* Every file of "details", decoded into the areas half and put on the
 * provider, unless another load put areas there first: a published areas
 * object is never replaced, because the world map's view state points into
 * it. Inline: a few hundred microseconds against the osrs242 cache. */
static void
task_dat2_worldmap_areas_publish(struct Task_Dat2WorldMapAreasLoad* task)
{
    struct RSCache_FileList* files;
    struct RSCache_WorldMapArea* entries;
    struct ToriRS_WorldMapAreas* areas;
    int count = 0;

    files = RSCache_FileListNewFromDecode(task->details->data, task->details->data_size, task->details->file_count);
    if( !files || files->file_count <= 0 || !task->details->file_ids )
    {
        TORIRS_ERR("worldmap: failed to split the details archive\n");
        RSCache_FileListFree(files);
        return;
    }
    entries = ToriMem_Calloc(ToriMem_Assets(), (size_t)files->file_count, sizeof(*entries));
    assert(entries);
    for( int i = 0; i < files->file_count; i++ )
    {
        int file_id = task->details->file_ids[i];

        if( !RSCache_WorldMapAreaDecodeInplace(&entries[count], file_id, files->files[i], files->file_sizes[i]) )
        {
            /* A file that does not decode is left out. */
            TORIRS_ERR("worldmap: failed to decode area %d\n", file_id);
            RSCache_WorldMapAreaFreeInplace(&entries[count]);
            memset(&entries[count], 0, sizeof(entries[count]));
            continue;
        }
        count++;
    }
    areas = count > 0 ? ToriRS_WorldMapAreasFromRSCacheDat2(entries, count) : NULL;
    for( int i = 0; i < count; i++ )
        RSCache_WorldMapAreaFreeInplace(&entries[i]);
    ToriMem_Free(ToriMem_Assets(), entries);
    RSCache_FileListFree(files);

    if( !areas )
    {
        TORIRS_LOG("worldmap: no areas decoded\n");
        return;
    }
    if( CacheProvider_WorldMapAreasGet(&task->bc->base) )
    {
        ToriRS_WorldMapAreasFree(areas);
        return;
    }
    CacheProvider_WorldMapSet(&task->bc->base, areas);
}

static int
Task_Dat2WorldMapAreasLoad_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2WorldMapAreasLoad* task = (struct Task_Dat2WorldMapAreasLoad*)task_base;
    struct RSCache_ReferenceTable* table = NULL;
    int details_archive_id = -1;

    PT_BEGIN(&task->pt);

    /* Table 19 is the world map only in OldSchool; the RS2 branch keeps objs there. Ask
     * before loading, or a 643 cache renders obj configs as map areas. */
    if( !RSCache_IO_ProfileHasDat2Table(
            CacheProvider_Profile(&task->bc->base), RSCACHE_DAT2_TABLE_WORLDMAP) )
    {
        TORIRS_LOG("worldmap: this cache's branch has no world map table\n");
        PT_EXIT(&task->pt);
    }

    if( !dat2_buildcache_reference_table_has(task->bc, RSCACHE_DAT2_TABLE_WORLDMAP) )
    {
        RSCache_IO_Dat2ReferenceTableLoad(io, 0, RSCACHE_DAT2_TABLE_WORLDMAP);
        PT_YIELD(&task->pt);

        table = RSCache_IO_Dat2ReferenceTableDecode(io, 0);
        if( !table )
        {
            TORIRS_LOG("worldmap: no reference table (cache has no world map)\n");
            PT_EXIT(&task->pt);
        }
        dat2_buildcache_reference_table_add(task->bc, RSCACHE_DAT2_TABLE_WORLDMAP, table);
    }

    table = dat2_buildcache_reference_table_get(task->bc, RSCACHE_DAT2_TABLE_WORLDMAP);
    assert(table);

    details_archive_id = task_dat2_worldmap_resolve_archive_id(table, "details", 0);
    if( details_archive_id < 0 )
    {
        TORIRS_LOG("worldmap: no \"details\" archive in the world map table\n");
        PT_EXIT(&task->pt);
    }

    RSCache_IO_Dat2WorldMapArchiveLoad(io, 0, details_archive_id);
    PT_YIELD(&task->pt);

    task->details = RSCache_IO_Dat2WorldMapArchiveDecode(io, 0);
    if( !task->details )
    {
        TORIRS_ERR("worldmap: failed to load the \"details\" archive\n");
        PT_EXIT(&task->pt);
    }
    if( !task->details->file_ids || task->details->file_count <= 0 )
    {
        TORIRS_ERR("worldmap: the \"details\" archive lists no files\n");
        PT_EXIT(&task->pt);
    }
    task_dat2_worldmap_areas_publish(task);

    PT_END(&task->pt);
}

static void
Task_Dat2WorldMapAreasLoad_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2WorldMapAreasLoad* task = (struct Task_Dat2WorldMapAreasLoad*)task_base;

    RSCache_Dat2DiskArchiveFree(task->details);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2WorldMapAreasLoad_VTable = {
    .run = Task_Dat2WorldMapAreasLoad_Run,
    .free = Task_Dat2WorldMapAreasLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2WorldMapAreasLoad(struct CacheProvider* provider)
{
    struct Task_Dat2WorldMapAreasLoad* task;

    assert(provider);

    if( CacheProvider_WorldMapAreasGet(provider) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2WorldMapAreasLoad_VTable;
    strcpy(task->task.name, "Dat2WorldMapAreasLoad");
    task->bc = (struct Dat2BuildCache*)provider;
    PT_INIT(&task->pt);
    return &task->task;
}

/* ---- Task_Dat2WorldMapLoad: the composite half ---------------------------- */

/* An overview picture that has come: the area's once attached. */
struct WorldMapOverview
{
    int area_id;
    int width;
    int height;
    uint32_t* argb;
};

struct Task_Dat2WorldMapLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    struct CoopJob job;
    /* What has come. The parts of the surfaces are kept until the end; the
     * pictures are copied out as they come, a frame's work each. */
    struct CoopParcel** surfaces;
    int surface_count;
    struct WorldMapOverview* overviews;
    int overview_count;
};

/* Takes `part`. */
static void
take_part(
    struct Task_Dat2WorldMapLoad* task,
    struct CoopParcel* part)
{
    struct CoopWorldMapDecodeOut const* const out = COOP_PARCEL_READ_ROOT(part, struct CoopWorldMapDecodeOut);

    /* The bar: 33 once the first archive has been read, 66 the second, as the
     * reference's loader steps when its groups arrive, and on file by file
     * from each. 100 is the fill. */
    CacheProvider_WorldMapSetCompositePercent(
        &task->bc->base, (out->overview ? 66 : 33) + 33 * (out->file + 1) / out->file_count);
    if( !out->overview )
    {
        if( !task->surfaces )
            task->surfaces = ToriMem_Calloc(ToriMem_Assets(), (size_t)out->file_count, sizeof(*task->surfaces));
        assert(task->surfaces);
        task->surfaces[task->surface_count++] = part;
        return;
    }
    if( !task->overviews )
        task->overviews = ToriMem_Calloc(ToriMem_Assets(), (size_t)out->file_count, sizeof(*task->overviews));
    assert(task->overviews);
    {
        struct WorldMapOverview* const overview = &task->overviews[task->overview_count++];

        overview->area_id = out->area_id;
        overview->width = out->width;
        overview->height = out->height;
        /* An area whose picture does not decode shows its background. */
        if( out->width == 0 )
            TORIRS_ERR("worldmap: compositetexture %d: PNG decode failed\n", out->area_id);
        else
            overview->argb = ToriMem_Memdup(ToriMem_Assets(), COOP_PARCEL_READ_AT(part, out->pixels, uint32_t),
                (size_t)out->width * (size_t)out->height * sizeof(uint32_t));
    }
    CoopParcel_Free(part);
}

/* The last step: fill the provider's areas in place, then say the map is
 * loaded. Nothing to fill (the areas went, or another load filled them
 * first): what came is dropped by the task's free. */
static void
fill_areas(struct Task_Dat2WorldMapLoad* task)
{
    struct ToriRS_WorldMapAreas* const areas = CacheProvider_WorldMapAreasGet(&task->bc->base);
    struct ToriRS_WorldMapArea* area;

    if( !areas || areas->composite_loaded )
        return;
    for( int i = 0; i < task->surface_count; i++ )
    {
        struct CoopParcel const* const part = task->surfaces[i];
        struct CoopWorldMapDecodeOut const* const out = COOP_PARCEL_READ_ROOT(part, struct CoopWorldMapDecodeOut);
        struct RSCache_WorldMapArea const surface = { .id = out->area_id,
            .regions = (struct RSCache_WorldMapRegion*)COOP_PARCEL_READ_AT(part, out->regions, void),
            .region_count = out->region_count,
            .icons = (struct RSCache_WorldMapIcon*)COOP_PARCEL_READ_AT(part, out->icons, void),
            .icon_count = out->icon_count };

        area = ToriRS_WorldMapAreasGet(areas, out->area_id);
        if( area )
            ToriRS_WorldMapAreaAttachComposite(area, &surface);
    }
    for( int i = 0; i < task->overview_count; i++ )
    {
        struct WorldMapOverview* const overview = &task->overviews[i];

        area = ToriRS_WorldMapAreasGet(areas, overview->area_id);
        if( !area || !overview->argb )
            continue;
        ToriRS_WorldMapAreaAttachOverview(area, overview->argb, overview->width, overview->height);
        overview->argb = NULL;
    }
    areas->composite_loaded = 1;
    CacheProvider_WorldMapSetCompositePercent(&task->bc->base, 100);
}

static int
Task_Dat2WorldMapLoad_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2WorldMapLoad* task = (struct Task_Dat2WorldMapLoad*)task_base;
    struct RSCache_ReferenceTable* table = NULL;
    struct CoopParcel* part;

    PT_BEGIN(&task->pt);

    /* The areas first, on a host that did not load them at boot. Their task
     * reads the reference table, so it is cached here afterwards. */
    TASK_AWAITEX_IF(&task->task, &task->pt, io, CreateTask_Dat2WorldMapAreasLoad(&task->bc->base));
    if( !CacheProvider_WorldMapAreasGet(&task->bc->base) )
        PT_EXIT(&task->pt);
    /* Another load filled them while this one waited. */
    if( CacheProvider_WorldMapGet(&task->bc->base) )
        PT_EXIT(&task->pt);

    table = dat2_buildcache_reference_table_get(task->bc, RSCACHE_DAT2_TABLE_WORLDMAP);
    assert(table);
    CacheProvider_WorldMapSetCompositePercent(&task->bc->base, 0);

    CoopJob_Start(task->bc->base.coop, &task->task, &task->job, COOP_KIND_WORLDMAP_DECODE, 0,
        CoopWorldMapDecode_In(CacheProvider_Profile(&task->bc->base),
            task_dat2_worldmap_resolve_archive_id(table, "compositemap", 1),
            task_dat2_worldmap_resolve_archive_id(table, "compositetexture", 2)));
    for( ;; )
    {
        COOP_AWAIT_PART(&task->pt, &task->job);
        part = CoopJob_TakePart(&task->job);
        if( !part )
            break;
        take_part(task, part);
    }
    fill_areas(task);

    PT_END(&task->pt);
}

static void
Task_Dat2WorldMapLoad_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2WorldMapLoad* const task = (struct Task_Dat2WorldMapLoad*)task_base;

    CoopJob_End(&task->job);
    for( int i = 0; i < task->surface_count; i++ )
        CoopParcel_Free(task->surfaces[i]);
    ToriMem_Free(ToriMem_Assets(), task->surfaces);
    for( int i = 0; i < task->overview_count; i++ )
        ToriMem_Free(ToriMem_Assets(), task->overviews[i].argb);
    ToriMem_Free(ToriMem_Assets(), task->overviews);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2WorldMapLoad_VTable = {
    .run = Task_Dat2WorldMapLoad_Run,
    .free = Task_Dat2WorldMapLoad_Free,
};

struct ToriRS_Task*
CreateTask_Dat2WorldMapLoad(struct CacheProvider* provider)
{
    struct Task_Dat2WorldMapLoad* task;

    assert(provider);

    if( CacheProvider_WorldMapGet(provider) )
        return NULL;

    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2WorldMapLoad_VTable;
    strcpy(task->task.name, "Dat2WorldMapLoad");
    task->bc = (struct Dat2BuildCache*)provider;
    PT_INIT(&task->pt);
    return &task->task;
}

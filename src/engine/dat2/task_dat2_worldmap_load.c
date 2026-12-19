#include "mem/torirs_mem.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_types.h"
#include "engine/torirs_worldmap_from_rscache.h"
#include "taskworker/taskworker_worldmap_decode.h"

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
 *   ASSET_CONFIG_WORLDMAP): "compositemap" and "compositetexture", read and
 *   decoded by a worker pair (taskworker/taskworker_worldmap_decode.h) whose
 *   client, Task_Dat2WorldMapDecode, runs on the provider's compute queue (the
 *   deferred queue), joined. Reading and decompressing the two archives and
 *   decoding every area's surface and icons and the overview PNGs is 10-13 ms
 *   of game-thread time on osrs243 (one step of up to 11 ms natively,
 *   logs/taskq/worker_worldmap/NOTES.md): on a worker thread
 *   (TaskWorker_Threaded_WorldMapDecode) the worker reads them from the
 *   store and answers in parts; otherwise (an attached asker, a frame-locked
 *   run, no worker: TaskWorker_Inline_WorldMapDecode) the client reads them
 *   with its own IO and the direct decode is time-sliced in the client's
 *   steps, an area's surface or a 256 KB piece of a PNG at a time. The client fills the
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

/* ---- Task_Dat2WorldMapDecode: the composite half's client ----------------- */

/* The client of the composite's decode (TaskWorker_WorldMapDecode), on the
 * compute queue. It owns what the parts gave it until its last step, which
 * looks the areas up on the provider afresh and fills them: so it needs
 * nothing of the load task's to be alive, and holds no pointer into the areas
 * across a step. */
struct Task_Dat2WorldMapDecode
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    /* The two archives' ids in table 19 (-1: the table has none). */
    int composite_archive_id;
    int texture_archive_id;
    /* Read here once the store missed, the inline decode asked for them or
     * the thread was lost (the read fetches and stores them), until the open
     * that carries them. */
    struct RSCache_Dat2DiskArchive* composite;
    struct RSCache_Dat2DiskArchive* texture;
    int with_archives;
    /* The conversation, and what its parts gave. */
    struct TaskWorker_Client worker;
    struct TaskWorker_WorldMapDecodeResult result;
    int more;
};

/* The loading bar: the reads take it to 66 (the reference's loader steps 0,
 * 33, 66 as its groups arrive); the parts move it on by the files they were
 * made from. 100 is the fill, which only the last step makes. */
static void
task_dat2_worldmap_decode_progress(struct Task_Dat2WorldMapDecode* self)
{
    int const total = self->result.head.composite_files + self->result.head.texture_files;
    int percent = 66;

    if( total > 0 )
        percent = 66 + 33 * self->result.files_taken / total;
    if( percent > 99 )
        percent = 99;
    CacheProvider_WorldMapSetCompositePercent(&self->bc->base, percent);
}

/* A "compositetexture" file that did not decode: that area's overview_pixels
 * stays NULL and the emit path falls back to the area background fill. */
static void
task_dat2_worldmap_overview_failed(
    void* user,
    int area_id)
{
    (void)user;
    TORIRS_ERR("worldmap: compositetexture %d: PNG decode failed\n", area_id);
}

/* An archive the client read, as the decode can take it: one listing files;
 * anything else is freed and answered NULL (the archive has no files, as
 * the decode always treated it). */
static struct RSCache_Dat2DiskArchive*
task_dat2_worldmap_usable(struct RSCache_Dat2DiskArchive* archive)
{
    if( archive && archive->file_ids && archive->file_count > 0 && archive->data_size > 0 )
        return archive;
    RSCache_Dat2DiskArchiveFree(archive);
    return NULL;
}

/* The last step: fill the provider's areas in place, then say the map is
 * loaded. Nothing to fill (the areas went, or another load filled them
 * first): what the parts gave is dropped by the task's free. */
static void
task_dat2_worldmap_decode_fill(struct Task_Dat2WorldMapDecode* self)
{
    struct ToriRS_WorldMapAreas* areas = CacheProvider_WorldMapAreasGet(&self->bc->base);
    struct TaskWorker_WorldMapDecodeResult* r = &self->result;

    if( !areas || areas->composite_loaded )
        return;
    for( int i = 0; i < r->composite_count; i++ )
    {
        struct ToriRS_WorldMapArea* area = ToriRS_WorldMapAreasGet(areas, r->composites[i].id);
        if( area )
            ToriRS_WorldMapAreaAttachComposite(area, &r->composites[i]);
    }
    for( int i = 0; i < r->overview_count; i++ )
    {
        struct ToriRS_WorldMapArea* area = ToriRS_WorldMapAreasGet(areas, r->overviews[i].area_id);
        if( !area )
            continue;
        ToriRS_WorldMapAreaAttachOverview(area, r->overviews[i].argb, r->overviews[i].width, r->overviews[i].height);
        r->overviews[i].argb = NULL;
    }
    areas->composite_loaded = 1;
    CacheProvider_WorldMapSetCompositePercent(&self->bc->base, 100);
}

static int
Task_Dat2WorldMapDecode_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2WorldMapDecode* self = (struct Task_Dat2WorldMapDecode*)task_base;
    struct CacheProvider* provider = &self->bc->base;
    int status;

    PT_BEGIN(&self->pt);

    for( ;; )
    {
        if( self->with_archives )
        {
            /* Read them here, which fetches and stores them, and open with
             * them. Each is optional: an area without icons or a surface
             * still pans and reports bounds, and the pane still opens without
             * overview textures. */
            if( self->composite_archive_id >= 0 )
            {
                RSCache_IO_Dat2WorldMapArchiveLoad(io, 0, self->composite_archive_id);
                PT_YIELD(&self->pt);
                self->composite = task_dat2_worldmap_usable(RSCache_IO_Dat2WorldMapArchiveDecode(io, 0));
            }
            CacheProvider_WorldMapSetCompositePercent(provider, 33);
            if( self->texture_archive_id >= 0 )
            {
                RSCache_IO_Dat2WorldMapArchiveLoad(io, 0, self->texture_archive_id);
                PT_YIELD(&self->pt);
                self->texture = task_dat2_worldmap_usable(RSCache_IO_Dat2WorldMapArchiveDecode(io, 0));
            }
        }
        /* Without them, a worker thread reads both archives from the store
         * and splits them; the inline decode asks for them at once (MISSING). */
        TaskWorker_WorldMapDecode_ClientOpen(io, &self->worker, CacheProvider_Profile(provider),
            self->with_archives && !self->composite ? -1 : self->composite_archive_id,
            self->with_archives && !self->texture ? -1 : self->texture_archive_id, self->composite, self->texture);
        RSCache_Dat2DiskArchiveFree(self->composite);
        self->composite = NULL;
        RSCache_Dat2DiskArchiveFree(self->texture);
        self->texture = NULL;
        TaskWorker_WorldMapDecode_ClientDecode(io, &self->worker);
        TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);

        status = TaskWorker_WorldMapDecode_ClientStatus(&self->worker);
        /* Not stored yet, the inline decode, or the thread lost: again, with
         * the archives. */
        if( status == TASKWORKER_WORLDMAP_MISSING )
        {
            /* With the archives in its start the decode reads nothing: only
             * a thread lost answers MISSING then. */
            assert(!self->with_archives || TaskWorker_ClientThreadLost(&self->worker));
            TaskWorker_ClientClose(&self->worker);
            self->with_archives = 1;
            continue;
        }
        assert(status == TASKWORKER_WORLDMAP_DECODED);
        CacheProvider_WorldMapSetCompositePercent(provider, 66);

        /* The areas, a part at a time: each part's surfaces, icons and
         * overview pixels, taken in the step that reads it. */
        self->more = TaskWorker_WorldMapDecode_ClientTakeDecoded(&self->worker, &self->result);
        while( self->more > 0 )
        {
            TaskWorker_WorldMapDecode_ClientPart(io, &self->worker, &self->result);
            TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
            self->more = TaskWorker_WorldMapDecode_ClientTakePart(
                &self->worker, &self->result, task_dat2_worldmap_overview_failed, NULL);
            if( self->more >= 0 )
                task_dat2_worldmap_decode_progress(self);
        }
        if( self->more == 0 )
            break;
        /* The thread was lost between parts: again, with the archives. */
        TaskWorker_WorldMapDecode_ResultRelease(&self->result);
        TaskWorker_ClientClose(&self->worker);
        self->with_archives = 1;
    }
    TaskWorker_ClientClose(&self->worker);

    task_dat2_worldmap_decode_fill(self);

    PT_END(&self->pt);
}

static void
Task_Dat2WorldMapDecode_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2WorldMapDecode* self = (struct Task_Dat2WorldMapDecode*)task_base;

    /* A reply on its way is dropped; whatever a decode that ended early, or a
     * queue freed whole, left, and what the fill did not take. */
    TaskWorker_ClientClose(&self->worker);
    TaskWorker_WorldMapDecode_ResultRelease(&self->result);
    RSCache_Dat2DiskArchiveFree(self->texture);
    RSCache_Dat2DiskArchiveFree(self->composite);
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_Dat2WorldMapDecode_VTable = {
    .run = Task_Dat2WorldMapDecode_Run,
    .free = Task_Dat2WorldMapDecode_Free,
};

/* ---- Task_Dat2WorldMapLoad: the whole map --------------------------------- */

struct Task_Dat2WorldMapLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    /* The decode's client, joined. */
    int decoding;
};

/* The decode's client, for the two archives table 19 names. */
static struct ToriRS_Task*
create_worldmap_decode(
    struct Task_Dat2WorldMapLoad* load,
    int composite_archive_id,
    int texture_archive_id)
{
    struct Task_Dat2WorldMapDecode* task;

    assert(load);
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2WorldMapDecode_VTable;
    strcpy(task->task.name, "Dat2WorldMapDecode");
    task->bc = load->bc;
    task->composite_archive_id = composite_archive_id;
    task->texture_archive_id = texture_archive_id;
    PT_INIT(&task->pt);
    return &task->task;
}

static int
Task_Dat2WorldMapLoad_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct Task_Dat2WorldMapLoad* task = (struct Task_Dat2WorldMapLoad*)task_base;
    struct RSCache_ReferenceTable* table = NULL;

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

    /* The archives and their decode are the client's, detached on the
     * deferred queue (Task_SpawnOn) and joined like any fan-out: the worker
     * reads them from the store. The map is filled in when it ends (or it
     * said why not). No main-queue task waits for this load: the World Map
     * continuation does, detached itself. */
    assert(task->bc->base.compute_queue);
    Task_SpawnOn(&task->task, task->bc->base.compute_queue,
        create_worldmap_decode(task, task_dat2_worldmap_resolve_archive_id(table, "compositemap", 1),
            task_dat2_worldmap_resolve_archive_id(table, "compositetexture", 2)),
        &task->decoding);
    TASK_AWAIT_JOIN(&task->task, &task->pt, task->decoding);

    PT_END(&task->pt);
}

static void
Task_Dat2WorldMapLoad_Free(struct ToriRS_Task* task_base)
{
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

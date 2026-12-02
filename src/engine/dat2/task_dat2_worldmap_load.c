#include "mem/torirs_mem.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/png_decode.h"
#include "engine/torirs_types.h"
#include "engine/torirs_worldmap_from_rscache.h"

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
 *   ASSET_CONFIG_WORLDMAP): "compositemap" and "compositetexture", read on
 *   the provider's asset queue (the parallel queue), and decoded by ONE task
 *   on its compute queue (the deferred queue), Dat2WorldMapDecode, joined.
 *   Decoding every area's surface and icons and the overview PNGs is 8.8 to
 *   9.4 ms of processor time against the osrs242 cache, which the compute
 *   check named and which aborted the map editor under strict the moment its
 *   Square map opened: so it decodes a file a step, stops between them when
 *   its slice is spent, and fills the areas already on the provider IN PLACE
 *   in its last step (an area record never moves: struct ToriRS_WorldMapAreas).
 *   A provider with no areas yet (a host that did not boot: the editor's own
 *   load, a test) has them loaded first, by the areas task, awaited.
 *
 * Nobody waits for the composite on the main queue: a client script that
 * reads the map answers what the reference answers while it is not loaded,
 * and the World Map continuation (app/app_tasks_scripts.c) asks for it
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

/* ---- Task_Dat2WorldMapDecode: the composite half's decode ----------------- */

/* One overview PNG decoded, waiting for the last step to attach it. */
struct Dat2WorldMapOverview
{
    int area_id;
    uint32_t* argb;
    int width;
    int height;
};

/* The CPU half, on the compute queue. It OWNS the archives it is given and
 * everything it makes from them until its last step, which looks the areas up
 * on the provider afresh and fills them: so it needs nothing of the load
 * task's to be alive, and holds no pointer into the areas across a step. */
struct Task_Dat2WorldMapDecode
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Dat2BuildCache* bc;
    struct RSCache_Dat2DiskArchive* composite;
    struct RSCache_Dat2DiskArchive* texture;
    struct RSCache_FileList* composite_files;
    struct RSCache_FileList* texture_files;
    /* Each "compositemap" file decoded so far (composites[0..composite_count)),
     * its id in `id`: the surface's region sources and the icons. */
    struct RSCache_WorldMapArea* composites;
    int composite_count;
    /* Each overview decoded so far, and the one being decoded: a PNG in
     * steps, so no step of it is longer than a slice can absorb (the
     * surface's overview is one 389 KB file). */
    struct Dat2WorldMapOverview* overviews;
    int overview_count;
    struct PngDecodeSteps png;
    enum PngDecodeStep png_step;
    /* The file being decoded, between steps, and how many files there are
     * in all (the loading bar's share of the decode). */
    int next;
    int files_total;
    int files_done;
};

/* The loading bar: the reads took it to 66 (the reference's loader steps 0,
 * 33, 66 as its groups arrive); the decode moves it on a file at a time. 100
 * is the fill, which only the last step makes. */
static void
task_dat2_worldmap_decode_progress(struct Task_Dat2WorldMapDecode* self)
{
    int percent = 66;

    self->files_done++;
    if( self->files_total > 0 )
        percent = 66 + 33 * self->files_done / self->files_total;
    if( percent > 99 )
        percent = 99;
    CacheProvider_WorldMapSetCompositePercent(&self->bc->base, percent);
}

/* One "compositemap" file. A file is held as its own record (the composite
 * half of the area of the same id). */
static void
task_dat2_worldmap_decode_composite(
    struct Task_Dat2WorldMapDecode* self,
    int index,
    int worldmap_flags)
{
    struct RSCache_WorldMapArea* entry = &self->composites[self->composite_count];

    memset(entry, 0, sizeof(*entry));
    entry->id = self->composite->file_ids[index];
    RSCache_WorldMapAreaDecodeIconsInplace(
        entry, self->composite_files->files[index], self->composite_files->file_sizes[index], worldmap_flags);
    self->composite_count++;
}

/* One "compositetexture" PNG, decoded (in steps): held for the last step to
 * attach. The overview pane scale-blits these; a missing texture leaves an
 * area's overview_pixels NULL and the emit path falls back to the area
 * background fill alone. */
static void
task_dat2_worldmap_keep_texture(
    struct Task_Dat2WorldMapDecode* self,
    int index)
{
    struct Dat2WorldMapOverview* out = &self->overviews[self->overview_count];

    out->area_id = self->texture->file_ids[index];
    /* Opaque ARGB, in ASSET: the area owns it once attached, and
     * ToriRS_WorldMapAreasFree releases it. */
    PngDecode_StepsTake(&self->png, &out->width, &out->height, &out->argb);
    self->overview_count++;
}

/* The PNG budget of one step: about this many bytes of image rows. */
#define DAT2_WORLDMAP_PNG_STEP_BYTES (256 * 1024)

/* The last step: fill the provider's areas in place, then say the map is
 * loaded. Nothing to fill (the areas went, or another load filled them
 * first): what was decoded is dropped by the task's free. */
static void
task_dat2_worldmap_decode_fill(struct Task_Dat2WorldMapDecode* self)
{
    struct ToriRS_WorldMapAreas* areas = CacheProvider_WorldMapAreasGet(&self->bc->base);

    if( !areas || areas->composite_loaded )
        return;
    for( int i = 0; i < self->composite_count; i++ )
    {
        struct ToriRS_WorldMapArea* area = ToriRS_WorldMapAreasGet(areas, self->composites[i].id);
        if( area )
            ToriRS_WorldMapAreaAttachComposite(area, &self->composites[i]);
    }
    for( int i = 0; i < self->overview_count; i++ )
    {
        struct ToriRS_WorldMapArea* area = ToriRS_WorldMapAreasGet(areas, self->overviews[i].area_id);
        if( !area )
            continue;
        ToriRS_WorldMapAreaAttachOverview(
            area, self->overviews[i].argb, self->overviews[i].width, self->overviews[i].height);
        self->overviews[i].argb = NULL;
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

    PT_BEGIN(&self->pt);

    if( self->composite && self->composite->file_ids && self->composite->file_count > 0 )
    {
        self->composite_files = RSCache_FileListNewFromDecode(
            self->composite->data, self->composite->data_size, self->composite->file_count);
        if( self->composite_files )
        {
            self->composites = ToriMem_Calloc(
                ToriMem_Assets(), (size_t)self->composite_files->file_count, sizeof(*self->composites));
            assert(self->composites);
            self->files_total += self->composite_files->file_count;
        }
    }
    if( self->texture && self->texture->file_ids && self->texture->file_count > 0 )
    {
        self->texture_files = RSCache_FileListNewFromDecode(
            self->texture->data, self->texture->data_size, self->texture->file_count);
        if( self->texture_files )
        {
            self->overviews = ToriMem_Calloc(
                ToriMem_Assets(), (size_t)self->texture_files->file_count, sizeof(*self->overviews));
            assert(self->overviews);
            self->files_total += self->texture_files->file_count;
        }
    }
    TASK_YIELD_IF_SPENT(&self->task, &self->pt, io);

    /* An area's surface and icons a step. */
    for( self->next = 0; self->composite_files && self->next < self->composite_files->file_count; self->next++ )
    {
        task_dat2_worldmap_decode_composite(
            self, self->next, RSCache_WorldMapFlags(CacheProvider_Profile(&self->bc->base)));
        task_dat2_worldmap_decode_progress(self);
        TASK_YIELD_IF_SPENT(&self->task, &self->pt, io);
    }

    /* A PNG at a time, each in steps of DAT2_WORLDMAP_PNG_STEP_BYTES. */
    for( self->next = 0; self->texture_files && self->next < self->texture_files->file_count; self->next++ )
    {
        TASK_YIELD_IF_SPENT(&self->task, &self->pt, io);
        self->png_step = PNG_DECODE_STEP_FAILED;
        if( PngDecode_StepsBegin(
                &self->png, ToriMem_Assets(), self->texture_files->files[self->next],
                self->texture_files->file_sizes[self->next], PNG_DECODE_ALPHA_OPAQUE) )
        {
            self->png_step = PngDecode_StepsRun(&self->png, DAT2_WORLDMAP_PNG_STEP_BYTES);
            while( self->png_step == PNG_DECODE_STEP_MORE )
            {
                TASK_YIELD_IF_SPENT(&self->task, &self->pt, io);
                self->png_step = PngDecode_StepsRun(&self->png, DAT2_WORLDMAP_PNG_STEP_BYTES);
            }
        }
        if( self->png_step == PNG_DECODE_STEP_DONE )
            task_dat2_worldmap_keep_texture(self, self->next);
        else
            TORIRS_ERR("worldmap: compositetexture %d: PNG decode failed\n", self->texture->file_ids[self->next]);
        PngDecode_StepsEnd(&self->png);
        task_dat2_worldmap_decode_progress(self);
    }

    task_dat2_worldmap_decode_fill(self);

    PT_END(&self->pt);
}

static void
Task_Dat2WorldMapDecode_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2WorldMapDecode* self = (struct Task_Dat2WorldMapDecode*)task_base;

    /* Whatever a decode that ended early, or a queue freed whole, left, and
     * what the fill did not take. */
    PngDecode_StepsEnd(&self->png);
    for( int i = 0; self->composites && i < self->composite_count; i++ )
        RSCache_WorldMapAreaFreeInplace(&self->composites[i]);
    ToriMem_Free(ToriMem_Assets(), self->composites);
    for( int i = 0; self->overviews && i < self->overview_count; i++ )
        ToriMem_Free(ToriMem_Assets(), self->overviews[i].argb);
    ToriMem_Free(ToriMem_Assets(), self->overviews);
    RSCache_FileListFree(self->texture_files);
    RSCache_FileListFree(self->composite_files);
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
    /* Locals do not survive a protothread yield, so the first archive waits
     * here while the second loads, until both are handed to the decode. */
    struct RSCache_Dat2DiskArchive* composite;
    struct RSCache_Dat2DiskArchive* texture;
    int composite_archive_id;
    int texture_archive_id;
    /* The decode job, joined. */
    int decoding;
};

/* The decode, taking the load's archives. */
static struct ToriRS_Task*
create_worldmap_decode(struct Task_Dat2WorldMapLoad* load)
{
    struct Task_Dat2WorldMapDecode* task;

    assert(load);
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_Dat2WorldMapDecode_VTable;
    strcpy(task->task.name, "Dat2WorldMapDecode");
    task->bc = load->bc;
    task->composite = load->composite;
    task->texture = load->texture;
    load->composite = NULL;
    load->texture = NULL;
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
    task->composite_archive_id = task_dat2_worldmap_resolve_archive_id(table, "compositemap", 1);
    task->texture_archive_id = task_dat2_worldmap_resolve_archive_id(table, "compositetexture", 2);

    /* Icons and the surface are optional: an area without them still pans and
     * reports bounds. */
    if( task->composite_archive_id >= 0 )
    {
        RSCache_IO_Dat2WorldMapArchiveLoad(io, 0, task->composite_archive_id);
        PT_YIELD(&task->pt);
        task->composite = RSCache_IO_Dat2WorldMapArchiveDecode(io, 0);
    }
    CacheProvider_WorldMapSetCompositePercent(&task->bc->base, 33);

    /* Overview textures are optional the same way: the pane still opens and
     * CS2 still draws the red viewport rects without them. */
    if( task->texture_archive_id >= 0 )
    {
        RSCache_IO_Dat2WorldMapArchiveLoad(io, 0, task->texture_archive_id);
        PT_YIELD(&task->pt);
        task->texture = RSCache_IO_Dat2WorldMapArchiveDecode(io, 0);
    }
    CacheProvider_WorldMapSetCompositePercent(&task->bc->base, 66);

    /* The heavy half, detached on the deferred queue (Task_SpawnOn) and
     * joined like any fan-out. The map is filled in when it ends (or it said
     * why not). No main-queue task waits for this load: the World Map
     * continuation does, detached itself. */
    assert(task->bc->base.compute_queue);
    Task_SpawnOn(&task->task, task->bc->base.compute_queue, create_worldmap_decode(task), &task->decoding);
    TASK_AWAIT_JOIN(&task->task, &task->pt, task->decoding);

    PT_END(&task->pt);
}

static void
Task_Dat2WorldMapLoad_Free(struct ToriRS_Task* task_base)
{
    struct Task_Dat2WorldMapLoad* task = (struct Task_Dat2WorldMapLoad*)task_base;

    /* Only set when the task is freed between archive loads. */
    RSCache_Dat2DiskArchiveFree(task->composite);
    RSCache_Dat2DiskArchiveFree(task->texture);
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
    task->composite_archive_id = -1;
    task->texture_archive_id = -1;
    PT_INIT(&task->pt);
    return &task->task;
}

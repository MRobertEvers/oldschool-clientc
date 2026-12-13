/*
 * TaskWorker_Threaded_WorldMapDecode: the worker half, on a worker thread (or
 * a test service's serialized placement). It reads table 19's reference table
 * and both archives from the persisted store itself -- asked together, so the
 * harness answers them in one go (the browser's: one IndexedDB transaction)
 * -- decompresses and splits them, and answers each PART with the areas it
 * decodes for it, serialized. See taskworker_worldmap_decode.h. Nothing here
 * names the App, the provider or the world map's areas: the worker module
 * links this file.
 */
#include "taskworker/taskworker_worldmap_decode.h"

#include "engine/png_decode.h"

#include <assert.h>
#include <string.h>

struct TaskWorker_Threaded_WorldMapDecode
{
    struct TaskWorker_Half half;
    struct pt pt;
    struct RSCache profile;
    int disk_table;
    int archive_ids[2];
    /* The start's bytes, per archive, when the client read them (Assets;
     * NULL: the store). */
    char* start_data[2];
    int start_size[2];
    int32_t* start_ids[2];
    int start_files[2];
    /* The store's reads: the reference table's slot (-1: kept already) and
     * each archive's (-1: not asked). */
    int table_slot;
    int archive_slot[2];
    /* The archive being decompressed and split. */
    struct RSCache_Dat2DiskArchive* archive;
    int k;
    struct TaskWorker_WorldMapDecodeFiles files;
    /* The part being made: its buffer, how full it is, and the area in hand. */
    char* part;
    int part_size;
    int part_cap;
    int part_first;
    int next;
    struct RSCache_WorldMapArea composite;
    struct PngDecodeSteps png;
    enum PngDecodeStep png_step;
    uint32_t* pixels;
    int width;
    int height;
};

/* The container slot `slot` found, decompressed; NULL when there was none or
 * it would not open (as good as not stored: the client reads it). */
static struct RSCache_Dat2DiskArchive*
archive_of_store(
    struct TaskWorker_Threaded_WorldMapDecode* self,
    int slot,
    int table,
    int id)
{
    struct RSCache_Dat2DiskArchive* archive;
    int size;
    void const* bytes = TaskWorker_StoreBytesAt(&self->half.inbox, slot, &size);

    if( !bytes || size <= 0 )
        return NULL;
    archive = TaskWorker_WorldMapDecode_ArchiveOfBytes(bytes, size, NULL, 0);
    archive->table_id = table;
    archive->archive_id = id;
    if( !RSCache_ArchiveDecryptDecompress(archive, NULL) )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }
    return archive;
}

/* Decode the stored reference table slot `slot` found, and keep it in the
 * program. */
static void
keep_ref_table(
    struct TaskWorker_Threaded_WorldMapDecode* self,
    int slot)
{
    struct RSCache_Dat2DiskArchive* archive = archive_of_store(self, slot, 255, self->disk_table);
    struct RSCache_ReferenceTable* decoded;

    if( !archive )
        return;
    decoded = RSCache_ReferenceTableNewDecode(archive->data, archive->data_size);
    if( decoded )
        TaskWorker_ProgramKeepRefTable(self->half.inbox.program, self->disk_table, decoded);
    RSCache_Dat2DiskArchiveFree(archive);
}

static void
part_reserve(
    struct TaskWorker_Threaded_WorldMapDecode* self,
    int bytes)
{
    if( self->part_size + bytes <= self->part_cap )
        return;
    while( self->part_size + bytes > self->part_cap )
        self->part_cap = self->part_cap ? self->part_cap * 2 : 64 * 1024;
    self->part = ToriMem_Realloc(ToriMem_Assets(), self->part, (size_t)self->part_cap);
    assert(self->part);
}

static void
part_put(
    struct TaskWorker_Threaded_WorldMapDecode* self,
    void const* bytes,
    int size)
{
    part_reserve(self, size);
    memcpy(self->part + self->part_size, bytes, (size_t)size);
    self->part_size += size;
}

/* The area in hand (self->composite, self->pixels), appended to the part and
 * let go. Every byte written is defined (the structs are zeroed first). */
static void
part_put_area(
    struct TaskWorker_Threaded_WorldMapDecode* self,
    struct TaskWorker_WorldMapDecodeEntry const* e)
{
    struct TaskWorker_WorldMapDecodeArea area;

    memset(&area, 0, sizeof(area));
    area.id = e->id;
    if( e->composite >= 0 )
    {
        area.flags |= TASKWORKER_WORLDMAP_AREA_COMPOSITE;
        area.region_count = self->composite.region_count;
        area.data0_count = self->composite.data0_count;
        area.icon_count = self->composite.icon_count;
    }
    if( e->texture >= 0 )
        area.flags |= TASKWORKER_WORLDMAP_AREA_TEXTURE;
    if( self->pixels )
    {
        area.flags |= TASKWORKER_WORLDMAP_AREA_OVERVIEW;
        area.width = self->width;
        area.height = self->height;
    }
    part_put(self, &area, (int)sizeof(area));
    for( int i = 0; i < area.region_count; i++ )
    {
        struct RSCache_WorldMapRegion const* src = &self->composite.regions[i];
        struct TaskWorker_WorldMapDecodeRegion r;

        r.kind = src->kind;
        r.min_plane = src->min_plane;
        r.planes = src->planes;
        r.src_region_x = src->src_region_x;
        r.src_region_y = src->src_region_y;
        r.src_chunk_x = src->src_chunk_x;
        r.src_chunk_y = src->src_chunk_y;
        r.dst_region_x = src->dst_region_x;
        r.dst_region_y = src->dst_region_y;
        r.dst_chunk_x = src->dst_chunk_x;
        r.dst_chunk_y = src->dst_chunk_y;
        r.group_id = src->group_id;
        r.file_id = src->file_id;
        part_put(self, &r, (int)sizeof(r));
    }
    for( int i = 0; i < area.icon_count; i++ )
    {
        struct TaskWorker_WorldMapDecodeIcon icon;

        icon.element = self->composite.icons[i].element;
        icon.coord = self->composite.icons[i].coord;
        icon.hidden = self->composite.icons[i].hidden ? 1 : 0;
        part_put(self, &icon, (int)sizeof(icon));
    }
    if( self->pixels )
        part_put(self, self->pixels, self->width * self->height * (int)sizeof(uint32_t));
    RSCache_WorldMapAreaFreeInplace(&self->composite);
    memset(&self->composite, 0, sizeof(self->composite));
    ToriMem_Free(ToriMem_Assets(), self->pixels);
    self->pixels = NULL;
}

/* Reply with the part made so far, and start the next. */
static void
reply_part(struct TaskWorker_Threaded_WorldMapDecode* self)
{
    struct TaskWorker_WorldMapDecodePart head;
    char* block;

    head.first = self->part_first;
    head.count = self->next - self->part_first;
    assert(head.count >= 1);
    block = TaskWorker_Threaded_BlockNew((int)sizeof(head) + self->part_size);
    memcpy(block, &head, sizeof(head));
    memcpy(block + sizeof(head), self->part, (size_t)self->part_size);
    TaskWorker_Reply(&self->half.inbox, TASKWORKER_WORLDMAP_PART_AREAS, block);
    self->part_size = 0;
}

static void
reply_decoded(struct TaskWorker_Threaded_WorldMapDecode* self)
{
    struct TaskWorker_WorldMapDecodeHead* head = TaskWorker_Threaded_BlockNew((int)sizeof(*head));

    memset(head, 0, sizeof(*head));
    head->area_count = self->files.entry_count;
    head->composite_files = self->files.file_count[0];
    head->texture_files = self->files.file_count[1];
    TaskWorker_Reply(&self->half.inbox, TASKWORKER_WORLDMAP_DECODED, head);
}

static int
TaskWorker_Threaded_WorldMapDecode_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct TaskWorker_Threaded_WorldMapDecode* self = (struct TaskWorker_Threaded_WorldMapDecode*)task_base;
    struct TaskWorker_Inbox* in = &self->half.inbox;
    struct TaskWorker_WorldMapDecodeEntry const* e;

    PT_BEGIN(&self->pt);

    TASKWORKER_AWAIT_MESSAGE(&self->pt, in);
    assert(TaskWorker_MessageOp(in) == TASKWORKER_WORLDMAP_DECODE);

    /* Every read this needs, asked together: the reference table (unless the
     * program keeps it) and each archive the start did not carry. */
    self->table_slot = -1;
    self->archive_slot[0] = -1;
    self->archive_slot[1] = -1;
    if( (self->archive_ids[0] >= 0 && !self->start_data[0]) || (self->archive_ids[1] >= 0 && !self->start_data[1]) )
    {
        if( !TaskWorker_ProgramRefTable(in->program, self->disk_table) )
            self->table_slot = TaskWorker_StoreAsk(in, 255, self->disk_table, 0);
        for( int k = 0; k < 2; k++ )
        {
            if( self->archive_ids[k] >= 0 && !self->start_data[k] )
                self->archive_slot[k] = TaskWorker_StoreAsk(in, self->disk_table, self->archive_ids[k], 0);
        }
        TASKWORKER_STORE_AWAIT(&self->pt, in);
        if( self->table_slot >= 0 )
            keep_ref_table(self, self->table_slot);
    }

    /* Each archive: the start's bytes, or the store's; decompressed, and
     * split, each a step of its own (the compositetexture is 588 KB on
     * osrs243). */
    for( self->k = 0; self->k < 2; self->k++ )
    {
        if( self->archive_ids[self->k] < 0 )
            continue;
        if( self->start_data[self->k] )
        {
            self->archive = TaskWorker_WorldMapDecode_ArchiveOfBytes(
                self->start_data[self->k], self->start_size[self->k], NULL, self->start_files[self->k]);
            TaskWorker_WorldMapDecode_Split(&self->files, self->k, self->archive, self->start_ids[self->k]);
        }
        else
        {
            struct RSCache_ReferenceTable* table = TaskWorker_ProgramRefTable(in->program, self->disk_table);

            if( table && RSCache_ReferenceTableHasArchive(table, self->archive_ids[self->k]) )
                self->archive = archive_of_store(
                    self, self->archive_slot[self->k], self->disk_table, self->archive_ids[self->k]);
            if( !self->archive || !RSCache_Dat2DiskArchiveInitMetadataFromTable(table, self->archive) )
            {
                TaskWorker_StoreRelease(in);
                TaskWorker_Reply(in, TASKWORKER_WORLDMAP_MISSING, NULL);
                PT_EXIT(&self->pt);
            }
            TASK_YIELD_IF_SPENT(&self->half.task, &self->pt, io);
            TaskWorker_WorldMapDecode_Split(&self->files, self->k, self->archive, NULL);
        }
        RSCache_Dat2DiskArchiveFree(self->archive);
        self->archive = NULL;
        TASK_YIELD_IF_SPENT(&self->half.task, &self->pt, io);
    }
    TaskWorker_StoreRelease(in);
    TaskWorker_WorldMapDecode_Entries(&self->files);
    reply_decoded(self);

    /* The parts, each asked for: an area's surface and icons a step, its PNG
     * in steps of TASKWORKER_WORLDMAP_PNG_STEP_BYTES. */
    for( self->next = 0; self->next < self->files.entry_count; )
    {
        TASKWORKER_AWAIT_MESSAGE(&self->pt, in);
        assert(TaskWorker_MessageOp(in) == TASKWORKER_WORLDMAP_PART);
        {
            int size;
            int32_t first;
            void const* message = TaskWorker_Message(in, &size);

            assert(message);
            assert(size == (int)sizeof(first));
            memcpy(&first, message, sizeof(first));
            /* A client asks for the areas in order. */
            assert(first == self->next);
            (void)first;
        }
        self->part_first = self->next;
        self->part_size = 0;
        while( self->next < self->files.entry_count &&
               (self->next == self->part_first || self->part_size < TASKWORKER_WORLDMAP_PART_BYTES) )
        {
            e = &self->files.entries[self->next];
            if( e->composite >= 0 )
            {
                TaskWorker_WorldMapDecode_Composite(&self->files, e, &self->profile, &self->composite);
                TASK_YIELD_IF_SPENT(&self->half.task, &self->pt, io);
            }
            e = &self->files.entries[self->next];
            if( e->texture >= 0 )
            {
                self->png_step = PNG_DECODE_STEP_FAILED;
                if( TaskWorker_WorldMapDecode_PngBegin(&self->files, e, &self->png) )
                {
                    self->png_step = PngDecode_StepsRun(&self->png, TASKWORKER_WORLDMAP_PNG_STEP_BYTES);
                    while( self->png_step == PNG_DECODE_STEP_MORE )
                    {
                        TASK_YIELD_IF_SPENT(&self->half.task, &self->pt, io);
                        self->png_step = PngDecode_StepsRun(&self->png, TASKWORKER_WORLDMAP_PNG_STEP_BYTES);
                    }
                }
                if( self->png_step == PNG_DECODE_STEP_DONE )
                    PngDecode_StepsTake(&self->png, &self->width, &self->height, &self->pixels);
                PngDecode_StepsEnd(&self->png);
            }
            part_put_area(self, &self->files.entries[self->next]);
            self->next++;
        }
        reply_part(self);
    }

    PT_END(&self->pt);
}

static void
TaskWorker_Threaded_WorldMapDecode_Free(struct ToriRS_Task* task_base)
{
    struct TaskWorker_Threaded_WorldMapDecode* self = (struct TaskWorker_Threaded_WorldMapDecode*)task_base;

    PngDecode_StepsEnd(&self->png);
    RSCache_WorldMapAreaFreeInplace(&self->composite);
    ToriMem_Free(ToriMem_Assets(), self->pixels);
    ToriMem_Free(ToriMem_Assets(), self->part);
    RSCache_Dat2DiskArchiveFree(self->archive);
    TaskWorker_WorldMapDecode_FilesFree(&self->files);
    for( int k = 0; k < 2; k++ )
    {
        ToriMem_Free(ToriMem_Assets(), self->start_data[k]);
        ToriMem_Free(ToriMem_Assets(), self->start_ids[k]);
    }
    ToriMem_Free(ToriMem_Assets(), self);
}

static struct ToriRS_TaskVTable TaskWorker_Threaded_WorldMapDecode_VTable = {
    .run = TaskWorker_Threaded_WorldMapDecode_Run,
    .free = TaskWorker_Threaded_WorldMapDecode_Free,
};

static void*
copy_bytes(
    char const* bytes,
    int size)
{
    void* copy;

    if( size == 0 )
        return NULL;
    assert(size > 0);
    copy = ToriMem_Alloc(ToriMem_Assets(), (size_t)size);
    assert(copy);
    memcpy(copy, bytes, (size_t)size);
    return copy;
}

static struct ToriRS_Task*
TaskWorker_Threaded_WorldMapDecode_Create(
    void const* start_bytes,
    int start_size,
    struct TaskWorker_Inbox** inbox_out)
{
    struct TaskWorker_WorldMapDecodeStart start;
    struct TaskWorker_Threaded_WorldMapDecode* self;
    char const* tail;
    int sizes[2];
    int files[2];

    assert(start_bytes);
    assert(start_size >= (int)sizeof(start));
    assert(inbox_out);
    memcpy(&start, start_bytes, sizeof(start));
    sizes[0] = start.composite_size;
    files[0] = start.composite_files;
    sizes[1] = start.texture_size;
    files[1] = start.texture_files;
    assert(sizes[0] >= 0);
    assert(files[0] >= 0);
    assert(sizes[1] >= 0);
    assert(files[1] >= 0);
    assert(start_size == (int)sizeof(start) + sizes[0] + files[0] * (int)sizeof(int32_t) + sizes[1] +
                             files[1] * (int)sizeof(int32_t));
    (void)start_size;
    assert(!RSCache_IsDat1(&start.profile));
    tail = (char const*)start_bytes + sizeof(start);
    self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    assert(self);
    self->half.task.vtable = &TaskWorker_Threaded_WorldMapDecode_VTable;
    strcpy(self->half.task.name, "TW_Threaded_WorldMapDecode");
    self->profile = start.profile;
    RSCache_ProfileFromWire(&self->profile);
    self->disk_table = RSCache_Dat2DiskTableForGame(self->profile.game, RSCACHE_DAT2_TABLE_WORLDMAP);
    self->archive_ids[0] = start.composite_archive;
    self->archive_ids[1] = start.texture_archive;
    for( int k = 0; k < 2; k++ )
    {
        /* What the client read always names its archive, and lists files. */
        assert(sizes[k] == 0 || self->archive_ids[k] >= 0);
        assert(sizes[k] == 0 || files[k] > 0);
        self->start_data[k] = copy_bytes(tail, sizes[k]);
        self->start_size[k] = sizes[k];
        tail += sizes[k];
        self->start_ids[k] = copy_bytes(tail, files[k] * (int)sizeof(int32_t));
        self->start_files[k] = files[k];
        tail += files[k] * (int)sizeof(int32_t);
    }
    PT_INIT(&self->pt);
    *inbox_out = &self->half.inbox;
    return &self->half.task;
}

/* PEAK, worst case of one half (osrs243, logs/taskq/worker_worldmap/NOTES.md):
 * the two archives as stored and decompressed (compositemap 145 KB,
 * compositetexture 588 KB) while each is read and split, their files (the
 * same again), table 19's reference table, and one part: the largest
 * overview's PNG scratch (its compressed rows and 1.3 MB of inflated rows)
 * and pixels (768 x 544: 1.6 MB), the part being made (at most one area past
 * 2 MB: 3.7 MB, in a buffer doubled as it grows, so up to 4 MB) and the reply
 * block's copy of it. About 13 MB at the very worst; declared with room for
 * a cache with a larger overview. In Chrome the worker's heap grew from its
 * initial 8 MB to 12.5 MB over a session that opened the osrs243 map beside
 * the login's sound and music halves (8 MB with 1 MB parts;
 * logs/taskq/worker_worldmap/NOTES.md). */
struct TaskWorker_Type const TaskWorker_Threaded_WorldMapDecode_Type = {
    .name = "TaskWorker_Threaded_WorldMapDecode",
    /* One half answers DECODE and then each PART: it holds the files. */
    .conversation = TASKWORKER_STATEFUL,
    .peak_bytes = 16u * 1024u * 1024u,
    .create = TaskWorker_Threaded_WorldMapDecode_Create,
    .prepare = NULL,
};

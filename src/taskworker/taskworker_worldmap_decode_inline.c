/*
 * TaskWorker_Inline_WorldMapDecode: the direct decode on the game thread, as
 * the world map's decode job did it before the decode was a pair
 * (Task_Dat2WorldMapDecode at v3 37381bb43): the client reads the two archives
 * with its own IO, this task splits them (DECODE) and then decodes an area a
 * PART -- its surface and icons a step, its overview PNG in steps of
 * TASKWORKER_WORLDMAP_PNG_STEP_BYTES -- checking the client's slice after
 * each. The record and the pixels are the client's, moved: no part, no block,
 * no copy. Opened without the archives it answers MISSING at once (it has no
 * store). See taskworker_worldmap_decode.h.
 */
#include "taskworker/taskworker_worldmap_decode.h"

#include "engine/png_decode.h"

#include <assert.h>
#include <string.h>

struct TaskWorker_Inline_WorldMapDecode
{
    struct TaskWorker_InlineTask head;
    struct pt pt;
    struct RSCache profile;
    int archive_ids[2];
    /* The client's archives, retained (shared read-only; NULL: none given). */
    struct RSCache_Dat2DiskArchive* archives[2];
    int k;
    struct TaskWorker_WorldMapDecodeFiles files;
    /* PART: the area asked for, and the answer -- its record and pixels,
     * until the client takes them. */
    int first;
    int part_area;
    int part_flags;
    struct RSCache_WorldMapArea composite;
    struct PngDecodeSteps png;
    enum PngDecodeStep png_step;
    uint32_t* pixels;
    int width;
    int height;
};

static int
TaskWorker_Inline_WorldMapDecode_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct TaskWorker_Inline_WorldMapDecode* self = (struct TaskWorker_Inline_WorldMapDecode*)task_base;
    struct TaskWorker_WorldMapDecodeEntry const* e;

    PT_BEGIN(&self->pt);

    TASKWORKER_INLINE_AWAIT_ASK(&self->pt, &self->head);
    assert(self->head.op == TASKWORKER_WORLDMAP_DECODE);

    /* No store here: an archive the table names and the client did not give
     * is the client's to read. */
    for( int k = 0; k < 2; k++ )
    {
        if( self->archive_ids[k] >= 0 && !self->archives[k] )
        {
            TaskWorker_Inline_Answer(&self->head, TASKWORKER_WORLDMAP_MISSING);
            PT_EXIT(&self->pt);
        }
    }
    /* Both split, then the slice checked (the decode job's first step). */
    for( self->k = 0; self->k < 2; self->k++ )
    {
        if( self->archives[self->k] )
            TaskWorker_WorldMapDecode_Split(&self->files, self->k, self->archives[self->k], NULL);
    }
    TaskWorker_WorldMapDecode_Entries(&self->files);
    TASK_YIELD_IF_SPENT(&self->head.task, &self->pt, io);
    TaskWorker_Inline_Answer(&self->head, TASKWORKER_WORLDMAP_DECODED);

    /* An area a PART. */
    for( self->first = 0; self->first < self->files.entry_count; )
    {
        TASKWORKER_INLINE_AWAIT_ASK(&self->pt, &self->head);
        assert(self->head.op == TASKWORKER_WORLDMAP_PART);
        /* A client asks for the areas in order, and has taken the last. */
        assert(self->part_area == self->first);
        assert(!self->pixels);
        e = &self->files.entries[self->first];
        self->part_flags = 0;
        if( e->composite >= 0 )
        {
            TaskWorker_WorldMapDecode_Composite(&self->files, e, &self->profile, &self->composite);
            self->part_flags |= TASKWORKER_WORLDMAP_AREA_COMPOSITE;
            TASK_YIELD_IF_SPENT(&self->head.task, &self->pt, io);
        }
        e = &self->files.entries[self->first];
        if( e->texture >= 0 )
        {
            self->part_flags |= TASKWORKER_WORLDMAP_AREA_TEXTURE;
            TASK_YIELD_IF_SPENT(&self->head.task, &self->pt, io);
            self->png_step = PNG_DECODE_STEP_FAILED;
            if( TaskWorker_WorldMapDecode_PngBegin(&self->files, &self->files.entries[self->first], &self->png) )
            {
                self->png_step = PngDecode_StepsRun(&self->png, TASKWORKER_WORLDMAP_PNG_STEP_BYTES);
                while( self->png_step == PNG_DECODE_STEP_MORE )
                {
                    TASK_YIELD_IF_SPENT(&self->head.task, &self->pt, io);
                    self->png_step = PngDecode_StepsRun(&self->png, TASKWORKER_WORLDMAP_PNG_STEP_BYTES);
                }
            }
            if( self->png_step == PNG_DECODE_STEP_DONE )
            {
                PngDecode_StepsTake(&self->png, &self->width, &self->height, &self->pixels);
                self->part_flags |= TASKWORKER_WORLDMAP_AREA_OVERVIEW;
            }
            PngDecode_StepsEnd(&self->png);
        }
        self->first++;
        TaskWorker_Inline_Answer(&self->head, TASKWORKER_WORLDMAP_PART_AREAS);
    }

    PT_END(&self->pt);
}

static void
TaskWorker_Inline_WorldMapDecode_Free(struct ToriRS_Task* task_base)
{
    struct TaskWorker_Inline_WorldMapDecode* self = (struct TaskWorker_Inline_WorldMapDecode*)task_base;

    PngDecode_StepsEnd(&self->png);
    RSCache_WorldMapAreaFreeInplace(&self->composite);
    ToriMem_Free(ToriMem_Assets(), self->pixels);
    TaskWorker_WorldMapDecode_FilesFree(&self->files);
    RSCache_Dat2DiskArchiveFree(self->archives[0]);
    RSCache_Dat2DiskArchiveFree(self->archives[1]);
    ToriMem_Free(ToriMem_Assets(), self);
}

static struct ToriRS_TaskVTable TaskWorker_Inline_WorldMapDecode_VTable = {
    .run = TaskWorker_Inline_WorldMapDecode_Run,
    .free = TaskWorker_Inline_WorldMapDecode_Free,
};

static struct TaskWorker_InlineTask*
TaskWorker_Inline_WorldMapDecode_Create(void const* start_struct)
{
    struct TaskWorker_Inline_WorldMapDecodeStart const* start = start_struct;
    struct TaskWorker_Inline_WorldMapDecode* self;

    assert(start);
    assert(!RSCache_IsDat1(&start->profile));
    self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    assert(self);
    self->head.task.vtable = &TaskWorker_Inline_WorldMapDecode_VTable;
    strcpy(self->head.task.name, "TW_Inline_WorldMapDecode");
    self->profile = start->profile;
    self->archive_ids[0] = start->composite_archive;
    self->archive_ids[1] = start->texture_archive;
    /* The client's archives are borrowed: kept by a hold of this task's own
     * (read-only), so the client frees its reference when it likes. */
    self->archives[0] = start->composite;
    self->archives[1] = start->texture;
    for( int k = 0; k < 2; k++ )
    {
        if( self->archives[k] )
        {
            assert(self->archive_ids[k] >= 0);
            RSCache_Dat2DiskArchiveRetain(self->archives[k]);
        }
    }
    PT_INIT(&self->pt);
    return &self->head;
}

struct TaskWorker_InlineType const TaskWorker_Inline_WorldMapDecode_Type = {
    .name = "TaskWorker_Inline_WorldMapDecode",
    .create = TaskWorker_Inline_WorldMapDecode_Create,
};

void
TaskWorker_Inline_WorldMapDecode_Head(
    struct TaskWorker_Client const* client,
    struct TaskWorker_WorldMapDecodeHead* out)
{
    struct TaskWorker_Inline_WorldMapDecode* self =
        (struct TaskWorker_Inline_WorldMapDecode*)TaskWorker_Inline_Task(client);

    assert(out);
    memset(out, 0, sizeof(*out));
    out->area_count = self->files.entry_count;
    out->composite_files = self->files.file_count[0];
    out->texture_files = self->files.file_count[1];
}

void
TaskWorker_Inline_WorldMapDecode_AskPart(
    struct TaskWorker_Client* client,
    int first)
{
    struct TaskWorker_Inline_WorldMapDecode* self =
        (struct TaskWorker_Inline_WorldMapDecode*)TaskWorker_Inline_Task(client);

    assert(first == self->first);
    assert(first < self->files.entry_count);
    self->part_area = first;
}

void
TaskWorker_Inline_WorldMapDecode_TakePart(
    struct TaskWorker_Client const* client,
    struct TaskWorker_WorldMapDecodeResult* out,
    void (*failed)(void* user, int area_id),
    void* user)
{
    struct TaskWorker_Inline_WorldMapDecode* self =
        (struct TaskWorker_Inline_WorldMapDecode*)TaskWorker_Inline_Task(client);
    struct TaskWorker_WorldMapDecodeEntry const* e;

    assert(out);
    assert(self->part_area == out->areas_taken);
    assert(self->first == out->areas_taken + 1);
    e = &self->files.entries[self->part_area];
    if( self->part_flags & TASKWORKER_WORLDMAP_AREA_COMPOSITE )
    {
        assert(out->composite_count < out->head.composite_files);
        /* The record moves: its regions and icons are the client's now. */
        out->composites[out->composite_count++] = self->composite;
        memset(&self->composite, 0, sizeof(self->composite));
        out->files_taken++;
    }
    if( self->part_flags & TASKWORKER_WORLDMAP_AREA_OVERVIEW )
    {
        struct TaskWorker_WorldMapDecodeOverview* ov;

        assert(out->overview_count < out->head.texture_files);
        ov = &out->overviews[out->overview_count++];
        ov->area_id = e->id;
        ov->argb = self->pixels;
        ov->width = self->width;
        ov->height = self->height;
        self->pixels = NULL;
    }
    else if( (self->part_flags & TASKWORKER_WORLDMAP_AREA_TEXTURE) && failed )
        failed(user, e->id);
    if( self->part_flags & TASKWORKER_WORLDMAP_AREA_TEXTURE )
        out->files_taken++;
    out->areas_taken++;
    self->part_area = self->first;
}

/*
 * TaskWorker_Threaded_SoundRender: the worker half, on a worker thread (or a
 * test service's serialized placement). It reads the effect from the
 * persisted store itself and replies with the rendered PCM in a block. See
 * taskworker_sound_render.h. Nothing here names the App or the provider: the
 * worker module links this file.
 */
#include "taskworker/taskworker_sound_render.h"

#include "engine/torirs_sound_from_rscache.h"
#include "log/torirs_log.h"

#include <assert.h>
#include <string.h>

struct TaskWorker_Threaded_SoundRender
{
    struct TaskWorker_Half half;
    struct pt pt;
    struct RSCache profile;
    int sound_id;
    /* The on-disk table of sound effects in this profile's branch. */
    int disk_table;
    struct RSCache_SoundEffect* effect;
    struct RSCache_SoundRender* render;
    int queue_delay;
};

/* A reply with only a status. */
static void
reply_status(
    struct TaskWorker_Threaded_SoundRender* self,
    int status)
{
    TaskWorker_Reply(&self->half.inbox, status, NULL);
}

/* The effect in the stored group the inbox's read found, with the table's
 * reference table for its file count. NULL with *missing set when the
 * container would not open (as good as not stored: the client reads it). */
static struct RSCache_SoundEffect*
decode_stored(
    struct TaskWorker_Threaded_SoundRender* self,
    struct RSCache_ReferenceTable* table,
    int* missing)
{
    int size;
    void const* bytes = TaskWorker_StoreBytes(&self->half.inbox, &size);

    return TaskWorker_SoundRender_EffectOfContainer(
        &self->profile, table, self->disk_table, self->sound_id, bytes, size, missing);
}

/* Decode the stored reference table the inbox's read found, and keep it. */
static void
keep_ref_table(struct TaskWorker_Threaded_SoundRender* self)
{
    int size;
    void const* bytes = TaskWorker_StoreBytes(&self->half.inbox, &size);
    struct RSCache_ReferenceTable* table = TaskWorker_SoundRender_RefTableOfContainer(bytes, size, self->disk_table);

    if( table )
        TaskWorker_ProgramKeepRefTable(self->half.inbox.program, self->disk_table, table);
}

static int
TaskWorker_Threaded_SoundRender_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct TaskWorker_Threaded_SoundRender* self = (struct TaskWorker_Threaded_SoundRender*)task_base;
    struct TaskWorker_Inbox* in = &self->half.inbox;

    PT_BEGIN(&self->pt);

    for( ;; )
    {
        TASKWORKER_AWAIT_MESSAGE(&self->pt, in);

        if( TaskWorker_MessageOp(in) == TASKWORKER_SOUND_RENDER_ID )
        {
            struct RSCache_ReferenceTable* table;
            int missing;

            if( self->disk_table < 0 )
            {
                reply_status(self, TASKWORKER_SOUND_MISSING);
                continue;
            }
            if( !TaskWorker_ProgramRefTable(in->program, self->disk_table) )
            {
                TASKWORKER_STORE_READ(&self->pt, in, 255, self->disk_table, 0);
                keep_ref_table(self);
                TaskWorker_StoreRelease(in);
            }
            table = TaskWorker_ProgramRefTable(in->program, self->disk_table);
            if( !table || !RSCache_ReferenceTableHasArchive(table, self->sound_id) )
            {
                reply_status(self, TASKWORKER_SOUND_MISSING);
                continue;
            }
            TASKWORKER_STORE_READ(&self->pt, in, self->disk_table, self->sound_id, 0);
            /* Re-read after the read's suspension: the table is the program's
             * and outlives it -- unless the cache was replaced meanwhile
             * (TaskWorker_ProgramStoreReplaced): then as good as not stored,
             * and the client reads it. */
            table = TaskWorker_ProgramRefTable(in->program, self->disk_table);
            if( !table )
            {
                TaskWorker_StoreRelease(in);
                reply_status(self, TASKWORKER_SOUND_MISSING);
                continue;
            }
            self->effect = decode_stored(self, table, &missing);
            TaskWorker_StoreRelease(in);
            if( missing )
            {
                reply_status(self, TASKWORKER_SOUND_MISSING);
                continue;
            }
            if( self->effect )
                self->queue_delay = RSCache_SoundEffectTrim(self->effect);
        }
        else if( TaskWorker_MessageOp(in) == TASKWORKER_SOUND_RENDER_RECORD )
        {
            int size;
            char const* record = TaskWorker_Message(in, &size);

            self->effect = TaskWorker_SoundRender_DecodeRecord(&self->profile, self->sound_id, record, size);
            /* Trim before rendering: it moves the tone starts, which size the
             * render (ToriRS_SoundFromRSCache's order). */
            if( self->effect )
                self->queue_delay = RSCache_SoundEffectTrim(self->effect);
        }
        else
        {
            struct TaskWorker_SoundRenderTrimmed head;
            int size;
            char const* bytes = TaskWorker_Message(in, &size);

            assert(TaskWorker_MessageOp(in) == TASKWORKER_SOUND_RENDER_TRIMMED);
            assert(size > (int)sizeof(head));
            memcpy(&head, bytes, sizeof(head));
            self->queue_delay = head.queue_delay;
            self->effect = RSCache_SoundEffectNewDecode(
                &self->profile, (char*)bytes + sizeof(head), size - (int)sizeof(head));
            if( !self->effect )
                TORIRS_LOG("dat1 sound: effect %d did not decode\n", self->sound_id);
        }
        break;
    }

    if( !self->effect )
    {
        reply_status(self, TASKWORKER_SOUND_NOT_EFFECT);
        PT_EXIT(&self->pt);
    }
    self->render = RSCache_SoundRenderNew(&self->profile, self->effect);
    if( !self->render )
    {
        if( TaskWorker_SoundRender_AudioDebug() )
            TORIRS_LOG("%s sound: effect %d has no audible tone\n",
                RSCache_IsDat1(&self->profile) ? "dat1" : "dat2",
                self->sound_id);
        reply_status(self, TASKWORKER_SOUND_NO_TONE);
        PT_EXIT(&self->pt);
    }
    /* In steps of TORIRS_SOUND_RENDER_STEP_SAMPLES samples of work, checking
     * the slice after each: the client's slice inline, the worker's turn on a
     * thread. */
    while( !RSCache_SoundRenderStep(self->render, TORIRS_SOUND_RENDER_STEP_SAMPLES) )
        TASK_YIELD_IF_SPENT(&self->half.task, &self->pt, io);

    {
        struct RSCache_SoundPcm pcm;
        struct TaskWorker_SoundRenderPcm* head;

        RSCache_SoundRenderTake(self->render, &pcm);
        head = TaskWorker_Threaded_BlockNew((int)sizeof(*head) + (pcm.sample_count > 0 ? pcm.sample_count : 0));
        head->queue_delay = self->queue_delay;
        head->sample_count = pcm.sample_count > 0 ? pcm.sample_count : 0;
        head->sample_rate = pcm.sample_rate;
        head->loop_start = pcm.loop_start;
        head->loop_end = pcm.loop_end;
        if( head->sample_count > 0 )
            memcpy(head + 1, pcm.samples, (size_t)head->sample_count);
        RSCache_SoundPcmRelease(&pcm);
        TaskWorker_Reply(in, TASKWORKER_SOUND_RENDERED, head);
    }

    PT_END(&self->pt);
}

static void
TaskWorker_Threaded_SoundRender_Free(struct ToriRS_Task* task_base)
{
    struct TaskWorker_Threaded_SoundRender* self = (struct TaskWorker_Threaded_SoundRender*)task_base;

    RSCache_SoundRenderFree(self->render);
    RSCache_SoundEffectFree(self->effect);
    ToriMem_Free(ToriMem_Assets(), self);
}

static struct ToriRS_TaskVTable TaskWorker_Threaded_SoundRender_VTable = {
    .run = TaskWorker_Threaded_SoundRender_Run,
    .free = TaskWorker_Threaded_SoundRender_Free,
};

static struct ToriRS_Task*
TaskWorker_Threaded_SoundRender_Create(
    void const* start_bytes,
    int start_size,
    struct TaskWorker_Inbox** inbox_out)
{
    struct TaskWorker_SoundRenderStart start;
    struct TaskWorker_Threaded_SoundRender* self;

    assert(start_bytes);
    assert(start_size == (int)sizeof(start));
    assert(inbox_out);
    (void)start_size;
    memcpy(&start, start_bytes, sizeof(start));
    self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    assert(self);
    self->half.task.vtable = &TaskWorker_Threaded_SoundRender_VTable;
    strcpy(self->half.task.name, "TaskWorker_Threaded_SoundRender");
    self->profile = start.profile;
    RSCache_ProfileFromWire(&self->profile);
    self->sound_id = start.sound_id;
    self->disk_table = RSCache_IsDat1(&self->profile)
                           ? -1
                           : RSCache_Dat2DiskTableForGame(self->profile.game, RSCACHE_DAT2_TABLE_SOUND_EFFECTS);
    PT_INIT(&self->pt);
    *inbox_out = &self->half.inbox;
    return &self->half.task;
}

struct TaskWorker_Type const TaskWorker_Threaded_SoundRender_Type = {
    .name = "TaskWorker_Threaded_SoundRender",
    /* Each message stands alone: RENDER_ID, or the record after a MISSING. */
    .conversation = TASKWORKER_STATELESS,
    /* The record, its decode, the render's working buffers and the reply:
     * the longest osrs242 effect renders to about 200 KB; the reference
     * table of the effects table decodes to well under 1 MB. */
    .peak_bytes = 4u * 1024u * 1024u,
    .create = TaskWorker_Threaded_SoundRender_Create,
    .prepare = TaskWorker_SoundRender_Prepare,
};

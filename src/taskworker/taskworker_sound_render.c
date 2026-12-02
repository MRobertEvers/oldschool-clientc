/*
 * TaskWorker_SoundRender: the client's message functions and the worker half.
 * See taskworker_sound_render.h. Nothing here names the App or the provider:
 * the worker module links this file alone.
 */
#include "taskworker/taskworker_sound_render.h"

#include "engine/torirs_sound_from_rscache.h"
#include "log/torirs_log.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* ---- shared ---------------------------------------------------------------- */

void
TaskWorker_SoundRender_RecordOf(
    struct RSCache_Dat2DiskArchive const* archive,
    char const** record,
    int* size,
    struct RSCache_FileList** group_out)
{
    assert(archive);
    assert(record);
    assert(size);
    assert(group_out);
    *record = archive->data;
    *size = archive->data_size;
    *group_out = NULL;
    /* file_count arrives filled: from the reference table, by the executor on
     * the game thread and by the worker's own read of it. */
    if( archive->file_count > 1 )
    {
        struct RSCache_FileList* group =
            RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
        if( group && group->file_count > 0 )
        {
            *record = group->files[0];
            *size = group->file_sizes[0];
        }
        *group_out = group;
    }
}

/* ---- the client's messages --------------------------------------------------- */

void
TaskWorker_SoundRender_ClientOpen(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    struct RSCache const* profile,
    int sound_id)
{
    struct TaskWorker_SoundRenderStart* start;

    assert(io);
    assert(client);
    assert(profile);
    start = TaskWorker_Threaded_BlockNew((int)sizeof(*start));
    start->profile = *profile;
    start->sound_id = sound_id;
    TaskWorker_ClientOpen(io, client, TASKWORKER_KIND_SOUND_RENDER, start);
}

void
TaskWorker_SoundRender_ClientRenderId(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client)
{
    TaskWorker_ClientSend(io, client, TASKWORKER_SOUND_RENDER_ID, NULL);
}

void
TaskWorker_SoundRender_ClientRenderRecord(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    void const* record,
    int record_size)
{
    assert(record);
    assert(record_size > 0);
    TaskWorker_ClientSend(io, client, TASKWORKER_SOUND_RENDER_RECORD, TaskWorker_Threaded_BlockCopy(record, record_size));
}

void
TaskWorker_SoundRender_ClientRenderTrimmed(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int queue_delay,
    void const* record,
    int record_size)
{
    struct TaskWorker_SoundRenderTrimmed* head;

    assert(record);
    assert(record_size > 0);
    head = TaskWorker_Threaded_BlockNew((int)sizeof(*head) + record_size);
    head->queue_delay = queue_delay;
    memcpy(head + 1, record, (size_t)record_size);
    TaskWorker_ClientSend(io, client, TASKWORKER_SOUND_RENDER_TRIMMED, head);
}

int
TaskWorker_SoundRender_ClientStatus(struct TaskWorker_Client const* client)
{
    int op;
    int size;

    (void)TaskWorker_ClientReply(client, &op, &size);
    return op;
}

int
TaskWorker_SoundRender_ClientRenderReply(
    struct TaskWorker_Client const* client,
    struct TaskWorker_SoundRenderPcmView* out)
{
    int op;
    int size;
    void const* reply = TaskWorker_ClientReply(client, &op, &size);

    assert(out);
    memset(out, 0, sizeof(*out));
    if( op != TASKWORKER_SOUND_RENDERED )
        return op;
    assert(reply);
    assert(size >= (int)sizeof(out->head));
    memcpy(&out->head, reply, sizeof(out->head));
    assert(size == (int)sizeof(out->head) + out->head.sample_count);
    out->samples = (uint8_t const*)reply + sizeof(out->head);
    return op;
}

/* TORIRS_AUDIO_DEBUG, read once on the game thread before any worker thread
 * starts (TaskWorker_SoundRender_Prepare) and only read after: a worker that
 * called getenv would race the game thread's setenv (the embedded server sets
 * its environment; on Windows that rewrites the CRT's block). */
static int s_audio_debug = -1;

static int
audio_debug(void)
{
    if( s_audio_debug < 0 )
        s_audio_debug = getenv("TORIRS_AUDIO_DEBUG") != NULL;
    return s_audio_debug;
}

/* ---- the worker half ----------------------------------------------------------- */

struct TaskWorker_SoundRender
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
    struct TaskWorker_SoundRender* self,
    int status)
{
    TaskWorker_Reply(&self->half.inbox, status, NULL);
}

/* The record in `bytes`, decoded; NULL (with the reason logged as the
 * loaders always logged it) when it is a sample or does not decode. */
static struct RSCache_SoundEffect*
decode_record(
    struct TaskWorker_SoundRender* self,
    char const* record,
    int record_size)
{
    struct RSCache_SoundEffect* effect;

    if( RSCache_SoundIsSampleBlob(record, record_size) )
    {
        if( audio_debug() )
            TORIRS_LOG("dat2 sound: effect %d is a compressed sample, not decoded\n", self->sound_id);
        return NULL;
    }
    effect = RSCache_SoundEffectNewDecode(&self->profile, (char*)record, record_size);
    if( !effect )
        TORIRS_LOG("dat2 sound: effect %d did not decode\n", self->sound_id);
    else if( effect->_consumed != record_size )
        TORIRS_LOG("dat2 sound: effect %d consumed %d of %d bytes\n", self->sound_id, effect->_consumed, record_size);
    return effect;
}

/* The effect in the stored group the inbox's read found, with the table's
 * reference table for its file count. NULL with *missing set when the
 * container would not open (as good as not stored: the client reads it). */
static struct RSCache_SoundEffect*
decode_stored(
    struct TaskWorker_SoundRender* self,
    struct RSCache_ReferenceTable* table,
    int* missing)
{
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_FileList* group = NULL;
    struct RSCache_SoundEffect* effect;
    char const* record;
    int record_size;
    int size;
    void const* bytes = TaskWorker_StoreBytes(&self->half.inbox, &size);

    *missing = 1;
    if( !bytes || size <= 0 )
        return NULL;
    archive = RSCACHE_CALLOC(1, sizeof(*archive));
    assert(archive);
    archive->data = RSCACHE_MALLOC((size_t)size);
    assert(archive->data);
    memcpy(archive->data, bytes, (size_t)size);
    archive->data_size = size;
    archive->table_id = self->disk_table;
    archive->archive_id = self->sound_id;
    if( !RSCache_ArchiveDecryptDecompress(archive, NULL) ||
        !RSCache_Dat2DiskArchiveInitMetadataFromTable(table, archive) )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }
    *missing = 0;
    TaskWorker_SoundRender_RecordOf(archive, &record, &record_size, &group);
    effect = decode_record(self, record, record_size);
    if( group )
        RSCache_FileListFree(group);
    RSCache_Dat2DiskArchiveFree(archive);
    return effect;
}

/* Decode the stored reference table the inbox's read found, and keep it. */
static void
keep_ref_table(struct TaskWorker_SoundRender* self)
{
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_ReferenceTable* table;
    int size;
    void const* bytes = TaskWorker_StoreBytes(&self->half.inbox, &size);

    if( !bytes || size <= 0 )
        return;
    archive = RSCACHE_CALLOC(1, sizeof(*archive));
    assert(archive);
    archive->data = RSCACHE_MALLOC((size_t)size);
    assert(archive->data);
    memcpy(archive->data, bytes, (size_t)size);
    archive->data_size = size;
    archive->table_id = 255;
    archive->archive_id = self->disk_table;
    if( RSCache_ArchiveDecryptDecompress(archive, NULL) )
    {
        table = RSCache_ReferenceTableNewDecode(archive->data, archive->data_size);
        if( table )
            TaskWorker_ProgramKeepRefTable(self->half.inbox.program, self->disk_table, table);
    }
    RSCache_Dat2DiskArchiveFree(archive);
}

static int
TaskWorker_SoundRender_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct TaskWorker_SoundRender* self = (struct TaskWorker_SoundRender*)task_base;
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
             * and outlives it. */
            table = TaskWorker_ProgramRefTable(in->program, self->disk_table);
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

            self->effect = decode_record(self, record, size);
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
        if( audio_debug() )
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
TaskWorker_SoundRender_Free(struct ToriRS_Task* task_base)
{
    struct TaskWorker_SoundRender* self = (struct TaskWorker_SoundRender*)task_base;

    RSCache_SoundRenderFree(self->render);
    RSCache_SoundEffectFree(self->effect);
    ToriMem_Free(ToriMem_Assets(), self);
}

static struct ToriRS_TaskVTable TaskWorker_SoundRender_VTable = {
    .run = TaskWorker_SoundRender_Run,
    .free = TaskWorker_SoundRender_Free,
};

static struct ToriRS_Task*
TaskWorker_SoundRender_Create(
    void const* start_bytes,
    int start_size,
    struct TaskWorker_Inbox** inbox_out)
{
    struct TaskWorker_SoundRenderStart start;
    struct TaskWorker_SoundRender* self;

    assert(start_bytes);
    assert(start_size == (int)sizeof(start));
    assert(inbox_out);
    (void)start_size;
    memcpy(&start, start_bytes, sizeof(start));
    self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    assert(self);
    self->half.task.vtable = &TaskWorker_SoundRender_VTable;
    strcpy(self->half.task.name, "TaskWorker_SoundRender");
    self->profile = start.profile;
    self->sound_id = start.sound_id;
    self->disk_table = RSCache_IsDat1(&self->profile)
                           ? -1
                           : RSCache_Dat2DiskTableForGame(self->profile.game, RSCACHE_DAT2_TABLE_SOUND_EFFECTS);
    PT_INIT(&self->pt);
    *inbox_out = &self->half.inbox;
    return &self->half.task;
}

static void
TaskWorker_SoundRender_Prepare(void)
{
    RSCache_SoundRenderPrepare();
    (void)audio_debug();
}

struct TaskWorker_Type const TaskWorker_SoundRender_Type = {
    .name = "TaskWorker_SoundRender",
    /* Each message stands alone: RENDER_ID, or the record after a MISSING. */
    .conversation = TASKWORKER_STATELESS,
    /* The record, its decode, the render's working buffers and the reply:
     * the longest osrs242 effect renders to about 200 KB; the reference
     * table of the effects table decodes to well under 1 MB. */
    .peak_bytes = 4u * 1024u * 1024u,
    .create = TaskWorker_SoundRender_Create,
    .prepare = TaskWorker_SoundRender_Prepare,
};

/*
 * TaskWorker_Threaded_SampleDecode: the worker half, on a worker thread (or a
 * test service's serialized placement). It reads the setup and the sample
 * from the persisted store itself (the setup parsed once per worker program),
 * decodes, and replies with the PCM in parts of blocks. See
 * taskworker_sample_decode.h. Nothing here names the App, the provider or the
 * sound bank: the worker module links this file.
 */
#include "taskworker/taskworker_sample_decode.h"

#include "engine/torirs_sound_from_rscache.h"

#include <assert.h>
#include <string.h>

struct TaskWorker_Threaded_SampleDecode
{
    struct TaskWorker_Half half;
    struct pt pt;
    struct RSCache profile;
    int source;
    int sample_id;
    int setup_id;
    /* On-disk tables: the sample's, and the music samples' (the setup's). */
    int disk_table;
    int setup_disk_table;
    /* The start's bytes, when the client read them (Assets; NULL: the store). */
    char* setup_bytes;
    int setup_size;
    char* sample_bytes;
    int sample_size;
    /* The sample's archive, decompressed; the decoders borrow its data. */
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_VorbisSampleDecode* vorbis;
    struct RSCache_AudioSample* decoded;
    struct RSCache_SoundEffect* effect;
    struct RSCache_SoundRender* render;
    int16_t* widened;
    /* What the replies give. */
    struct TaskWorker_SampleDecodePcm head;
    int16_t const* pcm;
    int part;
};

/* The container the inbox's read found, decompressed; NULL when there was
 * none or it would not open (as good as not stored: the client reads it). */
static struct RSCache_Dat2DiskArchive*
archive_of_store(
    struct TaskWorker_Threaded_SampleDecode* self,
    int table,
    int id)
{
    struct RSCache_Dat2DiskArchive* archive;
    int size;
    void const* bytes = TaskWorker_StoreBytes(&self->half.inbox, &size);

    if( !bytes || size <= 0 )
        return NULL;
    archive = TaskWorker_SampleDecode_ArchiveOfBytes(bytes, size);
    archive->table_id = table;
    archive->archive_id = id;
    if( !RSCache_ArchiveDecryptDecompress(archive, NULL) )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }
    return archive;
}

/* Decode the stored reference table the inbox's read found for `table`, and
 * keep it in the program. */
static void
keep_ref_table(
    struct TaskWorker_Threaded_SampleDecode* self,
    int table)
{
    struct RSCache_Dat2DiskArchive* archive = archive_of_store(self, 255, table);
    struct RSCache_ReferenceTable* decoded;

    if( !archive )
        return;
    decoded = RSCache_ReferenceTableNewDecode(archive->data, archive->data_size);
    if( decoded )
        TaskWorker_ProgramKeepRefTable(self->half.inbox.program, table, decoded);
    RSCache_Dat2DiskArchiveFree(archive);
}

/* Does the program's reference table of `table` list `id`? */
static int
table_lists(
    struct TaskWorker_Threaded_SampleDecode* self,
    int table,
    int id)
{
    struct RSCache_ReferenceTable* rt = TaskWorker_ProgramRefTable(self->half.inbox.program, table);

    return rt && RSCache_ReferenceTableHasArchive(rt, id);
}

static void
reply_status(
    struct TaskWorker_Threaded_SampleDecode* self,
    int status)
{
    TaskWorker_Reply(&self->half.inbox, status, NULL);
}

/* The DECODED reply: the head and part 0. */
static void
reply_decoded(struct TaskWorker_Threaded_SampleDecode* self)
{
    int const count = TaskWorker_SampleDecode_PartSamples(&self->head, 0);
    int const bytes = (count > 0 ? count : 0) * (int)sizeof(int16_t);
    struct TaskWorker_SampleDecodePcm* head = TaskWorker_Threaded_BlockNew((int)sizeof(*head) + bytes);

    *head = self->head;
    if( bytes > 0 )
        memcpy(head + 1, self->pcm, (size_t)bytes);
    TaskWorker_Reply(&self->half.inbox, TASKWORKER_SAMPLE_DECODED, head);
}

static void
reply_part(struct TaskWorker_Threaded_SampleDecode* self)
{
    int const count = TaskWorker_SampleDecode_PartSamples(&self->head, self->part);
    void* block;

    assert(count > 0);
    block = TaskWorker_Threaded_BlockNew(count * (int)sizeof(int16_t));
    memcpy(block, self->pcm + TaskWorker_SampleDecode_PartFirst(self->part), (size_t)count * sizeof(int16_t));
    TaskWorker_Reply(&self->half.inbox, TASKWORKER_SAMPLE_PART_SAMPLES, block);
}

/* The rendered effect, widened to the bank's 16 bits (what the music loader
 * always did: ((s - 128) << 8)). */
static void
take_render(struct TaskWorker_Threaded_SampleDecode* self)
{
    struct RSCache_SoundPcm pcm;

    RSCache_SoundRenderTake(self->render, &pcm);
    memset(&self->head, 0, sizeof(self->head));
    self->head.sample_rate = pcm.sample_rate;
    self->head.sample_count = pcm.sample_count > 0 ? pcm.sample_count : 0;
    self->head.loop_start = 0;
    self->head.loop_end = self->head.sample_count;
    self->widened = TaskWorker_SampleDecode_Widen(&pcm);
    self->pcm = self->widened;
    RSCache_SoundPcmRelease(&pcm);
}

static void
take_vorbis(struct TaskWorker_Threaded_SampleDecode* self)
{
    memset(&self->head, 0, sizeof(self->head));
    self->head.sample_rate = self->decoded->sample_rate;
    self->head.sample_count = self->decoded->samples && self->decoded->sample_count > 0
                                  ? self->decoded->sample_count
                                  : 0;
    self->head.loop_start = self->decoded->loop_start;
    self->head.loop_end = self->decoded->loop_end;
    self->head.loop = self->decoded->loop ? 1 : 0;
    self->pcm = self->decoded->samples;
}

static int
TaskWorker_Threaded_SampleDecode_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct TaskWorker_Threaded_SampleDecode* self = (struct TaskWorker_Threaded_SampleDecode*)task_base;
    struct TaskWorker_Inbox* in = &self->half.inbox;

    PT_BEGIN(&self->pt);

    TASKWORKER_AWAIT_MESSAGE(&self->pt, in);
    assert(TaskWorker_MessageOp(in) == TASKWORKER_SAMPLE_DECODE);

    /* The setup: once per program. */
    if( self->source == TASKWORKER_SAMPLE_VORBIS && !TaskWorker_ProgramKept(in->program, TaskWorker_SampleDecode_SetupKey(self->setup_disk_table, self->setup_id)) )
    {
        struct RSCache_Dat2DiskArchive* archive = NULL;
        struct RSCache_VorbisSetup* setup;

        if( self->setup_bytes )
            archive = TaskWorker_SampleDecode_ArchiveOfBytes(self->setup_bytes, self->setup_size);
        else
        {
            if( !TaskWorker_ProgramRefTable(in->program, self->setup_disk_table) )
            {
                TASKWORKER_STORE_READ(&self->pt, in, 255, self->setup_disk_table, 0);
                keep_ref_table(self, self->setup_disk_table);
                TaskWorker_StoreRelease(in);
            }
            if( !table_lists(self, self->setup_disk_table, self->setup_id) )
            {
                reply_status(self, TASKWORKER_SAMPLE_MISSING);
                PT_EXIT(&self->pt);
            }
            TASKWORKER_STORE_READ(&self->pt, in, self->setup_disk_table, self->setup_id, 0);
            archive = archive_of_store(self, self->setup_disk_table, self->setup_id);
            TaskWorker_StoreRelease(in);
            if( !archive )
            {
                reply_status(self, TASKWORKER_SAMPLE_MISSING);
                PT_EXIT(&self->pt);
            }
        }
        setup = RSCache_VorbisSetupNewDecode(archive->data, archive->data_size);
        RSCache_Dat2DiskArchiveFree(archive);
        if( !setup )
        {
            reply_status(self, TASKWORKER_SAMPLE_SETUP_INVALID);
            PT_EXIT(&self->pt);
        }
        /* Another half this program hosts may have kept it while this one
         * read: the first stays, as the decodes in flight borrow it. */
        if( TaskWorker_ProgramKept(in->program, TaskWorker_SampleDecode_SetupKey(self->setup_disk_table, self->setup_id)) )
            RSCache_VorbisSetupFree(setup);
        else
            TaskWorker_ProgramKeep(in->program, TaskWorker_SampleDecode_SetupKey(self->setup_disk_table, self->setup_id), setup, TaskWorker_SampleDecode_SetupFree);
    }

    /* The sample. */
    if( self->sample_bytes )
        self->archive = TaskWorker_SampleDecode_ArchiveOfBytes(self->sample_bytes, self->sample_size);
    else
    {
        if( !TaskWorker_ProgramRefTable(in->program, self->disk_table) )
        {
            TASKWORKER_STORE_READ(&self->pt, in, 255, self->disk_table, 0);
            keep_ref_table(self, self->disk_table);
            TaskWorker_StoreRelease(in);
        }
        if( !table_lists(self, self->disk_table, self->sample_id) )
        {
            reply_status(self, TASKWORKER_SAMPLE_MISSING);
            PT_EXIT(&self->pt);
        }
        TASKWORKER_STORE_READ(&self->pt, in, self->disk_table, self->sample_id, 0);
        self->archive = archive_of_store(self, self->disk_table, self->sample_id);
        TaskWorker_StoreRelease(in);
        if( !self->archive )
        {
            reply_status(self, TASKWORKER_SAMPLE_MISSING);
            PT_EXIT(&self->pt);
        }
    }

    if( self->source == TASKWORKER_SAMPLE_VORBIS )
    {
        self->vorbis = RSCache_VorbisSampleDecodeNew(
            TaskWorker_ProgramKept(in->program, TaskWorker_SampleDecode_SetupKey(self->setup_disk_table, self->setup_id)), self->archive->data, self->archive->data_size);
        if( !self->vorbis )
        {
            reply_status(self, TASKWORKER_SAMPLE_NOT_DECODED);
            PT_EXIT(&self->pt);
        }
        /* TASKWORKER_SAMPLE_DECODE_FRAMES frames a step: the client's slice inline, the
         * worker's turn on a thread. */
        while( !RSCache_VorbisSampleDecodeStep(self->vorbis, TASKWORKER_SAMPLE_DECODE_FRAMES) )
            TASK_YIELD_IF_SPENT(&self->half.task, &self->pt, io);
        self->decoded = RSCache_VorbisSampleDecodeTake(self->vorbis);
        if( !self->decoded )
        {
            reply_status(self, TASKWORKER_SAMPLE_NOT_DECODED);
            PT_EXIT(&self->pt);
        }
        take_vorbis(self);
    }
    else
    {
        /* The archive whole, untrimmed, as the music loader always rendered
         * a percussion sample. */
        self->effect = RSCache_SoundEffectNewDecode(&self->profile, self->archive->data, self->archive->data_size);
        if( self->effect )
            self->render = RSCache_SoundRenderNew(&self->profile, self->effect);
        if( !self->render )
        {
            reply_status(self, TASKWORKER_SAMPLE_NOT_DECODED);
            PT_EXIT(&self->pt);
        }
        while( !RSCache_SoundRenderStep(self->render, TORIRS_SOUND_RENDER_STEP_SAMPLES) )
            TASK_YIELD_IF_SPENT(&self->half.task, &self->pt, io);
        take_render(self);
    }
    RSCache_Dat2DiskArchiveFree(self->archive);
    self->archive = NULL;

    self->head.part_count = self->head.sample_count > 0
                                ? (self->head.sample_count + TASKWORKER_SAMPLE_PART_SAMPLES_MAX - 1) /
                                      TASKWORKER_SAMPLE_PART_SAMPLES_MAX
                                : 1;
    reply_decoded(self);
    for( self->part = 1; self->part < self->head.part_count; self->part++ )
    {
        TASKWORKER_AWAIT_MESSAGE(&self->pt, in);
        assert(TaskWorker_MessageOp(in) == TASKWORKER_SAMPLE_PART);
        {
            int size;
            int32_t index;
            void const* message = TaskWorker_Message(in, &size);

            assert(message);
            assert(size == (int)sizeof(index));
            memcpy(&index, message, sizeof(index));
            /* A client asks for the parts in order. */
            assert(index == self->part);
            (void)index;
        }
        reply_part(self);
    }

    PT_END(&self->pt);
}

static void
TaskWorker_Threaded_SampleDecode_Free(struct ToriRS_Task* task_base)
{
    struct TaskWorker_Threaded_SampleDecode* self = (struct TaskWorker_Threaded_SampleDecode*)task_base;

    RSCache_Dat2DiskArchiveFree(self->archive);
    RSCache_VorbisSampleDecodeFree(self->vorbis);
    if( self->decoded )
        RSCache_AudioSampleFree(self->decoded);
    RSCache_SoundRenderFree(self->render);
    if( self->effect )
        RSCache_SoundEffectFree(self->effect);
    ToriMem_Free(ToriMem_Assets(), self->widened);
    ToriMem_Free(ToriMem_Assets(), self->setup_bytes);
    ToriMem_Free(ToriMem_Assets(), self->sample_bytes);
    ToriMem_Free(ToriMem_Assets(), self);
}

static struct ToriRS_TaskVTable TaskWorker_Threaded_SampleDecode_VTable = {
    .run = TaskWorker_Threaded_SampleDecode_Run,
    .free = TaskWorker_Threaded_SampleDecode_Free,
};

static char*
copy_bytes(
    char const* bytes,
    int size)
{
    char* copy;

    if( size <= 0 )
        return NULL;
    copy = ToriMem_Alloc(ToriMem_Assets(), (size_t)size);
    assert(copy);
    memcpy(copy, bytes, (size_t)size);
    return copy;
}

static struct ToriRS_Task*
TaskWorker_Threaded_SampleDecode_Create(
    void const* start_bytes,
    int start_size,
    struct TaskWorker_Inbox** inbox_out)
{
    struct TaskWorker_SampleDecodeStart start;
    struct TaskWorker_Threaded_SampleDecode* self;
    char const* tail;

    assert(start_bytes);
    assert(start_size >= (int)sizeof(start));
    assert(inbox_out);
    memcpy(&start, start_bytes, sizeof(start));
    assert(start.setup_size >= 0);
    assert(start.sample_size >= 0);
    assert(start_size == (int)sizeof(start) + start.setup_size + start.sample_size);
    (void)start_size;
    assert(!RSCache_IsDat1(&start.profile));
    tail = (char const*)start_bytes + sizeof(start);
    self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    assert(self);
    self->half.task.vtable = &TaskWorker_Threaded_SampleDecode_VTable;
    strcpy(self->half.task.name, "TW_Threaded_SampleDecode");
    self->profile = start.profile;
    RSCache_ProfileFromWire(&self->profile);
    self->source = start.source;
    self->sample_id = start.sample_id;
    self->setup_id = start.setup_id;
    self->setup_disk_table = RSCache_Dat2DiskTableForGame(self->profile.game, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES);
    self->disk_table = self->source == TASKWORKER_SAMPLE_VORBIS
                           ? self->setup_disk_table
                           : RSCache_Dat2DiskTableForGame(self->profile.game, RSCACHE_DAT2_TABLE_SOUND_EFFECTS);
    self->setup_bytes = copy_bytes(tail, start.setup_size);
    self->setup_size = start.setup_size;
    self->sample_bytes = copy_bytes(tail + start.setup_size, start.sample_size);
    self->sample_size = start.sample_size;
    PT_INIT(&self->pt);
    *inbox_out = &self->half.inbox;
    return &self->half.task;
}

/* PEAK, worst case of one half (measured: logs/taskq/worker_pairs/NOTES.md):
 * the decoder's PCM, a part's copy of up to 512 KB, the stored container and
 * its decompressed copy, the setup, and the reference tables of the music
 * samples and sound effects (the program's, counted here as the sound
 * render counts its own). */
struct TaskWorker_Type const TaskWorker_Threaded_MusicSampleDecode_Type = {
    .name = "TaskWorker_Threaded_MusicSampleDecode",
    /* One half answers DECODE and then each PART: it holds the PCM. */
    .conversation = TASKWORKER_STATEFUL,
    /* The largest osrs242 music sample decodes to 792 KB of PCM; with part
     * 0's 512 KB copy and its container (compressed and decompressed, at most
     * 54 KB each) a half holds under 1.4 MB. A song's fan-out is up to
     * ~30 samples: 2 MB admits 32 at once natively (64 MB), 16 in the
     * browser (32 MB); the rest run inline. */
    .peak_bytes = 2u * 1024u * 1024u,
    .create = TaskWorker_Threaded_SampleDecode_Create,
    .prepare = TaskWorker_SampleDecode_Prepare,
};

struct TaskWorker_Type const TaskWorker_Threaded_SoundSampleDecode_Type = {
    .name = "TaskWorker_Threaded_SoundSampleDecode",
    .conversation = TASKWORKER_STATEFUL,
    /* The longest rev-727 recorded sample decodes to 4.4 MB of PCM. */
    .peak_bytes = 8u * 1024u * 1024u,
    .create = TaskWorker_Threaded_SampleDecode_Create,
    .prepare = TaskWorker_SampleDecode_Prepare,
};

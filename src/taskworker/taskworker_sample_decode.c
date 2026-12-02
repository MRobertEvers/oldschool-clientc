/*
 * TaskWorker_SampleDecode: the client's message functions and the worker half.
 * See taskworker_sample_decode.h. Nothing here names the App, the provider or
 * the sound bank: the worker module links this file alone.
 */
#include "taskworker/taskworker_sample_decode.h"

#include "engine/torirs_sound_from_rscache.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* Frames of a Vorbis decode between two asks of "is the slice over?" (the
 * music and rev-727 decode jobs' step). */
#define SAMPLE_DECODE_FRAMES 4096

/* ---- the client's messages --------------------------------------------------- */

void
TaskWorker_SampleDecode_ClientOpen(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int kind,
    struct RSCache const* profile,
    int source,
    int sample_id,
    int setup_id,
    void const* setup,
    int setup_size,
    void const* sample,
    int sample_size)
{
    struct TaskWorker_SampleDecodeStart* start;
    char* tail;

    assert(io);
    assert(client);
    assert(profile);
    assert(kind == TASKWORKER_KIND_MUSIC_SAMPLE_DECODE || kind == TASKWORKER_KIND_SOUND_SAMPLE_DECODE);
    assert(source == TASKWORKER_SAMPLE_VORBIS || source == TASKWORKER_SAMPLE_EFFECT);
    assert(setup_size >= 0);
    assert(sample_size >= 0);
    assert(setup || setup_size == 0);
    assert(sample || sample_size == 0);
    start = TaskWorker_Threaded_BlockNew((int)sizeof(*start) + setup_size + sample_size);
    start->profile = *profile;
    start->source = source;
    start->sample_id = sample_id;
    start->setup_id = setup_id;
    start->setup_size = setup_size;
    start->sample_size = sample_size;
    tail = (char*)(start + 1);
    if( setup_size > 0 )
        memcpy(tail, setup, (size_t)setup_size);
    if( sample_size > 0 )
        memcpy(tail + setup_size, sample, (size_t)sample_size);
    TaskWorker_ClientOpen(io, client, kind, start);
}

void
TaskWorker_SampleDecode_ClientDecode(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client)
{
    TaskWorker_ClientSend(io, client, TASKWORKER_SAMPLE_DECODE, NULL);
}

int
TaskWorker_SampleDecode_ClientStatus(struct TaskWorker_Client const* client)
{
    int op;
    int size;

    (void)TaskWorker_ClientReply(client, &op, &size);
    return op;
}

/* The samples parts [0, part) have filled. */
static int
part_first_sample(int part)
{
    return part * TASKWORKER_SAMPLE_PART_SAMPLES_MAX;
}

static int
part_sample_count(
    struct TaskWorker_SampleDecodePcm const* head,
    int part)
{
    int const left = head->sample_count - part_first_sample(part);

    return left < TASKWORKER_SAMPLE_PART_SAMPLES_MAX ? left : TASKWORKER_SAMPLE_PART_SAMPLES_MAX;
}

int
TaskWorker_SampleDecode_ClientTakeDecoded(
    struct TaskWorker_Client const* client,
    struct TaskWorker_SampleDecodeResult* out)
{
    int op;
    int size;
    void const* reply = TaskWorker_ClientReply(client, &op, &size);
    int count;

    assert(out);
    assert(op == TASKWORKER_SAMPLE_DECODED);
    assert(reply);
    assert(size >= (int)sizeof(out->head));
    memset(out, 0, sizeof(*out));
    memcpy(&out->head, reply, sizeof(out->head));
    assert(out->head.sample_count >= 0);
    assert(out->head.part_count >= 1);
    if( out->head.sample_count > 0 )
    {
        /* ASSET: the bank or the sound adopts or copies it. */
        out->samples = ToriMem_Alloc(ToriMem_Assets(), (size_t)out->head.sample_count * sizeof(int16_t));
        assert(out->samples);
    }
    count = part_sample_count(&out->head, 0);
    assert(size == (int)sizeof(out->head) + (count > 0 ? count : 0) * (int)sizeof(int16_t));
    if( count > 0 )
        memcpy(out->samples, (char const*)reply + sizeof(out->head), (size_t)count * sizeof(int16_t));
    out->parts_taken = 1;
    return out->parts_taken < out->head.part_count;
}

void
TaskWorker_SampleDecode_ClientPart(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    struct TaskWorker_SampleDecodeResult const* out)
{
    int32_t* index;

    assert(out);
    assert(out->parts_taken >= 1);
    assert(out->parts_taken < out->head.part_count);
    index = TaskWorker_Threaded_BlockNew((int)sizeof(*index));
    *index = out->parts_taken;
    TaskWorker_ClientSend(io, client, TASKWORKER_SAMPLE_PART, index);
}

int
TaskWorker_SampleDecode_ClientTakePart(
    struct TaskWorker_Client const* client,
    struct TaskWorker_SampleDecodeResult* out)
{
    int op;
    int size;
    void const* reply = TaskWorker_ClientReply(client, &op, &size);
    int count;

    assert(out);
    assert(op == TASKWORKER_SAMPLE_PART_SAMPLES);
    assert(reply);
    assert(out->parts_taken < out->head.part_count);
    count = part_sample_count(&out->head, out->parts_taken);
    assert(count > 0);
    assert(size == count * (int)sizeof(int16_t));
    (void)count;
    memcpy(out->samples + part_first_sample(out->parts_taken), reply, (size_t)size);
    out->parts_taken++;
    return out->parts_taken < out->head.part_count;
}

void
TaskWorker_SampleDecode_ResultRelease(struct TaskWorker_SampleDecodeResult* out)
{
    assert(out);
    ToriMem_Free(ToriMem_Assets(), out->samples);
    memset(out, 0, sizeof(*out));
}

/* ---- the worker half ----------------------------------------------------------- */

struct TaskWorker_SampleDecode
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

static void
setup_free(void* setup)
{
    RSCache_VorbisSetupFree(setup);
}

/* The program's key for the setup: on-disk table and archive. */
static uint32_t
setup_key(struct TaskWorker_SampleDecode const* self)
{
    assert(self->setup_disk_table >= 0);
    assert(self->setup_disk_table < 256);
    assert(self->setup_id >= 0);
    assert(self->setup_id < 65536);
    return 0x56000000u | ((uint32_t)self->setup_disk_table << 16) | (uint32_t)self->setup_id;
}

/* An archive holding a copy of `bytes`, already decompressed. */
static struct RSCache_Dat2DiskArchive*
archive_of_bytes(
    char const* bytes,
    int size)
{
    struct RSCache_Dat2DiskArchive* archive = RSCACHE_CALLOC(1, sizeof(*archive));

    assert(archive);
    assert(size > 0);
    archive->data = RSCACHE_MALLOC((size_t)size);
    assert(archive->data);
    memcpy(archive->data, bytes, (size_t)size);
    archive->data_size = size;
    return archive;
}

/* The container the inbox's read found, decompressed; NULL when there was
 * none or it would not open (as good as not stored: the client reads it). */
static struct RSCache_Dat2DiskArchive*
archive_of_store(
    struct TaskWorker_SampleDecode* self,
    int table,
    int id)
{
    struct RSCache_Dat2DiskArchive* archive;
    int size;
    void const* bytes = TaskWorker_StoreBytes(&self->half.inbox, &size);

    if( !bytes || size <= 0 )
        return NULL;
    archive = archive_of_bytes(bytes, size);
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
    struct TaskWorker_SampleDecode* self,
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
    struct TaskWorker_SampleDecode* self,
    int table,
    int id)
{
    struct RSCache_ReferenceTable* rt = TaskWorker_ProgramRefTable(self->half.inbox.program, table);

    return rt && RSCache_ReferenceTableHasArchive(rt, id);
}

static void
reply_status(
    struct TaskWorker_SampleDecode* self,
    int status)
{
    TaskWorker_Reply(&self->half.inbox, status, NULL);
}

/* The DECODED reply: the head and part 0. */
static void
reply_decoded(struct TaskWorker_SampleDecode* self)
{
    int const count = part_sample_count(&self->head, 0);
    int const bytes = (count > 0 ? count : 0) * (int)sizeof(int16_t);
    struct TaskWorker_SampleDecodePcm* head = TaskWorker_Threaded_BlockNew((int)sizeof(*head) + bytes);

    *head = self->head;
    if( bytes > 0 )
        memcpy(head + 1, self->pcm, (size_t)bytes);
    TaskWorker_Reply(&self->half.inbox, TASKWORKER_SAMPLE_DECODED, head);
}

static void
reply_part(struct TaskWorker_SampleDecode* self)
{
    int const count = part_sample_count(&self->head, self->part);
    void* block;

    assert(count > 0);
    block = TaskWorker_Threaded_BlockNew(count * (int)sizeof(int16_t));
    memcpy(block, self->pcm + part_first_sample(self->part), (size_t)count * sizeof(int16_t));
    TaskWorker_Reply(&self->half.inbox, TASKWORKER_SAMPLE_PART_SAMPLES, block);
}

/* The rendered effect, widened to the bank's 16 bits (what the music loader
 * always did: ((s - 128) << 8)). */
static void
take_render(struct TaskWorker_SampleDecode* self)
{
    struct RSCache_SoundPcm pcm;

    RSCache_SoundRenderTake(self->render, &pcm);
    memset(&self->head, 0, sizeof(self->head));
    self->head.sample_rate = pcm.sample_rate;
    self->head.sample_count = pcm.sample_count > 0 ? pcm.sample_count : 0;
    self->head.loop_start = 0;
    self->head.loop_end = self->head.sample_count;
    if( self->head.sample_count > 0 )
    {
        self->widened = ToriMem_Alloc(ToriMem_Assets(), (size_t)self->head.sample_count * sizeof(int16_t));
        assert(self->widened);
        for( int i = 0; i < self->head.sample_count; i++ )
            self->widened[i] = (int16_t)(((int)pcm.samples[i] - 128) << 8);
    }
    self->pcm = self->widened;
    RSCache_SoundPcmRelease(&pcm);
}

static void
take_vorbis(struct TaskWorker_SampleDecode* self)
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
TaskWorker_SampleDecode_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct TaskWorker_SampleDecode* self = (struct TaskWorker_SampleDecode*)task_base;
    struct TaskWorker_Inbox* in = &self->half.inbox;

    PT_BEGIN(&self->pt);

    TASKWORKER_AWAIT_MESSAGE(&self->pt, in);
    assert(TaskWorker_MessageOp(in) == TASKWORKER_SAMPLE_DECODE);

    /* The setup: once per program. */
    if( self->source == TASKWORKER_SAMPLE_VORBIS && !TaskWorker_ProgramKept(in->program, setup_key(self)) )
    {
        struct RSCache_Dat2DiskArchive* archive = NULL;
        struct RSCache_VorbisSetup* setup;

        if( self->setup_bytes )
            archive = archive_of_bytes(self->setup_bytes, self->setup_size);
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
        if( TaskWorker_ProgramKept(in->program, setup_key(self)) )
            RSCache_VorbisSetupFree(setup);
        else
            TaskWorker_ProgramKeep(in->program, setup_key(self), setup, setup_free);
    }

    /* The sample. */
    if( self->sample_bytes )
        self->archive = archive_of_bytes(self->sample_bytes, self->sample_size);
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
            TaskWorker_ProgramKept(in->program, setup_key(self)), self->archive->data, self->archive->data_size);
        if( !self->vorbis )
        {
            reply_status(self, TASKWORKER_SAMPLE_NOT_DECODED);
            PT_EXIT(&self->pt);
        }
        /* SAMPLE_DECODE_FRAMES frames a step: the client's slice inline, the
         * worker's turn on a thread. */
        while( !RSCache_VorbisSampleDecodeStep(self->vorbis, SAMPLE_DECODE_FRAMES) )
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
TaskWorker_SampleDecode_Free(struct ToriRS_Task* task_base)
{
    struct TaskWorker_SampleDecode* self = (struct TaskWorker_SampleDecode*)task_base;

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

static struct ToriRS_TaskVTable TaskWorker_SampleDecode_VTable = {
    .run = TaskWorker_SampleDecode_Run,
    .free = TaskWorker_SampleDecode_Free,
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
TaskWorker_SampleDecode_Create(
    void const* start_bytes,
    int start_size,
    struct TaskWorker_Inbox** inbox_out)
{
    struct TaskWorker_SampleDecodeStart start;
    struct TaskWorker_SampleDecode* self;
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
    self->half.task.vtable = &TaskWorker_SampleDecode_VTable;
    strcpy(self->half.task.name, "TaskWorker_SampleDecode");
    self->profile = start.profile;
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

static void
TaskWorker_SampleDecode_Prepare(void)
{
    /* A percussion sample renders an effect. */
    RSCache_SoundRenderPrepare();
}

/* PEAK, worst case of one half (measured: logs/taskq/worker_pairs/NOTES.md):
 * the decoder's PCM, a part's copy of up to 512 KB, the stored container and
 * its decompressed copy, the setup, and the reference tables of the music
 * samples and sound effects (the program's, counted here as the sound
 * render counts its own). */
struct TaskWorker_Type const TaskWorker_MusicSampleDecode_Type = {
    .name = "TaskWorker_MusicSampleDecode",
    /* One half answers DECODE and then each PART: it holds the PCM. */
    .conversation = TASKWORKER_STATEFUL,
    /* The largest osrs242 music sample decodes to 792 KB of PCM; with part
     * 0's 512 KB copy and its container (compressed and decompressed, at most
     * 54 KB each) a half holds under 1.4 MB. A song's fan-out is up to
     * ~30 samples: 2 MB admits 32 at once natively (64 MB), 16 in the
     * browser (32 MB); the rest run inline. */
    .peak_bytes = 2u * 1024u * 1024u,
    .create = TaskWorker_SampleDecode_Create,
    .prepare = TaskWorker_SampleDecode_Prepare,
};

struct TaskWorker_Type const TaskWorker_SoundSampleDecode_Type = {
    .name = "TaskWorker_SoundSampleDecode",
    .conversation = TASKWORKER_STATEFUL,
    /* The longest rev-727 recorded sample decodes to 4.4 MB of PCM. */
    .peak_bytes = 8u * 1024u * 1024u,
    .create = TaskWorker_SampleDecode_Create,
    .prepare = TaskWorker_SampleDecode_Prepare,
};

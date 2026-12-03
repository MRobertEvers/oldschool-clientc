/*
 * TaskWorker_Inline_SampleDecode: the direct decode on the game thread, as the
 * song's decode job and the rev-727 sample job did it before the decode was a
 * pair (70a324edd's and 39bddb164's parents): the client reads the setup and
 * the sample with its own IO, the setup is parsed once and kept (the service's
 * inline memo, where the player and the provider kept it), and this task
 * decodes TASKWORKER_SAMPLE_DECODE_FRAMES frames -- or renders
 * TORIRS_SOUND_RENDER_STEP_SAMPLES samples of a percussion effect -- a step,
 * checking the client's slice after each. The PCM is the client's whole: no
 * parts, no block, no copy. See taskworker_sample_decode.h.
 */
#include "taskworker/taskworker_sample_decode.h"

#include "engine/torirs_sound_from_rscache.h"
#include "mem/torimem_rscache.h"

#include <assert.h>
#include <string.h>

struct TaskWorker_Inline_SampleDecode
{
    struct TaskWorker_InlineTask head;
    struct pt pt;
    struct RSCache profile;
    int source;
    int sample_id;
    int setup_id;
    int setup_disk_table;
    /* The sample's archive (a copy of the client's bytes; NULL: none given),
     * and the setup's bytes when the memo has none (NULL otherwise). */
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_Dat2DiskArchive* setup;
    struct RSCache_VorbisSampleDecode* vorbis;
    struct RSCache_SoundEffect* effect;
    struct RSCache_SoundRender* render;
    /* DECODED: the head and the PCM (Assets), until the client takes it. */
    struct TaskWorker_SampleDecodePcm pcm_head;
    int16_t* samples;
};

static int
TaskWorker_Inline_SampleDecode_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct TaskWorker_Inline_SampleDecode* self = (struct TaskWorker_Inline_SampleDecode*)task_base;
    uint32_t key;

    PT_BEGIN(&self->pt);

    TASKWORKER_INLINE_AWAIT_ASK(&self->pt, &self->head);
    assert(self->head.op == TASKWORKER_SAMPLE_DECODE);

    if( self->source == TASKWORKER_SAMPLE_VORBIS )
    {
        key = TaskWorker_SampleDecode_SetupKey(self->setup_disk_table, self->setup_id);
        if( !TaskWorker_Inline_Kept(self->head.service, key) )
        {
            struct RSCache_VorbisSetup* setup;

            /* No store here: the client reads it. */
            if( !self->setup )
            {
                TaskWorker_Inline_Answer(&self->head, TASKWORKER_SAMPLE_MISSING);
                PT_EXIT(&self->pt);
            }
            setup = RSCache_VorbisSetupNewDecode(self->setup->data, self->setup->data_size);
            if( !setup )
            {
                TaskWorker_Inline_Answer(&self->head, TASKWORKER_SAMPLE_SETUP_INVALID);
                PT_EXIT(&self->pt);
            }
            TaskWorker_Inline_Keep(self->head.service, key, setup, TaskWorker_SampleDecode_SetupFree);
        }
    }
    if( !self->archive )
    {
        TaskWorker_Inline_Answer(&self->head, TASKWORKER_SAMPLE_MISSING);
        PT_EXIT(&self->pt);
    }

    memset(&self->pcm_head, 0, sizeof(self->pcm_head));
    if( self->source == TASKWORKER_SAMPLE_VORBIS )
    {
        struct RSCache_AudioSample* decoded;

        self->vorbis = RSCache_VorbisSampleDecodeNew(
            TaskWorker_Inline_Kept(self->head.service,
                TaskWorker_SampleDecode_SetupKey(self->setup_disk_table, self->setup_id)),
            self->archive->data,
            self->archive->data_size);
        if( !self->vorbis )
        {
            TaskWorker_Inline_Answer(&self->head, TASKWORKER_SAMPLE_NOT_DECODED);
            PT_EXIT(&self->pt);
        }
        while( !RSCache_VorbisSampleDecodeStep(self->vorbis, TASKWORKER_SAMPLE_DECODE_FRAMES) )
            TASK_YIELD_IF_SPENT(&self->head.task, &self->pt, io);
        decoded = RSCache_VorbisSampleDecodeTake(self->vorbis);
        if( !decoded )
        {
            TaskWorker_Inline_Answer(&self->head, TASKWORKER_SAMPLE_NOT_DECODED);
            PT_EXIT(&self->pt);
        }
        self->pcm_head.sample_rate = decoded->sample_rate;
        self->pcm_head.sample_count = decoded->samples && decoded->sample_count > 0 ? decoded->sample_count : 0;
        self->pcm_head.loop_start = decoded->loop_start;
        self->pcm_head.loop_end = decoded->loop_end;
        self->pcm_head.loop = decoded->loop ? 1 : 0;
        if( self->pcm_head.sample_count > 0 )
        {
            /* The decoder's buffer becomes the Assets group's: the bank adopts
             * it, as the song's decode job handed it over. */
            self->samples = ToriMem_TakeFromRSCache(
                ToriMem_Assets(), decoded->samples, (size_t)self->pcm_head.sample_count * sizeof(int16_t));
            decoded->samples = NULL;
        }
        RSCache_AudioSampleFree(decoded);
    }
    else
    {
        struct RSCache_SoundPcm pcm;

        /* The archive whole, untrimmed, as the music loader always rendered
         * a percussion sample. */
        self->effect = RSCache_SoundEffectNewDecode(&self->profile, self->archive->data, self->archive->data_size);
        if( self->effect )
            self->render = RSCache_SoundRenderNew(&self->profile, self->effect);
        if( !self->render )
        {
            TaskWorker_Inline_Answer(&self->head, TASKWORKER_SAMPLE_NOT_DECODED);
            PT_EXIT(&self->pt);
        }
        while( !RSCache_SoundRenderStep(self->render, TORIRS_SOUND_RENDER_STEP_SAMPLES) )
            TASK_YIELD_IF_SPENT(&self->head.task, &self->pt, io);
        RSCache_SoundRenderTake(self->render, &pcm);
        self->pcm_head.sample_rate = pcm.sample_rate;
        self->pcm_head.sample_count = pcm.sample_count > 0 ? pcm.sample_count : 0;
        self->pcm_head.loop_start = 0;
        self->pcm_head.loop_end = self->pcm_head.sample_count;
        self->samples = TaskWorker_SampleDecode_Widen(&pcm);
        RSCache_SoundPcmRelease(&pcm);
    }
    self->pcm_head.part_count = 1;
    TaskWorker_Inline_Answer(&self->head, TASKWORKER_SAMPLE_DECODED);

    PT_END(&self->pt);
}

static void
TaskWorker_Inline_SampleDecode_Free(struct ToriRS_Task* task_base)
{
    struct TaskWorker_Inline_SampleDecode* self = (struct TaskWorker_Inline_SampleDecode*)task_base;

    RSCache_Dat2DiskArchiveFree(self->archive);
    RSCache_Dat2DiskArchiveFree(self->setup);
    RSCache_VorbisSampleDecodeFree(self->vorbis);
    RSCache_SoundRenderFree(self->render);
    if( self->effect )
        RSCache_SoundEffectFree(self->effect);
    ToriMem_Free(ToriMem_Assets(), self->samples);
    ToriMem_Free(ToriMem_Assets(), self);
}

static struct ToriRS_TaskVTable TaskWorker_Inline_SampleDecode_VTable = {
    .run = TaskWorker_Inline_SampleDecode_Run,
    .free = TaskWorker_Inline_SampleDecode_Free,
};

static struct TaskWorker_InlineTask*
TaskWorker_Inline_SampleDecode_Create(void const* start_struct)
{
    struct TaskWorker_Inline_SampleDecodeStart const* start = start_struct;
    struct TaskWorker_Inline_SampleDecode* self;

    assert(start);
    assert(!RSCache_IsDat1(&start->profile));
    self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    assert(self);
    self->head.task.vtable = &TaskWorker_Inline_SampleDecode_VTable;
    strcpy(self->head.task.name, "TaskWorker_Inline_SampleDecode");
    self->profile = start->profile;
    self->source = start->source;
    self->sample_id = start->sample_id;
    self->setup_id = start->setup_id;
    self->setup_disk_table = RSCache_Dat2DiskTableForGame(self->profile.game, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES);
    /* The client's bytes are borrowed: the sample is kept (the decoder reads
     * it in steps), the setup only until it is parsed. */
    if( start->sample_size > 0 )
        self->archive = TaskWorker_SampleDecode_ArchiveOfBytes(start->sample, start->sample_size);
    if( start->setup_size > 0 )
        self->setup = TaskWorker_SampleDecode_ArchiveOfBytes(start->setup, start->setup_size);
    PT_INIT(&self->pt);
    return &self->head;
}

/* Two kinds, one direct decode (they differ only in a thread's admission). */
struct TaskWorker_InlineType const TaskWorker_Inline_MusicSampleDecode_Type = {
    .name = "TaskWorker_Inline_MusicSampleDecode",
    .create = TaskWorker_Inline_SampleDecode_Create,
};

struct TaskWorker_InlineType const TaskWorker_Inline_SoundSampleDecode_Type = {
    .name = "TaskWorker_Inline_SoundSampleDecode",
    .create = TaskWorker_Inline_SampleDecode_Create,
};

void
TaskWorker_Inline_SampleDecode_Take(
    struct TaskWorker_Client* client,
    struct TaskWorker_SampleDecodeResult* out)
{
    struct TaskWorker_Inline_SampleDecode* self =
        (struct TaskWorker_Inline_SampleDecode*)TaskWorker_Inline_Task(client);

    assert(out);
    memset(out, 0, sizeof(*out));
    out->head = self->pcm_head;
    out->samples = self->samples;
    out->parts_taken = 1;
    self->samples = NULL;
}

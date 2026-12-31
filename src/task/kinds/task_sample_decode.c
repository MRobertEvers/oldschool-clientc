#include "task/kinds/task_sample_decode.h"

#include "task/kinds/task_archive_bytes.h"
#include "task/kinds/task_sound_render.h"

#include <assert.h>
#include <string.h>

struct TaskParcel*
TaskSampleDecode_In(
    struct RSCache const* profile,
    int setup_id,
    struct TaskSampleId const* samples,
    int count)
{
    struct TaskLayout layout = { 0 };
    struct TaskSampleDecodeIn head = { 0 };
    struct TaskParcel* in;
    TaskOffset at;

    assert(profile);
    assert(!RSCache_IsDat1(profile));
    assert(samples);
    assert(count > 0);
    assert(count <= TASK_SAMPLES_MAX);
    at = TaskLayout_Add(&layout, sizeof(head));
    head.profile = TaskCacheProfile_Of(profile);
    head.setup_id = setup_id;
    head.count = count;
    memcpy(head.samples, samples, (size_t)count * sizeof(*samples));
    in = TaskParcel_New(&layout);
    TaskParcel_Write(in, at, &head, sizeof(head));
    return in;
}

/* The part for the sample in hand; room for its samples is the caller's to
 * fill. */
static struct TaskParcel*
part_new(
    struct TaskSealed const* self,
    struct TaskSampleDecodeOut head)
{
    struct TaskSampleDecodeState const* const state = self->state;
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct TaskParcel* part;

    head.sample = TASK_PARCEL_READ_ROOT(self->in, struct TaskSampleDecodeIn)->samples[state->at];
    if( head.sample_count > 0 )
        head.samples = TaskLayout_Add(&layout, (size_t)head.sample_count * sizeof(int16_t));
    part = TaskParcel_New(&layout);
    TaskParcel_Write(part, at, &head, sizeof(head));
    return part;
}

static int16_t*
part_samples(struct TaskParcel* part)
{
    return TASK_PARCEL_AT(part, TASK_PARCEL_ROOT(part, struct TaskSampleDecodeOut)->samples, int16_t);
}

/* Give `part`, and on to the next sample. */
static enum ToriRS_TaskStep
give(
    struct TaskSealed* self,
    struct TaskParcel* part)
{
    struct TaskSampleDecodeState* const state = self->state;

    self->emit = part;
    return ++state->at == TASK_PARCEL_READ_ROOT(self->in, struct TaskSampleDecodeIn)->count ? TORIRS_STEP_DONE
                                                                                           : TORIRS_STEP_MORE;
}

static enum ToriRS_TaskStep
give_none(
    struct TaskSealed* self,
    enum TaskSampleDecodeResult why)
{
    return give(self, part_new(self, (struct TaskSampleDecodeOut){ .result = why }));
}

static enum ToriRS_TaskStep
finish_vorbis(
    struct TaskSealed* self,
    struct TaskSampleDecodeState* state)
{
    struct RSCache_AudioSample* const decoded = RSCache_VorbisSampleDecodeTake(state->vorbis);
    struct TaskParcel* const part = state->part;

    RSCache_VorbisSampleDecodeFree(state->vorbis);
    state->vorbis = NULL;
    state->part = NULL;
    if( !decoded )
    {
        TaskParcel_Free(part);
        return give_none(self, TASK_SAMPLE_NOT_DECODED);
    }
    RSCache_AudioSampleFree(decoded);
    return give(self, part);
}

static enum ToriRS_TaskStep
finish_effect(
    struct TaskSealed* self,
    struct TaskSampleDecodeState* state)
{
    struct RSCache_SoundPcm pcm;
    struct TaskSampleDecodeOut out = { .result = TASK_SAMPLE_DECODED };
    struct TaskParcel* part;

    RSCache_SoundRenderTake(state->render, &pcm);
    RSCache_SoundRenderFree(state->render);
    state->render = NULL;
    RSCache_SoundEffectFree(state->effect);
    state->effect = NULL;
    out.sample_rate = pcm.sample_rate;
    out.sample_count = pcm.sample_count > 0 ? pcm.sample_count : 0;
    out.loop_end = out.sample_count;
    part = part_new(self, out);
    for( int i = 0; i < out.sample_count; i++ )
        part_samples(part)[i] = (int16_t)(((int)pcm.samples[i] - 128) << 8);
    RSCache_SoundPcmRelease(&pcm);
    return give(self, part);
}

static void
free_setup(void* setup)
{
    RSCache_VorbisSetupFree(setup);
}

/* The setup parsed, by a task before this one or here; NULL: there is none, or
 * it does not parse. */
static struct RSCache_VorbisSetup const*
setup_of(
    struct TaskSealed const* self,
    struct TaskSampleDecodeState* state)
{
    struct TaskAnswer const* const answer = &self->answers[state->setup_at];

    if( answer->status != TASK_OK )
        return NULL;
    if( !answer->kept->value && !state->setup_tried )
    {
        state->setup_tried = 1;
        answer->kept->value = RSCache_VorbisSetupNewDecode(TaskArchiveBytes_Data(answer->parcel),
            TASK_PARCEL_READ_ROOT(answer->parcel, struct TaskArchiveBytes)->size);
        if( answer->kept->value )
        {
            answer->kept->bytes = TASK_SAMPLE_SETUP_BYTES;
            answer->kept->free = free_setup;
        }
    }
    return answer->kept->value;
}

static enum ToriRS_TaskStep
open_vorbis(
    struct TaskSealed* self,
    struct TaskSampleDecodeState* state,
    struct TaskAnswer const* answer,
    int size)
{
    struct RSCache_VorbisSetup const* const setup = setup_of(self, state);
    struct RSCache_AudioSample const* head;

    if( !setup )
        return give_none(self, TASK_SAMPLE_NO_SETUP);
    state->vorbis = RSCache_VorbisSampleDecodeNew(setup, TaskArchiveBytes_Data(answer->parcel), size);
    if( !state->vorbis )
        return give_none(self, TASK_SAMPLE_NOT_DECODED);
    head = RSCache_VorbisSampleDecodeHead(state->vorbis);
    state->part = part_new(self,
        (struct TaskSampleDecodeOut){ .result = TASK_SAMPLE_DECODED,
            .sample_rate = head->sample_rate,
            .loop_start = head->loop_start,
            .loop_end = head->loop_end,
            .loop = head->loop ? 1 : 0,
            .sample_count = head->sample_count });
    if( head->sample_count > 0 )
        RSCache_VorbisSampleDecodeInto(state->vorbis, part_samples(state->part));
    return TORIRS_STEP_MORE;
}

/* Set up the next sample's decode, or give the part that says why not. */
static enum ToriRS_TaskStep
open_sample(
    struct TaskSealed* self,
    struct TaskSampleDecodeIn const* in,
    struct TaskSampleDecodeState* state)
{
    struct TaskAnswer const* const answer = &self->answers[state->at];
    int size;

    if( answer->status != TASK_OK )
        return give_none(self, TASK_SAMPLE_ABSENT);
    size = TASK_PARCEL_READ_ROOT(answer->parcel, struct TaskArchiveBytes)->size;
    if( !in->samples[state->at].effect )
        return open_vorbis(self, state, answer, size);
    /* The archive whole, and untrimmed: a song's percussion keeps its
     * lead-in. */
    state->effect = RSCache_SoundEffectNewDecode(&state->profile, TaskArchiveBytes_Data(answer->parcel), size);
    if( state->effect )
        state->render = RSCache_SoundRenderNew(&state->profile, state->effect);
    if( state->render )
        return TORIRS_STEP_MORE;
    RSCache_SoundEffectFree(state->effect);
    state->effect = NULL;
    return give_none(self, TASK_SAMPLE_NOT_DECODED);
}

/* The setup, when a sample needs it, and every sample. */
enum ToriRS_TaskStep
TaskSampleDecode_Begin(struct TaskSealed* self)
{
    struct TaskSampleDecodeIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskSampleDecodeIn);
    struct TaskSampleDecodeState* const state = self->state;
    int vorbis = 0;

    for( int i = 0; i < in->count; i++ )
    {
        int const table =
            in->samples[i].effect ? RSCACHE_DAT2_TABLE_SOUND_EFFECTS : RSCACHE_DAT2_TABLE_MUSIC_SAMPLES;

        vorbis |= !in->samples[i].effect;
        TaskSealed_Ask(self, TaskArchiveBytes_Key(table, in->samples[i].id));
    }
    state->setup_at = -1;
    if( vorbis )
    {
        state->setup_at = in->count;
        TaskSealed_Ask(self, TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_MUSIC_SAMPLES, in->setup_id));
    }
    state->profile = TaskCacheProfile_Bind(&in->profile);
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
TaskSampleDecode_Step(struct TaskSealed* self)
{
    struct TaskSampleDecodeIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskSampleDecodeIn);
    struct TaskSampleDecodeState* const state = self->state;

    if( state->vorbis )
        return RSCache_VorbisSampleDecodeStep(state->vorbis, TASK_SAMPLE_DECODE_STEP_FRAMES)
                   ? finish_vorbis(self, state)
                   : TORIRS_STEP_MORE;
    if( state->render )
        return RSCache_SoundRenderStep(state->render, TASK_SOUND_RENDER_STEP_SAMPLES)
                   ? finish_effect(self, state)
                   : TORIRS_STEP_MORE;
    return open_sample(self, in, state);
}

void
TaskSampleDecode_Free(void* state)
{
    struct TaskSampleDecodeState* const self = state;

    RSCache_VorbisSampleDecodeFree(self->vorbis);
    TaskParcel_Free(self->part);
    RSCache_SoundRenderFree(self->render);
    RSCache_SoundEffectFree(self->effect);
}

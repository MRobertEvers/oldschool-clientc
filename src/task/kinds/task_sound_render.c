#include "task/kinds/task_sound_render.h"

#include <assert.h>

/* ---- the input ----------------------------------------------------------- */

struct TaskParcel*
TaskSoundRender_In(
    struct RSCache const* profile,
    char const* record,
    int record_size)
{
    struct TaskLayout layout = { 0 };
    struct TaskSoundRenderIn head = { 0 };
    struct TaskParcel* in;
    TaskOffset at;

    assert(profile);
    assert(record);
    assert(record_size > 0);
    at = TaskLayout_Add(&layout, sizeof(head));
    head.profile = TaskCacheProfile_Of(profile);
    head.record_size = record_size;
    head.record = TaskLayout_Add(&layout, (size_t)record_size);
    in = TaskParcel_New(&layout);
    TaskParcel_Write(in, at, &head, sizeof(head));
    TaskParcel_Write(in, head.record, record, (size_t)record_size);
    return in;
}

struct TaskParcel*
TaskSoundRender_InTrimmed(
    struct RSCache const* profile,
    struct RSCache_SoundEffect const* effect,
    int queue_delay)
{
    struct TaskLayout layout = { 0 };
    struct TaskSoundRenderIn head = { 0 };
    struct TaskParcel* in;
    TaskOffset at;
    uint32_t bound;
    uint32_t size;

    assert(profile);
    assert(effect);
    at = TaskLayout_Add(&layout, sizeof(head));
    bound = RSCache_SoundEffectEncodeBound(effect);
    head.record = TaskLayout_Add(&layout, bound);
    in = TaskParcel_New(&layout);
    size = RSCache_SoundEffectEncode(profile, effect, TASK_PARCEL_AT(in, head.record, uint8_t), bound);
    assert(size > 0u);
    assert(size <= bound);
    head.profile = TaskCacheProfile_Of(profile);
    head.trimmed = 1;
    head.queue_delay = queue_delay;
    head.record_size = (int32_t)size;
    TaskParcel_Write(in, at, &head, sizeof(head));
    return in;
}

/* ---- the task ------------------------------------------------------------ */

static void
emit(
    struct TaskSealed* self,
    struct TaskSoundRenderOut head,
    void const* samples)
{
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));

    if( head.sample_count > 0 )
        head.samples = TaskLayout_Add(&layout, (size_t)head.sample_count);
    self->emit = TaskParcel_New(&layout);
    TaskParcel_Write(self->emit, at, &head, sizeof(head));
    if( head.sample_count > 0 )
        TaskParcel_Write(self->emit, head.samples, samples, (size_t)head.sample_count);
}

enum ToriRS_TaskStep
TaskSoundRender_Begin(struct TaskSealed* self)
{
    struct TaskSoundRenderState* const state = self->state;
    struct TaskSoundRenderIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskSoundRenderIn);
    /* The decoder takes a char* and only reads. */
    char* const record = (char*)TASK_PARCEL_READ_AT(self->in, in->record, char);
    struct TaskSoundRenderOut out = { 0 };

    state->profile = TaskCacheProfile_Bind(&in->profile);
    state->queue_delay = in->queue_delay;
    if( !in->trimmed && RSCache_SoundIsSampleBlob(record, in->record_size) )
        out.result = TASK_SOUND_IS_SAMPLE;
    else
    {
        state->effect = RSCache_SoundEffectNewDecode(&state->profile, record, in->record_size);
        if( !state->effect )
            out.result = TASK_SOUND_NOT_DECODED;
        else
        {
            /* Before the render: the trim moves the tone starts, which size
             * it. */
            if( !in->trimmed )
                state->queue_delay = RSCache_SoundEffectTrim(state->effect);
            state->render = RSCache_SoundRenderNew(&state->profile, state->effect);
            if( state->render )
                return TORIRS_STEP_MORE;
            out.result = TASK_SOUND_NO_TONE;
            out.consumed = state->effect->_consumed;
        }
    }
    emit(self, out, NULL);
    return TORIRS_STEP_DONE;
}

enum ToriRS_TaskStep
TaskSoundRender_Step(struct TaskSealed* self)
{
    struct TaskSoundRenderState* const state = self->state;
    struct RSCache_SoundPcm pcm;

    if( !RSCache_SoundRenderStep(state->render, TASK_SOUND_RENDER_STEP_SAMPLES) )
        return TORIRS_STEP_MORE;
    RSCache_SoundRenderTake(state->render, &pcm);
    emit(self,
        (struct TaskSoundRenderOut){ .result = TASK_SOUND_RENDERED,
            .queue_delay = state->queue_delay,
            .consumed = state->effect->_consumed,
            .sample_rate = pcm.sample_rate,
            .loop_start = pcm.loop_start,
            .loop_end = pcm.loop_end,
            .sample_count = pcm.sample_count > 0 ? pcm.sample_count : 0 },
        pcm.samples);
    RSCache_SoundPcmRelease(&pcm);
    return TORIRS_STEP_DONE;
}

void
TaskSoundRender_Free(void* state)
{
    struct TaskSoundRenderState* const self = state;

    RSCache_SoundRenderFree(self->render);
    RSCache_SoundEffectFree(self->effect);
}

void
TaskSoundRender_Prepare(void)
{
    RSCache_SoundRenderPrepare();
}

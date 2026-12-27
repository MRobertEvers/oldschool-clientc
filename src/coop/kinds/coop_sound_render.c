#include "coop/kinds/coop_sound_render.h"

#include <assert.h>

/* ---- the input ----------------------------------------------------------- */

struct CoopParcel*
CoopSoundRender_In(
    struct RSCache const* profile,
    char const* record,
    int record_size)
{
    struct CoopLayout layout = { 0 };
    struct CoopSoundRenderIn head = { 0 };
    struct CoopParcel* in;
    CoopOffset at;

    assert(profile);
    assert(record);
    assert(record_size > 0);
    at = CoopLayout_Add(&layout, sizeof(head));
    head.profile = TaskWorker_WireProfile_Of(profile);
    head.record_size = record_size;
    head.record = CoopLayout_Add(&layout, (size_t)record_size);
    in = CoopParcel_New(&layout);
    CoopParcel_Write(in, at, &head, sizeof(head));
    CoopParcel_Write(in, head.record, record, (size_t)record_size);
    return in;
}

struct CoopParcel*
CoopSoundRender_InTrimmed(
    struct RSCache const* profile,
    struct RSCache_SoundEffect const* effect,
    int queue_delay)
{
    struct CoopLayout layout = { 0 };
    struct CoopSoundRenderIn head = { 0 };
    struct CoopParcel* in;
    CoopOffset at;
    uint32_t bound;
    uint32_t size;

    assert(profile);
    assert(effect);
    at = CoopLayout_Add(&layout, sizeof(head));
    bound = RSCache_SoundEffectEncodeBound(effect);
    head.record = CoopLayout_Add(&layout, bound);
    in = CoopParcel_New(&layout);
    size = RSCache_SoundEffectEncode(profile, effect, COOP_PARCEL_AT(in, head.record, uint8_t), bound);
    assert(size > 0u);
    assert(size <= bound);
    head.profile = TaskWorker_WireProfile_Of(profile);
    head.trimmed = 1;
    head.queue_delay = queue_delay;
    head.record_size = (int32_t)size;
    CoopParcel_Write(in, at, &head, sizeof(head));
    return in;
}

/* ---- the task ------------------------------------------------------------ */

static void
emit(
    struct CoopSealed* self,
    struct CoopSoundRenderOut head,
    void const* samples)
{
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));

    if( head.sample_count > 0 )
        head.samples = CoopLayout_Add(&layout, (size_t)head.sample_count);
    self->emit = CoopParcel_New(&layout);
    CoopParcel_Write(self->emit, at, &head, sizeof(head));
    if( head.sample_count > 0 )
        CoopParcel_Write(self->emit, head.samples, samples, (size_t)head.sample_count);
}

static enum CoopStep
begin(
    struct CoopSealed* self,
    struct CoopSoundRenderState* state)
{
    struct CoopSoundRenderIn const* const in = COOP_PARCEL_READ_ROOT(self->in, struct CoopSoundRenderIn);
    /* The decoder takes a char* and only reads. */
    char* const record = (char*)COOP_PARCEL_READ_AT(self->in, in->record, char);
    struct CoopSoundRenderOut out = { 0 };

    state->profile = TaskWorker_WireProfile_Bind(&in->profile);
    state->queue_delay = in->queue_delay;
    if( !in->trimmed && RSCache_SoundIsSampleBlob(record, in->record_size) )
        out.result = COOP_SOUND_IS_SAMPLE;
    else
    {
        state->effect = RSCache_SoundEffectNewDecode(&state->profile, record, in->record_size);
        if( !state->effect )
            out.result = COOP_SOUND_NOT_DECODED;
        else
        {
            /* Before the render: the trim moves the tone starts, which size
             * it. */
            if( !in->trimmed )
                state->queue_delay = RSCache_SoundEffectTrim(state->effect);
            state->render = RSCache_SoundRenderNew(&state->profile, state->effect);
            if( state->render )
                return COOP_STEP_MORE;
            out.result = COOP_SOUND_NO_TONE;
            out.consumed = state->effect->_consumed;
        }
    }
    emit(self, out, NULL);
    return COOP_STEP_DONE;
}

enum CoopStep
CoopSoundRender_Step(struct CoopSealed* self)
{
    struct CoopSoundRenderState* const state = self->state;
    struct RSCache_SoundPcm pcm;

    if( !state->render )
        return begin(self, state);
    if( !RSCache_SoundRenderStep(state->render, COOP_SOUND_RENDER_STEP_SAMPLES) )
        return COOP_STEP_MORE;
    RSCache_SoundRenderTake(state->render, &pcm);
    emit(self,
        (struct CoopSoundRenderOut){ .result = COOP_SOUND_RENDERED,
            .queue_delay = state->queue_delay,
            .consumed = state->effect->_consumed,
            .sample_rate = pcm.sample_rate,
            .loop_start = pcm.loop_start,
            .loop_end = pcm.loop_end,
            .sample_count = pcm.sample_count > 0 ? pcm.sample_count : 0 },
        pcm.samples);
    RSCache_SoundPcmRelease(&pcm);
    return COOP_STEP_DONE;
}

void
CoopSoundRender_Drop(void* state)
{
    struct CoopSoundRenderState* const self = state;

    RSCache_SoundRenderFree(self->render);
    RSCache_SoundEffectFree(self->effect);
}

void
CoopSoundRender_Prepare(void)
{
    RSCache_SoundRenderPrepare();
}

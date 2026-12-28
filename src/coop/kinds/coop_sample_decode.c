#include "coop/kinds/coop_sample_decode.h"

#include "coop/kinds/coop_archive_bytes.h"
#include "coop/kinds/coop_sound_render.h"

#include <assert.h>
#include <string.h>

struct CoopParcel*
CoopSampleDecode_In(
    struct RSCache const* profile,
    int setup_id,
    struct CoopSampleId const* samples,
    int count)
{
    struct CoopLayout layout = { 0 };
    struct CoopSampleDecodeIn head = { 0 };
    struct CoopParcel* in;
    CoopOffset at;

    assert(profile);
    assert(!RSCache_IsDat1(profile));
    assert(samples);
    assert(count > 0);
    assert(count <= COOP_SAMPLES_MAX);
    at = CoopLayout_Add(&layout, sizeof(head));
    head.profile = CoopProfile_Of(profile);
    head.setup_id = setup_id;
    head.count = count;
    memcpy(head.samples, samples, (size_t)count * sizeof(*samples));
    in = CoopParcel_New(&layout);
    CoopParcel_Write(in, at, &head, sizeof(head));
    return in;
}

/* The part for the sample in hand; room for its samples is the caller's to
 * fill. */
static struct CoopParcel*
part_new(
    struct CoopSealed const* self,
    struct CoopSampleDecodeOut head)
{
    struct CoopSampleDecodeState const* const state = self->state;
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));
    struct CoopParcel* part;

    head.sample = COOP_PARCEL_READ_ROOT(self->in, struct CoopSampleDecodeIn)->samples[state->at];
    if( head.sample_count > 0 )
        head.samples = CoopLayout_Add(&layout, (size_t)head.sample_count * sizeof(int16_t));
    part = CoopParcel_New(&layout);
    CoopParcel_Write(part, at, &head, sizeof(head));
    return part;
}

static int16_t*
part_samples(struct CoopParcel* part)
{
    return COOP_PARCEL_AT(part, COOP_PARCEL_ROOT(part, struct CoopSampleDecodeOut)->samples, int16_t);
}

/* Give `part`, and on to the next sample. */
static enum ToriRS_TaskStep
give(
    struct CoopSealed* self,
    struct CoopParcel* part)
{
    struct CoopSampleDecodeState* const state = self->state;

    self->emit = part;
    return ++state->at == COOP_PARCEL_READ_ROOT(self->in, struct CoopSampleDecodeIn)->count ? TORIRS_STEP_DONE
                                                                                           : TORIRS_STEP_MORE;
}

static enum ToriRS_TaskStep
give_none(
    struct CoopSealed* self,
    enum CoopSampleDecodeResult why)
{
    return give(self, part_new(self, (struct CoopSampleDecodeOut){ .result = why }));
}

static enum ToriRS_TaskStep
finish_vorbis(
    struct CoopSealed* self,
    struct CoopSampleDecodeState* state)
{
    struct RSCache_AudioSample* const decoded = RSCache_VorbisSampleDecodeTake(state->vorbis);
    struct CoopParcel* const part = state->part;

    RSCache_VorbisSampleDecodeFree(state->vorbis);
    state->vorbis = NULL;
    state->part = NULL;
    if( !decoded )
    {
        CoopParcel_Free(part);
        return give_none(self, COOP_SAMPLE_NOT_DECODED);
    }
    RSCache_AudioSampleFree(decoded);
    return give(self, part);
}

static enum ToriRS_TaskStep
finish_effect(
    struct CoopSealed* self,
    struct CoopSampleDecodeState* state)
{
    struct RSCache_SoundPcm pcm;
    struct CoopSampleDecodeOut out = { .result = COOP_SAMPLE_DECODED };
    struct CoopParcel* part;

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
    struct CoopSealed const* self,
    struct CoopSampleDecodeState* state)
{
    struct CoopAnswer const* const answer = &self->answers[state->setup_at];

    if( answer->status != COOP_OK )
        return NULL;
    if( !answer->kept->value && !state->setup_tried )
    {
        state->setup_tried = 1;
        answer->kept->value = RSCache_VorbisSetupNewDecode(CoopArchiveBytes_Data(answer->parcel),
            COOP_PARCEL_READ_ROOT(answer->parcel, struct CoopArchiveBytes)->size);
        if( answer->kept->value )
        {
            answer->kept->bytes = COOP_SAMPLE_SETUP_BYTES;
            answer->kept->free = free_setup;
        }
    }
    return answer->kept->value;
}

static enum ToriRS_TaskStep
open_vorbis(
    struct CoopSealed* self,
    struct CoopSampleDecodeState* state,
    struct CoopAnswer const* answer,
    int size)
{
    struct RSCache_VorbisSetup const* const setup = setup_of(self, state);
    struct RSCache_AudioSample const* head;

    if( !setup )
        return give_none(self, COOP_SAMPLE_NO_SETUP);
    state->vorbis = RSCache_VorbisSampleDecodeNew(setup, CoopArchiveBytes_Data(answer->parcel), size);
    if( !state->vorbis )
        return give_none(self, COOP_SAMPLE_NOT_DECODED);
    head = RSCache_VorbisSampleDecodeHead(state->vorbis);
    state->part = part_new(self,
        (struct CoopSampleDecodeOut){ .result = COOP_SAMPLE_DECODED,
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
    struct CoopSealed* self,
    struct CoopSampleDecodeIn const* in,
    struct CoopSampleDecodeState* state)
{
    struct CoopAnswer const* const answer = &self->answers[state->at];
    int size;

    if( answer->status != COOP_OK )
        return give_none(self, COOP_SAMPLE_ABSENT);
    size = COOP_PARCEL_READ_ROOT(answer->parcel, struct CoopArchiveBytes)->size;
    if( !in->samples[state->at].effect )
        return open_vorbis(self, state, answer, size);
    /* The archive whole, and untrimmed: a song's percussion keeps its
     * lead-in. */
    state->effect = RSCache_SoundEffectNewDecode(&state->profile, CoopArchiveBytes_Data(answer->parcel), size);
    if( state->effect )
        state->render = RSCache_SoundRenderNew(&state->profile, state->effect);
    if( state->render )
        return TORIRS_STEP_MORE;
    RSCache_SoundEffectFree(state->effect);
    state->effect = NULL;
    return give_none(self, COOP_SAMPLE_NOT_DECODED);
}

/* The setup, when a sample needs it, and every sample. */
enum ToriRS_TaskStep
CoopSampleDecode_Begin(struct CoopSealed* self)
{
    struct CoopSampleDecodeIn const* const in = COOP_PARCEL_READ_ROOT(self->in, struct CoopSampleDecodeIn);
    struct CoopSampleDecodeState* const state = self->state;
    int vorbis = 0;

    for( int i = 0; i < in->count; i++ )
    {
        int const table =
            in->samples[i].effect ? RSCACHE_DAT2_TABLE_SOUND_EFFECTS : RSCACHE_DAT2_TABLE_MUSIC_SAMPLES;

        vorbis |= !in->samples[i].effect;
        CoopSealed_Ask(self, CoopArchiveBytes_Key(table, in->samples[i].id));
    }
    state->setup_at = -1;
    if( vorbis )
    {
        state->setup_at = in->count;
        CoopSealed_Ask(self, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_MUSIC_SAMPLES, in->setup_id));
    }
    state->profile = CoopProfile_Bind(&in->profile);
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
CoopSampleDecode_Step(struct CoopSealed* self)
{
    struct CoopSampleDecodeIn const* const in = COOP_PARCEL_READ_ROOT(self->in, struct CoopSampleDecodeIn);
    struct CoopSampleDecodeState* const state = self->state;

    if( state->vorbis )
        return RSCache_VorbisSampleDecodeStep(state->vorbis, COOP_SAMPLE_DECODE_STEP_FRAMES)
                   ? finish_vorbis(self, state)
                   : TORIRS_STEP_MORE;
    if( state->render )
        return RSCache_SoundRenderStep(state->render, COOP_SOUND_RENDER_STEP_SAMPLES)
                   ? finish_effect(self, state)
                   : TORIRS_STEP_MORE;
    return open_sample(self, in, state);
}

void
CoopSampleDecode_Free(void* state)
{
    struct CoopSampleDecodeState* const self = state;

    RSCache_VorbisSampleDecodeFree(self->vorbis);
    CoopParcel_Free(self->part);
    RSCache_SoundRenderFree(self->render);
    RSCache_SoundEffectFree(self->effect);
}

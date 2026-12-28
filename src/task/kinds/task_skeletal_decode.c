#include "task/kinds/task_skeletal_decode.h"

#include "task/task_flat.h"
#include "task/kinds/task_archive_bytes.h"
#include "datatypes/dat2_animaya.h"
#include "datatypes/dat2_framemap.h"
#include "datatypes/dat2_skeletalbase.h"
#include "engine/toridraw_animation_from_rscache.h"
#include "mem/torimem_rscache.h"
#include "mem/torimem_toridraw.h"
#include "toridraw_animation.h"

#include <assert.h>
#include <limits.h>
#include <string.h>

enum
{
    STAGE_UNPACK,
    STAGE_READ,
    STAGE_DECODE,
    STAGE_RIG,
    STAGE_BAKE,
    STAGE_HEAD,
    STAGE_PALETTE,
    STAGE_LOCALS,
};

struct TrackHead
{
    int32_t frame_count;
    int32_t bone_count;
    int32_t pool_count;
    CoopOffset block;
    uint32_t unused[4];
};
_Static_assert((sizeof(struct CoopParcel) + sizeof(struct TrackHead)) % 16 == 0, "a track's matrices are 16-aligned");

struct CoopParcel*
CoopSkeletalDecode_In(
    struct RSCache const* profile,
    struct CoopSkeletalDecodeIn wanted)
{
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(wanted));
    struct CoopParcel* const in = CoopParcel_New(&layout);

    assert(profile);
    assert(wanted.group >= 0);
    assert(wanted.file_index >= 0);
    assert(wanted.file_index < wanted.file_count);
    assert(wanted.ticks > 0);
    wanted.profile = CoopProfile_Of(profile);
    CoopParcel_Write(in, at, &wanted, sizeof(wanted));
    return in;
}

/* ---- the parts ---------------------------------------------------------------- */

static void
put_head(
    struct CoopFlat* flat,
    void* to_root,
    void const* made_root)
{
    struct ToriDraw_SkeletalAnim* const to = to_root;
    struct ToriDraw_SkeletalAnim const* const made = made_root;
    size_t const groups = (size_t)made->alpha_group_count;
    size_t const bones = (size_t)made->bone_count;
    int** labels;

    CoopFlat_Put(flat, &to->parents, made->parents, bones * sizeof(*made->parents));
    CoopFlat_Put(flat, &to->inverse_binds, made->inverse_binds, bones * 16u * sizeof(*made->inverse_binds));
    CoopFlat_Put(
        flat, &to->alpha_label_counts, made->alpha_label_counts, groups * sizeof(*made->alpha_label_counts));
    CoopFlat_Put(flat, &to->alpha_values, made->alpha_values,
        (size_t)made->frame_count * groups * sizeof(*made->alpha_values));
    labels = CoopFlat_Put(flat, &to->alpha_labels, made->alpha_labels, groups * sizeof(*made->alpha_labels));
    for( size_t i = 0; i < groups; i++ )
        CoopFlat_Put(
            flat, &labels[i], made->alpha_labels[i], (size_t)made->alpha_label_counts[i] * sizeof(**made->alpha_labels));
}

/* A track is laid out where it crosses, and stays there: it is up to 3 MB. */
static struct CoopParcel*
new_track_part(struct ToriDraw_SkeletalTrackBuilder* builder)
{
    size_t const bytes = ToriDraw_SkeletalTrackBuilderBytes(builder);
    struct TrackHead head = { .frame_count = builder->frame_count,
        .bone_count = builder->bone_count,
        .pool_count = builder->pool_count };
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));
    struct CoopParcel* part;

    head.block = CoopLayout_Add(&layout, bytes);
    part = CoopParcel_New(&layout);
    CoopParcel_Write(part, at, &head, sizeof(head));
    return part;
}

/* About what one matrix takes to place, in the unit of CoopSealed::work. */
#define LAY_WORK 16u

/* Some more of the track `id`. 1: it is all in `self->emit`. */
static int
lay_track(
    struct CoopSealed* self,
    enum ToriDraw_SkeletalTrackId id)
{
    struct CoopSkeletalDecodeState* const state = self->state;
    struct ToriDraw_SkeletalTrackBuilder* const builder = ToriDraw_SkeletalMakeTrack(state->make, id);

    if( !state->laying )
        state->laying = new_track_part(builder);
    if( !ToriDraw_SkeletalTrackLay(builder,
            COOP_PARCEL_AT(state->laying, COOP_PARCEL_ROOT(state->laying, struct TrackHead)->block, void),
            (int)(self->work / LAY_WORK) + 1) )
        return 0;
    self->emit = state->laying;
    state->laying = NULL;
    return 1;
}

static void
part_free(void* part)
{
    CoopParcel_Free(part);
}

static void
take_track(
    struct CoopParcel* part,
    struct ToriDraw_SkeletalTrack* track)
{
    struct TrackHead const* const head = COOP_PARCEL_READ_ROOT(part, struct TrackHead);

    ToriDraw_SkeletalTrackOver(
        track, COOP_PARCEL_AT(part, head->block, void), head->frame_count, head->bone_count, head->pool_count);
    track->holder = part;
    track->holder_free = part_free;
}

void
CoopSkeletalDecode_TakePart(
    struct CoopParcel* part,
    int number,
    struct ToriDraw_SkeletalAnim** anim)
{
    assert(part);
    assert(number >= 0);
    assert(number < COOP_SKELETAL_DECODE_PARTS);
    assert(anim);
    assert((*anim == NULL) == (number == 0));
    if( number == 0 )
    {
        void* const memory = TORIDRAW_MALLOC(CoopFlat_Bytes(part));
        assert(memory);
        *anim = CoopFlat_Open(part, memory);
        (*anim)->one_block = true;
        CoopParcel_Free(part);
    }
    else
        take_track(part, number == 1 ? &(*anim)->palette : &(*anim)->locals);
}

/* ---- the task ----------------------------------------------------------------- */

static struct CoopSkeletalDecodeIn const*
input_of(struct CoopSealed const* self)
{
    return COOP_PARCEL_READ_ROOT(self->in, struct CoopSkeletalDecodeIn);
}

static enum ToriRS_TaskStep
unpack(struct CoopSealed* self)
{
    struct CoopSkeletalDecodeState* const state = self->state;
    enum RSCache_UnpackStatus status;

    if( !state->unpack )
    {
        struct CoopArchiveBytes const* head;

        if( self->answers[0].status != COOP_OK )
            return CoopSealed_Fail(self);
        head = COOP_PARCEL_READ_ROOT(self->answers[0].parcel, struct CoopArchiveBytes);
        state->unpack = RSCache_UnpackBegin(
            (uint8_t const*)CoopArchiveBytes_Data(self->answers[0].parcel), (size_t)head->size, NULL);
    }
    status = RSCache_UnpackStep(state->unpack, self->work);
    if( status == RSCACHE_UNPACK_DONE )
        state->stage = STAGE_READ;
    return status == RSCACHE_UNPACK_FAIL ? CoopSealed_Fail(self) : TORIRS_STEP_MORE;
}

/* The file of the group that is this animation. */
static enum ToriRS_TaskStep
read_group(struct CoopSealed* self)
{
    struct CoopSkeletalDecodeState* const state = self->state;
    struct CoopSkeletalDecodeIn const* const in = input_of(self);
    char const* file;
    int size;

    state->unpacked = RSCache_UnpackTake(state->unpack, &size);
    RSCache_UnpackFree(state->unpack);
    state->unpack = NULL;
    file = (char const*)state->unpacked;
    if( in->file_count > 1 )
    {
        state->files = RSCache_FileListNewFromDecode((char*)state->unpacked, size, in->file_count);
        RSCACHE_FREE(state->unpacked);
        state->unpacked = NULL;
        if( !state->files )
            return CoopSealed_Fail(self);
        file = state->files->files[in->file_index];
        size = state->files->file_sizes[in->file_index];
    }
    state->decode = RSCache_Dat2AnimMayaDecodeBegin(in->group << 16, file, size, in->ticks);
    state->stage = STAGE_DECODE;
    return state->decode ? TORIRS_STEP_MORE : CoopSealed_Fail(self);
}

static void
drop_unpacked(struct CoopSkeletalDecodeState* state)
{
    RSCACHE_FREE(state->unpacked);
    state->unpacked = NULL;
    RSCache_FileListFree(state->files);
    state->files = NULL;
}

static enum ToriRS_TaskStep
decode(struct CoopSealed* self)
{
    struct CoopSkeletalDecodeState* const state = self->state;

    if( !RSCache_Dat2AnimMayaDecodeStep(state->decode, self->work) )
        return TORIRS_STEP_MORE;
    state->maya = RSCache_Dat2AnimMayaDecodeTake(state->decode);
    RSCache_Dat2AnimMayaDecodeFree(state->decode);
    state->decode = NULL;
    drop_unpacked(state);
    state->stage = STAGE_RIG;
    CoopSealed_Ask(self, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_SKELETONS, state->maya->base_id));
    return TORIRS_STEP_WAIT;
}

/* The rig is the tail of the framemap, whose head says which faces fade. */
static enum ToriRS_TaskStep
begin_bake(struct CoopSealed* self)
{
    struct CoopSkeletalDecodeState* const state = self->state;
    struct RSCache_Dat2DiskArchive archive;

    if( self->answers[0].status != COOP_OK )
        return CoopSealed_Fail(self);
    archive = CoopArchiveBytes_Archive(
        self->answers[0].parcel, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_SKELETONS, state->maya->base_id));
    state->framemap = RSCache_Dat2FramemapNewFromArchiveProfile(&state->profile, &archive, state->maya->base_id);
    state->rig = state->framemap ? RSCache_Dat2SkeletalBaseNewFromFramemap(state->framemap) : NULL;
    state->make = state->rig ? ToriDraw_SkeletalMakeBegin(input_of(self)->seq_id, state->maya, state->rig,
                                   state->framemap, input_of(self)->ticks)
                             : NULL;
    state->stage = STAGE_BAKE;
    return state->make ? TORIRS_STEP_MORE : CoopSealed_Fail(self);
}

enum ToriRS_TaskStep
CoopSkeletalDecode_Begin(struct CoopSealed* self)
{
    struct CoopSkeletalDecodeState* const state = self->state;

    state->profile = CoopProfile_Bind(&input_of(self)->profile);
    state->stage = STAGE_UNPACK;
    CoopSealed_Ask(self,
        CoopArchiveBytes_SpaceKey(COOP_ARCHIVE_DAT2_STORED, RSCACHE_DAT2_TABLE_ANIMAYAS, input_of(self)->group));
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
CoopSkeletalDecode_Step(struct CoopSealed* self)
{
    struct CoopSkeletalDecodeState* const state = self->state;

    switch( state->stage )
    {
    case STAGE_UNPACK:
        return unpack(self);
    case STAGE_READ:
        return read_group(self);
    case STAGE_DECODE:
        return decode(self);
    case STAGE_RIG:
        return begin_bake(self);
    case STAGE_BAKE:
        if( ToriDraw_SkeletalMakeStep(state->make, self->work) )
            state->stage = STAGE_HEAD;
        return TORIRS_STEP_MORE;
    case STAGE_HEAD:
    {
        struct ToriDraw_SkeletalAnim const* const head = ToriDraw_SkeletalMakeHead(state->make);
        self->emit = CoopFlat_New(put_head, head, sizeof(*head));
        state->stage = STAGE_PALETTE;
        return TORIRS_STEP_MORE;
    }
    case STAGE_PALETTE:
        if( lay_track(self, TORIDRAW_SKELETAL_TRACK_PALETTE) )
            state->stage = STAGE_LOCALS;
        return TORIRS_STEP_MORE;
    default:
        assert(state->stage == STAGE_LOCALS);
        return lay_track(self, TORIDRAW_SKELETAL_TRACK_LOCALS) ? TORIRS_STEP_DONE : TORIRS_STEP_MORE;
    }
}

void
CoopSkeletalDecode_Free(void* memory)
{
    struct CoopSkeletalDecodeState* const state = memory;

    CoopParcel_Free(state->laying);
    ToriDraw_SkeletalMakeFree(state->make);
    if( state->rig )
        RSCache_Dat2SkeletalBaseFree(state->rig);
    if( state->framemap )
        RSCache_Dat2FramemapFree(state->framemap);
    RSCache_Dat2AnimMayaFree(state->maya);
    RSCache_Dat2AnimMayaDecodeFree(state->decode);
    drop_unpacked(state);
    RSCache_UnpackFree(state->unpack);
}

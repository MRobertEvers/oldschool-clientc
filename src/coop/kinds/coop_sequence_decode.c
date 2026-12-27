#include "coop/kinds/coop_sequence_decode.h"

#include "coop/coop_flat.h"
#include "coop/kinds/coop_archive_bytes.h"
#include "datatypes/dat2_animaya.h"
#include "datatypes/dat2_config_sequence.h"
#include "datatypes/dat2_frame.h"
#include "datatypes/dat2_framemap.h"
#include "datatypes/dat2_skeletalbase.h"
#include "engine/toridraw_animation_from_rscache.h"
#include "filelist.h"
#include "mem/torimem_toridraw.h"
#include "mem/torirs_mem.h"
#include "toridraw_animation.h"

#include <assert.h>
#include <string.h>

enum
{
    ASKED_NOTHING,
    ASKED_FRAMES,
    ASKED_MAPS,
    ASKED_CURVES,
    ASKED_RIG,
};

struct CoopSequenceFrame
{
    /* Its bytes, in `files` of the state, and its framemap, in `maps`. NULL: it
     * is a gap in the sequence, or it is not in the cache. */
    char* data;
    int size;
    int map;
};

struct CoopParcel*
CoopSequenceDecode_In(
    struct RSCache const* profile,
    int seq_id,
    void const* record,
    int record_bytes)
{
    struct CoopSequenceDecodeIn head = { 0 };
    struct CoopLayout layout = { 0 };
    struct CoopParcel* in;
    CoopOffset at;

    assert(profile);
    assert(!RSCache_IsDat1(profile));
    assert(record);
    assert(record_bytes >= 0);
    at = CoopLayout_Add(&layout, sizeof(head));
    head.profile = TaskWorker_WireProfile_Of(profile);
    head.seq_id = seq_id;
    head.record_bytes = record_bytes;
    head.record = CoopLayout_Add(&layout, (size_t)record_bytes);
    in = CoopParcel_New(&layout);
    CoopParcel_Write(in, at, &head, sizeof(head));
    CoopParcel_Write(in, head.record, record, (size_t)record_bytes);
    return in;
}

/* ---- the part -------------------------------------------------------------- */

static void
put_track(
    struct CoopFlat* flat,
    struct ToriDraw_SkeletalTrack* to,
    struct ToriDraw_SkeletalTrack const* made)
{
    size_t const bones = (size_t)made->bone_count;

    CoopFlat_Put(flat, &to->bone_base, made->bone_base, bones * sizeof(*made->bone_base));
    CoopFlat_Put(flat, &to->index, made->index, (size_t)made->frame_count * bones * sizeof(*made->index));
    CoopFlat_Put(flat, &to->pool, made->pool, (size_t)made->pool_count * 16u * sizeof(*made->pool));
}

static void
put_skeletal(
    struct CoopFlat* flat,
    struct ToriDraw_SkeletalAnim* to,
    struct ToriDraw_SkeletalAnim const* made)
{
    size_t const groups = (size_t)made->alpha_group_count;
    size_t const bones = (size_t)made->bone_count;
    int** labels;

    put_track(flat, &to->palette, &made->palette);
    put_track(flat, &to->locals, &made->locals);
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

static void
put_frames(
    struct CoopFlat* flat,
    struct ToriDraw_Animation* to,
    struct ToriDraw_Animation const* made)
{
    struct ToriDraw_AnimBase const* const base = made->base;
    struct ToriDraw_AnimBase* const to_base = CoopFlat_Put(flat, &to->base, base, sizeof(*base));
    struct ToriDraw_AnimFrame* const frames =
        CoopFlat_Put(flat, &to->frames, made->frames, (size_t)made->frame_count * sizeof(*made->frames));
    size_t const length = (size_t)base->length;
    uint8_t** groups;

    CoopFlat_Put(flat, &to_base->types, base->types, length * sizeof(*base->types));
    CoopFlat_Put(
        flat, &to_base->bone_group_lengths, base->bone_group_lengths, length * sizeof(*base->bone_group_lengths));
    groups = CoopFlat_Put(flat, &to_base->bone_groups, base->bone_groups, length * sizeof(*base->bone_groups));
    for( size_t i = 0; i < length; i++ )
        CoopFlat_Put(flat, &groups[i], base->bone_groups[i], base->bone_group_lengths[i]);
    for( int i = 0; i < made->frame_count; i++ )
    {
        struct ToriDraw_AnimFrame const* const frame = &made->frames[i];
        size_t const bytes = (size_t)frame->length * sizeof(*frame->groups);

        CoopFlat_Put(flat, &frames[i].groups, frame->groups, bytes);
        CoopFlat_Put(flat, &frames[i].x, frame->x, bytes);
        CoopFlat_Put(flat, &frames[i].y, frame->y, bytes);
        CoopFlat_Put(flat, &frames[i].z, frame->z, bytes);
    }
}

static void
put_animation(
    struct CoopFlat* flat,
    void* to_root,
    void const* made_root)
{
    struct ToriDraw_Animation* const to = to_root;
    struct ToriDraw_Animation const* const made = made_root;
    struct ToriDraw_AnimFrameSoundMap const* const sounds = &made->frame_sounds;
    struct ToriDraw_SkeletalAnim* skeletal;
    size_t merges = 0u;

    while( made->walkmerge && made->walkmerge[merges++] != 9999999 )
        ;
    CoopFlat_Put(flat, &to->walkmerge, made->walkmerge, merges * sizeof(*made->walkmerge));
    CoopFlat_Put(flat, &to->maya_masks, made->maya_masks, 256u * sizeof(*made->maya_masks));
    CoopFlat_Put(flat, &to->frame_sounds.frame_indices, sounds->frame_indices,
        (size_t)sounds->count * sizeof(*sounds->frame_indices));
    CoopFlat_Put(
        flat, &to->frame_sounds.sounds, sounds->sounds, (size_t)sounds->count * sizeof(*sounds->sounds));
    skeletal = CoopFlat_Put(flat, &to->skeletal, made->skeletal, sizeof(*made->skeletal));
    if( made->skeletal )
        put_skeletal(flat, skeletal, made->skeletal);
    if( made->base )
        put_frames(flat, to, made);
}

struct ToriDraw_Animation*
CoopSequenceDecode_Open(struct CoopParcel const* part)
{
    void* memory;

    assert(part);
    memory = TORIDRAW_MALLOC(CoopFlat_Bytes(part));
    assert(memory);
    return CoopFlat_Open(part, memory);
}

/* ---- what the record says of the whole sequence ------------------------------ */

/* Map dat2 SequenceDefinition fields onto ToriDraw_AnimSeqMeta (dat1 names).
 * Opcode 3 is interleave_leave here / walkmerge on the animation; opcodes 9/10
 * are precedence_animating / priority and default to MERGE when a mask exists
 * (SeqType.ts:154-166). */
static void
apply_meta(
    struct ToriDraw_Animation* anim,
    struct RSCache_Dat2ConfigSequence const* seq)
{
    int held_left = seq->left_hand_item;
    int held_right = seq->right_hand_item;
    struct ToriDraw_AnimSeqMeta meta;

    /* A few records still encode the unsigned "no override" as 65535. */
    if( held_left == 65535 )
        held_left = -1;
    if( held_right == 65535 )
        held_right = -1;
    meta = (struct ToriDraw_AnimSeqMeta){
        .walkmerge = seq->interleave_leave,
        .maya_masks = seq->anim_maya_masks,
        .priority = seq->forced_priority,
        .max_loops = seq->max_loops,
        .preanim_move = seq->precedence_animating,
        .postanim_move = seq->priority,
        .duplicate_behavior = seq->reply_mode,
        .replaceheldleft = held_left,
        .replaceheldright = held_right,
        .stretches = seq->stretches ? 1 : 0,
        .vertical_offset = seq->vertical_offset,
    };
    /* Unstated, both default to MERGE when the seq has a walk-merge of either
     * kind -- the interleave (opcode 3) or the skeletal mask (opcode 17) --
     * and to DELAYMOVE only when it has neither (deob class371 decode, its
     * `var13 == null && var14 == null`). Testing the interleave alone held
     * every masked skeletal seq's walker still for the seq's length and then
     * ran it to catch up: Ocellus stopped dead on each phase-1 volley
     * (npc_ocellus_phase1_basic_projectile_start, masked, 3 ticks of every
     * 5) and lurched round his arena (2026-10-21). */
    if( meta.preanim_move == -1 )
        meta.preanim_move = (meta.walkmerge || seq->anim_maya_masks) ? 2 : 0;
    if( meta.postanim_move == -1 )
        meta.postanim_move = (meta.walkmerge || seq->anim_maya_masks) ? 2 : 0;
    ToriDraw_AnimationSetSeqMeta(anim, &meta);
}

static void
copy_frame_sounds(
    struct ToriDraw_Animation* anim,
    struct RSCache_Dat2ConfigSequence const* seq)
{
    int const count = seq->frame_sounds.count;
    struct ToriDraw_AnimFrameSoundMap* const map = &anim->frame_sounds;

    if( count <= 0 )
        return;
    map->count = count;
    map->frame_indices = TORIDRAW_MALLOC((size_t)count * sizeof(*map->frame_indices));
    map->sounds = TORIDRAW_MALLOC((size_t)count * sizeof(*map->sounds));
    assert(map->frame_indices);
    assert(map->sounds);
    memcpy(map->frame_indices, seq->frame_sounds.frames, (size_t)count * sizeof(*map->frame_indices));
    for( int i = 0; i < count; i++ )
        map->sounds[i] = (struct ToriDraw_AnimFrameSound){
            .id = seq->frame_sounds.sounds[i].id,
            .loops = seq->frame_sounds.sounds[i].loops,
            /* `location` is the audible radius in tiles -- see the struct's
             * header. Dropping it left every frame sound on the queue's
             * fallback radius, so a hammer blow meant to carry three tiles
             * carried twelve. */
            .radius = seq->frame_sounds.sounds[i].location,
            .retain = seq->frame_sounds.sounds[i].retain,
            .weight = seq->frame_sounds.sounds[i].weight,
        };
}

/* `anim`, which is freed, with what the record says, is the result. */
static enum CoopStep
finish(
    struct CoopSealed* self,
    struct ToriDraw_Animation* anim)
{
    struct CoopSequenceDecodeState const* const state = self->state;

    apply_meta(anim, state->seq);
    copy_frame_sounds(anim, state->seq);
    anim->one_block = true;
    self->emit = CoopFlat_New(put_animation, anim, sizeof(*anim));
    anim->one_block = false;
    ToriDraw_AnimationFree(anim);
    return COOP_STEP_DONE;
}

/* ---- a classic one ----------------------------------------------------------- */

/* `value`'s place in the list of `*count`, added if it is new; -1: it is full. */
static int
place_of(
    int* list,
    int* count,
    int max,
    int value)
{
    for( int i = 0; i < *count; i++ )
        if( list[i] == value )
            return i;
    if( *count == max )
        return -1;
    list[*count] = value;
    return (*count)++;
}

static enum CoopStep
ask_frames(struct CoopSealed* self)
{
    struct CoopSequenceDecodeState* const state = self->state;
    struct RSCache_Dat2ConfigSequence const* const seq = state->seq;

    for( int i = 0; i < seq->frame_count; i++ )
        if( seq->frame_ids[i] >= 0 && place_of(state->archives, &state->archive_count, COOP_SEQUENCE_ARCHIVES_MAX,
                                          seq->frame_ids[i] >> 16 & 0xFFFF) < 0 )
            return COOP_STEP_FAIL;
    if( state->archive_count == 0 )
        return COOP_STEP_FAIL;
    for( int i = 0; i < state->archive_count; i++ )
        CoopSealed_Ask(self, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_ANIMATIONS, state->archives[i]));
    state->asked = ASKED_FRAMES;
    return COOP_STEP_WAIT;
}

/* A file of an archive by its id: ids are not dense, and the files are. */
static int
find_file(
    struct RSCache_Dat2DiskArchive const* archive,
    struct RSCache_FileList const* files,
    int file_id)
{
    if( !archive->file_ids || !files )
        return -1;
    for( int at = 0; at < archive->file_count && at < files->file_count; at++ )
        if( archive->file_ids[at] == file_id )
            return files->files[at] ? at : -1;
    return -1;
}

/* Find every frame in what came, and the framemaps they name. */
static enum CoopStep
ask_maps(struct CoopSealed* self)
{
    struct CoopSequenceDecodeState* const state = self->state;
    struct RSCache_Dat2ConfigSequence const* const seq = state->seq;
    struct RSCache_Dat2DiskArchive archives[COOP_SEQUENCE_ARCHIVES_MAX] = { 0 };

    for( int i = 0; i < state->archive_count; i++ )
    {
        if( self->answers[i].status != COOP_OK )
            continue;
        archives[i] = CoopArchiveBytes_Archive(
            self->answers[i].parcel, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_ANIMATIONS, state->archives[i]));
        state->files[i] =
            RSCache_FileListNewFromDecode(archives[i].data, archives[i].data_size, archives[i].file_count);
    }
    state->frames = ToriMem_Calloc(ToriMem_Assets(), (size_t)seq->frame_count, sizeof(*state->frames));
    assert(state->frames);
    for( int i = 0; i < seq->frame_count; i++ )
    {
        struct CoopSequenceFrame* const frame = &state->frames[i];
        int archive;
        int at;

        if( seq->frame_ids[i] < 0 )
            continue;
        archive = place_of(state->archives, &state->archive_count, state->archive_count, seq->frame_ids[i] >> 16 & 0xFFFF);
        at = find_file(&archives[archive], state->files[archive], seq->frame_ids[i] & 0xFFFF);
        if( at < 0 )
            continue;
        frame->data = state->files[archive]->files[at];
        frame->size = state->files[archive]->file_sizes[at];
        frame->map = place_of(state->maps, &state->map_count, COOP_SEQUENCE_MAPS_MAX,
            RSCache_Dat2FrameFramemapIdFromFileProfile(&state->profile, frame->data, frame->size));
        if( frame->map < 0 )
            return COOP_STEP_FAIL;
    }
    if( state->map_count == 0 )
        return COOP_STEP_FAIL;
    for( int i = 0; i < state->map_count; i++ )
        CoopSealed_Ask(self, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_SKELETONS, state->maps[i]));
    state->asked = ASKED_MAPS;
    return COOP_STEP_WAIT;
}

static struct RSCache_Dat2Framemap*
new_framemap(
    struct CoopSealed const* self,
    int answer,
    int id)
{
    struct CoopSequenceDecodeState const* const state = self->state;
    struct RSCache_Dat2DiskArchive archive;

    if( self->answers[answer].status != COOP_OK )
        return NULL;
    archive =
        CoopArchiveBytes_Archive(self->answers[answer].parcel, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_SKELETONS, id));
    return RSCache_Dat2FramemapNewFromArchiveProfile(&state->profile, &archive, id);
}

static enum CoopStep
make_frames(struct CoopSealed* self)
{
    struct CoopSequenceDecodeState* const state = self->state;
    struct RSCache_Dat2ConfigSequence const* const seq = state->seq;
    struct RSCache_Dat2Framemap* maps[COOP_SEQUENCE_MAPS_MAX] = { 0 };
    /* The last one that came: a frame whose own did not is read with it, and
     * the animation is drawn with the last frame's. */
    struct RSCache_Dat2Framemap* map = NULL;
    size_t const count = (size_t)seq->frame_count;
    struct RSCache_Dat2Frame** const frames = ToriMem_Calloc(ToriMem_Assets(), count, sizeof(*frames));
    struct ToriDraw_Animation* anim = NULL;

    assert(frames);
    for( int i = 0; i < state->map_count; i++ )
        maps[i] = new_framemap(self, i, state->maps[i]);
    for( int i = 0; i < seq->frame_count; i++ )
    {
        struct CoopSequenceFrame const* const frame = &state->frames[i];

        if( !frame->data )
            continue;
        if( maps[frame->map] )
            map = maps[frame->map];
        if( map )
            frames[i] = RSCache_Dat2FrameNewDecodeProfile(
                &state->profile, seq->frame_ids[i], map, frame->data, frame->size);
    }
    if( map )
        anim = ToriDraw_AnimationFromRSCache(map, (struct RSCache_Dat2Frame const* const*)frames, seq->frame_lengths,
            seq->frame_count, seq->frame_step);
    for( size_t i = 0; i < count; i++ )
        if( frames[i] )
            RSCache_Dat2FrameFree(frames[i]);
    ToriMem_Free(ToriMem_Assets(), frames);
    for( int i = 0; i < state->map_count; i++ )
        if( maps[i] )
            RSCache_Dat2FramemapFree(maps[i]);
    return anim ? finish(self, anim) : COOP_STEP_FAIL;
}

/* ---- a skeletal one ---------------------------------------------------------- */

static enum CoopStep
ask_curves(struct CoopSealed* self)
{
    struct CoopSequenceDecodeState* const state = self->state;

    CoopSealed_Ask(
        self, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_ANIMAYAS, state->seq->anim_maya_id >> 16 & 0xFFFF));
    state->asked = ASKED_CURVES;
    return COOP_STEP_WAIT;
}

/* How far the sequence can play, or 0: to the curves' end. They often run far
 * past it: a ship's sail sampled 811 ticks of 121 bones to show 30. */
static int
last_tick(struct RSCache_Dat2ConfigSequence const* seq)
{
    return seq->anim_maya_end > seq->anim_maya_start ? seq->anim_maya_end : 0;
}

static enum CoopStep
ask_rig(struct CoopSealed* self)
{
    struct CoopSequenceDecodeState* const state = self->state;
    struct RSCache_Dat2ConfigSequence const* const seq = state->seq;
    struct RSCache_Dat2DiskArchive archive;
    int at;

    if( self->answers[0].status != COOP_OK )
        return COOP_STEP_FAIL;
    archive = CoopArchiveBytes_Archive(self->answers[0].parcel,
        CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_ANIMAYAS, seq->anim_maya_id >> 16 & 0xFFFF));
    state->files[0] = RSCache_FileListNewFromDecode(archive.data, archive.data_size, archive.file_count);
    at = find_file(&archive, state->files[0], seq->anim_maya_id & 0xFFFF);
    if( at < 0 )
        return COOP_STEP_FAIL;
    if( last_tick(seq) > 0 )
        state->maya = RSCache_Dat2AnimMayaNewDecodeTicks(
            seq->anim_maya_id, state->files[0]->files[at], state->files[0]->file_sizes[at], last_tick(seq));
    else
        state->maya = RSCache_Dat2AnimMayaNewDecode(
            seq->anim_maya_id, state->files[0]->files[at], state->files[0]->file_sizes[at]);
    if( !state->maya || state->maya->base_id < 0 )
        return COOP_STEP_FAIL;
    CoopSealed_Ask(self, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_SKELETONS, state->maya->base_id));
    state->asked = ASKED_RIG;
    return COOP_STEP_WAIT;
}

static enum CoopStep
make_skeletal(struct CoopSealed* self)
{
    struct CoopSequenceDecodeState* const state = self->state;
    struct RSCache_Dat2ConfigSequence const* const seq = state->seq;
    /* The rig is the tail of the framemap, whose head says which faces fade. */
    struct RSCache_Dat2Framemap* const map = new_framemap(self, 0, state->maya->base_id);
    struct RSCache_Dat2SkeletalBase* const rig = map ? RSCache_Dat2SkeletalBaseNewFromFramemap(map) : NULL;
    struct ToriDraw_SkeletalAnim* skeletal = NULL;
    struct ToriDraw_Animation* anim;
    int play;

    if( rig )
        skeletal = ToriDraw_SkeletalAnimFromRSCache(
            COOP_PARCEL_READ_ROOT(self->in, struct CoopSequenceDecodeIn)->seq_id, state->maya, rig, map,
            last_tick(seq));
    if( rig )
        RSCache_Dat2SkeletalBaseFree(rig);
    if( map )
        RSCache_Dat2FramemapFree(map);
    if( !skeletal )
        return COOP_STEP_FAIL;
    /* No base and no frames, but a frame count, so that every frame stepper
     * treats it as a classic one and only the pose call branches. */
    play = skeletal->frame_count;
    if( last_tick(seq) > 0 && last_tick(seq) - seq->anim_maya_start < play )
        play = last_tick(seq) - seq->anim_maya_start;
    anim = TORIDRAW_CALLOC(1, sizeof(*anim));
    assert(anim);
    anim->skeletal = skeletal;
    anim->frame_count = play > 0 ? play : 1;
    /* A DynamicObject loops by it too: without it a sail stops at its first
     * 90 frames and shows the cloth's unposed geometry. */
    anim->frame_step = seq->frame_step;
    return finish(self, anim);
}

/* ---- the task ---------------------------------------------------------------- */

enum CoopStep
CoopSequenceDecode_Step(struct CoopSealed* self)
{
    struct CoopSequenceDecodeIn const* const in = COOP_PARCEL_READ_ROOT(self->in, struct CoopSequenceDecodeIn);
    struct CoopSequenceDecodeState* const state = self->state;

    if( state->asked == ASKED_FRAMES )
        return ask_maps(self);
    if( state->asked == ASKED_MAPS )
        return make_frames(self);
    if( state->asked == ASKED_CURVES )
        return ask_rig(self);
    if( state->asked == ASKED_RIG )
        return make_skeletal(self);
    state->profile = TaskWorker_WireProfile_Bind(&in->profile);
    state->seq = RSCache_Dat2ConfigSequenceNewDecodeProfile(
        &state->profile, (char*)COOP_PARCEL_READ_AT(self->in, in->record, char), in->record_bytes);
    if( !state->seq )
        return COOP_STEP_FAIL;
    if( state->seq->frame_count > 0 && state->seq->frame_ids )
        return ask_frames(self);
    if( state->seq->frame_count <= 0 && state->seq->anim_maya_id > 0 )
        return ask_curves(self);
    return COOP_STEP_FAIL;
}

void
CoopSequenceDecode_Drop(void* memory)
{
    struct CoopSequenceDecodeState* const state = memory;

    for( int i = 0; i < COOP_SEQUENCE_ARCHIVES_MAX; i++ )
        RSCache_FileListFree(state->files[i]);
    ToriMem_Free(ToriMem_Assets(), state->frames);
    if( state->maya )
        RSCache_Dat2AnimMayaFree(state->maya);
    if( state->seq )
        RSCache_Dat2ConfigSequenceFree(state->seq);
}

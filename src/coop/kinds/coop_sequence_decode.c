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

/* What a part is made of. `anim`, its root, borrows what it points to; the rest
 * is laid out from the library's own. */
struct Made
{
    struct ToriDraw_Animation anim;
    struct RSCache_Dat2ConfigSequence const* seq;
    /* A classic one's; NULL: `anim.skeletal`. */
    struct RSCache_Dat2Framemap const* map;
    struct RSCache_Dat2Frame* const* frames;
};

static void
put_base(
    struct CoopFlat* flat,
    struct ToriDraw_Animation* to,
    struct RSCache_Dat2Framemap const* map)
{
    size_t const length = (size_t)map->length;
    struct ToriDraw_AnimBase made;
    struct ToriDraw_AnimBase* base;
    uint8_t** groups;
    uint16_t* lengths;
    uint8_t* types;
    uint8_t* label;
    size_t labels = 0u;

    memset(&made, 0, sizeof(made));
    made.length = map->length;
    base = CoopFlat_Put(flat, &to->base, &made, sizeof(made));
    if( length == 0u )
        return;
    types = CoopFlat_Room(flat, &base->types, length);
    lengths = CoopFlat_Room(flat, &base->bone_group_lengths, length * sizeof(*lengths));
    groups = CoopFlat_Room(flat, &base->bone_groups, length * sizeof(*groups));
    for( size_t i = 0; i < length; i++ )
        labels += (size_t)map->bone_groups_lengths[i];
    label = CoopFlat_Room(flat, NULL, labels);
    for( size_t i = 0; i < length; i++ )
    {
        int const count = map->bone_groups_lengths[i];

        if( groups )
        {
            types[i] = ToriDraw_AnimTypeFromFramemap(map, (int)i);
            lengths[i] = (uint16_t)count;
            groups[i] = NULL;
        }
        if( count == 0 )
            continue;
        CoopFlat_Point(flat, groups ? &groups[i] : NULL, label);
        if( !groups )
            continue;
        for( int j = 0; j < count; j++ )
            label[j] = (uint8_t)map->bone_groups[i][j];
        label += count;
    }
}

static int16_t*
narrow(
    int16_t* to,
    int const* from,
    int count)
{
    for( int i = 0; i < count; i++ )
        to[i] = (int16_t)from[i];
    return to + count;
}

/* The frames, and their transforms in one piece behind them. */
static void
put_frames(
    struct CoopFlat* flat,
    struct ToriDraw_Animation* to,
    struct Made const* made)
{
    int const count = made->seq->frame_count;
    struct ToriDraw_AnimFrame* const frames = CoopFlat_Room(flat, &to->frames, (size_t)count * sizeof(*frames));
    size_t values = 0u;
    int16_t* value;

    for( int i = 0; i < count; i++ )
        values += made->frames[i] ? (size_t)made->frames[i]->translator_count * 4u : 0u;
    value = CoopFlat_Room(flat, NULL, values * sizeof(*value));
    for( int i = 0; i < count; i++ )
    {
        struct RSCache_Dat2Frame const* const from = made->frames[i];
        int const length = from ? from->translator_count : 0;

        if( !flat->body )
        {
            for( int k = 0; length > 0 && k < 4; k++ )
                CoopFlat_Point(flat, NULL, NULL);
            continue;
        }
        memset(&frames[i], 0, sizeof(frames[i]));
        frames[i].id = from ? from->_id : 0;
        frames[i].length = length;
        frames[i].delay = made->seq->frame_lengths ? made->seq->frame_lengths[i] : 0;
        if( length == 0 )
            continue;
        CoopFlat_Point(flat, &frames[i].groups, value);
        value = narrow(value, from->index_frame_ids, length);
        CoopFlat_Point(flat, &frames[i].x, value);
        value = narrow(value, from->translator_arg_x, length);
        CoopFlat_Point(flat, &frames[i].y, value);
        value = narrow(value, from->translator_arg_y, length);
        CoopFlat_Point(flat, &frames[i].z, value);
        value = narrow(value, from->translator_arg_z, length);
    }
}

static void
put_sounds(
    struct CoopFlat* flat,
    struct ToriDraw_AnimFrameSoundMap* to,
    struct RSCache_Dat2ConfigSequence const* seq)
{
    int const count = seq->frame_sounds.count;
    struct ToriDraw_AnimFrameSound* sounds;

    if( count <= 0 )
        return;
    CoopFlat_Put(flat, &to->frame_indices, seq->frame_sounds.frames, (size_t)count * sizeof(*to->frame_indices));
    sounds = CoopFlat_Room(flat, &to->sounds, (size_t)count * sizeof(*sounds));
    for( int i = 0; sounds && i < count; i++ )
        sounds[i] = (struct ToriDraw_AnimFrameSound){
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

static void
put_animation(
    struct CoopFlat* flat,
    void* to_root,
    void const* made_root)
{
    struct ToriDraw_Animation* const to = to_root;
    struct Made const* const made = made_root;
    struct ToriDraw_SkeletalAnim* skeletal;
    size_t merges = 0u;

    while( made->anim.walkmerge && made->anim.walkmerge[merges++] != 9999999 )
        ;
    CoopFlat_Put(flat, &to->walkmerge, made->anim.walkmerge, merges * sizeof(*made->anim.walkmerge));
    CoopFlat_Put(flat, &to->maya_masks, made->anim.maya_masks, 256u * sizeof(*made->anim.maya_masks));
    put_sounds(flat, &to->frame_sounds, made->seq);
    skeletal = CoopFlat_Put(flat, &to->skeletal, made->anim.skeletal, sizeof(*made->anim.skeletal));
    if( made->anim.skeletal )
        put_skeletal(flat, skeletal, made->anim.skeletal);
    if( !made->map )
        return;
    put_base(flat, to, made->map);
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

/* The part made of `made`, with what the record says of the whole: opcode 3 is
 * interleave_leave there and walkmerge on the animation, opcodes 9 and 10 are
 * precedence_animating and priority (SeqType.ts:154-166). */
static enum CoopStep
finish(
    struct CoopSealed* self,
    struct Made* made)
{
    struct RSCache_Dat2ConfigSequence const* const seq = ((struct CoopSequenceDecodeState*)self->state)->seq;
    struct ToriDraw_Animation* const anim = &made->anim;
    /* Unstated, both default to MERGE when the seq has a walk-merge of either
     * kind -- the interleave (opcode 3) or the skeletal mask (opcode 17) --
     * and to DELAYMOVE only when it has neither (deob class371 decode, its
     * `var13 == null && var14 == null`). Testing the interleave alone held
     * every masked skeletal seq's walker still for the seq's length and then
     * ran it to catch up: Ocellus stopped dead on each phase-1 volley
     * (npc_ocellus_phase1_basic_projectile_start, masked, 3 ticks of every
     * 5) and lurched round his arena (2026-10-21). */
    int const unstated = seq->interleave_leave || seq->anim_maya_masks ? 2 : 0;

    made->seq = seq;
    anim->one_block = true;
    anim->walkmerge = seq->interleave_leave;
    anim->maya_masks = seq->anim_maya_masks;
    anim->priority = seq->forced_priority;
    anim->max_loops = seq->max_loops;
    anim->preanim_move = seq->precedence_animating == -1 ? unstated : seq->precedence_animating;
    anim->postanim_move = seq->priority == -1 ? unstated : seq->priority;
    anim->duplicate_behavior = seq->reply_mode;
    /* A few records still encode the unsigned "no override" as 65535. */
    anim->replaceheldleft = seq->left_hand_item == 65535 ? -1 : seq->left_hand_item;
    anim->replaceheldright = seq->right_hand_item == 65535 ? -1 : seq->right_hand_item;
    anim->stretches = seq->stretches ? 1 : 0;
    anim->vertical_offset = seq->vertical_offset;
    anim->frame_sounds.count = seq->frame_sounds.count > 0 ? seq->frame_sounds.count : 0;
    self->emit = CoopFlat_New(put_animation, made, sizeof(*anim));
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
    struct Made made;
    enum CoopStep step = COOP_STEP_FAIL;

    /* Its padding too: the same sequence is the same bytes. */
    memset(&made, 0, sizeof(made));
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
    {
        made.map = map;
        made.frames = frames;
        made.anim.frame_count = seq->frame_count;
        made.anim.frame_step = seq->frame_step;
        step = finish(self, &made);
    }
    for( size_t i = 0; i < count; i++ )
        if( frames[i] )
            RSCache_Dat2FrameFree(frames[i]);
    ToriMem_Free(ToriMem_Assets(), frames);
    for( int i = 0; i < state->map_count; i++ )
        if( maps[i] )
            RSCache_Dat2FramemapFree(maps[i]);
    return step;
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
    struct Made made;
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
    memset(&made, 0, sizeof(made));
    made.anim.skeletal = skeletal;
    made.anim.frame_count = play > 0 ? play : 1;
    /* A DynamicObject loops by it too: without it a sail stops at its first
     * 90 frames and shows the cloth's unposed geometry. */
    made.anim.frame_step = seq->frame_step;
    (void)finish(self, &made);
    ToriDraw_SkeletalAnimFree(skeletal);
    return COOP_STEP_DONE;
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

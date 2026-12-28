#include "toridraw_animation.h"
#include "toridraw_alloc.h"

#include <assert.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static void
ToriDraw_AnimbaseFree(struct ToriDraw_AnimBase* base)
{
    if( !base )
        return;

    if( base->bone_groups )
    {
        for( int i = 0; i < base->length; i++ )
            TORIDRAW_FREE(base->bone_groups[i]);
        TORIDRAW_FREE(base->bone_groups);
    }
    TORIDRAW_FREE(base->bone_group_lengths);
    TORIDRAW_FREE(base->types);
    TORIDRAW_FREE(base);
}

void
ToriDraw_AnimationSetSeqMeta(
    struct ToriDraw_Animation* anim,
    struct ToriDraw_AnimSeqMeta const* meta)
{
    assert(anim);
    assert(meta);
    assert(!anim->one_block);

    TORIDRAW_FREE(anim->walkmerge);
    anim->walkmerge = NULL;
    if( meta->walkmerge )
    {
        int count = 0;
        while( meta->walkmerge[count] != 9999999 )
            count++;
        anim->walkmerge = TORIDRAW_MALLOC(((size_t)count + 1) * sizeof(int));
        assert(anim->walkmerge);
        memcpy(anim->walkmerge, meta->walkmerge, ((size_t)count + 1) * sizeof(int));
    }
    TORIDRAW_FREE(anim->maya_masks);
    anim->maya_masks = NULL;
    if( meta->maya_masks )
    {
        anim->maya_masks = TORIDRAW_MALLOC(256 * sizeof(bool));
        assert(anim->maya_masks);
        memcpy(anim->maya_masks, meta->maya_masks, 256 * sizeof(bool));
    }
    anim->priority = meta->priority;
    anim->max_loops = meta->max_loops;
    anim->preanim_move = meta->preanim_move;
    anim->postanim_move = meta->postanim_move;
    anim->duplicate_behavior = meta->duplicate_behavior;
    anim->replaceheldleft = meta->replaceheldleft;
    anim->replaceheldright = meta->replaceheldright;
    anim->stretches = meta->stretches;
    anim->vertical_offset = meta->vertical_offset;
}

bool
ToriDraw_AnimationAdvanceObjectFrame(
    struct ToriDraw_Animation const* anim,
    int* frame)
{
    int next;

    assert(anim);
    if( anim->frame_count <= 0 )
        return false;
    assert(frame);

    next = *frame + 1;
    if( next < anim->frame_count )
    {
        *frame = next;
        return true;
    }

    /* DynamicObject.getModel: `frame -= sequenceDefinition.frameCount`.
     * A frameStep of one therefore holds the terminal frame, whereas no
     * frameStep drops the sequence instead of replaying from frame zero. */
    next -= anim->frame_step;
    if( next < 0 || next >= anim->frame_count )
        return false;

    *frame = next;
    return true;
}

bool
ToriDraw_AnimationAdvanceObjectCycles(
    struct ToriDraw_Animation const* anim,
    int* frame,
    int* frame_cycle,
    int cycles)
{
    int cycle;

    assert(anim);
    assert(frame);
    assert(frame_cycle);
    if( !anim->frames || anim->frame_count <= 0 || *frame < 0 || *frame >= anim->frame_count )
        return false;

    cycle = *frame_cycle;
    if( cycle < 0 )
        cycle = 0;
    if( cycles > 0 )
        cycle += cycles;

    /* rev239 class405.method9325/class454: advance only while accumulated
     * time is strictly greater than the current frame length, then subtract
     * that length rather than resetting the counter. Sequence data should not
     * contain non-positive lengths; treating one as a one-cycle frame keeps a
     * malformed record from making this loop non-terminating. */
    while( cycle > (anim->frames[*frame].delay > 0 ? anim->frames[*frame].delay : 1) )
    {
        int delay = anim->frames[*frame].delay > 0 ? anim->frames[*frame].delay : 1;

        cycle -= delay;
        if( !ToriDraw_AnimationAdvanceObjectFrame(anim, frame) )
        {
            *frame_cycle = cycle;
            return false;
        }
    }

    *frame_cycle = cycle;
    return true;
}

void
ToriDraw_AnimationAdvanceLoopCycles(
    struct ToriDraw_Animation const* anim,
    int* frame,
    int* frame_cycle,
    int cycles)
{
    int cycle;

    assert(anim);
    if( !anim->frames || anim->frame_count <= 0 )
        return;
    assert(frame);
    assert(frame_cycle);
    if( *frame < 0 || *frame >= anim->frame_count )
        *frame = 0;

    cycle = *frame_cycle;
    if( cycle < 0 )
        cycle = 0;
    if( cycles > 0 )
        cycle += cycles;

    /* Same boundary rule as the DynamicObject advance above (a frame stays
     * current while the accumulated time is not strictly greater than its
     * length), differing only in what happens past the last frame: wrap to 0
     * rather than consult frame_step. */
    while( cycle > (anim->frames[*frame].delay > 0 ? anim->frames[*frame].delay : 1) )
    {
        int delay = anim->frames[*frame].delay > 0 ? anim->frames[*frame].delay : 1;

        cycle -= delay;
        (*frame)++;
        if( *frame >= anim->frame_count )
            *frame = 0;
    }

    *frame_cycle = cycle;
}

void
ToriDraw_AnimationFree(struct ToriDraw_Animation* anim)
{
    if( !anim )
        return;
    ToriDraw_SkeletalAnimFree(anim->skeletal);
    if( anim->one_block )
    {
        TORIDRAW_FREE(anim);
        return;
    }

    ToriDraw_AnimbaseFree(anim->base);

    if( anim->frames )
    {
        for( int i = 0; i < anim->frame_count; i++ )
        {
            TORIDRAW_FREE(anim->frames[i].groups);
            TORIDRAW_FREE(anim->frames[i].x);
            TORIDRAW_FREE(anim->frames[i].y);
            TORIDRAW_FREE(anim->frames[i].z);
        }
        TORIDRAW_FREE(anim->frames);
    }

    TORIDRAW_FREE(anim->walkmerge);
    TORIDRAW_FREE(anim->maya_masks);
    TORIDRAW_FREE(anim->frame_sounds.frame_indices);
    TORIDRAW_FREE(anim->frame_sounds.sounds);
    TORIDRAW_FREE(anim);
}

void
ToriDraw_SkeletalTrackBegin(
    struct ToriDraw_SkeletalTrackBuilder* builder,
    int frame_count,
    int bone_count)
{
    assert(builder);
    assert(frame_count > 0);
    assert(frame_count <= UINT16_MAX);
    assert(bone_count > 0);
    assert(bone_count <= UINT16_MAX);

    memset(builder, 0, sizeof(*builder));
    builder->frame_count = frame_count;
    builder->bone_count = bone_count;
    builder->last = TORIDRAW_MALLOC((size_t)bone_count * sizeof(int));
    builder->runs = TORIDRAW_CALLOC((size_t)bone_count, sizeof(uint16_t));
    builder->index = TORIDRAW_MALLOC((size_t)frame_count * (size_t)bone_count * sizeof(uint16_t));
    assert(builder->last);
    assert(builder->runs);
    assert(builder->index);
    for( int b = 0; b < bone_count; b++ )
        builder->last[b] = -1;
}

static float*
skeletal_builder_matrix(
    struct ToriDraw_SkeletalTrackBuilder const* builder,
    int at)
{
    return &builder->chunks[at / TORIDRAW_SKELETAL_CHUNK][(size_t)(at % TORIDRAW_SKELETAL_CHUNK) * 16];
}

/* Room for one more matrix, where the last ended. */
static void
skeletal_builder_room(struct ToriDraw_SkeletalTrackBuilder* builder)
{
    int const chunk = builder->pool_count / TORIDRAW_SKELETAL_CHUNK;

    if( builder->pool_count % TORIDRAW_SKELETAL_CHUNK != 0 )
        return;
    if( chunk == builder->chunk_cap )
    {
        builder->chunk_cap = chunk ? chunk * 2 : 4;
        builder->chunks = TORIDRAW_REALLOC(builder->chunks, (size_t)builder->chunk_cap * sizeof(*builder->chunks));
        builder->owner = TORIDRAW_REALLOC(
            builder->owner, (size_t)builder->chunk_cap * TORIDRAW_SKELETAL_CHUNK * sizeof(*builder->owner));
        assert(builder->chunks);
        assert(builder->owner);
    }
    builder->chunks[chunk] = TORIDRAW_MALLOC((size_t)TORIDRAW_SKELETAL_CHUNK * 16 * sizeof(float));
    assert(builder->chunks[chunk]);
}

void
ToriDraw_SkeletalTrackPush(
    struct ToriDraw_SkeletalTrackBuilder* builder,
    const float* frame_matrices)
{
    assert(builder);
    assert(frame_matrices);
    assert(builder->frames_pushed < builder->frame_count);

    int const bones = builder->bone_count;
    uint16_t* const row = &builder->index[(size_t)builder->frames_pushed * (size_t)bones];
    for( int b = 0; b < bones; b++ )
    {
        const float* m = &frame_matrices[(size_t)b * 16];
        int const last = builder->last[b];
        /* Bytes, not values: a run is only a run if every bit reads back. */
        if( last < 0 || memcmp(skeletal_builder_matrix(builder, last), m, 16 * sizeof(float)) != 0 )
        {
            skeletal_builder_room(builder);
            memcpy(skeletal_builder_matrix(builder, builder->pool_count), m, 16 * sizeof(float));
            builder->owner[builder->pool_count] = (uint16_t)b;
            builder->last[b] = builder->pool_count++;
            builder->runs[b]++;
        }
        row[b] = (uint16_t)(builder->runs[b] - 1);
    }
    builder->frames_pushed++;
}

/* Where the pool begins in a track's block: after the bone bases and the index. */
static size_t
skeletal_track_pool_at(
    int frame_count,
    int bone_count)
{
    size_t const head = (size_t)bone_count * sizeof(uint32_t) +
                        (size_t)frame_count * (size_t)bone_count * sizeof(uint16_t);
    return (head + 15u) & ~(size_t)15u;
}

size_t
ToriDraw_SkeletalTrackBuilderBytes(const struct ToriDraw_SkeletalTrackBuilder* builder)
{
    assert(builder);
    return skeletal_track_pool_at(builder->frame_count, builder->bone_count) +
           (size_t)builder->pool_count * 16 * sizeof(float);
}

void
ToriDraw_SkeletalTrackOver(
    struct ToriDraw_SkeletalTrack* track_out,
    void* block,
    int frame_count,
    int bone_count,
    int pool_count)
{
    assert(track_out);
    assert(block);
    memset(track_out, 0, sizeof(*track_out));
    track_out->frame_count = frame_count;
    track_out->bone_count = bone_count;
    track_out->pool_count = pool_count;
    track_out->bone_base = block;
    track_out->index = (uint16_t*)((uint8_t*)block + (size_t)bone_count * sizeof(uint32_t));
    track_out->pool = (float*)((uint8_t*)block + skeletal_track_pool_at(frame_count, bone_count));
}

void
ToriDraw_SkeletalTrackAbandon(struct ToriDraw_SkeletalTrackBuilder* builder)
{
    assert(builder);
    TORIDRAW_FREE(builder->index);
    TORIDRAW_FREE(builder->runs);
    TORIDRAW_FREE(builder->last);
    TORIDRAW_FREE(builder->owner);
    for( int at = 0; at < builder->pool_count; at += TORIDRAW_SKELETAL_CHUNK )
        TORIDRAW_FREE(builder->chunks[at / TORIDRAW_SKELETAL_CHUNK]);
    TORIDRAW_FREE(builder->chunks);
    memset(builder, 0, sizeof(*builder));
}

/* All of the block but its matrices. `last` becomes the placing cursor: each
 * bone's runs go together, in frame order. */
static void
skeletal_track_lay_head(
    struct ToriDraw_SkeletalTrackBuilder* builder,
    struct ToriDraw_SkeletalTrack const* track)
{
    size_t const entries = (size_t)builder->frame_count * (size_t)builder->bone_count;
    uint8_t* const index_end = (uint8_t*)(track->index + entries);
    uint32_t at = 0;

    for( int b = 0; b < builder->bone_count; b++ )
    {
        track->bone_base[b] = at;
        builder->last[b] = (int)at;
        at += builder->runs[b];
    }
    assert(at == (uint32_t)builder->pool_count);
    memcpy(track->index, builder->index, entries * sizeof(uint16_t));
    memset(index_end, 0, (size_t)((uint8_t*)track->pool - index_end));
}

bool
ToriDraw_SkeletalTrackLay(
    struct ToriDraw_SkeletalTrackBuilder* builder,
    void* block,
    int matrices)
{
    struct ToriDraw_SkeletalTrack track;
    int end;

    assert(builder);
    assert(block);
    assert(matrices > 0);
    assert(builder->frames_pushed == builder->frame_count);
    ToriDraw_SkeletalTrackOver(&track, block, builder->frame_count, builder->bone_count, builder->pool_count);
    if( builder->placed == 0 )
        skeletal_track_lay_head(builder, &track);
    end = builder->pool_count - builder->placed > matrices ? builder->placed + matrices : builder->pool_count;
    for( ; builder->placed < end; builder->placed++ )
        memcpy(&track.pool[(size_t)builder->last[builder->owner[builder->placed]]++ * 16],
            skeletal_builder_matrix(builder, builder->placed), 16 * sizeof(float));
    if( end < builder->pool_count )
        return false;
    ToriDraw_SkeletalTrackAbandon(builder);
    return true;
}

void
ToriDraw_SkeletalTrackEnd(
    struct ToriDraw_SkeletalTrackBuilder* builder,
    struct ToriDraw_SkeletalTrack* track_out)
{
    int const pool_count = builder->pool_count;
    int const frame_count = builder->frame_count;
    int const bone_count = builder->bone_count;
    void* const block = TORIDRAW_MALLOC(ToriDraw_SkeletalTrackBuilderBytes(builder));

    assert(block);
    (void)ToriDraw_SkeletalTrackLay(builder, block, INT_MAX);
    ToriDraw_SkeletalTrackOver(track_out, block, frame_count, bone_count, pool_count);
}

void
ToriDraw_SkeletalTrackFromArray(
    struct ToriDraw_SkeletalTrack* track_out,
    const float* matrices,
    int frame_count,
    int bone_count)
{
    struct ToriDraw_SkeletalTrackBuilder builder;

    assert(track_out);
    assert(matrices);
    ToriDraw_SkeletalTrackBegin(&builder, frame_count, bone_count);
    for( int f = 0; f < frame_count; f++ )
        ToriDraw_SkeletalTrackPush(&builder, &matrices[(size_t)f * (size_t)bone_count * 16]);
    ToriDraw_SkeletalTrackEnd(&builder, track_out);
}

void
ToriDraw_SkeletalTrackFree(struct ToriDraw_SkeletalTrack* track)
{
    assert(track);
    if( track->holder )
        track->holder_free(track->holder);
    else
        TORIDRAW_FREE(track->bone_base);
    memset(track, 0, sizeof(*track));
}

size_t
ToriDraw_SkeletalTrackBytes(const struct ToriDraw_SkeletalTrack* track)
{
    assert(track);
    if( !track->bone_base )
        return 0;
    size_t const head = (size_t)track->bone_count * sizeof(uint32_t) +
                        (size_t)track->frame_count * (size_t)track->bone_count * sizeof(uint16_t);
    return ((head + 15u) & ~(size_t)15u) + (size_t)track->pool_count * 16 * sizeof(float);
}

void
ToriDraw_SkeletalAnimFree(struct ToriDraw_SkeletalAnim* skeletal)
{
    if( !skeletal )
        return;
    ToriDraw_SkeletalTrackFree(&skeletal->palette);
    ToriDraw_SkeletalTrackFree(&skeletal->locals);
    if( skeletal->one_block )
    {
        TORIDRAW_FREE(skeletal);
        return;
    }
    for( int g = 0; g < skeletal->alpha_group_count; g++ )
        TORIDRAW_FREE(skeletal->alpha_labels[g]);
    TORIDRAW_FREE(skeletal->alpha_labels);
    TORIDRAW_FREE(skeletal->alpha_label_counts);
    TORIDRAW_FREE(skeletal->alpha_values);
    TORIDRAW_FREE(skeletal->parents);
    TORIDRAW_FREE(skeletal->inverse_binds);
    TORIDRAW_FREE(skeletal);
}

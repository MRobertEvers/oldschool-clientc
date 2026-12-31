#include "engine/world_seq_source_toridraw.h"

#include "toridraw_animation.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <stddef.h>

void
WorldSeqSourceToriDraw_Bind(
    struct WorldSeqSourceToriDraw* source,
    struct ToriDraw_Scene* scene,
    struct CacheProvider* provider)
{
    assert(source);
    source->scene = scene;
    source->provider = provider;
}

struct ToriDraw_Animation*
WorldSeqSourceToriDraw_Animation(
    struct WorldSeqSourceToriDraw const* source,
    int seq_id)
{
    assert(source);
    if( !source->scene || seq_id < 0 )
        return NULL;
    return ToriDraw_SceneAnimationGet(source->scene, seq_id);
}

int
WorldSeqSourceToriDraw_TotalDuration(
    struct WorldSeqSourceToriDraw const* source,
    int seq_id)
{
    struct ToriDraw_Animation* anim;
    int total = 1;

    assert(source);
    anim = WorldSeqSourceToriDraw_Animation(source, seq_id);
    if( !anim || anim->frame_count <= 0 )
        return 1;
    /* Skeletal: one frame a cycle, done the cycle the frame reaches the count
     * (deob Statics.method5261, the maya branch's 0x1 that class52.method999
     * finishes on). No strict-`>` cycle to add -- see the header. */
    if( anim->is_skeletal )
        return anim->frame_count;
    for( int frame = 0; frame < anim->frame_count; frame++ )
    {
        int delay = 1;

        if( anim->frames && anim->frames[frame].delay > 0 )
            delay = anim->frames[frame].delay;
        total += delay;
    }
    return total > 0 ? total : 1;
}

/* One registered seq, as World's table holds it. A failed load registers a
 * placeholder with no frames; its row says so, and a spotanim that plays it
 * then resolves to nothing (World_SeqSpotanim). */
static void
world_seq_sync_row(
    struct World* world,
    int seq_id,
    struct ToriDraw_Animation const* anim)
{
    struct World_SeqInfo info = { 0 };
    int delays_stack[256];
    int* delays = delays_stack;

    info.frame_count = anim->frame_count > 0 ? anim->frame_count : 0;
    info.frame_step = anim->frame_step;
    info.max_loops = anim->max_loops > 0 ? anim->max_loops : 99;
    info.priority = anim->priority;
    info.duplicate_behavior = anim->duplicate_behavior;
    info.preanim_move = anim->preanim_move;
    info.postanim_move = anim->postanim_move;
    info.stretches = anim->stretches;
    info.sound_frames = anim->frame_sounds.count > 0 ? anim->frame_sounds.frame_indices : NULL;
    info.sound_frame_count = anim->frame_sounds.count > 0 ? anim->frame_sounds.count : 0;
    /* Skeletal seqs carry no per-frame lengths -- their curves are sampled
     * one tick per client cycle, so every frame is a single cycle long. */
    if( anim->frames && info.frame_count > 0 )
    {
        if( info.frame_count > (int)(sizeof(delays_stack) / sizeof(delays_stack[0])) )
        {
            delays = ToriMem_Calloc(ToriMem_Scene(), (size_t)info.frame_count, sizeof(*delays));
            assert(delays);
        }
        for( int f = 0; f < info.frame_count; f++ )
            delays[f] = anim->frames[f].delay > 0 ? anim->frames[f].delay : 1;
        info.frame_delays = delays;
    }
    World_SeqTableSet(world, seq_id, &info);
    if( delays != delays_stack )
        ToriMem_Free(ToriMem_Scene(), delays);
}

/* What a waiting spotanim plays, as far as can be said now: its seq once the
 * graphic can be drawn, WORLD_SPOTANIM_SEQ_NONE when it never will, -1 while
 * that is not known yet.
 *
 * "Drawn" includes the MODEL and a skeletal seq's matrices, because the app's combine will not run without it
 * (app_entity_spotanim_resident). Answering from the type alone let a warm seq
 * over a cold model play its frames out while nothing could be drawn. */
static int
world_seq_sync_spotanim(
    struct WorldSeqSourceToriDraw const* source,
    int spotanim_id)
{
    struct ToriRS_Spotanimtype* spot = CacheProvider_SpotanimtypeGet(source->provider, spotanim_id);
    struct ToriDraw_Animation* anim;

    if( !spot )
        return -1;
    if( spot->seq < 0 )
        return WORLD_SPOTANIM_SEQ_NONE;
    /* A failed load registers an empty placeholder; one still loading is not
     * registered at all. Only the first is final. */
    anim = WorldSeqSourceToriDraw_Animation(source, spot->seq);
    if( anim && anim->frame_count <= 0 )
        return WORLD_SPOTANIM_SEQ_NONE;
    if( spot->model >= 0 && !CacheProvider_ModelGet(source->provider, spot->model) )
        return -1;
    if( anim && anim->is_skeletal && !anim->skeletal )
        return -1;
    return spot->seq;
}

void
WorldSeqSourceToriDraw_Sync(
    struct WorldSeqSourceToriDraw const* source,
    struct World* world)
{
    int const* log;
    int log_count;
    int const* pending;
    int pending_count;

    assert(source);
    assert(world);
    assert(source->scene);

    log = ToriDraw_SceneAnimationLog(source->scene, &log_count);
    assert(world->seq_table.source_cursor <= log_count);
    for( int i = world->seq_table.source_cursor; i < log_count; i++ )
    {
        struct ToriDraw_Animation* anim = ToriDraw_SceneAnimationGet(source->scene, log[i]);

        assert(anim);
        world_seq_sync_row(world, log[i], anim);
    }
    world->seq_table.source_cursor = log_count;

    /* Answering one removes it from the list, so walk it from the end. */
    pending_count = World_SeqTableSpotanimPending(world, &pending);
    if( pending_count > 0 )
        assert(source->provider);
    for( int i = pending_count - 1; i >= 0; i-- )
    {
        int spotanim_id = pending[i];
        int seq = world_seq_sync_spotanim(source, spotanim_id);

        if( seq != -1 )
            World_SeqTableSetSpotanim(world, spotanim_id, seq);
        pending_count = World_SeqTableSpotanimPending(world, &pending);
    }
}

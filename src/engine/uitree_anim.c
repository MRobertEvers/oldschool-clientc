#include "uitree_anim.h"
#include "torirs_env.h"
#include "mem/torirs_mem.h"

#include "engine/cache_provider.h"
#include "toridraw_animation.h"
#include "toridraw_model.h"
#include "toridraw_model_transform.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "log/torirs_log.h"

struct WidgetModelPose
{
    struct ToriDraw_Model* model;
    uint64_t source_revision;
    int sequence;
    int frame;
};

static void
widget_pose_free(void* data)
{
    struct WidgetModelPose* pose = data;
    if( !pose ) return;
    if( pose->model ) ToriDraw_ModelFree(pose->model);
    ToriMem_Free(ToriMem_Ui(), pose);
}

struct ToriDraw_ModelHandle
UITreeAnim_ModelForDraw(struct ToriDraw_Scene* scene, struct UITreeModelRenderCache* cache,
                       int model_id, int sequence, int frame)
{
    assert(scene);
    assert(cache);
    struct ToriDraw_ModelHandle source = ToriDraw_SceneModelGet(scene, model_id);
    if( sequence < 0 || !ToriDraw_ModelKindIsFull(source.kind) || !source.u.model.model )
    {
        if( cache->release ) cache->release(cache->data);
        cache->data = NULL;
        cache->release = NULL;
        return source;
    }
    struct ToriDraw_Animation* animation = ToriDraw_SceneAnimationGet(scene, sequence);
    /*
     * Not registered: the sequence is still loading. Draw nothing until it
     * lands, rather than the bind pose. The welcome screen's model1 (the
     * archive guardian, seq 14746, skeletal) arrives in the same packet as
     * its sequence; its model is resident a tick before the sequence, and
     * drawing it then showed one frame of the guardian hanging limp, high in
     * its box. UITreeAnim_Advance returns non-zero on the tick the sequence
     * lands, which redraws the widget, now posed.
     *
     * What a player of the reference sees, reached a different way. The
     * deob's IfType model getter (class308.method7279) poses through
     * class371.method8570, which does return the unposed model
     * (method4808(true)) when the frameset (Statics.method2683) or skeleton
     * (method8563, Statics.method5169) is missing. But its archive read
     * (class532.method11882 -> class535.method11792) reads a group that is on
     * disk SYNCHRONOUSLY (ArchiveDisk class527.method11638, stored by
     * method11932) inside that same call, so with the cache on disk the
     * frames are there on the first draw and the unposed branch is only
     * reached for a group still to be fetched from the network. Our loads are
     * asynchronous and land a tick after the model, so drawing the unposed
     * model here would show it on every login; staying empty does not.
     *
     * DEVIATION, accepted by the owner 2026-12-02: the reference draws the
     * guardian posed in the welcome screen's first frame; here its box is
     * empty for a frame or two until the sequence lands. That is fine. Do not
     * "restore parity" by drawing the unposed model while loading.
     *
     * Registered but empty is the load task's "unavailable" sentinel: no
     * frames will ever come, so the rest pose is the only pose there is.
     */
    if( !animation || (animation->is_skeletal && !animation->skeletal) )
        return (struct ToriDraw_ModelHandle){ .kind = TORIDRAWMK_NONE };
    if( (!animation->base && !animation->skeletal) || animation->frame_count <= 0 ) return source;
    if( frame < 0 || frame >= animation->frame_count ) frame = 0;
    uint64_t revision = ToriDraw_SceneModelRevision(scene, model_id);
    struct WidgetModelPose* pose = cache->data;
    if( !pose || pose->source_revision != revision )
    {
        if( cache->release ) cache->release(cache->data);
        pose = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*pose));
        pose->model = ToriDraw_ModelCopy(source.u.model.model);
        if( !ToriDraw_ModelColdRead(pose->model)->original_vertices_x )
            ToriDraw_ModelCaptureOriginalVertices(pose->model);
        pose->source_revision = revision;
        pose->sequence = pose->frame = -1;
        cache->data = pose;
        cache->release = widget_pose_free;
    }
    if( pose->sequence != sequence || pose->frame != frame )
    {
        ToriDraw_ModelAnimateReset(pose->model);
        if( animation->skeletal )
        {
            const struct ToriDraw_ModelCold* skin = ToriDraw_ModelColdRead(pose->model);
            if( skin->animaya_vertex_count > 0 && skin->animaya_group_counts &&
                skin->animaya_groups && skin->animaya_scales )
                ToriDraw_ModelAnimateSkeletal(pose->model, animation->skeletal, frame);
        }
        else if( animation->frames && animation->frames[frame].length > 0 )
            ToriDraw_ModelAnimateFrame(pose->model, animation->base, &animation->frames[frame]);
        else
            ToriDraw_ModelSetBoundsCylinder(pose->model);
        pose->sequence = sequence;
        pose->frame = frame;
    }
    struct ToriDraw_ModelHandle result = {.kind=TORIDRAWMK_MODEL, .u.model.model=pose->model};
    return result;
}

int
UITreeAnim_RequestMissing(
    struct UITree* tree,
    struct ToriDraw_Scene* scene,
    struct Assets* assets)
{
    int requested = 0;
    int model_n;
    int mi;

    assert(tree);
    assert(scene);
    assert(assets);
    model_n = tree->models.count;
    for( mi = 0; mi < model_n; mi++ )
    {
        int32_t idx = tree->models.slots[mi];
        int c;
        int seq;
        struct ToriDraw_Animation* anim;
        assert(idx >= 0);
        assert((uint32_t)idx < tree->component_count);
        c = idx;
        if( UITree_CompFreed(tree, c) || UITree_CompType(tree, c) != UIELEM_RS_MODEL )
            continue;
        seq = UITree_CompCs1Active(tree, c) ? UITree_CompRsModel(tree, c)->active_anim_seq_id : UITree_CompRsModel(tree, c)->anim_seq_id;
        if( seq < 0 || (UITree_CompCs1Active(tree, c) ? UITree_CompRsModel(tree, c)->active_model_id : UITree_CompRsModel(tree, c)->gamecache_model_id) < 0 )
            continue;
        anim = ToriDraw_SceneAnimationGet(scene, seq);
        if( anim && anim->is_skeletal && anim->skeletal )
            ToriDraw_SceneSkeletalShown(scene, anim);
        if( anim && (!anim->is_skeletal || anim->skeletal) )
            continue;
        /* A skeletal one's matrices, once it is here itself. */
        if( anim )
        {
            (void)Assets_Want(assets, AssetKey_Make(ASSET_KIND_SKELETAL, seq, 0));
            requested++;
            continue;
        }
        /* Never a silent stop: the tracker this replaced recorded nothing
         * once it held 64 ids, and every later id was queued every tick. */
        (void)Assets_Want(assets, AssetKey_Make(ASSET_KIND_SEQUENCE, seq, 0));
        requested++;
    }
    return requested;
}

int
UITreeAnim_Advance(
    struct UITree* tree,
    struct ToriDraw_Scene* scene,
    int cycles)
{
    int applied = 0;
    int model_n;
    int mi;

    assert(tree);
    assert(scene);
    model_n = tree->models.count;
    for( mi = 0; mi < model_n; mi++ )
    {
        int32_t idx = tree->models.slots[mi];
        int c;
        int seq;
        int model_id;
        struct ToriDraw_Animation* anim;
        struct ToriDraw_ModelHandle hnd;
        assert(idx >= 0);
        assert((uint32_t)idx < tree->component_count);
        c = idx;
        if( UITree_CompFreed(tree, c) || UITree_CompType(tree, c) != UIELEM_RS_MODEL )
            continue;
        if( cycles > 0 &&
            (UITree_CompRsModel(tree, c)->rotate_x_speed != 0 || UITree_CompRsModel(tree, c)->rotate_y_speed != 0) )
        {
            int const xan =
                (UITree_CompRsModel(tree, c)->xan + UITree_CompRsModel(tree, c)->rotate_x_speed * cycles) & 2047;
            int const yan =
                (UITree_CompRsModel(tree, c)->yan + UITree_CompRsModel(tree, c)->rotate_y_speed * cycles) & 2047;
            (void)UITree_SetModelPoseAt(
                tree,
                idx,
                UITree_CompRsModel(tree, c)->x_offset,
                UITree_CompRsModel(tree, c)->y_offset,
                xan,
                yan,
                UITree_CompRsModel(tree, c)->zan,
                0);
            applied = 1;
        }
        seq = UITree_CompCs1Active(tree, c) ? UITree_CompRsModel(tree, c)->active_anim_seq_id : UITree_CompRsModel(tree, c)->anim_seq_id;
        model_id = UITree_CompCs1Active(tree, c) ? UITree_CompRsModel(tree, c)->active_model_id : UITree_CompRsModel(tree, c)->gamecache_model_id;
        if( seq < 0 || model_id < 0 )
            continue;

        anim = ToriDraw_SceneAnimationGet(scene, seq);
        /* Not registered: load still in flight — not drawn until it lands.
         * Registered but empty: the load task's unavailable sentinel — skip. */
        if( !anim || (!anim->base && !anim->is_skeletal) || anim->frame_count <= 0 )
        {
            /* Silent by default and per-component under TORIRS_ANIM_DEBUG: a
             * widget stuck in its rest pose looks identical whether its
             * sequence is still loading or decoded to nothing, and those two
             * want different fixes. */
            static int debug = -1;
            if( debug < 0 )
                debug = torirs_env_anim_debug() != NULL;
            if( debug )
                TORIRS_ERR("uitree_anim: com=0x%x seq=%d not posable (anim=%p base=%p frames=%d)\n",
                    UITree_CompComponentId(tree, c),
                    seq,
                    (void*)anim,
                    (void*)(anim ? anim->base : NULL),
                    anim ? anim->frame_count : -1);
            continue;
        }

        hnd = ToriDraw_SceneModelGet(scene, model_id);
        if( !ToriDraw_ModelKindIsFull(hnd.kind) || !hnd.u.model.model )
            continue;

        {
            int fr = UITree_CompRsModel(tree, c)->anim_frame;
            int cyc = UITree_CompRsModel(tree, c)->anim_frame_cycle + cycles;

            if( fr < 0 || fr >= anim->frame_count )
                fr = 0;

            /* Held nodes stay on anim_frame — the reference poses the design
             * preview once and only spins modelYAn afterwards. */
            if( UITree_CompRsModel(tree, c)->anim_hold )
            {
                cyc = 0;
            }
            else if( anim->is_skeletal )
            {
                int64_t next = (int64_t)fr + cycles;
                if( next >= anim->frame_count )
                {
                    int repeat = anim->frame_step > 0 && anim->frame_step <= anim->frame_count
                        ? anim->frame_step : anim->frame_count;
                    next = anim->frame_count - repeat + (next - anim->frame_count) % repeat;
                }
                fr = next < 0 ? 0 : (int)next;
                cyc = 0;
            }
            else
            {
                /* Advance frames while the accumulated cycles exceed the current
                 * frame's on-screen length. A non-positive delay is clamped to 1
                 * so the loop always terminates. */
                while( 1 )
                {
                    int delay = anim->frames[fr].delay;
                    if( delay <= 0 )
                        delay = 1;
                    if( cyc <= delay )
                        break;
                    cyc -= delay;
                    fr++;
                    if( fr >= anim->frame_count )
                    {
                        fr -= anim->frame_step;
                        if( fr < 0 || fr >= anim->frame_count )
                            fr = 0;
                    }
                }
            }

            (void)UITree_SetModelAnimationCursorAt(tree, idx, fr, cyc);
            /* Posing is per widget at draw translation. The registered model
             * remains an immutable asset shared by any number of widgets. A
             * skeletal one runs on while its matrices are not here, and is not
             * drawn (UITreeAnim_ModelForDraw). */
            applied |= !anim->is_skeletal || anim->skeletal != NULL;
        }
    }
    return applied;
}

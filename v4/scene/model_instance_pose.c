/*
 * A shared body in one entity's own pose. Of a posed model only the vertices are its own, and how
 * transparent its faces are when that can change; the faces, the colours, the bones and the pose
 * that the frames start from are the body's. (v3 has a whole copy for each entity.) So the body is
 * locked as long as it is shown.
 */
#include "engine/toridraw_element_anim.h"
#include "engine/world_builder/contour_ground.h"
#include "mem/torirs_mem.h"
#include "scene/scene_internal.h"
#include "toridraw_alloc.h"
#include "toridraw_animation.h"
#include "toridraw_model.h"
#include "toridraw_model_transform.h"

#include <assert.h>
#include <string.h>

/* ---- its model ---- */

static struct ToriDraw_Model const*
get_shared_model(
    struct Scene const* s,
    SceneId body)
{
    union SceneData const* const data = Scene_GetAsset(s, body);

    assert(data);
    assert(SceneSlot_GetById(s, body)->u.asset.kind == SCENE_MODEL);
    return ToriDraw_ModelRead(data->model);
}

static size_t
array_bytes(int count)
{
    size_t const bytes = (size_t)count * sizeof(vertexint_t);

    return (bytes + TORIDRAW_VERTEX_ARRAY_ALIGN - 1) & ~(size_t)(TORIDRAW_VERTEX_ARRAY_ALIGN - 1);
}

static size_t
alpha_bytes(struct ToriDraw_Model const* body)
{
    return (size_t)body->face_count * sizeof(alphaint_t);
}

static struct ToriDraw_Model*
new_posed_model(struct ToriDraw_Model const* body)
{
    size_t const vertices = array_bytes(body->vertex_count);
    size_t const alphas = body->face_alphas ? alpha_bytes(body) : 0;
    size_t const head = (sizeof(struct ToriDraw_Model) + TORIDRAW_VERTEX_ARRAY_ALIGN - 1) &
                        ~(size_t)(TORIDRAW_VERTEX_ARRAY_ALIGN - 1);
    uint8_t* const block = ToriMem_Alloc(ToriMem_Scene(), head + 3 * vertices + alphas);
    struct ToriDraw_Model* const model = (struct ToriDraw_Model*)block;

    assert(block);
    *model = *body;
    model->vertices_x = (vertexint_t*)(block + head);
    model->vertices_y = (vertexint_t*)(block + head + vertices);
    model->vertices_z = (vertexint_t*)(block + head + 2 * vertices);
    model->face_alphas = alphas ? (alphaint_t*)(block + head + 3 * vertices) : NULL;
    return model;
}

/* A frame that fades a body without any transparency has ToriDraw give the model some. */
static void
free_added_alphas(
    struct ToriDraw_Model* posed,
    struct ToriDraw_Model const* body)
{
    if( body->face_alphas || !posed->face_alphas )
        return;
    TORIDRAW_FREE(posed->face_alphas);
    posed->face_alphas = NULL;
}

static void
free_posed_model(
    struct ToriDraw_Model* posed,
    hsl16_t* colours,
    struct ToriDraw_Model const* body)
{
    ToriMem_Free(ToriMem_Scene(), colours);
    if( !posed )
        return;
    free_added_alphas(posed, body);
    ToriMem_Free(ToriMem_Scene(), posed);
}

static void
reset_to_rest_pose(
    struct ToriDraw_Model* posed,
    struct ToriDraw_Model const* body)
{
    size_t const bytes = (size_t)body->vertex_count * sizeof(vertexint_t);

    memcpy(posed->vertices_x, body->vertices_x, bytes);
    memcpy(posed->vertices_y, body->vertices_y, bytes);
    memcpy(posed->vertices_z, body->vertices_z, bytes);
    posed->bounds_cylinder = body->bounds_cylinder;
}

/* ---- tinted, and faded ---- */

static int
blend_channel(
    int from,
    int to,
    int weight)
{
    return to == -1 ? from : from + ((to - from) * weight >> 7);
}

/* The reference's class158.method5310. */
static hsl16_t
blend_colour(
    hsl16_t colour,
    struct SceneTint const* t)
{
    return (hsl16_t)(blend_channel(colour >> 10 & 0x3f, t->hue, t->weight) << 10 |
                     blend_channel(colour >> 7 & 0x7, t->saturation, t->weight) << 7 |
                     blend_channel(colour & 0x7f, t->lightness, t->weight));
}

/* `own`: three colours for each face. One with a texture keeps its own. */
static void
apply_tint(
    struct ToriDraw_Model* posed,
    hsl16_t* own,
    struct ToriDraw_Model const* body,
    struct SceneTint const* t)
{
    int const count = body->face_count;
    hsl16_t* const a = own;
    hsl16_t* const b = own + count;
    hsl16_t* const c = own + 2 * count;

    for( int i = 0; i < count; i++ )
    {
        a[i] = body->face_colors_a[i];
        b[i] = body->face_colors_b[i];
        c[i] = body->face_colors_c[i];
        if( (body->face_textures && body->face_textures[i] != -1) || c[i] == TORIDRAWHSL16_HIDDEN )
            continue;
        a[i] = blend_colour(a[i], t);
        if( c[i] == TORIDRAWHSL16_FLAT )
            continue;
        b[i] = blend_colour(b[i], t);
        c[i] = blend_colour(c[i], t);
        /* These two say something else than a colour. */
        if( c[i] == TORIDRAWHSL16_FLAT || c[i] == TORIDRAWHSL16_HIDDEN )
            c[i]--;
    }
    posed->face_colors_a = a;
    posed->face_colors_b = b;
    posed->face_colors_c = c;
}

static void
apply_fade(
    struct ToriDraw_Model* posed,
    int by)
{
    if( !posed->face_alphas )
        posed->face_alphas =
            TORIDRAW_CALLOC((size_t)posed->face_count, sizeof(*posed->face_alphas));
    assert(posed->face_alphas); /* goes with free_added_alphas */
    /* Model.method4912 */
    for( int i = 0; i < posed->face_count; i++ )
        if( posed->face_alphas[i] < 253 )
            posed->face_alphas[i] += (alphaint_t)(by * (253 - posed->face_alphas[i]) >> 8);
}

static void
update_colours(
    struct ModelInstancePose* shown,
    struct ToriDraw_Model const* body,
    struct ScenePose const* as)
{
    struct ToriDraw_Model* const posed = shown->posed;

    if( as->tint.weight > 0 && !shown->colours )
    {
        shown->colours = ToriMem_Alloc(
            ToriMem_Scene(), ((size_t)body->face_count * 3 + 1) * sizeof(*shown->colours));
        assert(shown->colours);
    }
    if( as->tint.weight > 0 )
        apply_tint(posed, shown->colours, body, &as->tint);
    else if( shown->colours )
    {
        posed->face_colors_a = body->face_colors_a;
        posed->face_colors_b = body->face_colors_b;
        posed->face_colors_c = body->face_colors_c;
        ToriMem_Free(ToriMem_Scene(), shown->colours);
        shown->colours = NULL;
    }
    if( as->fade > 0 )
        apply_fade(posed, as->fade);
}

/* Between the corners of its tile, which is not at the edge of the map: that was asked. */
static int
ground_height_at(
    struct SceneGround const* g,
    int16_t const* heights,
    int x,
    int z)
{
    int16_t const* const at = heights + (x >> 7) + (z >> 7) * g->size_x;
    int const east = x & 127;
    int const north = z & 127;
    int const near = (at[0] * (128 - east) + at[1] * east) >> 7;
    int const far = (at[g->size_x] * (128 - east) + at[g->size_x + 1] * east) >> 7;

    return (near * (128 - north) + far * north) >> 7;
}

/* world_contour_ground_element */
static void
contour_to_ground(
    struct ToriDraw_Model* posed,
    struct SceneGround const* g)
{
    bool const above =
        g->type == CONTOUR_GROUND_ABOVE_OFFSET || g->type == CONTOUR_GROUND_DUAL_LEVEL_BLEND;
    struct ContourGround contour;
    struct ContourGroundCommand next;

    if( (above && !g->above) || !contour_ground_init(
                                    &contour,
                                    g->type,
                                    g->param,
                                    g->size_x,
                                    g->size_z,
                                    above ? g->size_x : 0,
                                    above ? g->size_z : 0,
                                    posed->vertices_x,
                                    posed->vertices_y,
                                    posed->vertices_z,
                                    posed->vertex_count,
                                    posed->vertex_count,
                                    CONTOUR_VERTEX_INT16,
                                    g->x,
                                    g->z,
                                    g->y,
                                    0) )
        return;
    while( contour_ground_next(&contour, &next) )
        if( next.kind == CONTOUR_CMD_SET_Y )
            posed->vertices_y[next.vertex_index] = (vertexint_t)next.contour_y;
        else
            contour_ground_provide(
                &contour,
                ground_height_at(
                    g,
                    next.kind == CONTOUR_CMD_FETCH_HEIGHT ? g->heights : g->above,
                    next.draw_x,
                    next.draw_z));
    ToriDraw_ModelSetBoundsCylinder(posed);
}

/* ---- the sequences ---- */

/* NULL: it has none. `*coming`: not yet. */
static struct ToriDraw_Animation*
lock_sequence(
    struct Scene* s,
    struct ModelInstancePose* shown,
    int at,
    int id,
    bool* coming)
{
    struct SceneSlot const* slot;
    SceneId const before = shown->animations[at];

    if( id < 0 )
        id = 0;
    if( id != shown->sequences[at] )
    {
        shown->sequences[at] = id;
        shown->animations[at] = id ? Scene_LockAsset(s, SCENE_ANIMATION, id) : 0;
        if( before )
            Scene_UnlockAsset(s, before);
    }
    if( !id )
        return NULL;
    slot = SceneSlot_GetById(s, shown->animations[at]);
    if( slot->is_ready && ToriDraw_ElementAnimPlayable(slot->u.asset.data.animation) )
        return slot->u.asset.data.animation;
    *coming |= !slot->is_ready && slot->u.asset.load != LOAD_ENDED;
    return NULL;
}

/* Does the action leave room for the walk? A classic one names what the walk goes on moving; a
 * skeletal one needs a mask, and a walk on the same bones (app_world_apply_entity_anim_tracks). */
static bool
can_blend_walk(
    struct ToriDraw_Animation const* walk,
    struct ToriDraw_Animation const* action)
{
    if( action->skeletal )
        return action->maya_masks && walk->skeletal &&
               ToriDraw_SkeletalAnimSharesRig(action->skeletal, walk->skeletal);
    return action->walkmerge && walk->frames;
}

/* td_scene_element_apply_animation. False: this frame moves nothing. */
static bool
apply_animation_frame(
    struct ToriDraw_Model* posed,
    struct ToriDraw_Animation const* a,
    int frame,
    struct ToriDraw_Animation const* walk,
    int walk_frame)
{
    struct ToriDraw_ModelCold const* const bind = ToriDraw_ModelColdRead(posed);

    if( posed->vertex_count == 0 )
        return false;
    assert(bind->original_vertices_x && "a body that is posed has STEP_SET_REST_POSE");
    if( a->skeletal )
    {
        /* One that has no skin for these bones stands. */
        if( bind->animaya_vertex_count <= 0 )
            return false;
        if( walk )
            ToriDraw_ModelAnimateSkeletalMasked(
                posed, a->skeletal, frame, walk->skeletal, walk_frame, a->maya_masks);
        else
            ToriDraw_ModelAnimateSkeletal(posed, a->skeletal, frame);
        return true;
    }
    if( a->frames[frame].length <= 0 )
        return false;
    ToriDraw_ModelAnimateReset(posed);
    if( walk && walk->frames[walk_frame].length > 0 )
        ToriDraw_ModelAnimateFrameMasked(
            posed, a->base, &a->frames[frame], &walk->frames[walk_frame], a->walkmerge);
    else
        ToriDraw_ModelAnimateFrame(posed, a->base, &a->frames[frame]);
    return true;
}

static int
clamp_frame(
    struct ToriDraw_Animation const* a,
    int frame)
{
    return frame >= 0 && frame < a->frame_count ? frame : 0;
}

/* ---- */

void
ScenePosedModel_Free(
    struct Scene* s,
    SceneId body,
    struct ToriDraw_Model* posed,
    hsl16_t* colours)
{
    free_posed_model(posed, colours, get_shared_model(s, body));
    Scene_UnlockAsset(s, body);
}

void
ModelInstancePose_Free(
    struct Scene* s,
    struct ModelInstancePose* shown)
{
    assert(shown);
    if( shown->shared_model )
        ScenePosedModel_Free(s, shown->shared_model, shown->posed, shown->colours);
    for( int i = 0; i < 2; i++ )
        if( shown->animations[i] )
            Scene_UnlockAsset(s, shown->animations[i]);
    ToriMem_Free(ToriMem_Scene(), shown->merged);
    ToriMem_Free(ToriMem_Scene(), shown);
}

static SceneId
new_posed_instance(
    struct Scene* s,
    SceneId group)
{
    SceneId const id = ModelInstance_New(s, group);
    struct ModelInstancePose* const shown = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*shown));

    assert(shown);
    SceneSlot_GetById(s, id)->u.instance.is_shown = shown;
    return id;
}

struct ToriDraw_Model const*
Scene_ShowPosedModel(
    struct Scene* s,
    SceneId group,
    SceneId* thing,
    SceneId body,
    struct ScenePose const* pose,
    struct ToriDraw_Position const* place)
{
    struct ToriDraw_Model const* model = get_shared_model(s, body);
    struct ScenePose as = { .tint = pose->tint, .fade = pose->fade };
    bool coming = false;
    struct ModelInstancePose* shown;
    struct ToriDraw_Animation* action;
    struct ToriDraw_Animation* move;
    bool walks;
    SceneId old_body;
    struct ToriDraw_Model* old_posed;
    hsl16_t* old_colours;

    assert(thing);
    assert(pose);
    assert(place);
    if( !*thing )
        *thing = new_posed_instance(s, group);
    shown = SceneSlot_GetById(s, *thing)->u.instance.is_shown;
    assert(shown);
    action = lock_sequence(s, shown, 0, pose->action_sequence, &coming);
    move = lock_sequence(s, shown, 1, pose->base_sequence, &coming);
    walks = action && move && pose->base_is_walk && can_blend_walk(move, action);
    if( action )
    {
        as.action_sequence = pose->action_sequence;
        as.action_frame = clamp_frame(action, pose->action_frame);
    }
    if( move && (walks || !action) )
    {
        as.base_sequence = pose->base_sequence;
        as.base_frame = clamp_frame(move, pose->base_frame);
    }

    coming &= !action && !move;
    if( coming && !shown->shared_model )
        return NULL;
    if( coming ||
        (body == shown->shared_model && as.action_sequence == shown->pose.action_sequence &&
         as.base_sequence == shown->pose.base_sequence &&
         as.action_frame == shown->pose.action_frame && as.base_frame == shown->pose.base_frame &&
         as.fade == shown->pose.fade && memcmp(&as.tint, &shown->pose.tint, sizeof(as.tint)) == 0) )
        return ModelInstance_SetModel(s, *thing, NULL, place);

    old_body = shown->shared_model;
    old_posed = shown->posed;
    old_colours = shown->colours;
    if( body != old_body )
    {
        SceneSlot_GetById(s, body)->u.asset.locks++;
        shown->shared_model = body;
        shown->posed = NULL;
        shown->colours = NULL;
    }
    shown->pose = as;
    shown->pose_number = ++s->pose_count;
    if( action || move || pose->ground || as.fade > 0 || as.tint.weight > 0 )
    {
        struct ToriDraw_Model* const posed = shown->posed ? shown->posed : new_posed_model(model);

        shown->posed = posed;
        free_added_alphas(posed, model);
        if( model->face_alphas )
            memcpy(posed->face_alphas, model->face_alphas, alpha_bytes(model));
        if( !(action ? apply_animation_frame(
                           posed, action, as.action_frame, walks ? move : NULL, as.base_frame)
                     : move && apply_animation_frame(posed, move, as.base_frame, NULL, 0)) )
            reset_to_rest_pose(posed, model);
        if( pose->ground )
            contour_to_ground(posed, pose->ground);
        update_colours(shown, model, &as);
        model = posed;
    }
    (void)ModelInstance_SetModel(s, *thing, model, place);
    if( old_body && old_body != body )
        Scene_FreeWhenDrawn(
            s,
            (struct SceneDeferredFree){
                .shared_model = old_body, .posed = old_posed, .colours = old_colours });
    return model;
}

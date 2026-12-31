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
body_model(
    struct Scene const* s,
    SceneId body)
{
    union SceneData const* const data = Scene_Get(s, body);

    assert(data);
    assert(SceneSlot_Get(s, body)->u.asset.kind == SCENE_MODEL);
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
posed_new(struct ToriDraw_Model const* body)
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
drop_given_alphas(
    struct ToriDraw_Model* posed,
    struct ToriDraw_Model const* body)
{
    if( body->face_alphas || !posed->face_alphas )
        return;
    TORIDRAW_FREE(posed->face_alphas);
    posed->face_alphas = NULL;
}

static void
posed_free(
    struct ToriDraw_Model* posed,
    hsl16_t* colours,
    struct ToriDraw_Model const* body)
{
    ToriMem_Free(ToriMem_Scene(), colours);
    if( !posed )
        return;
    drop_given_alphas(posed, body);
    ToriMem_Free(ToriMem_Scene(), posed);
}

static void
stand(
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
toward(
    int from,
    int to,
    int weight)
{
    return to == -1 ? from : from + ((to - from) * weight >> 7);
}

/* The reference's class158.method5310. */
static hsl16_t
tinted(
    hsl16_t colour,
    struct SceneTint const* t)
{
    return (hsl16_t)(toward(colour >> 10 & 0x3f, t->hue, t->weight) << 10 |
                     toward(colour >> 7 & 0x7, t->saturation, t->weight) << 7 |
                     toward(colour & 0x7f, t->lightness, t->weight));
}

/* `own`: three colours for each face. One with a texture keeps its own. */
static void
tint(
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
        a[i] = tinted(a[i], t);
        if( c[i] == TORIDRAWHSL16_FLAT )
            continue;
        b[i] = tinted(b[i], t);
        c[i] = tinted(c[i], t);
        /* These two say something else than a colour. */
        if( c[i] == TORIDRAWHSL16_FLAT || c[i] == TORIDRAWHSL16_HIDDEN )
            c[i]--;
    }
    posed->face_colors_a = a;
    posed->face_colors_b = b;
    posed->face_colors_c = c;
}

static void
fade(
    struct ToriDraw_Model* posed,
    int by)
{
    if( !posed->face_alphas )
        posed->face_alphas =
            TORIDRAW_CALLOC((size_t)posed->face_count, sizeof(*posed->face_alphas));
    assert(posed->face_alphas); /* goes with drop_given_alphas */
    /* Model.method4912 */
    for( int i = 0; i < posed->face_count; i++ )
        if( posed->face_alphas[i] < 253 )
            posed->face_alphas[i] += (alphaint_t)(by * (253 - posed->face_alphas[i]) >> 8);
}

static void
colour(
    struct SceneShown* shown,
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
        tint(posed, shown->colours, body, &as->tint);
    else if( shown->colours )
    {
        posed->face_colors_a = body->face_colors_a;
        posed->face_colors_b = body->face_colors_b;
        posed->face_colors_c = body->face_colors_c;
        ToriMem_Free(ToriMem_Scene(), shown->colours);
        shown->colours = NULL;
    }
    if( as->fade > 0 )
        fade(posed, as->fade);
}

/* Between the corners of its tile, which is not at the edge of the map: that was asked. */
static int
height_at(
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
follow_ground(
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
                height_at(
                    g,
                    next.kind == CONTOUR_CMD_FETCH_HEIGHT ? g->heights : g->above,
                    next.draw_x,
                    next.draw_z));
    ToriDraw_ModelSetBoundsCylinder(posed);
}

/* ---- the sequences ---- */

/* NULL: it has none. `*coming`: not yet. */
static struct ToriDraw_Animation*
sequence(
    struct Scene* s,
    struct SceneShown* shown,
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
        shown->animations[at] = id ? Scene_Lock(s, SCENE_ANIMATION, id) : 0;
        if( before )
            Scene_Unlock(s, before);
    }
    if( !id )
        return NULL;
    slot = SceneSlot_Get(s, shown->animations[at]);
    if( slot->up && ToriDraw_ElementAnimPlayable(slot->u.asset.data.animation) )
        return slot->u.asset.data.animation;
    *coming |= !slot->up && slot->u.asset.load != LOAD_ENDED;
    return NULL;
}

/* Does the action leave room for the walk? A classic one names what the walk goes on moving; a
 * skeletal one needs a mask, and a walk on the same bones (app_world_apply_entity_anim_tracks). */
static bool
goes_under(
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
play(
    struct ToriDraw_Model* posed,
    struct ToriDraw_Animation const* a,
    int frame,
    struct ToriDraw_Animation const* walk,
    int walk_frame)
{
    struct ToriDraw_ModelCold const* const bind = ToriDraw_ModelColdRead(posed);

    if( posed->vertex_count == 0 )
        return false;
    assert(bind->original_vertices_x && "a body that is posed has STEP_REST");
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
frame_of(
    struct ToriDraw_Animation const* a,
    int frame)
{
    return frame >= 0 && frame < a->frame_count ? frame : 0;
}

/* ---- */

void
ScenePosed_Free(
    struct Scene* s,
    SceneId body,
    struct ToriDraw_Model* posed,
    hsl16_t* colours)
{
    posed_free(posed, colours, body_model(s, body));
    Scene_Unlock(s, body);
}

void
SceneShown_Free(
    struct Scene* s,
    struct SceneShown* shown)
{
    assert(shown);
    if( shown->body )
        ScenePosed_Free(s, shown->body, shown->posed, shown->colours);
    for( int i = 0; i < 2; i++ )
        if( shown->animations[i] )
            Scene_Unlock(s, shown->animations[i]);
    ToriMem_Free(ToriMem_Scene(), shown);
}

static SceneId
thing_new(
    struct Scene* s,
    SceneId group)
{
    SceneId const id = SceneThing_New(s, group);
    struct SceneShown* const shown = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*shown));

    assert(shown);
    SceneSlot_Get(s, id)->u.thing.shown = shown;
    return id;
}

struct ToriDraw_Model const*
Scene_ShowBody(
    struct Scene* s,
    SceneId group,
    SceneId* thing,
    SceneId body,
    struct ScenePose const* pose,
    struct ToriDraw_Position const* place)
{
    struct ToriDraw_Model const* model = body_model(s, body);
    struct ScenePose as = { .tint = pose->tint, .fade = pose->fade };
    bool coming = false;
    struct SceneShown* shown;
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
        *thing = thing_new(s, group);
    shown = SceneSlot_Get(s, *thing)->u.thing.shown;
    assert(shown);
    action = sequence(s, shown, 0, pose->action, &coming);
    move = sequence(s, shown, 1, pose->move, &coming);
    walks = action && move && pose->walks && goes_under(move, action);
    if( action )
    {
        as.action = pose->action;
        as.action_frame = frame_of(action, pose->action_frame);
    }
    if( move && (walks || !action) )
    {
        as.move = pose->move;
        as.move_frame = frame_of(move, pose->move_frame);
    }

    coming &= !action && !move;
    if( coming && !shown->body )
        return NULL;
    if( coming ||
        (body == shown->body && as.action == shown->as.action && as.move == shown->as.move &&
         as.action_frame == shown->as.action_frame && as.move_frame == shown->as.move_frame &&
         as.fade == shown->as.fade && memcmp(&as.tint, &shown->as.tint, sizeof(as.tint)) == 0) )
        return SceneThing_Show(s, *thing, NULL, place);

    old_body = shown->body;
    old_posed = shown->posed;
    old_colours = shown->colours;
    if( body != old_body )
    {
        SceneSlot_Get(s, body)->u.asset.locks++;
        shown->body = body;
        shown->posed = NULL;
        shown->colours = NULL;
    }
    shown->as = as;
    if( action || move || pose->ground || as.fade > 0 || as.tint.weight > 0 )
    {
        struct ToriDraw_Model* const posed = shown->posed ? shown->posed : posed_new(model);

        shown->posed = posed;
        drop_given_alphas(posed, model);
        if( model->face_alphas )
            memcpy(posed->face_alphas, model->face_alphas, alpha_bytes(model));
        if( !(action ? play(posed, action, as.action_frame, walks ? move : NULL, as.move_frame)
                     : move && play(posed, move, as.move_frame, NULL, 0)) )
            stand(posed, model);
        if( pose->ground )
            follow_ground(posed, pose->ground);
        colour(shown, model, &as);
        model = posed;
    }
    (void)SceneThing_Show(s, *thing, model, place);
    if( old_body && old_body != body )
        Scene_LetGo(
            s, (struct SceneGone){ .body = old_body, .posed = old_posed, .colours = old_colours });
    return model;
}

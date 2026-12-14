/*
 * "OpenGL (Post-TFA OSRS)", --opengl3-os241tfa: the rev-241 client's world
 * pass (platform_sdl2_renderer_gl3zb.h, GL3ZB_Rev241*) over the Post-TFA
 * vertices (opengl3/opengl3_os241tfa_vertex.h): a 16-byte COMMON vertex for a
 * face whose texture lies in its own plane, which keeps its baked texcoord,
 * and a 32-byte PROJECTOR vertex for the rest, which carries the face's
 * texture projector so the program (shaders/vertex_os241tfa.glsl,
 * fragment_os241tfa.glsl) finds the texel along the eye ray as the client
 * does [class171.method5476] -- the Ocellus void's starfield, and ordinary
 * foliage and roofs that share one mapping across a curved mesh. The model
 * groups take the projector vertex for every face.
 *
 * The routing, the per-model answer for a shared loc model, the writers and
 * the run placement are the WebGL2/GLES3 Post-TFA renderer's
 * (trspk_toridraw_face_needs_projector, trspk_os241_write_*_vertex,
 * trspk_os241_place_projector_run). Its own frame, dispatch and bake chain;
 * the chain's steps are the ones the os1 chain is made of
 * (platform_sdl2_renderer_gl3_internal.h). docs/toridraw_rszbuffer.md.
 */

#include "platform/platform_sdl2_renderer_gl3_internal.h"
#include "platform/platform_sdl2_renderer_gl3zb.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

/* A baked face, ready to write in either vertex: its corners and colours, and
 * the word beside its position (bias and atlas cell). */
struct GL3Os241Face
{
    struct TRSPK_ToriDrawBakeFaceVerts verts;
    int16_t word;
};

static inline uint32_t
gl3_os241_rgba(uint32_t argb)
{
    return (argb & 0xff00ff00u) | ((argb >> 16) & 0xffu) | ((argb & 0xffu) << 16);
}

/*
 * One face of a pose: baked, its texture made resident and its cell named
 * (the slot even when the texture has not landed: the slot table shows it
 * when it does), its triangle's draw config set, its depth bias. False: the
 * face has nothing to bake.
 */
static bool
gl3_os241_bake_face(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriDraw_ModelHandle model_handle,
    uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement,
    struct TRSPK_Triangles* triangles,
    uint32_t base,
    struct GL3Os241Face* out)
{
    int bias = 0;
    if( !trspk_toridraw_bake_face_handle(
            model_handle, face_index, placement, NULL, true, TRSPK_BAKE_COLOR_ARGB, &out->verts) )
        return false;
    trspk_triangles_set(triangles, (base / 3u) + face_index, TRSPK_TRIANGLES_ATLAS);
    /* The rev-241 depth buffer keys a face at its camera depth less twice
     * this [class174.field2408]: a floor glow or a sword's shadow authored on
     * the ground wins the floor by it. */
    if( ToriDraw_ModelKindIsFull(model_handle.kind) && model_handle.u.model.model->face_z_offsets )
        bias = model_handle.u.model.model->face_z_offsets[face_index];
    out->word = trspk_gl3_os241_bias_cell(bias, gl3_texture_cell(renderer, out->verts.tex_id));
    return true;
}

/* A face's three PROJECTOR vertices from `first`. */
static void
gl3_os241_write_projector_face(
    struct TRSPK_VertexES3Os241TfaProjector* first,
    const struct GL3Os241Face* face,
    const float* projector)
{
    const struct TRSPK_ToriDrawBakeFaceVerts* v = &face->verts;
    trspk_os241_write_projector_vertex(
        &first[0], v->wx_a, v->wy_a, v->wz_a, gl3_os241_rgba(v->argb_a), face->word, projector);
    trspk_os241_write_projector_vertex(
        &first[1], v->wx_b, v->wy_b, v->wz_b, gl3_os241_rgba(v->argb_b), face->word, projector);
    trspk_os241_write_projector_vertex(
        &first[2], v->wx_c, v->wy_c, v->wz_c, gl3_os241_rgba(v->argb_c), face->word, projector);
}

/* ---- the bake chain: the os241tfa vertices ---------------------------------- */

/*
 * One pose into a MODEL GROUP (`vbo` in the projector vertex) at `base`:
 * three projector vertices per face, every textured face with its projector
 * -- the eye-ray lookup every textured model face had before the common
 * vertex. A face the bake skips keeps whatever its triplet held, as the os1
 * bake leaves it.
 */
static void
gl3_os241_bake_pose(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t base,
    struct ToriDraw_ModelHandle model_handle,
    const struct ToriDraw_Position* world_position)
{
    const uint32_t tri_count = (uint32_t)trspk_toridraw_face_count(model_handle);
    struct TRSPK_WorldPlacement placement;
    assert(renderer->scene);
    assert(vbo);
    assert(triangles);
    assert(vbo->format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA_PROJECTOR);

    trspk_toridraw_placement_init(&placement, world_position);
    for( uint32_t face_index = 0; face_index < tri_count; face_index++ )
    {
        struct GL3Os241Face face;
        float projector[9];
        if( !gl3_os241_bake_face(renderer, model_handle, face_index, &placement, triangles, base, &face) )
            continue;
        gl3_os241_write_projector_face(
            TRSPK_VBO_AT(vbo, struct TRSPK_VertexES3Os241TfaProjector, base + face_index * 3u), &face,
            trspk_toridraw_os241_face_projector(model_handle, face_index, &placement, &face.verts, projector));
    }
    trspk_vbo_mark_dirty_range(vbo, base, tri_count * 3u);
}

/*
 * A WORLD RECORD into its build (`vbo` in the common vertex) at `base`: three
 * common vertices per face, except a face whose texture lies off its own
 * plane (trspk_toridraw_face_needs_projector), whose triplet there is
 * degenerate (corner A three times: never indexed) and whose three projector
 * vertices are appended after the record, in face order, in the same buffer
 * (trspk_os241_place_projector_run). A straight append: no lookup, no dedup.
 * `out` (the record's pose entry) is told where they went; a record baked
 * again into its entry takes its old run when the count is the same.
 */
static void
gl3_os241_bake_record(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t base,
    struct ToriDraw_ModelHandle model_handle,
    const struct ToriDraw_Position* world_position,
    struct GL3WorldProjector* out)
{
    const uint32_t face_count = (uint32_t)trspk_toridraw_face_count(model_handle);
    struct TRSPK_WorldPlacement placement;
    uint16_t* rank = NULL;
    uint32_t projector_faces = 0u;
    uint32_t slot;
    assert(renderer->scene);
    assert(vbo);
    assert(triangles);
    assert(out);
    assert(vbo->format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA);

    trspk_toridraw_placement_init(&placement, world_position);
    for( uint32_t face_index = 0u; face_index < face_count; face_index++ )
    {
        struct GL3Os241Face face;
        const struct TRSPK_ToriDrawBakeFaceVerts* v = &face.verts;
        uint32_t const vertex = base + face_index * 3u;
        if( !gl3_os241_bake_face(renderer, model_handle, face_index, &placement, triangles, base, &face) )
            continue;
        if( v->tex_id >= 0 && trspk_toridraw_face_needs_projector(model_handle, face_index, &placement) )
        {
            if( !rank )
            {
                rank = (uint16_t*)ToriMem_Alloc(ToriMem_Renderer(), (size_t)face_count * sizeof(*rank));
                assert(rank);
                memset(rank, 0xFF, (size_t)face_count * sizeof(*rank));
            }
            rank[face_index] = (uint16_t)projector_faces++;
            for( uint32_t corner = 0u; corner < 3u; corner++ )
                trspk_os241_write_common_vertex(TRSPK_VBO_AT(vbo, struct TRSPK_VertexES3Os241Tfa, vertex + corner),
                    v->wx_a, v->wy_a, v->wz_a, gl3_os241_rgba(v->argb_a), 0.5f, 0.5f, face.word);
            continue;
        }
        trspk_os241_write_common_vertex(TRSPK_VBO_AT(vbo, struct TRSPK_VertexES3Os241Tfa, vertex), v->wx_a,
            v->wy_a, v->wz_a, gl3_os241_rgba(v->argb_a), v->uv.u1, v->uv.v1, face.word);
        trspk_os241_write_common_vertex(TRSPK_VBO_AT(vbo, struct TRSPK_VertexES3Os241Tfa, vertex + 1u), v->wx_b,
            v->wy_b, v->wz_b, gl3_os241_rgba(v->argb_b), v->uv.u2, v->uv.v2, face.word);
        trspk_os241_write_common_vertex(TRSPK_VBO_AT(vbo, struct TRSPK_VertexES3Os241Tfa, vertex + 2u), v->wx_c,
            v->wy_c, v->wz_c, gl3_os241_rgba(v->argb_c), v->uv.u3, v->uv.v3, face.word);
    }
    trspk_vbo_mark_dirty_range(vbo, base, face_count * 3u);
    renderer->os241_common_faces += (uint64_t)(face_count - projector_faces);
    ToriMem_Free(ToriMem_Renderer(), out->rank);
    out->rank = NULL;
    if( projector_faces == 0u )
    {
        out->faces = 0u;
        out->first = 0u;
        return;
    }

    if( out->faces == projector_faces )
    {
        slot = out->first * TRSPK_ES3_OS241_PROJECTOR_SLOTS;
        trspk_vbo_materialize(vbo, slot, projector_faces * 3u * TRSPK_ES3_OS241_PROJECTOR_SLOTS);
    }
    else
        slot = trspk_os241_place_projector_run(vbo, projector_faces);
    for( uint32_t face_index = 0u; face_index < face_count; face_index++ )
    {
        struct GL3Os241Face face;
        float projector[9];
        if( rank[face_index] == GL3_PROJECTOR_RANK_NONE )
            continue;
        if( !gl3_os241_bake_face(renderer, model_handle, face_index, &placement, triangles, base, &face) )
            continue;
        gl3_os241_write_projector_face(
            (struct TRSPK_VertexES3Os241TfaProjector*)trspk_vbo_at(
                vbo, slot + (uint32_t)rank[face_index] * 3u * TRSPK_ES3_OS241_PROJECTOR_SLOTS),
            &face, trspk_toridraw_os241_face_projector(model_handle, face_index, &placement, &face.verts, projector));
    }
    trspk_vbo_mark_dirty_range(vbo, slot, projector_faces * 3u * TRSPK_ES3_OS241_PROJECTOR_SLOTS);
    renderer->os241_projector_faces += projector_faces;
    out->first = slot / TRSPK_ES3_OS241_PROJECTOR_SLOTS;
    out->faces = projector_faces;
    out->rank = rank;
}

static void
gl3_os241_world_record_bake(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct TRSPK_WorldSlot* w,
    int r)
{
    struct TRSPK_WorldRecord const* record = &w->records[r];
    struct TRSPK_Batch32Reservation reservation;
    const struct TRSPK_Batch32Entry* entry;
    trspk_world_record_take(w, r, &reservation);
    entry = trspk_batch32_find_entry(w->batch, record->element_id, record->anim_index, record->pose_id);
    assert(entry);
    gl3_os241_bake_record(renderer, reservation.vbo, reservation.triangles, reservation.vertex_base,
        record->model, &record->world_position,
        gl3_world_projector_slot(gl3_world_group_of(renderer, w),
            (uint32_t)(entry - trspk_batch32_get_entry(w->batch, 0u))));
    gl3_world_record_count(renderer, record->model);
}

/*
 * A ZONE's record (core/trspk_zone.h): baked in the common vertex at its
 * zone-local position into the zone's scratch, its projector run (if any)
 * appended after it there (trspk_os241_place_projector_run). The run is the
 * zone's: read through the zone's projector binding, at its slot / 2 from the
 * buffer's start (a projector vertex is two common slots). A zone is baked
 * whole and once, so the record's old run is never taken again: it is
 * forgotten first (a GPU loss bakes the zone afresh, into a fresh scratch).
 */
static void
gl3_os241_zone_record_bake(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base)
{
    struct TRSPK_ZoneRecord const* baking;
    struct GL3WorldProjector* projector;
    assert(renderer);
    (void)zone;
    baking = trspk_zone_record(renderer->bake.zones, record);
    projector = gl3_zone_projector_slot(renderer, record);
    ToriMem_Free(ToriMem_Renderer(), projector->rank);
    memset(projector, 0, sizeof(*projector));
    gl3_os241_bake_record(renderer, vbo, triangles, vertex_base, baking->model, &baking->position, projector);
    gl3_world_record_count(renderer, baking->model);
}

static uint32_t
gl3_os241_bake_into_arena(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3ModelGroup* g,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle model_handle,
    const struct ToriDraw_Position* world_position,
    bool update_pose_table)
{
    uint32_t const base = gl3_arena_reserve(
        g, element_id, anim_index, pose_id, trspk_toridraw_face_count(model_handle),
        update_pose_table);
    if( base == UINT32_MAX )
        return UINT32_MAX;
    gl3_os241_bake_pose(renderer, g->vbo_cpu, &g->triangles, base, model_handle, world_position);
    gl3_arena_commit(renderer, element_id, anim_index, pose_id, base, update_pose_table);
    return base;
}

static void
gl3_os241_bake_track_pose(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int element_id,
    int anim_index,
    int frame,
    struct ToriDraw_Model* source,
    struct ToriDraw_Animation* animation,
    const struct ToriDraw_Position* world_position)
{
    struct ToriDraw_Model* baked = gl3_track_pose_copy(source, animation, frame);
    struct ToriDraw_ModelHandle baked_handle = {
        .kind = TORIDRAWMK_MODEL,
        .u.model.model = baked,
    };
    gl3_os241_bake_into_arena(renderer, &renderer->groups[TRSPK_VBO_GROUP_STATIC],
        element_id, anim_index, frame, baked_handle, world_position, true);
    ToriDraw_ModelFree(baked);
}

static uint32_t
gl3_os241_bake_dynamic(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3ModelGroup* g,
    struct ToriRS_RenderCommand_Model const* mcmd,
    int anim_index,
    int pose_id)
{
    struct TRSPK_PoseKey key;
    bool keyed;
    uint32_t vertex_base = gl3_dynamic_reuse(renderer, g, mcmd, anim_index, pose_id, &key, &keyed);
    if( vertex_base != UINT32_MAX )
        return vertex_base;
    vertex_base = gl3_os241_bake_into_arena(
        renderer, g, mcmd->element_id, anim_index, pose_id, mcmd->model, &mcmd->world_position, false);
    gl3_dynamic_keep(renderer, g, mcmd, &key, keyed, vertex_base);
    return vertex_base;
}

/* As gl3_model_vertices_os1, baking this renderer's vertex. */
static bool
gl3_os241_model_vertices(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand_Model const* mcmd,
    int anim_index,
    int pose_id,
    uint32_t* out_group,
    uint32_t* out_vertex_base,
    const struct GL3WorldProjector** out_projector)
{
    const struct TRSPK_Batch32Entry* world_pose;
    *out_projector = NULL;
    if( mcmd->dynamic )
    {
        *out_group = TRSPK_VBO_GROUP_DYNAMIC;
        *out_vertex_base = gl3_os241_bake_dynamic(
            renderer, &renderer->groups[TRSPK_VBO_GROUP_DYNAMIC], mcmd, anim_index, pose_id);
        return *out_vertex_base != UINT32_MAX;
    }
    /* A pose the drawn build holds but has not baked and uploaded yet is not
     * drawn this frame (core/trspk_bake.h). */
    if( trspk_bake_hold(&renderer->bake, mcmd->element_id, anim_index, pose_id) )
        return false;
    /* A zone's record (core/trspk_zone.h): drawn from its zone's buffer, its
     * projector faces from the same buffer's projector view. */
    {
        int record;
        if( gl3_zone_place(renderer, mcmd->element_id, anim_index, pose_id, trspk_toridraw_face_count(mcmd->model),
                out_group, out_vertex_base, &record) )
        {
            *out_projector = gl3_zone_projector_of(renderer, record);
            if( renderer->dbg_timing.on )
                renderer->dbg_timing.world_hits++;
            return true;
        }
    }
    world_pose = gl3_world_pose_entry(renderer, mcmd, anim_index, pose_id);
    if( world_pose )
    {
        *out_group = TRSPK_VBO_GROUP_WORLD;
        *out_vertex_base = world_pose->vertex_base;
        *out_projector = gl3_world_projector_of(renderer, world_pose);
        if( renderer->dbg_timing.on )
            renderer->dbg_timing.world_hits++;
        return true;
    }
    *out_group = TRSPK_VBO_GROUP_STATIC;
    if( trspk_pose_table_get(&renderer->poses, mcmd->element_id, anim_index, pose_id, out_vertex_base) )
        return true;
    {
        uint64_t const t0 = GL3_TICKS(renderer);
        const struct TRSPK_AnimTrack* track = gl3_static_track(renderer, mcmd, anim_index, pose_id);
        if( track )
            gl3_os241_bake_track_pose(renderer, track->announced_id, anim_index, pose_id,
                mcmd->model.u.model.model, mcmd->animation, &track->world_position);
        else
            gl3_os241_bake_into_arena(renderer, &renderer->groups[TRSPK_VBO_GROUP_STATIC],
                mcmd->element_id, anim_index, pose_id, mcmd->model, &mcmd->world_position, true);
        gl3_lazy_bake_timed(renderer, mcmd, t0);
    }
    return trspk_pose_table_get(&renderer->poses, mcmd->element_id, anim_index, pose_id, out_vertex_base);
}

static void
gl3_os241_model_load(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    int const element_id = command->u.model_load.element_id;
    assert(command->kind == TORIRSRC_MODEL_LOAD);
    gl3_model_load_forget(renderer, element_id);
    gl3_os241_bake_into_arena(renderer, &renderer->groups[TRSPK_VBO_GROUP_STATIC],
        element_id, 0, 0, command->u.model_load.model, &command->u.model_load.world_position,
        true);
}

/* ---- the world pass ----------------------------------------------------------- */

static void
gl3_os241_model_draw(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    struct ToriRS_RenderCommand_Model const* mcmd = &command->u.model;
    int face_count;
    int anim_index;
    int pose_id;
    uint32_t group;
    uint32_t vertex_base;
    const struct GL3WorldProjector* projector;
    bool projected;
    if( !gl3_model_draw_begin(renderer, command) )
        return;
    if( !gl3_model_cull_depth(renderer, mcmd, &projected) )
        return;
    if( mcmd->pick_only )
        return;
    face_count = trspk_toridraw_face_count(mcmd->model);
    if( face_count <= 0 )
        return;
    gl3_model_pose_ids(mcmd, &anim_index, &pose_id);
    if( !gl3_os241_model_vertices(renderer, mcmd, anim_index, pose_id, &group, &vertex_base, &projector) )
        return;
    GL3ZB_SubmitModelRev241(
        renderer, mcmd, renderer->scene, group, vertex_base, face_count, projected, projector);
}

static void
gl3_os241_dispatch(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    switch( command->kind )
    {
    case TORIRSRC_BEGIN_3D:
        GL3ZB_Rev241Begin3D(renderer, command);
        break;
    case TORIRSRC_END_3D:
        GL3ZB_Rev241End3D(renderer);
        break;
    case TORIRSRC_DRAW_MODEL:
        gl3_os241_model_draw(renderer, command);
        break;
    case TORIRSRC_MODEL_LOAD:
        gl3_os241_model_load(renderer, command);
        break;
    default:
        gl3_dispatch(renderer, command);
        break;
    }
}

/* ---- the handle ----------------------------------------------------------------- */

struct ToriPlatformSDL2_Renderer_GL3*
ToriPlatformSDL2_Renderer_GL3_NewOs241Tfa(
    int width,
    int height)
{
    struct ToriPlatformSDL2_Renderer_GL3* gl3 =
        gl3_renderer_new(width, height, TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA);
    /* Its zones' records and its retained models in this renderer's vertex
     * (core/trspk_zone.h; gl3_dispatch's MODEL_LOAD, which a held frame's
     * commands reach through ToriPlatformSDL2_Renderer_GL3_Execute). */
    if( gl3 )
    {
        gl3->zone_record_bake = gl3_os241_zone_record_bake;
        gl3->model_load = gl3_os241_model_load;
    }
    return gl3;
}

bool
ToriPlatformSDL2_Renderer_GL3_Os241TfaInit(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    ToriPlatform_GLWindow* window,
    struct ToriDraw_Scene* scene)
{
    assert(gl3);
    assert(gl3->vertex_format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA);
    return gl3_init(
        gl3, window, scene, true, trspk_opengl3_os241tfa_vertex_shader,
        trspk_opengl3_os241tfa_fragment_shader);
}

void
ToriPlatformSDL2_Renderer_GL3_Os241TfaRenderFrame(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    struct ToriRS_Frame* frame)
{
    struct GL3FrameState state;
    struct ToriRS_RenderCommand command;
    gl3_frame_begin(gl3, frame, &state);
    while( ToriRS_FrameNextCommand(frame, &command) )
    {
        gl3_os241_dispatch(gl3, &command);
        gl3_frame_command_timed(gl3, &state, &command);
    }
    gl3_frame_present(gl3, frame, &state);
    gl3_world_prefill(gl3, &state, gl3_os241_world_record_bake);
    gl3_frame_finish(gl3, &state);
}

/**
 * The painter's-algorithm renderer for OpenGL ES 2.0 -- a WHOLE renderer, not a
 * hook layer.
 *
 * The legacy RS ordering: no depth buffer at all. Every model's faces are
 * sorted back-to-front on the CPU by ToriDraw_RenderModel2SortFaces and drawn
 * in that order, and correctness lives entirely in the submission order.
 *
 * This file owns its own frame: the GL context it asks for (no depth bits),
 * begin_3d, draw_model, end_3d, the draw sequence's issue loop, the command
 * dispatch and the frame lifecycle. It COMPOSES those out of platform_androidarmv7_renderer_opengles2_core.c,
 * which is a toolkit: the scene walk, the bake, the arenas, the streams, the
 * uploads, the shaders and the state cache, with no test anywhere in it for
 * which world path is running. platform_androidarmv7_renderer_opengles2_zbuffer.c is the depth-tested peer, written the
 * same way; neither calls the other.
 *
 * That separation is not tidiness. A shared core that branched on ::zbuffer
 * is what made the ES3 family 27% slower than this one -- five of the
 * optimisations below were gated behind a lever that defaulted off there --
 * and it is what hid the ES3 flicker. One file serving two renderers is how
 * both stayed invisible.
 *
 * HOW IT DRAWS THE STATIC WORLD WITH 16-BIT INDICES
 *
 * An OpenGL ES 2.0 element index is 16 bits, so it reaches 65,536 vertices
 * from wherever the attributes are bound. The world build is baked in pages
 * of that size (Batch16), one page a chunk of its side's buffer, and a pose
 * never crosses one: so a pose is indexed WHERE IT WAS BAKED, from its page's
 * start, and consecutive poses of one page are one draw. Painter order hops
 * between pages, and each hop re-points the attributes and starts a draw.
 *
 * It used to copy instead: a resident ring each drawn model was copied into
 * (dead since 2026-11-12: its serials were never allocated again) and a
 * gather of every sorted face's 84 bytes (28-byte vertices then) from the build's CPU copy into a
 * per-frame stream -- which made the CPU copy of the whole world something
 * read every frame. Drawing from the pages lets the build keep no CPU copy
 * (trspk_bake.h, NO CPU COPY; logs/taskq/world_cpu_copy/NOTES.md).
 *
 * What still goes through the per-frame stream: an actor (its pose is this
 * frame's, baked straight into the stream in sorted face order, an array
 * draw), and a pose of the static arena (animated and changed locs), whose
 * sorted faces are gathered from the arena's CPU copy.
 */

#include "es2/es2_core.h"

#include "core/trspk_math.h"
#include "engine/boot_bar.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "painters/painters.h"
#include "platform/platform_window.h"
#include "platform/platform_androidarmv7_renderer_opengles2_placement.h"
#include "es2/es2_indices.h"
#include "impl/projection/projection.scalar_reference.h"
#include "toridraw.h"
#include "toridraw_element_id.h"
#include "toridraw_math.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* es2p_draw_model rebakes a missing animation through the load path. */
static void
es2p_animation_load(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_AnimLoad* command);

/* ...and bakes a pose the drawn build has not baked yet through this. */
static void
es2p_world_record_bake(
    struct TRSPK_Renderer_ES2* renderer,
    struct TRSPK_WorldSlot* slot,
    int record);

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#endif

/* One face's three vertices: 48 bytes, moved as three 16-byte NEON
 * transfers. Written out by hand because a struct assignment need not
 * inline: clang lowered the old 84-byte one to `bl __aeabi_memcpy8`, and with
 * ten thousand faces a frame that call was 16% of the phone's frame in
 * `__memcpy_base` (simpleperf, 2026-09-01). Exact length, no over-read: the
 * source face may be the last one in its buffer. */
struct ES2FaceVertices
{
    struct TRSPK_VertexGLES2V16 corner[3];
};
_Static_assert(sizeof(struct ES2FaceVertices) == 48u, "three packed vertices");

static inline void
es2_face_copy(struct ES2FaceVertices* destination, const struct ES2FaceVertices* source)
{
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
    const uint8_t* source_bytes = (const uint8_t*)source;
    uint8_t* destination_bytes = (uint8_t*)destination;
    vst1q_u8(destination_bytes, vld1q_u8(source_bytes));
    vst1q_u8(destination_bytes + 16, vld1q_u8(source_bytes + 16));
    vst1q_u8(destination_bytes + 32, vld1q_u8(source_bytes + 32));
#else
    *destination = *source;
#endif
}


static void
es2p_apply_world_states(struct TRSPK_Renderer_ES2* renderer)
{
    assert(renderer);
    /* Painter order: the submission order IS the depth order, so the depth
     * test must never reject. Back faces culled (GL_CCW front, as the depth
     * pass): the sort keeps only front faces and faces with a vertex in front
     * of the near plane, whose winding ToriDraw decides after its near-plane
     * rebuild -- the GPU's cull after its clip is that same test. Drawn both
     * ways, a plane the camera passes under drew its underside across the
     * viewport (Civitas, logs/taskq/painter_nocopy/NOTES.md). */
    es2_set_depth(renderer, false, false);
    glFrontFace(GL_CCW);
    glCullFace(GL_BACK);
    es2_set_cull(renderer, true);
    es2_set_blend(renderer, true);
}

static int
es2p_sort_faces(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    int* out_sorted_face_count)
{
    int face_count;

    assert(renderer);
    assert(command);
    assert(out_sorted_face_count);
    face_count = ToriDraw_RenderModel2SortFacesWithTable(
        command->model, renderer->scene, renderer->kernel);
    /* Every face this mode draws is a sorted face: the two counts are the same
     * number, and the core wants both. */
    *out_sorted_face_count = face_count;
    return face_count;
}

/* ---- the gather (stream fallback) ------------------------------------------------- */

/* Copy `count` sorted faces of one retained model into the stream at
 * `destination`. A face the source cannot supply (the order names faces by
 * model index, which can run past the bake) becomes a degenerate triangle,
 * so the reservation stays contiguous. */
static void
es2_painter_gather(
    struct ES2FaceVertices* destination,
    const struct ES2FaceVertices* source,
    uint32_t source_face_limit,
    const int* faces,
    uint32_t count)
{
    /* The gather is a random walk over the bake -- sorted order is depth
     * order, not memory order -- so every face is a cold cache line pair.
     * The order array names the faces ahead of time, so ask for them ahead
     * of time: a prefetch a few faces out overlaps that miss with this
     * face's copy. */
    enum { ES2_GATHER_PREFETCH_AHEAD = 4 };
    uint32_t index;

    assert(destination);
    assert(source);
    assert(faces);
    for( index = 0u; index < count; index++ )
    {
        uint32_t face = (uint32_t)faces[index];
        if( index + ES2_GATHER_PREFETCH_AHEAD < count )
        {
            uint32_t ahead = (uint32_t)faces[index + ES2_GATHER_PREFETCH_AHEAD];
            if( ahead < source_face_limit )
            {
                __builtin_prefetch(&source[ahead], 0, 0);
                __builtin_prefetch((const uint8_t*)&source[ahead] + 64, 0, 0);
            }
        }
        if( face < source_face_limit )
            es2_face_copy(&destination[index], &source[face]);
        else
            memset(&destination[index], 0, sizeof(destination[index]));
    }
}

/* ---- emission ---------------------------------------------------------------------- */

static void
es2p_emit_model(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ES2ModelPlacement* placement)
{
    const struct TRSPK_VBO* source_vbo;
    const struct TRSPK_Triangles* source_triangles;
    const int* face_order;
    uint32_t source_base;
    uint32_t source_face_limit;
    uint32_t face_count;
    uint32_t first;

    assert(renderer);
    assert(placement);
    if( placement->sorted_face_count <= 0 )
        return;
    face_count = (uint32_t)placement->sorted_face_count;

    /* An actor was baked into the stream in sorted order by the core; its
     * placement already names the stream. */
    if( placement->binding == ES2_FRAME_STREAM_BINDING )
    {
        renderer->painter_stat_faces_actor += face_count;
        es2_sequence_push_array(
            renderer, ES2_FRAME_STREAM_BINDING, placement->absolute_base, face_count * 3u, true,
            false);
        return;
    }

    /* Whose ever bench it came from -- the scene's, or a stage source's. */
    face_order = placement->face_order;
    assert(face_order);

    /*
     * A world build's pose is drawn WHERE IT WAS BAKED: its chunk is a page
     * of the drawn side's buffer, a U16 index reaches every vertex of it from
     * the page's start, and consecutive poses of one page merge into one
     * draw (es2_sequence_commit_indexed). The entry's own vertex count bounds
     * the faces the order may name. Nothing of the pose is read on the CPU:
     * its chunk's copy went once it was uploaded (trspk_bake.h, NO CPU COPY).
     * A zone's record is the same: a page of its zone's buffer, and no CPU
     * copy at all (core/trspk_zone.h).
     */
    if( es2_binding_is_world(placement->binding) )
    {
        uint16_t* indices;
        assert(placement->entry_index != UINT32_MAX);
        assert(placement->entry_vertex_count > 0u);
        assert(placement->local_base + placement->entry_vertex_count <= ES2_VBO_PAGE);
        renderer->painter_stat_faces_indexed += face_count;
        indices = es2_sequence_reserve_indexed(renderer, face_count * 3u);
        assert(indices);
        es2_painter_write_indices(indices, placement->local_base, placement->entry_vertex_count / 3u,
            face_order, face_count, /*use_neon=*/true);
        es2_sequence_commit_indexed(
            renderer, placement->binding, placement->page_base, true, false, face_count * 3u);
        return;
    }

    /* An arena pose (the static group's: animated locs, changed locs): its
     * CPU copy is kept, and it is gathered. */
    if( !es2_binding_cpu_source(renderer, placement->binding, &source_vbo, &source_triangles) ||
        source_vbo->format != TRSPK_VERTEX_FORMAT_GLES2_V16 )
        return;
    (void)source_triangles;
    /* An arena's CPU copy is the whole buffer. */
    source_base = placement->page_base + placement->local_base;
    if( source_base >= source_vbo->vertex_count )
        return;
    /* The order names faces by their index in the MODEL, which runs past the
     * sorted count -- placement->face_count is that sorted count here, so it
     * is NOT a bound on face indices. The only bound is the bake itself, and
     * the page it is in: a pose never crosses one (core/trspk_vbo.h), and
     * nothing past the page is contiguous with it. */
    source_face_limit =
        trspk_vbo_run(source_vbo, source_base, source_vbo->vertex_count) / 3u;

    /* Gathered into the stream in sorted order. */
    renderer->painter_stat_faces_gathered += face_count;
    if( face_count == 0u )
        return;
    first = es2_frame_stream_reserve(renderer, face_count * 3u);
    es2_painter_gather(
        (struct ES2FaceVertices*)trspk_vbo_span(renderer->frame_stream_cpu, first, face_count * 3u),
        (const struct ES2FaceVertices*)trspk_vbo_at(source_vbo, source_base),
        source_face_limit,
        face_order,
        face_count);
    es2_sequence_push_array(
        renderer, ES2_FRAME_STREAM_BINDING, first, face_count * 3u, true, false);
}

void es2p_sequence_issue(struct TRSPK_Renderer_ES2* renderer,uint32_t index_base_bytes)
{
    uint32_t item_index;int program_cutout=-1;
    es2p_apply_world_states(renderer);

    for( item_index = 0u; item_index < renderer->draw_item_count; item_index++ )
    {
        const struct ES2DrawItem* item = &renderer->draw_items[item_index];
        if( program_cutout != (int)item->cutout )
        {
            es2_use_world_program(renderer, item->cutout != 0u);
            program_cutout = (int)item->cutout;
        }
        if( !es2_bind_stream(renderer, item->binding, item->page_base) )
        {
            renderer->census.bind_fail++;
            continue;
        }
        if( item->indexed )
            glDrawElements(
                GL_TRIANGLES,
                (GLsizei)item->count,
                GL_UNSIGNED_SHORT,
                (const void*)(uintptr_t)(index_base_bytes + (size_t)item->first * sizeof(uint16_t)));
        else
            glDrawArrays(GL_TRIANGLES, (GLint)item->first, (GLsizei)item->count);
        if( es2_binding_is_world(item->binding) )
            renderer->census.world++;
        else if( item->binding == ES2_FRAME_STREAM_BINDING )
            renderer->census.actor++;
        else
            renderer->census.arena++;
    }
}

void
es2p_sequence_draw(struct TRSPK_Renderer_ES2* renderer)
{
    uint32_t index_base_bytes = 0u;

    assert(renderer);
    if( renderer->draw_item_count == 0u )
        return;
    if( renderer->ibo_staging_count > 0u )
    {
        uint32_t bytes = renderer->ibo_staging_count * (uint32_t)sizeof(uint16_t);
        index_base_bytes = es2_stream_set_append(
            &renderer->index_stream,
            renderer->frame_slot,
            GL_ELEMENT_ARRAY_BUFFER,
            ES2_INDEX_STREAM_INIT_BYTES,
            renderer->ibo_staging,
            bytes,
            false);
    }

#if defined(TORIRS_SHADER_PROBE)
    es2_shader_probe(renderer,index_base_bytes);
#endif
    es2p_sequence_issue(renderer,index_base_bytes);
}

void
es2p_begin_3d(struct TRSPK_Renderer_ES2* renderer, const struct ToriRS_RenderCommand_Begin3D* command)
{
    const struct ToriDraw_ViewPort* viewport;
    int pass_w;
    int pass_h;
    int logical_x;
    int logical_y;
    int left;
    int top;
    int right;
    int bottom;
    uint32_t group;

    assert(renderer);
    assert(command);
    if( !renderer->gl_context )
        return;
    es2_sequence_reset(renderer);
    renderer->current_3d = *command;
#if defined(TORIRS_MODEL_CHAIN_CAPTURE)
    g_chain_pass++;
#endif
#if defined(TORIRS_ANIM_CHAIN_CAPTURE)
    ToriDraw_AnimCaptureBeginPass();
#endif
    renderer->has_3d = true;
    renderer->in3d = true;
    renderer->census.passes_3d++;
    /* Publish the prepared camera block: the prepared projection kernels are
     * gated on this pointer being the one the projection is called with. */
    if( renderer->scene )
        ToriDraw_ScenePrepareProjectionCamera(renderer->scene, &renderer->current_3d.camera);
    /* Every scene event of the frame has been dispatched by now (the frame
     * drains them before its first non-event command): a stage source may
     * start reading and posing models. */
    if( renderer->model_stage_source && renderer->model_stage_source->begin_3d )
        renderer->model_stage_source->begin_3d(renderer->model_stage_source->user, command);

    viewport = &renderer->current_3d.view_port;
    pass_w = viewport->width > 0 ? viewport->width : renderer->width;
    pass_h = viewport->height > 0 ? viewport->height : renderer->height;
    logical_x = viewport->x_center - pass_w / 2;
    logical_y = viewport->y_center - pass_h / 2;
    left = renderer->letterbox_x + (int)((int64_t)logical_x * renderer->letterbox_width / renderer->width);
    top = renderer->letterbox_top + (int)((int64_t)logical_y * renderer->letterbox_height / renderer->height);
    right = renderer->letterbox_x +
        (int)((int64_t)(logical_x + pass_w) * renderer->letterbox_width / renderer->width);
    bottom = renderer->letterbox_top +
        (int)((int64_t)(logical_y + pass_h) * renderer->letterbox_height / renderer->height);
    if( right <= left )
        right = left + 1;
    if( bottom <= top )
        bottom = top + 1;
    renderer->world_viewport.x = left;
    renderer->world_viewport.y = renderer->target_height - bottom;
    renderer->world_viewport.width = right - left;
    renderer->world_viewport.height = bottom - top;
    glViewport(
        renderer->world_viewport.x,
        renderer->world_viewport.y,
        renderer->world_viewport.width,
        renderer->world_viewport.height);

    trspk_compute_pass_matrices(
        renderer->view,
        renderer->projection,
        (float)command->camera_position.x,
        (float)command->camera_position.y,
        (float)command->camera_position.z,
        ToriDraw_AngleToRadians(command->camera.pitch),
        ToriDraw_AngleToRadians(command->camera.yaw),
        pass_w,
        pass_h,
        (int)command->camera.projection_mode,
        command->camera.projection_scale,
        command->camera.fov_rpi2048,
        command->camera.parallel_zoom16);
    /* No depth is read, but the GPU clips where the rasterizer does: at the
     * camera's near plane (core/trspk_math.h trspk_projection_clip_near). */
    if( !toridraw_projection_is_parallel((int)command->camera.projection_mode) )
        trspk_projection_clip_near(
            renderer->projection,
            command->camera.near_plane_z >= 1 ? (float)command->camera.near_plane_z : ES2_WORLD_NEAR);
    es2_mat4_multiply(renderer->projection, renderer->view, renderer->model_view_projection);

    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
        if( renderer->groups[group].reset_each_frame )
            es2_reset_group(&renderer->groups[group]);
}

void
es2p_draw_model(struct TRSPK_Renderer_ES2* renderer, const struct ToriRS_RenderCommand_Model* command)
{
    struct ToriDraw_Position projected_position;
    struct ES2ModelPlacement placement;
    struct ES2ModelStage stage;
    struct ES2StaticPrimary static_placement;
    int static_state;
    bool staged = false;
    const int* face_order;
    bool projected_in_scene;
    int projected_depth;
    int face_count;
    int sorted_face_count = 0;
    bool dynamic;
    int anim_index;
    int pose_id;
    uint32_t vertex_base;
    uint32_t page_base = 0u;
    uint32_t local_base;
    uint32_t binding;
    uint32_t group;

    assert(renderer);
    assert(command);
    /* The stage source, when one is installed, is asked about EVERY model
     * command before any early return: it hands results out in dispatch
     * order and pairs them with the asks by count. */
    if( renderer->model_stage_source )
        staged = renderer->model_stage_source->take(
            renderer->model_stage_source->user, command, &stage);
    if( !renderer->has_3d || !renderer->scene || command->model.kind == TORIDRAWMK_NONE )
        return;
#if defined(TORIRS_MODEL_CHAIN_CAPTURE)
    es2_chain_capture(renderer, command);
#endif
    placement.page_id = UINT32_MAX;
    placement.batch_slot = UINT32_MAX;
    placement.entry_index = UINT32_MAX;
    placement.entry_vertex_count = 0u;
    if( staged )
    {
        /* Pose, cull, projection, pick test and sort were done by the source
         * (the dual-core lane's worker, on its own scratch view of the
         * scene); this thread consumes. The pose the source applied is the
         * one the bakes below read -- its results were published after it. */
        if( stage.cull != TORIDRAW_CULL_VISIBLE )
            return;
        if( renderer->pick_enabled && command->pickable && command->element_id >= 0 &&
            stage.pick_hit )
            ToriRS_PickHitsAdd(
                &renderer->pick_hits,
                command->element_id,
                command->pick_terrain,
                command->pick_tile_x,
                command->pick_tile_z,
                command->pick_tile_level,
                command->pick_view);
        if( command->pick_only )
            return;
        /* The painter draws sorted faces and nothing else; an unsorted
         * stage here is the producer's bug, not a case. */
        assert(stage.sorted);
        face_count = stage.sorted_face_count;
        sorted_face_count = face_count;
        face_order = stage.sorted ? stage.face_order : NULL;
        projected_depth = stage.projected_depth;
        projected_in_scene = false;
    }
    else
    {
        if( !renderer->poses_prepared && command->animation && command->element_id >= 0 )
        {
            es2_apply_animation(renderer, command);
        }
        projected_position = command->position;
        if( ToriDraw_RenderModel1ProjectWithTable(
                command->model,
                renderer->scene,
                &projected_position,
                &renderer->current_3d.view_port,
                &renderer->current_3d.camera,
                renderer->kernel) != TORIDRAW_CULL_VISIBLE )
            return;

        if( renderer->pick_enabled && command->pickable && command->element_id >= 0 &&
            (command->pick_aabb
                 ? ToriDraw_ProjectedModelBoxHitTest(renderer->scene, command->model, &renderer->current_3d.view_port, renderer->pick_mouse_x, renderer->pick_mouse_y)
                 : command->pick_terrain
                     ? ToriDraw_ProjectedTileMouseHitTest(
                           renderer->scene,
                           command->model,
                           &renderer->current_3d.view_port,
                           renderer->pick_mouse_x,
                           renderer->pick_mouse_y)
                     : ToriDraw_ProjectedModelMouseHitTest(
                           renderer->scene,
                           command->model,
                           &renderer->current_3d.view_port,
                           renderer->pick_mouse_x,
                           renderer->pick_mouse_y)) )
            ToriRS_PickHitsAdd(
                &renderer->pick_hits,
                command->element_id,
                command->pick_terrain,
                command->pick_tile_x,
                command->pick_tile_z,
                command->pick_tile_level,
                command->pick_view);
        if( command->pick_only )
            return;

        /* The painter must sort before it can count: the order it sorts
         * into IS the submission order. */
        face_count = es2p_sort_faces(renderer, command, &sorted_face_count);
        face_order = ToriDraw_FaceOrder(renderer->scene);
        projected_depth = renderer->scene->projected_vertex.z;
        projected_in_scene = true;
    }
    /* The sort census is a debug readout (TORIRS_GLES2_DEBUG); it costs a
     * second trspk_toridraw_face_count per model, so it is gated where it
     * is gathered, not only where it is printed. */
    if( renderer->debug )
    {
        int model_faces = trspk_toridraw_face_count(command->model);
        int bucket = model_faces <= 2 ? 0 : model_faces <= 16 ? 1 : model_faces <= 64 ? 2
                                                              : model_faces <= 256 ? 3 : 4;
        renderer->painter_stat_sort_models[bucket]++;
        renderer->painter_stat_sort_faces_in += (uint32_t)(model_faces > 0 ? model_faces : 0);
        renderer->painter_stat_sort_faces_out += (uint32_t)(face_count > 0 ? face_count : 0);
    }
    if( face_count <= 0 || (uint32_t)face_count > UINT32_MAX / 3u )
        return;
    dynamic = command->dynamic || command->element_id < 0;
    anim_index = es2_clampi(command->anim_index, 0, TRSPK_POSE_TRACK_COUNT - 1);
    pose_id = command->animation && command->anim_frame >= 0 ? command->anim_frame : 0;
    if( command->animation && command->animation->frame_count > 0 &&
        pose_id >= command->animation->frame_count )
        pose_id = 0;
    group = dynamic ? TRSPK_VBO_GROUP_DYNAMIC : TRSPK_VBO_GROUP_STATIC;
    binding = group;
    if( dynamic )
    {
        /* Painter path: an actor is baked straight into the frame stream in
         * its sorted face order, so it needs neither the dynamic arena nor an
         * index. The placement names the stream and the sorted count. */
        uint32_t first = es2_frame_stream_reserve(renderer, (uint32_t)sorted_face_count * 3u);
        if( !es2_bake_pose_vertices(
                renderer,
                renderer->frame_stream_cpu,
                &renderer->frame_stream_triangles,
                first,
                command->model,
                &command->world_position,
                face_order,
                sorted_face_count,
                /*ordered_painter=*/face_order != NULL) )
            return;
        placement.face_order = face_order;
        placement.projected_in_scene = projected_in_scene;
        placement.projected_depth = projected_depth;
        placement.binding = ES2_FRAME_STREAM_BINDING;
        placement.page_base = 0u;
        placement.local_base = first;
        placement.absolute_base = first;
        placement.face_count = face_count;
        placement.sorted_face_count = sorted_face_count;
        placement.anim_index = anim_index;
        placement.pose_id = pose_id;
        placement.dynamic = true;
        es2p_emit_model(renderer, &placement);
        return;
    }
    /* A pose the drawn build holds but has not baked yet is not drawn this
     * frame (core/trspk_bake.h). */
    if( trspk_bake_hold(&renderer->bake, command->element_id, anim_index, pose_id) )
        return;
    /* A zone's record (core/trspk_zone.h): drawn from a page of its zone's
     * buffer, the zone's origin added by the binding (es2_bind_stream). */
    if( es2_zone_place(renderer, command->element_id, anim_index, pose_id, &binding, &page_base,
            &vertex_base, &placement.entry_vertex_count) )
        placement.entry_index = 0u; /* a world entry: its extent is known */
    else if( (static_state=es2_static_resolve_recorded(renderer,command->element_id,anim_index,pose_id,&static_placement))!=0 )
    {
        if( static_state<0 ) return;
        binding=ES2_STATIC_PAGE_BINDING;
        page_base=static_placement.page_base;
        placement.page_id=static_placement.page_id;
        placement.batch_slot=static_placement.batch_slot;
        placement.entry_index=static_placement.entry_index;
        placement.entry_vertex_count=static_placement.vertex_count;
        vertex_base=static_placement.vertex_base;
    }
    else if( !trspk_pose_table_get(
                 &renderer->poses, command->element_id, anim_index, pose_id, &vertex_base) )
    {
        struct ToriDraw_Model* posed = NULL;
        /* A pose of an announced track is baked now, on the first draw that
         * asks for it. A live static element without its load event
         * (renderer creation, an event-queue overflow) has its track
         * announced here first, as its ANIM_LOAD would have. */
        if( command->animation &&
            !es2_bake_track_pose(renderer, command, anim_index, pose_id, &vertex_base, &posed) )
        {
            struct ToriRS_RenderCommand_AnimLoad load;
            memset(&load, 0, sizeof(load));
            load.element_id = command->element_id;
            load.anim_index = anim_index;
            load.animation = command->animation;
            load.model = command->model;
            load.world_position = command->world_position;
            es2p_animation_load(renderer, &load);
            (void)es2_bake_track_pose(renderer, command, anim_index, pose_id, &vertex_base, &posed);
        }
        if( posed )
            ToriDraw_ModelFree(posed);
        else if( !trspk_pose_table_get(
                     &renderer->poses, command->element_id, anim_index, pose_id, &vertex_base) )
            vertex_base = es2_bake_into_arena(
                renderer,
                &renderer->groups[group],
                command->element_id,
                anim_index,
                pose_id,
                command->model,
                &command->world_position,
                true);
    }
    if( vertex_base == UINT32_MAX )
        return;

    if( binding < ES2_STATIC_PAGE_BINDING )
    {
        page_base = vertex_base & ~(ES2_VBO_PAGE - 1u);
        local_base = vertex_base - page_base;
    }
    else
        local_base = vertex_base;
    placement.binding = binding;
    placement.page_base = page_base;
    placement.local_base = local_base;
    placement.absolute_base = page_base + local_base;
    placement.face_count = face_count;
    placement.sorted_face_count = sorted_face_count;
    placement.anim_index = anim_index;
    placement.pose_id = pose_id;
    placement.dynamic = dynamic;
    placement.face_order = face_order;
    placement.projected_in_scene = projected_in_scene;
    placement.projected_depth = projected_depth;
    es2p_emit_model(renderer, &placement);
}

void
es2p_end_3d(struct TRSPK_Renderer_ES2* renderer)
{
    assert(renderer);
    /* The prepared block describes a camera about to go out of scope;
     * unpublishing it is what stops a later pass reading a stale one. */
    if( renderer->scene )
        ToriDraw_SceneClearProjectionCamera(renderer->scene);
    if( !renderer->has_3d )
        goto done;
    if( !es2_upload_atlas(renderer) )
    {
        renderer->census.atlas_fail++;
        goto done;
    }
    /* The static world is drawn from its side's page buffer: what the bake
     * scheduler says is due goes up first (es2_bake_upload). Arena poses and
     * actors are drawn from the frame stream. */
    (void)trspk_bake_upload_world(&renderer->bake);
    if( trspk_bake_world_upload_failed(&renderer->bake) )
    {
        renderer->census.upload_fail++;
        goto done;
    }
    es2_frame_stream_upload(renderer);
    TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_DRAW, 1u, 0u, es2p_sequence_draw(renderer));
    renderer->painter_stat_frames++;
    renderer->painter_stat_draws += renderer->draw_item_count;
    if( renderer->debug && renderer->painter_stat_frames == 300u )
    {
        es2_report_line(
            "gles2 painter/frame: faces indexed %.0f gathered %.0f actor %.0f; draws %.1f; "
            "static pages %u %u vertices",
            renderer->painter_stat_faces_indexed / 300.0,
            renderer->painter_stat_faces_gathered / 300.0,
            renderer->painter_stat_faces_actor / 300.0,
            renderer->painter_stat_draws / 300.0,
            renderer->static_page_count,
            trspk_bake_arena_count(&renderer->bake, TRSPK_BAKE_SIDE_WORLD) * ES2_ARENA_PAGES * ES2_VBO_PAGE);
        es2_report_line(
            "gles2 sort/frame: models by bake size tile2 %.0f <=16 %.0f <=64 %.0f <=256 %.0f "
            "larger %.0f; faces in %.0f out %.0f; radix shallow %.1f two-pass %.1f; "
            "prio uniform %.1f varied %.1f; k16 %.1f declined %.1f",
            renderer->painter_stat_sort_models[0] / 300.0,
            renderer->painter_stat_sort_models[1] / 300.0,
            renderer->painter_stat_sort_models[2] / 300.0,
            renderer->painter_stat_sort_models[3] / 300.0,
            renderer->painter_stat_sort_models[4] / 300.0,
            renderer->painter_stat_sort_faces_in / 300.0,
            renderer->painter_stat_sort_faces_out / 300.0,
            g_toridraw_radix_shallow_models / 300.0,
            g_toridraw_radix_two_pass_models / 300.0,
            g_toridraw_prio_uniform_models / 300.0,
            g_toridraw_prio_varied_models / 300.0,
            g_toridraw_sort_k16_models / 300.0,
            g_toridraw_sort_k16_declined / 300.0);
        es2_report_line(
            "gles2 draws/frame: world %.1f; ui batches %.1f (ended by texture %.1f atlas "
            "%.1f scissor %.1f overflow %.1f asked %.1f) rotmask %.1f widget %.1f; ui "
            "upload %.0f B",
            renderer->painter_stat_draws / 300.0,
            renderer->ui_stat_draws_batch / 300.0,
            renderer->ui_stat_break_texture / 300.0,
            renderer->ui_stat_break_atlas / 300.0,
            renderer->ui_stat_break_scissor / 300.0,
            renderer->ui_stat_break_overflow / 300.0,
            ((double)renderer->ui_stat_draws_batch - renderer->ui_stat_break_texture -
             renderer->ui_stat_break_atlas - renderer->ui_stat_break_scissor -
             renderer->ui_stat_break_overflow) /
                300.0,
            renderer->ui_stat_draws_rotmask / 300.0,
            renderer->ui_stat_draws_widget / 300.0,
            renderer->ui_stat_upload_bytes / 300.0);
        es2_report_line(
            "project/frame: models %.1f cull_fast %.1f cull_aabb %.1f error %.1f projected "
            "%.1f vertices %.0f tail_models %.1f",
            g_toridraw_project_census.calls / 300.0,
            g_toridraw_project_census.cull_fast / 300.0,
            g_toridraw_project_census.cull_aabb / 300.0,
            g_toridraw_project_census.cull_error / 300.0,
            g_toridraw_project_census.projected / 300.0,
            g_toridraw_project_census.projected_vertices / 300.0,
            g_toridraw_project_census.tail_models / 300.0);
        es2_report_line(
            "paint/frame: walks %.2f same_inputs %.2f pops %.0f commands %.0f entities %.1f",
            g_torirs_paint_census.walks / 300.0,
            g_torirs_paint_census.same_inputs / 300.0,
            g_torirs_paint_census.pops / 300.0,
            g_torirs_paint_census.commands / 300.0,
            g_torirs_paint_census.entity_commands / 300.0);
        /* A call-site counting shim, when one was built in with -include
         * (scratch tooling; the symbol is absent in every normal build). */
        {
            extern void torirs_shim_dump(void) __attribute__((weak));
            if( torirs_shim_dump )
                torirs_shim_dump();
        }
    }
    if( renderer->painter_stat_frames >= 300u )
    {
        renderer->painter_stat_frames = 0u;
        renderer->painter_stat_faces_indexed = 0u;
        renderer->painter_stat_faces_gathered = 0u;
        renderer->painter_stat_faces_actor = 0u;
        renderer->painter_stat_draws = 0u;
        memset(
            renderer->painter_stat_sort_models, 0, sizeof(renderer->painter_stat_sort_models));
        renderer->painter_stat_sort_faces_in = 0u;
        renderer->painter_stat_sort_faces_out = 0u;
        g_toridraw_radix_shallow_models = 0;
        g_toridraw_radix_two_pass_models = 0;
        g_toridraw_prio_uniform_models = 0;
        g_toridraw_prio_varied_models = 0;
        g_toridraw_sort_k16_models = 0;
        g_toridraw_sort_k16_declined = 0;
        renderer->ui_stat_draws_batch = 0u;
        renderer->ui_stat_draws_rotmask = 0u;
        renderer->ui_stat_draws_widget = 0u;
        renderer->ui_stat_break_texture = 0u;
        renderer->ui_stat_break_atlas = 0u;
        renderer->ui_stat_break_scissor = 0u;
        renderer->ui_stat_break_overflow = 0u;
        renderer->ui_stat_upload_bytes = 0u;
        memset(&g_toridraw_project_census, 0, sizeof(g_toridraw_project_census));
        memset(&g_torirs_paint_census, 0, sizeof(g_torirs_paint_census));
    }

done:
    renderer->has_3d = false;
    renderer->in3d = false;
    es2_sequence_reset(renderer);
    /* The world pass leaves a world-sized viewport and depth state; restore
     * so 2D that follows is neither clipped nor occluded. */
    es2_set_letterbox_viewport(renderer);
    es2_set_depth(renderer, false, false);
    es2_set_cull(renderer, false);
    es2_set_scissor(renderer, NULL);
}

/* ---- the retained model store ------------------------------------------------------- */

static void
es2p_model_load(struct TRSPK_Renderer_ES2* renderer, const struct ToriRS_RenderCommand_ModelLoad* command)
{
    assert(renderer);
    assert(command);
    if( command->element_id < 0 || command->model.kind == TORIDRAWMK_NONE )
        return;
    /* A model replacement invalidates every pose from the old geometry. */
    (void)es2_model_unload(renderer, command->element_id);
    (void)es2_bake_into_arena(
        renderer,
        &renderer->groups[TRSPK_VBO_GROUP_STATIC],
        command->element_id,
        0,
        0,
        command->model,
        &command->world_position,
        true);
}

static void
es2p_animation_load(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_AnimLoad* command)
{
    int anim_index = 0;

    assert(renderer);
    assert(command);
    if( !es2_animation_load_check(command, &anim_index) )
        return;
    /* Pose keys do not carry a sequence id. Clear the old track so frame zero
     * cannot keep resolving to MODEL_LOAD's rest pose and a shorter
     * replacement cannot serve stale tail frames. */
    (void)es2_animation_track_unload(renderer, command->element_id, anim_index);
    /* Announced, not baked: each pose is baked the first time a draw asks
     * for it (es2p_draw_model -> es2_bake_track_pose). */
    es2_animation_announce(renderer, command, anim_index);
}

/* ---- batch commands ----------------------------------------------------------------- */

/* The painter's record bake: into the build's pages, which it copies from
 * (es2p_emit_model); nothing to classify, nothing to upload. */
static void
es2p_world_record_bake(
    struct TRSPK_Renderer_ES2* renderer,
    struct TRSPK_WorldSlot* slot,
    int record)
{
    (void)es2_world_record_bake(renderer, slot, record);
}

/* Its zones' records in the 16-byte vertex (core/trspk_zone.h); nothing
 * keyed by them. */
static void
es2p_zone_record_bake(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base)
{
    (void)es2_zone_record_bake_v16(renderer, zone, record, vbo, triangles, vertex_base);
}

static void
es2p_batch_add(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_Batch* command,
    bool animated)
{
    /* Zoned (core/trspk_zone.h): every add is a zone's. */
    if( renderer->bake.zones )
        es2_zone_add(renderer, command, animated);
    else
        es2_world_add(renderer, command, animated);
}


/* ---- dispatch ------------------------------------------------------------------------ */

static void
es2p_dispatch(struct TRSPK_Renderer_ES2* renderer, const struct ToriRS_RenderCommand* command)
{
    assert(renderer);
    assert(command);
    switch( command->kind )
    {
    case TORIRSRC_BEGIN_3D:
        es2p_begin_3d(renderer, &command->u.begin_3d);
        break;
    case TORIRSRC_END_3D:
        es2p_end_3d(renderer);
        break;
    case TORIRSRC_WORLD_HOLD:
        es2_world_hold(renderer, command->u.world_hold.op);
        break;
    case TORIRSRC_BEGIN_2D:
        es2_begin_2d(renderer);
        break;
    case TORIRSRC_END_2D:
        es2_end_2d(renderer);
        break;
    case TORIRSRC_TEX_LOAD:
        if( command->u.tex_load.texture )
            (void)es2_load_texture_object(
                renderer, command->u.tex_load.texture_id, command->u.tex_load.texture);
        break;
    case TORIRSRC_TEX_UNLOAD:
        es2_unload_texture(renderer, command->u.tex_load.texture_id);
        break;
    case TORIRSRC_MODEL_LOAD:
        es2p_model_load(renderer, &command->u.model_load);
        break;
    case TORIRSRC_MODEL_UNLOAD:
        (void)es2_model_unload(renderer, command->u.model_load.element_id);
        break;
    case TORIRSRC_ANIM_LOAD:
        es2p_animation_load(renderer, &command->u.anim_load);
        break;
    case TORIRSRC_ANIM_UNLOAD:
        (void)es2_animation_track_unload(
            renderer, command->u.anim_load.element_id, command->u.anim_load.anim_index);
        break;
    case TORIRSRC_BATCH3D_BEGIN:
        es2_world_begin(renderer, command->u.batch.batch_id);
        break;
    case TORIRSRC_BATCH3D_MODEL_ADD:
        es2p_batch_add(renderer, &command->u.batch, false);
        break;
    case TORIRSRC_BATCH3D_ANIM_ADD:
        es2p_batch_add(renderer, &command->u.batch, true);
        break;
    case TORIRSRC_BATCH3D_END:
        es2_batch_end(renderer, &command->u.batch);
        break;
    case TORIRSRC_BATCH3D_STAGE_BEGIN:
        es2_world_stage_begin(renderer, command->u.batch.batch_id);
        break;
    case TORIRSRC_BATCH3D_SWAP:
        es2_world_swap(renderer, command->u.batch.batch_id);
        break;
    case TORIRSRC_ZONE_BEGIN:
    case TORIRSRC_ZONE_END:
    case TORIRSRC_ZONE_DROP:
    case TORIRSRC_WORLD_PRESENT:
        es2_zone_command(renderer, command);
        break;
    case TORIRSRC_BATCH3D_CLEAR:
        es2_world_clear(
            renderer, command->u.batch.batch_id, command->u.batch.clear_all,
            command->u.batch.scene_reset);
        if( command->u.batch.clear_all )
        {
            /* A scene reset: the retained models went with it. */
            trspk_pose_table_clear(&renderer->poses);
            trspk_anim_track_forget_all(&renderer->anim_tracks);
            es2_release_group(renderer, &renderer->groups[TRSPK_VBO_GROUP_STATIC]);
        }
        break;
    case TORIRSRC_DRAW_MODEL:
        es2p_draw_model(renderer, &command->u.model);
        break;

    case TORIRSRC_CLEAR_RECT:
        es2_ui_draw_clear_rect(renderer, &command->u.clear_rect);
        break;
    case TORIRSRC_FILL_RECT:
        es2_ui_draw_fill_rect(renderer, &command->u.fill_rect);
        break;
    case TORIRSRC_DRAW_MODEL_WIDGET:
        es2_ui_draw_model_widget(renderer, &command->u.model_widget);
        break;
    case TORIRSRC_SPRITE:
        es2_ui_draw_sprite(renderer, &command->u.sprite);
        break;
    case TORIRSRC_FONT:
        es2_ui_draw_font(renderer, &command->u.font);
        break;
    case TORIRSRC_LINE:
        es2_ui_draw_line(renderer, &command->u.line);
        break;
    case TORIRSRC_POLYGON_BEGIN:
        es2_ui_polygon_begin(renderer, &command->u.polygon_begin);
        break;
    case TORIRSRC_POLYGON_POINT:
        es2_ui_polygon_point(renderer, &command->u.polygon_point);
        break;
    case TORIRSRC_POLYGON_END:
        es2_ui_polygon_end(renderer);
        break;
    case TORIRSRC_TEX_BEGIN:
    case TORIRSRC_TEX_END:
    case TORIRSRC_SPRITE_BEGIN:
    case TORIRSRC_SPRITE_END:
    case TORIRSRC_FONT_BEGIN:
    case TORIRSRC_FONT_END:
        break;
    case TORIRSRC_SPRITE_LOAD:
        /* The scene owns pixels. Upload stays lazy so assets never drawn by
         * this backend consume atlas space or transfer bandwidth. */
        break;
    case TORIRSRC_SPRITE_UNLOAD:
        es2_ui_sprite_invalidate(renderer, command->u.sprite_load.element_id);
        break;
    case TORIRSRC_FONT_LOAD:
        es2_ui_font_load(renderer, command->u.font_load.font_id, command->u.font_load.font);
        break;
    case TORIRSRC_FONT_UNLOAD:
        es2_ui_font_unload(renderer, command->u.font_load.font_id);
        break;
    case TORIRSRC_NONE:
        break;
    }
}


/* ---- the frame ---------------------------------------------------------------------- */

/*
 * The surface, then the framebuffer this renderer draws into, then the
 * clear. Two toolkit calls with this renderer's own two lines between them.
 */
static bool
es2p_begin_frame(struct TRSPK_Renderer_ES2* renderer, bool clear_to_black_only, bool allow_offscreen)
{
    if( !es2_frame_surface_begin(renderer, allow_offscreen) )
        return false;
    if( renderer->target_offscreen )
    {
        es2_scale_target_ensure(renderer);
        glBindFramebuffer(GL_FRAMEBUFFER, renderer->scale_fbo);
    }
    else
    {
        /* The limit is off or no longer binds: give the memory back now. */
        es2_scale_target_destroy_buffers(renderer);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    es2_frame_surface_clear(renderer, clear_to_black_only);
    return true;
}

void
TRSPK_Renderer_ES2_PainterDrawBootBar(
    struct TRSPK_Renderer_ES2* renderer,
    int progress,
    int caption_font_id,
    char const* caption)
{
    assert(renderer);
    /* progress < 0: clear only, no bar -- the post-login loading screen,
     * which is a black screen and the sentence alone on every lane. */
    if( !es2p_begin_frame(renderer, progress < 0, false) )
        return;
    if( progress >= 0 )
    {
        int bar_x;
        int bar_y;
        int fill_w;
        progress = es2_clampi(progress, 0, 100);
        /* The references' bar, not one of ours (engine/boot_bar.h): a filled
         * red track, a black inset one pixel in, then the fill two pixels in. */
        bar_x = renderer->width / 2 - BOOT_BAR_W / 2;
        bar_y = renderer->height / 2 - BOOT_BAR_ABOVE_CENTRE;
        fill_w = progress * BOOT_BAR_PX_PER_PERCENT;
        es2_draw_solid_rect(
            renderer, bar_x, bar_y, BOOT_BAR_W, BOOT_BAR_H, 0xff000000u | BOOT_BAR_COLOR);
        es2_draw_solid_rect(
            renderer, bar_x + 1, bar_y + 1, BOOT_BAR_W - 2, BOOT_BAR_H - 2, 0xff000000u);
        if( fill_w > 0 )
            es2_draw_solid_rect(
                renderer,
                bar_x + BOOT_BAR_INSET,
                bar_y + BOOT_BAR_INSET,
                fill_w,
                BOOT_BAR_FILL_H,
                0xff000000u | BOOT_BAR_COLOR);
    }
    if( caption && caption[0] && caption_font_id >= 0 )
        es2_draw_boot_caption(renderer, caption_font_id, caption);
}

bool
es2p_render_frame_begin(struct TRSPK_Renderer_ES2* renderer)
{
    assert(renderer);
    if( !es2p_begin_frame(renderer, false, true) )
        return false;
    renderer->has_3d = false;
    renderer->in3d = false;
    renderer->in2d = false;
    renderer->frame_clock += 1.0;
    return true;
}

void
es2p_render_frame_commands(struct TRSPK_Renderer_ES2* renderer, struct ToriRS_Frame* frame)
{
    struct ToriRS_RenderCommand command;
    assert(renderer);
    assert(frame);
    while( ToriRS_FrameNextCommand(frame, &command) )
    {
        es2_prefetch_ahead(renderer, frame);
        es2p_dispatch(renderer, &command);
    }
}

void
es2p_render_frame_end(struct TRSPK_Renderer_ES2* renderer)
{
    assert(renderer);
#if defined(TORIRS_ANIM_CHAIN_CAPTURE)
    ToriDraw_AnimCaptureEndPass();
#endif
#if defined(TORIRS_PLACEMENT_CAPTURE)
    es2_placement_capture_end();
#endif
    if( renderer->in3d )
        es2p_end_3d(renderer);
    if( renderer->in2d )
        es2_end_2d(renderer);
    if( renderer->target_offscreen )
        es2_scale_target_present(renderer);
    es2_frame_census_end(renderer);

    es2_frame_readback(renderer);
}

void
es2p_render_frame_prefill(struct TRSPK_Renderer_ES2* renderer, uint64_t render_start_us)
{
    assert(renderer);
    /* The frame is drawn: what is left of the world builds' bake takes its
     * slice now. The painter draws a build from its CPU pages, so a stage
     * baked whole is a stage prepared. */
    es2_world_prefill(renderer, render_start_us, es2p_world_record_bake);
}

void
TRSPK_Renderer_ES2_PainterExecute(struct TRSPK_Renderer_ES2* renderer, struct ToriRS_RenderCommand const* command)
{
    es2p_dispatch(renderer, command);
}

void
TRSPK_Renderer_ES2_PainterRenderFrame(struct TRSPK_Renderer_ES2* renderer, struct ToriRS_Frame* frame)
{
    uint64_t render_start_us;
    assert(renderer);
    assert(frame);
    render_start_us = PlatformWindow_TicksUs();
    if( !es2p_render_frame_begin(renderer) )
        return;
    ToriRS_FrameBegin(frame);
    es2p_render_frame_commands(renderer, frame);
    ToriRS_FrameEnd(frame);
    es2p_render_frame_end(renderer);
    es2p_render_frame_prefill(renderer, render_start_us);
}

/* ---- lifetime ------------------------------------------------------------------------ */

/*
 * No depth bits: this path never reads or writes depth, and asking for a
 * buffer it will not use costs bandwidth on a tiler for nothing.
 */
bool
TRSPK_Renderer_ES2_PainterInit(
    struct TRSPK_Renderer_ES2* renderer,
    ToriPlatform_GLWindow* window,
    struct ToriDraw_Scene* scene)
{
    assert(renderer);
    assert(window);
    assert(scene);
    es2_zone_set_bake(renderer, es2p_zone_record_bake, NULL);
    return es2_init_gl(renderer, window, scene, 0, "painter");
}

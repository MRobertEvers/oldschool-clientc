/*
 * THE ZONED STATIC WORLD (2026-12-13): every GL3 renderer now takes its static
 * world as ZONES (core/trspk_zone.h, render/torirs_render.h's ZONE_BEGIN ..
 * WORLD_PRESENT): each zone baked once, zone-local, into a GL buffer of its
 * own (gl3_bake_buffer_create, gl3_bake_zone_upload), drawn through its own
 * vertex array with the zone's origin added by the world program
 * (u_zone_origin, gl3_bind_draw_binding); WORLD_PRESENT is the only swap. The
 * world build below stays empty on this lane -- the scene sends it no
 * BATCH3D_BEGIN / END / STAGE_BEGIN / SWAP -- and is kept for its shared
 * machinery. What follows describes the build as it was before zones.
 *
 * THE WORLD BUILD, PREPARED A SLICE AT A TIME (2026-11-12).
 *
 * A world build is a batch of ~18,500 element poses, ~700k faces, ~100 MB of
 * vertices. It used to be baked whole on the frame that received it, together
 * with every frame of every animated loc's tracks (ANIM_LOAD): 30-280 ms on
 * one frame. Now nothing is baked on arrival:
 *
 *   ADD          is a record (TRSPK_WorldRecord), baked after a frame by the
 *                bake scheduler (core/trspk_bake.h, gl3_world_prefill), never
 *                inside a draw: a draw of a pose not baked and uploaded yet
 *                draws nothing that frame (trspk_bake_hold).
 *   ANIM_LOAD    announces a track (TRSPK_AnimTrack); each pose is baked on the
 *                first draw that asks for it (gl3_bake_track_pose_os1).
 *   prefill      runs at the end of RenderFrame, after the frame is drawn, in
 *                what is left of the frame's work budget: up to
 *                prep_target_us (6 ms) of frame work, never more than
 *                prep_slice_us (4 ms), never less than prep_floor_us
 *                (2 ms), and prep_inplace_us (10 ms) while the drawn build
 *                has records left (trspk_world_build_slice_us). The unit is
 *                one record's bake; the clock is read before each, so a
 *                slice overruns by at most one model (measured max 0.3 ms).
 *
 * A BACKGROUND rebuild goes further: the next scene's build is prepared
 * beside the drawn one (`stage`, its GPU buffer `stage_group`) before the
 * swap, and the swap itself is O(1):
 *
 *   BATCH3D_STAGE_BEGIN  opens the stage (render/torirs_render.h has the
 *                        command contract). Its ADDs arrive in a few frames
 *                        (ToriDraw_SceneStageBatchStep, run by the world job).
 *   prefill              bakes the drawn build's records first, then the
 *                        stage's, and uploads the span it baked to the
 *                        stage's GPU buffer, one range per frame, from the
 *                        frame after its adds were all sent. The buffer is
 *                        made at STAGE_BEGIN and sized once before the first
 *                        bake (a fresh one stalled the swap 10-25 ms on this
 *                        driver when it was made there).
 *   prepared             when the stage is all baked and uploaded the
 *                        renderer says so (ToriDraw_SceneStageBatchMark-
 *                        Prepared); the world job waits for that, a frame at
 *                        a time, before it commits (bounded by its deadline).
 *   BATCH3D_SWAP         the stage and the drawn build change places, with
 *                        their GPU groups. The old build is dropped (records
 *                        reset, materials forgotten); its CPU storage and GPU
 *                        buffer are released by the next frame's step.
 *
 * A blocking rebuild sends BEGIN / ADD.. / END as it always has; it gets the
 * deferred bake but never a second build or a second buffer.
 *
 * The records, the two slots, the swap, the prefill's order and budget and
 * the track table are shared with the WebGL2 and GLES3 lanes
 * (core/trspk_world_build.h); what is here is the bake, the buffers, the
 * upload and the draw.
 */
#include "telemetry/telemetry.h"
#include "render/trspk_bake_telemetry.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "mem/torimem_toridraw.h"
#include "engine/boot_bar.h"
#include "platform/platform_sdl2_renderer_gl3.h"

#include "core/trspk_atlas.h"
#include "core/trspk_drawrangeex.h"
#include "core/trspk_drawrangelist.h"
#include "core/trspk_ibo.h"
#include "core/trspk_modelarena.h"
#include "core/trspk_pose.h"
#include "core/trspk_triangles.h"
#include "core/trspk_vbo.h"
#include "opengl3/opengl3_2d_shaders.h"
#include "opengl3/opengl3_sdlgl.h"
#include "opengl3/trspk_opengl3.h"
#include "perf/client_monitor.h"
#include "render/torirs_frame.h"
#include "render/torirs_pick.h"
#include "render/trspk_sprite.h"
#include "render/trspk_toridraw.h"

#include "toridraw.h"
#include "toridraw_font.h"
#include "toridraw_math.h"
#include "toridraw_model.h"
#include "toridraw_model_sprite.h"
#include "toridraw_scene.h"
#include "toridraw_sprite.h"
#include "toridraw_types.h"

#include "platform/platform_gl_context.h"
#include "platform/platform_gl_world_hold.u.h"
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform_sdl2_renderer_gl3_internal.h"
#include "platform/platform_sdl2_renderer_gl3zb.h"
#include "torirs_env.h"

#include <SDL_timer.h>

/* TORIRS_REBUILD_TIMING's clock: 0 when the timing is off, so a disabled
 * build pays one load and a branch per site. */

/* -----------------------------------------------------------------------
 * Helpers
 * ----------------------------------------------------------------------- */

/*
 * Interface art is always sampled nearest. The interface filter is not a
 * property of each sprite: a Linear or Bicubic interface is drawn 1:1 into the
 * interface layer and filtered once as a picture (gl3_ui_layer_composite), and
 * a Nearest one is nearest either way.
 */
static GLint
gl3_interface_filter(struct ToriPlatformSDL2_Renderer_GL3 const* renderer)
{
    (void)renderer;
    return GL_NEAREST;
}

/*
 * The 2D blend. Colour is ordinary straight-alpha "over"; alpha accumulates as
 * a + dst*(1-a). On the default framebuffer the alpha channel is never read.
 * In the interface layer, cleared to transparent black, the pair leaves the
 * layer holding premultiplied colour and coverage, which is what makes it
 * filterable without dark fringes and composable with (ONE, 1-SRC_ALPHA).
 */
static void
gl3_blend_ui(void)
{
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

/* One float input from `vbo_gpu`, when the linked program has it. */
static void
gl3_attrib(
    GLint location,
    GLint size,
    GLenum type,
    GLboolean normalized,
    GLsizei stride,
    uintptr_t offset)
{
    if( location < 0 )
        return;
    glEnableVertexAttribArray((GLuint)location);
    glVertexAttribPointer((GLuint)location, size, type, normalized, stride, (const void*)offset);
}

/*
 * Point the world attributes at `vbo_gpu`, read as `format` vertices from its
 * start (into the vertex array bound). GL3 indexes a whole buffer with 32-bit
 * indices, so a draw never shifts the pointers.
 *
 * The Post-TFA program reads three vertices (opengl3_os241tfa_vertex.h) through
 * the same float inputs: the int16 ones converted exactly, the widget's as
 * they are. An input a vertex does not carry is left off, and reads the
 * constant gl3_os241_attrib_constants set.
 */
static void
bind_vbo_attribs(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    GLuint vbo_gpu,
    enum TRSPK_VertexFormat format)
{
    GLsizei const stride = (GLsizei)trspk_vbo_vertex_size(format);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_gpu);
    switch( format )
    {
    case TRSPK_VERTEX_FORMAT_OPENGL3_OS1:
        gl3_attrib(renderer->a_position, 4, GL_FLOAT, GL_FALSE, stride,
            offsetof(struct TRSPK_VertexOpenGl3Os1, position));
        gl3_attrib(renderer->a_color, 4, GL_FLOAT, GL_FALSE, stride, offsetof(struct TRSPK_VertexOpenGl3Os1, color));
        gl3_attrib(renderer->a_texcoord, 2, GL_FLOAT, GL_FALSE, stride,
            offsetof(struct TRSPK_VertexOpenGl3Os1, texcoord));
        gl3_attrib(renderer->a_tex_id, 1, GL_FLOAT, GL_FALSE, stride, offsetof(struct TRSPK_VertexOpenGl3Os1, tex_id));
        gl3_attrib(
            renderer->a_uv_mode, 1, GL_FLOAT, GL_FALSE, stride, offsetof(struct TRSPK_VertexOpenGl3Os1, uv_mode));
        break;
    case TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA:
        gl3_attrib(renderer->a_position, 4, GL_SHORT, GL_FALSE, stride,
            offsetof(struct TRSPK_VertexES3Os241Tfa, position));
        gl3_attrib(renderer->a_color, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, offsetof(struct TRSPK_VertexES3Os241Tfa, rgba));
        gl3_attrib(renderer->a_texcoord, 2, GL_SHORT, GL_FALSE, stride,
            offsetof(struct TRSPK_VertexES3Os241Tfa, texcoord));
        break;
    case TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA_PROJECTOR:
        gl3_attrib(renderer->a_position, 4, GL_SHORT, GL_FALSE, stride,
            offsetof(struct TRSPK_VertexES3Os241TfaProjector, position));
        gl3_attrib(renderer->a_color, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride,
            offsetof(struct TRSPK_VertexES3Os241TfaProjector, rgba));
        gl3_attrib(renderer->a_proj_a, 4, GL_SHORT, GL_FALSE, stride,
            offsetof(struct TRSPK_VertexES3Os241TfaProjector, projector_p));
        gl3_attrib(renderer->a_proj_b, 4, GL_SHORT, GL_FALSE, stride,
            offsetof(struct TRSPK_VertexES3Os241TfaProjector, projector_p) + 4u * sizeof(int16_t));
        gl3_attrib(renderer->a_proj_c, 2, GL_SHORT, GL_FALSE, stride,
            offsetof(struct TRSPK_VertexES3Os241TfaProjector, projector_p) + 8u * sizeof(int16_t));
        break;
    case TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA_WIDGET:
        gl3_attrib(renderer->a_position, 4, GL_FLOAT, GL_FALSE, stride,
            offsetof(struct TRSPK_VertexOpenGl3Os241TfaWidget, position));
        gl3_attrib(renderer->a_color, 4, GL_FLOAT, GL_FALSE, stride,
            offsetof(struct TRSPK_VertexOpenGl3Os241TfaWidget, color));
        gl3_attrib(renderer->a_texcoord, 2, GL_FLOAT, GL_FALSE, stride,
            offsetof(struct TRSPK_VertexOpenGl3Os241TfaWidget, texcoord));
        break;
    default:
        assert(false && "not a GL3 vertex");
        break;
    }
}

/*
 * What a Post-TFA input that is not an array reads (context state, set once
 * per context after the program links): the projector zero -- U = 0, so a
 * COMMON or WIDGET vertex takes its texcoord, as a face with no projector
 * always did -- and the texcoord (1024, 1024) = 0.5 in s3.11, which a
 * PROJECTOR vertex reads only for a face with no projector. The GL default
 * (0, 0, 0, 1) would put 1 in U.x and send every common face down the
 * projector path. Since GL 3.1 a draw leaves the current values of enabled
 * arrays alone, so the projector vertex array's draws do not disturb them.
 */
static void
gl3_os241_attrib_constants(const struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    if( renderer->a_proj_a >= 0 )
        glVertexAttrib4f((GLuint)renderer->a_proj_a, 0.0f, 0.0f, 0.0f, 0.0f);
    if( renderer->a_proj_b >= 0 )
        glVertexAttrib4f((GLuint)renderer->a_proj_b, 0.0f, 0.0f, 0.0f, 0.0f);
    if( renderer->a_proj_c >= 0 )
        glVertexAttrib4f((GLuint)renderer->a_proj_c, 0.0f, 0.0f, 0.0f, 0.0f);
    if( renderer->a_texcoord >= 0 )
        glVertexAttrib4f((GLuint)renderer->a_texcoord, 1024.0f, 1024.0f, 0.0f, 1.0f);
}

/* Zone slot `zone`'s GL buffer entry (core/trspk_zone.h): it is up, so it
 * has one. */
static const struct GL3ZoneBuffer*
gl3_zone_buffer_of_zone(
    const struct ToriPlatformSDL2_Renderer_GL3* renderer,
    uint32_t zone)
{
    uint32_t const name = trspk_zone_get(renderer->bake.zones, zone)->buffer;
    assert(name > 0u);
    assert(name <= renderer->zone_buffer_count);
    return &renderer->zone_buffers[name - 1u];
}

GLuint
gl3_group_vao(
    const struct ToriPlatformSDL2_Renderer_GL3* renderer,
    uint32_t group)
{
    if( gl3_binding_is_zone(group) )
        return gl3_zone_buffer_of_zone(renderer, group - GL3_ZONE_BINDING)->vao;
    if( gl3_binding_is_zone_projector(group) )
        return gl3_zone_buffer_of_zone(renderer, group - GL3_ZONE_PROJECTOR_BINDING)->projector_vao;
    if( group == TRSPK_VBO_GROUP_WORLD_PROJECTOR )
        return renderer->groups[TRSPK_VBO_GROUP_WORLD].projector_vao;
    assert(group < GL3_GROUP_COUNT);
    return renderer->groups[group].vao;
}

/* u_zone_origin for a draw from `binding`: its zone's origin less the
 * presented window's base, zero for any other binding. Sent only when it
 * changes; the world program is current. */
static void
gl3_zone_origin_apply(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    uint32_t binding)
{
    int x = 0;
    int z = 0;
    if( gl3_binding_is_zone(binding) )
        trspk_zone_origin(renderer->bake.zones, binding - GL3_ZONE_BINDING, &x, &z);
    else if( gl3_binding_is_zone_projector(binding) )
        trspk_zone_origin(renderer->bake.zones, binding - GL3_ZONE_PROJECTOR_BINDING, &x, &z);
    if( renderer->zone_origin_set && renderer->zone_origin_x == x && renderer->zone_origin_z == z )
        return;
    /* Every world program declares it (shaders/vertex*.glsl). */
    assert(renderer->u_zone_origin >= 0);
    glUniform3f(renderer->u_zone_origin, (float)x, 0.0f, (float)z);
    renderer->zone_origin_x = x;
    renderer->zone_origin_z = z;
    renderer->zone_origin_set = true;
}

void
gl3_bind_draw_binding(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    uint32_t binding,
    GLuint* bound_vao)
{
    GLuint const vao = gl3_group_vao(renderer, binding);
    assert(bound_vao);
    if( vao != *bound_vao )
    {
        glBindVertexArray(vao);
        *bound_vao = vao;
    }
    gl3_zone_origin_apply(renderer, binding);
}

void
gl3_ibo_push(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    uint32_t binding,
    const uint32_t* indices,
    uint32_t count)
{
    /* The chain's node offset is the zone slot + 1 (0: not a zone); see
     * GL3_ZONE_BINDING. */
    if( gl3_binding_is_zone(binding) )
        trspk_ibochain_push32(
            renderer->ibo_chain, TRSPK_VBO_GROUP_WORLD, binding - GL3_ZONE_BINDING + 1u, indices, count);
    else if( gl3_binding_is_zone_projector(binding) )
        trspk_ibochain_push32(renderer->ibo_chain, TRSPK_VBO_GROUP_WORLD_PROJECTOR,
            binding - GL3_ZONE_PROJECTOR_BINDING + 1u, indices, count);
    else
    {
        assert(binding < TRSPK_DRAW_GROUP_COUNT);
        trspk_ibochain_push32(renderer->ibo_chain, binding, 0u, indices, count);
    }
}

/* The binding a draw range was pushed as (gl3_ibo_push). */
static uint32_t
gl3_range_binding(const struct TRSPK_DrawRange* range)
{
    if( range->base_offset == 0u )
        return range->group;
    assert(range->base_offset <= TRSPK_ZONE_CAP);
    if( range->group == TRSPK_VBO_GROUP_WORLD )
        return GL3_ZONE_BINDING + range->base_offset - 1u;
    assert(range->group == TRSPK_VBO_GROUP_WORLD_PROJECTOR);
    return GL3_ZONE_PROJECTOR_BINDING + range->base_offset - 1u;
}

/* A group's vertex array(s) over its buffer: the projector view too for a
 * Post-TFA world build. The element buffer is attached to each. */
static void
gl3_group_make_vaos(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3ModelGroup* g,
    bool world)
{
    glGenVertexArrays(1, &g->vao);
    glBindVertexArray(g->vao);
    bind_vbo_attribs(renderer, g->vbo_gpu, g->vbo_cpu->format);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, renderer->ebo);
    glBindVertexArray(0);
    if( !world || g->vbo_cpu->format != TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA )
        return;
    glGenVertexArrays(1, &g->projector_vao);
    glBindVertexArray(g->projector_vao);
    bind_vbo_attribs(renderer, g->vbo_gpu, TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA_PROJECTOR);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, renderer->ebo);
    glBindVertexArray(0);
}

/* A group's vertex arrays and buffer go back. */
static void
gl3_group_delete_gl(struct GL3ModelGroup* g)
{
    if( g->vao )
        glDeleteVertexArrays(1, &g->vao);
    if( g->projector_vao )
        glDeleteVertexArrays(1, &g->projector_vao);
    if( g->vbo_gpu )
        glDeleteBuffers(1, &g->vbo_gpu);
    g->vao = 0u;
    g->projector_vao = 0u;
    g->vbo_gpu = 0u;
    g->gpu_capacity = 0u;
}

static void
gl3_world_projectors_free(struct GL3ModelGroup* g);
static void
gl3_slot_table_upload(struct ToriPlatformSDL2_Renderer_GL3* renderer);

/*
 * Vertex-array objects, or the lack of them.
 *
 * WebGL1 has no VAOs — OES_vertex_array_object is an extension — so the
 * attribute state a VAO would have captured is simply re-established at every
 * bind. These three calls stand in for glBindVertexArray everywhere so the
 * renderer never has to know which it is doing.
 */
void
gl3_bind_group_attribs(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3ModelGroup* group,
    uint32_t base_vertex)
{
    (void)base_vertex; /* GL3 indexes the arena directly with 32-bit indices. */
    (void)renderer;
    glBindVertexArray(group->vao);
}


static void
gl3_bind_quad_attribs(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    glBindVertexArray(renderer->quad_vao);
}

static void
gl3_unbind_attribs(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    (void)renderer;
    glBindVertexArray(0);
}

/*
 * World uniforms.
 *
 * GL3 keeps them in a std140 uniform block; GLES2 has no uniform blocks, so
 * they are plain uniforms pushed while the program is current. Both paths
 * write the same CPU-side struct and both push it from the same place, which
 * is what keeps a matrix change from landing on one backend only.
 */
static void
gl3_set_world_uniforms(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    const TRSPK_UboWorld* u)
{
    renderer->ubo_cpu = *u;
    glBindBuffer(GL_UNIFORM_BUFFER, renderer->ubo);
    glBufferSubData(GL_UNIFORM_BUFFER, 0, (GLsizeiptr)sizeof(TRSPK_UboWorld), u);
    glBindBuffer(GL_UNIFORM_BUFFER, 0);
    glBindBufferRange(GL_UNIFORM_BUFFER, 0u, renderer->ubo, 0, (GLsizeiptr)renderer->ubo_bytes);
}

/** Make the current world uniforms visible to program3d (must be current). */
static void
gl3_push_world_uniforms(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    glBindBufferRange(GL_UNIFORM_BUFFER, 0u, renderer->ubo, 0, (GLsizeiptr)renderer->ubo_bytes);
}

static bool
gl3_check_error(const char* where)
{
    const GLenum err = glGetError();
    if( err == GL_NO_ERROR )
        return true;
    fprintf(stderr, "OpenGL3: %s: glGetError 0x%x\n", where, (unsigned)err);
    return false;
}

static GLuint
gl3_compile_shader(
    GLenum type,
    const char* src)
{
    GLuint shader = glCreateShader(type);
    if( shader == 0u )
    {
        fprintf(stderr, "OpenGL3: glCreateShader failed\n");
        return 0u;
    }
    glShaderSource(shader, 1, &src, NULL);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if( !ok )
    {
        char buf[512];
        glGetShaderInfoLog(shader, (GLsizei)sizeof(buf), NULL, buf);
        fprintf(stderr, "OpenGL3: shader compile failed: %s\n", buf);
        glDeleteShader(shader);
        return 0u;
    }
    if( !gl3_check_error("compile shader") )
    {
        glDeleteShader(shader);
        return 0u;
    }
    return shader;
}

static void
gl3_destroy_gl_resources(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    /* The zones' buffers and vertex arrays (gl3_bake_buffer_delete); every
     * zone with records is queued to be baked again. */
    trspk_bake_pool_release(&renderer->bake);
    if( renderer->program3d )
        glDeleteProgram(renderer->program3d);
    if( renderer->ubo )
        glDeleteBuffers(1, &renderer->ubo);
    if( renderer->ebo )
        glDeleteBuffers(1, &renderer->ebo);
    for( uint32_t gi = 0u; gi < GL3_GROUP_COUNT; ++gi )
        gl3_group_delete_gl(&renderer->groups[gi]);
    gl3_group_delete_gl(&renderer->stage_group);
    gl3_group_delete_gl(&renderer->widget_group);
    if( renderer->atlas_texture )
        glDeleteTextures(1, &renderer->atlas_texture);
    if( renderer->program2d )
        glDeleteProgram(renderer->program2d);
    if( renderer->sprite_atlas_texture )
        glDeleteTextures(1, &renderer->sprite_atlas_texture);
    for( int i = 0; i < GL3_ROTMASK_DEDICATED_CAP; i++ )
    {
        if( renderer->rotmask_slots[i].texture )
            glDeleteTextures(1, &renderer->rotmask_slots[i].texture);
        memset(&renderer->rotmask_slots[i], 0, sizeof(renderer->rotmask_slots[i]));
    }
    trspk_sprite_rotmask_bake_release(&renderer->rotmask_bake);
    renderer->rotmask_last_texture = 0u;
    if( renderer->white_texture )
        glDeleteTextures(1, &renderer->white_texture);
    if( renderer->chrome_texture )
        glDeleteTextures(1, &renderer->chrome_texture);
    if( renderer->quad_vao )
        glDeleteVertexArrays(1, &renderer->quad_vao);
    if( renderer->quad_vbo )
        glDeleteBuffers(1, &renderer->quad_vbo);
    for( int i = 0; i < TRSPK_GL3_FONT_CAP; i++ )
    {
        if( renderer->font_slots[i].texture )
            glDeleteTextures(1, &renderer->font_slots[i].texture);
    }
    renderer->program3d = 0u;
    renderer->program2d = 0u;
    renderer->ubo = 0u;
    renderer->ebo = 0u;
    renderer->atlas_texture = 0u;
    renderer->sprite_atlas_texture = 0u;
    renderer->white_texture = 0u;
    renderer->chrome_texture = 0u;
    renderer->chrome_texture_w = 0;
    renderer->chrome_texture_h = 0;
    platform_gl_world_hold_release(&renderer->world_hold);
    if( renderer->scale_fbo )
        glDeleteFramebuffers(1, &renderer->scale_fbo);
    if( renderer->scale_color_texture )
        glDeleteTextures(1, &renderer->scale_color_texture);
    if( renderer->scale_depth_stencil )
        glDeleteRenderbuffers(1, &renderer->scale_depth_stencil);
    renderer->scale_fbo = 0u;
    if( renderer->ui_layer_fbo )
        glDeleteFramebuffers(1, &renderer->ui_layer_fbo);
    if( renderer->ui_layer_texture )
        glDeleteTextures(1, &renderer->ui_layer_texture);
    if( renderer->ui_composite_program )
        glDeleteProgram(renderer->ui_composite_program);
    if( renderer->ui_composite_vao )
        glDeleteVertexArrays(1, &renderer->ui_composite_vao);
    if( renderer->ui_composite_vbo )
        glDeleteBuffers(1, &renderer->ui_composite_vbo);
    renderer->ui_layer_fbo = 0u;
    renderer->ui_layer_texture = 0u;
    renderer->ui_layer_w = 0;
    renderer->ui_layer_h = 0;
    renderer->ui_composite_program = 0u;
    renderer->ui_composite_vao = 0u;
    renderer->ui_composite_vbo = 0u;
    renderer->scale_color_texture = 0u;
    renderer->scale_depth_stencil = 0u;
    renderer->scale_fbo_w = 0;
    renderer->scale_fbo_h = 0;
    renderer->frame_used_scale_fbo = false;
}

static void
gl3_upload_sprite_atlas(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    if( !trspk_atlas_is_initialized(&renderer->sprite_atlas) )
        return;
    if( !trspk_atlas_is_dirty(&renderer->sprite_atlas) )
        return;
    if( !renderer->sprite_atlas.pixels || renderer->sprite_atlas.width == 0u ||
        renderer->sprite_atlas.height == 0u )
        return;

    if( !renderer->sprite_atlas_texture )
        glGenTextures(1, &renderer->sprite_atlas_texture);
    if( !renderer->sprite_atlas_texture )
        return;

    glBindTexture(GL_TEXTURE_2D, renderer->sprite_atlas_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl3_interface_filter(renderer));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl3_interface_filter(renderer));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    /*
     * Push only the rectangle that changed -- the discipline D3D9 has followed
     * since it was written (WINDOWS-D3D9-UPLOAD-001) and the one this path
     * lacked. The writers (trspk_atlas_update_rect) merge an exact dirty
     * rectangle; the upload used to ignore it and push the whole 2048^2 RGBA
     * atlas -- 16 MB -- on every dirty frame. The title flames dirty it EVERY
     * frame. A desktop bus hides that; the GLES2 lane, which shares this
     * function's shape, measured it at 60-70 ms of render per frame on the
     * phone. Rows are packed rather than GL_UNPACK_ROW_LENGTH'd so both GL
     * backends run one path and a bug in it cannot hide on the host nobody
     * tests.
     */
    {
        struct TRSPK_AtlasDirtyRect dirty;
        size_t need;

        if( !renderer->sprite_atlas_texture_allocated )
        {
            glTexImage2D(
                GL_TEXTURE_2D,
                0,
                TORIRS_GL_TEX_RGBA,
                (GLsizei)renderer->sprite_atlas.width,
                (GLsizei)renderer->sprite_atlas.height,
                0,
                GL_RGBA,
                GL_UNSIGNED_BYTE,
                renderer->sprite_atlas.pixels);
            renderer->sprite_atlas_texture_allocated = true;
            trspk_atlas_clear_dirty(&renderer->sprite_atlas);
            glBindTexture(GL_TEXTURE_2D, 0);
            return;
        }
        if( !trspk_atlas_get_dirty_rect(&renderer->sprite_atlas, &dirty) || dirty.w == 0u ||
            dirty.h == 0u )
        {
            trspk_atlas_clear_dirty(&renderer->sprite_atlas);
            glBindTexture(GL_TEXTURE_2D, 0);
            return;
        }
        need = (size_t)dirty.w * (size_t)dirty.h * 4u;
        if( need > renderer->atlas_stage_capacity )
        {
            size_t cap = renderer->atlas_stage_capacity ? renderer->atlas_stage_capacity : 65536u;
            uint8_t* grown;
            while( cap < need )
                cap *= 2u;
            grown = (uint8_t*)ToriMem_Realloc(ToriMem_Renderer(), renderer->atlas_stage, cap);
            assert(grown);
            renderer->atlas_stage = grown;
            renderer->atlas_stage_capacity = cap;
        }
        for( uint32_t y = 0u; y < dirty.h; y++ )
        {
            const uint8_t* src = renderer->sprite_atlas.pixels +
                                 (size_t)(dirty.y + y) * renderer->sprite_atlas.stride +
                                 (size_t)dirty.x * 4u;
            memcpy(renderer->atlas_stage + (size_t)y * dirty.w * 4u, src, (size_t)dirty.w * 4u);
        }
        glTexSubImage2D(
            GL_TEXTURE_2D,
            0,
            (GLint)dirty.x,
            (GLint)dirty.y,
            (GLsizei)dirty.w,
            (GLsizei)dirty.h,
            GL_RGBA,
            GL_UNSIGNED_BYTE,
            renderer->atlas_stage);
    }
    trspk_atlas_clear_dirty(&renderer->sprite_atlas);
    glBindTexture(GL_TEXTURE_2D, 0);
}

static void
gl3_apply_logical_scissor(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int logical_x,
    int logical_y,
    int logical_w,
    int logical_h)
{
    int gl_x = 0;
    int gl_y = 0;
    int gl_w = 0;
    int gl_h = 0;
    trspk_logical_rect_to_framebuffer(
        logical_x,
        logical_y,
        logical_w,
        logical_h,
        renderer->height,
        renderer->lb_x,
        renderer->lb_y,
        renderer->lb_w,
        renderer->lb_h,
        renderer->width,
        renderer->height,
        &gl_x,
        &gl_y,
        &gl_w,
        &gl_h);
    /* Letterbox scale can truncate thin logical rects to 0px; OpenGL accepts a
     * zero-size scissor (nothing draws) which Soft3D would still partially fill. */
    if( logical_w > 0 && gl_w < 1 )
        gl_w = 1;
    if( logical_h > 0 && gl_h < 1 )
        gl_h = 1;
    glEnable(GL_SCISSOR_TEST);
    glScissor(gl_x, gl_y, gl_w, gl_h);
}

static int
gl3_text_debug_enabled(void)
{
    static int cached = -1;
    if( cached < 0 )
        cached = ToriTelemetry_DebugEnv("TORIRS_GL3_TEXT_DEBUG") != NULL;
    return cached;
}

static void
gl3_flush_2d_batch(struct ToriPlatformSDL2_Renderer_GL3* renderer);

static void
gl3_batch2d_flush_if_needed(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    GLuint texture,
    int text_mode,
    bool uv_clamp,
    float const uv_bounds[4],
    int scissor_x,
    int scissor_y,
    int scissor_w,
    int scissor_h,
    uint32_t extra_verts);

static void
gl3_batch2d_append_verts(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    GLuint texture,
    int text_mode,
    bool uv_clamp,
    float const uv_bounds[4],
    int scissor_x,
    int scissor_y,
    int scissor_w,
    int scissor_h,
    struct GL3Vertex2D const* verts,
    uint32_t vert_count)
{
    gl3_batch2d_flush_if_needed(
        renderer,
        texture,
        text_mode,
        uv_clamp,
        uv_bounds,
        scissor_x,
        scissor_y,
        scissor_w,
        scissor_h,
        vert_count);

    struct GL3Batch2DState* b = &renderer->batch2d;
    b->texture = texture;
    b->text_mode = text_mode;
    b->uv_clamp = uv_clamp;
    if( uv_bounds )
    {
        b->uv_bounds[0] = uv_bounds[0];
        b->uv_bounds[1] = uv_bounds[1];
        b->uv_bounds[2] = uv_bounds[2];
        b->uv_bounds[3] = uv_bounds[3];
    }
    b->scissor_set = scissor_w > 0 && scissor_h > 0;
    if( b->scissor_set )
    {
        b->scissor_x = scissor_x;
        b->scissor_y = scissor_y;
        b->scissor_w = scissor_w;
        b->scissor_h = scissor_h;
    }

    memcpy(&b->verts[b->vert_count], verts, (size_t)vert_count * sizeof(struct GL3Vertex2D));
    b->vert_count += vert_count;
}

static void
gl3_set_draw_scissor(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int logical_x,
    int logical_y,
    int logical_w,
    int logical_h)
{
    renderer->draw_scissor_x = logical_x;
    renderer->draw_scissor_y = logical_y;
    renderer->draw_scissor_w = logical_w;
    renderer->draw_scissor_h = logical_h;
}

static void
gl3_batch2d_reset(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    struct GL3Batch2DState* b = &renderer->batch2d;
    b->vert_count = 0u;
    b->texture = 0u;
    b->text_mode = 0;
    b->uv_clamp = false;
    b->scissor_set = false;
}

static void
gl3_batch2d_free(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    ToriMem_Free(ToriMem_Renderer(), renderer->batch2d.verts);
    renderer->batch2d.verts = NULL;
    renderer->batch2d.vert_count = 0u;
}

static bool
gl3_batch2d_init(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    renderer->batch2d.verts = (struct GL3Vertex2D*)ToriMem_Alloc(
        ToriMem_Renderer(), (size_t)GL3_2D_BATCH_MAX_VERTS * sizeof(struct GL3Vertex2D));
    gl3_batch2d_reset(renderer);
    return true;
}

static bool
gl3_batch2d_scissor_matches(
    struct GL3Batch2DState const* b,
    int scissor_x,
    int scissor_y,
    int scissor_w,
    int scissor_h)
{
    const bool want_scissor = scissor_w > 0 && scissor_h > 0;
    if( want_scissor != b->scissor_set )
        return false;
    if( !want_scissor )
        return true;
    return b->scissor_x == scissor_x && b->scissor_y == scissor_y && b->scissor_w == scissor_w &&
           b->scissor_h == scissor_h;
}

static void
gl3_flush_2d_batch(struct ToriPlatformSDL2_Renderer_GL3* renderer);

static void
gl3_batch2d_flush_if_needed(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    GLuint texture,
    int text_mode,
    bool uv_clamp,
    float const uv_bounds[4],
    int scissor_x,
    int scissor_y,
    int scissor_w,
    int scissor_h,
    uint32_t extra_verts)
{
    struct GL3Batch2DState* b = &renderer->batch2d;
    if( b->vert_count == 0u )
    {
        b->texture = texture;
        b->text_mode = text_mode;
        b->uv_clamp = uv_clamp;
        if( uv_bounds )
        {
            b->uv_bounds[0] = uv_bounds[0];
            b->uv_bounds[1] = uv_bounds[1];
            b->uv_bounds[2] = uv_bounds[2];
            b->uv_bounds[3] = uv_bounds[3];
        }
        b->scissor_set = scissor_w > 0 && scissor_h > 0;
        if( b->scissor_set )
        {
            b->scissor_x = scissor_x;
            b->scissor_y = scissor_y;
            b->scissor_w = scissor_w;
            b->scissor_h = scissor_h;
        }
        return;
    }

    bool const state_changed = b->texture != texture || b->text_mode != text_mode ||
                               b->uv_clamp != uv_clamp ||
                               !gl3_batch2d_scissor_matches(b, scissor_x, scissor_y, scissor_w, scissor_h);
    bool const uv_bounds_changed =
        uv_clamp &&
        (b->uv_bounds[0] != uv_bounds[0] || b->uv_bounds[1] != uv_bounds[1] ||
         b->uv_bounds[2] != uv_bounds[2] || b->uv_bounds[3] != uv_bounds[3]);

    /* TORIRS_GL3_BATCH_DEBUG=1: which of the four state changes is actually
     * breaking the 2D batch. The flush count alone says the UI costs 150 GPU
     * synchronisation points a frame but not which one to merge away, and the
     * four have completely different fixes — a texture split wants atlasing, a
     * scissor split wants the clip stack flattened. */
    /* Cached: this runs once per quad appended, which is thousands of times a
     * frame — a getenv there would cost more than the thing it measures. */
    static int batch_debug = -1;
    if( batch_debug < 0 )
        batch_debug = ToriTelemetry_DebugEnv("TORIRS_GL3_BATCH_DEBUG") != NULL;
    if( batch_debug )
    {
        static long tex, mode, clamp, scissor, bounds, full, total;
        if( b->texture != texture )
            tex++;
        else if( b->text_mode != text_mode )
            mode++;
        else if( b->uv_clamp != uv_clamp )
            clamp++;
        else if( !gl3_batch2d_scissor_matches(b, scissor_x, scissor_y, scissor_w, scissor_h) )
            scissor++;
        else if( uv_bounds_changed )
            bounds++;
        else if( b->vert_count + extra_verts > GL3_2D_BATCH_MAX_VERTS )
            full++;
        if( (state_changed || uv_bounds_changed ||
             b->vert_count + extra_verts > GL3_2D_BATCH_MAX_VERTS) &&
            ++total % 20000 == 0 )
            fprintf(stderr,
                    "gl3_batch_break: total=%ld texture=%ld scissor=%ld text_mode=%ld "
                    "uv_clamp=%ld uv_bounds=%ld batch_full=%ld\n",
                    total, tex, scissor, mode, clamp, bounds, full);
    }

    if( state_changed || uv_bounds_changed || b->vert_count + extra_verts > GL3_2D_BATCH_MAX_VERTS )
        gl3_flush_2d_batch(renderer);
}

static void
gl3_batch2d_append_quad(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    GLuint texture,
    int text_mode,
    bool uv_clamp,
    float const uv_bounds[4],
    int scissor_x,
    int scissor_y,
    int scissor_w,
    int scissor_h,
    float x0,
    float y0,
    float x1,
    float y1,
    float u0,
    float v0,
    float u1,
    float v1,
    float const rgba[4])
{
    gl3_batch2d_flush_if_needed(
        renderer,
        texture,
        text_mode,
        uv_clamp,
        uv_bounds,
        scissor_x,
        scissor_y,
        scissor_w,
        scissor_h,
        6u);

    struct GL3Batch2DState* b = &renderer->batch2d;
    b->texture = texture;
    b->text_mode = text_mode;
    b->uv_clamp = uv_clamp;
    if( uv_bounds )
    {
        b->uv_bounds[0] = uv_bounds[0];
        b->uv_bounds[1] = uv_bounds[1];
        b->uv_bounds[2] = uv_bounds[2];
        b->uv_bounds[3] = uv_bounds[3];
    }
    b->scissor_set = scissor_w > 0 && scissor_h > 0;
    if( b->scissor_set )
    {
        b->scissor_x = scissor_x;
        b->scissor_y = scissor_y;
        b->scissor_w = scissor_w;
        b->scissor_h = scissor_h;
    }

    struct GL3Vertex2D* dst = &b->verts[b->vert_count];
    dst[0] = (struct GL3Vertex2D){ { x0, y0 }, { u0, v0 }, { rgba[0], rgba[1], rgba[2], rgba[3] } };
    dst[1] = (struct GL3Vertex2D){ { x1, y0 }, { u1, v0 }, { rgba[0], rgba[1], rgba[2], rgba[3] } };
    dst[2] = (struct GL3Vertex2D){ { x1, y1 }, { u1, v1 }, { rgba[0], rgba[1], rgba[2], rgba[3] } };
    dst[3] = (struct GL3Vertex2D){ { x0, y0 }, { u0, v0 }, { rgba[0], rgba[1], rgba[2], rgba[3] } };
    dst[4] = (struct GL3Vertex2D){ { x1, y1 }, { u1, v1 }, { rgba[0], rgba[1], rgba[2], rgba[3] } };
    dst[5] = (struct GL3Vertex2D){ { x0, y1 }, { u0, v1 }, { rgba[0], rgba[1], rgba[2], rgba[3] } };
    b->vert_count += 6u;
}

/*
 * Stream `count` vertices into the 2D ring and return the vertex they start at,
 * for glDrawArrays' `first`.
 *
 * The reason this is not a glBufferSubData at offset 0 is the whole cost of the
 * 2D pass. Rewriting the same range the previous glDrawArrays is still reading
 * forces the driver to reconcile the two, and Apple's GL-over-Metal driver does
 * that by flushing the context and blocking on a semaphore until the GPU
 * drains: profiling the Inferno showed ~150 flushes a frame and 39% of the main
 * thread parked in semaphore_wait_trap underneath gl3_flush_2d_batch.
 *
 * Appending instead means each draw reads bytes nothing is about to overwrite.
 * That alone is not enough, though, and the measurement is why this uses a
 * mapped write rather than the obvious glBufferSubData at the new offset:
 * Apple's driver tracks pending references per *buffer*, not per range, so a
 * SubData anywhere in a buffer some queued draw still references flushes the
 * whole context regardless of how far the write is from what is being read.
 * Appending with SubData measured exactly as slow as rewriting offset zero.
 *
 * GL_MAP_UNSYNCHRONIZED_BIT is the way to say "I have already proved this
 * range is dead, do not wait for anything" — which the ring is what proves.
 * The buffer is only recycled when the head wraps, and that is done with a
 * NULL glBufferData: orphaning tells the driver the old contents are dead, so
 * it hands back fresh storage instead of waiting for the draws still reading.
 */
static uint32_t
gl3_quad_ring_upload(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3Vertex2D const* verts,
    uint32_t count)
{
    size_t const stride = sizeof(struct GL3Vertex2D);
    uint32_t first;
    void* mapped;

    if( count > GL3_2D_RING_VERTS )
        count = GL3_2D_RING_VERTS;
    if( renderer->quad_ring_head + count > GL3_2D_RING_VERTS )
    {
        glBufferData(
            GL_ARRAY_BUFFER,
            (GLsizeiptr)((size_t)GL3_2D_RING_VERTS * stride),
            NULL,
            GL_STREAM_DRAW);
        renderer->quad_ring_head = 0u;
    }
    first = renderer->quad_ring_head;

    mapped = glMapBufferRange(
        GL_ARRAY_BUFFER,
        (GLintptr)((size_t)first * stride),
        (GLsizeiptr)((size_t)count * stride),
        GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT);
    if( mapped )
    {
        memcpy(mapped, verts, (size_t)count * stride);
        glUnmapBuffer(GL_ARRAY_BUFFER);
    }
    else
    {
        /* A driver that refuses the map still has to draw something correct;
         * the stall is a performance defect, not a correctness one. */
        glBufferSubData(
            GL_ARRAY_BUFFER,
            (GLintptr)((size_t)first * stride),
            (GLsizeiptr)((size_t)count * stride),
            verts);
    }
    renderer->quad_ring_head = first + count;
    return first;
}

static void
gl3_flush_2d_batch(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    struct GL3Batch2DState* b = &renderer->batch2d;
    uint32_t first;
    if( b->vert_count == 0u )
        return;

    /* Counted here rather than at the call sites because most flushes are not
     * calls at all: gl3_batch2d_flush_if_needed breaks the batch whenever the
     * texture, scissor, text mode or uv bounds change, so the per-frame count
     * is a property of the UI's draw order and nothing else reports it. It
     * matters because each flush ends in a glBufferSubData over the *same*
     * quad_vbo range this function is about to draw from, which is a GPU
     * synchronisation point on drivers that will not orphan the buffer. */

    if( b->scissor_set )
    {
        if( gl3_text_debug_enabled() && b->text_mode )
        {
            int gl_x = 0;
            int gl_y = 0;
            int gl_w = 0;
            int gl_h = 0;
            trspk_logical_rect_to_framebuffer(
                b->scissor_x,
                b->scissor_y,
                b->scissor_w,
                b->scissor_h,
                renderer->height,
                renderer->lb_x,
                renderer->lb_y,
                renderer->lb_w,
                renderer->lb_h,
                renderer->width,
                renderer->height,
                &gl_x,
                &gl_y,
                &gl_w,
                &gl_h);
            fprintf(
                stderr,
                "gl3_flush_2d_batch: text verts=%u tex=%u scissor_log=%d,%d %dx%d "
                "scissor_fb=%d,%d %dx%d lb=%d,%d %dx%d\n",
                b->vert_count,
                (unsigned)b->texture,
                b->scissor_x,
                b->scissor_y,
                b->scissor_w,
                b->scissor_h,
                gl_x,
                gl_y,
                gl_w,
                gl_h,
                renderer->lb_x,
                renderer->lb_y,
                renderer->lb_w,
                renderer->lb_h);
        }
        gl3_apply_logical_scissor(renderer, b->scissor_x, b->scissor_y, b->scissor_w, b->scissor_h);
    }
    else
        glDisable(GL_SCISSOR_TEST);

    gl3_blend_ui();
    glUseProgram(renderer->program2d);
    glUniformMatrix4fv(renderer->u2d_projection, 1, GL_FALSE, renderer->proj2d);
    gl3_bind_quad_attribs(renderer);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, b->texture);
    glUniform1i(renderer->u2d_texture, 0);
    if( renderer->u2d_text_mode >= 0 )
        glUniform1i(renderer->u2d_text_mode, b->text_mode);
    if( renderer->u2d_uv_clamp >= 0 )
        glUniform1i(renderer->u2d_uv_clamp, b->uv_clamp ? 1 : 0);
    if( b->uv_clamp && renderer->u2d_uv_bounds >= 0 )
        glUniform4f(
            renderer->u2d_uv_bounds, b->uv_bounds[0], b->uv_bounds[1], b->uv_bounds[2], b->uv_bounds[3]);

    glBindBuffer(GL_ARRAY_BUFFER, renderer->quad_vbo);
    first = gl3_quad_ring_upload(renderer, b->verts, b->vert_count);
    glDrawArrays(GL_TRIANGLES, (GLint)first, (GLsizei)b->vert_count);

    if( gl3_text_debug_enabled() && b->text_mode )
        gl3_check_error("2d flush text");

    b->vert_count = 0u;
}

static void
gl3_draw_textured_quad_immediate(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    float x0,
    float y0,
    float x1,
    float y1,
    float u0,
    float v0,
    float u1,
    float v1,
    float const rgba[4])
{
    struct GL3Vertex2D verts[6] = {
        { { x0, y0 }, { u0, v0 }, { rgba[0], rgba[1], rgba[2], rgba[3] } },
        { { x1, y0 }, { u1, v0 }, { rgba[0], rgba[1], rgba[2], rgba[3] } },
        { { x1, y1 }, { u1, v1 }, { rgba[0], rgba[1], rgba[2], rgba[3] } },
        { { x0, y0 }, { u0, v0 }, { rgba[0], rgba[1], rgba[2], rgba[3] } },
        { { x1, y1 }, { u1, v1 }, { rgba[0], rgba[1], rgba[2], rgba[3] } },
        { { x0, y1 }, { u0, v1 }, { rgba[0], rgba[1], rgba[2], rgba[3] } },
    };
    glBindBuffer(GL_ARRAY_BUFFER, renderer->quad_vbo);
    glDrawArrays(GL_TRIANGLES, (GLint)gl3_quad_ring_upload(renderer, verts, 6u), 6);
}

static void
gl3_draw_textured_quad(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    GLuint texture,
    int text_mode,
    bool uv_clamp,
    float const uv_bounds[4],
    float x0,
    float y0,
    float x1,
    float y1,
    float u0,
    float v0,
    float u1,
    float v1,
    float const rgba[4])
{
    gl3_batch2d_append_quad(
        renderer,
        texture,
        text_mode,
        uv_clamp,
        uv_bounds,
        renderer->draw_scissor_x,
        renderer->draw_scissor_y,
        renderer->draw_scissor_w,
        renderer->draw_scissor_h,
        x0,
        y0,
        x1,
        y1,
        u0,
        v0,
        u1,
        v1,
        rgba);
}

static void
gl3_draw_textured_quad_uv4(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    float const pos[4][2],
    float const uv[4][2],
    float const rgba[4])
{
    struct GL3Vertex2D verts[6] = {
        { { pos[0][0], pos[0][1] },
         { uv[0][0], uv[0][1] },
         { rgba[0], rgba[1], rgba[2], rgba[3] } },
        { { pos[1][0], pos[1][1] },
         { uv[1][0], uv[1][1] },
         { rgba[0], rgba[1], rgba[2], rgba[3] } },
        { { pos[2][0], pos[2][1] },
         { uv[2][0], uv[2][1] },
         { rgba[0], rgba[1], rgba[2], rgba[3] } },
        { { pos[0][0], pos[0][1] },
         { uv[0][0], uv[0][1] },
         { rgba[0], rgba[1], rgba[2], rgba[3] } },
        { { pos[2][0], pos[2][1] },
         { uv[2][0], uv[2][1] },
         { rgba[0], rgba[1], rgba[2], rgba[3] } },
        { { pos[3][0], pos[3][1] },
         { uv[3][0], uv[3][1] },
         { rgba[0], rgba[1], rgba[2], rgba[3] } },
    };
    gl3_batch2d_append_verts(
        renderer,
        renderer->sprite_atlas_texture,
        0,
        false,
        NULL,
        renderer->draw_scissor_x,
        renderer->draw_scissor_y,
        renderer->draw_scissor_w,
        renderer->draw_scissor_h,
        verts,
        6u);
}


static void
gl3_draw_sprite_rotated(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command,
    struct ToriDraw_Sprite* sp,
    float u0,
    float v0,
    float u1,
    float v1,
    float const rgba[4])
{
    const int dst_x = command->u.sprite.x;
    const int dst_y = command->u.sprite.y;
    const int dst_w = command->u.sprite.w > 0 ? command->u.sprite.w : sp->width;
    const int dst_h = command->u.sprite.h > 0 ? command->u.sprite.h : sp->height;
    if( dst_w <= 0 || dst_h <= 0 )
        return;

    float pos[4][2];
    float uv[4][2];
    trspk_sprite_rotated_corners(
        dst_x,
        dst_y,
        dst_w,
        dst_h,
        command->u.sprite.dst_anchor_x,
        command->u.sprite.dst_anchor_y,
        command->u.sprite.src_anchor_x,
        command->u.sprite.src_anchor_y,
        sp->crop_width > 0 ? sp->crop_width : sp->width,
        sp->crop_height > 0 ? sp->crop_height : sp->height,
        command->u.sprite.rotation_r2pi2048,
        u0,
        v0,
        u1,
        v1,
        pos,
        uv);

    gl3_draw_textured_quad_uv4(renderer, pos, uv, rgba);
}


static int
gl3_sprite_slot_index(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int scene_id,
    bool create)
{
    int free_idx = -1;
    for( int i = 0; i < TRSPK_GL3_SPRITE_CAP; i++ )
    {
        if( renderer->sprite_slots[i].scene_id == scene_id )
            return i;
        if( free_idx < 0 && renderer->sprite_slots[i].scene_id <= 0 )
            free_idx = i;
    }
    if( !create )
        return -1;
    if( free_idx < 0 )
    {
        renderer->sprite_sheet_full = true;
        return -1;
    }
    renderer->sprite_slots[free_idx].scene_id = scene_id;
    renderer->sprite_slots[free_idx].count = 0;
    ToriMem_Free(ToriMem_Renderer(), renderer->sprite_slots[free_idx].uvs);
    ToriMem_Free(ToriMem_Renderer(), renderer->sprite_slots[free_idx].loaded);
    /* The tiles belong to whatever sprite used to live in this slot;
     * reusing them for a different id would overwrite it. */
    ToriMem_Free(ToriMem_Renderer(), renderer->sprite_slots[free_idx].tiles);
    renderer->sprite_slots[free_idx].tiles = NULL;
    renderer->sprite_slots[free_idx].uvs = NULL;
    renderer->sprite_slots[free_idx].loaded = NULL;
    return free_idx;
}

/*
 * ToriDraw sprite pixels -> what GL uploads.
 *
 * Two conversions, and skipping either is invisible in a software rasterizer
 * and fatal here. A ToriDraw pixel is an ARGB int, which little-endian memory
 * lays out as B,G,R,A — GL_RGBA wants R,G,B,A, so the channels swap. And the
 * alpha is a *convention*, not a value: much of what the client bakes (the
 * minimap pixmap among it) carries alpha 0 throughout, because Soft3D writes
 * into an opaque framebuffer and never reads it back. An explicit alpha wins;
 * a pixel with none is opaque unless it is fully black, which is the
 * transparent key.
 *
 * Uploading such a buffer raw gives a texture that is entirely transparent and
 * has red and blue swapped — which is exactly what the minimap did: its ground
 * vanished under the 2D shader's alpha discard while the overlay dots, which
 * come through the path below that does convert, kept drawing.
 *
 * Safe in place (src == dst).
 */
static uint32_t*
gl3_clamp_to_nominal(
    uint32_t const* src,
    int src_w,
    int src_h,
    int src_ox,
    int src_oy,
    int nominal_w,
    int nominal_h)
{
    uint32_t* dst;
    int y;
    int x;
    if( nominal_w <= 0 || nominal_h <= 0 || src_w <= 0 || src_h <= 0 )
        return NULL;
    assert(src);
    dst = TORIDRAW_CALLOC((size_t)nominal_w * (size_t)nominal_h, sizeof(uint32_t));
    assert(dst);
    for( y = 0; y < src_h; y++ )
    {
        int dst_y = y + src_oy;
        if( dst_y < 0 || dst_y >= nominal_h )
            continue;
        for( x = 0; x < src_w; x++ )
        {
            int dst_x = x + src_ox;
            if( dst_x < 0 || dst_x >= nominal_w )
                continue;
            dst[dst_y * nominal_w + dst_x] = src[y * src_w + x];
        }
    }
    return dst;
}

static bool
gl3_sprite_upload_rgba(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    uint8_t const* crop_pixels,
    uint32_t src_stride,
    int upload_w,
    int upload_h,
    struct GL3SpriteTile* tile_io,
    float* out_uv)
{
    struct TRSPK_AtlasTile tile;

    /* Overwrite the tile this sprite already holds when the replacement
     * is the same size, and only ask the packer for a new one otherwise.
     * Without this a sprite replaced every frame walks the sheet until
     * inserts fail and it silently stops drawing. */
    if( tile_io && tile_io->valid && tile_io->tile.w == (uint32_t)upload_w &&
        tile_io->tile.h == (uint32_t)upload_h )
    {
        if( !trspk_atlas_update_rect(
                &renderer->sprite_atlas,
                tile_io->tile.x,
                tile_io->tile.y,
                crop_pixels,
                src_stride,
                (uint32_t)upload_w,
                (uint32_t)upload_h) )
            return false;
        tile = tile_io->tile;
    }
    else
    {
        if( !trspk_atlas_binpack_insert(
                &renderer->sprite_atlas,
                crop_pixels,
                src_stride,
                (uint32_t)upload_w,
                (uint32_t)upload_h,
                &tile) )
        {
            renderer->sprite_sheet_full = true;
            return false;
        }
        if( tile_io )
        {
            tile_io->tile = tile;
            tile_io->valid = 1u;
        }
    }
    out_uv[0] = tile.u_start;
    out_uv[1] = tile.v_start;
    out_uv[2] = tile.u_end;
    out_uv[3] = tile.v_end;
    gl3_upload_sprite_atlas(renderer);
    return true;
}

static bool
gl3_sprite_prepare_pixels(
    struct ToriDraw_Sprite* sp,
    uint32_t** out_px,
    int* out_w,
    int* out_h,
    int* out_ox,
    int* out_oy)
{
    int sw;
    int sh;
    int ox;
    int oy;
    size_t pixel_count;
    uint32_t* spr_px;
    assert(sp);
    if( !sp->pixels_argb || sp->width <= 0 || sp->height <= 0 )
        return false;
    sw = sp->width;
    sh = sp->height;
    ox = sp->crop_x;
    oy = sp->crop_y;
    pixel_count = (size_t)sw * (size_t)sh;
    /* lib:toridraw: the variant path hands this to ToriDraw_SpriteTransformPixels
     * and the outline/shadow builders, which free it and return their own. */
    spr_px = TORIDRAW_MALLOC(pixel_count * sizeof(uint32_t));
    memcpy(spr_px, sp->pixels_argb, pixel_count * sizeof(uint32_t));
    *out_px = spr_px;
    *out_w = sw;
    *out_h = sh;
    *out_ox = ox;
    *out_oy = oy;
    return true;
}

static struct GL3SpriteVariant*
gl3_sprite_find_variant(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand_Sprite const* cmd,
    bool create)
{
    struct GL3SpriteVariant* free_variant = NULL;
    uint8_t const if3_transform = (uint8_t)(cmd->if3 && !cmd->tiled);
    for( size_t i = 0; i < GL3_SPRITE_VARIANT_CAP; i++ )
    {
        struct GL3SpriteVariant* v = &renderer->sprite_variants[i];
        if( !v->valid )
        {
            if( !free_variant )
                free_variant = v;
            continue;
        }
        if( v->scene_id == cmd->scene_id && v->atlas_index == cmd->atlas_index &&
            v->outline == cmd->outline && v->graphic_shadow == cmd->graphic_shadow &&
            v->angle == cmd->sprite_angle_r2pi65536 && v->flip_h == cmd->flip_h &&
            v->flip_v == cmd->flip_v && v->if3_transform == if3_transform )
            return v;
    }
    if( !create )
        return NULL;
    if( !free_variant )
    {
        renderer->sprite_sheet_full = true;
        return NULL;
    }
    memset(free_variant, 0, sizeof(*free_variant));
    free_variant->scene_id = cmd->scene_id;
    free_variant->atlas_index = cmd->atlas_index;
    free_variant->outline = cmd->outline;
    free_variant->graphic_shadow = cmd->graphic_shadow;
    free_variant->angle = cmd->sprite_angle_r2pi65536;
    free_variant->flip_h = cmd->flip_h;
    free_variant->flip_v = cmd->flip_v;
    free_variant->if3_transform = if3_transform;
    return free_variant;
}

static bool
gl3_sprite_ensure_base(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int scene_id,
    int atlas_index,
    struct ToriDraw_Sprite** out_sprite,
    float* out_uv)
{
    struct ToriDraw_Sprite** sprites = NULL;
    int count = 0;
    int slot_i;
    struct GL3SpriteSlot* slot;
    struct ToriDraw_Sprite* sp;
    if( scene_id <= 0 || !renderer->scene )
        return false;
    sprites = ToriDraw_SceneSpriteGet(renderer->scene, scene_id, &count);
    if( !sprites || atlas_index < 0 || atlas_index >= count )
        return false;
    sp = sprites[atlas_index];
    if( !sp || !sp->pixels_argb )
        return false;
    slot_i = gl3_sprite_slot_index(renderer, scene_id, true);
    if( slot_i < 0 )
        return false;
    slot = &renderer->sprite_slots[slot_i];
    if( slot->count != count )
    {
        slot->count = count;
        ToriMem_Free(ToriMem_Renderer(), slot->uvs);
        ToriMem_Free(ToriMem_Renderer(), slot->loaded);
        ToriMem_Free(ToriMem_Renderer(), slot->tiles);
        slot->uvs = ToriMem_Calloc(ToriMem_Renderer(), (size_t)count * 4u, sizeof(float));
        slot->loaded = ToriMem_Calloc(ToriMem_Renderer(), (size_t)count, sizeof(uint8_t));
        slot->tiles = ToriMem_Calloc(ToriMem_Renderer(), (size_t)count, sizeof(*slot->tiles));
        assert(slot->uvs);
        assert(slot->loaded);
        assert(slot->tiles);
    }
    if( slot->loaded[atlas_index] )
    {
        *out_sprite = sp;
        out_uv[0] = slot->uvs[atlas_index * 4 + 0];
        out_uv[1] = slot->uvs[atlas_index * 4 + 1];
        out_uv[2] = slot->uvs[atlas_index * 4 + 2];
        out_uv[3] = slot->uvs[atlas_index * 4 + 3];
        return true;
    }
    {
        int upload_x = 0;
        int upload_y = 0;
        int upload_w = sp->width;
        int upload_h = sp->height;
        uint32_t* rgba = ToriMem_Alloc(
            ToriMem_Renderer(), (size_t)sp->width * (size_t)sp->height * sizeof(uint32_t));
        float uv[4];
        trspk_sprite_argb_to_rgba_for(
            sp->alpha_channel,
            (uint32_t const*)sp->pixels_argb, rgba, (size_t)sp->width * (size_t)sp->height);
        if( sp->crop_width > 0 &&
            (sp->crop_width < sp->width || sp->crop_height < sp->height) )
        {
            upload_x = sp->crop_x;
            upload_y = sp->crop_y;
            upload_w = sp->crop_width;
            upload_h = sp->crop_height;
        }
        if( !gl3_sprite_upload_rgba(
                renderer,
                (uint8_t const*)rgba +
                    ((size_t)upload_y * (size_t)sp->width + (size_t)upload_x) * 4u,
                (uint32_t)sp->width * 4u,
                upload_w,
                upload_h,
                &slot->tiles[atlas_index], uv) )
        {
            ToriMem_Free(ToriMem_Renderer(), rgba);
            return false;
        }
        ToriMem_Free(ToriMem_Renderer(), rgba);
        slot->uvs[atlas_index * 4 + 0] = uv[0];
        slot->uvs[atlas_index * 4 + 1] = uv[1];
        slot->uvs[atlas_index * 4 + 2] = uv[2];
        slot->uvs[atlas_index * 4 + 3] = uv[3];
        slot->loaded[atlas_index] = 1u;
    }
    *out_sprite = sp;
    out_uv[0] = slot->uvs[atlas_index * 4 + 0];
    out_uv[1] = slot->uvs[atlas_index * 4 + 1];
    out_uv[2] = slot->uvs[atlas_index * 4 + 2];
    out_uv[3] = slot->uvs[atlas_index * 4 + 3];
    return true;
}

static bool
gl3_sprite_ensure_variant(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand_Sprite const* cmd,
    struct ToriDraw_Sprite** out_sprite,
    float* out_uv,
    int* out_ox,
    int* out_oy,
    int* out_sw,
    int* out_sh)
{
    struct ToriDraw_Sprite* sp = NULL;
    float base_uv[4];
    struct GL3SpriteVariant* variant;
    uint32_t* spr_px = NULL;
    int sw;
    int sh;
    int ox;
    int oy;
    int nominal_w;
    int nominal_h;
    if( !gl3_sprite_ensure_base(renderer, cmd->scene_id, cmd->atlas_index, &sp, base_uv) )
        return false;
    /* `trans` is not baked: every draw applies it as vertex alpha, as GLES2
     * and D3D9 do. Baking it too drew a trans=100 sprite at 37%, not 61%. */
    if( cmd->outline <= 0 && cmd->graphic_shadow == 0 && !cmd->flip_h && !cmd->flip_v &&
        cmd->sprite_angle_r2pi65536 == 0 )
    {
        *out_sprite = sp;
        out_uv[0] = base_uv[0];
        out_uv[1] = base_uv[1];
        out_uv[2] = base_uv[2];
        out_uv[3] = base_uv[3];
        *out_ox = sp->crop_x;
        *out_oy = sp->crop_y;
        *out_sw = sp->width;
        *out_sh = sp->height;
        return true;
    }
    variant = gl3_sprite_find_variant(renderer, cmd, true);
    if( !variant )
        return false;
    if( variant->valid )
    {
        *out_sprite = sp;
        out_uv[0] = variant->u0;
        out_uv[1] = variant->v0;
        out_uv[2] = variant->u1;
        out_uv[3] = variant->v1;
        *out_ox = variant->ox;
        *out_oy = variant->oy;
        *out_sw = variant->sw;
        *out_sh = variant->sh;
        return true;
    }
    if( !gl3_sprite_prepare_pixels(sp, &spr_px, &sw, &sh, &ox, &oy) )
        return false;
    nominal_w = sp->width;
    nominal_h = sp->height;
    if( cmd->outline > 0 )
    {
        int sw2 = 0;
        int sh2 = 0;
        uint32_t* outlined =
            ToriDraw_SpriteNewGraphicOutline(spr_px, sw, sh, cmd->outline, &sw2, &sh2);
        if( outlined )
        {
            TORIDRAW_FREE(spr_px);
            spr_px = outlined;
            sw = sw2;
            sh = sh2;
        }
    }
    if( cmd->graphic_shadow != 0 )
    {
        int sw2 = 0;
        int sh2 = 0;
        uint32_t* shadowed =
            ToriDraw_SpriteNewGraphicShadow(spr_px, sw, sh, cmd->graphic_shadow, &sw2, &sh2);
        if( shadowed )
        {
            TORIDRAW_FREE(spr_px);
            spr_px = shadowed;
            sw = sw2;
            sh = sh2;
        }
    }
    if( cmd->if3 && !cmd->tiled )
    {
        ToriDraw_SpriteTransformPixels(&spr_px, &sw, &sh, cmd->flip_h, cmd->flip_v, 0);
        if( ox != 0 || oy != 0 || sw != nominal_w || sh != nominal_h )
        {
            uint32_t* clamped =
                gl3_clamp_to_nominal(spr_px, sw, sh, ox, oy, nominal_w, nominal_h);
            if( clamped )
            {
                TORIDRAW_FREE(spr_px);
                spr_px = clamped;
                sw = nominal_w;
                sh = nominal_h;
                ox = 0;
                oy = 0;
            }
        }
        ToriDraw_SpriteTransformPixels(&spr_px, &sw, &sh, 0, 0, cmd->sprite_angle_r2pi65536);
    }
    else
    {
        ToriDraw_SpriteTransformPixels(
            &spr_px, &sw, &sh, cmd->flip_h, cmd->flip_v, cmd->sprite_angle_r2pi65536);
    }
    {
        float uv[4];
        /* Transforms leave ToriDraw ARGB in spr_px; GL_RGBA wants R,G,B,A. */
        trspk_sprite_argb_to_rgba_for(sp->alpha_channel, spr_px, spr_px, (size_t)sw * (size_t)sh);
        if( !gl3_sprite_upload_rgba(
                renderer, (uint8_t const*)spr_px, (uint32_t)sw * 4u, sw, sh, NULL, uv) )
        {
            TORIDRAW_FREE(spr_px);
            return false;
        }
        variant->u0 = uv[0];
        variant->v0 = uv[1];
        variant->u1 = uv[2];
        variant->v1 = uv[3];
        variant->ox = ox;
        variant->oy = oy;
        variant->sw = sw;
        variant->sh = sh;
        variant->valid = true;
        *out_sprite = sp;
        out_uv[0] = uv[0];
        out_uv[1] = uv[1];
        out_uv[2] = uv[2];
        out_uv[3] = uv[3];
        *out_ox = ox;
        *out_oy = oy;
        *out_sw = sw;
        *out_sh = sh;
    }
    TORIDRAW_FREE(spr_px);
    return true;
}

static struct GL3RotmaskDedicated*
gl3_rotmask_dedicated_slot(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int scene_id,
    int mask_scene_id,
    int dst_w,
    int dst_h)
{
    int free_i = -1;
    for( int i = 0; i < GL3_ROTMASK_DEDICATED_CAP; i++ )
    {
        struct GL3RotmaskDedicated* s = &renderer->rotmask_slots[i];
        if( s->used && s->scene_id == scene_id && s->mask_scene_id == mask_scene_id &&
            s->dst_w == dst_w && s->dst_h == dst_h )
            return s;
        if( free_i < 0 && !s->used )
            free_i = i;
    }
    if( free_i < 0 )
    {
        /* Table full: steal slot 0. Compass + minimap only need two; this is
         * a backstop so a size change cannot permanently drop a draw. */
        free_i = 0;
        if( renderer->rotmask_slots[0].texture )
            glDeleteTextures(1, &renderer->rotmask_slots[0].texture);
    }
    {
        struct GL3RotmaskDedicated* s = &renderer->rotmask_slots[free_i];
        memset(s, 0, sizeof(*s));
        s->scene_id = scene_id;
        s->mask_scene_id = mask_scene_id;
        s->dst_w = dst_w;
        s->dst_h = dst_h;
        s->used = true;
        return s;
    }
}

static bool
gl3_rotmask_upload_to_slot(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3RotmaskDedicated* slot,
    uint8_t const* rgba,
    int w,
    int h)
{
    if( w <= 0 || h <= 0 )
        return false;
    assert(slot);
    assert(rgba);
    if( !slot->texture )
        glGenTextures(1, &slot->texture);
    if( !slot->texture )
        return false;
    glBindTexture(GL_TEXTURE_2D, slot->texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl3_interface_filter(renderer));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl3_interface_filter(renderer));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if( slot->tex_w != w || slot->tex_h != h )
    {
        glTexImage2D(
            GL_TEXTURE_2D, 0, TORIRS_GL_TEX_RGBA, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
            rgba);
        slot->tex_w = w;
        slot->tex_h = h;
    }
    else
    {
        glTexSubImage2D(
            GL_TEXTURE_2D, 0, 0, 0, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    return true;
}

static bool
gl3_sprite_ensure_rotated_masked(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand_Sprite const* cmd,
    struct ToriDraw_Sprite* sp,
    float* out_uv,
    GLuint* out_texture)
{
    struct ToriDraw_Sprite* mask_sp = NULL;
    struct GL3RotmaskDedicated* slot;
    int dst_w;
    int dst_h;
    uint32_t const* baked;
    if( cmd->scene_id <= 0 || cmd->mask_scene_id <= 0 || !renderer->scene )
        return false;
    assert(out_texture);
    assert(sp);
    dst_w = cmd->w > 0 ? cmd->w : sp->width;
    dst_h = cmd->h > 0 ? cmd->h : sp->height;
    if( dst_w <= 0 || dst_h <= 0 )
        return false;
    {
        int mask_count = 0;
        struct ToriDraw_Sprite** mask_sprites =
            ToriDraw_SceneSpriteGet(renderer->scene, cmd->mask_scene_id, &mask_count);
        if( !mask_sprites || cmd->mask_atlas_index < 0 || cmd->mask_atlas_index >= mask_count )
            return false;
        mask_sp = mask_sprites[cmd->mask_atlas_index];
    }
    if( !mask_sp || !mask_sp->pixels_argb )
        return false;
    slot = gl3_rotmask_dedicated_slot(
        renderer, cmd->scene_id, cmd->mask_scene_id, dst_w, dst_h);
    if( !slot )
        return false;
    baked = trspk_sprite_rotmask_bake(&renderer->rotmask_bake, cmd, sp, mask_sp, dst_w, dst_h);
    if( !baked )
        return false;
    if( !gl3_rotmask_upload_to_slot(renderer, slot, (uint8_t const*)baked, dst_w, dst_h) )
        return false;
    out_uv[0] = 0.0f;
    out_uv[1] = 0.0f;
    out_uv[2] = 1.0f;
    out_uv[3] = 1.0f;
    *out_texture = slot->texture;
    renderer->rotmask_last_texture = slot->texture;
    return gl3_check_error("rotmask upload");
}

static bool
gl3_bake_font_atlas(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3FontSlot* slot,
    int font_id)
{
    struct ToriDraw_Font* font = slot->font;
    if( !font || slot->baked )
        return slot->baked;

    int max_w = 0;
    int total_h = 0;
    for( int i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
    {
        if( font->glyph_width[i] > max_w )
            max_w = font->glyph_width[i];
        total_h += font->glyph_height[i];
    }
    if( max_w <= 0 || total_h <= 0 )
    {
        fprintf(stderr,
            "gl3_bake_font_atlas: invalid atlas dimensions font_id=%d max_w=%d total_h=%d "
            "line_height=%d\n",
            font_id,
            max_w,
            total_h,
            font->line_height);
        return false;
    }

    int const atlas_w = max_w;
    int const atlas_h = total_h;
    size_t const pixel_count = (size_t)atlas_w * (size_t)atlas_h;
    uint8_t* alpha = ToriMem_Calloc(ToriMem_Renderer(), pixel_count, 1);
    assert(alpha);

    int y = 0;
    for( int i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
    {
        int const gw = font->glyph_width[i];
        int const gh = font->glyph_height[i];
        uint8_t const* src = font->glyph_alpha[i];
        if( src && gw > 0 && gh > 0 )
        {
            for( int row = 0; row < gh; row++ )
            {
                for( int col = 0; col < gw; col++ )
                    alpha[(y + row) * atlas_w + col] = src[col + row * gw];
            }
        }
        float const u0 = 0.0f;
        float const v0 = (float)y / (float)atlas_h;
        float const u1 = (float)gw / (float)atlas_w;
        float const v1 = (float)(y + gh) / (float)atlas_h;
        slot->glyph_uv[i * 4 + 0] = u0;
        slot->glyph_uv[i * 4 + 1] = v0;
        slot->glyph_uv[i * 4 + 2] = u1;
        slot->glyph_uv[i * 4 + 3] = v1;
        y += gh;
    }

    if( slot->texture )
        glDeleteTextures(1, &slot->texture);
    slot->texture = 0u;

    GLuint tex = 0u;
    glGenTextures(1, &tex);
    if( tex == 0u )
    {
        ToriMem_Free(ToriMem_Renderer(), alpha);
        fprintf(stderr, "gl3_bake_font_atlas: glGenTextures failed font_id=%d\n", font_id);
        return false;
    }

    glBindTexture(GL_TEXTURE_2D, tex);
    {
        GLint unpack_align = 0;
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpack_align);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(
            GL_TEXTURE_2D,
            0,
            TORIRS_GL_TEX_R,
            atlas_w,
            atlas_h,
            0,
            TORIRS_GL_TEX_R_FORMAT,
            GL_UNSIGNED_BYTE,
            alpha);
        glPixelStorei(GL_UNPACK_ALIGNMENT, unpack_align);
    }
    ToriMem_Free(ToriMem_Renderer(), alpha);

    if( !gl3_check_error("gl3_bake_font_atlas glTexImage2D") )
    {
        glBindTexture(GL_TEXTURE_2D, 0);
        glDeleteTextures(1, &tex);
        fprintf(stderr,
            "gl3_bake_font_atlas: texture upload failed font_id=%d atlas=%dx%d\n",
            font_id,
            atlas_w,
            atlas_h);
        return false;
    }

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl3_interface_filter(renderer));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl3_interface_filter(renderer));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    slot->texture = tex;
    slot->atlas_w = atlas_w;
    slot->atlas_h = atlas_h;
    slot->baked = true;
    if( gl3_text_debug_enabled() )
    {
        size_t nonzero = 0u;
        for( int i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
        {
            int const gw = font->glyph_width[i];
            int const gh = font->glyph_height[i];
            uint8_t const* src = font->glyph_alpha[i];
            if( !src || gw <= 0 || gh <= 0 )
                continue;
            for( int p = 0; p < gw * gh; p++ )
                if( src[p] )
                    nonzero++;
        }
        fprintf(
            stderr,
            "gl3_bake_font_atlas: font_id=%d tex=%u atlas=%dx%d glyph_alpha_nz=%zu "
            "line_height=%d\n",
            font_id,
            (unsigned)tex,
            atlas_w,
            atlas_h,
            nonzero,
            font->line_height);
    }
    return true;
}



static int
gl3_font_slot_index(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int font_id,
    bool create)
{
    int free_idx = -1;
    if( font_id < 0 )
        return -1;
    for( int i = 0; i < TRSPK_GL3_FONT_CAP; i++ )
    {
        if( renderer->font_slots[i].font_id == font_id )
            return i;
        if( free_idx < 0 && renderer->font_slots[i].font_id < 0 )
            free_idx = i;
    }
    if( !create || free_idx < 0 )
        return -1;
    renderer->font_slots[free_idx].font_id = font_id;
    renderer->font_slots[free_idx].font = NULL;
    renderer->font_slots[free_idx].baked = false;
    renderer->font_slots[free_idx].atlas_w = 0;
    renderer->font_slots[free_idx].atlas_h = 0;
    if( renderer->font_slots[free_idx].texture )
    {
        glDeleteTextures(1, &renderer->font_slots[free_idx].texture);
        renderer->font_slots[free_idx].texture = 0u;
    }
    memset(renderer->font_slots[free_idx].glyph_uv, 0, sizeof(renderer->font_slots[free_idx].glyph_uv));
    return free_idx;
}

static struct GL3FontSlot*
gl3_ensure_font_slot(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int font_id)
{
    int slot_i = gl3_font_slot_index(renderer, font_id, true);
    if( slot_i < 0 )
        return NULL;

    struct GL3FontSlot* slot = &renderer->font_slots[slot_i];
    if( !slot->font )
    {
        struct ToriDraw_Scene* scene = renderer->scene;
        if( scene )
            slot->font = ToriDraw_SceneFontGet(scene, font_id);
    }
    if( slot->font && !slot->baked )
    {
        if( !gl3_bake_font_atlas(renderer, slot, font_id) )
        {
            struct ToriDraw_Font* font = slot->font;
            fprintf(stderr,
                "gl3_ensure_font_slot: bake failed font_id=%d line_height=%d\n",
                font_id,
                font ? font->line_height : -1);
        }
    }
    return slot;
}

struct GL3FontGlyphCtx
{
    struct ToriPlatformSDL2_Renderer_GL3* renderer;
    struct GL3FontSlot* slot;
    float alpha;
    bool shadow;
    int quad_count;
};

static void
gl3_font_glyph_callback(
    void* ctx,
    struct ToriDraw_Font* font,
    int gi,
    int x,
    int y,
    int color_rgb)
{
    (void)font;
    struct GL3FontGlyphCtx* gctx = (struct GL3FontGlyphCtx*)ctx;
    struct ToriPlatformSDL2_Renderer_GL3* renderer = gctx->renderer;
    struct GL3FontSlot* slot = gctx->slot;

    int const gw = slot->font->glyph_width[gi];
    int const gh = slot->font->glyph_height[gi];
    if( gw <= 0 || gh <= 0 )
        return;

    float const gx = (float)x;
    float const gy = (float)y;
    float const u0 = slot->glyph_uv[gi * 4 + 0];
    float const v0 = slot->glyph_uv[gi * 4 + 1];
    float const u1 = slot->glyph_uv[gi * 4 + 2];
    float const v1 = slot->glyph_uv[gi * 4 + 3];

    int const rgb = gctx->shadow ? 0 : color_rgb;
    float rgba[4];
    trspk_color_rgb_to_rgba(rgb, gctx->alpha, rgba);
    /* Text mode 2 for a coverage atlas: its edge texels are partial alpha by
     * design, and mode 1's threshold would draw them solid. */
    gl3_draw_textured_quad(
        renderer,
        slot->texture,
        slot->font->coverage ? 2 : 1,
        false,
        NULL,
        gx,
        gy,
        gx + (float)gw,
        gy + (float)gh,
        u0,
        v0,
        u1,
        v1,
        rgba);
    gctx->quad_count++;
}

static void
gl3_ev_sprite(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command);

/* An `<img=N>` icon goes through the sprite path, so it shares the sprite
 * atlas and the scissor the font command set. The shadow passes only advance
 * past it. */
static void
gl3_font_icon_callback(void* ctx, struct ToriDraw_FontIcon const* icon, int x, int y)
{
    struct GL3FontGlyphCtx* gctx = (struct GL3FontGlyphCtx*)ctx;
    struct ToriPlatformSDL2_Renderer_GL3* renderer = gctx->renderer;
    struct ToriRS_RenderCommand command = { 0 };
    if( gctx->shadow )
        return;
    command.kind = TORIRSRC_SPRITE;
    command.u.sprite.scene_id = icon->scene_id;
    command.u.sprite.atlas_index = icon->frame;
    command.u.sprite.x = x;
    command.u.sprite.y = y;
    command.u.sprite.scissor_x = renderer->draw_scissor_x;
    command.u.sprite.scissor_y = renderer->draw_scissor_y;
    command.u.sprite.scissor_w = renderer->draw_scissor_w;
    command.u.sprite.scissor_h = renderer->draw_scissor_h;
    gl3_ev_sprite(renderer, &command);
}

static void
gl3_draw_font_glyphs(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3FontSlot* slot,
    struct ToriDraw_Font* font,
    char const* text,
    int x,
    int y,
    int default_color_rgb,
    float alpha,
    bool shadow,
    bool center,
    bool plain)
{
    if( !slot->baked || slot->texture == 0u )
        return;
    assert(font);
    assert(text);

    gl3_flush_2d_batch(renderer);

    struct GL3FontGlyphCtx ctx = {
        .renderer = renderer,
        .slot = slot,
        .alpha = alpha,
        .shadow = shadow,
        .quad_count = 0,
    };
    /* Plain text (the chrome's): every byte a glyph, no icon. */
    if( plain )
        ToriDraw_FontVisitGlyphsPlain(font, text, x, y, default_color_rgb, center, gl3_font_glyph_callback, &ctx);
    else
        ToriDraw_FontVisitGlyphsStyledIcons(
            font,
            text,
            x,
            y,
            default_color_rgb,
            center,
            gl3_font_glyph_callback,
            gl3_font_icon_callback,
            &ctx);

    if( gl3_text_debug_enabled() )
    {
        fprintf(
            stderr,
            "gl3_draw_font_glyphs: x=%d y=%d shadow=%d center=%d quads=%d text=\"%.40s%s\"\n",
            x,
            y,
            (int)shadow,
            (int)center,
            ctx.quad_count,
            text,
            strlen(text) > 40 ? "..." : "");
    }

    gl3_flush_2d_batch(renderer);
    gl3_batch2d_reset(renderer);
}

/* One laid-out box line, from the style it starts in: a line the box wrapped
 * onto keeps the colour the line before it ended in. */
static void
gl3_draw_font_box_line(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3FontSlot* slot,
    struct ToriDraw_Font* font,
    struct ToriDraw_FontBoxLine const* line,
    int dx,
    int dy,
    int color,
    bool shadow)
{
    assert(slot);
    assert(slot->baked);
    if( slot->texture == 0u )
        return;

    gl3_flush_2d_batch(renderer);

    struct GL3FontGlyphCtx ctx = {
        .renderer = renderer,
        .slot = slot,
        .alpha = 1.0f,
        .shadow = shadow,
        .quad_count = 0,
    };
    ToriDraw_FontVisitBoxLine(
        font, line, dx, dy, color, gl3_font_glyph_callback, gl3_font_icon_callback, &ctx);

    gl3_flush_2d_batch(renderer);
    gl3_batch2d_reset(renderer);
}

static void
gl3_draw_font_box(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3FontSlot* slot,
    struct ToriDraw_Font* font,
    struct ToriRS_RenderCommand_Font const* cmd)
{
    struct ToriDraw_FontBoxLine lines[TORIDRAW_FONT_BOX_MAX_LINES];
    int const line_count = ToriDraw2D_LayoutStringBox(
        font, cmd->x, cmd->y, cmd->w, cmd->h, cmd->text, cmd->color, cmd->center, cmd->y_align,
        cmd->line_height, lines);

    for( int i = 0; i < line_count; i++ )
    {
        struct ToriDraw_FontBoxLine const* line = &lines[i];
        for( int pass=0;pass<ToriDraw_FontShadowPassCount(cmd->shadowed);++pass )
        {
            int dx,dy;ToriDraw_FontShadowOffset(cmd->shadowed,pass,&dx,&dy);
            gl3_draw_font_box_line(renderer, slot, font, line, dx, dy, cmd->color, true);
        }
        gl3_draw_font_box_line(renderer, slot, font, line, 0, 0, cmd->color, false);
    }
}

static void
gl3_ev_fill_rect(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    if( !renderer->in2d )
        return;

    int const x = command->u.fill_rect.x;
    int const y = command->u.fill_rect.y;
    int const w = command->u.fill_rect.w;
    int const h = command->u.fill_rect.h;
    if( w <= 0 || h <= 0 )
        return;

    gl3_set_draw_scissor(
        renderer,
        command->u.fill_rect.scissor_x,
        command->u.fill_rect.scissor_y,
        command->u.fill_rect.scissor_w,
        command->u.fill_rect.scissor_h);

    float rgba[4];
    trspk_color_argb_to_rgba(command->u.fill_rect.argb, rgba);

    if( command->u.fill_rect.filled )
    {
        gl3_draw_textured_quad(
            renderer,
            renderer->white_texture,
            0,
            false,
            NULL,
            (float)x,
            (float)y,
            (float)(x + w),
            (float)(y + h),
            0.0f,
            0.0f,
            1.0f,
            1.0f,
            rgba);
        return;
    }

    /* Outline: Soft3D uses ToriDraw2D_DrawRectOutline (1px edges). Match that
     * with four thin quads so unfilled TYPE_RECT from cc_create stays a border
     * instead of painting an opaque black box over a translucent fill. */
    gl3_draw_textured_quad(
        renderer, renderer->white_texture, 0, false, NULL, (float)x, (float)y,
        (float)(x + w), (float)(y + 1), 0.0f, 0.0f, 1.0f, 1.0f, rgba);
    if( h > 1 )
        gl3_draw_textured_quad(
            renderer, renderer->white_texture, 0, false, NULL, (float)x, (float)(y + h - 1),
            (float)(x + w), (float)(y + h), 0.0f, 0.0f, 1.0f, 1.0f, rgba);
    if( h > 2 )
    {
        gl3_draw_textured_quad(
            renderer, renderer->white_texture, 0, false, NULL, (float)x, (float)(y + 1),
            (float)(x + 1), (float)(y + h - 1), 0.0f, 0.0f, 1.0f, 1.0f, rgba);
        if( w > 1 )
            gl3_draw_textured_quad(
                renderer, renderer->white_texture, 0, false, NULL, (float)(x + w - 1),
                (float)(y + 1), (float)(x + w), (float)(y + h - 1), 0.0f, 0.0f, 1.0f, 1.0f,
                rgba);
    }
}

/* ---- interface layer --------------------------------------------------- */

/* A layer only where it changes the picture: an interface filter that is not
 * Nearest, on an interface drawn at a size other than its own. */
static bool
gl3_ui_layer_wanted(struct ToriPlatformSDL2_Renderer_GL3 const* renderer)
{
    return renderer->interface_scale_mode != 0 &&
           (renderer->lb_w != renderer->width || renderer->lb_h != renderer->height);
}

static void
gl3_ui_layer_ensure(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    int const w = renderer->width;
    int const h = renderer->height;

    if( renderer->ui_layer_fbo && renderer->ui_layer_w == w && renderer->ui_layer_h == h )
        return;
    if( !renderer->ui_layer_fbo )
        glGenFramebuffers(1, &renderer->ui_layer_fbo);
    if( !renderer->ui_layer_texture )
        glGenTextures(1, &renderer->ui_layer_texture);
    assert(renderer->ui_layer_fbo);
    assert(renderer->ui_layer_texture);
    glBindTexture(GL_TEXTURE_2D, renderer->ui_layer_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    /* No depth or stencil: 2D disables both, and the one 3D draw inside a
     * segment (a model widget) runs with the depth test off. */
    glBindFramebuffer(GL_FRAMEBUFFER, renderer->ui_layer_fbo);
    glFramebufferTexture2D(
        GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, renderer->ui_layer_texture, 0);
    assert(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    renderer->ui_layer_w = w;
    renderer->ui_layer_h = h;
}

static void
gl3_ui_composite_ensure(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    static float const quad[8] = { -1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f };
    GLuint vs;
    GLuint fs;
    GLint link_ok = 0;

    if( renderer->ui_composite_program )
        return;
    vs = gl3_compile_shader(GL_VERTEX_SHADER, trspk_opengl3_ui_composite_vertex_shader);
    fs = gl3_compile_shader(GL_FRAGMENT_SHADER, trspk_opengl3_ui_composite_fragment_shader);
    assert(vs);
    assert(fs);
    renderer->ui_composite_program = glCreateProgram();
    assert(renderer->ui_composite_program);
    glAttachShader(renderer->ui_composite_program, vs);
    glAttachShader(renderer->ui_composite_program, fs);
    glBindAttribLocation(renderer->ui_composite_program, 0, "a_position");
    glLinkProgram(renderer->ui_composite_program);
    glGetProgramiv(renderer->ui_composite_program, GL_LINK_STATUS, &link_ok);
    assert(link_ok);
    glDeleteShader(vs);
    glDeleteShader(fs);
    renderer->ui_composite_u_layer = glGetUniformLocation(renderer->ui_composite_program, "u_layer");
    renderer->ui_composite_u_size = glGetUniformLocation(renderer->ui_composite_program, "u_size");
    renderer->ui_composite_u_filter =
        glGetUniformLocation(renderer->ui_composite_program, "u_filter");

    glGenVertexArrays(1, &renderer->ui_composite_vao);
    glGenBuffers(1, &renderer->ui_composite_vbo);
    assert(renderer->ui_composite_vao);
    assert(renderer->ui_composite_vbo);
    glBindVertexArray(renderer->ui_composite_vao);
    glBindBuffer(GL_ARRAY_BUFFER, renderer->ui_composite_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (void*)0);
    glBindVertexArray(0);
}

/* Redirect the 2D segment into the layer: layout-sized, 1:1, transparent. */
static void
gl3_ui_layer_begin(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    GLint bound = 0;

    assert(!renderer->ui_layer_open);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound);
    gl3_ui_layer_ensure(renderer);
    glBindFramebuffer(GL_FRAMEBUFFER, renderer->ui_layer_fbo);
    renderer->ui_layer_saved_fbo = bound;
    renderer->ui_layer_saved_lb_x = renderer->lb_x;
    renderer->ui_layer_saved_lb_y = renderer->lb_y;
    renderer->ui_layer_saved_lb_w = renderer->lb_w;
    renderer->ui_layer_saved_lb_h = renderer->lb_h;
    renderer->lb_x = 0;
    renderer->lb_y = 0;
    renderer->lb_w = renderer->width;
    renderer->lb_h = renderer->height;
    glViewport(0, 0, renderer->width, renderer->height);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    renderer->ui_layer_open = true;
}

/* Filter the finished segment onto the output rect it would have drawn to. */
static void
gl3_ui_layer_composite(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    GLint const filter = renderer->interface_scale_mode == 1 ? GL_LINEAR : GL_NEAREST;

    assert(renderer->ui_layer_open);
    renderer->ui_layer_open = false;
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)renderer->ui_layer_saved_fbo);
    renderer->lb_x = renderer->ui_layer_saved_lb_x;
    renderer->lb_y = renderer->ui_layer_saved_lb_y;
    renderer->lb_w = renderer->ui_layer_saved_lb_w;
    renderer->lb_h = renderer->ui_layer_saved_lb_h;
    glViewport(renderer->lb_x, renderer->lb_y, renderer->lb_w, renderer->lb_h);

    gl3_ui_composite_ensure(renderer);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(renderer->ui_composite_program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, renderer->ui_layer_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glUniform1i(renderer->ui_composite_u_layer, 0);
    glUniform2f(
        renderer->ui_composite_u_size, (float)renderer->ui_layer_w, (float)renderer->ui_layer_h);
    glUniform1i(renderer->ui_composite_u_filter, renderer->interface_scale_mode);
    glBindVertexArray(renderer->ui_composite_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
    gl3_blend_ui();
    glUseProgram(renderer->program2d);
}

static void
gl3_ev_begin_2d(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    (void)command;
    renderer->in2d = true;
    renderer->sprite_sheet_restarted = false;
    glDisable(GL_DEPTH_TEST);
    /* Off for 2D. GL state is global and sticky, and the z-buffer world
     * pass turns culling ON -- a UI quad wound the other way would vanish.
     * The D3D9 lane gets this for free because d3d9_ui_set_states sets
     * D3DCULL_NONE outright; here it has to be said. */
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    gl3_blend_ui();
    if( gl3_ui_layer_wanted(renderer) )
        gl3_ui_layer_begin(renderer);
    glUseProgram(renderer->program2d);
    glViewport(renderer->lb_x, renderer->lb_y, renderer->lb_w, renderer->lb_h);
    trspk_mat4_ortho2d_top_left(renderer->proj2d, 0.0f, (float)renderer->width, (float)renderer->height, 0.0f);
    glUniformMatrix4fv(renderer->u2d_projection, 1, GL_FALSE, renderer->proj2d);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, renderer->sprite_atlas_texture);
    glUniform1i(renderer->u2d_texture, 0);
    if( renderer->u2d_text_mode >= 0 )
        glUniform1i(renderer->u2d_text_mode, 0);
    if( renderer->u2d_uv_clamp >= 0 )
        glUniform1i(renderer->u2d_uv_clamp, 0);
    gl3_bind_quad_attribs(renderer);
    gl3_batch2d_reset(renderer);
    renderer->draw_scissor_x = 0;
    renderer->draw_scissor_y = 0;
    renderer->draw_scissor_w = 0;
    renderer->draw_scissor_h = 0;
}

static void
gl3_ev_end_2d(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    (void)command;
    gl3_flush_2d_batch(renderer);
    gl3_unbind_attribs(renderer);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    if( renderer->ui_layer_open )
        gl3_ui_layer_composite(renderer);
    renderer->in2d = false;
}

static void
gl3_draw_sprite_tiled(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriDraw_Sprite* sp,
    struct ToriRS_RenderCommand* command,
    int tile_sw,
    int tile_sh,
    float u0,
    float v0,
    float u1,
    float v1,
    float const rgba[4])
{
    /* Prefer the variant's pixel size so tile cells match the UV rect; fall
     * back to the sprite's nominal size when the caller has no variant dims. */
    int const tile_w = tile_sw > 0 ? tile_sw : (sp->width > 0 ? sp->width : 1);
    int const tile_h = tile_sh > 0 ? tile_sh : (sp->height > 0 ? sp->height : 1);
    int const dest_x = command->u.sprite.x;
    int const dest_y = command->u.sprite.y;
    int const dest_w = command->u.sprite.w > 0 ? command->u.sprite.w : tile_w;
    int const dest_h = command->u.sprite.h > 0 ? command->u.sprite.h : tile_h;
    int const origin_x = dest_x + sp->crop_x;
    int const origin_y = dest_y + sp->crop_y;

    int clip_x = 0;
    int clip_y = 0;
    int clip_w = 0;
    int clip_h = 0;
    trspk_rect_intersect(
        command->u.sprite.scissor_x,
        command->u.sprite.scissor_y,
        command->u.sprite.scissor_w,
        command->u.sprite.scissor_h,
        dest_x,
        dest_y,
        dest_w,
        dest_h,
        &clip_x,
        &clip_y,
        &clip_w,
        &clip_h);
    /* Disjoint comes back 0x0, which the batch reads as "no scissor". */
    if( command->u.sprite.scissor_w > 0 && command->u.sprite.scissor_h > 0 &&
        (clip_w <= 0 || clip_h <= 0) )
        return;
    gl3_set_draw_scissor(renderer, clip_x, clip_y, clip_w, clip_h);

    int start_x = 0;
    int start_y = 0;
    trspk_sprite_tile_phase_origin(
        dest_x, dest_y, origin_x, origin_y, tile_w, tile_h, &start_x, &start_y);

    float const uv_bounds[4] = { u0, v0, u1, v1 };
    int const dest_right = dest_x + dest_w;
    int const dest_bottom = dest_y + dest_h;
    for( int ty = start_y; ty < dest_bottom; ty += tile_h )
    {
        for( int tx = start_x; tx < dest_right; tx += tile_w )
        {
            gl3_draw_textured_quad(
                renderer,
                renderer->sprite_atlas_texture,
                0,
                true,
                uv_bounds,
                (float)tx,
                (float)ty,
                (float)(tx + tile_w),
                (float)(ty + tile_h),
                u0,
                v0,
                u1,
                v1,
                rgba);
        }
    }
}

static void
gl3_ev_sprite_load(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    (void)renderer;
    (void)command;
}

static void
gl3_ev_sprite_unload(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    int scene_id = command->u.sprite_load.element_id;
    int slot_i = gl3_sprite_slot_index(renderer, scene_id, false);
    if( slot_i < 0 )
        return;
    /*
     * Mark the pixels stale; keep the slot and its tiles.
     *
     * Releasing the slot here is what made a replaced sprite take a new
     * atlas tile on every upload. The next draw re-uploads into the tile
     * this slot already owns whenever the size is unchanged, which for a
     * sprite replaced in place it always is.
     */
    if( renderer->sprite_slots[slot_i].loaded )
        memset(renderer->sprite_slots[slot_i].loaded,
               0,
               (size_t)renderer->sprite_slots[slot_i].count *
                   sizeof(*renderer->sprite_slots[slot_i].loaded));
    /* Variants were baked from the old pixels. */
    for( size_t i = 0; i < GL3_SPRITE_VARIANT_CAP; i++ )
    {
        if( renderer->sprite_variants[i].valid && renderer->sprite_variants[i].scene_id == scene_id )
            renderer->sprite_variants[i].valid = false;
    }
}

/*
 * Start the 2D sprite sheet over, after it ran out on the sprite being drawn.
 *
 * The sheet only ever grew. A slot keeps its scene id for the life of the
 * renderer, the bin-pack allocator has no per-tile free, and a sprite put
 * back under its id at another size takes a new tile and strands the old
 * one. So a client that keeps drawing new pictures -- the editor's Gallery
 * paging through records, its thumbnails re-rendered at S/M/L/XL/XXL under
 * the same ids, an obj icon per item browsed -- eventually filled it, and
 * from then on every sprite not already resident drew nothing, for the rest
 * of the session.
 *
 * Every tile is lazily uploaded from the scene on its first draw, so the
 * sheet can be emptied at any point: the quads already queued are drawn
 * first (they sample the old tiles), then every slot and variant is
 * forgotten and the next draw of each re-uploads it. At most once a 2D
 * pass, so a pass that does not fit even in an empty sheet evicts nothing
 * more than once.
 */
static bool
gl3_sprite_sheet_restart(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    assert(renderer);
    if( !renderer->sprite_sheet_full || renderer->sprite_sheet_restarted )
        return false;
    gl3_flush_2d_batch(renderer);
    trspk_atlas_binpack_reset(&renderer->sprite_atlas);
    for( int i = 0; i < TRSPK_GL3_SPRITE_CAP; i++ )
    {
        struct GL3SpriteSlot* slot = &renderer->sprite_slots[i];
        ToriMem_Free(ToriMem_Renderer(), slot->uvs);
        ToriMem_Free(ToriMem_Renderer(), slot->loaded);
        ToriMem_Free(ToriMem_Renderer(), slot->tiles);
        memset(slot, 0, sizeof(*slot));
    }
    for( size_t v = 0; v < GL3_SPRITE_VARIANT_CAP; v++ )
        renderer->sprite_variants[v].valid = false;
    renderer->sprite_sheet_full = false;
    renderer->sprite_sheet_restarted = true;
    if( renderer->sprite_sheet_restarts++ == 0u )
        fprintf(stderr, "gl3: the 2D sprite sheet filled; started it over (it refills as sprites are drawn)\n");
    return true;
}

static void
gl3_ev_sprite(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    struct ToriRS_RenderCommand_Sprite const* spr_cmd = &command->u.sprite;
    struct ToriDraw_Sprite* sp = NULL;
    float u0;
    float v0;
    float u1;
    float v1;
    int ox;
    int oy;
    int sw;
    int sh;
    float alpha;
    float rgba[4];
    if( !renderer->in2d )
        return;
    if( spr_cmd->scene_id <= 0 )
        return;
    /* TORIRS_GL_SPRITE_DEBUG=1: every sprite the frame draws, with the flags
     * that pick its path. Which path a given widget takes is not obvious from
     * the command, and it is the first thing to establish when one backend
     * draws it and another does not. */
    {
        static int dbg = -1;
        static int printed = 0;
        if( dbg < 0 )
            dbg = ToriTelemetry_DebugEnv("TORIRS_GL_SPRITE_DEBUG") != NULL;
        if( dbg && printed < 40 )
        {
            printed++;
            fprintf(
                stderr,
                "SPRITE scene=%d idx=%d at=%d,%d wh=%dx%d rot=%d mask=%d tiled=%d if3=%d\n",
                spr_cmd->scene_id, spr_cmd->atlas_index, spr_cmd->x, spr_cmd->y,
                spr_cmd->w, spr_cmd->h, spr_cmd->rotated ? spr_cmd->rotation_r2pi2048 : -1,
                spr_cmd->mask_scene_id, spr_cmd->tiled ? 1 : 0, spr_cmd->if3 ? 1 : 0);
        }
    }
    gl3_set_draw_scissor(renderer, spr_cmd->scissor_x, spr_cmd->scissor_y, spr_cmd->scissor_w, spr_cmd->scissor_h);
    alpha = (float)(255 - spr_cmd->trans) / 255.0f;
    if( alpha < 0.0f ) alpha = 0.0f;
    if( alpha > 1.0f ) alpha = 1.0f;
    rgba[0] = rgba[1] = rgba[2] = 1.0f;
    rgba[3] = alpha;
    if( spr_cmd->rotated && spr_cmd->mask_scene_id > 0 )
    {
        int dst_w;
        int dst_h;
        float mask_uv[4];
        GLuint rotmask_tex = 0u;
        int spr_count = 0;
        struct ToriDraw_Sprite** sprites;
        /* Do not ensure_base/atlas-upload the source: the minimap pixmap is
         * enormous and must not compete for the shared 2D atlas. Soft3D only
         * needs the live pixel pointer for the CPU blit; so do we. */
        sprites = ToriDraw_SceneSpriteGet(renderer->scene, spr_cmd->scene_id, &spr_count);
        if( !sprites || spr_cmd->atlas_index < 0 || spr_cmd->atlas_index >= spr_count )
            return;
        sp = sprites[spr_cmd->atlas_index];
        if( !sp || !sp->pixels_argb )
            return;
        dst_w = spr_cmd->w > 0 ? spr_cmd->w : sp->width;
        dst_h = spr_cmd->h > 0 ? spr_cmd->h : sp->height;
        if( !gl3_sprite_ensure_rotated_masked(renderer, spr_cmd, sp, mask_uv, &rotmask_tex) )
            return;
        gl3_flush_2d_batch(renderer);
        gl3_draw_textured_quad(
            renderer,
            rotmask_tex,
            0,
            true,
            mask_uv,
            (float)spr_cmd->x,
            (float)spr_cmd->y,
            (float)(spr_cmd->x + dst_w),
            (float)(spr_cmd->y + dst_h),
            mask_uv[0],
            mask_uv[1],
            mask_uv[2],
            mask_uv[3],
            rgba);
        /* Commit before the next rotmask rewrite of another dedicated slot. */
        gl3_flush_2d_batch(renderer);
        return;
    }
    {
        float uvtmp[4];
        renderer->sprite_sheet_full = false;
        if( !gl3_sprite_ensure_variant(renderer, spr_cmd, &sp, uvtmp, &ox, &oy, &sw, &sh) &&
            (!gl3_sprite_sheet_restart(renderer) ||
             !gl3_sprite_ensure_variant(renderer, spr_cmd, &sp, uvtmp, &ox, &oy, &sw, &sh)) )
            return;
        u0 = uvtmp[0]; v0 = uvtmp[1]; u1 = uvtmp[2]; v1 = uvtmp[3];
    }
    if( spr_cmd->rotated )
    {
        gl3_draw_sprite_rotated(renderer, command, sp, u0, v0, u1, v1, rgba);
        return;
    }
    if( spr_cmd->tiled )
    {
        gl3_draw_sprite_tiled(renderer, sp, command, sw, sh, u0, v0, u1, v1, rgba);
        return;
    }
    if( spr_cmd->if3 )
    {
        /* Soft3D scales the *nominal* box (spr->width x spr->height) with the
         * image pasted at (ox, oy) inside it, then scales that box to
         * cmd->w x cmd->h. Map the image's sub-rect through the same scale. */
        int const nominal_w = sp->width > 0 ? sp->width : (sw > 0 ? sw : 1);
        int const nominal_h = sp->height > 0 ? sp->height : (sh > 0 ? sh : 1);
        int const box_w = spr_cmd->w > 0 ? spr_cmd->w : nominal_w;
        int const box_h = spr_cmd->h > 0 ? spr_cmd->h : nominal_h;
        float const sx = (float)box_w / (float)nominal_w;
        float const sy = (float)box_h / (float)nominal_h;
        /* A rotated variant is larger than the nominal box it was baked from
         * (sqrt(2) at 45 degrees), and it has to stay centred on the box —
         * Soft3D does the same. Unrotated this is the identity, since then
         * sw x sh is exactly the nominal box. */
        float const rot_cx =
            spr_cmd->sprite_angle_r2pi65536 != 0 ? ((float)box_w - (float)sw * sx) * 0.5f : 0.0f;
        float const rot_cy =
            spr_cmd->sprite_angle_r2pi65536 != 0 ? ((float)box_h - (float)sh * sy) * 0.5f : 0.0f;
        float const dx0 = (float)spr_cmd->x + (float)ox * sx + rot_cx;
        float const dy0 = (float)spr_cmd->y + (float)oy * sy + rot_cy;
        float const dx1 = dx0 + (float)sw * sx;
        float const dy1 = dy0 + (float)sh * sy;
        float const uv_bounds[4] = { u0, v0, u1, v1 };
        int clip_x = 0;
        int clip_y = 0;
        int clip_w = 0;
        int clip_h = 0;
        trspk_rect_intersect(
            spr_cmd->scissor_x,
            spr_cmd->scissor_y,
            spr_cmd->scissor_w,
            spr_cmd->scissor_h,
            spr_cmd->x,
            spr_cmd->y,
            box_w,
            box_h,
            &clip_x,
            &clip_y,
            &clip_w,
            &clip_h);
        /* A disjoint intersection comes back 0x0, which the batch reads as "no
         * scissor": a world map region wholly outside its widget would then
         * paint unclipped across the rest of the frame. Nothing shows. */
        if( spr_cmd->scissor_w > 0 && spr_cmd->scissor_h > 0 && (clip_w <= 0 || clip_h <= 0) )
            return;
        gl3_set_draw_scissor(renderer, clip_x, clip_y, clip_w, clip_h);
        gl3_draw_textured_quad(
            renderer,
            renderer->sprite_atlas_texture,
            0,
            true,
            uv_bounds,
            dx0,
            dy0,
            dx1,
            dy1,
            u0,
            v0,
            u1,
            v1,
            rgba);
        return;
    }
    {
        /* Non-if3 sprites always blit at natural pixel size; cmd->w/h is the
         * widget box and must not stretch the icon. */
        int draw_x = spr_cmd->x + ox;
        int draw_y = spr_cmd->y + oy;
        int draw_w = sw;
        int draw_h = sh;
        if( spr_cmd->sprite_angle_r2pi65536 != 0 )
        {
            int center_x = spr_cmd->x + ox + sw / 2;
            int center_y = spr_cmd->y + oy + sh / 2;
            draw_x = center_x - sw / 2;
            draw_y = center_y - sh / 2;
        }
        float const uv_bounds[4] = { u0, v0, u1, v1 };
        gl3_draw_textured_quad(renderer, renderer->sprite_atlas_texture, 0, true, uv_bounds,
            (float)draw_x, (float)draw_y, (float)(draw_x + draw_w), (float)(draw_y + draw_h),
            u0, v0, u1, v1, rgba);
    }
}

static void
gl3_ev_font_load(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    const int font_id = command->u.font_load.font_id;
    int slot_i = gl3_font_slot_index(renderer, font_id, true);
    if( slot_i < 0 )
        return;
    struct GL3FontSlot* slot = &renderer->font_slots[slot_i];
    if( slot->font != command->u.font_load.font )
    {
        slot->font = command->u.font_load.font;
        slot->baked = false;
    }
    struct GL3FontSlot* baked_slot = gl3_ensure_font_slot(renderer, font_id);
    if( baked_slot && baked_slot->font && !baked_slot->baked )
    {
        fprintf(stderr,
            "gl3_ev_font_load: bake failed font_id=%d line_height=%d\n",
            font_id,
            baked_slot->font->line_height);
    }
}

static void
gl3_ev_font(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    if( !renderer->in2d )
    {
        fprintf(stderr, "gl3_ev_font: called outside 2D pass\n");
        return;
    }
    const int font_id = command->u.font.font_id;
    if( font_id < 0 || !command->u.font.text )
    {
        fprintf(stderr,
            "gl3_ev_font: invalid font_id=%d text=%p\n",
            font_id,
            (void*)command->u.font.text);
        return;
    }
    if( command->u.font.text[0] == '\0' )
        return;
    struct GL3FontSlot* slot = gl3_ensure_font_slot(renderer, font_id);
    struct ToriDraw_Font* font = slot ? slot->font : NULL;
    if( !font || !slot->baked || !ToriDraw_FontValidate(font) )
    {
        fprintf(stderr,
            "gl3_ev_font: font missing or not baked (font_id=%d font=%p baked=%d text=\"%.32s%s\" "
            "x=%d y=%d)\n",
            font_id,
            (void*)font,
            slot ? (int)slot->baked : 0,
            command->u.font.text,
            strlen(command->u.font.text) > 32 ? "..." : "",
            command->u.font.x,
            command->u.font.y);
        return;
    }

    gl3_set_draw_scissor(
        renderer,
        command->u.font.scissor_x,
        command->u.font.scissor_y,
        command->u.font.scissor_w,
        command->u.font.scissor_h);

    if( gl3_text_debug_enabled() )
    {
        int line_count = 0;
        if( !command->u.font.baseline )
        {
            struct ToriDraw_FontBoxLine lines[TORIDRAW_FONT_BOX_MAX_LINES];
            line_count = ToriDraw2D_LayoutStringBox(
                font,
                command->u.font.x,
                command->u.font.y,
                command->u.font.w,
                command->u.font.h,
                command->u.font.text,
                command->u.font.color,
                command->u.font.center,
                command->u.font.y_align,
                command->u.font.line_height,
                lines);
        }
        fprintf(
            stderr,
            "gl3_ev_font: font_id=%d baseline=%d xy=%d,%d wh=%dx%d center=%d y_align=%d "
            "lh=%d scissor=%d,%d %dx%d lines=%d text=\"%.40s%s\"\n",
            font_id,
            command->u.font.baseline,
            command->u.font.x,
            command->u.font.y,
            command->u.font.w,
            command->u.font.h,
            command->u.font.center,
            command->u.font.y_align,
            command->u.font.line_height,
            command->u.font.scissor_x,
            command->u.font.scissor_y,
            command->u.font.scissor_w,
            command->u.font.scissor_h,
            line_count,
            command->u.font.text,
            strlen(command->u.font.text) > 40 ? "..." : "");
    }

    if( !command->u.font.baseline )
    {
        /* Plain is a baseline line (the chrome's), never a laid-out box. */
        assert(!command->u.font.plain);
        gl3_draw_font_box(renderer, slot, font, &command->u.font);
        return;
    }

    int x = command->u.font.x;
    int y = command->u.font.y;
    bool const center = command->u.font.center != 0;

    y -= font->line_height;

    for( int pass=0;pass<ToriDraw_FontShadowPassCount(command->u.font.shadowed);++pass )
    {
        int dx,dy;ToriDraw_FontShadowOffset(command->u.font.shadowed,pass,&dx,&dy);
        gl3_draw_font_glyphs(
            renderer,
            slot,
            font,
            command->u.font.text,
            x + dx,
            y + dy,
            command->u.font.color,
            1.0f,
            true,
            center,
            command->u.font.plain != 0);
    }

    gl3_draw_font_glyphs(
        renderer,
        slot,
        font,
        command->u.font.text,
        x,
        y,
        command->u.font.color,
        1.0f,
        false,
        center,
        command->u.font.plain != 0);
}


/* The world block. `depth_mode` is what the pass's program does with depth:
 * 0 the painter's (none), 1 the depth pass's biased mapping
 * (shaders/vertex.glsl), 2 the rev-241 client's key (vertex_os235sailing.glsl,
 * vertex_os241tfa.glsl). */
static void
upload_world_ubo(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    const float* view,
    const float* proj,
    float depth_mode)
{
    TRSPK_UboWorld u = { 0 };
    memcpy(u.modelViewMatrix, view, sizeof(float) * 16u);
    memcpy(u.projectionMatrix, proj, sizeof(float) * 16u);
    u.uClock = (float)renderer->frame_clock;
    u.uAtlasDim = (float)renderer->atlas_dim;
    u.uAtlasSlots = (float)renderer->tex_cap;
    u.uDepthBias = depth_mode;
    /* The eye the pass's matrices were built from: the Post-TFA program's
     * texture rays start here (shaders/vertex_os241tfa.glsl); the others do
     * not declare it. */
    u.uEye[0] = (float)renderer->cur_3d.camera_position.x;
    u.uEye[1] = (float)renderer->cur_3d.camera_position.y;
    u.uEye[2] = (float)renderer->cur_3d.camera_position.z;
    u.uEye[3] = 1.0f;
    gl3_set_world_uniforms(renderer, &u);
}

/*
 * Push only the rectangle that changed.
 *
 * This used to be a glTexImage2D of the whole atlas on every dirty flag — 16 MB
 * for a 2048^2 RGBA atlas, and glTexImage2D *reallocates* the texture rather
 * than writing into it, so the driver also threw away and revalidated the
 * object each time. One newly-decoded 128^2 tile cost the entire atlas.
 *
 * D3D9 has answered this correctly since it was written (see
 * WINDOWS-D3D9-UPLOAD-001: "a single changed 128x128 tile copies 65,536 logical
 * bytes, not the complete 2048x2048 atlas"). This is the same discipline: the
 * CPU atlas merges an exact dirty rectangle, and the upload covers that.
 *
 * The rows are packed into a scratch buffer first because WebGL1 has no
 * GL_UNPACK_ROW_LENGTH — that is a GLES3/desktop pixel-store parameter, so a
 * sub-rectangle of a wider source cannot be handed to glTexSubImage2D directly.
 * Desktop GL could set it and skip the pack; it deliberately does not, so both
 * backends run one path and a bug in it cannot hide on the host nobody tests.
 * The pack is a memcpy per row (the atlas is already RGBA — unlike D3D9, which
 * has to swizzle to BGRA as it copies).
 */
static void
gl3_upload_atlas_texture(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    struct TRSPK_AtlasDirtyRect dirty;
    size_t need;

    if( !trspk_atlas_is_initialized(&renderer->atlas) || !renderer->atlas_texture )
        return;
    if( !renderer->atlas.pixels || renderer->atlas.width == 0u || renderer->atlas.height == 0u )
        return;
    if( !trspk_atlas_get_dirty_rect(&renderer->atlas, &dirty) || dirty.w == 0u || dirty.h == 0u )
        return;

    glBindTexture(GL_TEXTURE_2D, renderer->atlas_texture);

    if( !renderer->atlas_storage_ready )
    {
        /* Allocate the texture once. TORIRS_GL_TEX_RGBA is a sized internal
         * format on Core Profile / Metal-backed GL and plain GL_RGBA on GLES2,
         * where internalformat must equal format. */
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(
            GL_TEXTURE_2D,
            0,
            TORIRS_GL_TEX_RGBA,
            (GLsizei)renderer->atlas.width,
            (GLsizei)renderer->atlas.height,
            0,
            GL_RGBA,
            GL_UNSIGNED_BYTE,
            renderer->atlas.pixels);
        renderer->atlas_storage_ready = true;
        trspk_atlas_clear_dirty(&renderer->atlas);
        return;
    }

    need = (size_t)dirty.w * (size_t)dirty.h * 4u;
    if( need > renderer->atlas_stage_capacity )
    {
        /* Never shrunk: the worst rectangle a scene produces is the size that
         * matters, and re-allocating per upload would churn the wasm heap. */
        size_t cap = renderer->atlas_stage_capacity ? renderer->atlas_stage_capacity : 65536u;
        uint8_t* grown;
        while( cap < need )
            cap *= 2u;
        grown = (uint8_t*)ToriMem_Realloc(ToriMem_Renderer(), renderer->atlas_stage, cap);
        assert(grown);
        renderer->atlas_stage = grown;
        renderer->atlas_stage_capacity = cap;
    }

    for( uint32_t y = 0u; y < dirty.h; y++ )
    {
        const uint8_t* src = renderer->atlas.pixels +
                             (size_t)(dirty.y + y) * renderer->atlas.stride +
                             (size_t)dirty.x * 4u;
        memcpy(renderer->atlas_stage + (size_t)y * dirty.w * 4u, src, (size_t)dirty.w * 4u);
    }

    glTexSubImage2D(
        GL_TEXTURE_2D,
        0,
        (GLint)dirty.x,
        (GLint)dirty.y,
        (GLsizei)dirty.w,
        (GLsizei)dirty.h,
        GL_RGBA,
        GL_UNSIGNED_BYTE,
        renderer->atlas_stage);

    trspk_atlas_clear_dirty(&renderer->atlas);
}

/* The Post-TFA slot table, when a texture landed or went since it last went
 * up: 2 KB after the world block, once per change, never per frame. */
static void
gl3_slot_table_upload(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    if( !renderer->tex_slot_info_dirty )
        return;
    assert(renderer->ubo_bytes == sizeof(TRSPK_UboWorld) + sizeof(renderer->tex_slot_info));
    glBindBuffer(GL_UNIFORM_BUFFER, renderer->ubo);
    glBufferSubData(GL_UNIFORM_BUFFER, (GLintptr)sizeof(TRSPK_UboWorld), (GLsizeiptr)sizeof(renderer->tex_slot_info),
        renderer->tex_slot_info);
    glBindBuffer(GL_UNIFORM_BUFFER, 0);
    renderer->tex_slot_info_dirty = false;
}

/* The world program, its uniforms and atlas, and blending: every world pass
 * binds this, then its own depth state. */
void
gl3_bind_world_program(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    glUseProgram(renderer->program3d);
    gl3_push_world_uniforms(renderer);
    /* No zone placed until a zone's binding is bound (gl3_bind_draw_binding):
     * a widget model, drawn through this program too, is placed at zero. */
    renderer->zone_origin_set = false;
    gl3_zone_origin_apply(renderer, TRSPK_VBO_GROUP_STATIC);
    if( renderer->s_atlas >= 0 )
    {
        glUniform1i(renderer->s_atlas, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, renderer->atlas_texture);
    }
    gl3_blend_ui();
}

static void
gl3_bind_world_draw_state(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    gl3_bind_world_program(renderer);
    if( renderer->z_buffer_enabled )
        GL3ZB_BindDrawState(renderer);
    else
    {
        /* Painter order: the submission order IS the depth order, so the test
         * must never reject. And no culling: the painter sorts faces and has
         * its own reasons to see every one of them. */
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_ALWAYS);
        glDepthMask(GL_FALSE);
        glDisable(GL_CULL_FACE);
    }
}

static void
gl3_release_gpu_mesh_buffers(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    /*
     * Shrink by reallocating storage in place — never glDeleteBuffers +
     * glGenBuffers here. GL_ELEMENT_ARRAY_BUFFER binding is VAO state, and
     * deleting a buffer detaches it only from the VAO bound at that moment:
     * every other group VAO keeps referencing the doomed object while
     * glGenBuffers hands the same *name* to a fresh one. From then on the
     * frame's index upload writes the new object and glDrawElements reads the
     * zombie — no GL error anywhere, the world just stops drawing (this is
     * exactly what happened on the Mac core profile: BATCH3D_CLEAR fires on
     * world load, and every frame after drew 147k indices of zero).
     * glBufferData(NULL) on the same object returns the memory just as well
     * and every attachment stays valid.
     *
     * The EBO's storage is sized through the ARRAY target on purpose: storage
     * belongs to the object, not the binding point, and the ARRAY binding is
     * context state — no VAO's element attachment is disturbed by it.
     */
    for( uint32_t gi = 0u; gi < GL3_GROUP_COUNT; ++gi )
    {
        struct GL3ModelGroup* g = &renderer->groups[gi];
        /* A lane that stages builds keeps the world buffer: after the swap it
         * is the next stage's, and storage that stays resident takes the
         * next stage's upload without the driver committing fresh pages
         * under it (which stalled the swap of the uploading frames). */
        if( gi == TRSPK_VBO_GROUP_WORLD && renderer->build.stage.batch )
            continue;
        /* The retained group keeps its storage too: it refills lazily after a
         * rebuild (track poses baked on first draw), and every doubling from
         * the minimum re-sent the whole arena in one frame (~9 ms at 100 MB). */
        if( gi == TRSPK_VBO_GROUP_STATIC )
            continue;
        if( g->vbo_gpu )
        {
            glBindBuffer(GL_ARRAY_BUFFER, g->vbo_gpu);
            glBufferData(
                GL_ARRAY_BUFFER,
                TRSPK_GL3_GPU_VBO_INIT * trspk_vbo_vertex_size(g->vbo_cpu->format),
                NULL,
                GL_DYNAMIC_DRAW);
            g->gpu_capacity = TRSPK_GL3_GPU_VBO_INIT;
        }
    }

    if( renderer->ebo )
    {
        glBindBuffer(GL_ARRAY_BUFFER, renderer->ebo);
        glBufferData(
            GL_ARRAY_BUFFER,
            TRSPK_GL3_GPU_IBO_INIT * TORIRS_GL_INDEX_SIZE,
            NULL,
            GL_DYNAMIC_DRAW);
        renderer->gpu_ibo_capacity = TRSPK_GL3_GPU_IBO_INIT;
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

static void
gl3_reset_model_group(struct GL3ModelGroup* g)
{
    if( g->arena )
        trspk_modelarena_clear(g->arena);
}

/*
 * Reclaim the retained arena's unloaded ranges, once a frame, before any
 * command reads the pose table. Without it the arena only grows: every model
 * unloaded leaves its poses behind. The GLES3/WebGL2 cores do the same
 * (es3_compact_static_group).
 *
 * Between frames on purpose: the IBO chain holds vertex bases from the draws
 * already issued this frame, and a compaction mid-frame would move them.
 */
static void
gl3_compact_static_group(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    struct GL3ModelGroup* g = &renderer->groups[TRSPK_VBO_GROUP_STATIC];
    if( !g->arena )
        return;
    /* The cap on cached poses -- every frame of a region's animated scenery
     * otherwise stays baked for the region's life -- right before the gc that
     * reclaims what it evicts (trspk_pose_cache_trim). */
    trspk_pose_table_tick(&renderer->poses);
    (void)trspk_pose_cache_trim(&renderer->poses, g->arena, TRSPK_POSE_CACHE_VERTICES);
    if( !trspk_modelarena_gc(g->arena).did_compact )
        return;
    /* Every retained pose was baked into this arena, so the arena is the
     * whole truth: rebuild the table from the slots' new bases. */
    trspk_pose_table_clear(&renderer->poses);
    for( uint32_t slot_index = 0u; slot_index < g->arena->slot_count; slot_index++ )
    {
        const struct TRSPK_ModelSlot* slot = &g->arena->slots[slot_index];
        if( !trspk_modelslot_is_alive(slot) )
            continue;
        trspk_pose_table_relocate(
            &renderer->poses,
            slot->element_id,
            slot->pose_id % TRSPK_POSE_TRACK_COUNT,
            slot->pose_id / TRSPK_POSE_TRACK_COUNT,
            slot->vertex_base);
    }
}

static bool
gl3_upload_group(struct GL3ModelGroup* g)
{
    if( !g->vbo_cpu || g->vbo_gpu == 0u )
        return true;

    const uint32_t vert_count = g->vbo_cpu->vertex_count;
    if( vert_count == 0u )
    {
        trspk_vbo_clear_dirty(g->vbo_cpu);
        return true;
    }

    if( !g->reset_each_frame && !trspk_vbo_is_dirty(g->vbo_cpu) )
        return true;

    /* Only the span the bakes since the last upload marked (TRSPK_VBO's
     * dirty_first/dirty_end). The per-frame group and a GPU buffer about to
     * be replaced go whole. */
    uint32_t upload_from = 0u;
    uint32_t upload_end = vert_count;
    if( !g->reset_each_frame && g->vbo_cpu->dirty_end > g->vbo_cpu->dirty_first )
    {
        upload_from = g->vbo_cpu->dirty_first;
        if( g->vbo_cpu->dirty_end < upload_end )
            upload_end = g->vbo_cpu->dirty_end;
    }
    if( vert_count > g->gpu_capacity )
    {
        upload_from = 0u;
        upload_end = vert_count;
        uint32_t cap = g->gpu_capacity ? g->gpu_capacity : TRSPK_GL3_GPU_VBO_INIT;
        while( cap < vert_count )
            cap *= 2u;
        g->gpu_capacity = cap;

        glBindBuffer(GL_ARRAY_BUFFER, g->vbo_gpu);
        while( glGetError() != GL_NO_ERROR )
            ; /* drain, so the next check is about this allocation */
        glBufferData(
            GL_ARRAY_BUFFER,
            (GLsizeiptr)((size_t)cap * trspk_vbo_vertex_size(g->vbo_cpu->format)),
            NULL,
            GL_DYNAMIC_DRAW);
        {
            GLenum e = glGetError();
            if( e != GL_NO_ERROR || ToriTelemetry_DebugEnv("TORIRS_GL3_VBO_DEBUG") )
                fprintf(stderr,
                        "gl3_upload_group: group %s grow to %u verts (%.1f MiB) err=0x%x%s\n",
                        g->reset_each_frame ? "dynamic" : "static", cap,
                        (double)((size_t)cap * trspk_vbo_vertex_size(g->vbo_cpu->format)) / 1048576.0,
                        (unsigned)e,
                        e != GL_NO_ERROR ? "  <== ALLOCATION FAILED" : "");
        }
    }

    if( upload_from >= upload_end )
    {
        trspk_vbo_clear_dirty(g->vbo_cpu);
        return true;
    }
    glBindBuffer(GL_ARRAY_BUFFER, g->vbo_gpu);
    /* A page's run at a time (core/trspk_vbo.h): the buffer holds vertex i at
     * byte i * stride, so the runs land where one copy would have put them. */
    for( uint32_t from = upload_from; from < upload_end; )
    {
        uint32_t const run = trspk_vbo_run(g->vbo_cpu, from, upload_end);
        glBufferSubData(
            GL_ARRAY_BUFFER,
            (GLintptr)((size_t)from * g->vbo_cpu->stride),
            (GLsizeiptr)((size_t)run * g->vbo_cpu->stride),
            trspk_vbo_at(g->vbo_cpu, from));
        from += run;
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    trspk_vbo_clear_dirty(g->vbo_cpu);
    return true;
}


bool
gl3_ensure_gpu_ibo(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    uint32_t index_count)
{
    if( index_count == 0u )
        return true;

    if( renderer->gpu_ibo_capacity >= index_count )
        return true;

    uint32_t cap = renderer->gpu_ibo_capacity ? renderer->gpu_ibo_capacity : TRSPK_GL3_GPU_IBO_INIT;
    while( cap < index_count )
        cap *= 2u;

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, renderer->ebo);
    glBufferData(
        GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(cap * TORIRS_GL_INDEX_SIZE), NULL, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    renderer->gpu_ibo_capacity = cap;
    return true;
}

/* One os1 world vertex: the painter, the depth pass and Sailing OSRS bake
 * these. position.w carries the face's depth bias. */
static void
gl3_write_vertex_os1(
    struct TRSPK_VBO* vbo,
    uint32_t index,
    float x,
    float y,
    float z,
    float color[4],
    float u,
    float v,
    float tex_id,
    float uv_mode,
    float depth_bias)
{
    struct TRSPK_VertexOpenGl3Os1* const vertex = TRSPK_VBO_AT(vbo, struct TRSPK_VertexOpenGl3Os1, index);
    trspk_vbo_write_vertex_opengl3_os1(vbo, index, x, y, z, color, u, v, tex_id);
    vertex->uv_mode = uv_mode;
    vertex->position[3] = depth_bias;
}

/* One widget-model vertex into the handle's widget buffer: the os1 vertex
 * (the DYNAMIC group's), or a Post-TFA handle's widget vertex
 * (opengl3_os241tfa_vertex.h), whose `word` names the atlas cell and whose
 * texcoord is in the program's s3.11 units. */
static void
gl3_write_widget_vertex(
    struct TRSPK_VBO* vbo,
    uint32_t index,
    float x,
    float y,
    float z,
    float color[4],
    float u,
    float v,
    float tex_id,
    float uv_mode,
    int16_t word)
{
    if( vbo->format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA_WIDGET )
    {
        struct TRSPK_VertexOpenGl3Os241TfaWidget* vertex =
            TRSPK_VBO_AT(vbo, struct TRSPK_VertexOpenGl3Os241TfaWidget, index);
        vertex->position[0] = x;
        vertex->position[1] = y;
        vertex->position[2] = z;
        vertex->position[3] = (float)word;
        memcpy(vertex->color, color, sizeof(vertex->color));
        vertex->texcoord[0] = u * TRSPK_ES3_OS241_TEXCOORD_ONE;
        vertex->texcoord[1] = v * TRSPK_ES3_OS241_TEXCOORD_ONE;
        return;
    }
    {
        struct TRSPK_VertexOpenGl3Os1* vertex = TRSPK_VBO_AT(vbo, struct TRSPK_VertexOpenGl3Os1, index);
        assert(vbo->format == TRSPK_VERTEX_FORMAT_OPENGL3_OS1);
        memset(vertex, 0, sizeof(*vertex));
        vertex->position[0] = x;
        vertex->position[1] = y;
        vertex->position[2] = z;
        memcpy(vertex->color, color, sizeof(vertex->color));
        vertex->texcoord[0] = u;
        vertex->texcoord[1] = v;
        vertex->tex_id = tex_id;
        vertex->uv_mode = uv_mode;
    }
}

static void
gl3_decode_texture_rgba(
    struct ToriDraw_Texture const* tex,
    uint32_t tile_size,
    uint8_t* out_rgba)
{
    uint32_t const src_w = (uint32_t)tex->width;
    uint32_t const src_h = (uint32_t)tex->height;
    uint32_t const pixel_count = tile_size * tile_size * 4u;

    memset(out_rgba, 0, pixel_count);
    if( src_w == 0u || src_h == 0u )
        return;

    for( uint32_t dst_row = 0; dst_row < tile_size; dst_row++ )
    {
        uint32_t const src_row = (dst_row * src_h) / tile_size;
        for( uint32_t dst_col = 0; dst_col < tile_size; dst_col++ )
        {
            uint32_t const src_col = (dst_col * src_w) / tile_size;
            int const texel = tex->texels[src_row * src_w + src_col];
            uint8_t const rv = (uint8_t)((texel >> 16) & 0xFF);
            uint8_t const gv = (uint8_t)((texel >> 8) & 0xFF);
            uint8_t const bv = (uint8_t)(texel & 0xFF);
            uint8_t const av = (tex->opaque || texel != 0) ? 255u : 0u;
            uint32_t const idx = (dst_row * tile_size + dst_col) * 4u;
            out_rgba[idx + 0] = rv;
            out_rgba[idx + 1] = gv;
            out_rgba[idx + 2] = bv;
            out_rgba[idx + 3] = av;
        }
    }
}

/* -----------------------------------------------------------------------
 * Render-command dispatch
 * ----------------------------------------------------------------------- */

static void
gl3_ev_model_unload(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command);

/** Allocate or look up the atlas slot for a cache texture id. Returns -1 when
 *  the id is out of range or the atlas is full. */
static int
gl3_texture_slot(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int tex_id)
{
    int slot;

    assert(renderer);
    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY )
        return -1;
    slot = renderer->tex_slot_of_id[tex_id];
    if( slot >= 0 )
        return slot;
    if( renderer->tex_slot_next >= renderer->tex_cap )
    {
        static int warned;
        if( !warned )
        {
            fprintf(
                stderr,
                "gl3: texture atlas full (%u slots); further textures dropped\n",
                renderer->tex_cap);
            warned = 1;
        }
        return -1;
    }
    slot = (int)renderer->tex_slot_next++;
    renderer->tex_slot_of_id[tex_id] = slot;
    return slot;
}

/*
 * The Post-TFA slot table (TRSPK_UboSlots): a slot's texture has landed in
 * the atlas, with its scroll and cutout -- what each of its vertices used to
 * carry, decided from the same texture fields (trspk_pack_gpu_uv_mode,
 * `opaque`) -- or has gone. Every face naming the slot reads it from the next
 * frame on: one baked before its texture arrived shows it then, without a
 * re-bake. No other handle keeps the table.
 */
static void
gl3_texture_slot_land(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int slot,
    const struct ToriDraw_Texture* tex)
{
    int anim;
    assert(tex);
    assert(slot >= 0);
    assert((uint32_t)slot < renderer->tex_cap);
    if( renderer->vertex_format != TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA )
        return;
    anim = (int)(trspk_pack_gpu_uv_mode(tex->animation_direction, tex->animation_speed) * 0.5f);
    assert(anim >= 0);
    assert(anim < 1024);
    renderer->tex_slot_info[slot] =
        (uint16_t)((uint32_t)anim | (tex->opaque ? 0u : 1u << 14) | 1u << 15);
    renderer->tex_slot_info_dirty = true;
}

static void
gl3_texture_slot_leave(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int slot)
{
    if( renderer->vertex_format != TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA )
        return;
    renderer->tex_slot_info[slot] = 0u;
    renderer->tex_slot_info_dirty = true;
}

static void
gl3_ev_tex_load(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    assert(command->kind == TORIRSRC_TEX_LOAD);

    int tex_id = command->u.tex_load.texture_id;
    struct ToriDraw_Texture* tex = command->u.tex_load.texture;
    int slot;

    if( !tex || !tex->texels )
        return;
    slot = gl3_texture_slot(renderer, tex_id);
    if( slot < 0 )
        return;

    static uint8_t rgba_scratch[TRSPK_ATLAS_TILE * TRSPK_ATLAS_TILE * 4u];
    gl3_decode_texture_rgba(tex, TRSPK_ATLAS_TILE, rgba_scratch);

    trspk_atlas_grid_insert_at(
        &renderer->atlas,
        (uint32_t)slot,
        rgba_scratch,
        TRSPK_ATLAS_TILE * 4u,
        TRSPK_ATLAS_TILE,
        TRSPK_ATLAS_TILE,
        NULL);
    renderer->tex_resident[slot] = 1u;
    gl3_texture_slot_land(renderer, slot, tex);
}

static void
gl3_ev_tex_unload(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    assert(command->kind == TORIRSRC_TEX_UNLOAD);

    const int tex_id = command->u.tex_load.texture_id;
    int slot;

    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY || !renderer->atlas.pixels )
        return;
    slot = renderer->tex_slot_of_id[tex_id];
    if( slot < 0 || (uint32_t)slot >= renderer->tex_cap )
        return;

    struct TRSPK_AtlasTile tile;
    if( !trspk_atlas_grid_tile_for_slot(&renderer->atlas, (uint32_t)slot, &tile) )
        return;

    const size_t row_bytes = (size_t)tile.w * renderer->atlas.channels;
    for( uint32_t row = 0; row < tile.h; row++ )
    {
        uint8_t* dst = renderer->atlas.pixels + (size_t)(tile.y + row) * renderer->atlas.stride +
                       (size_t)tile.x * renderer->atlas.channels;
        memset(dst, 0, row_bytes);
    }
    trspk_atlas_set_dirty(&renderer->atlas);
    renderer->tex_resident[slot] = 0u;
    gl3_texture_slot_leave(renderer, slot);
    /* Keep the slot mapping so a re-load reuses the same tile; the encode
     * already baked the slot into resident VBOs. */
}

static void
gl3_ev_font_unload(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    const int font_id = command->u.font_load.font_id;
    int slot_i = gl3_font_slot_index(renderer, font_id, false);
    if( slot_i < 0 )
        return;

    struct GL3FontSlot* slot = &renderer->font_slots[slot_i];
    if( slot->texture )
    {
        glDeleteTextures(1, &slot->texture);
        slot->texture = 0;
    }
    slot->font = NULL;
    slot->baked = false;
    slot->atlas_w = 0;
    slot->atlas_h = 0;
    slot->font_id = -1;
    memset(slot->glyph_uv, 0, sizeof(slot->glyph_uv));
}

static void
gl3_ev_anim_unload(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    assert(command->kind == TORIRSRC_ANIM_UNLOAD);
    gl3_ev_model_unload(renderer, command);
}

/*
 * BEGIN_3D's camera and viewport: the pass is open from here. `out_rect` is
 * the world viewport in framebuffer pixels, for the depth clear.
 */
void
gl3_begin_3d_viewport(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command,
    int out_rect[4])
{
    assert(command->kind == TORIRSRC_BEGIN_3D);

    renderer->cur_3d = command->u.begin_3d;
    renderer->has_3d = true;
    trspk_pose_pool_tick(&renderer->pose_pool);
    renderer->in3d = true;
    /* Publish the prepared camera block. The prepared projection kernels
     * (the AArch64 assembly, the SSE2 fused-yaw family) are gated on
     * `scene->projection_prepared_camera_source == camera`; until this was
     * here only the soft3d and D3D9 renderers published one, so every model
     * on the GL lanes took the unprepared kernel. The pointer must be the
     * one the projection is called with: &renderer->cur_3d.camera. */
    if( renderer->scene )
        ToriDraw_ScenePrepareProjectionCamera(renderer->scene, &renderer->cur_3d.camera);

    {
        const struct ToriDraw_ViewPort* vp = &renderer->cur_3d.view_port;
        const int vp_w = vp->width > 0 ? vp->width : renderer->width;
        const int vp_h = vp->height > 0 ? vp->height : renderer->height;
        const int wx = vp->x_center - vp_w / 2;
        const int wy = vp->y_center - vp_h / 2;
        trspk_logical_rect_to_framebuffer(
            wx,
            wy,
            vp_w,
            vp_h,
            renderer->height,
            renderer->lb_x,
            renderer->lb_y,
            renderer->lb_w,
            renderer->lb_h,
            renderer->width,
            renderer->height,
            &out_rect[0],
            &out_rect[1],
            &out_rect[2],
            &out_rect[3]);
        glViewport(out_rect[0], out_rect[1], out_rect[2], out_rect[3]);
    }
}

/* The pass's view and projection from its camera (renderer->view, ->proj). */
void
gl3_begin_3d_matrices(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    const struct ToriDraw_ViewPort* vp = &renderer->cur_3d.view_port;
    const struct ToriDraw_Camera* cam = &renderer->cur_3d.camera;
    const struct ToriDraw_Position* cam_pos = &renderer->cur_3d.camera_position;
    const int pass_w = vp->width > 0 ? vp->width : renderer->width;
    const int pass_h = vp->height > 0 ? vp->height : renderer->height;
    trspk_compute_pass_matrices(
        renderer->view,
        renderer->proj,
        (float)cam_pos->x,
        (float)cam_pos->y,
        (float)cam_pos->z,
        ToriDraw_AngleToRadians(cam->pitch),
        ToriDraw_AngleToRadians(cam->yaw),
        pass_w,
        pass_h,
        /* The camera's own projection, not an assumed one. The GPU used to
         * project at a hardcoded scale of 512 while the rasterizer used
         * whatever the layout computed — at this boot's viewport that is
         * ~191, so the GPU drew the world 2.7x magnified about the viewport
         * centre. Identical camera, identical scene, different size. */
        (int)cam->projection_mode,
        cam->projection_scale,
        cam->fov_rpi2048,
        cam->parallel_zoom16);
}

/* The pass's uniforms (see upload_world_ubo for `depth_mode`), its atlas, and
 * the per-frame groups emptied. */
void
gl3_begin_3d_finish(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    float depth_mode)
{
    upload_world_ubo(renderer, renderer->view, renderer->proj, depth_mode);

    if( trspk_atlas_is_dirty(&renderer->atlas) )
        gl3_upload_atlas_texture(renderer);

    for( uint32_t gi = 0u; gi < TRSPK_VBO_GROUP_COUNT; ++gi )
    {
        if( renderer->groups[gi].reset_each_frame )
            gl3_reset_model_group(&renderer->groups[gi]);
    }
}

/* TORIRSRC_WORLD_HOLD: the held world picture, on the rectangle the pass's
 * BEGIN_3D opened (cur_3d), in the target's GL pixels. */
static void
gl3_ev_world_hold(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    const struct ToriDraw_ViewPort* vp = &renderer->cur_3d.view_port;
    const int vp_w = vp->width > 0 ? vp->width : renderer->width;
    const int vp_h = vp->height > 0 ? vp->height : renderer->height;
    int rect[4];

    assert(command->kind == TORIRSRC_WORLD_HOLD);
    trspk_logical_rect_to_framebuffer(
        vp->x_center - vp_w / 2,
        vp->y_center - vp_h / 2,
        vp_w,
        vp_h,
        renderer->height,
        renderer->lb_x,
        renderer->lb_y,
        renderer->lb_w,
        renderer->lb_h,
        renderer->width,
        renderer->height,
        &rect[0],
        &rect[1],
        &rect[2],
        &rect[3]);
    gl3_flush_2d_batch(renderer);
    if( command->u.world_hold.op == TORIRS_WORLD_HOLD_KEEP )
        platform_gl_world_hold_keep(&renderer->world_hold, rect[0], rect[1], rect[2], rect[3]);
    else if( command->u.world_hold.op == TORIRS_WORLD_HOLD_DRAW )
        platform_gl_world_hold_draw(&renderer->world_hold, rect[0], rect[1], rect[2], rect[3]);
}

static void
gl3_ev_begin_3d(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    int rect[4];
    gl3_begin_3d_viewport(renderer, command, rect);
    if( renderer->z_buffer_enabled )
        GL3ZB_BeginPass(renderer, rect[0], rect[1], rect[2], rect[3]);
    gl3_begin_3d_matrices(renderer);
    if( renderer->z_buffer_enabled )
        GL3ZB_ApplyProjectionDepth(renderer, &renderer->cur_3d.camera);
    gl3_begin_3d_finish(renderer, renderer->z_buffer_enabled ? 1.0f : 0.0f);
}

static void
gl3_bake_pose_vertices_os1(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t base,
    struct ToriDraw_ModelHandle model_handle,
    const struct ToriDraw_Position* world_position);

static bool
gl3_upload_group(struct GL3ModelGroup* g);

static void
gl3_zone_projector_drop(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int record);

static void
gl3_world_reserve(
    struct TRSPK_WorldSlot* w,
    struct GL3ModelGroup* g,
    uint64_t vertices);

void
gl3_world_record_count(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriDraw_ModelHandle model)
{
    if( renderer->dbg_timing.on )
        renderer->dbg_timing.add_faces += (uint32_t)trspk_toridraw_face_count(model);
}

/*
 * Bake one record into its build: what BATCH3D_*_ADD did on arrival before
 * the bake was deferred, byte for byte. Only for a record whose element is
 * not detached -- a detached element's model may already be gone, and the
 * build would never draw it anyway.
 */
void
gl3_world_record_bake_os1(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct TRSPK_WorldSlot* w,
    int r)
{
    struct TRSPK_WorldRecord const* record = &w->records[r];
    struct TRSPK_Batch32Reservation reservation;
    trspk_world_record_take(w, r, &reservation);
    gl3_bake_pose_vertices_os1(
        renderer,
        reservation.vbo,
        reservation.triangles,
        reservation.vertex_base,
        record->model,
        &record->world_position);
    gl3_world_record_count(renderer, record->model);
}

/* ---- the bake scheduler's back end (core/trspk_bake.h) ------------------------ */

/* The performance counter in microseconds, without the multiply overflowing
 * on a counter that ticks in nanoseconds. */
static uint64_t
gl3_bake_now_us(void* ctx)
{
    uint64_t const freq = SDL_GetPerformanceFrequency();
    uint64_t const now = SDL_GetPerformanceCounter();
    (void)ctx;
    return now / freq * 1000000u + now % freq * 1000000u / freq;
}

static void
gl3_bake_record(
    void* ctx,
    struct TRSPK_WorldSlot* slot,
    int record)
{
    struct ToriPlatformSDL2_Renderer_GL3* renderer = (struct ToriPlatformSDL2_Renderer_GL3*)ctx;
    assert(renderer->world_record_bake);
    renderer->world_record_bake(renderer, slot, record);
}

/* The span the bakes dirtied, into the build's GPU buffer. Complete: the
 * buffer holds all of it. */
static uint64_t
gl3_bake_upload(
    void* ctx,
    enum TRSPK_BakeSide side,
    bool* out_complete)
{
    struct ToriPlatformSDL2_Renderer_GL3* renderer = (struct ToriPlatformSDL2_Renderer_GL3*)ctx;
    struct GL3ModelGroup* g =
        side == TRSPK_BAKE_SIDE_WORLD ? &renderer->groups[TRSPK_VBO_GROUP_WORLD] : &renderer->stage_group;
    uint64_t bytes = 0u;
    bool ok;
    if( g->vbo_cpu && trspk_vbo_is_dirty(g->vbo_cpu) )
        bytes = (uint64_t)(g->vbo_cpu->dirty_end > g->vbo_cpu->dirty_first ? g->vbo_cpu->dirty_end - g->vbo_cpu->dirty_first
                                                                           : g->vbo_cpu->vertex_count) *
                renderer->vertex_size;
    ok = gl3_upload_group(g);
    if( side == TRSPK_BAKE_SIDE_WORLD )
        trspk_bake_note_world_upload(&renderer->bake, ok);
    *out_complete = ok && g->vbo_gpu != 0u && !(g->vbo_cpu && trspk_vbo_is_dirty(g->vbo_cpu));
    return bytes;
}

static void
gl3_bake_stage_reserve(
    void* ctx,
    uint64_t vertices)
{
    struct ToriPlatformSDL2_Renderer_GL3* renderer = (struct ToriPlatformSDL2_Renderer_GL3*)ctx;
    gl3_world_reserve(&renderer->build.stage, &renderer->stage_group, vertices);
}

/* The retired (or cancelled) stage's CPU storage and its GPU buffer and
 * vertex array: nothing draws from them. The next STAGE_BEGIN makes them
 * again (gl3_stage_ensure) -- a fresh buffer cost the swap 10-25 ms on this
 * driver when it was made at the swap; it is made at the stage's begin now,
 * while the old scene is still drawn. */
static void
gl3_bake_stage_release(void* ctx)
{
    struct ToriPlatformSDL2_Renderer_GL3* renderer = (struct ToriPlatformSDL2_Renderer_GL3*)ctx;
    struct GL3ModelGroup* g = &renderer->stage_group;
    trspk_world_build_stage_release(&renderer->build);
    g->vbo_cpu = trspk_batch32_vbo(renderer->build.stage.batch);
    gl3_world_projectors_free(g);
    gl3_group_delete_gl(g);
}

static void
gl3_bake_report(
    void* ctx,
    char const* kind,
    char const* json)
{
    (void)ctx;
    TORI_TELEM_LINE(BAKE_PROFILE, "gl3_world: %s %s\n", kind, json);
}

/* A desktop GL driver takes a ranged glBufferSubData into a buffer in use
 * without copying all of it: the drawn build goes up every frame it changed. */
#if TORIRS_BAKE_PROFILING
/* BAKE_PROFILING only: the GPU and driver the profile was taken on. */
static char const*
gl3_bake_device(void* ctx)
{
    (void)ctx;
    return (char const*)glGetString(GL_RENDERER);
}
#endif

/* A world became whole: under TORIRS_REBUILD_TIMING, a Post-TFA handle
 * reports the faces its bakes sent to each stream since the last one, and the
 * build's buffer: the bytes it holds and the GPU storage made for it. */
static void
gl3_bake_world_whole(void* ctx)
{
    struct ToriPlatformSDL2_Renderer_GL3* renderer = (struct ToriPlatformSDL2_Renderer_GL3*)ctx;
    struct GL3ModelGroup const* g = &renderer->groups[TRSPK_VBO_GROUP_WORLD];
    if( renderer->dbg_timing.on && renderer->vertex_format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA )
        TORI_TELEM_LINE(REBUILD_TIMING, "gl3_world: whole records=%u common_faces=%llu projector_faces=%llu vertex_bytes=%u+%u "
                      "buffer_bytes=%llu gpu_bytes=%llu\n",
            renderer->build.world.record_count,
            (unsigned long long)(renderer->os241_common_faces - renderer->os241_reported_common),
            (unsigned long long)(renderer->os241_projector_faces - renderer->os241_reported_projector),
            renderer->vertex_size, renderer->group_vertex_size,
            g->vbo_cpu ? (unsigned long long)g->vbo_cpu->vertex_count * renderer->vertex_size : 0ull,
            (unsigned long long)g->gpu_capacity * renderer->vertex_size);
    renderer->os241_reported_common = renderer->os241_common_faces;
    renderer->os241_reported_projector = renderer->os241_projector_faces;
}

/* ---- THE ZONED WORLD's back end (core/trspk_zone.h) ------------------------ */

/* A zone's buffer: `vertices` world vertices of GL storage, contents
 * undefined, with its vertex array (and a Post-TFA handle's projector view of
 * it), the element buffer attached to each. Its name for the bake is its
 * entry here + 1; 0 without a context (the zone stays queued). Only zones
 * ask: the world build of a zoned lane is empty, so no arena is ever wanted,
 * and the retained group keeps its own buffer (no page buffers). */
static uint32_t
gl3_bake_buffer_create(
    void* ctx,
    uint32_t vertices,
    bool arena)
{
    struct ToriPlatformSDL2_Renderer_GL3* renderer = (struct ToriPlatformSDL2_Renderer_GL3*)ctx;
    struct GL3ZoneBuffer* entry;
    uint32_t index;
    GLenum error;
    (void)arena; /* the assert alone reads it under NDEBUG */
    assert(arena);
    assert(vertices > 0u);
    if( !renderer->gl_context )
        return 0u;
    if( renderer->zone_buffer_free_count > 0u )
        index = renderer->zone_buffer_free[--renderer->zone_buffer_free_count];
    else
    {
        if( renderer->zone_buffer_count >= renderer->zone_buffer_cap )
        {
            uint32_t const cap = renderer->zone_buffer_cap ? renderer->zone_buffer_cap * 2u : 256u;
            struct GL3ZoneBuffer* grown = (struct GL3ZoneBuffer*)ToriMem_Realloc(
                ToriMem_Renderer(), renderer->zone_buffers, (size_t)cap * sizeof(*grown));
            uint32_t* free_grown = (uint32_t*)ToriMem_Realloc(
                ToriMem_Renderer(), renderer->zone_buffer_free, (size_t)cap * sizeof(*free_grown));
            assert(grown);
            assert(free_grown);
            renderer->zone_buffers = grown;
            renderer->zone_buffer_free = free_grown;
            renderer->zone_buffer_cap = cap;
        }
        index = renderer->zone_buffer_count++;
    }
    entry = &renderer->zone_buffers[index];
    memset(entry, 0, sizeof(*entry));
    while( glGetError() != GL_NO_ERROR )
        ; /* drain, so the check below is about this buffer */
    glGenBuffers(1, &entry->vbo);
    glBindBuffer(GL_ARRAY_BUFFER, entry->vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)vertices * renderer->vertex_size), NULL, GL_STATIC_DRAW);
    error = glGetError();
    if( error != GL_NO_ERROR )
    {
        fprintf(stderr, "gl3_zone: buffer of %u vertices refused: glGetError 0x%x\n", vertices, (unsigned)error);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glDeleteBuffers(1, &entry->vbo);
        entry->vbo = 0u;
        renderer->zone_buffer_free[renderer->zone_buffer_free_count++] = index;
        return 0u;
    }
    entry->vertices = vertices;
    glGenVertexArrays(1, &entry->vao);
    glBindVertexArray(entry->vao);
    bind_vbo_attribs(renderer, entry->vbo, renderer->vertex_format);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, renderer->ebo);
    glBindVertexArray(0);
    if( renderer->vertex_format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA )
    {
        glGenVertexArrays(1, &entry->projector_vao);
        glBindVertexArray(entry->projector_vao);
        bind_vbo_attribs(renderer, entry->vbo, TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA_PROJECTOR);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, renderer->ebo);
        glBindVertexArray(0);
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return index + 1u;
}

static void
gl3_bake_buffer_delete(
    void* ctx,
    uint32_t buffer)
{
    struct ToriPlatformSDL2_Renderer_GL3* renderer = (struct ToriPlatformSDL2_Renderer_GL3*)ctx;
    struct GL3ZoneBuffer* entry;
    assert(buffer > 0u);
    assert(buffer <= renderer->zone_buffer_count);
    entry = &renderer->zone_buffers[buffer - 1u];
    assert(entry->vbo);
    if( entry->vao )
        glDeleteVertexArrays(1, &entry->vao);
    if( entry->projector_vao )
        glDeleteVertexArrays(1, &entry->projector_vao);
    glDeleteBuffers(1, &entry->vbo);
    memset(entry, 0, sizeof(*entry));
    renderer->zone_buffer_free[renderer->zone_buffer_free_count++] = buffer - 1u;
}

/* One record of a zone into the scratch, by the renderer's record bake
 * (zone_record_bake), at its zone-local position. */
static void
gl3_bake_zone_record(
    void* ctx,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base)
{
    struct ToriPlatformSDL2_Renderer_GL3* renderer = (struct ToriPlatformSDL2_Renderer_GL3*)ctx;
    /* Every handle names its bake when it is made. */
    assert(renderer->zone_record_bake);
    renderer->zone_record_bake(renderer, zone, record, vbo, triangles, vertex_base);
}

/* A zone's scratch into its buffer, whole, from offset 0: a run a scratch
 * page, all in this one call. The buffer was never drawn from (a zone is
 * immutable), so nothing in flight reads what this writes. */
static bool
gl3_bake_zone_upload(
    void* ctx,
    uint32_t buffer,
    const struct TRSPK_VBO* vbo,
    uint32_t vertices)
{
    struct ToriPlatformSDL2_Renderer_GL3* renderer = (struct ToriPlatformSDL2_Renderer_GL3*)ctx;
    struct GL3ZoneBuffer const* entry;
    GLenum error;
    assert(buffer > 0u);
    assert(buffer <= renderer->zone_buffer_count);
    assert(vbo);
    if( !renderer->gl_context )
        return false;
    entry = &renderer->zone_buffers[buffer - 1u];
    assert(entry->vbo);
    assert(vertices <= entry->vertices);
    assert(vbo->stride == renderer->vertex_size);
    while( glGetError() != GL_NO_ERROR )
        ; /* drain, so the check below is about this upload */
    glBindBuffer(GL_ARRAY_BUFFER, entry->vbo);
    for( uint32_t from = 0u; from < vertices; )
    {
        uint32_t const run = trspk_vbo_run(vbo, from, vertices);
        glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)((size_t)from * vbo->stride), (GLsizeiptr)((size_t)run * vbo->stride),
            trspk_vbo_at(vbo, from));
        from += run;
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    error = glGetError();
    if( error != GL_NO_ERROR )
    {
        fprintf(stderr, "gl3_zone: upload of %u vertices refused: glGetError 0x%x\n", vertices, (unsigned)error);
        return false;
    }
    if( renderer->dbg_timing.on )
        renderer->dbg_timing.upload_bytes[TRSPK_VBO_GROUP_WORLD] += (uint64_t)vertices * vbo->stride;
    return true;
}

/* Zone `zone`'s records are about to go: what was keyed by them goes too --
 * the depth pass's face classes (by element, but for an index another zone
 * holds too: a removed element's hidden record, its index reused by the next
 * scene) and a Post-TFA record's projector run. */
static void
gl3_bake_zone_dropped(
    void* ctx,
    uint32_t zone)
{
    struct ToriPlatformSDL2_Renderer_GL3* renderer = (struct ToriPlatformSDL2_Renderer_GL3*)ctx;
    struct TRSPK_ZoneTable const* table = renderer->bake.zones;
    struct TRSPK_Zone const* z = trspk_zone_get(table, zone);
    for( uint32_t i = 0u; i < z->record_count; i++ )
    {
        int const element = trspk_zone_record(table, z->records[i])->element_id;
        if( !trspk_zone_element_elsewhere(table, element, zone) )
            GL3ZB_ForgetElement(renderer, element);
        gl3_zone_projector_drop(renderer, z->records[i]);
    }
}

/* TORIRS_REBUILD_TIMING: one line a window presented ("present": its zones,
 * those up, those sent for it, the uploads and bytes of those, frames from
 * the first ZONE_BEGIN) and one when it is whole ("whole"). */
static void
gl3_bake_zone_window(
    void* ctx,
    char const* what,
    const struct TRSPK_ZoneWindowStats* stats)
{
    struct ToriPlatformSDL2_Renderer_GL3* renderer = (struct ToriPlatformSDL2_Renderer_GL3*)ctx;
    if( !renderer->dbg_timing.on )
        return;
    TORI_TELEM_LINE(REBUILD_TIMING,
        "gl3_zone: %s base=%d,%d size=%d zones=%u uploaded=%u fresh=%u uploads=%u kb=%llu frames=%u "
        "gpu_mb=%llu\n",
        what,
        stats->base_x,
        stats->base_z,
        stats->size,
        stats->zones,
        stats->uploaded,
        stats->fresh,
        stats->uploads,
        (unsigned long long)(stats->bytes >> 10),
        stats->frames,
        (unsigned long long)(trspk_zone_gpu_bytes(renderer->bake.zones, renderer->vertex_size) >> 20));
}

void
gl3_zone_record_bake_os1(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base)
{
    struct TRSPK_ZoneRecord const* baking;
    assert(renderer);
    (void)zone;
    baking = trspk_zone_record(renderer->bake.zones, record);
    gl3_bake_pose_vertices_os1(renderer, vbo, triangles, vertex_base, baking->model, &baking->position);
    gl3_world_record_count(renderer, baking->model);
}

bool
gl3_zone_place(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    int face_count,
    uint32_t* out_binding,
    uint32_t* out_vertex_base,
    int* out_record)
{
    struct TRSPK_ZoneRecord const* record;
    int r;
    assert(renderer);
    assert(out_binding);
    assert(out_vertex_base);
    assert(out_record);
    r = trspk_zone_find(renderer->bake.zones, element_id, anim_index, pose_id);
    if( r < 0 )
        return false;
    record = trspk_zone_record(renderer->bake.zones, r);
    /* Found and not held (trspk_bake_hold): its zone is up, and a record a
     * draw resolves to was baked (a hidden one never is, and stays hidden). */
    assert(record->vertex_base != UINT32_MAX);
    /* The zone does not describe the element as it is drawn now (as
     * gl3_world_pose_entry asks of the world build): the other paths. */
    if( record->vertex_count != (uint32_t)face_count * 3u )
        return false;
    *out_binding = GL3_ZONE_BINDING + record->zone;
    *out_vertex_base = record->vertex_base;
    *out_record = r;
    return true;
}

/* A zoned add (ToriDraw_SceneSetZoneCommands: every add is a zone's), as the
 * world build's add took it. */
static void
gl3_zone_add(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    const struct ToriRS_RenderCommand_Batch* batch,
    int anim_index)
{
    int face_count;
    assert(batch->zoned);
    if( batch->element_id < 0 || batch->model.kind == TORIDRAWMK_NONE )
        return;
    face_count = trspk_toridraw_face_count(batch->model);
    /* An empty model is no record; one past a record's page cannot be placed
     * whole in the scratch (the world build's limit too). */
    if( face_count <= 0 || (uint32_t)face_count * 3u > TRSPK_POSE_MAX_VERTICES )
        return;
    trspk_zone_add(
        &renderer->bake,
        batch->zone_x,
        batch->zone_z,
        batch->element_id,
        anim_index,
        batch->pose_id >= 0 ? batch->pose_id : 0,
        (uint32_t)face_count * 3u,
        batch->model,
        &batch->world_position);
}

/* ZONE_BEGIN / _END / _DROP and WORLD_PRESENT (render/torirs_render.h). */
static void
gl3_ev_zone(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    struct ToriRS_RenderCommand_Zone const* zone = &command->u.zone;
    /* A lane that takes zone commands is zoned (gl3_bake_init). */
    assert(renderer->bake.zones);
    if( command->kind == TORIRSRC_ZONE_BEGIN )
        trspk_zone_begin(&renderer->bake, zone->zone_x, zone->zone_z, zone->key);
    else if( command->kind == TORIRSRC_ZONE_END )
        trspk_zone_end(&renderer->bake, zone->zone_x, zone->zone_z);
    else if( command->kind == TORIRSRC_ZONE_DROP )
        trspk_zone_drop(&renderer->bake, zone->zone_x, zone->zone_z, zone->key);
    else
    {
        assert(command->kind == TORIRSRC_WORLD_PRESENT);
        trspk_zone_present(&renderer->bake, zone->zone_x, zone->zone_z, zone->size_zones);
        /* The origin the program holds may be another zone's now. */
        renderer->zone_origin_set = false;
    }
}

static void
gl3_bake_init(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    struct TRSPK_BakeBackend backend;
    struct TRSPK_BakeCaps caps;
    memset(&backend, 0, sizeof(backend));
    backend.ctx = renderer;
    backend.now_us = gl3_bake_now_us;
    backend.bake = gl3_bake_record;
    backend.upload = gl3_bake_upload;
    backend.stage_reserve = gl3_bake_stage_reserve;
    backend.scene = &renderer->scene;
    backend.device = TRSPK_BAKE_PROF_HOOK(gl3_bake_device);
    backend.stage_release = gl3_bake_stage_release;
    backend.report = gl3_bake_report;
    backend.prof_on = TRSPK_BAKE_PROF_HOOK(TrspkBakeTelemetry_On);
    memset(&caps, 0, sizeof(caps));
    caps.stage_prebake = true;
    caps.vertex_bytes = renderer->vertex_size;
    caps.page_vertex_bytes = renderer->group_vertex_size;
    caps.layout = renderer->vertex_format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA
                      ? "i16x4 un8x4 i16x2 (common) / i16x4 un8x4 i16x4 i16x4 i16x2 (projector), DYNAMIC (native GL)"
                      : "f32 attributes only, DYNAMIC (native GL)";
    backend.world_whole = gl3_bake_world_whole;
    /* The static world is zones (core/trspk_zone.h): a buffer each, baked
     * zone-local, the window presented the only swap. The world build stays
     * empty. A zone's buffer is the pool's kind of buffer (buffer_create),
     * which makes this lane pooled: no arena is ever asked for (the build
     * has nothing to take one), and the retained group keeps its own
     * buffer (gl3_upload_group, no page buffers). */
    backend.buffer_create = gl3_bake_buffer_create;
    backend.buffer_delete = gl3_bake_buffer_delete;
    backend.zone_bake = gl3_bake_zone_record;
    backend.zone_upload = gl3_bake_zone_upload;
    backend.zone_dropped = gl3_bake_zone_dropped;
    backend.zone_window = gl3_bake_zone_window;
    caps.arena_pages = 1u;
    caps.zoned = true;
    caps.zone_format = renderer->vertex_format;
    trspk_bake_init(&renderer->bake, &renderer->build, &backend, caps);
}

void
gl3_world_prefill(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    const struct GL3FrameState* state,
    void (*bake)(struct ToriPlatformSDL2_Renderer_GL3* renderer, struct TRSPK_WorldSlot* w, int r))
{
    uint64_t const freq = SDL_GetPerformanceFrequency();
    uint64_t const start = state->t_render_start;
    gl3->world_record_bake = bake;
    trspk_bake_frame(&gl3->bake, start / freq * 1000000u + start % freq * 1000000u / freq);
}

const struct TRSPK_Batch32Entry*
gl3_world_pose_entry(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand_Model const* mcmd,
    int anim_index,
    int pose_id)
{
    struct TRSPK_WorldSlot* w = &renderer->build.world;
    const struct TRSPK_Batch32Entry* entry;
    if( !trspk_world_slot_describes(w, mcmd->element_id) )
        return NULL;
    entry = trspk_batch32_find_entry(
        w->batch, ToriDraw_ElementIndexOfRaw(mcmd->element_id), anim_index, pose_id);
    if( !entry ||
        entry->vertex_count != (uint32_t)trspk_toridraw_face_count(mcmd->model) * 3u )
        return NULL;
    return entry;
}

struct GL3ModelGroup*
gl3_world_group_of(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    const struct TRSPK_WorldSlot* w)
{
    assert(w == &renderer->build.world || w == &renderer->build.stage);
    return w == &renderer->build.world ? &renderer->groups[TRSPK_VBO_GROUP_WORLD] : &renderer->stage_group;
}

/* A build's projector entries emptied, their storage kept for the next. */
static void
gl3_world_projectors_drop(struct GL3ModelGroup* g)
{
    for( uint32_t i = 0u; i < g->projector_cap; i++ )
        ToriMem_Free(ToriMem_Renderer(), g->projectors[i].rank);
    if( g->projectors )
        memset(g->projectors, 0, (size_t)g->projector_cap * sizeof(*g->projectors));
}

static void
gl3_world_projectors_free(struct GL3ModelGroup* g)
{
    gl3_world_projectors_drop(g);
    ToriMem_Free(ToriMem_Renderer(), g->projectors);
    g->projectors = NULL;
    g->projector_cap = 0u;
}

/* Entry `index` of a projector table, the table grown (zeroed) to hold it. */
static struct GL3WorldProjector*
gl3_projector_table_slot(
    struct GL3WorldProjector** table,
    uint32_t* cap,
    uint32_t index)
{
    if( index >= *cap )
    {
        uint32_t grown_cap = *cap ? *cap : 1024u;
        struct GL3WorldProjector* grown;
        while( grown_cap <= index )
            grown_cap *= 2u;
        grown = (struct GL3WorldProjector*)ToriMem_Realloc(
            ToriMem_Renderer(), *table, (size_t)grown_cap * sizeof(*grown));
        assert(grown);
        memset(grown + *cap, 0, (size_t)(grown_cap - *cap) * sizeof(*grown));
        *table = grown;
        *cap = grown_cap;
    }
    return &(*table)[index];
}

struct GL3WorldProjector*
gl3_world_projector_slot(
    struct GL3ModelGroup* g,
    uint32_t entry_index)
{
    assert(g);
    return gl3_projector_table_slot(&g->projectors, &g->projector_cap, entry_index);
}

struct GL3WorldProjector*
gl3_zone_projector_slot(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int record)
{
    assert(renderer);
    assert(record >= 0);
    return gl3_projector_table_slot(&renderer->zone_projectors, &renderer->zone_projector_cap, (uint32_t)record);
}

const struct GL3WorldProjector*
gl3_zone_projector_of(
    const struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int record)
{
    assert(renderer);
    assert(record >= 0);
    if( (uint32_t)record >= renderer->zone_projector_cap || renderer->zone_projectors[record].faces == 0u )
        return NULL;
    return &renderer->zone_projectors[record];
}

/* A zone record's projector run forgotten (its rank freed): the record is
 * baked again, or goes. */
static void
gl3_zone_projector_drop(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int record)
{
    struct GL3WorldProjector* projector;
    if( (uint32_t)record >= renderer->zone_projector_cap )
        return;
    projector = &renderer->zone_projectors[record];
    ToriMem_Free(ToriMem_Renderer(), projector->rank);
    memset(projector, 0, sizeof(*projector));
}

const struct GL3WorldProjector*
gl3_world_projector_of(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    const struct TRSPK_Batch32Entry* entry)
{
    struct GL3ModelGroup const* g = &renderer->groups[TRSPK_VBO_GROUP_WORLD];
    uint32_t index;
    assert(entry);
    index = (uint32_t)(entry - trspk_batch32_get_entry(renderer->build.world.batch, 0u));
    if( index >= g->projector_cap || g->projectors[index].faces == 0u )
        return NULL;
    return &g->projectors[index];
}

/* Empty a slot: its detach marks, its contents, its records, and where its
 * projector faces were. The drawn
 * build also forgets its depth-pass materials, keyed by element ids the next
 * build will hand out again (a stage was never drawn, so it has none). */
static void
gl3_world_drop(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct TRSPK_WorldSlot* w)
{
    gl3_world_projectors_drop(gl3_world_group_of(renderer, w));
    if( w == &renderer->build.world )
    {
        const uint32_t entry_count = trspk_batch32_entry_count(w->batch);
        for( uint32_t i = 0u; i < entry_count; i++ )
            GL3ZB_ForgetElement(renderer, trspk_batch32_get_entry(w->batch, i)->element_id);
    }
    trspk_world_slot_drop(w);
}

static void
gl3_ev_batch3d_clear(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    assert(command->kind == TORIRSRC_BATCH3D_CLEAR);
    /* Zoned (core/trspk_zone.h), the world build is empty and stays so: the
     * scene drops zones one by one (ZONE_DROP), and a scene reset drops them
     * all here. A clear_all still clears the retained models, below. */
    if( renderer->bake.zones )
    {
        if( command->u.batch.scene_reset )
            trspk_zone_drop_all(&renderer->bake);
    }
    else
    {
        if( trspk_world_build_clear_hits_world(
                &renderer->build, command->u.batch.batch_id, command->u.batch.clear_all) )
        {
            gl3_world_drop(renderer, &renderer->build.world);
            trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_CLEAR);
        }
        /* The stage goes with a cancelled rebuild (its own id) or a
         * whole-scene reset; view 0's static pool cleared for the swap
         * leaves it. Cancelled: everything it took goes now
         * (gl3_bake_stage_release). */
        if( trspk_world_build_clear_hits_stage(
                &renderer->build, command->u.batch.batch_id, command->u.batch.scene_reset) )
        {
            gl3_world_drop(renderer, &renderer->build.stage);
            trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_STAGE_CANCEL);
        }
    }
    if( !command->u.batch.clear_all )
        return;

    /* A scene reset: the retained models went with it. */
    trspk_pose_table_clear(&renderer->poses);
    trspk_anim_track_forget_all(&renderer->anim_tracks);
    /* Its pages too (trspk_modelarena_release): the next region is made of
     * them. */
    if( renderer->groups[TRSPK_VBO_GROUP_STATIC].arena )
        trspk_modelarena_release(renderer->groups[TRSPK_VBO_GROUP_STATIC].arena);
    gl3_release_gpu_mesh_buffers(renderer);
}

static void
gl3_ev_model_unload(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    assert(command->kind == TORIRSRC_MODEL_UNLOAD || command->kind == TORIRSRC_ANIM_UNLOAD);

    const int element_id = command->u.model_load.element_id;
    trspk_modelarena_unload_element(renderer->groups[TRSPK_VBO_GROUP_STATIC].arena, element_id);
    trspk_pose_table_remove_element(&renderer->poses, element_id);
    trspk_anim_track_forget_element(&renderer->anim_tracks, element_id);
    GL3ZB_ForgetElement(renderer, element_id);
    trspk_world_build_detach(&renderer->build, element_id);
    /* A zone's record of it is drawn no more (core/trspk_zone.h: a runtime
     * change hides its record; the replacement is drawn the retained way). */
    trspk_zone_hide(&renderer->bake, element_id);
}

/** Ensure `tex_id` is resident in the atlas. Returns the atlas slot, or -1. */
static int
gl3_ensure_texture(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int tex_id)
{
    struct ToriDraw_Texture* tex;
    static uint8_t rgba_scratch[TRSPK_ATLAS_TILE * TRSPK_ATLAS_TILE * 4u];
    int slot;

    if( tex_id < 0 || !renderer->scene )
        return -1;
    slot = gl3_texture_slot(renderer, tex_id);
    if( slot < 0 )
        return -1;
    if( renderer->tex_resident[slot] )
        return slot;
    tex = ToriDraw_TextureMapGet(
        &ToriDraw_SceneTexState(renderer->scene)->texture_map, tex_id);
    if( !tex || !tex->texels )
        return -1;
    gl3_decode_texture_rgba(tex, TRSPK_ATLAS_TILE, rgba_scratch);
    if( !trspk_atlas_grid_insert_at(
            &renderer->atlas,
            (uint32_t)slot,
            rgba_scratch,
            TRSPK_ATLAS_TILE * 4u,
            TRSPK_ATLAS_TILE,
            TRSPK_ATLAS_TILE,
            NULL) )
        return -1;
    renderer->tex_resident[slot] = 1u;
    gl3_texture_slot_land(renderer, slot, tex);
    return slot;
}

uint32_t
gl3_texture_cell(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int tex_id)
{
    if( tex_id < 0 )
        return 0u;
    /* Loaded now when the scene has it; the slot is the id's either way. */
    (void)gl3_ensure_texture(renderer, tex_id);
    if( tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY || renderer->tex_slot_of_id[tex_id] < 0 )
        return 0u;
    return (uint32_t)renderer->tex_slot_of_id[tex_id] + 1u;
}

/*
 * One face of a model pose, ready to write: baked, its texture made resident
 * and encoded, its triangle's draw config set, and its rev-241 depth bias.
 * False: the face has nothing to bake. Every GL3 world bake runs its faces
 * through this and writes them in its own vertex.
 */
bool
gl3_bake_face(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriDraw_ModelHandle model_handle,
    uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement,
    struct TRSPK_Triangles* triangles,
    uint32_t base,
    struct TRSPK_ToriDrawBakeFaceVerts* face,
    float* out_depth_bias)
{
    if( !trspk_toridraw_bake_face_handle(
            model_handle, face_index, placement, renderer->scene, true,
            TRSPK_BAKE_COLOR_FLOAT, face) )
        return false;
    {
        int const slot = gl3_ensure_texture(renderer, face->tex_id);
        face->tex_id_encoded = trspk_encode_vertex_tex_id(
            slot, face->tex_cutout, (int)renderer->tex_cap);
    }

    trspk_triangles_set(triangles, (base / 3u) + face_index, TRSPK_TRIANGLES_ATLAS);

    /* The rev-241 depth buffer keys a face at its camera depth less
     * twice this [class174.field2408]: a floor glow or a sword's shadow
     * authored on the ground wins the floor by it. */
    *out_depth_bias = 0.0f;
    if( ToriDraw_ModelKindIsFull(model_handle.kind) &&
        model_handle.u.model.model->face_z_offsets )
        *out_depth_bias = 2.0f * (float)model_handle.u.model.model->face_z_offsets[face_index];
    return true;
}

/*
 * Write one model pose, three os1 vertices per face, into `vbo` at `base`, and
 * its triangles' draw config into `triangles`. The storage is the caller's: a
 * slot of an arena group, or a reservation in the world build.
 */
static void
gl3_bake_pose_vertices_os1(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t base,
    struct ToriDraw_ModelHandle model_handle,
    const struct ToriDraw_Position* world_position)
{
    const uint32_t tri_count = (uint32_t)trspk_toridraw_face_count(model_handle);
    assert(renderer->scene);
    assert(vbo);
    assert(triangles);
    assert(vbo->format == TRSPK_VERTEX_FORMAT_OPENGL3_OS1);

    /* Resolved once for the model, not once per corner. */
    struct TRSPK_WorldPlacement placement;
    trspk_toridraw_placement_init(&placement, world_position);

    for( uint32_t face_index = 0; face_index < tri_count; face_index++ )
    {
        const uint32_t vi = base + face_index * 3u;
        struct TRSPK_ToriDrawBakeFaceVerts face;
        float depth_bias;
        if( !gl3_bake_face(
                renderer, model_handle, face_index, &placement, triangles, base, &face,
                &depth_bias) )
            continue;
        gl3_write_vertex_os1(
            vbo, vi + 0u, face.wx_a, face.wy_a, face.wz_a, face.color_a, face.uv.u1, face.uv.v1,
            face.tex_id_encoded, face.uv_mode, depth_bias);
        gl3_write_vertex_os1(
            vbo, vi + 1u, face.wx_b, face.wy_b, face.wz_b, face.color_b, face.uv.u2, face.uv.v2,
            face.tex_id_encoded, face.uv_mode, depth_bias);
        gl3_write_vertex_os1(
            vbo, vi + 2u, face.wx_c, face.wy_c, face.wz_c, face.color_c, face.uv.u3, face.uv.v3,
            face.tex_id_encoded, face.uv_mode, depth_bias);
    }
    trspk_vbo_mark_dirty_range(vbo, base, tri_count * 3u);
}

/* An arena slot for one pose of `face_count` faces, the pose's old slot
 * released first when it goes in the pose table. Its vertex base, or
 * UINT32_MAX when there is none to give. */
uint32_t
gl3_arena_reserve(
    struct GL3ModelGroup* g,
    int element_id,
    int anim_index,
    int pose_id,
    int face_count,
    bool update_pose_table)
{
    int arena_pose_id;
    assert(g->arena);
    assert(g->vbo_cpu);
    if( face_count <= 0 )
        return UINT32_MAX;
    if( anim_index < 0 || anim_index >= TRSPK_POSE_TRACK_COUNT || pose_id < 0 ||
        pose_id > (INT_MAX - anim_index) / TRSPK_POSE_TRACK_COUNT )
        return UINT32_MAX;
    arena_pose_id = pose_id * TRSPK_POSE_TRACK_COUNT + anim_index;

    if( update_pose_table )
    {
        const uint32_t existing_slot = trspk_modelarena_find(g->arena, element_id, arena_pose_id);
        if( existing_slot != TRSPK_MODELSLOT_NULL_IDX )
            trspk_modelarena_unload(g->arena, existing_slot);
    }
    const uint32_t slot_index =
        trspk_modelarena_load(g->arena, element_id, arena_pose_id, (uint32_t)face_count * 3u);
    const struct TRSPK_ModelSlot* model_slot = trspk_modelarena_get(g->arena, slot_index);
    if( !model_slot )
        return UINT32_MAX;
    return model_slot->vertex_base;
}

/* The baked pose at `base` into the pose table, when it goes there. */
void
gl3_arena_commit(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t base,
    bool update_pose_table)
{
    if( update_pose_table )
        trspk_pose_table_set(&renderer->poses, element_id, anim_index, pose_id, base);
}

static uint32_t
gl3_bake_into_arena_os1(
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
    gl3_bake_pose_vertices_os1(renderer, g->vbo_cpu, &g->triangles, base, model_handle, world_position);
    gl3_arena_commit(renderer, element_id, anim_index, pose_id, base, update_pose_table);
    return base;
}

/*
 * One pose of an announced track, as a model of its own: the model's bind
 * pose copied and posed to `frame`. Exactly what ANIM_LOAD baked for every
 * frame up front before poses were baked on first draw. The caller bakes it
 * and frees it (ToriDraw_ModelFree).
 */
struct ToriDraw_Model*
gl3_track_pose_copy(
    struct ToriDraw_Model* source,
    struct ToriDraw_Animation* animation,
    int frame)
{
    struct ToriDraw_SkeletalAnim* skeletal = animation->skeletal;
    struct ToriDraw_Model* baked = ToriDraw_ModelCopy(source);
    assert(baked);
    const struct ToriDraw_ModelCold* source_bind = ToriDraw_ModelColdRead(source);

    if( source_bind->original_vertices_x && source_bind->original_vertices_y &&
        source_bind->original_vertices_z && baked->vertex_count == source->vertex_count )
    {
        size_t vertex_bytes = (size_t)baked->vertex_count * sizeof(*baked->vertices_x);
        memcpy(baked->vertices_x, source_bind->original_vertices_x, vertex_bytes);
        memcpy(baked->vertices_y, source_bind->original_vertices_y, vertex_bytes);
        memcpy(baked->vertices_z, source_bind->original_vertices_z, vertex_bytes);
    }
    if( baked->face_alphas && source_bind->original_face_alphas &&
        baked->face_count == source->face_count )
        memcpy(
            baked->face_alphas,
            source_bind->original_face_alphas,
            (size_t)baked->face_count * sizeof(*baked->face_alphas));
    ToriDraw_ModelCaptureOriginalVertices(baked);
    const struct ToriDraw_ModelCold* skin = ToriDraw_ModelColdRead(baked);
    bool posed = false;
    if( skeletal )
    {
        int skeletal_frame = frame < skeletal->frame_count ? frame : 0;
        if( skeletal->frame_count > 0 && ToriDraw_SkeletalTrackBaked(&skeletal->palette) && skin->animaya_vertex_count > 0 &&
            skin->animaya_group_counts && skin->animaya_groups && skin->animaya_scales )
        {
            ToriDraw_ModelAnimateSkeletal(baked, skeletal, skeletal_frame);
            posed = true;
        }
    }
    else if( animation->frames[frame].length > 0 )
    {
        ToriDraw_ModelAnimateFrame(baked, animation->base, &animation->frames[frame]);
        posed = true;
    }
    /* Every pose that DID run has already re-applied the model's
     * post-animation resize; the rest pose is the one path that has not,
     * and it still has to be baked at render scale. */
    if( !posed )
        ToriDraw_ModelApplyPostTransforms(baked);
    return baked;
}

/* One pose of an announced track into the static arena. */
static void
gl3_bake_track_pose_os1(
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
    gl3_bake_into_arena_os1(renderer, &renderer->groups[TRSPK_VBO_GROUP_STATIC],
        element_id,
        anim_index,
        frame,
        baked_handle,
        world_position,
        true);
    ToriDraw_ModelFree(baked);
}


static void
gl3_animation_track_unload(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int element_id,
    int anim_index)
{
    struct TRSPK_ModelArena* arena;

    if( element_id < 0 || anim_index < 0 || anim_index >= TRSPK_POSE_TRACK_COUNT )
        return;
    assert(renderer);
    arena = renderer->groups[TRSPK_VBO_GROUP_STATIC].arena;
    if( !arena )
        return;

    for( uint32_t slot_index = 0u; slot_index < arena->slot_count; slot_index++ )
    {
        const struct TRSPK_ModelSlot* slot = &arena->slots[slot_index];
        if( trspk_modelslot_is_alive(slot) && slot->element_id == element_id &&
            slot->pose_id % TRSPK_POSE_TRACK_COUNT == anim_index )
            trspk_modelarena_unload(arena, slot_index);
    }
    trspk_pose_table_remove_track(&renderer->poses, element_id, anim_index);
    GL3ZB_ForgetTrack(renderer, element_id, anim_index);
    trspk_anim_track_forget(&renderer->anim_tracks, element_id, anim_index);
}

static void
gl3_ev_anim_load(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    assert(command->kind == TORIRSRC_ANIM_LOAD);

    const int element_id = command->u.anim_load.element_id;
    struct ToriDraw_Animation* animation = command->u.anim_load.animation;
    struct ToriDraw_SkeletalAnim* skeletal = animation ? animation->skeletal : NULL;
    const struct ToriDraw_ModelHandle* base_handle = &command->u.anim_load.model;
    const struct ToriDraw_Position* world_position = &command->u.anim_load.world_position;
    int anim_index = command->u.anim_load.anim_index;

    if( !animation || animation->frame_count <= 0 ||
        (!skeletal && (!animation->base || !animation->frames)) ||
        anim_index < 0 || anim_index >= TRSPK_POSE_TRACK_COUNT ||
        !ToriDraw_ModelKindIsFull(base_handle->kind) ||
        !base_handle->u.model.model )
        return;

    struct ToriDraw_Model* source = base_handle->u.model.model;

    /* Pose keys do not carry a sequence id.  Clear the old track so frame zero
     * cannot keep resolving to MODEL_LOAD's rest pose and a shorter replacement
     * cannot serve stale tail frames. */
    uint64_t const t_scan = GL3_TICKS(renderer);
    gl3_animation_track_unload(renderer, element_id, anim_index);
    trspk_world_build_detach(&renderer->build, element_id);
    /* A zone's record of it is drawn no more (core/trspk_zone.h: a runtime
     * change hides its record; the replacement is drawn the retained way). */
    trspk_zone_hide(&renderer->bake, element_id);
    if( renderer->dbg_timing.on )
        renderer->dbg_timing.anim_scan_ticks += SDL_GetPerformanceCounter() - t_scan;

    /* Announced, not baked: each pose is baked the first time a draw asks
     * for it (gl3_ev_model_draw -> gl3_bake_track_pose_os1). */
    trspk_anim_track_announce(
        &renderer->anim_tracks, element_id, anim_index, source, animation, world_position);
}

/* What a MODEL_LOAD replaces: every pose the element had, its tracks, its
 * depth-pass materials and its place in the world build. */
void
gl3_model_load_forget(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int element_id)
{
    trspk_modelarena_unload_element(
        renderer->groups[TRSPK_VBO_GROUP_STATIC].arena, element_id);
    trspk_pose_table_remove_element(&renderer->poses, element_id);
    trspk_anim_track_forget_element(&renderer->anim_tracks, element_id);
    GL3ZB_ForgetElement(renderer, element_id);
    trspk_world_build_detach(&renderer->build, element_id);
    /* A zone's record of it is drawn no more (core/trspk_zone.h: a runtime
     * change hides its record; the replacement is drawn the retained way). */
    trspk_zone_hide(&renderer->bake, element_id);
}

void
gl3_model_load_os1(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    int element_id;
    assert(command->kind == TORIRSRC_MODEL_LOAD);
    element_id = command->u.model_load.element_id;
    gl3_model_load_forget(renderer, element_id);
    gl3_bake_into_arena_os1(renderer, &renderer->groups[TRSPK_VBO_GROUP_STATIC],
        element_id,
        0,
        0,
        command->u.model_load.model,
        &command->u.model_load.world_position,
        true);
}

/*
 * The world build. BEGIN starts a new one over whatever was there; the adds
 * are recorded (gl3_world_record_add) and baked after the frame, the poses
 * the draws held back first (core/trspk_bake.h); END makes it drawable. Reservations go on after END, as records
 * bake, and each frame's upload sends the span they dirtied.
 */
static void
gl3_ev_batch3d_begin(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    assert(command->kind == TORIRSRC_BATCH3D_BEGIN);
    if( command->u.batch.batch_id < 0 )
        return;
    gl3_world_drop(renderer, &renderer->build.world);
    trspk_world_slot_begin(&renderer->build.world, command->u.batch.batch_id);
    trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_BEGIN);
}

static void
gl3_world_add(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    const struct ToriRS_RenderCommand_Batch* batch,
    int anim_index)
{
    struct TRSPK_WorldSlot* w;
    /* Zoned (core/trspk_zone.h): every add is a zone's. */
    if( renderer->bake.zones )
    {
        uint64_t const t0 = GL3_TICKS(renderer);
        gl3_zone_add(renderer, batch, anim_index);
        if( renderer->dbg_timing.on )
            renderer->dbg_timing.record_ticks += SDL_GetPerformanceCounter() - t0;
        return;
    }
    w = trspk_world_build_open_slot(&renderer->build, batch->batch_id);
    if( !w || batch->element_id < 0 || batch->model.kind == TORIDRAWMK_NONE )
        return;
    if( trspk_toridraw_face_count(batch->model) <= 0 )
        return;
    uint64_t const t0 = GL3_TICKS(renderer);
    trspk_world_record_add(
        w,
        batch->element_id,
        anim_index,
        batch->pose_id >= 0 ? batch->pose_id : 0,
        (uint32_t)trspk_toridraw_face_count(batch->model) * 3u,
        batch->model,
        &batch->world_position);
    if( renderer->dbg_timing.on )
        renderer->dbg_timing.record_ticks += SDL_GetPerformanceCounter() - t0;
}

static void
gl3_ev_batch3d_model_add(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    assert(command->kind == TORIRSRC_BATCH3D_MODEL_ADD);
    gl3_world_add(renderer, &command->u.batch, 0);
}

static void
gl3_ev_batch3d_anim_add(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    int anim_index;
    assert(command->kind == TORIRSRC_BATCH3D_ANIM_ADD);
    anim_index = command->u.batch.anim_index;
    if( anim_index < 0 )
        anim_index = 0;
    else if( anim_index >= TRSPK_POSE_TRACK_COUNT )
        anim_index = TRSPK_POSE_TRACK_COUNT - 1;
    gl3_world_add(renderer, &command->u.batch, anim_index);
}

/* Storage for the whole build up front: one allocation where the bake would
 * otherwise grow the CPU buffer by doubling (a copy of up to ~100 MB inside
 * one record's bake) and the GPU buffer likewise (a whole re-upload). */
static void
gl3_world_reserve(
    struct TRSPK_WorldSlot* w,
    struct GL3ModelGroup* g,
    uint64_t vertices)
{
    if( vertices == 0u || vertices > UINT32_MAX / 2u )
        return;
    /* A Post-TFA build appends its projector runs after the records
     * (opengl3_os241tfa_vertex.h): at most 7.2% of a scene's slots over the
     * census's 56 scenes (Karamja), so an eighth more keeps them from growing
     * the GPU buffer -- a whole re-upload -- under the bake. */
    if( g->vbo_cpu && g->vbo_cpu->format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA )
        vertices += vertices / 8u;
    trspk_batch32_reserve_vertices(w->batch, (uint32_t)vertices);
    if( g->vbo_gpu && g->gpu_capacity < (uint32_t)vertices )
    {
        uint32_t cap = g->gpu_capacity ? g->gpu_capacity : TRSPK_GL3_GPU_VBO_INIT;
        while( cap < (uint32_t)vertices )
            cap *= 2u;
        glBindBuffer(GL_ARRAY_BUFFER, g->vbo_gpu);
        glBufferData(
            GL_ARRAY_BUFFER,
            (GLsizeiptr)((size_t)cap * trspk_vbo_vertex_size(g->vbo_cpu->format)),
            NULL,
            GL_DYNAMIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        g->gpu_capacity = cap;
        /* Whatever was baked already (nothing, at END) goes again. */
        trspk_vbo_set_dirty(g->vbo_cpu);
    }
}

static void
gl3_ev_batch3d_end(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    assert(command->kind == TORIRSRC_BATCH3D_END);
    /* Drawable now; the batch keeps taking reservations until every record
     * is baked (core/trspk_bake.h, after each frame). */
    if( !trspk_world_build_end(&renderer->build, command->u.batch.batch_id) )
        return;
    gl3_world_reserve(&renderer->build.world, &renderer->groups[TRSPK_VBO_GROUP_WORLD],
        renderer->build.world.record_vertices);
    trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_END);
}

/* The stage's slot, made by the first STAGE_BEGIN, and its GPU buffer, made
 * by every STAGE_BEGIN after the last one's went back (gl3_bake_stage_release). */
static void
gl3_stage_ensure(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    struct GL3ModelGroup* g = &renderer->stage_group;
    (void)trspk_world_build_stage_ensure(&renderer->build);
    g->vbo_cpu = trspk_batch32_vbo(renderer->build.stage.batch);
    if( g->vbo_gpu )
        return;
    glGenBuffers(1, &g->vbo_gpu);
    glBindBuffer(GL_ARRAY_BUFFER, g->vbo_gpu);
    glBufferData(
        GL_ARRAY_BUFFER,
        TRSPK_GL3_GPU_VBO_INIT * trspk_vbo_vertex_size(g->vbo_cpu->format),
        NULL,
        GL_DYNAMIC_DRAW);
    gl3_group_make_vaos(renderer, g, true);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    g->gpu_capacity = TRSPK_GL3_GPU_VBO_INIT;
    g->reset_each_frame = false;
}

/*
 * STAGE_BEGIN: the next scene's build, beside the drawn one. Sized like the
 * drawn one (the next region is about as big) so neither buffer grows while
 * its adds stream in.
 */
static void
gl3_ev_batch3d_stage_begin(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    assert(command->kind == TORIRSRC_BATCH3D_STAGE_BEGIN);
    assert(command->u.batch.batch_id >= 0);
    /* A swap this frame step left the retired build: it goes first, so the
     * new stage never writes the buffer the last frame drew (core/trspk_bake.h). */
    trspk_bake_release_retired(&renderer->bake);
    gl3_stage_ensure(renderer);
    gl3_world_drop(renderer, &renderer->build.stage);
    trspk_world_build_stage_begin(&renderer->build, command->u.batch.batch_id);
    trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_STAGE_BEGIN);
}

/*
 * SWAP: the stage becomes the drawn build. The old one is dropped (its
 * depth-pass materials forgotten, its records reset) and the two slots and
 * their GPU groups change places: O(1) but for the drop. What the stage had
 * not baked yet bakes as the drawn build's would -- in the after-frame bake, the
 * poses its draws held back first (core/trspk_bake.h) -- and what it baked but had not uploaded goes with this frame's
 * upload. The retired CPU storage and GPU buffer are released by the next
 * frame's step (gl3_bake_stage_release).
 */
static void
gl3_ev_batch3d_swap(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    struct GL3ModelGroup group;
    uint64_t const t0 = GL3_TICKS(renderer);

    assert(command->kind == TORIRSRC_BATCH3D_SWAP);
    gl3_world_drop(renderer, &renderer->build.world);
    trspk_world_build_swap(&renderer->build, command->u.batch.batch_id);
    group = renderer->groups[TRSPK_VBO_GROUP_WORLD];
    renderer->groups[TRSPK_VBO_GROUP_WORLD] = renderer->stage_group;
    renderer->stage_group = group;
    /* The build's whole size is known here, as it is at END: both of its
     * buffers are sized once for it, as on every other lane. A stage swapped
     * in before stage_reserve ran (a forced swap a frame or two after its
     * adds were sent) had reserved nothing, and its CPU copy and GPU buffer
     * then grew a doubling at a time under the bake, each GPU growth a whole
     * re-upload (logs/taskq/rebuild_bake_review3, finding 5). Its buffer is
     * not drawn before it is whole (the replace path), so a re-size here
     * writes nothing a frame reads. */
    gl3_world_reserve(&renderer->build.world, &renderer->groups[TRSPK_VBO_GROUP_WORLD],
        trspk_world_slot_placed_vertices(&renderer->build.world));
    trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_SWAP);
    if( renderer->dbg_timing.on )
        renderer->dbg_timing.swap_ticks += SDL_GetPerformanceCounter() - t0;
}

/* The pick for a model whose projection is on the scene's bench. */
static void
gl3_pick_test(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand_Model const* mcmd)
{
    struct ToriDraw_Scene* ctx = renderer->scene;
    if( renderer->pick_enabled && mcmd->pickable && mcmd->element_id >= 0 &&
        (mcmd->pick_aabb
             ? ToriDraw_ProjectedModelBoxHitTest(ctx, mcmd->model, &renderer->cur_3d.view_port, renderer->pick_mouse_x, renderer->pick_mouse_y)
         : mcmd->pick_terrain
             ? ToriDraw_ProjectedTileMouseHitTest(
                   ctx, mcmd->model, &renderer->cur_3d.view_port, renderer->pick_mouse_x,
                   renderer->pick_mouse_y)
             : ToriDraw_ProjectedModelMouseHitTest(
                   ctx, mcmd->model, &renderer->cur_3d.view_port, renderer->pick_mouse_x,
                   renderer->pick_mouse_y)) )
        ToriRS_PickHitsAdd(
            &renderer->pick_hits,
            mcmd->element_id,
            mcmd->pick_terrain,
            mcmd->pick_tile_x,
            mcmd->pick_tile_z,
            mcmd->pick_tile_level,
            mcmd->pick_view);
}

/*
 * A dynamic model from the pose pool, when the same model in the same pose at
 * the same place was baked recently (render/trspk_pose_pool.h): its vertex
 * base, or UINT32_MAX to bake it. `key` and `keyed` go on to gl3_dynamic_keep.
 */
uint32_t
gl3_dynamic_reuse(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3ModelGroup* g,
    struct ToriRS_RenderCommand_Model const* mcmd,
    int anim_index,
    int pose_id,
    struct TRSPK_PoseKey* key,
    bool* keyed)
{
    *keyed = trspk_pose_key_for_command(renderer->scene, mcmd, key);
    if( *keyed && pose_id >= 0 && pose_id <= (INT_MAX - anim_index) / TRSPK_POSE_TRACK_COUNT )
        return trspk_pose_pool_place(&renderer->pose_pool, key, g->arena, g->vbo_cpu,
            &g->triangles, mcmd->element_id, pose_id * TRSPK_POSE_TRACK_COUNT + anim_index);
    return UINT32_MAX;
}

/* A dynamic model just baked at `vertex_base` into the pose pool. */
void
gl3_dynamic_keep(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3ModelGroup* g,
    struct ToriRS_RenderCommand_Model const* mcmd,
    const struct TRSPK_PoseKey* key,
    bool keyed,
    uint32_t vertex_base)
{
    if( keyed && vertex_base != UINT32_MAX )
        trspk_pose_pool_store(&renderer->pose_pool, key, g->vbo_cpu, &g->triangles, vertex_base,
            (uint32_t)trspk_toridraw_face_count(mcmd->model) * 3u);
}

/* A dynamic model into this frame's arena, from the pose pool or baked. */
static uint32_t
gl3_bake_dynamic_os1(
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
    vertex_base = gl3_bake_into_arena_os1(
        renderer, g, mcmd->element_id, anim_index, pose_id, mcmd->model, &mcmd->world_position, false);
    gl3_dynamic_keep(renderer, g, mcmd, &key, keyed, vertex_base);
    return vertex_base;
}

/*
 * A draw's model up to the point a world pass takes over: false when there is
 * nothing to draw (no 3D pass open, no model). Applies the element's
 * animation to the scene's copy, as every pass needs.
 */
bool
gl3_model_draw_begin(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    struct ToriRS_RenderCommand_Model const* mcmd = &command->u.model;
    assert(command->kind == TORIRSRC_DRAW_MODEL);
    if( !renderer->has_3d || !renderer->ibo_chain )
        return false;
    if( mcmd->model.kind == TORIDRAWMK_NONE )
        return false;
    assert(renderer->scene);
    if( mcmd->animation && mcmd->element_id >= 0 )
        ToriDraw_SceneElementApplyAnimation(
            renderer->scene, mcmd->element_id, mcmd->anim_index == 0, mcmd->anim_frame);
    return true;
}

/*
 * A depth-buffered pass's cull and pick. The pass draws the baked vertices and
 * lets the GPU test depth, so the software projection is wanted for the pick
 * only (and a translucent model's face sort, which the submit projects for
 * itself). The cylinder cull decides visibility without projecting a vertex
 * and says whether the cursor could be on the model; only then -- or for a box
 * pick, whose box can outgrow a small model -- is it projected. False: not
 * visible. `projected`: the scene's bench holds this model's projection.
 */
bool
gl3_model_cull_depth(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand_Model const* mcmd,
    bool* projected)
{
    struct ToriDraw_Scene* ctx = renderer->scene;
    struct ToriDraw_Position position = mcmd->position;
    bool const pick_wanted = renderer->pick_enabled && mcmd->pickable && mcmd->element_id >= 0;
    bool cursor_inside = false;
    *projected = false;
    if( ToriDraw_RenderModel1CullPoint(
            mcmd->model, ctx, &position, &renderer->cur_3d.view_port, &renderer->cur_3d.camera,
            renderer->pick_mouse_x, renderer->pick_mouse_y,
            pick_wanted && !mcmd->pick_aabb ? &cursor_inside : NULL) != TORIDRAW_CULL_VISIBLE )
        return false;
    if( pick_wanted && (mcmd->pick_aabb || cursor_inside) )
    {
        if( ToriDraw_RenderModel1ProjectWithTable(
                mcmd->model, ctx, &position, &renderer->cur_3d.view_port,
                &renderer->cur_3d.camera, renderer->kernel) != TORIDRAW_CULL_VISIBLE )
            return false;
        *projected = true;
        gl3_pick_test(renderer, mcmd);
    }
    return true;
}

/* The pose a draw names: its track, clamped, and its frame (0 past the end). */
void
gl3_model_pose_ids(
    struct ToriRS_RenderCommand_Model const* mcmd,
    int* out_anim_index,
    int* out_pose_id)
{
    int anim_index = mcmd->anim_index;
    int pose_id;
    if( anim_index < 0 )
        anim_index = 0;
    else if( anim_index >= TRSPK_POSE_TRACK_COUNT )
        anim_index = TRSPK_POSE_TRACK_COUNT - 1;
    pose_id = mcmd->animation && mcmd->anim_frame >= 0 ? mcmd->anim_frame : 0;
    if( mcmd->animation && mcmd->animation->frame_count > 0 &&
        pose_id >= mcmd->animation->frame_count )
        pose_id = 0;
    *out_anim_index = anim_index;
    *out_pose_id = pose_id;
}

/* The announced track a static draw's pose bakes from, or NULL to bake the
 * draw's own model. */
const struct TRSPK_AnimTrack*
gl3_static_track(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand_Model const* mcmd,
    int anim_index,
    int pose_id)
{
    struct TRSPK_AnimTrack const* track =
        mcmd->animation && mcmd->element_id >= 0 && ToriDraw_ModelKindIsFull(mcmd->model.kind)
            ? trspk_anim_track_match(&renderer->anim_tracks, mcmd->element_id, anim_index,
                  mcmd->model.u.model.model, mcmd->animation)
            : NULL;
    if( track && pose_id < mcmd->animation->frame_count )
        return track;
    return NULL;
}

void
gl3_lazy_bake_timed(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand_Model const* mcmd,
    uint64_t t0)
{
    if( renderer->dbg_timing.on )
    {
        renderer->dbg_timing.lazy_bake_ticks += SDL_GetPerformanceCounter() - t0;
        renderer->dbg_timing.lazy_bakes++;
        renderer->dbg_timing.lazy_faces += (uint32_t)trspk_toridraw_face_count(mcmd->model);
    }
}

/*
 * Where a draw's os1 vertices are: the frame's dynamic arena, the world build,
 * or the static arena's pose table, baking the pose on the first draw that
 * needs it. False: nowhere.
 */
bool
gl3_model_vertices_os1(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand_Model const* mcmd,
    int anim_index,
    int pose_id,
    uint32_t* out_group,
    uint32_t* out_vertex_base)
{
    const struct TRSPK_Batch32Entry* world_pose;
    if( mcmd->dynamic )
    {
        *out_group = TRSPK_VBO_GROUP_DYNAMIC;
        *out_vertex_base = gl3_bake_dynamic_os1(
            renderer, &renderer->groups[TRSPK_VBO_GROUP_DYNAMIC], mcmd, anim_index, pose_id);
        return *out_vertex_base != UINT32_MAX;
    }
    /* A pose the drawn build holds but has not baked and uploaded yet is not
     * drawn this frame (core/trspk_bake.h). */
    if( trspk_bake_hold(&renderer->bake, mcmd->element_id, anim_index, pose_id) )
        return false;
    /* A zone's record (core/trspk_zone.h): drawn from its zone's buffer, the
     * zone's origin added as its binding is bound (gl3_bind_draw_binding). */
    {
        int record;
        if( gl3_zone_place(renderer, mcmd->element_id, anim_index, pose_id, trspk_toridraw_face_count(mcmd->model),
                out_group, out_vertex_base, &record) )
        {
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
            gl3_bake_track_pose_os1(renderer, track->announced_id, anim_index, pose_id,
                mcmd->model.u.model.model, mcmd->animation, &track->world_position);
        else
            gl3_bake_into_arena_os1(renderer, &renderer->groups[TRSPK_VBO_GROUP_STATIC],
                mcmd->element_id, anim_index, pose_id, mcmd->model, &mcmd->world_position, true);
        gl3_lazy_bake_timed(renderer, mcmd, t0);
    }
    return trspk_pose_table_get(&renderer->poses, mcmd->element_id, anim_index, pose_id, out_vertex_base);
}

static void
gl3_ev_model_draw(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    struct ToriRS_RenderCommand_Model const* mcmd = &command->u.model;
    struct ToriDraw_Scene* ctx = renderer->scene;
    int anim_index;
    int pose_id;
    uint32_t group;
    uint32_t vertex_base;
    bool projected = false;
    if( !gl3_model_draw_begin(renderer, command) )
        return;
    if( renderer->z_buffer_enabled )
    {
        if( !gl3_model_cull_depth(renderer, mcmd, &projected) )
            return;
    }
    else
    {
        struct ToriDraw_Position position = mcmd->position;
        if( ToriDraw_RenderModel1ProjectWithTable(
                mcmd->model, ctx, &position, &renderer->cur_3d.view_port, &renderer->cur_3d.camera,
                renderer->kernel) != TORIDRAW_CULL_VISIBLE )
            return;
        projected = true;
        /* Hittest before the face sort: the scene scratch holds this model's
         * projection only until the next model projects, and a model whose
         * faces all sort away must still pick. */
        gl3_pick_test(renderer, mcmd);
    }
    if( mcmd->pick_only )
        return;
    {
        /*
         * The depth pass must not sort.
         *
         * That is the whole point of the mode: the depth buffer decides what
         * covers what, so the priority/depth face sort is work whose result is
         * thrown away. Calling it here anyway — which this did — made every
         * model pay it, and then translucent models paid a second one inside
         * the submit. The face count comes from the model instead.
         *
         * There is no `<= 0` early-out to lose: a model whose faces are all
         * hidden still has a raw face count, and the classification marks them
         * SKIP, so nothing extra is drawn.
         */
        int face_count = renderer->z_buffer_enabled
                             ? trspk_toridraw_face_count(mcmd->model)
                             : ToriDraw_RenderModel2SortFacesWithTable(
                                   mcmd->model, ctx, renderer->kernel);
        int* face_order;
        if( face_count <= 0 )
            return;
        gl3_model_pose_ids(mcmd, &anim_index, &pose_id);
        if( !gl3_model_vertices_os1(renderer, mcmd, anim_index, pose_id, &group, &vertex_base) )
            return;
        if( renderer->z_buffer_enabled )
        {
            GL3ZB_SubmitModel(renderer, mcmd, ctx, group, vertex_base, face_count, projected);
            return;
        }

        face_order = ToriDraw_FaceOrder(ctx);
        for( int i = 0; i < face_count; i++ )
        {
            uint32_t face = (uint32_t)face_order[i];
            uint32_t b = vertex_base + face * 3u;
            uint32_t idx[3] = { b, b + 1u, b + 2u };
            gl3_ibo_push(renderer, group, idx, 3u);
        }
    }
}


/*
 * END_3D's uploads: the atlas and every group's dirty span. False: a group
 * could not go up, and the pass draws nothing.
 */
bool
gl3_end_3d_upload(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    if( trspk_atlas_is_dirty(&renderer->atlas) )
        gl3_upload_atlas_texture(renderer);
    gl3_slot_table_upload(renderer);

    for( uint32_t gi = 0u; gi < GL3_GROUP_COUNT; ++gi )
    {
        struct GL3ModelGroup* g = &renderer->groups[gi];
        uint64_t const t0 = GL3_TICKS(renderer);
        uint32_t const cap0 = g->gpu_capacity;
        bool const dirty = g->vbo_cpu && trspk_vbo_is_dirty(g->vbo_cpu);
        uint32_t const span = g->vbo_cpu && g->vbo_cpu->dirty_end > g->vbo_cpu->dirty_first
                                  ? g->vbo_cpu->dirty_end - g->vbo_cpu->dirty_first
                                  : (g->vbo_cpu ? g->vbo_cpu->vertex_count : 0u);
        if( gi == TRSPK_VBO_GROUP_WORLD )
        {
            /* When the bake scheduler says it is due (core/trspk_bake.h). */
            (void)trspk_bake_upload_world(&renderer->bake);
            if( trspk_bake_world_upload_failed(&renderer->bake) )
                return false;
        }
        else
        {
            /* The retained group is drawn every frame: a pose baked into it
             * (an animated loc, a changed loc) is a write into a drawn
             * buffer. Counted (core/trspk_bake.h); its own page buffers are
             * not done yet. */
            uint64_t const pose_bytes = gi == TRSPK_VBO_GROUP_STATIC && g->vbo_cpu && trspk_vbo_is_dirty(g->vbo_cpu)
                                            ? (uint64_t)span * renderer->group_vertex_size
                                            : 0u;
            if( !gl3_upload_group(g) )
                return false;
            if( pose_bytes )
                trspk_bake_note_drawn_write(&renderer->bake, TRSPK_BAKE_WRITE_POSE, pose_bytes);
        }
        if( renderer->dbg_timing.on && gi < 4u )
        {
            renderer->dbg_timing.upload_ticks[gi] += SDL_GetPerformanceCounter() - t0;
            if( dirty || g->reset_each_frame )
                renderer->dbg_timing.upload_bytes[gi] +=
                    (uint64_t)(g->gpu_capacity != cap0 ? g->vbo_cpu->vertex_count : span) *
                    trspk_vbo_vertex_size(g->vbo_cpu->format);
            if( g->gpu_capacity != cap0 )
                renderer->dbg_timing.upload_grew[gi]++;
        }
    }
    return true;
}

/*
 * The frame's opaque draw order into the index staging, with room after it
 * for the pass's queued runs (alpha_index_count of them): they ride at the
 * tail of the same upload, because a second glBufferSubData into a buffer the
 * opaque draws are queued against makes the CPU wait for the GPU (see
 * GL3ZB_StageAlphaPass). False: nothing to draw.
 */
bool
gl3_end_3d_stage(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3End3D* pass)
{
    pass->t_ibo = GL3_TICKS(renderer);

    if( !renderer->ibo_chain || !renderer->ibo_chain->head )
        return false;

    pass->total_indices = 0u;
    for( struct TRSPK_IBOChainNode* node = renderer->ibo_chain->head; node != NULL;
         node = node->next )
        pass->total_indices += node->ibo.index_count;

    if( pass->total_indices == 0u )
        return false;


    pass->upload_indices = pass->total_indices + renderer->alpha_index_count;

    if( !gl3_ensure_gpu_ibo(renderer, pass->upload_indices) )
        return false;

    if( !trspk_ibo_reserve(renderer->ibo_staging, pass->upload_indices) )
        return false;

    pass->staging = renderer->ibo_staging->indices.as_u32;

    /* The projector stream has no configs of its own (every GL3 world face
     * is TRSPK_TRIANGLES_ATLAS): a range per node. Zoned, nor has the world:
     * its nodes are zones' (gl3_ibo_push), whose configs went with each
     * zone's scratch -- every one TRSPK_TRIANGLES_ATLAS too. */
    const struct TRSPK_Triangles* triangles_by_group[TRSPK_DRAW_GROUP_COUNT] = {
        [TRSPK_VBO_GROUP_STATIC] = &renderer->groups[TRSPK_VBO_GROUP_STATIC].triangles,
        [TRSPK_VBO_GROUP_DYNAMIC] = &renderer->groups[TRSPK_VBO_GROUP_DYNAMIC].triangles,
        [TRSPK_VBO_GROUP_WORLD] =
            renderer->bake.zones ? NULL : trspk_batch32_triangles(renderer->build.world.batch),
        [TRSPK_VBO_GROUP_WORLD_PROJECTOR] = NULL,
    };

    const uint32_t built = trspk_drawrangeex_build32(
        renderer->draw_ranges, triangles_by_group, renderer->ibo_chain, pass->staging);

    assert(built == pass->total_indices);
    (void)built;
    return true;
}

/* The staging up, and the opaque ranges drawn. The runs at the tail are the
 * pass's to draw after this (index base pass->total_indices). */
void
gl3_end_3d_draw_opaque(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3End3D* pass)
{
    uint32_t const* staging = pass->staging;
    /* TORIRS_GL3_3D_DEBUG=1: error-check the index upload and each world draw,
     * and verify the drawn range against the CPU staging. The failure this
     * exists for is silent: a VAO whose element-buffer attachment went stale
     * draws stale indices with no GL error — see gl3_release_gpu_mesh_buffers. */
    static int dbg3d = -1;
    if( dbg3d < 0 )
        dbg3d = ToriTelemetry_DebugEnv("TORIRS_GL3_3D_DEBUG") != NULL;
    if( dbg3d )
    {
        while( glGetError() != GL_NO_ERROR )
            ;
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, renderer->ebo);
    glBufferSubData(
        GL_ELEMENT_ARRAY_BUFFER, 0, (GLsizeiptr)(pass->upload_indices * sizeof(uint32_t)), staging);
    if( dbg3d )
        gl3_check_error("3d ebo upload");
    pass->t_draw = GL3_TICKS(renderer);
    if( renderer->dbg_timing.on )
    {
        renderer->dbg_timing.ibo_ticks += pass->t_draw - pass->t_ibo;
        renderer->dbg_timing.ibo_indices += pass->upload_indices;
    }

    GLuint bound_vao = 0u;
    const struct TRSPK_DrawRange* range = trspk_drawrangelist_head(renderer->draw_ranges);
    while( range )
    {
        const uint32_t index_count = range->end - range->start;
        const uint32_t prim_count = index_count / 3u;

        if( prim_count > 0u )
        {
            gl3_bind_draw_binding(renderer, gl3_range_binding(range), &bound_vao);

            if( dbg3d )
            {
                /* The drawn range must be the staging just uploaded. Reading
                 * through the VAO's element attachment (not the generic
                 * binding) is the point: a stale attachment is the one state
                 * mismatch nothing else reports. */
                uint32_t fi[3] = { 0 };
                glGetBufferSubData(
                    GL_ELEMENT_ARRAY_BUFFER,
                    (GLintptr)(range->start * sizeof(uint32_t)),
                    sizeof(fi),
                    fi);
                if( memcmp(fi, staging + range->start, sizeof(fi)) != 0 )
                    fprintf(stderr,
                            "gl3_3d_draw: vao %u draws %u,%u,%u where staging has "
                            "%u,%u,%u — element attachment is stale\n",
                            bound_vao, fi[0], fi[1], fi[2], staging[range->start],
                            staging[range->start + 1], staging[range->start + 2]);
            }
            glDrawElements(
                GL_TRIANGLES,
                (GLsizei)index_count,
                GL_UNSIGNED_INT,
                (const void*)(uintptr_t)(range->start * sizeof(uint32_t)));
            if( dbg3d )
                gl3_check_error("3d draw");
        }

        range = trspk_drawrangelist_next(renderer->draw_ranges, range);
    }
}

/* The pass's draws are done. */
void
gl3_end_3d_drawn(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    const struct GL3End3D* pass)
{
    gl3_unbind_attribs(renderer);
    if( renderer->dbg_timing.on )
        renderer->dbg_timing.draw_ticks += SDL_GetPerformanceCounter() - pass->t_draw;
}

/* The pass closed, drawn or not. */
void
gl3_end_3d_close(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    if( renderer->scene )
        ToriDraw_SceneClearProjectionCamera(renderer->scene);
    renderer->has_3d = false;
    renderer->in3d = false;
    /* World pass leaves a world-sized viewport and depth state; restore so any
     * 2D that somehow runs before the next BEGIN_2D is not clipped/occluded. */
    glViewport(renderer->lb_x, renderer->lb_y, renderer->lb_w, renderer->lb_h);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    if( renderer->ibo_chain )
        trspk_ibochain_reset(renderer->ibo_chain);
    /* Reset even on a pass that bailed early: it must not leave its queued
     * translucent models to be drawn against the next frame's depth buffer
     * and camera. */
    GL3ZB_ResetFrame(renderer);
}

static void
gl3_ev_end_3d(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    struct GL3End3D pass;
    (void)command;
    if( renderer->has_3d && gl3_end_3d_upload(renderer) && gl3_end_3d_stage(renderer, &pass) )
    {
        gl3_bind_world_draw_state(renderer);
        GL3ZB_StageAlphaPass(renderer, pass.staging + pass.total_indices);
        gl3_end_3d_draw_opaque(renderer, &pass);
        /* Translucent models last, back to front, depth-tested but not written. */
        GL3ZB_DrawAlphaPass(renderer, pass.total_indices);
        gl3_end_3d_drawn(renderer, &pass);
    }
    gl3_end_3d_close(renderer);
}


static void
gl3_ev_clear_rect(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    struct ToriRS_RenderCommand_ClearRect const* cmd = &command->u.clear_rect;
    float rgba[4];
    if( !renderer->in2d )
        return;
    trspk_color_argb_to_rgba(TORIRS_GL3_BG, rgba);
    gl3_set_draw_scissor(renderer, 0, 0, renderer->width, renderer->height);
    gl3_draw_textured_quad(renderer, renderer->white_texture, 0, false, NULL,
        (float)cmd->x, (float)cmd->y, (float)(cmd->x + cmd->w), (float)(cmd->y + cmd->h),
        0, 0, 1, 1, rgba);
}


/* ---- convex polygon ------------------------------------------------------ *
 *
 * The shared decomposition (render/torirs_polygon.c) turns the polygon into
 * horizontal runs and this draws each as a one-pixel-tall quad, on the same
 * white-texture path the line primitive already uses. Spans rather than a
 * triangle fan so that all four backends run the SAME geometry: a highlight
 * that covers different pixels in the GL and software paths is the kind of
 * difference nobody goes looking for.
 */

struct gl3_span_ctx
{
    struct ToriPlatformSDL2_Renderer_GL3* renderer;
    float rgba[4];
};

static void
gl3_polygon_span(
    void* user_data,
    int x,
    int y,
    int count)
{
    struct gl3_span_ctx* ctx = user_data;
    if( count <= 0 )
        return;
    gl3_draw_textured_quad(
        ctx->renderer, ctx->renderer->white_texture, 0, false, NULL,
        (float)x, (float)y, (float)(x + count), (float)(y + 1), 0, 0, 1, 1, ctx->rgba);
}

static void
gl3_polygon_end(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    struct gl3_span_ctx ctx;
    int alpha;

    if( !renderer->polygon_open )
        return;
    renderer->polygon_open = 0;
    if( !renderer->in2d )
        return;

    gl3_set_draw_scissor(
        renderer, renderer->polygon.scissor_x, renderer->polygon.scissor_y,
        renderer->polygon.scissor_w, renderer->polygon.scissor_h);
    trspk_color_argb_to_rgba(renderer->polygon.argb, ctx.rgba);
    /* `trans` is the sprite path's sense: 0 opaque, 255 invisible. A highlight
     * is a wash over the model it marks, so this is normally well under 255. */
    alpha = 255 - (renderer->polygon.trans & 0xFF);
    ctx.rgba[3] = (float)alpha / 255.0f;
    ctx.renderer = renderer;

    gl3_flush_2d_batch(renderer);
    ToriRS_PolygonFillConvex(
        renderer->polygon_x, renderer->polygon_y, renderer->polygon_count,
        renderer->polygon.scissor_w > 0 ? renderer->polygon.scissor_x : 0,
        renderer->polygon.scissor_h > 0 ? renderer->polygon.scissor_y : 0,
        renderer->polygon.scissor_w > 0 ? renderer->polygon.scissor_w : 1 << 15,
        renderer->polygon.scissor_h > 0 ? renderer->polygon.scissor_h : 1 << 15,
        gl3_polygon_span, &ctx);
}

static void
gl3_ev_line(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    struct ToriRS_RenderCommand_Line const* cmd = &command->u.line;
    float rgba[4];
    int thickness;
    int x1;
    int y1;
    int x2;
    int y2;
    if( !renderer->in2d )
        return;
    gl3_set_draw_scissor(renderer, cmd->scissor_x, cmd->scissor_y, cmd->scissor_w, cmd->scissor_h);
    trspk_color_argb_to_rgba(cmd->argb, rgba);
    thickness = cmd->line_width > 0 ? cmd->line_width : 1;
    if( cmd->line_direction )
    {
        x1 = cmd->x; y1 = cmd->y + cmd->h; x2 = cmd->x + cmd->w; y2 = cmd->y;
    }
    else
    {
        x1 = cmd->x; y1 = cmd->y; x2 = cmd->x + cmd->w; y2 = cmd->y + cmd->h;
    }
    /*
     * A line is a quad extruded along its own direction -- not the axis-
     * aligned L this used to draw. The old shape rendered any diagonal as a
     * horizontal run plus a vertical drop, which turned every slanted edge of
     * a selection outline into staircase chrome: the "contour lines only go
     * in cardinal directions" bug, visible on every hull the overlay draws
     * over sloped ground. The soft rasteriser always drew true diagonals;
     * this brings GL to parity.
     */
    {
        float const fx1 = (float)x1;
        float const fy1 = (float)y1;
        float const fx2 = (float)x2;
        float const fy2 = (float)y2;
        float const dx = fx2 - fx1;
        float const dy = fy2 - fy1;
        float const len = sqrtf(dx * dx + dy * dy);
        float px;
        float py;
        struct GL3Vertex2D verts[6];

        if( len <= 0.0f )
            return;
        /* Perpendicular, scaled to half the stroke width. */
        px = -dy / len * (float)thickness * 0.5f;
        py = dx / len * (float)thickness * 0.5f;

        verts[0] = (struct GL3Vertex2D){ { fx1 - px, fy1 - py }, { 0, 0 }, { rgba[0], rgba[1], rgba[2], rgba[3] } };
        verts[1] = (struct GL3Vertex2D){ { fx2 - px, fy2 - py }, { 0, 0 }, { rgba[0], rgba[1], rgba[2], rgba[3] } };
        verts[2] = (struct GL3Vertex2D){ { fx2 + px, fy2 + py }, { 0, 0 }, { rgba[0], rgba[1], rgba[2], rgba[3] } };
        verts[3] = (struct GL3Vertex2D){ { fx1 - px, fy1 - py }, { 0, 0 }, { rgba[0], rgba[1], rgba[2], rgba[3] } };
        verts[4] = (struct GL3Vertex2D){ { fx2 + px, fy2 + py }, { 0, 0 }, { rgba[0], rgba[1], rgba[2], rgba[3] } };
        verts[5] = (struct GL3Vertex2D){ { fx1 + px, fy1 + py }, { 0, 0 }, { rgba[0], rgba[1], rgba[2], rgba[3] } };

        gl3_batch2d_append_verts(
            renderer, renderer->white_texture, 0, false, NULL, renderer->draw_scissor_x,
            renderer->draw_scissor_y, renderer->draw_scissor_w, renderer->draw_scissor_h, verts,
            6u);
    }
}

static void
gl3_widget_model_transform_vertex(
    struct ToriDraw_WidgetModelTransform const* xf,
    int vx,
    int vy,
    int vz0,
    int* out_cx,
    int* out_cy,
    int* out_cz)
{
    int t;

    if( xf->var3 != 0 )
    {
        t = (vy * xf->var14 + vx * xf->var15) >> 16;
        vy = (vy * xf->var15 - vx * xf->var14) >> 16;
        vx = t;
    }
    if( xf->var10 != 0 )
    {
        t = (vy * xf->var11 - vz0 * xf->var10) >> 16;
        vz0 = (vy * xf->var10 + vz0 * xf->var11) >> 16;
        vy = t;
    }
    if( xf->var2 != 0 )
    {
        t = (vz0 * xf->var12 + vx * xf->var13) >> 16;
        vz0 = (vz0 * xf->var13 - vx * xf->var12) >> 16;
        vx = t;
    }

    vx += xf->var5;
    vy += xf->var6;
    vz0 += xf->var7;

    t = (vy * xf->var17 - vz0 * xf->var16) >> 16;
    vz0 = (vy * xf->var16 + vz0 * xf->var17) >> 16;

    *out_cx = vx;
    *out_cy = t;
    *out_cz = vz0;
}

static bool
gl3_widget_model_project_vertex(
    struct ToriDraw_WidgetModelTransform const* xf,
    int cx,
    int cy,
    int cz,
    int mid_z,
    float origin_x,
    float origin_y,
    float* out_x,
    float* out_y,
    float* out_z)
{
    int px;
    int py;
    int const ortho_scale = xf->zoom2d > 100 ? xf->zoom2d : 100;

    if( xf->orthographic )
    {
        px = (cx * xf->zoom3d) / ortho_scale;
        py = (cy * xf->zoom3d) / ortho_scale;
    }
    else
    {
        if( cz <= GL3_WIDGET_MODEL_NEAR )
            return false;
        px = (cx * xf->zoom3d) / cz;
        py = (cy * xf->zoom3d) / cz;
    }
    *out_x = origin_x + (float)px;
    *out_y = origin_y + (float)py;
    /* Negate mid-relative depth so larger cz (further) maps toward +NDC z with
     * a standard GL ortho (m10 = -2/(far-near)). */
    *out_z = (float)(mid_z - cz);
    return true;
}

/*
 * Order a widget model's faces the way Soft3D does: back to front by depth
 * within the face render priorities, with back faces dropped. The widget pass
 * runs with the depth test OFF (a hidden face written to depth would punch a
 * hole through a chathead), so submission order is the only visibility this
 * draw has. Submitting in model index order drew a far foot over the near leg
 * and the back of the torso over its front as the character designer's player
 * turned. GLES2 and D3D9 already sort here; this is the same sort.
 *
 * Only the winding and relative depth reach the sort, so the screen positions
 * are left origin-free.
 */
static int
gl3_widget_model_sort_faces(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriDraw_ModelHandle model_handle,
    struct ToriDraw_WidgetModelTransform const* xf,
    int mid_z)
{
    struct ToriDraw_Scene* scene = renderer->scene;
    int const vc = ToriDraw_ModelGetVertexCount(model_handle);
    vertexint_t* vertices_x = ToriDraw_ModelGetVerticesX(model_handle);
    vertexint_t* vertices_y = ToriDraw_ModelGetVerticesY(model_handle);
    vertexint_t* vertices_z = ToriDraw_ModelGetVerticesZ(model_handle);
    int const ortho_scale = xf->zoom2d > 100 ? xf->zoom2d : 100;

    assert(scene);
    if( vc <= 0 || vc > scene->max_vertices ||
        trspk_toridraw_face_count(model_handle) > scene->max_faces )
        return 0;
    scene->active_hnd = model_handle;
    scene->near_clipped = false;
    for( int i = 0; i < vc; i++ )
    {
        int cx;
        int cy;
        int cz;
        gl3_widget_model_transform_vertex(
            xf, vertices_x[i], vertices_y[i], vertices_z[i], &cx, &cy, &cz);
        scene->orthographic_vertices_x[i] = cx;
        scene->orthographic_vertices_y[i] = cy;
        scene->orthographic_vertices_z[i] = cz;
        scene->screen_vertices_z[i] = cz - mid_z;
        if( xf->orthographic )
        {
            scene->screen_vertices_x[i] = (int)((int64_t)cx * xf->zoom3d / ortho_scale);
            scene->screen_vertices_y[i] = (int)((int64_t)cy * xf->zoom3d / ortho_scale);
        }
        else if( cz <= GL3_WIDGET_MODEL_NEAR )
        {
            scene->screen_vertices_x[i] = -5000;
            scene->screen_vertices_y[i] = 0;
        }
        else
        {
            scene->screen_vertices_x[i] = (int)((int64_t)cx * xf->zoom3d / cz);
            scene->screen_vertices_y[i] = (int)((int64_t)cy * xf->zoom3d / cz);
        }
    }
    return ToriDraw_RenderModel2SortFacesWithTable(model_handle, scene, renderer->kernel);
}

static uint32_t
gl3_bake_widget_model(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct GL3ModelGroup* g,
    struct ToriDraw_ModelHandle model_handle,
    struct ToriDraw_WidgetModelTransform const* xf,
    float origin_x,
    float origin_y,
    uint32_t* out_tri_count)
{
    int face_count_faces;
    int vc;
    vertexint_t* vertices_x;
    vertexint_t* vertices_y;
    vertexint_t* vertices_z;
    int z_sum = 0;
    int z_count = 0;
    int mid_z = 0;
    uint32_t slot_index;
    struct TRSPK_ModelSlot const* model_slot;
    uint32_t base;
    uint32_t tri_count;
    int const* face_order;
    int sorted_face_count;

    assert(g->arena && g->vbo_cpu);
    assert(out_tri_count);
    *out_tri_count = 0u;
    face_count_faces = trspk_toridraw_face_count(model_handle);
    if( face_count_faces <= 0 )
        return UINT32_MAX;

    vc = ToriDraw_ModelGetVertexCount(model_handle);
    vertices_x = ToriDraw_ModelGetVerticesX(model_handle);
    vertices_y = ToriDraw_ModelGetVerticesY(model_handle);
    vertices_z = ToriDraw_ModelGetVerticesZ(model_handle);
    /* Soft3D objRender: midZ = (eyeY*sinPitch + eyeZ*cosPitch) >> 16. Averaging
     * visible cz diverges for chatheads and makes relative depth noisy. */
    if( !xf->orthographic )
        mid_z = (xf->var6 * xf->var16 + xf->var7 * xf->var17) >> 16;
    else
    {
        for( int i = 0; i < vc; i++ )
        {
            int cx;
            int cy;
            int cz;
            gl3_widget_model_transform_vertex(
                xf, vertices_x[i], vertices_y[i], vertices_z[i], &cx, &cy, &cz);
            z_sum += cz;
            z_count++;
        }
        mid_z = z_count > 0 ? z_sum / z_count : 0;
    }

    sorted_face_count = gl3_widget_model_sort_faces(renderer, model_handle, xf, mid_z);
    if( sorted_face_count <= 0 )
        return UINT32_MAX;
    face_order = ToriDraw_FaceOrder(renderer->scene);

    {
        uint32_t const vert_count = (uint32_t)sorted_face_count * 3u;
        slot_index = trspk_modelarena_load(g->arena, GL3_WIDGET_ARENA_ELEMENT_ID, 0, vert_count);
        model_slot = trspk_modelarena_get(g->arena, slot_index);
        if( !model_slot )
            return UINT32_MAX;
        base = model_slot->vertex_base;
        tri_count = 0u;

        for( int order_index = 0; order_index < sorted_face_count; order_index++ )
        {
            struct ToriDraw_Scene* ctx = renderer->scene;
            struct TRSPK_ToriDrawBakeFaceVerts face;
            int const face_index = face_order[order_index];
            uint32_t const vi = base + tri_count * 3u;
            float sx[3];
            float sy[3];
            float sz[3];
            int visible = 0;
            int16_t word = 0;

            assert(ctx);
            if( !trspk_toridraw_bake_face_handle(
                    model_handle, face_index, &trspk_world_placement_identity, ctx, true,
                    TRSPK_BAKE_COLOR_FLOAT, &face) )
                continue;
            /* Soft3D never rasterizes HIDDEN / fully-transparent faces. Such a
             * face takes no slot, so it cannot punch a hole in painter order. */
            if( face.color_a[3] <= (1.0f / 255.0f) )
                continue;

            if( g->vbo_cpu->format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA_WIDGET )
                word = trspk_gl3_os241_bias_cell(0, gl3_texture_cell(renderer, face.tex_id));
            else
            {
                int const slot = gl3_ensure_texture(renderer, face.tex_id);
                face.tex_id_encoded = trspk_encode_vertex_tex_id(
                    slot, face.tex_cutout, (int)renderer->tex_cap);
            }

            {
                int const locals[3][3] = {
                    { (int)face.wx_a, (int)face.wy_a, (int)face.wz_a },
                    { (int)face.wx_b, (int)face.wy_b, (int)face.wz_b },
                    { (int)face.wx_c, (int)face.wy_c, (int)face.wz_c },
                };
                bool corner_visible[3] = { false, false, false };
                for( int corner = 0; corner < 3; corner++ )
                {
                    int cx;
                    int cy;
                    int cz;
                    gl3_widget_model_transform_vertex(
                        xf,
                        locals[corner][0],
                        locals[corner][1],
                        locals[corner][2],
                        &cx,
                        &cy,
                        &cz);
                    corner_visible[corner] = gl3_widget_model_project_vertex(
                        xf, cx, cy, cz, mid_z, origin_x, origin_y, &sx[corner], &sy[corner], &sz[corner]);
                    if( corner_visible[corner] )
                        visible++;
                }
                if( visible <= 0 )
                    continue;
                for( int corner = 0; corner < 3; corner++ )
                {
                    if( !corner_visible[corner] )
                    {
                        sx[corner] = origin_x - 5000.0f;
                        sy[corner] = origin_y;
                        sz[corner] = 0.0f;
                    }
                }
            }

            trspk_triangles_set(&g->triangles, (base / 3u) + tri_count, TRSPK_TRIANGLES_ATLAS);
            tri_count++;
            gl3_write_widget_vertex(
                g->vbo_cpu,
                vi + 0u,
                sx[0],
                sy[0],
                sz[0],
                face.color_a,
                face.uv.u1,
                face.uv.v1,
                face.tex_id_encoded,
                face.uv_mode,
                word);
            gl3_write_widget_vertex(
                g->vbo_cpu,
                vi + 1u,
                sx[1],
                sy[1],
                sz[1],
                face.color_b,
                face.uv.u2,
                face.uv.v2,
                face.tex_id_encoded,
                face.uv_mode,
                word);
            gl3_write_widget_vertex(
                g->vbo_cpu,
                vi + 2u,
                sx[2],
                sy[2],
                sz[2],
                face.color_c,
                face.uv.u3,
                face.uv.v3,
                face.tex_id_encoded,
                face.uv_mode,
                word);
        }
    }
    *out_tri_count = tri_count;
    return base;
}

static void
gl3_mat4_ortho_top_left_zf(
    float m[16],
    float left,
    float right,
    float top,
    float bottom,
    float near_z,
    float far_z)
{
    memset(m, 0, 16 * sizeof(float));
    m[0] = 2.0f / (right - left);
    /* top < bottom in top-left pixel space (top=0, bottom=height). */
    m[5] = 2.0f / (top - bottom);
    m[10] = -2.0f / (far_z - near_z);
    m[12] = -(right + left) / (right - left);
    m[13] = -(top + bottom) / (top - bottom);
    m[14] = -(far_z + near_z) / (far_z - near_z);
    m[15] = 1.0f;
}

static void
gl3_upload_widget_ubo(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    float const* model_view,
    float const* projection)
{
    TRSPK_UboWorld u = { 0 };
    memcpy(u.modelViewMatrix, model_view, sizeof(float) * 16u);
    memcpy(u.projectionMatrix, projection, sizeof(float) * 16u);
    u.uClock = (float)renderer->frame_clock;
    u.uAtlasDim = (float)renderer->atlas_dim;
    u.uAtlasSlots = (float)renderer->tex_cap;
    gl3_set_world_uniforms(renderer, &u);
}

static void
gl3_ev_model_widget(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    struct ToriRS_RenderCommand_ModelWidget const* wcmd = &command->u.model_widget;
    struct ToriDraw_WidgetModelTransform xf;
    struct GL3ModelGroup* g;
    int face_count;
    uint32_t vertex_base;
    uint32_t tri_count = 0u;
    float model_view[16];
    float widget_proj[16];
    int scissor_x;
    int scissor_y;
    int scissor_w;
    int scissor_h;
    int gl_x;
    int gl_y;
    int gl_w;
    int gl_h;
    float origin_x;
    float origin_y;
    if( !renderer->in2d || wcmd->model.kind == TORIDRAWMK_NONE )
        return;
    ToriDraw_WidgetModelTransformInit(
        &xf,
        wcmd->model_zoom > 0 ? wcmd->model_zoom : 2000,
        wcmd->model_xan,
        wcmd->model_yan,
        wcmd->model_zan,
        wcmd->model_x_offset,
        wcmd->model_y_offset,
        wcmd->model_center_y,
        wcmd->model_orthog != 0,
        wcmd->model_fixed_zoom != 0);
    g = renderer->widget_group.vbo_cpu ? &renderer->widget_group : &renderer->groups[TRSPK_VBO_GROUP_DYNAMIC];
    gl3_reset_model_group(g);
    face_count = trspk_toridraw_face_count(wcmd->model);
    if( face_count <= 0 )
        return;
    origin_x = (float)(wcmd->x + (wcmd->w > 0 ? wcmd->w / 2 : 0));
    origin_y = (float)(wcmd->y + (wcmd->h > 0 ? wcmd->h / 2 : 0));
    vertex_base =
        gl3_bake_widget_model(renderer, g, wcmd->model, &xf, origin_x, origin_y, &tri_count);
    if( vertex_base == UINT32_MAX || tri_count == 0u )
        return;
    if( !gl3_upload_group(g) )
        return;
    if( trspk_atlas_is_dirty(&renderer->atlas) )
        gl3_upload_atlas_texture(renderer);
    gl3_slot_table_upload(renderer);
    scissor_x = wcmd->scissor_x;
    scissor_y = wcmd->scissor_y;
    scissor_w = wcmd->scissor_w > 0 ? wcmd->scissor_w : wcmd->w;
    scissor_h = wcmd->scissor_h > 0 ? wcmd->scissor_h : wcmd->h;
    trspk_logical_rect_to_framebuffer(scissor_x, scissor_y, scissor_w, scissor_h, renderer->height,
        renderer->lb_x, renderer->lb_y, renderer->lb_w, renderer->lb_h, renderer->width,
        renderer->height, &gl_x, &gl_y, &gl_w, &gl_h);
    gl3_flush_2d_batch(renderer);
    glEnable(GL_SCISSOR_TEST);
    glScissor(gl_x, gl_y, gl_w, gl_h);
    /* Soft3D skips HIDDEN/transparent faces; we still submit them with alpha 0.
     * Depth-writing those would punch holes through the chathead. Painter order
     * via face submission is enough once Z is in range (see ortho near/far). */
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    memset(model_view, 0, sizeof(model_view));
    model_view[0] = model_view[5] = model_view[10] = model_view[15] = 1.0f;
    gl3_mat4_ortho_top_left_zf(
        widget_proj,
        0.0f,
        (float)renderer->width,
        0.0f,
        (float)renderer->height,
        GL3_WIDGET_MODEL_Z_NEAR,
        GL3_WIDGET_MODEL_Z_FAR);
    glViewport(renderer->lb_x, renderer->lb_y, renderer->lb_w, renderer->lb_h);
    gl3_upload_widget_ubo(renderer, model_view, widget_proj);
    gl3_bind_world_draw_state(renderer);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    /* The z-buffer lane's world state turns culling ON, and nothing in the 2D
     * pass turns it off again before the next BEGIN_2D: every UI quad after a
     * chathead (the dialogue text, the whole side panel) was culled. The
     * widget sort already drops back faces, as the painter lane relies on. */
    glDisable(GL_CULL_FACE);
    gl3_bind_group_attribs(renderer, g, 0u);
    glDrawArrays(GL_TRIANGLES, (GLint)vertex_base, (GLsizei)(tri_count * 3u));
    gl3_unbind_attribs(renderer);
    glDisable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    glDepthMask(GL_FALSE);
    glDisable(GL_SCISSOR_TEST);
    glUseProgram(renderer->program2d);
    gl3_bind_quad_attribs(renderer);
}

/* One command, as the painter and the depth pass take it. The OSRS
 * renderers take their world commands themselves and the rest through this. */
void
gl3_dispatch(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ToriRS_RenderCommand* command)
{
    switch( command->kind )
    {
    case TORIRSRC_TEX_LOAD:
        gl3_ev_tex_load(renderer, command);
        break;

    case TORIRSRC_TEX_UNLOAD:
        gl3_ev_tex_unload(renderer, command);
        break;

    case TORIRSRC_BEGIN_3D:
        gl3_ev_begin_3d(renderer, command);
        break;

    case TORIRSRC_END_3D:
        gl3_ev_end_3d(renderer, command);
        break;

    case TORIRSRC_WORLD_HOLD:
        gl3_ev_world_hold(renderer, command);
        break;

    case TORIRSRC_BEGIN_2D:
        gl3_ev_begin_2d(renderer, command);
        break;

    case TORIRSRC_END_2D:
        gl3_ev_end_2d(renderer, command);
        break;

    case TORIRSRC_CLEAR_RECT:
        gl3_ev_clear_rect(renderer, command);
        break;

    case TORIRSRC_FILL_RECT:
        gl3_ev_fill_rect(renderer, command);
        break;

    case TORIRSRC_SPRITE_LOAD:
        gl3_ev_sprite_load(renderer, command);
        break;

    case TORIRSRC_SPRITE_UNLOAD:
        gl3_ev_sprite_unload(renderer, command);
        break;

    case TORIRSRC_SPRITE:
        gl3_ev_sprite(renderer, command);
        break;

    case TORIRSRC_FONT_LOAD:
        gl3_ev_font_load(renderer, command);
        break;

    case TORIRSRC_FONT_UNLOAD:
        gl3_ev_font_unload(renderer, command);
        break;

    case TORIRSRC_FONT:
        gl3_ev_font(renderer, command);
        break;

    case TORIRSRC_ANIM_LOAD:
        gl3_ev_anim_load(renderer, command);
        break;

    case TORIRSRC_ANIM_UNLOAD:
        gl3_ev_anim_unload(renderer, command);
        break;

    case TORIRSRC_MODEL_LOAD:
        /* In the handle's vertex: os1, or Post-TFA OSRS's (model_load). */
        renderer->model_load(renderer, command);
        break;

    case TORIRSRC_MODEL_UNLOAD:
        gl3_ev_model_unload(renderer, command);
        break;

    case TORIRSRC_BATCH3D_BEGIN:
        gl3_ev_batch3d_begin(renderer, command);
        break;

    case TORIRSRC_BATCH3D_MODEL_ADD:
        gl3_ev_batch3d_model_add(renderer, command);
        break;

    case TORIRSRC_BATCH3D_ANIM_ADD:
        gl3_ev_batch3d_anim_add(renderer, command);
        break;

    case TORIRSRC_BATCH3D_END:
        gl3_ev_batch3d_end(renderer, command);
        break;

    case TORIRSRC_BATCH3D_CLEAR:
        gl3_ev_batch3d_clear(renderer, command);
        break;

    case TORIRSRC_BATCH3D_STAGE_BEGIN:
        gl3_ev_batch3d_stage_begin(renderer, command);
        break;

    case TORIRSRC_BATCH3D_SWAP:
        gl3_ev_batch3d_swap(renderer, command);
        break;

    case TORIRSRC_ZONE_BEGIN:
    case TORIRSRC_ZONE_END:
    case TORIRSRC_ZONE_DROP:
    case TORIRSRC_WORLD_PRESENT:
        gl3_ev_zone(renderer, command);
        break;

    case TORIRSRC_DRAW_MODEL:
        gl3_ev_model_draw(renderer, command);
        break;

    case TORIRSRC_DRAW_MODEL_WIDGET:
        gl3_ev_model_widget(renderer, command);
        break;

    case TORIRSRC_LINE:
        gl3_ev_line(renderer, command);
        break;

    case TORIRSRC_POLYGON_BEGIN:
        renderer->polygon = command->u.polygon_begin;
        renderer->polygon_count = 0;
        renderer->polygon_open = 1;
        break;

    case TORIRSRC_POLYGON_POINT:
        /* Points past the cap are dropped rather than growing the run: the cap
         * is far above any highlight, so reaching it means something upstream
         * is wrong, and a dropped tail distorts the shape less than a wrapped
         * write would destroy memory. */
        if( renderer->polygon_open && renderer->polygon_count < TORIRS_POLYGON_MAX_POINTS )
        {
            renderer->polygon_x[renderer->polygon_count] = command->u.polygon_point.x;
            renderer->polygon_y[renderer->polygon_count] = command->u.polygon_point.y;
            renderer->polygon_count++;
        }
        break;

    case TORIRSRC_POLYGON_END:
        gl3_polygon_end(renderer);
        break;

    case TORIRSRC_NONE:
        break;

    case TORIRSRC_TEX_BEGIN:
    case TORIRSRC_TEX_END:
    case TORIRSRC_SPRITE_BEGIN:
    case TORIRSRC_SPRITE_END:
    case TORIRSRC_FONT_BEGIN:
    case TORIRSRC_FONT_END:
        break;

    default:
        break;
    }
}

/* -----------------------------------------------------------------------
 * Public API
 * ----------------------------------------------------------------------- */

/* Every arena and build is made in `format` here, before Init: the Post-TFA
 * OSRS handle comes from ToriPlatformSDL2_Renderer_GL3_NewOs241Tfa for that
 * reason. */
struct ToriPlatformSDL2_Renderer_GL3*
gl3_renderer_new(
    int width,
    int height,
    enum TRSPK_VertexFormat format)
{
    struct ToriPlatformSDL2_Renderer_GL3* renderer =
        (struct ToriPlatformSDL2_Renderer_GL3*)ToriMem_Calloc(
            ToriMem_Renderer(), 1, sizeof(struct ToriPlatformSDL2_Renderer_GL3));

    assert(format == TRSPK_VERTEX_FORMAT_OPENGL3_OS1 || format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA);
    renderer->vertex_format = format;
    renderer->vertex_size = (uint32_t)trspk_vbo_vertex_size(format);
    /* Post-TFA OSRS: the world build in the COMMON vertex, the model groups
     * in the PROJECTOR one (opengl3_os241tfa_vertex.h). */
    renderer->group_vertex_format =
        format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA ? TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA_PROJECTOR : format;
    renderer->group_vertex_size = (uint32_t)trspk_vbo_vertex_size(renderer->group_vertex_format);

    renderer->width = width;
    renderer->height = height;
    renderer->interface_scale_mode = 2;
    {
        /* Telemetry's rebuild_timing source (alias TORIRS_REBUILD_TIMING). */
        renderer->dbg_timing.on = TORI_TELEM_ON(REBUILD_TIMING);
    }

    renderer->ibo_chain = trspk_ibochain_create(TRSPK_INDEX_FORMAT_U32);
    renderer->ibo_staging = trspk_ibo_create(TRSPK_GL3_GPU_IBO_INIT, TRSPK_INDEX_FORMAT_U32);
    renderer->draw_ranges = trspk_drawrangelist_create(TRSPK_GL3_DRAWRANGE_CAP);

    if( !renderer->ibo_chain || !renderer->ibo_staging || !renderer->draw_ranges )
        goto fail;

    for( uint32_t gi = 0u; gi < TRSPK_VBO_GROUP_COUNT; ++gi )
    {
        struct GL3ModelGroup* g = &renderer->groups[gi];
        g->vbo_cpu = trspk_vbo_create(0, renderer->group_vertex_format);
        assert(g->vbo_cpu);
        trspk_vbo_set_label(
            g->vbo_cpu, gi == TRSPK_VBO_GROUP_DYNAMIC ? "dynamic models" : "static models");
        if( !g->vbo_cpu )
            goto fail;

        g->arena = trspk_modelarena_create(g->vbo_cpu, &g->triangles, TRSPK_GL3_VBO_PAGE, 64u);
        if( !g->arena )
            goto fail;

        g->reset_each_frame = (gi == TRSPK_VBO_GROUP_DYNAMIC);
        trspk_vbo_set_dirty(g->vbo_cpu);
    }

    if( format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA )
    {
        struct GL3ModelGroup* g = &renderer->widget_group;
        g->vbo_cpu = trspk_vbo_create(0, TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA_WIDGET);
        assert(g->vbo_cpu);
        trspk_vbo_set_label(g->vbo_cpu, "widget models");
        g->arena = trspk_modelarena_create(g->vbo_cpu, &g->triangles, TRSPK_GL3_VBO_PAGE, 4u);
        assert(g->arena);
        g->reset_each_frame = true;
    }

    trspk_world_build_init(&renderer->build, renderer->vertex_format,
        torirs_env_prep_target_us(), torirs_env_prep_slice_us(),
        TRSPK_PREP_TARGET_US, TRSPK_PREP_SLICE_US);
    gl3_bake_init(renderer);
    renderer->groups[TRSPK_VBO_GROUP_WORLD].vbo_cpu = trspk_batch32_vbo(renderer->build.world.batch);
    /* A zone's records in the os1 vertex; Post-TFA OSRS names its own
     * (ToriPlatformSDL2_Renderer_GL3_NewOs241Tfa). */
    renderer->zone_record_bake = gl3_zone_record_bake_os1;
    renderer->model_load = gl3_model_load_os1;
    renderer->u_zone_origin = -1;


    trspk_pose_table_init(&renderer->poses);

    for( int i = 0; i < TRSPK_GL3_FONT_CAP; i++ )
        renderer->font_slots[i].font_id = -1;

    for( int i = 0; i < TORIDRAW_TEXTURE_ID_CAPACITY; i++ )
        renderer->tex_slot_of_id[i] = -1;
    renderer->tex_slot_next = 0;
    memset(renderer->tex_resident, 0, sizeof(renderer->tex_resident));

    /* Prefer a 4096 atlas (1024 slots) so RS2 material ids past 255 fit; fall
     * back when the driver cannot allocate that size. GL context may not exist
     * yet here — probe later at GL bring-up, or use preferred and let
     * glTexImage2D fail into the fallback path below if needed. Default to
     * preferred; ToriPlatformSDL2_Renderer_GL3_CreateGL overrides after querying MAX_TEXTURE_SIZE. */
    renderer->atlas_dim = TRSPK_GL3_ATLAS_DIM_PREF;
    renderer->atlas_cols = TRSPK_GL3_ATLAS_COLS_PREF;
    renderer->tex_cap = TRSPK_GL3_TEX_CAP_PREF;

    if( !trspk_atlas_init_grid(
            &renderer->atlas,
            renderer->atlas_dim,
            renderer->atlas_dim,
            TRSPK_ATLAS_TILE,
            TRSPK_ATLAS_TILE,
            4u) )
        goto fail;

    if( !trspk_atlas_init_binpack(
            &renderer->sprite_atlas, TRSPK_GL3_2D_ATLAS_DIM, TRSPK_GL3_2D_ATLAS_DIM, 4u) )
        goto fail;

    trspk_vbo_set_dirty(renderer->groups[TRSPK_VBO_GROUP_STATIC].vbo_cpu);
    return renderer;

fail:
    if( renderer->widget_group.arena )
        trspk_modelarena_free(renderer->widget_group.arena);
    if( renderer->widget_group.vbo_cpu )
        trspk_vbo_free(renderer->widget_group.vbo_cpu);
    trspk_triangles_free(&renderer->widget_group.triangles);
    for( uint32_t gi = 0u; gi < TRSPK_VBO_GROUP_COUNT; ++gi )
    {
        struct GL3ModelGroup* g = &renderer->groups[gi];
        if( g->arena )
            trspk_modelarena_free(g->arena);
        if( g->vbo_cpu )
            trspk_vbo_free(g->vbo_cpu);
        trspk_triangles_free(&g->triangles);
    }
    if( renderer->ibo_chain )
        trspk_ibochain_free(renderer->ibo_chain);
    if( renderer->ibo_staging )
        trspk_ibo_free(renderer->ibo_staging);
    if( renderer->draw_ranges )
        trspk_drawrangelist_free(renderer->draw_ranges);
    trspk_pose_table_free(&renderer->poses);
    trspk_pose_pool_free(&renderer->pose_pool);
    trspk_world_build_free(&renderer->build);
    if( trspk_atlas_is_initialized(&renderer->atlas) )
        trspk_atlas_free(&renderer->atlas);
    if( trspk_atlas_is_initialized(&renderer->sprite_atlas) )
        trspk_atlas_free(&renderer->sprite_atlas);
    ToriMem_Free(ToriMem_Renderer(), renderer);
    return NULL;
}

struct ToriPlatformSDL2_Renderer_GL3*
ToriPlatformSDL2_Renderer_GL3_New(
    int width,
    int height)
{
    return gl3_renderer_new(width, height, TRSPK_VERTEX_FORMAT_OPENGL3_OS1);
}

void
ToriPlatformSDL2_Renderer_GL3_SetViewport(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    int width,
    int height)
{
    if( width <= 0 || height <= 0 )
        return;
    assert(renderer);
    if( renderer->width == width && renderer->height == height )
        return;
    renderer->width = width;
    renderer->height = height;
    /* proj2d is rebuilt from width/height at the top of every frame
     * (trspk_mat4_ortho2d_top_left), so there is nothing else to do here. */
}

void
ToriPlatformSDL2_Renderer_GL3_SetClientScaling(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    struct ClientScaleSettings const* settings)
{
    assert(renderer);
    assert(settings);
    renderer->client_scale = *settings;
}

void
ToriPlatformSDL2_Renderer_GL3_SetHostRightInset(struct ToriPlatformSDL2_Renderer_GL3* renderer, int pixels)
{
    assert(renderer);
    if( pixels < 0 )
        pixels = 0;
    renderer->host_right_inset = pixels;
}

void
ToriPlatformSDL2_Renderer_GL3_Free(struct ToriPlatformSDL2_Renderer_GL3* renderer)
{
    if( !renderer )
        return;

    if( renderer->window && renderer->gl_context )
        ToriPlatform_GLContext_MakeCurrent(renderer->window, renderer->gl_context);

    gl3_batch2d_free(renderer);
    gl3_destroy_gl_resources(renderer);
    gl3_release_gpu_mesh_buffers(renderer);

    for( uint32_t gi = 0u; gi < TRSPK_VBO_GROUP_COUNT; ++gi )
    {
        struct GL3ModelGroup* g = &renderer->groups[gi];
        trspk_triangles_free(&g->triangles);
        if( g->arena )
        {
            trspk_modelarena_free(g->arena);
            g->arena = NULL;
        }
        if( g->vbo_cpu )
        {
            trspk_vbo_free(g->vbo_cpu);
            g->vbo_cpu = NULL;
        }
    }

    trspk_pose_table_free(&renderer->poses);
    trspk_pose_pool_free(&renderer->pose_pool);
    trspk_triangles_free(&renderer->widget_group.triangles);
    if( renderer->widget_group.arena )
        trspk_modelarena_free(renderer->widget_group.arena);
    if( renderer->widget_group.vbo_cpu )
        trspk_vbo_free(renderer->widget_group.vbo_cpu);
    renderer->widget_group.arena = NULL;
    renderer->widget_group.vbo_cpu = NULL;
    gl3_world_projectors_free(&renderer->groups[TRSPK_VBO_GROUP_WORLD]);
    gl3_world_projectors_free(&renderer->stage_group);

    /* The WORLD group's CPU side is the build's own VBO. */
    renderer->groups[TRSPK_VBO_GROUP_WORLD].vbo_cpu = NULL;
    renderer->stage_group.vbo_cpu = NULL;
    for( uint32_t i = 0u; i < renderer->zone_projector_cap; i++ )
        ToriMem_Free(ToriMem_Renderer(), renderer->zone_projectors[i].rank);
    ToriMem_Free(ToriMem_Renderer(), renderer->zone_projectors);
    renderer->zone_projectors = NULL;
    renderer->zone_projector_cap = 0u;
    /* Their GL objects went with gl3_destroy_gl_resources. */
    ToriMem_Free(ToriMem_Renderer(), renderer->zone_buffers);
    ToriMem_Free(ToriMem_Renderer(), renderer->zone_buffer_free);
    renderer->zone_buffers = NULL;
    renderer->zone_buffer_free = NULL;
    trspk_bake_free(&renderer->bake);
    trspk_world_build_free(&renderer->build);
    trspk_anim_tracks_free(&renderer->anim_tracks);

    if( renderer->ibo_chain )
    {
        trspk_ibochain_free(renderer->ibo_chain);
        renderer->ibo_chain = NULL;
    }

    if( renderer->ibo_staging )
    {
        trspk_ibo_free(renderer->ibo_staging);
        renderer->ibo_staging = NULL;
    }

    if( renderer->draw_ranges )
    {
        trspk_drawrangelist_free(renderer->draw_ranges);
        renderer->draw_ranges = NULL;
    }

    if( trspk_atlas_is_initialized(&renderer->atlas) )
        trspk_atlas_free(&renderer->atlas);
    if( trspk_atlas_is_initialized(&renderer->sprite_atlas) )
        trspk_atlas_free(&renderer->sprite_atlas);

    for( int i = 0; i < TRSPK_GL3_SPRITE_CAP; i++ )
    {
        ToriMem_Free(ToriMem_Renderer(), renderer->sprite_slots[i].uvs);
        ToriMem_Free(ToriMem_Renderer(), renderer->sprite_slots[i].loaded);
        ToriMem_Free(ToriMem_Renderer(), renderer->sprite_slots[i].tiles);
    }

    ToriMem_Free(ToriMem_Renderer(), renderer->atlas_stage);
    GL3ZB_Free(renderer);

    if( renderer->gl_context )
    {
        ToriPlatform_GLContext_Delete(renderer->gl_context);
        renderer->gl_context = NULL;
    }

    ToriMem_Free(ToriMem_Renderer(), renderer);
}

/*
 * Everything a GL3 handle needs to draw: the context (with a depth buffer when
 * `z_buffer`), the atlas, the world program linked from `vs_src` / `fs_src`,
 * the groups' buffers. Each renderer's Init names its own program.
 */
bool
gl3_init(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    ToriPlatform_GLWindow* window,
    struct ToriDraw_Scene* scene,
    bool z_buffer,
    const char* vs_src,
    const char* fs_src)
{
    GLuint vertexShader = 0u;
    GLuint fragmentShader = 0u;

    assert(gl3);
    assert(window);
    assert(scene);
    assert(vs_src);
    assert(fs_src);
    gl3->scene = scene;
    gl3->kernel = ToriDraw_KernelGetGpu();
    gl3->window = window;
    gl3->z_buffer_enabled = z_buffer;
    /*
     * Depth is a CREATION attribute -- part of the pixel format -- which is why
     * it is a parameter of the create call and not a setting applied to a
     * context that already exists. A context without a depth buffer fails
     * SILENTLY: the depth test never rejects anything, and the result looks
     * like painter order with the sort removed.
     *
     * 24 rather than D3D9's D16: the guaranteed GLES2/WebGL1 renderbuffer
     * format is DEPTH_COMPONENT16, but the host picks what it actually hands
     * back -- asking for more and getting 16 is fine, asking for 16 cannot get
     * more.
     *
     * Create also makes the context current, so there is no separate
     * make-current step here; the calls later in the frame exist because this
     * renderer is written to survive sharing a thread with another context.
     */
    gl3->gl_context = ToriPlatform_GLContext_Create(window, z_buffer ? 24 : 0, TORIPLATFORM_GL_CLIENT_DEFAULT);
    if( !gl3->gl_context )
    {
        fprintf(
            stderr,
            "OpenGL3: context creation failed: %s\n",
            ToriPlatform_GLContext_LastError());
        return false;
    }
    /* Desktop GL needs its entry points resolved; emscripten links the GLES2
     * ones straight into the module. */
    if( !trspk_sdlgl_init() )
    {
        fprintf(stderr, "OpenGL3: trspk_sdlgl_init failed\n");
        ToriPlatform_GLContext_Delete(gl3->gl_context);
        gl3->gl_context = NULL;
        return false;
    }

    ToriPlatform_GLContext_SetSwapInterval(0);

    /* Say what we actually got. The renderer is written against one feature
     * set; if the context is not the one it expects, that is worth seeing on
     * line one rather than deducing from a black screen. */
    {
        GLint max_tex = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex);
        fprintf(
            stderr,
            "%s: %s | GLSL %s | %s | max texture %d\n",
            TORIRS_GL_BACKEND_NAME,
            (const char*)glGetString(GL_VERSION),
            (const char*)glGetString(GL_SHADING_LANGUAGE_VERSION),
            (const char*)glGetString(GL_RENDERER),
            (int)max_tex);
    }

    /* Prefer 4096 atlas; fall back if the driver cannot take it. */
    {
        GLint max_tex = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex);
        uint32_t want_dim = TRSPK_GL3_ATLAS_DIM_PREF;
        uint32_t want_cols = TRSPK_GL3_ATLAS_COLS_PREF;
        uint32_t want_cap = TRSPK_GL3_TEX_CAP_PREF;
        if( max_tex > 0 && (GLint)want_dim > max_tex )
        {
            want_dim = TRSPK_GL3_ATLAS_DIM_FALLBACK;
            want_cols = TRSPK_GL3_ATLAS_COLS_FALLBACK;
            want_cap = TRSPK_GL3_TEX_CAP_FALLBACK;
            fprintf(
                stderr,
                "OpenGL3: GL_MAX_TEXTURE_SIZE=%d; using %ux%u atlas (%u slots)\n",
                (int)max_tex,
                want_dim,
                want_dim,
                want_cap);
        }
        if( gl3->atlas_dim != want_dim )
        {
            if( trspk_atlas_is_initialized(&gl3->atlas) )
                trspk_atlas_free(&gl3->atlas);
            gl3->atlas_dim = want_dim;
            gl3->atlas_cols = want_cols;
            gl3->tex_cap = want_cap;
            if( !trspk_atlas_init_grid(
                    &gl3->atlas,
                    gl3->atlas_dim,
                    gl3->atlas_dim,
                    TRSPK_ATLAS_TILE,
                    TRSPK_ATLAS_TILE,
                    4u) )
            {
                fprintf(stderr, "OpenGL3: atlas init failed\n");
                goto fail_gl;
            }
        }
    }

    vertexShader = gl3_compile_shader(GL_VERTEX_SHADER, vs_src);
    fragmentShader = gl3_compile_shader(GL_FRAGMENT_SHADER, fs_src);
    if( vertexShader == 0u || fragmentShader == 0u )
        goto fail_gl;

    gl3->program3d = glCreateProgram();
    if( gl3->program3d == 0u )
        goto fail_gl;

    glAttachShader(gl3->program3d, vertexShader);
    glAttachShader(gl3->program3d, fragmentShader);
    glBindAttribLocation(gl3->program3d, 0u, "a_position");
    glBindAttribLocation(gl3->program3d, 1u, "a_color");
    glBindAttribLocation(gl3->program3d, 2u, "a_texcoord");
    glBindAttribLocation(gl3->program3d, 3u, "a_tex_id");
    glBindAttribLocation(gl3->program3d, 4u, "a_uv_mode");
    glBindAttribLocation(gl3->program3d, 5u, "a_proj_a");
    glBindAttribLocation(gl3->program3d, 6u, "a_proj_b");
    glBindAttribLocation(gl3->program3d, 7u, "a_proj_c");
    glLinkProgram(gl3->program3d);
    glDeleteShader(vertexShader);
    glDeleteShader(fragmentShader);
    vertexShader = 0u;
    fragmentShader = 0u;

    GLint link_ok = 0;
    glGetProgramiv(gl3->program3d, GL_LINK_STATUS, &link_ok);
    if( !link_ok )
    {
        char buf[512];
        glGetProgramInfoLog(gl3->program3d, (GLsizei)sizeof(buf), NULL, buf);
        fprintf(stderr, "OpenGL3: program link failed: %s\n", buf);
        goto fail_gl;
    }
    if( !gl3_check_error("link program") )
        goto fail_gl;

    const GLuint block_ix = glGetUniformBlockIndex(gl3->program3d, "TRSPK_UboWorld");
    if( block_ix != GL_INVALID_INDEX )
        glUniformBlockBinding(gl3->program3d, block_ix, 0u);

    /* std140 puts the Post-TFA program's slot table right after uEye. */
    _Static_assert(sizeof(TRSPK_UboWorld) == 160u, "the world block is 160 bytes");
    gl3->ubo_bytes = (uint32_t)sizeof(TRSPK_UboWorld) +
                     (gl3->vertex_format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA ? (uint32_t)sizeof(gl3->tex_slot_info) : 0u);
    glGenBuffers(1, &gl3->ubo);
    glBindBuffer(GL_UNIFORM_BUFFER, gl3->ubo);
    glBufferData(GL_UNIFORM_BUFFER, (GLsizeiptr)gl3->ubo_bytes, NULL, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_UNIFORM_BUFFER, 0);
    if( gl3->vertex_format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA )
        gl3->tex_slot_info_dirty = true;

    gl3->a_position = glGetAttribLocation(gl3->program3d, "a_position");
    gl3->a_color = glGetAttribLocation(gl3->program3d, "a_color");
    gl3->a_texcoord = glGetAttribLocation(gl3->program3d, "a_texcoord");
    gl3->a_tex_id = glGetAttribLocation(gl3->program3d, "a_tex_id");
    gl3->a_uv_mode = glGetAttribLocation(gl3->program3d, "a_uv_mode");
    gl3->a_proj_a = glGetAttribLocation(gl3->program3d, "a_proj_a");
    gl3->a_proj_b = glGetAttribLocation(gl3->program3d, "a_proj_b");
    gl3->a_proj_c = glGetAttribLocation(gl3->program3d, "a_proj_c");
    gl3->s_atlas = glGetUniformLocation(gl3->program3d, "s_atlas");
    /* The zoned world's placement (shaders/vertex*.glsl): every world program
     * declares and reads it. */
    gl3->u_zone_origin = glGetUniformLocation(gl3->program3d, "u_zone_origin");
    if( gl3->u_zone_origin < 0 )
    {
        fprintf(stderr, "OpenGL3: the world program has no u_zone_origin\n");
        goto fail_gl;
    }
    gl3->zone_origin_set = false;

    glGenBuffers(1, &gl3->ebo);

    for( uint32_t gi = 0u; gi < GL3_GROUP_COUNT + 1u; ++gi )
    {
        /* The arenas, the world build, and a Post-TFA handle's widget models. */
        struct GL3ModelGroup* g = gi < GL3_GROUP_COUNT ? &gl3->groups[gi] : &gl3->widget_group;
        if( !g->vbo_cpu )
            continue;
        glGenBuffers(1, &g->vbo_gpu);
        glBindBuffer(GL_ARRAY_BUFFER, g->vbo_gpu);
        glBufferData(
            GL_ARRAY_BUFFER,
            TRSPK_GL3_GPU_VBO_INIT * trspk_vbo_vertex_size(g->vbo_cpu->format),
            NULL,
            GL_DYNAMIC_DRAW);
        gl3_group_make_vaos(gl3, g, gi == TRSPK_VBO_GROUP_WORLD);
        g->gpu_capacity = TRSPK_GL3_GPU_VBO_INIT;
    }
    if( gl3->vertex_format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA )
        gl3_os241_attrib_constants(gl3);

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gl3->ebo);
    glBufferData(
        GL_ELEMENT_ARRAY_BUFFER, TRSPK_GL3_GPU_IBO_INIT * TORIRS_GL_INDEX_SIZE, NULL, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    gl3->gpu_ibo_capacity = TRSPK_GL3_GPU_IBO_INIT;

    glGenTextures(1, &gl3->atlas_texture);
    glBindTexture(GL_TEXTURE_2D, gl3->atlas_texture);
    /* TORIRS_GL_TEX_RGBA (sized internal format) is required on Core Profile / Metal-backed GL. */
    glTexImage2D(
        GL_TEXTURE_2D,
        0,
        TORIRS_GL_TEX_RGBA,
        (GLsizei)gl3->atlas_dim,
        (GLsizei)gl3->atlas_dim,
        0,
        GL_RGBA,
        GL_UNSIGNED_BYTE,
        gl3->atlas.pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    if( !gl3_batch2d_init(gl3) )
    {
        fprintf(stderr, "OpenGL3: failed to allocate 2D batch buffer\n");
        goto fail_gl;
    }

    {
        GLuint vs2d = gl3_compile_shader(GL_VERTEX_SHADER, trspk_opengl3_2d_vertex_shader);
        GLuint fs2d = gl3_compile_shader(GL_FRAGMENT_SHADER, trspk_opengl3_2d_fragment_shader);
        if( vs2d && fs2d )
        {
            gl3->program2d = glCreateProgram();
            glAttachShader(gl3->program2d, vs2d);
            glAttachShader(gl3->program2d, fs2d);
            glBindAttribLocation(gl3->program2d, 0, "a_position");
            glBindAttribLocation(gl3->program2d, 1, "a_texcoord");
            glBindAttribLocation(gl3->program2d, 2, "a_color");
            glLinkProgram(gl3->program2d);
            GLint link_ok = 0;
            glGetProgramiv(gl3->program2d, GL_LINK_STATUS, &link_ok);
            if( !link_ok )
            {
                char buf[512];
                glGetProgramInfoLog(gl3->program2d, (GLsizei)sizeof(buf), NULL, buf);
                fprintf(stderr, "OpenGL3: program2d link failed: %s\n", buf);
                glDeleteProgram(gl3->program2d);
                gl3->program2d = 0u;
            }
            else
            {
                gl3->u2d_projection =
                    glGetUniformLocation(gl3->program2d, "u_projection");
                gl3->u2d_texture = glGetUniformLocation(gl3->program2d, "u_texture");
                gl3->u2d_text_mode = glGetUniformLocation(gl3->program2d, "u_text_mode");
                gl3->u2d_uv_clamp = glGetUniformLocation(gl3->program2d, "u_uv_clamp");
                gl3->u2d_uv_bounds = glGetUniformLocation(gl3->program2d, "u_uv_bounds");
                if( gl3->u2d_projection < 0 || gl3->u2d_texture < 0 ||
                    gl3->u2d_text_mode < 0 )
                {
                    fprintf(stderr,
                        "OpenGL3: program2d missing required uniforms "
                        "(projection=%d texture=%d text_mode=%d)\n",
                        gl3->u2d_projection,
                        gl3->u2d_texture,
                        gl3->u2d_text_mode);
                    glDeleteProgram(gl3->program2d);
                    gl3->program2d = 0u;
                }
            }
            glDeleteShader(vs2d);
            glDeleteShader(fs2d);
        }
        if( !gl3->program2d )
        {
            fprintf(stderr, "OpenGL3: failed to create 2D program\n");
            goto fail_gl;
        }
        glGenVertexArrays(1, &gl3->quad_vao);
        gl3_bind_quad_attribs(gl3);
        glGenBuffers(1, &gl3->quad_vbo);
        glBindBuffer(GL_ARRAY_BUFFER, gl3->quad_vbo);
        glBufferData(
            GL_ARRAY_BUFFER,
            (GLsizeiptr)((size_t)GL3_2D_RING_VERTS * sizeof(struct GL3Vertex2D)),
            NULL,
            GL_STREAM_DRAW);
        gl3->quad_ring_head = 0u;
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(struct GL3Vertex2D), (void*)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(
            1, 2, GL_FLOAT, GL_FALSE, sizeof(struct GL3Vertex2D), (void*)(2 * sizeof(float)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(
            2, 4, GL_FLOAT, GL_FALSE, sizeof(struct GL3Vertex2D), (void*)(4 * sizeof(float)));
        gl3_unbind_attribs(gl3);

        {
            uint32_t const white_pixel = 0xFFFFFFFFu;
            glGenTextures(1, &gl3->white_texture);
            glBindTexture(GL_TEXTURE_2D, gl3->white_texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gl3_interface_filter(gl3));
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, gl3_interface_filter(gl3));
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(
                GL_TEXTURE_2D, 0, TORIRS_GL_TEX_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &white_pixel);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
    }
    /* This lane can hold a staged world build beside the drawn one
     * (TORIRSRC_BATCH3D_STAGE_BEGIN / _SWAP in render/torirs_render.h). */
    ToriDraw_SceneSetBatchStaging(gl3->scene, true);
    /* And its static world is ZONES (core/trspk_zone.h): the scene sends it
     * ZONE_BEGIN .. WORLD_PRESENT and never a world batch. */
    ToriDraw_SceneSetZoneCommands(gl3->scene, true);
    gl3->zone_origin_set = false;
    return true;

fail_gl:
    if( vertexShader )
        glDeleteShader(vertexShader);
    if( fragmentShader )
        glDeleteShader(fragmentShader);
    gl3_destroy_gl_resources(gl3);
    ToriPlatform_GLContext_Delete(gl3->gl_context);
    gl3->gl_context = NULL;
    return false;
}

/* The painter (`z_buffer` false) and the depth pass share the generic pair. */
bool
ToriPlatformSDL2_Renderer_GL3_Init(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    ToriPlatform_GLWindow* window,
    struct ToriDraw_Scene* scene,
    bool z_buffer)
{
    assert(gl3);
    assert(gl3->vertex_format == TRSPK_VERTEX_FORMAT_OPENGL3_OS1);
    return gl3_init(
        gl3, window, scene, z_buffer, trspk_opengl3_vertex_shader, trspk_opengl3_fragment_shader);
}

void
ToriPlatformSDL2_Renderer_GL3_SetPick(struct ToriPlatformSDL2_Renderer_GL3* gl3, int mouse_x, int mouse_y)
{
    assert(gl3);
    gl3->pick_enabled = true;
    gl3->pick_mouse_x = mouse_x;
    gl3->pick_mouse_y = mouse_y;
    ToriRS_PickHitsReset(&gl3->pick_hits);
}

void
ToriPlatformSDL2_Renderer_GL3_SetInterfaceScaleMode(struct ToriPlatformSDL2_Renderer_GL3* gl3, int mode)
{
    assert(gl3);
    if( mode < 0 )
        mode = 0;
    if( mode > 2 )
        mode = 2;
    /* Read at the next BEGIN_2D; no texture is refiltered. */
    gl3->interface_scale_mode = mode;
}

struct ToriRS_PickHits const*
ToriPlatformSDL2_Renderer_GL3_PickHits(struct ToriPlatformSDL2_Renderer_GL3 const* gl3)
{
    assert(gl3);
    return &gl3->pick_hits;
}

void
ToriPlatformSDL2_Renderer_GL3_Execute(struct ToriPlatformSDL2_Renderer_GL3* gl3, struct ToriRS_RenderCommand const* cmd)
{
    assert(gl3);
    assert(cmd);
    gl3_dispatch(gl3, (struct ToriRS_RenderCommand*)cmd);
}

/*
 * The bar's caption, in a 2D pass of its own.
 *
 * The same two facts the software lane draws (App_BootBarCaption), through the
 * same command the retained frame carries, so a boot sentence is one picture
 * and not one per renderer. Baseline + centred: the reference draws it with
 * centreString on the track's baseline, not into a widget box.
 *
 * gl3_ev_begin_2d sets the whole 2D state up itself, so this does not lean on
 * the bar's own setup above -- and it is what the text path's `in2d` gate
 * wants. The font id is a scene font id, which gl3_ensure_font_slot resolves
 * out of the scene: no TORIRSRC_FONT_LOAD reaches this lane during a boot,
 * because no frame is being walked to carry one.
 */
static void
gl3_draw_boot_caption(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    int caption_font_id,
    char const* caption)
{
    struct ToriRS_RenderCommand command;

    assert(gl3);
    assert(caption);
    assert(caption_font_id >= 0);

    memset(&command, 0, sizeof(command));
    command.kind = TORIRSRC_FONT;
    command.u.font.font_id = caption_font_id;
    command.u.font.x = BootBar_OriginX(gl3->width) + BOOT_BAR_W / 2;
    command.u.font.y = BootBar_OriginY(gl3->height) + BOOT_BAR_TEXT_BASELINE;
    command.u.font.color = 0xFFFFFF;
    command.u.font.center = 1;
    command.u.font.baseline = 1;
    command.u.font.text = caption;
    command.u.font.scissor_w = gl3->width;
    command.u.font.scissor_h = gl3->height;

    gl3_ev_begin_2d(gl3, &command);
    gl3_ev_font(gl3, &command);
    gl3_ev_end_2d(gl3, &command);
}

/* The output rect for the game area (drawable minus the plugin pane), with its
 * y turned into GL's bottom-left origin. */
static void
gl3_client_scale_present(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    int area_w,
    int area_h,
    struct ClientScalePresent* present,
    int* out_gl_y)
{
    assert(gl3);
    assert(present);
    assert(out_gl_y);
    ClientScale_Present(
        &gl3->client_scale, gl3->width, gl3->height, area_w, area_h, present);
    *out_gl_y = area_h - present->output.y - present->output.h;
}

/* (Re)allocate the scale FBO at render_w x render_h; no-op when the size holds. */
static void
gl3_ensure_scale_fbo(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    int render_w,
    int render_h)
{
    assert(gl3);
    assert(render_w > 0);
    assert(render_h > 0);
    if( gl3->scale_fbo && gl3->scale_fbo_w == render_w && gl3->scale_fbo_h == render_h )
        return;

    if( !gl3->scale_fbo )
        glGenFramebuffers(1, &gl3->scale_fbo);
    if( !gl3->scale_color_texture )
        glGenTextures(1, &gl3->scale_color_texture);
    if( !gl3->scale_depth_stencil )
        glGenRenderbuffers(1, &gl3->scale_depth_stencil);
    assert(gl3->scale_fbo);
    assert(gl3->scale_color_texture);
    assert(gl3->scale_depth_stencil);

    glBindTexture(GL_TEXTURE_2D, gl3->scale_color_texture);
    glTexImage2D(
        GL_TEXTURE_2D, 0, GL_RGBA8, render_w, render_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    glBindRenderbuffer(GL_RENDERBUFFER, gl3->scale_depth_stencil);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, render_w, render_h);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);

    glBindFramebuffer(GL_FRAMEBUFFER, gl3->scale_fbo);
    glFramebufferTexture2D(
        GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl3->scale_color_texture, 0);
    glFramebufferRenderbuffer(
        GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, gl3->scale_depth_stencil);
    assert(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    gl3->scale_fbo_w = render_w;
    gl3->scale_fbo_h = render_h;
}

void
ToriPlatformSDL2_Renderer_GL3_DrawBootBar(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    int progress,
    int caption_font_id,
    char const* caption)
{
    assert(gl3);
    /* progress < 0: clear to black and draw no bar -- the post-login loading
     * screen, which is a black screen and the sentence alone on every lane. */
    int const clear_only = progress < 0;
    if( progress < 0 )
        progress = 0;
    if( progress > 100 )
        progress = 100;

    ToriPlatform_GLContext_MakeCurrent(gl3->window, gl3->gl_context);

    int drawable_w = gl3->width;
    int drawable_h = gl3->height;
    ToriPlatform_GLContext_DrawableSize(gl3->window, &drawable_w, &drawable_h);
    int const full_drawable_w = drawable_w;
    if( gl3->host_right_inset > 0 )
    {
        drawable_w -= gl3->host_right_inset;
        if( drawable_w < 1 )
            drawable_w = 1;
    }

    /* No frame to scale yet: the bar draws straight onto the output rect. */
    struct ClientScalePresent present;
    int output_gl_y = 0;
    gl3_client_scale_present(gl3, drawable_w, drawable_h, &present, &output_gl_y);
    gl3->lb_x = present.output.x;
    gl3->lb_y = output_gl_y;
    gl3->lb_w = present.output.w;
    gl3->lb_h = present.output.h;
    gl3->frame_used_scale_fbo = false;

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, full_drawable_w, drawable_h);
    if( clear_only )
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    else
        glClearColor(0.125f, 0.141f, 0.157f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if( clear_only )
    {
        if( caption && caption[0] && caption_font_id >= 0 )
            gl3_draw_boot_caption(gl3, caption_font_id, caption);
        return;
    }

    glDisable(GL_DEPTH_TEST);
    gl3_blend_ui();
    glUseProgram(gl3->program2d);
    glViewport(gl3->lb_x, gl3->lb_y, gl3->lb_w, gl3->lb_h);
    trspk_mat4_ortho2d_top_left(gl3->proj2d, 0.0f, (float)gl3->width, (float)gl3->height, 0.0f);
    glUniformMatrix4fv(gl3->u2d_projection, 1, GL_FALSE, gl3->proj2d);
    gl3_bind_quad_attribs(gl3);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gl3->white_texture);
    glUniform1i(gl3->u2d_texture, 0);
    if( gl3->u2d_text_mode >= 0 )
        glUniform1i(gl3->u2d_text_mode, 0);
    if( gl3->u2d_uv_clamp >= 0 )
        glUniform1i(gl3->u2d_uv_clamp, 0);
    glDisable(GL_SCISSOR_TEST);

    /*
     * The references' bar, not one of ours. @see engine/boot_bar.h -- the
     * constants are shared with the software lane so the same boot does
     * not draw two different pictures depending on the renderer.
     */
    int const bar_x = gl3->width / 2 - BOOT_BAR_W / 2;
    int const bar_y = gl3->height / 2 - BOOT_BAR_ABOVE_CENTRE;
    int const fill_w = progress * BOOT_BAR_PX_PER_PERCENT;
    float const red_rgba[4] = {
        (float)((BOOT_BAR_COLOR >> 16) & 0xFF) / 255.0f,
        (float)((BOOT_BAR_COLOR >> 8) & 0xFF) / 255.0f,
        (float)(BOOT_BAR_COLOR & 0xFF) / 255.0f,
        1.0f
    };
    float const black_rgba[4] = { 0.0f, 0.0f, 0.0f, 1.0f };

    gl3_flush_2d_batch(gl3);
    /* Filled track, a black inset one pixel in that leaves the red as a
     * border and blacks the unfilled remainder, then the fill two pixels
     * in. The black ring between border and fill is the deob's. */
    gl3_draw_textured_quad_immediate(gl3,
        (float)bar_x, (float)bar_y,
        (float)(bar_x + BOOT_BAR_W), (float)(bar_y + BOOT_BAR_H),
        0, 0, 1, 1, red_rgba);
    gl3_draw_textured_quad_immediate(gl3,
        (float)(bar_x + 1), (float)(bar_y + 1),
        (float)(bar_x + BOOT_BAR_W - 1), (float)(bar_y + BOOT_BAR_H - 1),
        0, 0, 1, 1, black_rgba);
    if( fill_w > 0 )
        gl3_draw_textured_quad_immediate(gl3,
            (float)(bar_x + BOOT_BAR_INSET), (float)(bar_y + BOOT_BAR_INSET),
            (float)(bar_x + BOOT_BAR_INSET + fill_w),
            (float)(bar_y + BOOT_BAR_INSET + BOOT_BAR_FILL_H),
            0, 0, 1, 1, red_rgba);
    gl3_unbind_attribs(gl3);

    if( caption && caption[0] && caption_font_id >= 0 )
        gl3_draw_boot_caption(gl3, caption_font_id, caption);
}

void
ToriPlatformSDL2_Renderer_GL3_SetFrameElapsed(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    uint64_t elapsed_us)
{
    assert(gl3);
    gl3->build.frame_elapsed_us = elapsed_us;
}

/*
 * TORIRS_REBUILD_TIMING: one line for a frame that carried world-build or
 * scene-reset commands, the three after it, and any frame whose renderer work
 * passed 16 ms. `build_us` (App_BuildFrame) and `present_us` (the swap) are
 * the host's; the rest is this renderer's, by command kind and by stage.
 */
void
ToriPlatformSDL2_Renderer_GL3_TimingReport(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    uint64_t before_us,
    uint64_t build_us,
    uint64_t present_us)
{
    assert(gl3);
    if( !gl3->dbg_timing.on )
        return;
    double const ms = 1000.0 / (double)SDL_GetPerformanceFrequency();
    unsigned const k_add = (unsigned)TORIRSRC_BATCH3D_MODEL_ADD & 63u;
    unsigned const k_anim_add = (unsigned)TORIRSRC_BATCH3D_ANIM_ADD & 63u;
    unsigned const k_begin = (unsigned)TORIRSRC_BATCH3D_BEGIN & 63u;
    unsigned const k_end = (unsigned)TORIRSRC_BATCH3D_END & 63u;
    unsigned const k_clear = (unsigned)TORIRSRC_BATCH3D_CLEAR & 63u;
    unsigned const k_anim = (unsigned)TORIRSRC_ANIM_LOAD & 63u;
    unsigned const k_load = (unsigned)TORIRSRC_MODEL_LOAD & 63u;
    unsigned const k_unload = (unsigned)TORIRSRC_MODEL_UNLOAD & 63u;
    unsigned const k_aunload = (unsigned)TORIRSRC_ANIM_UNLOAD & 63u;
    unsigned const k_draw = (unsigned)TORIRSRC_DRAW_MODEL & 63u;
    unsigned const k_begin3d = (unsigned)TORIRSRC_BEGIN_3D & 63u;
    unsigned const k_end3d = (unsigned)TORIRSRC_END_3D & 63u;
    unsigned const k_stage = (unsigned)TORIRSRC_BATCH3D_STAGE_BEGIN & 63u;
    unsigned const k_swap = (unsigned)TORIRSRC_BATCH3D_SWAP & 63u;
    /* Zoned, WORLD_PRESENT is the swap. */
    unsigned const k_present = (unsigned)TORIRSRC_WORLD_PRESENT & 63u;
    bool const batch_frame = gl3->dbg_timing.kind_n[k_begin] || gl3->dbg_timing.kind_n[k_clear] ||
                             gl3->dbg_timing.kind_n[k_swap] || gl3->dbg_timing.kind_n[k_stage] ||
                             gl3->dbg_timing.kind_n[k_present];
    double const frame_ms = (double)gl3->dbg_timing.frame_ticks * ms;
    if( batch_frame )
        gl3->dbg_timing.after_batch = 4;
    if( gl3->dbg_timing.after_batch > 0 || gl3->build.world.unbaked > 0u ||
        gl3->dbg_timing.kind_n[(unsigned)TORIRSRC_BATCH3D_MODEL_ADD & 63u] > 0 ||
        frame_ms + (double)present_us / 1000.0 >= 16.0 )
    {
        uint64_t other = gl3->dbg_timing.frame_ticks - gl3->dbg_timing.compact_ticks;
        unsigned const named[] = { k_add, k_anim_add, k_begin, k_end, k_clear, k_anim, k_load,
                                   k_unload, k_aunload, k_draw, k_begin3d, k_end3d, k_stage,
                                   k_swap };
        for( unsigned i = 0; i < sizeof(named) / sizeof(named[0]); i++ )
            other -= gl3->dbg_timing.kind_ticks[named[i]];
        fprintf(stderr,
            "gl3_frame_timing: frame=%.0f%s before=%.2f build=%.2f render=%.2f present=%.2f | "
            "compact=%.2f clear=%u/%.2f begin=%u/%.2f add=%u/%.2f(bake %.2f, %u faces) "
            "anim_add=%u/%.2f end=%u/%.2f anim_load=%u/%.2f(scan %.2f bake %.2f, %u poses) "
            "model_load=%u/%.2f unload=%u/%.2f anim_unload=%u/%.2f "
            "draw=%u/%.2f(world %u, lazy %u/%.2f %u faces) begin3d=%.2f "
            "end3d=%.2f(up s %.2f/%.1fMB%s d %.2f/%.1fMB w %.2f/%.1fMB%s ibo %.2f/%u draw %.2f) "
            "other=%.2f record=%.2f left %u stage left %u swap=%u/%.2f "
            "(the bake's own breakdown: BAKE_PROFILING=1, core/trspk_bake_profiling.h)",
            gl3->frame_clock,
            batch_frame ? " BATCH" : "",
            (double)before_us / 1000.0,
            (double)build_us / 1000.0,
            frame_ms,
            (double)present_us / 1000.0,
            (double)gl3->dbg_timing.compact_ticks * ms,
            gl3->dbg_timing.kind_n[k_clear], (double)gl3->dbg_timing.kind_ticks[k_clear] * ms,
            gl3->dbg_timing.kind_n[k_begin], (double)gl3->dbg_timing.kind_ticks[k_begin] * ms,
            gl3->dbg_timing.kind_n[k_add], (double)gl3->dbg_timing.kind_ticks[k_add] * ms,
            (double)gl3->dbg_timing.add_bake_ticks * ms, gl3->dbg_timing.add_faces,
            gl3->dbg_timing.kind_n[k_anim_add], (double)gl3->dbg_timing.kind_ticks[k_anim_add] * ms,
            gl3->dbg_timing.kind_n[k_end], (double)gl3->dbg_timing.kind_ticks[k_end] * ms,
            gl3->dbg_timing.kind_n[k_anim], (double)gl3->dbg_timing.kind_ticks[k_anim] * ms,
            (double)gl3->dbg_timing.anim_scan_ticks * ms,
            (double)gl3->dbg_timing.anim_bake_ticks * ms, gl3->dbg_timing.anim_poses,
            gl3->dbg_timing.kind_n[k_load], (double)gl3->dbg_timing.kind_ticks[k_load] * ms,
            gl3->dbg_timing.kind_n[k_unload], (double)gl3->dbg_timing.kind_ticks[k_unload] * ms,
            gl3->dbg_timing.kind_n[k_aunload], (double)gl3->dbg_timing.kind_ticks[k_aunload] * ms,
            gl3->dbg_timing.kind_n[k_draw], (double)gl3->dbg_timing.kind_ticks[k_draw] * ms,
            gl3->dbg_timing.world_hits,
            gl3->dbg_timing.lazy_bakes,
            (double)gl3->dbg_timing.lazy_bake_ticks * ms, gl3->dbg_timing.lazy_faces,
            (double)gl3->dbg_timing.kind_ticks[k_begin3d] * ms,
            (double)gl3->dbg_timing.kind_ticks[k_end3d] * ms,
            (double)gl3->dbg_timing.upload_ticks[TRSPK_VBO_GROUP_STATIC] * ms,
            (double)gl3->dbg_timing.upload_bytes[TRSPK_VBO_GROUP_STATIC] / 1048576.0,
            gl3->dbg_timing.upload_grew[TRSPK_VBO_GROUP_STATIC] ? " grew" : "",
            (double)gl3->dbg_timing.upload_ticks[TRSPK_VBO_GROUP_DYNAMIC] * ms,
            (double)gl3->dbg_timing.upload_bytes[TRSPK_VBO_GROUP_DYNAMIC] / 1048576.0,
            (double)gl3->dbg_timing.upload_ticks[TRSPK_VBO_GROUP_WORLD] * ms,
            (double)gl3->dbg_timing.upload_bytes[TRSPK_VBO_GROUP_WORLD] / 1048576.0,
            gl3->dbg_timing.upload_grew[TRSPK_VBO_GROUP_WORLD] ? " grew" : "",
            (double)gl3->dbg_timing.ibo_ticks * ms, gl3->dbg_timing.ibo_indices,
            (double)gl3->dbg_timing.draw_ticks * ms,
            (double)other * ms,
            (double)gl3->dbg_timing.record_ticks * ms,
            gl3->build.world.unbaked,
            gl3->build.stage.unbaked,
            gl3->dbg_timing.kind_n[(unsigned)TORIRSRC_BATCH3D_SWAP & 63u],
            (double)gl3->dbg_timing.swap_ticks * ms);
        /* The unnamed kinds that cost anything, by enum value. */
        for( unsigned k = 0; k < 64u; k++ )
        {
            bool is_named = false;
            for( unsigned i = 0; i < sizeof(named) / sizeof(named[0]); i++ )
                is_named = is_named || named[i] == k;
            if( !is_named && (double)gl3->dbg_timing.kind_ticks[k] * ms >= 0.5 )
                fprintf(stderr, " kind%u=%u/%.2f", k, gl3->dbg_timing.kind_n[k],
                    (double)gl3->dbg_timing.kind_ticks[k] * ms);
        }
        fprintf(stderr, "\n");
        if( !batch_frame && gl3->dbg_timing.after_batch > 0 )
            gl3->dbg_timing.after_batch--;
    }
    {
        int const after = gl3->dbg_timing.after_batch;
        memset(&gl3->dbg_timing, 0, sizeof(gl3->dbg_timing));
        gl3->dbg_timing.on = true;
        gl3->dbg_timing.after_batch = after;
    }
}

/* A frame up to its first command: the output rect, the scale FBO, the clear,
 * the static group compacted, and the frame's walk begun. */
void
gl3_frame_begin(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    struct ToriRS_Frame* frame,
    struct GL3FrameState* state)
{
    assert(gl3);
    assert(frame);
    assert(state);

    ToriPlatform_GLContext_MakeCurrent(gl3->window, gl3->gl_context);

    int drawable_w = gl3->width;
    int drawable_h = gl3->height;
    ToriPlatform_GLContext_DrawableSize(gl3->window, &drawable_w, &drawable_h);
    int const full_drawable_w = drawable_w;
    state->full_drawable_w = full_drawable_w;
    state->drawable_h = drawable_h;
    if( gl3->host_right_inset > 0 )
    {
        drawable_w -= gl3->host_right_inset;
        if( drawable_w < 1 )
            drawable_w = 1;
    }

    struct ClientScalePresent present;
    int output_gl_y = 0;
    gl3_client_scale_present(gl3, drawable_w, drawable_h, &present, &output_gl_y);
    state->present = present;
    state->output_gl_y = output_gl_y;
    { static int pw,ph,ox,oy,ow,oh,lw,lh,aw,ah; if(getenv("TORIRS_PROBE") && (pw!=present.render_w||ph!=present.render_h||ox!=present.output.x||oy!=present.output.y||ow!=present.output.w||oh!=present.output.h||lw!=gl3->width||lh!=gl3->height||aw!=drawable_w||ah!=drawable_h)){pw=present.render_w;ph=present.render_h;ox=present.output.x;oy=present.output.y;ow=present.output.w;oh=present.output.h;lw=gl3->width;lh=gl3->height;aw=drawable_w;ah=drawable_h; fprintf(stderr,"PROBE gl3 frame %.0f layout %dx%d area %dx%d -> render %dx%d output %d,%d %dx%d\n",gl3->frame_clock,lw,lh,aw,ah,pw,ph,ox,oy,ow,oh);} }
    /* The pixel limit made the render buffer smaller than the output rect:
     * draw into the scale FBO and blit it up. Otherwise draw in place. */
    bool const use_fbo =
        present.render_w != present.output.w || present.render_h != present.output.h;

    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.125f, 0.141f, 0.157f, 1.0f);
    if( use_fbo )
    {
        gl3_ensure_scale_fbo(gl3, present.render_w, present.render_h);
        glBindFramebuffer(GL_FRAMEBUFFER, gl3->scale_fbo);
        gl3->lb_x = 0;
        gl3->lb_y = 0;
        gl3->lb_w = present.render_w;
        gl3->lb_h = present.render_h;
        glViewport(0, 0, present.render_w, present.render_h);
    }
    else
    {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        gl3->lb_x = present.output.x;
        gl3->lb_y = output_gl_y;
        gl3->lb_w = present.output.w;
        gl3->lb_h = present.output.h;
        glViewport(0, 0, full_drawable_w, drawable_h);
    }
    gl3->frame_used_scale_fbo = use_fbo;
    state->use_fbo = use_fbo;
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    gl3->in3d = false;
    gl3->has_3d = false;
    gl3->frame_clock += 1.0;

    state->t_frame = GL3_TICKS(gl3);
    state->t_render_start = SDL_GetPerformanceCounter();
    gl3_compact_static_group(gl3);
    if( gl3->dbg_timing.on )
        gl3->dbg_timing.compact_ticks += SDL_GetPerformanceCounter() - state->t_frame;

    ToriRS_FrameBegin(frame);
    state->t_command = GL3_TICKS(gl3);
}

/* One command's share of the frame, under TORIRS_GL3_TIMING. */
void
gl3_frame_command_timed(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    struct GL3FrameState* state,
    const struct ToriRS_RenderCommand* command)
{
    if( gl3->dbg_timing.on )
    {
        unsigned const kind = (unsigned)command->kind & 63u;
        uint64_t const t_now = SDL_GetPerformanceCounter();
        gl3->dbg_timing.kind_ticks[kind] += t_now - state->t_command;
        gl3->dbg_timing.kind_n[kind]++;
        state->t_command = t_now;
    }
}

/* The frame's walk ended and the scale FBO blitted to the output rect. */
void
gl3_frame_present(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    struct ToriRS_Frame* frame,
    const struct GL3FrameState* state)
{
    struct ClientScalePresent const present = state->present;
    int const output_gl_y = state->output_gl_y;
    ToriRS_FrameEnd(frame);

    if( state->use_fbo )
    {
        gl3_flush_2d_batch(gl3);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDisable(GL_SCISSOR_TEST);
        glViewport(0, 0, state->full_drawable_w, state->drawable_h);
        glClearColor(0.125f, 0.141f, 0.157f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, gl3->scale_fbo);
        glBlitFramebuffer(
            0,
            0,
            present.render_w,
            present.render_h,
            present.output.x,
            output_gl_y,
            present.output.x + present.output.w,
            output_gl_y + present.output.h,
            GL_COLOR_BUFFER_BIT,
            gl3->client_scale.output_filter == CLIENT_SCALE_FILTER_NEAREST ? GL_NEAREST
                                                                           : GL_LINEAR);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
}

/* The frame's timing and its debug dumps. */
void
gl3_frame_finish(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    const struct GL3FrameState* state)
{
    struct ClientScalePresent const present = state->present;
    bool const use_fbo = state->use_fbo;
    if( gl3->dbg_timing.on )
        gl3->dbg_timing.frame_ticks += SDL_GetPerformanceCounter() - state->t_frame;
    if( getenv("TORIRS_PROBE_DIR") && use_fbo )
    {
        static int probe_last = -1;
        int const f = (int)gl3->frame_clock;
        if( f % 40 == 0 && f != probe_last )
        {
            void bmp_write_file(const char* filename, int* px, int w, int h);
            int const w = present.render_w, h = present.render_h;
            unsigned char* raw = ToriMem_Alloc(ToriMem_Renderer(), (size_t)w * h * 4);
            int* px = ToriMem_Alloc(ToriMem_Renderer(), (size_t)w * h * sizeof(int));
            char path[512];
            probe_last = f;
            glBindFramebuffer(GL_READ_FRAMEBUFFER, gl3->scale_fbo);
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, raw);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            for( int y = 0; y < h; y++ )
                for( int x = 0; x < w; x++ )
                {
                    unsigned char* c = raw + ((size_t)(h - 1 - y) * w + x) * 4;
                    px[y * w + x] = (c[0] << 16) | (c[1] << 8) | c[2];
                }
            snprintf(path, sizeof(path), "%s/gl_%04d.bmp", getenv("TORIRS_PROBE_DIR"), f);
            bmp_write_file(path, px, w, h);
            fprintf(stderr, "PROBE wrote %s layout %dx%d render %dx%d\n", path, gl3->width, gl3->height, w, h);
            ToriMem_Free(ToriMem_Renderer(), raw);
            ToriMem_Free(ToriMem_Renderer(), px);
        }
    }

    /* TORIRS_GL3_READBACK=path dumps one GL frame (after READBACK_FRAME, default 90).
     * The readback itself is ToriPlatformSDL2_Renderer_GL3_ReadPixels, which the app also uses for
     * plugin screenshots -- one path, so a bug in the output-rect arithmetic
     * cannot show up in a debug dump and not in a screenshot.
     *
     * With TORIRS_GL3_READBACK_TO=<frame> the path is a prefix and every
     * TORIRS_GL3_READBACK_EVERY'th frame (default 1) from READBACK_FRAME to
     * that one is written as <path>_<frame>.bmp: consecutive frames are what
     * show a scene swap that drew one frame blank or stale. */
    {
        char const* path = getenv("TORIRS_GL3_READBACK");
        static int done = 0;
        long const want = getenv("TORIRS_GL3_READBACK_FRAME")
                              ? atol(getenv("TORIRS_GL3_READBACK_FRAME"))
                              : 90;
        long const last = getenv("TORIRS_GL3_READBACK_TO")
                              ? atol(getenv("TORIRS_GL3_READBACK_TO"))
                              : -1;
        long const every = getenv("TORIRS_GL3_READBACK_EVERY")
                               ? atol(getenv("TORIRS_GL3_READBACK_EVERY"))
                               : 1;
        long const frame = (long)gl3->frame_clock;
        assert(every > 0);
        if( path && path[0] && !done && frame >= want && (last < 0 || (frame - want) % every == 0) )
        {
            int* top = (int*)ToriMem_Alloc(
                ToriMem_Renderer(), (size_t)gl3->width * (size_t)gl3->height * sizeof(int));
            void bmp_write_file(const char* filename, int* px, int w, int h);
            char name[1024];
            if( last < 0 )
                snprintf(name, sizeof(name), "%s", path);
            else
                snprintf(name, sizeof(name), "%s_%06ld.bmp", path, frame);
            if( last < 0 || frame + every > last )
                done = 1;
            assert(top);
            if( ToriPlatformSDL2_Renderer_GL3_ReadPixels(gl3, top, gl3->width, gl3->height) )
            {
                int resident = 0;
                for( int i = 0; i < (int)gl3->tex_cap; i++ )
                    resident += gl3->tex_resident[i] ? 1 : 0;
                bmp_write_file(name, top, gl3->width, gl3->height);
                fprintf(stderr, "gl3_readback: wrote %s tex_resident=%d\n", name, resident);
            }
            ToriMem_Free(ToriMem_Renderer(), top);
        }
    }
}

void
ToriPlatformSDL2_Renderer_GL3_RenderFrame(struct ToriPlatformSDL2_Renderer_GL3* gl3, struct ToriRS_Frame* frame)
{
    struct GL3FrameState state;
    struct ToriRS_RenderCommand command;
    gl3_frame_begin(gl3, frame, &state);
    while( ToriRS_FrameNextCommand(frame, &command) )
    {
        gl3_dispatch(gl3, &command);
        gl3_frame_command_timed(gl3, &state, &command);
    }
    gl3_frame_present(gl3, frame, &state);
    gl3_world_prefill(gl3, &state, gl3_world_record_bake_os1);
    gl3_frame_finish(gl3, &state);
}

void
ToriPlatformSDL2_Renderer_GL3_DrawChromePixels(
    struct ToriPlatformSDL2_Renderer_GL3* gl3, int const* pixels, int width, int height)
{
    int drawable_w = 0;
    int drawable_h = 0;
    int pane_w;
    float projection[16];
    float const white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

    assert(gl3);
    if( width <= 0 || height <= 0 || gl3->host_right_inset <= 0 )
        return;
    ToriPlatform_GLContext_MakeCurrent(gl3->window, gl3->gl_context);
    ToriPlatform_GLContext_DrawableSize(gl3->window, &drawable_w, &drawable_h);
    if( drawable_w <= 0 || drawable_h <= 0 )
        return;
    pane_w = gl3->host_right_inset;
    if( pane_w > drawable_w )
        pane_w = drawable_w;

    if( !gl3->chrome_texture )
        glGenTextures(1, &gl3->chrome_texture);
    if( !gl3->chrome_texture )
        return;
    glBindTexture(GL_TEXTURE_2D, gl3->chrome_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if( pixels )
    {
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        if( gl3->chrome_texture_w != width || gl3->chrome_texture_h != height )
        {
            glTexImage2D(
                GL_TEXTURE_2D,
                0,
                GL_RGBA8,
                width,
                height,
                0,
                GL_BGRA,
                GL_UNSIGNED_BYTE,
                pixels);
            gl3->chrome_texture_w = width;
            gl3->chrome_texture_h = height;
        }
        else
            glTexSubImage2D(
                GL_TEXTURE_2D,
                0,
                0,
                0,
                width,
                height,
                GL_BGRA,
                GL_UNSIGNED_BYTE,
                pixels);
    }
    if( gl3->chrome_texture_w <= 0 || gl3->chrome_texture_h <= 0 )
    {
        glBindTexture(GL_TEXTURE_2D, 0);
        return;
    }

    /* One retained textured quad after the game. The game renderer already
     * cleared the full drawable and restricted its output rect to the space
     * left of host_right_inset, so this cannot cover a gameframe pixel. */
    gl3_flush_2d_batch(gl3);
    glViewport(drawable_w - pane_w, 0, pane_w, drawable_h);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glUseProgram(gl3->program2d);
    trspk_mat4_ortho2d_top_left(projection, 0.0f, (float)width, (float)height, 0.0f);
    glUniformMatrix4fv(gl3->u2d_projection, 1, GL_FALSE, projection);
    gl3_bind_quad_attribs(gl3);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gl3->chrome_texture);
    glUniform1i(gl3->u2d_texture, 0);
    if( gl3->u2d_text_mode >= 0 )
        glUniform1i(gl3->u2d_text_mode, 0);
    if( gl3->u2d_uv_clamp >= 0 )
        glUniform1i(gl3->u2d_uv_clamp, 0);
    gl3_draw_textured_quad_immediate(
        gl3, 0.0f, 0.0f, (float)width, (float)height, 0.0f, 0.0f, 1.0f, 1.0f,
        white);
    gl3_unbind_attribs(gl3);
    glBindTexture(GL_TEXTURE_2D, 0);
}

/*
 * The frame that is on screen, sampled back onto the canvas grid.
 *
 *   - A frame drawn through the scale FBO is read whole from it; otherwise the
 *     front buffer is read and lb_x/lb_y/lb_w/lb_h is the output rect inside
 *     it (everything outside is bars).
 *   - GL reports rows bottom-up. The client's buffers are top-down, so the
 *     row index is walked backwards -- RuneLite's GpuPlugin.screenshot ends
 *     with the same flip, for the same reason.
 */
bool
ToriPlatformSDL2_Renderer_GL3_ReadPixels(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    int* pixels,
    int width,
    int height)
{
    int fb_w = 0;
    int fb_h = 0;
    int src_x0 = 0;
    int src_y0 = 0;
    int src_w = 0;
    int src_h = 0;
    int* fb;
    float sx;
    float sy;

    assert(gl3);
    assert(pixels);
    assert(width > 0);
    assert(height > 0);

    if( !gl3->window )
        return false;

    if( gl3->frame_used_scale_fbo )
    {
        assert(gl3->scale_fbo);
        fb_w = gl3->scale_fbo_w;
        fb_h = gl3->scale_fbo_h;
        src_w = fb_w;
        src_h = fb_h;
    }
    else
    {
        ToriPlatform_GLContext_DrawableSize(gl3->window, &fb_w, &fb_h);
        if( fb_w <= 0 || fb_h <= 0 )
            return false;
        src_x0 = gl3->lb_x;
        src_y0 = gl3->lb_y;
        src_w = gl3->lb_w;
        src_h = gl3->lb_h;
    }

    fb = (int*)ToriMem_Alloc(ToriMem_Renderer(), (size_t)fb_w * (size_t)fb_h * sizeof(int));
    assert(fb);

    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    if( gl3->frame_used_scale_fbo )
    {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, gl3->scale_fbo);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glReadPixels(0, 0, fb_w, fb_h, TORIRS_GL_READ_FORMAT, GL_UNSIGNED_BYTE, fb);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    }
    else
    {
        /* App_DrawComplete requests the presented frame after the swap. The
         * back buffer is then reusable/undefined and can contain the next
         * clear. */
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glReadBuffer(GL_FRONT);
        glReadPixels(0, 0, fb_w, fb_h, TORIRS_GL_READ_FORMAT, GL_UNSIGNED_BYTE, fb);
    }
    glReadBuffer(GL_BACK);

    sx = (float)src_w / (float)width;
    sy = (float)src_h / (float)height;
    for( int y = 0; y < height; y++ )
    {
        int src_y = src_y0 + (int)((float)(height - 1 - y) * sy);

        if( src_y < 0 )
            src_y = 0;
        if( src_y >= fb_h )
            src_y = fb_h - 1;
        for( int x = 0; x < width; x++ )
        {
            int src_x = src_x0 + (int)((float)x * sx);

            if( src_x < 0 )
                src_x = 0;
            if( src_x >= fb_w )
                src_x = fb_w - 1;
            pixels[y * width + x] = fb[src_y * fb_w + src_x];
        }
    }

    ToriMem_Free(ToriMem_Renderer(), fb);
    return true;
}

#if TORIRS_CLIENT_MONITOR
/* The GL string `name`, cut to `size`; false when no context is current. */
static bool
gl3_monitor_string(
    GLenum name,
    char* out,
    size_t size)
{
    char const* const value = (char const*)glGetString(name);
    size_t len;

    if( !value )
        return false;
    len = strlen(value);
    if( len >= size )
        len = size - 1;
    memcpy(out, value, len);
    out[len] = '\0';
    return true;
}

void
ToriPlatformSDL2_Renderer_GL3_MonitorInfo(
    struct ToriPlatformSDL2_Renderer_GL3* renderer,
    char const** out_gpu,
    char const** out_version,
    uint64_t* out_gpu_bytes)
{
    uint64_t bytes = 0;

    assert(renderer);
    assert(out_gpu);
    assert(out_version);
    assert(out_gpu_bytes);
    if( !renderer->monitor_gpu[0] &&
        gl3_monitor_string(GL_RENDERER, renderer->monitor_gpu, sizeof(renderer->monitor_gpu)) )
        (void)gl3_monitor_string(GL_VERSION, renderer->monitor_version, sizeof(renderer->monitor_version));
    *out_gpu = renderer->monitor_gpu[0] ? renderer->monitor_gpu : NULL;
    *out_version = renderer->monitor_gpu[0] ? renderer->monitor_version : NULL;

    /* The storage this renderer asked GL for, from the capacities it keeps to
     * decide when to grow: each group's vertex buffer, the stage's, the
     * shared index buffer, and the three atlases. */
    for( uint32_t gi = 0; gi < GL3_GROUP_COUNT; gi++ )
    {
        struct GL3ModelGroup const* g = &renderer->groups[gi];
        if( g->vbo_gpu && g->vbo_cpu )
            bytes += (uint64_t)g->gpu_capacity * trspk_vbo_vertex_size(g->vbo_cpu->format);
    }
    if( renderer->stage_group.vbo_gpu && renderer->stage_group.vbo_cpu )
        bytes += (uint64_t)renderer->stage_group.gpu_capacity *
                 trspk_vbo_vertex_size(renderer->stage_group.vbo_cpu->format);
    /* The zones' buffers and the dropped ones kept for reuse. */
    if( renderer->bake.zones )
        bytes += trspk_zone_gpu_bytes(renderer->bake.zones, renderer->vertex_size);
    if( renderer->ebo )
        bytes += (uint64_t)renderer->gpu_ibo_capacity * TORIRS_GL_INDEX_SIZE;
    if( renderer->atlas_texture )
        bytes += (uint64_t)renderer->atlas.width * renderer->atlas.height * 4u;
    if( renderer->sprite_atlas_texture )
        bytes += (uint64_t)renderer->sprite_atlas.width * renderer->sprite_atlas.height * 4u;
    for( int i = 0; i < TRSPK_GL3_FONT_CAP; i++ )
        if( renderer->font_slots[i].texture )
            bytes += (uint64_t)renderer->font_slots[i].atlas_w * (uint64_t)renderer->font_slots[i].atlas_h;
    *out_gpu_bytes = bytes;
}
#endif /* TORIRS_CLIENT_MONITOR */

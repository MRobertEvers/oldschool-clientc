/**
 * The WebGL2 renderer core: the context, the programs, the world texture atlas,
 * every retained CPU/GPU vertex buffer, the per-frame index stream and the
 * command dispatch.
 *
 * What it deliberately does not know is how the world's triangles get ordered.
 * It does not know it in the strong sense: there is no test anywhere in this
 * file for which of the two world paths is running. Each is a WHOLE renderer
 * that composes the toolkit below, and they share nothing with each other:
 *
 *   platform_web_renderer_webgl2_painter.c   painter's algorithm
 *   platform_web_renderer_webgl2_zbuffer.c   hardware depth test
 *
 * The caller picks one by calling its Init, and keeps calling that one's
 * Execute, DrawBootBar and RenderFrame. ::zbuffer is the depth renderer's
 * own state, not a selector anything reads.
 * See 3rd/trspk/es3/es3_core.h for the contract and for what the
 * WebGL2 ceiling turned into here.
 *
 * The retained model is the D3D9 renderer's, kept on purpose (see
 * platform_win32_renderer_d3d9_core.c): two arena groups (STATIC, retained
 * across frames; DYNAMIC, refilled every frame for actors), plus the scene
 * build in one Batch32 buffer that nothing but the next build touches -- the
 * GL3 renderer's three pools (platform_sdl2_renderer_gl3.c).
 */

#include "telemetry/telemetry.h"
#include "render/trspk_bake_telemetry.h"
/* A line of telemetry's rebuild_timing source, in a rebuild_log block (the
 * es3_report_line form, through the module). */
#define es3_telem_line(fmt, ...) TORI_TELEM_LINE(REBUILD_TIMING, fmt "\n", __VA_ARGS__)
#include "es3/es3_core.h"
#include "perf/client_monitor.h"

#include "core/trspk_math.h"
#include "engine/boot_bar.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "painters/painters.h"
#include "platform/platform_window.h"
#include "torirs_env.h"
#include "platform/platform_web_renderer_webgl2_placement.h"
#include "platform/platform_web_telemetry.h"
#include "es3/es3_shaders.h"
#include "toridraw.h"
#include "toridraw_element_id.h"
#include "toridraw_math.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- this family's specialisations ------------------------------------------------ */

/*
 * WEB (wasm). The counterparts of the opengles3 renderer's two specialisations.
 * Portable C only: nothing here may assume armv7, and the packed word encoder
 * written for that device is not referenced at all.
 */

void
es3_apply_animation(struct TRSPK_Renderer_ES3* renderer, const struct ToriRS_RenderCommand_Model* command)
{
    assert(renderer);
    assert(command);
    /* Re-applied every frame: the resolved path's saving is a phone's to take,
     * and the pose table it leans on is not what is under pressure here. */
    ToriDraw_SceneElementApplyAnimation(
        renderer->scene, command->element_id, command->anim_index == 0, command->anim_frame);
}

/** Always declines: this renderer has no packed encoder. */
static bool
es3_bake_ordered_fast(
    struct TRSPK_VBO* vbo,
    uint32_t vertex_base,
    const struct ToriDraw_Model* full_model,
    const int* face_order,
    uint32_t written_count,
    const float* world_xyz,
    bool ordered_painter)
{
    (void)vbo; (void)vertex_base; (void)full_model; (void)face_order;
    (void)written_count; (void)world_xyz; (void)ordered_painter;
    return false;
}


#include "platform/platform_gl_world_hold.u.h"

#if defined(TORIRS_BAKE_CHAIN_CAPTURE)
#include "es3/es3_bake_capture.u.c"
#elif defined(TORIRS_BAKE_VERIFY)
#include "../../tools/perf/bake_chain_format.h"
#endif

#if defined(TORIRS_PLACEMENT_CAPTURE)
#include "es3/es3_placement_capture.u.c"
#endif


#if defined(TORIRS_MODEL_CHAIN_CAPTURE)
#include "es3/es3_chain_capture.u.c"
#endif

_Static_assert(
    ES3_ATLAS_COLS* TRSPK_ATLAS_TILE == ES3_ATLAS_DIM,
    "the atlas grid must tile the atlas exactly");
_Static_assert(
    ES3_ATLAS_COLS* ES3_ATLAS_COLS == ES3_ATLAS_SLOTS,
    "the slot count is the grid squared");
_Static_assert(
    sizeof(struct TRSPK_VertexGLES2V16) == 16u,
    "the world vertex layout is what the attribute pointers describe");
/* The painter's and depth renderer's 16-byte vertex is specified by the
 * Post-TFA common vertex's attribute pointers (es3_specify_world_layout_os1):
 * the two are the same bytes, only the fourth int16 means something else. */
_Static_assert(
    sizeof(struct TRSPK_VertexGLES2V16) == sizeof(struct TRSPK_VertexES3Os241Tfa), "the 16-byte vertices: one stride");
_Static_assert(offsetof(struct TRSPK_VertexGLES2V16, position) == offsetof(struct TRSPK_VertexES3Os241Tfa, position),
    "the 16-byte vertices: x y z at one offset");
_Static_assert(offsetof(struct TRSPK_VertexGLES2V16, tile) == offsetof(struct TRSPK_VertexES3Os241Tfa, position[3]),
    "the 16-byte vertices: the tile is the fourth short of the position attribute");
_Static_assert(offsetof(struct TRSPK_VertexGLES2V16, rgba) == offsetof(struct TRSPK_VertexES3Os241Tfa, rgba),
    "the 16-byte vertices: the colour at one offset");
_Static_assert(offsetof(struct TRSPK_VertexGLES2V16, texcoord) == offsetof(struct TRSPK_VertexES3Os241Tfa, texcoord),
    "the 16-byte vertices: the texcoord at one offset");
_Static_assert(ES3_ATLAS_SLOTS <= 256u, "an atlas tile fits the 16-byte vertex's tile byte");
_Static_assert(
    sizeof(struct TRSPK_VertexES3Os235Sailing) == 32u,
    "the Sailing OSRS world vertex layout is what the attribute pointers describe");
_Static_assert(
    sizeof(struct TRSPK_VertexES3Os241Tfa) == 16u,
    "the Post-TFA OSRS common vertex layout is what the attribute pointers describe");
_Static_assert(
    sizeof(struct TRSPK_VertexES3Os241TfaProjector) == 32u,
    "the Post-TFA OSRS projector vertex layout is what the attribute pointers describe");
_Static_assert(
    sizeof(struct ES3VertexUI) == 28u,
    "the UI vertex layout is what the attribute pointers describe");
_Static_assert(
    sizeof(struct ES3VertexRotmask) == 32u,
    "the rotmask vertex layout is what the attribute pointers describe");
_Static_assert(
    ES3_ATTRIB_TEXINFO == ES3_ATTRIB_MASK_TEXCOORD,
    "the fourth attribute slot is shared: world texinfo or rotmask mask uv");

enum ES3StreamLayout
{
    ES3_STREAM_NONE = 0,
    ES3_STREAM_WORLD = 1,
    ES3_STREAM_UI = 2,
    ES3_STREAM_ROTMASK = 3,
};


/* ---- cached GL state ------------------------------------------------------ */

void
es3_set_blend(
    struct TRSPK_Renderer_ES3* renderer,
    bool enabled)
{
    assert(renderer);
    if( renderer->blend_on == enabled )
        return;
    if( enabled )
        glEnable(GL_BLEND);
    else
        glDisable(GL_BLEND);
    renderer->blend_on = enabled;
}

void
es3_set_depth(
    struct TRSPK_Renderer_ES3* renderer,
    bool test,
    bool write)
{
    assert(renderer);
    if( renderer->depth_test_on != test )
    {
        if( test )
            glEnable(GL_DEPTH_TEST);
        else
            glDisable(GL_DEPTH_TEST);
        renderer->depth_test_on = test;
    }
    if( renderer->depth_write_on != write )
    {
        glDepthMask(write ? GL_TRUE : GL_FALSE);
        renderer->depth_write_on = write;
    }
}

void
es3_set_cull(
    struct TRSPK_Renderer_ES3* renderer,
    bool enabled)
{
    assert(renderer);
    if( renderer->cull_on == enabled )
        return;
    if( enabled )
        glEnable(GL_CULL_FACE);
    else
        glDisable(GL_CULL_FACE);
    renderer->cull_on = enabled;
}

void
es3_set_scissor(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ES3Rect* rect)
{
    assert(renderer);
    if( !rect )
    {
        if( renderer->scissor_on )
        {
            glDisable(GL_SCISSOR_TEST);
            renderer->scissor_on = false;
        }
        return;
    }
    if( !renderer->scissor_on )
    {
        glEnable(GL_SCISSOR_TEST);
        renderer->scissor_on = true;
    }
    if( memcmp(&renderer->scissor_rect, rect, sizeof(*rect)) != 0 )
    {
        glScissor(rect->x, rect->y, rect->width, rect->height);
        renderer->scissor_rect = *rect;
    }
}

void
es3_bind_texture0(
    struct TRSPK_Renderer_ES3* renderer,
    GLuint texture)
{
    assert(renderer);
    if( renderer->bound_texture0 == texture )
        return;
    glBindTexture(GL_TEXTURE_2D, texture);
    renderer->bound_texture0 = texture;
}

/*
 * Warm the per-element lines the painter dispatch reads for the commands
 * behind this one, one line class per step so each step reads only what
 * the step before it fetched: the pose table's element row at +3, its
 * track's vertex-base array at +2, and the static batch's entry (the
 * chunk, offset and vertex count) at +1. The frame's emit loop resolves
 * the element ids three commands ahead for its own prefetches; this is the
 * renderer's half of the same pipeline. Measured before it existed: the
 * batch entry read alone was 39% of es3_dispatch.
 */
void
es3_prefetch_ahead_ids(
    struct TRSPK_Renderer_ES3* renderer,
    int id_plus1,
    int id_plus2,
    int id_plus3)
{
#if defined(TORIRS_PLACEMENT_CAPTURE)
    es3_placement_prefetch_record(renderer, id_plus1, id_plus2, id_plus3);
#endif
    es3_static_prefetch_ids(renderer, id_plus1, id_plus2, id_plus3);
}

void
es3_prefetch_ahead(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_Frame* frame)
{
    assert(renderer);
    assert(frame);
    if( !renderer->build.world.drawable || !renderer->has_3d )
        return;
    es3_prefetch_ahead_ids(
        renderer,
        ToriRS_FrameLookaheadElementId(frame, 1),
        ToriRS_FrameLookaheadElementId(frame, 2),
        ToriRS_FrameLookaheadElementId(frame, 3));
}

void
es3_bind_texture1(
    struct TRSPK_Renderer_ES3* renderer,
    GLuint texture)
{
    assert(renderer);
    if( renderer->bound_texture1 == texture )
        return;
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, texture);
    glActiveTexture(GL_TEXTURE0);
    renderer->bound_texture1 = texture;
}

void
es3_use_program(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ES3Program* program)
{
    assert(renderer);
    assert(program);
    if( renderer->current_program == program )
        return;
    glUseProgram(program->id);
    renderer->current_program = program;
}

void
es3_bind_array_buffer(
    struct TRSPK_Renderer_ES3* renderer,
    GLuint buffer)
{
    if( renderer->bound_array_buffer == buffer )
        return;
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    renderer->bound_array_buffer = buffer;
}

/* Put GL into a known state and make the cache agree with it. Every frame
 * starts here: the context is shared with nothing, but the cost is a dozen
 * calls and it makes a stale cache impossible rather than unlikely. */
void
es3_blend_func_default(void)
{
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

void
es3_state_reset(struct TRSPK_Renderer_ES3* renderer)
{
    glDisable(GL_BLEND);
    es3_blend_func_default();
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DITHER);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);
    glUseProgram(0);
    renderer->blend_on = false;
    renderer->depth_test_on = false;
    renderer->depth_write_on = true;
    renderer->cull_on = false;
    renderer->scissor_on = false;
    memset(&renderer->scissor_rect, 0, sizeof(renderer->scissor_rect));
    renderer->bound_texture0 = 0u;
    renderer->bound_texture1 = 0u;
    renderer->bound_array_buffer = 0u;
    renderer->vao_bound = 0u;
    renderer->current_program = NULL;
    renderer->stream_buffer = 0u;
    renderer->stream_byte_offset = 0u;
    renderer->stream_layout = ES3_STREAM_NONE;
}

/* ---- programs --------------------------------------------------------------- */

/*
 * What this renderer calls itself, for every line the core logs.
 *
 * "WebGL2" in a browser, "GLES3" on a phone -- the lane decides, because the
 * core is neither. A file static for the same reason the ES2 core's is: the
 * places that log a shader or link failure have no renderer in scope, main.c
 * starts at most one GPU renderer at a time, and the value is the lane's,
 * fixed for the build. TRSPK_Renderer_ES3_New sets it.
 */
static char const* g_es3_name = "ES3";

char const*
es3_log_name(void)
{
    return g_es3_name;
}

bool
es3_check_error(const char* where)
{
    GLenum error = glGetError();
    if( error == GL_NO_ERROR )
        return true;
    TORIRS_ERR("%s: %s: glGetError 0x%x\n", g_es3_name, where, (unsigned)error);
    return false;
}

static GLuint
es3_compile_shader(
    GLenum type,
    const char* source)
{
    GLuint shader = glCreateShader(type);
    GLint ok = 0;
    if( shader == 0u )
    {
        TORIRS_ERR("%s: glCreateShader failed\n", g_es3_name);
        return 0u;
    }
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if( !ok )
    {
        char log[1024];
        glGetShaderInfoLog(shader, (GLsizei)sizeof(log), NULL, log);
        TORIRS_ERR("%s: shader compile failed: %s\n", g_es3_name, log);
        glDeleteShader(shader);
        return 0u;
    }
    return shader;
}

static bool
es3_link_program(
    struct ES3Program* program,
    const char* vertex_source,
    const char* fragment_source,
    const char* label)
{
    GLuint vertex_shader = es3_compile_shader(GL_VERTEX_SHADER, vertex_source);
    GLuint fragment_shader = es3_compile_shader(GL_FRAGMENT_SHADER, fragment_source);
    GLint ok = 0;

    memset(program, 0, sizeof(*program));
    if( vertex_shader == 0u || fragment_shader == 0u )
    {
        if( vertex_shader )
            glDeleteShader(vertex_shader);
        if( fragment_shader )
            glDeleteShader(fragment_shader);
        TORIRS_ERR("%s: %s: shaders did not compile\n", g_es3_name, label);
        return false;
    }
    program->id = glCreateProgram();
    if( program->id == 0u )
    {
        glDeleteShader(vertex_shader);
        glDeleteShader(fragment_shader);
        TORIRS_ERR("%s: %s: glCreateProgram failed\n", g_es3_name, label);
        return false;
    }
    glAttachShader(program->id, vertex_shader);
    glAttachShader(program->id, fragment_shader);
    /* No glBindAttribLocation: every shader here declares its own
     * `layout(location = N) in`, which is the ES 3.00 way and removes the
     * chance of the C side and the shader disagreeing about a slot. The
     * two flags the ES2 renderer needed for this are gone with it. */
    glLinkProgram(program->id);
    glDeleteShader(vertex_shader);
    glDeleteShader(fragment_shader);
    glGetProgramiv(program->id, GL_LINK_STATUS, &ok);
    if( !ok )
    {
        char log[1024];
        glGetProgramInfoLog(program->id, (GLsizei)sizeof(log), NULL, log);
        TORIRS_ERR("%s: %s: link failed: %s\n", g_es3_name, label, log);
        glDeleteProgram(program->id);
        program->id = 0u;
        return false;
    }
    program->u_matrix = glGetUniformLocation(program->id, "u_matrix");
    program->u_texture = glGetUniformLocation(program->id, "s_texture");
    program->u_mask = glGetUniformLocation(program->id, "s_mask");
    program->u_mask_invert = glGetUniformLocation(program->id, "u_mask_invert");
    /* A world program reads its matrix and clock from the shared block
     * rather than from uniforms of its own; point its block at the binding
     * the pass uploads to. The 2D programs have no block and skip this. */
    program->world_block = glGetUniformBlockIndex(program->id, "WorldBlock");
    if( program->world_block != GL_INVALID_INDEX )
        glUniformBlockBinding(program->id, program->world_block, ES3_WORLD_BLOCK_BINDING);
    /* Sampler bindings never change: unit 0 is the texture, unit 1 the mask. */
    glUseProgram(program->id);
    if( program->u_texture >= 0 )
        glUniform1i(program->u_texture, 0);
    if( program->u_mask >= 0 )
        glUniform1i(program->u_mask, 1);
    glUseProgram(0);
    return es3_check_error(label);
}

static void
es3_delete_program(struct ES3Program* program)
{
    if( program->id )
        glDeleteProgram(program->id);
    memset(program, 0, sizeof(*program));
}

/* The interface layer's composite: the present's vertex shader, and the
 * two uniforms ES3Program has no field for. */
static bool
es3_link_ui_composite_program(struct TRSPK_Renderer_ES3* renderer)
{
    if( !es3_link_program(
            &renderer->program_ui_composite,
            es3_present_vertex_shader,
            es3_ui_composite_fragment_shader,
            "ui composite") )
        return false;
    renderer->ui_composite_u_size =
        glGetUniformLocation(renderer->program_ui_composite.id, "u_size");
    renderer->ui_composite_u_filter =
        glGetUniformLocation(renderer->program_ui_composite.id, "u_filter");
    return true;
}

const struct ES3WorldShaders es3_world_shaders_os1 = {
    es3_world_vertex_shader,
    es3_world_plain_fragment_shader,
    es3_world_cutout_fragment_shader,
    es3_world_fast_plain_fragment_shader,
    es3_world_fast_cutout_fragment_shader,
};

/* Sailing OSRS's vertex stage keys depth the client's way; its fragment
 * stages are os1's. */
const struct ES3WorldShaders es3_world_shaders_os235sailing = {
    es3_world_os235sailing_vertex_shader,
    es3_world_plain_fragment_shader,
    es3_world_cutout_fragment_shader,
    es3_world_fast_plain_fragment_shader,
    es3_world_fast_cutout_fragment_shader,
};

/* Post-TFA OSRS's stages also find the texel along the eye ray. */
const struct ES3WorldShaders es3_world_shaders_os241tfa = {
    es3_world_os241tfa_vertex_shader,
    es3_world_os241tfa_plain_fragment_shader,
    es3_world_os241tfa_cutout_fragment_shader,
    es3_world_os241tfa_fast_plain_fragment_shader,
    es3_world_os241tfa_fast_cutout_fragment_shader,
};

void
es3_set_world_shaders(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ES3WorldShaders* shaders)
{
    assert(renderer);
    assert(shaders);
    renderer->world_shaders = shaders;
}

static bool
es3_create_programs(struct TRSPK_Renderer_ES3* renderer)
{
    const struct ES3WorldShaders* const world = renderer->world_shaders;

    /* The renderer named its world programs before init. */
    assert(world);
    /* Fresh program objects hold no uniform values yet. */
    renderer->ui_projection_pushed = false;
    renderer->rotmask_projection_pushed = false;
    return es3_link_program(
               &renderer->program_world_plain,
               world->vertex,
               world->plain,
               "world (plain)") &&
           es3_link_program(
               &renderer->program_world_cutout,
               world->vertex,
               world->cutout,
               "world (cutout)") &&
           es3_link_program(
               &renderer->program_world_fast_plain,
               world->vertex,
               world->fast_plain,
               "world fast plain") &&
           es3_link_program(
               &renderer->program_world_fast_cutout,
               world->vertex,
               world->fast_cutout,
               "world fast cutout") &&
           es3_link_program(
               &renderer->program_ui,
               es3_ui_vertex_shader,
               es3_ui_fragment_shader,
               "ui") &&
           es3_link_program(
               &renderer->program_rotmask,
               es3_rotmask_vertex_shader,
               es3_rotmask_fragment_shader,
               "rotmask") &&
           es3_link_program(
               &renderer->program_present,
               es3_present_vertex_shader,
               es3_present_fragment_shader,
               "present") &&
           es3_link_ui_composite_program(renderer);
}

/* ---- letterbox and rectangles ---------------------------------------------- */

/* The output rect, the render target and the letterbox inside it.
 * `allow_offscreen` false draws direct even when the render size differs
 * (the boot bar, which has no frame end to present from). */
void
es3_update_letterbox(
    struct TRSPK_Renderer_ES3* renderer,
    bool allow_offscreen)
{
    struct ClientScalePresent present;
    if( renderer->width <= 0 || renderer->height <= 0 || renderer->drawable_width <= 0 ||
        renderer->drawable_height <= 0 )
    {
        renderer->letterbox_x = 0;
        renderer->letterbox_y = 0;
        renderer->letterbox_top = 0;
        renderer->letterbox_width = 0;
        renderer->letterbox_height = 0;
        renderer->output_x = 0;
        renderer->output_y = 0;
        renderer->output_width = 0;
        renderer->output_height = 0;
        renderer->target_width = renderer->drawable_width;
        renderer->target_height = renderer->drawable_height;
        renderer->target_offscreen = false;
        return;
    }
    ClientScale_Present(
        &renderer->client_scale,
        renderer->width,
        renderer->height,
        renderer->drawable_width,
        renderer->drawable_height,
        &present);
    renderer->output_x = present.output.x;
    /* Top-left origin -> GL's bottom-left. */
    renderer->output_y = renderer->drawable_height - present.output.y - present.output.h;
    renderer->output_width = present.output.w;
    renderer->output_height = present.output.h;
    renderer->target_offscreen = allow_offscreen && (present.render_w != present.output.w ||
                                                     present.render_h != present.output.h);
    if( renderer->target_offscreen )
    {
        renderer->target_width = present.render_w;
        renderer->target_height = present.render_h;
        renderer->letterbox_x = 0;
        renderer->letterbox_y = 0;
        renderer->letterbox_top = 0;
        renderer->letterbox_width = present.render_w;
        renderer->letterbox_height = present.render_h;
    }
    else
    {
        renderer->target_width = renderer->drawable_width;
        renderer->target_height = renderer->drawable_height;
        renderer->letterbox_x = renderer->output_x;
        renderer->letterbox_y = renderer->output_y;
        renderer->letterbox_top = present.output.y;
        renderer->letterbox_width = renderer->output_width;
        renderer->letterbox_height = renderer->output_height;
    }
    trspk_mat4_ortho2d_top_left(
        renderer->projection_2d, 0.0f, (float)renderer->width, (float)renderer->height, 0.0f);
    /* The 2D programs hold the previous matrix until it is pushed again. */
    renderer->ui_projection_pushed = false;
    renderer->rotmask_projection_pushed = false;
}

/* Logical (canvas, y down) -> framebuffer (y up), rounding OUTWARD the way
 * the D3D9 lane does so a fractional scale never clips a pixel row the
 * software lane would have drawn. */
bool
es3_scissor_rect(
    const struct TRSPK_Renderer_ES3* renderer,
    int logical_x,
    int logical_y,
    int logical_width,
    int logical_height,
    struct ES3Rect* out)
{
    int x0;
    int y0;
    int x1;
    int y1;
    int left;
    int top;
    int right;
    int bottom;

    assert(renderer);
    assert(out);
    if( logical_width <= 0 || logical_height <= 0 || renderer->width <= 0 ||
        renderer->height <= 0 || renderer->letterbox_width <= 0 || renderer->letterbox_height <= 0 )
        return false;
    x0 = es3_clampi(logical_x, 0, renderer->width);
    y0 = es3_clampi(logical_y, 0, renderer->height);
    x1 = es3_clampi(logical_x + logical_width, 0, renderer->width);
    y1 = es3_clampi(logical_y + logical_height, 0, renderer->height);
    if( x1 <= x0 || y1 <= y0 )
        return false;
    left = renderer->letterbox_x + (int)((int64_t)x0 * renderer->letterbox_width / renderer->width);
    top = renderer->letterbox_top +
          (int)((int64_t)y0 * renderer->letterbox_height / renderer->height);
    right =
        renderer->letterbox_x +
        (int)(((int64_t)x1 * renderer->letterbox_width + renderer->width - 1) / renderer->width);
    bottom =
        renderer->letterbox_top +
        (int)(((int64_t)y1 * renderer->letterbox_height + renderer->height - 1) / renderer->height);
    left = es3_clampi(left, 0, renderer->target_width);
    right = es3_clampi(right, left, renderer->target_width);
    top = es3_clampi(top, 0, renderer->target_height);
    bottom = es3_clampi(bottom, top, renderer->target_height);
    if( right <= left || bottom <= top )
        return false;
    out->x = left;
    out->width = right - left;
    /* GL's origin is the bottom-left corner of the target. */
    out->y = renderer->target_height - bottom;
    out->height = bottom - top;
    return true;
}

/* ---- the world texture atlas ---------------------------------------------- */

static void
es3_decode_texture_rgba(
    const struct ToriDraw_Texture* texture,
    uint32_t tile_size,
    uint8_t* rgba)
{
    uint32_t y;
    assert(texture);
    assert(rgba);
    memset(rgba, 0, (size_t)tile_size * tile_size * 4u);
    if( !texture->texels || texture->width <= 0 || texture->height <= 0 )
        return;
    for( y = 0u; y < tile_size; y++ )
    {
        uint32_t source_y = y * (uint32_t)texture->height / tile_size;
        uint32_t x;
        for( x = 0u; x < tile_size; x++ )
        {
            uint32_t source_x = x * (uint32_t)texture->width / tile_size;
            uint32_t source =
                (uint32_t)texture->texels[source_y * (uint32_t)texture->width + source_x];
            uint8_t* out = rgba + ((size_t)y * tile_size + x) * 4u;
            out[0] = (uint8_t)((source >> 16) & 0xffu);
            out[1] = (uint8_t)((source >> 8) & 0xffu);
            out[2] = (uint8_t)(source & 0xffu);
            out[3] = (uint8_t)((texture->opaque || source != 0u) ? 255u : 0u);
        }
    }
}

void
es3_reserve_upload_stage(
    struct TRSPK_Renderer_ES3* renderer,
    size_t needed)
{
    size_t capacity;
    uint8_t* grown;
    assert(renderer);
    if( needed <= renderer->upload_stage_capacity )
        return;
    capacity = renderer->upload_stage_capacity ? renderer->upload_stage_capacity : 65536u;
    while( capacity < needed )
        capacity *= 2u;
    grown = (uint8_t*)ToriMem_Realloc(ToriMem_Renderer(), renderer->upload_stage, capacity);
    assert(grown);
    renderer->upload_stage = grown;
    renderer->upload_stage_capacity = capacity;
}

/*
 * Push the changed rectangle of a CPU atlas to its GL texture.
 *
 * Only the merged dirty rectangle goes up, and it goes up IN PLACE:
 * GL_UNPACK_ROW_LENGTH tells GL how wide the source buffer really is, so a
 * sub-rectangle of the CPU atlas is handed to glTexSubImage2D where it lies.
 * The ES2 renderer has to pack those rows into a tight staging buffer first
 * -- a full copy of every dirty rectangle, every time one moves -- because
 * GL_UNPACK_ROW_LENGTH is GLES3 and above. The first upload allocates the
 * texture from the whole CPU atlas, with a sized internal format.
 *
 * And then the CPU atlas goes (trspk_atlas_release_pixels): every later tile
 * is written straight to the texture (es3_atlas_write). Kept, the two
 * atlases' copies were 32 MB of the game thread's heap, there only to be
 * uploaded from, or to restore a lost context from -- which a browser tab
 * never does: the page replaces a renderer whose context is lost
 * (src/web/torirs_host.js, rendererMemory) and the new one builds its own
 * (logs/taskq/heap512).
 */
static bool
es3_upload_atlas_texture(
    struct TRSPK_Renderer_ES3* renderer,
    struct TRSPK_Atlas* atlas,
    GLuint texture,
    bool* allocated,
    GLenum filter)
{
    struct TRSPK_AtlasDirtyRect dirty;

    assert(renderer);
    assert(atlas);
    assert(allocated);
    if( !trspk_atlas_is_initialized(atlas) || texture == 0u )
        return false;
    if( !atlas->pixels )
        /* Released after the first upload: there is nothing to push, and a
         * texture lost since cannot be rebuilt from here. */
        return *allocated;
    es3_bind_texture0(renderer, texture);
    if( !*allocated )
    {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (GLint)filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (GLint)filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(
            GL_TEXTURE_2D,
            0,
            GL_RGBA8,
            (GLsizei)atlas->width,
            (GLsizei)atlas->height,
            0,
            GL_RGBA,
            GL_UNSIGNED_BYTE,
            atlas->pixels);
        *allocated = true;
        trspk_atlas_release_pixels(atlas);
        return true;
    }
    if( !trspk_atlas_get_dirty_rect(atlas, &dirty) || dirty.w == 0u || dirty.h == 0u )
    {
        trspk_atlas_clear_dirty(atlas);
        return true;
    }
    /* The atlas stride is in bytes and always a whole number of RGBA texels
     * (trspk_atlas allocates width * 4), which is what GL_UNPACK_ROW_LENGTH
     * counts in. */
    assert(atlas->stride % 4u == 0u);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, (GLint)(atlas->stride / 4u));
    glTexSubImage2D(
        GL_TEXTURE_2D,
        0,
        (GLint)dirty.x,
        (GLint)dirty.y,
        (GLsizei)dirty.w,
        (GLsizei)dirty.h,
        GL_RGBA,
        GL_UNSIGNED_BYTE,
        atlas->pixels + (size_t)dirty.y * atlas->stride + (size_t)dirty.x * 4u);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    trspk_atlas_clear_dirty(atlas);
    return true;
}

bool
es3_upload_atlas(struct TRSPK_Renderer_ES3* renderer)
{
    assert(renderer);
    if( !renderer->gl_context )
        return false;
    if( !trspk_atlas_is_dirty(&renderer->atlas) && renderer->atlas_texture_allocated )
        return true;
    if( !es3_upload_atlas_texture(
            renderer,
            &renderer->atlas,
            renderer->atlas_texture,
            &renderer->atlas_texture_allocated,
            GL_NEAREST) )
        return false;
    return true;
}

/*
 * Write one RGBA rectangle into an atlas: into its CPU copy while it has one
 * (the next es3_upload_atlas_texture takes it up), else straight into its
 * texture. False when neither can take it now (no GL context): the caller
 * leaves the tile not resident and asks again.
 */
bool
es3_atlas_write(
    struct TRSPK_Renderer_ES3* renderer,
    struct TRSPK_Atlas* atlas,
    GLuint texture,
    uint32_t x,
    uint32_t y,
    uint32_t w,
    uint32_t h,
    const uint8_t* rgba,
    uint32_t stride_bytes)
{
    assert(renderer);
    assert(atlas);
    assert(rgba);
    assert(stride_bytes % 4u == 0u);
    if( atlas->pixels )
        return trspk_atlas_update_rect(atlas, x, y, rgba, stride_bytes, w, h);
    if( !renderer->gl_context || texture == 0u )
        return false;
    es3_bind_texture0(renderer, texture);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, (GLint)(stride_bytes / 4u));
    glTexSubImage2D(GL_TEXTURE_2D, 0, (GLint)x, (GLint)y, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    return true;
}

/** The UI atlas upload lives with the UI, but shares the in-place path. */
bool
es3_upload_ui_atlas_texture(
    struct TRSPK_Renderer_ES3* renderer);
bool
es3_upload_ui_atlas_texture(
    struct TRSPK_Renderer_ES3* renderer)
{
    assert(renderer);
    return es3_upload_atlas_texture(
        renderer,
        &renderer->ui_sprite_atlas,
        renderer->ui_sprite_atlas_texture,
        &renderer->ui_sprite_atlas_allocated,
        GL_NEAREST);
}

int
es3_texture_slot(
    struct TRSPK_Renderer_ES3* renderer,
    int tex_id)
{
    int slot;
    assert(renderer);
    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY )
        return -1;
    slot = renderer->tex_slot_of_id[tex_id];
    if( slot >= 0 )
        return slot;
    if( renderer->tex_slot_next >= ES3_ATLAS_SLOTS )
    {
        static bool warned;
        if( !warned )
        {
            TORIRS_LOG("%s: the 2048x2048 world texture atlas is full\n", g_es3_name);
            warned = true;
        }
        return -1;
    }
    slot = (int)renderer->tex_slot_next++;
    renderer->tex_slot_of_id[tex_id] = slot;
    return slot;
}

/* The scroll a texture's faces carry, as the two biased bytes the vertex
 * stores. D3D9's texture-matrix signs: DOWN samples from the negative
 * direction, UP from the positive one. */
static void
es3_texture_anim_bytes(
    const struct ToriDraw_Texture* texture,
    uint8_t* out_anim_u,
    uint8_t* out_anim_v)
{
    int speed;
    int anim_u = 0;
    int anim_v = 0;
    *out_anim_u = TRSPK_VERTEX_GLES2_ANIM_STILL;
    *out_anim_v = TRSPK_VERTEX_GLES2_ANIM_STILL;
    assert(texture);
    speed = es3_clampi(texture->animation_speed, -127, 127);
    switch( texture->animation_direction )
    {
    case TORIDRAW_TEXANIM_DIRECTION_U_DOWN:
        anim_u = -speed;
        break;
    case TORIDRAW_TEXANIM_DIRECTION_U_UP:
        anim_u = speed;
        break;
    case TORIDRAW_TEXANIM_DIRECTION_V_DOWN:
        anim_v = -speed;
        break;
    case TORIDRAW_TEXANIM_DIRECTION_V_UP:
        anim_v = speed;
        break;
    default:
        break;
    }
    *out_anim_u = (uint8_t)(TRSPK_VERTEX_GLES2_ANIM_STILL + anim_u);
    *out_anim_v = (uint8_t)(TRSPK_VERTEX_GLES2_ANIM_STILL + anim_v);
}

static struct ToriDraw_Texture*
es3_scene_texture(
    struct TRSPK_Renderer_ES3* renderer,
    int tex_id)
{
    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY || !renderer->scene )
        return NULL;
    return ToriDraw_TextureMapGet(&ToriDraw_SceneTexState(renderer->scene)->texture_map, tex_id);
}

/* A texture's scroll, known now (its texels landed): its tile's entry in the
 * scroll table. No baked vertex is touched (es3_core.h, tile_anim). */
static void
es3_refresh_texture_animation(
    struct TRSPK_Renderer_ES3* renderer,
    int tex_id)
{
    uint8_t anim_u;
    uint8_t anim_v;
    int slot;
    assert(renderer);
    assert(tex_id >= 0);
    assert(tex_id < TORIDRAW_TEXTURE_ID_CAPACITY);
    slot = renderer->tex_slot_of_id[tex_id];
    if( slot < 0 )
        return;
    es3_texture_anim_bytes(es3_scene_texture(renderer, tex_id), &anim_u, &anim_v);
    renderer->tile_anim[slot] = (uint16_t)(anim_u | ((uint16_t)anim_v << 8));
}

bool
es3_load_texture_object(
    struct TRSPK_Renderer_ES3* renderer,
    int tex_id,
    const struct ToriDraw_Texture* texture)
{
    static uint8_t rgba[TRSPK_ATLAS_TILE * TRSPK_ATLAS_TILE * 4u];
    int slot;
    assert(renderer);
    assert(texture);
    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY || !texture->texels )
        return false;
    slot = es3_texture_slot(renderer, tex_id);
    if( slot < 0 )
        return false;
    es3_decode_texture_rgba(texture, TRSPK_ATLAS_TILE, rgba);
    {
        struct TRSPK_AtlasTile tile;
        if( !trspk_atlas_grid_tile_for_slot(&renderer->atlas, (uint32_t)slot, &tile) )
            return false;
        if( !es3_atlas_write(
                renderer,
                &renderer->atlas,
                renderer->atlas_texture,
                tile.x,
                tile.y,
                TRSPK_ATLAS_TILE,
                TRSPK_ATLAS_TILE,
                rgba,
                TRSPK_ATLAS_TILE * 4u) )
            return false;
    }
    renderer->tex_resident[slot] = 1u;
    if( texture->animation_direction != TORIDRAW_TEXANIM_DIRECTION_NONE )
        es3_refresh_texture_animation(renderer, tex_id);
    return true;
}

/** Reserve the slot and, when the scene already holds the texels, upload
 *  them. The slot is what a bake encodes, resident or not. */
int
es3_ensure_texture(
    struct TRSPK_Renderer_ES3* renderer,
    int tex_id)
{
    struct ToriDraw_Texture* texture;
    int slot;
    assert(renderer);
    if( tex_id < 0 )
        return -1;
    slot = es3_texture_slot(renderer, tex_id);
    if( slot < 0 )
        return -1;
    if( renderer->tex_resident[slot] )
        return slot;
    texture = es3_scene_texture(renderer, tex_id);
    if( texture )
        (void)es3_load_texture_object(renderer, tex_id, texture);
    return slot;
}

void
es3_unload_texture(
    struct TRSPK_Renderer_ES3* renderer,
    int tex_id)
{
    int slot;
    assert(renderer);
    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY )
        return;
    slot = renderer->tex_slot_of_id[tex_id];
    if( slot >= 0 && (uint32_t)slot < ES3_ATLAS_SLOTS )
    {
        static const uint8_t zeros[TRSPK_ATLAS_TILE * TRSPK_ATLAS_TILE * 4u];
        struct TRSPK_AtlasTile tile;
        /* A deferred widget-model draw samples the world atlas when it is
         * ISSUED, not when it was recorded; clearing this tile now would
         * reach the GPU on the next atlas upload, ahead of that draw. Issue
         * what is recorded first. */
        if( renderer->in2d )
            es3_ui_flush(renderer);
        if( trspk_atlas_grid_tile_for_slot(&renderer->atlas, (uint32_t)slot, &tile) )
        {
            if( renderer->atlas.pixels )
                (void)trspk_atlas_clear_rect(&renderer->atlas, tile.x, tile.y, tile.w, tile.h);
            else
                (void)es3_atlas_write(
                    renderer, &renderer->atlas, renderer->atlas_texture, tile.x, tile.y,
                    tile.w, tile.h, zeros, TRSPK_ATLAS_TILE * 4u);
            renderer->tex_resident[slot] = 0u;
        }
    }
}

/* Vertex-level tile mapping, for the transient widget-model triangles that
 * go through the UI program and so get no per-fragment wrap. The clamp to the
 * tile interior is the fixed-function D3D9 rule. */
void
es3_map_atlas_uv(
    int slot,
    float local_u,
    float local_v,
    float* out_u,
    float* out_v)
{
    const float cell = (float)TRSPK_ATLAS_TILE / (float)ES3_ATLAS_DIM;
    unsigned int index = slot < 0 ? 0u : (unsigned int)slot;
    assert(out_u);
    assert(out_v);
    if( slot < 0 )
    {
        local_u = 0.5f;
        local_v = 0.5f;
    }
    if( local_u < 0.008f )
        local_u = 0.008f;
    else if( local_u > 0.992f )
        local_u = 0.992f;
    if( local_v < 0.008f )
        local_v = 0.008f;
    else if( local_v > 0.992f )
        local_v = 0.992f;
    *out_u = (float)(index & (ES3_ATLAS_COLS - 1u)) * cell + local_u * cell;
    *out_v = (float)(index / ES3_ATLAS_COLS) * cell + local_v * cell;
}

/* ---- per-frame stream sets --------------------------------------------------- */

/* Rotate every stream set onto this frame's buffer. */
void
es3_stream_sets_begin_frame(struct TRSPK_Renderer_ES3* renderer)
{
    struct ES3StreamSet* sets[4];
    uint32_t set_index;
    renderer->frame_slot = (renderer->frame_slot + 1u) % ES3_FRAMES_IN_FLIGHT;
    sets[0] = &renderer->index_stream;
    sets[1] = &renderer->dynamic_stream;
    sets[2] = &renderer->frame_stream;
    sets[3] = &renderer->ui_stream;
    for( set_index = 0u; set_index < 4u; set_index++ )
    {
        struct ES3StreamSet* set = sets[set_index];
        set->head = 0u;
        if( !set->buffers[renderer->frame_slot] )
            glGenBuffers(1, &set->buffers[renderer->frame_slot]);
    }
    renderer->ui_vbo = renderer->ui_stream.buffers[renderer->frame_slot];
    renderer->frame_stream_vbo = renderer->frame_stream.buffers[renderer->frame_slot];
    renderer->ibo = renderer->index_stream.buffers[renderer->frame_slot];
    renderer->groups[TRSPK_VBO_GROUP_DYNAMIC].vbo_gpu =
        renderer->dynamic_stream.buffers[renderer->frame_slot];
}

/*
 * Append `bytes` to this frame's buffer of `set`, bound as `target`. The
 * buffer was last read ES3_FRAMES_IN_FLIGHT frames ago, so the write
 * never lands on an outstanding draw. Returns the byte offset the payload
 * landed at.
 *
 * Growth has two shapes, and picking the wrong one is invisible until a
 * model blinks out.
 *
 * glBufferData(NULL) -- orphaning -- replaces the store and the bytes already
 * in [0, offset) are GONE from the new one. What GL guarantees is only that
 * draws already ISSUED against the old store keep reading it. So orphaning is
 * right in exactly two cases:
 *
 *   offset == 0                 nothing appended this frame is lost;
 *   earlier_appends_drawn       every earlier append of this frame has had
 *                               its draw issued (the immediate 2D path draws
 *                               right after each append), so losing the
 *                               bytes loses nothing a draw still wants.
 *
 * The third case is real on this lane and used to be a contract violation:
 * es3_upload_group appends one retained group per dirty group and NOTHING is
 * drawn until the sequence is issued at end of frame, so the second or later
 * group to cross the capacity orphaned every group uploaded before it. Their
 * draws then read a prefix that had been discarded -- which is a model, or a
 * run of them, missing for exactly the frames on which the stream grew.
 * Intermittent by construction: growth doubles the capacity, so it does not
 * recur until the scene grows again.
 *
 * It survived because the guard was `assert(offset == 0 || drawn)` and the
 * shipping build is -DNDEBUG. It was WRITTEN because this reasoning came
 * across from the ES 2.0 core, whose comment says "ES 2.0 has no copy between
 * buffers and no read-back, so nothing here can carry them over" -- true
 * there, and false here. **ES 3.0 has glCopyBufferSubData.** So the third
 * case is now handled rather than asserted away: grow into a fresh store and
 * copy the frame's existing prefix across on the GPU, with no read-back and
 * no CPU copy.
 *
 * That replaces the buffer NAME, so a caller that caches it re-reads
 * set->buffers[slot] afterwards. The VAOs need no help: es3_bind_stream
 * re-specifies a binding whose buffer object changed.
 */
uint32_t
es3_stream_set_append(
    struct ES3StreamSet* set,
    uint32_t slot,
    GLenum target,
    uint32_t initial_bytes,
    const void* data,
    uint32_t bytes,
    bool earlier_appends_drawn)
{
    uint32_t offset = set->head;
    assert(set->buffers[slot]);
    if( offset + bytes > set->capacities[slot] )
    {
        uint32_t const capacity = trspk_gpu_capacity_for(
            set->capacities[slot] ? set->capacities[slot] : initial_bytes, offset + bytes, 64u * 1024u);
        if( offset == 0u || earlier_appends_drawn )
        {
            /* Nothing this frame still needs the old store. */
            glBindBuffer(target, set->buffers[slot]);
            glBufferData(target, (GLsizeiptr)capacity, NULL, GL_DYNAMIC_DRAW);
        }
        else
        {
            /*
             * Carry this frame's prefix into the bigger store.
             *
             * COPY_READ/COPY_WRITE and not `target`: they are plain context
             * bindings with no other meaning, so nothing the caller set up is
             * disturbed -- and GL_ELEMENT_ARRAY_BUFFER, which one caller uses,
             * is VERTEX ARRAY OBJECT state that binding through `target` here
             * would write into whichever VAO happens to be bound.
             */
            GLuint grown = 0u;
            glGenBuffers(1, &grown);
            assert(grown);
            glBindBuffer(GL_COPY_WRITE_BUFFER, grown);
            glBufferData(GL_COPY_WRITE_BUFFER, (GLsizeiptr)capacity, NULL, GL_DYNAMIC_DRAW);
            glBindBuffer(GL_COPY_READ_BUFFER, set->buffers[slot]);
            glCopyBufferSubData(
                GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, (GLsizeiptr)offset);
            glBindBuffer(GL_COPY_READ_BUFFER, 0);
            glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
            glDeleteBuffers(1, &set->buffers[slot]);
            set->buffers[slot] = grown;
        }
        set->capacities[slot] = capacity;
    }
    glBindBuffer(target, set->buffers[slot]);
    glBufferSubData(target, (GLintptr)offset, (GLsizeiptr)bytes, data);
    set->head = offset + ((bytes + 3u) & ~3u);
    return offset;
}

/* es3_stream_set_append of a VBO's vertices [first, end), a page's run at a
 * time (core/trspk_vbo.h: there is no one pointer to them). The runs land
 * end to end -- every stride is a multiple of 4, so the append's alignment
 * adds nothing between them -- so vertex i is at the first run's offset plus
 * (i - first) * stride, as it was from one copy. Returns that offset. */
static uint32_t
es3_stream_set_append_vbo(
    struct ES3StreamSet* set,
    uint32_t slot,
    GLenum target,
    uint32_t initial_bytes,
    const struct TRSPK_VBO* vbo,
    uint32_t first,
    uint32_t end)
{
    uint32_t offset = 0u;
    bool any = false;
    assert(vbo);
    assert(vbo->stride % 4u == 0u);
    while( first < end )
    {
        uint32_t const run = trspk_vbo_run(vbo, first, end);
        uint32_t const at = es3_stream_set_append(
            set, slot, target, initial_bytes, trspk_vbo_at(vbo, first), run * vbo->stride, false);
        if( !any )
            offset = at;
        any = true;
        first += run;
    }
    return offset;
}

/* glBufferSubData of a VBO's vertices [first, end) into the bound `target`
 * buffer, which holds vertex `buffer_first` + i at byte i * stride (an arena,
 * a static page; 0 for a buffer that is the whole VBO): one call per run. */
static void
es3_buffer_sub_vbo(
    GLenum target,
    const struct TRSPK_VBO* vbo,
    uint32_t first,
    uint32_t end,
    uint32_t buffer_first)
{
    assert(vbo);
    assert(first >= buffer_first);
    while( first < end )
    {
        uint32_t const run = trspk_vbo_run(vbo, first, end);
        glBufferSubData(
            target,
            (GLintptr)((uint64_t)(first - buffer_first) * vbo->stride),
            (GLsizeiptr)((size_t)run * vbo->stride),
            trspk_vbo_at(vbo, first));
        first += run;
    }
}

static void
es3_stream_set_destroy(struct ES3StreamSet* set)
{
    uint32_t slot;
    for( slot = 0u; slot < ES3_FRAMES_IN_FLIGHT; slot++ )
        if( set->buffers[slot] )
            glDeleteBuffers(1, &set->buffers[slot]);
    memset(set, 0, sizeof(*set));
}

/* ---- retained groups --------------------------------------------------------- */

static bool
es3_upload_group(
    struct TRSPK_Renderer_ES3* renderer,
    struct ES3ModelGroup* group)
{
    uint32_t vertex_count;
    uint32_t first = 0u;
    uint32_t end;

    assert(renderer);
    assert(group);
    if( !group->vbo_cpu )
        return false;
    vertex_count = group->vbo_cpu->vertex_count;
    if( vertex_count == 0u )
    {
        trspk_vbo_clear_dirty(group->vbo_cpu);
        return true;
    }
    if( !group->reset_each_frame && !trspk_vbo_is_dirty(group->vbo_cpu) )
        return true;

    if( group->reset_each_frame )
    {
        /* Rebuilt wholesale every frame, so it goes into this frame's buffer
         * of the dynamic stream set (see ES3_FRAMES_IN_FLIGHT). */
        uint32_t offset;
        offset = es3_stream_set_append_vbo(
            &renderer->dynamic_stream,
            renderer->frame_slot,
            GL_ARRAY_BUFFER,
            ES3_DYNAMIC_STREAM_INIT_BYTES,
            group->vbo_cpu,
            0u,
            vertex_count);
        /* Growth may have replaced the store; the group's name is this
         * frame's slot, whatever it now is. @see es3_stream_set_append. */
        group->vbo_gpu = renderer->dynamic_stream.buffers[renderer->frame_slot];
        renderer->bound_array_buffer = group->vbo_gpu;
        group->gpu_base_vertex = offset / renderer->group_vertex_size;
        group->gpu_capacity = renderer->dynamic_stream.capacities[renderer->frame_slot] /
                              renderer->group_vertex_size;
        trspk_vbo_clear_dirty(group->vbo_cpu);
        return true;
    }

    /* The static group: one pool buffer per page of its CPU copy
     * (core/trspk_bake.h, POSE PAGES). A page a frame in flight may read is
     * never written: the module hands back a spare, the page's old contents
     * are copied across on the GPU, the new span written over them, and the
     * page's draws use the spare from now on. Pages past the group's end go
     * back. */
    assert(group == &renderer->groups[TRSPK_VBO_GROUP_STATIC]);
    trspk_bake_pages_trim(&renderer->bake, (vertex_count + TRSPK_PAGE_VERTICES - 1u) >> TRSPK_PAGE_SHIFT);
    end = vertex_count;
    if( group->vbo_cpu->dirty_end > group->vbo_cpu->dirty_first )
    {
        first = group->vbo_cpu->dirty_first;
        end = group->vbo_cpu->dirty_end;
        if( end > vertex_count )
            end = vertex_count;
        if( first > end )
            first = end;
    }
    while( first < end )
    {
        uint32_t const page = first >> TRSPK_PAGE_SHIFT;
        uint32_t const page_first = page << TRSPK_PAGE_SHIFT;
        uint32_t const page_used = vertex_count - page_first < TRSPK_PAGE_VERTICES ? vertex_count - page_first
                                                                                  : TRSPK_PAGE_VERTICES;
        uint32_t span_first = first;
        uint32_t span_end = end - page_first < TRSPK_PAGE_VERTICES ? end : page_first + TRSPK_PAGE_VERTICES;
        uint32_t previous = 0u;
        bool fresh = false;
        GLuint const buffer = (GLuint)trspk_bake_page_write(&renderer->bake, page, &previous, &fresh);
        uint32_t const next = span_end;
        if( !buffer )
            return false;
        if( fresh )
        {
            /* A page buffer new to the page holds none of it. */
            span_first = page_first;
            span_end = page_first + page_used;
        }
        else if( previous )
        {
            /* What the write does not cover, from the buffer it replaces. */
            uint32_t const stride = renderer->group_vertex_size;
            glBindBuffer(GL_COPY_READ_BUFFER, (GLuint)previous);
            glBindBuffer(GL_COPY_WRITE_BUFFER, buffer);
            if( span_first > page_first )
                glCopyBufferSubData(
                    GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, (GLsizeiptr)((size_t)(span_first - page_first) * stride));
            if( span_end < page_first + page_used )
                glCopyBufferSubData(
                    GL_COPY_READ_BUFFER,
                    GL_COPY_WRITE_BUFFER,
                    (GLintptr)((size_t)(span_end - page_first) * stride),
                    (GLintptr)((size_t)(span_end - page_first) * stride),
                    (GLsizeiptr)((size_t)(page_first + page_used - span_end) * stride));
        }
        es3_bind_array_buffer(renderer, buffer);
        es3_buffer_sub_vbo(GL_ARRAY_BUFFER, group->vbo_cpu, span_first, span_end, page_first);
        first = next;
    }
    trspk_vbo_clear_dirty(group->vbo_cpu);
    return true;
}

void
es3_reset_group(struct ES3ModelGroup* group)
{
    assert(group);
    if( !group->arena )
        return;
    trspk_modelarena_clear(group->arena);
    /* Emptied every frame, the dynamic models' CPU copy kept the pages of its
     * busiest frame ever: 6 -> 12 MB of 2 MB pages over 40 rebuilds between
     * two ordinary scenes (logs/taskq/heap512). Every ES3_QUEUE_TRIM_RESETS
     * frames its pages go back to the page pool, and the frame takes what the
     * scene in view needs from there again. */
    if( ++group->resets_since_trim >= ES3_QUEUE_TRIM_RESETS )
    {
        group->resets_since_trim = 0u;
        if( !group->arena->vbo_chain )
            (void)trspk_vbo_trim_pages(group->arena->vbo);
    }
}

void
es3_release_group(
    struct TRSPK_Renderer_ES3* renderer,
    struct ES3ModelGroup* group)
{
    assert(renderer);
    assert(group);
    if( group->arena )
        trspk_modelarena_release(group->arena);
    /* A whole region's animated scenery, every frame of it, can sit in the
     * static group (es3_*_bake_track_pose): 156 MB of pages and a 222 MB GL
     * buffer in a replay of Zanaris, kept after the region went because only
     * the slots were cleared (2026-11-28). Its page buffers go back to the
     * pool, held until no frame in flight reads them. */
    if( group == &renderer->groups[TRSPK_VBO_GROUP_STATIC] )
        trspk_bake_pages_trim(&renderer->bake, 0u);
}

/* ---- the world build (core/trspk_world_build.h) ---------------------------------- */

/*
 * A batched element that has been reloaded, animated or removed since the
 * build: its batch pose is stale, so draws stop resolving it there until the
 * next build -- on the stage too, whose record must not be baked from a model
 * that may be gone. Runtime locs are not batches (world_builder), and the
 * scene hands a freed element index straight back out, so the loc a script
 * spawns over a world loc usually arrives under the world loc's id -- without
 * this, batch-first resolution drew the old loc in its place.
 */
static void
es3_batch_detach(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id)
{
    uint32_t index;
    assert(renderer);
    if( element_id < 0 )
        return;
    trspk_world_build_detach(&renderer->build, element_id);
    /* A zone's record of it is drawn no more (core/trspk_zone.h: a runtime
     * change hides its record; the replacement is drawn the retained way). */
    trspk_zone_hide(&renderer->bake, element_id);
    index = (uint32_t)ToriDraw_ElementIndexOfRaw(element_id);
    if( index < renderer->static_primary_capacity )
        renderer->static_primary_bits[index >> 5] &= ~(1u << (index & 31u));
}

/* The static arena, for the black box: live slots and their vertices, the
 * pages its CPU copy holds, and ORPHANS -- live slots whose element the pose
 * table no longer names, which nothing will draw or unload again before a
 * scene reset. Written beside every world event, so a session shows whether
 * what a region baked into the arena goes when the region does. One walk of
 * the slots, at a world event only. */
static void
es3_static_arena_report(
    const struct TRSPK_Renderer_ES3* renderer,
    char* out,
    size_t cap)
{
    const struct TRSPK_ModelArena* arena = renderer->groups[TRSPK_VBO_GROUP_STATIC].arena;
    const struct TRSPK_VBO* vbo = renderer->groups[TRSPK_VBO_GROUP_STATIC].vbo_cpu;
    uint32_t alive = 0u;
    uint32_t orphans = 0u;
    uint64_t vertices = 0u;
    uint64_t orphan_vertices = 0u;
    assert(out);
    if( !arena || !vbo )
    {
        snprintf(out, cap, "null");
        return;
    }
    for( uint32_t i = 0u; i < arena->slot_count; i++ )
    {
        const struct TRSPK_ModelSlot* slot = &arena->slots[i];
        uint32_t index;
        bool named = false;
        if( !trspk_modelslot_is_alive(slot) )
            continue;
        alive++;
        vertices += slot->vertex_count;
        index = slot->element_id >= 0 ? (uint32_t)ToriDraw_ElementIndexOfRaw(slot->element_id) : UINT32_MAX;
        if( index < renderer->poses.element_count )
            for( int t = 0; t < TRSPK_POSE_TRACK_COUNT && !named; t++ )
                named = renderer->poses.elements[index].tracks[t].pose_count > 0u;
        if( !named )
        {
            orphans++;
            orphan_vertices += slot->vertex_count;
        }
    }
    snprintf(
        out,
        cap,
        "{\"slots\":%u,\"alive\":%u,\"vertices\":%llu,\"orphans\":%u,\"orphan_vertices\":%llu,"
        "\"cursor\":%u,\"pages\":%u}",
        arena->slot_count,
        alive,
        (unsigned long long)vertices,
        orphans,
        (unsigned long long)orphan_vertices,
        arena->write_cursor,
        vbo->page_count);
}

/* Send what changed of a build to its arenas (core/trspk_bake.h, THE GPU
 * POOL): all of it after a context that came back, otherwise the span the
 * bakes (and a texture's scroll bytes) dirtied since the last upload, each
 * run to the arena it falls in. An arena the pool cannot give this frame
 * step leaves the rest dirty: not complete. *out_bytes: what went up. False:
 * the GPU refused a buffer. */
static bool
es3_upload_build(
    struct TRSPK_Renderer_ES3* renderer,
    struct TRSPK_WorldSlot* slot,
    enum TRSPK_BakeSide side,
    struct ES3WorldGpu* gpu,
    uint64_t* out_bytes)
{
    struct TRSPK_VBO* vbo;
    uint32_t count;
    uint32_t first;
    uint32_t end;
    assert(renderer);
    assert(slot);
    assert(gpu);
    assert(out_bytes);
    *out_bytes = 0u;
    vbo = trspk_batch32_vbo(slot->batch);
    if( !renderer->gl_context || (!gpu->upload_pending && !trspk_vbo_is_dirty(vbo)) )
        return true;
    if( gpu->upload_pending )
        trspk_vbo_set_dirty(vbo);
    gpu->upload_pending = false;
    count = vbo->vertex_count;
    first = vbo->dirty_first;
    end = vbo->dirty_end < count ? vbo->dirty_end : count;
    while( first < end )
    {
        uint32_t const arena = trspk_bake_arena_of(&renderer->bake, first);
        uint32_t const arena_first = arena * trspk_bake_arena_vertices(&renderer->bake);
        uint32_t const run_end = end - arena_first < trspk_bake_arena_vertices(&renderer->bake) ? end : arena_first + trspk_bake_arena_vertices(&renderer->bake);
        GLuint const buffer = (GLuint)trspk_bake_arena_take(&renderer->bake, side, arena);
        size_t byte_count;
        if( !buffer )
        {
            trspk_vbo_clear_dirty(vbo);
            trspk_vbo_mark_dirty_range(vbo, first, end - first);
            return !renderer->pool_create_failed;
        }
        byte_count = (size_t)(run_end - first) * renderer->vertex_size;
        es3_bind_array_buffer(renderer, buffer);
        es3_buffer_sub_vbo(GL_ARRAY_BUFFER, vbo, first, run_end, arena_first);
        *out_bytes += byte_count;
        first = run_end;
    }
    trspk_vbo_clear_dirty(vbo);
    return true;
}

/* The drawn build's upload, when the bake scheduler says it is due
 * (core/trspk_bake.h: only while the build is on the replace path, which
 * draws none of it). False: its buffer could not be made. */
static bool
es3_upload_world(struct TRSPK_Renderer_ES3* renderer)
{
    (void)trspk_bake_upload_world(&renderer->bake);
    return !trspk_bake_world_upload_failed(&renderer->bake);
}

/* CPU storage for the whole build up front: one allocation where the bake
 * would otherwise grow the CPU copy by doubling (a copy of up to ~100 MB
 * inside one record's bake). The GPU side is arenas, taken as the upload
 * reaches them: no buffer is made for a build's size. */
static void
es3_world_reserve(
    struct TRSPK_WorldSlot* slot,
    uint64_t vertices)
{
    assert(slot);
    if( vertices == 0u || vertices > UINT32_MAX / 2u )
        return;
    trspk_batch32_reserve_vertices(slot->batch, (uint32_t)vertices);
}

void
es3_world_begin(
    struct TRSPK_Renderer_ES3* renderer,
    int batch_id)
{
    assert(renderer);
    /* The scene numbers its batches from 0 (ToriDraw_SceneBatchBegin). */
    assert(batch_id >= 0);
    /* The black box: the renderer took this build's BEGIN (world_emit is
     * the app's half: what it sent). */
    TORI_TELEM_EVENT(WEB_EVENTS, 
        "gpu_world_begin", "{\"renderer\":\"webgl2\",\"batch\":%d,\"drawn\":%d}", batch_id,
        renderer->build.world.batch_id);
    trspk_world_slot_drop(&renderer->build.world);
    trspk_world_slot_begin(&renderer->build.world, batch_id);
    renderer->world_gpu.upload_pending = false;
    trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_BEGIN);
    es3_static_primary_rebuild(renderer);
    renderer->static_primary_partial = false;
}

void
es3_world_add(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Batch* command,
    bool animated)
{
    struct TRSPK_WorldSlot* slot;
    int face_count;
    assert(renderer);
    assert(command);
    slot = trspk_world_build_open_slot(&renderer->build, command->batch_id);
    if( !slot || command->element_id < 0 || command->model.kind == TORIDRAWMK_NONE )
        return;
    face_count = trspk_toridraw_face_count(command->model);
    if( face_count <= 0 || (uint32_t)face_count > UINT32_MAX / 3u )
        return;
    trspk_world_record_add(
        slot,
        command->element_id,
        animated ? es3_clampi(command->anim_index, 0, TRSPK_POSE_TRACK_COUNT - 1) : 0,
        command->pose_id >= 0 ? command->pose_id : 0,
        (uint32_t)face_count * 3u,
        command->model,
        &command->world_position);
}

void
es3_world_record_bake_os1(
    struct TRSPK_Renderer_ES3* renderer,
    struct TRSPK_WorldSlot* slot,
    int record)
{
    struct TRSPK_WorldRecord const* baking;
    struct TRSPK_Batch32Reservation reservation;
    assert(renderer);
    assert(slot);
    baking = &slot->records[record];
    trspk_world_record_take(slot, record, &reservation);
    (void)es3_bake_pose_vertices_os1(
        renderer,
        reservation.vbo,
        reservation.triangles,
        reservation.vertex_base,
        baking->model,
        &baking->world_position,
        NULL,
        0,
        false);
}

void
es3_batch_end(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Batch* command)
{
    assert(renderer);
    assert(command);
    /* Drawable now; the batch keeps taking reservations until every record
     * is baked (core/trspk_bake.h, after each frame). */
    if( !trspk_world_build_end(&renderer->build, command->batch_id) )
    {
        /* An END this renderer has no open build for: nothing will be drawn
         * of what the app just built. Said, so a black world names it. */
        TORI_TELEM_EVENT(WEB_EVENTS, 
            "gpu_world_end_refused", "{\"renderer\":\"webgl2\",\"batch\":%d,\"drawn\":%d,\"stage\":%d}",
            command->batch_id, renderer->build.world.batch_id, renderer->build.stage.batch_id);
        return;
    }
    es3_world_reserve(&renderer->build.world, renderer->build.world.record_vertices);
    es3_static_primary_rebuild(renderer);
    renderer->static_primary_partial = renderer->build.world.unbaked > 0u;
    {
        char arena[256];
        es3_static_arena_report(renderer, arena, sizeof(arena));
        TORI_TELEM_EVENT(WEB_EVENTS, 
            "gpu_world_end",
            "{\"renderer\":\"webgl2\",\"records\":%u,\"vertices\":%llu,\"bytes\":%llu,\"static\":%s}",
            renderer->build.world.record_count,
            (unsigned long long)renderer->build.world.record_vertices,
            (unsigned long long)renderer->build.world.record_vertices * renderer->vertex_size,
            arena);
    }
    trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_END);
    if( renderer->rebuild_log )
        es3_telem_line(
            "es3_world: end id=%d records=%u vertices=%llu (baked after the frame, held-back poses first)",
            command->batch_id,
            renderer->build.world.record_count,
            (unsigned long long)renderer->build.world.record_vertices);
}

void
es3_world_clear(
    struct TRSPK_Renderer_ES3* renderer,
    int batch_id,
    bool clear_all,
    bool scene_reset)
{
    assert(renderer);
    TORI_TELEM_EVENT(WEB_EVENTS, 
        "gpu_world_clear", "{\"renderer\":\"webgl2\",\"batch\":%d,\"all\":%d,\"reset\":%d,\"drawn\":%d}",
        batch_id, clear_all ? 1 : 0, scene_reset ? 1 : 0, renderer->build.world.batch_id);
    /* Zoned, the world build is empty and stays so: the scene drops zones
     * one by one (ZONE_DROP), and a scene reset drops them all here. Its
     * BATCH3D_CLEAR(clear_all) still clears the retained models (the
     * dispatch). */
    if( renderer->bake.zones )
    {
        if( scene_reset )
            trspk_zone_drop_all(&renderer->bake);
        return;
    }
    /* The stage goes with a cancelled rebuild (its own id) or a whole-scene
     * reset; view 0's static pool cleared for the swap leaves it. */
    if( trspk_world_build_clear_hits_stage(&renderer->build, batch_id, scene_reset) )
    {
        trspk_world_slot_drop(&renderer->build.stage);
        /* Cancelled: everything it took goes now (es3_bake_stage_release). */
        trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_STAGE_CANCEL);
    }
    if( !trspk_world_build_clear_hits_world(&renderer->build, batch_id, clear_all) )
        return;
    trspk_world_slot_drop(&renderer->build.world);
    renderer->world_gpu.upload_pending = false;
    trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_CLEAR);
    es3_static_primary_rebuild(renderer);
    renderer->static_primary_partial = false;
}

/*
 * STAGE_BEGIN: the next scene's build, beside the drawn one. It holds no GPU
 * buffer of its own size: its vertices go into THE GPU POOL's arenas
 * (core/trspk_bake.h), taken as its upload reaches them, the CPU copy sized
 * once before its first bake (es3_bake_stage_reserve). A retired build a swap
 * left is given back first (trspk_bake_release_retired), as the next frame
 * step would have.
 */
void
es3_world_stage_begin(
    struct TRSPK_Renderer_ES3* renderer,
    int batch_id)
{
    assert(renderer);
    assert(batch_id >= 0);
    /* A swap this frame step left the retired build: it goes first, so the
     * new stage never writes the buffer the last frame drew (core/trspk_bake.h). */
    trspk_bake_release_retired(&renderer->bake);
    (void)trspk_world_build_stage_ensure(&renderer->build);
    trspk_world_slot_drop(&renderer->build.stage);
    trspk_world_build_stage_begin(&renderer->build, batch_id);
    renderer->stage_prepared_said = false;
    renderer->stage_prefill_frames = 0u;
    trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_STAGE_BEGIN);
    if( renderer->rebuild_log )
        es3_telem_line("es3_world: stage_begin id=%d pool made=%u staged=%u floor=%u deleted=%u spares=%u pool_mb=%llu",
            batch_id,
            renderer->bake.pool.arenas_made,
            renderer->bake.pool.arenas_made_staged,
            renderer->bake.pool.arenas_made_floor,
            renderer->bake.pool.arenas_deleted,
            renderer->bake.pool.spare_arena_count,
            (unsigned long long)(trspk_bake_pool_bytes(&renderer->bake) >> 20));
}

/*
 * SWAP: the stage becomes the drawn build, with its arenas (the pool's lists
 * change places in trspk_bake_event). What it had not baked yet bakes as the
 * drawn build's would -- in the after-frame bake, the poses its draws held
 * back first (core/trspk_bake.h) -- and what it baked but had not uploaded
 * goes with this frame's upload. The retired build's CPU storage goes, and
 * its arenas become spares held past its last draw, at the next frame step
 * (es3_bake_stage_release), or at a STAGE_BEGIN before it.
 */
void
es3_world_swap(
    struct TRSPK_Renderer_ES3* renderer,
    int batch_id)
{
    struct ES3WorldGpu gpu;
    assert(renderer);
    trspk_world_slot_drop(&renderer->build.world);
    trspk_world_build_swap(&renderer->build, batch_id);
    gpu = renderer->world_gpu;
    renderer->world_gpu = renderer->stage_gpu;
    renderer->stage_gpu = gpu;
    renderer->stage_gpu.upload_pending = false;
    /* The build's whole size is known here, as it is at END: both of its
     * buffers are sized once for it. A stage swapped in before it was
     * prebaked had reserved nothing, and the CPU copy and the GPU buffer
     * then grew a doubling at a time under the bake. */
    es3_world_reserve(&renderer->build.world, trspk_world_slot_placed_vertices(&renderer->build.world));
    es3_static_primary_rebuild(renderer);
    renderer->static_primary_partial = renderer->build.world.unbaked > 0u;
    {
        char arena[256];
        es3_static_arena_report(renderer, arena, sizeof(arena));
        TORI_TELEM_EVENT(WEB_EVENTS, 
            "gpu_world_swap",
            "{\"renderer\":\"webgl2\",\"records\":%u,\"unbaked\":%u,\"vertices\":%llu,\"static\":%s}",
            renderer->build.world.record_count,
            renderer->build.world.unbaked,
            (unsigned long long)renderer->build.world.record_vertices,
            arena);
    }
    trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_SWAP);
    if( renderer->rebuild_log )
        es3_telem_line(
            "es3_world: swap id=%d records=%u unbaked=%u prepared_said=%d",
            batch_id,
            renderer->build.world.record_count,
            renderer->build.world.unbaked,
            renderer->stage_prepared_said ? 1 : 0);
}

/* ---- the bake scheduler's back end (core/trspk_bake.h) ------------------------ */

static uint64_t
es3_bake_now_us(void* ctx)
{
    (void)ctx;
    return PlatformWindow_TicksUs();
}

static void
es3_bake_record(
    void* ctx,
    struct TRSPK_WorldSlot* slot,
    int record)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    assert(renderer->world_record_bake);
    renderer->world_record_bake(renderer, slot, record);
}

/* Complete: the GPU holds all of it. The drawn build without a context is
 * "complete" too -- nothing is held back for a GPU that is not there -- but a
 * stage is not: it is never prepared without one, and the job's deadline
 * decides the swap. */
static uint64_t
es3_bake_upload(
    void* ctx,
    enum TRSPK_BakeSide side,
    bool* out_complete)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    bool const world = side == TRSPK_BAKE_SIDE_WORLD;
    struct TRSPK_WorldSlot* slot = world ? &renderer->build.world : &renderer->build.stage;
    struct ES3WorldGpu* gpu = world ? &renderer->world_gpu : &renderer->stage_gpu;
    uint64_t bytes = 0u;
    bool const ok = es3_upload_build(renderer, slot, side, gpu, &bytes);
    if( world )
        trspk_bake_note_world_upload(&renderer->bake, ok);
    else
        renderer->stage_prefill_frames++;
    *out_complete = ok && (renderer->gl_context ? !gpu->upload_pending && !trspk_vbo_is_dirty(trspk_batch32_vbo(slot->batch))
                                                : world);
    return bytes;
}

/* Storage for the whole build up front: one allocation where the bake would
 * otherwise grow the CPU copy by doubling and the GPU buffer likewise. */
static void
es3_bake_stage_reserve(
    void* ctx,
    uint64_t vertices)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    es3_world_reserve(&renderer->build.stage, vertices);
}

static void
es3_bake_stage_prepared(
    void* ctx,
    int batch_id)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    struct TRSPK_WorldBuild const* build = &renderer->build;
    /* Zoned: the pending window's zones are up (core/trspk_zone.h); there
     * is no stage build to describe. Said once a window by the module. */
    if( renderer->bake.zones )
    {
        struct TRSPK_ZoneTable const* table = renderer->bake.zones;
        uint32_t zones = 0u;
        uint64_t vertices = 0u;
        for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
            if( table->zones[z].pending )
            {
                zones++;
                vertices += table->zones[z].used_vertices;
            }
        TORI_TELEM_EVENT(WEB_EVENTS,
            "gpu_stage_prepared",
            "{\"renderer\":\"webgl2\",\"zones\":%u,\"vertices\":%llu,\"frames\":%u}",
            zones,
            (unsigned long long)vertices,
            table->since_begun ? renderer->bake.frame_serial - table->since_first_frame : 0u);
        if( renderer->rebuild_log )
            es3_telem_line("es3_zone: stage id=%d prepared zones=%u vertices=%llu pool_mb=%llu",
                batch_id,
                zones,
                (unsigned long long)vertices,
                (unsigned long long)(trspk_bake_pool_bytes(&renderer->bake) >> 20));
        return;
    }
    if( renderer->stage_prepared_said )
        return;
    renderer->stage_prepared_said = true;
    TORI_TELEM_EVENT(WEB_EVENTS, 
        "gpu_stage_prepared",
        "{\"renderer\":\"webgl2\",\"records\":%u,\"vertices\":%u,"
        "\"world_vertices\":%u,\"gpu_vertices\":%u,\"frames\":%u}",
        build->stage.record_count,
        trspk_batch32_vbo(build->stage.batch)->vertex_count,
        trspk_batch32_vbo(build->world.batch)->vertex_count,
        trspk_bake_arena_count(&renderer->bake, TRSPK_BAKE_SIDE_STAGE) * trspk_bake_arena_vertices(&renderer->bake),
        renderer->stage_prefill_frames);
    if( renderer->rebuild_log )
        es3_telem_line(
            "es3_world: stage id=%d prepared records=%u vertices=%u gpu=%u frames=%u made=%u staged=%u floor=%u "
            "deleted=%u spares=%u pool_mb=%llu",
            batch_id,
            build->stage.record_count,
            trspk_batch32_vbo(build->stage.batch)->vertex_count,
            trspk_bake_arena_count(&renderer->bake, TRSPK_BAKE_SIDE_STAGE) * trspk_bake_arena_vertices(&renderer->bake),
            renderer->stage_prefill_frames,
            renderer->bake.pool.arenas_made,
            renderer->bake.pool.arenas_made_staged,
            renderer->bake.pool.arenas_made_floor,
            renderer->bake.pool.arenas_deleted,
            renderer->bake.pool.spare_arena_count,
            (unsigned long long)(trspk_bake_pool_bytes(&renderer->bake) >> 20));
}

/* THE GPU POOL's buffers (core/trspk_bake.h): `vertices` of this lane's
 * vertex, STATIC (a build's span is written once and drawn for the life of
 * the build; DYNAMIC made ANGLE's D3D11 backend stream every draw's vertex
 * range out of a system-memory copy), contents undefined -- WebGL zero-fills
 * it, which is the cost the module's step budget (TRSPK_BAKE_POOL_STEP_BYTES) is for. Nothing
 * without a context. */
static uint32_t
es3_bake_buffer_create(
    void* ctx,
    uint32_t vertices,
    bool arena)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    /* An arena holds the world build's vertices, a page the static group's. */
    uint64_t const bytes = (uint64_t)vertices * (arena ? renderer->vertex_size : renderer->group_vertex_size);
    GLuint buffer = 0u;
    uint64_t const t0 = renderer->rebuild_log ? es3_bake_now_us(ctx) : 0u;
    if( !renderer->gl_context )
        return 0u;
    glGenBuffers(1, &buffer);
    es3_bind_array_buffer(renderer, buffer);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, NULL, GL_STATIC_DRAW);
    /* TORIRS_REBUILD_TIMING: what one creation cost this frame (the pool's
     * step budget, core/trspk_bake.h). */
    if( renderer->rebuild_log && arena )
        es3_telem_line("es3_pool: made kb=%llu us=%llu frame=%u pool_mb=%llu",
            (unsigned long long)(bytes >> 10),
            (unsigned long long)(es3_bake_now_us(ctx) - t0),
            renderer->bake.frame_serial,
            (unsigned long long)((trspk_bake_pool_bytes(&renderer->bake) + bytes) >> 20));
    if( !buffer || !es3_check_error("pool buffer") )
    {
        /* ok:0 is the page's signal to take this renderer down
         * (src/web/torirs_host.js): sent whatever telemetry says. */
        ToriPlatformWeb_Telemetry(
            "gpu_world_alloc",
            "{\"renderer\":\"webgl2\",\"ok\":0,\"bytes\":%llu,\"vertices\":%u}",
            (unsigned long long)bytes,
            vertices);
        es3_bind_array_buffer(renderer, 0u);
        if( buffer )
            glDeleteBuffers(1, &buffer);
        renderer->pool_create_failed = true;
        return 0u;
    }
    renderer->pool_create_failed = false;
    /* Zoned, every world buffer is a zone's: the window's telemetry says
     * them (gpu_zone_window), not one line each. */
    if( arena && !renderer->bake.zones )
    {
        uint64_t const arena_bytes = (uint64_t)trspk_bake_arena_vertices(&renderer->bake) * renderer->vertex_size;
        TORI_TELEM_EVENT(
            WEB_EVENTS,
            "gpu_world_alloc",
            "{\"renderer\":\"webgl2\",\"ok\":1,\"bytes\":%llu,\"vertices\":%u,"
            "\"world_bytes\":%llu,\"stage_bytes\":%llu,\"pool_bytes\":%llu}",
            (unsigned long long)bytes,
            vertices,
            (unsigned long long)trspk_bake_arena_count(&renderer->bake, TRSPK_BAKE_SIDE_WORLD) * arena_bytes,
            (unsigned long long)trspk_bake_arena_count(&renderer->bake, TRSPK_BAKE_SIDE_STAGE) * arena_bytes,
            (unsigned long long)trspk_bake_pool_bytes(&renderer->bake) + bytes);
    }
    return buffer;
}

static void
es3_bake_buffer_delete(
    void* ctx,
    uint32_t buffer)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    GLuint name = (GLuint)buffer;
    if( !renderer->gl_context )
        return;
    /* A deleted buffer lives on while a vertex array still names it, and a
     * recycled name would match the array's cache (es3_bind_stream_vao): an
     * array naming it goes with it, and is made again on its next draw. */
    for( uint32_t binding = 0u; binding < ES3_BINDING_COUNT; binding++ )
    {
        if( !renderer->vao_world[binding] || renderer->vao_world_buffer[binding] != name )
            continue;
        if( renderer->vao_bound == renderer->vao_world[binding] )
            es3_bind_vao(renderer, 0u);
        glDeleteVertexArrays(1, &renderer->vao_world[binding]);
        renderer->vao_world[binding] = 0u;
        renderer->vao_world_buffer[binding] = 0u;
    }
    if( renderer->bound_array_buffer == name )
        es3_bind_array_buffer(renderer, 0u);
    glDeleteBuffers(1, &name);
    if( renderer->rebuild_log )
        es3_telem_line("es3_pool: deleted frame=%u pool_mb=%llu",
            renderer->bake.frame_serial,
            (unsigned long long)(trspk_bake_pool_bytes(&renderer->bake) >> 20));
}

/* The retired (or cancelled) stage's CPU storage; its arenas go back to the
 * pool (the module, right after this). */
static void
es3_bake_stage_release(void* ctx)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    TORI_TELEM_EVENT(WEB_EVENTS, 
        "gpu_world_release",
        "{\"renderer\":\"webgl2\",\"arenas\":%u}",
        trspk_bake_arena_count(&renderer->bake, TRSPK_BAKE_SIDE_STAGE));
    trspk_world_build_stage_release(&renderer->build);
    renderer->stage_gpu.upload_pending = false;
}

/* The drawn build is whole: the static-primary table can describe it now. */
static void
es3_bake_world_whole(void* ctx)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    /* Post-TFA OSRS: the faces its bakes sent to each stream since the last
     * whole world (es3_os241tfa_vertex.h). */
    if( renderer->rebuild_log && renderer->vertex_format == TRSPK_VERTEX_FORMAT_ES3_OS241TFA )
        es3_telem_line("es3_world: whole records=%u common_faces=%llu projector_faces=%llu",
            renderer->build.world.record_count,
            (unsigned long long)(renderer->os241_common_faces - renderer->os241_reported_common),
            (unsigned long long)(renderer->os241_projector_faces - renderer->os241_reported_projector));
    renderer->os241_reported_common = renderer->os241_common_faces;
    renderer->os241_reported_projector = renderer->os241_projector_faces;
    if( !renderer->static_primary_partial )
        return;
    /* The web black box: when a swapped-in world became whole. A tap between
     * gpu_world_swap and this line is the window the iPad's
     * first-tap-after-login losses fell in (2026-11-16). */
    {
        char arena[256];
        es3_static_arena_report(renderer, arena, sizeof(arena));
        TORI_TELEM_EVENT(WEB_EVENTS, 
            "gpu_world_baked",
            "{\"renderer\":\"webgl2\",\"records\":%u,\"static\":%s}",
            renderer->build.world.record_count,
            arena);
    }
    es3_static_primary_rebuild(renderer);
    renderer->static_primary_partial = false;
}

static void
es3_bake_report(
    void* ctx,
    char const* kind,
    char const* json)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    TORI_TELEM_EVENT(BAKE_PROFILE, kind, "%s", json);
    if( renderer->rebuild_log )
        es3_telem_line("es3_world: %s %s", kind, json);
}

/* The world vertex's attributes as this lane specifies them
 * (es3_specify_world_layout_*), for the bake profile: every one a format
 * ANGLE's D3D11 backend binds without conversion. */
static char const*
es3_bake_layout(enum TRSPK_VertexFormat format)
{
    if( format == TRSPK_VERTEX_FORMAT_ES3_OS241TFA )
        return "16B i16x4 un8x4 i16x2 + projector 32B i16x4 un8x4 i16x4 i16x4 i16x2 STATIC";
    if( format == TRSPK_VERTEX_FORMAT_ES3_OS235SAILING )
        return "32B f32x3 un8x4 f32x2 u8x4 i8x1 STATIC";
    return "16B i16x4 un8x4 i16x2 STATIC";
}

#if TORIRS_BAKE_PROFILING
/* BAKE_PROFILING only: the GPU the profile was taken on. */
static char const*
es3_bake_device(void* ctx)
{
    (void)ctx;
    return ToriPlatformWeb_GpuRenderer();
}

/* BAKE_PROFILING only: fences issued at the end of earlier frames that the
 * GPU has not passed yet; this frame's goes in (the profile's gpu_lag). */
static uint32_t
es3_bake_gpu_lag(void* ctx)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    GLsync* fences = renderer->bake_prof_fences;
    uint32_t pending = 0u;
    if( !renderer->gl_context )
        return 0u;
    for( uint32_t i = 0u; i < 8u; i++ )
    {
        GLint status = GL_UNSIGNALED;
        if( !fences[i] )
            continue;
        glGetSynciv(fences[i], GL_SYNC_STATUS, (GLsizei)sizeof(status), NULL, &status);
        if( status == GL_SIGNALED )
        {
            glDeleteSync(fences[i]);
            fences[i] = NULL;
        }
        else
            pending++;
    }
    if( fences[renderer->bake_prof_fence_head % 8u] )
        glDeleteSync(fences[renderer->bake_prof_fence_head % 8u]);
    fences[renderer->bake_prof_fence_head % 8u] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    renderer->bake_prof_fence_head++;
    return pending;
}

/* BAKE_PROFILING only: the fences go with the context's other objects. */
static void
es3_bake_prof_fences_delete(struct TRSPK_Renderer_ES3* renderer)
{
    for( uint32_t i = 0u; i < 8u; i++ )
    {
        if( renderer->bake_prof_fences[i] )
            glDeleteSync(renderer->bake_prof_fences[i]);
        renderer->bake_prof_fences[i] = NULL;
    }
}
#else
static inline void
es3_bake_prof_fences_delete(struct TRSPK_Renderer_ES3* renderer)
{
    (void)renderer;
}
#endif

/* ---- THE ZONED WORLD's back end (core/trspk_zone.h) ------------------------ */

/* One record of a zone into the scratch, by the composing renderer's bake
 * (es3_zone_set_bake), at its zone-local position. */
static void
es3_bake_zone_record(
    void* ctx,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    /* Every world renderer names its bake at its Init. */
    assert(renderer->zone_record_bake);
    renderer->zone_record_bake(renderer, zone, record, vbo, triangles, vertex_base);
}

/* A zone's scratch into its buffer, whole, from offset 0: a run a scratch
 * page (es3_buffer_sub_vbo), all in this one call. Nothing without a
 * context: the zone stays queued and is baked again when there is one. */
static bool
es3_bake_zone_upload(
    void* ctx,
    uint32_t buffer,
    const struct TRSPK_VBO* vbo,
    uint32_t vertices)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    if( !renderer->gl_context )
        return false;
    es3_bind_array_buffer(renderer, (GLuint)buffer);
    es3_buffer_sub_vbo(GL_ARRAY_BUFFER, vbo, 0u, vertices, 0u);
    return es3_check_error("zone upload");
}

static void
es3_bake_zone_dropped(
    void* ctx,
    uint32_t zone)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    if( renderer->zone_dropped )
        renderer->zone_dropped(renderer, zone);
}

/* The black box: one line a window presented ("present": its zones, those up,
 * those sent for it, the uploads and bytes of those, frames from the first
 * ZONE_BEGIN) and one when it is whole ("whole": the uploads after the
 * present, frames from it). */
static void
es3_bake_zone_window(
    void* ctx,
    char const* what,
    const struct TRSPK_ZoneWindowStats* stats)
{
    struct TRSPK_Renderer_ES3* renderer = (struct TRSPK_Renderer_ES3*)ctx;
    TORI_TELEM_EVENT(WEB_EVENTS,
        "gpu_zone_window",
        "{\"renderer\":\"webgl2\",\"what\":\"%s\",\"base_x\":%d,\"base_z\":%d,\"size\":%d,\"zones\":%u,"
        "\"uploaded\":%u,\"fresh\":%u,\"uploads\":%u,\"bytes\":%llu,\"frames\":%u,\"pool_mb\":%llu}",
        what,
        stats->base_x,
        stats->base_z,
        stats->size,
        stats->zones,
        stats->uploaded,
        stats->fresh,
        stats->uploads,
        (unsigned long long)stats->bytes,
        stats->frames,
        (unsigned long long)(trspk_bake_pool_bytes(&renderer->bake) >> 20));
    if( renderer->rebuild_log )
        es3_telem_line("es3_zone: %s base=%d,%d size=%d zones=%u uploaded=%u fresh=%u uploads=%u kb=%llu frames=%u",
            what,
            stats->base_x,
            stats->base_z,
            stats->size,
            stats->zones,
            stats->uploaded,
            stats->fresh,
            stats->uploads,
            (unsigned long long)(stats->bytes >> 10),
            stats->frames);
}

void
es3_zone_set_bake(
    struct TRSPK_Renderer_ES3* renderer,
    ES3ZoneRecordBake bake,
    ES3ZoneDropped dropped)
{
    assert(renderer);
    assert(bake);
    renderer->zone_record_bake = bake;
    renderer->zone_dropped = dropped;
}

void
es3_zone_command(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand* command)
{
    struct ToriRS_RenderCommand_Zone const* zone;
    assert(renderer);
    assert(command);
    zone = &command->u.zone;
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
        /* The binding a frame bound last may name another zone now. */
        renderer->zone_origin_set = false;
    }
}

void
es3_zone_add(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Batch* command,
    bool animated)
{
    int face_count;
    assert(renderer);
    assert(command);
    /* A zoned lane is sent no other add (ToriDraw_SceneSetZoneCommands). */
    assert(command->zoned);
    if( command->element_id < 0 || command->model.kind == TORIDRAWMK_NONE )
        return;
    face_count = trspk_toridraw_face_count(command->model);
    /* An empty model is no record; one past a record's page cannot be placed
     * whole in the scratch (the world build's limit too, as a reservation). */
    if( face_count <= 0 || (uint32_t)face_count * 3u > TRSPK_POSE_MAX_VERTICES )
        return;
    trspk_zone_add(
        &renderer->bake,
        command->zone_x,
        command->zone_z,
        command->element_id,
        animated ? es3_clampi(command->anim_index, 0, TRSPK_POSE_TRACK_COUNT - 1) : 0,
        command->pose_id >= 0 ? command->pose_id : 0,
        (uint32_t)face_count * 3u,
        command->model,
        &command->world_position);
}

bool
es3_zone_place(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t* out_binding,
    uint32_t* out_vertex_base,
    uint32_t* out_vertex_count)
{
    struct TRSPK_ZoneRecord const* record;
    int r;
    assert(renderer);
    assert(out_binding);
    assert(out_vertex_base);
    assert(out_vertex_count);
    r = trspk_zone_find(renderer->bake.zones, element_id, anim_index, pose_id);
    if( r < 0 )
        return false;
    record = trspk_zone_record(renderer->bake.zones, r);
    /* Found and not held (trspk_bake_hold): its zone is up, and a record a
     * draw resolves to was baked (a hidden one never is, and stays hidden). */
    assert(record->vertex_base != UINT32_MAX);
    *out_binding = ES3_ZONE_BINDING + record->zone;
    *out_vertex_base = record->vertex_base;
    *out_vertex_count = record->vertex_count;
    return true;
}

void
es3_zone_record_bake_os1(
    struct TRSPK_Renderer_ES3* renderer,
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
    (void)es3_bake_pose_vertices_os1(
        renderer, vbo, triangles, vertex_base, baking->model, &baking->position, NULL, 0, false);
}

/* The constant ES3_ATTRIB_ZONE_ORIGIN for a draw from `binding`: its zone's
 * origin less the presented window's base, zero for any other binding. Only
 * sent when it changes. */
static void
es3_zone_origin_apply(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding)
{
    int x = 0;
    int z = 0;
    if( es3_binding_is_zone(binding) )
        trspk_zone_origin(renderer->bake.zones, binding - ES3_ZONE_BINDING, &x, &z);
    else if( es3_binding_is_zone_projector(binding) )
        trspk_zone_origin(renderer->bake.zones, binding - ES3_ZONE_PROJECTOR_BINDING, &x, &z);
    if( renderer->zone_origin_set && renderer->zone_origin_x == x && renderer->zone_origin_z == z )
        return;
    glVertexAttrib4f(ES3_ATTRIB_ZONE_ORIGIN, (float)x, 0.0f, (float)z, 0.0f);
    renderer->zone_origin_x = x;
    renderer->zone_origin_z = z;
    renderer->zone_origin_set = true;
}

/* What changes the scheduler's plan on this lane (free_after_upload is the
 * world pass's to say, es3_init_gl). */
static struct TRSPK_BakeCaps
es3_bake_caps(const struct TRSPK_Renderer_ES3* renderer)
{
    struct TRSPK_BakeCaps caps;
    memset(&caps, 0, sizeof(caps));
    caps.stage_prebake = !renderer->low_memory;
    caps.vertex_bytes = renderer->vertex_size;
    caps.page_vertex_bytes = renderer->group_vertex_size;
    caps.layout = es3_bake_layout(renderer->vertex_format);
    caps.arena_pages = ES3_ARENA_PAGES;
    /* The static world is zones (core/trspk_zone.h): a buffer each, baked
     * zone-local, the window presented the only swap. */
    caps.zoned = true;
    caps.zone_format = renderer->vertex_format;
    return caps;
}

static void
es3_bake_init(struct TRSPK_Renderer_ES3* renderer)
{
    struct TRSPK_BakeBackend backend;
    memset(&backend, 0, sizeof(backend));
    backend.ctx = renderer;
    backend.now_us = es3_bake_now_us;
    backend.bake = es3_bake_record;
    backend.upload = es3_bake_upload;
    backend.stage_reserve = es3_bake_stage_reserve;
    backend.scene = &renderer->scene;
    backend.stage_prepared = es3_bake_stage_prepared;
    backend.stage_release = es3_bake_stage_release;
    backend.world_whole = es3_bake_world_whole;
    backend.report = es3_bake_report;
    backend.prof_on = TRSPK_BAKE_PROF_HOOK(TrspkBakeTelemetry_On);
    backend.gpu_lag = TRSPK_BAKE_PROF_HOOK(es3_bake_gpu_lag);
    backend.device = TRSPK_BAKE_PROF_HOOK(es3_bake_device);
    backend.buffer_create = es3_bake_buffer_create;
    backend.buffer_delete = es3_bake_buffer_delete;
    backend.zone_bake = es3_bake_zone_record;
    backend.zone_upload = es3_bake_zone_upload;
    backend.zone_dropped = es3_bake_zone_dropped;
    backend.zone_window = es3_bake_zone_window;
    trspk_bake_init(&renderer->bake, &renderer->build, &backend, es3_bake_caps(renderer));
}

void
es3_world_prefill(
    struct TRSPK_Renderer_ES3* renderer,
    uint64_t render_start_us,
    ES3WorldRecordBake bake)
{
    assert(renderer);
    assert(bake);
    renderer->world_record_bake = bake;
    trspk_bake_frame(&renderer->bake, render_start_us);
}

bool
es3_binding_cpu_source(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding,
    const struct TRSPK_VBO** out_vbo,
    const struct TRSPK_Triangles** out_triangles)
{
    assert(renderer);
    assert(out_vbo);
    assert(out_triangles);
    if( binding < TRSPK_VBO_GROUP_COUNT )
    {
        *out_vbo = renderer->groups[binding].vbo_cpu;
        *out_triangles = &renderer->groups[binding].triangles;
        return *out_vbo != NULL;
    }
    if( es3_binding_is_static_page(binding) )
    {
        /* The page's slots, in the group's CPU copy (chunk_base is the
         * group's vertex). */
        *out_vbo = renderer->groups[TRSPK_VBO_GROUP_STATIC].vbo_cpu;
        *out_triangles = &renderer->groups[TRSPK_VBO_GROUP_STATIC].triangles;
        return *out_vbo != NULL;
    }
    /* A zone keeps no CPU copy (core/trspk_zone.h): only its buffer. */
    if( es3_binding_is_zone(binding) || es3_binding_is_zone_projector(binding) )
        return false;
    if( es3_binding_is_world(binding) )
    {
        if( !renderer->build.world.drawable )
            return false;
        *out_vbo = trspk_batch32_vbo(renderer->build.world.batch);
        *out_triangles = trspk_batch32_triangles(renderer->build.world.batch);
        return true;
    }
    if( binding == ES3_FRAME_STREAM_BINDING )
    {
        *out_vbo = renderer->frame_stream_cpu;
        *out_triangles = &renderer->frame_stream_triangles;
        return *out_vbo != NULL;
    }
    return false;
}

/* ---- pose tables and the static arena ------------------------------------------ */

static void
es3_rebuild_static_pose_table(struct TRSPK_Renderer_ES3* renderer)
{
    struct TRSPK_ModelArena* arena;
    uint32_t slot_index;
    assert(renderer);
    arena = renderer->groups[TRSPK_VBO_GROUP_STATIC].arena;
    trspk_pose_table_clear(&renderer->poses);
    if( !arena )
        return;
    for( slot_index = 0u; slot_index < arena->slot_count; slot_index++ )
    {
        const struct TRSPK_ModelSlot* slot = &arena->slots[slot_index];
        if( !trspk_modelslot_is_alive(slot) || slot->element_id < 0 || slot->pose_id < 0 )
            continue;
        trspk_pose_table_relocate(
            &renderer->poses,
            slot->element_id,
            slot->pose_id % TRSPK_POSE_TRACK_COUNT,
            slot->pose_id / TRSPK_POSE_TRACK_COUNT,
            slot->vertex_base);
    }
}

/* Reclaim unloaded ranges. Without it the arena only grows, and since the
 * draw binding IS the page, growth means more pages and more draws. */
void
es3_compact_static_group(struct TRSPK_Renderer_ES3* renderer)
{
    struct TRSPK_ModelArena* arena;
    struct TRSPK_ModelArenaGCResult result;
    assert(renderer);
    arena = renderer->groups[TRSPK_VBO_GROUP_STATIC].arena;
    if( !arena )
        return;
    /* The cap on cached poses -- every frame of a region's animated scenery
     * otherwise stays baked for the region's life -- once a frame, right before
     * the gc that reclaims what it evicts (trspk_pose_cache_trim).
     *
     * A browser tab gets the low-memory cap whatever the device: the cached
     * poses' CPU copy is on the game thread's heap, and the desktop cap
     * (2M vertices, 64 MB of 2 MB pages) is an eighth of the 512 MB that heap
     * is budgeted. (The sessions measured held 67K-134K vertices, under
     * either cap: this is the ceiling for one that fills it.) */
    trspk_pose_table_tick(&renderer->poses);
    (void)trspk_pose_cache_trim(&renderer->poses, arena, TRSPK_POSE_CACHE_LOW_VERTICES);
    result = trspk_modelarena_gc(arena);
    if( result.did_compact )
        es3_rebuild_static_pose_table(renderer);
    /* And the CPU pages past the cache's end go back, as its GPU pages do at
     * the next upload (trspk_bake_pages_trim): kept, the copy would hold its
     * high-water mark for the renderer's life. */
    (void)trspk_vbo_trim_pages(arena->vbo);
}

static bool
es3_pose_element_is_retained(
    const struct TRSPK_Renderer_ES3* renderer,
    int element_id)
{
    uint32_t element_index;
    int track;
    assert(renderer);
    if( element_id < 0 || !renderer->poses.elements )
        return false;
    element_index = (uint32_t)ToriDraw_ElementIndexOfRaw(element_id);
    if( element_index >= renderer->poses.element_count )
        return false;
    for( track = 0; track < TRSPK_POSE_TRACK_COUNT; track++ )
        if( renderer->poses.elements[element_index].tracks[track].pose_count > 0u )
            return true;
    return false;
}

static bool
es3_pose_track_is_retained(
    const struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index)
{
    uint32_t element_index;
    assert(renderer);
    if( element_id < 0 || anim_index < 0 || anim_index >= TRSPK_POSE_TRACK_COUNT ||
        !renderer->poses.elements )
        return false;
    element_index = (uint32_t)ToriDraw_ElementIndexOfRaw(element_id);
    return element_index < renderer->poses.element_count &&
           renderer->poses.elements[element_index].tracks[anim_index].pose_count > 0u;
}

/* ---- baking ---------------------------------------------------------------------- */


/*
 * The atlas side of one baked face, shared by every bake: the atlas slot
 * (reserved even while the texture is still loading, so the vertex already
 * names the tile the upload will fill), the tile and scroll bytes, the
 * triangle's draw config, and its three LOCAL uvs (the white tile's centre for
 * an untextured face, whose colour is the whole answer). A textured face the
 * atlas could not take loses its alpha rather than drawing the white tile.
 */
void
es3_bake_face_atlas(
    struct TRSPK_Renderer_ES3* renderer,
    struct TRSPK_ToriDrawBakeFaceVerts* face,
    struct ES3FaceAtlas* out)
{
    assert(renderer);
    assert(face);
    assert(out);
    out->tile_col = 0u;
    out->tile_row = 0u;
    out->anim_u = TRSPK_VERTEX_GLES2_ANIM_STILL;
    out->anim_v = TRSPK_VERTEX_GLES2_ANIM_STILL;
    out->config = ES3_TRIANGLE_UNTEXTURED;
    if( face->tex_id < 0 )
    {
        for( int corner = 0; corner < 3; corner++ )
        {
            out->u[corner] = 0.5f;
            out->v[corner] = 0.5f;
        }
        return;
    }
    {
        int const slot = es3_ensure_texture(renderer, face->tex_id);
        out->config = face->tex_id;
        if( slot >= 0 )
        {
            out->tile_col = (uint8_t)((uint32_t)slot & (ES3_ATLAS_COLS - 1u));
            out->tile_row = (uint8_t)((uint32_t)slot / ES3_ATLAS_COLS);
            es3_texture_anim_bytes(
                es3_scene_texture(renderer, face->tex_id), &out->anim_u, &out->anim_v);
            /* The scroll is the tile's (the scroll table), not the vertex's:
             * a texture landing later changes the table, never this vertex. */
            renderer->tile_anim[slot] = (uint16_t)(out->anim_u | ((uint16_t)out->anim_v << 8));
            out->anim_u = ES3_ANIM_FROM_TILE;
            out->anim_v = ES3_ANIM_FROM_TILE;
        }
        else
        {
            face->argb_a &= 0x00FFFFFFu;
            face->argb_b &= 0x00FFFFFFu;
            face->argb_c &= 0x00FFFFFFu;
        }
    }
    out->u[0] = face->uv.u1;
    out->v[0] = face->uv.v1;
    out->u[1] = face->uv.u2;
    out->v[1] = face->uv.v2;
    out->u[2] = face->uv.u3;
    out->v[2] = face->uv.v3;
}

/*
 * Bake one model pose into `vbo` at `vertex_base`, three vertices per face,
 * in the 16-byte vertex the WebGL1 / GLES2 renderer bakes
 * (TRSPK_VERTEX_FORMAT_GLES2_V16): the painter's and the depth renderer's.
 *
 * Every texture decision is made here, once: the atlas slot (reserved even
 * when the texture is still loading, so the vertex already names the tile the
 * upload will fill), the tile's scroll (the scroll table), and the colour in
 * RGBA byte order. The vertex keeps its LOCAL uv in s3.11; the fragment shader
 * wraps and clamps it into the tile. The writer asserts what the 16 bytes
 * assume: an integer position inside int16, a texcoord inside s3.11.
 */
bool
es3_bake_pose_vertices_os1(
    struct TRSPK_Renderer_ES3* renderer,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base,
    struct ToriDraw_ModelHandle model_handle,
    const struct ToriDraw_Position* world_position,
    const int* face_order,
    int order_count,
    bool ordered_painter)
{
    struct TRSPK_WorldPlacement placement;
    int face_count;
    uint32_t order_index;
    uint32_t written_count;

    assert(renderer);
    /* ordered_painter is the CALLER's knowledge: only the painter renderer
     * bakes an actor into the frame stream in sorted face order, and only it
     * knows that it is doing so. @see es3p_draw_model. */
    assert(!ordered_painter || face_order);
    assert(renderer->scene);
    assert(vbo);
    assert(triangles);
    face_count = trspk_toridraw_face_count(model_handle);
    if( face_count <= 0 )
        return false;
    /* With a face order the pose is written in THAT order -- the painter
     * path's sorted actors -- and only the faces the order names. */
    written_count =
        face_order ? (uint32_t)(order_count > 0 ? order_count : 0) : (uint32_t)face_count;
    trspk_toridraw_placement_init(&placement, world_position);
    float* world_xyz = NULL;
    struct ToriDraw_Model* full_model = NULL;
    if( renderer->actor_world_cache_enabled && ordered_painter &&
        ToriDraw_ModelKindIsFull(model_handle.kind) )
    {
        full_model = (struct ToriDraw_Model*)ToriDraw_ModelRead(model_handle);
        if( written_count * 3u > (uint32_t)full_model->vertex_count )
        {
            if( (uint32_t)full_model->vertex_count > renderer->actor_world_capacity )
            {
                float* grown = ToriMem_Realloc(ToriMem_Renderer(),
                    renderer->actor_world_xyz,
                    (size_t)full_model->vertex_count * 3 * sizeof(float));
                renderer->actor_world_xyz = grown;
                renderer->actor_world_capacity = (uint32_t)full_model->vertex_count;
            }
            if( (uint32_t)full_model->vertex_count <= renderer->actor_world_capacity )
            {
                world_xyz = renderer->actor_world_xyz;
                trspk_toridraw_world_vertices(full_model, &placement, world_xyz);
            }
        }
    }
#if defined(TORIRS_BAKE_CHAIN_CAPTURE)
    es3_bake_capture_begin(renderer, model_handle, world_position, face_order, order_count);
#endif

#if !defined(TORIRS_BAKE_CHAIN_CAPTURE) && !defined(TORIRS_BAKE_VERIFY)
    /* This lane's fast encoder, or a decline. @see es3_bake_ordered_fast at
     * the top of this file: it is written out per lane, not selected. */
    if( es3_bake_ordered_fast(
            vbo, vertex_base, full_model, face_order, written_count, world_xyz, ordered_painter) )
        return true;
#endif

    for( order_index = 0u; order_index < written_count; order_index++ )
    {
        struct TRSPK_ToriDrawBakeFaceVerts face;
        uint32_t face_index = face_order ? (uint32_t)face_order[order_index] : order_index;
        uint32_t vertex = vertex_base + order_index * 3u;
        struct ES3FaceAtlas atlas;
        uint8_t tile;
        bool baked = false;
        if( face_index < (uint32_t)face_count )
        {
            if( world_xyz )
            {
                trspk_toridraw_bake_face_cached(
                    full_model,
                    face_index,
                    &placement,
                    NULL,
                    true,
                    TRSPK_BAKE_COLOR_ARGB,
                    world_xyz,
                    &face);
                baked = true;
            }
            else
                baked = trspk_toridraw_bake_face_handle(
                    model_handle, face_index, &placement, NULL, true, TRSPK_BAKE_COLOR_ARGB, &face);
        }
        if( !baked )
        {
            /* A skipped face still owns its triplet in an ordered bake: leave
             * it fully transparent so the alpha test drops it. */
            if( face_order )
            {
                if( !ordered_painter )
                    trspk_triangles_set(
                        triangles,
                        trspk_triangles_index_from_vertex(vertex),
                        ES3_TRIANGLE_UNTEXTURED);
                trspk_vbo_write_vertex_gles2_v16(vbo, vertex, 0.0f, 0.0f, 0.0f, 0u, 0.5f, 0.5f, 0u);
                trspk_vbo_write_vertex_gles2_v16(vbo, vertex + 1u, 0.0f, 0.0f, 0.0f, 0u, 0.5f, 0.5f, 0u);
                trspk_vbo_write_vertex_gles2_v16(vbo, vertex + 2u, 0.0f, 0.0f, 0.0f, 0u, 0.5f, 0.5f, 0u);
            }
            continue;
        }

#if defined(TORIRS_BAKE_CHAIN_CAPTURE)
        es3_bake_capture_face(&face);
#endif
#if defined(TORIRS_BAKE_VERIFY)
        if( world_xyz )
        {
            struct TRSPK_ToriDrawBakeFaceVerts reference;
            trspk_toridraw_bake_face_handle(
                model_handle,
                face_index,
                &placement,
                renderer->scene,
                true,
                TRSPK_BAKE_COLOR_ARGB,
                &reference);
            struct BakeChainFace a = bake_chain_face(&face), b = bake_chain_face(&reference);
            if( memcmp(&a, &b, sizeof(a)) )
            {
                fprintf(stderr, "bake verification FAILED\n");
                abort();
            }
            static unsigned matched = 0;
            if( (++matched % 10000) == 0 )
                fprintf(stderr, "bake verification: %u real faces matched\n", matched);
        }
#endif
        es3_bake_face_atlas(renderer, &face, &atlas);
        /* The 16-byte vertex names its atlas tile as one slot number; the
         * scroll bytes are the tile's (es3_bake_face_atlas set the table),
         * never the vertex's. */
        tile = (uint8_t)(atlas.tile_row * ES3_ATLAS_COLS + atlas.tile_col);

        if( !ordered_painter )
            trspk_triangles_set(triangles, trspk_triangles_index_from_vertex(vertex), atlas.config);
        trspk_vbo_write_vertex_gles2_v16(vbo, vertex, face.wx_a, face.wy_a, face.wz_a,
            es3_argb_to_rgba_bytes(face.argb_a), atlas.u[0], atlas.v[0], tile);
        trspk_vbo_write_vertex_gles2_v16(vbo, vertex + 1u, face.wx_b, face.wy_b, face.wz_b,
            es3_argb_to_rgba_bytes(face.argb_b), atlas.u[1], atlas.v[1], tile);
        trspk_vbo_write_vertex_gles2_v16(vbo, vertex + 2u, face.wx_c, face.wy_c, face.wz_c,
            es3_argb_to_rgba_bytes(face.argb_c), atlas.u[2], atlas.v[2], tile);
    }
    /* Once for the model rather than three times per face -- and as a RANGE,
     * because this model is the only part of a shared retained buffer that
     * changed. */
#if defined(TORIRS_BAKE_CHAIN_CAPTURE)
    es3_bake_capture_end();
#endif
#if defined(TORIRS_BAKE_VERIFY)
    if( ordered_painter && world_xyz && !full_model->face_textures )
    {
        /* Verify the entire ordered direct stream, including placeholders,
         * against the generic final vertex writer above. The normal fast
         * return is suppressed in this diagnostic so both paths execute. */
        size_t bytes = (size_t)written_count * 3u * sizeof(struct TRSPK_VertexGLES2V16);
        struct TRSPK_VertexGLES2V16* direct = ToriMem_Alloc(ToriMem_Renderer(), bytes ? bytes : 1u);
        /* This renderer declines the packed encoder, so the generic writer
         * above IS the answer; the comparison below is against itself and is
         * kept only so the diagnostic builds on every lane. */
        trspk_toridraw_gles2v16_untextured(
            full_model, face_order, written_count, world_xyz, direct);
        if( memcmp(direct, trspk_vbo_span(vbo, vertex_base, written_count * 3u), bytes) )
        {
            fprintf(stderr, "direct bake verification FAILED: %u ordered faces\n", written_count);
            abort();
        }
        memcpy(trspk_vbo_span(vbo, vertex_base, written_count * 3u), direct, bytes);
        ToriMem_Free(ToriMem_Renderer(), direct);
        static unsigned matched_models, matched_faces;
        matched_faces += written_count;
        if( (++matched_models % 100u) == 0u )
            fprintf(
                stderr,
                "direct bake verification: %u models, %u packed faces matched\n",
                matched_models,
                matched_faces);
    }
#endif
    trspk_vbo_mark_dirty_range(vbo, vertex_base, written_count * 3u);
    return true;
}

/*
 * A slot in `group`'s arena for one pose of `face_count` faces, replacing the
 * pose's old slot when `update_pose_table`: the vertex base to bake at, or
 * UINT32_MAX. Every renderer's arena bake is this, its own bake, then
 * es3_arena_commit.
 */
uint32_t
es3_arena_reserve(
    struct ES3ModelGroup* group,
    int element_id,
    int anim_index,
    int pose_id,
    int face_count,
    bool update_pose_table)
{
    uint32_t vertex_count;
    int arena_element_id;
    int arena_pose_id;
    uint32_t slot_index;
    const struct TRSPK_ModelSlot* model_slot;

    assert(group);
    assert(group->arena);
    assert(group->vbo_cpu);
    if( face_count <= 0 || (uint32_t)face_count > UINT32_MAX / 3u )
        return UINT32_MAX;
    vertex_count = (uint32_t)face_count * 3u;
    anim_index = es3_clampi(anim_index, 0, TRSPK_POSE_TRACK_COUNT - 1);
    if( pose_id < 0 )
        pose_id = 0;
    if( pose_id > (INT_MAX - anim_index) / TRSPK_POSE_TRACK_COUNT )
        return UINT32_MAX;
    arena_element_id = element_id >= 0 ? element_id : 0;
    arena_pose_id = pose_id * TRSPK_POSE_TRACK_COUNT + anim_index;
    if( update_pose_table && element_id >= 0 )
    {
        uint32_t old_slot = trspk_modelarena_find(group->arena, arena_element_id, arena_pose_id);
        if( old_slot != TRSPK_MODELSLOT_NULL_IDX )
            trspk_modelarena_unload(group->arena, old_slot);
    }
    slot_index = trspk_modelarena_load(group->arena, arena_element_id, arena_pose_id, vertex_count);
    model_slot = trspk_modelarena_get(group->arena, slot_index);
    if( !model_slot )
        return UINT32_MAX;
    return model_slot->vertex_base;
}

/* The baked pose is the one the pose table names from now on (when
 * `update_pose_table`), and the world build no longer does. */
void
es3_arena_commit(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t vertex_base,
    bool update_pose_table)
{
    assert(renderer);
    if( !update_pose_table || element_id < 0 )
        return;
    anim_index = es3_clampi(anim_index, 0, TRSPK_POSE_TRACK_COUNT - 1);
    if( pose_id < 0 )
        pose_id = 0;
    trspk_pose_table_set(&renderer->poses, element_id, anim_index, pose_id, vertex_base);
    es3_batch_detach(renderer, element_id);
}

uint32_t
es3_bake_into_arena_os1(
    struct TRSPK_Renderer_ES3* renderer,
    struct ES3ModelGroup* group,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle model_handle,
    const struct ToriDraw_Position* world_position,
    bool update_pose_table)
{
    uint32_t const vertex_base = es3_arena_reserve(group, element_id, anim_index,
        pose_id, trspk_toridraw_face_count(model_handle), update_pose_table);
    if( vertex_base == UINT32_MAX ||
        !es3_bake_pose_vertices_os1(renderer, group->vbo_cpu, &group->triangles, vertex_base,
            model_handle, world_position, NULL, 0, false) )
        return UINT32_MAX;
    es3_arena_commit(renderer, element_id, anim_index, pose_id, vertex_base, update_pose_table);
    return vertex_base;
}

bool
es3_model_unload(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id)
{
    assert(renderer);
    /* The arena's copy goes here; the batch's stays in its pages until the
     * next build, but no draw resolves this element to it again. Nor is a
     * pose of its announced tracks baked from a model that may be gone. */
    es3_batch_detach(renderer, element_id);
    trspk_anim_track_forget_element(&renderer->anim_tracks, element_id);
    if( element_id < 0 || !renderer->groups[TRSPK_VBO_GROUP_STATIC].arena ||
        !es3_pose_element_is_retained(renderer, element_id) )
        return false;
    trspk_modelarena_unload_element(renderer->groups[TRSPK_VBO_GROUP_STATIC].arena, element_id);
    trspk_pose_table_remove_element(&renderer->poses, element_id);
    return true;
}

bool
es3_animation_track_unload(
    struct TRSPK_Renderer_ES3* renderer,
    int element_id,
    int anim_index)
{
    struct TRSPK_ModelArena* arena;
    uint32_t slot_index;
    assert(renderer);
    if( element_id < 0 || anim_index < 0 || anim_index >= TRSPK_POSE_TRACK_COUNT )
        return false;
    /* Announced but never drawn is still announced: forgotten either way. */
    trspk_anim_track_forget(&renderer->anim_tracks, element_id, anim_index);
    arena = renderer->groups[TRSPK_VBO_GROUP_STATIC].arena;
    if( !arena || !es3_pose_track_is_retained(renderer, element_id, anim_index) )
        return false;
    for( slot_index = 0u; slot_index < arena->slot_count; slot_index++ )
    {
        const struct TRSPK_ModelSlot* slot = &arena->slots[slot_index];
        if( trspk_modelslot_is_alive(slot) && slot->element_id == element_id &&
            slot->pose_id % TRSPK_POSE_TRACK_COUNT == anim_index )
            trspk_modelarena_unload(arena, slot_index);
    }
    trspk_pose_table_remove_track(&renderer->poses, element_id, anim_index);
    return true;
}


/*
 * Whether ANIM_LOAD's command can be baked at all, and which pose track it
 * names. The track index is clamped here so every caller keys the arena,
 * the pose table and its own bookkeeping with the same number.
 */
bool
es3_animation_load_check(
    const struct ToriRS_RenderCommand_AnimLoad* command,
    int* out_anim_index)
{
    assert(command);
    assert(out_anim_index);
    if( command->element_id < 0 || !command->animation || command->animation->frame_count <= 0 ||
        !ToriDraw_ModelKindIsFull(command->model.kind) || !command->model.u.model.model )
        return false;
    if( !command->animation->skeletal &&
        (!command->animation->base || !command->animation->frames) )
        return false;
    *out_anim_index = es3_clampi(command->anim_index, 0, TRSPK_POSE_TRACK_COUNT - 1);
    return true;
}

/*
 * One frame of the command's animation, posed into a throwaway model at
 * render scale. Never NULL; the caller bakes it and then ToriDraw_ModelFree's
 * it. Valid only for a command es3_animation_load_check accepted.
 */
struct ToriDraw_Model*
es3_animation_pose_frame(
    const struct ToriRS_RenderCommand_AnimLoad* command,
    int frame)
{
    struct ToriDraw_Animation* animation;
    struct ToriDraw_SkeletalAnim* skeletal;
    struct ToriDraw_Model* source;
    struct ToriDraw_Model* baked;
    bool posed = false;

    assert(command);
    assert(command->animation);
    assert(frame >= 0);
    assert(frame < command->animation->frame_count);
    animation = command->animation;
    skeletal = animation->skeletal;
    source = command->model.u.model.model;
    baked = ToriDraw_ModelCopy(source);
    assert(baked);
    const struct ToriDraw_ModelCold* source_bind = ToriDraw_ModelColdRead(source);
    /* ModelCopy copies the current vertices, not the captured rest arrays;
     * seed the copy from the source's rest pose when one exists. */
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
    if( skeletal )
    {
        int skeletal_frame = frame < skeletal->frame_count ? frame : 0;
        if( skeletal->frame_count > 0 && ToriDraw_SkeletalTrackBaked(&skeletal->palette) &&
            skin->animaya_vertex_count > 0 && skin->animaya_group_counts &&
            skin->animaya_groups && skin->animaya_scales )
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
    /* Every pose that DID run has re-applied the model's post-animation
     * resize; the rest pose still has to be baked at render scale. */
    if( !posed )
        ToriDraw_ModelApplyPostTransforms(baked);
    return baked;
}

void
es3_animation_announce(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_AnimLoad* command,
    int anim_index)
{
    assert(renderer);
    assert(command);
    /* What baking the track's every frame into the arena used to do as a
     * side effect (es3_bake_into_arena): the build stops describing it. */
    es3_batch_detach(renderer, command->element_id);
    trspk_anim_track_announce(
        &renderer->anim_tracks,
        command->element_id,
        anim_index,
        command->model.u.model.model,
        command->animation,
        &command->world_position);
}

/*
 * The pose an announced track wants for this draw: the announced model's rest
 * pose, posed at `pose_id` -- what ANIM_LOAD would have baked for the frame.
 * NULL when the command names no announced track (or no such frame). The
 * caller bakes it under the track's announced id and placement (`out_track`)
 * and frees it. Every renderer's track bake is this, then its arena bake.
 */
struct ToriDraw_Model*
es3_track_pose_model(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    int anim_index,
    int pose_id,
    const struct TRSPK_AnimTrack** out_track)
{
    const struct TRSPK_AnimTrack* track;
    struct ToriRS_RenderCommand_AnimLoad load;

    assert(renderer);
    assert(command);
    assert(out_track);
    if( !command->animation || command->element_id < 0 ||
        !ToriDraw_ModelKindIsFull(command->model.kind) || pose_id < 0 ||
        pose_id >= command->animation->frame_count )
        return NULL;
    track = trspk_anim_track_match(
        &renderer->anim_tracks,
        command->element_id,
        anim_index,
        command->model.u.model.model,
        command->animation);
    if( !track )
        return NULL;
    memset(&load, 0, sizeof(load));
    load.element_id = track->announced_id;
    load.anim_index = anim_index;
    load.animation = command->animation;
    load.model = command->model;
    load.world_position = track->world_position;
    *out_track = track;
    return es3_animation_pose_frame(&load, pose_id);
}

bool
es3_bake_track_pose_os1(
    struct TRSPK_Renderer_ES3* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    int anim_index,
    int pose_id,
    uint32_t* out_vertex_base,
    struct ToriDraw_Model** out_baked)
{
    const struct TRSPK_AnimTrack* track = NULL;
    struct ToriDraw_ModelHandle handle;
    struct ToriDraw_Model* baked;
    uint32_t vertex_base;

    assert(out_vertex_base);
    assert(out_baked);
    baked = es3_track_pose_model(renderer, command, anim_index, pose_id, &track);
    if( !baked )
        return false;
    memset(&handle, 0, sizeof(handle));
    handle.kind = TORIDRAWMK_MODEL;
    handle.u.model.model = baked;
    vertex_base = es3_bake_into_arena_os1(renderer, &renderer->groups[TRSPK_VBO_GROUP_STATIC],
        track->announced_id, anim_index, pose_id, handle, &track->world_position, true);
    if( vertex_base == UINT32_MAX )
    {
        ToriDraw_ModelFree(baked);
        return false;
    }
    *out_vertex_base = vertex_base;
    *out_baked = baked;
    return true;
}

bool
es3_reserve_model_indices(struct TRSPK_Renderer_ES3* renderer, uint32_t needed)
{
    uint32_t* grown;
    uint32_t capacity;
    assert(renderer);
    if( needed <= renderer->model_index_capacity )
        return true;
    capacity = renderer->model_index_capacity ? renderer->model_index_capacity : 256u;
    while( capacity < needed )
    {
        if( capacity > UINT32_MAX / 2u )
        {
            capacity = needed;
            break;
        }
        capacity *= 2u;
    }
    grown = (uint32_t*)ToriMem_Realloc(ToriMem_Renderer(), renderer->model_indices, (size_t)capacity * sizeof(*grown));
    assert(grown);
    renderer->model_indices = grown;
    renderer->model_index_capacity = capacity;
    return true;
}

/* ---- vertex streams ------------------------------------------------------------- */

/*
 * The world vertex layouts, specified into whatever VAO is bound, one per
 * vertex: os1 (the painter's and the depth renderer's: the 16-byte vertex,
 * read as the Post-TFA common one is), os235sailing (the old 28-byte float
 * vertex and the face's depth bias), os241tfa (16-byte common, 32-byte
 * projector).
 *
 * Offsets are from the start of the buffer and never move: an index is
 * 32-bit and reaches the whole buffer, so nothing here is re-pointed to
 * select a page the way the ES2 renderer's binder is. The tile/scroll word
 * is read with glVertexAttribIPointer -- the shader receives a uvec4 and
 * does no de-normalising multiply -- which is a GLES3 entry point with no
 * ES2 equivalent. os235sailing begins with the old 28-byte float vertex, whose
 * four attributes are es3_specify_world_layout_common.
 */
static void
es3_specify_world_layout_common(uint32_t byte_offset, GLsizei stride)
{
    glEnableVertexAttribArray(ES3_ATTRIB_POSITION);
    glVertexAttribPointer(
        ES3_ATTRIB_POSITION,
        3,
        GL_FLOAT,
        GL_FALSE,
        stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct TRSPK_VertexGLES2Os1, position)));
    glEnableVertexAttribArray(ES3_ATTRIB_COLOR);
    glVertexAttribPointer(
        ES3_ATTRIB_COLOR,
        4,
        GL_UNSIGNED_BYTE,
        GL_TRUE,
        stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct TRSPK_VertexGLES2Os1, rgba)));
    glEnableVertexAttribArray(ES3_ATTRIB_TEXCOORD);
    glVertexAttribPointer(
        ES3_ATTRIB_TEXCOORD,
        2,
        GL_FLOAT,
        GL_FALSE,
        stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct TRSPK_VertexGLES2Os1, texcoord)));
    glEnableVertexAttribArray(ES3_ATTRIB_TEXINFO);
    glVertexAttribIPointer(
        ES3_ATTRIB_TEXINFO,
        4,
        GL_UNSIGNED_BYTE,
        stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct TRSPK_VertexGLES2Os1, tile_col)));
}

/* The face's depth bias, a signed byte the shader receives as an int. */
static void
es3_specify_world_bias(uint32_t byte_offset, GLsizei stride)
{
    glEnableVertexAttribArray(ES3_ATTRIB_BIAS);
    glVertexAttribIPointer(
        ES3_ATTRIB_BIAS,
        1,
        GL_BYTE,
        stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct TRSPK_VertexES3Os235Sailing, depth_bias)));
}

static void
es3_specify_world_layout_os235sailing(uint32_t byte_offset)
{
    GLsizei const stride = (GLsizei)sizeof(struct TRSPK_VertexES3Os235Sailing);
    es3_specify_world_layout_common(byte_offset, stride);
    es3_specify_world_bias(byte_offset, stride);
}

/* The Post-TFA vertices' position: x, y, z and the bias/cell word, one
 * 4 x int16 INTEGER attribute (the shader reads an ivec4), and the colour. */
static void
es3_specify_world_layout_os241_head(uint32_t byte_offset, GLsizei stride)
{
    glEnableVertexAttribArray(ES3_ATTRIB_POSITION);
    glVertexAttribIPointer(ES3_ATTRIB_POSITION, 4, GL_SHORT, stride, (const void*)(uintptr_t)byte_offset);
    glEnableVertexAttribArray(ES3_ATTRIB_COLOR);
    glVertexAttribPointer(ES3_ATTRIB_COLOR, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct TRSPK_VertexES3Os241Tfa, rgba)));
    glDisableVertexAttribArray(ES3_ATTRIB_TEXINFO);
    glDisableVertexAttribArray(ES3_ATTRIB_BIAS);
}

/* The COMMON vertex: the baked texcoord, s3.11 read as two floats (the shader
 * scales); the projector off, reading its constant zero. */
static void
es3_specify_world_layout_os241tfa(uint32_t byte_offset)
{
    GLsizei const stride = (GLsizei)sizeof(struct TRSPK_VertexES3Os241Tfa);
    es3_specify_world_layout_os241_head(byte_offset, stride);
    glEnableVertexAttribArray(ES3_ATTRIB_TEXCOORD);
    glVertexAttribPointer(ES3_ATTRIB_TEXCOORD, 2, GL_SHORT, GL_FALSE, stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct TRSPK_VertexES3Os241Tfa, texcoord)));
    glDisableVertexAttribArray(ES3_ATTRIB_PROJECTOR_A);
    glDisableVertexAttribArray(ES3_ATTRIB_PROJECTOR_B);
    glDisableVertexAttribArray(ES3_ATTRIB_PROJECTOR_C);
}

/* The painter's and the depth renderer's 16-byte vertex (struct
 * TRSPK_VertexGLES2V16): the common vertex's bytes, read the same way -- x, y,
 * z and the tile as one 4 x int16 integer attribute, RGBA8, the s3.11
 * texcoord (static-asserted alike at the top of this file). Its program
 * declares no projector, so the disabled projector attributes are not read. */
static void
es3_specify_world_layout_os1(uint32_t byte_offset)
{
    es3_specify_world_layout_os241tfa(byte_offset);
}

/* The PROJECTOR vertex: its ten int16 as short4 + short4 + short2 (every one a
 * format D3D11 binds as it is); the texcoord off, reading its constant. */
static void
es3_specify_world_layout_os241tfa_projector(uint32_t byte_offset)
{
    GLsizei const stride = (GLsizei)sizeof(struct TRSPK_VertexES3Os241TfaProjector);
    uint32_t const projector = byte_offset + (uint32_t)offsetof(struct TRSPK_VertexES3Os241TfaProjector, projector_p);
    es3_specify_world_layout_os241_head(byte_offset, stride);
    glDisableVertexAttribArray(ES3_ATTRIB_TEXCOORD);
    glEnableVertexAttribArray(ES3_ATTRIB_PROJECTOR_A);
    glVertexAttribPointer(ES3_ATTRIB_PROJECTOR_A, 4, GL_SHORT, GL_FALSE, stride, (const void*)(uintptr_t)projector);
    glEnableVertexAttribArray(ES3_ATTRIB_PROJECTOR_B);
    glVertexAttribPointer(
        ES3_ATTRIB_PROJECTOR_B, 4, GL_SHORT, GL_FALSE, stride, (const void*)(uintptr_t)(projector + 8u));
    glEnableVertexAttribArray(ES3_ATTRIB_PROJECTOR_C);
    glVertexAttribPointer(
        ES3_ATTRIB_PROJECTOR_C, 2, GL_SHORT, GL_FALSE, stride, (const void*)(uintptr_t)(projector + 16u));
}

/*
 * What a DISABLED attribute reads: its current value, which is context state,
 * not a vertex array object's. The Post-TFA common vertex leaves the projector
 * off and the projector vertex leaves the texcoord off: the projector must read
 * zero, the texcoord the 0.5, 0.5 an untextured face bakes -- and the GL default is (0, 0, 0, 1), whose 1 lands in U.x and would
 * send every common face down the projector path. Set once, as the context is
 * made (es3_init_gl: a lost context comes back through it); nothing else
 * writes these values: every other layout enables what it reads.
 */
void
es3_world_attrib_constants(void)
{
    /* 0.5, 0.5 in s3.11: the white tile's centre, an untextured face's. */
    glVertexAttrib4f(ES3_ATTRIB_TEXCOORD, 1024.0f, 1024.0f, 0.0f, 1.0f);
    glVertexAttrib4f(ES3_ATTRIB_PROJECTOR_A, 0.0f, 0.0f, 0.0f, 0.0f);
    glVertexAttrib4f(ES3_ATTRIB_PROJECTOR_B, 0.0f, 0.0f, 0.0f, 0.0f);
    glVertexAttrib4f(ES3_ATTRIB_PROJECTOR_C, 0.0f, 0.0f, 0.0f, 0.0f);
    glVertexAttrib4f(ES3_ATTRIB_ZONE_ORIGIN, 0.0f, 0.0f, 0.0f, 0.0f);
}

/*
 * Bind a vertex array object through the state cache.
 *
 * GLES3 keeps the ELEMENT array binding inside the VAO, so changing VAO
 * also changes which index buffer is current. Both caches are invalidated
 * here and the callers that need either re-establish it.
 */
void
es3_bind_vao(struct TRSPK_Renderer_ES3* renderer, GLuint vao)
{
    assert(renderer);
    if( renderer->vao_bound == vao )
        return;
    glBindVertexArray(vao);
    renderer->vao_bound = vao;
    /* The array binding is context state that the VAO's attribute setup
     * overwrites, so it is genuinely unknown after a switch. The ELEMENT
     * binding is not: it belongs to the VAO now bound, and is tracked per VAO
     * (vao_element_buffer) precisely so a switch costs nothing. */
    renderer->bound_array_buffer = 0u;
}

/*
 * The vertex array object for one world binding.
 *
 * Built the first time the binding has a GPU buffer and re-specified only
 * when that buffer OBJECT changes -- a stream set rotating to the next
 * frame's buffer, or a retained buffer recreated by a grow. In the steady
 * state a stream change is one glBindVertexArray instead of the four
 * glVertexAttribPointer calls the ES2 renderer issues, each of which is a
 * call across the JavaScript boundary in a browser.
 */
/*
 * The vertex array object for one world binding.
 *
 * Built the first time the binding has a GPU buffer and re-specified only
 * when that buffer object or the binding's per-frame base vertex changes: a
 * stream set rotating to the next frame's buffer, a retained buffer
 * recreated by a grow, or a per-frame stream landing at a new offset. Both
 * are once-a-frame events, so in the steady state a stream change is one
 * glBindVertexArray -- where the ES2 renderer re-issues four
 * glVertexAttribPointer calls, each of them a call across the JavaScript
 * boundary in a browser, hundreds of times a frame.
 *
 * Indices are relative to the base this binds at, which for the two
 * retained bindings is zero: a 32-bit index addresses the whole buffer, so
 * unlike the ES2 renderer nothing here re-points to reach a page.
 */
/*
 * The binding's VAO bound, its buffer and offset found: true with
 * *out_respecify when the VAO's attribute pointers must be (re)written for
 * them -- the caller writes its own vertex's layout, then calls
 * es3_bind_stream_done. False when the binding has no GPU buffer.
 */
static bool
es3_bind_stream_vao(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding,
    GLuint* out_buffer,
    uint32_t* out_byte_offset,
    bool* out_respecify)
{
    GLuint buffer;
    uint32_t base_vertex;
    uint64_t byte_offset;
    assert(renderer);
    assert(binding < ES3_BINDING_COUNT);
    if( binding < TRSPK_VBO_GROUP_COUNT )
    {
        buffer = renderer->groups[binding].vbo_gpu;
        base_vertex = renderer->groups[binding].gpu_base_vertex;
    }
    else if( es3_binding_is_static_page(binding) )
    {
        buffer = (GLuint)trspk_bake_page_buffer(&renderer->bake, binding - ES3_STATIC_PAGE_BINDING);
        base_vertex = 0u;
    }
    else if( es3_binding_is_zone(binding) )
    {
        /* A zone's own buffer (core/trspk_zone.h), its indices from 0. */
        buffer = (GLuint)trspk_zone_get(renderer->bake.zones, binding - ES3_ZONE_BINDING)->buffer;
        base_vertex = 0u;
    }
    else if( es3_binding_is_zone_projector(binding) )
    {
        /* The same buffer, read as Post-TFA projector vertices from 0. */
        buffer = (GLuint)trspk_zone_get(renderer->bake.zones, binding - ES3_ZONE_PROJECTOR_BINDING)->buffer;
        base_vertex = 0u;
    }
    else if( es3_binding_is_world(binding) )
    {
        buffer = (GLuint)trspk_bake_arena_buffer(&renderer->bake, TRSPK_BAKE_SIDE_WORLD, binding - ES3_WORLD_BINDING);
        base_vertex = 0u;
    }
    else if( es3_binding_is_world_projector(binding) )
    {
        /* The same arena's buffer, read as projector vertices from 0. */
        buffer = (GLuint)trspk_bake_arena_buffer(
            &renderer->bake, TRSPK_BAKE_SIDE_WORLD, binding - ES3_WORLD_PROJECTOR_BINDING);
        base_vertex = 0u;
    }
    else if( binding == ES3_FRAME_STREAM_BINDING )
    {
        buffer = renderer->frame_stream_vbo;
        base_vertex = renderer->frame_stream_gpu_base;
    }
    else
        return false;
    if( !buffer )
        return false;
    byte_offset = (uint64_t)base_vertex *
                  (binding < TRSPK_VBO_GROUP_COUNT ? renderer->group_vertex_size : renderer->vertex_size);
    assert(byte_offset <= (uint64_t)INT32_MAX);
    if( !renderer->vao_world[binding] )
    {
        glGenVertexArrays(1, &renderer->vao_world[binding]);
        if( !renderer->vao_world[binding] )
            return false;
        renderer->vao_world_buffer[binding] = 0u;
        renderer->vao_element_buffer[binding] = 0u;
    }
    es3_bind_vao(renderer, renderer->vao_world[binding]);
    *out_buffer = buffer;
    *out_byte_offset = (uint32_t)byte_offset;
    *out_respecify = renderer->vao_world_buffer[binding] != buffer ||
                     renderer->vao_world_base[binding] != (uint32_t)byte_offset;
    if( *out_respecify )
    {
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        renderer->bound_array_buffer = buffer;
    }
    return true;
}

static void
es3_bind_stream_done(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding,
    GLuint buffer,
    uint32_t byte_offset)
{
    renderer->vao_world_buffer[binding] = buffer;
    renderer->vao_world_base[binding] = byte_offset;
    renderer->stream_buffer = buffer;
    renderer->stream_byte_offset = byte_offset;
    renderer->stream_layout = ES3_STREAM_WORLD;
    /* Where this binding's vertices are placed: a zone's origin, else 0. */
    es3_zone_origin_apply(renderer, binding);
}

/* Bind `binding` for a world draw, in each vertex's layout: the painter's and
 * the depth renderer's (os1), Sailing OSRS's, Post-TFA OSRS's. */
bool
es3_bind_stream_os1(struct TRSPK_Renderer_ES3* renderer, uint32_t binding)
{
    GLuint buffer;
    uint32_t byte_offset;
    bool respecify;
    if( !es3_bind_stream_vao(renderer, binding, &buffer, &byte_offset, &respecify) )
        return false;
    if( respecify )
        es3_specify_world_layout_os1(byte_offset);
    es3_bind_stream_done(renderer, binding, buffer, byte_offset);
    return true;
}

bool
es3_bind_stream_os235sailing(struct TRSPK_Renderer_ES3* renderer, uint32_t binding)
{
    GLuint buffer;
    uint32_t byte_offset;
    bool respecify;
    if( !es3_bind_stream_vao(renderer, binding, &buffer, &byte_offset, &respecify) )
        return false;
    if( respecify )
        es3_specify_world_layout_os235sailing(byte_offset);
    es3_bind_stream_done(renderer, binding, buffer, byte_offset);
    return true;
}

bool
es3_bind_stream_os241tfa(struct TRSPK_Renderer_ES3* renderer, uint32_t binding)
{
    GLuint buffer;
    uint32_t byte_offset;
    bool respecify;
    if( !es3_bind_stream_vao(renderer, binding, &buffer, &byte_offset, &respecify) )
        return false;
    /* The model groups, the static group's pages and an arena's projector
     * stream are projector vertices; an arena itself is common ones. */
    if( respecify && (binding < ES3_WORLD_BINDING || es3_binding_is_world_projector(binding)) )
        es3_specify_world_layout_os241tfa_projector(byte_offset);
    else if( respecify )
        es3_specify_world_layout_os241tfa(byte_offset);
    es3_bind_stream_done(renderer, binding, buffer, byte_offset);
    return true;
}

/*
 * The 2D stream's two layouts, each in its own vertex array object over this
 * frame's UI buffer.
 *
 * The 2D stream is a RING: a flush appends at a byte offset that moves
 * through the frame, so unlike the world layouts these attribute pointers
 * really do have to follow an offset. GLES3 keeps that offset inside the
 * VAO, so the re-specification happens once per (layout, offset) change into
 * a VAO that is then bound by name -- and, crucially, switching between the
 * UI layout and the rotmask layout costs one bind rather than four pointer
 * calls plus the enable/disable dance the shared fourth attribute slot needs
 * on ES2.
 */
static GLuint
es3_ui_vao_ensure(GLuint* vao)
{
    if( !*vao )
        glGenVertexArrays(1, vao);
    return *vao;
}

void
es3_bind_ui_stream(struct TRSPK_Renderer_ES3* renderer, uint32_t byte_offset)
{
    const GLsizei stride = (GLsizei)sizeof(struct ES3VertexUI);
    assert(renderer);
    if( !es3_ui_vao_ensure(&renderer->vao_ui) )
        return;
    es3_bind_vao(renderer, renderer->vao_ui);
    if( renderer->vao_ui_buffer == renderer->ui_vbo && renderer->vao_ui_offset == byte_offset )
    {
        renderer->stream_layout = ES3_STREAM_UI;
        return;
    }
    glBindBuffer(GL_ARRAY_BUFFER, renderer->ui_vbo);
    renderer->bound_array_buffer = renderer->ui_vbo;
    glEnableVertexAttribArray(ES3_ATTRIB_POSITION);
    glVertexAttribPointer(
        ES3_ATTRIB_POSITION,
        3,
        GL_FLOAT,
        GL_FALSE,
        stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES3VertexUI, x)));
    glEnableVertexAttribArray(ES3_ATTRIB_TEXCOORD);
    glVertexAttribPointer(
        ES3_ATTRIB_TEXCOORD,
        2,
        GL_FLOAT,
        GL_FALSE,
        stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES3VertexUI, u)));
    glEnableVertexAttribArray(ES3_ATTRIB_COLOR);
    glVertexAttribPointer(
        ES3_ATTRIB_COLOR,
        4,
        GL_UNSIGNED_BYTE,
        GL_TRUE,
        stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES3VertexUI, rgba)));
    glEnableVertexAttribArray(ES3_ATTRIB_TEXINFO);
    glVertexAttribPointer(
        ES3_ATTRIB_TEXINFO,
        1,
        GL_FLOAT,
        GL_FALSE,
        stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES3VertexUI, sel)));
    renderer->vao_ui_buffer = renderer->ui_vbo;
    renderer->vao_ui_offset = byte_offset;
    renderer->stream_buffer = renderer->ui_vbo;
    renderer->stream_byte_offset = byte_offset;
    renderer->stream_layout = ES3_STREAM_UI;
}

void
es3_bind_rotmask_stream(struct TRSPK_Renderer_ES3* renderer, uint32_t byte_offset)
{
    const GLsizei stride = (GLsizei)sizeof(struct ES3VertexRotmask);
    assert(renderer);
    if( !es3_ui_vao_ensure(&renderer->vao_rotmask) )
        return;
    es3_bind_vao(renderer, renderer->vao_rotmask);
    if( renderer->vao_rotmask_buffer == renderer->ui_vbo &&
        renderer->vao_rotmask_offset == byte_offset )
    {
        renderer->stream_layout = ES3_STREAM_ROTMASK;
        return;
    }
    glBindBuffer(GL_ARRAY_BUFFER, renderer->ui_vbo);
    renderer->bound_array_buffer = renderer->ui_vbo;
    glEnableVertexAttribArray(ES3_ATTRIB_POSITION);
    glVertexAttribPointer(
        ES3_ATTRIB_POSITION,
        3,
        GL_FLOAT,
        GL_FALSE,
        stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES3VertexRotmask, x)));
    glEnableVertexAttribArray(ES3_ATTRIB_TEXCOORD);
    glVertexAttribPointer(
        ES3_ATTRIB_TEXCOORD,
        2,
        GL_FLOAT,
        GL_FALSE,
        stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES3VertexRotmask, u)));
    glEnableVertexAttribArray(ES3_ATTRIB_COLOR);
    glVertexAttribPointer(
        ES3_ATTRIB_COLOR,
        4,
        GL_UNSIGNED_BYTE,
        GL_TRUE,
        stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES3VertexRotmask, rgba)));
    /* The mask uv shares the fourth attribute slot with the world's texinfo
     * and the UI's sampler select. On ES2 that sharing is a hazard -- the
     * slot is context state, so a layout change has to re-enable it by hand
     * and a mistake there silently feeds the shader a constant. Here each
     * layout owns a VAO and the slot is described once per layout. */
    glEnableVertexAttribArray(ES3_ATTRIB_MASK_TEXCOORD);
    glVertexAttribPointer(
        ES3_ATTRIB_MASK_TEXCOORD,
        2,
        GL_FLOAT,
        GL_FALSE,
        stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES3VertexRotmask, mask_u)));
    renderer->vao_rotmask_buffer = renderer->ui_vbo;
    renderer->vao_rotmask_offset = byte_offset;
    renderer->stream_buffer = renderer->ui_vbo;
    renderer->stream_byte_offset = byte_offset;
    renderer->stream_layout = ES3_STREAM_ROTMASK;
}

/*
 * The 2D ring. Every flush appends at the head instead of rewriting offset
 * 0, so the driver never has to synchronise a write against the draw that is
 * still reading. Wrapping orphans the whole buffer with glBufferData(NULL),
 * which is the ES2 idiom for "give me fresh storage, keep the old for the GPU".
 * `earlier_appends_drawn`: see es3_stream_set_append.
 */
uint32_t
es3_ring_upload(
    struct TRSPK_Renderer_ES3* renderer,
    const void* data,
    uint32_t bytes,
    bool earlier_appends_drawn)
{
    uint32_t offset;
    assert(renderer);
    assert(data);
    offset = es3_stream_set_append(
        &renderer->ui_stream,
        renderer->frame_slot,
        GL_ARRAY_BUFFER,
        ES3_UI_STREAM_INIT_BYTES,
        data,
        bytes,
        earlier_appends_drawn);
    renderer->ui_vbo = renderer->ui_stream.buffers[renderer->frame_slot];
    renderer->bound_array_buffer = renderer->ui_vbo;
    return offset;
}

/* ---- the world draw ------------------------------------------------------------- */

/*
 * The world pass's shared uniform block: the matrix and the texture clock.
 *
 * Uploaded ONCE per pass, before any world draw. The ES2 renderer cannot do
 * this -- a uniform there is program state, so it re-sends the matrix every
 * time the draw loop switches between the plain and the cutout program --
 * and the block is also what makes those switches cheap enough to stop
 * thinking about.
 *
 * The layout is std140: a mat4 followed by a vec4 whose x is the clock. The
 * clock is reduced modulo 128 on the CPU because speed / 128 texels per tick
 * means the scroll repeats every 128 ticks, and a float clock that never
 * grows past 128 keeps the fract() in the shader exact.
 */
void
es3_world_block_upload(struct TRSPK_Renderer_ES3* renderer)
{
    /* 24 floats (matrix, clock, eye), then the scroll table: 256 tiles of two
     * bytes in 32 uvec4 (es3_shaders.h, u_tile_anim). */
    float block[24 + ES3_ATLAS_SLOTS / 2u];
    assert(renderer);
    if( !renderer->world_ubo )
    {
        glGenBuffers(1, &renderer->world_ubo);
        assert(renderer->world_ubo);
        glBindBuffer(GL_UNIFORM_BUFFER, renderer->world_ubo);
        glBufferData(GL_UNIFORM_BUFFER, (GLsizeiptr)sizeof(block), NULL, GL_DYNAMIC_DRAW);
        glBindBufferBase(GL_UNIFORM_BUFFER, ES3_WORLD_BLOCK_BINDING, renderer->world_ubo);
    }
    memcpy(block, renderer->model_view_projection, 16u * sizeof(float));
    block[16] = (float)fmod(renderer->frame_clock, 128.0);
    block[17] = renderer->world_block_osrs_depth;
    block[18] = 0.0f;
    block[19] = 0.0f;
    /* The eye, in the space the world is baked in: the OSRS world shader's
     * texture rays start here. A trailing vec4 the other world programs do
     * not declare, which std140 allows. */
    block[20] = renderer->world_block_eye[0];
    block[21] = renderer->world_block_eye[1];
    block[22] = renderer->world_block_eye[2];
    block[23] = 1.0f;
    _Static_assert(sizeof(renderer->tile_anim) == (ES3_ATLAS_SLOTS / 2u) * sizeof(float), "the table fills its words");
    memcpy(&block[24], renderer->tile_anim, sizeof(renderer->tile_anim));
    glBindBuffer(GL_UNIFORM_BUFFER, renderer->world_ubo);
    glBufferSubData(GL_UNIFORM_BUFFER, 0, (GLsizeiptr)sizeof(block), block);
}

void
es3_use_world_program(
    struct TRSPK_Renderer_ES3* renderer,
    bool cutout)
{
    const struct ES3Program* program;
    assert(renderer);
    /* Always the fast pair on this renderer: the slow programs were the
     * control arm of TORIRS_ES3_FAST_SHADER, which defaulted on everywhere.
     * @see the shader note in 3rd/trspk/es3/es3_shaders.h. */
    program = cutout ? &renderer->program_world_fast_cutout : &renderer->program_world_fast_plain;
    es3_use_program(renderer, program);
    es3_bind_texture0(renderer, renderer->atlas_texture);
}

bool
es3_upload_geometry(struct TRSPK_Renderer_ES3* renderer)
{
    uint32_t group;
    assert(renderer);
    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
        if( !es3_upload_group(renderer, &renderer->groups[group]) )
            return false;
    return es3_upload_world(renderer);
}

/* ---- the draw sequence and the two per-frame rings -------------------------------- */

void
es3_sequence_reset(struct TRSPK_Renderer_ES3* renderer)
{
    assert(renderer);
    renderer->draw_item_count = 0u;
    renderer->ibo_staging_count = 0u;
    renderer->frame_stream_count = 0u;
    /* The staging only ever grew: 0.2 -> 1.0 MB over 40 rebuilds between two
     * ordinary scenes (logs/taskq/heap512). Freed now and then while empty,
     * it regrows within a frame to what the scene in view asks for. */
    if( ++renderer->ibo_staging_resets >= ES3_QUEUE_TRIM_RESETS )
    {
        renderer->ibo_staging_resets = 0u;
        ToriMem_Free(ToriMem_Renderer(), renderer->ibo_staging);
        renderer->ibo_staging = NULL;
        renderer->ibo_staging_capacity = 0u;
    }
}

static struct ES3DrawItem*
es3_sequence_append(struct TRSPK_Renderer_ES3* renderer)
{
    if( renderer->draw_item_count >= renderer->draw_item_capacity )
    {
        uint32_t capacity = renderer->draw_item_capacity ? renderer->draw_item_capacity * 2u
                                                         : ES3_DRAW_ITEM_INIT;
        struct ES3DrawItem* grown = (struct ES3DrawItem*)ToriMem_Realloc(ToriMem_Renderer(),
            renderer->draw_items, (size_t)capacity * sizeof(*grown));
        assert(grown);
        renderer->draw_items = grown;
        renderer->draw_item_capacity = capacity;
    }
    return &renderer->draw_items[renderer->draw_item_count++];
}

static void
es3_sequence_commit_indexed_writes(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding,
    uint32_t index_min,
    uint32_t index_max,
    bool cutout,
    bool blended,
    unsigned writes,
    uint32_t index_count);

void
es3_sequence_push_indexed(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding,
    uint32_t index_min,
    uint32_t index_max,
    bool cutout,
    bool blended,
    const uint32_t* indices,
    uint32_t index_count)
{
    uint32_t* destination;
    assert(renderer);
    assert(indices);
    if( index_count == 0u )
        return;
    destination = es3_sequence_reserve_indexed(renderer, index_count);
    memcpy(destination, indices, (size_t)index_count * sizeof(*indices));
    es3_sequence_commit_indexed(
        renderer, binding, index_min, index_max, cutout, blended, index_count);
}

void
es3_sequence_push_indexed_writes(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding,
    uint32_t index_min,
    uint32_t index_max,
    bool cutout,
    bool blended,
    unsigned writes,
    const uint32_t* indices,
    uint32_t index_count)
{
    uint32_t* destination;
    assert(renderer);
    assert(indices);
    assert(writes <= ES3_WRITES_DEPTH);
    if( index_count == 0u )
        return;
    destination = es3_sequence_reserve_indexed(renderer, index_count);
    memcpy(destination, indices, (size_t)index_count * sizeof(*indices));
    es3_sequence_commit_indexed_writes(
        renderer, binding, index_min, index_max, cutout, blended, writes, index_count);
}

uint32_t*
es3_sequence_reserve_indexed(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t index_count)
{
    uint32_t needed;
    assert(renderer);
    needed = renderer->ibo_staging_count + index_count;
    if( needed > renderer->ibo_staging_capacity )
    {
        uint32_t capacity = renderer->ibo_staging_capacity ? renderer->ibo_staging_capacity
                                                           : ES3_GPU_BUFFER_INIT;
        uint32_t* grown;
        while( capacity < needed )
            capacity *= 2u;
        grown = (uint32_t*)ToriMem_Realloc(ToriMem_Renderer(), renderer->ibo_staging, (size_t)capacity * sizeof(*grown));
        assert(grown);
        renderer->ibo_staging = grown;
        renderer->ibo_staging_capacity = capacity;
    }
    return renderer->ibo_staging + renderer->ibo_staging_count;
}

static void
es3_sequence_commit_indexed_writes(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding,
    uint32_t index_min,
    uint32_t index_max,
    bool cutout,
    bool blended,
    unsigned writes,
    uint32_t index_count)
{
    struct ES3DrawItem* item;
    uint32_t needed;
    assert(renderer);
    assert(index_min <= index_max);
    if( index_count == 0u )
        return;
    needed = renderer->ibo_staging_count + index_count;
    assert(needed <= renderer->ibo_staging_capacity);
    /* Merge with the item before it when nothing about the draw changed.
     * There is no page to compare: an index reaches the whole buffer, so
     * two indexed runs into the same binding and program are one draw
     * however far apart in the buffer their geometry lies. The merged item
     * covers the union of the two vertex ranges. */
    item = renderer->draw_item_count ? &renderer->draw_items[renderer->draw_item_count - 1u]
                                     : NULL;
    if( item && item->indexed && item->binding == binding && item->cutout == (uint8_t)cutout &&
        item->blended == (uint8_t)blended && item->writes == (uint8_t)writes &&
        item->first + item->count == renderer->ibo_staging_count )
    {
        item->count += index_count;
        if( index_min < item->index_min )
            item->index_min = index_min;
        if( index_max > item->index_max )
            item->index_max = index_max;
    }
    else
    {
        item = es3_sequence_append(renderer);
        item->binding = binding;
        item->index_min = index_min;
        item->index_max = index_max;
        item->first = renderer->ibo_staging_count;
        item->count = index_count;
        item->indexed = 1u;
        item->cutout = (uint8_t)cutout;
        item->blended = (uint8_t)blended;
        item->writes = (uint8_t)writes;
    }
    renderer->ibo_staging_count = needed;
}

void
es3_sequence_commit_indexed(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding,
    uint32_t index_min,
    uint32_t index_max,
    bool cutout,
    bool blended,
    uint32_t index_count)
{
    es3_sequence_commit_indexed_writes(
        renderer, binding, index_min, index_max, cutout, blended, ES3_WRITES_COLOR_DEPTH,
        index_count);
}

void
es3_sequence_push_array(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t binding,
    uint32_t first,
    uint32_t count,
    bool cutout,
    bool blended)
{
    struct ES3DrawItem* item;
    assert(renderer);
    if( count == 0u )
        return;
    item = renderer->draw_item_count ? &renderer->draw_items[renderer->draw_item_count - 1u]
                                     : NULL;
    if( item && !item->indexed && item->binding == binding && item->cutout == (uint8_t)cutout &&
        item->blended == (uint8_t)blended && item->writes == ES3_WRITES_COLOR_DEPTH &&
        item->first + item->count == first )
    {
        item->count += count;
        return;
    }
    item = es3_sequence_append(renderer);
    item->binding = binding;
    item->index_min = 0u;
    item->index_max = 0u;
    item->first = first;
    item->count = count;
    item->indexed = 0u;
    item->cutout = (uint8_t)cutout;
    item->blended = (uint8_t)blended;
    item->writes = ES3_WRITES_COLOR_DEPTH;
}

uint32_t
es3_frame_stream_reserve(
    struct TRSPK_Renderer_ES3* renderer,
    uint32_t vertex_count)
{
    uint32_t first;
    assert(renderer);
    assert(renderer->frame_stream_cpu);
    /* A model's vertices are one pose: they may start the next page. */
    first = trspk_vbo_place(renderer->frame_stream_cpu, renderer->frame_stream_count, vertex_count);
    renderer->frame_stream_count = first + vertex_count;
    return first;
}

void
es3_frame_stream_upload(struct TRSPK_Renderer_ES3* renderer)
{
    uint32_t offset;
    if( renderer->frame_stream_count == 0u )
        return;
    offset = es3_stream_set_append_vbo(
        &renderer->frame_stream,
        renderer->frame_slot,
        GL_ARRAY_BUFFER,
        ES3_FRAME_STREAM_INIT_BYTES,
        renderer->frame_stream_cpu,
        0u,
        renderer->frame_stream_count);
    renderer->frame_stream_vbo = renderer->frame_stream.buffers[renderer->frame_slot];
    renderer->bound_array_buffer = renderer->frame_stream_vbo;
    renderer->frame_stream_gpu_base = offset / renderer->vertex_size;
    /* The stream just moved. es3_bind_stream compares the binding's base
     * against what its VAO holds, so nothing has to be invalidated by hand
     * -- but the stream cache is kept truthful for the debug readouts. */
    if( renderer->stream_buffer == renderer->frame_stream_vbo )
        renderer->stream_layout = ES3_STREAM_NONE;
}



/* ---- the 3D pass ------------------------------------------------------------------- */

void
es3_mat4_multiply(
    const float* a,
    const float* b,
    float* out)
{
    int column;
    int row;
    int k;
    for( column = 0; column < 4; column++ )
        for( row = 0; row < 4; row++ )
        {
            float sum = 0.0f;
            for( k = 0; k < 4; k++ )
                sum += a[k * 4 + row] * b[column * 4 + k];
            out[column * 4 + row] = sum;
        }
}



void
es3_set_letterbox_viewport(struct TRSPK_Renderer_ES3* renderer)
{
    glViewport(
        renderer->letterbox_x,
        renderer->letterbox_y,
        renderer->letterbox_width,
        renderer->letterbox_height);
}


/* ---- batch commands --------------------------------------------------------------- */



/* ---- dispatch ---------------------------------------------------------------------- */


/* ---- lifetime ----------------------------------------------------------------------- */

/* A lever's environment switch: unset or anything but "0" is on. */
/* A lever that is OFF unless NAME is set to something other than 0. The
 * counterpart of es3_lever_enabled, which is on unless NAME is 0.
 *
 * Only DIAGNOSTICS use this now. Every PERFORMANCE lever moved to
 * es3_lever_enabled, which is what the ES 2.0 core has always used -- it has
 * no opt_in at all, and its optimised bake, its NEON triplet packer and its
 * resident ring are simply on.
 *
 * They were opt-in because this core was written as the browser's, where the
 * cautious default costs little. On Android that is backwards: this is a
 * 2013 phone whose frame is CPU-bound, the specialised encoders exist for
 * exactly that, and shipping with them off meant --gles3 ran the generic
 * path while --gles2 ran the tuned one. A shared core may not mean the
 * slower lane's defaults. @see TORIRS_BAKE_VERIFY, which proves the fast
 * encoders byte-identical to the generic writer. */
static bool
es3_lever_opt_in(const char* name)
{
    const char* value = getenv(name);
    return value && value[0] != '0';
}

/*
 * A lever whose default follows the HARDWARE, not the core.
 *
 * On where the specialised encoders this core calls are actually specialised
 * -- armv7 with NEON, which is the Android lane -- and opt-in everywhere
 * else, which is wasm. This is what the ES 2.0 core does for the same five
 * levers, and it is the whole point of ES and WebGL being separate lanes over
 * one core: the browser's ceiling must not set the phone's defaults.
 *
 * Getting this wrong is silent and expensive. These shipped as plain opt-ins,
 * so --gles3 ran the generic bake while --gles2 ran the tuned one on the same
 * device, and nothing said so.
 */
static bool
es3_lever_neon_default(const char* name)
{
    const char* value = getenv(name);
#if defined(__arm__) && (defined(__ARM_NEON) || defined(__ARM_NEON__))
    return !(value && value[0] == '0' && value[1] == '\0');
#else
    return value && value[0] == '1';
#endif
}

/*
 * The rotmask source generation. The sprites a rotmask slot draws from (the
 * minimap bake, UITREE_SCENE_WORLD_MAP_SPRITE_ID) are rewritten IN PLACE by
 * app_rebuild_world_map with no event the renderer sees; the renderer used to
 * discover a rewrite by hashing the whole 512x512 bake every eighth frame.
 * The producer knows when it rewrote, so it says so: a bump here, and every
 * rotmask slot re-uploads on its next draw. Process-wide rather than per
 * renderer because the caller (app.c) holds no renderer.
 */
static uint32_t g_es3_rotmask_source_generation = 1u;

void
TRSPK_Renderer_ES3_RotmaskSourceChanged(void)
{
    g_es3_rotmask_source_generation++;
    if( g_es3_rotmask_source_generation == 0u )
        g_es3_rotmask_source_generation = 1u; /* 0 is "never uploaded" in a slot */
}

uint32_t
es3_rotmask_source_generation(void)
{
    return g_es3_rotmask_source_generation;
}

/* Every arena, build and stream the handle owns is made in `format`, and
 * nothing can change it afterwards: that is why the OSRS renderers have News
 * of their own rather than an Init that converts. */
static struct TRSPK_Renderer_ES3*
es3_renderer_new(
    int width,
    int height,
    char const* name,
    enum TRSPK_VertexFormat format)
{
    struct TRSPK_Renderer_ES3* renderer;
    static uint8_t white_tile[TRSPK_ATLAS_TILE * TRSPK_ATLAS_TILE * 4u];
    uint32_t group;
    int texture;

    assert(width > 0);
    assert(height > 0);
    assert(name);
    assert(format == TRSPK_VERTEX_FORMAT_GLES2_V16 || format == TRSPK_VERTEX_FORMAT_ES3_OS235SAILING ||
           format == TRSPK_VERTEX_FORMAT_ES3_OS241TFA);
    renderer = (struct TRSPK_Renderer_ES3*)ToriMem_Calloc(ToriMem_Renderer(), 1u, sizeof(*renderer));
    assert(renderer);
    renderer->vertex_format = format;
    renderer->vertex_size = (uint32_t)trspk_vbo_vertex_size(format);
    renderer->group_vertex_format =
        format == TRSPK_VERTEX_FORMAT_ES3_OS241TFA ? TRSPK_VERTEX_FORMAT_ES3_OS241TFA_PROJECTOR : format;
    renderer->group_vertex_size = (uint32_t)trspk_vbo_vertex_size(renderer->group_vertex_format);
    renderer->name = name;
    g_es3_name = name;
    renderer->width = width;
    renderer->height = height;
    renderer->interface_scale_mode = 2;
    renderer->tex_slot_next = 1u;
    /* TORIRS_ES3_DEBUG=1: the 300-frame counters and the debug-only GL
     * error checks. Read once here; it used to be a getenv in es3_end_3d. */
    renderer->debug = ToriTelemetry_DebugEnv("TORIRS_ES3_DEBUG") != NULL;
    /* The levers (see the struct): each defaults ON; NAME=0 is the control
     * arm. Read once, here, so no frame ever scans the environment. */
    /*
     * Four CPU-side arms the GLES2 renderer carries, each measured on the
     * 2013 phone it was written for and each defaulting OFF anywhere else --
     * which includes this lane. They are opt-in by name here for the same
     * reason: a browser is not that phone, and a default nobody measured is
     * not a default. The ARM-only enable of the shared renderer collapses to
     * the off arm at compile time on wasm, so it is spelled out rather than
     * carried as a dead preprocessor branch.
     */
    renderer->draw_audit = es3_lever_opt_in("TORIRS_ES3_DRAW_AUDIT");

    renderer->actor_world_cache_enabled = es3_lever_neon_default("TORIRS_ES3_ACTOR_WORLD_CACHE");
    for( texture = 0; texture < TORIDRAW_TEXTURE_ID_CAPACITY; texture++ )
        renderer->tex_slot_of_id[texture] = -1;
    for( uint32_t tile = 0u; tile < ES3_ATLAS_SLOTS; tile++ )
        renderer->tile_anim[tile] = (uint16_t)(TRSPK_VERTEX_GLES2_ANIM_STILL | (TRSPK_VERTEX_GLES2_ANIM_STILL << 8));
    trspk_pose_table_init(&renderer->poses);
    trspk_world_build_init(&renderer->build, renderer->vertex_format,
        torirs_env_prep_target_us(), torirs_env_prep_slice_us(),
        TRSPK_PREP_TARGET_US_WEBGL2, TRSPK_PREP_SLICE_US_WEBGL2);
    {
        char const* low_memory = torirs_env_low_memory();
        /* Telemetry\'s rebuild_timing source (alias TORIRS_REBUILD_TIMING). */
        renderer->rebuild_log = TORI_TELEM_ON(REBUILD_TIMING);
        renderer->low_memory = low_memory && low_memory[0] == '1';
    }
    es3_bake_init(renderer);
    renderer->frame_stream_cpu = trspk_vbo_create(0u, renderer->vertex_format);
    trspk_vbo_set_label(renderer->frame_stream_cpu, "frame stream");
    assert(renderer->frame_stream_cpu);
    if( !trspk_atlas_init_grid(
            &renderer->atlas,
            ES3_ATLAS_DIM,
            ES3_ATLAS_DIM,
            TRSPK_ATLAS_TILE,
            TRSPK_ATLAS_TILE,
            4u) )
    {
        TRSPK_Renderer_ES3_Free(renderer);
        return NULL;
    }
    memset(white_tile, 0xff, sizeof(white_tile));
    if( !trspk_atlas_grid_insert_at(
            &renderer->atlas,
            0u,
            white_tile,
            TRSPK_ATLAS_TILE * 4u,
            TRSPK_ATLAS_TILE,
            TRSPK_ATLAS_TILE,
            NULL) )
    {
        TRSPK_Renderer_ES3_Free(renderer);
        return NULL;
    }
    renderer->tex_resident[0] = 1u;
    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
    {
        struct ES3ModelGroup* model_group = &renderer->groups[group];
        model_group->vbo_cpu = trspk_vbo_create(0u, renderer->group_vertex_format);
        trspk_vbo_set_label(
            model_group->vbo_cpu, group == TRSPK_VBO_GROUP_DYNAMIC ? "dynamic models" : "static models");
        assert(model_group->vbo_cpu);
        model_group->arena = trspk_modelarena_create(
            model_group->vbo_cpu, &model_group->triangles, ES3_VBO_PAGE, 64u);
        assert(model_group->arena);
        model_group->reset_each_frame = group == TRSPK_VBO_GROUP_DYNAMIC;
    }
    es3_ui_init_state(renderer);
    return renderer;
}

struct TRSPK_Renderer_ES3*
TRSPK_Renderer_ES3_New(
    int width,
    int height,
    char const* name)
{
    return es3_renderer_new(width, height, name, TRSPK_VERTEX_FORMAT_GLES2_V16);
}

struct TRSPK_Renderer_ES3*
TRSPK_Renderer_ES3_NewOs235Sailing(
    int width,
    int height,
    char const* name)
{
    return es3_renderer_new(width, height, name, TRSPK_VERTEX_FORMAT_ES3_OS235SAILING);
}

struct TRSPK_Renderer_ES3*
TRSPK_Renderer_ES3_NewOs241Tfa(
    int width,
    int height,
    char const* name)
{
    return es3_renderer_new(width, height, name, TRSPK_VERTEX_FORMAT_ES3_OS241TFA);
}

static uint64_t
es3_pose_table_bytes(const struct TRSPK_PoseTable* table)
{
    uint64_t bytes = (uint64_t)table->element_cap * sizeof(struct TRSPK_PoseElement);
    uint32_t element_index;
    uint32_t track;
    for( element_index = 0u; element_index < table->element_count; element_index++ )
        for( track = 0u; track < TRSPK_POSE_TRACK_COUNT; track++ )
            bytes +=
                (uint64_t)table->elements[element_index].tracks[track].pose_cap * sizeof(uint32_t);
    return bytes;
}

/* One-shot shutdown attribution of every retained pool the renderer owns,
 * the peer of d3d9_report_retained_memory. GL buffer sizes are what was
 * asked for; the driver's own copy is not visible from here. */
static void
es3_report_retained_memory(struct TRSPK_Renderer_ES3* renderer)
{
    uint64_t world_vbo_cpu;
    uint64_t world_tri_cpu;
    uint64_t group_vbo_cpu[TRSPK_VBO_GROUP_COUNT];
    uint64_t group_tri_cpu[TRSPK_VBO_GROUP_COUNT];
    uint64_t group_slots_cpu[TRSPK_VBO_GROUP_COUNT];
    uint64_t group_vbo_gpu[TRSPK_VBO_GROUP_COUNT];
    double pose_table_megabytes;
    uint32_t group;

    assert(renderer);
    world_vbo_cpu = (uint64_t)trspk_batch32_vbo(renderer->build.world.batch)->capacity *
                    renderer->vertex_size;
    world_tri_cpu = (uint64_t)trspk_batch32_triangles(renderer->build.world.batch)->cap * sizeof(int);
    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
    {
        const struct ES3ModelGroup* model_group = &renderer->groups[group];
        group_vbo_cpu[group] = model_group->vbo_cpu ? (uint64_t)model_group->vbo_cpu->capacity *
                                                          renderer->group_vertex_size
                                                    : 0u;
        group_tri_cpu[group] = (uint64_t)model_group->triangles.cap * sizeof(int);
        group_slots_cpu[group] = model_group->arena ? (uint64_t)model_group->arena->slot_capacity *
                                                          sizeof(struct TRSPK_ModelSlot)
                                                    : 0u;
        group_vbo_gpu[group] =
            (uint64_t)model_group->gpu_capacity * renderer->group_vertex_size;
    }
    pose_table_megabytes = (double)es3_pose_table_bytes(&renderer->poses) / 1048576.0;
    /* TORIRS_LOG compiles out of a release build; the figure is still computed
     * so the function that produces it is not dead code there. */
    (void)pose_table_megabytes;
    TORIRS_LOG(
        "es3_mem: === retained memory report ===\n"
        "es3_mem: world_cpu_vertices    %10.2f MB (%u poses)\n"
        "es3_mem: world_cpu_configs     %10.2f MB\n"
        "es3_mem: world_gpu             %10.2f MB\n"
        "es3_mem: stage_cpu_vertices    %10.2f MB\n"
        "es3_mem: stage_gpu             %10.2f MB\n"
        "es3_mem: group_static_cpu      %10.2f MB (vbo) + %.2f MB (configs) + %.2f MB (slots)\n"
        "es3_mem: group_static_gpu      %10.2f MB\n"
        "es3_mem: group_dynamic_cpu     %10.2f MB (vbo) + %.2f MB (configs)\n"
        "es3_mem: group_dynamic_gpu     %10.2f MB\n"
        "es3_mem: index_stream_gpu      %10.2f MB (one of %u)\n"
        "es3_mem: frame_stream_gpu      %10.2f MB (one of %u) + %.2f MB (cpu)\n"
        "es3_mem: draw_items_cpu        %10.2f MB\n"
        "es3_mem: ibo_staging_cpu       %10.2f MB\n"
        "es3_mem: model_indices_cpu     %10.2f MB\n"
        "es3_mem: atlas_cpu             %10.2f MB world + %.2f MB ui\n"
        "es3_mem: pose_tables_cpu       %10.2f MB\n",
        (double)world_vbo_cpu / 1048576.0,
        trspk_batch32_entry_count(renderer->build.world.batch),
        (double)world_tri_cpu / 1048576.0,
        (double)trspk_bake_arena_count(&renderer->bake, TRSPK_BAKE_SIDE_WORLD) * trspk_bake_arena_vertices(&renderer->bake) *
            renderer->vertex_size / 1048576.0,
        renderer->build.stage.batch ? (double)trspk_batch32_vbo(renderer->build.stage.batch)->capacity *
                                          renderer->vertex_size / 1048576.0
                                    : 0.0,
        (double)trspk_bake_arena_count(&renderer->bake, TRSPK_BAKE_SIDE_STAGE) * trspk_bake_arena_vertices(&renderer->bake) *
            renderer->vertex_size / 1048576.0,
        (double)group_vbo_cpu[TRSPK_VBO_GROUP_STATIC] / 1048576.0,
        (double)group_tri_cpu[TRSPK_VBO_GROUP_STATIC] / 1048576.0,
        (double)group_slots_cpu[TRSPK_VBO_GROUP_STATIC] / 1048576.0,
        (double)renderer->bake.pool.page_count * TRSPK_PAGE_VERTICES * renderer->group_vertex_size / 1048576.0,
        (double)group_vbo_cpu[TRSPK_VBO_GROUP_DYNAMIC] / 1048576.0,
        (double)group_tri_cpu[TRSPK_VBO_GROUP_DYNAMIC] / 1048576.0,
        (double)group_vbo_gpu[TRSPK_VBO_GROUP_DYNAMIC] / 1048576.0,
        (double)renderer->index_stream.capacities[renderer->frame_slot] / 1048576.0,
        ES3_FRAMES_IN_FLIGHT,
        (double)renderer->frame_stream.capacities[renderer->frame_slot] / 1048576.0,
        ES3_FRAMES_IN_FLIGHT,
        renderer->frame_stream_cpu ? (double)renderer->frame_stream_cpu->capacity *
                                         renderer->vertex_size / 1048576.0
                                   : 0.0,
        (double)renderer->draw_item_capacity * sizeof(struct ES3DrawItem) / 1048576.0,
        (double)renderer->ibo_staging_capacity * sizeof(uint16_t) / 1048576.0,
        (double)renderer->model_index_capacity * sizeof(uint16_t) / 1048576.0,
        (double)renderer->atlas.stride * renderer->atlas.height / 1048576.0,
        (double)renderer->ui_sprite_atlas.stride * renderer->ui_sprite_atlas.height / 1048576.0,
        pose_table_megabytes);
    es3_ui_report_memory(renderer);
    es3_zbuffer_report_memory(renderer);
}

/* ---- client scaling's offscreen target --------------------------------------- */

void
es3_scale_target_destroy_buffers(struct TRSPK_Renderer_ES3* renderer)
{
    assert(renderer);
    if( renderer->scale_fbo )
        glDeleteFramebuffers(1, &renderer->scale_fbo);
    if( renderer->scale_texture )
    {
        /* Deleting a bound texture reverts the unit to 0; the cache follows. */
        if( renderer->bound_texture0 == renderer->scale_texture )
            renderer->bound_texture0 = 0u;
        glDeleteTextures(1, &renderer->scale_texture);
    }
    if( renderer->scale_depth )
        glDeleteRenderbuffers(1, &renderer->scale_depth);
    renderer->scale_fbo = 0u;
    renderer->scale_texture = 0u;
    renderer->scale_depth = 0u;
    renderer->scale_fbo_width = 0;
    renderer->scale_fbo_height = 0;
    renderer->scale_texture_filter = 0;
}

/*
 * The full-screen quad the present and the interface composite draw with,
 * in its own VAO. Made once; after that a present is one bind.
 */
void
es3_bind_present_quad(struct TRSPK_Renderer_ES3* renderer)
{
    const GLsizei stride = (GLsizei)sizeof(struct ES3VertexUI);

    assert(renderer);
    if( !renderer->vao_present )
    {
        /* Two triangles over clip space; v = 0 is the texture's bottom row,
         * which is GL's bottom row of the frame too. */
        static const float corners[6][4] = {
            { -1.0f, -1.0f, 0.0f, 0.0f },
            { 1.0f,  -1.0f, 1.0f, 0.0f },
            { 1.0f,  1.0f,  1.0f, 1.0f },
            { -1.0f, -1.0f, 0.0f, 0.0f },
            { 1.0f,  1.0f,  1.0f, 1.0f },
            { -1.0f, 1.0f,  0.0f, 1.0f },
        };
        struct ES3VertexUI vertices[6];
        int i;
        for( i = 0; i < 6; i++ )
        {
            vertices[i].x = corners[i][0];
            vertices[i].y = corners[i][1];
            vertices[i].w = 1.0f;
            vertices[i].u = corners[i][2];
            vertices[i].v = corners[i][3];
            vertices[i].rgba = 0xffffffffu;
            vertices[i].sel = 0.0f;
        }
        glGenVertexArrays(1, &renderer->vao_present);
        assert(renderer->vao_present);
        glGenBuffers(1, &renderer->present_vbo);
        assert(renderer->present_vbo);
        es3_bind_vao(renderer, renderer->vao_present);
        glBindBuffer(GL_ARRAY_BUFFER, renderer->present_vbo);
        renderer->bound_array_buffer = renderer->present_vbo;
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(vertices), vertices, GL_STATIC_DRAW);
        /* Every enabled array points at valid data, used by the program or
         * not: a stray enabled array drops the draw on some drivers. */
        glEnableVertexAttribArray(ES3_ATTRIB_POSITION);
        glVertexAttribPointer(
            ES3_ATTRIB_POSITION,
            3,
            GL_FLOAT,
            GL_FALSE,
            stride,
            (const void*)(uintptr_t)offsetof(struct ES3VertexUI, x));
        glEnableVertexAttribArray(ES3_ATTRIB_TEXCOORD);
        glVertexAttribPointer(
            ES3_ATTRIB_TEXCOORD,
            2,
            GL_FLOAT,
            GL_FALSE,
            stride,
            (const void*)(uintptr_t)offsetof(struct ES3VertexUI, u));
        glEnableVertexAttribArray(ES3_ATTRIB_COLOR);
        glVertexAttribPointer(
            ES3_ATTRIB_COLOR,
            4,
            GL_UNSIGNED_BYTE,
            GL_TRUE,
            stride,
            (const void*)(uintptr_t)offsetof(struct ES3VertexUI, rgba));
        glEnableVertexAttribArray(ES3_ATTRIB_TEXINFO);
        glVertexAttribPointer(
            ES3_ATTRIB_TEXINFO,
            1,
            GL_FLOAT,
            GL_FALSE,
            stride,
            (const void*)(uintptr_t)offsetof(struct ES3VertexUI, sel));
    }
    es3_bind_vao(renderer, renderer->vao_present);
    renderer->stream_buffer = renderer->present_vbo;
    renderer->stream_byte_offset = 0u;
    renderer->stream_layout = ES3_STREAM_NONE;
}

static void
es3_scale_target_destroy(struct TRSPK_Renderer_ES3* renderer)
{
    assert(renderer);
    es3_scale_target_destroy_buffers(renderer);
    platform_gl_world_hold_release(&renderer->world_hold);
    if( renderer->vao_present )
    {
        if( renderer->vao_bound == renderer->vao_present )
        {
            glBindVertexArray(0);
            renderer->vao_bound = 0u;
        }
        glDeleteVertexArrays(1, &renderer->vao_present);
    }
    if( renderer->present_vbo )
    {
        if( renderer->bound_array_buffer == renderer->present_vbo )
            renderer->bound_array_buffer = 0u;
        if( renderer->stream_buffer == renderer->present_vbo )
            renderer->stream_layout = ES3_STREAM_NONE;
        glDeleteBuffers(1, &renderer->present_vbo);
    }
    renderer->vao_present = 0u;
    renderer->present_vbo = 0u;
}

/* The offscreen target at this frame's render size, (re)made only when the
 * size changes. Colour is an RGBA texture with no mipmaps and clamped edges,
 * which WebGL1 accepts at any size. Colour ALONE: a renderer that needs
 * depth here follows with es3_scale_target_ensure_depth. */
void
es3_scale_target_ensure(struct TRSPK_Renderer_ES3* renderer)
{
    GLint filter;
    GLenum status;

    assert(renderer);
    assert(renderer->target_width > 0);
    assert(renderer->target_height > 0);
    filter = renderer->client_scale.output_filter == CLIENT_SCALE_FILTER_NEAREST ? GL_NEAREST
                                                                                 : GL_LINEAR;
    if( renderer->scale_fbo && renderer->scale_fbo_width == renderer->target_width &&
        renderer->scale_fbo_height == renderer->target_height )
    {
        if( renderer->scale_texture_filter != filter )
        {
            es3_bind_texture0(renderer, renderer->scale_texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
            renderer->scale_texture_filter = filter;
            /* Never left bound while the frame draws into it. */
            es3_bind_texture0(renderer, 0u);
        }
        return;
    }

    es3_scale_target_destroy_buffers(renderer);
    glGenTextures(1, &renderer->scale_texture);
    assert(renderer->scale_texture);
    es3_bind_texture0(renderer, renderer->scale_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(
        GL_TEXTURE_2D,
        0,
        GL_RGBA8,
        renderer->target_width,
        renderer->target_height,
        0,
        GL_RGBA,
        GL_UNSIGNED_BYTE,
        NULL);
    es3_bind_texture0(renderer, 0u);
    renderer->scale_texture_filter = filter;

    glGenFramebuffers(1, &renderer->scale_fbo);
    assert(renderer->scale_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, renderer->scale_fbo);
    glFramebufferTexture2D(
        GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, renderer->scale_texture, 0);
    status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if( status != GL_FRAMEBUFFER_COMPLETE )
        TORIRS_ERR(
            "%s: offscreen target %dx%d incomplete: 0x%x\n",
            g_es3_name,
            renderer->target_width,
            renderer->target_height,
            (unsigned)status);
    assert(status == GL_FRAMEBUFFER_COMPLETE);
    renderer->scale_fbo_width = renderer->target_width;
    renderer->scale_fbo_height = renderer->target_height;
}

/*
 * The depth renderbuffer for the offscreen target, attached to whatever
 * es3_scale_target_ensure last built. Idempotent: the colour rebuild is what
 * drops it, so a live ::scale_depth is already the right size.
 */
void
es3_scale_target_ensure_depth(struct TRSPK_Renderer_ES3* renderer)
{
    GLenum status;

    assert(renderer);
    assert(renderer->scale_fbo);
    if( renderer->scale_depth )
        return;
    glBindFramebuffer(GL_FRAMEBUFFER, renderer->scale_fbo);
    glGenRenderbuffers(1, &renderer->scale_depth);
    assert(renderer->scale_depth);
    glBindRenderbuffer(GL_RENDERBUFFER, renderer->scale_depth);
    /* 24-bit, which is what the window itself is asked for. ES2 only
     * guarantees GL_DEPTH_COMPONENT16 as a renderbuffer format, so the
     * GLES2 renderer's offscreen path is a bit shallower than its direct
     * one; ES3 guarantees 24 and the two match here. */
    glRenderbufferStorage(
        GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, renderer->target_width, renderer->target_height);
    glFramebufferRenderbuffer(
        GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, renderer->scale_depth);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if( status != GL_FRAMEBUFFER_COMPLETE )
        TORIRS_ERR(
            "%s: offscreen depth %dx%d incomplete: 0x%x\n",
            g_es3_name,
            renderer->target_width,
            renderer->target_height,
            (unsigned)status);
    assert(status == GL_FRAMEBUFFER_COMPLETE);
}

/* The finished offscreen frame onto the output rect of the drawable, with
 * the bars cleared black. WebGL2 has no blit: one textured quad. */
/*
 * The finished offscreen frame onto the output rect of the drawable, with
 * the bars cleared black.
 *
 * Still a textured quad rather than a glBlitFramebuffer, on purpose: the
 * present shader forces alpha to 1, because what is in the offscreen alpha
 * channel is blend residue and the canvas this lands on is composited by the
 * browser. A blit would carry that residue through and show the page behind
 * the client.
 *
 * What ES3 does buy here is the end of it: once the quad has been drawn the
 * offscreen's contents are finished with, and glInvalidateFramebuffer says
 * so. A tile-based GPU -- which is most of what a browser runs on now -- can
 * then skip writing those tiles back to memory entirely, and the next frame
 * has nothing to restore.
 */
void
es3_world_hold(
    struct TRSPK_Renderer_ES3* renderer,
    enum ToriRS_WorldHoldOp op)
{
    struct ES3Rect const* rect;

    assert(renderer);
    if( !renderer->gl_context )
        return;
    rect = &renderer->world_viewport;
    if( op == TORIRS_WORLD_HOLD_KEEP )
        platform_gl_world_hold_keep(&renderer->world_hold, rect->x, rect->y, rect->width, rect->height);
    else if( op == TORIRS_WORLD_HOLD_DRAW )
    {
        renderer->census.hold++;
        platform_gl_world_hold_draw(&renderer->world_hold, rect->x, rect->y, rect->width, rect->height);
    }
}

void
es3_scale_target_present(struct TRSPK_Renderer_ES3* renderer)
{
    assert(renderer);
    assert(renderer->scale_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    es3_set_scissor(renderer, NULL);
    es3_set_blend(renderer, false);
    es3_set_cull(renderer, false);
    /* Depth write on so the clear reaches the depth buffer. */
    es3_set_depth(renderer, false, true);
    glViewport(0, 0, renderer->drawable_width, renderer->drawable_height);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glViewport(
        renderer->output_x, renderer->output_y, renderer->output_width, renderer->output_height);

    es3_use_program(renderer, &renderer->program_present);
    es3_bind_texture0(renderer, renderer->scale_texture);
    es3_bind_present_quad(renderer);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    renderer->census.present++;

    {
        GLenum discard[2];
        GLsizei count = 0;
        discard[count++] = GL_COLOR_ATTACHMENT0;
        if( renderer->scale_depth )
            discard[count++] = GL_DEPTH_ATTACHMENT;
        /* The texture is still bound on unit 0 above; the invalidate names
         * the FRAMEBUFFER's attachments, so the binding has to move first. */
        es3_bind_texture0(renderer, 0u);
        glBindFramebuffer(GL_FRAMEBUFFER, renderer->scale_fbo);
        glInvalidateFramebuffer(GL_FRAMEBUFFER, count, discard);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
}

static void
es3_destroy_gl_resources(struct TRSPK_Renderer_ES3* renderer)
{
    uint32_t group;
    assert(renderer);
    es3_ui_destroy_gl(renderer);
    /*
     * The vertex array objects, before the buffers they name.
     *
     * They must go, not merely be forgotten: a renderer switch frees this
     * renderer and may build another, GL recycles object names, and a VAO
     * that outlived its buffer would match the recycled name in the
     * (buffer, base) cache es3_bind_stream keeps and skip re-specifying
     * the layout -- a stream drawn from whatever the new buffer of that name
     * holds.
     */
    es3_bind_vao(renderer, 0u);
    for( group = 0u; group < ES3_BINDING_COUNT; group++ )
    {
        if( renderer->vao_world[group] )
            glDeleteVertexArrays(1, &renderer->vao_world[group]);
        renderer->vao_world[group] = 0u;
        renderer->vao_world_buffer[group] = 0u;
        renderer->vao_world_base[group] = 0u;
    }
    if( renderer->vao_ui )
        glDeleteVertexArrays(1, &renderer->vao_ui);
    if( renderer->vao_rotmask )
        glDeleteVertexArrays(1, &renderer->vao_rotmask);
    renderer->vao_ui = 0u;
    renderer->vao_ui_buffer = 0u;
    renderer->vao_ui_offset = 0u;
    renderer->vao_rotmask = 0u;
    renderer->vao_rotmask_buffer = 0u;
    renderer->vao_rotmask_offset = 0u;
    if( renderer->world_ubo )
        glDeleteBuffers(1, &renderer->world_ubo);
    renderer->world_ubo = 0u;
    es3_delete_program(&renderer->program_world_plain);
    es3_delete_program(&renderer->program_world_cutout);
    es3_delete_program(&renderer->program_world_fast_plain);
    es3_delete_program(&renderer->program_world_fast_cutout);
    es3_delete_program(&renderer->program_ui);
    es3_delete_program(&renderer->program_rotmask);
    es3_delete_program(&renderer->program_present);
    es3_delete_program(&renderer->program_ui_composite);
    es3_scale_target_destroy(renderer);
    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
    {
        /* A per-frame group's buffers belong to the dynamic stream set. */
        if( !renderer->groups[group].reset_each_frame && renderer->groups[group].vbo_gpu )
            glDeleteBuffers(1, &renderer->groups[group].vbo_gpu);
        renderer->groups[group].vbo_gpu = 0u;
        renderer->groups[group].gpu_capacity = 0u;
    }
    /* Every arena and page buffer of the pool. */
    trspk_bake_pool_release(&renderer->bake);
    es3_bake_prof_fences_delete(renderer);
    es3_stream_set_destroy(&renderer->index_stream);
    es3_stream_set_destroy(&renderer->dynamic_stream);
    es3_stream_set_destroy(&renderer->frame_stream);
    es3_stream_set_destroy(&renderer->ui_stream);
    renderer->ibo = 0u;
    renderer->frame_stream_vbo = 0u;
    renderer->ui_vbo = 0u;
    renderer->groups[TRSPK_VBO_GROUP_DYNAMIC].vbo_gpu = 0u;
    renderer->groups[TRSPK_VBO_GROUP_DYNAMIC].gpu_capacity = 0u;
    if( renderer->atlas_texture )
        glDeleteTextures(1, &renderer->atlas_texture);
    renderer->atlas_texture = 0u;
    renderer->atlas_texture_allocated = false;
}

void
TRSPK_Renderer_ES3_Free(struct TRSPK_Renderer_ES3* renderer)
{
    uint32_t group;
    if( !renderer )
        return;
    es3_report_retained_memory(renderer);
    if( renderer->gl_context )
    {
        ToriPlatform_GLContext_MakeCurrent(renderer->window, renderer->gl_context);
        es3_destroy_gl_resources(renderer);
    }
    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
    {
        if( renderer->groups[group].arena )
            trspk_modelarena_free(renderer->groups[group].arena);
        if( renderer->groups[group].vbo_cpu )
            trspk_vbo_free(renderer->groups[group].vbo_cpu);
        trspk_triangles_free(&renderer->groups[group].triangles);
    }
    ToriMem_Free(ToriMem_Renderer(), renderer->actor_world_xyz);
    if( renderer->frame_stream_cpu )
        trspk_vbo_free(renderer->frame_stream_cpu);
    trspk_triangles_free(&renderer->frame_stream_triangles);
    ToriMem_Free(ToriMem_Renderer(), renderer->draw_items);
    trspk_pose_table_free(&renderer->poses);
    ToriMem_Free(ToriMem_Renderer(), renderer->static_primary);
    ToriMem_Free(ToriMem_Renderer(), renderer->static_primary_bits);
    es3_zbuffer_destroy(renderer);
    es3_os235sailing_destroy(renderer);
    es3_os241tfa_destroy(renderer);
    trspk_bake_free(&renderer->bake);
    trspk_world_build_free(&renderer->build);
    trspk_anim_tracks_free(&renderer->anim_tracks);
    if( trspk_atlas_is_initialized(&renderer->atlas) )
        trspk_atlas_free(&renderer->atlas);
    es3_ui_free(renderer);
    ToriMem_Free(ToriMem_Renderer(), renderer->upload_stage);
    ToriMem_Free(ToriMem_Renderer(), renderer->ibo_staging);
    ToriMem_Free(ToriMem_Renderer(), renderer->model_indices);
    if( renderer->gl_context )
        ToriPlatform_GLContext_Delete(renderer->gl_context);
    ToriMem_Free(ToriMem_Renderer(), renderer);
}

/*
 * Everything a context needs that neither world path decides: the context
 * itself at the depth the CALLER asks for, the programs, the atlas, the UI
 * unit and the attribute state.
 *
 * `depth_bits` and `world_pass` are the whole of what the two composing
 * renderers differ by here, and both are data, not a test: the painter asks
 * for 0 bits and calls itself "painter", the depth renderer asks for 16 and
 * calls itself "depth-buffered". @see TRSPK_Renderer_ES3_PainterInit,
 * TRSPK_Renderer_ES3_ZBufferInit.
 */
bool
es3_init_gl(
    struct TRSPK_Renderer_ES3* renderer,
    ToriPlatform_GLWindow* window,
    struct ToriDraw_Scene* scene,
    int depth_bits,
    char const* world_pass,
    enum ES3WorldCopy world_copy)
{
    GLint max_texture_size = 0;

    assert(renderer);
    assert(window);
    assert(scene);
    assert(world_pass);
    if( renderer->gl_context )
        return false;
    renderer->scene = scene;
    renderer->kernel = ToriDraw_KernelGetGpu();
    renderer->window = window;

    /* Depth is a CREATION attribute -- part of the EGL config -- which is why
     * it is a parameter of the create call. 16 bits: the format every WebGL2
     * device offers; EGL treats the request as a floor, so a device with more
     * may hand more back. */
    renderer->gl_context = ToriPlatform_GLContext_Create(window, depth_bits, TORIPLATFORM_GL_CLIENT_ES3);
    if( !renderer->gl_context )
    {
        TORIRS_ERR("%s: context creation failed: %s\n", g_es3_name, ToriPlatform_GLContext_LastError());
        return false;
    }
    ToriPlatform_GLContext_SetSwapInterval(0);

    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture_size);
    TORIRS_LOG(
        "%s: %s | GLSL %s | %s | max texture %d\n",
        g_es3_name,
        (const char*)glGetString(GL_VERSION),
        (const char*)glGetString(GL_SHADING_LANGUAGE_VERSION),
        (const char*)glGetString(GL_RENDERER),
        (int)max_texture_size);
    if( max_texture_size < (GLint)ES3_ATLAS_DIM )
    {
        TORIRS_ERR(
            "%s: GL_MAX_TEXTURE_SIZE %d is below the %u atlas this renderer needs\n",
            g_es3_name,
            (int)max_texture_size,
            ES3_ATLAS_DIM);
        goto fail;
    }
    if( !es3_create_programs(renderer) )
        goto fail;

    glGenTextures(1, &renderer->atlas_texture);
    if( !es3_upload_atlas(renderer) )
        goto fail;
    if( !es3_ui_create_gl(renderer) )
        goto fail;

    /* The first four attributes are live for the life of the context (the
     * fourth is the world's texinfo and the UI's sampler select; the rotmask
     * layout keeps it pointed at something valid); the mask uv follows the
     * rotmask layout. */
    glEnableVertexAttribArray(ES3_ATTRIB_POSITION);
    glEnableVertexAttribArray(ES3_ATTRIB_TEXCOORD);
    glEnableVertexAttribArray(ES3_ATTRIB_COLOR);
    glEnableVertexAttribArray(ES3_ATTRIB_TEXINFO);
    es3_state_reset(renderer);
    if( renderer->vertex_format == TRSPK_VERTEX_FORMAT_ES3_OS241TFA )
        es3_world_attrib_constants();
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    if( !es3_check_error("init") )
        goto fail;

    /* A context that comes back (or comes up after the first build) gets
     * the whole build: the new buffer has none of it. So does a stage that
     * was being prepared when the old context went: its baked span goes up
     * whole with the next prefill, and it is not reported prepared until it
     * has (es3_world_prefill). The bake scheduler is told the GPU lost both:
     * nothing it uploaded is drawn until it is up again, and the scene hears
     * the stage is not prepared any more (TRSPK_BAKE_EV_GPU_RESET). */
    trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_GPU_RESET);
    /* The static group's page buffers went with the old context (the event
     * forgot them): every page is sent whole again on the next upload. Before
     * the pool its one buffer was not re-sent either, and its poses were
     * drawn from a buffer the new context did not have. */
    if( renderer->groups[TRSPK_VBO_GROUP_STATIC].vbo_cpu )
        trspk_vbo_set_dirty(renderer->groups[TRSPK_VBO_GROUP_STATIC].vbo_cpu);
    /* A world pass that reads no baked vertex back keeps no CPU copy: its
     * build is re-baked from the records, behind the blanked viewport, by the
     * event above (es3_init_gl's `world_copy`). */
    renderer->bake.caps.free_after_upload = world_copy == ES3_WORLD_COPY_RELEASED;
    renderer->bake.caps.gpu_world_cap_bytes =
        trspk_bake_gpu_cap_bytes(renderer->vertex_size, renderer->low_memory);
    /* TORIRS_GPU_WORLD_CAP_MB: a smaller cap, for a test that needs a real
     * refusal of the stage for GPU room on a renderer that is not low-memory
     * (logs/taskq/painter_nocopy/WEB_MINIMAP_BLACK.md). */
    {
        char const* env = getenv("TORIRS_GPU_WORLD_CAP_MB");
        if( env && env[0] )
            renderer->bake.caps.gpu_world_cap_bytes = (uint64_t)strtoull(env, NULL, 0) << 20;
    }
    if( !renderer->bake.caps.free_after_upload && renderer->build.world.drawable )
    {
        uint64_t bytes = 0u;
        renderer->world_gpu.upload_pending = true;
        trspk_vbo_set_dirty(trspk_batch32_vbo(renderer->build.world.batch));
        if( !es3_upload_build(renderer, &renderer->build.world, TRSPK_BAKE_SIDE_WORLD, &renderer->world_gpu, &bytes) )
            goto fail;
    }
    if( !renderer->bake.caps.free_after_upload && trspk_world_build_stage_open(&renderer->build) )
    {
        renderer->stage_gpu.upload_pending = true;
        trspk_vbo_set_dirty(trspk_batch32_vbo(renderer->build.stage.batch));
    }
    /* Both world passes can hold a staged world build beside the drawn one
     * (TORIRSRC_BATCH3D_STAGE_BEGIN / _SWAP in render/torirs_render.h). */
    ToriDraw_SceneSetBatchStaging(scene, true);
    /* And its static world is ZONES (core/trspk_zone.h): the scene sends it
     * ZONE_BEGIN .. WORLD_PRESENT and never a world batch. */
    ToriDraw_SceneSetZoneCommands(scene, true);
    renderer->zone_origin_set = false;
    TORIRS_LOG("%s: renderer up (%s world pass)\n", g_es3_name, world_pass);
    return true;

fail:
    es3_destroy_gl_resources(renderer);
    ToriPlatform_GLContext_Delete(renderer->gl_context);
    renderer->gl_context = NULL;
    return false;
}

void
TRSPK_Renderer_ES3_SetViewport(
    struct TRSPK_Renderer_ES3* renderer,
    int width,
    int height)
{
    assert(renderer);
    if( width <= 0 || height <= 0 || (renderer->width == width && renderer->height == height) )
        return;
    renderer->width = width;
    renderer->height = height;
    es3_update_letterbox(renderer, renderer->target_offscreen);
    renderer->in2d = false;
    es3_ui_batch_reset(renderer);
}

void
TRSPK_Renderer_ES3_SetInterfaceScaleMode(
    struct TRSPK_Renderer_ES3* renderer,
    int mode)
{
    assert(renderer);
    /* Read at the next BEGIN_2D (es3_ui_layer_wanted); interface art is
     * always sampled nearest, so no texture is refiltered. */
    renderer->interface_scale_mode = es3_clampi(mode, 0, 2);
}

void
TRSPK_Renderer_ES3_SetClientScaling(
    struct TRSPK_Renderer_ES3* renderer,
    struct ClientScaleSettings const* settings)
{
    assert(renderer);
    assert(settings);
    renderer->client_scale = *settings;
}

void
TRSPK_Renderer_ES3_SetPick(
    struct TRSPK_Renderer_ES3* renderer,
    int mouse_x,
    int mouse_y)
{
    assert(renderer);
    renderer->pick_enabled = true;
    renderer->pick_mouse_x = mouse_x;
    renderer->pick_mouse_y = mouse_y;
    ToriRS_PickHitsReset(&renderer->pick_hits);
}

void
TRSPK_Renderer_ES3_SetFrameElapsed(
    struct TRSPK_Renderer_ES3* renderer,
    uint64_t elapsed_us)
{
    assert(renderer);
    renderer->build.frame_elapsed_us = elapsed_us;
}

struct ToriRS_PickHits const*
TRSPK_Renderer_ES3_PickHits(struct TRSPK_Renderer_ES3 const* renderer)
{
    assert(renderer);
    return &renderer->pick_hits;
}

/*
 * TORIRS_ES3_READBACK=path dumps one finished frame, through the same
 * readback the app's screenshots use, so a bug in the letterbox arithmetic
 * cannot show in a debug dump and not in a screenshot. Both composing
 * renderers end their frame with it.
 */
void
es3_frame_readback(struct TRSPK_Renderer_ES3* renderer)
{
    assert(renderer);
/* TORIRS_ES3_READBACK=path dumps one frame (after
 * TORIRS_ES3_READBACK_FRAME, default 90) through the same readback the
 * app's screenshots use, so a bug in the letterbox arithmetic cannot show
 * in a debug dump and not in a screenshot. */
{
    /* Read once: getenv is a linear scan of the environment, and this
     * ran twice per frame on a path that is dormant in every ordinary
     * session. */
    static char const* path = NULL;
    static long want = 90;
    static int probed = 0;
    static int done = 0;
    if( !probed )
    {
        char const* frame = getenv("TORIRS_ES3_READBACK_FRAME");
        path = getenv("TORIRS_ES3_READBACK");
        if( frame )
            want = atol(frame);
        probed = 1;
    }
    if( path && path[0] && !done && renderer->frame_clock >= (double)want )
    {
        int* top =
            (int*)ToriMem_Alloc(ToriMem_Renderer(), (size_t)renderer->width * (size_t)renderer->height * sizeof(int));
        void bmp_write_file(const char* filename, int* px, int w, int h);
        done = 1;
        assert(top);
        if( TRSPK_Renderer_ES3_ReadPixels(renderer, top, renderer->width, renderer->height) )
        {
            bmp_write_file(path, top, renderer->width, renderer->height);
            TORIRS_LOG("es3_readback: wrote %s\n", path);
        }
        ToriMem_Free(ToriMem_Renderer(), top);
    }
}
}


/* A watch tripped (core/trspk_world_watch.h): said on stderr with what the
 * frame did draw, and to the page's black box as `kind`. gpu_world_black is
 * this renderer's fault and takes it down for software (src/web/torirs_host.js);
 * gpu_frame_black is a frame it was handed with nothing in it, which no other
 * renderer would draw better, and is said only. The WebGL1 lanes' report
 * (es2_black_report), the same fields. */
static void
es3_black_report(
    struct TRSPK_Renderer_ES3* renderer,
    char const* kind,
    char const* what,
    struct TRSPK_WorldWatch const* watch)
{
    struct ES3FrameCensus const* c = &renderer->census;
    struct TRSPK_WorldSlot const* world = &renderer->build.world;
    TORI_TELEM_LINE(
        WORLD_WATCH,
        "%s: BLACK %s: %u frames in a row (drawn build records=%u unbaked=%u drawable=%d); "
        "this frame: " ES3_CENSUS_FMT "\n",
        es3_log_name(),
        what,
        watch->dark_frames,
        world->record_count,
        world->unbaked,
        world->drawable ? 1 : 0,
        ES3_CENSUS_ARGS(c));
#define ES3_BLACK_DETAIL_FMT "{\"renderer\":\"webgl2\",\"what\":\"%s\",\"records\":%u,\"frames\":%u," "\"world\":%u,\"ui\":%u,\"ui_skipped\":%u,\"passes_3d\":%u,\"passes_2d\":%u," "\"atlas_fail\":%u,\"upload_fail\":%u,\"bind_fail\":%u}"
#define ES3_BLACK_DETAIL_ARGS what, world->record_count, watch->dark_frames, c->world, c->ui, c->ui_skipped, c->passes_3d, c->passes_2d, c->atlas_fail, c->upload_fail, c->bind_fail
    /* gpu_world_black is the page's signal to take this renderer down
     * (src/web/torirs_host.js): an ACTION, sent whatever telemetry says.
     * gpu_frame_black is only said. */
    if( strcmp(kind, "gpu_world_black") == 0 )
        ToriPlatformWeb_Telemetry(kind, ES3_BLACK_DETAIL_FMT, ES3_BLACK_DETAIL_ARGS);
    else
        TORI_TELEM_EVENT(WORLD_WATCH, kind, ES3_BLACK_DETAIL_FMT, ES3_BLACK_DETAIL_ARGS);
#undef ES3_BLACK_DETAIL_FMT
#undef ES3_BLACK_DETAIL_ARGS
}

void
es3_frame_census_end(struct TRSPK_Renderer_ES3* renderer)
{
    struct ES3FrameCensus const* c;
    struct TRSPK_WorldSlot const* world;
    struct ES3FrameCensus* sum;
    bool whole;
    uint32_t content;
    assert(renderer);
    c = &renderer->census;
    world = &renderer->build.world;
    whole = world->drawable && world->record_count > 0u && world->unbaked == 0u;
    /* Zoned: a presented window, whole and up, with something in it. */
    if( renderer->bake.zones )
    {
        struct TRSPK_ZoneTable const* table = renderer->bake.zones;
        bool any = false;
        for( uint32_t z = 0u; z < TRSPK_ZONE_CAP && !any; z++ )
            any = table->zones[z].presented && table->zones[z].used_vertices > 0u;
        whole = any && !trspk_bake_world_pending(&renderer->bake) && trspk_zone_window_whole(table);
    }
    /* A whole build that a world pass drew none of, frame after frame. */
    if( trspk_world_watch_frame(&renderer->world_watch, c->passes_3d > 0u, c->hold > 0u, whole, c->world) )
    {
        es3_black_report(
            renderer, "gpu_world_black", "WORLD (a whole build, a world pass, no draw of it)",
            &renderer->world_watch);
        /* A debug build stops here, at the state that would sit black. */
        assert(!renderer->world_watch.tripped);
    }
    /* A frame of next to nothing: no world pass, no held picture, no actor,
     * no minimap, and at most one interface draw -- the N100's black session
     * (logs/taskq/world_cpu_copy/BLACK_NOTES.md): the client on the welcome
     * screen's root with the welcome screen closed under it. Said, not
     * asserted: the frame is the app's. */
    content = c->passes_3d + c->hold + c->world + c->actor + c->arena + c->rotmask + (c->ui > 1u ? c->ui : 0u);
    if( trspk_world_watch_frame(&renderer->frame_watch, true, false, true, content) )
        es3_black_report(
            renderer, "gpu_frame_black", "FRAME (no world pass, at most one interface draw)",
            &renderer->frame_watch);
    /* The rest is the census REPORT (gl_census: TORIRS_REBUILD_TIMING): the
     * frame's counts above are the watches' and stay. */
    if( !TORI_TELEM_ON(GL_CENSUS) )
    {
        memset(&renderer->census, 0, sizeof(renderer->census));
        return;
    }
    ToriTelemetry_Hook(TORI_TELEM_SRC_GL_CENSUS);
    sum = &renderer->census_sum;
    sum->world += c->world;
    sum->actor += c->actor;
    sum->arena += c->arena;
    sum->bind_fail += c->bind_fail;
    sum->ui += c->ui;
    sum->ui_skipped += c->ui_skipped;
    sum->rotmask += c->rotmask;
    sum->composite += c->composite;
    sum->present += c->present;
    sum->hold += c->hold;
    sum->passes_3d += c->passes_3d;
    sum->passes_2d += c->passes_2d;
    sum->refused_2d += c->refused_2d;
    sum->atlas_fail += c->atlas_fail;
    sum->upload_fail += c->upload_fail;
    if( ++renderer->census_frames >= ES3_CENSUS_FRAMES )
    {
        TORI_TELEM_LINE(GL_CENSUS, "es3_frame: %u frames: " ES3_CENSUS_FMT "\n", renderer->census_frames,
            ES3_CENSUS_ARGS(sum));
#if TORIRS_CLIENT_MONITOR
        if( TORI_TELEM_ON(GL_CENSUS) )
        {
            /* The Status page's "GPU memory (ours)", for a log to read
             * beside the census. */
            char const* gpu;
            char const* version;
            uint64_t gpu_bytes;
            TRSPK_Renderer_ES3_MonitorInfo(renderer, &gpu, &version, &gpu_bytes);
            TORI_TELEM_LINE(GL_CENSUS, "es3_frame: gpu_ours=%.1f MB\n", (double)gpu_bytes / 1048576.0);
        }
#endif
        memset(sum, 0, sizeof(*sum));
        renderer->census_frames = 0u;
    }
    memset(&renderer->census, 0, sizeof(renderer->census));
}

/* Bring the surface up for a frame: current, measured, letterboxed, cleared.
 * False when there is no surface to draw on (a stopped activity). */
/*
 * Bring the surface up for a frame: current, measured, letterboxed, state
 * reset. False when there is no surface to draw on (a stopped activity).
 *
 * The FRAMEBUFFER is deliberately not bound here. Whether the frame is drawn
 * offscreen, and whether that offscreen target carries depth, is the
 * composing renderer's to say -- @see es3p_begin_frame and es3z_begin_frame,
 * which bracket this with their own two lines and then call
 * es3_frame_surface_clear.
 */
bool
es3_frame_surface_begin(
    struct TRSPK_Renderer_ES3* renderer,
    bool allow_offscreen)
{
    assert(renderer);
    if( !renderer->gl_context )
        return false;
    if( ToriPlatform_GLContext_MakeCurrent(renderer->window, renderer->gl_context) != 0 )
        return false;
    ToriPlatform_GLContext_DrawableSize(
        renderer->window, &renderer->drawable_width, &renderer->drawable_height);
    if( renderer->drawable_width <= 0 || renderer->drawable_height <= 0 )
        return false;
    /* An interface layer is opened and composited inside one 2D segment. */
    assert(!renderer->ui_layer_open);
    /* Every frame's census starts here, a boot bar's too (which ends none). */
    memset(&renderer->census, 0, sizeof(renderer->census));
    es3_update_letterbox(renderer, allow_offscreen);
    es3_state_reset(renderer);
    es3_stream_sets_begin_frame(renderer);
    /* Before any command reads the pose table, and never mid-frame: the
     * draw sequence holds vertex bases into the arena until it is issued.
     * Once a frame, not once per unload -- a fight that removes two dozen
     * locs in a tick used to compact two dozen times. */
    es3_compact_static_group(renderer);
    return true;
}

/* The other half: viewport, clear, letterbox fill. Runs once the composing
 * renderer has bound the framebuffer it drew its own conclusion about. */
void
es3_frame_surface_clear(
    struct TRSPK_Renderer_ES3* renderer,
    bool clear_to_black_only)
{
    struct ES3Rect letterbox;
    assert(renderer);
    glViewport(0, 0, renderer->target_width, renderer->target_height);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if( !clear_to_black_only && renderer->letterbox_width > 0 && renderer->letterbox_height > 0 )
    {
        letterbox.x = renderer->letterbox_x;
        letterbox.y = renderer->letterbox_y;
        letterbox.width = renderer->letterbox_width;
        letterbox.height = renderer->letterbox_height;
        es3_set_scissor(renderer, &letterbox);
        glClearColor(
            (float)((TORIRS_ES3_BG >> 16) & 0xffu) / 255.0f,
            (float)((TORIRS_ES3_BG >> 8) & 0xffu) / 255.0f,
            (float)(TORIRS_ES3_BG & 0xffu) / 255.0f,
            1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        es3_set_scissor(renderer, NULL);
    }
    es3_set_letterbox_viewport(renderer);
}

/* The bar's caption, through the same font path a frame uses, so a boot
 * sentence is one picture and not one per renderer. */
void
es3_draw_boot_caption(
    struct TRSPK_Renderer_ES3* renderer,
    int caption_font_id,
    char const* caption)
{
    struct ToriRS_RenderCommand_Font font_command;
    assert(renderer);
    assert(caption);
    assert(caption_font_id >= 0);
    memset(&font_command, 0, sizeof(font_command));
    font_command.font_id = caption_font_id;
    font_command.x = BootBar_OriginX(renderer->width) + BOOT_BAR_W / 2;
    font_command.y = BootBar_OriginY(renderer->height) + BOOT_BAR_TEXT_BASELINE;
    font_command.color = 0xFFFFFF;
    font_command.center = 1;
    font_command.baseline = 1;
    font_command.text = caption;
    font_command.scissor_w = renderer->width;
    font_command.scissor_h = renderer->height;
    es3_begin_2d(renderer);
    es3_ui_draw_font(renderer, &font_command);
    es3_end_2d(renderer);
}






/*
 * The frame that is about to be presented, sampled back onto the canvas grid.
 *
 * Two conversions: the frame is letterboxed inside the buffer it was drawn
 * into, and GL reports rows bottom-up while the client's buffers are top-down.
 * WebGL2 reads GL_RGBA only, so the bytes are repacked into the ARGB words the
 * rest of the client thinks in. An offscreen frame is read from its own
 * buffer, at render resolution, not from the scaled copy on the drawable.
 */
bool
TRSPK_Renderer_ES3_ReadPixels(
    struct TRSPK_Renderer_ES3* renderer,
    int* pixels,
    int width,
    int height)
{
    int framebuffer_w = 0;
    int framebuffer_h = 0;
    int read_x;
    int read_y;
    int read_w;
    int read_h;
    uint8_t* framebuffer;
    float scale_x;
    float scale_y;
    bool offscreen;
    int y;

    assert(renderer);
    assert(pixels);
    assert(width > 0);
    assert(height > 0);
    if( !renderer->gl_context || !renderer->window )
        return false;
    offscreen = renderer->target_offscreen && renderer->scale_fbo;
    if( offscreen )
    {
        framebuffer_w = renderer->scale_fbo_width;
        framebuffer_h = renderer->scale_fbo_height;
    }
    else
        ToriPlatform_GLContext_DrawableSize(renderer->window, &framebuffer_w, &framebuffer_h);
    if( framebuffer_w <= 0 || framebuffer_h <= 0 || renderer->letterbox_width <= 0 ||
        renderer->letterbox_height <= 0 )
        return false;
    /*
     * Only the letterbox is read, not the whole drawable. GL_PACK_ROW_LENGTH
     * would let the rows land inside a full-size buffer, but there is no
     * reason to want one: every sample below comes out of the letterbox, and
     * on a large window with a small canvas the bars are most of the pixels.
     * The ES2 renderer reads the lot because clipping the read without
     * GL_PACK_ROW_LENGTH means one glReadPixels per row.
     */
    read_x = es3_clampi(renderer->letterbox_x, 0, framebuffer_w - 1);
    read_y = es3_clampi(renderer->letterbox_y, 0, framebuffer_h - 1);
    read_w = es3_clampi(renderer->letterbox_width, 1, framebuffer_w - read_x);
    read_h = es3_clampi(renderer->letterbox_height, 1, framebuffer_h - read_y);
    framebuffer = (uint8_t*)ToriMem_Alloc(ToriMem_Renderer(), (size_t)read_w * (size_t)read_h * 4u);
    assert(framebuffer);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    if( offscreen )
        glBindFramebuffer(GL_FRAMEBUFFER, renderer->scale_fbo);
    glReadPixels(read_x, read_y, read_w, read_h, GL_RGBA, GL_UNSIGNED_BYTE, framebuffer);
    if( offscreen )
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    scale_x = (float)read_w / (float)width;
    scale_y = (float)read_h / (float)height;
    for( y = 0; y < height; y++ )
    {
        /* GL reports rows bottom-up; the client's buffers are top-down. */
        int source_y = (int)((float)(height - 1 - y) * scale_y);
        int x;
        source_y = es3_clampi(source_y, 0, read_h - 1);
        for( x = 0; x < width; x++ )
        {
            int source_x = (int)((float)x * scale_x);
            const uint8_t* source;
            uint32_t alpha;
            source_x = es3_clampi(source_x, 0, read_w - 1);
            source = framebuffer + ((size_t)source_y * (size_t)read_w + (size_t)source_x) * 4u;
            /* The offscreen alpha channel is blend residue; the presented
             * picture is opaque (the present shader writes alpha 1). */
            alpha = offscreen ? 0xffu : (uint32_t)source[3];
            pixels[y * width + x] = (int)((alpha << 24) | ((uint32_t)source[0] << 16) |
                                          ((uint32_t)source[1] << 8) | (uint32_t)source[2]);
        }
    }
    ToriMem_Free(ToriMem_Renderer(), framebuffer);
    return true;
}

char const*
TRSPK_Renderer_ES3_Name(struct TRSPK_Renderer_ES3 const* renderer)
{
    assert(renderer);
    return renderer->name;
}

#if TORIRS_CLIENT_MONITOR
/* The GL string `name`, cut to `size`; false when no context is current. */
static bool
es3_monitor_string(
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
TRSPK_Renderer_ES3_MonitorInfo(
    struct TRSPK_Renderer_ES3* renderer,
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
        es3_monitor_string(GL_RENDERER, renderer->monitor_gpu, sizeof(renderer->monitor_gpu)) )
        (void)es3_monitor_string(GL_VERSION, renderer->monitor_version, sizeof(renderer->monitor_version));
    *out_gpu = renderer->monitor_gpu[0] ? renderer->monitor_gpu : NULL;
    *out_version = renderer->monitor_gpu[0] ? renderer->monitor_version : NULL;

    /* The GPU POOL whole (trspk_bake_pool_bytes): the drawn and staged
     * builds' arenas, the spares it keeps at rest for the next stage and the
     * ones held past their last draw, and the static group's page buffers
     * and their spares -- every buffer it made and has not deleted. The
     * builds' arenas alone left out the floor of spares, about a scene's
     * worth (logs/taskq/painter_nocopy/NOTES.md). Then the dynamic group,
     * every frame slot of the index and frame streams, and the two atlases. */
    bytes += trspk_bake_pool_bytes(&renderer->bake);
    bytes += (uint64_t)renderer->groups[TRSPK_VBO_GROUP_DYNAMIC].gpu_capacity * renderer->group_vertex_size;
    for( uint32_t slot = 0; slot < ES3_FRAMES_IN_FLIGHT; slot++ )
        bytes += (uint64_t)renderer->index_stream.capacities[slot] + renderer->frame_stream.capacities[slot];
    if( renderer->atlas_texture )
        bytes += (uint64_t)renderer->atlas.stride * renderer->atlas.height;
    if( renderer->ui_sprite_atlas_texture )
        bytes += (uint64_t)renderer->ui_sprite_atlas.stride * renderer->ui_sprite_atlas.height;
    *out_gpu_bytes = bytes;
}
#endif /* TORIRS_CLIENT_MONITOR */

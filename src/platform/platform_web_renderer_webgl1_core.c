/**
 * The GLES2 renderer core: the context, the programs, the world texture atlas,
 * every retained CPU/GPU vertex buffer, the per-frame index stream and the
 * command dispatch.
 *
 * What it deliberately does not know is how the world's triangles get ordered.
 * It does not know it in the strong sense: there is no test anywhere in this
 * file for which of the two world paths is running. Each is a WHOLE renderer
 * that composes the toolkit below, and they share nothing with each other:
 *
 *   platform_web_renderer_webgl1_painter.c   painter's algorithm
 *   platform_web_renderer_webgl1_zbuffer.c   hardware depth test
 *
 * The caller picks one by calling its Init, and keeps calling that one's
 * Execute, DrawBootBar and RenderFrame. ::zbuffer is the depth renderer's
 * own state, not a selector anything reads.
 * See 3rd/trspk/es2/es2_core.h for the contract and for what the
 * GLES2 ceiling turned into here.
 *
 * The retained model is the D3D9 renderer's, kept on purpose (see
 * platform_win32_renderer_d3d9_core.c): two arena groups (STATIC, retained
 * across frames; DYNAMIC, refilled every frame for actors), plus the static
 * world's zones (core/trspk_zone.h), a buffer each, whose 64K pages are what
 * the U16 index stream addresses.
 */

#include "telemetry/telemetry.h"
#include "render/trspk_bake_telemetry.h"
/* A line of telemetry's rebuild_timing source, in a rebuild_log block (the
 * es2_report_line form, through the module). */
#define es2_telem_line(fmt, ...) TORI_TELEM_LINE(REBUILD_TIMING, fmt "\n", __VA_ARGS__)
#include "es2/es2_core.h"
#include "perf/client_monitor.h"
#include "platform/platform_web_telemetry.h"

#include "engine/boot_bar.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "platform/platform_window.h"
#include "torirs_env.h"
#include "es2/es2_shaders.h"

#include "core/trspk_math.h"
#include "toridraw.h"
#include "toridraw_element_id.h"
#include "toridraw_math.h"
#include "painters/painters.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- this family's specialisations ------------------------------------------------ */

/*
 * WEB (wasm). The webgl1 counterparts. Portable C only.
 */

void
es2_apply_animation(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_Model* command)
{
    assert(renderer);
    assert(command);
    /* Re-applied every frame. The resolved path's saving is a phone's to
     * take; here the pose table it leans on is not the thing under pressure,
     * and this keeps the browser build free of a decision it cannot make. */
    ToriDraw_SceneElementApplyAnimation(
        renderer->scene, command->element_id, command->anim_index == 0, command->anim_frame);
}

static bool
es2_bake_ordered_fast(
    struct TRSPK_VBO* vbo,
    uint32_t vertex_base,
    const struct ToriDraw_Model* full_model,
    const int* face_order,
    uint32_t written_count,
    const float* world_xyz,
    bool ordered_painter)
{
    /*
     * No fast encoder here, so the core's generic loop does every actor.
     *
     * Declining in one place is the point: the packed word encoder is written
     * for armv7 and this lane never calls it, so nothing in the browser build
     * has to carry a test for whether it should.
     */
    (void)vbo;
    (void)vertex_base;
    (void)full_model;
    (void)face_order;
    (void)written_count;
    (void)world_xyz;
    (void)ordered_painter;
    return false;
}


#if defined(TORIRS_BAKE_CHAIN_CAPTURE)
#include "es2/es2_bake_capture.u.c"
#elif defined(TORIRS_BAKE_VERIFY)
#include "../../tools/perf/bake_chain_format.h"
#endif



#if defined(TORIRS_MODEL_CHAIN_CAPTURE)
#include "es2/es2_chain_capture.u.c"
#endif

_Static_assert(
    ES2_ATLAS_COLS * TRSPK_ATLAS_TILE == ES2_ATLAS_DIM,
    "the atlas grid must tile the atlas exactly");
_Static_assert(
    ES2_ATLAS_COLS * ES2_ATLAS_COLS == ES2_ATLAS_SLOTS,
    "the slot count is the grid squared");
_Static_assert(
    sizeof(struct TRSPK_VertexGLES2V16) == 16u,
    "the world vertex layout is what the attribute pointers describe");
_Static_assert(
    sizeof(struct ES2VertexUI) == 28u,
    "the UI vertex layout is what the attribute pointers describe");
_Static_assert(
    sizeof(struct ES2VertexRotmask) == 32u,
    "the rotmask vertex layout is what the attribute pointers describe");
_Static_assert(
    ES2_ATTRIB_TEXINFO == ES2_ATTRIB_MASK_TEXCOORD,
    "the fourth attribute slot is shared: world texinfo or rotmask mask uv");

enum ES2StreamLayout
{
    ES2_STREAM_NONE = 0,
    ES2_STREAM_WORLD = 1,
    ES2_STREAM_UI = 2,
    ES2_STREAM_ROTMASK = 3,
};

#define ES2_VERTEX_STRIDE ((GLsizei)sizeof(struct TRSPK_VertexGLES2V16))

/* ---- cached GL state ------------------------------------------------------ */

void
es2_set_blend(struct TRSPK_Renderer_ES2* renderer, bool enabled)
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
es2_set_depth(struct TRSPK_Renderer_ES2* renderer, bool test, bool write)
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
es2_set_cull(struct TRSPK_Renderer_ES2* renderer, bool enabled)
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
es2_set_scissor(struct TRSPK_Renderer_ES2* renderer, const struct ES2Rect* rect)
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
es2_bind_texture0(struct TRSPK_Renderer_ES2* renderer, GLuint texture)
{
    assert(renderer);
    if( renderer->bound_texture0 == texture )
        return;
    glBindTexture(GL_TEXTURE_2D, texture);
    renderer->bound_texture0 = texture;
}

void
es2_bind_texture1(struct TRSPK_Renderer_ES2* renderer, GLuint texture)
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
es2_use_program(struct TRSPK_Renderer_ES2* renderer, const struct ES2Program* program)
{
    assert(renderer);
    assert(program);
    if( renderer->current_program == program )
        return;
    glUseProgram(program->id);
    renderer->current_program = program;
}

void
es2_bind_array_buffer(struct TRSPK_Renderer_ES2* renderer, GLuint buffer)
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
es2_blend_func_default(void)
{
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

void
es2_state_reset(struct TRSPK_Renderer_ES2* renderer)
{
    glDisable(GL_BLEND);
    es2_blend_func_default();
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
    renderer->current_program = NULL;
    renderer->stream_buffer = 0u;
    renderer->stream_byte_offset = 0u;
    renderer->stream_layout = ES2_STREAM_NONE;
    /* The zone origin's constant is sent again at the first world bind. */
    renderer->zone_origin_set = false;
}

/* ---- programs --------------------------------------------------------------- */

/*
 * What this renderer calls itself, for every line the core logs.
 *
 * A file static rather than a field, because six of the places that log --
 * the shader compiler, the program linker, the GL error drain -- have no
 * renderer in scope and threading one through them would be plumbing for a
 * string that cannot vary: main.c starts at most one GPU renderer at a time
 * (MainRenderer_Start asserts it) and the value is the LANE's, fixed for the
 * build. TRSPK_Renderer_ES2_New sets it; it is a literal owned by the lane file.
 */
static char const* g_es2_name = "ES2";

char const*
es2_log_name(void)
{
    return g_es2_name;
}

bool
es2_check_error(const char* where)
{
    GLenum error = glGetError();
    if( error == GL_NO_ERROR )
        return true;
    TORIRS_ERR("%s: %s: glGetError 0x%x\n", g_es2_name, where, (unsigned)error);
    return false;
}

static GLuint
es2_compile_shader(GLenum type, const char* source)
{
    GLuint shader = glCreateShader(type);
    GLint ok = 0;
    if( shader == 0u )
    {
        TORIRS_ERR("%s: glCreateShader failed\n", g_es2_name);
        return 0u;
    }
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if( !ok )
    {
        char log[1024];
        glGetShaderInfoLog(shader, (GLsizei)sizeof(log), NULL, log);
        TORIRS_ERR("%s: shader compile failed: %s\n", g_es2_name, log);
        glDeleteShader(shader);
        return 0u;
    }
    return shader;
}

static bool
es2_link_program(
    struct ES2Program* program,
    const char* vertex_source,
    const char* fragment_source,
    bool has_mask_attribute,
    bool has_texinfo_attribute,
    const char* label)
{
    GLuint vertex_shader = es2_compile_shader(GL_VERTEX_SHADER, vertex_source);
    GLuint fragment_shader = es2_compile_shader(GL_FRAGMENT_SHADER, fragment_source);
    GLint ok = 0;

    memset(program, 0, sizeof(*program));
    if( vertex_shader == 0u || fragment_shader == 0u )
    {
        if( vertex_shader )
            glDeleteShader(vertex_shader);
        if( fragment_shader )
            glDeleteShader(fragment_shader);
        TORIRS_ERR("%s: %s: shaders did not compile\n", g_es2_name, label);
        return false;
    }
    program->id = glCreateProgram();
    if( program->id == 0u )
    {
        glDeleteShader(vertex_shader);
        glDeleteShader(fragment_shader);
        TORIRS_ERR("%s: %s: glCreateProgram failed\n", g_es2_name, label);
        return false;
    }
    glAttachShader(program->id, vertex_shader);
    glAttachShader(program->id, fragment_shader);
    /* Before the link, so every program agrees on where each attribute
     * lives and a program switch never re-enables arrays. */
    glBindAttribLocation(program->id, ES2_ATTRIB_POSITION, "a_position");
    glBindAttribLocation(program->id, ES2_ATTRIB_TEXCOORD, "a_texcoord");
    glBindAttribLocation(program->id, ES2_ATTRIB_COLOR, "a_color");
    if( has_texinfo_attribute )
        glBindAttribLocation(program->id, ES2_ATTRIB_TEXINFO, "a_texinfo");
    if( has_mask_attribute )
        glBindAttribLocation(program->id, ES2_ATTRIB_MASK_TEXCOORD, "a_mask_texcoord");
    /* The world programs' zone origin (es2_shaders.h); a name a program does
     * not declare binds nothing. */
    glBindAttribLocation(program->id, ES2_ATTRIB_ZONE_ORIGIN, "a_zone_origin");
    glLinkProgram(program->id);
    glDeleteShader(vertex_shader);
    glDeleteShader(fragment_shader);
    glGetProgramiv(program->id, GL_LINK_STATUS, &ok);
    if( !ok )
    {
        char log[1024];
        glGetProgramInfoLog(program->id, (GLsizei)sizeof(log), NULL, log);
        TORIRS_ERR("%s: %s: link failed: %s\n", g_es2_name, label, log);
        glDeleteProgram(program->id);
        program->id = 0u;
        return false;
    }
    program->u_matrix = glGetUniformLocation(program->id, "u_matrix");
    program->u_clock = glGetUniformLocation(program->id, "u_clock");
    program->u_tile_anim = glGetUniformLocation(program->id, "u_tile_anim");
    program->tile_anim_pushed = 0u;
    program->u_texture = glGetUniformLocation(program->id, "s_texture");
    program->u_mask = glGetUniformLocation(program->id, "s_mask");
    program->u_mask_invert = glGetUniformLocation(program->id, "u_mask_invert");
    /* Sampler bindings never change: unit 0 is the texture, unit 1 the mask. */
    glUseProgram(program->id);
    if( program->u_texture >= 0 )
        glUniform1i(program->u_texture, 0);
    if( program->u_mask >= 0 )
        glUniform1i(program->u_mask, 1);
    glUseProgram(0);
    return es2_check_error(label);
}

static void
es2_delete_program(struct ES2Program* program)
{
    if( program->id )
        glDeleteProgram(program->id);
    memset(program, 0, sizeof(*program));
}

/* The interface layer's composite: the present's vertex shader, and the
 * two uniforms ES2Program has no field for. */
static bool
es2_link_ui_composite_program(struct TRSPK_Renderer_ES2* renderer)
{
    if( !es2_link_program(
            &renderer->program_ui_composite,
            es2_present_vertex_shader,
            es2_ui_composite_fragment_shader,
            false,
            false,
            "ui composite") )
        return false;
    renderer->ui_composite_u_size =
        glGetUniformLocation(renderer->program_ui_composite.id, "u_size");
    renderer->ui_composite_u_filter =
        glGetUniformLocation(renderer->program_ui_composite.id, "u_filter");
    return true;
}

static bool
es2_create_programs(struct TRSPK_Renderer_ES2* renderer)
{
    const char* shader_override=getenv("TORIRS_GLES2_FAST_SHADER");
    const char* gpu=(const char*)glGetString(GL_RENDERER);
    renderer->world_fast_shader=shader_override ? shader_override[0]!='0'
        : gpu && strstr(gpu,"Adreno") && strstr(gpu,"320");
    /* Fresh program objects hold no uniform values yet. */
    renderer->ui_projection_pushed = false;
    renderer->rotmask_projection_pushed = false;
    return es2_link_program(
               &renderer->program_world_plain,
               es2_world_vertex_shader,
               es2_world_plain_fragment_shader,
               false,
               true,
               "world (plain)") &&
        es2_link_program(
               &renderer->program_world_cutout,
               es2_world_vertex_shader,
               es2_world_cutout_fragment_shader,
               false,
               true,
               "world (cutout)") &&
        es2_link_program(&renderer->program_world_fast_plain,es2_world_vertex_shader,
               es2_world_fast_plain_fragment_shader,false,true,"world fast plain") &&
        es2_link_program(&renderer->program_world_fast_cutout,es2_world_vertex_shader,
               es2_world_fast_cutout_fragment_shader,false,true,"world fast cutout") &&
        es2_link_program(
               &renderer->program_ui,
               es2_ui_vertex_shader,
               es2_ui_fragment_shader,
               true,
               true,
               "ui") &&
        es2_link_program(
               &renderer->program_rotmask,
               es2_rotmask_vertex_shader,
               es2_rotmask_fragment_shader,
               true,
               false,
               "rotmask") &&
        es2_link_program(
               &renderer->program_present,
               es2_present_vertex_shader,
               es2_present_fragment_shader,
               false,
               false,
               "present") &&
        es2_link_ui_composite_program(renderer);
}

/* ---- letterbox and rectangles ---------------------------------------------- */

/* The output rect, the render target and the letterbox inside it.
 * `allow_offscreen` false draws direct even when the render size differs
 * (the boot bar, which has no frame end to present from). */
void
es2_update_letterbox(struct TRSPK_Renderer_ES2* renderer, bool allow_offscreen)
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
    renderer->target_offscreen = allow_offscreen &&
        (present.render_w != present.output.w || present.render_h != present.output.h);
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
es2_scissor_rect(
    const struct TRSPK_Renderer_ES2* renderer,
    int logical_x,
    int logical_y,
    int logical_width,
    int logical_height,
    struct ES2Rect* out)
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
        renderer->height <= 0 || renderer->letterbox_width <= 0 ||
        renderer->letterbox_height <= 0 )
        return false;
    x0 = es2_clampi(logical_x, 0, renderer->width);
    y0 = es2_clampi(logical_y, 0, renderer->height);
    x1 = es2_clampi(logical_x + logical_width, 0, renderer->width);
    y1 = es2_clampi(logical_y + logical_height, 0, renderer->height);
    if( x1 <= x0 || y1 <= y0 )
        return false;
    left = renderer->letterbox_x +
        (int)((int64_t)x0 * renderer->letterbox_width / renderer->width);
    top = renderer->letterbox_top +
        (int)((int64_t)y0 * renderer->letterbox_height / renderer->height);
    right = renderer->letterbox_x +
        (int)(((int64_t)x1 * renderer->letterbox_width + renderer->width - 1) /
              renderer->width);
    bottom = renderer->letterbox_top +
        (int)(((int64_t)y1 * renderer->letterbox_height + renderer->height - 1) /
              renderer->height);
    left = es2_clampi(left, 0, renderer->target_width);
    right = es2_clampi(right, left, renderer->target_width);
    top = es2_clampi(top, 0, renderer->target_height);
    bottom = es2_clampi(bottom, top, renderer->target_height);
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
es2_decode_texture_rgba(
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
es2_reserve_upload_stage(struct TRSPK_Renderer_ES2* renderer, size_t needed)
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
 * Only the merged dirty rectangle goes up, and the rows are packed into a
 * tight staging buffer first because GLES2 has no GL_UNPACK_ROW_LENGTH: a
 * sub-rectangle of a wider source cannot be handed to glTexSubImage2D in
 * place. The first upload allocates the texture from the whole CPU atlas.
 */
static bool
es2_upload_atlas_texture(
    struct TRSPK_Renderer_ES2* renderer,
    struct TRSPK_Atlas* atlas,
    GLuint texture,
    bool* allocated,
    GLenum filter)
{
    struct TRSPK_AtlasDirtyRect dirty;
    uint32_t y;

    assert(renderer);
    assert(atlas);
    assert(allocated);
    if( !trspk_atlas_is_initialized(atlas) || !atlas->pixels || texture == 0u )
        return false;
    es2_bind_texture0(renderer, texture);
    if( !*allocated )
    {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (GLint)filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (GLint)filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(
            GL_TEXTURE_2D,
            0,
            GL_RGBA,
            (GLsizei)atlas->width,
            (GLsizei)atlas->height,
            0,
            GL_RGBA,
            GL_UNSIGNED_BYTE,
            atlas->pixels);
        *allocated = true;
        trspk_atlas_clear_dirty(atlas);
        return true;
    }
    if( !trspk_atlas_get_dirty_rect(atlas, &dirty) || dirty.w == 0u || dirty.h == 0u )
    {
        trspk_atlas_clear_dirty(atlas);
        return true;
    }
    es2_reserve_upload_stage(renderer, (size_t)dirty.w * dirty.h * 4u);
    for( y = 0u; y < dirty.h; y++ )
        memcpy(
            renderer->upload_stage + (size_t)y * dirty.w * 4u,
            atlas->pixels + (size_t)(dirty.y + y) * atlas->stride + (size_t)dirty.x * 4u,
            (size_t)dirty.w * 4u);
    glTexSubImage2D(
        GL_TEXTURE_2D,
        0,
        (GLint)dirty.x,
        (GLint)dirty.y,
        (GLsizei)dirty.w,
        (GLsizei)dirty.h,
        GL_RGBA,
        GL_UNSIGNED_BYTE,
        renderer->upload_stage);
    trspk_atlas_clear_dirty(atlas);
    return true;
}

bool
es2_upload_atlas(struct TRSPK_Renderer_ES2* renderer)
{
    assert(renderer);
    if( !renderer->gl_context )
        return false;
    if( !trspk_atlas_is_dirty(&renderer->atlas) && renderer->atlas_texture_allocated )
        return true;
    if( !es2_upload_atlas_texture(
            renderer,
            &renderer->atlas,
            renderer->atlas_texture,
            &renderer->atlas_texture_allocated,
            GL_NEAREST) )
        return false;
    return true;
}

/** The UI atlas upload lives with the UI, but shares the packed-row path. */
bool
es2_upload_ui_atlas_texture(struct TRSPK_Renderer_ES2* renderer);
bool
es2_upload_ui_atlas_texture(struct TRSPK_Renderer_ES2* renderer)
{
    assert(renderer);
    return es2_upload_atlas_texture(
        renderer,
        &renderer->ui_sprite_atlas,
        renderer->ui_sprite_atlas_texture,
        &renderer->ui_sprite_atlas_allocated,
        GL_NEAREST);
}

int
es2_texture_slot(struct TRSPK_Renderer_ES2* renderer, int tex_id)
{
    int slot;
    assert(renderer);
    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY )
        return -1;
    slot = renderer->tex_slot_of_id[tex_id];
    if( slot >= 0 )
        return slot;
    if( renderer->tex_slot_next >= ES2_ATLAS_SLOTS )
    {
        static bool warned;
        if( !warned )
        {
            TORIRS_LOG("%s: the 2048x2048 world texture atlas is full\n", g_es2_name);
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
es2_texture_anim_bytes(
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
    speed = es2_clampi(texture->animation_speed, -127, 127);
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
es2_scene_texture(struct TRSPK_Renderer_ES2* renderer, int tex_id)
{
    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY || !renderer->scene )
        return NULL;
    return ToriDraw_TextureMapGet(
        &ToriDraw_SceneTexState(renderer->scene)->texture_map, tex_id);
}

/* Tile `slot`'s entry in the scroll table (es2_core.h, tile_anim). */
static void
es2_tile_anim_set(
    struct TRSPK_Renderer_ES2* renderer,
    int slot,
    uint8_t anim_u,
    uint8_t anim_v)
{
    float const pair = (float)anim_u + 256.0f * (float)anim_v;
    assert(renderer);
    assert(slot >= 0);
    assert((uint32_t)slot < ES2_ATLAS_SLOTS);
    if( renderer->tile_anim[slot] == pair )
        return;
    renderer->tile_anim[slot] = pair;
    renderer->tile_anim_serial++;
}

/*
 * A texture's scroll, known now (its texels landed): its tile's entry in the
 * scroll table. Geometry can be baked before its asynchronously requested
 * texture is in the scene map, when its scroll is unknown; no baked vertex
 * carries the scroll (they name their tile, es2_shaders.h), so nothing is
 * patched and nothing needs a CPU copy of the bakes to patch.
 */
static void
es2_refresh_texture_animation(struct TRSPK_Renderer_ES2* renderer, int tex_id)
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
    es2_texture_anim_bytes(es2_scene_texture(renderer, tex_id), &anim_u, &anim_v);
    es2_tile_anim_set(renderer, slot, anim_u, anim_v);
}

bool
es2_load_texture_object(
    struct TRSPK_Renderer_ES2* renderer,
    int tex_id,
    const struct ToriDraw_Texture* texture)
{
    static uint8_t rgba[TRSPK_ATLAS_TILE * TRSPK_ATLAS_TILE * 4u];
    int slot;
    assert(renderer);
    assert(texture);
    assert(tex_id >= 0);
    assert(tex_id < TORIDRAW_TEXTURE_ID_CAPACITY);
    if( !texture->texels )
        return false;
    slot = es2_texture_slot(renderer, tex_id);
    if( slot < 0 )
        return false;
    es2_decode_texture_rgba(texture, TRSPK_ATLAS_TILE, rgba);
    if( !trspk_atlas_grid_insert_at(
            &renderer->atlas,
            (uint32_t)slot,
            rgba,
            TRSPK_ATLAS_TILE * 4u,
            TRSPK_ATLAS_TILE,
            TRSPK_ATLAS_TILE,
            NULL) )
        return false;
    renderer->tex_resident[slot] = 1u;
    if( texture->animation_direction != TORIDRAW_TEXANIM_DIRECTION_NONE )
        es2_refresh_texture_animation(renderer, tex_id);
    return true;
}

/** Reserve the slot and, when the scene already holds the texels, upload
 *  them. The slot is what a bake encodes, resident or not. */
int
es2_ensure_texture(struct TRSPK_Renderer_ES2* renderer, int tex_id)
{
    struct ToriDraw_Texture* texture;
    int slot;
    assert(renderer);
    if( tex_id < 0 )
        return -1;
    slot = es2_texture_slot(renderer, tex_id);
    if( slot < 0 )
        return -1;
    if( renderer->tex_resident[slot] )
        return slot;
    texture = es2_scene_texture(renderer, tex_id);
    if( texture )
        (void)es2_load_texture_object(renderer, tex_id, texture);
    return slot;
}

void
es2_unload_texture(struct TRSPK_Renderer_ES2* renderer, int tex_id)
{
    int slot;
    assert(renderer);
    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY )
        return;
    slot = renderer->tex_slot_of_id[tex_id];
    if( slot >= 0 && (uint32_t)slot < ES2_ATLAS_SLOTS && renderer->atlas.pixels )
    {
        struct TRSPK_AtlasTile tile;
        /* A deferred widget-model draw samples the world atlas when it is
         * ISSUED, not when it was recorded; clearing this tile now would
         * reach the GPU on the next atlas upload, ahead of that draw. Issue
         * what is recorded first. */
        if( renderer->in2d )
            es2_ui_flush(renderer);
        if( trspk_atlas_grid_tile_for_slot(&renderer->atlas, (uint32_t)slot, &tile) )
        {
            (void)trspk_atlas_clear_rect(&renderer->atlas, tile.x, tile.y, tile.w, tile.h);
            renderer->tex_resident[slot] = 0u;
        }
    }
}

/* Vertex-level tile mapping, for the transient widget-model triangles that
 * go through the UI program and so get no per-fragment wrap. The clamp to the
 * tile interior is the fixed-function D3D9 rule. */
void
es2_map_atlas_uv(int slot, float local_u, float local_v, float* out_u, float* out_v)
{
    const float cell = (float)TRSPK_ATLAS_TILE / (float)ES2_ATLAS_DIM;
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
    *out_u = (float)(index & (ES2_ATLAS_COLS - 1u)) * cell + local_u * cell;
    *out_v = (float)(index / ES2_ATLAS_COLS) * cell + local_v * cell;
}

/* ---- per-frame stream sets --------------------------------------------------- */

/* Rotate every stream set onto this frame's buffer. */
void
es2_stream_sets_begin_frame(struct TRSPK_Renderer_ES2* renderer)
{
    struct ES2StreamSet* sets[4];
    uint32_t set_index;
    renderer->frame_slot = (renderer->frame_slot + 1u) % ES2_FRAMES_IN_FLIGHT;
    sets[0] = &renderer->index_stream;
    sets[1] = &renderer->dynamic_stream;
    sets[2] = &renderer->frame_stream;
    sets[3] = &renderer->ui_stream;
    for( set_index = 0u; set_index < 4u; set_index++ )
    {
        struct ES2StreamSet* set = sets[set_index];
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
 * buffer was last read ES2_FRAMES_IN_FLIGHT frames ago, so the write
 * never lands on an outstanding draw. Returns the byte offset the payload
 * landed at.
 *
 * Growth reallocates the store with glBufferData(NULL) and the bytes already
 * in [0, offset) are GONE from the new store: ES 2.0 has no copy between
 * buffers and no read-back, so nothing here can carry them over. What GL
 * does guarantee is that draws already ISSUED against the old store keep
 * reading the old store (orphaning: a BufferData on a buffer with pending
 * reads leaves those reads their data). So growth is safe in exactly one of
 * two cases, and the caller says which:
 *
 *   offset == 0                 nothing appended this frame is lost;
 *   earlier_appends_drawn       every earlier append of this frame has had
 *                               its draw issued (the immediate 2D path draws
 *                               right after each append), so losing the
 *                               bytes loses nothing a draw still wants.
 *
 * Anything else -- an earlier append still waiting to be drawn when the
 * store is replaced -- would draw from a buffer whose prefix is undefined,
 * and is a contract violation here, not a case to handle.
 */
uint32_t
es2_stream_set_append(
    struct ES2StreamSet* set,
    uint32_t slot,
    GLenum target,
    uint32_t initial_bytes,
    const void* data,
    uint32_t bytes,
    bool earlier_appends_drawn)
{
    uint32_t offset = set->head;
    assert(set->buffers[slot]);
    glBindBuffer(target, set->buffers[slot]);
    if( offset + bytes > set->capacities[slot] )
    {
        uint32_t const capacity = trspk_gpu_capacity_for(
            set->capacities[slot] ? set->capacities[slot] : initial_bytes, offset + bytes, 64u * 1024u);
        assert(offset == 0u || earlier_appends_drawn);
        (void)earlier_appends_drawn; /* only the assert reads it; NDEBUG builds */
        glBufferData(target, (GLsizeiptr)capacity, NULL, GL_DYNAMIC_DRAW);
        set->capacities[slot] = capacity;
    }
    glBufferSubData(target, (GLintptr)offset, (GLsizeiptr)bytes, data);
    set->head = offset + ((bytes + 3u) & ~3u);
    return offset;
}

/* es2_stream_set_append of a VBO's vertices [first, end), a page's run at a
 * time (core/trspk_vbo.h: there is no one pointer to them). ES 2.0 cannot
 * copy between buffers, so the store is sized for the whole range first --
 * by the one growth the single append would have made, under the same
 * condition -- and the runs are written end to end into it: vertex i is at
 * the returned offset plus (i - first) * stride, as from one copy. */
static uint32_t
es2_stream_set_append_vbo(
    struct ES2StreamSet* set,
    uint32_t slot,
    GLenum target,
    uint32_t initial_bytes,
    const struct TRSPK_VBO* vbo,
    uint32_t first,
    uint32_t end,
    bool earlier_appends_drawn)
{
    uint32_t const offset = set->head;
    uint32_t const bytes = (end - first) * vbo->stride;
    uint32_t at = offset;
    assert(set->buffers[slot]);
    assert(first < end);
    assert(vbo->stride % 4u == 0u);
    glBindBuffer(target, set->buffers[slot]);
    if( offset + bytes > set->capacities[slot] )
    {
        uint32_t const capacity = trspk_gpu_capacity_for(
            set->capacities[slot] ? set->capacities[slot] : initial_bytes, offset + bytes, 64u * 1024u);
        assert(offset == 0u || earlier_appends_drawn);
        (void)earlier_appends_drawn; /* only the assert reads it; NDEBUG builds */
        glBufferData(target, (GLsizeiptr)capacity, NULL, GL_DYNAMIC_DRAW);
        set->capacities[slot] = capacity;
    }
    while( first < end )
    {
        uint32_t const run = trspk_vbo_run(vbo, first, end);
        glBufferSubData(target, (GLintptr)at, (GLsizeiptr)(run * vbo->stride), trspk_vbo_at(vbo, first));
        at += run * vbo->stride;
        first += run;
    }
    set->head = offset + bytes;
    return offset;
}

/* glBufferSubData of a VBO's vertices [first, end) into the bound `target`
 * buffer, vertex i at byte (base_vertex + i) * stride: one call per run. */
static void
es2_buffer_sub_vbo(
    GLenum target,
    const struct TRSPK_VBO* vbo,
    uint64_t base_vertex,
    uint32_t first,
    uint32_t end)
{
    assert(vbo);
    while( first < end )
    {
        uint32_t const run = trspk_vbo_run(vbo, first, end);
        glBufferSubData(
            target,
            (GLintptr)((base_vertex + first) * vbo->stride),
            (GLsizeiptr)((size_t)run * vbo->stride),
            trspk_vbo_at(vbo, first));
        first += run;
    }
}

static void
es2_stream_set_destroy(struct ES2StreamSet* set)
{
    uint32_t slot;
    for( slot = 0u; slot < ES2_FRAMES_IN_FLIGHT; slot++ )
        if( set->buffers[slot] )
            glDeleteBuffers(1, &set->buffers[slot]);
    memset(set, 0, sizeof(*set));
}

/* ---- retained groups --------------------------------------------------------- */

static bool
es2_upload_group(struct TRSPK_Renderer_ES2* renderer, struct ES2ModelGroup* group)
{
    uint32_t vertex_count;
    uint32_t first = 0u;
    uint32_t end;
    size_t byte_count;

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
        return group->vbo_gpu != 0u;
    if( !group->reset_each_frame )
    {
        if( !group->vbo_gpu )
            glGenBuffers(1, &group->vbo_gpu);
        es2_bind_array_buffer(renderer, group->vbo_gpu);
    }

    if( group->reset_each_frame )
    {
        /* Rebuilt wholesale every frame, so it goes into this frame's buffer
         * of the dynamic stream set (see ES2_FRAMES_IN_FLIGHT). */
        uint32_t offset;
        byte_count = (size_t)vertex_count * sizeof(struct TRSPK_VertexGLES2V16);
        offset = es2_stream_set_append_vbo(
            &renderer->dynamic_stream,
            renderer->frame_slot,
            GL_ARRAY_BUFFER,
            ES2_DYNAMIC_STREAM_INIT_BYTES,
            group->vbo_cpu,
            0u,
            vertex_count,
            false);
        renderer->bound_array_buffer = group->vbo_gpu;
        group->gpu_base_vertex = offset / (uint32_t)sizeof(struct TRSPK_VertexGLES2V16);
        group->gpu_capacity = renderer->dynamic_stream.capacities[renderer->frame_slot] /
            (uint32_t)sizeof(struct TRSPK_VertexGLES2V16);
        trspk_vbo_clear_dirty(group->vbo_cpu);
        return true;
    }

    /* TORIRS_LOW_MEMORY: a group left holding more than three times what it
     * would be made at now (an arena that emptied after a region change) is
     * made again at that size, so the GPU memory goes back; the whole group
     * uploads again. Three, not two: a group that shrank at twice refilled
     * past its new size within seconds and regrew, re-uploading each time. */
    if( vertex_count > group->gpu_capacity ||
        (renderer->low_memory &&
         group->gpu_capacity / 3u > trspk_gpu_capacity_for(ES2_GPU_BUFFER_INIT, vertex_count, 1024u)) )
    {
        uint32_t const capacity = trspk_gpu_capacity_for(ES2_GPU_BUFFER_INIT, vertex_count, 1024u);
        glBufferData(
            GL_ARRAY_BUFFER,
            (GLsizeiptr)((size_t)capacity * sizeof(struct TRSPK_VertexGLES2V16)),
            NULL,
            GL_STATIC_DRAW);
        group->gpu_capacity = capacity;
        /* Nothing is in a buffer that did not exist a moment ago. */
        trspk_vbo_set_dirty(group->vbo_cpu);
    }
    /* Upload only what changed. The static group is one buffer holding every
     * retained model, and its flag is set by any one of them re-baking; the
     * bake records which vertices it wrote, and this sends that span. */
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
    byte_count = (size_t)(end - first) * sizeof(struct TRSPK_VertexGLES2V16);
    if( byte_count > 0u )
    {
        es2_buffer_sub_vbo(GL_ARRAY_BUFFER, group->vbo_cpu, 0u, first, end);
    }
    trspk_vbo_clear_dirty(group->vbo_cpu);
    return true;
}

void
es2_reset_group(struct ES2ModelGroup* group)
{
    assert(group);
    if( group->arena )
        trspk_modelarena_clear(group->arena);
}

void
es2_release_group(
    struct TRSPK_Renderer_ES2* renderer,
    struct ES2ModelGroup* group)
{
    assert(renderer);
    assert(group);
    if( group->arena )
        trspk_modelarena_release(group->arena);
    /* A whole region's animated scenery, every frame of it, can sit in the
     * static group: kept after the region went, it was the next region's
     * memory too (2026-11-28, es3_release_group). */
    if( group->vbo_gpu && renderer->gl_context && group->gpu_capacity > ES2_GPU_BUFFER_INIT )
    {
        es2_bind_array_buffer(renderer, group->vbo_gpu);
        glBufferData(
            GL_ARRAY_BUFFER,
            (GLsizeiptr)((size_t)ES2_GPU_BUFFER_INIT * sizeof(struct TRSPK_VertexGLES2V16)),
            NULL,
            GL_STATIC_DRAW);
        group->gpu_capacity = ES2_GPU_BUFFER_INIT;
    }
}

/* ---- the static world's runtime changes ------------------------------------- */

/*
 * An element that has been reloaded, animated or removed since its zone was
 * sent: its zone record is drawn no more (core/trspk_zone.h: a runtime change
 * hides its record; the replacement is drawn the retained way). Runtime locs
 * are not zone records (world_builder), and the scene hands a freed element
 * index straight back out, so the loc a script spawns over a world loc
 * usually arrives under the world loc's id -- without this, the zone record
 * was drawn in its place.
 */
static void
es2_zone_detach(
    struct TRSPK_Renderer_ES2* renderer,
    int element_id)
{
    assert(renderer);
    if( element_id < 0 )
        return;
    trspk_zone_hide(&renderer->bake, element_id);
}

bool
es2_binding_cpu_source(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t binding,
    const struct TRSPK_VBO** out_vbo,
    const struct TRSPK_Triangles** out_triangles)
{
    assert(renderer);
    assert(out_vbo);
    assert(out_triangles);
    /* Not a zone's: a zone keeps no CPU copy (core/trspk_zone.h). */
    assert(!es2_binding_is_zone(binding));
    if( binding < TRSPK_VBO_GROUP_COUNT )
    {
        *out_vbo = renderer->groups[binding].vbo_cpu;
        *out_triangles = &renderer->groups[binding].triangles;
        return *out_vbo != NULL;
    }
    if( binding == ES2_FRAME_STREAM_BINDING )
    {
        *out_vbo = renderer->frame_stream_cpu;
        *out_triangles = &renderer->frame_stream_triangles;
        return *out_vbo != NULL;
    }
    return false;
}

/* ---- the bake scheduler's back end (core/trspk_bake.h) ------------------------ */

static uint64_t
es2_bake_now_us(void* ctx)
{
    (void)ctx;
    return PlatformWindow_TicksUs();
}

/* The stage was just reported prepared (the module told the scene, which
 * the job's swap waits for): the pending window's zones are up
 * (core/trspk_zone.h). Said once a window by the module. */
static void
es2_bake_stage_prepared(
    void* ctx,
    int stage_id)
{
    struct TRSPK_Renderer_ES2* renderer = (struct TRSPK_Renderer_ES2*)ctx;
    struct TRSPK_ZoneTable const* table = renderer->bake.zones;
    uint32_t zones = 0u;
    uint64_t vertices = 0u;
    for( uint32_t z = 0u; z < table->high; z++ )
        if( table->zones[z].pending )
        {
            zones++;
            vertices += table->zones[z].used_vertices;
        }
    TORI_TELEM_EVENT(WEB_EVENTS,
        "gpu_stage_prepared",
        "{\"renderer\":\"webgl1\",\"zones\":%u,\"vertices\":%llu,\"frames\":%u}",
        zones,
        (unsigned long long)vertices,
        table->since_begun ? renderer->bake.frame_serial - table->since_first_frame : 0u);
    if( renderer->rebuild_log )
        es2_telem_line("es2_zone: stage id=%d prepared zones=%u vertices=%llu pool_mb=%llu",
            stage_id,
            zones,
            (unsigned long long)vertices,
            (unsigned long long)(trspk_bake_pool_bytes(&renderer->bake) >> 20));
}

static void
es2_bake_report(
    void* ctx,
    char const* kind,
    char const* json)
{
    struct TRSPK_Renderer_ES2* renderer = (struct TRSPK_Renderer_ES2*)ctx;
    TORI_TELEM_EVENT(BAKE_PROFILE, kind, "%s", json);
    if( renderer->rebuild_log )
        es2_telem_line("es2_world: %s %s", kind, json);
}

#if TORIRS_BAKE_PROFILING
/* BAKE_PROFILING only: the GPU the profile was taken on. */
static char const*
es2_bake_device(void* ctx)
{
    (void)ctx;
    return ToriPlatformWeb_GpuRenderer();
}
#endif

/* A zone's buffer (core/trspk_zone.h, THE BUFFERS), of this lane's vertex,
 * STATIC (written once, before it is first drawn; DYNAMIC made ANGLE's D3D11
 * backend stream every draw out of a system-memory copy), contents undefined.
 * Nothing without a context. No retained-group pages here: the static arena
 * keeps its own buffer. */
static uint32_t
es2_bake_buffer_create(
    void* ctx,
    uint32_t vertices,
    bool zone)
{
    struct TRSPK_Renderer_ES2* renderer = (struct TRSPK_Renderer_ES2*)ctx;
    uint64_t const bytes = (uint64_t)vertices * sizeof(struct TRSPK_VertexGLES2V16);
    GLuint buffer = 0u;
    assert(zone);
    (void)zone; /* read by the assert alone */
    if( !renderer->gl_context )
        return 0u;
    glGenBuffers(1, &buffer);
    es2_bind_array_buffer(renderer, buffer);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, NULL, GL_STATIC_DRAW);
    if( !buffer || !es2_check_error("zone buffer") )
    {
        /* ok:0 is the page's signal to take this renderer down
         * (src/web/torirs_host.js): sent whatever telemetry says. */
        ToriPlatformWeb_Telemetry(
            "gpu_world_alloc",
            "{\"renderer\":\"webgl1\",\"ok\":0,\"bytes\":%llu,\"vertices\":%u}",
            (unsigned long long)bytes,
            vertices);
        es2_bind_array_buffer(renderer, 0u);
        if( buffer )
            glDeleteBuffers(1, &buffer);
        return 0u;
    }
    return buffer;
}

static void
es2_bake_buffer_delete(
    void* ctx,
    uint32_t buffer)
{
    struct TRSPK_Renderer_ES2* renderer = (struct TRSPK_Renderer_ES2*)ctx;
    GLuint name = (GLuint)buffer;
    if( !renderer->gl_context )
        return;
    /* The attribute cache names a buffer by its GL name, which the GL may
     * hand out again: forget it if it is this one. */
    if( renderer->bound_array_buffer == name )
        es2_bind_array_buffer(renderer, 0u);
    if( renderer->stream_buffer == name )
        renderer->stream_buffer = 0u;
    glDeleteBuffers(1, &name);
}

/* ---- the static world's back end (core/trspk_zone.h) ------------------------ */

/* One record of a zone into the scratch, by the composing renderer's bake
 * (es2_zone_set_bake), at its zone-local position. */
static void
es2_bake_zone_record(
    void* ctx,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base)
{
    struct TRSPK_Renderer_ES2* renderer = (struct TRSPK_Renderer_ES2*)ctx;
    /* Both world renderers name their bake at their Init. */
    assert(renderer->zone_record_bake);
    renderer->zone_record_bake(renderer, zone, record, vbo, triangles, vertex_base);
}

/* A zone's scratch into its buffer, whole, from offset 0: vertex i at byte
 * i * 16, a glBufferSubData a scratch page (es2_buffer_sub_vbo), all in this
 * one call. The scratch kept every record inside one ES2_VBO_PAGE page, so
 * the buffer's pages are what a draw addresses with U16 indices. Nothing
 * without a context: the zone stays queued and is baked again when there is
 * one. */
static bool
es2_bake_zone_upload(
    void* ctx,
    uint32_t buffer,
    const struct TRSPK_VBO* vbo,
    uint32_t vertices)
{
    struct TRSPK_Renderer_ES2* renderer = (struct TRSPK_Renderer_ES2*)ctx;
    if( !renderer->gl_context )
        return false;
    assert(vbo->stride == sizeof(struct TRSPK_VertexGLES2V16));
    es2_bind_array_buffer(renderer, (GLuint)buffer);
    es2_buffer_sub_vbo(GL_ARRAY_BUFFER, vbo, 0u, 0u, vertices);
    return es2_check_error("zone upload");
}

static void
es2_bake_zone_dropped(
    void* ctx,
    uint32_t zone)
{
    struct TRSPK_Renderer_ES2* renderer = (struct TRSPK_Renderer_ES2*)ctx;
    if( renderer->zone_dropped )
        renderer->zone_dropped(renderer, zone);
}

/* The black box: one line a window presented ("present": its zones, those up,
 * those sent for it, the uploads and bytes of those, frames from the first
 * ZONE_BEGIN) and one when it is whole ("whole": the uploads after the
 * present, frames from it). */
static void
es2_bake_zone_window(
    void* ctx,
    char const* what,
    const struct TRSPK_ZoneWindowStats* stats)
{
    struct TRSPK_Renderer_ES2* renderer = (struct TRSPK_Renderer_ES2*)ctx;
    TORI_TELEM_EVENT(WEB_EVENTS,
        "gpu_zone_window",
        "{\"renderer\":\"webgl1\",\"what\":\"%s\",\"base_x\":%d,\"base_z\":%d,\"size\":%d,\"zones\":%u,"
        "\"uploaded\":%u,\"fresh\":%u,\"kept\":%u,\"kept_bytes\":%llu,\"uploads\":%u,\"bytes\":%llu,\"frames\":%u,\"pool_mb\":%llu}",
        what,
        stats->base_x,
        stats->base_z,
        stats->size,
        stats->zones,
        stats->uploaded,
        stats->fresh,
        stats->kept,
        (unsigned long long)stats->kept_bytes,
        stats->uploads,
        (unsigned long long)stats->bytes,
        stats->frames,
        (unsigned long long)(trspk_bake_pool_bytes(&renderer->bake) >> 20));
    if( renderer->rebuild_log )
        es2_telem_line("es2_zone: %s base=%d,%d size=%d zones=%u uploaded=%u fresh=%u kept=%u kept_kb=%llu uploads=%u kb=%llu frames=%u",
            what,
            stats->base_x,
            stats->base_z,
            stats->size,
            stats->zones,
            stats->uploaded,
            stats->fresh,
            stats->kept,
            (unsigned long long)(stats->kept_bytes >> 10),
            stats->uploads,
            (unsigned long long)(stats->bytes >> 10),
            stats->frames);
}

void
es2_zone_set_bake(
    struct TRSPK_Renderer_ES2* renderer,
    ES2ZoneRecordBake bake,
    ES2ZoneDropped dropped)
{
    assert(renderer);
    assert(bake);
    renderer->zone_record_bake = bake;
    renderer->zone_dropped = dropped;
}

void
es2_zone_command(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand* command)
{
    struct ToriRS_RenderCommand_Zone const* zone;
    assert(renderer);
    assert(command);
    zone = &command->u.zone;
    if( command->kind == TORIRSRC_ZONE_BEGIN )
        trspk_zone_begin(&renderer->bake, zone->zone_x, zone->zone_z, zone->tag);
    else if( command->kind == TORIRSRC_ZONE_END )
        trspk_zone_end(&renderer->bake, zone->zone_x, zone->zone_z);
    else if( command->kind == TORIRSRC_ZONE_DROP )
        trspk_zone_drop(&renderer->bake, zone->zone_x, zone->zone_z, zone->tag);
    else if( command->kind == TORIRSRC_ZONE_KEEP )
        trspk_zone_keep(&renderer->bake, zone->zone_x, zone->zone_z, zone->tag, zone->keep, zone->keep_count);
    else
    {
        assert(command->kind == TORIRSRC_WORLD_PRESENT);
        trspk_zone_present(&renderer->bake, zone->zone_x, zone->zone_z, zone->size_zones);
        /* A zone kept from the window before is placed at a new origin now:
         * the constant is sent again at the next bind. */
        renderer->zone_origin_set = false;
    }
}

/* BATCH3D_MODEL_ADD: a record of the open zone, at the command's zone-local
 * position, under track 0 and pose 0 (an add is a static model's rest pose). */
void
es2_zone_add(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_Batch* command)
{
    int face_count;
    assert(renderer);
    assert(command);
    if( command->element_id < 0 || command->model.kind == TORIDRAWMK_NONE )
        return;
    face_count = trspk_toridraw_face_count(command->model);
    /* An empty model is no record; one past a page was never a world pose
     * here (a zone's page cannot hold it): its draws bake it into the arena,
     * as they always did (the rule a ZONE_KEEP applies too). */
    if( !trspk_zone_record_fits(face_count) )
        return;
    trspk_zone_add(
        &renderer->bake,
        command->zone_x,
        command->zone_z,
        command->element_id,
        0,
        0,
        (uint32_t)face_count * 3u,
        command->model,
        &command->world_position);
}

void
es2_world_clear(
    struct TRSPK_Renderer_ES2* renderer,
    bool scene_reset)
{
    assert(renderer);
    TORI_TELEM_EVENT(WEB_EVENTS,
        "gpu_world_clear", "{\"renderer\":\"webgl1\",\"reset\":%d}", scene_reset ? 1 : 0);
    /* The scene drops a rebuild's zones one by one (ZONE_DROP) and the next
     * window keeps what it has (ZONE_KEEP): the drawn zones' records are
     * unbound from the elements cleared. A scene reset drops them all here,
     * unnamed. */
    trspk_zone_world_clear(&renderer->bake, scene_reset);
    /* The retained models went with view 0's static pool. */
    trspk_pose_table_clear(&renderer->poses);
    trspk_anim_track_forget_all(&renderer->anim_tracks);
    es2_release_group(renderer, &renderer->groups[TRSPK_VBO_GROUP_STATIC]);
}

bool
es2_zone_place(
    struct TRSPK_Renderer_ES2* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t* out_binding,
    uint32_t* out_page_base,
    uint32_t* out_local_base,
    uint32_t* out_vertex_count,
    int* out_record)
{
    struct TRSPK_ZoneRecord const* record;
    int r;
    assert(renderer);
    assert(out_binding);
    assert(out_page_base);
    assert(out_local_base);
    assert(out_vertex_count);
    assert(out_record);
    r = trspk_zone_find(renderer->bake.zones, element_id, anim_index, pose_id);
    if( r < 0 )
        return false;
    record = trspk_zone_record(renderer->bake.zones, r);
    /* Found and not held (trspk_bake_hold): its zone is up, and a record a
     * draw resolves to was baked (a hidden one never is, and stays hidden). */
    assert(record->vertex_base != UINT32_MAX);
    *out_binding = ES2_ZONE_BINDING + record->zone;
    *out_page_base = record->vertex_base & ~(ES2_VBO_PAGE - 1u);
    *out_local_base = record->vertex_base - *out_page_base;
    *out_vertex_count = record->vertex_count;
    *out_record = r;
    /* Inside one page: what a U16 index from the page's start reaches. */
    assert(*out_local_base + record->vertex_count <= ES2_VBO_PAGE);
    return true;
}

bool
es2_zone_record_bake_v16(
    struct TRSPK_Renderer_ES2* renderer,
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
    return es2_bake_pose_vertices(
        renderer, vbo, triangles, vertex_base, baking->model, &baking->position, NULL, 0, false);
}

/* The constant ES2_ATTRIB_ZONE_ORIGIN for a draw from `binding`: its zone's
 * origin less the presented window's base, zero for any other binding. Only
 * sent when it changes. */
static void
es2_zone_origin_apply(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t binding)
{
    int x = 0;
    int z = 0;
    if( es2_binding_is_zone(binding) )
        trspk_zone_origin(renderer->bake.zones, binding - ES2_ZONE_BINDING, &x, &z);
    if( renderer->zone_origin_set && renderer->zone_origin_x == x && renderer->zone_origin_z == z )
        return;
    glVertexAttrib4f(ES2_ATTRIB_ZONE_ORIGIN, (float)x, 0.0f, (float)z, 1.0f);
    renderer->zone_origin_x = x;
    renderer->zone_origin_z = z;
    renderer->zone_origin_set = true;
}

static void
es2_bake_init(struct TRSPK_Renderer_ES2* renderer)
{
    struct TRSPK_BakeBackend backend;
    struct TRSPK_BakeCaps caps;
    memset(&backend, 0, sizeof(backend));
    backend.ctx = renderer;
    backend.now_us = es2_bake_now_us;
    backend.scene = &renderer->scene;
    backend.stage_prepared = es2_bake_stage_prepared;
    backend.device = TRSPK_BAKE_PROF_HOOK(es2_bake_device);
    backend.report = es2_bake_report;
    backend.prof_on = TRSPK_BAKE_PROF_HOOK(TrspkBakeTelemetry_On);
    backend.buffer_create = es2_bake_buffer_create;
    backend.buffer_delete = es2_bake_buffer_delete;
    backend.zone_bake = es2_bake_zone_record;
    backend.zone_upload = es2_bake_zone_upload;
    backend.zone_dropped = es2_bake_zone_dropped;
    backend.zone_window = es2_bake_zone_window;
    memset(&caps, 0, sizeof(caps));
    /* Low memory too: the prebake keeps within gpu_world_cap_bytes (the low
     * cap there), zone by zone (trspk_bake.h THE STAGE). */
    caps.stage_prebake = true;
    caps.vertex_bytes = (uint32_t)sizeof(struct TRSPK_VertexGLES2V16);
    /* NO CPU COPY, on both paths: nothing reads a baked vertex back (the
     * scroll is the tile's, es2_shaders.h; the painter indexes a zone's
     * buffer as the depth path does), and a GPU loss bakes every zone again
     * from its records. The job's stage decision is then GPU bytes against
     * this cap, not the heap. */
    caps.gpu_world_cap_bytes = trspk_bake_gpu_cap_bytes(caps.vertex_bytes, renderer->low_memory);
    /* u8x4 not normalised is read as float: converted in the shader on
     * ANGLE's D3D11 (VERTEX_CONVERT_GPU), never on the CPU. */
    caps.layout = "16B s16x4 un8x4 s16x2 STATIC";
    /* The static world is zones (core/trspk_zone.h): a buffer each, baked
     * zone-local in the 16-byte vertex, addressed a 64K page at a time, the
     * window presented the only swap. */
    caps.zone_format = TRSPK_VERTEX_FORMAT_GLES2_V16;
    trspk_bake_init(&renderer->bake, &renderer->prep, &backend, caps);
}

/* ---- pose tables and the static arena ------------------------------------------ */

static void
es2_rebuild_static_pose_table(struct TRSPK_Renderer_ES2* renderer)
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
es2_compact_static_group(struct TRSPK_Renderer_ES2* renderer)
{
    struct TRSPK_ModelArena* arena;
    struct TRSPK_ModelArenaGCResult result;
    assert(renderer);
    arena = renderer->groups[TRSPK_VBO_GROUP_STATIC].arena;
    if( !arena )
        return;
    /* A compaction a page of vertices a frame (trspk_modelarena_gc_budget):
     * a pose-cache trim's re-sent 12-17 MB in one frame. */
    result = trspk_modelarena_gc_budget(arena, TRSPK_MODELARENA_GC_STEP_VERTICES);
    if( result.did_compact )
        es2_rebuild_static_pose_table(renderer);
}

static bool
es2_pose_element_is_retained(const struct TRSPK_Renderer_ES2* renderer, int element_id)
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
es2_pose_track_is_retained(
    const struct TRSPK_Renderer_ES2* renderer,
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
 * Bake one model pose into `vbo` at `vertex_base`, three vertices per face.
 *
 * Every texture decision is made here, once: the atlas slot (reserved even
 * when the texture is still loading, so the vertex already names the tile the
 * upload will fill), the tile bytes, the scroll bytes, and the colour in RGBA
 * byte order. The vertex keeps its LOCAL uv; the fragment shader wraps and
 * clamps it into the tile.
 */
bool
es2_bake_pose_vertices(
    struct TRSPK_Renderer_ES2* renderer,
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
    assert(renderer->scene);
    assert(vbo);
    assert(triangles);
    face_count = trspk_toridraw_face_count(model_handle);
    if( face_count <= 0 )
        return false;
    /* With a face order the pose is written in THAT order -- the painter
     * path's sorted actors -- and only the faces the order names. */
    written_count = face_order ? (uint32_t)(order_count > 0 ? order_count : 0) : (uint32_t)face_count;
    trspk_toridraw_placement_init(&placement, world_position);
    float* world_xyz=NULL;
    struct ToriDraw_Model* full_model=NULL;
    if( renderer->actor_world_cache_enabled && ordered_painter &&
        ToriDraw_ModelKindIsFull(model_handle.kind) )
    {
        full_model=(struct ToriDraw_Model*)ToriDraw_ModelRead(model_handle);
        if( written_count*3u>(uint32_t)full_model->vertex_count )
        {
            if( (uint32_t)full_model->vertex_count>renderer->actor_world_capacity )
            {
                float* grown=ToriMem_Realloc(ToriMem_Renderer(), renderer->actor_world_xyz,(size_t)full_model->vertex_count*3*sizeof(float));
                renderer->actor_world_xyz=grown;renderer->actor_world_capacity=(uint32_t)full_model->vertex_count;
            }
            if( (uint32_t)full_model->vertex_count<=renderer->actor_world_capacity )
            {
                world_xyz=renderer->actor_world_xyz;
                trspk_toridraw_world_vertices(full_model,&placement,world_xyz);
            }
        }
    }
#if defined(TORIRS_BAKE_CHAIN_CAPTURE)
    es2_bake_capture_begin(renderer,model_handle,world_position,face_order,order_count);
#endif

#if !defined(TORIRS_BAKE_CHAIN_CAPTURE) && !defined(TORIRS_BAKE_VERIFY)
    /* This lane's fast encoder, or a decline. @see es2_bake_ordered_fast at
     * the top of this file: it is written out per lane, not selected. */
    if( es2_bake_ordered_fast(
            vbo, vertex_base, full_model, face_order, written_count, world_xyz, ordered_painter) )
        return true;
#endif

    for( order_index = 0u; order_index < written_count; order_index++ )
    {
        struct TRSPK_ToriDrawBakeFaceVerts face;
        uint32_t face_index = face_order ? (uint32_t)face_order[order_index] : order_index;
        uint32_t vertex = vertex_base + order_index * 3u;
        uint8_t tile = 0u;
        float ua;
        float va;
        float ub;
        float vb;
        float uc;
        float vc;
        int config = ES2_TRIANGLE_UNTEXTURED;

        bool baked=false;
        if( face_index<(uint32_t)face_count )
        {
            if( world_xyz )
            {
                trspk_toridraw_bake_face_cached(full_model,face_index,&placement,NULL,
                    true,TRSPK_BAKE_COLOR_ARGB,world_xyz,&face);
                baked=true;
            }
            else
                baked=trspk_toridraw_bake_face_handle(model_handle,face_index,&placement,
                    NULL,true,TRSPK_BAKE_COLOR_ARGB,&face);
        }
        if( !baked )
        {
            /* A skipped face still owns its triplet in an ordered bake: leave
             * it fully transparent so the alpha test drops it. */
            if( face_order )
            {
                if( !ordered_painter ) trspk_triangles_set(
                    triangles, trspk_triangles_index_from_vertex(vertex), ES2_TRIANGLE_UNTEXTURED);
                trspk_vbo_write_vertex_gles2_v16(vbo, vertex, 0.0f, 0.0f, 0.0f, 0u, 0.5f, 0.5f, 0u);
                trspk_vbo_write_vertex_gles2_v16(vbo, vertex + 1u, 0.0f, 0.0f, 0.0f, 0u, 0.5f, 0.5f, 0u);
                trspk_vbo_write_vertex_gles2_v16(vbo, vertex + 2u, 0.0f, 0.0f, 0.0f, 0u, 0.5f, 0.5f, 0u);
            }
            continue;
        }

#if defined(TORIRS_BAKE_CHAIN_CAPTURE)
        es2_bake_capture_face(&face);
#endif
#if defined(TORIRS_BAKE_VERIFY)
        if( world_xyz )
        {
            struct TRSPK_ToriDrawBakeFaceVerts reference;
            trspk_toridraw_bake_face_handle(model_handle,face_index,&placement,renderer->scene,
                true,TRSPK_BAKE_COLOR_ARGB,&reference);
            struct BakeChainFace a=bake_chain_face(&face),b=bake_chain_face(&reference);
            if( memcmp(&a,&b,sizeof(a)) ){fprintf(stderr,"bake verification FAILED\n");abort();}
            static unsigned matched=0;
            if( (++matched%10000)==0 ) fprintf(stderr,"bake verification: %u real faces matched\n",matched);
        }
#endif
        if( face.tex_id >= 0 )
        {
            int slot = es2_ensure_texture(renderer, face.tex_id);
            config = face.tex_id;
            if( slot >= 0 )
            {
                uint8_t anim_u;
                uint8_t anim_v;
                tile = (uint8_t)slot;
                es2_texture_anim_bytes(
                    es2_scene_texture(renderer, face.tex_id), &anim_u, &anim_v);
                /* The scroll is the tile's (the scroll table), not the
                 * vertex's: a texture landing later changes the table,
                 * never this vertex. */
                es2_tile_anim_set(renderer, slot, anim_u, anim_v);
            }
            else
            {
                /* Slot zero is the opaque white tile for genuinely untextured
                 * faces. A textured face the atlas could not take must not use
                 * it as a visible fallback. */
                face.argb_a &= 0x00FFFFFFu;
                face.argb_b &= 0x00FFFFFFu;
                face.argb_c &= 0x00FFFFFFu;
            }
            ua = face.uv.u1;
            va = face.uv.v1;
            ub = face.uv.u2;
            vb = face.uv.v2;
            uc = face.uv.u3;
            vc = face.uv.v3;
        }
        else
        {
            /* The white tile's centre: the colour is the whole answer. */
            ua = ub = uc = 0.5f;
            va = vb = vc = 0.5f;
        }

        if( !ordered_painter ) trspk_triangles_set(triangles, trspk_triangles_index_from_vertex(vertex), config);
        trspk_vbo_write_vertex_gles2_v16(
            vbo, vertex, face.wx_a, face.wy_a, face.wz_a, es2_argb_to_rgba_bytes(face.argb_a), ua, va, tile);
        trspk_vbo_write_vertex_gles2_v16(
            vbo, vertex + 1u, face.wx_b, face.wy_b, face.wz_b, es2_argb_to_rgba_bytes(face.argb_b), ub, vb, tile);
        trspk_vbo_write_vertex_gles2_v16(
            vbo, vertex + 2u, face.wx_c, face.wy_c, face.wz_c, es2_argb_to_rgba_bytes(face.argb_c), uc, vc, tile);
    }
    /* Once for the model rather than three times per face -- and as a RANGE,
     * because this model is the only part of a shared retained buffer that
     * changed. */
#if defined(TORIRS_BAKE_CHAIN_CAPTURE)
    es2_bake_capture_end();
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
         * above is the answer; kept so the diagnostic builds on every lane. */
        trspk_toridraw_gles2v16_untextured(full_model, face_order, written_count, world_xyz, direct);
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
            fprintf(stderr, "direct bake verification: %u models, %u packed faces matched\n",
                matched_models, matched_faces);
    }
#endif
    trspk_vbo_mark_dirty_range(vbo, vertex_base, written_count * 3u);
    return true;
}

uint32_t
es2_bake_into_arena(
    struct TRSPK_Renderer_ES2* renderer,
    struct ES2ModelGroup* group,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle model_handle,
    const struct ToriDraw_Position* world_position,
    bool update_pose_table)
{
    int face_count;
    uint32_t vertex_count;
    int arena_element_id;
    int arena_pose_id;
    uint32_t slot_index;
    const struct TRSPK_ModelSlot* model_slot;

    assert(renderer);
    assert(renderer->scene);
    assert(group);
    assert(group->arena);
    assert(group->vbo_cpu);
    face_count = trspk_toridraw_face_count(model_handle);
    if( face_count <= 0 || (uint32_t)face_count > UINT32_MAX / 3u )
        return UINT32_MAX;
    vertex_count = (uint32_t)face_count * 3u;
    if( vertex_count > TRSPK_POSE_MAX_VERTICES )
    {
        TORIRS_ERR("%s: model has %lu vertices and cannot fit a 16-bit page\n",
            g_es2_name,
            (unsigned long)vertex_count);
        return UINT32_MAX;
    }
    anim_index = es2_clampi(anim_index, 0, TRSPK_POSE_TRACK_COUNT - 1);
    if( pose_id < 0 )
        pose_id = 0;
    if( pose_id > (INT_MAX - anim_index) / TRSPK_POSE_TRACK_COUNT )
        return UINT32_MAX;
    arena_element_id = element_id >= 0 ? element_id : 0;
    arena_pose_id = pose_id * TRSPK_POSE_TRACK_COUNT + anim_index;
    if( update_pose_table && element_id < 0 )
        update_pose_table = false;
    if( update_pose_table )
    {
        uint32_t old_slot = trspk_modelarena_find(group->arena, arena_element_id, arena_pose_id);
        if( old_slot != TRSPK_MODELSLOT_NULL_IDX )
        {
            trspk_modelarena_unload(group->arena, old_slot);
            if( group == &renderer->groups[TRSPK_VBO_GROUP_STATIC] )
                es2_compact_static_group(renderer);
        }
    }
    slot_index = trspk_modelarena_load(group->arena, arena_element_id, arena_pose_id, vertex_count);
    model_slot = trspk_modelarena_get(group->arena, slot_index);
    if( !model_slot ||
        !es2_bake_pose_vertices(
            renderer,
            group->vbo_cpu,
            &group->triangles,
            model_slot->vertex_base,
            model_handle,
            world_position,
            NULL,
            0,
            false) )
        return UINT32_MAX;
    if( update_pose_table )
    {
        trspk_pose_table_set(
            &renderer->poses, element_id, anim_index, pose_id, model_slot->vertex_base);
        es2_zone_detach(renderer, element_id);
    }
    return model_slot->vertex_base;
}

bool
es2_model_unload(struct TRSPK_Renderer_ES2* renderer, int element_id)
{
    assert(renderer);
    /* The arena's copy goes here; a zone's record of it stays in its zone's
     * buffer, but no draw resolves this element to it again. Nor is a pose of
     * its announced tracks baked from a model that may be gone. */
    es2_zone_detach(renderer, element_id);
    trspk_anim_track_forget_element(&renderer->anim_tracks, element_id);
    if( element_id < 0 || !renderer->groups[TRSPK_VBO_GROUP_STATIC].arena ||
        !es2_pose_element_is_retained(renderer, element_id) )
        return false;
    trspk_modelarena_unload_element(renderer->groups[TRSPK_VBO_GROUP_STATIC].arena, element_id);
    trspk_pose_table_remove_element(&renderer->poses, element_id);
    es2_compact_static_group(renderer);
    return true;
}

bool
es2_animation_track_unload(struct TRSPK_Renderer_ES2* renderer, int element_id, int anim_index)
{
    struct TRSPK_ModelArena* arena;
    uint32_t slot_index;
    assert(renderer);
    if( element_id < 0 || anim_index < 0 || anim_index >= TRSPK_POSE_TRACK_COUNT )
        return false;
    /* Announced but never drawn is still announced: forgotten either way. */
    trspk_anim_track_forget(&renderer->anim_tracks, element_id, anim_index);
    arena = renderer->groups[TRSPK_VBO_GROUP_STATIC].arena;
    if( !arena || !es2_pose_track_is_retained(renderer, element_id, anim_index) )
        return false;
    for( slot_index = 0u; slot_index < arena->slot_count; slot_index++ )
    {
        const struct TRSPK_ModelSlot* slot = &arena->slots[slot_index];
        if( trspk_modelslot_is_alive(slot) && slot->element_id == element_id &&
            slot->pose_id % TRSPK_POSE_TRACK_COUNT == anim_index )
            trspk_modelarena_unload(arena, slot_index);
    }
    trspk_pose_table_remove_track(&renderer->poses, element_id, anim_index);
    es2_compact_static_group(renderer);
    return true;
}


/*
 * Whether ANIM_LOAD's command can be baked at all, and which pose track it
 * names. The track index is clamped here so every caller keys the arena,
 * the pose table and its own bookkeeping with the same number.
 */
bool
es2_animation_load_check(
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
    *out_anim_index = es2_clampi(command->anim_index, 0, TRSPK_POSE_TRACK_COUNT - 1);
    return true;
}

/*
 * One frame of the command's animation, posed into a throwaway model at
 * render scale. Never NULL; the caller bakes it and then ToriDraw_ModelFree's
 * it. Valid only for a command es2_animation_load_check accepted.
 */
struct ToriDraw_Model*
es2_animation_pose_frame(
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
    /* Every pose that DID run has re-applied the model's post-animation
     * resize; the rest pose still has to be baked at render scale. */
    if( !posed )
        ToriDraw_ModelApplyPostTransforms(baked);
    return baked;
}

void
es2_animation_announce(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_AnimLoad* command,
    int anim_index)
{
    assert(renderer);
    assert(command);
    /* What baking the track's every frame into the arena used to do as a
     * side effect (es2_bake_into_arena): its zone record is drawn no more. */
    es2_zone_detach(renderer, command->element_id);
    trspk_anim_track_announce(
        &renderer->anim_tracks,
        command->element_id,
        anim_index,
        command->model.u.model.model,
        command->animation,
        &command->world_position);
}

bool
es2_bake_track_pose(
    struct TRSPK_Renderer_ES2* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    int anim_index,
    int pose_id,
    uint32_t* out_vertex_base,
    struct ToriDraw_Model** out_baked)
{
    const struct TRSPK_AnimTrack* track;
    struct ToriRS_RenderCommand_AnimLoad load;
    struct ToriDraw_ModelHandle handle;
    struct ToriDraw_Model* baked;
    uint32_t vertex_base;

    assert(renderer);
    assert(command);
    assert(out_vertex_base);
    assert(out_baked);
    if( !command->animation || command->element_id < 0 ||
        !ToriDraw_ModelKindIsFull(command->model.kind) || pose_id < 0 ||
        pose_id >= command->animation->frame_count )
        return false;
    track = trspk_anim_track_match(
        &renderer->anim_tracks,
        command->element_id,
        anim_index,
        command->model.u.model.model,
        command->animation);
    if( !track )
        return false;
    /* The pose ANIM_LOAD would have baked for this frame: the announced
     * model's rest pose, posed, at the announced placement, under the
     * announced id. */
    memset(&load, 0, sizeof(load));
    load.element_id = track->announced_id;
    load.anim_index = anim_index;
    load.animation = command->animation;
    load.model = command->model;
    load.world_position = track->world_position;
    baked = es2_animation_pose_frame(&load, pose_id);
    memset(&handle, 0, sizeof(handle));
    handle.kind = TORIDRAWMK_MODEL;
    handle.u.model.model = baked;
    vertex_base = es2_bake_into_arena(
        renderer,
        &renderer->groups[TRSPK_VBO_GROUP_STATIC],
        track->announced_id,
        anim_index,
        pose_id,
        handle,
        &track->world_position,
        true);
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
es2_reserve_model_indices(struct TRSPK_Renderer_ES2* renderer, uint32_t needed)
{
    uint16_t* grown;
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
    grown = (uint16_t*)ToriMem_Realloc(ToriMem_Renderer(), renderer->model_indices, (size_t)capacity * sizeof(*grown));
    assert(grown);
    renderer->model_indices = grown;
    renderer->model_index_capacity = capacity;
    return true;
}

/* ---- vertex streams ------------------------------------------------------------- */

bool
es2_bind_stream(struct TRSPK_Renderer_ES2* renderer, uint32_t binding, uint32_t page_base)
{
    GLuint buffer;
    uint64_t base_vertex = page_base;
    uint64_t byte_offset;
    assert(renderer);
    if( binding < TRSPK_VBO_GROUP_COUNT )
    {
        buffer = renderer->groups[binding].vbo_gpu;
        base_vertex += renderer->groups[binding].gpu_base_vertex;
    }
    else if( binding == ES2_FRAME_STREAM_BINDING )
    {
        buffer = renderer->frame_stream_vbo;
        base_vertex += renderer->frame_stream_gpu_base;
    }
    else if( es2_binding_is_zone(binding) )
    {
        /* A zone's own buffer (core/trspk_zone.h); `page_base` is the page's
         * first vertex in it, from which its U16 indices count. */
        buffer = (GLuint)trspk_zone_get(renderer->bake.zones, binding - ES2_ZONE_BINDING)->buffer;
    }
    else
        return false;
    if( !buffer )
        return false;
    /* Where this binding's vertices are placed: a zone's origin, else 0. Set
     * whether or not the pointers move: a zone kept across a present keeps
     * its buffer and offset but not its origin. */
    es2_zone_origin_apply(renderer, binding);
    byte_offset = base_vertex * sizeof(struct TRSPK_VertexGLES2V16);
    assert(byte_offset <= (uint64_t)INT32_MAX);
    if( renderer->stream_layout == ES2_STREAM_WORLD && renderer->stream_buffer == buffer &&
        renderer->stream_byte_offset == (uint32_t)byte_offset )
        return true;
    es2_bind_array_buffer(renderer, buffer);
    /* struct TRSPK_VertexGLES2V16: x y z and the tile as four unnormalized
     * shorts (exact floats in the shader), RGBA8, the s3.11 texcoord as two
     * shorts. Every offset a multiple of 4, no 3-component short. The world
     * program reads no fourth attribute; it stays enabled (the UI's sampler
     * select) and points at bytes inside this buffer. */
    glVertexAttribPointer(
        ES2_ATTRIB_POSITION, 4, GL_SHORT, GL_FALSE, ES2_VERTEX_STRIDE,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct TRSPK_VertexGLES2V16, position)));
    glVertexAttribPointer(
        ES2_ATTRIB_COLOR, 4, GL_UNSIGNED_BYTE, GL_TRUE, ES2_VERTEX_STRIDE,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct TRSPK_VertexGLES2V16, rgba)));
    glVertexAttribPointer(
        ES2_ATTRIB_TEXCOORD, 2, GL_SHORT, GL_FALSE, ES2_VERTEX_STRIDE,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct TRSPK_VertexGLES2V16, texcoord)));
    glVertexAttribPointer(
        ES2_ATTRIB_TEXINFO, 4, GL_UNSIGNED_BYTE, GL_FALSE, ES2_VERTEX_STRIDE,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct TRSPK_VertexGLES2V16, rgba)));
    if( renderer->stream_layout == ES2_STREAM_ROTMASK )
        glEnableVertexAttribArray(ES2_ATTRIB_TEXINFO);
    renderer->stream_buffer = buffer;
    renderer->stream_byte_offset = (uint32_t)byte_offset;
    renderer->stream_layout = ES2_STREAM_WORLD;
    return true;
}

void
es2_bind_ui_stream(struct TRSPK_Renderer_ES2* renderer, uint32_t byte_offset)
{
    const GLsizei stride = (GLsizei)sizeof(struct ES2VertexUI);
    assert(renderer);
    if( renderer->stream_layout == ES2_STREAM_UI && renderer->stream_buffer == renderer->ui_vbo &&
        renderer->stream_byte_offset == byte_offset )
        return;
    es2_bind_array_buffer(renderer, renderer->ui_vbo);
    glVertexAttribPointer(
        ES2_ATTRIB_POSITION, 3, GL_FLOAT, GL_FALSE, stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES2VertexUI, x)));
    glVertexAttribPointer(
        ES2_ATTRIB_TEXCOORD, 2, GL_FLOAT, GL_FALSE, stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES2VertexUI, u)));
    glVertexAttribPointer(
        ES2_ATTRIB_COLOR, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES2VertexUI, rgba)));
    glVertexAttribPointer(
        ES2_ATTRIB_TEXINFO, 1, GL_FLOAT, GL_FALSE, stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES2VertexUI, sel)));
    if( renderer->stream_layout == ES2_STREAM_ROTMASK )
        glEnableVertexAttribArray(ES2_ATTRIB_TEXINFO);
    renderer->stream_buffer = renderer->ui_vbo;
    renderer->stream_byte_offset = byte_offset;
    renderer->stream_layout = ES2_STREAM_UI;
}

void
es2_bind_rotmask_stream(struct TRSPK_Renderer_ES2* renderer, uint32_t byte_offset)
{
    const GLsizei stride = (GLsizei)sizeof(struct ES2VertexRotmask);
    assert(renderer);
    /* Attribute pointers are context state that outlives the draw (ES 2.0
     * has no VAO; §2.8 vertex array state persists until re-pointed), so a
     * second rotmask draw from the same offset needs no re-issue. */
    if( renderer->stream_layout == ES2_STREAM_ROTMASK && renderer->stream_buffer == renderer->ui_vbo &&
        renderer->stream_byte_offset == byte_offset )
        return;
    es2_bind_array_buffer(renderer, renderer->ui_vbo);
    glVertexAttribPointer(
        ES2_ATTRIB_POSITION, 3, GL_FLOAT, GL_FALSE, stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES2VertexRotmask, x)));
    glVertexAttribPointer(
        ES2_ATTRIB_TEXCOORD, 2, GL_FLOAT, GL_FALSE, stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES2VertexRotmask, u)));
    glVertexAttribPointer(
        ES2_ATTRIB_COLOR, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES2VertexRotmask, rgba)));
    glVertexAttribPointer(
        ES2_ATTRIB_MASK_TEXCOORD, 2, GL_FLOAT, GL_FALSE, stride,
        (const void*)(uintptr_t)(byte_offset + offsetof(struct ES2VertexRotmask, mask_u)));
    /* The fourth slot is shared (the static assert at the top of this
     * file): the world's texinfo, the UI's sampler select and this
     * program's a_mask_texcoord are one attribute index, enabled at init
     * and by every layout, so it stays enabled here. An earlier layout gave
     * the mask uv its own index and switched the then-unused texinfo array
     * off for this draw (the Adreno 320 drops a draw with a stray array
     * enabled); once the slot was shared, that same switch-off disabled the
     * mask uv itself whenever the previous layout was the world's, the
     * shader read the constant (0,0) -- an opaque mask corner -- and
     * discarded every fragment: the minimap and the compass drew nothing,
     * with no GL error, on the phone. */
    glEnableVertexAttribArray(ES2_ATTRIB_MASK_TEXCOORD);
    renderer->stream_buffer = renderer->ui_vbo;
    renderer->stream_byte_offset = byte_offset;
    renderer->stream_layout = ES2_STREAM_ROTMASK;
}

/*
 * The 2D ring. Every flush appends at the head instead of rewriting offset
 * 0, so the driver never has to synchronise a write against the draw that is
 * still reading. Wrapping orphans the whole buffer with glBufferData(NULL),
 * which is the ES2 idiom for "give me fresh storage, keep the old for the GPU".
 * `earlier_appends_drawn`: see es2_stream_set_append.
 */
uint32_t
es2_ring_upload(
    struct TRSPK_Renderer_ES2* renderer,
    const void* data,
    uint32_t bytes,
    bool earlier_appends_drawn)
{
    uint32_t offset;
    assert(renderer);
    assert(data);
    offset = es2_stream_set_append(
        &renderer->ui_stream,
        renderer->frame_slot,
        GL_ARRAY_BUFFER,
        ES2_UI_STREAM_INIT_BYTES,
        data,
        bytes,
        earlier_appends_drawn);
    renderer->bound_array_buffer = renderer->ui_vbo;
    return offset;
}

/* ---- the world draw ------------------------------------------------------------- */

void
es2_use_world_program(struct TRSPK_Renderer_ES2* renderer, bool cutout)
{
    struct ES2Program* program;
    assert(renderer);
    program = renderer->world_fast_shader
        ? (cutout ? &renderer->program_world_fast_cutout : &renderer->program_world_fast_plain)
        : (cutout ? &renderer->program_world_cutout : &renderer->program_world_plain);
    es2_use_program(renderer, program);
    glUniformMatrix4fv(program->u_matrix, 1, GL_FALSE, renderer->model_view_projection);
    /* Reduced modulo 128 on the CPU: speed / 128 texels per tick means the
     * scroll repeats every 128 ticks, and a float clock that never grows past
     * 128 keeps the fract() in the shader exact. */
    glUniform1f(program->u_clock, (float)fmod(renderer->frame_clock, 128.0));
    /* The scroll table, when it changed since this program last had it. */
    if( program->tile_anim_pushed != renderer->tile_anim_serial )
    {
        glUniform4fv(program->u_tile_anim, (GLsizei)(ES2_ATLAS_SLOTS / 4u), renderer->tile_anim);
        program->tile_anim_pushed = renderer->tile_anim_serial;
    }
    es2_bind_texture0(renderer, renderer->atlas_texture);
}

bool
es2_upload_geometry(struct TRSPK_Renderer_ES2* renderer)
{
    uint32_t group;
    assert(renderer);
    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
        if( !es2_upload_group(renderer, &renderer->groups[group]) )
            return false;
    /* The zones go up after the frame (trspk_bake_frame), never here. */
    return true;
}

/* ---- the draw sequence and the two per-frame rings -------------------------------- */

void
es2_sequence_reset(struct TRSPK_Renderer_ES2* renderer)
{
    assert(renderer);
    renderer->draw_item_count = 0u;
    renderer->ibo_staging_count = 0u;
    renderer->frame_stream_count = 0u;
}

static struct ES2DrawItem*
es2_sequence_append(struct TRSPK_Renderer_ES2* renderer)
{
    if( renderer->draw_item_count >= renderer->draw_item_capacity )
    {
        uint32_t capacity = renderer->draw_item_capacity ? renderer->draw_item_capacity * 2u
                                                         : ES2_DRAW_ITEM_INIT;
        struct ES2DrawItem* grown = (struct ES2DrawItem*)ToriMem_Realloc(ToriMem_Renderer(),
            renderer->draw_items, (size_t)capacity * sizeof(*grown));
        assert(grown);
        renderer->draw_items = grown;
        renderer->draw_item_capacity = capacity;
    }
    return &renderer->draw_items[renderer->draw_item_count++];
}

void
es2_sequence_push_indexed(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t binding,
    uint32_t page_base,
    bool cutout,
    bool blended,
    const uint16_t* indices,
    uint32_t index_count)
{
    uint16_t* destination;
    assert(renderer);
    assert(indices);
    if( index_count == 0u )
        return;
    destination = es2_sequence_reserve_indexed(renderer, index_count);
    memcpy(destination, indices, (size_t)index_count * sizeof(*indices));
    es2_sequence_commit_indexed(renderer, binding, page_base, cutout, blended, index_count);
}

uint16_t*
es2_sequence_reserve_indexed(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t index_count)
{
    uint32_t needed;
    assert(renderer);
    needed = renderer->ibo_staging_count + index_count;
    if( needed > renderer->ibo_staging_capacity )
    {
        uint32_t capacity = renderer->ibo_staging_capacity ? renderer->ibo_staging_capacity
                                                           : ES2_GPU_BUFFER_INIT;
        uint16_t* grown;
        while( capacity < needed )
            capacity *= 2u;
        grown = (uint16_t*)ToriMem_Realloc(ToriMem_Renderer(), renderer->ibo_staging, (size_t)capacity * sizeof(*grown));
        assert(grown);
        renderer->ibo_staging = grown;
        renderer->ibo_staging_capacity = capacity;
    }
    return renderer->ibo_staging + renderer->ibo_staging_count;
}

void
es2_sequence_commit_indexed(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t binding,
    uint32_t page_base,
    bool cutout,
    bool blended,
    uint32_t index_count)
{
    struct ES2DrawItem* item;
    uint32_t needed;
    assert(renderer);
    if( index_count == 0u )
        return;
    needed = renderer->ibo_staging_count + index_count;
    assert(needed <= renderer->ibo_staging_capacity);
    /* Merge with the item before it when nothing about the draw changed. */
    item = renderer->draw_item_count ? &renderer->draw_items[renderer->draw_item_count - 1u]
                                     : NULL;
    if( item && item->indexed && item->binding == binding && item->page_base == page_base &&
        item->cutout == (uint8_t)cutout && item->blended == (uint8_t)blended &&
        item->first + item->count == renderer->ibo_staging_count )
        item->count += index_count;
    else
    {
        item = es2_sequence_append(renderer);
        item->binding = binding;
        item->page_base = page_base;
        item->first = renderer->ibo_staging_count;
        item->count = index_count;
        item->indexed = 1u;
        item->cutout = (uint8_t)cutout;
        item->blended = (uint8_t)blended;
    }
    renderer->ibo_staging_count = needed;
}

void
es2_sequence_push_array(
    struct TRSPK_Renderer_ES2* renderer,
    uint32_t binding,
    uint32_t first,
    uint32_t count,
    bool cutout,
    bool blended)
{
    struct ES2DrawItem* item;
    uint32_t const page_base = 0u;
    assert(renderer);
    if( count == 0u )
        return;
    /* An array range is drawn from its buffer's start (page_base 0), a
     * zone's too: an array draw reads no index, so nothing limits its first
     * vertex to a page. */
    item = renderer->draw_item_count ? &renderer->draw_items[renderer->draw_item_count - 1u]
                                     : NULL;
    if( item && !item->indexed && item->binding == binding && item->page_base == page_base &&
        item->cutout == (uint8_t)cutout && item->blended == (uint8_t)blended &&
        item->first + item->count == first )
    {
        item->count += count;
        return;
    }
    item = es2_sequence_append(renderer);
    item->binding = binding;
    item->page_base = page_base;
    item->first = first;
    item->count = count;
    item->indexed = 0u;
    item->cutout = (uint8_t)cutout;
    item->blended = (uint8_t)blended;
}

uint32_t
es2_frame_stream_reserve(struct TRSPK_Renderer_ES2* renderer, uint32_t vertex_count)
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
es2_frame_stream_upload(struct TRSPK_Renderer_ES2* renderer)
{
    uint32_t offset;
    if( renderer->frame_stream_count == 0u )
        return;
    offset = es2_stream_set_append_vbo(
        &renderer->frame_stream,
        renderer->frame_slot,
        GL_ARRAY_BUFFER,
        ES2_FRAME_STREAM_INIT_BYTES,
        renderer->frame_stream_cpu,
        0u,
        renderer->frame_stream_count,
        false);
    renderer->bound_array_buffer = renderer->frame_stream_vbo;
    renderer->frame_stream_gpu_base = offset / (uint32_t)sizeof(struct TRSPK_VertexGLES2V16);
    /* The stream just moved; the attribute pointers must follow it. */
    if( renderer->stream_buffer == renderer->frame_stream_vbo )
        renderer->stream_layout = ES2_STREAM_NONE;
}


#if defined(TORIRS_SHADER_PROBE)
#include "../../tools/perf/es2_shader_probe.u.h"
#endif


/* ---- the 3D pass ------------------------------------------------------------------- */

void
es2_mat4_multiply(const float* a, const float* b, float* out)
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
es2_set_letterbox_viewport(struct TRSPK_Renderer_ES2* renderer)
{
    glViewport(
        renderer->letterbox_x,
        renderer->letterbox_y,
        renderer->letterbox_width,
        renderer->letterbox_height);
}


/* ---- dispatch ---------------------------------------------------------------------- */


/* ---- lifetime ----------------------------------------------------------------------- */

/*
 * The rotmask source generation. The sprites a rotmask slot draws from (the
 * minimap bake, UITREE_SCENE_WORLD_MAP_SPRITE_ID) are rewritten IN PLACE by
 * app_rebuild_world_map with no event the renderer sees; the renderer used to
 * discover a rewrite by hashing the whole 512x512 bake every eighth frame.
 * The producer knows when it rewrote, so it says so: a bump here, and every
 * rotmask slot re-uploads on its next draw. Process-wide rather than per
 * renderer because the caller (app.c) holds no renderer.
 */
static uint32_t g_es2_rotmask_source_generation = 1u;

void
TRSPK_Renderer_ES2_RotmaskSourceChanged(void)
{
    g_es2_rotmask_source_generation++;
    if( g_es2_rotmask_source_generation == 0u )
        g_es2_rotmask_source_generation = 1u; /* 0 is "never uploaded" in a slot */
}

uint32_t
es2_rotmask_source_generation(void)
{
    return g_es2_rotmask_source_generation;
}

struct TRSPK_Renderer_ES2*
TRSPK_Renderer_ES2_New(int width, int height, char const* name)
{
    struct TRSPK_Renderer_ES2* renderer;
    static uint8_t white_tile[TRSPK_ATLAS_TILE * TRSPK_ATLAS_TILE * 4u];
    uint32_t group;
    int texture;

    assert(width > 0);
    assert(height > 0);
    assert(name);
    renderer = (struct TRSPK_Renderer_ES2*)ToriMem_Calloc(ToriMem_Renderer(), 1u, sizeof(*renderer));
    assert(renderer);
    renderer->name = name;
    g_es2_name = name;
    renderer->width = width;
    renderer->height = height;
    renderer->interface_scale_mode = 2;
    renderer->tex_slot_next = 1u;
    /* Every tile still until a texture with a scroll is baked or lands; the
     * serial starts past 0, which no program has received. */
    for( texture = 0; texture < (int)ES2_ATLAS_SLOTS; texture++ )
        renderer->tile_anim[texture] =
            (float)TRSPK_VERTEX_GLES2_ANIM_STILL + 256.0f * (float)TRSPK_VERTEX_GLES2_ANIM_STILL;
    renderer->tile_anim_serial = 1u;
    /* TORIRS_GLES2_DEBUG=1: the 300-frame counters and the debug-only GL
     * error checks. Read once here; it used to be a getenv in es2_end_3d. */
    renderer->debug = ToriTelemetry_DebugEnv("TORIRS_GLES2_DEBUG") != NULL;
    /* The levers (see the struct): each defaults ON; NAME=0 is the control
     * arm. Read once, here, so no frame ever scans the environment. */
    {
        const char* v=getenv("TORIRS_GLES2_ACTOR_WORLD_CACHE");
#if defined(__arm__) && (defined(__ARM_NEON) || defined(__ARM_NEON__))
        renderer->actor_world_cache_enabled=!v || v[0]!='0';
#else
        renderer->actor_world_cache_enabled=v && v[0]=='1';
#endif
    }
    { const char* v=getenv("TORIRS_GLES2_FAST_SHADER");renderer->world_fast_shader=v && v[0]=='1'; }
    for( texture = 0; texture < TORIDRAW_TEXTURE_ID_CAPACITY; texture++ )
        renderer->tex_slot_of_id[texture] = -1;
    trspk_pose_table_init(&renderer->poses);
    trspk_prep_budget_init(&renderer->prep,
        torirs_env_prep_target_us(), torirs_env_prep_slice_us(),
        TRSPK_PREP_TARGET_US, TRSPK_PREP_SLICE_US);
    {
        char const* low_memory = torirs_env_low_memory();
        /* Telemetry\'s rebuild_timing source (alias TORIRS_REBUILD_TIMING). */
        renderer->rebuild_log = TORI_TELEM_ON(REBUILD_TIMING);
        renderer->low_memory = low_memory && low_memory[0] == '1';
    }
    es2_bake_init(renderer);
    renderer->frame_stream_cpu = trspk_vbo_create(0u, TRSPK_VERTEX_FORMAT_GLES2_V16);
    trspk_vbo_set_label(renderer->frame_stream_cpu, "frame stream");
    assert(renderer->frame_stream_cpu);
    if( !trspk_atlas_init_grid(
            &renderer->atlas,
            ES2_ATLAS_DIM,
            ES2_ATLAS_DIM,
            TRSPK_ATLAS_TILE,
            TRSPK_ATLAS_TILE,
            4u) )
    {
        TRSPK_Renderer_ES2_Free(renderer);
        return NULL;
    }
    memset(white_tile, 0xff, sizeof(white_tile));
    if( !trspk_atlas_grid_insert_at(
            &renderer->atlas, 0u, white_tile, TRSPK_ATLAS_TILE * 4u, TRSPK_ATLAS_TILE,
            TRSPK_ATLAS_TILE, NULL) )
    {
        TRSPK_Renderer_ES2_Free(renderer);
        return NULL;
    }
    renderer->tex_resident[0] = 1u;
    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
    {
        struct ES2ModelGroup* model_group = &renderer->groups[group];
        model_group->vbo_cpu = trspk_vbo_create(0u, TRSPK_VERTEX_FORMAT_GLES2_V16);
        trspk_vbo_set_label(
            model_group->vbo_cpu, group == TRSPK_VBO_GROUP_DYNAMIC ? "dynamic models" : "static models");
        assert(model_group->vbo_cpu);
        model_group->arena = trspk_modelarena_create(
            model_group->vbo_cpu, &model_group->triangles, ES2_VBO_PAGE, 64u);
        assert(model_group->arena);
        model_group->reset_each_frame = group == TRSPK_VBO_GROUP_DYNAMIC;
    }
    es2_ui_init_state(renderer);
    return renderer;
}

static uint64_t
es2_pose_table_bytes(const struct TRSPK_PoseTable* table)
{
    uint64_t bytes = (uint64_t)table->element_cap * sizeof(struct TRSPK_PoseElement);
    uint32_t element_index;
    uint32_t track;
    for( element_index = 0u; element_index < table->element_count; element_index++ )
        for( track = 0u; track < TRSPK_POSE_TRACK_COUNT; track++ )
            bytes += (uint64_t)table->elements[element_index].tracks[track].pose_cap *
                sizeof(uint32_t);
    return bytes;
}

/* One-shot shutdown attribution of every retained pool the renderer owns,
 * the peer of d3d9_report_retained_memory. GL buffer sizes are what was
 * asked for; the driver's own copy is not visible from here. */
static void
es2_report_retained_memory(struct TRSPK_Renderer_ES2* renderer)
{
    uint64_t group_vbo_cpu[TRSPK_VBO_GROUP_COUNT];
    uint64_t group_tri_cpu[TRSPK_VBO_GROUP_COUNT];
    uint64_t group_slots_cpu[TRSPK_VBO_GROUP_COUNT];
    uint64_t group_vbo_gpu[TRSPK_VBO_GROUP_COUNT];
    double pose_table_megabytes;
    uint32_t group;

    assert(renderer);
    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
    {
        const struct ES2ModelGroup* model_group = &renderer->groups[group];
        group_vbo_cpu[group] = model_group->vbo_cpu
            ? (uint64_t)model_group->vbo_cpu->capacity * sizeof(struct TRSPK_VertexGLES2V16)
            : 0u;
        group_tri_cpu[group] = (uint64_t)model_group->triangles.cap * sizeof(int);
        group_slots_cpu[group] = model_group->arena
            ? (uint64_t)model_group->arena->slot_capacity * sizeof(struct TRSPK_ModelSlot)
            : 0u;
        group_vbo_gpu[group] =
            (uint64_t)model_group->gpu_capacity * sizeof(struct TRSPK_VertexGLES2V16);
    }
    pose_table_megabytes = (double)es2_pose_table_bytes(&renderer->poses) / 1048576.0;
    /* TORIRS_LOG compiles out of a release build; the figure is still computed
     * so the function that produces it is not dead code there. */
    (void)pose_table_megabytes;
    TORIRS_LOG("es2_mem: === retained memory report ===\n"
               "es2_mem: zones_gpu             %10.2f MB (%u zones baked, %u buffers made)\n"
               "es2_mem: group_static_cpu      %10.2f MB (vbo) + %.2f MB (configs) + %.2f MB (slots)\n"
               "es2_mem: group_static_gpu      %10.2f MB\n"
               "es2_mem: group_dynamic_cpu     %10.2f MB (vbo) + %.2f MB (configs)\n"
               "es2_mem: group_dynamic_gpu     %10.2f MB\n"
               "es2_mem: index_stream_gpu      %10.2f MB (one of %u)\n"
               "es2_mem: frame_stream_gpu      %10.2f MB (one of %u) + %.2f MB (cpu)\n"
               "es2_mem: draw_items_cpu        %10.2f MB\n"
               "es2_mem: ibo_staging_cpu       %10.2f MB\n"
               "es2_mem: model_indices_cpu     %10.2f MB\n"
               "es2_mem: atlas_cpu             %10.2f MB world + %.2f MB ui\n"
               "es2_mem: pose_tables_cpu       %10.2f MB\n",
        (double)trspk_bake_pool_bytes(&renderer->bake) / 1048576.0,
        renderer->bake.zones->zones_baked,
        renderer->bake.zones->buffers_made,
        (double)group_vbo_cpu[TRSPK_VBO_GROUP_STATIC] / 1048576.0,
        (double)group_tri_cpu[TRSPK_VBO_GROUP_STATIC] / 1048576.0,
        (double)group_slots_cpu[TRSPK_VBO_GROUP_STATIC] / 1048576.0,
        (double)group_vbo_gpu[TRSPK_VBO_GROUP_STATIC] / 1048576.0,
        (double)group_vbo_cpu[TRSPK_VBO_GROUP_DYNAMIC] / 1048576.0,
        (double)group_tri_cpu[TRSPK_VBO_GROUP_DYNAMIC] / 1048576.0,
        (double)group_vbo_gpu[TRSPK_VBO_GROUP_DYNAMIC] / 1048576.0,
        (double)renderer->index_stream.capacities[renderer->frame_slot] / 1048576.0,
        ES2_FRAMES_IN_FLIGHT,
        (double)renderer->frame_stream.capacities[renderer->frame_slot] / 1048576.0,
        ES2_FRAMES_IN_FLIGHT,
        renderer->frame_stream_cpu
            ? (double)renderer->frame_stream_cpu->capacity * sizeof(struct TRSPK_VertexGLES2V16) /
                1048576.0
            : 0.0,
        (double)renderer->draw_item_capacity * sizeof(struct ES2DrawItem) / 1048576.0,
        (double)renderer->ibo_staging_capacity * sizeof(uint16_t) / 1048576.0,
        (double)renderer->model_index_capacity * sizeof(uint16_t) / 1048576.0,
        (double)renderer->atlas.stride * renderer->atlas.height / 1048576.0,
        (double)renderer->ui_sprite_atlas.stride * renderer->ui_sprite_atlas.height / 1048576.0,
        pose_table_megabytes);
    es2_ui_report_memory(renderer);
    es2_zbuffer_report_memory(renderer);
}

/* ---- client scaling's offscreen target --------------------------------------- */

void
es2_scale_target_destroy_buffers(struct TRSPK_Renderer_ES2* renderer)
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

void
es2_bind_present_quad(struct TRSPK_Renderer_ES2* renderer)
{
    const GLsizei stride = (GLsizei)sizeof(struct ES2VertexUI);

    assert(renderer);
    if( !renderer->present_vbo )
    {
        /* Two triangles over clip space; v = 0 is the texture's bottom row,
         * which is GL's bottom row of the frame too. */
        static const float corners[6][4] = {
            { -1.0f, -1.0f, 0.0f, 0.0f }, { 1.0f, -1.0f, 1.0f, 0.0f }, { 1.0f, 1.0f, 1.0f, 1.0f },
            { -1.0f, -1.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f, 1.0f },  { -1.0f, 1.0f, 0.0f, 1.0f },
        };
        struct ES2VertexUI vertices[6];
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
        glGenBuffers(1, &renderer->present_vbo);
        assert(renderer->present_vbo);
        es2_bind_array_buffer(renderer, renderer->present_vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(vertices), vertices, GL_STATIC_DRAW);
    }
    es2_bind_array_buffer(renderer, renderer->present_vbo);
    /* Every enabled array points at valid data, used by the program or not:
     * a stray enabled array drops the draw on some drivers. */
    glVertexAttribPointer(
        ES2_ATTRIB_POSITION, 3, GL_FLOAT, GL_FALSE, stride,
        (const void*)(uintptr_t)offsetof(struct ES2VertexUI, x));
    glVertexAttribPointer(
        ES2_ATTRIB_TEXCOORD, 2, GL_FLOAT, GL_FALSE, stride,
        (const void*)(uintptr_t)offsetof(struct ES2VertexUI, u));
    glVertexAttribPointer(
        ES2_ATTRIB_COLOR, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride,
        (const void*)(uintptr_t)offsetof(struct ES2VertexUI, rgba));
    glVertexAttribPointer(
        ES2_ATTRIB_TEXINFO, 1, GL_FLOAT, GL_FALSE, stride,
        (const void*)(uintptr_t)offsetof(struct ES2VertexUI, sel));
    renderer->stream_buffer = renderer->present_vbo;
    renderer->stream_byte_offset = 0u;
    renderer->stream_layout = ES2_STREAM_NONE;
}

static void
es2_world_hold_release(struct TRSPK_Renderer_ES2* renderer);

void
es2_scale_target_destroy(struct TRSPK_Renderer_ES2* renderer)
{
    assert(renderer);
    es2_scale_target_destroy_buffers(renderer);
    es2_world_hold_release(renderer);
    if( renderer->present_vbo )
    {
        if( renderer->bound_array_buffer == renderer->present_vbo )
            renderer->bound_array_buffer = 0u;
        if( renderer->stream_buffer == renderer->present_vbo )
            renderer->stream_layout = ES2_STREAM_NONE;
        glDeleteBuffers(1, &renderer->present_vbo);
    }
    renderer->present_vbo = 0u;
}

/* The offscreen target at this frame's render size, (re)made only when the
 * size changes. Colour is an RGBA texture with no mipmaps and clamped edges,
 * which WebGL1 accepts at any size; depth only on the depth-buffered lane. */
void
es2_scale_target_ensure(struct TRSPK_Renderer_ES2* renderer)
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
            es2_bind_texture0(renderer, renderer->scale_texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
            renderer->scale_texture_filter = filter;
            /* Never left bound while the frame draws into it. */
            es2_bind_texture0(renderer, 0u);
        }
        return;
    }

    es2_scale_target_destroy_buffers(renderer);
    glGenTextures(1, &renderer->scale_texture);
    assert(renderer->scale_texture);
    es2_bind_texture0(renderer, renderer->scale_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(
        GL_TEXTURE_2D,
        0,
        GL_RGBA,
        renderer->target_width,
        renderer->target_height,
        0,
        GL_RGBA,
        GL_UNSIGNED_BYTE,
        NULL);
    es2_bind_texture0(renderer, 0u);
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
            g_es2_name,
            renderer->target_width,
            renderer->target_height,
            (unsigned)status);
    assert(status == GL_FRAMEBUFFER_COMPLETE);
    renderer->scale_fbo_width = renderer->target_width;
    renderer->scale_fbo_height = renderer->target_height;
}

/*
 * The depth renderbuffer for the offscreen target, attached to whatever
 * es2_scale_target_ensure last built. Idempotent: the colour rebuild is what
 * drops it, so a live ::scale_depth is already the right size.
 *
 * GL_DEPTH_COMPONENT16 is the only renderbuffer depth format ES 2.0
 * guarantees, so this offscreen pass is a little shallower than the direct
 * one, which asks the window for 16 and may be handed more.
 */
void
es2_scale_target_ensure_depth(struct TRSPK_Renderer_ES2* renderer)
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
    glRenderbufferStorage(
        GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, renderer->target_width, renderer->target_height);
    glFramebufferRenderbuffer(
        GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, renderer->scale_depth);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if( status != GL_FRAMEBUFFER_COMPLETE )
        TORIRS_ERR(
            "%s: offscreen depth %dx%d incomplete: 0x%x\n",
            g_es2_name,
            renderer->target_width,
            renderer->target_height,
            (unsigned)status);
    assert(status == GL_FRAMEBUFFER_COMPLETE);
}

/*
 * THE HELD WORLD PICTURE (TORIRSRC_WORLD_HOLD; the policy is the app's,
 * app_world_hold_op). KEEP copies the world viewport of the bound target into
 * the hold texture (made, or re-made at a new size); DRAW draws it back over
 * the viewport through program_present, or clears the viewport black when
 * nothing is kept. The GL state it changes goes through the cached setters.
 */
static void
es2_world_hold_release(struct TRSPK_Renderer_ES2* renderer)
{
    if( renderer->world_hold.texture )
    {
        es2_bind_texture0(renderer, 0u);
        glDeleteTextures(1, &renderer->world_hold.texture);
    }
    renderer->world_hold.texture = 0u;
    renderer->world_hold.w = 0;
    renderer->world_hold.h = 0;
    renderer->world_hold.valid = false;
}

void
es2_world_hold(
    struct TRSPK_Renderer_ES2* renderer,
    enum ToriRS_WorldHoldOp op)
{
    struct ES2Rect const rect = renderer->world_viewport;

    assert(renderer);
    if( rect.width <= 0 || rect.height <= 0 )
        return;
    if( op == TORIRS_WORLD_HOLD_KEEP )
    {
        if( !renderer->world_hold.texture || renderer->world_hold.w != rect.width ||
            renderer->world_hold.h != rect.height )
        {
            es2_world_hold_release(renderer);
            glGenTextures(1, &renderer->world_hold.texture);
            assert(renderer->world_hold.texture);
            es2_bind_texture0(renderer, renderer->world_hold.texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, rect.width, rect.height, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
            renderer->world_hold.w = rect.width;
            renderer->world_hold.h = rect.height;
        }
        es2_bind_texture0(renderer, renderer->world_hold.texture);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, rect.x, rect.y, rect.width, rect.height);
        es2_bind_texture0(renderer, 0u);
        renderer->world_hold.valid = true;
        return;
    }
    if( op != TORIRS_WORLD_HOLD_DRAW )
        return;
    renderer->census.hold++;
    if( !renderer->world_hold.valid )
    {
        GLfloat clear[4];
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
        es2_set_scissor(renderer, &rect);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glClearColor(clear[0], clear[1], clear[2], clear[3]);
        es2_set_scissor(renderer, NULL);
        return;
    }
    es2_set_scissor(renderer, NULL);
    es2_set_blend(renderer, false);
    es2_set_cull(renderer, false);
    es2_set_depth(renderer, false, false);
    glViewport(rect.x, rect.y, rect.width, rect.height);
    es2_use_program(renderer, &renderer->program_present);
    es2_bind_texture0(renderer, renderer->world_hold.texture);
    es2_bind_present_quad(renderer);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    es2_bind_texture0(renderer, 0u);
}

/* The finished offscreen frame onto the output rect of the drawable, with
 * the bars cleared black. GLES2 has no blit: one textured quad. */
void
es2_scale_target_present(struct TRSPK_Renderer_ES2* renderer)
{
    assert(renderer);
    assert(renderer->scale_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    es2_set_scissor(renderer, NULL);
    es2_set_blend(renderer, false);
    es2_set_cull(renderer, false);
    /* Depth write on so the clear reaches the depth buffer. */
    es2_set_depth(renderer, false, true);
    glViewport(0, 0, renderer->drawable_width, renderer->drawable_height);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glViewport(
        renderer->output_x, renderer->output_y, renderer->output_width, renderer->output_height);

    es2_use_program(renderer, &renderer->program_present);
    es2_bind_texture0(renderer, renderer->scale_texture);
    es2_bind_present_quad(renderer);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    renderer->census.present++;
}

static void
es2_destroy_gl_resources(struct TRSPK_Renderer_ES2* renderer)
{
    uint32_t group;
    assert(renderer);
    es2_ui_destroy_gl(renderer);
    es2_delete_program(&renderer->program_world_plain);
    es2_delete_program(&renderer->program_world_cutout);
    es2_delete_program(&renderer->program_world_fast_plain);
    es2_delete_program(&renderer->program_world_fast_cutout);
    es2_delete_program(&renderer->program_ui);
    es2_delete_program(&renderer->program_rotmask);
    es2_delete_program(&renderer->program_present);
    es2_delete_program(&renderer->program_ui_composite);
    es2_scale_target_destroy(renderer);
    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
    {
        /* A per-frame group's buffers belong to the dynamic stream set. */
        if( !renderer->groups[group].reset_each_frame && renderer->groups[group].vbo_gpu )
            glDeleteBuffers(1, &renderer->groups[group].vbo_gpu);
        renderer->groups[group].vbo_gpu = 0u;
        renderer->groups[group].gpu_capacity = 0u;
    }
    /* The zones' buffers, while the context they were made in is still
     * current. */
    trspk_bake_pool_release(&renderer->bake);
    es2_stream_set_destroy(&renderer->index_stream);
    es2_stream_set_destroy(&renderer->dynamic_stream);
    es2_stream_set_destroy(&renderer->frame_stream);
    es2_stream_set_destroy(&renderer->ui_stream);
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
TRSPK_Renderer_ES2_Free(struct TRSPK_Renderer_ES2* renderer)
{
    uint32_t group;
    if( !renderer )
        return;
    es2_report_retained_memory(renderer);
    if( renderer->gl_context )
    {
        ToriPlatform_GLContext_MakeCurrent(renderer->window, renderer->gl_context);
        es2_destroy_gl_resources(renderer);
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
    es2_zbuffer_destroy(renderer);
    trspk_bake_free(&renderer->bake);
    trspk_anim_tracks_free(&renderer->anim_tracks);
    if( trspk_atlas_is_initialized(&renderer->atlas) )
        trspk_atlas_free(&renderer->atlas);
    es2_ui_free(renderer);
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
 * calls itself "depth-buffered". @see TRSPK_Renderer_ES2_PainterInit,
 * TRSPK_Renderer_ES2_ZBufferInit.
 */
bool
es2_init_gl(
    struct TRSPK_Renderer_ES2* renderer,
    ToriPlatform_GLWindow* window,
    struct ToriDraw_Scene* scene,
    int depth_bits,
    char const* world_pass)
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
     * it is a parameter of the create call. 16 bits: the format every GLES2
     * device offers; EGL treats the request as a floor, so a device with more
     * may hand more back. */
    renderer->gl_context = ToriPlatform_GLContext_Create(window, depth_bits, TORIPLATFORM_GL_CLIENT_ES2);
    if( !renderer->gl_context )
    {
        TORIRS_ERR("%s: context creation failed: %s\n", g_es2_name, ToriPlatform_GLContext_LastError());
        return false;
    }
    ToriPlatform_GLContext_SetSwapInterval(0);

    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture_size);
    TORIRS_LOG("%s: %s | GLSL %s | %s | max texture %d\n",
        g_es2_name,
        (const char*)glGetString(GL_VERSION),
        (const char*)glGetString(GL_SHADING_LANGUAGE_VERSION),
        (const char*)glGetString(GL_RENDERER),
        (int)max_texture_size);
    if( max_texture_size < (GLint)ES2_ATLAS_DIM )
    {
        TORIRS_ERR("%s: GL_MAX_TEXTURE_SIZE %d is below the %u atlas this renderer needs\n",
            g_es2_name,
            (int)max_texture_size,
            ES2_ATLAS_DIM);
        goto fail;
    }
    if( !es2_create_programs(renderer) )
        goto fail;

    glGenTextures(1, &renderer->atlas_texture);
    if( !es2_upload_atlas(renderer) )
        goto fail;
    if( !es2_ui_create_gl(renderer) )
        goto fail;

    /* The first four attributes are live for the life of the context (the
     * fourth is the world's texinfo and the UI's sampler select; the rotmask
     * layout keeps it pointed at something valid); the mask uv follows the
     * rotmask layout. */
    glEnableVertexAttribArray(ES2_ATTRIB_POSITION);
    glEnableVertexAttribArray(ES2_ATTRIB_TEXCOORD);
    glEnableVertexAttribArray(ES2_ATTRIB_COLOR);
    glEnableVertexAttribArray(ES2_ATTRIB_TEXINFO);
    es2_state_reset(renderer);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    if( !es2_check_error("init") )
        goto fail;

    /* A context that comes up after zones were uploaded: what the old
     * context held is gone. Nothing of it is drawn until it is up again, the
     * scene hears a stage it was told is prepared is not any more, and every
     * zone is baked again from its records (a zone keeps no CPU copy). */
    if( trspk_zone_gpu_bytes(renderer->bake.zones, 1u) > 0u )
        trspk_bake_gpu_reset(&renderer->bake);
    /* Both world passes can hold a staged window's zones beside the drawn
     * one (core/trspk_zone.h). */
    ToriDraw_SceneSetStageSupported(scene, true);
    renderer->zone_origin_set = false;
    TORIRS_LOG("%s: renderer up (%s world pass)\n", g_es2_name, world_pass);
    return true;

fail:
    es2_destroy_gl_resources(renderer);
    ToriPlatform_GLContext_Delete(renderer->gl_context);
    renderer->gl_context = NULL;
    return false;
}

void
TRSPK_Renderer_ES2_SetViewport(struct TRSPK_Renderer_ES2* renderer, int width, int height)
{
    assert(renderer);
    if( width <= 0 || height <= 0 || (renderer->width == width && renderer->height == height) )
        return;
    renderer->width = width;
    renderer->height = height;
    es2_update_letterbox(renderer, renderer->target_offscreen);
    renderer->in2d = false;
    es2_ui_batch_reset(renderer);
}

void
TRSPK_Renderer_ES2_SetInterfaceScaleMode(struct TRSPK_Renderer_ES2* renderer, int mode)
{
    assert(renderer);
    /* Read at the next BEGIN_2D (es2_ui_layer_wanted); interface art is
     * always sampled nearest, so no texture is refiltered. */
    renderer->interface_scale_mode = es2_clampi(mode, 0, 2);
}

void
TRSPK_Renderer_ES2_SetClientScaling(
    struct TRSPK_Renderer_ES2* renderer,
    struct ClientScaleSettings const* settings)
{
    assert(renderer);
    assert(settings);
    renderer->client_scale = *settings;
}

void
TRSPK_Renderer_ES2_SetFrameElapsed(struct TRSPK_Renderer_ES2* renderer, uint64_t elapsed_us)
{
    assert(renderer);
    renderer->prep.frame_elapsed_us = elapsed_us;
}

void
TRSPK_Renderer_ES2_SetPick(struct TRSPK_Renderer_ES2* renderer, int mouse_x, int mouse_y)
{
    assert(renderer);
    renderer->pick_enabled = true;
    renderer->pick_mouse_x = mouse_x;
    renderer->pick_mouse_y = mouse_y;
    ToriRS_PickHitsReset(&renderer->pick_hits);
}

struct ToriRS_PickHits const*
TRSPK_Renderer_ES2_PickHits(struct TRSPK_Renderer_ES2 const* renderer)
{
    assert(renderer);
    return &renderer->pick_hits;
}

/*
 * TORIRS_GLES2_READBACK=path dumps one finished frame, through the same
 * readback the app's screenshots use, so a bug in the letterbox arithmetic
 * cannot show in a debug dump and not in a screenshot. Both composing
 * renderers end their frame with it.
 */
void
es2_frame_readback(struct TRSPK_Renderer_ES2* renderer)
{
    assert(renderer);
/* TORIRS_GLES2_READBACK=path dumps one frame (after
 * TORIRS_GLES2_READBACK_FRAME, default 90) through the same readback the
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
        char const* frame = getenv("TORIRS_GLES2_READBACK_FRAME");
        path = getenv("TORIRS_GLES2_READBACK");
        if( frame )
            want = atol(frame);
        probed = 1;
    }
    if( path && path[0] && !done && renderer->frame_clock >= (double)want )
    {
        int* top = (int*)ToriMem_Alloc(ToriMem_Renderer(), (size_t)renderer->width * (size_t)renderer->height * sizeof(int));
        void bmp_write_file(const char* filename, int* px, int w, int h);
        done = 1;
        assert(top);
        if( TRSPK_Renderer_ES2_ReadPixels(renderer, top, renderer->width, renderer->height) )
        {
            bmp_write_file(path, top, renderer->width, renderer->height);
            TORIRS_LOG("es2_readback: wrote %s\n", path);
        }
        ToriMem_Free(ToriMem_Renderer(), top);
    }
}
}


/* The presented window's live zones, and of them those on the GPU. */
static void
es2_window_counts(
    struct TRSPK_ZoneTable const* table,
    uint32_t* out_zones,
    uint32_t* out_uploaded)
{
    uint32_t zones = 0u;
    uint32_t uploaded = 0u;
    assert(table);
    assert(out_zones);
    assert(out_uploaded);
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        if( !table->zones[z].presented )
            continue;
        zones++;
        if( table->zones[z].state == TRSPK_ZONE_UPLOADED )
            uploaded++;
    }
    *out_zones = zones;
    *out_uploaded = uploaded;
}

/* A watch tripped (core/trspk_world_watch.h): said on stderr with what the
 * frame did draw, and to the page's black box as `kind`. gpu_world_black is
 * this renderer's fault and takes it down for software (src/web/torirs_host.js);
 * gpu_frame_black is a frame it was handed with nothing in it, which no other
 * renderer would draw better, and is said only. */
static void
es2_black_report(
    struct TRSPK_Renderer_ES2* renderer,
    char const* kind,
    char const* what,
    struct TRSPK_WorldWatch const* watch)
{
    struct ES2FrameCensus const* c = &renderer->census;
    uint32_t zones;
    uint32_t uploaded;
    es2_window_counts(renderer->bake.zones, &zones, &uploaded);
    TORI_TELEM_LINE(
        WORLD_WATCH,
        "%s: BLACK %s: %u frames in a row (presented window zones=%u uploaded=%u pending=%d); "
        "this frame: " ES2_CENSUS_FMT "\n",
        g_es2_name,
        what,
        watch->dark_frames,
        zones,
        uploaded,
        trspk_bake_world_pending(&renderer->bake) ? 1 : 0,
        ES2_CENSUS_ARGS(c));
#define ES2_BLACK_DETAIL_FMT "{\"renderer\":\"webgl1\",\"what\":\"%s\",\"zones\":%u,\"frames\":%u," "\"world\":%u,\"ui\":%u,\"ui_skipped\":%u,\"passes_3d\":%u,\"passes_2d\":%u," "\"atlas_fail\":%u,\"upload_fail\":%u,\"bind_fail\":%u}"
#define ES2_BLACK_DETAIL_ARGS what, zones, watch->dark_frames, c->world, c->ui, c->ui_skipped, c->passes_3d, c->passes_2d, c->atlas_fail, c->upload_fail, c->bind_fail
    /* gpu_world_black is the page's signal to take this renderer down
     * (src/web/torirs_host.js): an ACTION, sent whatever telemetry says.
     * gpu_frame_black is only said. */
    if( strcmp(kind, "gpu_world_black") == 0 )
        ToriPlatformWeb_Telemetry(kind, ES2_BLACK_DETAIL_FMT, ES2_BLACK_DETAIL_ARGS);
    else
        TORI_TELEM_EVENT(WORLD_WATCH, kind, ES2_BLACK_DETAIL_FMT, ES2_BLACK_DETAIL_ARGS);
#undef ES2_BLACK_DETAIL_FMT
#undef ES2_BLACK_DETAIL_ARGS
}

void
es2_frame_census_end(struct TRSPK_Renderer_ES2* renderer)
{
    struct ES2FrameCensus const* c;
    struct TRSPK_ZoneTable const* table;
    struct ES2FrameCensus* sum;
    bool whole;
    bool any = false;
    uint32_t content;
    assert(renderer);
    c = &renderer->census;
    /* A presented window, whole and up, with something in it. */
    table = renderer->bake.zones;
    for( uint32_t z = 0u; z < table->high && !any; z++ )
        any = table->zones[z].presented && table->zones[z].used_vertices > 0u;
    whole = any && !trspk_bake_world_pending(&renderer->bake) && trspk_zone_window_whole(table);
    /* A whole window that a world pass drew none of, frame after frame. */
    if( trspk_world_watch_frame(&renderer->world_watch, c->passes_3d > 0u, c->hold > 0u, whole, c->world) )
    {
        es2_black_report(
            renderer, "gpu_world_black", "WORLD (a whole window, a world pass, no draw of it)",
            &renderer->world_watch);
        /* A debug build stops here, at the state that would sit black. */
        assert(!renderer->world_watch.tripped);
    }
    /* A frame of next to nothing: no world pass, no held picture, no actor,
     * no minimap, and at most one interface batch. The N100's black session
     * was exactly that, one draw a frame for twenty minutes: the client on
     * the welcome screen's root (toplevel_display) with the welcome screen
     * closed under it. The welcome screen itself is eight draws, the world
     * map and every full-screen interface more; a game frame always has its
     * world pass. Said, not asserted: the frame is the app's. */
    content = c->passes_3d + c->hold + c->world + c->actor + c->arena + c->rotmask + (c->ui > 1u ? c->ui : 0u);
    if( trspk_world_watch_frame(&renderer->frame_watch, true, false, true, content) )
        es2_black_report(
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
    if( ++renderer->census_frames >= ES2_CENSUS_FRAMES )
    {
        TORI_TELEM_LINE(GL_CENSUS, "es2_frame: %u frames: " ES2_CENSUS_FMT "\n", renderer->census_frames,
            ES2_CENSUS_ARGS(sum));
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
 * composing renderer's to say -- @see es2p_begin_frame and es2z_begin_frame,
 * which bracket this with their own two lines and then call
 * es2_frame_surface_clear.
 */
bool
es2_frame_surface_begin(struct TRSPK_Renderer_ES2* renderer, bool allow_offscreen)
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
    es2_update_letterbox(renderer, allow_offscreen);
    es2_state_reset(renderer);
    es2_stream_sets_begin_frame(renderer);
    /* The cap on cached poses -- every frame of a region's animated scenery
     * otherwise stays baked for the region's life -- once a frame, before any
     * command reads the pose table, and the gc that reclaims what it took. */
    if( renderer->groups[TRSPK_VBO_GROUP_STATIC].arena )
    {
        trspk_pose_table_tick(&renderer->poses);
        if( trspk_pose_cache_trim(
                &renderer->poses, renderer->groups[TRSPK_VBO_GROUP_STATIC].arena, renderer->low_memory ? TRSPK_POSE_CACHE_LOW_VERTICES : TRSPK_POSE_CACHE_VERTICES) )
            es2_compact_static_group(renderer);
    }
    return true;
}

/* The other half: viewport, clear, letterbox fill. Runs once the composing
 * renderer has bound the framebuffer it drew its own conclusion about. */
void
es2_frame_surface_clear(struct TRSPK_Renderer_ES2* renderer, bool clear_to_black_only)
{
    struct ES2Rect letterbox;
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
        es2_set_scissor(renderer, &letterbox);
        glClearColor(
            (float)((TORIRS_GLES2_BG >> 16) & 0xffu) / 255.0f,
            (float)((TORIRS_GLES2_BG >> 8) & 0xffu) / 255.0f,
            (float)(TORIRS_GLES2_BG & 0xffu) / 255.0f,
            1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        es2_set_scissor(renderer, NULL);
    }
    es2_set_letterbox_viewport(renderer);
}

/* The bar's caption, through the same font path a frame uses, so a boot
 * sentence is one picture and not one per renderer. */
void
es2_draw_boot_caption(struct TRSPK_Renderer_ES2* renderer, int caption_font_id, char const* caption)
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
    es2_begin_2d(renderer);
    es2_ui_draw_font(renderer, &font_command);
    es2_end_2d(renderer);
}






/*
 * The frame that is about to be presented, sampled back onto the canvas grid.
 *
 * Two conversions: the frame is letterboxed inside the buffer it was drawn
 * into, and GL reports rows bottom-up while the client's buffers are top-down.
 * GLES2 reads GL_RGBA only, so the bytes are repacked into the ARGB words the
 * rest of the client thinks in. An offscreen frame is read from its own
 * buffer, at render resolution, not from the scaled copy on the drawable.
 */
bool
TRSPK_Renderer_ES2_ReadPixels(struct TRSPK_Renderer_ES2* renderer, int* pixels, int width, int height)
{
    int framebuffer_w = 0;
    int framebuffer_h = 0;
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
    framebuffer = (uint8_t*)ToriMem_Alloc(ToriMem_Renderer(), (size_t)framebuffer_w * (size_t)framebuffer_h * 4u);
    assert(framebuffer);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    if( offscreen )
        glBindFramebuffer(GL_FRAMEBUFFER, renderer->scale_fbo);
    glReadPixels(0, 0, framebuffer_w, framebuffer_h, GL_RGBA, GL_UNSIGNED_BYTE, framebuffer);
    if( offscreen )
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    scale_x = (float)renderer->letterbox_width / (float)width;
    scale_y = (float)renderer->letterbox_height / (float)height;
    for( y = 0; y < height; y++ )
    {
        int source_y = renderer->letterbox_y + (int)((float)(height - 1 - y) * scale_y);
        int x;
        source_y = es2_clampi(source_y, 0, framebuffer_h - 1);
        for( x = 0; x < width; x++ )
        {
            int source_x = renderer->letterbox_x + (int)((float)x * scale_x);
            const uint8_t* source;
            uint32_t alpha;
            source_x = es2_clampi(source_x, 0, framebuffer_w - 1);
            source = framebuffer + ((size_t)source_y * (size_t)framebuffer_w + (size_t)source_x) * 4u;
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
TRSPK_Renderer_ES2_Name(struct TRSPK_Renderer_ES2 const* renderer)
{
    assert(renderer);
    return renderer->name;
}

#if TORIRS_CLIENT_MONITOR
/* The GL string `name`, cut to `size`; false when no context is current. */
static bool
es2_monitor_string(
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
TRSPK_Renderer_ES2_MonitorInfo(
    struct TRSPK_Renderer_ES2* renderer,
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
        es2_monitor_string(GL_RENDERER, renderer->monitor_gpu, sizeof(renderer->monitor_gpu)) )
        (void)es2_monitor_string(GL_VERSION, renderer->monitor_version, sizeof(renderer->monitor_version));
    *out_gpu = renderer->monitor_gpu[0] ? renderer->monitor_gpu : NULL;
    *out_version = renderer->monitor_gpu[0] ? renderer->monitor_version : NULL;

    /* es2_report_retained_memory's GPU lines, summed: the static pages,
     * both groups, every frame slot of the two streams, the two atlases. */
    bytes += (uint64_t)trspk_bake_pool_bytes(&renderer->bake);
    for( uint32_t group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
        bytes += (uint64_t)renderer->groups[group].gpu_capacity * sizeof(struct TRSPK_VertexGLES2V16);
    for( uint32_t slot = 0; slot < ES2_FRAMES_IN_FLIGHT; slot++ )
        bytes += (uint64_t)renderer->index_stream.capacities[slot] + renderer->frame_stream.capacities[slot];
    if( renderer->atlas_texture )
        bytes += (uint64_t)renderer->atlas.stride * renderer->atlas.height;
    if( renderer->ui_sprite_atlas_texture )
        bytes += (uint64_t)renderer->ui_sprite_atlas.stride * renderer->ui_sprite_atlas.height;
    *out_gpu_bytes = bytes;
}
#endif /* TORIRS_CLIENT_MONITOR */

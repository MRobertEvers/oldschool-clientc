/*
 * THE WORLD OVERLAY for the GL depth renderers (GL3 z-buffer, WebGL2
 * z-buffer): END_3D's payload (struct ToriRS_RenderCommand_End3D,
 * render/torirs_render.h), drawn the way the D3D9 z-buffer draws it
 * (d3d9_draw_world_overlay, platform_win32_renderer_d3d9_core.c):
 *
 *   after the whole world, depth TESTED (LEQUAL) and not written, blended
 *   straight alpha, no culling, so a tint lies on the ground and anything in
 *   front of it -- a loc, a wall top, a roof -- covers it;
 *   pulled toward the eye by D3D9's constant bias (0.00002 of the depth
 *   range, in the vertex stage so it does not depend on how many depth bits
 *   the target has) and by glPolygonOffset's slope term (D3D9's slope bias
 *   -1), so the ground it lies on does not z-fight it; the App lifts it a
 *   few height units as well;
 *   the LINES (vertices from line_first on, ribbons of triangles) drawn twice:
 *   first where something covers them (GREATER) at a fifth of their alpha
 *   (D3D9's texture factor 0x38), then where nothing does, at full alpha.
 *
 * Included (a unity part, not a translation unit) by each lane after its GL
 * headers, as platform_gl_world_hold.u.h is. The lane owns one struct
 * PlatformGLWorldOverlay and calls draw inside its world pass (its viewport
 * and depth target still bound) with its view and projection matrices.
 *
 * Draw leaves: depth test ON, depth write OFF, depth func LEQUAL, blend ON
 * (SRC_ALPHA, ONE_MINUS_SRC_ALPHA; ONE, ONE_MINUS_SRC_ALPHA), cull OFF,
 * polygon offset OFF, program 0, vertex array 0, array buffer 0. A lane with
 * a state cache sets the first four through it before the call and forgets
 * the last three after it.
 */
#ifndef PLATFORM_GL_WORLD_OVERLAY_U_H
#define PLATFORM_GL_WORLD_OVERLAY_U_H

#include "platform/platform_gl_world_overlay.h"
#include "render/torirs_render.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>

/* Attribute slots, bound by name before the link: GLSL 1.50 (the GL 3.2
 * lane) has no layout(location) on inputs. */
enum
{
    PLATFORM_GL_WORLD_OVERLAY_ATTRIB_POS = 0,
    PLATFORM_GL_WORLD_OVERLAY_ATTRIB_COLOR = 1,
};

/* The colour arrives as the vertex's ARGB word read as four normalized
 * bytes, which on a little-endian host (x86, arm, wasm) are B, G, R, A. */
static const char* const platform_gl_world_overlay_vs =
    "in vec3 a_pos;\n"
    "in vec4 a_color;\n"
    "uniform mat4 u_matrix;\n"
    "uniform float u_alpha;\n"
    "out vec4 v_color;\n"
    "void main() {\n"
    "    gl_Position = u_matrix * vec4(a_pos, 1.0);\n"
    "    gl_Position.z -= 0.00004 * gl_Position.w;\n"
    "    v_color = vec4(a_color.zyx, a_color.w * u_alpha);\n"
    "}\n";

static const char* const platform_gl_world_overlay_fs =
    "precision mediump float;\n"
    "in vec4 v_color;\n"
    "out vec4 fragColor;\n"
    "void main() {\n"
    "    fragColor = v_color;\n"
    "}\n";

static inline void
platform_gl_world_overlay_release(struct PlatformGLWorldOverlay* overlay)
{
    assert(overlay);
    if( overlay->program )
        glDeleteProgram(overlay->program);
    if( overlay->vao )
        glDeleteVertexArrays(1, &overlay->vao);
    if( overlay->vbo )
        glDeleteBuffers(1, &overlay->vbo);
    overlay->program = 0u;
    overlay->vao = 0u;
    overlay->vbo = 0u;
    overlay->broken = false;
}

static inline GLuint
platform_gl_world_overlay_shader(
    GLenum type,
    const char* preamble,
    const char* body)
{
    const char* sources[2] = { preamble, body };
    GLuint shader = glCreateShader(type);
    GLint ok = 0;
    if( shader == 0u )
        return 0u;
    glShaderSource(shader, 2, sources, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if( !ok )
    {
        char log[512];
        glGetShaderInfoLog(shader, (GLsizei)sizeof(log), NULL, log);
        fprintf(stderr, "world overlay: shader compile failed: %s\n", log);
        glDeleteShader(shader);
        return 0u;
    }
    return shader;
}

/* The program, the vertex array and its buffer, made once. False (and said
 * once) when the program does not build. */
static inline bool
platform_gl_world_overlay_ensure(
    struct PlatformGLWorldOverlay* overlay,
    const char* preamble)
{
    GLuint vs;
    GLuint fs;
    GLint ok = 0;

    if( overlay->program )
        return true;
    if( overlay->broken )
        return false;
    vs = platform_gl_world_overlay_shader(GL_VERTEX_SHADER, preamble, platform_gl_world_overlay_vs);
    fs = platform_gl_world_overlay_shader(GL_FRAGMENT_SHADER, preamble, platform_gl_world_overlay_fs);
    if( !vs || !fs )
    {
        if( vs )
            glDeleteShader(vs);
        if( fs )
            glDeleteShader(fs);
        overlay->broken = true;
        return false;
    }
    overlay->program = glCreateProgram();
    assert(overlay->program);
    glAttachShader(overlay->program, vs);
    glAttachShader(overlay->program, fs);
    glBindAttribLocation(overlay->program, PLATFORM_GL_WORLD_OVERLAY_ATTRIB_POS, "a_pos");
    glBindAttribLocation(overlay->program, PLATFORM_GL_WORLD_OVERLAY_ATTRIB_COLOR, "a_color");
    glLinkProgram(overlay->program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    glGetProgramiv(overlay->program, GL_LINK_STATUS, &ok);
    if( !ok )
    {
        char log[512];
        glGetProgramInfoLog(overlay->program, (GLsizei)sizeof(log), NULL, log);
        fprintf(stderr, "world overlay: link failed: %s\n", log);
        glDeleteProgram(overlay->program);
        overlay->program = 0u;
        overlay->broken = true;
        return false;
    }
    overlay->u_matrix = glGetUniformLocation(overlay->program, "u_matrix");
    overlay->u_alpha = glGetUniformLocation(overlay->program, "u_alpha");

    glGenVertexArrays(1, &overlay->vao);
    assert(overlay->vao);
    glGenBuffers(1, &overlay->vbo);
    assert(overlay->vbo);
    glBindVertexArray(overlay->vao);
    glBindBuffer(GL_ARRAY_BUFFER, overlay->vbo);
    glEnableVertexAttribArray(PLATFORM_GL_WORLD_OVERLAY_ATTRIB_POS);
    glVertexAttribPointer(PLATFORM_GL_WORLD_OVERLAY_ATTRIB_POS,
        3,
        GL_FLOAT,
        GL_FALSE,
        (GLsizei)sizeof(struct ToriRS_WorldOverlayVertex),
        (const void*)offsetof(struct ToriRS_WorldOverlayVertex, x));
    glEnableVertexAttribArray(PLATFORM_GL_WORLD_OVERLAY_ATTRIB_COLOR);
    glVertexAttribPointer(PLATFORM_GL_WORLD_OVERLAY_ATTRIB_COLOR,
        4,
        GL_UNSIGNED_BYTE,
        GL_TRUE,
        (GLsizei)sizeof(struct ToriRS_WorldOverlayVertex),
        (const void*)offsetof(struct ToriRS_WorldOverlayVertex, argb));
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return true;
}

/*
 * Draw `end`'s overlay. `preamble` is the lane's shader version line(s)
 * ("#version 150 core\n" on GL 3.2, "#version 300 es\n" on WebGL2); `proj` and
 * `view` the world pass's column-major matrices.
 */
static inline void
platform_gl_world_overlay_draw(
    struct PlatformGLWorldOverlay* overlay,
    const char* preamble,
    const float* proj,
    const float* view,
    struct ToriRS_RenderCommand_End3D const* end)
{
    float matrix[16];
    int const fills = end->overlay_line_first;
    int const lines = end->overlay_vertex_count - end->overlay_line_first;

    assert(overlay);
    assert(preamble);
    assert(proj);
    assert(view);
    assert(end);
    assert(end->overlay);
    assert(end->overlay_vertex_count % 3 == 0);
    assert(end->overlay_line_first % 3 == 0);
    if( !platform_gl_world_overlay_ensure(overlay, preamble) )
        return;
    for( int column = 0; column < 4; column++ )
        for( int row = 0; row < 4; row++ )
        {
            float sum = 0.0f;
            for( int k = 0; k < 4; k++ )
                sum += proj[k * 4 + row] * view[column * 4 + k];
            matrix[column * 4 + row] = sum;
        }

    glUseProgram(overlay->program);
    glUniformMatrix4fv(overlay->u_matrix, 1, GL_FALSE, matrix);
    glUniform1f(overlay->u_alpha, 1.0f);
    glBindVertexArray(overlay->vao);
    glBindBuffer(GL_ARRAY_BUFFER, overlay->vbo);
    /* A fresh store each frame: the driver orphans the last one rather than
     * waiting for the GPU to finish reading it. */
    glBufferData(GL_ARRAY_BUFFER,
        (GLsizeiptr)((size_t)end->overlay_vertex_count * sizeof(end->overlay[0])),
        end->overlay,
        GL_STREAM_DRAW);

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(-1.0f, -1.0f);

    if( fills > 0 )
        glDrawArrays(GL_TRIANGLES, 0, (GLsizei)fills);
    if( lines > 0 )
    {
        /* The covered part first, faint, then the visible part over it. */
        glDepthFunc(GL_GREATER);
        glUniform1f(overlay->u_alpha, (float)0x38 / 255.0f);
        glDrawArrays(GL_TRIANGLES, (GLint)fills, (GLsizei)lines);
        glDepthFunc(GL_LEQUAL);
        glUniform1f(overlay->u_alpha, 1.0f);
        glDrawArrays(GL_TRIANGLES, (GLint)fills, (GLsizei)lines);
    }

    glPolygonOffset(0.0f, 0.0f);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(0);
}

#endif

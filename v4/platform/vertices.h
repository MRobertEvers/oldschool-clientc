#ifndef V4_PLATFORM_VERTICES_H
#define V4_PLATFORM_VERTICES_H

/*
 * The formats that a zone's vertices can be made in away from their renderer: the numbers of
 * worker/vertex_maker.h, and what each renderer finds in the bytes.
 */
#include "gles2/gles2_os1_vertex.h"
#include "opengl3/opengl3_os1_vertex.h"

enum
{
    VERTICES_NONE,
    VERTICES_ES3, /* Es3Vertex */
    VERTICES_GL3, /* Gl3Vertex */
    VERTICES_COUNT
};
/* The worker is told of the makers: before the thread starts, and in a run without one too. */
void
Vertices_SetMakers(void);

/* v3's vertex of WebGL and OpenGL ES (TRSPK_VERTEX_FORMAT_GLES2_V16), three for each face. But for
 * `tile`: 0 on a face without a texture, as v3 has it; else 1 + the texture's number. Where that is
 * on the atlas only the renderer knows, and writes it in at the end. */
typedef struct TRSPK_VertexGLES2V16 Es3Vertex;

/* v3's vertex of OpenGL 3 (TRSPK_VERTEX_FORMAT_OPENGL3_OS1), three for each face. But for what the
 * renderer reads from the texture, and writes in at the end: `tex_id` is the texture's number (less
 * than 0: a face without one) and `uv_mode` 0. */
typedef struct TRSPK_VertexOpenGl3Os1 Gl3Vertex;

#endif

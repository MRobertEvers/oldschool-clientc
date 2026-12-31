#ifndef V4_PLATFORM_VERTICES_H
#define V4_PLATFORM_VERTICES_H

/*
 * The formats that a zone's vertices can be made in away from their renderer: the numbers of
 * worker/vertex_maker.h, and what each renderer finds in the bytes.
 */
#include "gles2/gles2_os1_vertex.h"

enum
{
    VERTICES_NONE, /* the renderer makes its own */
    VERTICES_ES3,  /* struct Es3Vertex */
    VERTICES_COUNT
};
/* The worker is told of the makers: before the thread starts, and in a run without one too. */
void
Vertices_SetMakers(void);

/* v3's vertex of WebGL and OpenGL ES (TRSPK_VERTEX_FORMAT_GLES2_V16), three for each face. But for
 * `tile`: 0 on a face without a texture, as v3 has it; else 1 + the texture's number. Where that is
 * on the atlas only the renderer knows, and writes it in at the end. */
typedef struct TRSPK_VertexGLES2V16 Es3Vertex;

#endif

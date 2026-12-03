#ifndef WEBGL2_VERTEX_H
#define WEBGL2_VERTEX_H

#include "gles2/gles2_os1_vertex.h"

/*
 * The WebGL2 renderer's retained world vertex (its painter and depth lanes,
 * and GLES3's) is the WebGL1 / GLES2 one: the 16-byte TRSPK_VertexGLES2V16.
 *
 * It is spelled here rather than duplicated because the renderers share
 * their whole bake pipeline -- trspk_vbo's writer and its range asserts, the
 * ToriDraw encoders in src/render/trspk_toridraw.c, Batch16, the model arena
 * and the pose tables all speak TRSPK_VERTEX_FORMAT_GLES2_V16 -- and a second
 * struct with the same fields would mean every bake fix landing twice.
 *
 * What differs is how the GL layer READS those 16 bytes:
 *
 *   x y z tile 4 x GL_SHORT
 *              ES2:    glVertexAttribPointer, not normalised: exact floats,
 *                      because ES 1.00 has no integer attribute.
 *              ES3:    glVertexAttribIPointer: an ivec4, read as the
 *                      Post-TFA common vertex (the same bytes) is.
 *   rgba       4 x GL_UNSIGNED_BYTE, normalised    (both)
 *   texcoord   2 x GL_SHORT, s3.11, not normalised (both; x 1/2048 in the
 *              shader)
 */
typedef struct TRSPK_VertexGLES2V16 TRSPK_VertexWebGL2;

#endif

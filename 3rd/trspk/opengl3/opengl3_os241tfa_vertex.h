#ifndef OPENGL3_OS241TFA_VERTEX_H
#define OPENGL3_OS241TFA_VERTEX_H

#include <assert.h>
#include <stdint.h>

/*
 * The OpenGL (Post-TFA OSRS) renderer's vertices.
 *
 * Its world build and model groups take the WebGL2/GLES3 Post-TFA layouts
 * byte for byte (es3/es3_os241tfa_vertex.h): the 16-byte COMMON vertex
 * (TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA) for every face whose texture lies in
 * its own plane, the 32-byte PROJECTOR vertex
 * (TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA_PROJECTOR) for the rest and for every
 * face of a model group, written by the same writers
 * (trspk_os241_write_common_vertex, trspk_os241_write_projector_vertex). One
 * thing differs, the fourth int16 beside the position:
 *
 *   bits 0..4   the face's depth bias, raw (the shader doubles it), 0..31
 *   bits 5..15  the atlas cell: the texture's atlas slot + 1, 0 untextured
 *
 * ES3's word is a signed byte of bias and a byte of cell, because its atlas
 * is 16 x 16 tiles. This renderer's is 32 x 32 (4096 px; 16 x 16 only when
 * the driver cannot make 4096), 1,024 slots, and the caches it draws need
 * more than 255 of them: rev 243 has 216 texture ids, the rs2012 lane 466. A
 * byte of cell would refuse every texture past 255, so the cell takes
 * eleven bits, which name every slot of either atlas.
 *
 * The bias pays for it. It is a signed byte in the model format
 * (RSCache_Model.face_z_offsets), but every model of the rev 241, rev 243
 * and rs2012 caches (63,074 in rev 243, 7.85 million faces carrying one)
 * holds 0..12, and never a negative: five unsigned bits hold up to 31. A
 * bias outside that, or a cell past 2047, stops the bake (asserted), rather
 * than drawing a face at the wrong depth or with another texture.
 */
#define TRSPK_GL3_OS241_BIAS_BITS 5u
#define TRSPK_GL3_OS241_BIAS_MAX 31
#define TRSPK_GL3_OS241_CELL_MAX 2047u

static inline int16_t
trspk_gl3_os241_bias_cell(
    int depth_bias,
    uint32_t cell)
{
    assert(depth_bias >= 0);
    assert(depth_bias <= TRSPK_GL3_OS241_BIAS_MAX);
    assert(cell <= TRSPK_GL3_OS241_CELL_MAX);
    return (int16_t)(uint16_t)((cell << TRSPK_GL3_OS241_BIAS_BITS) | (uint32_t)depth_bias);
}

/*
 * A widget model's vertex (TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA_WIDGET):
 * chatheads and the character designer, drawn by the same program as the
 * world. Its corners are projected to screen pixels on the CPU, and a corner
 * off the edge of a near face can lie far outside 16 bits, so it stays in
 * floats: the position, then trspk_gl3_os241_bias_cell's word as a float (a
 * widget has no bias); the colour; the texcoord in the common vertex's s3.11
 * units (times 2048, exact: a power of two), which the shader scales back.
 */
struct TRSPK_VertexOpenGl3Os241TfaWidget
{
    float position[4];
    float color[4];
    float texcoord[2];
};
_Static_assert(sizeof(struct TRSPK_VertexOpenGl3Os241TfaWidget) == 40u, "the widget vertex is ten floats");

#endif

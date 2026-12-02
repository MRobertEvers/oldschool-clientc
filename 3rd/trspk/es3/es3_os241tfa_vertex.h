#ifndef ES3_OS241TFA_VERTEX_H
#define ES3_OS241TFA_VERTEX_H

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The retained world vertices of the WebGL 2 / GLES 3 (Post-TFA OSRS) renderer,
 * and byte for byte the OpenGL one's, which packs the word beside the position
 * its own way (opengl3/opengl3_os241tfa_vertex.h: a wider atlas cell).
 *
 * The client finds a textured pixel's texel where the eye ray through it
 * meets the face's P/M/N texture plane [class171.method5476]; a baked texcoord
 * drops the corner straight onto that plane. The two agree when the face lies
 * in the plane, and only then. Most faces do. The ones that do not are not
 * rare art: The Fractured Archive's Ocellus void (its starfield sits on a
 * plane below its faces and slides as the camera moves), but also ordinary
 * foliage and roofs that share one mapping across a curved mesh --
 * bamboo_tree_top, darkwood_tree_*, regicide_tree_large, viking_abode_poor_roof,
 * drystonewall: 16% of textured faces, 0.46% of a scene's vertices, at most
 * 3.5% of one (Karamja). logs/taskq/region_census/VERTEX_NOTES.md.
 *
 * So two vertices, and a face takes exactly one of them:
 *
 *   COMMON     (TRSPK_VERTEX_FORMAT_ES3_OS241TFA, 16 bytes) every untextured
 *              face, every tile, and every textured face whose texture plane
 *              is its own plane: the baked texcoord is the client's answer.
 *   PROJECTOR  (TRSPK_VERTEX_FORMAT_ES3_OS241TFA_PROJECTOR, 32 bytes) the
 *              rest: no texcoord, the face's P/M/N instead, and the shader
 *              does the client's lookup. Always correct, for any face, so a
 *              face is sent here whenever there is doubt. The model groups
 *              (dynamic models, animated locs) use it for every face.
 *
 * Measured over 98.9M baked vertices (VERTEX_NOTES.md): positions are never
 * fractional and fit int16 scene-relative (x, z -238..13,952; y -3,292..603);
 * the textured u and v lie in -1.41..5.39, held by s3.11 fixed point to 1/32
 * of a texel of a 128 px tile; the largest texture id is 210 and the depth
 * bias a byte; P, M, N are integer positions, so P - corner, M - P and N - P
 * are integers that fit int16. Nothing here is rounded but the texcoord.
 *
 * No 3-component 16-bit attribute anywhere: D3D11 binds none, and ANGLE would
 * convert the buffer on the CPU.
 */

/* The fourth int16 beside the position: the face's depth bias
 * (RSCache_Model.face_z_offsets, raw; the shader doubles it) in the low byte,
 * the atlas cell (row * 16 + col; 0 is the white tile, "untextured") in the
 * high one. Read as one ivec4 with the position. */
static inline int16_t
trspk_es3_os241_bias_cell(
    int8_t depth_bias,
    uint8_t cell)
{
    return (int16_t)(uint16_t)(((uint16_t)cell << 8) | (uint8_t)depth_bias);
}

/* A baked texcoord in s3.11, rounded to nearest: 1/2048 of the tile, 1/16 of
 * a texel of a 128 px one, half that at worst. */
#define TRSPK_ES3_OS241_TEXCOORD_ONE 2048.0f

static inline int16_t
trspk_es3_os241_texcoord(float value)
{
    float const scaled = value * TRSPK_ES3_OS241_TEXCOORD_ONE;
    /* -16..16 tiles: the measured -1.41..5.39 with a wide margin. */
    assert(scaled > -32768.0f);
    assert(scaled < 32767.0f);
    return (int16_t)(scaled < 0.0f ? scaled - 0.5f : scaled + 0.5f);
}

/* A position or projector component: an integer by construction, inside
 * int16 by measurement. */
static inline int16_t
trspk_es3_os241_coord(float value)
{
    assert(value >= -32768.0f);
    assert(value <= 32767.0f);
    assert(value == (float)(int)value);
    return (int16_t)value;
}

struct TRSPK_VertexES3Os241Tfa
{
    /* x, y, z, then trspk_es3_os241_bias_cell: one 4 x int16 integer
     * attribute. */
    int16_t position[4];
    /* R, G, B, A bytes. */
    uint32_t rgba;
    /* s3.11 (trspk_es3_os241_texcoord). */
    int16_t texcoord[2];
};
_Static_assert(sizeof(struct TRSPK_VertexES3Os241Tfa) == 16u, "the common Post-TFA world vertex is 16 bytes");

struct TRSPK_VertexES3Os241TfaProjector
{
    /* As the common vertex's. */
    int16_t position[4];
    uint32_t rgba;
    /* P less this corner's position, then U = M - P and V = N - P, world
     * units; all zero for a face with none (untextured), which reads the
     * texcoord -- the attribute is not in this vertex and reads its constant. */
    int16_t projector_p[3];
    int16_t projector_u[3];
    int16_t projector_v[3];
    int16_t pad;
};
_Static_assert(
    sizeof(struct TRSPK_VertexES3Os241TfaProjector) == 32u, "the projector Post-TFA world vertex is 32 bytes");
_Static_assert(
    offsetof(struct TRSPK_VertexES3Os241TfaProjector, rgba) == offsetof(struct TRSPK_VertexES3Os241Tfa, rgba),
    "the two Post-TFA vertices start alike");
_Static_assert(
    offsetof(struct TRSPK_VertexES3Os241TfaProjector, projector_p) == 12u &&
        offsetof(struct TRSPK_VertexES3Os241TfaProjector, pad) == 30u,
    "the projector's ten int16 are contiguous from byte 12 (read as short4 + short4 + short2)");

/*
 * A world build's projector faces live in the same arena as its common ones:
 * appended after the record that owns them, a projector vertex taking two
 * common slots, the run starting on an even slot so the arena's buffer reads
 * it at a 32 byte stride from offset 0. One buffer per arena, two vertex
 * streams in it: nothing is made for an arena with none, and both go with the
 * arena (staged, swapped, shrunk and freed together).
 */
#define TRSPK_ES3_OS241_PROJECTOR_SLOTS 2u

#endif

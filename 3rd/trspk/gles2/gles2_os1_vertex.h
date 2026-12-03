#ifndef GLES2_OS1_VERTEX_H
#define GLES2_OS1_VERTEX_H

#include <stdint.h>

/*
 * The retained world vertex of the native Android GLES2 renderer.
 *
 * 28 bytes. The two GL formats beside it are 48 (float colour, a float
 * texture id and a float uv mode per corner) and D3D9's is 32. Everything the
 * vertex shader reads is here and nothing else:
 *
 *   position   world space, already placed (rotation + translation baked)
 *   rgba       four normalised bytes in R,G,B,A memory order, which is the
 *              order GL reads a 4 x GL_UNSIGNED_BYTE attribute in
 *   texcoord   the face's LOCAL texture coordinate, 0..1 across its tile.
 *              Not resolved to the atlas here: the fragment shader wraps and
 *              clamps it per fragment (the GL3 formula) and then maps it
 *              into the tile, so one atlas serves every face, scrolling ones
 *              included, and the world pass never rebinds a texture.
 *   tile_col   which 128x128 atlas tile: column and row of the slot.
 *   tile_row   Slot 0 is the opaque white tile untextured faces sample.
 *   anim_u     the texture's scroll per clock tick along u / v, as a signed
 *   anim_v     speed biased by 128 (128 = still). The vertex shader turns it
 *              back into speed / 128 texels per tick; a face whose texture had
 *              not loaded when it was baked is patched in place when it does.
 *
 * On a 2013 phone the vertex fetch is a real cost and the retained arena is
 * a real fraction of the process; 28 rather than 48 is most of the way to
 * halving both.
 */
struct TRSPK_VertexGLES2Os1
{
    float position[3];
    uint32_t rgba;
    float texcoord[2];
    uint8_t tile_col;
    uint8_t tile_row;
    uint8_t anim_u;
    uint8_t anim_v;
};

#define TRSPK_VERTEX_GLES2_ANIM_STILL 128u

/*
 * The WebGL1 / GLES2 world vertex: 16 bytes, no extension needed to read it.
 *
 *   position   world space, already placed, as int16: every component is an
 *              integer by construction (rotation is >>16 integer arithmetic)
 *              and inside int16 by measurement (scene-relative x, z -238 ..
 *              13,952, y -3,292 .. 603: logs/taskq/region_census
 *              VERTEX_NOTES.md). GL_SHORT unnormalized reaches the shader as
 *              an exact float.
 *   tile       the fourth short of the same attribute: the atlas slot (row
 *              * 16 + col; 0 the white tile untextured faces sample). Its
 *              scroll is the tile's (the shader's scroll table), so no
 *              vertex carries one, and a texture landing late patches
 *              nothing.
 *   rgba       four normalised bytes, R,G,B,A in memory order
 *   texcoord   the face's LOCAL texture coordinate in s3.11 (x 1/2048 in the
 *              shader), rounded to nearest: 1/32 of a texel of a 128 px tile
 *              at worst. Measured -1.41 .. 5.39 in a 99M-vertex census;
 *              0.5 (1024) on an untextured face.
 *
 * No 3-component 16-bit attribute: ANGLE's D3D11 binds none and would
 * convert the buffer on the CPU. Every attribute offset is a multiple of 4.
 * The WebGL2 / GLES3 painter and depth lanes bake this vertex too (read as
 * integers there, es3_specify_world_layout_os1); the OS1 vertex above is
 * left to tools/perf's bake-chain replay and the trspk tests.
 */
struct TRSPK_VertexGLES2V16
{
    int16_t position[3];
    int16_t tile;
    uint32_t rgba;
    int16_t texcoord[2];
};
_Static_assert(sizeof(struct TRSPK_VertexGLES2V16) == 16, "the 16-byte WebGL1 / GLES2 vertex");

#define TRSPK_VERTEX_GLES2_V16_TEXCOORD_ONE 2048.0f

#endif

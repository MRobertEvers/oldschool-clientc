#ifndef RASTER_TEXSHADEBLEND_PERSP_TEXTRANS_SEGMENT_LERP8_DIVIDE_CHECKED_U_C
#define RASTER_TEXSHADEBLEND_PERSP_TEXTRANS_SEGMENT_LERP8_DIVIDE_CHECKED_U_C

#include "graphics/dash_restrict.h"
#include "graphics/int_wrap.h"
#include "graphics/shared_tables.h"
#include "graphics/raster/segment/segment_common.h"
#include "graphics/clamp.h"
#include "graphics/shade.h"
#include "graphics/raster/texture/span/tex.span_uv.h"
#include "impl/projection/projection.scalar_reference.u.c"
#include "impl/raster/span/span.tex.dispatch.u.c"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * The software renderers' textured triangle where TORIDRAW_TEXTURE_DIVIDE is set
 * (tex_tri_asm.h): segment walk, integer divide, checked.
 *
 * Put together from the parts that measured fastest in bench/toribench
 * (--job variant.tex): a divide in place of the float reciprocal, and both
 * halves prepared up front. The check that keeps steep textures from smearing
 * and the row ends are the branching kernel's, so the picture keeps its outlines.
 *
 * Walk: segment. Sorts the corners, then prepares the upper and lower half of the
 * triangle before drawing either.
 *
 * Position: divide. Exact texture position every 8 pixels, by integer division.
 *
 * Check: checked. A block that a straight line would smear is divided per pixel.
 *
 * Row ends: the painter's, so that outlines match the branching kernels.
 *
 * Reuse: yes. A block starts from the position the last one ended on.
 */

/** One row, already clipped. au, bv and cw are the texture planes at its first pixel. */
static inline void
raster_texshadeblend_persp_textrans_segment_lerp8_divide_checked_row(
    toripixel_t* RESTRICT pixels,
    int offset,
    int count,
    int au,
    int bv,
    int cw,
    int step_au,
    int step_bv,
    int step_cw,
    int shade_ish8,
    int step_shade_ish8,
    const int* RESTRICT texels,
    int texture_width,
    int shift,
    int v_mask)
{
    int const step_au8 = toridraw_wrap_shl(step_au, 3);
    int const step_bv8 = toridraw_wrap_shl(step_bv, 3);
    int const step_cw8 = toridraw_wrap_shl(step_cw, 3);
    int const step_shade8 = toridraw_wrap_shl(step_shade_ish8, 3);
    int u = 0, v = 0;
    bool have_start = false;

    for( ; count > 0; count -= 8 )
    {
        int const here = count < 8 ? count : 8;
        int const w = cw >> shift;
        if( w != 0 )
        {
            int const w_next = (cw + step_cw8) >> shift;
            int const shade = shade_ish8 >> 8;
            int u_next, v_next;
            if( !have_start )
            {
                u = clamp(au / w, 0, texture_width - 1);
                v = bv / w;
            }
            u_next = u;
            v_next = v;
            if( w_next != 0 )
            {
                u_next = clamp((au + step_au8) / w_next, 0, texture_width - 1);
                v_next = (bv + step_bv8) / w_next;
            }
            /* No far end, or a line would smear: divide for every pixel. */
            if( w_next == 0 || !tex_span_lerp8_fits(v, v_next, texture_width) )
                tex_span_exact_block(
                    pixels, offset, texels, here, au, bv, cw, step_au, step_bv, step_cw, shade,
                    texture_width, shift, 1);
            else
            {
                int const step_u = toridraw_wrap_shl(u_next - u, shift - 3);
                int const step_v = toridraw_wrap_shl(v_next - v, shift - 3);
                int u_scan = toridraw_wrap_shl(u, shift);
                int v_scan = tex_span_wrapped_scan_start(v, texture_width, shift);
                if( here == 8 )
                    raster_linear_transparent_blend_lerp8(
                        pixels, offset, (const uint32_t*)texels, u_scan, v_scan, step_u, step_v, shift,
                        shade);
                else
                    for( int i = 0; i < here; i++ )
                    {
                        int const texel =
                            texels[((u_scan >> shift) & (texture_width - 1)) + (v_scan & v_mask)];
                        if( texel != 0 )
                            pixels[offset + i] = toritexel_to_pixel(toritexel_shade_blend(texel, shade));
                        u_scan += step_u;
                        v_scan += step_v;
                    }
            }
            u = u_next;
            v = v_next;
            have_start = w_next != 0;
        }
        else
            have_start = false;
        au += step_au8;
        bv += step_bv8;
        cw += step_cw8;
        offset += 8;
        shade_ish8 = toridraw_wrap_add(shade_ish8, step_shade8);
    }
}

static inline void
raster_texshadeblend_persp_textrans_segment_lerp8_divide_checked(
    toripixel_t* RESTRICT pixels,
    int stride,
    int width,
    int height,
    int camera_cot16,
    int x0,
    int x1,
    int x2,
    int y0,
    int y1,
    int y2,
    int ox,
    int ux,
    int vx,
    int oy,
    int uy,
    int vy,
    int oz,
    int uz,
    int vz,
    int shade0,
    int shade1,
    int shade2,
    int* RESTRICT texels,
    int texture_width)
{
    int const Ux = ux - ox, Uy = uy - oy, Uz = uz - oz;
    int const Vx = vx - ox, Vy = vy - oy, Vz = vz - oz;
    struct ToriDraw_TexturePlane32 plane = {
        .term = {
            { oy * Vz - oz * Vy, oz * Vx - ox * Vz, ox * Vy - oy * Vx, 0 },
            { Uy * oz - Uz * oy, Uz * ox - Ux * oz, Ux * oy - Uy * ox, 0 },
            { Uz * Vy - Uy * Vz, Ux * Vz - Uz * Vx, Uy * Vx - Ux * Vy, 0 },
        },
    };
    struct SegmentTri tri;
    struct SegmentEdges edges;
    int const shift = (texture_width & 0x80) ? 7 : 6;
    int const v_mask = shift == 7 ? 0x3F80 : 0x0FC0;
    int shade_x, shade_y, shade_base;

    assert(pixels);
    assert(texels);
    if( !segment_tri_build(&tri, x0, x1, x2, y0, y1, y2) )
        return;
    if( !segment_edges_build(&edges, &tri, height) )
        return;
    if( !ToriDraw_TexturePlanePrepare32(&plane, width, height, camera_cot16) )
        return;

    /* Lighting is a plane: work it out from the corners as they came. */
    {
        int const area = tri.parity ? -tri.sarea : tri.sarea;
        int const ab = shade1 - shade0, ac = shade2 - shade0;
        int const shades[3] = { shade0, shade1, shade2 };
        shade_x = toridraw_wrap_shl(ab * (y2 - y0) - ac * (y1 - y0), 9) / area;
        shade_y = toridraw_wrap_shl(ac * (x1 - x0) - ab * (x2 - x0), 9) / area;
        shade_base = toridraw_wrap_add(
            toridraw_wrap_sub(
                toridraw_wrap_shl(shades[tri.perm[0]], 9), toridraw_wrap_mul(shade_x, tri.xa)),
            shade_x);
    }

    /* 0 is the upper half, 1 the lower. */
    for( int half = 0; half < 2; half++ )
    {
        int const rows = edges.rows[half];
        int const step_left = edges.l_step[half], step_right = edges.r_step[half];
        int left = edges.l_ish16[half], right = edges.r_ish16[half];
        int offset = edges.y0[half] * stride;
        int shade_ish8 = toridraw_wrap_add(
            shade_base, toridraw_wrap_mul(shade_y, edges.y0[half] - tri.ya));
        int const dy = edges.y0[half] - (height >> 1);
        int au = plane.term[0].base + plane.term[0].y * dy;
        int bv = plane.term[1].base + plane.term[1].y * dy;
        int cw = plane.term[2].base + plane.term[2].y * dy;
        for( int row = 0; row < rows; row++ )
        {
            /* The painter's row ends, so that outlines do not move. */
            int first = (left - 1) >> 16;
            int last = right >> 16;
            int count;
            if( first < 0 )
                first = 0;
            if( last >= width )
                last = width - 1;
            count = last - first;
            if( count > 0 )
            {
                int const centered = first - (width >> 1);
                raster_texshadeblend_persp_textrans_segment_lerp8_divide_checked_row(
                    pixels, offset + first, count, au + plane.term[0].x * centered,
                    bv + plane.term[1].x * centered, cw + plane.term[2].x * centered, plane.term[0].x,
                    plane.term[1].x, plane.term[2].x,
                    toridraw_wrap_add(shade_ish8, toridraw_wrap_mul(shade_x, first)), shade_x, texels,
                    texture_width, shift, v_mask);
            }
            left += step_left;
            right += step_right;
            au += plane.term[0].y;
            bv += plane.term[1].y;
            cw += plane.term[2].y;
            shade_ish8 = toridraw_wrap_add(shade_ish8, shade_y);
            offset += stride;
        }
    }
}

#endif

#ifndef TEXSHADEFLAT_PERSP_TEXTRANS_BRANCHING_LERP8_DIVIDE_UNCHECKED_U_C
#define TEXSHADEFLAT_PERSP_TEXTRANS_BRANCHING_LERP8_DIVIDE_UNCHECKED_U_C

#include "census/raster_ablate.h"
#include "graphics/dash_restrict.h"

#include <stdint.h>
#include "graphics/int_wrap.h"

static inline void
raster_texshadeflat_persp_textrans_branching_lerp8_divide_unchecked_ordered(
    toripixel_t* RESTRICT pixel_buffer,
    int stride,
    int screen_width,
    int screen_height,
    int camera_cot16,
    int x0,
    int x1,
    int x2,
    int y0,
    int y1,
    int y2,
    int orthographic_uvorigin_x0,
    int orthographic_uend_x1,
    int orthographic_vend_x2,
    int orthographic_uvorigin_y0,
    int orthographic_uend_y1,
    int orthographic_vend_y2,
    int orthographic_uvorigin_z0,
    int orthographic_uend_z1,
    int orthographic_vend_z2,
    int shade7bit,
    int* RESTRICT texels,
    int texture_width)
{
    if( y0 > screen_height )
        return;

    // These two vectors now point in the direction or U or V.
    // Compute the partial derivatives of the uv coordinates with respect to the x and y coordinates
    // of the screen.

    int dy_AC = y2 - y0;
    int dy_AB = y1 - y0;

    int dx_AC = x2 - x0;
    int dx_AB = x1 - x0;

    // Do the same computation for the blend color.
    int sarea_abc = dx_AC * dy_AB - dx_AB * dy_AC;
    if( sarea_abc == 0 )
        return;

    int dy_BC = y2 - y1;
    int dx_BC = x2 - x1;

    int step_edge_x_AC_ish16 = 0;
    int step_edge_x_AB_ish16 = 0;
    int step_edge_x_BC_ish16 = 0;

    if( dy_AC > 0 )
        step_edge_x_AC_ish16 = toridraw_wrap_shl(dx_AC, 16) / dy_AC;
    if( dy_AB > 0 )
        step_edge_x_AB_ish16 = toridraw_wrap_shl(dx_AB, 16) / dy_AB;
    if( dy_BC > 0 )
        step_edge_x_BC_ish16 = toridraw_wrap_shl(dx_BC, 16) / dy_BC;

    // Assumes that the world coordinates differ from uv coordinates only by a scaling factor
    int vU_x = orthographic_uend_x1 - orthographic_uvorigin_x0;
    int vU_y = orthographic_uend_y1 - orthographic_uvorigin_y0;
    int vU_z = orthographic_uend_z1 - orthographic_uvorigin_z0;

    // Assumes that the world coordinates differ from uv coordinates only by a scaling factor
    int vV_x = orthographic_vend_x2 - orthographic_uvorigin_x0;
    int vV_y = orthographic_vend_y2 - orthographic_uvorigin_y0;
    int vV_z = orthographic_vend_z2 - orthographic_uvorigin_z0;

    int vUVPlane_normal_xhat = vU_z * vV_y - vU_y * vV_z;
    int vUVPlane_normal_yhat = vU_x * vV_z - vU_z * vV_x;
    int vUVPlane_normal_zhat = vU_y * vV_x - vU_x * vV_y;

    int vOVPlane_normal_xhat = orthographic_uvorigin_y0 * vV_z - orthographic_uvorigin_z0 * vV_y;
    int vOVPlane_normal_yhat = orthographic_uvorigin_z0 * vV_x - orthographic_uvorigin_x0 * vV_z;
    int vOVPlane_normal_zhat = orthographic_uvorigin_x0 * vV_y - orthographic_uvorigin_y0 * vV_x;

    int vUOPlane_normal_xhat = vU_y * orthographic_uvorigin_z0 - vU_z * orthographic_uvorigin_y0;
    int vUOPlane_normal_yhat = vU_z * orthographic_uvorigin_x0 - vU_x * orthographic_uvorigin_z0;

    int vUOPlane_normal_zhat = vU_x * orthographic_uvorigin_y0 - vU_y * orthographic_uvorigin_x0;

    struct ToriDraw_TexturePlane32 texture_plane = {
        .term = {
            { vOVPlane_normal_xhat, vOVPlane_normal_yhat, vOVPlane_normal_zhat, 0 },
            { vUOPlane_normal_xhat, vUOPlane_normal_yhat, vUOPlane_normal_zhat, 0 },
            { vUVPlane_normal_xhat, vUVPlane_normal_yhat, vUVPlane_normal_zhat, 0 },
        },
    };
    if( !ToriDraw_TexturePlanePrepare32(
            &texture_plane, screen_width, screen_height, camera_cot16) )
        return;
    vOVPlane_normal_xhat = texture_plane.term[0].x;
    vOVPlane_normal_yhat = texture_plane.term[0].y;
    vUOPlane_normal_xhat = texture_plane.term[1].x;
    vUOPlane_normal_yhat = texture_plane.term[1].y;
    vUVPlane_normal_xhat = texture_plane.term[2].x;
    vUVPlane_normal_yhat = texture_plane.term[2].y;

    int shade8bit_ish8 = toridraw_wrap_shl(shade7bit, 9);

    int au = 0;
    int bv = 0;
    int cw = 0;

    int edge_x_AC_ish16 = toridraw_wrap_shl(x0, 16);
    int edge_x_AB_ish16 = toridraw_wrap_shl(x0, 16);
    int edge_x_BC_ish16 = toridraw_wrap_shl(x1, 16);

    if( y0 < 0 )
    {
        edge_x_AC_ish16 -= step_edge_x_AC_ish16 * y0;
        /* Only pre-step A->B if that edge is walked: rows [y0, y1) use it, so
         * a y1 at or above the viewport leaves the span empty. A near-horizontal
         * AB has a slope of hundreds of px per row, and times a distant y0 that
         * overflows the 16.16 product for a result that is then discarded. A live
         * edge cannot overflow (dy >= |y0| bounds it by dx << 16). Full argument
         * in graphics/raster/flat/flat_screen_edges.h. */
        if( y1 > 0 )
            edge_x_AB_ish16 -= step_edge_x_AB_ish16 * y0;

        y0 = 0;
    }

    if( y1 < 0 )
    {
        edge_x_BC_ish16 -= step_edge_x_BC_ish16 * y1;

        y1 = 0;
    }

    au = texture_plane.term[0].base;
    bv = texture_plane.term[1].base;
    cw = texture_plane.term[2].base;

    int dy = y0 - (screen_height >> 1);
    au += vOVPlane_normal_yhat * (dy);
    bv += vUOPlane_normal_yhat * (dy);
    cw += vUVPlane_normal_yhat * (dy);

    int offset = y0 * stride;

    if( y1 > screen_height )
    {
        y1 = screen_height;
        y2 = screen_height;
    }
    else if( y2 > screen_height )
    {
        y2 = screen_height;
    }

    /* Texture level-2 rung: everything above is the per-triangle prologue,
     * everything below is the trapezoid walk. Same boundary the gouraud
     * triangle cuts at TORIDRAW_ABLATE=2. See raster_ablate.h. */
    TORIDRAW_ABLATE_TEX_WALK_RETURN();

    if( (y0 == y1 && step_edge_x_AC_ish16 <= step_edge_x_BC_ish16) ||
        (y0 != y1 && step_edge_x_AC_ish16 >= step_edge_x_AB_ish16) )
    {
        y2 -= y1;
        y1 -= y0;

        while( y1-- > 0 )
        {
            raster_texshadeflat_persp_textrans_ordered_lerp8_divide_unchecked_scanline(
                // raster_texshadeflat_persp_textrans_ordered_lerp8_divide_unchecked_scanline(
                pixel_buffer,
                stride,
                screen_width,
                screen_height,
                edge_x_AB_ish16,
                edge_x_AC_ish16,
                offset,
                au,
                bv,
                cw,
                vOVPlane_normal_xhat,
                vUOPlane_normal_xhat,
                vUVPlane_normal_xhat,
                shade8bit_ish8,
                texels,
                texture_width);

            edge_x_AC_ish16 += step_edge_x_AC_ish16;
            edge_x_AB_ish16 += step_edge_x_AB_ish16;

            au += vOVPlane_normal_yhat;
            bv += vUOPlane_normal_yhat;
            cw += vUVPlane_normal_yhat;


            offset += stride;
        }

        while( y2-- > 0 )
        {
            // raster_texshadeflat_persp_textrans_ordered_lerp8_divide_unchecked_scanline(
            raster_texshadeflat_persp_textrans_ordered_lerp8_divide_unchecked_scanline(
                pixel_buffer,
                stride,
                screen_width,
                screen_height,
                edge_x_BC_ish16,
                edge_x_AC_ish16,
                offset,
                au,
                bv,
                cw,
                vOVPlane_normal_xhat,
                vUOPlane_normal_xhat,
                vUVPlane_normal_xhat,
                shade8bit_ish8,
                texels,
                texture_width);

            edge_x_AC_ish16 += step_edge_x_AC_ish16;
            edge_x_BC_ish16 += step_edge_x_BC_ish16;

            au += vOVPlane_normal_yhat;
            bv += vUOPlane_normal_yhat;
            cw += vUVPlane_normal_yhat;


            offset += stride;
        }
    }
    else
    {
        y2 -= y1;
        y1 -= y0;

        while( y1-- > 0 )
        {
            raster_texshadeflat_persp_textrans_ordered_lerp8_divide_unchecked_scanline(
                pixel_buffer,
                stride,
                screen_width,
                screen_height,
                edge_x_AC_ish16,
                edge_x_AB_ish16,
                offset,
                au,
                bv,
                cw,
                vOVPlane_normal_xhat,
                vUOPlane_normal_xhat,
                vUVPlane_normal_xhat,
                shade8bit_ish8,
                texels,
                texture_width);

            edge_x_AC_ish16 += step_edge_x_AC_ish16;
            edge_x_AB_ish16 += step_edge_x_AB_ish16;

            au += vOVPlane_normal_yhat;
            bv += vUOPlane_normal_yhat;
            cw += vUVPlane_normal_yhat;


            offset += stride;
        }

        while( y2-- > 0 )
        {
            raster_texshadeflat_persp_textrans_ordered_lerp8_divide_unchecked_scanline(
                pixel_buffer,
                stride,
                screen_width,
                screen_height,
                edge_x_AC_ish16,
                edge_x_BC_ish16,
                offset,
                au,
                bv,
                cw,
                vOVPlane_normal_xhat,
                vUOPlane_normal_xhat,
                vUVPlane_normal_xhat,
                shade8bit_ish8,
                texels,
                texture_width);

            edge_x_AC_ish16 += step_edge_x_AC_ish16;
            edge_x_BC_ish16 += step_edge_x_BC_ish16;

            au += vOVPlane_normal_yhat;
            bv += vUOPlane_normal_yhat;
            cw += vUVPlane_normal_yhat;


            offset += stride;
        }
    }
}
static inline void
raster_texshadeflat_persp_textrans_branching_lerp8_divide_unchecked(
    toripixel_t* RESTRICT pixel_buffer,
    int stride,
    int screen_width,
    int screen_height,
    int camera_cot16,
    int x0,
    int x1,
    int x2,
    int y0,
    int y1,
    int y2,
    int orthographic_uvorigin_x0,
    int orthographic_uend_x1,
    int orthographic_vend_x2,
    int orthographic_uvorigin_y0,
    int orthographic_uend_y1,
    int orthographic_vend_y2,
    int orthographic_uvorigin_z0,
    int orthographic_uend_z1,
    int orthographic_vend_z2,
    int shade7bit,
    int* RESTRICT texels,
    int texture_width)
{
    // either.
    // y0, y1, y2,
    // y0, y2, y1,
    // y1, y0, y2,
    // y1, y2, y0,
    // y2, y0, y1,
    // y2, y1, y0,
    if( y0 <= y1 && y0 <= y2 )
    {
        // y0, y1, y2,
        if( y1 <= y2 )
        {
            if( y2 < 0 || y0 > screen_height )
                return;

            raster_texshadeflat_persp_textrans_branching_lerp8_divide_unchecked_ordered(
                pixel_buffer,
                stride,
                screen_width,
                screen_height,
                camera_cot16,
                x0,
                x1,
                x2,
                y0,
                y1,
                y2,
                orthographic_uvorigin_x0,
                orthographic_uend_x1,
                orthographic_vend_x2,
                orthographic_uvorigin_y0,
                orthographic_uend_y1,
                orthographic_vend_y2,
                orthographic_uvorigin_z0,
                orthographic_uend_z1,
                orthographic_vend_z2,
                shade7bit,
                texels,
                texture_width);
        }
        // y0, y2, y1,
        else
        {
            if( y1 < 0 || y0 > screen_height )
                return;

            raster_texshadeflat_persp_textrans_branching_lerp8_divide_unchecked_ordered(
                pixel_buffer,
                stride,
                screen_width,
                screen_height,
                camera_cot16,
                x0,
                x2,
                x1,
                y0,
                y2,
                y1,
                orthographic_uvorigin_x0,
                orthographic_uend_x1,
                orthographic_vend_x2,
                orthographic_uvorigin_y0,
                orthographic_uend_y1,
                orthographic_vend_y2,
                orthographic_uvorigin_z0,
                orthographic_uend_z1,
                orthographic_vend_z2,
                shade7bit,
                texels,
                texture_width);
        }
    }
    else if( y1 <= y2 )
    {
        // y1, y2, y0
        if( y2 <= y0 )
        {
            if( y0 < 0 || y1 > screen_height )
                return;

            raster_texshadeflat_persp_textrans_branching_lerp8_divide_unchecked_ordered(
                pixel_buffer,
                stride,
                screen_width,
                screen_height,
                camera_cot16,
                x1,
                x2,
                x0,
                y1,
                y2,
                y0,
                orthographic_uvorigin_x0,
                orthographic_uend_x1,
                orthographic_vend_x2,
                orthographic_uvorigin_y0,
                orthographic_uend_y1,
                orthographic_vend_y2,
                orthographic_uvorigin_z0,
                orthographic_uend_z1,
                orthographic_vend_z2,
                shade7bit,
                texels,
                texture_width);
        }
        // y1, y0, y2,
        else
        {
            if( y2 < 0 || y1 > screen_height )
                return;

            raster_texshadeflat_persp_textrans_branching_lerp8_divide_unchecked_ordered(
                pixel_buffer,
                stride,
                screen_width,
                screen_height,
                camera_cot16,
                x1,
                x0,
                x2,
                y1,
                y0,
                y2,
                orthographic_uvorigin_x0,
                orthographic_uend_x1,
                orthographic_vend_x2,
                orthographic_uvorigin_y0,
                orthographic_uend_y1,
                orthographic_vend_y2,
                orthographic_uvorigin_z0,
                orthographic_uend_z1,
                orthographic_vend_z2,
                shade7bit,
                texels,
                texture_width);
        }
    }
    else
    {
        // y2, y0, y1,
        if( y0 <= y1 )
        {
            if( y1 < 0 || y2 > screen_height )
                return;

            raster_texshadeflat_persp_textrans_branching_lerp8_divide_unchecked_ordered(
                pixel_buffer,
                stride,
                screen_width,
                screen_height,
                camera_cot16,
                x2,
                x0,
                x1,
                y2,
                y0,
                y1,
                orthographic_uvorigin_x0,
                orthographic_uend_x1,
                orthographic_vend_x2,
                orthographic_uvorigin_y0,
                orthographic_uend_y1,
                orthographic_vend_y2,
                orthographic_uvorigin_z0,
                orthographic_uend_z1,
                orthographic_vend_z2,
                shade7bit,
                texels,
                texture_width);
        }
        // y2, y1, y0,
        else
        {
            if( y0 < 0 || y2 > screen_height )
                return;

            raster_texshadeflat_persp_textrans_branching_lerp8_divide_unchecked_ordered(
                pixel_buffer,
                stride,
                screen_width,
                screen_height,
                camera_cot16,
                x2,
                x1,
                x0,
                y2,
                y1,
                y0,
                orthographic_uvorigin_x0,
                orthographic_uend_x1,
                orthographic_vend_x2,
                orthographic_uvorigin_y0,
                orthographic_uend_y1,
                orthographic_vend_y2,
                orthographic_uvorigin_z0,
                orthographic_uend_z1,
                orthographic_vend_z2,
                shade7bit,
                texels,
                texture_width);
        }
    }
}

#endif

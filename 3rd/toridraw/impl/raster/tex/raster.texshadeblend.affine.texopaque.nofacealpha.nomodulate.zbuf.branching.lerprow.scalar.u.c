#ifndef TEXSHADEBLEND_AFFINE_TEXOPAQUE_ZBUF_BRANCHING_LERPROW_U_C
#define TEXSHADEBLEND_AFFINE_TEXOPAQUE_ZBUF_BRANCHING_LERPROW_U_C

#include "graphics/dash_restrict.h"
#include "graphics/raster/texture/tex_sampler.h"
#include "impl/raster/span/span.tex.affine.zbuf.scalar.u.c"
#include "graphics/raster/zbuffer/zbuf_plane.h"

/**
 * texshadeblend.affine.texopaque.zbuf.branching.lerprow
 *
 * The depth twin of raster.texshadeblend.affine.texopaque...painter.branching.
 * lerp8_reciprocal_checked, which is what the SD painter draws an affine-mapped face with.
 *
 * The affine and perspective triangle walks are the same code -- only the span
 * differs -- so this is the texplane template with the affine depth span
 * plugged in, rather than a third copy of the walk. The sampler carries the
 * texels and masks; the span reads nothing else off it.
 */

#define TSFA_FN raster_texshadeblend_affine_texopaque_zbuf_branching_lerprow
#define TSFA_ORDERED raster_texshadeblend_affine_texopaque_zbuf_branching_lerprow_ordered
#define TSFA_SPAN draw_texture_scanline_texopaque_affine_zbuf_branching_lerprow_ordered
#define TSFA_ZBUF 1
#include "graphics/raster/texture/texplane.persp.branching.lerp8_reciprocal_checked_tmpl.inc"

#endif

#ifndef TEXSPHERE_PERSP_TEXTRANS_MODULATE_BRANCHING_LERP8_RECIPROCAL_CHECKED_U_C
#define TEXSPHERE_PERSP_TEXTRANS_MODULATE_BRANCHING_LERP8_RECIPROCAL_CHECKED_U_C

#include "graphics/dash_restrict.h"
#include "graphics/raster/texture/tex_sampler.h"
#include "graphics/raster/texture/texmap_common.h"
#include "impl/raster/span/span.tex.gates.u.c"

/**
 * texsphere.persp.textrans.modulate.branching.lerp8_reciprocal_checked
 *
 * Projection: spherical — longitude and latitude about the mapping centre.
 * Non-linear in the vertex (arctangent and arcsine); the seam fixup folds
 * against a whole turn.
 *
 * Unlike `texplane`, the face carries a *mapping* rather than a projector, so
 * this kernel computes uv per vertex itself — through the arctangent table, not
 * libm — and interpolates it perspective-correctly. See texmap_common.h.
 *
 * Gate: RGB 0 is a colour key - a hole - left exactly alone.
 *
 * modulate: the face's own colour tints the shaded texel, for the greyscale
 *   detail maps whose RGB is not the surface colour.
 *
 * Addressing (repeat or clamp, per axis) is not a variant axis — it rides the
 * sampler as data.
 */

#define TMAP_FN raster_texsphere_persp_textrans_modulate_branching_lerp8_reciprocal_checked
#define TMAP_SPAN draw_texture_scanline_textrans_modulate_branching_lerp8_reciprocal_checked_ordered
#define TMAP_KIND 3
#include "graphics/raster/texture/texmap.persp.branching.lerp8_reciprocal_checked_tmpl.inc"

#endif

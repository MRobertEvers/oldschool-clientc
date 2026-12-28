#ifndef TEXPMN_PERSP_TEXALPHA_FACEALPHA_MODULATE_BRANCHING_LERP8_RECIPROCAL_CHECKED_U_C
#define TEXPMN_PERSP_TEXALPHA_FACEALPHA_MODULATE_BRANCHING_LERP8_RECIPROCAL_CHECKED_U_C

#include "graphics/dash_restrict.h"
#include "graphics/raster/texture/tex_sampler.h"
#include "graphics/raster/texture/texmap_common.h"
#include "impl/raster/span/span.tex.gates.u.c"

/**
 * texpmn.persp.texalpha.facealpha.modulate.branching.lerp8_reciprocal_checked
 *
 * Projection: the P/M/N plane frame — render type 0 as the HD reference draws
 * it. Each vertex is projected onto the frame's plane along the plane's normal
 * for a fixed, view-independent uv, then interpolated perspective-correctly.
 * NOT the `texplane` eye-ray walk: that is only right when the face lies in the
 * frame's plane, and HD content routinely puts the frame several edge lengths
 * away. See toridraw_texmap_project_plane in texmap_common.h.
 *
 * Gate: the texel's own alpha byte, 0-255, blended over the destination. A
 * fully transparent texel is skipped outright rather than blended at 0.
 * facealpha: the face's own alpha byte additionally weights every texel.
 * modulate: the shaded texel is tinted by the face's colour — for the greyscale
 *   detail maps whose RGB is not the surface colour.
 *
 * Addressing (repeat or clamp, per axis) is not a variant axis — it rides the
 * sampler as data.
 */

#define TMAP_FN raster_texpmn_persp_texalpha_facealpha_modulate_branching_lerp8_reciprocal_checked
#define TMAP_SPAN draw_texture_scanline_texalpha_facealpha_modulate_branching_lerp8_reciprocal_checked_ordered
#define TMAP_KIND 0
#include "graphics/raster/texture/texmap.persp.branching.lerp8_reciprocal_checked_tmpl.inc"

#endif

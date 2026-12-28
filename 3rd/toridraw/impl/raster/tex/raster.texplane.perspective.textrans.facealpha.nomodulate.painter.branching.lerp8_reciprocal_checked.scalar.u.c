#ifndef TEXPLANE_PERSP_TEXTRANS_FACEALPHA_BRANCHING_LERP8_RECIPROCAL_CHECKED_U_C
#define TEXPLANE_PERSP_TEXTRANS_FACEALPHA_BRANCHING_LERP8_RECIPROCAL_CHECKED_U_C

#include "graphics/dash_restrict.h"
#include "graphics/raster/texture/tex_sampler.h"
#include "impl/raster/span/span.tex.gates.u.c"

/**
 * texplane.persp.textrans.facealpha.branching.lerp8_reciprocal_checked
 *
 * `texplane` is the projector family: the face names three vertices (p, m, n)
 * whose positions ARE the texture plane, and the kernel walks that plane. It is
 * render type 0, and it is what every pre-existing textured kernel here does —
 * the `texcylinder`, `texcube` and `texsphere` families are the ones that carry
 * a mapping instead of a projector.
 *
 * Gate: RGB 0 is a colour key - a hole - left exactly alone.
 *   A colour-keyed map, the only transparency a stock OSRS texture can carry.
 *
 * facealpha: the face's own alpha weights the result on top of whatever the
 *   gate produced. The two compose multiplicatively, in one pass.
 *
 * Addressing (repeat or clamp, per axis) is not a variant axis — it rides the
 * sampler as data, because it changes an index computation rather than the
 * shape of the composite.
 */

#define TSFA_FN raster_texplane_persp_textrans_facealpha_branching_lerp8_reciprocal_checked
#define TSFA_ORDERED raster_texplane_persp_textrans_facealpha_branching_lerp8_reciprocal_checked_ordered
#define TSFA_SPAN draw_texture_scanline_textrans_facealpha_branching_lerp8_reciprocal_checked_ordered
#include "graphics/raster/texture/texplane.persp.branching.lerp8_reciprocal_checked_tmpl.inc"

#endif

#ifndef TEXPLANE_PERSP_TEXALPHA_FACEALPHA_MODULATE_ZBUF_BRANCHING_LERP8_RECIPROCAL_CHECKED_U_C
#define TEXPLANE_PERSP_TEXALPHA_FACEALPHA_MODULATE_ZBUF_BRANCHING_LERP8_RECIPROCAL_CHECKED_U_C

#include "graphics/dash_restrict.h"
#include "graphics/raster/texture/tex_sampler.h"
#include "impl/raster/span/span.tex.gates.u.c"
#include "graphics/raster/zbuffer/zbuf_plane.h"

/**
 * texplane.persp.texalpha.facealpha.modulate.zbuf.branching.lerp8_reciprocal_checked
 *
 * `texplane` is the projector family: the face names three vertices (p, m, n)
 * whose positions ARE the texture plane, and the kernel walks that plane. It is
 * render type 0.
 *
 * Gate: the texel's own alpha byte is its coverage, 0-255. Tests depth and
 *   never writes it: a surface the destination shows through must not occlude
 *   what is drawn after it.
 *
 * facealpha: the face's own alpha weights the result on top of whatever the
 *   gate produced, and suppresses the depth write for the same reason the
 *   `texalpha` gate does.
 *
 * modulate: the face's own colour tints the shaded texel, for the greyscale
 *   detail maps whose RGB is not the surface colour.
 *
 * zbuf: every pixel is tested against the scene z-buffer before it is composed,
 *   and an opaque one is written back. The caller resets the buffer per model,
 *   so the test resolves a model against ITSELF — which is the point: this is
 *   the family ToriDraw_RenderHDZBuffered draws through, and that entry point
 *   does not sort faces or honour priorities at all. Depth decides, per pixel.
 *
 *   The uv walk is its plain twin's, block fit included. A depth-tested face
 *   therefore samples exactly the texels its plain twin sampled and differs only
 *   in which of them survive.
 *
 * Addressing (repeat or clamp, per axis) is not a variant axis — it rides the
 * sampler as data.
 */

#define TSFA_FN raster_texplane_persp_texalpha_facealpha_modulate_zbuf_branching_lerp8_reciprocal_checked
#define TSFA_ORDERED raster_texplane_persp_texalpha_facealpha_modulate_zbuf_branching_lerp8_reciprocal_checked_ordered
#define TSFA_SPAN draw_texture_scanline_texalpha_facealpha_modulate_zbuf_branching_lerp8_reciprocal_checked_ordered
#define TSFA_ZBUF 1
#include "graphics/raster/texture/texplane.persp.branching.lerp8_reciprocal_checked_tmpl.inc"

#endif

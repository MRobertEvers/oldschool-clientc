#ifndef TORIDRAW_RASTER_SCANLINE_U_C
#define TORIDRAW_RASTER_SCANLINE_U_C

/**
 * The `segment` raster family.
 *
 * Include this before the triangles/ dispatchers; it brings in every variant:
 *
 *   flat.screen.{opaque,alpha}.segment.s8
 *   gouraudhsllightness.screen.{opaque,alpha}.bary.segment.s4
 *   texshade{flat,blend}.{persp,affine}.{texopaque,textrans}[.facealpha].segment.{lerp8_divide_unchecked,lerprow}
 *
 * See segment_common.h for what the family does differently from `branching`
 * and `sort`.
 */

#include "graphics/raster/segment/segment_common.h"
#include "graphics/raster/segment/segment_select.h"

#include "impl/raster/span/span.solid.segment.scalar.u.c"

#include "impl/raster/segment/segment.flat.u.c"
#include "impl/raster/segment/segment.gouraudhsllightness.u.c"

#include "impl/raster/segment/segment.texture.u.c"

#endif

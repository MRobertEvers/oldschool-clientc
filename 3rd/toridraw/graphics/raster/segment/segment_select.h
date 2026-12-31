#ifndef TORIDRAW_RASTER_SCANLINE_SELECT_H
#define TORIDRAW_RASTER_SCANLINE_SELECT_H

/**
 * Runtime selector for the `segment` raster family.
 *
 * Zero (the default) keeps every ToriDraw_Triangle* dispatcher on the
 * `branching` / `sort` kernels. Set it with ToriDraw_RasterSetSegment(), or
 * export TORIDRAW_RASTER_SCANLINE=1 before ToriDraw_Init().
 */
extern int g_toridraw_raster_segment;

#define TORIDRAW_SEGMENT_SELECTED() (g_toridraw_raster_segment != 0)

#endif

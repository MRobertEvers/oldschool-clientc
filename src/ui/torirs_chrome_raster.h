#ifndef SRC_UI_TORIRS_CHROME_RASTER_H
#define SRC_UI_TORIRS_CHROME_RASTER_H

/*
 * A chrome picture (torirs_chrome_protocol.h) painted into memory, for an
 * executor whose platform has no antialiased drawing of its own: Windows XP's
 * GDI draws neither a round corner nor a translucent box.
 *
 * It keeps the images it is given and the glyphs it has drawn, each made the
 * first time a picture shows it. It keeps no pixels of a surface.
 */

#include "ui/torirs_chrome_protocol.h"

struct ToriRSChromeRaster;

struct ToriRSChromeRaster*
ToriRSChromeRaster_New(void);

void
ToriRSChromeRaster_Free(struct ToriRSChromeRaster* raster);

/** The pixels are copied. The same id again replaces them. */
void
ToriRSChromeRaster_SetImage(
    struct ToriRSChromeRaster* raster, struct ToriRSChromeImage const* image);

/**
 * Paint over `argb`, w * h pixels with premultiplied alpha. An image that has
 * not been given is left out: the picture is painted again when it comes.
 */
void
ToriRSChromeRaster_Paint(
    struct ToriRSChromeRaster* raster, int32_t const* words, int count, uint32_t* argb, int w,
    int h);

#endif

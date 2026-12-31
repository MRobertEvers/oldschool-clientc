#ifndef V4_PLATFORM_FEATURES_H
#define V4_PLATFORM_FEATURES_H

/*
 * THE CHART: what each platform is, a row of data each (features.c); and v3's, of what its
 * background thread is good for (platform/platform_features.h). What this machine and this run make
 * of it is startup's to say: platform_x.c.
 */
#include "game/platform_features.h"

/* This build's row. Not in it, for they are this machine's or this run's: the thread that runs, the
 * renderer, the sound, the display. */
struct PlatformFeatures
Features_OfThisBuild(void);

#endif

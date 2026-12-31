#ifndef V4_PLATFORM_FEATURES_H
#define V4_PLATFORM_FEATURES_H

/*
 * THE CHART: what each platform is, a row of data each (features.c); and v3's, of what its
 * background thread is good for (platform/platform_features.h). What this machine and this run make
 * of it is startup's to say: platform_x.c.
 */
#include "game/platform_features.h"
#include "render/renderer_launch.h"

#include <stdint.h>

struct Renderer;

/* This build's row. Not in it, for they are this machine's or this run's: the thread that runs, the
 * renderer, the sound, the display. */
struct PlatformFeatures
Features_OfThisBuild(void);

/* What the platform alone asks of it. */
struct PlatformMachine
{
    struct Renderer const* renderer; /* of its OpenGL: the usual one */
    enum ToriRS_RendererLane lane;   /* v3's name for this system, where a renderer is chosen */
    /* Woken up so late, a frame counts from when it was to begin: else each would push all later
     * ones back, and 50 a second would be 48. */
    uint32_t late_wake_us;
    /* A window here always has all the display's pixels, and the player says what is made of them.
     * In a browser it has them if the manifest asks for it: there they cost a phone too much. */
    bool all_pixels;
};
struct PlatformMachine
Features_OfThisMachine(void);

#endif

#ifndef PLATFORM_GL_WORLD_HOLD_H
#define PLATFORM_GL_WORLD_HOLD_H

/*
 * The held world picture's GL objects, one per lane that blits (GL3, WebGL2,
 * GLES3). Included after the lane's GL headers; the functions are
 * platform_gl_world_hold.u.h's.
 */

#include <stdbool.h>

struct PlatformGLWorldHold
{
    unsigned int fbo; /* GLuint */
    unsigned int color; /* GLuint: a GL_RGBA8 renderbuffer, w x h */
    int w;
    int h;
    bool valid; /* holds the pixels of the last keep */
    /* GL_SAMPLE_BUFFERS of the draw framebuffer `samples_target` at the
     * viewport size `samples_w` x `samples_h`, once `samples_known`: asked
     * again only when one of them changes. A browser answers that query with
     * a round trip to its GPU process -- 2 ms of some frames on a desktop
     * (WebGL2, 2026-12-14), every frame asked -- and a target's samples do
     * not change while its name and size do not. */
    int samples_target;
    int samples_w;
    int samples_h;
    int samples;
    bool samples_known;
};

#endif

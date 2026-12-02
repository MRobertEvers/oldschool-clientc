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
};

#endif

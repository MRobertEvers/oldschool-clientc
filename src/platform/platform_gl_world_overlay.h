#ifndef PLATFORM_GL_WORLD_OVERLAY_H
#define PLATFORM_GL_WORLD_OVERLAY_H

/*
 * The world overlay's GL objects (END_3D's payload, render/torirs_render.h),
 * one per GL lane whose depth pass draws it (GL3 z-buffer, WebGL2 z-buffer).
 * Included after the lane's GL headers; the functions are
 * platform_gl_world_overlay.u.h's.
 */

#include <stdbool.h>

struct PlatformGLWorldOverlay
{
    unsigned int program; /* GLuint */
    unsigned int vao; /* GLuint */
    unsigned int vbo; /* GLuint: refilled every frame that has an overlay */
    int u_matrix;
    int u_alpha;
    /** The program did not build: said once, and the pass draws nothing
     *  rather than trying every frame. */
    bool broken;
};

#endif

#ifndef V4_PLATFORM_ES3_CONTEXT_H
#define V4_PLATFORM_ES3_CONTEXT_H

/*
 * What renderer_es3.c has to know of its OpenGL ES 3 context: a phone's goes when the app is left
 * (android/es3_context_egl.c), a browser's whenever the browser wants (web/es3_context_webgl.c).
 */
#include <stdbool.h>

struct Es3Context;
struct TRSPK_Renderer_ES3;

/* Of this renderer, which has just made it. */
struct Es3Context*
Es3Context_New(struct TRSPK_Renderer_ES3* es3);
void
Es3Context_Free(struct Es3Context* context); /* NULL is fine */

/* There is nothing to draw on from now on. True: it can still be sent something. */
bool
Es3Context_Leave(struct Es3Context* context);
/* There is again. */
void
Es3Context_Return(struct Es3Context* context);
/* After a picture. True, from then on: all that it had is gone. */
bool
Es3Context_IsLost(struct Es3Context* context);

#endif

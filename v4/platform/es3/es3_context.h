#ifndef V4_PLATFORM_ES3_CONTEXT_H
#define V4_PLATFORM_ES3_CONTEXT_H

/*
 * What renderer_es3.c has to know of its OpenGL ES 3 context: a phone's goes when the app is left
 * (android/es3_context_egl.c), a browser's whenever the browser wants (web/es3_context_webgl.c).
 */
#include <stdbool.h>
#include <stddef.h>

struct Es3Context;
struct TRSPK_Renderer_ES3;

/* Of this renderer, which has just made it. */
struct Es3Context*
Es3Context_New(struct TRSPK_Renderer_ES3* es3);
void
Es3Context_Free(struct Es3Context* context); /* NULL is fine */

/* The window has gone: the context is bound to one pixel of its own, so that commands still
 * reach the GPU. False: it cannot be. */
bool
Es3Context_DetachWindow(struct Es3Context* context);
/* There is a window again. */
void
Es3Context_AttachWindow(struct Es3Context* context);
/* Before a picture: whether the GPU had room for the buffers that were made since the last one,
 * where that is not asked after each of them. False: nothing is drawn, and another renderer
 * begins. */
bool
Es3Context_CheckNewBuffers(struct Es3Context* context);
/* After a picture. True from then on: everything on the GPU is gone. */
bool
Es3Context_IsLost(struct Es3Context* context);

/* What the GPU is called, where OpenGL does not say it itself: a browser answers only "WebKit
 * WebGL" there. False: OpenGL's own name is the one. */
bool
Es3Context_ReadGpuName(
    char* out,
    size_t size);

#endif

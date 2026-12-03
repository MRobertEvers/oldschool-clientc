#ifndef SRC_PLATFORM_PLATFORM_RENDERER_GLES2_DUALCORE_H
#define SRC_PLATFORM_PLATFORM_RENDERER_GLES2_DUALCORE_H

/*
 * The dual-core lane over the GLES2 renderers: `--gles2-dualcore` (painter,
 * kind 3) and `--gles2-dualcore-zbuffer` (depth, kind 4), or kind 3 with the
 * saved Dual-core setting on.
 *
 * The lane itself -- worker, scratch view, feed, claims, hand-off, debug
 * line -- is platform_androidarmv7_renderer_dualcore.h, shared with the
 * GLES3 painter. This file is the ES2 core's side of it: the core's frame
 * steps and dispatch, and its ES2ModelStageSource. With the source out, the
 * GLES2 renderer is byte for byte the --gles2 lane.
 *
 * Environment: the lane's, under the prefix TORIRS_GLES2_DUALCORE (=0 is the
 * single-thread control arm, _LEAD the hand-off, _DEBUG=1 the stats line).
 */

#include <stdbool.h>

struct ToriRS_Frame;
struct TRSPK_Renderer_ES2;
struct ToriPlatformAndroid_Renderer_GLES2_DualCore;

/**
 * Wrap an initialised GLES2 renderer. The renderer stays the caller's: it
 * is still what main.c sizes, picks through, reads back from and frees, and
 * it must outlive this. Starts the worker thread.
 *
 * `z_buffer` names WHICH of the two renderers over `renderer`'s handle the
 * caller brought up, because this lane drives its frame directly. It is the
 * caller's answer, not something the renderer can be asked.
 */
struct ToriPlatformAndroid_Renderer_GLES2_DualCore*
ToriPlatformAndroid_Renderer_GLES2_DualCore_New(struct TRSPK_Renderer_ES2* renderer, bool z_buffer);

/** Stops and joins the worker; does not free the wrapped renderer. NULL is
 *  accepted. */
void
ToriPlatformAndroid_Renderer_GLES2_DualCore_Free(struct ToriPlatformAndroid_Renderer_GLES2_DualCore* lane);

/** TRSPK_Renderer_ES2_RenderFrame, with the world's model stage on the other core. */
void
ToriPlatformAndroid_Renderer_GLES2_DualCore_RenderFrame(struct ToriPlatformAndroid_Renderer_GLES2_DualCore* lane, struct ToriRS_Frame* frame);

/** @see ToriPlatformAndroid_Renderer_DualCore_SetHold. */
void
ToriPlatformAndroid_Renderer_GLES2_DualCore_SetHold(struct ToriPlatformAndroid_Renderer_GLES2_DualCore* lane, bool hold);

#endif

#ifndef SRC_PLATFORM_PLATFORM_ANDROIDARMV7_RENDERER_OPENGLES3_DUALCORE_H
#define SRC_PLATFORM_PLATFORM_ANDROIDARMV7_RENDERER_OPENGLES3_DUALCORE_H

/*
 * The dual-core lane over the GLES3 painter (kind 11): `--gles3-dualcore`,
 * or kind 11 with the saved Dual-core setting on.
 *
 * The lane itself -- worker, scratch view, feed, claims, hand-off, debug
 * line -- is platform_androidarmv7_renderer_dualcore.h, the same one the
 * GLES2 renderers use. This file is the ES3 core's side of it: the painter's
 * frame steps and dispatch, and its ES3ModelStageSource, which es3p_draw_model
 * consults exactly as es2p_draw_model consults the ES2 one. With the source
 * out, the GLES3 painter is byte for byte the --gles3 lane.
 *
 * Painter only. The depth renderer (kind 12) has the hook too, but its
 * consumer keys poses on "no source installed" (es3z_draw_model) and was
 * never run under one; it is not offered until that is proven.
 *
 * Environment: the lane's, under the prefix TORIRS_GLES3_DUALCORE (=0 is the
 * single-thread control arm, _LEAD the hand-off, _DEBUG=1 the stats line).
 */

#include <stdbool.h>

struct ToriRS_Frame;
struct TRSPK_Renderer_ES3;
struct ToriPlatformAndroid_Renderer_GLES3_DualCore;

/** Wrap an initialised GLES3 PAINTER renderer (TRSPK_Renderer_ES3_PainterInit).
 *  The renderer stays the caller's and must outlive this. Starts the worker. */
struct ToriPlatformAndroid_Renderer_GLES3_DualCore*
ToriPlatformAndroid_Renderer_GLES3_DualCore_New(struct TRSPK_Renderer_ES3* renderer);

/** Stops and joins the worker; does not free the wrapped renderer. NULL is
 *  accepted. */
void
ToriPlatformAndroid_Renderer_GLES3_DualCore_Free(struct ToriPlatformAndroid_Renderer_GLES3_DualCore* lane);

/** TRSPK_Renderer_ES3_PainterRenderFrame, with the world's model stage on the other core. */
void
ToriPlatformAndroid_Renderer_GLES3_DualCore_RenderFrame(
    struct ToriPlatformAndroid_Renderer_GLES3_DualCore* lane,
    struct ToriRS_Frame* frame);

/** @see ToriPlatformAndroid_Renderer_DualCore_SetHold. */
void
ToriPlatformAndroid_Renderer_GLES3_DualCore_SetHold(struct ToriPlatformAndroid_Renderer_GLES3_DualCore* lane, bool hold);

#endif

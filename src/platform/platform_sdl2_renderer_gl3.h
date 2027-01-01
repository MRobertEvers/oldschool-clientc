#ifndef SRC_PLATFORM_PLATFORM_SDL2_RENDERER_GL3_H
#define SRC_PLATFORM_PLATFORM_SDL2_RENDERER_GL3_H

#include "render/torirs_pick.h"
#include "render/torirs_render.h"

#include "platform/client_scale.h"
#include "platform/platform_gl_context.h"
#include <stdbool.h>

struct ToriDraw_Scene;
struct ToriRS_Frame;

#define TORIRS_GL3_BG 0xFF202428

struct ToriPlatformSDL2_Renderer_GL3;

struct ToriPlatformSDL2_Renderer_GL3*
ToriPlatformSDL2_Renderer_GL3_New(int width, int height);
/** A handle in the os241tfa vertex (texture projectors), for
 *  ToriPlatformSDL2_Renderer_GL3_Os241TfaInit and no other Init. Every other
 *  GL3 renderer, Sailing OSRS too, runs on a ToriPlatformSDL2_Renderer_GL3_New
 *  handle. */
struct ToriPlatformSDL2_Renderer_GL3*
ToriPlatformSDL2_Renderer_GL3_NewOs241Tfa(
    int width,
    int height);

void
ToriPlatformSDL2_Renderer_GL3_Free(struct ToriPlatformSDL2_Renderer_GL3* gl3);

/**
 * What the client monitor (perf/client_monitor.h) reads of the renderer, on
 * the frame loop's thread, only while the Client Settings Status page is
 * open: the GPU and driver strings (read the first time they are asked on a
 * frame with the context current, then kept for the renderer's life; NULL
 * before that) and the bytes of the GPU storage it made -- its vertex and
 * index buffers and its world, sprite and font atlases -- from the capacities
 * it keeps anyway. Compiled only with TORIRS_CLIENT_MONITOR.
 */
void
ToriPlatformSDL2_Renderer_GL3_MonitorInfo(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    char const** out_gpu,
    char const** out_version,
    uint64_t* out_gpu_bytes);

/** Point the renderer at a new canvas size (client resize). Only the GL
 *  viewport and the 2D ortho projection depend on it — the atlases, VBO pool
 *  and pose table are size-independent, so nothing is reallocated. No-op when
 *  the size is unchanged. */
void
ToriPlatformSDL2_Renderer_GL3_SetViewport(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    int width,
    int height);

void
ToriPlatformSDL2_Renderer_GL3_SetInterfaceScaleMode(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    int mode);

/** Stretch mode, pixel limit and output filter; read at the next frame. */
void
ToriPlatformSDL2_Renderer_GL3_SetClientScaling(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    struct ClientScaleSettings const* settings);

/** Reserve drawable pixels at the trailing edge for application chrome. */
void
ToriPlatformSDL2_Renderer_GL3_SetHostRightInset(struct ToriPlatformSDL2_Renderer_GL3* gl3, int pixels);

/** The same at the top, for a title bar of the client's own. */
void
ToriPlatformSDL2_Renderer_GL3_SetHostTopInset(struct ToriPlatformSDL2_Renderer_GL3* gl3, int pixels);

/** Draw that bar over the finished frame, ARGB from the top down. The pixels
 *  are uploaded when `serial` is another than the last. */
void
ToriPlatformSDL2_Renderer_GL3_DrawTitleBar(
    struct ToriPlatformSDL2_Renderer_GL3* gl3, uint32_t const* pixels, int width, int height,
    unsigned serial);

/** Upload and composite one retained top-down ARGB ToriRSChrome surface into
 * the reserved trailing pane. No-op when pixels/size are absent. */
void
ToriPlatformSDL2_Renderer_GL3_DrawChromePixels(
    struct ToriPlatformSDL2_Renderer_GL3* gl3, int const* pixels, int width, int height);

/**
 * Bring up the GL context and the renderer's resources.
 *
 * `z_buffer` selects the depth-buffered world pass instead of the painter one,
 * the same opt-in D3D9 has (`--d3d9-zbuffer`; see WINDOWS-D3D9-ZBUFFER-001).
 * It must be decided here rather than per frame: it changes the pixel format
 * the context is created with, and the caller must also put the app into
 * TORIRS_WORLD_DEPTH so the visible set is collected without the tile wavefront
 * and the opaque face-distance sort.
 */
bool
ToriPlatformSDL2_Renderer_GL3_Init(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    ToriPlatform_GLWindow* window,
    struct ToriDraw_Scene* scene,
    bool z_buffer);

/**
 * "OpenGL (Sailing OSRS)" (platform_sdl2_renderer_gl3_os235sailing.c) on a New
 * handle: the rev-241 client's world pass (platform_sdl2_renderer_gl3zb.h)
 * over the os1 vertex. Drawn with its own RenderFrame. The caller puts the
 * app into TORIRS_WORLD_PAINTER: the translucent pass replays the painter's
 * order.
 */
bool
ToriPlatformSDL2_Renderer_GL3_Os235SailingInit(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    ToriPlatform_GLWindow* window,
    struct ToriDraw_Scene* scene);

void
ToriPlatformSDL2_Renderer_GL3_Os235SailingRenderFrame(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    struct ToriRS_Frame* frame);

/**
 * "OpenGL (Post-TFA OSRS)" (platform_sdl2_renderer_gl3_os241tfa.c) on a
 * NewOs241Tfa handle: the same world pass, with each textured face's texel
 * found along the eye ray as the client does. TORIRS_WORLD_PAINTER, as Sailing.
 */
bool
ToriPlatformSDL2_Renderer_GL3_Os241TfaInit(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    ToriPlatform_GLWindow* window,
    struct ToriDraw_Scene* scene);

void
ToriPlatformSDL2_Renderer_GL3_Os241TfaRenderFrame(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    struct ToriRS_Frame* frame);

/** Makes the context current for resource commands outside a frame, and this the
 *  renderer the host asks (trspk_bake_host_use). False: there is none now. */
bool
ToriPlatformSDL2_Renderer_GL3_Ready(struct ToriPlatformSDL2_Renderer_GL3* gl3);

void
ToriPlatformSDL2_Renderer_GL3_SetPick(struct ToriPlatformSDL2_Renderer_GL3* gl3, int mouse_x, int mouse_y);

void
ToriPlatformSDL2_Renderer_GL3_RenderFrame(struct ToriPlatformSDL2_Renderer_GL3* gl3, struct ToriRS_Frame* frame);

/* TORIRS_REBUILD_TIMING: report the frame just rendered (see the .c). */
void
ToriPlatformSDL2_Renderer_GL3_TimingReport(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    uint64_t before_us,
    uint64_t build_us,
    uint64_t present_us);

/** One command outside a frame (a replay seek's held frame, its resource
 *  commands: loads, unloads, the zones'), as the handle's own frame
 *  would take it. */
void
ToriPlatformSDL2_Renderer_GL3_Execute(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    struct ToriRS_RenderCommand const* cmd);

/**
 * The startup progress bar, before there is a frame to build.
 *
 * `progress` < 0 clears without a bar (the post-login loading screen). The
 * caption is drawn either way, so the text-only screen still carries its
 * sentence; pass caption NULL / caption_font_id < 0 for none. Both come from
 * App_BootBarCaption -- the font id is a SCENE font id, resolved out of the
 * scene this renderer was initialised with, so the app must have registered
 * the face before the id means anything here.
 */
void
ToriPlatformSDL2_Renderer_GL3_DrawBootBar(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    int progress,
    int caption_font_id,
    char const* caption);

struct ToriRS_PickHits const*
ToriPlatformSDL2_Renderer_GL3_PickHits(struct ToriPlatformSDL2_Renderer_GL3 const* gl3);

/**
 * Read the presented frame back off the device into `pixels`, top-down ARGB.
 *
 * `width`/`height` are the CANVAS size, not the window's: the frame fills only
 * its client-scale output rect, at the display's DPI, or a smaller scale FBO
 * when the pixel limit applies, so the readback is sampled back down onto the
 * canvas grid the rest of the client thinks in. That is what makes a GPU
 * capture the same size as a software one.
 *
 * Call it AFTER the buffer swap: without the scale FBO it reads GL_FRONT, the
 * buffer the swap moved the frame into (RuneLite's pairing). With the FBO it
 * reads the FBO, which holds the last frame until the next one draws. Returns
 * false when there is no context to read.
 *
 * This is a pipeline stall and is meant to be called rarely: the app asks for
 * it only when a capture is actually pending (App_DrawComplete), the same way
 * RuneLite's DrawManager only invokes its supplier when a listener is queued.
 */
bool
ToriPlatformSDL2_Renderer_GL3_ReadPixels(
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    int* pixels,
    int width,
    int height);

#endif

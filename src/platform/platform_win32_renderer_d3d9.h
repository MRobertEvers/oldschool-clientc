#ifndef SRC_PLATFORM_PLATFORM_WIN32_RENDERER_D3D9_H
#define SRC_PLATFORM_PLATFORM_WIN32_RENDERER_D3D9_H

#include "render/torirs_pick.h"
#include "render/torirs_render.h"

#include <stdbool.h>
#include <stdint.h>

struct ToriDraw_Scene;
struct ToriRS_Frame;
struct ToriPlatformWin32_Renderer_D3D9;

#define TORIRS_D3D9_BG 0xFF202428

#if defined(TORIRS_D3D9_RETAINED_TEST_API)
#define TORIRS_D3D9_RETAINED_GROUP_COUNT 2u

/**
 * Read-only snapshot of one CPU-side retained model group.  These values are
 * copied out of the renderer; callers never receive renderer-owned pointers.
 */
struct ToriPlatformWin32_Renderer_D3D9_RetainedGroupStats
{
    uint32_t write_cursor;
    uint32_t vertex_count;
    uint32_t vertex_capacity;
    uint32_t slot_count;
    uint32_t slot_capacity;
    uint32_t alive_slot_count;
};

/** Read-only diagnostics for the fixed-function renderer's retained state. */
struct ToriPlatformWin32_Renderer_D3D9_RetainedStats
{
    struct ToriPlatformWin32_Renderer_D3D9_RetainedGroupStats groups[TORIRS_D3D9_RETAINED_GROUP_COUNT];
    uint32_t pose_element_count;
    uint32_t pose_element_capacity;
};
#endif

struct ToriPlatformWin32_Renderer_D3D9*
ToriPlatformWin32_Renderer_D3D9_New(int width, int height);

void
ToriPlatformWin32_Renderer_D3D9_Free(struct ToriPlatformWin32_Renderer_D3D9* d3d9);

/**
 * What the client monitor reads of the renderer while the Client Settings
 * Status page is open: the adapter's description and driver version
 * (GetAdapterIdentifier, read once and kept; NULL before the device exists),
 * the bytes of the GPU storage it made from the sizes it keeps anyway -- the
 * GPU lines of its shutdown memory report -- and whether the device is lost
 * (the cooperative-level result it already tracks). Built only with
 * TORIRS_CLIENT_MONITOR.
 */
void
ToriPlatformWin32_Renderer_D3D9_MonitorInfo(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    char const** out_gpu,
    char const** out_version,
    uint64_t* out_gpu_bytes,
    bool* out_lost);

#if defined(TORIRS_D3D9_RETAINED_TEST_API)
/**
 * Attach a scene without creating a window or D3D device.  This is only for
 * CPU-only renderer tests that execute retained-resource commands; normal
 * clients must attach their scene through ToriPlatformWin32_Renderer_D3D9_Init.
 */
bool
ToriPlatformWin32_Renderer_D3D9_AttachSceneHeadlessForTest(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    struct ToriDraw_Scene* scene);

/** Copy the renderer's current CPU-retained allocation/high-water state. */
bool
ToriPlatformWin32_Renderer_D3D9_GetRetainedStats(
    struct ToriPlatformWin32_Renderer_D3D9 const* d3d9,
    struct ToriPlatformWin32_Renderer_D3D9_RetainedStats* out_stats);

/** Query a retained pose's base in the static group's VBO. */
bool
ToriPlatformWin32_Renderer_D3D9_GetPoseBase(
    struct ToriPlatformWin32_Renderer_D3D9 const* d3d9,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t* out_vertex_base);
#endif

bool
ToriPlatformWin32_Renderer_D3D9_Init(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    void* native_window,
    struct ToriDraw_Scene* scene,
    bool z_buffer_enabled);

void
ToriPlatformWin32_Renderer_D3D9_SetViewport(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    int width,
    int height);

void
ToriPlatformWin32_Renderer_D3D9_SetInterfaceScaleMode(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    int mode);

struct ClientScaleSettings;

/**
 * Where the frame lands in the game area, the render size cap, and the filter
 * that stretches a capped render onto its output rectangle.
 * @see platform/client_scale.h. Takes effect at the next frame.
 */
void
ToriPlatformWin32_Renderer_D3D9_SetClientScaling(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    struct ClientScaleSettings const* settings);

void
ToriPlatformWin32_Renderer_D3D9_SetPick(struct ToriPlatformWin32_Renderer_D3D9* d3d9, int mouse_x, int mouse_y);

/** The host's work this frame before the render, in microseconds: the
 *  after-frame bake of the static world's zones takes what the frame has left
 *  of its budget after it (core/trspk_prep.h). Told once a frame, before
 *  RenderFrame. */
void
ToriPlatformWin32_Renderer_D3D9_SetFrameElapsed(struct ToriPlatformWin32_Renderer_D3D9* d3d9, uint64_t elapsed_us);

struct ToriRS_PickHits const*
ToriPlatformWin32_Renderer_D3D9_PickHits(struct ToriPlatformWin32_Renderer_D3D9 const* d3d9);

void
ToriPlatformWin32_Renderer_D3D9_Execute(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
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
ToriPlatformWin32_Renderer_D3D9_DrawBootBar(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    int progress,
    int caption_font_id,
    char const* caption);

void
ToriPlatformWin32_Renderer_D3D9_RenderFrame(struct ToriPlatformWin32_Renderer_D3D9* d3d9, struct ToriRS_Frame* frame);

/*
 * "Direct3D 9 (Sailing OSRS)" and "Direct3D 9 (Post-TFA OSRS)": the rev-241
 * client's world pass (platform_win32_renderer_d3d9_rev241.h), each on a
 * New handle and driven only through its own Init, Execute and RenderFrame
 * (DrawBootBar, the setters and Free are the handle's). Win64 runs them
 * through vertex and pixel shaders (platform_win64_renderer_d3d9sm3_*.c); XP's
 * fixed-function pipeline gets as close as it can
 * (platform_win32_renderer_d3d9ff_*.c). The caller puts the app into
 * TORIRS_WORLD_PAINTER: the translucent pass replays the painter's order.
 */
bool
ToriPlatformWin32_Renderer_D3D9_Os235SailingInit(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    void* native_window,
    struct ToriDraw_Scene* scene);
void
ToriPlatformWin32_Renderer_D3D9_Os235SailingExecute(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    struct ToriRS_RenderCommand const* command);
void
ToriPlatformWin32_Renderer_D3D9_Os235SailingRenderFrame(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    struct ToriRS_Frame* frame);
bool
ToriPlatformWin32_Renderer_D3D9_Os241TfaInit(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    void* native_window,
    struct ToriDraw_Scene* scene);
void
ToriPlatformWin32_Renderer_D3D9_Os241TfaExecute(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    struct ToriRS_RenderCommand const* command);
void
ToriPlatformWin32_Renderer_D3D9_Os241TfaRenderFrame(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    struct ToriRS_Frame* frame);

void
ToriPlatformWin32_Renderer_D3D9_Present(struct ToriPlatformWin32_Renderer_D3D9* d3d9);

/**
 * Read the finished frame off the device into `pixels`, top-down ARGB.
 *
 * `width`/`height` are the CANVAS size, not the window's -- the back buffer is
 * the client rect and the canvas is letterboxed inside it, so the readback is
 * sampled back down onto the canvas grid, exactly as the GL lanes do
 * (ToriPlatformSDL2_Renderer_GL3_ReadPixels).
 *
 * MUST be called BEFORE ToriPlatformWin32_Renderer_D3D9_Present, the same as the GL twin: the swap
 * chain is D3DSWAPEFFECT_DISCARD, so after Present the back buffer's contents
 * are explicitly undefined.
 *
 * Returns false when there is no usable device. A pipeline stall by nature,
 * so App_DrawComplete only asks for it when a capture is actually pending.
 */
bool
ToriPlatformWin32_Renderer_D3D9_ReadPixels(
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    int* pixels,
    int width,
    int height);

#endif

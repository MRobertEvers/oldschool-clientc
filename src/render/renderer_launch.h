#ifndef SRC_RENDER_RENDERER_LAUNCH_H
#define SRC_RENDER_RENDERER_LAUNCH_H

/*
 * Which renderer a launch starts, and what it falls back to when that one
 * will not start.
 *
 * Decided before the window exists, because on Android the window is made
 * for one present for good: a Surface the CPU has drawn into can never
 * become EGL's (PlatformWindow_PresentAvailable), so a GL default decided
 * after the first surface would cost a restart on every first launch.
 *
 * LOW MEMORY MODE draws with a Soft3D renderer and with nothing else (owner,
 * 2026-12-28): a GPU's window, context and pools are what it is there to save.
 * A Soft3D flag or pick keeps its say in it; a GPU one is passed over and stays
 * where it is stored, so it is back when the mode is off.
 *
 * Precedence (owner, 2026-09-16 and 2026-12-03):
 *   1. a renderer flag (command line or manifest arg=) always wins;
 *   2. else the player's saved pick (device option 36), where the lane's
 *      window can be MADE for it (Android -- every other lane starts the
 *      lane default and moves to the pick live, MainRenderer_FollowRequest);
 *   3. else the lane's default. Owner, 2026-12-13: "the most modern depth
 *      buffer renderer appropriate for the platform" --
 *        browser          WebGL 2 z-buffer   (--webgl2-zbuffer)
 *        macOS, Linux     OpenGL 3 z-buffer  (--opengl3-zbuffer)
 *        Windows 10/11    Direct3D 9 z-buffer (--d3d9-zbuffer): the lane has
 *                         no GL; D3D9 is its only GPU API
 *        Windows XP       Soft3D, unchanged: its D3D9 is the fixed-function
 *                         pipeline on old hardware, and its profiles pin
 *                         --soft3d
 *        Android          OpenGL ES 3 z-buffer (--gles3-zbuffer; owner,
 *                         2026-12-29) where the device reports ES 3.0; the
 *                         OpenGL ES 2 painter otherwise, not moved to a depth
 *                         kind unverified
 *      and Soft3D for a headless run (SDL's dummy or offscreen driver, or a
 *      run that asks for the software present's photograph): nothing is
 *      presented there, and the headless tests and goldens are Soft3D's.
 * The default is not a pick: nothing here writes the store, and "Default" in
 * Client Settings (value 0) keeps meaning "whatever this rule says".
 *
 * A start that fails walks ToriRS_RendererLaunchFallback: ES 3 -> ES 2 ->
 * Soft3D, WebGL 2 -> WebGL 1 -> Soft3D (depth to depth), every other GPU
 * kind -> Soft3D (the default before 2026-12-13).
 * Nothing here starts, reads or prints anything.
 */

#include "render/torirs_renderer_kind.h"

#include <stdbool.h>

/** The lanes whose defaults differ. */
enum ToriRS_RendererLane
{
    /** macOS / Linux SDL2: OpenGL 3 z-buffer, the saved pick live. */
    TORIRS_RENDERER_LANE_DESKTOP = 0,
    /** The browser: WebGL 2 z-buffer, the saved pick live; the page passes a
     *  flag when its device check chose one (src/web/torirs_host.js
     *  rendererMemory). */
    TORIRS_RENDERER_LANE_WEB,
    /** Android: OpenGL ES 3 z-buffer, else the OpenGL ES 2 painter. */
    TORIRS_RENDERER_LANE_ANDROID,
    /** Windows 10/11 (PLATFORM=win64): Direct3D 9 z-buffer, the saved pick live. */
    TORIRS_RENDERER_LANE_WINDOWS,
    /** Windows XP (PLATFORM=win32): Soft3D, the saved pick live. */
    TORIRS_RENDERER_LANE_WINDOWS_XP,
};

/** What the launch knows before its window exists. */
struct ToriRS_RendererLaunchAsk
{
    enum ToriRS_RendererLane lane;
    /** The flag's kind, or -1 when the launch named no renderer. */
    int flag_kind;
    /** Device option 36 as stored: 0 is no pick, else kind + 1. */
    int saved_pick;
    /** TORIRS_RENDERER_KIND_BIT of every kind this binary built. */
    unsigned built;
    /** TORIRS_RENDERER_KIND_BIT of every kind the FIRST window can be made
     *  for when it is not the default's (PlatformWindow_PresentOnRestart):
     *  only these saved picks start at launch. */
    unsigned launchable;
    /** The device reports OpenGL ES 3.0 or later before any context exists
     *  (Android: ro.opengles.version). Read only on the Android lane. */
    bool gles3_offered;
    /** Nothing is presented to a person: SDL's dummy or offscreen video
     *  driver, or TORIRS_PRESENT_BMP (the software present's photograph).
     *  The default is then Soft3D on every lane but Android. */
    bool headless;
    /** Low memory mode is on (TORIRS_LOW_MEMORY). */
    bool low_memory;
};

/** May a launch draw with `kind` at all: every kind may, but in low memory mode
 *  only a Soft3D one. What Client Settings offers and what a switch is held to
 *  ask it too (MainRenderer_Available). */
bool
ToriRS_RendererKindAllowed(enum ToriRS_RendererKind kind, bool low_memory);

/** Where the launch's kind came from. */
enum ToriRS_RendererLaunchFrom
{
    TORIRS_RENDERER_LAUNCH_FROM_FLAG = 0,
    TORIRS_RENDERER_LAUNCH_FROM_SAVED,
    TORIRS_RENDERER_LAUNCH_FROM_DEFAULT,
    /** Low memory mode's, in place of a GPU flag, pick or default. */
    TORIRS_RENDERER_LAUNCH_FROM_LOW_MEMORY,
};

/**
 * The renderer "Default" means on this launch: the flag's when there is one,
 * else the lane's default (above). Always a built kind.
 */
enum ToriRS_RendererKind
ToriRS_RendererLaunchDefault(struct ToriRS_RendererLaunchAsk const* ask);

/**
 * The renderer the launch starts first, and (when `out_from` is not NULL)
 * why. Always a built kind.
 */
enum ToriRS_RendererKind
ToriRS_RendererLaunchPick(
    struct ToriRS_RendererLaunchAsk const* ask,
    enum ToriRS_RendererLaunchFrom* out_from);

/**
 * The next renderer to try when `failed` would not start: an OpenGL ES 3 kind
 * goes to OpenGL ES 2 and a WebGL 2 kind to WebGL 1 (the depth one to the
 * depth one) when `built` has it, every other GPU kind to Soft3D. Soft3D has no fallback: asking for one is a
 * contract violation (it starts on any machine).
 */
enum ToriRS_RendererKind
ToriRS_RendererLaunchFallback(enum ToriRS_RendererKind failed, unsigned built);

/** Is `kind` one of the Soft3D kinds? */
bool
ToriRS_RendererKindIsSoftware(enum ToriRS_RendererKind kind);

/**
 * Does `kind` draw END_3D's world overlay (the map editor's collision layers
 * as depth-tested world geometry)? The depth-buffer renderers each platform
 * starts by default -- D3D9, OpenGL 3 and WebGL 2 z-buffer -- and WebGL 1
 * z-buffer, the web's start-up fallback. Every other kind gets the 2D
 * overlay instead (App_SetRendererWorldOverlay).
 */
bool
ToriRS_RendererKindDrawsWorldOverlay(enum ToriRS_RendererKind kind);

/** Does `kind` draw the world through a depth buffer: every _DEPTH kind and
 *  every OSRS z-buffer one. The rest are painters. */
bool
ToriRS_RendererKindTestsDepth(enum ToriRS_RendererKind kind);

/** The command-line flag that asks for `kind` ("--d3d9-zbuffer"): the name a
 *  log line gives a renderer, because it is also how to ask for it again. */
char const*
ToriRS_RendererKindFlag(enum ToriRS_RendererKind kind);

#endif

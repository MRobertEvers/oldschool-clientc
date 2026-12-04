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
 * Precedence (owner, 2026-09-16 and 2026-12-03):
 *   1. a renderer flag (command line or manifest arg=) always wins;
 *   2. else the player's saved pick (device option 36), where the lane's
 *      window can be MADE for it (Android -- every other lane starts the
 *      lane default and moves to the pick live, MainRenderer_FollowRequest);
 *   3. else the lane's default: the GPU painter on Android -- OpenGL ES 3
 *      where the device reports ES 3.0, OpenGL ES 2 otherwise -- and Soft3D
 *      on every other lane.
 * The default is not a pick: nothing here writes the store, and "Default" in
 * Client Settings (value 0) keeps meaning "whatever this rule says".
 *
 * A start that fails walks ToriRS_RendererLaunchFallback: ES 3 -> ES 2 ->
 * Soft3D. Nothing here starts, reads or prints anything.
 */

#include "render/torirs_renderer_kind.h"

#include <stdbool.h>

/** The lanes whose defaults differ. */
enum ToriRS_RendererLane
{
    /** macOS / Linux SDL2 and the Windows lanes: Soft3D, the saved pick live. */
    TORIRS_RENDERER_LANE_DESKTOP = 0,
    /** The browser: Soft3D, the saved pick live; the page passes a flag when
     *  its device check chose one (src/web/torirs_host.js rendererMemory). */
    TORIRS_RENDERER_LANE_WEB,
    /** Android: the GPU painter. */
    TORIRS_RENDERER_LANE_ANDROID,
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
};

/** Where the launch's kind came from. */
enum ToriRS_RendererLaunchFrom
{
    TORIRS_RENDERER_LAUNCH_FROM_FLAG = 0,
    TORIRS_RENDERER_LAUNCH_FROM_SAVED,
    TORIRS_RENDERER_LAUNCH_FROM_DEFAULT,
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
 * goes to OpenGL ES 2 (the depth one to the depth one) when `built` has it,
 * every other GPU kind to Soft3D. Soft3D has no fallback: asking for one is a
 * contract violation (it starts on any machine).
 */
enum ToriRS_RendererKind
ToriRS_RendererLaunchFallback(enum ToriRS_RendererKind failed, unsigned built);

/** Is `kind` one of the Soft3D kinds? */
bool
ToriRS_RendererKindIsSoftware(enum ToriRS_RendererKind kind);

#endif

#ifndef SRC_PLATFORM_PLATFORM_RENDERER_SOFT3D_CHECK_H
#define SRC_PLATFORM_PLATFORM_RENDERER_SOFT3D_CHECK_H

/*
 * Which software renderer is the fastest on this machine?
 *
 * A small village, made here from a fixed seed, is drawn through Soft3D itself in
 * each of its modes, turn about, and the median frame of each is the answer. It is
 * the renderer the client runs, not a model of it, so whatever Soft3D does for the
 * machine it is on (its instruction set, its kernels) is in the times.
 * The village holds the kinds of face a town in the game does: gouraud ground and
 * trees, flat and textured walls, people with sorted, prioritised faces, leaves with
 * holes and a little that is translucent.
 *
 * One thread draws. A client may draw the painter's world with help and the z-buffers
 * never do, so the painter can only be better in the game than it is here.
 *
 * Not in the times: ordering the world, which the painter and the RS z-buffer need
 * and the plain z-buffer does not. It is about a twentieth of a painter's frame, and
 * less than CheckBest's margin.
 *
 * Needs no game data, no window and no client: the launchers ask before there is one.
 */

#include "render/torirs_renderer_kind.h"

#include <stdint.h>

#define TORIPLATFORM_SOFT3D_CHECK_KINDS 3

struct ToriPlatform_Soft3D_CheckTime
{
    enum ToriRS_RendererKind kind;
    /** The median frame. */
    int frame_us;
};

struct ToriPlatform_Soft3D_CheckResult
{
    struct ToriPlatform_Soft3D_CheckTime times[TORIPLATFORM_SOFT3D_CHECK_KINDS];
    /** The modes this build has: the RS z-buffer is for XRGB8888 alone. */
    int count;
    enum ToriRS_RendererKind best;
};

/**
 * Time every software renderer over a `width` by `height` picture for about
 * `budget_ms` in all; a slow machine takes longer, because each draws a few frames
 * whatever they cost. `clock_us` is a steady clock. Blocks. Not beside a running
 * client: it would time the client too.
 */
void
ToriPlatform_Soft3D_Check(
    int width,
    int height,
    int budget_ms,
    uint64_t (*clock_us)(void),
    struct ToriPlatform_Soft3D_CheckResult* out);

/**
 * The one to run: the painter, unless another is faster by more than a tenth. A
 * smaller lead is within what a warm or busy machine does to a time, and the painter
 * is the mode the game was drawn for. `times` must hold the painter.
 */
enum ToriRS_RendererKind
ToriPlatform_Soft3D_CheckBest(
    struct ToriPlatform_Soft3D_CheckTime const* times,
    int count);

/** One frame of the village in one mode, to look at. */
void
ToriPlatform_Soft3D_CheckDraw(
    enum ToriRS_RendererKind kind,
    int* pixels,
    int width,
    int height);

#endif

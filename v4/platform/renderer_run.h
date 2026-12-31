#ifndef V4_PLATFORM_RENDERER_RUN_H
#define V4_PLATFORM_RENDERER_RUN_H

/*
 * THE RENDERER THAT RUNS. Which one that is, is decided here and nowhere else: at the start by v3's
 * rule (render/renderer_launch.h: the command line, else his saved choice, else the system's own
 * with a depth buffer); after that by the player.
 *
 * One that does not start ends nothing: the software renderer draws the same picture on any
 * machine. Each such step is said on one line.
 */
#include "platform/renderer.h"

#include <stdbool.h>

struct PlatformConfig;

struct RendererRun
{
    struct PlatformWindow* window;
    struct Renderer const* renderer; /* NULL: none runs */
    void* self;                      /* its own */
    struct SceneRenderer told;       /* its table, with `self` in it: GameHost.renderer */
    struct Renderer const* usual;    /* "Default" in the settings */
    bool named;                      /* on the command line: a saved choice is not followed */
    bool gives_up; /* it has failed, and is changed for the software renderer at the next switch */
    int refused; /* the choice that could not be had. It is not tried again until there is another.
                    0: none */
};

/* Opens `window` too. False: there is no picture on this machine at all. */
bool
RendererRun_Open(
    struct RendererRun* run,
    struct PlatformWindow* window,
    struct PlatformConfig const* config);
void
RendererRun_Close(struct RendererRun* run); /* nothing runs: fine */

/* Between two frames: the player's choice (device option 36: 0, the usual one; else v3's
 * ToriRS_RendererKind + 1; -1, none yet), and one that has lost its GPU is started anew. True:
 * another one runs now, which knows nothing of the scene yet. */
bool
RendererRun_Switch(
    struct RendererRun* run,
    int choice,
    int width,
    int height);
/* The one that runs has failed, though it may not know: the software renderer takes its place at
 * the next RendererRun_Switch, as if the choice could not be had. */
void
RendererRun_GiveUp(struct RendererRun* run);
/* What the game has to know of it. */
void
RendererRun_FillFeatures(
    struct RendererRun const* run,
    struct RendererFeatures* out);

/* NULL: this system has none of that name. */
struct Renderer const*
Renderer_Find(char const* name);

#endif

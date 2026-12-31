#ifndef V4_PLATFORM_RENDERER_RUN_H
#define V4_PLATFORM_RENDERER_RUN_H

/*
 * THE RENDERER THAT RUNS. Which one that is, is decided here and nowhere else: at the start by v3's
 * rule (render/renderer_launch.h: the command line, else his saved choice, else the system's own
 * with a depth buffer); after that by the player.
 *
 * In low memory mode only the software one may draw, by the same rule: a window for OpenGL and its
 * context alone are what the mode is there to save. The player's choice stays in his settings, and
 * is followed again without it.
 *
 * One that does not start ends nothing: the software renderer draws the same picture on any
 * machine. Each such step is said on one line.
 */
#include "platform/renderer.h"

#include <stdbool.h>

struct IoQueue;
struct PlatformConfig;

struct RendererRun
{
    struct PlatformWindow* window;
    struct Renderer const* renderer; /* NULL: none runs */
    void* self;                      /* its own */
    struct SceneCommands* commands;  /* GameHost.renderer_commands: Scene writes, this reads */
    uint32_t begin; /* the last SCENE_BEGIN that it has read. 0: none yet, so whatever comes before
                       one is not for it */
    struct Renderer const* usual; /* "Default" in the settings */
    bool named;                   /* on the command line: a saved choice is not followed */
    bool low_memory;              /* PlatformConfig */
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

/* Hands all of Scene's commands to the renderer. Each time that the platform has its turn, before
 * uploads and before a picture, and also when nothing is drawn. */
void
RendererRun_ReadCommands(struct RendererRun* run);
/* False: it knows nothing of the scene yet. Until then only a loading picture can be drawn. */
bool
RendererRun_KnowsScene(struct RendererRun const* run);
/* Does the uploads that are in the queue. */
void
RendererRun_DoUploads(
    struct RendererRun* run,
    struct IoQueue* io);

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

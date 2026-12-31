#ifndef V4_GAME_GAME_CORE_H
#define V4_GAME_GAME_CORE_H

/*
 * GameCore owns the scheduler, the main strand and every module, and is the only one that sees more
 * than one of them.
 *
 * THE MAIN LOOP of the client, once a frame:
 *
 *     while( GameCore_Step(core, io, began, next_frame) )
 *         PlatformX_PumpIO(px, io);
 *     PlatformX_Present(px, GameCore_Picture(core));
 *     ... Tasks, up to the next frame ...
 *     PlatformX_WaitUntil(px, next_frame);
 *
 * IO is asked for in the queue `io` (scheduler/io_queue.h) and in no other way. The game calls
 * nobody for it and waits for nothing: when it wants something now it returns, the platform does
 * what it can, and the game goes on where it was. In a browser this is one callback, and what is
 * not here by then is in a later frame.
 *
 * Around it:
 *
 *     PlatformX_CollectInput       before: input and bytes onto GameCore_CommandBus
 *     GameCore_EndFrame            after the picture. From here on each Task that can go on has its
 *                                  turn, even if that makes the frame longer
 *     GameCore_RunUntilDeadline    those Tasks, in the same shape as GameCore_Step; and again after
 *                                  each short sleep, while Tasks wait (GameCore_WhyTasksStopped)
 *     GameCore_StepLongFrame       when a frame is longer than 20 ms: each time that a step is due
 *                                  before the next picture (after PlatformX_WaitForStep)
 *     GameCore_SaveLastChanges          at the end, and Tasks until GameCore_HasSaved
 *
 * next_frame = began + GameCore_FrameDurationUs(core).
 */

#include "scheduler/io_queue.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

struct Digest;
struct GameConfig;
struct GameCore;
struct GameHost;
struct Picture;
struct PlatformFeatures;
struct PluginWindowContent;
struct ToriRS_CmdBus;
struct ToriRS_Network;

struct GameCore*
GameCore_New(
    struct GameConfig const* config,
    struct GameHost const* host);
/* What the player has set last and is not written yet is given to Tasks that write it: at the end,
 * where the main loop runs Tasks until GameCore_HasSaved, or gives up; and whenever the client may
 * be gone in the next moment, as when a page of a browser is hidden. It goes on as before. */
void
GameCore_SaveLastChanges(struct GameCore* core);
bool
GameCore_HasSaved(struct GameCore const* core);
void
GameCore_Free(struct GameCore* core); /* NULL is fine */

/* A fact of the platform is another one now (platform_features.h; at the start GameHost has them).
 * Whom it concerns is told here. */
void
GameCore_SetFeatures(
    struct GameCore* core,
    struct PlatformFeatures const* features);

/* What this process holds now, for who shows it. */
void
GameCore_SetMemoryUsed(
    struct GameCore* core,
    uint64_t bytes);

struct ToriRS_CmdBus*
GameCore_CommandBus(struct GameCore* core);
/* For PlatformX_CollectInput: what is to be sent, and the client's cycle, by which a recording
 * plays. */
struct ToriRS_Network*
GameCore_Network(struct GameCore* core);
uint64_t
GameCore_Cycle(struct GameCore const* core);
/* True: there is something new in the queue that is wanted for this picture: pump, and call it
 * again at once with the same times. It asks once for each request, so the loop ends. False: the
 * picture is made, with what has come. `io`: always the same one. */
bool
GameCore_Step(
    struct GameCore* core,
    struct IoQueue* io,
    uint64_t began_us,
    uint64_t next_frame_us);
/* What the last GameCore_Step painted; NULL: nothing that is seen has changed, the last picture
 * stands. */
struct Picture const*
GameCore_Picture(struct GameCore const* core);
/* The renderer has drawn it. */
void
GameCore_EndFrame(
    struct GameCore* core,
    uint64_t next_frame_us);
/* Takes what is done, and runs Tasks up to the deadline. A piece of work cannot be interrupted: so
 * one begins only if it will be over by then, by what its kind has cost so far. True: pump, and
 * call it again. */
bool
GameCore_RunUntilDeadline(
    struct GameCore* core,
    struct IoQueue* io,
    uint64_t deadline_us);
/* Why the last run of Tasks has stopped, for whoever decides when to call again.
 * TASKS_WAIT_OUTSIDE: for the disk, the network or the background thread; with some time left,
 * sleep a little, pump, and run Tasks again. */
enum TasksReturn
GameCore_WhyTasksStopped(struct GameCore const* core);
/* A packet waits for no picture: under a cap, or in a slower tier, the game's steps are done when
 * they are due, with what the server has sent until then. Nothing is painted. */
void
GameCore_StepLongFrame(
    struct GameCore* core,
    uint64_t at_us);
uint64_t
GameCore_NextStepUs(struct GameCore const* core); /* UINT64_MAX: with the next picture */
/* True: the on-screen keyboard is to come up, or to go away. */
bool
GameCore_TakeKeyboardRequest(
    struct GameCore* core,
    bool* shown);
/* A page of the web that a script or the server wants shown in this machine's browser: once a
 * frame, after the picture. NULL: none. */
char const*
GameCore_TakePageToOpen(struct GameCore* core);
/* What is in the window of the plugins beside the game (pluginpage/plugin_window.h): once a frame,
 * after GameCore_Step; good until the next. NULL: this run has none. What is done in it comes over
 * the command bus. */
struct PluginWindowContent const*
GameCore_GetPluginWindowContent(struct GameCore* core);
/* A place of the picture is not the world's: something of the interface is over it. */
bool
GameCore_IsPointOnInterface(
    struct GameCore* core,
    int x,
    int y);
/* The app was away, or the machine slept, for so long. */
void
GameCore_HandleSleep(
    struct GameCore* core,
    uint64_t ms);
/* The renderer is another one now (after GameCore_SetFeatures), or has lost all that was on its
 * GPU: it is told everything again, in pieces. */
void
GameCore_ResendToRenderer(struct GameCore* core);
/* The player's choice: 0, the usual one; else its kind + 1 (enum ToriRS_RendererKind); -1: his
 * settings are not read yet, or there is none to choose. */
int
GameCore_ChosenRenderer(struct GameCore const* core);
/* What it is doing, in a line, for whoever looks for the reason of its death. Nobody's name. */
void
GameCore_WriteStatus(
    struct GameCore const* core,
    char* to,
    size_t size);
/* By the frame tier, and never more a second than the player wants. */
uint32_t
GameCore_FrameDurationUs(struct GameCore const* core);

/* Test equipment (compare/digest.h), for a run that was asked for it. */
int
GameCore_ServerTickCount(struct GameCore const* core); /* ended so far */
struct Digest
GameCore_TakeDigest(
    struct GameCore const* core,
    FILE* dump); /* `dump` NULL: none */
void
GameCore_PrintDigest(
    struct GameCore const* core,
    FILE* dump); /* `dump` NULL: none */

#endif

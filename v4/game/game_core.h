#ifndef V4_GAME_GAME_CORE_H
#define V4_GAME_GAME_CORE_H

/*
 * GameCore owns the scheduler, the main strand and every module, and is the only one that sees more
 * than one of them. The platform calls it so, once a frame:
 *
 *     PlatformX_CollectInput                   input and bytes onto GameCore_CommandBus
 *     GameCore_Step(began, next_frame)    the game, a short slice of Tasks, and Paint
 *     PlatformX_Present                   the renderer walks the CommandList of GameCore_Picture
 *     GameCore_EndFrame(next_frame)       Tasks, up to the next frame; each that can go on has its
 *                                         turn, even if that makes the frame longer
 *     GameCore_RunUntilDeadline           again after each short sleep, while the disk, the network
 *                                         or the background thread works for a Task
 *     GameCore_StepLongFrame        when a frame is longer than 20 ms: each time that a step
 *                                         is due before the next picture (after
 *                                         PlatformX_WaitForStep)
 *
 * next_frame = began + GameCore_FrameDurationUs(core).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

struct GameConfig;
struct GameCore;
struct GameHost;
struct Picture;
struct PlatformFeatures;
struct ToriRS_CmdBus;
struct ToriRS_Network;

struct GameCore*
GameCore_New(
    struct GameConfig const* config,
    struct GameHost const* host);
void
GameCore_Free(struct GameCore* core); /* NULL is fine */

/* A fact of the platform is another one now (platform_features.h; at the start GameHost has them).
 * Whom it concerns is told here. */
void
GameCore_SetFeatures(
    struct GameCore* core,
    struct PlatformFeatures const* features);

struct ToriRS_CmdBus*
GameCore_CommandBus(struct GameCore* core);
/* For PlatformX_CollectInput: what is to be sent, and the client's cycle, by which a recording
 * plays. */
struct ToriRS_Network*
GameCore_Network(struct GameCore* core);
uint64_t
GameCore_Cycle(struct GameCore const* core);
void
GameCore_Step(
    struct GameCore* core,
    uint64_t began_us,
    uint64_t next_frame_us);
/* What the last GameCore_Step painted; NULL: nothing that is seen has changed, the last picture
 * stands. */
struct Picture const*
GameCore_Picture(struct GameCore const* core);
void
GameCore_EndFrame(
    struct GameCore* core,
    uint64_t next_frame_us);
/* Takes what the disk or the background thread has finished, and runs Tasks up to the deadline. A
 * piece of work cannot be interrupted: so one begins only if it will be over by then, by what its
 * kind has cost so far. True: somebody still works for a Task, so sleep a little and call again. */
bool
GameCore_RunUntilDeadline(
    struct GameCore* core,
    uint64_t deadline_us);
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
/* GameHost.renderer is another one now, or has lost all that was sent to it: it is told everything
 * again, in pieces. */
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
void
GameCore_PrintDigest(
    struct GameCore const* core,
    FILE* dump); /* `dump` NULL: none */

#endif

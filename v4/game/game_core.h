#ifndef V4_GAME_GAME_CORE_H
#define V4_GAME_GAME_CORE_H

/*
 * GameCore owns the scheduler, the main strand and every module, and is the only one that sees more
 * than one of them. The platform calls it so, once a frame:
 *
 *     PlatformX_Collect(...)                      input and bytes onto GameCore_Bus
 *     GameCore_Turn(core, began, next_frame)      the game, a small slice, and Paint
 *     PlatformX_Present(..., GameCore_Picture)    the renderer walks the CommandList
 *     GameCore_Drawn(core, next_frame)            Tasks, up to the next frame
 *     GameCore_GoesOn(core, next_frame)           again, after each nap, while somebody else works
 *     PlatformX_CollectWire, GameCore_Between     when a frame is longer than 20 ms, each time that
 *                                                 a step is due before the next picture
 *
 * next_frame = began + GameCore_FrameUs(core).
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
GameCore_Bus(struct GameCore* core);
/* For PlatformX_Collect: what is to be sent, and the client's cycle, by which a recording plays. */
struct ToriRS_Network*
GameCore_Network(struct GameCore* core);
uint64_t
GameCore_Cycle(struct GameCore const* core);
void
GameCore_Turn(
    struct GameCore* core,
    uint64_t began_us,
    uint64_t next_frame_us);
/* What the last Turn painted; NULL: nothing that is seen has changed, the last picture stands. */
struct Picture const*
GameCore_Picture(struct GameCore const* core);
void
GameCore_Drawn(
    struct GameCore* core,
    uint64_t next_frame_us);
/* What the disk or the background thread has finished since is taken, and the Tasks go on with it.
 * True: something is still out, so another nap is worth it. */
bool
GameCore_GoesOn(
    struct GameCore* core,
    uint64_t next_frame_us);
/* A packet waits for no picture: under a cap, or in a slower tier, the game's steps are done when
 * they are due, with what the server has sent until then. Nothing is painted. */
void
GameCore_Between(
    struct GameCore* core,
    uint64_t at_us);
uint64_t
GameCore_NextStepUs(struct GameCore const* core); /* UINT64_MAX: with the next picture */
/* True: the on-screen keyboard is to come up, or to go away. */
bool
GameCore_TakeKeyboard(
    struct GameCore* core,
    bool* shown);
/* A place of the picture is not the world's: something of the interface is over it. */
bool
GameCore_InterfaceOwns(
    struct GameCore* core,
    int x,
    int y);
/* The app was away, or the machine slept, for so long. */
void
GameCore_Slept(
    struct GameCore* core,
    uint64_t ms);
/* GameHost.renderer is another one now, or has lost all that was sent to it: it is told everything
 * again, in pieces. */
void
GameCore_TellRendererAgain(struct GameCore* core);
/* The player's choice: 0, the usual one; else its kind + 1 (enum ToriRS_RendererKind); -1: his
 * settings are not read yet, or there is none to choose. */
int
GameCore_WantedRenderer(struct GameCore const* core);
/* What it is doing, in a line, for whoever looks for the reason of its death. Nobody's name. */
void
GameCore_Describe(
    struct GameCore const* core,
    char* to,
    size_t size);
/* By the frame tier, and never more a second than the player wants. */
uint32_t
GameCore_FrameUs(struct GameCore const* core);

/* Test equipment (compare/digest.h), for a run that was asked for it. */
int
GameCore_ServerTicks(struct GameCore const* core); /* ended so far */
void
GameCore_PrintDigest(
    struct GameCore const* core,
    FILE* dump); /* `dump` NULL: none */

#endif

#ifndef V4_PLATFORM_PLATFORM_X_H
#define V4_PLATFORM_PLATFORM_X_H

/*
 * The desktop: the window, its input, the clock, this machine's files, the wire and the renderer.
 * main.c calls it, once a frame, in the order below. It knows nothing of the game but what it is
 * handed: a command bus, a network's rings, a picture.
 */
#include <stdbool.h>
#include <stdint.h>

struct GameHost;
struct Picture;
struct PlatformConfig;
struct PlatformFeatures;
struct PlatformX;
struct ToriRS_CmdBus;
struct ToriRS_Network;

/* NULL: no cache, no window, no renderer; it has said which. `config` outlives it. */
struct PlatformX*
PlatformX_Open(struct PlatformConfig const* config);
/* After the game is gone, which calls the host to its end. */
void
PlatformX_Close(struct PlatformX* px); /* NULL is fine */
struct GameHost const*
PlatformX_Host(struct PlatformX const* px);

/* Once a frame: what it is now, when that is not what the game was told last; else NULL. For
 * GameCore_SetFeatures. */
struct PlatformFeatures const*
PlatformX_NewFeatures(struct PlatformX* px);

/* False: the window was closed, the frames asked for are done, or the recording is. */
bool
PlatformX_Running(struct PlatformX const* px);

/* Between two frames: the renderer that the player wants (GameCore_WantedRenderer). True: another
 * one runs from here on, and has to be told everything: GameCore_TellRendererAgain. */
bool
PlatformX_FollowRenderer(
    struct PlatformX* px,
    int choice);

/* Input and what came over the wire go onto the bus; reads that landed, into their items; what
 * the client has to send, out. `network` NULL: the game has no session, and nothing is sent or
 * received. `cycle`: the client's, which a replay plays by. Returns when the frame began. */
uint64_t
PlatformX_Collect(
    struct PlatformX* px,
    struct ToriRS_CmdBus* bus,
    struct ToriRS_Network* network,
    uint64_t cycle);

/* NULL: the last picture stands. */
void
PlatformX_Present(
    struct PlatformX* px,
    struct Picture const* picture);

/* What is asked at a point of the picture before a finger there turns the camera. */
void
PlatformX_SetOwner(
    struct PlatformX* px,
    int (*owns)(
        void* user,
        int x,
        int y),
    void* user);
void
PlatformX_ShowKeyboard(
    struct PlatformX* px,
    bool shown);
/* Of a phone, since it was last asked: how long the app was away, or slept; and whether the glass,
 * which goes with that, is back and the renderer has to be told everything again. */
uint64_t
PlatformX_Slept(struct PlatformX* px);
bool
PlatformX_CameBack(struct PlatformX* px);

/* From here on no wait, and few pictures: the clock jumps to the next frame. To begin late in a
 * recording. */
void
PlatformX_Hurry(
    struct PlatformX* px,
    bool hurries);

/* A millisecond, and what was read in it lands. False: the next frame is too near. In a hurry too:
 * whoever is waited for has the machine's time, and is not skipped over. */
bool
PlatformX_Nap(
    struct PlatformX* px,
    uint64_t when_us);

/* Sleeps until then, if that is before the next picture's time by more than a moment; and what the
 * server has sent until then is on the bus. False: it is not, or this run hurries. For the steps
 * that are due before the next picture. */
bool
PlatformX_CollectWire(
    struct PlatformX* px,
    struct ToriRS_CmdBus* bus,
    struct ToriRS_Network* network,
    uint64_t cycle,
    uint64_t when_us,
    uint64_t next_us);

/* Not in a frame-locked run, which goes straight on. */
void
PlatformX_WaitUntil(
    struct PlatformX* px,
    uint64_t when_us);

#endif

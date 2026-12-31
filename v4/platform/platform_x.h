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
struct IoQueue;
struct Picture;
struct PlatformConfig;
struct PlatformFeatures;
struct PlatformX;
struct PluginWindowContent;
struct ToriRS_CmdBus;
struct ToriRS_Network;

/* NULL: no cache, no window, no renderer; it has said which. `config` outlives it. */
struct PlatformX*
PlatformX_Open(struct PlatformConfig const* config);
/* The renderer and the sound device end: before the game is gone, for they read what is Scene's. */
void
PlatformX_EndOutput(struct PlatformX* px);
/* After the game is gone, which has the host to its end. */
void
PlatformX_Close(struct PlatformX* px); /* NULL is fine */
struct GameHost const*
PlatformX_GetHost(struct PlatformX const* px);

/* Once a frame: what it is now, when that is not what the game was told last; else NULL. For
 * GameCore_SetFeatures. */
struct PlatformFeatures const*
PlatformX_TakeChangedFeatures(struct PlatformX* px);

/* False: the window was closed, the frames asked for are done, or the recording is. */
bool
PlatformX_IsRunning(struct PlatformX const* px);

/* Between two frames: the renderer that the player wants (GameCore_ChosenRenderer). True: another
 * one runs from here on, and has to be told everything: GameCore_ResendToRenderer. */
bool
PlatformX_SwitchRenderer(
    struct PlatformX* px,
    int choice);

/* The renderer that runs has failed: from the next frame on the software renderer draws, until the
 * player chooses another. */
void
PlatformX_GiveUpRenderer(struct PlatformX* px);

/* The clock of its deadlines. */
uint64_t
PlatformX_NowUs(struct PlatformX const* px);

/* Does what is in the queue (scheduler/io_queue.h), as far as it can now, and returns: the files,
 * and what goes onto the GPU. Before that, PlatformX_ReadCommands. */
void
PlatformX_PumpIO(
    struct PlatformX* px,
    struct IoQueue* io);

/* Input and what came over the wire go onto the bus; what the client has to send, out. `network`
 * NULL: the game has no session, and nothing is sent or received. `cycle`: the client's, which a
 * replay plays by. Returns when the frame began. */
uint64_t
PlatformX_CollectInput(
    struct PlatformX* px,
    struct ToriRS_CmdBus* bus,
    struct ToriRS_Network* network,
    uint64_t cycle);

/* What the game has written for the renderer and the mixer (scene/commands.h): after each of its
 * steps. PlatformX_PumpIO and PlatformX_Present do it too. */
void
PlatformX_ReadCommands(struct PlatformX* px);
/* What is shown now. False: there is nothing to read. */
bool
PlatformX_ReadPicture(
    struct PlatformX const* px,
    int* pixels,
    int width,
    int height);

/* NULL: the last picture stands. */
void
PlatformX_Present(
    struct PlatformX* px,
    struct Picture const* picture);

/* What is asked at a point of the picture before a finger there turns the camera. */
void
PlatformX_SetTouchHitTest(
    struct PlatformX* px,
    int (*is_on_interface)(
        void* user,
        int x,
        int y),
    void* user);
/* After the picture: what is new in the window of the plugins (GameCore_GetPluginWindowContent).
 * What is done in it goes onto the bus with the other input. */
void
PlatformX_DrawPluginWindow(
    struct PlatformX* px,
    struct PluginWindowContent const* shown);
/* In this machine's browser. */
void
PlatformX_OpenPage(
    struct PlatformX* px,
    char const* url);
/* Bytes, by this process. 0: it is not known. */
uint64_t
PlatformX_MemoryUsed(void);
void
PlatformX_ShowKeyboard(
    struct PlatformX* px,
    bool shown);
/* Of a phone, since it was last asked: how long the app was away, or slept; and whether the glass,
 * which goes with that, is back and the renderer has to be told everything again. */
uint64_t
PlatformX_TakeSleptMs(struct PlatformX* px);
bool
PlatformX_TakeResumed(struct PlatformX* px);

/* From here on no wait, and few pictures: the clock jumps to the next frame. To begin late in a
 * recording. */
void
PlatformX_SetFastForward(
    struct PlatformX* px,
    bool hurries);

/* A millisecond, and then PlatformX_PumpIO: what has come in it is an answer. False: the next frame
 * is too near, or this run has no clock. In a hurry too: whoever is waited for has the machine's
 * time, and is not skipped over. */
bool
PlatformX_SleepBriefly(
    struct PlatformX* px,
    struct IoQueue* io,
    uint64_t when_us);

/* Sleeps until then, if that is before the next picture's time by more than a moment; and what the
 * server has sent until then is on the bus. False: it is not, or this run hurries. For the steps
 * that are due before the next picture. */
bool
PlatformX_WaitForStep(
    struct PlatformX* px,
    struct ToriRS_CmdBus* bus,
    struct ToriRS_Network* network,
    uint64_t cycle,
    uint64_t when_us,
    uint64_t next_us);

/* Its work is over, and the next one is to begin then. */
void
PlatformX_EndFrame(
    struct PlatformX* px,
    uint64_t next_us);
/* That, and sleep. Not in a frame-locked run, which goes straight on. */
void
PlatformX_WaitUntil(
    struct PlatformX* px,
    uint64_t when_us);

#endif

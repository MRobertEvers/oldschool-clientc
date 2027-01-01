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
struct PlatformWindow;
struct PlatformX;
struct PluginWindowContent;
struct StatusReport;
struct ToriRS_CmdBus;
struct ToriRS_Network;

/* NULL: no cache, no window, no renderer; it has said which. `config` outlives it. */
struct PlatformX*
PlatformX_Open(struct PlatformConfig const* config);
/* Before the game is freed: renderer and sound device read what belongs to Scene. */
void
PlatformX_StopRendererAndSound(struct PlatformX* px);
/* After the game was freed, which uses the host until then. */
void
PlatformX_Close(struct PlatformX* px); /* NULL is fine */
struct GameHost const*
PlatformX_GetHost(struct PlatformX const* px);

/* Once a frame: the platform's features if they have changed since the last call, for
 * GameCore_SetFeatures; else NULL. */
struct PlatformFeatures const*
PlatformX_TakeChangedFeatures(struct PlatformX* px);

/* False: the window was closed, all requested frames are done, or the recording has ended. */
bool
PlatformX_IsRunning(struct PlatformX const* px);

/* Between two frames: the renderer that the player has chosen (GameCore_GetRendererChoice), or a
 * new start of one that lost its GPU. True: another one runs, and GameCore_ResendToRenderer has to
 * follow. */
bool
PlatformX_SwitchRenderer(
    struct PlatformX* px,
    int choice);

/* From the next frame on the software renderer draws, until the player chooses another. */
void
PlatformX_MarkRendererFailed(struct PlatformX* px);

/* The clock of all its deadlines. */
uint64_t
PlatformX_NowUs(struct PlatformX const* px);

/* Does what is in the queue (scheduler/io_queue.h) as far as it can without waiting: files,
 * network, uploads to the GPU. Runs PlatformX_ReadCommands first. */
void
PlatformX_PumpIO(
    struct PlatformX* px,
    struct IoQueue* io);

/* Puts input and received bytes onto the bus, and sends what the client has to send. `network`
 * NULL: the game has no session. `cycle`: the client's, for a replay. Returns when the frame
 * began. */
uint64_t
PlatformX_CollectInput(
    struct PlatformX* px,
    struct ToriRS_CmdBus* bus,
    struct ToriRS_Network* network,
    uint64_t cycle);

/* Passes what the game has written for the renderer and the mixer (scene/commands.h) to them.
 * After each step; PlatformX_PumpIO and PlatformX_PresentPicture do it too. */
void
PlatformX_ReadCommands(struct PlatformX* px);
/* The pixels of the last picture. False: there is nothing to read. */
bool
PlatformX_ReadPicture(
    struct PlatformX const* px,
    int* pixels,
    int width,
    int height);

/* That, as a PNG. False: there is nothing to read, or the file cannot be written. */
bool
PlatformX_SaveScreenshot(
    struct PlatformX const* px,
    char const* path,
    int* width,
    int* height);
/* For who has a use for v3's window itself (platform/agent_port.h). */
struct PlatformWindow*
PlatformX_GetWindow(struct PlatformX const* px);

/* Where the last picture is in the window, in the window's points. False: none was drawn yet. */
bool
PlatformX_GetPictureRect(
    struct PlatformX const* px,
    int* x,
    int* y,
    int* width,
    int* height);

/* Draws the picture. NULL: the last one stays on the screen. */
void
PlatformX_PresentPicture(
    struct PlatformX* px,
    struct Picture const* picture);

/* Asked at each touch: a finger on the interface does not turn the camera. */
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
/* Opens the address in the system's browser. A hidden or frame-locked run only logs it. */
void
PlatformX_OpenPage(
    struct PlatformX* px,
    char const* url);
/* Once a frame, after the picture: `is_shown` while the page "Status" is open. Then this frame's
 * times are noted, and what is returned can be measured with (platform/status_report.h). Else
 * NULL, and nothing of it is kept. */
struct StatusReport*
PlatformX_RecordStatus(
    struct PlatformX* px,
    bool is_shown);
/* Bytes that this process uses. 0: unknown. */
uint64_t
PlatformX_MeasureMemory(void);
void
PlatformX_ShowKeyboard(
    struct PlatformX* px,
    bool shown);
/* How long the computer slept, or the app was in the background, since the last call. */
uint64_t
PlatformX_TakeSleptMs(struct PlatformX* px);

/* True once after the renderer has missed commands (the app's window came back) or its GPU has lost
 * the world (a resized window of Direct3D): GameCore_ResendToRenderer has to follow. */
bool
PlatformX_TakeNeedsResend(struct PlatformX* px);

/* Without waiting and with few pictures: the clock jumps from frame to frame. To start late in a
 * recording. */
void
PlatformX_SetFastForward(
    struct PlatformX* px,
    bool hurries);

/* Sleeps 1 ms, then PlatformX_PumpIO: used while Tasks wait only for IO. False: the next frame
 * is too near, or the run is frame-locked. Also in fast forward, where the IO still needs real
 * time. */
bool
PlatformX_SleepAndPump(
    struct PlatformX* px,
    struct IoQueue* io,
    uint64_t when_us);

/* Sleeps until a game step is due that lies before the next frame, and puts what the server has
 * sent onto the bus. False: none is, or the run is in fast forward. */
bool
PlatformX_WaitForStep(
    struct PlatformX* px,
    struct ToriRS_CmdBus* bus,
    struct ToriRS_Network* network,
    uint64_t cycle,
    uint64_t when_us,
    uint64_t next_us);

/* The frame's work is over; the next one begins at `next_us`. Reports, telemetry, sound. */
void
PlatformX_FinishFrame(
    struct PlatformX* px,
    uint64_t next_us);
/* PlatformX_FinishFrame, then sleeps until `when_us`. A frame-locked run does not sleep. */
void
PlatformX_WaitUntil(
    struct PlatformX* px,
    uint64_t when_us);

#endif

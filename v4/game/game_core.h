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
 *     PlatformX_PresentPicture(px, GameCore_GetPicture(core));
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
 *                                  each short sleep, while Tasks wait (GameCore_GetTasksStopReason)
 *     GameCore_RunStepsBetweenFrames       when a frame is longer than 20 ms: each time that a step
 *                                          is due
 *                                  before the next picture (after PlatformX_WaitForStep)
 *     GameCore_SaveLastChanges          at the end, and Tasks until GameCore_IsEverythingSaved
 *
 * next_frame = began + GameCore_FrameDurationUs(core).
 */

#include "scheduler/io_queue.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

struct Digest;
struct FrameHistory;
struct GameConfig;
struct GameCore;
struct GameHost;
struct Picture;
struct PlatformCredentialForm;
struct PlatformFeatures;
struct PluginWindowContent;
struct ToriRS_ClientMonitor;
struct SessionToKeep;
struct ToriRS_CmdBus;
struct ToriRS_Network;

struct GameCore*
GameCore_New(
    struct GameConfig const* config,
    struct GameHost const* host);
/* Starts to write everything the player has changed: at the end of the client, where the main
 * loop then runs Tasks until GameCore_IsEverythingSaved; and whenever the client may end at any
 * moment, as when a browser's page is hidden. */
void
GameCore_SaveLastChanges(struct GameCore* core);

/* No file of the player is being written. */
bool
GameCore_IsEverythingSaved(struct GameCore const* core);
void
GameCore_Free(struct GameCore* core); /* NULL is fine */

/* The platform's features, at the start and when they change. */
void
GameCore_SetFeatures(
    struct GameCore* core,
    struct PlatformFeatures const* features);

/* What this process holds now, for who shows it. */
void
GameCore_SetMemoryUsed(
    struct GameCore* core,
    uint64_t bytes);

/* ---- the page "Status" of the client's settings (plugin_exec_status.c) ---- */

enum StatusRequest
{
    STATUS_NOT_SHOWN, /* nothing is to be measured, and nothing kept for it */
    STATUS_SHOWN,     /* the frames are to be noted */
    STATUS_DUE        /* and a measurement is wanted now: GameCore_SetClientStatus */
};
/* Once a frame, after the picture. */
enum StatusRequest
GameCore_GetStatusRequest(struct GameCore const* core);
/* What the platform has measured, in v3's words for it (plugin/torirs_plugin_api.h), and the last
 * frames. Both are copied. */
void
GameCore_SetClientStatus(
    struct GameCore* core,
    struct ToriRS_ClientMonitor const* measured,
    struct FrameHistory const* frames);

struct ToriRS_CmdBus*
GameCore_CommandBus(struct GameCore* core);
/* For PlatformX_CollectInput: what is to be sent, and the client's cycle, by which a recording
 * plays. */
struct ToriRS_Network*
GameCore_GetNetwork(struct GameCore* core);
uint64_t
GameCore_GetCycle(struct GameCore const* core);
/* True: there is something new in the queue that is wanted for this picture: pump, and call it
 * again at once with the same times. It asks once for each request, so the loop ends. False: the
 * picture is made, with what has come. `io`: always the same one. */
bool
GameCore_Step(
    struct GameCore* core,
    struct IoQueue* io,
    uint64_t began_us,
    uint64_t next_frame_us);
/* What the platform draws in this frame; valid until the next GameCore_Step. */
struct Picture const*
GameCore_GetPicture(struct GameCore const* core);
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
/* Why GameCore_RunUntilDeadline returned: whether it is worth waiting for IO. */
enum TasksStopReason
GameCore_GetTasksStopReason(struct GameCore const* core);
/* In a frame longer than 20 ms: received packets and the steps that are due at `at_us`. Nothing
 * is drawn. */
void
GameCore_RunStepsBetweenFrames(
    struct GameCore* core,
    uint64_t at_us);
uint64_t
GameCore_NextStepUs(struct GameCore const* core); /* UINT64_MAX: with the next picture */
/* True: the on-screen keyboard is to come up, or to go away. */
bool
GameCore_TakeKeyboardRequest(
    struct GameCore* core,
    bool* shown);
/* A web page that a script or the server wants opened in the browser. Asked once a frame, after
 * the picture. NULL: none. */
char const*
GameCore_TakePageToOpen(struct GameCore* core);
/* The login form on the title screen, for a platform that lays fields of its own over it: a
 * browser's password manager fills in and saves only real ones. Asked once a frame, after the
 * picture. False: nothing of it has changed. `showing` is true as well while a login is on its way,
 * for the form stays. What is typed into those fields comes over the command bus
 * (TORIRS_CMD_INPUT_CREDENTIAL_TEXT, _FOCUS and _SUBMIT). */
bool
GameCore_TakeLoginForm(
    struct GameCore* core,
    struct PlatformCredentialForm* form);
/* A login was accepted, a lost link was taken up again, or the session has ended: what is to be
 * kept for the next run of the client, where that can come of itself. Asked once a frame, after the
 * picture. False: it is still the same. */
bool
GameCore_TakeSessionToKeep(
    struct GameCore* core,
    struct SessionToKeep* kept);
/* What is in the window of the plugins beside the game (pluginwindow/plugin_window.h): once a
 * frame, after GameCore_Step; good until the next. NULL: this run has none. What is done in it
 * comes over the command bus. */
struct PluginWindowContent const*
GameCore_GetPluginWindowContent(struct GameCore* core);
/* The interface, and not the world, is under this point. */
bool
GameCore_IsPointOnInterface(
    struct GameCore* core,
    int x,
    int y);
/* The computer slept, or the app was in the background, for so long. */
void
GameCore_AddSleepTime(
    struct GameCore* core,
    uint64_t ms);
/* Another renderer runs (after GameCore_SetFeatures), or it has lost its GPU data: sends
 * everything again, piece by piece. */
void
GameCore_ResendToRenderer(struct GameCore* core);
/* The player's choice: 0 default, else enum ToriRS_RendererKind + 1; -1: the settings are not
 * read yet. */
int
GameCore_GetRendererChoice(struct GameCore const* core);
/* One line about what the client is doing, for a crash report. Contains no names. */
void
GameCore_WriteStatus(
    struct GameCore const* core,
    char* to,
    size_t size);
/* How long a frame lasts now: by the frame tier, and the player's limit. */
uint32_t
GameCore_FrameDurationUs(struct GameCore const* core);

/* Test equipment (compare/digest.h), for a run that was asked for it. */
int
GameCore_ServerTickCount(struct GameCore const* core); /* ended so far */
struct Digest
GameCore_CalculateDigest(
    struct GameCore const* core,
    FILE* dump); /* `dump` NULL: none */
void
GameCore_PrintDigest(
    struct GameCore const* core,
    FILE* dump); /* `dump` NULL: none */

#endif

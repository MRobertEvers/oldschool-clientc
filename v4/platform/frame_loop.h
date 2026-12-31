#ifndef V4_PLATFORM_FRAME_LOOP_H
#define V4_PLATFORM_FRAME_LOOP_H

/*
 * THE FRAME, for every platform:
 *
 *     FrameLoop_BeginFrame          input, packets, and what of the platform has changed
 *     FrameLoop_RunStep           while( GameCore_Step(io) ) PumpIO(io);
 *     FrameLoop_DrawFrame           DrawFrame();
 *     FrameLoop_RunTasks       post-frame work, until then at most: the same with the game's Tasks
 *
 * Nothing here waits. When that is done again, and what is done with the time until the next frame,
 * is each platform's own: a desktop and a phone sleep (main.c), a browser returns and is called
 * again (web/main_web.c).
 */
#include <stdbool.h>
#include <stdint.h>

struct GameCore;
struct IoQueue;
struct PlatformConfig;
struct PlatformFeatures;
struct PlatformX;

struct FrameLoop
{
    struct PlatformX* px;
    struct GameCore* core;
    struct IoQueue* io;
    uint64_t frame_number;                           /* of the frame, from 0 */
    uint64_t began_us;                               /* it, */
    uint64_t next_frame_us;                          /* and when the one after it is to begin */
    struct PlatformFeatures const* changed_features; /* since the frame before. NULL: nothing has */
};

/* `px` is open and stays the caller's. */
void
FrameLoop_Open(
    struct FrameLoop* loop,
    struct PlatformX* px,
    struct PlatformConfig const* config);
/* Stops renderer and sound, then frees the game, then the queue. */
void
FrameLoop_Close(struct FrameLoop* loop);

void
FrameLoop_BeginFrame(struct FrameLoop* loop);

/* Runs GameCore_Step until this frame's picture is made, and pumps IO whenever the game asks for
 * it. */
void
FrameLoop_RunStep(struct FrameLoop* loop);
/* Draws the picture. `is_seen` false: the page is hidden, and nothing is drawn. */
void
FrameLoop_DrawFrame(
    struct FrameLoop* loop,
    bool is_seen);
void
FrameLoop_RunTasks(
    struct FrameLoop* loop,
    uint64_t until_us);

#endif

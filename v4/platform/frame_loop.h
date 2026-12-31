#ifndef V4_PLATFORM_FRAME_LOOP_H
#define V4_PLATFORM_FRAME_LOOP_H

/*
 * THE FRAME, for every platform:
 *
 *     FrameLoop_Begin          input, packets, and what of the platform has changed
 *     FrameLoop_Step           while( GameCore_Step(io) ) PumpIO(io);
 *     FrameLoop_Draw           DrawFrame();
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
    uint64_t number;                        /* of the frame, from 0 */
    uint64_t began_us;                      /* it, */
    uint64_t next_us;                       /* and when the one after it is to begin */
    struct PlatformFeatures const* changed; /* since the frame before. NULL: nothing has */
};

/* `px` has been opened and is not taken. */
void
FrameLoop_Open(
    struct FrameLoop* loop,
    struct PlatformX* px,
    struct PlatformConfig const* config);
/* The renderer and the mixer end, for they read what is the game's; then the game goes, and its
 * queue. */
void
FrameLoop_Close(struct FrameLoop* loop);

void
FrameLoop_Begin(struct FrameLoop* loop);
void
FrameLoop_Step(struct FrameLoop* loop);
/* `is_seen`: false for a page that is hidden. The last picture stands. */
void
FrameLoop_Draw(
    struct FrameLoop* loop,
    bool is_seen);
void
FrameLoop_RunTasks(
    struct FrameLoop* loop,
    uint64_t until_us);

#endif

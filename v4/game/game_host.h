#ifndef V4_GAME_GAME_HOST_H
#define V4_GAME_GAME_HOST_H

/* The facts of the platform (platform_features.h), and the little that the game calls of it.
 * Handed over once, at GameCore_New. NOTHING HERE DOES IO OR WAITS. All else crosses as data: input
 * by the command bus, IO by the queue (scheduler/io_queue.h), the picture, the send ring, and what
 * the platform takes with GameCore_Take... after a step. */

#include "game/platform_features.h"
#include "platform/platform_io.h"
#include "scheduler/io_queue.h"
#include "scheduler/scheduler_host.h"

#include <stdbool.h>
#include <stdint.h>

struct SceneCommands;
struct MixerCommands;
struct ToriPlatform_WorkerThread;

struct GameHost
{
    void* user;
    /* What it is at the start. */
    struct PlatformFeatures features;

    uint64_t (*now_us)(void* user);

    /* The door to the one background thread, which the platform has started (platform/worker.h).
     * NULL: this run has none. */
    struct ToriPlatform_WorkerThread* worker;
    /* Where the cache is, for that one to read by itself. NULL without a cache, as in a test. */
    char const* cache_dir;
    /* v3's executor, for v3's CacheLibrary_NewClient alone (background_tasks.c), which takes no
     * queue. Of all IO it does one thing by a call: when the background thread lacks the key of a
     * map square, it writes that key to the disk for it. Only an Old School cache before revision
     * 237 has such keys; with any other the call returns at once. */
    Platform_IO* v3_io;

    /* What the renderer and the mixer have to know, written by Scene (scene/commands.h) and read by
     * the platform when it has its turn. NULL: nobody draws, or nobody plays and no sound is
     * loaded. */
    struct SceneCommands* renderer_commands;
    struct MixerCommands* mixer_commands;
};

/* What of it is the scheduler's. */
static inline struct SchedulerHost
GameHost_ForScheduler(struct GameHost const* host)
{
    return (struct SchedulerHost){ .user = host->user, .now_us = host->now_us };
}

#endif

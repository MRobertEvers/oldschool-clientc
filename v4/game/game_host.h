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

struct PluginWindowDoor;
struct SceneMixer;
struct ToriPlatform_WorkerThread;
struct SceneRenderer;
struct ToriDraw_Scene;

struct GameHost
{
    void* user;
    /* What it is at the start. */
    struct PlatformFeatures features;

    uint64_t (*now_us)(void* user);

    /* The door to the one background thread, which the platform has started (platform/worker.h).
     * NULL: this run has none. */
    struct ToriPlatform_WorkerThread* worker;
    /* What that one reads by itself: where the cache is, and v3's executor, which only v3's library
     * may use: before revision 237 it writes there the keys of maps that the thread lacks. NULL
     * without a cache, as in a test. */
    char const* cache_dir;
    Platform_IO* store;

    /* What Scene tells the renderer (scene/scene_host.h). NULL: nobody draws, as in a test. */
    struct SceneRenderer const* renderer;
    /* `renderer_user` is the table's. Scene_ToriDraw, for the renderer, before it is told
     * anything. */
    void (*use_scene)(
        void* renderer_user,
        struct ToriDraw_Scene* scene);

    /* The window of the plugins (game/plugin_window.h). NULL: this run has none. */
    struct PluginWindowDoor const* plugin_window;

    /* What plays the sounds (scene/scene_host.h). NULL: nobody, and none is loaded. */
    struct SceneMixer const* mixer;
};

/* What of it is the scheduler's. */
static inline struct SchedulerHost
GameHost_ForScheduler(struct GameHost const* host)
{
    return (
        struct SchedulerHost){ .user = host->user, .now_us = host->now_us, .worker = host->worker };
}

#endif

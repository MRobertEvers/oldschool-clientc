#ifndef V4_GAME_GAME_HOST_H
#define V4_GAME_GAME_HOST_H

/* All that the game may call of the platform, and the facts of it (platform_features.h). Handed
 * over once, at GameCore_New. Everything else crosses as data: in by the command bus, out by the
 * picture and the send ring. */

#include "game/platform_features.h"
#include "platform/platform_io.h"
#include "scheduler/scheduler_host.h"

#include <stdbool.h>
#include <stdint.h>

struct PluginWindowDoor;
struct SceneMixer;
struct ToriPlatform_WorkerThread;
struct SceneRenderer;
struct ToriDraw_Scene;
struct ToriRS_IODoor;
struct ToriRS_IOItem;

struct GameHost
{
    void* user;
    /* What it is at the start. */
    struct PlatformFeatures features;

    /* Do the queued IO requests now. What can be answered at once is in its item on return; the
     * rest is IO_NOT_YET. It calls nothing in the game. A read fails only if the cache has it not:
     * for want of a network it is tried again in here. */
    void (*service_io)(
        void* user,
        struct ToriRS_IODoor* requests);
    /* Would this one wait for the disk? NULL: this platform does not say, and each is done at
     * once. */
    bool (*read_waits)(
        void* user,
        struct ToriRS_IOItem const* item);
    /* How much of the cache is known to be as the server has it: startup reads nothing before that
     * is 100. NULL: all of it. */
    int (*cache_percent)(void* user);
    /* The server has made this table of the cache anew (CACHE_INVALIDATE). Until its new list is
     * here cache_percent is less than 100. NULL: nobody needs to know. */
    void (*cache_changed)(
        void* user,
        int table);
    uint64_t (*now_us)(void* user);
    /* What this process has. NULL, or false: it is not known. */
    bool (*memory_bytes)(
        void* user,
        uint64_t* out);
    /* In the browser of this machine. NULL: it has none. */
    void (*open_page)(
        void* user,
        char const* url);

    /* The door to the one background thread, which the platform has started (platform/worker.h).
     * NULL: this run has none. */
    struct ToriPlatform_WorkerThread* worker;
    /* What that one reads by itself: where the cache is, and v3's executor, by which this thread
     * writes there what it lacks. NULL without a cache, as in a test. */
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
    return (struct SchedulerHost){ .user = host->user,
                                   .service_io = host->service_io,
                                   .read_waits = host->read_waits,
                                   .now_us = host->now_us,
                                   .worker = host->worker };
}

#endif

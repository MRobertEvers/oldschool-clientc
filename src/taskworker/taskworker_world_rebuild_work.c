/*
 * What BOTH implementations of the world rebuild call (taskworker.h, a pair's
 * `_work.c`): the gather and the build's begin. TaskWorker_Inline_WorldRebuild
 * (the world job's direct, time-sliced build on the game thread, over the
 * game thread's provider) and TaskWorker_Threaded_WorldRebuild's half (on a
 * worker thread, over its program's runner) run the same gather
 * (CreateTask_WorldGather's task) and the same build (this begin, then
 * WorldBuilder_BuildStep a unit at a time); they differ in where they run, in
 * what they read through (the game thread's provider and IO, or the worker's
 * provider instance over the persisted store), and in that the threaded one
 * serializes its scene into parts.
 */
#include "taskworker/taskworker_world_rebuild.h"

#include "engine/world_builder/task_world_load.h"
#include "engine/world_builder/world_builder.h"

#include <assert.h>

/* The gather's zone centre: none for a square list (the gather reads only the
 * squares; the centre is the build's). */
static int
wr_window_zone_x(struct TaskWorker_WorldRebuildWindow const* window)
{
    return window->kind == WORLD_BUILD_CHUNKLIST ? -1 : window->zone_x;
}

struct ToriRS_Task*
TaskWorker_WorldRebuild_Gather(
    struct CacheProvider* provider,
    struct ToriRS_TaskQueue* queue,
    struct TaskWorker_WorldRebuildWindow const* window,
    struct WorldLoadGatherReport* report,
    struct WorldLoadGatherOut* out)
{
    assert(provider);
    assert(queue);
    assert(window);
    assert(window->chunks);
    assert(window->kind != WORLD_BUILD_INSTANCE || window->zones);
    /* null-sentinel: NULL out: the gather keeps its own output */
    if( !out )
        return CreateTask_WorldGather(
            provider,
            NULL,
            queue,
            window->chunks,
            window->chunk_count,
            wr_window_zone_x(window),
            window->zone_z,
            window->scene_size,
            window->kind == WORLD_BUILD_INSTANCE ? window->zones : NULL,
            report);
    return CreateTask_WorldGatherFor(
        provider,
        queue,
        window->chunks,
        window->chunk_count,
        wr_window_zone_x(window),
        window->zone_z,
        window->scene_size,
        window->kind == WORLD_BUILD_INSTANCE ? window->zones : NULL,
        report,
        out);
}

void
TaskWorker_WorldRebuild_BuildBegin(
    struct WorldBuilder* builder,
    struct TaskWorker_WorldRebuildWindow const* window)
{
    assert(builder);
    assert(window);
    if( window->kind == WORLD_BUILD_INSTANCE )
    {
        assert(window->zones);
        WorldBuilder_BuildBeginInstance(builder, window->zone_x, window->zone_z, window->scene_size, window->zones);
    }
    else if( window->kind == WORLD_BUILD_CENTERZONE )
        WorldBuilder_BuildBeginCenterzone(builder, window->zone_x, window->zone_z, window->scene_size);
    else
    {
        assert(window->kind == WORLD_BUILD_CHUNKLIST);
        assert(window->chunks);
        WorldBuilder_BuildBeginChunklist(builder, window->chunks, window->chunk_count);
    }
}

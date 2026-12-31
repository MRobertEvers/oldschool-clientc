#ifndef V4_GAME_SCENE_LOADS_H
#define V4_GAME_SCENE_LOADS_H

/*
 * Loads the assets that Scene requests (Scene_NextRequest), with v3's loaders. scene_loads.c has
 * the Task that does one request, scene_assets.c converts a loaded record into Scene's form, and
 * build_model_task.c loads the models of a body. Included by game/ alone.
 */
#include "scene/commands.h"

#include <stdbool.h>

struct CacheProvider;
struct Scene;
struct SceneRequest;
struct ToriDraw_Scene;
struct ToriRS_Task;

/* A Task for the next request, or one of Scene's maintenance Tasks; the caller starts it. NULL:
 * nothing is wanted now. `records` is Configs_Provider; it must outlive Scene, which borrows the
 * pixels of its textures. */
struct ToriRS_Task*
SceneLoads_CreateNextTask(
    struct Scene* scene,
    struct CacheProvider* records);
/* Frees Scene and the songs in it. NULL is fine. */
void
SceneLoads_FreeScene(struct Scene* scene);

/* scene_assets.c. Converts what v3's loader has left in `records`, or for a sequence in `drawn`.
 * Not for songs, which v3's loader delivers complete. False: the cache does not have it. */
bool
SceneLoads_ConvertAsset(
    struct CacheProvider* records,
    struct ToriDraw_Scene* drawn,
    enum SceneKind kind,
    int cache_id,
    union SceneData* out);

/* build_model_task.c. At its end `*is_made` says whether `out` has the body; false: the cache does
 * not have all its models. */
struct ToriRS_Task*
CreateTask_BuildModel(
    struct Scene* scene,
    struct CacheProvider* records,
    struct SceneRequest const* request,
    union SceneData* out,
    bool* is_made);

#endif

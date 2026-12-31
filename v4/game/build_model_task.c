/* Loads the models of a body from the cache; bodies/ builds it. */
#include "engine/asset_cache_loaders.h"
#include "engine/cache_provider.h"
#include "engine/toridraw_model_from_torirs.h"
#include "game/scene_loads.h"
#include "mem/torirs_mem.h"
#include "modelbuilder/model_build.h"
#include "scene/recipe.h"
#include "scene/scene.h"
#include "task/asyncio.h"
#include "toridraw_alloc.h"
#include "toridraw_model.h"

#include <assert.h>
#include <string.h>

struct Task_BuildModel
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Scene* scene;
    struct CacheProvider* records;
    struct ModelBuild* build;
    bool is_icon;
    union SceneData* out;
    bool* is_built;
    int loads_running;
    int tries_left;
};

/* All side by side. */
static void
start_missing_model_loads(struct Task_BuildModel* self)
{
    int id;

    for( int i = 0; (id = ModelBuild_GetModelId(self->build, i)) >= 0; i++ )
        if( !CacheProvider_ModelHas(self->records, id) )
            (void)Task_Spawn(
                &self->task,
                AssetCache_LoadTask(self->records, AssetKey_Make(ASSET_KIND_MODEL, id, 0), NULL),
                &self->loads_running);
}

/* Copies them all in the same turn, for the store may drop one until the next. False: one is
 * missing, and none was given. */
static bool
set_input_models(struct Task_BuildModel* self)
{
    int id;

    for( int i = 0; (id = ModelBuild_GetModelId(self->build, i)) >= 0; i++ )
        if( !CacheProvider_ModelHas(self->records, id) )
            return false;
    for( int i = 0; (id = ModelBuild_GetModelId(self->build, i)) >= 0; i++ )
        ModelBuild_SetModel(
            self->build,
            i,
            ToriDraw_ModelFromToriRSQuiet(CacheProvider_ModelGet(self->records, id)));
    return true;
}

/* Disables those that only a high detail client has. An icon is drawn with its textures, so for one
 * they are loaded. */
static void
prepare_textures(struct Task_BuildModel* self)
{
    for( int id = ModelBuild_FindNextTexture(self->build, -1); id >= 0;
         id = ModelBuild_FindNextTexture(self->build, id) )
        if( !CacheProvider_TextureIsSd(self->records, id) )
            ModelBuild_DisableTexture(self->build, id);
        else if( self->is_icon )
            Scene_LockTextureOnce(self->scene, id);
}

static void
store_result(struct Task_BuildModel* self)
{
    union SceneData* const out = self->out;

    memset(out, 0, sizeof(*out));
    if( self->is_icon )
    {
        out->sprite.frames = TORIDRAW_MALLOC(sizeof(*out->sprite.frames)); /* v3's scene frees it */
        assert(out->sprite.frames);
        out->sprite.frames[0] = ModelBuild_TakeIcon(self->build);
        out->sprite.count = 1;
    }
    else
        out->model = ToriDraw_ModelHandleOwned(ModelBuild_TakeModel(self->build));
    *self->is_built = true;
}

static enum ToriRS_TaskStep
build_model_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_BuildModel* const self = (struct Task_BuildModel*)task;

    PT_BEGIN(&self->pt);
    /* The store may drop a model at any time, though it seldom does: so one that is missing after
     * its load is loaded again. */
    self->tries_left = 3;
    do
    {
        if( self->tries_left-- == 0 )
            PT_EXIT(&self->pt); /* the cache does not have them all */
        start_missing_model_loads(self);
        TASK_AWAIT_TASKS(self, self->loads_running);
        TASK_YIELD_BEFORE(self, LEDGER_BODY, 1);
    } while( !set_input_models(self) );
    prepare_textures(self);
    if( self->is_icon && Scene_PendingTexturesTrigger(self->scene) )
    {
        while( Scene_PendingTexturesTrigger(self->scene) )
            TASK_AWAIT_TRIGGER(
                self, TORIRS_TASK_WAIT_TRIGGER, Scene_PendingTexturesTrigger(self->scene));
        TASK_YIELD_BEFORE(self, LEDGER_BODY, 1);
    }
    while( ModelBuild_RunSteps(self->build) )
        TASK_YIELD_BEFORE(self, LEDGER_BODY, 1);
    store_result(self);
    PT_END(&self->pt);
}

static void
build_model_free(struct ToriRS_Task* task)
{
    struct Task_BuildModel* const self = (struct Task_BuildModel*)task;

    /* Loads that are still running go on: the next body may need those models. */
    if( self->loads_running > 0 )
        Task_DropSpawned(&self->task, &self->loads_running);
    ModelBuild_Free(self->build);
    ToriMem_Free(ToriMem_Scene(), self);
}

struct ToriRS_Task*
CreateTask_BuildModel(
    struct Scene* scene,
    struct CacheProvider* records,
    struct SceneRequest const* request,
    union SceneData* out,
    bool* is_made)
{
    static struct ToriRS_TaskVTable const k_build_body = { .step = build_model_step,
                                                           .free = build_model_free };
    struct Task_BuildModel* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));

    assert(self);
    assert(scene);
    assert(records);
    assert(request);
    assert(request->recipe);
    assert(out);
    assert(is_made);
    self->task.vtable = &k_build_body;
    strcpy(self->task.name, "BuildBody");
    self->scene = scene;
    self->records = records;
    self->build = ModelBuild_New(
        request->recipe->words, request->recipe->count, Scene_GetToriDrawScene(scene));
    self->is_icon = request->recipe->is_icon;
    self->out = out;
    self->is_built = is_made;
    *is_made = false;
    PT_INIT(&self->pt);
    return &self->task;
}

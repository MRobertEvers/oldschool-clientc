/*
 * PluginExec, of what a plugin puts into the world: a model of the cache, one
 * that it ships, or a mesh that it has made, on any tile, lit and coloured as
 * it likes.
 *
 * PluginObjects keeps what was asked. An object has an EntityId and a look, as everything that
 * stands in the world has; the Painter is given all of them for each picture, so another map moves
 * none.
 */
#include "configs/configs.h"
#include "engine/toridraw_model_from_torirs.h"
#include "engine/torirs_model_from_rscache.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/paint.h"
#include "game/plugin_changes.h"
#include "game/sound_changes.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "painter/world_painter.h"
#include "plugin/plugin_geometry.h"
#include "pluginobjects/plugin_objects.h"
#include "plugins/plugins.h"
#include "recipes/recipes.h"
#include "scene/scene.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/ground.h"

#include <assert.h>
#include <rscache.h>

/* Large, so it is made when a plugin first asks for something. */
static struct PluginObjects*
get_objects(void* user)
{
    struct GameCore* const core = user;

    if( !core->plugin_objects )
        core->plugin_objects = PluginObjects_New();
    return core->plugin_objects;
}

static struct ToriRS_Spotanimtype const*
get_graphic(
    struct GameCore* core,
    struct PluginObject const* object)
{
    return object->source == TORIRS_HOST_MODEL_SPOTANIM && object->model_id >= 0
               ? Configs_Spotanim(core->configs, object->model_id)
               : NULL;
}

/* -1: it plays none. */
static int
get_sequence(
    struct GameCore* core,
    struct PluginObject const* object)
{
    struct ToriRS_Spotanimtype const* const graphic = get_graphic(core, object);

    return object->seq_id >= 0 ? object->seq_id : graphic ? graphic->seq : -1;
}

/* ---- its look ---- */

/* One that the plugin has made or shipped. 0: it has no face yet. */
static SceneId
lock_object_model(
    struct GameCore* core,
    int handle)
{
    struct PluginObjects const* const objects = core->plugin_objects;
    struct ToriRS_Model const* const shipped = PluginObjects_FindShippedModel(objects, handle);
    struct ToriDraw_Model* const model = shipped ? ToriDraw_ModelFromToriRSQuiet(shipped)
                                                 : PluginObjects_BuildMeshModel(objects, handle);

    if( !model )
        return 0;
    PluginObjects_LightModel(objects, handle, model);
    return Scene_AddLockedModel(core->scene, model);
}

/* 0: there is nothing to show. */
static SceneId
lock_asset(
    struct GameCore* core,
    int handle)
{
    struct PluginObject const* const object =
        PluginObjects_FindObject(core->plugin_objects, handle);
    struct SceneRecipe* recipe;
    SceneId id;

    if( object->model_id < 0 )
        return 0;
    if( object->source == TORIRS_HOST_MODEL_MESH || object->source == TORIRS_HOST_MODEL_ASSET )
        return lock_object_model(core, handle);
    recipe = ToriMem_Alloc(ToriMem_Plugins(), sizeof(*recipe)); /* too large for a stack */
    assert(recipe);
    Recipe_PluginObject(
        recipe,
        object->model_id,
        get_graphic(core, object),
        &(struct RecipeColours){ .replaced_colours = object->recolor_from,
                                 .new_colours = object->recolor_to,
                                 .colour_count = object->recolor_count,
                                 .contrast = object->contrast,
                                 .ambient = object->ambient });
    id = Scene_LockRecipe(core->scene, recipe);
    ToriMem_Free(ToriMem_Plugins(), recipe);
    return id;
}

/* What it is made of has changed. The last look stays until the new one is ready. */
static void
update_object_model(
    struct GameCore* core,
    int handle)
{
    struct PluginObject const* const object =
        PluginObjects_FindObject(core->plugin_objects, handle);
    SceneId const asset = lock_asset(core, handle);
    int entity = object->element_id;

    if( entity <= 0 && !asset )
        return;
    if( entity <= 0 )
        entity = GameWorld_NewEntityId(core->world);
    GameCore_SetEntityModel(core, entity, asset);
    PluginObjects_SetAsset(core->plugin_objects, handle, entity, asset, core->world->cycle);
    core->picture_dirty = true;
}

/* Good for this picture. */
void
GameCore_PlacePluginObjects(
    struct GameCore* core,
    struct WorldPainterView* view)
{
    static struct WorldPainterArrow placed[PLUGIN_GEOMETRY_OBJECTS_MAX];
    struct World const* const root = GameWorld_GetRootMap(core->world);
    struct PluginObjects* const objects = core->plugin_objects;
    struct PluginObjectArea const area = { .x = root->_base_tile_x,
                                           .z = root->_base_tile_z,
                                           .size = root->_scene_size };
    struct PluginObjectPlace place = { .handle = -1 };
    int outdated = -1;
    int entity;

    if( !objects )
        return;
    while( (outdated = PluginObjects_NextOutdated(objects, outdated)) >= 0 )
        update_object_model(core, outdated);
    while( PluginObjects_NextRemoved(objects, &entity) )
        EntityModels_RemoveModel(&core->world->entity_models, entity);
    view->plugin_objects = placed;
    while( PluginObjects_NextPlace(objects, area, &place) )
    {
        struct EntityModel* const look =
            EntityModels_FindModel(&core->world->entity_models, place.entity);

        if( !look )
            continue;
        look->x = place.x + root->_base_tile_x * 128;
        look->z = place.z + root->_base_tile_z * 128;
        look->y = Ground_GetHeight(root, place.x, place.z, place.level) - place.height;
        look->yaw = place.yaw;
        placed[view->plugin_object_count++] = (struct WorldPainterArrow){
            .entity = place.entity, .x = place.x, .z = place.z, .level = place.level
        };
    }
}

void
GameCore_PosePluginObject(
    struct GameCore* core,
    int entity,
    struct ScenePose* pose)
{
    struct PluginObjects const* const objects = core->plugin_objects;
    int const handle = objects ? PluginObjects_FindByEntity(objects, entity) : -1;
    struct PluginObject const* const object =
        handle >= 0 ? PluginObjects_FindObject(objects, handle) : NULL;
    int const sequence = object ? get_sequence(core, object) : -1;

    if( sequence < 0 )
        return;
    pose->base_frame = GameCore_CalculateSequenceFrame(
        &Configs_Seq(core->configs, sequence)->info,
        (uint64_t)core->world->cycle - PluginObjects_GetSequenceStart(objects, handle),
        object->loop != 0);
    pose->base_sequence = pose->base_frame >= 0 ? sequence : -1;
}

/* ---- objects ---- */

static int
object_create(void* core)
{
    int const handle = PluginObjects_CreateObject(get_objects(core));

    if( handle < 0 )
        TORIRS_ERR("plugins: there are %d objects in the world\n", PLUGIN_GEOMETRY_OBJECTS_MAX);
    return handle;
}

static void
object_destroy(
    void* core,
    int handle)
{
    if( PluginObjects_DestroyObject(get_objects(core), handle) )
        ((struct GameCore*)core)->picture_dirty = true;
}

static void
object_set_model(
    void* core,
    int handle,
    int source,
    int id)
{
    if( PluginObjects_SetModel(get_objects(core), handle, source, id) )
        update_object_model(core, handle);
}

static void
object_recolor(
    void* core,
    int handle,
    int from,
    int to)
{
    if( PluginObjects_AddRecolor(get_objects(core), handle, from, to) )
        update_object_model(core, handle);
}

static void
object_clear_recolors(
    void* core,
    int handle)
{
    if( PluginObjects_ClearRecolors(get_objects(core), handle) )
        update_object_model(core, handle);
}

static void
object_set_light(
    void* core,
    int handle,
    int ambient,
    int contrast)
{
    if( PluginObjects_SetLight(get_objects(core), handle, ambient, contrast) )
        update_object_model(core, handle);
}

static void
object_set_anim(
    void* user,
    int handle,
    int sequence,
    int loop)
{
    struct GameCore* const core = user;

    if( PluginObjects_SetSequence(
            get_objects(core), handle, sequence, loop != 0, core->world->cycle) )
        core->picture_dirty = true;
}

static void
object_set_fine_position(
    void* user,
    int handle,
    int x,
    int z,
    int level,
    int height,
    int yaw)
{
    if( PluginObjects_SetPosition(get_objects(user), handle, x, z, level, height, yaw) )
        ((struct GameCore*)user)->picture_dirty = true;
}

static void
object_set_position(
    void* core,
    int handle,
    int tile_x,
    int tile_z,
    int level,
    int height,
    int yaw)
{
    object_set_fine_position(
        core, handle, tile_x * 128 + 64, tile_z * 128 + 64, level, height, yaw);
}

static void
object_set_active(
    void* user,
    int handle,
    int active)
{
    if( PluginObjects_SetActive(get_objects(user), handle, active != 0) )
        ((struct GameCore*)user)->picture_dirty = true;
}

static int
object_ready(
    void* user,
    int handle)
{
    struct GameCore* const core = user;
    struct PluginObject const* const object = PluginObjects_FindObject(get_objects(core), handle);
    SceneId const asset = object ? PluginObjects_GetAsset(core->plugin_objects, handle) : 0;

    return object && object->element_id > 0 && asset && Scene_GetAsset(core->scene, asset);
}

static int
object_element(
    void* core,
    int handle)
{
    return object_ready(core, handle)
               ? PluginObjects_FindObject(get_objects(core), handle)->element_id
               : -1;
}

static int
object_hit(
    void* user,
    int handle)
{
    struct GameCore* const core = user;
    struct PluginObject const* const object = PluginObjects_FindObject(get_objects(core), handle);
    struct World_PickSet const* const under = &core->pointer.picked.set;

    for( int i = 0; object && object->active && i < under->unclassified_count; i++ )
        if( under->unclassified[i] == object->element_id )
            return 1;
    return 0;
}

/* ---- meshes, and models that a plugin ships ---- */

static int
mesh_create(void* core)
{
    int const handle = PluginObjects_CreateMesh(get_objects(core));

    if( handle < 0 )
        TORIRS_ERR("plugins: there are %d meshes\n", PLUGIN_GEOMETRY_MESHES_MAX);
    return handle;
}

static void
mesh_destroy(
    void* core,
    int handle)
{
    PluginObjects_DestroyMesh(get_objects(core), handle);
}

static int
mesh_vertex(
    void* core,
    int handle,
    int x,
    int y,
    int z)
{
    return PluginObjects_AddVertex(get_objects(core), handle, x, y, z);
}

static int
mesh_face(
    void* core,
    int handle,
    int a,
    int b,
    int c,
    int hsl,
    int alpha)
{
    return PluginObjects_AddFace(get_objects(core), handle, a, b, c, hsl, alpha);
}

static void
model_release(
    void* core,
    int handle)
{
    PluginObjects_RemoveShippedModel(get_objects(core), handle);
}

/* The plugin has named the file: that it is no model is an answer. */
static int
model_publish(
    void* core,
    int handle,
    void const* data,
    int size)
{
    struct RSCache_Model* const decoded =
        size > 0 ? RSCache_ModelSetDecode(&RSCACHE_MODEL_SET_SNIFF, data, size, NULL) : NULL;

    if( !decoded )
        return 0;
    PluginObjects_SetShippedModel(get_objects(core), handle, ToriRS_ModelFromRSCache(decoded));
    RSCache_ModelFree(decoded);
    return 1;
}

void
PluginExec_Objects(struct ToriRS_PluginEngine* t)
{
    t->object_create = object_create;
    t->object_destroy = object_destroy;
    t->object_set_model = object_set_model;
    t->object_recolor = object_recolor;
    t->object_clear_recolors = object_clear_recolors;
    t->object_set_light = object_set_light;
    t->object_set_anim = object_set_anim;
    t->object_set_position = object_set_position;
    t->object_set_fine_position = object_set_fine_position;
    t->object_set_active = object_set_active;
    t->object_ready = object_ready;
    t->object_element = object_element;
    t->object_hit = object_hit;
    t->mesh_create = mesh_create;
    t->mesh_destroy = mesh_destroy;
    t->mesh_vertex = mesh_vertex;
    t->mesh_face = mesh_face;
    t->model_publish = model_publish;
    t->model_release = model_release;
}

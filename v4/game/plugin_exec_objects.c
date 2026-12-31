/*
 * PluginExec, of what a plugin puts into the world: a model of the cache, one
 * that it ships, or a mesh that it has made, on any tile, lit and coloured as
 * it likes.
 *
 * v3's PluginGeometry keeps what was asked. An object has an EntityId and a
 * look, like all that stands in the world; the Painter is given all of them for
 * each picture, so another map moves none.
 */
#include "configs/configs.h"
#include "engine/toridraw_model_from_torirs.h"
#include "engine/torirs_model_from_rscache.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/paint.h"
#include "game/plugin_changes.h"
#include "game/recipes.h"
#include "game/sound_changes.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "painter/world_painter.h"
#include "plugin/plugin_geometry.h"
#include "plugins/plugins.h"
#include "scene/scene.h"
#include "toridraw.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/ground.h"

#include <assert.h>
#include <rscache.h>
#include <string.h>

/* All that plugins have put into the world, by v3's handles. */
struct PluginWorldObjects
{
    struct PluginGeometry geometry; /* an object's `element_id` is its EntityId; -1: none yet */
    /* By the object: what of it is shown. */
    struct
    {
        int asset;      /* Scene's id, that is locked by its look */
        uint64_t since; /* World's cycle in which its sequence began */
    } shown[PLUGIN_GEOMETRY_OBJECTS_MAX];
    /* EntityIds to be removed from the world with the next picture: the last picture still names
     * them, and the pointer is compared with that. */
    int* removed_entities;
    int removed_count;
    int removed_capacity;
};

/* Large, so it is made when a plugin first puts something into the world. */
static struct PluginGeometry*
get_plugin_geometry(void* core)
{
    struct PluginWorldObjects** const objects = &((struct GameCore*)core)->plugin_objects;

    if( !*objects )
        *objects = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(**objects));
    assert(*objects);
    return &(*objects)->geometry;
}

void
GameCore_FreePluginObjects(struct GameCore* core)
{
    struct PluginWorldObjects* const objects = core->plugin_objects;

    if( !objects )
        return;
    for( int i = 0; i < PLUGIN_GEOMETRY_MODELS_MAX; i++ )
        ToriRS_ModelFree(objects->geometry.models[i].model);
    for( int i = 0; i < PLUGIN_GEOMETRY_MESHES_MAX; i++ )
        ToriRS_PluginMeshRelease(&objects->geometry.meshes[i]);
    ToriMem_Free(ToriMem_Plugins(), objects->removed_entities);
    ToriMem_Free(ToriMem_Plugins(), objects);
    core->plugin_objects = NULL;
}

static struct ToriRS_Spotanimtype const*
get_object_spotanim(
    struct GameCore* core,
    struct PluginObject const* object)
{
    return object->source == TORIRS_HOST_MODEL_SPOTANIM && object->model_id >= 0
               ? Configs_Spotanim(core->configs, object->model_id)
               : NULL;
}

/* -1: it plays none. */
static int
get_object_sequence(
    struct GameCore* core,
    struct PluginObject const* object)
{
    struct ToriRS_Spotanimtype const* const graphic = get_object_spotanim(core, object);

    return object->seq_id >= 0 ? object->seq_id : graphic ? graphic->seq : -1;
}

/* ---- its look ---- */

/* One that the plugin has made or shipped. NULL: it has no face yet. */
static struct ToriDraw_Model*
build_plugin_model(
    struct PluginGeometry* all,
    struct PluginObject const* object)
{
    struct ToriRS_PluginMesh const* mesh;
    struct PluginAssetModel const* shipped;
    struct ToriDraw_Model* model;

    if( object->source == TORIRS_HOST_MODEL_MESH )
    {
        mesh = PluginGeometry_Mesh(all, object->model_id);
        model = mesh && mesh->face_count > 0 ? ToriRS_PluginMeshBuildModel(mesh) : NULL;
    }
    else
    {
        shipped = PluginGeometry_Model(all, object->model_id);
        model = shipped && shipped->model ? ToriDraw_ModelFromToriRS(shipped->model) : NULL;
    }
    if( !model )
        return NULL;
    for( int i = 0; i < object->recolor_count; i++ )
        ToriDraw_ModelRecolor(model, object->recolor_from[i], object->recolor_to[i]);
    ToriDraw_ModelNoteTextureWants(model);
    ToriDraw_LightModelActor(
        (struct ToriDraw_ModelHandle){ .kind = TORIDRAWMK_MODEL, .u.model.model = model },
        object->contrast,
        object->ambient);
    ToriDraw_ModelCaptureOriginalVertices(model);
    return model;
}

/* 0: there is nothing to show. */
static SceneId
lock_object_asset(
    struct GameCore* core,
    struct PluginObject const* object)
{
    struct SceneRecipe* recipe;
    struct ToriDraw_Model* model;
    SceneId id;

    if( object->model_id < 0 )
        return 0;
    if( object->source == TORIRS_HOST_MODEL_MESH || object->source == TORIRS_HOST_MODEL_ASSET )
    {
        model = build_plugin_model(get_plugin_geometry(core), object);
        return model ? Scene_AddLockedModel(core->scene, model) : 0;
    }
    recipe = ToriMem_Alloc(ToriMem_Plugins(), sizeof(*recipe)); /* too large for a stack */
    assert(recipe);
    Recipe_PluginObject(
        recipe,
        object->model_id,
        get_object_spotanim(core, object),
        &(struct RecipeColours){ .replaced_colours = object->recolor_from,
                                 .new_colours = object->recolor_to,
                                 .colour_count = object->recolor_count,
                                 .contrast = object->contrast,
                                 .ambient = object->ambient });
    id = Scene_LockRecipe(core->scene, recipe);
    ToriMem_Free(ToriMem_Plugins(), recipe);
    return id;
}

/* What it is made of is another. The old look stays until the new one is there.
 */
static void
refresh_plugin_object(
    struct GameCore* core,
    int handle)
{
    struct PluginObject* const object = PluginGeometry_Object(get_plugin_geometry(core), handle);
    SceneId const asset = lock_object_asset(core, object);

    if( object->element_id <= 0 && !asset )
        return;
    if( object->element_id <= 0 )
    {
        object->element_id = GameWorld_NewEntityId(core->world);
        core->plugin_objects->shown[handle].since = core->world->cycle;
    }
    GameCore_SetEntityModel(core, object->element_id, asset);
    core->plugin_objects->shown[handle].asset = asset;
    object->built_geometry_revision =
        PluginGeometry_ObjectRevision(get_plugin_geometry(core), object);
    core->picture_dirty = true;
}

/* A mesh gets its points and faces one by one, and is looked at once before a
 * picture. */
static void
refresh_changed_meshes(struct GameCore* core)
{
    struct PluginGeometry* const all = get_plugin_geometry(core);

    if( !PluginGeometry_TakeDirty(all) )
        return;
    for( int i = 0; i < PLUGIN_GEOMETRY_OBJECTS_MAX; i++ )
    {
        struct PluginObject const* const object = PluginGeometry_Object(all, i);

        if( object &&
            (object->source == TORIRS_HOST_MODEL_MESH ||
             object->source == TORIRS_HOST_MODEL_ASSET) &&
            object->built_geometry_revision != PluginGeometry_ObjectRevision(all, object) )
            refresh_plugin_object(core, i);
    }
}

/* Good for this picture. */
void
GameCore_AddPluginObjects(
    struct GameCore* core,
    struct WorldPainterView* view)
{
    static struct WorldPainterArrow placed[PLUGIN_GEOMETRY_OBJECTS_MAX];
    struct World const* const root = GameWorld_GetRootMap(core->world);
    struct PluginGeometry* all;

    if( !core->plugin_objects )
        return;
    all = get_plugin_geometry(core);
    refresh_changed_meshes(core);
    for( int i = 0; i < core->plugin_objects->removed_count; i++ )
        EntityModels_RemoveModel(
            &core->world->entity_models, core->plugin_objects->removed_entities[i]);
    core->plugin_objects->removed_count = 0;
    view->plugin_objects = placed;
    for( int i = 0; i < PLUGIN_GEOMETRY_OBJECTS_MAX; i++ )
    {
        struct PluginObject const* const object = PluginGeometry_Object(all, i);
        struct EntityModel* const look =
            object && object->active && object->element_id > 0
                ? EntityModels_FindModel(&core->world->entity_models, object->element_id)
                : NULL;
        int const x = look ? (object->tile_x - root->_base_tile_x) * 128 + object->sub_x : -1;
        int const z = look ? (object->tile_z - root->_base_tile_z) * 128 + object->sub_z : -1;

        if( x < 0 || z < 0 || x >= root->_scene_size * 128 || z >= root->_scene_size * 128 )
            continue;
        look->x = x + root->_base_tile_x * 128;
        look->z = z + root->_base_tile_z * 128;
        look->y = Ground_GetHeight(root, x, z, object->level) - object->height;
        look->yaw = object->yaw;
        placed[view->plugin_object_count++] = (struct WorldPainterArrow){
            .entity = object->element_id, .x = x, .z = z, .level = object->level
        };
    }
}

void
GameCore_PosePluginObject(
    struct GameCore* core,
    int entity,
    struct ScenePose* pose)
{
    struct PluginWorldObjects const* const objects = core->plugin_objects;
    int sequence;

    for( int i = 0; objects && i < PLUGIN_GEOMETRY_OBJECTS_MAX; i++ )
    {
        struct PluginObject const* const object = &objects->geometry.objects[i];

        if( !object->in_use || object->element_id != entity )
            continue;
        sequence = get_object_sequence(core, object);
        if( sequence < 0 )
            return;
        pose->base_frame = GameCore_CalculateSequenceFrame(
            &Configs_Seq(core->configs, sequence)->info,
            (uint64_t)core->world->cycle - objects->shown[i].since,
            object->loop != 0);
        pose->base_sequence = pose->base_frame >= 0 ? sequence : -1;
        return;
    }
}

/* ---- objects ---- */

static int
object_create(void* core)
{
    int const handle = PluginGeometry_ObjectClaim(get_plugin_geometry(core));

    if( handle < 0 )
        TORIRS_ERR("plugins: there are %d objects in the world\n", PLUGIN_GEOMETRY_OBJECTS_MAX);
    return handle;
}

/* v3's rule: what is asked of one that is gone does nothing. */
static struct PluginObject*
get_object(
    void* core,
    int handle)
{
    return PluginGeometry_Object(get_plugin_geometry(core), handle);
}

static void
remove_entity_with_next_picture(
    struct PluginWorldObjects* objects,
    int entity)
{
    if( objects->removed_count == objects->removed_capacity )
    {
        objects->removed_capacity = objects->removed_capacity ? objects->removed_capacity * 2 : 16;
        objects->removed_entities = ToriMem_Realloc(
            ToriMem_Plugins(),
            objects->removed_entities,
            (size_t)objects->removed_capacity * sizeof(*objects->removed_entities));
        assert(objects->removed_entities);
    }
    objects->removed_entities[objects->removed_count++] = entity;
}

static void
object_destroy(
    void* user,
    int handle)
{
    struct GameCore* const core = user;
    struct PluginObject* const object = get_object(core, handle);

    if( !object )
        return;
    if( object->element_id > 0 )
        remove_entity_with_next_picture(core->plugin_objects, object->element_id);
    PluginGeometry_ObjectRelease(get_plugin_geometry(core), handle);
    core->picture_dirty = true;
}

static void
object_set_model(
    void* core,
    int handle,
    int source,
    int id)
{
    struct PluginObject* const object = get_object(core, handle);

    if( !object || (object->source == source && object->model_id == id) )
        return;
    object->source = source;
    object->model_id = id;
    refresh_plugin_object(core, handle);
}

static void
object_recolor(
    void* core,
    int handle,
    int from,
    int to)
{
    struct PluginObject* const object = get_object(core, handle);

    if( !object || object->recolor_count >= TORIRS_PLUGIN_OBJECT_RECOLORS_MAX )
        return;
    object->recolor_from[object->recolor_count] = from;
    object->recolor_to[object->recolor_count++] = to;
    refresh_plugin_object(core, handle);
}

static void
object_clear_recolors(
    void* core,
    int handle)
{
    struct PluginObject* const object = get_object(core, handle);

    if( !object || object->recolor_count == 0 )
        return;
    object->recolor_count = 0;
    refresh_plugin_object(core, handle);
}

static void
object_set_light(
    void* core,
    int handle,
    int ambient,
    int contrast)
{
    struct PluginObject* const object = get_object(core, handle);

    if( !object || (object->ambient == ambient && object->contrast == contrast) )
        return;
    object->ambient = ambient;
    object->contrast = contrast;
    refresh_plugin_object(core, handle);
}

static void
object_set_anim(
    void* user,
    int handle,
    int sequence,
    int loop)
{
    struct GameCore* const core = user;
    struct PluginObject* const object = get_object(core, handle);

    if( !object || (object->seq_id == sequence && object->loop == (loop != 0)) )
        return;
    object->seq_id = sequence;
    object->loop = loop != 0;
    core->plugin_objects->shown[handle].since = core->world->cycle;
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
    struct PluginObject* const object = get_object(user, handle);

    if( !object )
        return;
    object->tile_x = x >> 7;
    object->tile_z = z >> 7;
    object->sub_x = x & 127;
    object->sub_z = z & 127;
    object->level = level;
    object->height = height;
    object->yaw = yaw;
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
    struct PluginObject* const object = get_object(user, handle);

    if( !object )
        return;
    object->active = active != 0;
    ((struct GameCore*)user)->picture_dirty = true;
}

static int
object_ready(
    void* user,
    int handle)
{
    struct GameCore* const core = user;
    struct PluginObject const* const object = get_object(core, handle);
    SceneId const asset = object ? core->plugin_objects->shown[handle].asset : 0;

    return object && object->element_id > 0 && asset && Scene_GetAsset(core->scene, asset);
}

static int
object_element(
    void* core,
    int handle)
{
    return object_ready(core, handle) ? get_object(core, handle)->element_id : -1;
}

static int
object_hit(
    void* user,
    int handle)
{
    struct GameCore* const core = user;
    struct PluginObject const* const object = get_object(core, handle);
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
    int const handle = PluginGeometry_MeshClaim(get_plugin_geometry(core));

    if( handle < 0 )
        TORIRS_ERR("plugins: there are %d meshes\n", PLUGIN_GEOMETRY_MESHES_MAX);
    return handle;
}

static void
mesh_destroy(
    void* core,
    int handle)
{
    struct ToriRS_PluginMesh* const mesh = PluginGeometry_Mesh(get_plugin_geometry(core), handle);

    if( !mesh )
        return;
    ToriRS_PluginMeshRelease(mesh);
    PluginGeometry_MarkDirty(get_plugin_geometry(core));
}

static int
mesh_vertex(
    void* core,
    int handle,
    int x,
    int y,
    int z)
{
    struct ToriRS_PluginMesh* const mesh = PluginGeometry_Mesh(get_plugin_geometry(core), handle);
    int at;

    if( !mesh || mesh->vertex_count >= TORIRS_PLUGIN_MESH_VERTICES_MAX )
        return -1;
    assert(x >= INT16_MIN && x <= INT16_MAX);
    assert(y >= INT16_MIN && y <= INT16_MAX);
    assert(z >= INT16_MIN && z <= INT16_MAX);
    at = mesh->vertex_count;
    ToriRS_PluginMeshGrow(mesh, 0, at + 1);
    mesh->vertices_x[at] = (int16_t)x;
    mesh->vertices_y[at] = (int16_t)y;
    mesh->vertices_z[at] = (int16_t)z;
    mesh->vertex_count++;
    mesh->revision++;
    PluginGeometry_MarkDirty(get_plugin_geometry(core));
    return at;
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
    struct ToriRS_PluginMesh* const mesh = PluginGeometry_Mesh(get_plugin_geometry(core), handle);
    int at;

    if( !mesh || mesh->face_count >= TORIRS_PLUGIN_MESH_FACES_MAX )
        return -1;
    assert(a >= 0 && a < mesh->vertex_count);
    assert(b >= 0 && b < mesh->vertex_count);
    assert(c >= 0 && c < mesh->vertex_count);
    at = mesh->face_count;
    ToriRS_PluginMeshGrow(mesh, 1, at + 1);
    mesh->face_a[at] = (int16_t)a;
    mesh->face_b[at] = (int16_t)b;
    mesh->face_c[at] = (int16_t)c;
    mesh->face_color[at] = (uint16_t)hsl;
    mesh->face_alpha[at] = (uint8_t)alpha;
    mesh->face_count++;
    mesh->revision++;
    PluginGeometry_MarkDirty(get_plugin_geometry(core));
    return at;
}

static void
model_release(
    void* core,
    int handle)
{
    struct PluginAssetModel const* const shipped =
        PluginGeometry_Model(get_plugin_geometry(core), handle);

    if( !shipped )
        return;
    if( shipped->model )
        ToriRS_ModelFree(shipped->model);
    PluginGeometry_ModelRelease(get_plugin_geometry(core), handle);
}

/* The plugin has named the file: that it is no model is an answer. */
static int
model_publish(
    void* core,
    int handle,
    void const* data,
    int size)
{
    struct RSCache_Model* const read =
        size > 0 ? RSCache_ModelSetDecode(&RSCACHE_MODEL_SET_SNIFF, data, size, NULL) : NULL;

    if( !read )
        return 0;
    model_release(core, handle);
    PluginGeometry_ModelPublish(get_plugin_geometry(core), handle, ToriRS_ModelFromRSCache(read));
    RSCache_ModelFree(read);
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

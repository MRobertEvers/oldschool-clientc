/* The tables of handles are v3's (plugin/plugin_geometry.h). */
#include "pluginobjects/plugin_objects.h"

#include "engine/torirs_types.h"
#include "mem/torirs_mem.h"
#include "plugin/plugin_geometry.h"
#include "toridraw.h"

#include <assert.h>

struct PluginObjects
{
    struct PluginGeometry geometry;
    /* By the object's handle. */
    struct
    {
        int asset;
        uint64_t sequence_start; /* World's cycle */
    } drawn[PLUGIN_GEOMETRY_OBJECTS_MAX];
    int* removed_entities;
    int removed_count;
    int removed_capacity;
};

struct PluginObjects*
PluginObjects_New(void)
{
    struct PluginObjects* const o = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*o));

    assert(o);
    return o;
}

void
PluginObjects_Free(struct PluginObjects* o)
{
    if( !o )
        return;
    for( int i = 0; i < PLUGIN_GEOMETRY_MODELS_MAX; i++ )
        ToriRS_ModelFree(o->geometry.models[i].model);
    for( int i = 0; i < PLUGIN_GEOMETRY_MESHES_MAX; i++ )
        ToriRS_PluginMeshRelease(&o->geometry.meshes[i]);
    ToriMem_Free(ToriMem_Plugins(), o->removed_entities);
    ToriMem_Free(ToriMem_Plugins(), o);
}

/* v3's functions that only read take one that can be changed, too. */
static struct PluginGeometry*
get_geometry(struct PluginObjects const* o)
{
    assert(o);
    return (struct PluginGeometry*)&o->geometry;
}

/* ---- objects ---- */

int
PluginObjects_CreateObject(struct PluginObjects* o)
{
    return PluginGeometry_ObjectClaim(get_geometry(o));
}

static void
add_removed_entity(
    struct PluginObjects* o,
    int entity)
{
    if( o->removed_count == o->removed_capacity )
    {
        o->removed_capacity = o->removed_capacity ? o->removed_capacity * 2 : 16;
        o->removed_entities = ToriMem_Realloc(
            ToriMem_Plugins(),
            o->removed_entities,
            (size_t)o->removed_capacity * sizeof(*o->removed_entities));
        assert(o->removed_entities);
    }
    o->removed_entities[o->removed_count++] = entity;
}

bool
PluginObjects_DestroyObject(
    struct PluginObjects* o,
    int handle)
{
    struct PluginObject const* const object = PluginObjects_FindObject(o, handle);

    if( !object )
        return false;
    if( object->element_id > 0 )
        add_removed_entity(o, object->element_id);
    PluginGeometry_ObjectRelease(&o->geometry, handle);
    return true;
}

struct PluginObject const*
PluginObjects_FindObject(
    struct PluginObjects const* o,
    int handle)
{
    return PluginGeometry_Object(get_geometry(o), handle);
}

int
PluginObjects_FindByEntity(
    struct PluginObjects const* o,
    int entity)
{
    assert(o);
    assert(entity > 0);
    for( int i = 0; i < PLUGIN_GEOMETRY_OBJECTS_MAX; i++ )
        if( o->geometry.objects[i].in_use && o->geometry.objects[i].element_id == entity )
            return i;
    return -1;
}

bool
PluginObjects_SetModel(
    struct PluginObjects* o,
    int handle,
    int source,
    int id)
{
    struct PluginObject* const object = PluginGeometry_Object(get_geometry(o), handle);

    if( !object || (object->source == source && object->model_id == id) )
        return false;
    object->source = source;
    object->model_id = id;
    return true;
}

bool
PluginObjects_AddRecolor(
    struct PluginObjects* o,
    int handle,
    int from,
    int to)
{
    struct PluginObject* const object = PluginGeometry_Object(get_geometry(o), handle);

    if( !object || object->recolor_count >= TORIRS_PLUGIN_OBJECT_RECOLORS_MAX )
        return false;
    object->recolor_from[object->recolor_count] = from;
    object->recolor_to[object->recolor_count++] = to;
    return true;
}

bool
PluginObjects_ClearRecolors(
    struct PluginObjects* o,
    int handle)
{
    struct PluginObject* const object = PluginGeometry_Object(get_geometry(o), handle);

    if( !object || object->recolor_count == 0 )
        return false;
    object->recolor_count = 0;
    return true;
}

bool
PluginObjects_SetLight(
    struct PluginObjects* o,
    int handle,
    int ambient,
    int contrast)
{
    struct PluginObject* const object = PluginGeometry_Object(get_geometry(o), handle);

    if( !object || (object->ambient == ambient && object->contrast == contrast) )
        return false;
    object->ambient = ambient;
    object->contrast = contrast;
    return true;
}

bool
PluginObjects_SetSequence(
    struct PluginObjects* o,
    int handle,
    int sequence,
    bool loop,
    uint64_t cycle)
{
    struct PluginObject* const object = PluginGeometry_Object(get_geometry(o), handle);

    if( !object || (object->seq_id == sequence && object->loop == loop) )
        return false;
    object->seq_id = sequence;
    object->loop = loop;
    o->drawn[handle].sequence_start = cycle;
    return true;
}

bool
PluginObjects_SetPosition(
    struct PluginObjects* o,
    int handle,
    int x,
    int z,
    int level,
    int height,
    int yaw)
{
    struct PluginObject* const object = PluginGeometry_Object(get_geometry(o), handle);

    if( !object )
        return false;
    object->tile_x = x >> 7;
    object->tile_z = z >> 7;
    object->sub_x = x & 127;
    object->sub_z = z & 127;
    object->level = level;
    object->height = height;
    object->yaw = yaw;
    return true;
}

bool
PluginObjects_SetActive(
    struct PluginObjects* o,
    int handle,
    bool active)
{
    struct PluginObject* const object = PluginGeometry_Object(get_geometry(o), handle);

    if( !object )
        return false;
    object->active = active;
    return true;
}

/* ---- what is drawn of them ---- */

void
PluginObjects_SetAsset(
    struct PluginObjects* o,
    int handle,
    int entity,
    int asset,
    uint64_t cycle)
{
    struct PluginObject* const object = PluginGeometry_Object(get_geometry(o), handle);

    assert(object);
    assert(entity > 0);
    if( object->element_id <= 0 )
        o->drawn[handle].sequence_start = cycle;
    object->element_id = entity;
    object->built_geometry_revision = PluginGeometry_ObjectRevision(&o->geometry, object);
    o->drawn[handle].asset = asset;
}

int
PluginObjects_GetAsset(
    struct PluginObjects const* o,
    int handle)
{
    assert(PluginObjects_FindObject(o, handle));
    return o->drawn[handle].asset;
}

uint64_t
PluginObjects_GetSequenceStart(
    struct PluginObjects const* o,
    int handle)
{
    assert(PluginObjects_FindObject(o, handle));
    return o->drawn[handle].sequence_start;
}

static bool
is_made_by_a_plugin(struct PluginObject const* object)
{
    return object->source == TORIRS_HOST_MODEL_MESH || object->source == TORIRS_HOST_MODEL_ASSET;
}

int
PluginObjects_NextOutdated(
    struct PluginObjects* o,
    int after)
{
    assert(o);
    assert(after >= -1);
    if( after < 0 && !PluginGeometry_TakeDirty(&o->geometry) )
        return -1;
    for( int i = after + 1; i < PLUGIN_GEOMETRY_OBJECTS_MAX; i++ )
    {
        struct PluginObject const* const object = PluginObjects_FindObject(o, i);

        if( object && is_made_by_a_plugin(object) &&
            object->built_geometry_revision != PluginGeometry_ObjectRevision(&o->geometry, object) )
            return i;
    }
    return -1;
}

bool
PluginObjects_NextRemoved(
    struct PluginObjects* o,
    int* entity)
{
    assert(o);
    assert(entity);
    if( o->removed_count == 0 )
        return false;
    *entity = o->removed_entities[--o->removed_count];
    return true;
}

bool
PluginObjects_NextPlace(
    struct PluginObjects const* o,
    struct PluginObjectArea area,
    struct PluginObjectPlace* place)
{
    assert(o);
    assert(place);
    assert(place->handle >= -1);
    for( int i = place->handle + 1; i < PLUGIN_GEOMETRY_OBJECTS_MAX; i++ )
    {
        struct PluginObject const* const object = &o->geometry.objects[i];
        int x;
        int z;

        if( !object->in_use || !object->active || object->element_id <= 0 )
            continue;
        x = (object->tile_x - area.x) * 128 + object->sub_x;
        z = (object->tile_z - area.z) * 128 + object->sub_z;
        if( x < 0 || z < 0 || x >= area.size * 128 || z >= area.size * 128 )
            continue;
        *place = (struct PluginObjectPlace){ .handle = i,
                                             .entity = object->element_id,
                                             .x = x,
                                             .z = z,
                                             .level = object->level,
                                             .height = object->height,
                                             .yaw = object->yaw };
        return true;
    }
    return false;
}

struct ToriDraw_Model*
PluginObjects_BuildMeshModel(
    struct PluginObjects const* o,
    int handle)
{
    struct PluginObject const* const object = PluginObjects_FindObject(o, handle);
    struct ToriRS_PluginMesh const* mesh;

    assert(object);
    if( object->source != TORIRS_HOST_MODEL_MESH )
        return NULL;
    mesh = PluginGeometry_Mesh(get_geometry(o), object->model_id);
    return mesh && mesh->face_count > 0 ? ToriRS_PluginMeshBuildModel(mesh) : NULL;
}

struct ToriRS_Model const*
PluginObjects_FindShippedModel(
    struct PluginObjects const* o,
    int handle)
{
    struct PluginObject const* const object = PluginObjects_FindObject(o, handle);
    struct PluginAssetModel const* shipped;

    assert(object);
    if( object->source != TORIRS_HOST_MODEL_ASSET )
        return NULL;
    shipped = PluginGeometry_Model(get_geometry(o), object->model_id);
    return shipped ? shipped->model : NULL;
}

void
PluginObjects_LightModel(
    struct PluginObjects const* o,
    int handle,
    struct ToriDraw_Model* model)
{
    struct PluginObject const* const object = PluginObjects_FindObject(o, handle);

    assert(object);
    assert(model);
    for( int i = 0; i < object->recolor_count; i++ )
        ToriDraw_ModelRecolor(model, object->recolor_from[i], object->recolor_to[i]);
    ToriDraw_LightModelActor(
        (struct ToriDraw_ModelHandle){ .kind = TORIDRAWMK_MODEL, .u.model.model = model },
        object->contrast,
        object->ambient);
    ToriDraw_ModelCaptureOriginalVertices(model);
}

/* ---- meshes ---- */

int
PluginObjects_CreateMesh(struct PluginObjects* o)
{
    return PluginGeometry_MeshClaim(get_geometry(o));
}

void
PluginObjects_DestroyMesh(
    struct PluginObjects* o,
    int handle)
{
    struct ToriRS_PluginMesh* const mesh = PluginGeometry_Mesh(get_geometry(o), handle);

    if( !mesh )
        return;
    ToriRS_PluginMeshRelease(mesh);
    PluginGeometry_MarkDirty(&o->geometry);
}

int
PluginObjects_AddVertex(
    struct PluginObjects* o,
    int handle,
    int x,
    int y,
    int z)
{
    struct ToriRS_PluginMesh* const mesh = PluginGeometry_Mesh(get_geometry(o), handle);
    int index;

    if( !mesh || mesh->vertex_count >= TORIRS_PLUGIN_MESH_VERTICES_MAX )
        return -1;
    assert(x >= INT16_MIN && x <= INT16_MAX);
    assert(y >= INT16_MIN && y <= INT16_MAX);
    assert(z >= INT16_MIN && z <= INT16_MAX);
    index = mesh->vertex_count;
    ToriRS_PluginMeshGrow(mesh, 0, index + 1);
    mesh->vertices_x[index] = (int16_t)x;
    mesh->vertices_y[index] = (int16_t)y;
    mesh->vertices_z[index] = (int16_t)z;
    mesh->vertex_count++;
    mesh->revision++;
    PluginGeometry_MarkDirty(&o->geometry);
    return index;
}

int
PluginObjects_AddFace(
    struct PluginObjects* o,
    int handle,
    int a,
    int b,
    int c,
    int hsl,
    int alpha)
{
    struct ToriRS_PluginMesh* const mesh = PluginGeometry_Mesh(get_geometry(o), handle);
    int index;

    if( !mesh || mesh->face_count >= TORIRS_PLUGIN_MESH_FACES_MAX )
        return -1;
    assert(a >= 0 && a < mesh->vertex_count);
    assert(b >= 0 && b < mesh->vertex_count);
    assert(c >= 0 && c < mesh->vertex_count);
    index = mesh->face_count;
    ToriRS_PluginMeshGrow(mesh, 1, index + 1);
    mesh->face_a[index] = (int16_t)a;
    mesh->face_b[index] = (int16_t)b;
    mesh->face_c[index] = (int16_t)c;
    mesh->face_color[index] = (uint16_t)hsl;
    mesh->face_alpha[index] = (uint8_t)alpha;
    mesh->face_count++;
    mesh->revision++;
    PluginGeometry_MarkDirty(&o->geometry);
    return index;
}

/* ---- models that a plugin ships ---- */

void
PluginObjects_SetShippedModel(
    struct PluginObjects* o,
    int handle,
    struct ToriRS_Model* model)
{
    assert(model);
    PluginObjects_RemoveShippedModel(o, handle);
    PluginGeometry_ModelPublish(&o->geometry, handle, model);
}

void
PluginObjects_RemoveShippedModel(
    struct PluginObjects* o,
    int handle)
{
    struct PluginAssetModel const* const shipped = PluginGeometry_Model(get_geometry(o), handle);

    if( !shipped )
        return;
    if( shipped->model )
        ToriRS_ModelFree(shipped->model);
    PluginGeometry_ModelRelease(&o->geometry, handle);
}

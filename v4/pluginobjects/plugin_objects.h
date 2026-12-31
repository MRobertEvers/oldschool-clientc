#ifndef V4_PLUGINOBJECTS_PLUGIN_OBJECTS_H
#define V4_PLUGINOBJECTS_PLUGIN_OBJECTS_H

/*
 * The objects that plugins put into the world, and the models for them that plugins make (a mesh,
 * vertex by vertex) or ship (a file, which the caller decodes). It keeps what the plugins asked
 * for, says where each object stands in an area, and makes the models that are not in the cache. It
 * draws nothing: the caller gives each object an entity and an asset, and draws that.
 *
 *     handle = PluginObjects_CreateObject(o)
 *     if( PluginObjects_SetModel(o, handle, ...) ) build its asset; PluginObjects_SetAsset(...)
 *     before a picture:
 *         while( (handle = PluginObjects_NextOutdated(o, handle)) >= 0 ) the same
 *         while( PluginObjects_NextRemoved(o, &entity) ) remove the entity
 *         while( PluginObjects_NextPlace(o, area, &place) ) draw it there
 *
 * v3's rule: what is asked of an object, a mesh or a model that is gone does nothing.
 */
#include <stdbool.h>
#include <stdint.h>

struct PluginObject; /* plugin/plugin_geometry.h */
struct PluginObjects;
struct ToriDraw_Model;
struct ToriRS_Model;

/* About 100 kB: make it when a plugin first needs it. */
struct PluginObjects*
PluginObjects_New(void);
void
PluginObjects_Free(struct PluginObjects* o); /* NULL is fine */

/* ---- objects ---- */

/* Returns its handle; -1: there are too many. */
int
PluginObjects_CreateObject(struct PluginObjects* o);
/* Its entity stays until PluginObjects_NextRemoved, for the last picture still names it. False: it
 * was gone already. */
bool
PluginObjects_DestroyObject(
    struct PluginObjects* o,
    int handle);
/* NULL: it is gone. `element_id` is its entity; not above 0: it has none. */
struct PluginObject const*
PluginObjects_FindObject(
    struct PluginObjects const* o,
    int handle);
/* The handle of the object with this entity. -1: no object has it. */
int
PluginObjects_FindByEntity(
    struct PluginObjects const* o,
    int entity);

/* These return true if its asset must be built again. `source`: enum ToriRS_HostModelSource. */
bool
PluginObjects_SetModel(
    struct PluginObjects* o,
    int handle,
    int source,
    int id);
bool
PluginObjects_AddRecolor(
    struct PluginObjects* o,
    int handle,
    int from,
    int to);
bool
PluginObjects_ClearRecolors(
    struct PluginObjects* o,
    int handle);
bool
PluginObjects_SetLight(
    struct PluginObjects* o,
    int handle,
    int ambient,
    int contrast);

/* These return true if the picture may be another. `cycle`: World's, at which the sequence
 * begins. */
bool
PluginObjects_SetSequence(
    struct PluginObjects* o,
    int handle,
    int sequence,
    bool loop,
    uint64_t cycle);
/* `x` and `z`: 128 for each tile of the world. `height`: above the ground. */
bool
PluginObjects_SetPosition(
    struct PluginObjects* o,
    int handle,
    int x,
    int z,
    int level,
    int height,
    int yaw);
bool
PluginObjects_SetActive(
    struct PluginObjects* o,
    int handle,
    bool active);

/* ---- what is drawn of them ---- */

/* The object is drawn as `entity` with `asset` (0: none), which was built from what it asks for
 * now. With its first entity its sequence begins, at `cycle`. */
void
PluginObjects_SetAsset(
    struct PluginObjects* o,
    int handle,
    int entity,
    int asset,
    uint64_t cycle);
int
PluginObjects_GetAsset(
    struct PluginObjects const* o,
    int handle);
uint64_t
PluginObjects_GetSequenceStart(
    struct PluginObjects const* o,
    int handle);

/* The next object whose mesh or shipped model was changed after its asset was built. Begin with
 * -1; returns -1 when there are no more. A mesh is changed vertex by vertex, so ask once before a
 * picture. */
int
PluginObjects_NextOutdated(
    struct PluginObjects* o,
    int after);
/* An entity whose object was destroyed. False: there are no more. */
bool
PluginObjects_NextRemoved(
    struct PluginObjects* o,
    int* entity);

/* In tiles of the world. */
struct PluginObjectArea
{
    int x; /* its corner */
    int z;
    int size;
};
struct PluginObjectPlace
{
    int handle; /* -1 to begin with */
    int entity;
    int x; /* 128 for each tile, from the area's corner */
    int z;
    int level;
    int height; /* above the ground */
    int yaw;
};
/* The next active object with an entity that stands in `area`. False: there are no more. */
bool
PluginObjects_NextPlace(
    struct PluginObjects const* o,
    struct PluginObjectArea area,
    struct PluginObjectPlace* place);

/* For an object whose source is a mesh or a shipped model: one of these is what its model is made
 * from. NULL: it has no face yet, is gone, or is the other kind. The caller owns the mesh's. */
struct ToriDraw_Model*
PluginObjects_BuildMeshModel(
    struct PluginObjects const* o,
    int handle);
struct ToriRS_Model const*
PluginObjects_FindShippedModel(
    struct PluginObjects const* o,
    int handle);
/* Colours and lights such a model as the object asks for. */
void
PluginObjects_LightModel(
    struct PluginObjects const* o,
    int handle,
    struct ToriDraw_Model* model);

/* ---- meshes ---- */

/* Returns its handle; -1: there are too many. */
int
PluginObjects_CreateMesh(struct PluginObjects* o);
void
PluginObjects_DestroyMesh(
    struct PluginObjects* o,
    int handle);
/* Returns its index; -1: the mesh is full. */
int
PluginObjects_AddVertex(
    struct PluginObjects* o,
    int handle,
    int x,
    int y,
    int z);
/* Between three vertices of the mesh. Returns its index; -1: the mesh is full. */
int
PluginObjects_AddFace(
    struct PluginObjects* o,
    int handle,
    int a,
    int b,
    int c,
    int hsl,
    int alpha);

/* ---- models that a plugin ships ---- */

/* Takes ownership of `model`, instead of the last one. */
void
PluginObjects_SetShippedModel(
    struct PluginObjects* o,
    int handle,
    struct ToriRS_Model* model);
void
PluginObjects_RemoveShippedModel(
    struct PluginObjects* o,
    int handle);

#endif

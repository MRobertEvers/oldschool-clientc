/*
 * Plugin-owned scene objects and meshes: create, recolour, animate, place.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"

/* Private to this unit, declared up front so definition order is free. */
static void
app_plugin_object_sync(
    struct App* app,
    int handle);
static struct ToriDraw_Model*
app_plugin_object_build_model(
    struct App* app,
    struct PluginObject const* obj);
static void
app_plugin_object_teardown(
    struct App* app,
    struct PluginObject* obj);
static int
app_plugin_object_scene_pos(
    struct App* app,
    struct PluginObject const* obj,
    int* out_world_x,
    int* out_world_z,
    int* out_world_y);

/*
 * Reconcile one plugin object's live element with its intent.
 *
 * Called after every mutation and after a scene rebuild, and cheap when
 * nothing moved -- which matters, because the natural way to write a plugin is
 * to restate the whole intent every tick.
 */
static void
app_plugin_object_sync(
    struct App* app,
    int handle)
{
    struct PluginObject* obj = PluginGeometry_Object(app->plugin_geometry, handle);
    int world_x;
    int world_z;
    int world_y;

    assert(app);
    if( !obj )
        return;

    /* A change to what the MODEL is made of cannot be applied in place. */
    if( obj->element_id >= 0 &&
        (obj->built_source != obj->source || obj->built_model_id != obj->model_id ||
         obj->built_recolor_stamp != PluginObject_RecolorStamp(obj) ||
         obj->built_geometry_revision != PluginGeometry_ObjectRevision(app->plugin_geometry, obj)) )
        app_plugin_object_teardown(app, obj);

    /* Nothing to draw yet, or nothing to draw at all. */
    if( obj->model_id < 0 || !app->world )
        return;

    if( !app_plugin_object_scene_pos(app, obj, &world_x, &world_z, &world_y) )
    {
        /* Walked off the scene. The intent survives -- the absolute tile is
         * still meaningful and the object comes back when the scene does. */
        if( obj->element_id >= 0 )
            app_plugin_object_teardown(app, obj);
        return;
    }

    if( obj->element_id < 0 )
    {
        if( obj->load_pending )
            return;
        /* One task per object per attempt. Without the latch a plugin polling
         * an object whose model is still loading would queue a task every
         * frame, and the packet queue is serial. */
        obj->load_pending = 1;
        struct Task_SpawnContinuation* task = app_spawn_continuation_new(app, APP_SPAWN_PLUGIN_OBJECT, 0, 0, 0);
        task->plugin_object = handle;
        app_spawn_continuation(app, task);
        return;
    }

    /* Live: position, orientation, level and visibility are applied in place. */
    ToriDraw_SceneElementSetPosition(
        app->scene, obj->element_id, world_x, world_y, world_z, obj->yaw);
    if( obj->world_index >= 0 )
    {
        struct WorldEntity_PluginObject* we =
            World_EntityPoolGet(&app->world->entities.plugin_object, obj->world_index);
        if( we )
        {
            we->level = obj->level;
            we->orientation.yaw = (uint16_t)obj->yaw;
            we->orientation.dst_yaw = (uint16_t)obj->yaw;
            World_DrawPositionSet(&we->draw_position, world_x, world_z);
            we->draw_position.y = (uint32_t)world_y;
        }
        World_PluginObjectSetActive(app->world, obj->world_index, obj->active != 0);
    }
    RedrawRequest_Raise(&app->redraw_request);
}

/*
 * Every plugin object, re-placed against a scene that has just been rebuilt.
 *
 * A rebuild frees every dynamic scene element, so the live half of each record
 * is already gone by the time this runs; what is left is the intent, keyed on
 * an ABSOLUTE tile, which is exactly the thing a rebuild does not invalidate.
 * That is the whole reason the plugin contract speaks in absolute tiles.
 */
void
app_plugin_objects_rebuild(struct App* app)
{
    assert(app);
    assert(app->plugin_geometry);
    for( int i = 0; i < PLUGIN_GEOMETRY_OBJECTS_MAX; i++ )
    {
        struct PluginObject* obj = PluginGeometry_Object(app->plugin_geometry, i);
        if( !obj )
            continue;
        PluginObject_ForgetBuilt(obj);
        obj->load_pending = 0;
        app_plugin_object_sync(app, i);
    }
}

/*
 * Objects standing on a mesh that has been re-authored, rebuilt.
 *
 * Once a frame rather than on every mesh_vertex: authoring a shape is hundreds
 * of appends, and reconciling on each of them would build and throw away
 * hundreds of models to arrive at the one the plugin meant. The dirty flag is
 * what keeps the ordinary frame -- no plugin has touched any geometry -- free.
 *
 * It is also how a SHIPPED model gets on screen at all: its bytes cross the IO
 * queue, so an object pointed at one is created before there is anything to
 * build, and the arrival is what this notices.
 */
void
app_plugin_geometry_settle(struct App* app)
{
    assert(app);
    assert(app->plugin_geometry);
    if( !PluginGeometry_TakeDirty(app->plugin_geometry) )
        return;
    for( int i = 0; i < PLUGIN_GEOMETRY_OBJECTS_MAX; i++ )
    {
        struct PluginObject* obj = PluginGeometry_Object(app->plugin_geometry, i);
        if( !obj )
            continue;
        if( obj->source != TORIRS_HOST_MODEL_MESH && obj->source != TORIRS_HOST_MODEL_ASSET )
            continue;
        if( obj->element_id >= 0 &&
            obj->built_geometry_revision == PluginGeometry_ObjectRevision(app->plugin_geometry, obj) )
            continue;
        app_plugin_object_sync(app, i);
    }
}

/* ---- the engine seam the plugin host holds (declared in the bridge) ---- */

/*
 * Decode a plugin's model file and hold it at `handle`.
 *
 * RSCACHE_MODEL_SET_SNIFF names the format by the file's own trailer magic
 * (OB2 / OB3 / V2 / V3) and never consults the booted revision's profile,
 * which is the property that makes a shipped model portable: one file decodes
 * the same way under every cache this client boots. Nothing here may key off
 * app->provider for that reason.
 *
 * Returns 0 for bytes that are not a model. Not an assert: the plugin named a
 * file, and being told "that will not decode" is an answer it has to be able
 * to get.
 */
int
app_plugin_model_publish(
    void* user,
    int handle,
    void const* data,
    int size)
{
    struct App* app = (struct App*)user;
    struct PluginAssetModel* shipped;
    struct RSCache_Model* decoded;
    struct ToriRS_Model* model;

    assert(app);
    assert(data);
    if( handle < 0 || handle >= PLUGIN_GEOMETRY_MODELS_MAX )
        return 0;
    if( size <= 0 )
        return 0;

    decoded = RSCache_ModelSetDecode(&RSCACHE_MODEL_SET_SNIFF, (uint8_t const*)data, size, NULL);
    if( !decoded )
        return 0;

    shipped = PluginGeometry_ModelSlot(app->plugin_geometry, handle);
    /* A republish of the same slot replaces what was there; the objects
     * standing on it rebuild on the revision change. */
    if( shipped->model )
        ToriRS_ModelFree(shipped->model);
    model = ToriRS_ModelFromRSCache(decoded);
    RSCache_ModelFree(decoded);
    PluginGeometry_ModelPublish(app->plugin_geometry, handle, model);

    RedrawRequest_Raise(&app->redraw_request);
    return model != NULL;
}

void
app_plugin_model_release(
    void* user,
    int handle)
{
    struct App* app = (struct App*)user;
    struct PluginAssetModel* shipped;

    assert(app);
    shipped = PluginGeometry_Model(app->plugin_geometry, handle);
    if( !shipped )
        return;
    if( shipped->model )
        ToriRS_ModelFree(shipped->model);
    /* Objects built from it are still standing; the settle takes them down. */
    PluginGeometry_ModelRelease(app->plugin_geometry, handle);
    RedrawRequest_Raise(&app->redraw_request);
}

/*
 * Geometry a plugin built itself.
 *
 * The reason this exists at all is that a cache id is not portable. A plugin
 * that stands a beam of light over a drop by naming model 43330 is naming a
 * number that means that beam in one revision, means something else in
 * another, and is absent from most -- so the plugin works on the cache it was
 * written against and silently draws a crate, or nothing, on the rest. An
 * authored mesh has no such dependency: it is the same triangles wherever it
 * is drawn.
 *
 * The table is the App's rather than the host's because only this side can
 * turn a mesh into something drawable, and the arrays grow on append because
 * the api ceilings are a limit and not a size.
 */
int
app_plugin_mesh_create(void* user)
{
    struct App* app = (struct App*)user;
    int handle;

    assert(app);
    /* Revisions start at 1 so that 0 can mean "stands on no mesh", which is
     * what PluginGeometry_ObjectRevision answers for a destroyed one -- and
     * what tears the objects still standing on it down. */
    handle = PluginGeometry_MeshClaim(app->plugin_geometry);
    if( handle >= 0 )
        return handle;
    TORIRS_ERR("plugin: mesh table full (%d); mesh_create refused\n", PLUGIN_GEOMETRY_MESHES_MAX);
    return -1;
}

void
app_plugin_mesh_destroy(
    void* user,
    int handle)
{
    struct App* app = (struct App*)user;
    struct ToriRS_PluginMesh* mesh;

    assert(app);
    mesh = PluginGeometry_Mesh(app->plugin_geometry, handle);
    if( !mesh )
        return;
    ToriRS_PluginMeshRelease(mesh);
    /* Objects built from it are still standing; the settle takes them down. */
    PluginGeometry_MarkDirty(app->plugin_geometry);
    RedrawRequest_Raise(&app->redraw_request);
}

int
app_plugin_mesh_vertex(
    void* user,
    int handle,
    int x,
    int y,
    int z)
{
    struct App* app = (struct App*)user;
    struct ToriRS_PluginMesh* mesh;
    int index;

    assert(app);
    mesh = PluginGeometry_Mesh(app->plugin_geometry, handle);
    if( !mesh )
        return -1;
    if( mesh->vertex_count >= TORIRS_PLUGIN_MESH_VERTICES_MAX )
    {
        TORIRS_ERR(
            "plugin: mesh %d is at its %d vertex ceiling; mesh_vertex refused\n",
            handle,
            TORIRS_PLUGIN_MESH_VERTICES_MAX);
        return -1;
    }
    /* Model coordinates are 16-bit in every renderer this feeds, so a plugin
     * that computed one outside that range has geometry that would wrap rather
     * than geometry that is merely large. */
    assert(x >= INT16_MIN && x <= INT16_MAX);
    assert(y >= INT16_MIN && y <= INT16_MAX);
    assert(z >= INT16_MIN && z <= INT16_MAX);

    index = mesh->vertex_count;
    ToriRS_PluginMeshGrow(mesh, /*faces=*/0, index + 1);
    mesh->vertices_x[index] = (int16_t)x;
    mesh->vertices_y[index] = (int16_t)y;
    mesh->vertices_z[index] = (int16_t)z;
    mesh->vertex_count = index + 1;
    mesh->revision++;
    PluginGeometry_MarkDirty(app->plugin_geometry);
    return index;
}

int
app_plugin_mesh_face(
    void* user,
    int handle,
    int a,
    int b,
    int c,
    int hsl,
    int alpha)
{
    struct App* app = (struct App*)user;
    struct ToriRS_PluginMesh* mesh;
    int index;

    assert(app);
    mesh = PluginGeometry_Mesh(app->plugin_geometry, handle);
    if( !mesh )
        return -1;
    if( mesh->face_count >= TORIRS_PLUGIN_MESH_FACES_MAX )
    {
        TORIRS_ERR(
            "plugin: mesh %d is at its %d face ceiling; mesh_face refused\n",
            handle,
            TORIRS_PLUGIN_MESH_FACES_MAX);
        return -1;
    }
    /* A face naming a vertex that has not been authored is a plugin bug that
     * would otherwise read past the vertex arrays in the rasteriser, three
     * layers from the call that caused it. */
    assert(a >= 0 && a < mesh->vertex_count);
    assert(b >= 0 && b < mesh->vertex_count);
    assert(c >= 0 && c < mesh->vertex_count);
    assert(hsl >= 0 && hsl <= 0xFFFF);
    assert(alpha >= 0 && alpha <= TORIRS_PLUGIN_MESH_ALPHA_MAX);

    index = mesh->face_count;
    ToriRS_PluginMeshGrow(mesh, /*faces=*/1, index + 1);
    mesh->face_a[index] = (int16_t)a;
    mesh->face_b[index] = (int16_t)b;
    mesh->face_c[index] = (int16_t)c;
    mesh->face_color[index] = (uint16_t)hsl;
    mesh->face_alpha[index] = (uint8_t)alpha;
    mesh->face_count = index + 1;
    mesh->revision++;
    PluginGeometry_MarkDirty(app->plugin_geometry);
    return index;
}

int
app_plugin_object_create(void* user)
{
    struct App* app = (struct App*)user;
    int handle;

    assert(app);
    handle = PluginGeometry_ObjectClaim(app->plugin_geometry);
    if( handle >= 0 )
        return handle;
    TORIRS_ERR(
        "plugin: world-object table full (%d); object_create refused\n", PLUGIN_GEOMETRY_OBJECTS_MAX);
    return -1;
}

void
app_plugin_object_destroy(
    void* user,
    int handle)
{
    struct App* app = (struct App*)user;
    struct PluginObject* obj;

    assert(app);
    obj = PluginGeometry_Object(app->plugin_geometry, handle);
    if( !obj )
        return;
    app_plugin_object_teardown(app, obj);
    PluginGeometry_ObjectRelease(app->plugin_geometry, handle);
    RedrawRequest_Raise(&app->redraw_request);
}

void
app_plugin_object_set_model(
    void* user,
    int handle,
    int source,
    int id)
{
    struct App* app = (struct App*)user;
    struct PluginObject* obj;

    assert(app);
    obj = PluginGeometry_Object(app->plugin_geometry, handle);
    if( !obj )
        return;
    if( obj->source == source && obj->model_id == id )
        return;
    obj->source = source;
    obj->model_id = id;
    app_plugin_object_sync(app, handle);
}

void
app_plugin_object_recolor(
    void* user,
    int handle,
    int hsl_from,
    int hsl_to)
{
    struct App* app = (struct App*)user;
    struct PluginObject* obj;

    assert(app);
    obj = PluginGeometry_Object(app->plugin_geometry, handle);
    if( !obj )
        return;
    if( obj->recolor_count >= TORIRS_PLUGIN_OBJECT_RECOLORS_MAX )
    {
        TORIRS_LOG(
            "plugin: world object %d already carries %d recolour pairs; "
            "the extra one is dropped\n",
            handle,
            TORIRS_PLUGIN_OBJECT_RECOLORS_MAX);
        return;
    }
    obj->recolor_from[obj->recolor_count] = hsl_from;
    obj->recolor_to[obj->recolor_count] = hsl_to;
    obj->recolor_count++;
    app_plugin_object_sync(app, handle);
}

void
app_plugin_object_clear_recolors(
    void* user,
    int handle)
{
    struct App* app = (struct App*)user;
    struct PluginObject* obj;

    assert(app);
    obj = PluginGeometry_Object(app->plugin_geometry, handle);
    if( !obj )
        return;
    obj->recolor_count = 0;
    app_plugin_object_sync(app, handle);
}

void
app_plugin_object_set_anim(
    void* user,
    int handle,
    int seq_id,
    int loop)
{
    struct App* app = (struct App*)user;
    struct PluginObject* obj;

    assert(app);
    obj = PluginGeometry_Object(app->plugin_geometry, handle);
    if( !obj )
        return;
    if( obj->seq_id == seq_id && obj->loop == (loop != 0) )
        return;
    obj->seq_id = seq_id;
    obj->loop = loop != 0;
    /* The sequence is bound onto the element, so a live object takes the new
     * one without the model being rebuilt. */
    if( obj->element_id >= 0 )
    {
        int const bound = app_plugin_object_seq_id(app, obj);
        ToriDraw_SceneElementSetAnimLoop(app->scene, obj->element_id, obj->loop != 0);
        if( bound >= 0 )
            app_world_apply_seq(app, obj->element_id, bound);
        else
            ToriDraw_SceneElementSetAnimation(app->scene, obj->element_id, NULL, true);
        RedrawRequest_Raise(&app->redraw_request);
    }
    else
        app_plugin_object_sync(app, handle);
}

void
app_plugin_object_set_light(
    void* user,
    int handle,
    int ambient,
    int contrast)
{
    struct App* app = (struct App*)user;
    struct PluginObject* obj;

    assert(app);
    obj = PluginGeometry_Object(app->plugin_geometry, handle);
    if( !obj )
        return;
    if( obj->ambient == ambient && obj->contrast == contrast )
        return;
    obj->ambient = ambient;
    obj->contrast = contrast;
    /* Lighting is baked into the face colours, so this is a model change --
     * tear down explicitly, because the built_* stamps do not cover it. */
    if( obj->element_id >= 0 )
        app_plugin_object_teardown(app, obj);
    app_plugin_object_sync(app, handle);
}

void
app_plugin_object_set_position(
    void* user,
    int handle,
    int tile_x,
    int tile_z,
    int level,
    int height,
    int yaw)
{
    struct App* app = (struct App*)user;
    struct PluginObject* obj;

    assert(app);
    obj = PluginGeometry_Object(app->plugin_geometry, handle);
    if( !obj )
        return;
    if( obj->tile_x == tile_x && obj->tile_z == tile_z && obj->level == level &&
        obj->height == height && obj->yaw == yaw && obj->sub_x == 64 && obj->sub_z == 64 )
        return;
    obj->tile_x = tile_x;
    obj->tile_z = tile_z;
    obj->sub_x = 64;
    obj->sub_z = 64;
    obj->level = level;
    obj->height = height;
    obj->yaw = yaw;
    app_plugin_object_sync(app, handle);
}

void
app_plugin_object_set_active(
    void* user,
    int handle,
    int active)
{
    struct App* app = (struct App*)user;
    struct PluginObject* obj;

    assert(app);
    obj = PluginGeometry_Object(app->plugin_geometry, handle);
    if( !obj )
        return;
    if( obj->active == (active != 0) )
        return;
    obj->active = active != 0;
    app_plugin_object_sync(app, handle);
}

int
app_plugin_object_ready(
    void* user,
    int handle)
{
    struct App* app = (struct App*)user;
    struct PluginObject* obj;

    assert(app);
    obj = PluginGeometry_Object(app->plugin_geometry, handle);
    return (obj && obj->element_id >= 0) ? 1 : 0;
}

/*
 * A sub-tile placement: ABSOLUTE fine units (tile * 128 + 0..127), RuneLite's
 * LocalPoint carried to the world. The record keeps the tile and the offset
 * in it apart, so the tile -- what a rebuild does not invalidate -- is still
 * the identity, and a walk across a tile edge is a position change applied in
 * place like any other.
 */
void
app_plugin_object_set_fine_position(
    void* user,
    int handle,
    int fine_x,
    int fine_z,
    int level,
    int height,
    int yaw)
{
    struct App* app = (struct App*)user;
    struct PluginObject* obj;
    int const tile_x = fine_x >> 7;
    int const tile_z = fine_z >> 7;
    int const sub_x = fine_x & 127;
    int const sub_z = fine_z & 127;

    assert(app);
    assert(fine_x >= 0);
    assert(fine_z >= 0);
    /* the host asserted the plugin owns the handle; an owned handle is in use */
    obj = PluginGeometry_Object(app->plugin_geometry, handle);
    assert(obj);
    if( obj->tile_x == tile_x && obj->tile_z == tile_z && obj->sub_x == sub_x && obj->sub_z == sub_z &&
        obj->level == level && obj->height == height && obj->yaw == yaw )
        return;
    obj->tile_x = tile_x;
    obj->tile_z = tile_z;
    obj->sub_x = sub_x;
    obj->sub_z = sub_z;
    obj->level = level;
    obj->height = height;
    obj->yaw = yaw;
    app_plugin_object_sync(app, handle);
}

/* The scene element the object is drawn as, -1 while it is not built (its
 * model loading, off the scene, inactive objects keep theirs). */
int
app_plugin_object_element(
    void* user,
    int handle)
{
    struct App* app = (struct App*)user;
    struct PluginObject* obj;

    assert(app);
    obj = PluginGeometry_Object(app->plugin_geometry, handle);
    assert(obj);
    if( obj->element_id < 0 || !app->scene || !ToriDraw_SceneElementIsLive(app->scene, obj->element_id) )
        return -1;
    return obj->element_id;
}

/*
 * Whether the pointer is on the object's model: the frame's own per-triangle
 * hit test (the render pass's pick, the one the minimenu is built from),
 * which keeps every root hit that names no game entity -- a plugin's object
 * is one -- beside the classified set. RuneLite's
 * Perspective.getClickbox(...).contains(mouse). 0 while the pointer is off
 * the viewport, the set was stamped at another point, or the object is not
 * drawn (inactive, off the scene, not built).
 */
int
app_plugin_object_hit(
    void* user,
    int handle)
{
    struct App* app = (struct App*)user;
    struct PluginObject* obj;
    struct World_PickSet const* set;

    assert(app);
    obj = PluginGeometry_Object(app->plugin_geometry, handle);
    assert(obj);
    if( obj->element_id < 0 || !obj->active )
        return 0;
    set = &App_PresentedView(app)->world_pickset;
    if( !set->mouse_valid || App_PresentedView(app)->pointer_absent )
        return 0;
    for( int i = 0; i < set->unclassified_count; i++ )
        if( set->unclassified[i] == obj->element_id )
            return 1;
    return 0;
}
/*
 * PLUGIN-AUTHORED OBJECTS -- world objects a plugin creates and owns, rather
 * than ones the server spawned: their slots, the models they resolve to, and
 * the bookkeeping that keeps a plugin's object in the scene across a rebuild.
 *
 * A unity fragment of app.c, not a module. It is textually part of app.c's
 * translation unit and included at exactly the point it was cut from, so every
 * helper here stays static and every App field it reads stays where it was.
 * The split is for the reader.
 *
 * The mesh building has left: ToriRS_PluginMeshBuildModel turns a plugin's
 * vertex and face arrays into a model, with no App in sight. What stays is the
 * part that needs one -- which slot, which provider, which scene, and when a
 * stale model has to be rebuilt because the plugin changed its mind.
 *
 * @see src/app.c, src/plugin/torirs_plugin_mesh.h
 */

/*
 * A plugin's model, standing in the scene.
 *
 * Three things have to agree for one of these to draw, and they arrive at
 * different times: the plugin's intent (a model id, a tile, a colour), the
 * cache assets that intent names, and a scene element to hang them on. The
 * record in app->plugin_geometry is the intent; everything below is the
 * machinery that keeps the other two chasing it.
 *
 * The rule that makes it tractable: intent is never applied in place. A change
 * to anything the MODEL is built from tears the element down and rebuilds it;
 * a change to where it stands or whether it is drawn is applied to the live
 * entity. Deciding which is which is `built_*` versus what the plugin now
 * says, which is also what stops a plugin that re-states the same intent every
 * frame from rebuilding a model every frame.
 */

/* The model ids this object's source needs resident before it can be built:
 * a CACHE object names its model directly, a SPOTANIM object names it through
 * the spotanimtype. Returns -1 when it is not knowable yet. */
int
app_plugin_object_model_id(
    struct App* app,
    struct PluginObject const* obj)
{
    assert(app);
    assert(obj);

    if( obj->source == TORIRS_HOST_MODEL_SPOTANIM )
    {
        struct ToriRS_Spotanimtype* spot =
            obj->model_id >= 0 ? CacheProvider_SpotanimtypeGet(app->provider, obj->model_id) : NULL;
        return spot ? spot->model : -1;
    }
    /* A MESH object's model_id is a mesh handle and an ASSET object's is a
     * model-load handle -- neither is a cache id, and neither has anything for
     * the spawn task to make resident. That is the whole point of both: the
     * geometry travels with the plugin. */
    if( obj->source == TORIRS_HOST_MODEL_MESH || obj->source == TORIRS_HOST_MODEL_ASSET )
        return -1;
    return obj->model_id;
}

/* The sequence the object should play: the plugin's if it named one, else the
 * spotanimtype's own. -1 = no animation. */
int
app_plugin_object_seq_id(
    struct App* app,
    struct PluginObject const* obj)
{
    assert(app);
    assert(obj);

    /* An AUTHORED mesh carries no rig, and a cache sequence is a table of
     * transforms addressed by transform group -- there is nothing in a mesh
     * for one to drive. Binding one is a plugin bug rather than a shape this
     * can express, so it stops here instead of animating nothing.
     *
     * A SHIPPED model is not covered: a model file can carry bones, and a
     * plugin that ships one alongside a cache revision it knows may legitimately
     * name that revision's sequence. Whether the two agree is its business. */
    assert(!(obj->source == TORIRS_HOST_MODEL_MESH && obj->seq_id >= 0));

    if( obj->seq_id >= 0 )
        return obj->seq_id;
    if( obj->source == TORIRS_HOST_MODEL_SPOTANIM )
    {
        struct ToriRS_Spotanimtype* spot =
            obj->model_id >= 0 ? CacheProvider_SpotanimtypeGet(app->provider, obj->model_id) : NULL;
        return spot ? spot->seq : -1;
    }
    return -1;
}

/*
 * Build the drawable model. SYNCHRONOUS -- everything it reads must already be
 * resident (the spawn task awaits it). Returns an owned model or NULL.
 *
 * Not routed through app_world_build_spotanim_model even for a SPOTANIM
 * object, and not through the instance cache either, for one reason: the
 * plugin's recolours have to be applied BEFORE lighting. Lighting bakes the
 * face colours into the per-vertex a/b/c triples the rasteriser reads, and a
 * recolour after that point rewrites a table nothing looks at again -- the
 * model comes out exactly the colour it started. That is a silent failure, so
 * this path is written out rather than layered on one that cannot express it.
 */
static struct ToriDraw_Model*
app_plugin_object_build_model(
    struct App* app,
    struct PluginObject const* obj)
{
    struct ToriRS_Spotanimtype const* spot = NULL;
    struct ToriDraw_Model* model;
    int retextured = 0;

    assert(app);
    assert(obj);

    if( obj->source == TORIRS_HOST_MODEL_ASSET )
    {
        /* Not resident yet is the ordinary state for the first frame or two:
         * the file crosses the IO queue like every other asset, and the settle
         * builds the object when it lands. */
        struct PluginAssetModel const* shipped = PluginGeometry_Model(app->plugin_geometry, obj->model_id);
        if( !shipped || !shipped->model )
            return NULL;
        model = ToriDraw_ModelFromToriRS(shipped->model);
        if( !model )
            return NULL;
    }
    else if( obj->source == TORIRS_HOST_MODEL_MESH )
    {
        struct ToriRS_PluginMesh const* mesh = PluginGeometry_Mesh(app->plugin_geometry, obj->model_id);
        /* An empty mesh is not a bug: a plugin that has taken a handle and not
         * yet authored into it is mid-build, and the object has nothing to
         * draw until it has. A handle that names no mesh at all is the same
         * answer from the object's side -- it was destroyed under it. */
        if( !mesh || mesh->face_count <= 0 )
            return NULL;
        model = ToriRS_PluginMeshBuildModel(mesh);
    }
    else
    {
        int const model_id = app_plugin_object_model_id(app, obj);

        if( obj->source == TORIRS_HOST_MODEL_SPOTANIM )
            spot = obj->model_id >= 0 ? CacheProvider_SpotanimtypeGet(app->provider, obj->model_id)
                                      : NULL;
        if( model_id < 0 )
            return NULL;

        {
            struct ToriRS_Model* rs = CacheProvider_ModelGet(app->provider, model_id);
            model = rs ? ToriDraw_ModelFromToriRS(rs) : NULL;
        }
        if( !model )
            return NULL;

        /* The spotanimtype's own recolours first, so the plugin's pairs are
         * stated against the colours it can actually see on the finished
         * graphic. */
        if( spot )
        {
            for( int i = 0; i < spot->recol_count; i++ )
                ToriDraw_ModelRecolor(model, spot->recol_s[i], spot->recol_d[i]);
            for( int i = 0; i < spot->retex_count; i++ )
            {
                ToriDraw_ModelRetexture(model, spot->retex_s[i], spot->retex_d[i]);
                retextured = 1;
            }
        }
    }

    for( int i = 0; i < obj->recolor_count; i++ )
        ToriDraw_ModelRecolor(model, obj->recolor_from[i], obj->recolor_to[i]);

    if( retextured )
        ToriDraw_ModelNoteTextureWants(model);

    /* Recorded, not applied: the resize belongs after every animation frame,
     * for the reason app_world_build_spotanim_model gives. */
    if( spot )
    {
        ToriDraw_ModelSetPostResize(model, spot->resizeh, spot->resizeh, spot->resizev);
        if( spot->angle != 0 )
            ToriDraw_ModelSetPostOrient(model, spot->angle / 90);
    }

    ToriDraw_ModelDropNonSdTextures(app->provider, model);
    ToriDraw_ModelNoteTextureWants(model);

    {
        struct ToriDraw_ModelHandle hnd;
        memset(&hnd, 0, sizeof(hnd));
        hnd.kind = TORIDRAWMK_MODEL;
        hnd.u.model.model = model;
        /* The plugin's offsets ON TOP of the type's, so a SPOTANIM object with
         * no light of its own looks exactly like the server-drawn graphic. */
        ToriDraw_LightModelActor(
            hnd,
            (spot ? spot->contrast : 0) + obj->contrast,
            (spot ? spot->ambient : 0) + obj->ambient);
    }
    ToriDraw_ModelCaptureOriginalVertices(model);
    ToriDraw_ModelApplyPostTransforms(model);
    ToriDraw_ModelSetBoundsCylinder(model);
    return model;
}

/* Drop the live element and world entity, leaving the intent alone. The
 * EntityRemoved event frees the scene element on the next drain, which is the
 * same path every other despawn takes. */
static void
app_plugin_object_teardown(
    struct App* app,
    struct PluginObject* obj)
{
    assert(app);
    assert(obj);

    if( obj->world_index >= 0 && app->world )
        World_PluginObjectDespawn(app->world, obj->world_index);
    PluginObject_ForgetBuilt(obj);
}

/* Scene-local placement for an object's absolute tile, or 0 when it is off the
 * current scene. */
static int
app_plugin_object_scene_pos(
    struct App* app,
    struct PluginObject const* obj,
    int* out_world_x,
    int* out_world_z,
    int* out_world_y)
{
    int scene_x;
    int scene_z;

    assert(app);
    assert(obj);
    assert(out_world_x);
    assert(out_world_z);
    assert(out_world_y);

    if( !app->world )
        return 0;
    scene_x = obj->tile_x - app->world->_base_tile_x;
    scene_z = obj->tile_z - app->world->_base_tile_z;
    if( scene_x < 0 || scene_z < 0 || scene_x >= app->world->_scene_size ||
        scene_z >= app->world->_scene_size )
        return 0;

    *out_world_x = scene_x * 128 + obj->sub_x;
    *out_world_z = scene_z * 128 + obj->sub_z;
    /* World y is negative-up, so subtracting `height` raises the model off the
     * ground -- the same arithmetic a map spotanim's height uses. */
    *out_world_y = app_world_height(app, *out_world_x, *out_world_z, obj->level) - obj->height;
    return 1;
}

/* Build the element and hand it to World. SYNCHRONOUS -- the model and seq
 * must be resident. */
void
app_plugin_object_materialize_now(
    struct App* app,
    int handle)
{
    struct PluginObject* obj = PluginGeometry_Object(app->plugin_geometry, handle);
    struct ToriDraw_Model* model;
    int world_x;
    int world_z;
    int world_y;
    int element_id;
    int seq_id;

    assert(app);
    if( !obj )
        return; /* destroyed while its load was in flight */
    obj->load_pending = 0;
    if( obj->element_id >= 0 )
        return; /* a second task raced ahead of this one */
    if( !app_plugin_object_scene_pos(app, obj, &world_x, &world_z, &world_y) )
        return;

    model = app_plugin_object_build_model(app, obj);
    if( !model )
        return;

    element_id = app_world_scene_element_create(
        app, TORIDRAW_ELEMENT_KIND_NONE, model, world_x, world_y, world_z);
    if( element_id < 0 )
        return;
    /* The element carries the yaw, not the entity: the painter is handed an
     * element id and reads the orientation off it, so an object whose yaw
     * lived only on the WorldEntity stood in its bind orientation forever --
     * a documented parameter that turned nothing. */
    ToriDraw_SceneElementSetPosition(app->scene, element_id, world_x, world_y, world_z, obj->yaw);

    obj->element_id = element_id;
    obj->built_source = obj->source;
    obj->built_model_id = obj->model_id;
    obj->built_recolor_stamp = PluginObject_RecolorStamp(obj);
    obj->built_geometry_revision = PluginGeometry_ObjectRevision(app->plugin_geometry, obj);
    obj->world_index = World_PluginObjectSpawn(
        app->world,
        element_id,
        obj->level,
        world_x,
        world_z,
        world_y,
        obj->yaw,
        /*size_x=*/1,
        /*size_z=*/1);
    World_PluginObjectSetActive(app->world, obj->world_index, obj->active != 0);

    seq_id = app_plugin_object_seq_id(app, obj);
    if( seq_id >= 0 )
    {
        /* Before the bind, not after: the flag is read by the per-element tick
         * from the first cycle the sequence advances, and a beam that plays
         * once and freezes on its terminal frame is the whole difference
         * between an idle loop and a one-shot graphic. */
        ToriDraw_SceneElementSetAnimLoop(app->scene, element_id, obj->loop != 0);
        app_world_apply_seq(app, element_id, seq_id);
    }

    app_sync_textures(app);
    RedrawRequest_Raise(&app->redraw_request);
}


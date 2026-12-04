/*
 * CONTINUATIONS: VISUAL SCRIPT OPERATIONS.
 *
 * What belongs here: the client-script operations that only put something
 * on screen (a model set on a widget, an object on a MODEL widget, a
 * component's models, a loc model): the operation writes what was asked for
 * onto the widget and returns, and a task here waits for the asset, keyed on
 * the component and its interface's close serial. Operations whose value the
 * script reads stay required and wait in the script, as today. A burst of
 * them made from inside a script keeps the remedy the client has for it
 * (released a bounded number per logic tick), expressed as tasks.
 *
 * Each task here has the one shape (game/rs_continuation.h,
 * app/app_continuation.h): it embeds struct RS_Continuation, carries its
 * own data copied from the packet, is added with App_ContinuationDetach to the
 * parallel queue (app->frame_runner) as an ordinary task, and its run
 * function reads top to bottom -- await, cancelled?, still wanted?, apply --
 * with its policies as `if`s in that body and no `switch` in it. Its free
 * calls App_ContinuationRelease. Its kinds come from
 * RS_PENDING_KINDS_SCRIPTS_FIRST .. RS_PENDING_KINDS_SCRIPTS_LAST
 * (game/rs_pending.h), defined in this file; what other units of the layer
 * call into this family is declared in this family's own section of
 * app/app_tasks.h.
 *
 * Which operations are visual and which required is ONE table, next to the
 * yield plans in game/task_cs2_run.c. The three visual ones that have their
 * task here (the model, npc head and icon forms are app/app_if_models.c's and
 * app/app_tasks_ground.c's):
 *
 *   Task_ScriptLocModelContinuation
 *                          cc_setlocmodel: the loc's config, then each of
 *                          its models (a chain: the ids are in the config).
 *   Task_ScriptObjModelContinuation
 *                          cc_setobject on a MODEL widget: the obj's model
 *                          composite, then the host's model half
 *                          (RS_CS2Host_SetObjectModelLanded; the set
 *                          already wrote the pose).
 *   Task_ScriptPackModelsContinuation
 *                          a pack a script's COMPONENT yield baked: the
 *                          models, npc configs and player kit its widgets
 *                          name, then the bind the bake did when they were
 *                          awaited before it.
 *   Task_WorldMapContinuation
 *                          any worldmap_* / mel_* op while the world map's
 *                          composite half is not resident: the map, then
 *                          the map element takes it (the op answered as
 *                          the reference does while its map loads).
 *
 * A newer set on the same widget cancels the older task (the latest set
 * wins: RS_CS2Host.widget_visual_cancel). A task keeps no pointer across a
 * wait: the widget is a UITreeNodeRef plus its group's close serial, looked up
 * again when the asset is here, and "gone" or "closed since" is a plain exit.
 *
 * Also here: the assets table's rows for what a script READS
 * (ASSET_KIND_CONFIG from ASSET_CONFIG_SCRIPTS_FIRST), the required side of
 * the same table.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; nothing outside the layer may include app/app_internal.h.
 */

#include "app/app_internal.h"
#include "mem/torirs_mem.h"

#include "engine/player_appearance.h"

/* ---- the required reads' rows in the assets table ----------------------- */

/* ---- the widget a visual task binds onto ------------------------------- */

/* Who a task binds onto: the node, and its group's close serial when the set
 * was made. A key, never a pointer. */
struct AppScriptWidget
{
    int component_id;
    int group;
    uint32_t close_serial;
    struct UITreeNodeRef ref;
};

static struct AppScriptWidget
app_script_widget(
    struct App* app,
    int component_id)
{
    struct AppScriptWidget w;

    assert(app->tree);
    w.component_id = component_id;
    w.group = (component_id >> 16) & 0xffff;
    w.close_serial = UITree_GroupCloseSerial(app->tree, w.group);
    w.ref = UITree_RefAt(app->tree, UITree_FindByComponentId(app->tree, component_id));
    return w;
}

static struct RS_PendingKey
app_script_widget_key(struct AppScriptWidget const* w)
{
    return RS_PendingKey_Component(w->component_id, w->close_serial);
}

/* Is the widget still the one the set was made on? Its node is live and its
 * group has not been closed since. -1 when not. */
static int32_t
app_script_widget_live(
    struct App* app,
    struct AppScriptWidget const* w)
{
    int32_t idx;

    if( UITree_GroupCloseSerial(app->tree, w->group) != w->close_serial )
        return -1;
    idx = UITree_ResolveRef(app->tree, w->ref);
    if( idx < 0 || UITree_CompType(app->tree, idx) != UIELEM_RS_MODEL )
        return -1;
    return idx;
}

/* ---- Task_ScriptLocModelContinuation ------------------------------------- */

struct Task_ScriptLocModelContinuation
{
    struct ToriRS_Task task;
    struct pt pt;
    struct RS_Continuation cont;
    struct App* app;
    struct AppScriptWidget widget;
    int loc_id;
    int model_i;
};

static int
Task_ScriptLocModelContinuation_Run(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct Task_ScriptLocModelContinuation* self = (struct Task_ScriptLocModelContinuation*)base;
    struct App* app = self->app;
    int32_t idx;
    int scene_id;

    (void)io;
    PT_BEGIN(&self->pt);

    /* The loc's config names its models; then each of them. */
    PT_CONTINUATION_AWAIT_ASSET(
        app->assets, AssetKey_Make(ASSET_KIND_CONFIG, self->loc_id, ASSET_CONFIG_LOC));
    for( self->model_i = 0; !RS_Continuation_Cancelled(&self->cont); self->model_i++ )
    {
        int const* ids;
        int count;
        struct ToriRS_Location* loc;

        if( !CacheProvider_LocationHas(app->provider, self->loc_id) )
            break;
        loc = CacheProvider_LocationGet(app->provider, self->loc_id);
        count = loc ? UITreeSceneBridge_LocModelIds(loc, &ids) : 0;
        if( self->model_i >= count )
            break;
        PT_CONTINUATION_AWAIT_ASSET(app->assets, AssetKey_Make(ASSET_KIND_MODEL, ids[self->model_i], 0));
    }

    /* A newer set on the widget replaced this one. */
    if( RS_Continuation_Cancelled(&self->cont) )
        PT_EXIT(&self->pt);
    /* Its interface closed, or the node went, while it loaded. */
    idx = app_script_widget_live(app, &self->widget);
    if( idx < 0 )
        PT_EXIT(&self->pt);
    /* What did arrive: a loc or a model that never loads leaves the widget
     * drawing nothing, which is what the set wrote. */
    scene_id = UITreeSceneBridge_EnsureLocModel(&app->bridge, self->loc_id);
    if( scene_id < 0 )
        PT_EXIT(&self->pt);
    (void)UITree_SetModelAt(app->tree, idx, scene_id);
    RedrawRequest_Raise(&app->redraw_request);

    PT_END(&self->pt);
}

static void
Task_ScriptLocModelContinuation_Free(struct ToriRS_Task* base)
{
    struct Task_ScriptLocModelContinuation* self = (struct Task_ScriptLocModelContinuation*)base;
    App_ContinuationRelease(self->app, &self->cont);
    ToriMem_Free(ToriMem_Process(), self);
}

static struct ToriRS_TaskVTable Task_ScriptLocModelContinuation_VTable = {
    .run = Task_ScriptLocModelContinuation_Run,
    .free = Task_ScriptLocModelContinuation_Free,
};

void
app_cs2_widget_loc_model_continuation(
    void* user,
    int component_id,
    int loc_id)
{
    struct App* app = (struct App*)user;
    struct Task_ScriptLocModelContinuation* task;

    assert(app);
    assert(loc_id >= 0);
    task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_ScriptLocModelContinuation_VTable;
    strncpy(task->task.name, "ScriptLocModelContinuation", sizeof(task->task.name) - 1);
    task->app = app;
    task->widget = app_script_widget(app, component_id);
    task->loc_id = loc_id;
    PT_INIT(&task->pt);
    RS_Pending_CancelKey(app->pending, APP_CONTINUATION_SCRIPT_LOC_MODEL, app_script_widget_key(&task->widget));
    App_ContinuationDetach(
        app,
        &task->task,
        &task->cont,
        APP_CONTINUATION_SCRIPT_LOC_MODEL,
        app_script_widget_key(&task->widget),
        -1);
}

/* ---- Task_ScriptObjModelContinuation ------------------------------------- */

struct Task_ScriptObjModelContinuation
{
    struct ToriRS_Task task;
    struct pt pt;
    struct RS_Continuation cont;
    struct App* app;
    struct AppScriptWidget widget;
    int obj_id;
    int count;
    int num_mode;
};

static int
Task_ScriptObjModelContinuation_Run(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct Task_ScriptObjModelContinuation* self = (struct Task_ScriptObjModelContinuation*)base;
    struct App* app = self->app;
    int32_t idx;

    (void)io;
    PT_BEGIN(&self->pt);

    /* The objtype, its count variant, its inventory model and that model's
     * textures: one composite entry (ObjModelLoad). */
    PT_CONTINUATION_AWAIT_ASSET(
        app->assets, AssetKey_Make(ASSET_KIND_OBJ_MODEL, self->obj_id, self->count));

    if( RS_Continuation_Cancelled(&self->cont) )
        PT_EXIT(&self->pt);
    idx = app_script_widget_live(app, &self->widget);
    if( idx < 0 )
        PT_EXIT(&self->pt);
    /* A later set that made no task of its own -- a clear (`cc_setobject`
     * with -1), or an obj drawn at once from its icon -- wrote the node
     * without cancelling this one. The node holds what the latest set put
     * there; this task's obj is not it any more. */
    if( UITree_CompItemId(app->tree, idx) != self->obj_id ||
        UITree_CompItemCount(app->tree, idx) != self->count )
        PT_EXIT(&self->pt);
    /* Failed or not, finish as a script that waited would have: the model
     * from what arrived, else the obj's icon. Not the pose: the set wrote it,
     * and a cc_setmodelangle the script made after the set must stay. */
    RS_CS2Host_SetObjectModelLanded(
        &app->host, self->widget.component_id, self->obj_id, self->count, self->num_mode);
    RedrawRequest_Raise(&app->redraw_request);

    PT_END(&self->pt);
}

static void
Task_ScriptObjModelContinuation_Free(struct ToriRS_Task* base)
{
    struct Task_ScriptObjModelContinuation* self = (struct Task_ScriptObjModelContinuation*)base;
    App_ContinuationRelease(self->app, &self->cont);
    ToriMem_Free(ToriMem_Process(), self);
}

static struct ToriRS_TaskVTable Task_ScriptObjModelContinuation_VTable = {
    .run = Task_ScriptObjModelContinuation_Run,
    .free = Task_ScriptObjModelContinuation_Free,
};

void
app_cs2_widget_obj_model_continuation(
    void* user,
    int component_id,
    int obj_id,
    int count,
    int num_mode)
{
    struct App* app = (struct App*)user;
    struct Task_ScriptObjModelContinuation* task;

    assert(app);
    assert(obj_id >= 0);
    task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_ScriptObjModelContinuation_VTable;
    strncpy(task->task.name, "ScriptObjModelContinuation", sizeof(task->task.name) - 1);
    task->app = app;
    task->widget = app_script_widget(app, component_id);
    task->obj_id = obj_id;
    task->count = count;
    task->num_mode = num_mode;
    PT_INIT(&task->pt);
    RS_Pending_CancelKey(app->pending, APP_CONTINUATION_SCRIPT_OBJ_MODEL, app_script_widget_key(&task->widget));
    App_ContinuationDetach(
        app,
        &task->task,
        &task->cont,
        APP_CONTINUATION_SCRIPT_OBJ_MODEL,
        app_script_widget_key(&task->widget),
        -1);
}

/* ---- Task_ScriptPackModelsContinuation ----------------------------------- */

struct Task_ScriptPackModelsContinuation
{
    struct ToriRS_Task task;
    struct pt pt;
    struct RS_Continuation cont;
    struct App* app;
    int group;
    uint32_t close_serial;
    int needs_player;
};

/* Count every model and npc config the ComponentPack names on the task's join
 * (what its bake did not wait for: Task_GroupMount waited for the sprites,
 * fonts and npc configs). */
static void
app_script_pack_models_want(struct Task_ScriptPackModelsContinuation* self)
{
    struct App* app = self->app;
    struct ToriRS_ComponentPack* pack;

    assert(self->cont.join == 0);
    if( !CacheProvider_ComponentPackHas(app->provider, self->group) )
        return;
    pack = CacheProvider_ComponentPackGet(app->provider, self->group);
    assert(pack);
    for( int i = 0; i < pack->component_count; i++ )
    {
        struct ToriRS_Component const* c = &pack->components[i];
        if( c->model_type == 1 && c->model_id >= 0 )
            (void)Assets_Await(
                app->assets, AssetKey_Make(ASSET_KIND_MODEL, c->model_id, 0), &self->cont.join);
        else if( c->model_type == 2 && c->model_id >= 0 )
            (void)Assets_Await(
                app->assets,
                AssetKey_Make(ASSET_KIND_CONFIG, c->model_id, ASSET_CONFIG_NPC),
                &self->cont.join);
        if( c->active_model_type == 1 && c->active_model_id >= 0 )
            (void)Assets_Await(
                app->assets, AssetKey_Make(ASSET_KIND_MODEL, c->active_model_id, 0), &self->cont.join);
        else if( c->active_model_type == 2 && c->active_model_id >= 0 )
            (void)Assets_Await(
                app->assets,
                AssetKey_Make(ASSET_KIND_CONFIG, c->active_model_id, ASSET_CONFIG_NPC),
                &self->cont.join);
        if( c->client_code == 327 || c->client_code == 328 )
            self->needs_player = 1;
    }
}

/* The bind the bake made when the models were awaited before it
 * (task_cs2_wait_bake_pack): every MODEL node of the group names a cache model,
 * which is put in the scene now that it is here. Walks the tree's model
 * list, not the tree. */
static void
app_script_pack_models_bind(struct Task_ScriptPackModelsContinuation* self)
{
    struct App* app = self->app;
    struct UITree* tree = app->tree;
    int bound = 0;

    for( int mi = 0; mi < tree->models.count; mi++ )
    {
        int32_t idx = tree->models.slots[mi];
        int c;
        int scene_id;

        assert(idx >= 0);
        assert((uint32_t)idx < tree->component_count);
        c = idx;
        if( UITree_CompType(tree, c) != UIELEM_RS_MODEL || ((UITree_CompComponentId(tree, c) >> 16) & 0xffff) != self->group )
            continue;
        if( UITree_CompRsModel(tree, c)->gamecache_model_id < 0 )
            continue;
        scene_id = UITreeSceneBridge_EnsureModel(&app->bridge, UITree_CompRsModel(tree, c)->gamecache_model_id);
        if( scene_id < 0 )
            continue;
        (void)UITree_SetModelAt(tree, idx, scene_id);
        UITree_MarkNodeDirty(tree, idx);
        bound++;
    }
    if( bound )
        RedrawRequest_Raise(&app->redraw_request);
}

static int
Task_ScriptPackModelsContinuation_Run(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct Task_ScriptPackModelsContinuation* self = (struct Task_ScriptPackModelsContinuation*)base;
    struct App* app = self->app;

    PT_BEGIN(&self->pt);

    /* Every model at once: independent records, one consumer. */
    app_script_pack_models_want(self);
    PT_CONTINUATION_AWAIT_ASSETS(app->assets);
    /* A player-design preview widget composes the default kit. */
    if( self->needs_player && !RS_Continuation_Cancelled(&self->cont) )
        PT_TASK_AWAITSELF_IF(CreateTask_PlayerAppearanceLoad(app->provider));

    /* A newer bake of the group replaced this one, or the group closed. */
    if( RS_Continuation_Cancelled(&self->cont) )
        PT_EXIT(&self->pt);
    if( UITree_GroupCloseSerial(app->tree, self->group) != self->close_serial )
        PT_EXIT(&self->pt);
    app_script_pack_models_bind(self);

    PT_END(&self->pt);
}

static void
Task_ScriptPackModelsContinuation_Free(struct ToriRS_Task* base)
{
    struct Task_ScriptPackModelsContinuation* self = (struct Task_ScriptPackModelsContinuation*)base;
    App_ContinuationRelease(self->app, &self->cont);
    ToriMem_Free(ToriMem_Process(), self);
}

static struct ToriRS_TaskVTable Task_ScriptPackModelsContinuation_VTable = {
    .run = Task_ScriptPackModelsContinuation_Run,
    .free = Task_ScriptPackModelsContinuation_Free,
};

void
app_cs2_pack_models_continuation(
    void* user,
    int group_id)
{
    struct App* app = (struct App*)user;
    struct Task_ScriptPackModelsContinuation* task;
    struct RS_PendingKey key;

    assert(app);
    assert(group_id > 0);
    assert(app->tree);
    task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_ScriptPackModelsContinuation_VTable;
    strncpy(task->task.name, "ScriptPackModelsContinuation", sizeof(task->task.name) - 1);
    task->app = app;
    task->group = group_id;
    task->close_serial = UITree_GroupCloseSerial(app->tree, group_id);
    PT_INIT(&task->pt);
    key = RS_PendingKey_Component(group_id << 16, task->close_serial);
    RS_Pending_CancelKey(app->pending, APP_CONTINUATION_SCRIPT_PACK_MODELS, key);
    App_ContinuationDetach(app, &task->task, &task->cont, APP_CONTINUATION_SCRIPT_PACK_MODELS, key, -1);
}

/* ---- the host's hooks ------------------------------------------------------ */

void
app_tasks_scripts_bind_host(struct App* app)
{
    assert(app);
    assert(app->assets);
    app->host.widget_loc_model_continuation = app_cs2_widget_loc_model_continuation;
    app->host.widget_obj_model_continuation = app_cs2_widget_obj_model_continuation;
    app->host.pack_models_continuation = app_cs2_pack_models_continuation;
    app->host.widget_visual_cancel = app_cs2_widget_visual_cancel;
    app->host.worldmap_continuation = app_cs2_worldmap_continuation;
    app->host.assets = app->assets;
}

/* ---- Task_WorldMapContinuation ------------------------------------------- */

/*
 * The world map's composite half (its surface, icons and overview: struct
 * ToriRS_WorldMapAreas), asked for by a world map op that found it missing
 * (RS_CS2Host.worldmap_continuation). The op has already answered what the
 * reference answers while its map loads, and the map element draws the
 * reference's loading bar (app_worldmap_build_tiles); this task waits for the
 * map through the assets table -- whose decode is sliced on the deferred
 * queue -- and when it lands applies it to the map (RS_WorldMap_ApplyComposite)
 * if the element it was asked for is still there, and redraws. The reference
 * raises nothing when its map finishes loading: its scripts poll
 * WORLDMAP_ISLOADED on a timer (worldmap_overlay, script1713), and so do the
 * cache's here.
 *
 * Keyed on the tree's world map element (RS_PendingKey_Component(its
 * component id, its group's close serial)): one per element, so a script that
 * asks fifty times makes one task; the element's interface closing cancels it
 * (RS_PendingScope_Group, App_MountsGroupClosed) and a reopened map, a new
 * close serial, makes its own, whose wait joins the load already running (the
 * table makes one load). A map op with no element in the tree (a script run
 * before the map's interface exists) keys on RS_PendingKey_Id(0, 0), and its
 * task applies whatever element is there when the map lands. A logout cancels
 * every one. The task holds no pointer: the element is looked up again by its
 * ref and close serial, and the map state is the host's.
 */

/* The tree's world map element, as a continuation's target: its node, its
 * component id and its group's close serial when asked. component_id -1 when
 * the tree has none. */
static struct AppScriptWidget
app_worldmap_element(struct App* app)
{
    struct AppScriptWidget w;
    int32_t const idx = app->tree->worldmap_index;

    assert(app->tree);
    memset(&w, 0, sizeof(w));
    w.component_id = -1;
    w.group = -1;
    if( idx < 0 || UITree_CompFreed(app->tree, idx) || UITree_CompComponentId(app->tree, idx) < 0 )
        return w;
    w.component_id = UITree_CompComponentId(app->tree, idx);
    w.group = (w.component_id >> 16) & 0xffff;
    w.close_serial = UITree_GroupCloseSerial(app->tree, w.group);
    w.ref = UITree_RefAt(app->tree, idx);
    return w;
}

static struct RS_PendingKey
app_worldmap_element_key(struct AppScriptWidget const* w)
{
    if( w->component_id < 0 )
        return RS_PendingKey_Id(0, 0);
    return RS_PendingKey_Component(w->component_id, w->close_serial);
}

/* Is the element still the one the map was asked for? Its node is live, still
 * the world map, and its group has not been closed since. */
static bool
app_worldmap_element_live(
    struct App* app,
    struct AppScriptWidget const* w)
{
    int32_t idx;

    if( w->component_id < 0 )
        return true;
    if( UITree_GroupCloseSerial(app->tree, w->group) != w->close_serial )
        return false;
    idx = UITree_ResolveRef(app->tree, w->ref);
    return idx >= 0 && UITree_CompType(app->tree, idx) == UIELEM_BUILTIN_WORLDMAP;
}

struct Task_WorldMapContinuation
{
    struct ToriRS_Task task;
    struct pt pt;
    struct RS_Continuation cont;
    struct App* app;
    struct AppScriptWidget element;
};

static int
Task_WorldMapContinuation_Run(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct Task_WorldMapContinuation* self = (struct Task_WorldMapContinuation*)base;
    struct App* app = self->app;

    (void)io;
    PT_BEGIN(&self->pt);

    /* The whole map, id 0: its areas are the boot's, so this is the composite
     * half (task_dat2_worldmap_load.c). */
    PT_CONTINUATION_AWAIT_ASSET(app->assets, AssetKey_Make(ASSET_KIND_CONFIG, 0, ASSET_CONFIG_WORLDMAP));

    /* Its interface closed while it loaded (or a logout). */
    if( RS_Continuation_Cancelled(&self->cont) )
        PT_EXIT(&self->pt);
    /* Closed some other way: the node went, or its group was taken down
     * with a parent's. */
    if( !app_worldmap_element_live(app, &self->element) )
        PT_EXIT(&self->pt);
    /* A load that failed leaves the map loading, as the reference's stays
     * under 100 with nothing to show. */
    if( !RS_Continuation_AssetHere(&self->cont) )
        PT_EXIT(&self->pt);
    /* Landed, so resident: the map takes it, and its next draw is the map. */
    if( !RS_WorldMap_ApplyComposite(app->host.worldmap) )
        PT_EXIT(&self->pt);
    RedrawRequest_Raise(&app->redraw_request);

    PT_END(&self->pt);
}

static void
Task_WorldMapContinuation_Free(struct ToriRS_Task* base)
{
    struct Task_WorldMapContinuation* self = (struct Task_WorldMapContinuation*)base;
    App_ContinuationRelease(self->app, &self->cont);
    ToriMem_Free(ToriMem_Process(), self);
}

static struct ToriRS_TaskVTable Task_WorldMapContinuation_VTable = {
    .run = Task_WorldMapContinuation_Run,
    .free = Task_WorldMapContinuation_Free,
};

void
app_cs2_worldmap_continuation(void* user)
{
    struct App* app = (struct App*)user;
    struct Task_WorldMapContinuation* task;
    struct AppScriptWidget element;
    struct RS_PendingKey key;

    assert(app);
    assert(app->tree);
    element = app_worldmap_element(app);
    key = app_worldmap_element_key(&element);
    /* One per element: the element already holds its request. */
    if( RS_Pending_Find(app->pending, APP_CONTINUATION_WORLDMAP, key) )
        return;
    task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_WorldMapContinuation_VTable;
    strncpy(task->task.name, "WorldMapContinuation", sizeof(task->task.name) - 1);
    task->app = app;
    task->element = element;
    PT_INIT(&task->pt);
    App_ContinuationDetach(app, &task->task, &task->cont, APP_CONTINUATION_WORLDMAP, key, -1);
}

bool
App_WorldMapContinuationPending(struct App* app)
{
    struct AppScriptWidget element;

    assert(app);
    assert(app->tree);
    element = app_worldmap_element(app);
    return RS_Pending_Find(app->pending, APP_CONTINUATION_WORLDMAP, app_worldmap_element_key(&element)) != NULL;
}

/* ---- the latest set wins -------------------------------------------------- */

void
app_cs2_widget_visual_cancel(
    void* user,
    int component_id)
{
    struct App* app = (struct App*)user;
    struct AppScriptWidget w;

    assert(app);
    assert(app->tree);
    w = app_script_widget(app, component_id);
    (void)RS_Pending_CancelKey(app->pending, APP_CONTINUATION_SCRIPT_LOC_MODEL, app_script_widget_key(&w));
    (void)RS_Pending_CancelKey(app->pending, APP_CONTINUATION_SCRIPT_OBJ_MODEL, app_script_widget_key(&w));
}

bool
App_ScriptVisualPending(
    struct App* app,
    int kind,
    int component_id)
{
    struct RS_PendingKey key;

    assert(app);
    assert(app->tree);
    assert(kind >= APP_CONTINUATION_SCRIPT_LOC_MODEL);
    assert(kind <= APP_CONTINUATION_SCRIPT_PACK_MODELS);
    key = RS_PendingKey_Component(
        component_id, UITree_GroupCloseSerial(app->tree, (component_id >> 16) & 0xffff));
    return RS_Pending_Find(app->pending, kind, key) != NULL;
}

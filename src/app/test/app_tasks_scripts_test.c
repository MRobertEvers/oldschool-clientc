/*
 * The scripts family's continuations (app/app_tasks_scripts.c) and the two
 * script-ordering faults of this step.
 *
 *   - A loc model a script set is ONE continuation, listed in the pending
 *     index while it waits; a newer set on the widget cancels it (the latest
 *     set wins), a second loc set replaces it, and a group closed while it
 *     loaded makes it exit without touching the widget.
 *   - A pack a script baked hands its models to one task, which ends once
 *     they are here.
 *   - A server's IF_SETMODEL on the widget (the if_assets family's head
 *     store) cancels a script's loc model still loading for it: the latest
 *     set wins across the two families.
 *   - U9: TRIGGER_ONDIALOGABORT's listeners run on the MAIN queue, behind
 *     the RUNCLIENTSCRIPTs the tick held before it, not on the load queue
 *     where later packets overtook them.
 *   - G1: a burst of keys typed in one frame queues one onKey script per key,
 *     and the first of them waits on a read the line's script calls into.
 *     Each script must see the line the one before it wrote, as the
 *     reference runs them -- one at a time, in order -- so the line holds
 *     every key, not only the last.
 *   - cc_setobject on a MODEL widget whose model is cold poses the widget
 *     when it runs, as the reference's opcode does, and the model landing
 *     later does not pose it again: a cc_setmodelangle the script made after
 *     the set stays (the welcome screen's loading circle, whose thirteen
 *     runes each set their own zoom after their obj, pulsed all at once).
 *   - A client script waiting on a required read (an enum) through the assets table
 *     that is freed first is forgotten by the table, so the load's end writes
 *     nothing into the freed task. One whose active component is freed while
 *     it waits carries on when the read lands, its writes through that
 *     context going nowhere and its other, live context still written.
 *
 *   - The World Map continuation (WorldMapContinuation): one per map
 *     element however many ops ask; it applies the map to the element when
 *     it lands and redraws; an interface closed before it lands cancels it
 *     and nothing is applied, nothing left queued or listed; a map closed and
 *     reopened makes a new one whose wait joins the one load; a logout
 *     cancels it.
 *
 *   - A drag-complete hook is posted on the main queue, like every client
 *     script, and runs to its end there; the drop's IF_BUTTOND is a task
 *     posted behind it. No private queue runs it during the dispatch.
 *
 *   make -C src test-tasks-scripts
 */

#include "cfgstore/test/cfgstore_test_store.h"
#include "app/app_gameproto_exec.h"
#include "app.h"
#include "app/app_internal.h"
#include "app/test/test_continuations.h"
#include "app/app_frame_phases.h"
#include "task/asyncio.h"
#include "cs2vm2/cs2_opcode.h"
#include "cs2vm2/cs2vm2.h"
#include "cs2vm2/cs2vm2_script.h"
#include "mem/torirs_mem.h"
#include "game/test/cs2_run_raised.h"
#include "game/cs2_call.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/torirs_types.h"
#include "game/rs_worldmap.h"
#include "game/rs_gameproto_exec.h"
#include "game/rs_server_state.h"
#include "inv/inv_manager.h"
#include "net/rev/revpacket.h"
#include "ui/uitree.h"
#include "ui/uitree_hook.h"
#include "varc/varc_manager.h"
#include "world/world.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

#define GROUP 300
#define WIDGET ((GROUP << 16) | 5)

/* ---- the fixture: an App with a tree, the queues and a fake loader -------- */

static int g_started;
static struct AssetKey g_last_started;

static enum AssetStart
fake_start(
    void* data,
    struct Assets* assets,
    struct AssetKey key)
{
    (void)data;
    (void)assets;
    g_started++;
    g_last_started = key;
    return ASSET_START_LOADING;
}

static bool
fake_resident(
    void* data,
    struct AssetKey key)
{
    (void)data;
    (void)key;
    return false;
}

struct Fixture
{
    struct App* app;
    struct Dat2BuildCache* bc;
    struct ToriRS_Pass* pass;
    struct InvManager invs;
};

/* The CS2 config store every fixture's provider reads (built once from the
 * cache, cfgstore_test_store.h; NULL without one). A case whose op reads a
 * value skips without it: in an OPT build the op's read is a segfault. */
static struct CfgStore* g_store;

static void
fixture_init(struct Fixture* fx)
{
    struct App* app;
    struct AssetLoader loader = { .start = fake_start, .resident = fake_resident, .data = NULL };
    struct UITreeNodeSpec spec;
    struct RSCache profile;
    int32_t root;

    memset(fx, 0, sizeof(*fx));
    app = calloc(1, sizeof(*app));
    if( !app )
        abort();
    fx->app = app;
    fx->bc = dat2_buildcache_new();
    app->provider = dat2_buildcache_as_provider(fx->bc);
    app->provider->cfgstore = g_store;
    if( !RSCache_ProfileByName("osrs239", &profile) )
        abort();
    CacheProvider_SetProfile(app->provider, &profile);
    App_AssetsInit(app);
    Assets_SetLoader(app->assets, ASSET_KIND_CONFIG, &loader);
    Assets_SetLoader(app->assets, ASSET_KIND_MODEL, &loader);
    app->load_queue.queue = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetTriggers(app->load_queue.queue, &app->trigger_state);
    /* The later queue App_WorkLater queues on, its own as in App_Init:
     * a continuation there waits on the table's loads here. */
    app->later_queue.queue = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetTriggers(app->later_queue.queue, &app->trigger_state);
    ToriRS_TaskQueue_SetLater(app->later_queue.queue);
    app->main_queue.queue = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetTriggers(app->main_queue.queue, &app->trigger_state);
    /* As App_Init: the main queue's awaited children go on the load queue. */
    ToriRS_TaskQueue_SetChildren(app->main_queue.queue, app->load_queue.queue);
    /* As App_Init: a loader's siblings, and a script's wait task, go on the
     * load queue. */
    CacheProvider_SetAssetQueue(app->provider, app->load_queue.queue);
    App_PendingInit(app);
    app_landing_queue_init(app);
    fx->pass = ToriRS_Pass_New();
    RS_ClientScriptQueue_Init(&app->pending_clientscripts);

    app->tree = UITree_New(16);
    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = GROUP << 16;
    spec.width = 100;
    spec.height = 100;
    root = UITree_Push(app->tree, -1, &spec);
    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_MODEL;
    spec.component_id = WIDGET;
    spec.width = 32;
    spec.height = 32;
    spec.u.rs_model.gamecache_model_id = -1;
    if( root < 0 || UITree_Push(app->tree, root, &spec) < 0 )
        abort();
    InvManager_Init(&fx->invs);
    RS_CS2Host_Init(&app->host, app->tree, app->provider, &fx->invs, NULL, NULL, NULL);
    RS_CS2Host_MakeTables(&app->host);
    /* Where every client script is posted, as App_Init points it. */
    app->host.main_queue = &app->main_queue;
    g_started = 0;
}

/* A script run by hand, as the main queue's head would run it: a task learns
 * its queue when it is added (ToriRS_Task::queue), so one run outside any
 * queue is given the main queue's, which is how Task_Spawn finds where its
 * wait task goes (the main queue's children queue: the load queue). */
static void
run_as_main_queue_task(
    struct ToriRS_Task* task,
    struct ToriRS_TaskQueue* main_queue)
{
    assert(task);
    assert(main_queue);
    task->queue = main_queue;
}

/* One pass by hand of `queue`: every task that is not parked. */
static void
fixture_step_queue(
    struct Fixture* fx,
    struct ToriRS_TaskQueue* queue)
{
    struct ToriRS_Task* task = queue->head;

    while( task )
    {
        struct ToriRS_Task* next = task->next;
        if( !task->parked )
            (void)ToriRS_TaskQueue_RunTask(queue, fx->pass, task);
        task = next;
    }
}

/* One pass of the load queue, then the later queue, then the landings. */
static void
fixture_step_frame_queue(struct Fixture* fx)
{
    fixture_step_queue(fx, fx->app->load_queue.queue);
    fixture_step_queue(fx, fx->app->later_queue.queue);
    TestContinuations_BetweenTurns(&fx->app->landing_queue);
}

static void
fixture_free(struct Fixture* fx)
{
    struct App* app = fx->app;

    /* The shared store is not the provider's to free. */
    app->provider->cfgstore = NULL;
    Assets_Close(app->assets);
    ToriRS_TaskQueue_Free(app->later_queue.queue);
    ToriRS_TaskQueue_Free(app->load_queue.queue);
    ToriRS_TaskQueue_Free(app->main_queue.queue);
    ToriRS_Pass_Free(fx->pass);
    app_landing_queue_free(app);
    App_PendingFree(app);
    App_AssetsFree(app);
    RS_ClientScriptQueue_Free(&app->pending_clientscripts);
    UIIfModels_Free(&app->if_models);
    UITree_Free(app->tree);
    dat2_buildcache_free(fx->bc);
    free(app);
}

static int
queued(struct ToriRS_TaskQueue const* queue)
{
    int n = 0;
    for( struct ToriRS_Task const* t = queue->head; t; t = t->next )
        n++;
    return n;
}

/* The continuations, and the tasks on the load and the later queue. */
static int
queued_all(struct App const* app)
{
    return RS_Pending_Listed(app->pending) + queued(app->load_queue.queue) + queued(app->later_queue.queue);
}

/* Step every task on the load queue once, then every task on the
 * later queue (a parked task is not run: only what it parked on readies
 * it). */
static void
step_parallel(struct Fixture* fx)
{
    fixture_step_frame_queue(fx);
}

/* ---- the loc model -------------------------------------------------------- */

static void
test_a_newer_set_cancels_a_loc_model(void)
{
    struct Fixture fx;

    printf("TEST: a loc model is one listed task; a newer set on the widget cancels it\n");
    fixture_init(&fx);

    app_cs2_widget_loc_model_continuation(fx.app, WIDGET, 77);
    CHECK(App_ScriptVisualPending(fx.app, APP_CONTINUATION_SCRIPT_LOC_MODEL, WIDGET),
        "the loc model is not pending");
    CHECK(queued_all(fx.app) == 1, "not one task on the load queue");
    CHECK(queued(fx.app->main_queue.queue) == 0, "the main queue was given work");
    step_parallel(&fx);
    CHECK(g_started == 1 && g_last_started.kind == ASSET_KIND_CONFIG &&
              g_last_started.id == 77 && g_last_started.variant == ASSET_CONFIG_LOC,
        "the task did not ask for the loc's config");
    CHECK(queued_all(fx.app) == 1, "the task ended before its asset came");

    /* A resident cc_setmodel on the same widget: the latest set wins. */
    app_cs2_widget_visual_cancel(fx.app, WIDGET);
    CHECK(!App_ScriptVisualPending(fx.app, APP_CONTINUATION_SCRIPT_LOC_MODEL, WIDGET),
        "the cancelled loc model is still pending");
    step_parallel(&fx);
    CHECK(queued_all(fx.app) == 0, "the cancelled task did not exit");
    fixture_free(&fx);
}

/* The server's set reaches the widget through the head store, not the CS2
 * host, so the host's cancel never runs for it: the store cancels. */
static void
test_a_server_set_cancels_a_loc_model(void)
{
    struct Fixture fx;

    printf("TEST: a server IF_SETMODEL cancels a script's loc model on the widget\n");
    fixture_init(&fx);

    app_cs2_widget_loc_model_continuation(fx.app, WIDGET, 77);
    CHECK(App_ScriptVisualPending(fx.app, APP_CONTINUATION_SCRIPT_LOC_MODEL, WIDGET),
        "the loc model is not pending");
    App_SetInterfaceModel(fx.app, WIDGET, 55);
    CHECK(!App_ScriptVisualPending(fx.app, APP_CONTINUATION_SCRIPT_LOC_MODEL, WIDGET),
        "the script's loc model is still pending after the server's IF_SETMODEL; it would bind "
        "over the newer model when it lands");
    CHECK(App_IfModelPending(fx.app, WIDGET), "the server's model has no task");
    fixture_free(&fx);
}

/*
 * IF_SETPLAYERMODEL_* is the server's set too, and it reaches the widget
 * through neither the CS2 host nor the head store: the composition is the
 * widget's model from the packet (its build lands later, and the poll binds
 * it). A script's loc or obj model still loading for the widget must not land
 * over it. At 1528fc3a1 the script was held until its model was here, so its
 * set always came first and the player model last.
 */
static void
test_a_server_player_model_cancels_script_models(void)
{
    struct Fixture fx;
    int world_idx;

    printf("TEST: a server IF_SETPLAYERMODEL_SELF cancels a script's loc and obj model on the widget\n");
    fixture_init(&fx);
    fx.app->world = World_New();
    RS_EntitySync_Init(&fx.app->esync);
    fx.app->esync.local_pid = 3;
    world_idx = World_PlayerSpawn(fx.app->world, 7, 0, 20, 20, (struct WorldEntityFacet_IdleAnimations){ 0 });
    RS_EntitySync_RegisterPlayer(&fx.app->esync, 3, 7, world_idx);

    app_cs2_widget_loc_model_continuation(fx.app, WIDGET, 77);
    CHECK(App_ScriptVisualPending(fx.app, APP_CONTINUATION_SCRIPT_LOC_MODEL, WIDGET),
        "the loc model is not pending");
    App_SetInterfacePlayerModelSelf(fx.app, WIDGET, 1);
    CHECK(!App_ScriptVisualPending(fx.app, APP_CONTINUATION_SCRIPT_LOC_MODEL, WIDGET),
        "the script's loc model is still pending after the server's IF_SETPLAYERMODEL_SELF; it "
        "would bind over the player's model when it lands");

    app_cs2_widget_obj_model_continuation(fx.app, WIDGET, 4151, 1, 0);
    CHECK(App_ScriptVisualPending(fx.app, APP_CONTINUATION_SCRIPT_OBJ_MODEL, WIDGET),
        "the obj model is not pending");
    App_SetInterfacePlayerModelBaseColour(fx.app, WIDGET, 0, 3);
    CHECK(!App_ScriptVisualPending(fx.app, APP_CONTINUATION_SCRIPT_OBJ_MODEL, WIDGET),
        "the script's obj model is still pending after the server's IF_SETPLAYERMODEL_BASECOLOUR");

    /* The composition's build task is left unrun (this fixture has no
     * bridge to build into); freeing the queue frees it. */
    RS_EntitySync_Free(&fx.app->esync);
    World_Free(fx.app->world);
    fx.app->world = NULL;
    fixture_free(&fx);
}

static void
test_a_second_loc_set_replaces_the_first(void)
{
    struct Fixture fx;

    printf("TEST: a second loc set on one widget replaces the first\n");
    fixture_init(&fx);

    app_cs2_widget_loc_model_continuation(fx.app, WIDGET, 77);
    step_parallel(&fx);
    app_cs2_widget_loc_model_continuation(fx.app, WIDGET, 78);
    CHECK(queued_all(fx.app) == 2, "the second set did not add its task");
    step_parallel(&fx);
    CHECK(queued_all(fx.app) == 1, "the replaced task did not exit");
    CHECK(App_ScriptVisualPending(fx.app, APP_CONTINUATION_SCRIPT_LOC_MODEL, WIDGET),
        "the newer loc model is not pending");
    CHECK(g_last_started.id == 78, "the newer task did not ask for its own loc");
    fixture_free(&fx);
}

static void
test_a_closed_group_drops_the_loc_model(void)
{
    struct Fixture fx;

    printf("TEST: a loc model whose interface closed while it loaded exits untouched\n");
    fixture_init(&fx);

    app_cs2_widget_loc_model_continuation(fx.app, WIDGET, 79);
    step_parallel(&fx);
    UITree_ReclaimInterfaceGroup(fx.app->tree, GROUP);
    /* The read ends without the loc: the wait still ends. Reaching the bind
     * here would assert on the fixture's absent scene. */
    Assets_Finished(fx.app->assets, AssetKey_Make(ASSET_KIND_CONFIG, 79, ASSET_CONFIG_LOC), false);
    step_parallel(&fx);
    CHECK(queued_all(fx.app) == 0, "the task outlived its closed interface");
    fixture_free(&fx);
}

/* ---- a baked pack's models ------------------------------------------------ */

static void
test_a_pack_hands_its_models_to_one_task(void)
{
    struct Fixture fx;

    printf("TEST: a baked pack's models are one task that ends when they are here\n");
    fixture_init(&fx);

    app_cs2_pack_models_continuation(fx.app, GROUP);
    CHECK(App_ScriptVisualPending(fx.app, APP_CONTINUATION_SCRIPT_PACK_MODELS, GROUP << 16),
        "the pack's models are not pending");
    /* The fixture's provider holds no pack: nothing to wait for. */
    step_parallel(&fx);
    CHECK(queued_all(fx.app) == 0, "the pack task did not end");
    CHECK(!App_ScriptVisualPending(fx.app, APP_CONTINUATION_SCRIPT_PACK_MODELS, GROUP << 16),
        "the ended pack task is still listed");
    fixture_free(&fx);
}

/* ---- the World Map continuation ------------------------------------------ */

#define WM_GROUP 595
#define WM_SURFACE ((WM_GROUP << 16) | 7)

/* Interface 595 as the tree holds it: a root and its world map element. */
static void
wm_open(struct Fixture* fx)
{
    struct UITreeNodeSpec spec;
    int32_t root;

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = WM_GROUP << 16;
    spec.width = 400;
    spec.height = 300;
    root = UITree_Push(fx->app->tree, -1, &spec);
    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_BUILTIN_WORLDMAP;
    spec.component_id = WM_SURFACE;
    spec.width = 400;
    spec.height = 300;
    if( root < 0 || UITree_Push(fx->app->tree, root, &spec) < 0 )
        abort();
}

/* The interface closed as the client closes one (app_slot_reclaim): the
 * group's nodes go and its pending work is cancelled. */
static void
wm_close(struct Fixture* fx)
{
    UITree_ReclaimInterfaceGroup(fx->app->tree, WM_GROUP);
    App_MountsGroupClosed(fx->app, WM_GROUP);
}

/* What the boot publishes: two areas, the first the main one, with no
 * composite half. */
static struct ToriRS_WorldMapAreas*
wm_publish_areas(struct Fixture* fx)
{
    struct ToriRS_WorldMapAreas* areas = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*areas));

    assert(areas);
    areas->areas = ToriMem_Calloc(ToriMem_Assets(), 2, sizeof(*areas->areas));
    assert(areas->areas);
    areas->count = 2;
    areas->areas[0].id = 0;
    areas->areas[0].is_main = 1;
    areas->areas[0].external_name = ToriMem_Strdup(ToriMem_Assets(), "Gielinor Surface");
    areas->areas[1].id = 1;
    areas->areas[1].external_name = ToriMem_Strdup(ToriMem_Assets(), "Ancient Cavern");
    CacheProvider_WorldMapSet(fx->app->provider, areas);
    return areas;
}

static struct AssetKey
wm_key(void)
{
    return AssetKey_Make(ASSET_KIND_CONFIG, 0, ASSET_CONFIG_WORLDMAP);
}

static void
test_worldmap_one_continuation_per_element(void)
{
    struct Fixture fx;

    printf("TEST: world map ops ask for the map: one continuation for the element, however many ask\n");
    fixture_init(&fx);
    app_tasks_scripts_bind_host(fx.app);
    wm_open(&fx);
    (void)wm_publish_areas(&fx);

    fx.app->host.worldmap_continuation(fx.app);
    fx.app->host.worldmap_continuation(fx.app);
    fx.app->host.worldmap_continuation(fx.app);
    CHECK(App_WorldMapContinuationPending(fx.app), "no World Map continuation is pending for the element");
    CHECK(queued_all(fx.app) == 1, "three asks made %d tasks, not one", queued_all(fx.app));
    CHECK(queued(fx.app->main_queue.queue) == 0, "the main queue was given work");
    step_parallel(&fx);
    CHECK(g_started == 1 && g_last_started.kind == ASSET_KIND_CONFIG && g_last_started.id == 0 &&
              g_last_started.variant == ASSET_CONFIG_WORLDMAP,
        "the continuation did not ask the assets table for the world map");
    CHECK(queued_all(fx.app) == 1, "the continuation ended before the map came");
    CHECK(!RS_WorldMap_IsLoaded(fx.app->host.worldmap), "the map is loaded before it came");
    wm_close(&fx);
    step_parallel(&fx);
    fixture_free(&fx);
}

static void
test_worldmap_lands_and_applies(void)
{
    struct Fixture fx;
    struct ToriRS_WorldMapAreas* areas;
    struct ToriRS_WorldMapArea const* area_before;

    printf("TEST: the map lands: the continuation applies it to the element and redraws\n");
    fixture_init(&fx);
    app_tasks_scripts_bind_host(fx.app);
    wm_open(&fx);
    areas = wm_publish_areas(&fx);
    CHECK(RS_WorldMap_Sync(fx.app->host.worldmap), "the areas are not usable before the composite");
    area_before = RS_WorldMap_CurrentArea(fx.app->host.worldmap);

    fx.app->host.worldmap_continuation(fx.app);
    step_parallel(&fx);
    /* The decode's last step: the composite filled in place. */
    areas->composite_loaded = 1;
    RedrawRequest_Clear(&fx.app->redraw_request);
    Assets_Finished(fx.app->assets, wm_key(), true);
    step_parallel(&fx);
    CHECK(queued_all(fx.app) == 0, "the continuation did not end once the map came");
    CHECK(!App_WorldMapContinuationPending(fx.app), "the ended continuation is still listed");
    CHECK(RS_WorldMap_IsLoaded(fx.app->host.worldmap), "the map was not applied");
    CHECK(RedrawRequest_Pending(&fx.app->redraw_request), "applying the map asked for no redraw");
    CHECK(RS_WorldMap_CurrentArea(fx.app->host.worldmap) == area_before,
        "the area the scripts pointed the map at changed when the map applied");
    fixture_free(&fx);
}

static void
test_worldmap_closed_before_it_lands(void)
{
    struct Fixture fx;
    struct ToriRS_WorldMapAreas* areas;

    printf("TEST: the map's interface closed before the map came: cancelled, nothing applied, nothing left\n");
    fixture_init(&fx);
    app_tasks_scripts_bind_host(fx.app);
    wm_open(&fx);
    areas = wm_publish_areas(&fx);

    fx.app->host.worldmap_continuation(fx.app);
    step_parallel(&fx);
    wm_close(&fx);
    CHECK(!App_WorldMapContinuationPending(fx.app), "the closed element's continuation is still pending");
    step_parallel(&fx);
    CHECK(queued_all(fx.app) == 0, "the cancelled continuation did not exit");
    /* The load is the table's and goes on: it lands with no one to apply it. */
    areas->composite_loaded = 1;
    Assets_Finished(fx.app->assets, wm_key(), true);
    step_parallel(&fx);
    CHECK(!RS_WorldMap_IsLoaded(fx.app->host.worldmap), "a cancelled continuation applied the map");
    CHECK(RS_Pending_Count(fx.app->pending, APP_CONTINUATION_WORLDMAP) == 0, "a continuation is still listed");
    fixture_free(&fx);
}

static void
test_worldmap_reopened_joins_the_one_load(void)
{
    struct Fixture fx;
    struct ToriRS_WorldMapAreas* areas;

    printf("TEST: a map closed and reopened while it loads: a new continuation, one load, the newest applies\n");
    fixture_init(&fx);
    app_tasks_scripts_bind_host(fx.app);
    wm_open(&fx);
    areas = wm_publish_areas(&fx);

    fx.app->host.worldmap_continuation(fx.app);
    step_parallel(&fx);
    CHECK(g_started == 1, "the first open started %d loads", g_started);
    wm_close(&fx);
    wm_open(&fx);
    fx.app->host.worldmap_continuation(fx.app);
    CHECK(App_WorldMapContinuationPending(fx.app), "the reopened element has no continuation");
    step_parallel(&fx);
    CHECK(g_started == 1, "the reopen started a second load (%d)", g_started);
    CHECK(queued_all(fx.app) == 1, "%d tasks after the reopen, not the new one alone", queued_all(fx.app));
    areas->composite_loaded = 1;
    Assets_Finished(fx.app->assets, wm_key(), true);
    step_parallel(&fx);
    CHECK(queued_all(fx.app) == 0, "the reopened map's continuation did not end");
    CHECK(RS_WorldMap_IsLoaded(fx.app->host.worldmap), "the reopened map was not applied");
    fixture_free(&fx);
}

static void
test_worldmap_logout_cancels(void)
{
    struct Fixture fx;

    printf("TEST: a logout (or a world hop) while the map loads cancels its continuation\n");
    fixture_init(&fx);
    app_tasks_scripts_bind_host(fx.app);
    wm_open(&fx);
    (void)wm_publish_areas(&fx);

    fx.app->host.worldmap_continuation(fx.app);
    step_parallel(&fx);
    /* App_Logout's cancel (app_net.c). */
    (void)RS_Pending_Cancel(fx.app->pending, RS_PendingScope_All());
    step_parallel(&fx);
    CHECK(queued_all(fx.app) == 0, "the continuation outlived the logout");
    CHECK(!RS_WorldMap_IsLoaded(fx.app->host.worldmap), "a cancelled continuation applied the map");
    fixture_free(&fx);
}

/* ---- U9: TRIGGER_ONDIALOGABORT keeps wire order --------------------------- */

static void
test_dialog_abort_runs_on_the_packet_queue(void)
{
    struct Fixture fx;
    struct PktRunClientScript held;
    int32_t idx;
    struct VarPManager varps;
    static struct RS_Event events[16];
    struct RS_EventRing ring;
    struct RS_ServerState state;
    struct RevPacket packet;

    printf("TEST: onDialogAbort listeners are raised by the packet, after the held scripts (U9)\n");
    fixture_init(&fx);

    idx = UITree_FindByComponentId(fx.app->tree, WIDGET);
    UITree_HookWriteAt(fx.app->tree, idx, UITREE_HOOK_ON_DIALOG_ABORT, 1234, NULL, 0, 0, NULL, 0);

    /* A RUNCLIENTSCRIPT earlier in the tick, held for the fence. */
    memset(&held, 0, sizeof(held));
    held.script_id = 4321;
    RS_ClientScriptQueue_Hold(&fx.app->pending_clientscripts, &held, 1);

    VarPManager_Init(&varps);
    memset(&ring, 0, sizeof(ring));
    /* Every record the model requires (RS_ServerState_Apply asserts each),
     * bound to the fixture's App as the client binds them per packet. */
    App_ServerStateBind(fx.app, &state);
    state.varps = &varps;
    state.invs = &fx.invs;
    state.rev_number = -1;
    state.events = (struct RS_EventSink){ .ring = &ring, .entries = events, .capacity = 16,
                                          .full = RS_EVENT_RING_OVERWRITE };
    {
        memset(&packet, 0, sizeof(packet));
        packet.packet_type = PKT_NAME_TRIGGER_ONDIALOGABORT;
        App_GameProto_Exec(fx.app, &state, &packet);
    }

    CHECK(queued_all(fx.app) == 0,
        "a listener went to the load queue, where later packets overtake it");
    CHECK(queued(fx.app->main_queue.queue) == 0, "a script was put on the main queue as a task");
    CHECK(RS_CS2_RaisedCount(&fx.app->host) == 2 && RS_CS2_RaisedScript(&fx.app->host, 0) == 4321 &&
              RS_CS2_RaisedScript(&fx.app->host, 1) == 1234,
        "%d scripts are raised, not the held one and then the listener", RS_CS2_RaisedCount(&fx.app->host));
    CHECK(RS_ClientScriptQueue_Count(&fx.app->pending_clientscripts) == 0,
        "the script held before the abort was not released ahead of it");
    fixture_free(&fx);
}

/* ---- an obj model a later set made stale --------------------------------- */

#define COLD_OBJ 4151
#define COLD_OBJ_MODEL 99990

/* A resident objtype whose inventory model is not: the set can pose the
 * widget at once, and its model is one continuation. */
static void
add_cold_model_obj(
    struct Fixture* fx,
    int obj_id,
    int zoom2d)
{
    struct ToriRS_Objtype* obj = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*obj));

    assert(obj);
    obj->inventory_model_id = COLD_OBJ_MODEL;
    obj->resize_x = obj->resize_y = obj->resize_z = 128;
    obj->xan2d = 300;
    obj->yan2d = 600;
    obj->zoom2d = zoom2d;
    CacheProvider_ObjtypeAdd(fx->app->provider, obj_id, obj);
}

/* One triangle: enough of a model for the bridge to build the obj's. */
static struct ToriRS_Model*
one_triangle(void)
{
    struct ToriRS_Model* m = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m));

    assert(m);
    m->vertex_count = 3;
    m->face_count = 1;
    m->vertices_x = ToriMem_Calloc(ToriMem_Assets(), 3, sizeof(*m->vertices_x));
    m->vertices_y = ToriMem_Calloc(ToriMem_Assets(), 3, sizeof(*m->vertices_y));
    m->vertices_z = ToriMem_Calloc(ToriMem_Assets(), 3, sizeof(*m->vertices_z));
    m->face_indices_a = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m->face_indices_a));
    m->face_indices_b = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m->face_indices_b));
    m->face_indices_c = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m->face_indices_c));
    m->face_colors = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m->face_colors));
    m->face_colors_a = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m->face_colors_a));
    m->face_colors_b = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m->face_colors_b));
    m->face_colors_c = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m->face_colors_c));
    assert(m->vertices_x);
    assert(m->vertices_y);
    assert(m->vertices_z);
    assert(m->face_indices_a);
    assert(m->face_indices_b);
    assert(m->face_indices_c);
    assert(m->face_colors);
    assert(m->face_colors_a);
    assert(m->face_colors_b);
    assert(m->face_colors_c);
    m->vertices_x[1] = 64;
    m->vertices_z[2] = 64;
    m->face_indices_b[0] = 1;
    m->face_indices_c[0] = 2;
    return m;
}

static int
host_set_model_zoom(
    struct CS2VM2_Thread* t,
    int component_id,
    int zoom)
{
    struct CS2VM_HostRequest req;

    memset(&req, 0, sizeof(req));
    req.kind = CS2VM_HOST_REQUEST_CC_SETMODELANGLE;
    req.u.CC_SETMODELANGLE.component_id = component_id;
    req.u.CC_SETMODELANGLE.angle_x = 512;
    req.u.CC_SETMODELANGLE.angle_y = 1024;
    req.u.CC_SETMODELANGLE.zoom = zoom;
    return RS_CS2Host_Exec(t, &req);
}

static int
host_set_object(
    struct CS2VM2_Thread* t,
    int component_id,
    int obj_id,
    int count)
{
    struct CS2VM_HostRequest req;

    memset(&req, 0, sizeof(req));
    req.kind = CS2VM_HOST_REQUEST_IF_SETOBJECT;
    req.u.IF_SETOBJECT.component_id = component_id;
    req.u.IF_SETOBJECT.obj_id = obj_id;
    req.u.IF_SETOBJECT.count = count;
    req.u.IF_SETOBJECT.num_mode = 0;
    return RS_CS2Host_Exec(t, &req);
}

/*
 * A script sets a cold obj on a MODEL widget (one continuation waits for its
 * model) and then clears the widget, `if_setobject(-1)`: a set that needs no
 * task, so it cancels none. The older task must not put its obj back when its
 * model lands -- the latest set wins. At 1528fc3a1 the first set held the
 * script until the model was here, so the clear always came last.
 */
static void
test_a_clear_outlives_an_obj_model(void)
{
    struct Fixture fx;
    struct AssetLoader loader = { .start = fake_start, .resident = fake_resident, .data = NULL };
    struct CS2VM2 vm;
    struct CS2VM2_Thread* t;
    int32_t idx;

    printf("TEST: a clear after a cold obj model on a MODEL widget is not undone when the model lands\n");
    if( !g_store )
    {
        printf("  skipped: no config store (CFGSTORE_CACHE); cc_setobject poses a MODEL widget from it\n");
        return;
    }
    fixture_init(&fx);
    Assets_SetLoader(fx.app->assets, ASSET_KIND_OBJ_MODEL, &loader);
    fx.app->scene = ToriDraw_SceneNew(
        TORIDRAW_SCENE_SMALL | TORIDRAW_SCENE_DEPTH_16K | TORIDRAW_SCENE_MODEL_ZBUFFER,
        TORIDRAW_SCRATCH_BUFFER_VERYHIGH_16K);
    if( !fx.app->scene )
        abort();
    UITreeSceneBridge_Init(&fx.app->bridge, fx.app->scene, fx.app->provider);
    RS_CS2Host_SetBridge(&fx.app->host, &fx.app->bridge);
    fx.app->host.world_user = fx.app;
    app_tasks_scripts_bind_host(fx.app);
    CS2VM2_Init(&vm);
    CS2VM2_BindHost(&vm, &fx.app->host, RS_CS2Host_Exec);
    t = CS2VM2_ThreadMain(&vm);
    idx = UITree_FindByComponentId(fx.app->tree, WIDGET);
    add_cold_model_obj(&fx, COLD_OBJ, 1500);

    CHECK(host_set_object(t, WIDGET, COLD_OBJ, 1) == CS2VM_EXECNO_OK, "the cold set stopped the script");
    CHECK(App_ScriptVisualPending(fx.app, APP_CONTINUATION_SCRIPT_OBJ_MODEL, WIDGET),
        "the cold obj's model has no task");
    step_parallel(&fx);
    CHECK(host_set_object(t, WIDGET, -1, 0) == CS2VM_EXECNO_OK, "the clear stopped the script");
    CHECK(UITree_CompItemId(fx.app->tree, idx) == UITREE_NO_OBJ, "the clear did not clear the node");

    /* The older set's model comes. */
    Assets_Finished(fx.app->assets, AssetKey_Make(ASSET_KIND_OBJ_MODEL, COLD_OBJ, 1), true);
    step_parallel(&fx);
    CHECK(queued_all(fx.app) == 0, "the obj model task did not end");
    CHECK(UITree_CompItemId(fx.app->tree, idx) == UITREE_NO_OBJ,
        "the widget holds obj %d again: the older set's task undid the later clear",
        UITree_CompItemId(fx.app->tree, idx));

    CS2VM2_Free(&vm);
    UITreeSceneBridge_Free(&fx.app->bridge);
    ToriDraw_SceneFree(fx.app->scene);
    fx.app->scene = NULL;
    fixture_free(&fx);
}

/*
 * loading_icon_orbit_build (the welcome screen's circle of runes) does, per
 * rune: cc_create(MODEL), cc_setobject(rune), cc_setmodelangle(.., zoom) with
 * a zoom stepped around the circle, and an onTimer that grows each zoom from
 * there. The reference poses the widget from the objtype inside CC_SETOBJECT,
 * so the script's own zoom lands on top of it and the runes stay staggered:
 * the circle turns. Here the set wrote the pose only when its cold model
 * landed, frames later, over the script's zoom -- every rune back on the
 * same zoom2d, and the circle pulsed all at once (4697d7696).
 */
static void
test_a_cold_obj_model_keeps_the_scripts_pose(void)
{
    struct Fixture fx;
    struct AssetLoader loader = { .start = fake_start, .resident = fake_resident, .data = NULL };
    struct CS2VM2 vm;
    struct CS2VM2_Thread* t;
    int32_t idx;

    printf("TEST: a cold obj model on a MODEL widget is posed by the set; its landing keeps the "
           "script's later zoom\n");
    if( !g_store )
    {
        printf("  skipped: no config store (CFGSTORE_CACHE); cc_setobject poses a MODEL widget from it\n");
        return;
    }
    fixture_init(&fx);
    Assets_SetLoader(fx.app->assets, ASSET_KIND_OBJ_MODEL, &loader);
    fx.app->scene = ToriDraw_SceneNew(
        TORIDRAW_SCENE_SMALL | TORIDRAW_SCENE_DEPTH_16K | TORIDRAW_SCENE_MODEL_ZBUFFER,
        TORIDRAW_SCRATCH_BUFFER_VERYHIGH_16K);
    if( !fx.app->scene )
        abort();
    UITreeSceneBridge_Init(&fx.app->bridge, fx.app->scene, fx.app->provider);
    RS_CS2Host_SetBridge(&fx.app->host, &fx.app->bridge);
    fx.app->host.world_user = fx.app;
    app_tasks_scripts_bind_host(fx.app);
    CS2VM2_Init(&vm);
    CS2VM2_BindHost(&vm, &fx.app->host, RS_CS2Host_Exec);
    t = CS2VM2_ThreadMain(&vm);
    idx = UITree_FindByComponentId(fx.app->tree, WIDGET);
    add_cold_model_obj(&fx, COLD_OBJ, 1500);

    CHECK(host_set_object(t, WIDGET, COLD_OBJ, 1) == CS2VM_EXECNO_OK, "the cold set stopped the script");
    CHECK(App_ScriptVisualPending(fx.app, APP_CONTINUATION_SCRIPT_OBJ_MODEL, WIDGET),
        "the cold obj's model has no task");
    /* The pose is the config store's record of the obj (the cache's, here
     * 4151), written inside the op: the fake objtype above only supplies the
     * model the continuation waits for. */
    assert(g_store);
    CHECK(UITree_CompRsModel(fx.app->tree, idx)->zoom == CfgStore_ObjCold(g_store, COLD_OBJ)->zoom2d &&
              UITree_CompRsModel(fx.app->tree, idx)->xan == CfgStore_ObjCold(g_store, COLD_OBJ)->xan2d &&
              UITree_CompRsModel(fx.app->tree, idx)->yan == CfgStore_ObjCold(g_store, COLD_OBJ)->yan2d,
        "the set did not pose the widget from the store's obj (zoom %d, xan %d, yan %d): "
        "cc_getmodelzoom after cc_setobject reads what the reference's opcode wrote",
        UITree_CompRsModel(fx.app->tree, idx)->zoom,
        UITree_CompRsModel(fx.app->tree, idx)->xan,
        UITree_CompRsModel(fx.app->tree, idx)->yan);
    step_parallel(&fx);

    /* The script's own pose, after the set (loading_icon_orbit_build). */
    CHECK(host_set_model_zoom(t, WIDGET, 2700) == CS2VM_EXECNO_OK, "the angle set stopped the script");
    CHECK(UITree_CompRsModel(fx.app->tree, idx)->zoom == 2700, "cc_setmodelangle did not write the zoom");

    /* The model lands. */
    CacheProvider_ModelAdd(fx.app->provider, COLD_OBJ_MODEL, one_triangle());
    Assets_Finished(fx.app->assets, AssetKey_Make(ASSET_KIND_OBJ_MODEL, COLD_OBJ, 1), true);
    step_parallel(&fx);
    CHECK(queued_all(fx.app) == 0, "the obj model task did not end");
    CHECK(UITree_CompItemId(fx.app->tree, idx) == COLD_OBJ, "the widget lost its obj");
    CHECK(UITree_CompRsModel(fx.app->tree, idx)->gamecache_model_id > 0,
        "the landed model was not bound to the widget");
    CHECK(UITree_CompRsModel(fx.app->tree, idx)->zoom == 2700 &&
              UITree_CompRsModel(fx.app->tree, idx)->xan == 512 &&
              UITree_CompRsModel(fx.app->tree, idx)->yan == 1024,
        "the model's landing re-posed the widget over the script's later cc_setmodelangle "
        "(zoom %d, xan %d, yan %d; the script wrote 2700, 512, 1024)",
        UITree_CompRsModel(fx.app->tree, idx)->zoom,
        UITree_CompRsModel(fx.app->tree, idx)->xan,
        UITree_CompRsModel(fx.app->tree, idx)->yan);

    CS2VM2_Free(&vm);
    UITreeSceneBridge_Free(&fx.app->bridge);
    ToriDraw_SceneFree(fx.app->scene);
    fx.app->scene = NULL;
    fixture_free(&fx);
}

/* ---- a widget that goes before its script's turn ------------------------- */

/* The widget a script was raised for is deleted, and its id taken by a new one,
 * before the script's turn: the script does not run, and the new widget is not
 * written. One raised for a widget that is still there runs. */
static void
test_a_script_whose_widget_went_does_not_run(void)
{
    uint16_t ops[] = { CS2_OP_PUSH_CONSTANT_INT, CS2_OP_CC_SETCOLOUR, CS2_OP_RETURN };
    int operands[] = { 0x234567, 0, 0 };
    char* strings[] = { NULL, NULL, NULL };
    struct CS2VM2_Script script = { .script_id = 99997, .op_count = 3, .opcodes = ops,
                                    .int_operands = operands, .string_operands = strings,
                                    .int_stack_depth = 4 };
    struct RS_CS2Call call;
    struct Fixture fx;
    int32_t root;
    int32_t gone;
    int32_t kept;
    int gone_id;
    int counted = 0;

    printf("TEST: a script whose widget went before its turn does not run\n");
    fixture_init(&fx);
    root = UITree_FindByComponentId(fx.app->tree, GROUP << 16);
    gone = UITree_CcCreate(fx.app->tree, root, GROUP << 16, 3, 0);
    kept = UITree_CcCreate(fx.app->tree, root, GROUP << 16, 3, 1);
    CHECK(gone >= 0 && kept >= 0, "no dynamic children");
    gone_id = UITree_CompComponentId(fx.app->tree, gone);
    CS2VM2_ScriptPrepare(&script); /* what a loader does */
    call = RS_CS2_CallMake(script.script_id, gone_id);
    call.script = &script;
    RS_CS2_Raise(&fx.app->host, &call, &counted);
    call.component_id = call.dot_component_id = UITree_CompComponentId(fx.app->tree, kept);
    RS_CS2_Raise(&fx.app->host, &call, &counted);
    CHECK(counted == 2, "a raised script is counted until it has ended (%d)", counted);

    UITree_CcDelete(fx.app->tree, gone);
    fx.app->tree->next_dynamic_uid = (uint16_t)(gone_id & 0xffff);
    gone = UITree_CcCreate(fx.app->tree, root, GROUP << 16, 3, 0);
    CHECK(UITree_CompComponentId(fx.app->tree, gone) == gone_id, "the id was not reused");

    CHECK(Cs2_TestRunRaised(&fx.app->host, UINT64_MAX) == 2, "two scripts had their turn");
    CHECK(counted == 0, "scripts that have ended are still counted (%d)", counted);
    CHECK(UITree_CompColour(fx.app->tree, gone) == 0,
        "the script wrote the widget that took its own widget's id");
    CHECK(UITree_CompColour(fx.app->tree, kept) == 0x234567, "the script whose widget is there did not run");
    fixture_free(&fx);
}

/* ---- what a script asks for is done before the next one runs -------------- */

#define MODAL_GROUP (GROUP + 1)
#define MODAL_WIDGET ((MODAL_GROUP << 16) | 1)

static void
count_close(void* user)
{
    (*(int*)user)++;
}

/* Two keys' worth of the same Escape: the layout's script closes the modals, and
 * the modal's own X would close them again. The reference unmounts at the first
 * script's end (deob Statics.method9167), so the second finds no widget: one
 * close reaches the server. */
static void
test_a_close_is_done_before_the_next_script(void)
{
    uint16_t ops[] = { CS2_OP_PUSH_CONSTANT_INT, CS2_OP_PUSH_CONSTANT_INT, CS2_OP_IF_SETCOLOUR,
                       CS2_OP_IF_CLOSE, CS2_OP_RETURN };
    int operands[] = { 0x345678, WIDGET, 0, 0, 0 };
    char* strings[] = { NULL, NULL, NULL, NULL, NULL };
    uint16_t close_ops[] = { CS2_OP_IF_CLOSE, CS2_OP_RETURN };
    int close_operands[] = { 0, 0 };
    char* close_strings[] = { NULL, NULL };
    struct CS2VM2_Script again = { .script_id = 99996, .op_count = 5, .opcodes = ops,
                                   .int_operands = operands, .string_operands = strings,
                                   .int_stack_depth = 4 };
    struct CS2VM2_Script first = { .script_id = 99995, .op_count = 2, .opcodes = close_ops,
                                   .int_operands = close_operands, .string_operands = close_strings };
    struct UITreeNodeSpec spec = { .type = UIELEM_RS_LAYER, .component_id = MODAL_GROUP << 16 };
    struct RS_CS2Call call;
    struct Fixture fx;
    int32_t modal;
    int closes = 0;

    printf("TEST: a script after another's if_close finds the interface gone\n");
    fixture_init(&fx);
    RS_ClientPhase_BakeSettled(&fx.app->phase);
    fx.app->button_sink.close_modal = count_close;
    fx.app->button_sink.user = &closes;
    modal = UITree_Push(fx.app->tree, UITree_FindByComponentId(fx.app->tree, GROUP << 16), &spec);
    spec.component_id = MODAL_WIDGET;
    CHECK(UITree_Push(fx.app->tree, modal, &spec) >= 0, "no widget in the modal");
    UITree_InterfaceParentSet(fx.app->tree, GROUP << 16, MODAL_GROUP, 0);
    CS2VM2_ScriptPrepare(&again); /* what a loader does */
    CS2VM2_ScriptPrepare(&first);

    call = RS_CS2_CallMake(first.script_id, GROUP << 16);
    call.script = &first;
    RS_CS2_Raise(&fx.app->host, &call, NULL);
    call = RS_CS2_CallMake(again.script_id, MODAL_WIDGET);
    call.script = &again;
    RS_CS2_Raise(&fx.app->host, &call, NULL);
    /* The scripts' half of App_MainQueueStep. */
    while( RS_CS2_RunNextRaised(&fx.app->host, UINT64_MAX) )
        (void)app_cs2_deliver_outbox(fx.app);

    CHECK(RS_CS2_RaisedCount(&fx.app->host) == 0, "the scripts had no turn");
    CHECK(closes == 1, "the server was told to close %d times", closes);
    CHECK(UITree_FindByComponentId(fx.app->tree, MODAL_WIDGET) < 0, "the modal is still mounted");
    CHECK(UITree_CompColour(fx.app->tree, UITree_FindByComponentId(fx.app->tree, WIDGET)) == 0,
        "the closed interface's script ran");
    fixture_free(&fx);
}

/* ---- G1: a typed burst's scripts run one at a time, in order ------------- */

#define LINE_VARC 335
#define LINE_CALLEE 99980

/* One pass of the load queue as TaskRunner_Step walks it: every task that
 * is not waiting on a read or parked gets one step. */
static int
parallel_pass(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Pass* pass)
{
    struct ToriRS_Task* task;
    struct ToriRS_Task* next;
    int ran = 0;

    for( task = queue->head; task; task = next )
    {
        next = task->next;
        if( task->parked )
            continue;
        (void)ToriRS_TaskQueue_RunTask(queue, pass, task);
        ran++;
    }
    return ran;
}

/* One pass of the main queue as TaskRunner_Step walks it. */
static int
main_pass(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Pass* pass)
{
    struct ToriRS_Task* task = queue->head;

    /* A FIFO pass (TaskRunner_Step on the main queue): only the head runs,
     * and a parked head holds everything behind it. */
    if( !task || task->parked )
        return 0;
    (void)ToriRS_TaskQueue_RunTask(queue, pass, task);
    return 1;
}

static void
test_a_typed_burst_keeps_every_key(void)
{
    /* chatdefault_onkey's shape (clientscript 73): read the line, add the key,
     * write it back. Each key of a burst raises one, and each is given the key
     * as an argument that names the event -- the event of when it was raised. */
    static char const keys[] = "abcd";
    uint16_t ops[] = { CS2_OP_PUSH_VARC_STRING, CS2_OP_PUSH_INT_LOCAL, CS2_OP_APPEND_CHAR,
                       CS2_OP_POP_VARC_STRING, CS2_OP_RETURN };
    int operands[] = { LINE_VARC, 0, 0, LINE_VARC, 0 };
    char* strings[] = { NULL, NULL, NULL, NULL, NULL };
    struct CS2VM2_Script script = { .script_id = 99981, .op_count = 5, .opcodes = ops,
                                    .int_operands = operands, .string_operands = strings,
                                    .int_argument_count = 1, .local_int_count = 1,
                                    .int_stack_depth = 4, .str_stack_depth = 2 };
    int const key_argument = CS2VM_SCRIPT_ARG_KEY_PRESSED;
    struct RS_CS2Call call = RS_CS2_CallMake(script.script_id, -1);
    struct VarCManager varcs;
    struct Fixture fx;

    printf("TEST: a burst of keys typed in one frame keeps every key (G1)\n");
    fixture_init(&fx);
    VarCManager_Init(&varcs);
    fx.app->host.varcs = &varcs;
    CS2VM2_ScriptPrepare(&script); /* what a loader does */
    call.script = &script;
    call.ints = &key_argument;
    call.count = 1;
    for( int k = 0; keys[k]; k++ )
    {
        RS_CS2_SetEventKey(&fx.app->host, 0, keys[k]);
        RS_CS2_Raise(&fx.app->host, &call, NULL);
    }
    CHECK(VarCManager_GetString(&varcs, LINE_VARC)[0] == '\0', "a raised script ran before its turn");
    CHECK(Cs2_TestRunRaised(&fx.app->host, UINT64_MAX) == 4, "four scripts had their turn");
    CHECK(strcmp(VarCManager_GetString(&varcs, LINE_VARC), "abcd") == 0,
        "the typed line is \"%s\", not \"abcd\"", VarCManager_GetString(&varcs, LINE_VARC));
    fx.app->host.varcs = NULL;
    VarCManager_Free(&varcs);
    fixture_free(&fx);
}

/*
 * A TIMER FIRE RAISED BEHIND OTHER SCRIPTS RUNS THE HOOK THE WIDGET HOLDS WHEN
 * ITS TURN COMES (RS_CS2_RaiseTimer): one of those scripts may replace it. A
 * hook cleared meanwhile, or a widget gone, fires nothing.
 */
#define TIMER_VARC 337

static void
timer_script_add(
    struct Fixture* fx,
    int script_id,
    char* says)
{
    uint16_t ops[] = { CS2_OP_PUSH_VARC_STRING, CS2_OP_PUSH_CONSTANT_STRING, CS2_OP_JOIN_STRING,
                       CS2_OP_POP_VARC_STRING, CS2_OP_RETURN };
    int operands[] = { TIMER_VARC, 0, 2, TIMER_VARC, 0 };
    char* strings[] = { NULL, says, NULL, NULL, NULL };
    struct CS2VM2_Script script = { .script_id = script_id, .op_count = 5, .opcodes = ops,
                                    .int_operands = operands, .string_operands = strings,
                                    .str_stack_depth = 2 };
    struct CS2VM2_Script* cached = ToriMem_Alloc(ToriMem_Script(), sizeof(*cached));

    assert(cached);
    CS2VM2_ScriptInit(cached);
    CHECK(CS2VM2_ScriptCopy(&script, cached), "script %d is cached", script_id);
    CacheProvider_ClientScriptAdd(fx->app->provider, script_id, cached);
}

static void
test_a_timer_fire_runs_the_hook_it_finds(void)
{
    struct Fixture fx;
    struct VarCManager varcs;
    char old_hook[] = "old";
    char new_hook[] = "new";
    int32_t widget;
    int32_t root;

    printf("TEST: a timer fire raised behind other scripts runs the hook the widget holds in its turn\n");
    fixture_init(&fx);
    VarCManager_Init(&varcs);
    fx.app->host.varcs = &varcs;
    timer_script_add(&fx, 99971, old_hook);
    timer_script_add(&fx, 99972, new_hook);
    widget = UITree_FindByComponentId(fx.app->tree, WIDGET);
    root = UITree_FindByComponentId(fx.app->tree, GROUP << 16);
    CHECK(widget >= 0 && root >= 0, "the fixture's two nodes");

    UITree_HookWriteAt(fx.app->tree, widget, UITREE_HOOK_ON_TIMER, 99971, NULL, 0, 0, NULL, 0);
    UITree_HookWriteAt(fx.app->tree, root, UITREE_HOOK_ON_TIMER, 99971, NULL, 0, 0, NULL, 0);
    RS_CS2_RaiseTimer(&fx.app->host, widget);
    RS_CS2_RaiseTimer(&fx.app->host, root);
    UITree_HookWriteAt(fx.app->tree, widget, UITREE_HOOK_ON_TIMER, 99972, NULL, 0, 0, NULL, 0);
    UITree_HookWriteAt(fx.app->tree, root, UITREE_HOOK_ON_TIMER, -1, NULL, 0, 0, NULL, 0);
    CHECK(Cs2_TestRunRaised(&fx.app->host, UINT64_MAX) == 2, "two fires had their turn");
    CHECK(strcmp(VarCManager_GetString(&varcs, TIMER_VARC), "new") == 0,
        "the fires ran \"%s\", not the one hook that was there", VarCManager_GetString(&varcs, TIMER_VARC));
    fx.app->host.varcs = NULL;
    VarCManager_Free(&varcs);
    fixture_free(&fx);
}

/*
 * A DRAG-COMPLETE HOOK HAS ITS TURN BEFORE THE DROP'S PACKET. A widget dropped
 * on a widget armed as a drag target: the intent dispatch raises the source's
 * onDragComplete, and posts the drop's IF_BUTTOND in a task behind it -- the reference's
 * order (deob 242 Statics.java 36333-36336: the script, then the packet).
 * Nothing runs during the dispatch, and the main queue's drain runs the script
 * and then the packet.
 */
#define DROP_VARC 336
#define DROP_SCRIPT 99970

static void
test_a_drag_complete_hook_runs_before_its_packet(void)
{
    uint16_t ops[] = { CS2_OP_PUSH_CONSTANT_STRING, CS2_OP_POP_VARC_STRING, CS2_OP_RETURN };
    int operands[] = { 0, DROP_VARC, 0 };
    char done[] = "dropped";
    char* strings[] = { done, NULL, NULL };
    struct CS2VM2_Script script = { .script_id = DROP_SCRIPT, .op_count = 3, .opcodes = ops,
                                    .int_operands = operands, .string_operands = strings,
                                    .str_stack_depth = 1 };
    struct CS2VM2_Script* cached;
    struct VarCManager varcs;
    struct Fixture fx;
    struct AppFrame f;
    struct UIIntent* intent;
    struct ToriRS_Task const* head;
    int32_t widget;
    int32_t root;
    int passes = 0;

    printf("TEST: a drag-complete hook runs before the drop's packet\n");
    fixture_init(&fx);
    VarCManager_Init(&varcs);
    fx.app->host.varcs = &varcs;
    cached = ToriMem_Alloc(ToriMem_Script(), sizeof(*cached));
    assert(cached);
    CS2VM2_ScriptInit(cached);
    CHECK(CS2VM2_ScriptCopy(&script, cached), "the drop script is cached");
    CacheProvider_ClientScriptAdd(fx.app->provider, DROP_SCRIPT, cached);

    widget = UITree_FindByComponentId(fx.app->tree, WIDGET);
    root = UITree_FindByComponentId(fx.app->tree, GROUP << 16);
    CHECK(widget >= 0 && root >= 0, "the fixture's two nodes");
    UITree_HookWriteAt(fx.app->tree, widget, UITREE_HOOK_ON_DRAG_COMPLETE,
        DROP_SCRIPT, NULL, 0, 0, NULL, 0);
    /* The root is armed as a drag target (IF_SETEVENTS bit 20). */
    App_IfEventsSet(fx.app, GROUP << 16, -1, -1, UITREE_FLAG_DRAG_ON);
    fx.app->inv_drag.component_id = -1;

    memset(&f, 0, sizeof(f));
    intent = &f.out.intents[0];
    intent->component_id = WIDGET;
    intent->has_node_identity = 1;
    intent->node_index = widget;
    intent->node_incarnation = UITree_CompIncarnation(fx.app->tree, widget);
    UIIntent_SetHook(fx.app->tree, intent, widget, UITREE_HOOK_ON_DRAG_COMPLETE);
    intent->has_drag_target = 1;
    intent->is_drag_complete = 1;
    intent->drag_target_id = GROUP << 16;
    intent->has_drag_target_identity = 1;
    intent->drag_target_node_index = root;
    intent->drag_target_node_incarnation = UITree_CompIncarnation(fx.app->tree, root);
    f.out.intent_count = 1;

    app_frame_dispatch_intents(fx.app, &f);

    CHECK(VarCManager_GetString(&varcs, DROP_VARC)[0] == '\0',
        "the drop script ran during the dispatch (\"%s\"), not on the main queue",
        VarCManager_GetString(&varcs, DROP_VARC));
    CHECK(RS_CS2_RaisedCount(&fx.app->host) == 1 && RS_CS2_RaisedScript(&fx.app->host, 0) == DROP_SCRIPT,
        "the drop script is not the one raised");
    head = fx.app->main_queue.queue->head;
    CHECK(queued(fx.app->main_queue.queue) == 1 && head && strcmp(head->name, "ButtonDSend") == 0,
        "the main queue's head is %s, not the drop's packet", head ? head->name : "-");
    CHECK(fx.app->main_queue.frame_settle_pending, "the frame owes no settle for the script");
    CHECK(f.ran_cs2, "the frame was not told a script was dispatched");

    /* One step of the drain (App_MainQueueStep): what was raised before the head was
     * posted, then the head. */
    CHECK(Cs2_TestRunRaised(&fx.app->host, TaskRunner_HeadNumber(&fx.app->main_queue)) == 1,
        "the script did not have its turn before the packet");
    CHECK(strcmp(VarCManager_GetString(&varcs, DROP_VARC), "dropped") == 0,
        "the drop script did not reach its end (\"%s\")", VarCManager_GetString(&varcs, DROP_VARC));
    CHECK(fx.app->main_queue.queue->head == head, "the packet went before the script");
    while( fx.app->main_queue.queue->head && passes++ < 8 )
    {
        (void)main_pass(fx.app->main_queue.queue, fx.pass);
        (void)parallel_pass(fx.app->load_queue.queue, fx.pass);
    }
    CHECK(!fx.app->main_queue.queue->head, "the main queue holds tasks after %d passes", passes);
    CHECK(strcmp(VarCManager_GetString(&varcs, DROP_VARC), "dropped") == 0,
        "the drop script did not run to its end (\"%s\")", VarCManager_GetString(&varcs, DROP_VARC));

    fx.app->host.varcs = NULL;
    VarCManager_Free(&varcs);
    UIIfEventTable_Free(&fx.app->if_events);
    fixture_free(&fx);
}

/*
 * A click on a widget runs its on_op script and then tells the server (deob
 * Statics.method3476): what the script sends is there when IF_BUTTON comes. The
 * display name box lives by it: "Look up name" sends the name from its script,
 * and a button that came first was answered with the name before.
 */
#define BUTTON_VARC 337
#define BUTTON_SCRIPT 99971

static void
test_a_button_s_script_runs_before_its_packet(void)
{
    uint16_t ops[] = { CS2_OP_PUSH_CONSTANT_STRING, CS2_OP_POP_VARC_STRING, CS2_OP_RETURN };
    int operands[] = { 0, BUTTON_VARC, 0 };
    char done[] = "pressed";
    char* strings[] = { done, NULL, NULL };
    struct CS2VM2_Script script = { .script_id = BUTTON_SCRIPT, .op_count = 3, .opcodes = ops,
                                    .int_operands = operands, .string_operands = strings,
                                    .str_stack_depth = 1 };
    struct CS2VM2_Script* cached;
    struct VarCManager varcs;
    struct Fixture fx;
    struct UIMinimenu* menu;
    struct ToriRS_Network* net;
    struct ToriRS_Task const* head;
    struct SideAppBindingTable const no_side_apps = { 0 };
    int32_t widget;

    printf("TEST: a button's script runs before its packet\n");
    fixture_init(&fx);
    VarCManager_Init(&varcs);
    fx.app->host.varcs = &varcs;
    cached = ToriMem_Alloc(ToriMem_Script(), sizeof(*cached));
    assert(cached);
    CS2VM2_ScriptInit(cached);
    CHECK(CS2VM2_ScriptCopy(&script, cached), "the button's script is cached");
    CacheProvider_ClientScriptAdd(fx.app->provider, BUTTON_SCRIPT, cached);
    widget = UITree_FindByComponentId(fx.app->tree, WIDGET);
    UITree_HookWriteAt(
        fx.app->tree, widget, UITREE_HOOK_ON_OP, BUTTON_SCRIPT, NULL, 0, 0, NULL, 0);
    App_IfEventsSet(fx.app, WIDGET, -1, -1, 1 << 1); /* op 1 is the server's */
    net = calloc(1, sizeof(*net));
    menu = calloc(1, sizeof(*menu));
    assert(net);
    assert(menu);
    net->rev = GameProtoRev_OSRS239();
    fx.app->net = net;
    fx.app->side_apps = SideApps_New(&no_side_apps);
    fx.app->world_views.frame = &fx.app->world_views.views[APP_VIEW_RUNNER];
    fx.app->world_views.frame->minimenu = menu;
    menu->option_count = 1;
    menu->options[0].action = REVCONFIG_MINIMENU_IF_BUTTON;
    menu->options[0].action_index = 0;
    menu->options[0].pick.kind = UI_MINIMENU_PICK_UI;
    menu->options[0].pick.id = WIDGET;

    CHECK(app_minimenu_run_option(fx.app, 0, 5, 5) == 1, "the row ran no script");
    CHECK(
        RS_CS2_RaisedCount(&fx.app->host) == 1 &&
            RS_CS2_RaisedScript(&fx.app->host, 0) == BUTTON_SCRIPT,
        "the button's script is not the one raised");
    head = fx.app->main_queue.queue->head;
    CHECK(
        queued(fx.app->main_queue.queue) == 1 && head && strcmp(head->name, "IfButtonSend") == 0,
        "the main queue's head is %s, not the button's packet",
        head ? head->name : "-");
    CHECK(
        Cs2_TestRunRaised(&fx.app->host, TaskRunner_HeadNumber(&fx.app->main_queue)) == 1,
        "the script did not have its turn before the packet");
    CHECK(
        strcmp(VarCManager_GetString(&varcs, BUTTON_VARC), "pressed") == 0,
        "the button's script did not reach its end");
    CHECK(fx.app->main_queue.queue->head == head, "the packet went before the script");

    /* An op key is the same click. */
    (void)main_pass(fx.app->main_queue.queue, fx.pass);
    CHECK(!fx.app->main_queue.queue->head, "the packet was not written");
    CHECK(app_cs2_send_widget_op(fx.app, WIDGET, 1) == 1, "the key's op is not the server's");
    head = fx.app->main_queue.queue->head;
    CHECK(head && strcmp(head->name, "IfButtonSend") == 0, "a key's packet does not wait for its script");
    (void)main_pass(fx.app->main_queue.queue, fx.pass);

    fx.app->net = NULL;
    fx.app->world_views.frame->minimenu = NULL;
    SideApps_Free(fx.app->side_apps);
    fx.app->side_apps = NULL;
    free(menu);
    free(net);
    fx.app->host.varcs = NULL;
    VarCManager_Free(&varcs);
    UIIfEventTable_Free(&fx.app->if_events);
    fixture_free(&fx);
}

/* A sealed task that is ready here is on no queue, and is work all the same: the loop
 * gives it what is left of a frame while something is pending, and a test waits for it. */
static void
test_a_ready_sealed_task_is_pending(void)
{
    struct Fixture fx;
    struct TaskReadyList sealed;
    struct TaskReady place;

    memset(&sealed, 0, sizeof(sealed));
    memset(&place, 0, sizeof(place));
    fixture_init(&fx);
    fx.app->later_queue.queue->sealed = &sealed;
    CHECK(!App_AsyncPending(fx.app), "nothing is pending");
    CHECK(!App_ClientBusy(fx.app), "and the client is not busy");
    TaskReadyList_Give(&sealed, &place);
    TaskReadyList_Put(&sealed, &place, 0);
    CHECK(App_AsyncPending(fx.app), "a ready sealed task is pending");
    CHECK(App_ClientBusy(fx.app), "and the client is busy with it");
    fx.app->later_queue.queue->sealed = NULL;
    fixture_free(&fx);
}

int
main(void)
{
    g_store = CfgStoreTest_BuildFromCache();
    if( !g_store )
        printf("note: no cache for the config store (CFGSTORE_CACHE): the cases whose ops read a value are skipped\n");
    test_a_drag_complete_hook_runs_before_its_packet();
    test_a_button_s_script_runs_before_its_packet();
    test_a_timer_fire_runs_the_hook_it_finds();
    test_a_newer_set_cancels_a_loc_model();
    test_a_server_set_cancels_a_loc_model();
    test_a_server_player_model_cancels_script_models();
    test_a_second_loc_set_replaces_the_first();
    test_a_closed_group_drops_the_loc_model();
    test_a_pack_hands_its_models_to_one_task();
    test_dialog_abort_runs_on_the_packet_queue();
    test_a_script_whose_widget_went_does_not_run();
    test_a_close_is_done_before_the_next_script();
    test_a_clear_outlives_an_obj_model();
    test_a_cold_obj_model_keeps_the_scripts_pose();
    test_a_typed_burst_keeps_every_key();
    test_worldmap_one_continuation_per_element();
    test_worldmap_lands_and_applies();
    test_worldmap_closed_before_it_lands();
    test_worldmap_reopened_joins_the_one_load();
    test_worldmap_logout_cancels();
    test_a_ready_sealed_task_is_pending();

    if( g_failures )
    {
        printf("app_tasks_scripts_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("app_tasks_scripts_test: OK\n");
    return 0;
}

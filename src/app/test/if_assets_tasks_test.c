/*
 * The interface-assets family's continuations (app/app_tasks_if_assets.c):
 * an interface head (IF_SETMODEL, IF_SETOBJECT, IF_SETNPCHEAD) and an
 * inventory slot's icon, each one task on the load queue, on a stack App
 * whose assets table has fake loaders the test answers by hand.
 *
 * Pins:
 *   - U1: IF_SETOBJECT whose third field names a count variant wants the
 *     variant's model chain too (an IF3 widget draws the variant), not only
 *     the base obj's.
 *   - U2: an npc head wants its models' textures (only IF_SETMODEL did); a
 *     head task applies only to the head it was made for -- one replaced
 *     behind it lands nothing; a newer set cancels the older task before it
 *     asks for anything; a forgotten head cancels its task.
 *   - Icons are wanted when a container changes, one task per slot that
 *     lacks one, not duplicated by a second change; a slot emptied cancels
 *     its task; a load that does not come is asked for again after the
 *     INV_ICONS back-off, never given up on.
 *   - Textures: each a built model wants and the provider lacks is one
 *     publish task (app/app_textures.c), not a callback waiter; a repeat
 *     adds none, a failed load ends it and is remembered, a cancel ends it.
 *   - Sprites (moved from engine/test/cache_trim_test.c with the bridge's
 *     own pending list): a node bound to a sprite that is not resident gets a
 *     scene id at once and one fill task (SpriteFillContinuation) listed in the
 *     pending index; the sprite loads once through the assets table, is asked
 *     for again only after the SPRITE back-off, fills the reserved id when it
 *     lands; an id the sprites table does not list is never bound, and a
 *     reservation it stops listing ends its task unasked; a provider with no
 *     sprite loader reserves nothing; a logout's cancel is followed by the
 *     reservation being wanted again (the bridge outlives the session).
 *
 * Run: make -C src test-if-assets-tasks
 */
#include "app.h"
#include "app/app_internal.h"
#include "app/test/test_continuations.h"
#include "task/asyncio.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/uitree_scene_bridge.h"
#include "mem/torimem_toridraw.h"
#include "world/entity_npc.h"
#include "world/world.h"
#include "game/rs_entity_sync.h"
#include "mem/torirs_mem.h"
#include "engine/toridraw_model_from_torirs.h"
#include "toridraw_light_model.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "render/overlay_stage.h"
#include "game/rs_healthbar.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_failures;

#define TEST_ASSERT(cond, what)                                                                    \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (what));                                \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* ---- the fixture: an App with the queue, the tables and a provider ------- */

#define LOADS_MAX 64

struct Loads
{
    struct AssetKey keys[LOADS_MAX];
    int count;
};

static struct Loads g_loads;

static enum AssetStart
fake_start(
    void* data,
    struct Assets* assets,
    struct AssetKey key)
{
    (void)data;
    (void)assets;
    assert(g_loads.count < LOADS_MAX);
    g_loads.keys[g_loads.count++] = key;
    return ASSET_START_LOADING;
}

static bool
fake_resident(
    void* data,
    struct AssetKey key)
{
    return App_AssetResident((struct App*)data, key);
}

static int
loads_of(
    enum AssetKind kind,
    int id,
    int variant)
{
    int n = 0;
    for( int i = 0; i < g_loads.count; i++ )
        if( g_loads.keys[i].kind == (int)kind && g_loads.keys[i].id == id &&
            g_loads.keys[i].variant == variant )
            n++;
    return n;
}

struct Fixture
{
    struct App app;
    struct CacheProvider provider;
    struct CacheProviderVTable vtable;
    struct ToriRS_Pass* pass;
};

static void
fixture_init(struct Fixture* fx)
{
    static enum AssetKind const kinds[] = {
        ASSET_KIND_MODEL, ASSET_KIND_TEXTURE, ASSET_KIND_OBJ_MODEL, ASSET_KIND_CONFIG
    };
    struct VarPType varp_type = { 0 };

    memset(fx, 0, sizeof(*fx));
    memset(&g_loads, 0, sizeof(g_loads));
    fx->provider.vtable = &fx->vtable;
    CacheProvider_InitEngineCaches(&fx->provider);
    fx->app.provider = &fx->provider;
    VarPManager_Init(&fx->app.varps);
    (void)VarPManager_SetVarpTypes(&fx->app.varps, &varp_type, 1);
    fx->app.load_queue.queue = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetTriggers(fx->app.load_queue.queue, &fx->app.trigger_state);
    /* App_WorkLater queues on the later queue (App_Init makes it the
     * later queue); this fixture pumps one queue by hand, so it is
     * that queue too. */
    fx->app.later_queue.queue = fx->app.load_queue.queue;
    ToriRS_TaskQueue_SetLater(fx->app.load_queue.queue);
    fx->app.scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(fx->app.scene);
    UITreeSceneBridge_Init(&fx->app.bridge, fx->app.scene, &fx->provider);
    App_AssetsInit(&fx->app);
    App_PendingInit(&fx->app);
    app_landing_queue_init(&fx->app);
    for( size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++ )
        App_AssetsSetLoader(&fx->app, kinds[i], fake_start, fake_resident);
    InvManager_Init(&fx->app.invs);
    fx->pass = ToriRS_Pass_New();
}

static void
fixture_free(struct Fixture* fx)
{
    TEST_ASSERT(fx->app.load_queue.queue->head == NULL, "every task ended");
    TEST_ASSERT(RS_Pending_Listed(fx->app.pending) == 0, "and unlisted itself");
    ToriRS_TaskQueue_Free(fx->app.load_queue.queue);
    app_landing_queue_free(&fx->app);
    App_PendingFree(&fx->app);
    App_AssetsFree(&fx->app);
    ToriRS_Pass_Free(fx->pass);
    InvManager_Free(&fx->app.invs);
    UIIfModels_Free(&fx->app.if_models);
    UITreeSceneBridge_Free(&fx->app.bridge);
    ToriDraw_SceneFree(fx->app.scene);
    VarPManager_Free(&fx->app.varps);
    CacheProvider_FreeEngineCaches(&fx->provider);
}

/* Step the load queue until nothing more can progress, as a frame does. */
static void
pump(struct Fixture* fx)
{
    for( int pass = 0; pass < 8; pass++ )
    {
        struct ToriRS_Task* task;

        TestContinuations_BetweenTurns(&fx->app.landing_queue);
        task = fx->app.load_queue.queue->head;
        while( task )
        {
            struct ToriRS_Task* next = task->next;
            /* A parked task is not run: only what it parked on readies it. */
            if( !task->parked )
                (void)ToriRS_TaskQueue_RunTask(fx->app.load_queue.queue, fx->pass, task);
            task = next;
        }
    }
}

static int
queued(struct Fixture const* fx)
{
    int n = RS_Pending_Listed(fx->app.pending);
    for( struct ToriRS_Task* t = fx->app.load_queue.queue->head; t; t = t->next )
        n++;
    return n;
}

static void
add_obj(
    struct Fixture* fx,
    int obj_id,
    int model_id,
    int count_co,
    int count_obj)
{
    struct ToriRS_Objtype* obj = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*obj));
    assert(obj);
    obj->inventory_model_id = model_id;
    obj->resize_x = obj->resize_y = obj->resize_z = 128;
    obj->count_co[0] = count_co;
    obj->count_obj[0] = count_obj;
    CacheProvider_ObjtypeAdd(&fx->provider, obj_id, obj);
}

static struct UIIfHead const*
head_of(
    struct Fixture const* fx,
    int com_id)
{
    int i = UIIfModels_HeadIndex(&fx->app.if_models, com_id);
    return i >= 0 ? &fx->app.if_models.heads[i] : NULL;
}

/* ---- U1: the count variant -------------------------------------------- */

static void
test_obj_wants_its_count_variant(void)
{
    struct Fixture fx;
    struct UIIfHead const* head;
    int const com = 0x00c10003;

    printf("TEST: IF_SETOBJECT wants the count variant's chain\n");
    fixture_init(&fx);
    /* Obj 1000 draws as 1001 from a stack of 5. */
    add_obj(&fx, 1000, 50, 5, 1001);
    add_obj(&fx, 1001, 51, 0, 0);

    App_SetInterfaceObjModel(&fx.app, com, 1000, 7);
    TEST_ASSERT(App_IfModelPending(&fx.app, com), "the set made a task");
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_OBJ_MODEL, 1000, 1) == 1, "it wants the base obj's chain");
    TEST_ASSERT(loads_of(ASSET_KIND_OBJ_MODEL, 1000, 7) == 0, "one link at a time");
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_OBJ_MODEL, 1000, 1), true);
    pump(&fx);
    TEST_ASSERT(
        loads_of(ASSET_KIND_OBJ_MODEL, 1000, 7) == 1,
        "U1: and the chain of the variant a quantity of 7 draws");
    head = head_of(&fx, com);
    TEST_ASSERT(head && !head->landed, "nothing lands while the variant is out");
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_OBJ_MODEL, 1000, 7), false);
    pump(&fx);
    head = head_of(&fx, com);
    TEST_ASSERT(head && head->landed && head->scene_id == -1, "a chain that did not come lands nothing to show");
    TEST_ASSERT(!App_IfModelPending(&fx.app, com), "and the task is gone");

    /* The same set again: it landed nothing to show, so it is asked for
     * again (a set that landed a composite keeps it). */
    App_SetInterfaceObjModel(&fx.app, com, 1000, 7);
    TEST_ASSERT(App_IfModelPending(&fx.app, com), "a head that showed nothing is asked for again when set");

    /* A quantity that names no variant wants the base only. */
    App_SetInterfaceObjModel(&fx.app, com, 1001, 3);
    pump(&fx);
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_OBJ_MODEL, 1001, 1), false);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_OBJ_MODEL, 1001, 3) == 0, "no variant, no second chain");
    fixture_free(&fx);
}

/* ---- U2: textures, and the check at landing ---------------------------- */

static void
test_npc_head_wants_textures(void)
{
    struct Fixture fx;
    struct ToriRS_Npctype* npc;
    struct ToriRS_Model* model;
    int const com = 0x00e70001;

    printf("TEST: an npc head wants its models' textures\n");
    fixture_init(&fx);
    npc = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*npc));
    assert(npc);
    npc->transform_varbit = -1;
    npc->transform_varp = -1;
    npc->heads_count = 2;
    npc->heads = ToriMem_Alloc(ToriMem_Assets(), 2 * sizeof(*npc->heads));
    assert(npc->heads);
    npc->heads[0] = -1; /* skipped, as NpcType.getHead does */
    npc->heads[1] = 70;
    CacheProvider_NpctypeAdd(&fx.provider, 500, npc);

    App_SetInterfaceNpcHead(&fx.app, com, 500);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 70, 0) == 1, "it wants the head model");
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, -1, 0) == 0, "and not the -1 slot");

    /* The model comes, with one textured face. */
    model = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*model));
    assert(model);
    model->face_count = 2;
    model->face_textures = ToriMem_Alloc(ToriMem_Assets(), 2 * sizeof(*model->face_textures));
    assert(model->face_textures);
    model->face_textures[0] = -1;
    model->face_textures[1] = 33;
    CacheProvider_ModelAdd(&fx.provider, 70, model);
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 70, 0), true);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_TEXTURE, 33, 0) == 1, "U2: an npc head wants its texture");
    TEST_ASSERT(head_of(&fx, com) && !head_of(&fx, com)->landed, "and waits for it");

    /* The script binds the widget itself: the head and its task go. */
    app_cs2_widget_model_direct(&fx.app, com);
    TEST_ASSERT(!App_IfModelPending(&fx.app, com), "a forgotten head cancels its task");
    pump(&fx);
    TEST_ASSERT(head_of(&fx, com) == NULL, "and nothing comes back for it");
    fixture_free(&fx);
}

/* An npc's head is lit as every interface model is, not as its body: the
 * type's own ambient and contrast are the world's (deob class308.method7279;
 * bridge_light_npc_head). Lit as the body, the faces under Romeo's jaw drew a
 * dotted dark line along it that RuneLite does not have (2026-12-28). */
static void
test_npc_head_has_the_interface_light(void)
{
    struct Fixture fx;
    struct ToriRS_Npctype* npc;
    struct ToriRS_Model* model;
    struct ToriDraw_ModelHandle scene = { 0 };
    struct ToriDraw_ModelHandle body = { 0 };
    struct ToriDraw_ModelHandle head;
    int const x[4] = { 0, 60, -50, 5 };
    int const y[4] = { -90, 0, 0, 0 };
    int const z[4] = { 0, -40, -45, 70 };
    int const faces[4][3] = { { 0, 1, 2 }, { 0, 3, 1 }, { 0, 2, 3 }, { 1, 3, 2 } };
    int as_scene = 0;
    int as_body = 0;

    printf("TEST: an npc head has the interface light\n");
    fixture_init(&fx);
    model = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*model));
    assert(model);
    model->vertex_count = 4;
    model->face_count = 4;
#define ARRAY(field, n)                                                                            \
    model->field = ToriMem_Calloc(ToriMem_Assets(), (n), sizeof(*model->field));                   \
    assert(model->field)
    ARRAY(vertices_x, 4);
    ARRAY(vertices_y, 4);
    ARRAY(vertices_z, 4);
    ARRAY(face_indices_a, 4);
    ARRAY(face_indices_b, 4);
    ARRAY(face_indices_c, 4);
    ARRAY(face_colors, 4);
    ARRAY(face_colors_a, 4);
    ARRAY(face_colors_b, 4);
    ARRAY(face_colors_c, 4);
#undef ARRAY
    for( int i = 0; i < 4; i++ )
    {
        model->vertices_x[i] = x[i];
        model->vertices_y[i] = y[i];
        model->vertices_z[i] = z[i];
        model->face_indices_a[i] = faces[i][0];
        model->face_indices_b[i] = faces[i][1];
        model->face_indices_c[i] = faces[i][2];
        model->face_colors[i] = 4550;
    }
    scene.kind = body.kind = TORIDRAWMK_MODEL;
    scene.u.model.model = ToriDraw_ModelFromToriRS(model);
    body.u.model.model = ToriDraw_ModelFromToriRS(model);
    CacheProvider_ModelAdd(&fx.provider, 71, model);

    npc = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*npc));
    assert(npc);
    npc->transform_varbit = -1;
    npc->transform_varp = -1;
    npc->ambient = 40;
    npc->contrast = 250;
    npc->heads_count = 1;
    npc->heads = ToriMem_Alloc(ToriMem_Assets(), sizeof(*npc->heads));
    assert(npc->heads);
    npc->heads[0] = 71;
    CacheProvider_NpctypeAdd(&fx.provider, 501, npc);

    head = ToriDraw_SceneModelGet(
        fx.app.scene, UITreeSceneBridge_EnsureNpcHead(&fx.app.bridge, 501));
    TEST_ASSERT(head.kind == TORIDRAWMK_MODEL, "the head is made");
    ToriDraw_LightModelScene(scene, 0, 0);
    ToriDraw_LightModelActor(body, npc->contrast, npc->ambient);
    for( int f = 0; f < 4; f++ )
    {
        struct ToriDraw_Model const* h = head.u.model.model;
        as_scene += h->face_colors_a[f] == scene.u.model.model->face_colors_a[f] &&
                    h->face_colors_b[f] == scene.u.model.model->face_colors_b[f];
        as_body += h->face_colors_a[f] == body.u.model.model->face_colors_a[f] &&
                   h->face_colors_b[f] == body.u.model.model->face_colors_b[f];
    }
    TEST_ASSERT(as_scene == 4, "lit as an interface model");
    TEST_ASSERT(as_body < 4, "and not as the npc's body");
    ToriDraw_ModelFree(scene.u.model.model);
    ToriDraw_ModelFree(body.u.model.model);
    fixture_free(&fx);
}

static void
test_model_task_checks_its_head(void)
{
    struct Fixture fx;
    struct UIIfHead const* head;
    int const com = 0x01000002;
    int const other = 0x01000003;

    printf("TEST: a head task applies only to the head it was made for\n");
    fixture_init(&fx);

    App_SetInterfaceModel(&fx.app, com, 80);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 80, 0) == 1, "it wants the model");
    /* Replaced without the store's set (nothing told the task). */
    (void)UIIfModels_SetHead(&fx.app.if_models, com, UI_IFHEAD_MODEL, 81, 0, 0);
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 80, 0), false);
    pump(&fx);
    head = head_of(&fx, com);
    TEST_ASSERT(head && head->npc_id == 81 && !head->landed, "U2: the old task landed nothing on the new head");
    TEST_ASSERT(queued(&fx) == 0, "and ended");

    /* Two sets before a pump: the older is cancelled before it asks. */
    App_SetInterfaceModel(&fx.app, other, 90);
    App_SetInterfaceModel(&fx.app, other, 91);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 90, 0) == 0, "the replaced set asked for nothing");
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 91, 0) == 1, "the newest asked for its model");
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 91, 0), false);
    pump(&fx);
    head = head_of(&fx, other);
    TEST_ASSERT(head && head->npc_id == 91 && head->landed, "the newest landed");
    /* The head with no task (replaced behind its back) is wanted again by
     * the bind; here by hand, as the bind would. */
    App_IfModelContinuation(&fx.app, com);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 81, 0) == 1, "wanted again, it asks for its own model");
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 81, 0), false);
    pump(&fx);
    TEST_ASSERT(head_of(&fx, com)->landed, "and lands");
    fixture_free(&fx);
}

/* ---- inventory icons --------------------------------------------------- */

static void
test_icons_wanted_on_change(void)
{
    struct Fixture fx;
    int ids[3] = { 2000, INV_MANAGER_EMPTY_OBJ_ID, 2000 };
    int counts[3] = { 1, 0, 1 };
    int slot2[1] = { 2 };
    int empty_id[1] = { INV_MANAGER_EMPTY_OBJ_ID };
    int empty_count[1] = { 0 };
    int const backpack = INV_MANAGER_CONTAINER_BACKPACK;

    printf("TEST: inventory icons are wanted when a slot changes\n");
    fixture_init(&fx);
    add_obj(&fx, 2000, 60, 0, 0);
    InvManager_EnsureContainer(&fx.app.invs, backpack, 28, "Backpack");

    InvManager_ApplyFull(&fx.app.invs, backpack, ids, counts, 3);
    App_InvIconsContinuation(&fx.app, backpack);
    TEST_ASSERT(App_InvIconsPending(&fx.app) == 2, "one task per slot that lacks an icon");
    App_InvIconsContinuation(&fx.app, backpack);
    TEST_ASSERT(App_InvIconsPending(&fx.app) == 2 && queued(&fx) == 2, "a second change adds none");
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_OBJ_MODEL, 2000, 1) == 1, "one load for the item, however many slots");

    InvManager_ApplyPartial(&fx.app.invs, backpack, slot2, empty_id, empty_count, 1);
    App_InvIconsContinuation(&fx.app, backpack);
    TEST_ASSERT(App_InvIconsPending(&fx.app) == 1, "an emptied slot's task is cancelled");

    /* The model never comes: the obj's chain is still missing its model. */
    fx.app.host.client.now_ms = 1000;
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_OBJ_MODEL, 2000, 1), false);
    pump(&fx);
    TEST_ASSERT(App_InvIconsPending(&fx.app) == 1, "a load that did not come is not given up");
    TEST_ASSERT(loads_of(ASSET_KIND_OBJ_MODEL, 2000, 1) == 1, "and is not asked for at once");
    /* The pause (500 ms) is waited as client cycles of 20 ms: a named
     * cycle wait, TASK_AWAIT_CYCLE. 400 ms in, not yet. */
    fx.app.host.client.now_ms = 1400;
    for( int i = 0; i < 20; i++ )
        FrameClockSerial_NoteLogicCycle(&fx.app.frame_clock.serial);
        App_CycleClockTick(&fx.app);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_OBJ_MODEL, 2000, 1) == 1, "nor before the pause is over");
    fx.app.host.client.now_ms = 1600;
    for( int i = 0; i < 10; i++ )
        FrameClockSerial_NoteLogicCycle(&fx.app.frame_clock.serial);
        App_CycleClockTick(&fx.app);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_OBJ_MODEL, 2000, 1) == 2, "but after it, it asks again");

    /* The item goes: its task ends without baking anything. */
    {
        int none[1] = { INV_MANAGER_EMPTY_OBJ_ID };
        int zero[1] = { 0 };
        InvManager_ApplyFull(&fx.app.invs, backpack, none, zero, 1);
    }
    App_InvIconsContinuation(&fx.app, backpack);
    TEST_ASSERT(App_InvIconsPending(&fx.app) == 0, "an emptied container wants nothing");
    pump(&fx);
    fixture_free(&fx);
}

/* ---- textures: one publish task per texture a model wants --------------- */

static void
test_texture_publish_is_a_task(void)
{
    struct Fixture fx;
    int const ids[] = { 41, 41, 42 };
    int const again[] = { 41 };

    printf("TEST: a texture a model wants is one continuation until it lands\n");
    fixture_init(&fx);
    App_TexturesWant(&fx.app, ids, 3);
    TEST_ASSERT(App_TexturePublishPending(&fx.app, 41), "41 is a pending task");
    TEST_ASSERT(App_TexturePublishPending(&fx.app, 42), "and so is 42");
    TEST_ASSERT(queued(&fx) == 2, "one task each, the repeat added nothing");
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_TEXTURE, 41, 0) == 1, "one load for 41");
    App_TexturesWant(&fx.app, again, 1);
    TEST_ASSERT(queued(&fx) == 2, "a rebuilt model asks nothing more while it loads");

    /* 41 does not come: the table remembers it, the task ends, and a later
     * model naming it asks for nothing. */
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_TEXTURE, 41, 0), false);
    pump(&fx);
    TEST_ASSERT(!App_TexturePublishPending(&fx.app, 41), "a failed load ends its task");
    TEST_ASSERT(
        Assets_State(fx.app.assets, AssetKey_Make(ASSET_KIND_TEXTURE, 41, 0)) == ASSET_STATE_FAILED,
        "and is remembered");
    App_TexturesWant(&fx.app, again, 1);
    TEST_ASSERT(!App_TexturePublishPending(&fx.app, 41), "so it is not asked for again");
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_TEXTURE, 41, 0) == 1, "still one load");

    /* A logout cancels what is still waiting. */
    RS_Pending_Cancel(fx.app.pending, RS_PendingScope_All());
    pump(&fx);
    TEST_ASSERT(!App_TexturePublishPending(&fx.app, 42), "a cancel ends the other");
    fixture_free(&fx);
}

/* ---- sprites: a reservation is one fill task ---------------------------- */

static struct ToriRS_Task*
no_sprite_task(
    struct CacheProvider* provider,
    int sprite_id)
{
    (void)provider;
    (void)sprite_id;
    assert(0 && "the assets table's loader is the test's: the provider is never asked");
    return NULL;
}

static struct ToriRS_Sprite*
drawable_sprite(void)
{
    struct ToriRS_Sprite* sprite = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*sprite));
    assert(sprite);
    sprite->frames = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*sprite->frames));
    assert(sprite->frames);
    sprite->frame_count = 1;
    sprite->frames[0].pixels_argb =
        ToriMem_Alloc(ToriMem_Assets(), sizeof(*sprite->frames[0].pixels_argb));
    assert(sprite->frames[0].pixels_argb);
    sprite->frames[0].pixels_argb[0] = 0xff55aa33u;
    sprite->frames[0].width = 1;
    sprite->frames[0].height = 1;
    sprite->frames[0].crop_width = 1;
    sprite->frames[0].crop_height = 1;
    return sprite;
}

static void
sprite_fixture_init(struct Fixture* fx)
{
    fixture_init(fx);
    fx->vtable.Task_SpriteLoad = no_sprite_task;
    App_AssetsSetLoader(&fx->app, ASSET_KIND_SPRITE, fake_start, fake_resident);
    App_IfAssetsBindBridge(&fx->app);
}

static void
cycles(
    struct Fixture* fx,
    int n)
{
    for( int i = 0; i < n; i++ )
        FrameClockSerial_NoteLogicCycle(&fx->app.frame_clock.serial);
    App_CycleClockTick(&fx->app);
}

static void
test_sprite_reservation_fills_when_it_lands(void)
{
    struct Fixture fx;
    struct AssetKey const key88 = AssetKey_Make(ASSET_KIND_SPRITE, 88, 0);
    uint64_t revision;
    int scene_id;

    printf("TEST: a sprite bound before it is resident is one fill task until it lands\n");
    sprite_fixture_init(&fx);

    scene_id = UITreeSceneBridge_BindSprite(&fx.app.bridge, 88);
    TEST_ASSERT(scene_id > 0, "a sprite that is not resident is bound");
    TEST_ASSERT(!ToriDraw_SceneSpriteHas(fx.app.scene, scene_id), "the reservation holds nothing yet");
    TEST_ASSERT(UITreeSceneBridge_EnsureSprite(&fx.app.bridge, 88) == scene_id,
        "a second lookup finds the reservation");
    TEST_ASSERT(App_SpriteFillPending(&fx.app, 88), "its fill is a pending task");
    TEST_ASSERT(UITreeSceneBridge_BindSprite(&fx.app.bridge, 88) == scene_id, "a rebind keeps the id");
    TEST_ASSERT(App_SpriteFillsPending(&fx.app) == 1 && queued(&fx) == 1, "and adds no second fill");

    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_SPRITE, 88, 0) == 1, "the first pump asks once");
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_SPRITE, 88, 0) == 1, "and not again while it loads");

    /* The read comes back empty: asked again only after the pause. */
    Assets_Finished(fx.app.assets, key88, false);
    pump(&fx);
    TEST_ASSERT(App_SpriteFillPending(&fx.app, 88), "a load that did not come is not given up");
    TEST_ASSERT(loads_of(ASSET_KIND_SPRITE, 88, 0) == 1, "nor asked for at once");
    cycles(&fx, 20); /* 400 ms of the 500 */
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_SPRITE, 88, 0) == 1, "nor inside the pause");
    cycles(&fx, 10);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_SPRITE, 88, 0) == 2, "but after it, it asks again");

    /* It lands: the reservation is filled, the revision moves, the task ends. */
    revision = UITreeSceneBridge_AssetRevision(&fx.app.bridge);
    CacheProvider_SpriteAdd(&fx.provider, 88, drawable_sprite());
    Assets_Finished(fx.app.assets, key88, true);
    pump(&fx);
    TEST_ASSERT(ToriDraw_SceneSpriteHas(fx.app.scene, scene_id), "the landed sprite fills its scene id");
    TEST_ASSERT(!App_SpriteFillPending(&fx.app, 88), "and its task has ended");
    TEST_ASSERT(UITreeSceneBridge_AssetRevision(&fx.app.bridge) != revision,
        "filling a reservation advances the revision");
    TEST_ASSERT(UITreeSceneBridge_BindSprite(&fx.app.bridge, 88) == scene_id, "a rebind keeps the id");
    TEST_ASSERT(App_SpriteFillsPending(&fx.app) == 0, "and asks for nothing");
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_SPRITE, 88, 0) == 2, "a filled sprite is not loaded again");

    /* Absent from the sprites table: never bound; and a reservation made
     * before the table answered ends its task without asking again. */
    CacheProvider_SpriteMarkAbsent(&fx.provider, 99);
    TEST_ASSERT(UITreeSceneBridge_BindSprite(&fx.app.bridge, 99) == -1, "an absent sprite is not bound");
    TEST_ASSERT(!App_SpriteFillPending(&fx.app, 99), "and has no fill");
    scene_id = UITreeSceneBridge_BindSprite(&fx.app.bridge, 100);
    TEST_ASSERT(scene_id > 0, "sprite 100 is bound");
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_SPRITE, 100, 0) == 1, "and asked for");
    CacheProvider_SpriteMarkAbsent(&fx.provider, 100);
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_SPRITE, 100, 0), false);
    pump(&fx);
    TEST_ASSERT(!App_SpriteFillPending(&fx.app, 100), "an absent sprite's fill ends");
    cycles(&fx, 400);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_SPRITE, 100, 0) == 1, "and it is never asked for again");
    TEST_ASSERT(UITreeSceneBridge_BindSprite(&fx.app.bridge, -1) == -1, "-1 is not bound");

    fixture_free(&fx);
}

static void
test_sprite_reservation_outlives_a_logout(void)
{
    struct Fixture fx;
    int scene_id;

    printf("TEST: a logout's cancel is followed by the reservation wanted again\n");
    sprite_fixture_init(&fx);
    scene_id = UITreeSceneBridge_BindSprite(&fx.app.bridge, 88);
    TEST_ASSERT(scene_id > 0, "bound");
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_SPRITE, 88, 0) == 1, "asked for once");

    /* What App_Logout does: cancel everything, then hand the bridge's
     * reservations back to the filler. */
    TEST_ASSERT(RS_Pending_Cancel(fx.app.pending, RS_PendingScope_All()) == 1, "the fill is cancelled");
    TEST_ASSERT(!App_SpriteFillPending(&fx.app, 88), "and no longer pending");
    App_IfAssetsAfterLogout(&fx.app);
    TEST_ASSERT(App_SpriteFillPending(&fx.app, 88), "the reservation has a fill again");
    App_IfAssetsAfterLogout(&fx.app);
    TEST_ASSERT(App_SpriteFillsPending(&fx.app) == 1, "and only one");
    pump(&fx);
    TEST_ASSERT(queued(&fx) == 1, "the cancelled task has ended");
    TEST_ASSERT(loads_of(ASSET_KIND_SPRITE, 88, 0) == 1, "the load in flight is the one awaited");

    CacheProvider_SpriteAdd(&fx.provider, 88, drawable_sprite());
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_SPRITE, 88, 0), true);
    pump(&fx);
    TEST_ASSERT(ToriDraw_SceneSpriteHas(fx.app.scene, scene_id), "the reservation is filled");
    App_IfAssetsAfterLogout(&fx.app);
    TEST_ASSERT(App_SpriteFillsPending(&fx.app) == 0, "a filled reservation is not wanted again");
    fixture_free(&fx);
}

/* A provider with no numeric sprite loader (a dat1 cache names its sprites),
 * or a bridge with no filler: nothing would ever fill a reservation, so
 * nothing is reserved. */
static void
test_bind_without_a_loader_is_unbound(void)
{
    struct Fixture fx;

    printf("TEST: no sprite loader, or no filler, reserves nothing\n");
    fixture_init(&fx);
    App_IfAssetsBindBridge(&fx.app);
    TEST_ASSERT(UITreeSceneBridge_BindSprite(&fx.app.bridge, 88) == -1, "bound with no loader to fill it");
    TEST_ASSERT(App_SpriteFillsPending(&fx.app) == 0, "pending with no loader");
    fx.vtable.Task_SpriteLoad = no_sprite_task;
    UITreeSceneBridge_SetSpriteFiller(&fx.app.bridge, NULL, NULL);
    TEST_ASSERT(UITreeSceneBridge_BindSprite(&fx.app.bridge, 88) == -1, "bound with no filler");
    TEST_ASSERT(App_SpriteFillsPending(&fx.app) == 0, "pending with no filler");
    fixture_free(&fx);
}

/* E12: an npc's overhead from a sprite group other than the client's prayer
 * pack (a server headicon customisation naming its own group) is bound by
 * its id and loads through the assets table; every set slot is drawn, in
 * slot order; the prayer group draws from the client's own pack; and a type
 * with no customisation still draws its one icon. */
static void
test_npc_headicon_groups_load(void)
{
    struct Fixture fx;
    struct WorldEntity_NPC npc;
    struct ToriRS_Npctype type;
    struct AppNpcHeadicon icons[WORLD_NPC_HEADICON_SLOTS];
    int const prayer_scene = 4321;
    int n;

    printf("TEST: an npc headicon of any sprite group is bound and loads through the assets table\n");
    sprite_fixture_init(&fx);
    memset(&npc, 0, sizeof(npc));
    memset(&type, 0, sizeof(type));
    for( int i = 0; i < WORLD_NPC_HEADICON_SLOTS; i++ )
    {
        type.head_icon_group[i] = -1;
        type.head_icon_index[i] = -1;
        npc.headicon_group[i] = -1;
        npc.headicon_index[i] = -1;
    }
    npc.headicon_custom = true;
    npc.headicon_group[1] = 88;
    npc.headicon_index[1] = 0;
    npc.headicon_group[3] = APP_HEADICONS_PRAYER_GROUP;
    npc.headicon_index[3] = 2;
    npc.headicon_group[5] = 77; /* a group with no frame: not drawn */
    npc.headicon_index[5] = -1;

    n = app_overlay_npc_headicons(&fx.app, &type, &npc, prayer_scene, APP_HEADICONS_PRAYER_GROUP, icons);
    TEST_ASSERT(n == 2, "both set slots are drawn");
    TEST_ASSERT(n >= 1 && icons[0].scene_id > 0 && icons[0].scene_id != prayer_scene && icons[0].frame == 0,
        "group 88 first, bound by its id");
    TEST_ASSERT(n >= 2 && icons[1].scene_id == prayer_scene && icons[1].frame == 2,
        "the prayer group from the client's own pack");
    TEST_ASSERT(n >= 2 && icons[0].slot == 1 && icons[1].slot == 3, "each keeps its slot, which places it");
    TEST_ASSERT(App_SpriteFillPending(&fx.app, 88), "group 88 loads through its fill task");
    TEST_ASSERT(!App_SpriteFillPending(&fx.app, 77), "a slot with no frame binds nothing");
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_SPRITE, 88, 0) == 1, "asked of the assets table once");

    /* It lands with one frame: frame 0 draws, frame 1 of it would not. */
    CacheProvider_SpriteAdd(&fx.provider, 88, drawable_sprite());
    if( loads_of(ASSET_KIND_SPRITE, 88, 0) == 1 )
        Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_SPRITE, 88, 0), true);
    pump(&fx);
    TEST_ASSERT(!App_SpriteFillPending(&fx.app, 88), "and it landed");
    npc.headicon_index[1] = 1;
    n = app_overlay_npc_headicons(&fx.app, &type, &npc, prayer_scene, APP_HEADICONS_PRAYER_GROUP, icons);
    TEST_ASSERT(n == 1 && icons[0].scene_id == prayer_scene, "a frame the group lacks is not drawn");

    /* No customisation: the type's one icon, an older cache's frame-only
     * icon from the prayer pack. */
    npc.headicon_custom = false;
    type.head_icon_index[0] = 4;
    n = app_overlay_npc_headicons(&fx.app, &type, &npc, prayer_scene, APP_HEADICONS_PRAYER_GROUP, icons);
    TEST_ASSERT(n == 1 && icons[0].scene_id == prayer_scene && icons[0].frame == 4, "the type's icon");
    fixture_free(&fx);
}

/*
 * A2: where an npc's overhead icon goes (deob Statics.method6709, the npc
 * branch, bytecode at offsets 2884-2915 as javap prints it):
 *
 *     draw(sx + vx - (w >> 1), sy + ((vy - h - 2) * (slot + 1) - h) - 4)
 *
 * (sx, sy) the anchor in the viewport, (vx, vy) the viewport's origin, w and
 * h the frame's art. Numbers from that, for a 25 x 25 icon and a 30 x 21 one,
 * the anchor at (300, 200) in the viewport:
 *   resizable (origin 0, 0): slot 0 at y 200 - 56 = 144, slot 1 at 117,
 *     slot 3 at 63 (a step of h + 2 = 27); x 300 - 12 = 288;
 *   fixed (origin 4, 4), on the canvas (304, 204): slot 0 at 204 - 4 + (4 -
 *     27) - 25 - 4 = 148, slot 1 at 125, slot 2 at 102 (a step of h + 2 - vy
 *     = 23); x 304 - 12 = 292;
 *   30 x 21, resizable: slot 0 at 200 - 2*21 - 6 = 152, x 300 - 15 = 285.
 * The player branch draws at x - 12 whatever the icon, and the old npc rule
 * was that one (y - 30, then 27 per drawn icon).
 */
static void
test_npc_headicon_placement(void)
{
    int x;
    int y;

    printf("TEST: an npc headicon is placed by its art and its slot, as the reference's npc branch\n");
    app_overlay_npc_headicon_place(300, 200, 0, 0, 25, 25, &x, &y);
    TEST_ASSERT(x == 288 && y == 144, "one icon, resizable: (288, 144)");
    app_overlay_npc_headicon_place(300, 200, 0, 1, 25, 25, &x, &y);
    TEST_ASSERT(x == 288 && y == 117, "slot 1, resizable: 27 above slot 0");
    app_overlay_npc_headicon_place(300, 200, 0, 3, 25, 25, &x, &y);
    TEST_ASSERT(y == 63, "slot 3 is placed by its slot, not its rank");
    app_overlay_npc_headicon_place(304, 204, 4, 0, 25, 25, &x, &y);
    TEST_ASSERT(x == 292 && y == 148, "one icon, fixed: (292, 148) on the canvas");
    app_overlay_npc_headicon_place(304, 204, 4, 1, 25, 25, &x, &y);
    TEST_ASSERT(y == 125, "slot 1, fixed: 23 above slot 0");
    app_overlay_npc_headicon_place(304, 204, 4, 2, 25, 25, &x, &y);
    TEST_ASSERT(y == 102, "slot 2, fixed: 23 above slot 1");
    app_overlay_npc_headicon_place(300, 200, 0, 0, 30, 21, &x, &y);
    TEST_ASSERT(x == 285 && y == 152, "a 30 x 21 icon is centred and lifted by its own size");
}

/*
 * I1: a TYPE with several headicon slots draws every one, each at its own
 * slot (deob Statics.method6709's npc branch walks the type's arrays,
 * class405.method9179 / method9181, when the server set none). No record in
 * cache.osrs239 or cache.osrs242 states more than slot 0, so the type is
 * stated here: slot 0 (prayer pack, frame 1) and slot 2 (frame 2). Placed by
 * A2's formula, a 25 x 25 icon over the anchor (300, 200) of a resizable
 * viewport: slot 0 at (288, 144), slot 2 at (288, 90) -- two steps of 27
 * above, not the next one up. A HEADICON_CUSTOM block then replaces all
 * eight slots (deob Statics ~47373, class86.method2903: the block's arrays,
 * -1 where its mask has no bit), so slot 2 is gone while it stands, and a
 * mask of 0 (method2904) gives the type's back.
 */
static void
test_npc_type_headicon_slots(void)
{
    struct Fixture fx;
    struct WorldEntity_NPC npc;
    struct ToriRS_Npctype type;
    struct AppNpcHeadicon icons[WORLD_NPC_HEADICON_SLOTS];
    int const prayer_scene = 4321;
    int x;
    int y;
    int n;

    printf("TEST: a type with several headicon slots draws each at its own slot\n");
    sprite_fixture_init(&fx);
    memset(&npc, 0, sizeof(npc));
    memset(&type, 0, sizeof(type));
    for( int i = 0; i < WORLD_NPC_HEADICON_SLOTS; i++ )
    {
        type.head_icon_group[i] = -1;
        type.head_icon_index[i] = -1;
        npc.headicon_group[i] = -1;
        npc.headicon_index[i] = -1;
    }
    type.head_icon_group[0] = APP_HEADICONS_PRAYER_GROUP;
    type.head_icon_index[0] = 1;
    type.head_icon_group[2] = APP_HEADICONS_PRAYER_GROUP;
    type.head_icon_index[2] = 2;

    n = app_overlay_npc_headicons(&fx.app, &type, &npc, prayer_scene, APP_HEADICONS_PRAYER_GROUP, icons);
    TEST_ASSERT(n == 2, "both of the type's slots are drawn");
    TEST_ASSERT(n >= 1 && icons[0].slot == 0 && icons[0].frame == 1 && icons[0].scene_id == prayer_scene,
        "slot 0, frame 1");
    TEST_ASSERT(n >= 2 && icons[1].slot == 2 && icons[1].frame == 2 && icons[1].scene_id == prayer_scene,
        "slot 2, frame 2");
    if( n >= 2 )
    {
        app_overlay_npc_headicon_place(300, 200, 0, icons[0].slot, 25, 25, &x, &y);
        TEST_ASSERT(x == 288 && y == 144, "slot 0 at (288, 144)");
        app_overlay_npc_headicon_place(300, 200, 0, icons[1].slot, 25, 25, &x, &y);
        TEST_ASSERT(x == 288 && y == 90, "slot 2 at (288, 90): placed by its slot");
    }

    /* HEADICON_CUSTOM with slot 1 only: the block's eight slots stand. */
    npc.headicon_custom = true;
    npc.headicon_group[1] = APP_HEADICONS_PRAYER_GROUP;
    npc.headicon_index[1] = 0;
    n = app_overlay_npc_headicons(&fx.app, &type, &npc, prayer_scene, APP_HEADICONS_PRAYER_GROUP, icons);
    TEST_ASSERT(n == 1 && icons[0].slot == 1 && icons[0].frame == 0, "the block's slot 1 alone");
    npc.headicon_custom = false;
    n = app_overlay_npc_headicons(&fx.app, &type, &npc, prayer_scene, APP_HEADICONS_PRAYER_GROUP, icons);
    TEST_ASSERT(n == 2 && icons[0].slot == 0 && icons[1].slot == 2, "a cleared block gives the type's back");
    fixture_free(&fx);
}

/*
 * I2: a player's overhead icons (deob Statics.method6709, the player branch;
 * javap of injected-client-1.12.33-deob.jar agrees). var27 starts at -2; the
 * overhead chat line, when up, takes 12; each health bar its height and 2;
 * a var27 still at -2 then becomes 5. The skull (field530) and the prayer
 * icon (field533) each do `var27 += 25` and draw at (x - 12, y - var27); the
 * hint arrow on that player draws frame 1 at y - (its art height + var27),
 * and that art is 25 tall (cache.osrs242 headicons_hint frame 1, 23 x 25).
 * Numbers, as lifts above the anchor (y = anchor y - lift):
 *   one prayer icon: 30;  skull and prayer: the skull 30, the prayer 55
 *   (above it; 85fbd0d4f drew no skull, and a second mask icon at 5, below);
 *   one icon under an overhead chat line: 35 (85fbd0d4f: 30, over the text);
 *   a default (5-pixel) health bar: 30; chat and that bar: 42;
 *   the hint arrow: 30 with no icon, 55 over one, 80 over two
 *   (85fbd0d4f: 25, 50, 75).
 */
static void
test_player_headicon_lifts(void)
{
    struct AppPlayerHeadicon icons[32];
    int lift;
    int n;

    printf("TEST: a player's overhead icons stack as the reference's var27\n");
    lift = app_overlay_overhead_lift(false, 0);
    TEST_ASSERT(lift == 5, "nothing above the head: the stack starts at 5");
    n = app_overlay_player_headicon_stack(-1, 1 << 2, &lift, icons);
    TEST_ASSERT(n == 1 && !icons[0].pk && icons[0].frame == 2 && icons[0].lift == 30, "one prayer icon at 30");
    TEST_ASSERT(app_overlay_player_hint_lift(25, lift) == 55, "the hint arrow over it at 55");

    lift = app_overlay_overhead_lift(false, 0);
    n = app_overlay_player_headicon_stack(0, 1 << 1, &lift, icons);
    TEST_ASSERT(n == 2, "skull and prayer: two icons");
    TEST_ASSERT(n >= 1 && icons[0].pk && icons[0].frame == 0 && icons[0].lift == 30, "the skull first, at 30");
    TEST_ASSERT(n >= 2 && !icons[1].pk && icons[1].frame == 1 && icons[1].lift == 55,
        "the prayer icon above it, at 55");
    TEST_ASSERT(app_overlay_player_hint_lift(25, lift) == 80, "the hint arrow over both at 80");

    lift = app_overlay_overhead_lift(false, 0);
    n = app_overlay_player_headicon_stack(-1, (1 << 0) | (1 << 2), &lift, icons);
    TEST_ASSERT(n == 2 && icons[0].lift == 30 && icons[1].lift == 55, "a mask's second icon stacks above, at 55");

    lift = app_overlay_overhead_lift(true, 0);
    TEST_ASSERT(lift == 10, "an overhead chat line takes 12 from -2");
    n = app_overlay_player_headicon_stack(-1, 1 << 2, &lift, icons);
    TEST_ASSERT(n == 1 && icons[0].lift == 35, "an icon under chat at 35");

    lift = app_overlay_overhead_lift(false, 5 + 2);
    n = app_overlay_player_headicon_stack(-1, 1 << 2, &lift, icons);
    TEST_ASSERT(n == 1 && icons[0].lift == 30, "over a 5-pixel health bar at 30");
    lift = app_overlay_overhead_lift(true, 5 + 2);
    n = app_overlay_player_headicon_stack(-1, 1 << 2, &lift, icons);
    TEST_ASSERT(n == 1 && icons[0].lift == 42, "over chat and that bar at 42");

    lift = app_overlay_overhead_lift(false, 0);
    n = app_overlay_player_headicon_stack(-1, 0, &lift, icons);
    TEST_ASSERT(n == 0 && app_overlay_player_hint_lift(25, lift) == 30, "a hint arrow over no icon at 30");
}

/* A w x h sprite with every pixel set, as a healthbar half. */
static struct ToriRS_Sprite*
sized_sprite(
    int w,
    int h)
{
    struct ToriRS_Sprite* sprite = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*sprite));
    assert(sprite);
    sprite->frames = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*sprite->frames));
    assert(sprite->frames);
    sprite->frame_count = 1;
    sprite->frames[0].pixels_argb =
        ToriMem_Alloc(ToriMem_Assets(), (size_t)(w * h) * sizeof(*sprite->frames[0].pixels_argb));
    assert(sprite->frames[0].pixels_argb);
    for( int i = 0; i < w * h; i++ )
        sprite->frames[0].pixels_argb[i] = 0xff00ff00u;
    sprite->frames[0].width = w;
    sprite->frames[0].height = h;
    sprite->frames[0].crop_width = w;
    sprite->frames[0].crop_height = h;
    return sprite;
}

/* Draws one full bar of `type` above `lift` at anchor (200, 100); answers the
 * first item's top and what the bar added to the lift. */
static int
healthbar_top(
    struct Fixture* fx,
    int type,
    int lift,
    int* out_added)
{
    struct WorldEntityFacet_Combat combat;
    int const width = fx->app.overheads.healthbars.types[type].width;

    memset(&combat, 0, sizeof(combat));
    combat.healthbar_type = type;
    combat.healthbar_start_cycle = 0;
    combat.healthbar_duration = 0;
    combat.healthbar_start_fill = width;
    combat.healthbar_end_fill = width;
    combat.healthbar_end_cycle = fx->app.world->cycle + 100;
    combat.healthbar_held_fill = -1;
    OverlayStage_Reset(&fx->app.overlays);
    *out_added = app_overlay_build_healthbar(&fx->app, &combat, 200, 100, lift);
    TEST_ASSERT(fx->app.overlays.world_count > 0, "the bar drew");
    return fx->app.overlays.world_count > 0 ? fx->app.overlays.world[0].y : 0;
}

/*
 * N1: where a health bar goes (deob Statics.method6709's bar loop: var27 = -2,
 * 12 for a chat line, then per bar `var27 += h` (a sprite bar's h is its back
 * sprite's field6911, a rectangle's 5), drawn with its top at sy - var27,
 * `var27 += 2`). Tops, as lifts above the anchor sy:
 *   rectangle                 3
 *   5-px sprite bar           3   (98a50bfdd: 2, centred at sy - h/2)
 *   8-px sprite bar           6   (98a50bfdd: 4)
 *   5 then 8 stacked          3, 13
 *   8 then 5 stacked          6, 13
 *   5-px under a chat line    15  (98a50bfdd: 2, the chat line ignored)
 * cache.osrs242's healthbar_standard_30 (id 0, the bar our server sends for
 * every size-1 npc, an imp among them) is the 5-px pair 2176/2177, 30 x 5.
 */
static void
test_healthbar_tops(void)
{
    struct Fixture fx;
    struct RS_HealthbarType* types;
    int added = 0;
    int second = 0;

    printf("TEST: health bars stack as the reference's var27\n");
    fixture_init(&fx);
    CacheProvider_SpriteAdd(&fx.provider, 2176, sized_sprite(30, 5));
    CacheProvider_SpriteAdd(&fx.provider, 2177, sized_sprite(30, 5));
    CacheProvider_SpriteAdd(&fx.provider, 3001, sized_sprite(50, 8));
    CacheProvider_SpriteAdd(&fx.provider, 3002, sized_sprite(50, 8));
    types = ToriMem_Calloc(ToriMem_Assets(), 3, sizeof(*types));
    assert(types);
    for( int i = 0; i < 3; i++ )
        RS_Healthbars_Defaults(&types[i]);
    types[1].front_sprite = 2176;
    types[1].back_sprite = 2177;
    types[1].width = 30;
    types[2].front_sprite = 3001;
    types[2].back_sprite = 3002;
    types[2].width = 50;
    fx.app.overheads.healthbars.types = types;
    fx.app.overheads.healthbars.count = 3;
    fx.app.world = World_New();
    fx.app.world->cycle = 1000;

    TEST_ASSERT(app_overlay_bars_base_lift(false) == -2, "the stack starts at -2");
    TEST_ASSERT(app_overlay_bars_base_lift(true) == 10, "and at 10 above a chat line");

    TEST_ASSERT(healthbar_top(&fx, 0, -2, &added) == 100 - 3 && added == 7, "a rectangle bar's top at sy - 3, adding 7");
    TEST_ASSERT(fx.app.overlays.world[0].h == 5, "five rows tall");
    TEST_ASSERT(healthbar_top(&fx, 1, -2, &added) == 100 - 3 && added == 7, "a 5-px sprite bar's top at sy - 3, adding 7");
    TEST_ASSERT(fx.app.overlays.world[0].x == 200 - 15, "centred on its 30-px span");
    TEST_ASSERT(healthbar_top(&fx, 2, -2, &added) == 100 - 6 && added == 10, "an 8-px sprite bar's top at sy - 6, adding 10");

    (void)healthbar_top(&fx, 1, -2, &added);
    second = healthbar_top(&fx, 2, -2 + added, &added);
    TEST_ASSERT(second == 100 - 13, "an 8-px bar over a 5-px bar at sy - 13");
    (void)healthbar_top(&fx, 2, -2, &added);
    second = healthbar_top(&fx, 1, -2 + added, &added);
    TEST_ASSERT(second == 100 - 13, "a 5-px bar over an 8-px bar at sy - 13");

    TEST_ASSERT(healthbar_top(&fx, 1, app_overlay_bars_base_lift(true), &added) == 100 - 15,
        "a 5-px sprite bar under a chat line at sy - 15");
    TEST_ASSERT(healthbar_top(&fx, 0, app_overlay_bars_base_lift(true), &added) == 100 - 15,
        "and a rectangle the same");

    fx.app.overheads.healthbars.types = NULL;
    fx.app.overheads.healthbars.count = 0;
    ToriMem_Free(ToriMem_Assets(), types);
    World_Free(fx.app.world);
    fx.app.world = NULL;
    fixture_free(&fx);
}

/* E12 HEAD_CUSTOM: an IF_SETNPCHEAD_ACTIVE head of an npc carrying a
 * chathead customisation loads the override's models, not the type's heads,
 * keyed by the override (a second override is a second head). */
static void
test_npc_head_custom_loads_its_models(void)
{
    struct Fixture fx;
    struct ToriRS_Npctype* type;
    struct WorldEntity_NPC* npc;
    struct UIIfHead const* head;
    int const com = 0x00e70002;
    int const models[2] = { 71, 72 };
    int idx;

    printf("TEST: a chathead customisation's head loads the override's models\n");
    fixture_init(&fx);
    type = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*type));
    assert(type);
    type->transform_varbit = -1;
    type->transform_varp = -1;
    type->heads_count = 1;
    type->heads = ToriMem_Alloc(ToriMem_Assets(), sizeof(*type->heads));
    assert(type->heads);
    type->heads[0] = 70;
    CacheProvider_NpctypeAdd(&fx.provider, 500, type);
    fx.app.world = World_New();
    RS_EntitySync_Init(&fx.app.esync);
    idx = World_NpcSpawn(fx.app.world, 9, 500, 0, 10, 10, 1, (struct WorldEntityFacet_IdleAnimations){ 0 });
    npc = World_EntityPoolGet(&fx.app.world->entities.npc, idx);
    World_NpcSetServerSlot(fx.app.world, idx, 12);
    RS_EntitySync_RegisterNpc(&fx.app.esync, 12, 9, idx);
    {
        struct WorldNpcOverrideIn in = { .models_sent = true, .model_count = 2, .models = models };
        World_NpcSetHeadCustom(fx.app.world, idx, &in);
    }

    App_SetInterfaceNpcHeadCustom(&fx.app, com, idx);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 71, 0) == 1, "it wants the override's first model");
    if( loads_of(ASSET_KIND_MODEL, 71, 0) == 1 )
        Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 71, 0), false);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 72, 0) == 1, "then its second");
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 70, 0) == 0, "and not the type's head");
    head = head_of(&fx, com);
    TEST_ASSERT(head && head->custom_serial == World_NpcHeadCustom(fx.app.world, npc)->serial && head->npc_id == 500,
        "the head names the override");

    /* A new override of the same npc is a new head. */
    {
        int const other[1] = { 73 };
        struct WorldNpcOverrideIn in = { .models_sent = true, .model_count = 1, .models = other };
        World_NpcSetHeadCustom(fx.app.world, idx, &in);
    }
    App_SetInterfaceNpcHeadCustom(&fx.app, com, idx);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 73, 0) == 1, "a new override wants its own models");
    if( loads_of(ASSET_KIND_MODEL, 72, 0) == 1 )
        Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 72, 0), false);
    if( loads_of(ASSET_KIND_MODEL, 73, 0) == 1 )
        Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 73, 0), false);
    pump(&fx);
    head = head_of(&fx, com);
    TEST_ASSERT(head && head->landed && head->scene_id < 0, "parts that did not come land nothing to show");
    RS_EntitySync_Free(&fx.app.esync);
    World_Free(fx.app.world);
    fx.app.world = NULL;
    fixture_free(&fx);
}

/* ---- a close the frame notices after its last pump ---------------------- */

/*
 * A close that no later set noticed is first seen by the frame's rebind of
 * interface heads (app_if_head_poll): it forgets the head, and what loads it
 * ends at the next landing without waiting for the load.
 */
static void
test_a_close_seen_by_the_rebind(void)
{
    struct Fixture fx;
    struct ToriRS_Npctype* npc;
    int const com = 0x00e70001;

    printf("TEST: a head whose interface closed is dropped by the rebind, load and all\n");
    fixture_init(&fx);
    fx.app.tree = UITree_New(2);
    npc = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*npc));
    assert(npc);
    npc->transform_varbit = -1;
    npc->transform_varp = -1;
    npc->heads_count = 1;
    npc->heads = ToriMem_Alloc(ToriMem_Assets(), sizeof(*npc->heads));
    assert(npc->heads);
    npc->heads[0] = 70;
    CacheProvider_NpctypeAdd(&fx.provider, 500, npc);

    App_SetInterfaceNpcHead(&fx.app, com, 500);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 70, 0) == 1, "the head waits on its model");
    TEST_ASSERT(RS_Pending_Listed(fx.app.pending) == 1, "in one row");

    /* The dialogue closes; no later set says so; the frame rebinds. */
    UITree_ReclaimInterfaceGroup(fx.app.tree, com >> 16);
    app_if_head_poll(&fx.app);
    TEST_ASSERT(head_of(&fx, com) == NULL, "the rebind forgot the closed head");
    TEST_ASSERT(RS_Pending_Next(fx.app.pending, NULL) == NULL, "and cancelled its row");
    pump(&fx);
    TEST_ASSERT(RS_Pending_Listed(fx.app.pending) == 0, "which ended with its load still out");
    UITree_Free(fx.app.tree);
    fx.app.tree = NULL;
    fixture_free(&fx);
}

/* E12 HEAD_CUSTOM, an EMPTY model list (0x2 with a count of 0): the
 * override's models are the empty array the block sent (deob
 * Statics.method9224 takes class399.field5091 whenever it is non-null), so
 * the head is a model of no parts and shows nothing -- never the type's own
 * head, which is what a block without 0x2 shows. */
static void
test_npc_head_custom_empty_list_shows_nothing(void)
{
    struct Fixture fx;
    struct ToriRS_Npctype* type;
    struct ToriRS_Model* model;
    struct WorldEntity_NPC* npc;
    struct UIIfHead const* head;
    int const com = 0x00e70003;
    int idx;

    printf("TEST: a chathead customisation with an empty model list shows nothing\n");
    fixture_init(&fx);
    type = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*type));
    assert(type);
    type->transform_varbit = -1;
    type->transform_varp = -1;
    type->heads_count = 1;
    type->heads = ToriMem_Alloc(ToriMem_Assets(), sizeof(*type->heads));
    assert(type->heads);
    type->heads[0] = 70;
    CacheProvider_NpctypeAdd(&fx.provider, 500, type);
    /* The type's head is resident: drawing it would composite at once. */
    model = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*model));
    assert(model);
    CacheProvider_ModelAdd(&fx.provider, 70, model);
    fx.app.world = World_New();
    RS_EntitySync_Init(&fx.app.esync);
    idx = World_NpcSpawn(fx.app.world, 9, 500, 0, 10, 10, 1, (struct WorldEntityFacet_IdleAnimations){ 0 });
    npc = World_EntityPoolGet(&fx.app.world->entities.npc, idx);
    World_NpcSetServerSlot(fx.app.world, idx, 12);
    RS_EntitySync_RegisterNpc(&fx.app.esync, 12, 9, idx);
    {
        struct WorldNpcOverrideIn in = { .models_sent = true, .model_count = 0 };
        World_NpcSetHeadCustom(fx.app.world, idx, &in);
    }
    App_SetInterfaceNpcHeadCustom(&fx.app, com, idx);
    pump(&fx);
    head = head_of(&fx, com);
    TEST_ASSERT(head && head->landed, "the head lands");
    TEST_ASSERT(head && head->scene_id < 0, "with nothing to show, not the type's head");
    RS_EntitySync_Free(&fx.app.esync);
    World_Free(fx.app.world);
    fx.app.world = NULL;
    fixture_free(&fx);
}

/*
 * A chathead customisation that arrives while the head is shown (NPC_INFO
 * HEAD_CUSTOM after IF_SETNPCHEAD_ACTIVE) shows at once: the reference's
 * IfType.getModel resolves model type 6 against the npc on every draw
 * (class308.method7279), so the widget follows the npc's override. Before,
 * the override was captured when the head was set and a later one never
 * reached the widget.
 */
static void
test_active_head_follows_its_npc(void)
{
    struct Fixture fx;
    struct ToriRS_Npctype* type;
    struct WorldEntity_NPC* npc;
    struct UIIfHead const* head;
    int const com = 0x00e70002;
    int const first[1] = { 81 };
    int const second[1] = { 82 };
    int idx;

    printf("TEST: an active chathead follows a customisation that arrives while it is shown\n");
    fixture_init(&fx);
    fx.app.tree = UITree_New(16);
    type = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*type));
    assert(type);
    type->transform_varbit = -1;
    type->transform_varp = -1;
    type->heads_count = 1;
    type->heads = ToriMem_Alloc(ToriMem_Assets(), sizeof(*type->heads));
    assert(type->heads);
    type->heads[0] = 80;
    CacheProvider_NpctypeAdd(&fx.provider, 501, type);
    fx.app.world = World_New();
    RS_EntitySync_Init(&fx.app.esync);
    idx = World_NpcSpawn(fx.app.world, 9, 501, 0, 10, 10, 1, (struct WorldEntityFacet_IdleAnimations){ 0 });
    npc = World_EntityPoolGet(&fx.app.world->entities.npc, idx);
    World_NpcSetServerSlot(fx.app.world, idx, 13);
    RS_EntitySync_RegisterNpc(&fx.app.esync, 13, 9, idx);
    {
        struct WorldNpcOverrideIn in = { .models_sent = true, .model_count = 1, .models = first };
        World_NpcSetHeadCustom(fx.app.world, idx, &in);
    }
    App_SetInterfaceNpcHeadCustom(&fx.app, com, idx);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 81, 0) == 1, "the shown override's model is wanted");
    if( loads_of(ASSET_KIND_MODEL, 81, 0) == 1 )
        Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 81, 0), false);
    pump(&fx);

    /* HEAD_CUSTOM again while the head is up: a new override. */
    {
        struct WorldNpcOverrideIn in = { .models_sent = true, .model_count = 1, .models = second };
        World_NpcSetHeadCustom(fx.app.world, idx, &in);
    }
    app_if_head_wants(&fx.app);
    pump(&fx);
    head = head_of(&fx, com);
    TEST_ASSERT(head && head->custom_serial == World_NpcHeadCustom(fx.app.world, npc)->serial,
        "the shown head names the npc's newer override, not the one it was set with");
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 82, 0) == 1, "the new override's model is not wanted");
    if( loads_of(ASSET_KIND_MODEL, 82, 0) == 1 )
        Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 82, 0), false);
    pump(&fx);

    /* The customisation reset (NULL, the block's 0x1): the type's head. */
    World_NpcSetHeadCustom(fx.app.world, idx, NULL);
    app_if_head_wants(&fx.app);
    pump(&fx);
    head = head_of(&fx, com);
    TEST_ASSERT(head && head->custom_serial == 0 && head->npc_id == 501, "a reset shows the type's head");
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 80, 0) == 1, "and wants the type's head model");
    if( loads_of(ASSET_KIND_MODEL, 80, 0) == 1 )
        Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 80, 0), false);
    pump(&fx);

    /* A plain active head (no customisation when it was set) takes one that
     * arrives later. */
    App_SetInterfaceNpcHeadActive(&fx.app, com + 1, idx);
    pump(&fx);
    {
        int const third[1] = { 83 };
        struct WorldNpcOverrideIn in = { .models_sent = true, .model_count = 1, .models = third };
        World_NpcSetHeadCustom(fx.app.world, idx, &in);
    }
    app_if_head_wants(&fx.app);
    pump(&fx);
    head = head_of(&fx, com + 1);
    TEST_ASSERT(head && head->custom_serial == World_NpcHeadCustom(fx.app.world, npc)->serial, "a plain active head takes a later override");
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 83, 0) == 1, "and wants its model");
    if( loads_of(ASSET_KIND_MODEL, 83, 0) == 1 )
        Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 83, 0), false);
    pump(&fx);

    /* A plain IF_SETNPCHEAD on the widget names a type: it follows nothing,
     * and a later customisation of the npc leaves it alone. */
    App_SetInterfaceNpcHead(&fx.app, com + 1, 501);
    pump(&fx);
    if( loads_of(ASSET_KIND_MODEL, 80, 0) == 2 )
        Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 80, 0), false);
    pump(&fx);
    {
        int const fourth[1] = { 84 };
        struct WorldNpcOverrideIn in = { .models_sent = true, .model_count = 1, .models = fourth };
        World_NpcSetHeadCustom(fx.app.world, idx, &in);
    }
    app_if_head_wants(&fx.app);
    pump(&fx);
    head = head_of(&fx, com + 1);
    TEST_ASSERT(head && head->custom_serial == 0 && head->active_npc_slot < 0, "a type's head follows no npc");
    /* The first widget is still active: it takes the override too. */
    if( loads_of(ASSET_KIND_MODEL, 84, 0) >= 1 )
        Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 84, 0), false);
    pump(&fx);
    head = head_of(&fx, com);
    TEST_ASSERT(head && head->custom_serial == World_NpcHeadCustom(fx.app.world, npc)->serial, "while the active one follows it");

    RS_EntitySync_Free(&fx.app.esync);
    World_Free(fx.app.world);
    fx.app.world = NULL;
    UITree_Free(fx.app.tree);
    fx.app.tree = NULL;
    fixture_free(&fx);
}

/*
 * The heads' bind (app_if_head_poll) runs AFTER the frame's last load-queue
 * pump, just before the publish; a task it added there was ready at the
 * publish, and the strict contract aborted ("the game frame published a frame
 * over a ready continuation IfModel: the load queue was not pumped to a
 * standstill", dragon on the test client with reads 16 frames slow and the
 * race clock: Oziach's head task cancelled with its dialogue, the head asked
 * for again by the bind). The want is raised before the last pump
 * (app_if_head_wants); the bind only binds.
 */
static void
test_head_bind_adds_no_task(void)
{
    struct Fixture fx;
    struct ToriRS_Npctype* npc;
    int const com = 0x00e70002;

    printf("TEST: the heads' bind after the last pump adds no task; the want before it does\n");
    fixture_init(&fx);
    fx.app.tree = UITree_New(2);
    npc = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*npc));
    assert(npc);
    npc->transform_varbit = -1;
    npc->transform_varp = -1;
    npc->heads_count = 1;
    npc->heads = ToriMem_Alloc(ToriMem_Assets(), sizeof(*npc->heads));
    assert(npc->heads);
    npc->heads[0] = 71;
    CacheProvider_NpctypeAdd(&fx.provider, 501, npc);

    App_SetInterfaceNpcHead(&fx.app, com, 501);
    TEST_ASSERT(App_IfModelPending(&fx.app, com), "the head has its task");
    /* Its task goes before it lands (a scope cancel, as a slow read meets
     * one), and the tree moves on. */
    (void)RS_Pending_Cancel(fx.app.pending, RS_PendingScope_Group(com >> 16));
    pump(&fx);
    TEST_ASSERT(!App_IfModelPending(&fx.app, com), "the cancelled task is gone");
    TEST_ASSERT(head_of(&fx, com) && !head_of(&fx, com)->landed, "and the head never landed");
    fx.app.tree->generation++;

    app_if_head_poll(&fx.app);
    TEST_ASSERT(!App_IfModelPending(&fx.app, com), "the bind, after the frame's last pump, adds no task");
    app_if_head_wants(&fx.app);
    TEST_ASSERT(App_IfModelPending(&fx.app, com), "the want, before the last pump, asks for it again");
    app_if_head_wants(&fx.app);
    TEST_ASSERT(RS_Pending_Count(fx.app.pending, 0) == 1, "once per tree generation");

    (void)RS_Pending_Cancel(fx.app.pending, RS_PendingScope_All());
    pump(&fx);
    UITree_Free(fx.app.tree);
    fx.app.tree = NULL;
    fixture_free(&fx);
}

/*
 * The two fixes meet: an active chathead follows its npc (4bfbf7b5f), and the
 * heads' bind after the frame's last pump adds no task (3a0c5b8b3). The
 * follow re-sets the head -- a new head task -- so it belongs with the wants,
 * before the last pump. Run from the bind, the followed head's task was added
 * after the frame's last pump: published unstepped, it started a frame late.
 */
static void
test_active_head_follow_is_a_want_not_a_bind(void)
{
    struct Fixture fx;
    struct ToriRS_Npctype* type;
    struct WorldEntity_NPC* npc;
    int const com = 0x00e70004;
    int const first[1] = { 91 };
    int const second[1] = { 92 };
    int idx;

    printf("TEST: an active head's follow is raised with the wants, before the last pump; the bind adds no task\n");
    fixture_init(&fx);
    fx.app.tree = UITree_New(16);
    type = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*type));
    assert(type);
    type->transform_varbit = -1;
    type->transform_varp = -1;
    type->heads_count = 1;
    type->heads = ToriMem_Alloc(ToriMem_Assets(), sizeof(*type->heads));
    assert(type->heads);
    type->heads[0] = 90;
    CacheProvider_NpctypeAdd(&fx.provider, 502, type);
    fx.app.world = World_New();
    RS_EntitySync_Init(&fx.app.esync);
    idx = World_NpcSpawn(fx.app.world, 9, 502, 0, 10, 10, 1, (struct WorldEntityFacet_IdleAnimations){ 0 });
    npc = World_EntityPoolGet(&fx.app.world->entities.npc, idx);
    World_NpcSetServerSlot(fx.app.world, idx, 14);
    RS_EntitySync_RegisterNpc(&fx.app.esync, 14, 9, idx);
    {
        struct WorldNpcOverrideIn in = { .models_sent = true, .model_count = 1, .models = first };
        World_NpcSetHeadCustom(fx.app.world, idx, &in);
    }
    App_SetInterfaceNpcHeadActive(&fx.app, com, idx);
    pump(&fx);
    if( loads_of(ASSET_KIND_MODEL, 91, 0) == 1 )
        Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 91, 0), false);
    pump(&fx);
    TEST_ASSERT(!App_IfModelPending(&fx.app, com), "the first head landed");

    /* HEAD_CUSTOM again while the head is up. */
    {
        struct WorldNpcOverrideIn in = { .models_sent = true, .model_count = 1, .models = second };
        World_NpcSetHeadCustom(fx.app.world, idx, &in);
    }
    app_if_head_poll(&fx.app);
    TEST_ASSERT(!App_IfModelPending(&fx.app, com), "the bind, after the frame's last pump, adds no task for the follow");
    app_if_head_wants(&fx.app);
    TEST_ASSERT(App_IfModelPending(&fx.app, com), "the wants, before the last pump, re-set the followed head");
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 92, 0) == 1, "and its task wants the new override's model");
    if( loads_of(ASSET_KIND_MODEL, 92, 0) == 1 )
        Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 92, 0), false);
    pump(&fx);
    TEST_ASSERT(head_of(&fx, com) && head_of(&fx, com)->custom_serial == World_NpcHeadCustom(fx.app.world, npc)->serial,
        "the head names the newer override");

    RS_EntitySync_Free(&fx.app.esync);
    World_Free(fx.app.world);
    fx.app.world = NULL;
    UITree_Free(fx.app.tree);
    fx.app.tree = NULL;
    fixture_free(&fx);
}

/*
 * A3: a customised chathead (IF_SETNPCHEAD_ACTIVE of an npc with HEAD_CUSTOM)
 * composites one model per override serial. Each override change used to add
 * one for the rest of the session. Now one that no head names and no widget
 * draws leaves the scene and is freed (the reference keeps its chatheads in
 * an LRU): over many changes the composites -- and the blocks of ToriDraw's
 * ToriMem group they are made on -- stay flat, and the one the widget still
 * draws while its successor loads is kept.
 */
static struct ToriRS_Model*
a3_triangle(void)
{
    struct ToriRS_Model* m = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m));

    assert(m);
    m->vertex_count = 3;
    m->face_count = 1;
    m->vertices_x = ToriMem_Calloc(ToriMem_Assets(), 3, sizeof(*m->vertices_x));
    m->vertices_y = ToriMem_Calloc(ToriMem_Assets(), 3, sizeof(*m->vertices_y));
    m->vertices_z = ToriMem_Calloc(ToriMem_Assets(), 3, sizeof(*m->vertices_z));
    m->vertices_x[1] = 64;
    m->vertices_z[2] = 64;
    m->face_indices_a = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m->face_indices_a));
    m->face_indices_b = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m->face_indices_b));
    m->face_indices_c = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m->face_indices_c));
    m->face_indices_b[0] = 1;
    m->face_indices_c[0] = 2;
    m->face_colors = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m->face_colors));
    m->face_colors_a = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m->face_colors_a));
    m->face_colors_b = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m->face_colors_b));
    m->face_colors_c = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m->face_colors_c));
    return m;
}

static void
test_custom_heads_are_released(void)
{
    struct Fixture fx;
    struct ToriRS_Npctype* type;
    struct WorldEntity_NPC* npc;
    struct UIIfHead const* head;
    struct UITreeNodeSpec spec;
    int const com = 0x00e70002;
    int const model[1] = { 81 };
    int idx;
    int shown = -1;
    intptr_t blocks_after_first = 0;
    int most = 0;

    printf("TEST: customised chatheads no head names and no widget draws are released\n");
    fixture_init(&fx);
    fx.app.tree = UITree_New(16);
    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_MODEL;
    spec.component_id = com;
    spec.width = 32;
    spec.height = 32;
    spec.u.rs_model.gamecache_model_id = -1;
    spec.u.rs_model.active_model_id = -1;
    TEST_ASSERT(UITree_Push(fx.app.tree, -1, &spec) >= 0, "the head's widget");
    type = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*type));
    assert(type);
    type->transform_varbit = -1;
    type->transform_varp = -1;
    CacheProvider_NpctypeAdd(&fx.provider, 501, type);
    CacheProvider_ModelAdd(&fx.provider, 81, a3_triangle());
    fx.app.world = World_New();
    RS_EntitySync_Init(&fx.app.esync);
    idx = World_NpcSpawn(fx.app.world, 9, 501, 0, 10, 10, 1, (struct WorldEntityFacet_IdleAnimations){ 0 });
    npc = World_EntityPoolGet(&fx.app.world->entities.npc, idx);
    World_NpcSetServerSlot(fx.app.world, idx, 13);
    RS_EntitySync_RegisterNpc(&fx.app.esync, 13, 9, idx);

    for( int change = 0; change < 200; change++ )
    {
        struct WorldNpcOverrideIn in = { .models_sent = true, .model_count = 1, .models = model };

        World_NpcSetHeadCustom(fx.app.world, idx, &in);
        if( change == 0 )
            App_SetInterfaceNpcHeadCustom(&fx.app, com, idx);
        else
            app_if_head_wants(&fx.app);
        if( change == 1 )
        {
            /* The successor has not landed: the widget still draws the
             * first, which two sweeps leave alone. */
            app_if_head_poll(&fx.app);
            app_if_head_poll(&fx.app);
            TEST_ASSERT(ToriDraw_SceneModelHas(fx.app.scene, shown), "the composite the widget draws is kept");
        }
        /* A frame: the bind moves the widget to the newest; the one before
         * is found unused by the next sweep and released at the one after. */
        pump(&fx);
        app_if_head_poll(&fx.app);
        app_if_head_poll(&fx.app);
        app_if_head_poll(&fx.app);
        head = head_of(&fx, com);
        if( change == 0 )
        {
            shown = head ? head->bound_scene_id : -1;
            TEST_ASSERT(shown >= 0 && ToriDraw_SceneModelHas(fx.app.scene, shown), "the first override is drawn");
        }
        if( change == 2 )
            blocks_after_first = ToriMem_LibToriDraw()->live_blocks;
        if( UITreeSceneBridge_NpcHeadCustomCount(&fx.app.bridge) > most )
            most = UITreeSceneBridge_NpcHeadCustomCount(&fx.app.bridge);
    }
    head = head_of(&fx, com);
    TEST_ASSERT(head && head->custom_serial == World_NpcHeadCustom(fx.app.world, npc)->serial && head->bound_scene_id >= 0,
        "the newest override is the one drawn");
    TEST_ASSERT(!ToriDraw_SceneModelHas(fx.app.scene, shown), "the first is gone from the scene");
    TEST_ASSERT(most <= 2, "never more than the drawn one and its successor");
    TEST_ASSERT(UITreeSceneBridge_NpcHeadCustomCount(&fx.app.bridge) == 1, "one composite after 200 changes");
    printf("  ToriDraw blocks after 3 overrides %ld, after 200: %ld\n", (long)blocks_after_first,
        (long)ToriMem_LibToriDraw()->live_blocks);
    TEST_ASSERT(ToriMem_LibToriDraw()->live_blocks == blocks_after_first, "and ToriDraw's group is flat");

    /* The head closes: nothing names or draws its composite. */
    UIIfModels_RemoveHeadAt(&fx.app.if_models, UIIfModels_HeadIndex(&fx.app.if_models, com));
    app_if_head_poll(&fx.app);
    app_if_head_poll(&fx.app);
    TEST_ASSERT(UITreeSceneBridge_NpcHeadCustomCount(&fx.app.bridge) == 0, "a closed head's composite goes too");

    RS_EntitySync_Free(&fx.app.esync);
    World_Free(fx.app.world);
    fx.app.world = NULL;
    UITree_Free(fx.app.tree);
    fx.app.tree = NULL;
    fixture_free(&fx);
}

/* An inventory slot whose every part is resident is baked by the packet that
 * changed it, with no task: a task would bake it only in the later-queue pass,
 * after the frame is drawn. One whose parts are missing gets its task, and
 * the load is asked for as the task is made, not when it first runs. */
static void
test_inv_icon_resident_at_request_applies_on_the_spot(void)
{
    struct Fixture fx;
    int ids[2] = { 2001, 2002 };
    int counts[2] = { 1, 1 };
    int none[2] = { INV_MANAGER_EMPTY_OBJ_ID, INV_MANAGER_EMPTY_OBJ_ID };
    int zero[2] = { 0, 0 };
    int const backpack = INV_MANAGER_CONTAINER_BACKPACK;
    struct InvContainer* c;

    printf("TEST: an inventory icon whose parts are resident is baked on the spot\n");
    fixture_init(&fx);
    add_obj(&fx, 2001, 81, 0, 0);
    CacheProvider_ModelAdd(&fx.provider, 81, a3_triangle());
    add_obj(&fx, 2002, 82, 0, 0);
    InvManager_EnsureContainer(&fx.app.invs, backpack, 28, "Backpack");
    InvManager_ApplyFull(&fx.app.invs, backpack, ids, counts, 2);
    App_InvIconsContinuation(&fx.app, backpack);
    c = InvManager_GetContainer(&fx.app.invs, backpack);
    TEST_ASSERT(c != NULL, "the backpack");
    TEST_ASSERT(!InvManager_SlotWantsIcon(&c->slots[0]), "the resident item's slot is stamped now");
    TEST_ASSERT(loads_of(ASSET_KIND_OBJ_MODEL, 2001, 1) == 0, "and nothing is loaded for it");
    TEST_ASSERT(App_InvIconsPending(&fx.app) == 1, "only the missing item has a task");
    TEST_ASSERT(InvManager_SlotWantsIcon(&c->slots[1]), "whose slot still wants its icon");
    TEST_ASSERT(loads_of(ASSET_KIND_OBJ_MODEL, 2002, 1) == 1,
        "its load is asked for when the task is made, before the task first runs");
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_OBJ_MODEL, 2002, 1) == 1, "and its first step joins that load");

    InvManager_ApplyFull(&fx.app.invs, backpack, none, zero, 2);
    App_InvIconsContinuation(&fx.app, backpack);
    pump(&fx);
    TEST_ASSERT(App_InvIconsPending(&fx.app) == 0, "an emptied container wants nothing");
    fixture_free(&fx);
}

/*
 * A chathead whose every part is in memory is on its widget in the frame whose packet set
 * it: the frame's last pump lands it (App_ContinuationsLandDrawn) before the publish binds
 * (app_if_head_poll). It came a frame after its chatbox, every time. One whose model has
 * to be loaded comes when that is here.
 */
static void
test_a_head_in_memory_is_not_late(void)
{
    struct Fixture fx;
    struct UITreeNodeSpec spec;
    int const com[2] = { 0x00e70002, 0x00e70003 };
    int32_t node[2];

    printf("TEST: a chathead in memory is drawn in the frame that set it\n");
    fixture_init(&fx);
    fx.app.load_queue.pass = ToriRS_Pass_New();
    fx.app.load_queue.px = PlatformX_IO_New();
    fx.app.load_queue.parallel = 1;
    fx.app.tree = UITree_New(16);
    for( int i = 0; i < 2; i++ )
    {
        struct ToriRS_Npctype* type = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*type));

        assert(type);
        type->transform_varbit = -1;
        type->transform_varp = -1;
        type->heads_count = 1;
        type->heads = ToriMem_Alloc(ToriMem_Assets(), sizeof(*type->heads));
        assert(type->heads);
        type->heads[0] = 81 + i;
        CacheProvider_NpctypeAdd(&fx.provider, 501 + i, type);
        memset(&spec, 0, sizeof(spec));
        spec.type = UIELEM_RS_MODEL;
        spec.component_id = com[i];
        spec.width = 32;
        spec.height = 32;
        spec.u.rs_model.gamecache_model_id = -1;
        spec.u.rs_model.active_model_id = -1;
        node[i] = UITree_Push(fx.app.tree, -1, &spec);
        TEST_ASSERT(node[i] >= 0, "the head's widget");
    }
    CacheProvider_ModelAdd(&fx.provider, 81, a3_triangle());

    App_SetInterfaceNpcHead(&fx.app, com[0], 501);
    App_SetInterfaceNpcHead(&fx.app, com[1], 502);
    app_if_head_wants(&fx.app);
    App_ContinuationsLandDrawn(&fx.app);
    app_if_head_poll(&fx.app);
    TEST_ASSERT(UITree_CompRsModel(fx.app.tree, node[0])->gamecache_model_id >= 0, "the one in memory is on its widget");
    TEST_ASSERT(UITree_CompRsModel(fx.app.tree, node[1])->gamecache_model_id < 0, "the other is not");
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 82, 0) == 1, "its model is being loaded");

    CacheProvider_ModelAdd(&fx.provider, 82, a3_triangle());
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 82, 0), true);
    App_ContinuationsLandDrawn(&fx.app);
    app_if_head_poll(&fx.app);
    TEST_ASSERT(UITree_CompRsModel(fx.app.tree, node[1])->gamecache_model_id >= 0, "and is in the frame after it came");

    UITree_Free(fx.app.tree);
    fx.app.tree = NULL;
    ToriRS_Pass_Free(fx.app.load_queue.pass);
    PlatformX_IO_Free(fx.app.load_queue.px);
    fixture_free(&fx);
}

int
main(void)
{
    /* Before the first call into ToriDraw, as the client does (main.c): its
     * models are then blocks of ToriMem_LibToriDraw(), which A3 counts. */
    ToriMem_InstallToriDraw();
    test_obj_wants_its_count_variant();
    test_npc_head_has_the_interface_light();
    test_npc_head_wants_textures();
    test_model_task_checks_its_head();
    test_icons_wanted_on_change();
    test_inv_icon_resident_at_request_applies_on_the_spot();
    test_texture_publish_is_a_task();
    test_sprite_reservation_fills_when_it_lands();
    test_sprite_reservation_outlives_a_logout();
    test_bind_without_a_loader_is_unbound();
    test_npc_headicon_groups_load();
    test_npc_headicon_placement();
    test_npc_type_headicon_slots();
    test_player_headicon_lifts();
    test_healthbar_tops();
    test_npc_head_custom_loads_its_models();
    test_a_close_seen_by_the_rebind();
    test_npc_head_custom_empty_list_shows_nothing();
    test_active_head_follows_its_npc();
    test_head_bind_adds_no_task();
    test_active_head_follow_is_a_want_not_a_bind();
    test_custom_heads_are_released();
    test_a_head_in_memory_is_not_late();
    if( g_failures )
    {
        printf("if_assets_tasks: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("if_assets_tasks: all passed\n");
    return 0;
}

/*
 * A client script never waits on an asset (task_cs2_run.c, the yield table):
 * the ops converted by the owner's decisions of 2026-12-01, each driven
 * through the real host (RS_CS2Host_Exec) on a stack App whose provider has a
 * test ComponentPackDecode and whose assets table has fake loaders the test
 * answers by hand.
 *
 * Pins:
 *   - INLINE MOUNT: an op that names a component of a group that is not in
 *     the tree (IF_FIND, a setter) decodes the group from resident interface
 *     data and bakes it then and there: it never yields, finds the component
 *     at once, and the bake is hidden (no one opened it). A group the cache
 *     does not have is "not found", also without a yield. The pose an
 *     IF_SETMODELANGLE writes on an unopened group lands on the baked node
 *     (moved here from test-cs2-transmit-pump, where it yielded to mount).
 *   - LATE SPRITE: IF_SETGRAPHIC with a sprite that is not resident does not
 *     yield: the node is bound to a scene id at once, one fill task is
 *     pending, and the sprite fills that id when it lands.
 *   - LATE FONT: IF_SETTEXTFONT with a font that is not resident does not
 *     yield: the node takes the font's id, one fill task loads it, and the
 *     scene has it once it lands.
 *   - A GOSUB to a script the cache does not have is an error (the
 *     reference's interpreter ends the script), never a wait.
 *   - VALUE OPS: enum, struct, obj, npc, inv, map element, db and paragraph
 *     reads answer from the CS2 config store built from cache.osrs242
 *     (CFGSTORE_CACHE=<dat2 dir>, default ../cache.osrs242; skipped when
 *     absent) and never yield.
 *   - THE ASSERT: CS2Run_AssertMayWait aborts for any request that would
 *     park (a gosub, a sprite, a group, a value read that yielded with no
 *     plan, a VISUAL op on a host with its hook), in a forked child, and
 *     returns only for a VISUAL op on a host without the hook.
 *
 *   make -C src test-cs2-nowait
 */
#include "app.h"
#include "app/app_internal.h"
#include "asyncio.h"
#include "cs2vm2/cs2vm2.h"
#include "cs2vm2/cs2vm2_host.h"
#include "cfgstore/cfgstore.h"
#include "cfgstore/test/cfgstore_test_store.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/uitree_builder/task_group_mount.h"
#include "engine/uitree_scene_bridge.h"
#include "game/rs_cs2_host.h"
#include "game/task_cs2_run.h"
#include "mem/torirs_mem.h"
#include "toridraw_scene.h"
#include "ui/uitree.h"

#include <assert.h>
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
        else                                                                                       \
            printf("  ok: %s\n", (what));                                                          \
    } while( 0 )

/* The group the test's ComponentPackDecode has: a layer root, a MODEL widget
 * at child 55, a TEXT at 56 and a GRAPHIC at 57. Any other group is one the
 * cache does not have. */
#define GROUP 378
#define MODEL_CHILD 55
#define TEXT_CHILD 56
#define GRAPHIC_CHILD 57
#define ABSENT_GROUP 379
#define PACK_COMPONENTS 4

static int g_pack_decodes;

static struct ToriRS_ComponentPack*
test_pack_decode(
    struct CacheProvider* provider,
    int iface_id)
{
    struct ToriRS_ComponentPack* pack;
    struct ToriRS_Component* c;

    (void)provider;
    if( iface_id != GROUP )
        return NULL;
    g_pack_decodes++;
    pack = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*pack));
    assert(pack);
    pack->component_count = PACK_COMPONENTS;
    pack->components = ToriMem_Calloc(ToriMem_Assets(), PACK_COMPONENTS, sizeof(*pack->components));
    assert(pack->components);
    for( int i = 0; i < PACK_COMPONENTS; i++ )
    {
        c = &pack->components[i];
        /* A component's strings are never NULL: "" until set. */
        ToriRS_ComponentStringsClear(c);
        c->if3 = 1;
        c->graphic = -1;
        c->graphic_active = -1;
        c->font_id = -1;
        c->model_id = -1;
        c->active_model_id = -1;
        c->model_seq_id = -1;
        c->model_active_seq_id = -1;
    }
    c = &pack->components[0];
    c->id = GROUP << 16;
    c->type = TORIRS_COMPONENT_LAYER;
    c->parent_id = -1;
    c->width = c->base_width = 200;
    c->height = c->base_height = 200;
    c = &pack->components[1];
    c->id = (GROUP << 16) | MODEL_CHILD;
    c->type = TORIRS_COMPONENT_MODEL;
    c->parent_id = GROUP << 16;
    c->width = c->base_width = 100;
    c->height = c->base_height = 100;
    c->model_zoom = 1500;
    c = &pack->components[2];
    c->id = (GROUP << 16) | TEXT_CHILD;
    c->type = TORIRS_COMPONENT_TEXT;
    c->parent_id = GROUP << 16;
    c->width = c->base_width = 100;
    c->height = c->base_height = 20;
    c = &pack->components[3];
    c->id = (GROUP << 16) | GRAPHIC_CHILD;
    c->type = TORIRS_COMPONENT_GRAPHIC;
    c->parent_id = GROUP << 16;
    c->width = c->base_width = 32;
    c->height = c->base_height = 32;
    return pack;
}

/* ---- the fixture: an App with a tree, a host, a bridge and fake loaders --- */

#define LOADS_MAX 64

static struct AssetKey g_loads[LOADS_MAX];
static int g_load_count;

static enum AssetStart
fake_start(
    void* data,
    struct Assets* assets,
    struct AssetKey key)
{
    (void)data;
    (void)assets;
    assert(g_load_count < LOADS_MAX);
    g_loads[g_load_count++] = key;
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
    for( int i = 0; i < g_load_count; i++ )
        if( g_loads[i].kind == (int)kind && g_loads[i].id == id && g_loads[i].variant == variant )
            n++;
    return n;
}

static struct ToriRS_Task*
no_sprite_task(
    struct CacheProvider* provider,
    int sprite_id)
{
    (void)provider;
    (void)sprite_id;
    return NULL;
}

struct Fixture
{
    struct App app;
    struct CacheProvider provider;
    struct CacheProviderVTable vtable;
    struct ToriRS_IOBatch* io;
    struct CS2VM2 vm;
    struct CS2VM2_Thread* thread;
};

static void
fixture_init(struct Fixture* fx)
{
    static enum AssetKind const kinds[] = { ASSET_KIND_MODEL, ASSET_KIND_TEXTURE, ASSET_KIND_OBJ_MODEL,
        ASSET_KIND_CONFIG, ASSET_KIND_SPRITE };
    struct VarPType varp_type = { 0 };

    memset(fx, 0, sizeof(*fx));
    g_load_count = 0;
    g_pack_decodes = 0;
    fx->vtable.ComponentPackDecode = test_pack_decode;
    fx->vtable.Task_SpriteLoad = no_sprite_task;
    fx->provider.vtable = &fx->vtable;
    CacheProvider_InitEngineCaches(&fx->provider);
    fx->app.provider = &fx->provider;
    VarPManager_Init(&fx->app.varps);
    (void)VarPManager_SetVarpTypes(&fx->app.varps, &varp_type, 1);
    fx->app.frame_runner.queue = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetTriggers(fx->app.frame_runner.queue, &fx->app.trigger_state);
    fx->app.background_runner.queue = fx->app.frame_runner.queue;
    ToriRS_TaskQueue_SetDeferred(fx->app.frame_runner.queue);
    fx->app.scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(fx->app.scene);
    UITreeSceneBridge_Init(&fx->app.bridge, fx->app.scene, &fx->provider);
    App_AssetsInit(&fx->app);
    App_PendingInit(&fx->app);
    for( size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++ )
        App_AssetsSetLoader(&fx->app, kinds[i], fake_start, fake_resident);
    InvManager_Init(&fx->app.invs);
    fx->app.tree = UITree_New(64);
    RS_CS2Host_Init(&fx->app.host, fx->app.tree, &fx->provider, &fx->app.invs, NULL, NULL, NULL);
    RS_CS2Host_MakeTables(&fx->app.host);
    fx->app.host.bridge = &fx->app.bridge;
    fx->app.host.world_user = &fx->app;
    fx->app.host.assets = fx->app.assets;
    App_IfAssetsBindBridge(&fx->app);
    fx->io = ToriRS_IOBatch_New();
    CS2VM2_Init(&fx->vm);
    CS2VM2_BindHost(&fx->vm, &fx->app.host, RS_CS2Host_Exec);
    fx->thread = CS2VM2_ThreadMain(&fx->vm);
}

static void
fixture_free(struct Fixture* fx)
{
    /* Whatever fill is still waiting (a test that left one) ends with it. */
    (void)RS_Pending_Cancel(fx->app.pending, RS_PendingScope_All());
    for( int pass = 0; pass < 4; pass++ )
    {
        struct ToriRS_Task* task = fx->app.frame_runner.queue->head;
        while( task )
        {
            struct ToriRS_Task* next = task->next;
            if( !task->parked )
                (void)ToriRS_TaskQueue_RunTask(fx->app.frame_runner.queue, fx->io, task);
            task = next;
        }
    }
    CS2VM2_Free(&fx->vm);
    RS_CS2Host_Free(&fx->app.host);
    UITree_Free(fx->app.tree);
    ToriRS_TaskQueue_Free(fx->app.frame_runner.queue);
    App_PendingFree(&fx->app);
    App_AssetsFree(&fx->app);
    ToriRS_IOBatch_Free(fx->io);
    InvManager_Free(&fx->app.invs);
    UIIfModels_Free(&fx->app.if_models);
    UITreeSceneBridge_Free(&fx->app.bridge);
    ToriDraw_SceneFree(fx->app.scene);
    VarPManager_Free(&fx->app.varps);
    CacheProvider_FreeEngineCaches(&fx->provider);
}

/* Step the parallel queue until nothing more can progress, as a frame does. */
static void
pump(struct Fixture* fx)
{
    for( int pass = 0; pass < 8; pass++ )
    {
        struct ToriRS_Task* task = fx->app.frame_runner.queue->head;
        while( task )
        {
            struct ToriRS_Task* next = task->next;
            if( !task->parked )
                (void)ToriRS_TaskQueue_RunTask(fx->app.frame_runner.queue, fx->io, task);
            task = next;
        }
    }
}

static int
top_int(struct CS2VM2_Thread const* thread)
{
    assert(thread->ints_stack_top > 0);
    return thread->ints_stack[thread->ints_stack_top - 1];
}

/* ---- inline mount ---------------------------------------------------------- */

static void
test_inline_mount(void)
{
    struct Fixture fx;
    struct CS2VM_HostRequest request;
    int32_t root;

    printf("TEST: an op that names an unmounted group mounts it inline and never waits\n");
    fixture_init(&fx);

    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_IF_FIND;
    request.u.IF_FIND.component_id = (GROUP << 16) | MODEL_CHILD;
    request.u.IF_FIND.dot_operand = 0;
    TEST_ASSERT(RS_CS2Host_Exec(fx.thread, &request) == CS2VM_EXECNO_OK, "IF_FIND does not yield");
    TEST_ASSERT(!fx.app.host.has_pending, "and parks no request");
    TEST_ASSERT(top_int(fx.thread) == 1, "it finds the component at once");
    TEST_ASSERT(g_pack_decodes == 1, "the group was decoded once, synchronously");
    root = UITree_FindByComponentId(fx.app.tree, GROUP << 16);
    TEST_ASSERT(root >= 0, "the group's root is in the tree");
    TEST_ASSERT(root >= 0 && UITree_CompMountHidden(fx.app.tree, root), "baked hidden: nobody opened it");
    TEST_ASSERT(RS_CS2Host_Exec(fx.thread, &request) == CS2VM_EXECNO_OK && top_int(fx.thread) == 1,
        "found again");
    TEST_ASSERT(g_pack_decodes == 1, "without decoding the group again");

    request.u.IF_FIND.component_id = (ABSENT_GROUP << 16) | 1;
    TEST_ASSERT(RS_CS2Host_Exec(fx.thread, &request) == CS2VM_EXECNO_OK, "a group the cache lacks does not yield");
    TEST_ASSERT(!fx.app.host.has_pending, "and parks nothing");
    TEST_ASSERT(top_int(fx.thread) == 0, "its component is not found");
    TEST_ASSERT(UITree_FindByComponentId(fx.app.tree, ABSENT_GROUP << 16) < 0, "and nothing is baked");
    fixture_free(&fx);

    printf("TEST: if_setmodelangle on an unopened interface mounts it and keeps its pose\n");
    fixture_init(&fx);
    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_IF_SETMODELANGLE;
    request.u.IF_SETMODELANGLE.component_id = (GROUP << 16) | MODEL_CHILD;
    request.u.IF_SETMODELANGLE.offset_x = 0;
    request.u.IF_SETMODELANGLE.offset_y = 80;
    request.u.IF_SETMODELANGLE.angle_x = 2023;
    request.u.IF_SETMODELANGLE.angle_y = 1954;
    request.u.IF_SETMODELANGLE.angle_z = 0;
    request.u.IF_SETMODELANGLE.zoom = 2000;
    TEST_ASSERT(RS_CS2Host_Exec(fx.thread, &request) == CS2VM_EXECNO_OK,
        "IF_SETMODELANGLE on an unmounted group completes at once");
    {
        int32_t const idx = UITree_FindByComponentId(fx.app.tree, (GROUP << 16) | MODEL_CHILD);
        TEST_ASSERT(idx >= 0, "the inline mount baked the model child");
        struct UITreeArmRsModel const* model = UITree_CompRsModel(fx.app.tree, idx);
        TEST_ASSERT(model->y_offset == 80 && model->xan == 2023 &&
                        model->yan == 1954 && model->zoom == 2000,
            "the pose lands on the node the inline mount baked");
    }
    fixture_free(&fx);
}

/* ---- a late sprite ----------------------------------------------------------- */

static struct ToriRS_Sprite*
drawable_sprite(void)
{
    struct ToriRS_Sprite* sprite = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*sprite));
    assert(sprite);
    sprite->frame_count = 1;
    sprite->frames = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*sprite->frames));
    assert(sprite->frames);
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
test_late_sprite(void)
{
    struct Fixture fx;
    struct CS2VM_HostRequest request;
    int32_t idx;
    int scene_id;

    printf("TEST: a sprite that is not resident is bound now and filled when it lands\n");
    fixture_init(&fx);
    (void)GroupMount_Inline(&fx.app.host, GROUP, -1);
    idx = UITree_FindByComponentId(fx.app.tree, (GROUP << 16) | GRAPHIC_CHILD);
    TEST_ASSERT(idx >= 0, "a node to set the graphic on");

    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_IF_SETGRAPHIC;
    request.u.IF_SETGRAPHIC.component_id = (GROUP << 16) | GRAPHIC_CHILD;
    request.u.IF_SETGRAPHIC.graphic_id = 88;
    TEST_ASSERT(RS_CS2Host_Exec(fx.thread, &request) == CS2VM_EXECNO_OK, "IF_SETGRAPHIC does not yield");
    TEST_ASSERT(!fx.app.host.has_pending, "and parks no request");
    scene_id = UITreeSceneBridge_EnsureSprite(&fx.app.bridge, 88);
    TEST_ASSERT(scene_id > 0, "the sprite is bound to a scene id at once");
    TEST_ASSERT(idx >= 0 && UITree_CompRsGraphic(fx.app.tree, idx)->scene_id == scene_id,
        "and the node draws that id");
    TEST_ASSERT(!ToriDraw_SceneSpriteHas(fx.app.scene, scene_id), "which holds nothing yet: drawn late");
    TEST_ASSERT(App_SpriteFillPending(&fx.app, 88), "one fill task is pending");

    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_SPRITE, 88, 0) == 1, "the fill asks for the sprite once");
    CacheProvider_SpriteAdd(&fx.provider, 88, drawable_sprite());
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_SPRITE, 88, 0), true);
    pump(&fx);
    TEST_ASSERT(ToriDraw_SceneSpriteHas(fx.app.scene, scene_id), "it fills the scene id when it lands");
    TEST_ASSERT(!App_SpriteFillPending(&fx.app, 88), "and the fill has ended");
    fixture_free(&fx);
}

/* ---- a late font ------------------------------------------------------------- */

static void
test_late_font(void)
{
    struct Fixture fx;
    struct CS2VM_HostRequest request;
    int32_t idx;

    printf("TEST: a font that is not resident is named on the node now and loaded by a continuation\n");
    fixture_init(&fx);
    (void)GroupMount_Inline(&fx.app.host, GROUP, -1);
    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_IF_SETTEXTFONT;
    request.u.IF_SETTEXTFONT.component_id = (GROUP << 16) | TEXT_CHILD;
    request.u.IF_SETTEXTFONT.font_id = 495;
    TEST_ASSERT(RS_CS2Host_Exec(fx.thread, &request) == CS2VM_EXECNO_OK, "IF_SETTEXTFONT does not yield");
    TEST_ASSERT(!fx.app.host.has_pending, "and parks no request");
    idx = UITree_FindByComponentId(fx.app.tree, (GROUP << 16) | TEXT_CHILD);
    TEST_ASSERT(idx >= 0 && UITree_CompRsText(fx.app.tree, idx)->font_id == 495, "the node names the font now");
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_CONFIG, 495, ASSET_CONFIG_FONT) == 1, "one load of the font");
    TEST_ASSERT(RS_CS2Host_Exec(fx.thread, &request) == CS2VM_EXECNO_OK, "a second set does not yield either");
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_CONFIG, 495, ASSET_CONFIG_FONT) == 1, "and asks for nothing more");
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_CONFIG, 495, ASSET_CONFIG_FONT), false);
    pump(&fx);
    TEST_ASSERT(fx.app.frame_runner.queue->head == NULL, "a load that ended without it ends the fill");
    fixture_free(&fx);
}

/* ---- a gosub to a script the cache does not have ---------------------------- */

static void
test_gosub_absent_is_an_error(void)
{
    struct Fixture fx;
    struct CS2VM_HostRequest request;

    printf("TEST: a gosub to a script the cache does not have is an error, not a wait\n");
    fixture_init(&fx);
    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_GOSUB_WITH_PARAMS;
    request.u.GOSUB_WITH_PARAMS.script_id = 4242;
    TEST_ASSERT(RS_CS2Host_Exec(fx.thread, &request) == CS2VM_EXECNO_ERROR, "the gosub errors");
    TEST_ASSERT(!fx.app.host.has_pending, "and parks no request");
    fixture_free(&fx);
}

/* ---- the assert --------------------------------------------------------------- */

static void
noop_worldmap_continuation(void* user)
{
    (void)user;
}

/* Runs CS2Run_AssertMayWait on `request` in a child, with or without a world
 * map continuation hook on the host; true when it aborted. */
static bool
assert_aborts_hooked(
    struct CS2VM_HostRequest const* request,
    bool worldmap_hook)
{
    pid_t pid;
    int status = 0;

    fflush(stdout);
    pid = fork();
    assert(pid >= 0);
    if( pid == 0 )
    {
        struct Fixture fx;
        fixture_init(&fx);
        if( worldmap_hook )
            fx.app.host.worldmap_continuation = noop_worldmap_continuation;
        CS2Run_AssertMayWait(&fx.app.host, request, 7001, NULL);
        _exit(0);
    }
    (void)waitpid(pid, &status, 0);
    return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

static bool
assert_aborts(struct CS2VM_HostRequest const* request)
{
    return assert_aborts_hooked(request, false);
}

/* ---- value ops: the config store ------------------------------------------- */

static void
noop_obj_model_continuation(
    void* user,
    int component_id,
    int obj_id,
    int count,
    int num_mode)
{
    (void)user;
    (void)component_id;
    (void)obj_id;
    (void)count;
    (void)num_mode;
}

static int
exec_no_yield(
    struct Fixture* fx,
    struct CS2VM_HostRequest* request)
{
    int const rc = RS_CS2Host_Exec(fx->thread, request);
    return rc == CS2VM_EXECNO_OK && !fx->app.host.has_pending;
}

static void
test_value_ops(void)
{
    struct Fixture fx;
    struct CS2VM_HostRequest request;
    struct CfgStore* store;
    char const* name;

    printf("TEST: value ops answer from the config store and never yield\n");
    store = CfgStoreTest_BuildFromCache();
    if( !store )
    {
        printf("  skip: no cache (CFGSTORE_CACHE, default ../cache.osrs242)\n");
        return;
    }
    fixture_init(&fx);
    fx.provider.cfgstore = store;

    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_OC_NAME;
    request.u.OC_NAME.item_id = 995;
    TEST_ASSERT(exec_no_yield(&fx, &request), "oc_name answers at once");
    name = CS2VM2_StrCStr(fx.thread->strs_stack[fx.thread->strs_stack_top - 1]);
    TEST_ASSERT(strcmp(name, "Coins") == 0, "oc_name(995) is Coins");

    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_OC_COST;
    request.u.OC_COST.item_id = 996; /* a note: its cost is its link's */
    request.u.OC_COST.field = CS2VM_OC_INT_COST;
    TEST_ASSERT(exec_no_yield(&fx, &request), "oc_cost answers at once");
    TEST_ASSERT(top_int(fx.thread) == CfgStore_ObjCost(store, 996), "oc_cost is the store's");

    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_ENUM;
    request.u.ENUM.input_type = 'i';
    request.u.ENUM.output_type = 'i';
    request.u.ENUM.enum_id = 999999;
    request.u.ENUM.key = 1;
    TEST_ASSERT(exec_no_yield(&fx, &request), "an enum the cache does not have answers at once");
    TEST_ASSERT(top_int(fx.thread) == 0, "and answers 0");

    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_STRUCT_PARAM;
    request.u.STRUCT_PARAM.struct_id = -1;
    request.u.STRUCT_PARAM.param_id = 1275;
    TEST_ASSERT(exec_no_yield(&fx, &request), "struct_param on no struct answers the ParamType default at once");

    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_NC_NAME;
    request.u.NC_NAME.npc_id = 0;
    TEST_ASSERT(exec_no_yield(&fx, &request), "nc_name answers at once");

    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_INV_SIZE;
    request.u.INV_SIZE.inv_id = 93;
    TEST_ASSERT(exec_no_yield(&fx, &request), "inv_size answers at once");
    TEST_ASSERT(top_int(fx.thread) == CfgStore_InvSize(store, 93), "inv_size is the store's");

    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_DB_GETROWTABLE;
    request.u.DB_GETROWTABLE.opcode = CS2_OP_DB_GETROWTABLE;
    request.u.DB_GETROWTABLE.row_id = 0;
    TEST_ASSERT(exec_no_yield(&fx, &request), "db_getrowtable answers at once");
    TEST_ASSERT(top_int(fx.thread) == CfgStore_DbRowTable(store, 0), "db_getrowtable is the store's");

    /* DB_FIND on a whole-tuple column (field nibble 0) searches field 0 only,
     * as the reference does (deob Statics.java 58710-58717, class692.java
     * 96-102). Table 0 column 33 holds 32000 in field 1 of one row and in
     * field 0 of none (test-cfgstore prints the pair it found). */
    {
        int const column = (0 << 12) | (33 << 4);
        uint16_t const* rows = NULL;
        TEST_ASSERT(CfgStore_DbFindInt(store, column | 2, 32000, &rows) > 0, "field 1 of table 0 column 33 holds 32000");
        TEST_ASSERT(CfgStore_DbFindInt(store, column | 1, 32000, &rows) == 0, "and field 0 does not");
        memset(&request, 0, sizeof(request));
        request.kind = CS2VM_HOST_REQUEST_DB_FIND;
        request.u.DB_FIND.opcode = CS2_OP_DB_FIND;
        request.u.DB_FIND.column = column;
        request.u.DB_FIND.value_int = 32000;
        request.u.DB_FIND.type_tag = 0;
        TEST_ASSERT(exec_no_yield(&fx, &request), "db_find answers at once");
        TEST_ASSERT(top_int(fx.thread) == 0, "a whole-tuple db_find finds no row for a value only field 1 holds");
        request.u.DB_FIND.column = column | 2;
        TEST_ASSERT(exec_no_yield(&fx, &request), "db_find on field 1 answers at once");
        TEST_ASSERT(top_int(fx.thread) == CfgStore_DbFindInt(store, column | 2, 32000, &rows),
            "and finds field 1's rows");
    }

    /* OC_FIND's GE search on a free world skips members objs as it scans,
     * before the 250 cap counts them (deob Statics.java 36513-36540: field5107
     * is cleared on a free world, class411.java 795-825). "(" names more than
     * 250 buyable objs, but fewer than 250 a free world may buy. */
    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_OC_FIND;
    request.u.OC_FIND.opcode = CS2_OP_OC_FIND;
    request.u.OC_FIND.query = CS2VM2_StrDup(fx.thread, "(");
    request.u.OC_FIND.ge_tradeable_only = 1;
    fx.app.host.client.world_flags = 1;
    TEST_ASSERT(exec_no_yield(&fx, &request), "oc_find answers at once");
    TEST_ASSERT(top_int(fx.thread) == -1, "on a members world \"(\" names more than 250 buyable objs: -1");
    fx.app.host.client.world_flags = 0;
    request.u.OC_FIND.query = CS2VM2_StrDup(fx.thread, "(");
    TEST_ASSERT(exec_no_yield(&fx, &request), "oc_find on a free world answers at once");
    printf("  free world: %d\n", top_int(fx.thread));
    TEST_ASSERT(top_int(fx.thread) > 0 && top_int(fx.thread) <= 250,
        "on a free world the members objs are skipped before the cap: a count, not -1");

    /* IF_SETOBJECT on a MODEL widget poses it from the obj, the z angle
     * (zan2d) with the rest (deob Statics.java 42794-42800: field4445 from
     * the obj's field5079). The first obj of the cache with a z angle. */
    {
        int obj = -1;
        struct CfgStore_ObjCold const* pose = NULL;
        for( int id = 0; id < (int)store->obj_count && obj < 0; id++ )
            if( CfgStore_ObjCold(store, id)->zan2d != 0 )
                obj = id;
        TEST_ASSERT(obj >= 0, "the cache has an obj with a z angle");
        (void)GroupMount_Inline(&fx.app.host, GROUP, -1);
        TEST_ASSERT(UITree_FindByComponentId(fx.app.tree, (GROUP << 16) | MODEL_CHILD) >= 0, "a MODEL widget");
        fx.app.host.widget_obj_model_continuation = noop_obj_model_continuation;
        memset(&request, 0, sizeof(request));
        request.kind = CS2VM_HOST_REQUEST_IF_SETOBJECT;
        request.u.IF_SETOBJECT.component_id = (GROUP << 16) | MODEL_CHILD;
        request.u.IF_SETOBJECT.obj_id = obj;
        request.u.IF_SETOBJECT.count = 1;
        TEST_ASSERT(obj >= 0 && exec_no_yield(&fx, &request), "if_setobject on a MODEL widget answers at once");
        if( obj >= 0 )
        {
            int32_t const idx = UITree_FindByComponentId(fx.app.tree, (GROUP << 16) | MODEL_CHILD);
            pose = CfgStore_ObjCold(store, obj);
            printf("  obj %d: xan2d %d yan2d %d zan2d %d\n", obj, pose->xan2d, pose->yan2d, pose->zan2d);
            TEST_ASSERT(idx >= 0 && UITree_CompRsModel(fx.app.tree, idx)->zan == pose->zan2d,
                "the widget's z angle is the obj's zan2d");
            TEST_ASSERT(idx >= 0 && UITree_CompRsModel(fx.app.tree, idx)->xan == pose->xan2d &&
                            UITree_CompRsModel(fx.app.tree, idx)->yan == pose->yan2d,
                "and its x and y angles the obj's");
        }
    }

    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_PARAHEIGHT;
    request.u.PARAHEIGHT.font_id = 495;
    request.u.PARAHEIGHT.max_width = 100;
    request.u.PARAHEIGHT.text = CS2VM2_StrDup(fx.thread, "measured with no font loaded");
    TEST_ASSERT(exec_no_yield(&fx, &request), "paraheight with no font and no resident metrics answers at once");

    fx.provider.cfgstore = store; /* freed with the provider */
    fixture_free(&fx);
}

/* ---- text templates ------------------------------------------------------ */

/* IF_SETTEXT stores the text with its templates expanded, as the reference
 * does inside the op (deob Statics.java 40806, method10030): the quest list's
 * "Completed:" line (script 5995) read "Completed: /" while they were kept. */
static void
test_text_template(void)
{
    struct Fixture fx;
    struct CS2VM_HostRequest request;
    int32_t idx;
    char const* text;

    printf("TEST: a text op expands the script's text templates\n");
    fixture_init(&fx);
    (void)GroupMount_Inline(&fx.app.host, GROUP, -1);
    idx = UITree_FindByComponentId(fx.app.tree, (GROUP << 16) | TEXT_CHILD);
    TEST_ASSERT(idx >= 0, "a node to set the text on");

    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_IF_SETTEXT;
    request.u.IF_SETTEXT.component_id = (GROUP << 16) | TEXT_CHILD;
    request.u.IF_SETTEXT.text =
        CS2VM2_StrDup(fx.thread, "<int_0=12><int_1=1234>Completed: <int_0:spacer>/<int_1:spacer>");
    TEST_ASSERT(RS_CS2Host_Exec(fx.thread, &request) == CS2VM_EXECNO_OK, "IF_SETTEXT answers");
    text = idx >= 0 ? UITree_CompRsText(fx.app.tree, idx)->text : NULL;
    TEST_ASSERT(text && strcmp(text, "Completed: 12/1,234") == 0, "the node holds \"Completed: 12/1,234\"");
    if( text )
        printf("  text: \"%s\"\n", text);
    fixture_free(&fx);
}

static void
test_the_assert(void)
{
    struct CS2VM_HostRequest request;

    printf("TEST: a debug build aborts a script that would park on any plan\n");
    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_GOSUB_WITH_PARAMS;
    request.u.GOSUB_WITH_PARAMS.script_id = 4242;
    TEST_ASSERT(assert_aborts(&request), "a gosub parked for its script aborts");
    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_IF_SETGRAPHIC;
    request.u.IF_SETGRAPHIC.component_id = GROUP << 16;
    request.u.IF_SETGRAPHIC.graphic_id = 88;
    TEST_ASSERT(assert_aborts(&request), "a set graphic parked for its sprite aborts");
    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_IF_FIND;
    request.u.IF_FIND.component_id = (GROUP << 16) | 1;
    TEST_ASSERT(assert_aborts(&request), "a find parked for its group aborts");
    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_ENUM;
    request.u.ENUM.enum_id = 12;
    TEST_ASSERT(assert_aborts(&request), "an enum read never parks: one that yielded, with no plan, aborts");
    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_DB_GETFIELD;
    request.u.DB_GETFIELD.row_id = 7;
    TEST_ASSERT(assert_aborts(&request), "a db read never parks: one that yielded aborts");
    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_WORLDMAP_JUMPTOPLAYER;
    TEST_ASSERT(!assert_aborts_hooked(&request, false),
        "a world map op parked on a host with no continuation hook (a test, a tool) passes");
    TEST_ASSERT(assert_aborts_hooked(&request, true),
        "a world map op parked on a host that has the hook aborts: with it the op never waits");
}

int
main(void)
{
    ToriMem_Init();
    test_inline_mount();
    test_late_sprite();
    test_late_font();
    test_gosub_absent_is_an_error();
    test_value_ops();
    test_text_template();
    test_the_assert();
    if( g_failures )
    {
        printf("cs2_nowait_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("cs2_nowait_test: PASS\n");
    return 0;
}

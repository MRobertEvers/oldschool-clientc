/*
 * Work that kept a tracker of its own, moved onto the assets table and the
 * pending index (engine/asset_requests.h, game/rs_pending.h), on a stack App
 * whose assets table has fake loaders the test answers by hand.
 *
 * Pins:
 *   - A player's body fetch (game/task_entity_assets.c,
 *     EntityAssets_PlayerBodyContinuation) is ONE continuation per distinct body in flight,
 *     listed in the pending index: a second appearance naming the same body
 *     adds nothing (each block queued its own fetch before), a different body
 *     is its own task, a resident body none; each part loads once however
 *     many fetches name it; a logout's cancel ends it.
 *   - A client trigger's subject is the script's own data
 *     (RS_CS2Call::subject): each raised script finds ITS subject in the
 *     client-op register at its first step, in place of the one-shot
 *     Task_ClientTriggerSubject queued in front of it.
 *   - The npc multi-resolve reads each rung's config through the assets table
 *     (ASSET_CONFIG_NPC): two resolves of one type load it once.
 *   - The default kit scan (CreateTask_PlayerAppearanceLoad) reads the kit
 *     table and the chosen kits' models through the assets table: two scans
 *     at once read each once, and the scan ends at the first kit the table
 *     does not hold.
 *   - The scan's wait does not grow with the table: the table is one load
 *     (ASSET_CONFIG_IDK_TABLE), not one awaited load per kit. A chain as long
 *     as the table was a round of the frame's later-queue pass per kit, past
 *     the bound those rounds are held to (the bank under delayed reads).
 *   - The world map renderer (game/rs_worldmap_render.c) wants a region's
 *     tiles (ASSET_KIND_WORLDMAP_GEOGRAPHY), its floors (CONFIG UNDERLAY /
 *     FLOTYPE) and its locs (CONFIG LOC) from the assets table: one load per
 *     asset however many frames ask while it is in flight, a load that came
 *     back empty asked for again only after the table's back-off, and the
 *     frame's load allowance still spent only by loads it started. Its own
 *     request table (asked-for ids and the frame each was asked on, retried
 *     after 120 frames) is gone.
 *
 * Run: make -C src test-app-trackers
 */
#include "app.h"
#include "app/app_internal.h"
#include "app/test/test_continuations.h"
#include "task/asyncio.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/player_appearance.h"
#include "engine/uitree_scene_bridge.h"
#include "game/test/cs2_run_raised.h"
#include "game/rs_clientop.h"
#include "game/cs2_call.h"
#include "game/rs_worldmap_render.h"
#include "game/task_entity_assets.h"
#include "mem/torirs_mem.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "toridraw_scene.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

#define LOADS_MAX 1024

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
        ASSET_KIND_MODEL, ASSET_KIND_SEQUENCE, ASSET_KIND_CONFIG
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
add_kit(
    struct Fixture* fx,
    int kit_id,
    int model_id)
{
    struct ToriRS_Idk* idk = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*idk));
    assert(idk);
    idk->body_part_id = 0;
    idk->model_ids_count = 1;
    idk->model_ids = ToriMem_Alloc(ToriMem_Assets(), sizeof(*idk->model_ids));
    assert(idk->model_ids);
    idk->model_ids[0] = model_id;
    CacheProvider_IdkAdd(&fx->provider, kit_id, idk);
}

/* ---- the player's body fetch -------------------------------------------- */

static void
body(
    int slots[12],
    int kit)
{
    for( int i = 0; i < 12; i++ )
        slots[i] = -1;
    slots[4] = APPEARANCE_PACK_KIT + kit;
}

static void
test_player_body_is_one_listed_task(void)
{
    struct Fixture fx;
    int a[12];
    int b[12];
    int const seqs[7] = { 808, -1, -1, -1, -1, -1, -1 };

    printf("TEST: a player body fetch is one listed task per distinct body\n");
    fixture_init(&fx);
    body(a, 7);
    body(b, 8);

    TEST_ASSERT(EntityAssets_PlayerBodyContinuation(&fx.app, a, 0, seqs, 7) == 1, "the first block fetches");
    TEST_ASSERT(EntityAssets_PlayerBodyContinuation(&fx.app, a, 0, seqs, 7) == 0,
        "a second block naming the same body adds nothing");
    TEST_ASSERT(EntityAssets_PlayerBodyPending(&fx.app) == 1 && queued(&fx) == 1, "one task");
    TEST_ASSERT(EntityAssets_PlayerBodyContinuation(&fx.app, a, 1, seqs, 7) == 1, "another gender is another body");
    TEST_ASSERT(EntityAssets_PlayerBodyContinuation(&fx.app, b, 0, seqs, 7) == 1, "another kit is another body");
    TEST_ASSERT(EntityAssets_PlayerBodyPending(&fx.app) == 3, "three bodies, three tasks");
    TEST_ASSERT(!RS_PendingKey_Equal(
                    EntityAssets_PlayerBodyKey(a, 0, seqs, 7), EntityAssets_PlayerBodyKey(b, 0, seqs, 7)),
        "two bodies are two keys");

    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_CONFIG, 7, ASSET_CONFIG_IDK) == 1, "kit 7 loads once for two fetches");
    TEST_ASSERT(loads_of(ASSET_KIND_SEQUENCE, 808, 0) == 1, "the stance loads once for three");

    /* The kit lands, naming its model: one model load, the fetches wait on. */
    add_kit(&fx, 7, 70);
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_CONFIG, 7, ASSET_CONFIG_IDK), true);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 70, 0) == 0, "not before the stance is here too");
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_SEQUENCE, 808, 0), false);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 70, 0) == 1, "then the kit's model, once");
    TEST_ASSERT(EntityAssets_PlayerBodyPending(&fx.app) == 3, "every fetch still waits");
    TEST_ASSERT(EntityAssets_PlayerBodyContinuation(&fx.app, a, 0, seqs, 7) == 0,
        "a block arriving meanwhile still finds its fetch");

    /* A logout cancels every fetch. */
    TEST_ASSERT(RS_Pending_Cancel(fx.app.pending, RS_PendingScope_All()) == 3, "cancelled");
    pump(&fx);
    TEST_ASSERT(EntityAssets_PlayerBodyPending(&fx.app) == 0 && queued(&fx) == 0, "and ended");
    fixture_free(&fx);
}

static void
test_player_body_resident_wants_nothing(void)
{
    struct Fixture fx;
    int slots[12];
    int const seqs[1] = { -1 };

    printf("TEST: a resident body wants nothing\n");
    fixture_init(&fx);
    for( int i = 0; i < 12; i++ )
        slots[i] = -1;
    TEST_ASSERT(EntityAssets_PlayerBodyContinuation(&fx.app, slots, 0, seqs, 1) == 0, "nothing to fetch");
    TEST_ASSERT(queued(&fx) == 0, "no task");
    fixture_free(&fx);
}

/* ---- the default kit scan --------------------------------------------- */

static void
test_kit_scan_reads_through_the_table(void)
{
    struct Fixture fx;
    struct ToriRS_Task* a;
    struct ToriRS_Task* b;

    printf("TEST: two default kit scans read each kit and model once\n");
    fixture_init(&fx);
    fx.provider.asset_queue = fx.app.load_queue.queue;
    a = CreateTask_PlayerAppearanceLoad(&fx.provider);
    b = CreateTask_PlayerAppearanceLoad(&fx.provider);
    ToriRS_TaskQueue_Add(fx.app.load_queue.queue, a);
    ToriRS_TaskQueue_Add(fx.app.load_queue.queue, b);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_CONFIG, 0, ASSET_CONFIG_IDK_TABLE) == 1, "the table is read once for two scans");
    TEST_ASSERT(loads_of(ASSET_KIND_CONFIG, 0, ASSET_CONFIG_IDK) == 0, "and no kit on its own");
    /* The table holds kit 0 and kit 2: kit 1 is its end, so kit 2 is never
     * looked at. */
    add_kit(&fx, 0, 70);
    add_kit(&fx, 2, 72);
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_CONFIG, 0, ASSET_CONFIG_IDK_TABLE), true);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 70, 0) == 1, "the chosen kit's model is read once");
    TEST_ASSERT(loads_of(ASSET_KIND_MODEL, 72, 0) == 0, "a kit past the table's end is not chosen");
    TEST_ASSERT(queued(&fx) == 2, "both scans wait for it");
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_MODEL, 70, 0), true);
    pump(&fx);
    TEST_ASSERT(queued(&fx) == 0, "both ended");
    fixture_free(&fx);
}

/* The kit scan against a table of KIT_TABLE_SIZE kits, answered as the cache
 * would answer each load it asks for: a round is a pump of the queue, then
 * every load that pump asked for answered. How many rounds the scan takes is
 * how many idle rounds of the frame's later-queue pass it costs when it runs
 * there (ScriptPackModelsContinuation's player preview: the bank), and
 * those are bounded (TaskRunner_RunUntil). */
#define KIT_TABLE_SIZE 300

static void
kit_table_answer(
    struct Fixture* fx,
    struct AssetKey key)
{
    if( key.kind == ASSET_KIND_MODEL )
    {
        Assets_Finished(fx->app.assets, key, true);
        return;
    }
    assert(key.kind == ASSET_KIND_CONFIG);
    if( key.variant == ASSET_CONFIG_IDK )
    {
        if( key.id < KIT_TABLE_SIZE && !CacheProvider_IdkHas(&fx->provider, key.id) )
            add_kit(fx, key.id, 1000 + key.id);
        Assets_Finished(fx->app.assets, key, key.id < KIT_TABLE_SIZE);
        return;
    }
    /* The whole table at once. */
    for( int id = 0; id < KIT_TABLE_SIZE; id++ )
        if( !CacheProvider_IdkHas(&fx->provider, id) )
            add_kit(fx, id, 1000 + id);
    Assets_Finished(fx->app.assets, key, true);
}

static void
test_kit_scan_rounds_do_not_grow_with_the_table(void)
{
    struct Fixture fx;
    int rounds = 0;
    int answered = 0;

    printf("TEST: the kit scan's wait does not grow with the kit table\n");
    fixture_init(&fx);
    fx.provider.asset_queue = fx.app.load_queue.queue;
    ToriRS_TaskQueue_Add(fx.app.load_queue.queue, CreateTask_PlayerAppearanceLoad(&fx.provider));
    pump(&fx);
    while( queued(&fx) > 0 && rounds < 2 * KIT_TABLE_SIZE )
    {
        rounds++;
        while( answered < g_loads.count )
            kit_table_answer(&fx, g_loads.keys[answered++]);
        pump(&fx);
    }
    printf("  %d kits: %d rounds, %d loads\n", KIT_TABLE_SIZE, rounds, g_loads.count);
    TEST_ASSERT(queued(&fx) == 0, "the scan ended");
    TEST_ASSERT(rounds <= 2, "two rounds: the table, then the chosen kit's model");
    TEST_ASSERT(g_loads.count <= 2, "one load for the table, not one per kit");
    TEST_ASSERT(CacheProvider_IdkHas(&fx.provider, KIT_TABLE_SIZE - 1), "every kit is resident after");
    fixture_free(&fx);
}

/* ---- the multinpc resolve through the table ---------------------------- */

static void
test_npc_resolve_reads_through_the_table(void)
{
    struct Fixture fx;
    int out_a = -2;
    int out_b = -2;
    struct ToriRS_Task* a;
    struct ToriRS_Task* b;

    printf("TEST: two resolves of one npc type read its config once\n");
    fixture_init(&fx);
    a = CreateTask_NpcMultiResolve(&fx.app, 300, &out_a);
    b = CreateTask_NpcMultiResolve(&fx.app, 300, &out_b);
    ToriRS_TaskQueue_Add(fx.app.load_queue.queue, a);
    ToriRS_TaskQueue_Add(fx.app.load_queue.queue, b);
    pump(&fx);
    TEST_ASSERT(loads_of(ASSET_KIND_CONFIG, 300, ASSET_CONFIG_NPC) == 1, "one config load for both");
    TEST_ASSERT(queued(&fx) == 2, "both wait for it");
    /* It does not come: a type with no config resolves to itself. */
    Assets_Finished(fx.app.assets, AssetKey_Make(ASSET_KIND_CONFIG, 300, ASSET_CONFIG_NPC), false);
    pump(&fx);
    TEST_ASSERT(queued(&fx) == 0, "both ended");
    TEST_ASSERT(out_a == 300 && out_b == 300, "each resolved to the type itself");
    fixture_free(&fx);
}

/* ---- the client trigger's subject --------------------------------------- */

static void
test_script_carries_its_subject(void)
{
    struct RS_CS2Host host;
    struct CacheProvider provider;
    struct CacheProviderVTable vtable;
    struct TaskRunner main_queue;
    struct RS_CS2Call call = RS_CS2_CallMake(0, -1);
    struct RS_ClientOpContext first;
    struct RS_ClientOpContext second;

    printf("TEST: each raised trigger script has its own subject when it runs\n");
    memset(&main_queue, 0, sizeof(main_queue));
    memset(&host, 0, sizeof(host));
    memset(&provider, 0, sizeof(provider));
    memset(&vtable, 0, sizeof(vtable));
    provider.vtable = &vtable;
    CacheProvider_InitEngineCaches(&provider);
    host.provider = &provider;
    host.main_queue = &main_queue;
    /* A script host always has a tree (RS_CS2Host_Init asserts it); these
     * scripts name no widget, so an empty one. */
    host.tree = UITree_New(16);
    /* A clientop subject is a CS2 revision's: its host has the tables. */
    RS_CS2Host_MakeTables(&host);
    memset(&first, 0, sizeof(first));
    memset(&second, 0, sizeof(second));
    first.kind = RS_CLIENTOP_NPC;
    first.uid = 11;
    second.kind = RS_CLIENTOP_NPC;
    second.uid = 26;

    /* Script id 0: no script to run, once the subject is set. The second was
     * raised after a task was posted, so the first has its turn alone. */
    call.subject = &first;
    RS_CS2_Raise(&host, &call, NULL);
    main_queue.posted++;
    call.subject = &second;
    RS_CS2_Raise(&host, &call, NULL);
    TEST_ASSERT(host.tables->clientop.active[RS_CLIENTOP_NPC].uid == -1, "raising writes nothing");
    first.uid = 99;
    TEST_ASSERT(Cs2_TestRunRaised(&host, 1) == 1, "one was raised before task 1");
    TEST_ASSERT(host.tables->clientop.active[RS_CLIENTOP_NPC].uid == 11, "the first script sees npc 11");
    TEST_ASSERT(Cs2_TestRunRaised(&host, UINT64_MAX) == 1, "the other after it");
    TEST_ASSERT(host.tables->clientop.active[RS_CLIENTOP_NPC].uid == 26, "the second sees npc 26");

    RS_CS2Host_Free(&host);
    UITree_Free(host.tree);
    CacheProvider_FreeEngineCaches(&provider);
}

/* ---- the world map's wants ---------------------------------------------- */

static struct CacheProvider* g_wm_provider;

static bool
wm_resident(
    void* data,
    struct AssetKey key)
{
    (void)data;
    if( key.kind == ASSET_KIND_WORLDMAP_GEOGRAPHY )
        return CacheProvider_WorldMapGeographyHas(g_wm_provider, key.id);
    if( key.kind == ASSET_KIND_TEXTURE )
        return CacheProvider_TextureHas(g_wm_provider, key.id);
    if( key.variant == ASSET_CONFIG_UNDERLAY )
        return CacheProvider_UnderlayHas(g_wm_provider, key.id);
    if( key.variant == ASSET_CONFIG_FLOTYPE )
        return CacheProvider_FlotypeHas(g_wm_provider, key.id);
    assert(key.variant == ASSET_CONFIG_LOC);
    return CacheProvider_LocationHas(g_wm_provider, key.id);
}

static int
wm_frame(
    struct RS_WorldMapRender* render,
    struct ToriDraw_Scene* scene,
    struct ToriRS_WorldMapArea const* area)
{
    int size = 0;
    RS_WorldMapRender_BeginFrame(render);
    return RS_WorldMapRender_RegionSprite(render, g_wm_provider, scene, area, 0, 0, 1, &size, NULL);
}

/* No task parks in it here. */
static struct ToriRS_TriggerState g_triggers;

static void
test_worldmap_wants_through_the_table(void)
{
    struct CacheProvider provider;
    struct CacheProviderVTable vtable;
    struct Assets* assets = Assets_New(&g_triggers);
    struct AssetLoader loader = { fake_start, wm_resident, NULL };
    struct ToriRS_WorldMapRegionSource source;
    struct ToriRS_WorldMapArea area;
    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    struct RS_WorldMapRender* render;
    struct RSCache_WorldMapGeography* geography;
    int const key = CacheProvider_WorldMapGeographyKey(0, 0, 0);

    printf("TEST: the world map wants its tiles, floors and locs from the assets table\n");
    memset(&g_loads, 0, sizeof(g_loads));
    memset(&provider, 0, sizeof(provider));
    memset(&vtable, 0, sizeof(vtable));
    provider.vtable = &vtable;
    CacheProvider_InitEngineCaches(&provider);
    g_wm_provider = &provider;
    Assets_SetLoader(assets, ASSET_KIND_WORLDMAP_GEOGRAPHY, &loader);
    Assets_SetLoader(assets, ASSET_KIND_CONFIG, &loader);
    Assets_SetLoader(assets, ASSET_KIND_TEXTURE, &loader);
    Assets_SetClock(assets, 1000);
    memset(&source, 0, sizeof(source));
    source.planes = 1;
    memset(&area, 0, sizeof(area));
    area.region_sources = &source;
    area.region_source_count = 1;
    render = RS_WorldMapRender_New(assets);

    /* No tiles: wanted once, not again while they load. */
    TEST_ASSERT(wm_frame(render, scene, &area) == -1, "nothing to draw yet");
    TEST_ASSERT(loads_of(ASSET_KIND_WORLDMAP_GEOGRAPHY, key, 0) == 1, "the tiles are wanted");
    TEST_ASSERT(wm_frame(render, scene, &area) == -1, "still nothing");
    TEST_ASSERT(loads_of(ASSET_KIND_WORLDMAP_GEOGRAPHY, key, 0) == 1, "and not asked for twice in flight");

    /* The read comes back empty: asked again only after the back-off. */
    Assets_Finished(assets, AssetKey_Make(ASSET_KIND_WORLDMAP_GEOGRAPHY, key, 0), false);
    (void)wm_frame(render, scene, &area);
    TEST_ASSERT(loads_of(ASSET_KIND_WORLDMAP_GEOGRAPHY, key, 0) == 1, "not inside the back-off");
    Assets_SetClock(assets, 1600);
    (void)wm_frame(render, scene, &area);
    TEST_ASSERT(loads_of(ASSET_KIND_WORLDMAP_GEOGRAPHY, key, 0) == 2, "asked again after it");

    /* The tiles land, naming a floor and a loc that are not resident. */
    geography = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*geography));
    assert(geography);
    geography->planes = 1;
    geography->underlay[0] = 6; /* floor 5, stored +1 */
    geography->decor[0][1].items = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(struct RSCache_WorldMapDecor));
    assert(geography->decor[0][1].items);
    geography->decor[0][1].count = 1;
    geography->decor[0][1].capacity = 1;
    geography->decor[0][1].items[0].loc_id = 77;
    CacheProvider_WorldMapGeographyAdd(&provider, key, geography);
    Assets_Finished(assets, AssetKey_Make(ASSET_KIND_WORLDMAP_GEOGRAPHY, key, 0), true);
    TEST_ASSERT(wm_frame(render, scene, &area) == -1, "the region waits for its floors");
    TEST_ASSERT(loads_of(ASSET_KIND_CONFIG, 5, ASSET_CONFIG_UNDERLAY) == 1, "the floor is wanted");
    TEST_ASSERT(loads_of(ASSET_KIND_CONFIG, 77, ASSET_CONFIG_LOC) == 1, "and the loc");
    (void)wm_frame(render, scene, &area);
    TEST_ASSERT(loads_of(ASSET_KIND_CONFIG, 5, ASSET_CONFIG_UNDERLAY) == 1 &&
                    loads_of(ASSET_KIND_CONFIG, 77, ASSET_CONFIG_LOC) == 1,
        "neither twice while in flight");

    /* The frame's allowance counts loads started, nothing else. */
    Assets_Finished(assets, AssetKey_Make(ASSET_KIND_CONFIG, 5, ASSET_CONFIG_UNDERLAY), false);
    Assets_Finished(assets, AssetKey_Make(ASSET_KIND_CONFIG, 77, ASSET_CONFIG_LOC), false);
    RS_WorldMapRender_SetFrameBudget(render, 6, 1);
    (void)wm_frame(render, scene, &area);
    TEST_ASSERT(loads_of(ASSET_KIND_CONFIG, 5, ASSET_CONFIG_UNDERLAY) +
                        loads_of(ASSET_KIND_CONFIG, 77, ASSET_CONFIG_LOC) ==
                    3,
        "one load a frame under an allowance of one");
    (void)wm_frame(render, scene, &area);
    TEST_ASSERT(loads_of(ASSET_KIND_CONFIG, 5, ASSET_CONFIG_UNDERLAY) == 2 &&
                    loads_of(ASSET_KIND_CONFIG, 77, ASSET_CONFIG_LOC) == 2,
        "the other on the next");

    /* The decor list is the test's allocation (ToriMem), not rscache's: freed
     * here before the provider frees the rest. */
    geography = CacheProvider_WorldMapGeographyGet(&provider, key);
    assert(geography);
    ToriMem_Free(ToriMem_Assets(), geography->decor[0][1].items);
    geography->decor[0][1].items = NULL;
    geography->decor[0][1].count = 0;
    RS_WorldMapRender_Clear(render, scene);
    RS_WorldMapRender_Free(render);
    Assets_Free(assets);
    ToriDraw_SceneFree(scene);
    CacheProvider_FreeEngineCaches(&provider);
}

/* A map opened on a view of many regions asks for their tiles no faster than
 * the regions can bake: bakes_budget a frame, in the order asked (the caller's
 * nearest-first), the rest on the frames after. */
static void
test_worldmap_tiles_follow_the_bake_allowance(void)
{
    enum { REGIONS = 10 };
    struct CacheProvider provider;
    struct CacheProviderVTable vtable;
    struct Assets* assets = Assets_New(&g_triggers);
    struct AssetLoader loader = { fake_start, wm_resident, NULL };
    struct ToriRS_WorldMapRegionSource sources[REGIONS];
    struct ToriRS_WorldMapArea area;
    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    struct RS_WorldMapRender* render;
    int size = 0;
    int asked;

    printf("TEST: the world map asks for a view's tiles at the bake allowance\n");
    memset(&g_loads, 0, sizeof(g_loads));
    memset(&provider, 0, sizeof(provider));
    memset(&vtable, 0, sizeof(vtable));
    provider.vtable = &vtable;
    CacheProvider_InitEngineCaches(&provider);
    g_wm_provider = &provider;
    Assets_SetLoader(assets, ASSET_KIND_WORLDMAP_GEOGRAPHY, &loader);
    Assets_SetLoader(assets, ASSET_KIND_CONFIG, &loader);
    Assets_SetLoader(assets, ASSET_KIND_TEXTURE, &loader);
    Assets_SetClock(assets, 1000);
    memset(sources, 0, sizeof(sources));
    for( int i = 0; i < REGIONS; i++ )
    {
        sources[i].planes = 1;
        sources[i].dst_region_x = i;
    }
    memset(&area, 0, sizeof(area));
    area.region_sources = sources;
    area.region_source_count = REGIONS;
    render = RS_WorldMapRender_New(assets);
    RS_WorldMapRender_SetFrameBudget(render, 4, 24);

    /* One frame, every region on screen: the first four are asked for. */
    RS_WorldMapRender_BeginFrame(render);
    for( int i = 0; i < REGIONS; i++ )
        TEST_ASSERT(
            RS_WorldMapRender_RegionSprite(render, g_wm_provider, scene, &area, i, 0, 1, &size, NULL) == -1,
            "nothing to draw yet");
    asked = 0;
    for( int i = 0; i < REGIONS; i++ )
        asked += loads_of(ASSET_KIND_WORLDMAP_GEOGRAPHY, CacheProvider_WorldMapGeographyKey(0, i, 0), 0);
    TEST_ASSERT(asked == 4, "four regions' tiles on the first frame");
    for( int i = 0; i < 4; i++ )
        TEST_ASSERT(
            loads_of(ASSET_KIND_WORLDMAP_GEOGRAPHY, CacheProvider_WorldMapGeographyKey(0, i, 0), 0) == 1,
            "the first asked, first");

    /* The same frame asking again asks for nothing more. */
    for( int i = 0; i < REGIONS; i++ )
        (void)RS_WorldMapRender_RegionSprite(render, g_wm_provider, scene, &area, i, 0, 1, &size, NULL);
    TEST_ASSERT(g_loads.count == 4, "the allowance is per frame, not per call");

    /* The next frames: four more, then the last two; none twice in flight. */
    RS_WorldMapRender_BeginFrame(render);
    for( int i = 0; i < REGIONS; i++ )
        (void)RS_WorldMapRender_RegionSprite(render, g_wm_provider, scene, &area, i, 0, 1, &size, NULL);
    TEST_ASSERT(g_loads.count == 8, "four more on the second frame");
    RS_WorldMapRender_BeginFrame(render);
    for( int i = 0; i < REGIONS; i++ )
        (void)RS_WorldMapRender_RegionSprite(render, g_wm_provider, scene, &area, i, 0, 1, &size, NULL);
    TEST_ASSERT(g_loads.count == REGIONS, "the last two on the third");
    for( int i = 0; i < REGIONS; i++ )
        TEST_ASSERT(
            loads_of(ASSET_KIND_WORLDMAP_GEOGRAPHY, CacheProvider_WorldMapGeographyKey(0, i, 0), 0) == 1,
            "every region once");

    RS_WorldMapRender_Clear(render, scene);
    RS_WorldMapRender_Free(render);
    Assets_Free(assets);
    ToriDraw_SceneFree(scene);
    CacheProvider_FreeEngineCaches(&provider);
}

int
main(void)
{
    test_player_body_is_one_listed_task();
    test_player_body_resident_wants_nothing();
    test_npc_resolve_reads_through_the_table();
    test_kit_scan_reads_through_the_table();
    test_kit_scan_rounds_do_not_grow_with_the_table();
    test_script_carries_its_subject();
    test_worldmap_wants_through_the_table();
    test_worldmap_tiles_follow_the_bake_allowance();
    if( g_failures )
    {
        printf("app_trackers: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("app_trackers: all passed\n");
    return 0;
}

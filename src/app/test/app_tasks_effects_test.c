/*
 * Projectiles and map graphics exist at their packet; only their bodies wait
 * (app/app_tasks_effects.c).
 *
 * Driven through the packet executor on an App with a real World and the
 * assets table, with a fake spotanim loader that answers when the test says:
 *
 *   - MAP_PROJANIM, SCRIPTEDPROJ_ADD and MAP_ANIM make their World row at
 *     once, bodiless, with one body task pending for it, keyed on the row;
 *   - F1: a SCRIPTEDPROJ_CHANGE right behind its ADD finds the projectile
 *     while its body is still loading;
 *   - F2: a second SCRIPTEDPROJ_ADD for a slot in use is dropped (the
 *     rev-241 reference's `if (var16 == null)`), whether or not the first
 *     has landed, and is not listed as a projectile either;
 *   - a map graphic whose body failed, or whose task was cancelled, takes its
 *     row with it; a projectile's row flies on unseen;
 *   - F3: a MAP_ANIM for a deck is bounded by the deck's scene and lands in
 *     the deck's world; a PROJANIM_SPECIFIC that arrives while the root scene
 *     is rebuilt is placed in the scene it was sent for;
 *   - a deck's MAP_PROJANIM flies in the root world, from where the boat has
 *     its source tile, and a root one at a deck's tile ends there;
 *   - the effect log hands the packets back as rows, the pair of a
 *     projectile decoded whole.
 */

#include "app/app_gameproto_exec.h"
#include "app.h"
#include "app/app_internal.h"
#include "app/test/test_continuations.h"
#include "game/rs_gameproto_exec.h"
#include "game/rs_server_state.h"
#include "net/rev/revpacket.h"
#include "world/world.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

#define CHECK(cond, what)                                                                          \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (what));                                \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* ---- the fake spotanim loader ------------------------------------------- */

static int g_started[64];
static int g_started_count;

static enum AssetStart
fake_start(
    void* data,
    struct Assets* assets,
    struct AssetKey key)
{
    (void)data;
    (void)assets;
    assert(g_started_count < 64);
    g_started[g_started_count++] = key.id;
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

/* ---- the fixture --------------------------------------------------------- */

struct Fixture
{
    struct App* app;
    struct World* root;
    struct World* deck;
    struct ToriRS_Pass* pass;
    struct RS_ServerState state;
};

static char g_dummy_builder[1];

static void
fixture_init(struct Fixture* fx)
{
    struct AssetLoader loader;

    memset(fx, 0, sizeof(*fx));
    fx->app = calloc(1, sizeof(*fx->app));
    assert(fx->app);
    /* The drive ring a client with a plugin layer has (App_Init): the
     * effect log the F-checks read is in it. */
    fx->app->drive_events = calloc(1, sizeof(*fx->app->drive_events));
    assert(fx->app->drive_events);
    fx->app->load_queue.queue = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetTriggers(fx->app->load_queue.queue, &fx->app->trigger_state);
    /* App_WorkLater queues on the later queue (App_Init makes it the
     * later queue); this fixture pumps one queue by hand, so it is
     * that queue too. */
    fx->app->later_queue.queue = fx->app->load_queue.queue;
    ToriRS_TaskQueue_SetLater(fx->app->load_queue.queue);
    fx->app->main_queue.queue = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetTriggers(fx->app->main_queue.queue, &fx->app->trigger_state);
    /* As App_Init: the main queue's awaited children go on the load queue. */
    ToriRS_TaskQueue_SetChildren(fx->app->main_queue.queue, fx->app->load_queue.queue);
    /* A provider and a scene: what a body put on at once is built from
     * (empty unless a case adds to it, so nothing is resident). */
    fx->app->provider = calloc(1, sizeof(*fx->app->provider));
    assert(fx->app->provider);
    CacheProvider_InitEngineCaches(fx->app->provider);
    fx->app->scene = ToriDraw_SceneNew(
        TORIDRAW_SCENE_SMALL | TORIDRAW_SCENE_DEPTH_16K | TORIDRAW_SCENE_MODEL_ZBUFFER,
        TORIDRAW_SCRATCH_BUFFER_VERYHIGH_16K);
    assert(fx->app->scene);
    /* As App_Init: a body put on at the packet is copied from the built
     * models' cache (app_world_spawn.c), which every App has from boot. */
    TorirsModelInstCache_Init(&fx->app->model_inst_cache, (size_t)1 << 20);
    fx->app->assets = Assets_New(&fx->app->trigger_state);
    loader.start = fake_start;
    loader.resident = fake_resident;
    loader.data = NULL;
    Assets_SetLoader(fx->app->assets, ASSET_KIND_SPOTANIM, &loader);
    App_PendingInit(fx->app);
    app_landing_queue_init(fx->app);
    fx->pass = ToriRS_Pass_New();

    /* The root scene: centred on zone 50,50, so its south-west tile is
     * 352,352, as the accepted REBUILD says. */
    fx->root = World_New();
    World_ResetScene(fx->root, 50, 50, 104);
    World_SetLoadComplete(fx->root, true);
    fx->app->world = fx->root;
    RS_RebuildRegion_SetCentre(&fx->app->rebuild_region, 50, 50);
    WorldviewRegistry_Init(&fx->app->worldviews);
    WorldviewRegistry_RegisterRoot(
        &fx->app->worldviews, fx->root, (struct WorldBuilder*)g_dummy_builder);

    /* A deck: a 16-tile world of its own, in view 3. */
    fx->deck = World_New();
    World_ResetScene(fx->deck, 1, 1, 16);
    World_SetLoadComplete(fx->deck, true);
    WorldviewRegistry_Register(
        &fx->app->worldviews,
        3,
        2009,
        fx->deck,
        (struct WorldBuilder*)g_dummy_builder,
        6400,
        6400,
        8,
        8,
        WORLDVIEW_ROOT);

    /* The executor's context asserts a tree (app_exec_ctx): every App has
     * one from boot. */
    fx->app->tree = UITree_New(16);
    assert(fx->app->tree);
    App_ServerStateBind(fx->app, &fx->state);
}

static void
fixture_free(struct Fixture* fx)
{
    Assets_Close(fx->app->assets);
    ToriRS_TaskQueue_Free(fx->app->load_queue.queue);
    ToriRS_TaskQueue_Free(fx->app->main_queue.queue);
    CHECK(RS_Pending_Listed(fx->app->pending) == 0, "every body task unlisted itself");
    app_landing_queue_free(fx->app);
    App_PendingFree(fx->app);
    Assets_Free(fx->app->assets);
    ToriRS_Pass_Free(fx->pass);
    World_Free(fx->root);
    World_Free(fx->deck);
    UITree_Free(fx->app->tree);
    TorirsModelInstCache_Free(&fx->app->model_inst_cache);
    ToriDraw_SceneFree(fx->app->scene);
    CacheProvider_FreeEngineCaches(fx->app->provider);
    free(fx->app->provider);
    free(fx->app->drive_events);
    free(fx->app);
}

/* Step every task on the load queue until none moves, as the frame's pump
 * does. */
static void
pump(struct Fixture* fx)
{
    struct ToriRS_TaskQueue* queue = fx->app->load_queue.queue;

    for( int pass = 0; pass < 16; pass++ )
    {
        int moved = 0;
        struct ToriRS_Task* t;

        TestContinuations_BetweenTurns(&fx->app->landing_queue);
        t = queue->head;
        while( t )
        {
            struct ToriRS_Task* next = t->next;
            enum ToriRS_TaskStep step;

            /* A parked task is not run: only what it parked on readies it. */
            if( t->parked )
            {
                t = next;
                continue;
            }
            step = ToriRS_TaskQueue_RunTask(queue, fx->pass, t);
            moved |= step == TORIRS_STEP_DONE;
            t = next;
        }
        if( !moved )
            break;
    }
    TestContinuations_BetweenTurns(&fx->app->landing_queue);
}

static int
count_active(struct World_EntityPool const* pool)
{
    int n = 0;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
        n++;
    return n;
}

static void
exec(
    struct Fixture* fx,
    struct RevPacket* p)
{
    App_GameProto_Exec(fx->app, &fx->state, p);
}

/* ---- the cases ----------------------------------------------------------- */

static void
test_scripted_projectile_exists_at_its_add(void)
{
    struct Fixture fx;
    struct RevPacket p;
    struct WorldEntity_Projectile* proj;
    struct App_DriveProjectile rows[8];
    int idx;

    printf("SCRIPTEDPROJ_ADD: the projectile exists at once; CHANGE finds it; a second ADD is dropped\n");
    fixture_init(&fx);
    fx.app->zone_base = (struct App_ZoneBase){ .base_x = 16, .base_z = 24, .level = 0 };

    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_SCRIPTEDPROJ_ADD;
    p._scriptedproj_add.pos = (3 << 4) | 5; /* tile 19,29 */
    p._scriptedproj_add.slot = 7;
    p._scriptedproj_add.spotanim = 1500;
    p._scriptedproj_add.target_x = 352 + 30;
    p._scriptedproj_add.target_z = 352 + 31;
    p._scriptedproj_add.start_delay = 10;
    p._scriptedproj_add.end_delay = 70;
    p._scriptedproj_add.curve_h = 100;
    p._scriptedproj_add.curve_a = 101;
    p._scriptedproj_add.curve_t = 102;
    exec(&fx, &p);

    idx = World_ProjectileFindScriptedSlot(fx.root, 7);
    CHECK(idx >= 0, "the slot's projectile is in the world at its packet");
    proj = idx >= 0 ? World_EntityPoolGet(&fx.root->entities.projectile, idx) : NULL;
    CHECK(proj && proj->element_id == -1, "bodiless: no scene element yet");
    CHECK(proj && proj->spotanim_id == 1500, "it knows its graphic");
    CHECK(proj && proj->serial != 0, "it has a spawn serial");
    CHECK(proj && proj->src_x == 19 * 128 + 64 && proj->src_z == 29 * 128 + 64, "from the zone tile");
    CHECK(proj && proj->wire_dst_x == 30 * 128 + 64, "to the target, in the root scene's frame");
    {
        struct World_ProjectileCurves curves;

        CHECK(World_ProjectileCurvesNext(fx.root, 20, WORLD_ENTITY_NIL, &curves) == WORLD_ENTITY_NIL,
            "its curves are not asked for before they load");
    }
    CHECK(proj && RS_Pending_Find(fx.app->pending, App_EffectsProjectileBodyKind(),
                      RS_PendingKey_Projectile(idx, proj->serial)) != NULL,
        "its body is pending, keyed on the row");
    CHECK(fx.app->main_queue.queue->head == NULL, "nothing holds the main queue");
    pump(&fx);
    CHECK(g_started_count >= 1 && g_started[g_started_count - 1] == 1500,
        "the pump started the graphic's load");

    /* F1: the CHANGE right behind it finds it. */
    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_SCRIPTEDPROJ_CHANGE;
    p._scriptedproj_change.slot = 7;
    p._scriptedproj_change.target_x = 352 + 40;
    p._scriptedproj_change.target_z = 352 + 41;
    p._scriptedproj_change.freeze_cycles = -1;
    exec(&fx, &p);
    CHECK(proj && proj->retarget_pending, "F1: CHANGE retargets a projectile still loading");
    CHECK(proj && proj->retarget_dst_x == 40 * 128 + 64, "F1: to the new target");

    /* F2: a second ADD for the slot keeps the first, and is not listed. */
    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_SCRIPTEDPROJ_ADD;
    p._scriptedproj_add.pos = (1 << 4) | 1;
    p._scriptedproj_add.slot = 7;
    p._scriptedproj_add.spotanim = 1501;
    p._scriptedproj_add.target_x = 352 + 5;
    p._scriptedproj_add.target_z = 352 + 5;
    p._scriptedproj_add.end_delay = 40;
    exec(&fx, &p);
    CHECK(count_active(&fx.root->entities.projectile) == 1, "F2: one projectile for the slot");
    CHECK(World_ProjectileFindScriptedSlot(fx.root, 7) == idx, "F2: the first one");
    CHECK(RS_Pending_Count(fx.app->pending, App_EffectsProjectileBodyKind()) == 1,
        "F2: one body pending");
    CHECK(App_DriveEffectProjectiles(fx.app, rows, 8) == 1, "F2: the dropped ADD is not listed");
    CHECK(rows[0].spotanim == 1500 && rows[0].src_x == 352 + 19 && rows[0].src_z == 352 + 29,
        "the log's row is the first ADD, in absolute tiles");
    CHECK(rows[0].dst_x == 352 + 30 && rows[0].start_delay == 10 && rows[0].end_delay == 70,
        "with its destination and both delays");

    /* The body fails: the projectile flies on unseen, its task is gone. */
    Assets_Finished(fx.app->assets, AssetKey_Make(ASSET_KIND_SPOTANIM, 1500, 0), false);
    pump(&fx);
    CHECK(World_ProjectileFindScriptedSlot(fx.root, 7) == idx, "a failed body leaves the flight");
    CHECK(proj && proj->element_id == -1, "unseen");
    CHECK(RS_Pending_Count(fx.app->pending, App_EffectsProjectileBodyKind()) == 0,
        "and its task ended");
    fixture_free(&fx);
    g_started_count = 0;
    printf("PASS\n");
}

static void
test_projanim_and_map_anim_exist_at_once(void)
{
    struct Fixture fx;
    struct RevPacket p;
    struct App_DriveMapAnim anims[8];
    struct App_DriveProjectile shots[8];
    int idx;

    printf("MAP_PROJANIM and MAP_ANIM: rows at once; a map graphic's failed body takes its row\n");
    fixture_init(&fx);
    fx.app->zone_base = (struct App_ZoneBase){ .base_x = 40, .base_z = 48, .level = 0 };

    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_MAP_PROJANIM;
    p._map_projanim.pos = (2 << 4) | 3; /* 42,51 */
    p._map_projanim.dx_offset = 4;
    p._map_projanim.dz_offset = -1;
    p._map_projanim.spotanim = 91;
    p._map_projanim.start_delay = 31;
    p._map_projanim.end_delay = 60;
    p._map_projanim.target = 12;
    exec(&fx, &p);
    CHECK(count_active(&fx.root->entities.projectile) == 1, "the projectile is in the world");
    idx = World_EntityPoolHead(&fx.root->entities.projectile);
    {
        struct WorldEntity_Projectile const* proj =
            World_EntityPoolGet(&fx.root->entities.projectile, idx);
        CHECK(proj->element_id == -1 && proj->spotanim_id == 91, "bodiless, its graphic known");
        CHECK(proj->t1 == 31 && proj->t2 == 60 && proj->cycle == 0, "its flight counts from now");
        CHECK(proj->wire_dst_x == 46 * 128 + 64 && proj->wire_dst_z == 50 * 128 + 64, "aimed");
    }
    CHECK(App_DriveEffectProjectiles(fx.app, shots, 8) == 1, "listed");
    CHECK(shots[0].src_x == 352 + 42 && shots[0].dst_x == 352 + 46 && shots[0].target == 12,
        "as the packet said it");

    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_MAP_ANIM;
    p._map_anim.pos = (1 << 4) | 2; /* 41,50 */
    p._map_anim.id = 92;
    p._map_anim.delay = 25;
    exec(&fx, &p);
    CHECK(count_active(&fx.root->entities.spotanim) == 1, "the map graphic is in the world");
    {
        int s_idx = World_EntityPoolHead(&fx.root->entities.spotanim);
        struct WorldEntity_Spotanim const* s = World_EntityPoolGet(&fx.root->entities.spotanim, s_idx);
        CHECK(s->element_id == -1 && s->spotanim_id == 92, "bodiless, its graphic known");
        CHECK(s->idle_cycles == 25 && !s->active, "its delay counts from now");
        CHECK(s->lifetime == WORLD_SPOTANIM_LIFETIME_PENDING, "its lifetime is the body's to say");
        CHECK(RS_Pending_Find(fx.app->pending, App_EffectsMapAnimBodyKind(),
                  RS_PendingKey_Id(s_idx, s->serial)) != NULL,
            "its body is pending, keyed on the row");
    }
    CHECK(App_DriveEffectMapAnims(fx.app, anims, 8) == 1, "listed");
    CHECK(anims[0].x == 352 + 41 && anims[0].z == 352 + 50 && anims[0].spotanim == 92,
        "in absolute tiles");

    /* A failed graphic would never draw nor expire: its row goes. The
     * projectile's flies on. */
    pump(&fx);
    Assets_Finished(fx.app->assets, AssetKey_Make(ASSET_KIND_SPOTANIM, 92, 0), false);
    Assets_Finished(fx.app->assets, AssetKey_Make(ASSET_KIND_SPOTANIM, 91, 0), false);
    pump(&fx);
    CHECK(count_active(&fx.root->entities.spotanim) == 0, "a failed map graphic is removed");
    CHECK(count_active(&fx.root->entities.projectile) == 1, "a failed projectile flies on");
    CHECK(RS_Pending_Listed(fx.app->pending) == 0, "both ended");

    /* A logout cancels a pending graphic: it takes its row with it. */
    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_MAP_ANIM;
    p._map_anim.pos = (1 << 4) | 2;
    p._map_anim.id = 93;
    exec(&fx, &p);
    CHECK(count_active(&fx.root->entities.spotanim) == 1, "a second graphic");
    CHECK(RS_Pending_Cancel(fx.app->pending, RS_PendingScope_All()) == 1, "cancelled");
    pump(&fx);
    CHECK(count_active(&fx.root->entities.spotanim) == 0, "a cancelled graphic is removed");
    fixture_free(&fx);
    g_started_count = 0;
    printf("PASS\n");
}

static void
test_deck_map_anim_uses_the_deck(void)
{
    struct Fixture fx;
    struct RevPacket p;
    struct App_DriveMapAnim anims[8];

    printf("F3: a deck's MAP_ANIM is bounded by and lands in the deck's world\n");
    fixture_init(&fx);
    WorldviewRegistry_SetActive(&fx.app->worldviews, 3);

    /* Tile 20,20 is in the root scene but not on a 16-tile deck. */
    fx.app->zone_base = (struct App_ZoneBase){ .base_x = 16, .base_z = 16, .level = 0 };
    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_MAP_ANIM;
    p._map_anim.pos = (4 << 4) | 4;
    p._map_anim.id = 92;
    exec(&fx, &p);
    CHECK(count_active(&fx.deck->entities.spotanim) == 0, "F3: off the deck: dropped");
    CHECK(count_active(&fx.root->entities.spotanim) == 0, "F3: and not put in the root");

    fx.app->zone_base = (struct App_ZoneBase){ .base_x = 0, .base_z = 8, .level = 0 };
    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_MAP_ANIM;
    p._map_anim.pos = (5 << 4) | 1; /* 5,9 */
    p._map_anim.id = 92;
    exec(&fx, &p);
    CHECK(count_active(&fx.deck->entities.spotanim) == 1, "F3: on the deck: the deck's row");
    CHECK(count_active(&fx.root->entities.spotanim) == 0, "F3: none in the root");
    CHECK(App_DriveEffectMapAnims(fx.app, anims, 8) == 1, "listed");
    CHECK(anims[0].x == fx.deck->_base_tile_x + 5 && anims[0].z == fx.deck->_base_tile_z + 9,
        "F3: in the deck's frame, not the root's");
    WorldviewRegistry_SetActive(&fx.app->worldviews, WORLDVIEW_ROOT);
    (void)RS_Pending_Cancel(fx.app->pending, RS_PendingScope_All());
    pump(&fx);
    fixture_free(&fx);
    g_started_count = 0;
    printf("PASS\n");
}

/* A spotanim whose type, model and sequence are here -- what
 * app_entity_spotanim_resident calls resident (a sequence with a frame). */
static void
add_resident_spotanim(
    struct Fixture* fx,
    int spotanim_id,
    int model_id)
{
    struct ToriRS_Spotanimtype* spot = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*spot));
    struct ToriRS_Model* m = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*m));
    struct ToriDraw_Animation* anim = calloc(1, sizeof(*anim));

    assert(spot);
    assert(m);
    assert(anim);
    /* One frame of an empty transform: enough to count as loaded. */
    anim->frame_count = 1;
    anim->base = calloc(1, sizeof(*anim->base));
    anim->frames = calloc(1, sizeof(*anim->frames));
    assert(anim->base);
    assert(anim->frames);
    ToriDraw_SceneAnimationAdd(fx->app->scene, 700 + spotanim_id, anim);
    spot->id = spotanim_id;
    spot->model = model_id;
    spot->seq = 700 + spotanim_id;
    spot->resizeh = spot->resizev = 128;
    CacheProvider_SpotanimtypeAdd(fx->app->provider, spotanim_id, spot);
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
    CacheProvider_ModelAdd(fx->app->provider, model_id, m);
}

/* A cannon's shot: the packet is the deck's, its source a tile of the deck's
 * staging square and its target a tile of the sea. It flies in the root world
 * with the boat's place for its start; a shot of the root's at the deck ends on
 * it; and a map graphic's element is in the deck's pool, with its record. */
static void
test_deck_shots_fly_in_the_root(void)
{
    struct Fixture fx;
    struct RevPacket p;
    struct WorldEntity_Projectile const* proj;
    struct App_DriveProjectile shots[8];
    struct WevConfig cfg;

    printf("a deck's MAP_PROJANIM flies in the root world, its end on the deck where the boat is\n");
    fixture_init(&fx);
    World_ResetScene(fx.deck, 801, 801, 16);
    World_SetLoadComplete(fx.deck, true);
    WevConfig_Init(&cfg, 1);
    Wevs_Init(&fx.app->wevs);
    /* The 8x8 deck's middle over the corner of root tile 50,50. */
    Wevs_Spawn(&fx.app->wevs, 3, WORLDVIEW_ROOT, &cfg, 1, (352 + 50) * 128, (352 + 50) * 128, 0, 0, 0);
    fx.app->world_set =
        (struct WorldSet){ .root = fx.root, .views = &fx.app->worldviews, .wevs = &fx.app->wevs };
    World_SetWorldSet(fx.root, &fx.app->world_set);
    add_resident_spotanim(&fx, 95, 81);

    WorldviewRegistry_SetActive(&fx.app->worldviews, 3);
    fx.app->zone_base = (struct App_ZoneBase){ .base_x = 0, .base_z = 0, .level = 1 };
    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_MAP_PROJANIM;
    p._map_projanim.pos = (5 << 4) | 4;
    p._map_projanim.dst_abs = 1;
    p._map_projanim.dst_abs_x = 352 + 60;
    p._map_projanim.dst_abs_z = 352 + 50;
    p._map_projanim.spotanim = 95;
    p._map_projanim.end_delay = 66;
    exec(&fx, &p);
    CHECK(count_active(&fx.deck->entities.projectile) == 0, "none in the deck's world");
    CHECK(count_active(&fx.root->entities.projectile) == 1, "one in the root's");
    proj = World_EntityPoolGet(
        &fx.root->entities.projectile, World_EntityPoolHead(&fx.root->entities.projectile));
    CHECK(proj->element_id >= 0 && proj->level == 1, "with its body, on the packet's plane");
    CHECK(proj->src_x == 51 * 128 + 64 && proj->src_z == 50 * 128 + 64, "from where the boat has the tile");
    CHECK(proj->dst_x == 60 * 128 + 64 && proj->dst_z == 50 * 128 + 64, "to the sea tile");
    CHECK(App_DriveEffectProjectiles(fx.app, shots, 8) == 1 && shots[0].src_x == 6405 &&
              shots[0].dst_x == 352 + 60,
        "listed as the packet said it");

    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_MAP_ANIM;
    p._map_anim.pos = (5 << 4) | 4;
    p._map_anim.id = 95;
    exec(&fx, &p);
    CHECK(count_active(&fx.deck->entities.spotanim) == 1, "the muzzle's graphic is the deck's");
    {
        struct WorldEntity_Spotanim const* s = World_EntityPoolGet(
            &fx.deck->entities.spotanim, World_EntityPoolHead(&fx.deck->entities.spotanim));

        CHECK(s->element_id >= 0 && ToriDraw_SceneElementGet(fx.app->scene, s->element_id)->pool ==
                                        TORIDRAW_SCENE_POOL_DYNAMIC_VIEW(3),
            "and so is its element");
    }

    /* From the sea at the deck. */
    WorldviewRegistry_SetActive(&fx.app->worldviews, WORLDVIEW_ROOT);
    World_ClearProjectilesAndSpotanims(fx.root);
    fx.app->zone_base = (struct App_ZoneBase){ .base_x = 40, .base_z = 48, .level = 0 };
    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_MAP_PROJANIM;
    p._map_projanim.pos = (2 << 4) | 3;
    p._map_projanim.dst_abs = 1;
    p._map_projanim.dst_abs_level = 1;
    p._map_projanim.dst_abs_x = 6402;
    p._map_projanim.dst_abs_z = 6404;
    p._map_projanim.spotanim = 95;
    p._map_projanim.end_delay = 66;
    exec(&fx, &p);
    proj = World_EntityPoolGet(
        &fx.root->entities.projectile, World_EntityPoolHead(&fx.root->entities.projectile));
    CHECK(proj->src_x == 42 * 128 + 64 && proj->dst_x == 48 * 128 + 64 && proj->dst_z == 50 * 128 + 64,
        "a shot at a deck's tile ends where the boat has it");
    CHECK(RS_Pending_Listed(fx.app->pending) == 0, "all resident");
    World_ClearProjectilesAndSpotanims(fx.root);
    World_ClearProjectilesAndSpotanims(fx.deck);
    World_EventsClear(fx.root);
    World_EventsClear(fx.deck);
    fixture_free(&fx);
    g_started_count = 0;
    printf("PASS\n");
}

/* A deck's scene is rebuilt while a MAP_ANIM's body loads. A deck rebuild
 * keeps its world's spotanim rows (only the root's shift clears them,
 * App_WorldRebuildShift), and a bodiless row's lifetime is not known
 * (WORLD_SPOTANIM_LIFETIME_PENDING): the task that drops it must take the row,
 * or the graphic -- which will never draw -- stays listed for the session. */
static void
test_deck_map_anim_dropped_by_a_rebuild_takes_its_row(void)
{
    struct Fixture fx;
    struct RevPacket p;

    printf("a deck MAP_ANIM whose scene is rebuilt before its body lands takes its row\n");
    fixture_init(&fx);
    WorldviewRegistry_SetActive(&fx.app->worldviews, 3);
    fx.app->zone_base = (struct App_ZoneBase){ .base_x = 0, .base_z = 8, .level = 0 };
    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_MAP_ANIM;
    p._map_anim.pos = (5 << 4) | 1;
    p._map_anim.id = 93;
    exec(&fx, &p);
    CHECK(count_active(&fx.deck->entities.spotanim) == 1, "the deck's row");
    pump(&fx);

    /* REBUILD_WORLDENTITY rebuilt the deck in place: a new scene serial, the
     * same world. */
    World_SetLoadComplete(fx.deck, false);
    World_SetLoadComplete(fx.deck, true);
    Assets_Finished(fx.app->assets, AssetKey_Make(ASSET_KIND_SPOTANIM, 93, 0), true);
    pump(&fx);
    CHECK(RS_Pending_Count(fx.app->pending, App_EffectsMapAnimBodyKind()) == 0, "the body task ended");
    CHECK(count_active(&fx.deck->entities.spotanim) == 0,
        "the bodiless row outlived the task that would have dressed it: it never draws, never ends, and is cycled every frame");
    WorldviewRegistry_SetActive(&fx.app->worldviews, WORLDVIEW_ROOT);
    fixture_free(&fx);
    g_started_count = 0;
    printf("PASS\n");
}

static void
test_projanim_specific_held_for_the_new_scene(void)
{
    struct Fixture fx;
    struct RevPacket p;
    struct WorldEntity_Projectile const* proj;

    printf("F3: a PROJANIM_SPECIFIC held through a rebuild lands in the scene it was sent for\n");
    fixture_init(&fx);

    /* A REBUILD to zone 60,60 was accepted; the root world still holds the
     * old scene (base 352) and is being rebuilt. */
    RS_RebuildRegion_SetCentre(&fx.app->rebuild_region, 60, 60);
    World_SetLoadComplete(fx.root, false);
    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_PROJANIM_SPECIFIC;
    p._projanim_specific.x = 432 + 10;
    p._projanim_specific.z = 432 + 12;
    p._projanim_specific.dst_x = 432 + 14;
    p._projanim_specific.dst_z = 432 + 12;
    p._projanim_specific.spotanim = 91;
    p._projanim_specific.end_delay = 50;
    exec(&fx, &p);
    CHECK(App_ZonePacketsHeld(fx.app, WORLDVIEW_ROOT), "held while the scene builds");
    CHECK(count_active(&fx.root->entities.projectile) == 0, "nothing in the old scene");

    World_ResetScene(fx.root, 60, 60, 104);
    World_SetLoadComplete(fx.root, true);
    /* The held packet is a continuation waiting for its view to be built
     * (app/app_tasks_locs.c); the pump applies it. */
    pump(&fx);
    CHECK(count_active(&fx.root->entities.projectile) == 1, "applied once the scene is built");
    proj = World_EntityPoolGet(&fx.root->entities.projectile, World_EntityPoolHead(&fx.root->entities.projectile));
    CHECK(proj->src_x == 10 * 128 + 64 && proj->src_z == 12 * 128 + 64,
        "F3: from the tile in the new scene, not one measured against the old");
    CHECK(proj->wire_dst_x == 14 * 128 + 64, "F3: to the new scene's tile");
    (void)RS_Pending_Cancel(fx.app->pending, RS_PendingScope_All());
    pump(&fx);
    fixture_free(&fx);
    g_started_count = 0;
    printf("PASS\n");
}

/* The same for a ground stack: OBJ_ADD_SPECIFIC's absolute tile is measured
 * against the accepted REBUILD's base, not the old scene still in app->world
 * (it was, so a stack sent mid-rebuild was placed one scene off, or refused
 * as outside it). */
static void
test_obj_specific_held_for_the_new_scene(void)
{
    struct Fixture fx;
    struct RevPacket p;

    printf("F3: an OBJ_ADD_SPECIFIC sent during a rebuild is measured against the new scene\n");
    fixture_init(&fx);
    RS_RebuildRegion_SetCentre(&fx.app->rebuild_region, 60, 60);
    World_SetLoadComplete(fx.root, false);
    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_OBJ_ADD_SPECIFIC;
    /* Tile 100 of the new scene (base 432); 180 of the old (base 352), which
     * is past its edge. */
    p._obj_specific.x = 432 + 100;
    p._obj_specific.z = 432 + 12;
    p._obj_specific.obj_id = 995;
    p._obj_specific.count = 1;
    exec(&fx, &p);
    CHECK(App_ZonePacketsHeld(fx.app, WORLDVIEW_ROOT),
        "F3: held for the new scene, not refused as outside the old one");
    (void)RS_Pending_Cancel(fx.app->pending, RS_PendingScope_All());
    pump(&fx);
    CHECK(!App_ZonePacketsHeld(fx.app, WORLDVIEW_ROOT), "a cancel ends it");
    fixture_free(&fx);
    g_started_count = 0;
    printf("PASS\n");
}

/* A map graphic or a projectile whose spotanim is resident at its packet has
 * its body put on by the packet, with no task and no load: a task would put
 * it on only in the later-queue pass, after the frame is drawn. */
static void
test_resident_bodies_are_put_on_at_the_packet(void)
{
    struct Fixture fx;
    struct RevPacket p;

    printf("MAP_ANIM and MAP_PROJANIM whose spotanim is resident: dressed at the packet, no task\n");
    fixture_init(&fx);
    fx.app->zone_base = (struct App_ZoneBase){ .base_x = 40, .base_z = 48, .level = 0 };
    add_resident_spotanim(&fx, 95, 81);

    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_MAP_ANIM;
    p._map_anim.pos = (1 << 4) | 2;
    p._map_anim.id = 95;
    exec(&fx, &p);
    CHECK(count_active(&fx.root->entities.spotanim) == 1, "the map graphic is in the world");
    {
        int s_idx = World_EntityPoolHead(&fx.root->entities.spotanim);
        struct WorldEntity_Spotanim const* s = World_EntityPoolGet(&fx.root->entities.spotanim, s_idx);
        CHECK(s->element_id >= 0, "with its body already");
        CHECK(s->lifetime != WORLD_SPOTANIM_LIFETIME_PENDING, "and its lifetime said");
        CHECK(RS_Pending_Find(fx.app->pending, App_EffectsMapAnimBodyKind(),
                  RS_PendingKey_Id(s_idx, s->serial)) == NULL,
            "no body pending for it");
    }

    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_MAP_PROJANIM;
    p._map_projanim.pos = (2 << 4) | 3;
    p._map_projanim.dx_offset = 4;
    p._map_projanim.spotanim = 95;
    p._map_projanim.start_delay = 31;
    p._map_projanim.end_delay = 60;
    exec(&fx, &p);
    CHECK(count_active(&fx.root->entities.projectile) == 1, "the projectile is in the world");
    {
        struct WorldEntity_Projectile const* proj = World_EntityPoolGet(
            &fx.root->entities.projectile, World_EntityPoolHead(&fx.root->entities.projectile));
        CHECK(proj->element_id >= 0, "with its body already");
    }
    /* A graphic with no sequence -- a cannonball, a thrown rock -- is its model:
     * resident with it, and shown. */
    add_resident_spotanim(&fx, 97, 82);
    CacheProvider_SpotanimtypeGet(fx.app->provider, 97)->seq = -1;
    World_ClearProjectilesAndSpotanims(fx.root);
    World_EventsClear(fx.root);
    p._map_projanim.spotanim = 97;
    exec(&fx, &p);
    {
        struct WorldEntity_Projectile const* proj = World_EntityPoolGet(
            &fx.root->entities.projectile, World_EntityPoolHead(&fx.root->entities.projectile));
        CHECK(proj->element_id >= 0, "one that does not animate has its body too");
    }
    CHECK(RS_Pending_Listed(fx.app->pending) == 0, "none was made for either");
    CHECK(g_started_count == 0, "and nothing was loaded");

    /* Not resident: a task, as before. */
    memset(&p, 0, sizeof(p));
    p.packet_type = PKT_NAME_MAP_ANIM;
    p._map_anim.pos = (1 << 4) | 2;
    p._map_anim.id = 96;
    exec(&fx, &p);
    CHECK(RS_Pending_Listed(fx.app->pending) > 0, "a missing graphic still gets one");
    CHECK(RS_Pending_Cancel(fx.app->pending, RS_PendingScope_All()) == 1, "cancelled");
    pump(&fx);
    fixture_free(&fx);
    g_started_count = 0;
    printf("PASS\n");
}

int
main(void)
{
    /* A boat's deck is placed with them. */
    ToriDraw_InitSinTable();
    ToriDraw_InitCosTable();
    test_scripted_projectile_exists_at_its_add();
    test_projanim_and_map_anim_exist_at_once();
    test_resident_bodies_are_put_on_at_the_packet();
    test_deck_map_anim_uses_the_deck();
    test_deck_shots_fly_in_the_root();
    test_deck_map_anim_dropped_by_a_rebuild_takes_its_row();
    test_projanim_specific_held_for_the_new_scene();
    test_obj_specific_held_for_the_new_scene();
    if( g_failures )
    {
        printf("app_tasks_effects_test: %d check(s) FAILED\n", g_failures);
        return 1;
    }
    printf("app_tasks_effects_test: all cases passed\n");
    return 0;
}

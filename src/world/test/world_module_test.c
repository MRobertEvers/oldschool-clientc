/*
 * The world module on its own: every source under src/world linked with only
 * what the module may use (the memory groups, the feature table, toridraw's
 * trig tables) and nothing of the App, the builder, the painter or a scene.
 * `make -C src test-world-module`; check-world-deps runs it, so a call out of
 * the module fails to link here even when no header names it.
 *
 * What it walks is the module's data-in / events-out surface -- the places
 * that used to be callbacks into the App:
 *
 *   - seq facts as table rows: timing, the priority gate, frame sounds
 *     reported only for a frame that has one, SeqWanted only for a seq with
 *     no row;
 *   - a spotanim asked about, answered, played and retired;
 *   - a scripted projectile's curve answered from a table;
 *   - a hull's height read off its parent view's World (Wevs_Frame), and an
 *     aboard actor pushed into the root frame (WorldSet_ActorRootFrame);
 *   - the scene wire read leaving the writer's element ids and the area
 *     sounds' ids for the reader;
 *   - the scenery journal.
 */
#include "features/features.h"
#include "graphics/shared_tables.h"
#include "world/map/heightmap.h"
#include "world/wev.h"
#include "world/world.h"
#include "world/world_set.h"
#include "world/world_wire.h"
#include "world/worldview.h"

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
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, what);                                  \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

static struct World*
make_world(void)
{
    struct World* world = World_New();

    World_ResetScene(world, 50, 50, 104);
    World_SetLoadComplete(world, true);
    World_SetFeatures(world, ToriRS_Features_OSRS());
    return world;
}

static void
flat_terrain(struct World* world, int height)
{
    for( int level = 0; level < WORLD_MAP_TERRAIN_LEVELS; level++ )
        for( int z = 0; z <= world->_scene_size; z++ )
            for( int x = 0; x <= world->_scene_size; x++ )
                heightmap_set(world->heightmap, x, z, level, height);
}

static struct WorldEntityFacet_IdleAnimations
idle(void)
{
    struct WorldEntityFacet_IdleAnimations a;

    memset(&a, 0xff, sizeof(a)); /* every track -1 */
    a.readyanim = 100;
    return a;
}

static int
count_events(struct World const* world, enum WorldEventKind kind, int seq_id)
{
    int n = 0;

    for( int i = 0; i < world->event_count; i++ )
        if( world->events[i].kind == kind && world->events[i].seq_id == seq_id )
            n++;
    return n;
}

static void
test_seq_rows_and_events(void)
{
    struct World* world = make_world();
    int const delays[4] = { 2, 2, 2, 2 };
    int const sounds[1] = { 2 };
    struct World_SeqInfo info = {
        .frame_count = 4, .frame_delays = delays, .max_loops = 1, .priority = 5,
        .duplicate_behavior = -1, .preanim_move = -1, .postanim_move = -1,
        .sound_frames = sounds, .sound_frame_count = 1,
    };
    int ni;
    struct WorldEntity_NPC* npc;

    World_SeqTableAttach(world);
    World_SeqTableSet(world, 900, &info);
    World_SetFrameSoundEvents(world, true);
    World_SetSeqWantEvents(world, true);
    ni = World_NpcSpawn(world, 7, 1234, 0, 20, 20, 1, idle());
    npc = World_EntityPoolGet(&world->entities.npc, ni);

    World_NpcSetPrimaryAnimation(world, ni, 900, 0);
    CHECK(npc->animation.primary.anim_id == 900, "a seq with a row takes the track");
    CHECK(count_events(world, WorldEventKind_SeqWanted, 900) == 0, "a seq with a row is not wanted");
    World_EventsClear(world);
    for( int c = 0; c < 12; c++ )
        World_Cycle(world, 1);
    CHECK(count_events(world, WorldEventKind_AnimFrameSound, 900) == 1,
          "one frame sound: frame 2 has one, frames 1 and 3 do not");
    CHECK(npc->animation.primary.anim_id == (int32_t)-1, "one loop of four 2-cycle frames, then done");
    World_EventsClear(world);

    World_NpcSetPrimaryAnimation(world, ni, 900, 0);
    World_NpcSetPrimaryAnimation(world, ni, 901, 0);
    CHECK(count_events(world, WorldEventKind_SeqWanted, 901) == 1, "a seq with no row is wanted once");
    CHECK(npc->animation.primary.anim_id == 900 && npc->animation.pending_set &&
              npc->animation.pending_anim_id == 901,
          "and, over a playing seq, parked until its row lands (priority -1)");
    World_EventsClear(world);
    World_Free(world);
}

static void
test_spotanim_answered(void)
{
    struct World* world = make_world();
    int const delays[2] = { 1, 1 };
    struct World_SeqInfo info = {
        .frame_count = 2, .frame_delays = delays, .max_loops = 1, .priority = 5,
        .duplicate_behavior = -1, .preanim_move = -1, .postanim_move = -1,
    };
    int const* pending;
    int ni;
    struct WorldEntity_NPC* npc;

    World_SeqTableAttach(world);
    World_SeqTableSet(world, 77, &info);
    ni = World_NpcSpawn(world, 7, 1234, 0, 20, 20, 1, idle());
    npc = World_EntityPoolGet(&world->entities.npc, ni);
    World_NpcSetSpotanim(world, ni, 0, 40, 0, 0, false);
    CHECK(World_SeqTableSpotanimPending(world, &pending) == 1 && pending[0] == 40, "the spotanim is asked for");
    World_Cycle(world, 5);
    CHECK(World_EntitySpotanimInSlot(&npc->spotanims, 0)->id == 40, "unanswered, it waits");
    World_SeqTableSetSpotanim(world, 40, 77);
    for( int c = 0; c < 6; c++ )
        World_Cycle(world, 1);
    CHECK(World_EntitySpotanimInSlot(&npc->spotanims, 0)->id == -1, "answered, it plays its seq and ends");
    World_Free(world);
}

static void
test_wev_heights_and_root_frame(void)
{
    struct World* root = make_world();
    struct WorldviewRegistry views;
    struct Wevs wevs;
    struct WevConfig cfg;
    struct WorldSet set;
    struct Wev* boat;
    struct WorldEntityFacet_ViewPlacement aboard;
    int x;
    int z;
    int yaw;

    flat_terrain(root, -300);
    memset(&views, 0, sizeof(views));
    views.views[WORLDVIEW_ROOT].live = true;
    views.views[WORLDVIEW_ROOT].world = root;
    views.views[5].live = true;
    WevConfig_Init(&cfg, 1);
    Wevs_Init(&wevs);
    boat = Wevs_Spawn(&wevs, 5, WORLDVIEW_ROOT, &cfg, 1, (root->_base_tile_x << 7) + 10 * 128,
                      (root->_base_tile_z << 7) + 12 * 128, 0, 0, 0);
    Wevs_Frame(&wevs, 1.0, &views);
    CHECK(boat->y == -300, "the hull floats on its parent view's terrain");

    set = (struct WorldSet){ .root = root, .views = &views, .wevs = &wevs };
    memset(&aboard, 0, sizeof(aboard));
    aboard.view_id = 5;
    x = z = 0;
    CHECK(WorldSet_ActorRootFrame(&set, &aboard, &x, &z, &yaw) == 1, "an actor aboard a live deck is pushed out");
    aboard.view_id = WORLDVIEW_ROOT;
    CHECK(WorldSet_ActorRootFrame(&set, &aboard, &x, &z, &yaw) == 0, "a root actor is not");
    World_Free(root);
}

/* A boat of 16x16 tiles in view 5, its middle over root tile 40,40, staged at
 * absolute tile 6400,6400. */
struct Sea
{
    struct World* root;
    struct World* deck;
    struct WorldviewRegistry views;
    struct Wevs wevs;
    struct WevConfig cfg;
    struct WorldSet set;
    struct Wev* boat;
};

static void
sea_init(struct Sea* sea)
{
    struct Worldview* view = &sea->views.views[5];

    memset(sea, 0, sizeof(*sea));
    sea->root = make_world();
    flat_terrain(sea->root, -300);
    World_SetProjectileTerrainHeights(sea->root, true);
    sea->deck = World_New();
    World_ResetScene(sea->deck, 801, 801, 16);
    World_SetLoadComplete(sea->deck, true);
    WorldviewRegistry_Init(&sea->views);
    sea->views.views[WORLDVIEW_ROOT].live = true;
    sea->views.views[WORLDVIEW_ROOT].world = sea->root;
    view->live = true;
    view->world = sea->deck;
    view->base_x = view->base_z = 6400;
    view->size_x_tiles = view->size_z_tiles = 16;
    WevConfig_Init(&sea->cfg, 1);
    Wevs_Init(&sea->wevs);
    sea->boat = Wevs_Spawn(&sea->wevs, 5, WORLDVIEW_ROOT, &sea->cfg, 1,
        (sea->root->_base_tile_x + 40) * 128, (sea->root->_base_tile_z + 40) * 128, 0, 0, 0);
    sea->set = (struct WorldSet){ .root = sea->root, .views = &sea->views, .wevs = &sea->wevs };
    World_SetWorldSet(sea->root, &sea->set);
}

static void
sea_free(struct Sea* sea)
{
    World_Free(sea->deck);
    World_Free(sea->root);
}

/* A shot of the root's from and to tile 60,40, in the air over cycles 5..25, both
 * ends 100 above the ground. */
static struct WorldEntity_Projectile*
sea_shot(struct Sea* sea, int* idx)
{
    *idx = World_ProjectileSpawn(sea->root, -1, 1, 0, 60 * 128 + 64, 40 * 128 + 64, 60 * 128 + 64,
        40 * 128 + 64, -300 - 100, 100, 100, 5, 25, 10, 0, WORLD_PROJECTILE_TARGET_NONE,
        WORLD_PROJECTILE_TARGET_NONE);
    return World_EntityPoolGet(&sea->root->entities.projectile, *idx);
}

/* A shot between a deck and the sea flies in the root world, with its deck end
 * where the deck has carried it (deob Statics.method8271). */
static void
test_projectile_ends_on_a_deck(void)
{
    struct Sea sea;
    struct WorldEntity_Projectile* p;
    int idx;

    /* From the deck's tile 12,8 (4 tiles east of its middle) to the sea. The
     * boat sails 2 tiles north before the launch. */
    sea_init(&sea);
    p = sea_shot(&sea, &idx);
    World_ProjectileSourceAboard(sea.root, idx, 6412, 6408);
    CHECK(p->src_x == 44 * 128 + 64 && p->src_z == 40 * 128 + 64, "a deck tile is where the deck has it");
    CHECK(p->h1 == -400, "its height is measured from the ground under the hull");
    sea.boat->z += 2 * 128;
    World_Cycle(sea.root, 5);
    CHECK(p->launched && p->src_z == 42 * 128 + 64, "it leaves from where the deck is at the launch");
    CHECK(p->x > 44 * 128 && p->x < 60 * 128, "and flies in the root's frame");
    sea.boat->z += 2 * 128;
    World_Cycle(sea.root, 1);
    CHECK(p->src_z == 42 * 128 + 64, "the start is read once");
    for( int c = 0; c < 19; c++ )
        World_Cycle(sea.root, 1);
    CHECK((int)p->x >= 60 * 128 + 63 && (int)p->x <= 60 * 128 + 65, "it lands on the sea tile");
    World_Cycle(sea.root, 1);
    CHECK(World_EntityPoolIsActive(&sea.root->entities.projectile, idx) == 0, "and ends");
    sea_free(&sea);

    /* At the deck, from the sea: a quarter turn in the air carries the tile
     * round, and the water under the hull rises. */
    sea_init(&sea);
    p = sea_shot(&sea, &idx);
    World_ProjectileTargetAboard(sea.root, idx, 6412, 6408);
    CHECK(p->dst_x == 44 * 128 + 64 && p->dst_z == 40 * 128 + 64, "aimed at the deck's tile");
    World_Cycle(sea.root, 10);
    sea.boat->angle = 512;
    flat_terrain(sea.root, -340);
    World_Cycle(sea.root, 1);
    CHECK(p->dst_x > 40 * 128 - 65 && p->dst_x < 40 * 128 + 65, "the aim turns with the boat");
    CHECK(p->dst_z < 37 * 128 || p->dst_z > 43 * 128, "to the side the turn put it on");
    CHECK(World_ProjectileTargetY(sea.root, p) == -440, "at the height of the ground under the hull");
    /* The boat leaves with the shot in the air. */
    {
        int const x = p->dst_x;
        int const z = p->dst_z;

        Wevs_Despawn(&sea.wevs, 5);
        sea.views.views[5].live = false;
        for( int c = 0; c < 14; c++ )
            World_Cycle(sea.root, 1);
        CHECK(p->dst_x == x && p->dst_z == z, "a boat that has left: the aim stands where it was");
        CHECK((int)p->x >= x - 1 && (int)p->x <= x + 1, "and the shot lands there");
        World_Cycle(sea.root, 1);
        CHECK(World_EntityPoolIsActive(&sea.root->entities.projectile, idx) == 0, "and ends");
    }
    sea_free(&sea);

    /* A scripted one, sent on to the deck in the air. */
    sea_init(&sea);
    p = sea_shot(&sea, &idx);
    World_ProjectileMakeScripted(sea.root, idx, 1, 2, 3, 0, 0, 0, 0, 7);
    World_Cycle(sea.root, 6);
    World_ProjectileScriptedRetarget(sea.root, idx, 0, 0, 1, 0, 0, 50, WORLD_PROJECTILE_TARGET_NONE);
    World_ProjectileRetargetAboard(sea.root, idx, 6412, 6408);
    World_Cycle(sea.root, 1);
    sea.boat->x += 128;
    World_Cycle(sea.root, 1);
    CHECK(p->dst_x == 45 * 128 + 64 && p->dst_z == 40 * 128 + 64, "a new target on a deck moves with it");
    CHECK(World_ProjectileTargetY(sea.root, p) == -350, "at its own height");
    sea_free(&sea);
}

/* An npc aboard is homed at in the root's frame, over the hull's ground; one
 * whose view has gone is not there, and the packet's tile stands. */
static void
test_projectile_homes_on_an_actor_aboard(void)
{
    struct Sea sea;
    struct WorldEntity_NPC* npc;
    struct WorldEntity_Projectile* p;
    int idx;
    int ni;

    sea_init(&sea);
    ni = World_NpcSpawn(sea.root, 7, 1234, 1, 4, 8, 1, idle());
    World_NpcSetServerSlot(sea.root, ni, 11);
    npc = World_EntityPoolGet(&sea.root->entities.npc, ni);
    npc->view_placement.view_id = npc->view_placement.home_view = 5;
    npc->view_placement.x = 4 * 128 + 64;
    npc->view_placement.z = 8 * 128 + 64;
    p = sea_shot(&sea, &idx);
    p->target = 12;
    World_Cycle(sea.root, 6);
    CHECK(p->dst_x == 36 * 128 + 64 && p->dst_z == 40 * 128 + 64, "the npc's place in the root's frame");
    CHECK(World_ProjectileTargetY(sea.root, p) == -400, "over the ground under its hull");
    sea.views.views[5].live = false;
    World_Cycle(sea.root, 1);
    CHECK(p->dst_x == p->wire_dst_x && !p->dst_over_hull, "gone with its boat: the packet's tile");
    sea_free(&sea);
}

/* A deck's map graphics start, run and end by the deck's own pass. */
static void
test_deck_graphics_run(void)
{
    struct Sea sea;
    struct WorldEntity_Spotanim* s;
    int idx;

    sea_init(&sea);
    idx = World_SpotanimSpawn(sea.deck, 40, 1, 4 * 128, 4 * 128, 0, 0, 3, 5);
    s = World_EntityPoolGet(&sea.deck->entities.spotanim, idx);
    World_CycleDeckGraphics(sea.deck, 1, 2);
    CHECK(!s->active, "its delay runs");
    World_CycleDeckGraphics(sea.deck, 1, 1);
    CHECK(s->active && sea.deck->event_count == 1 &&
              sea.deck->events[0].kind == WorldEventKind_SpotanimStarted,
          "it starts, and says so");
    World_EventsClear(sea.deck);
    World_CycleDeckGraphics(sea.deck, 1, 5);
    CHECK(sea.deck->entities.spotanim.active_count == 0, "it ends");
    CHECK(sea.deck->event_count == 1 && sea.deck->events[0].kind == WorldEventKind_EntityRemoved,
          "and its element is given back");
    World_EventsClear(sea.deck);
    World_SpotanimSpawn(sea.deck, 41, 1, 4 * 128, 4 * 128, 0, 0, 3, 5);
    World_CycleDeckGraphics(sea.deck, 2, 1);
    CHECK(sea.deck->entities.spotanim.active_count == 0, "one on a plane the view has left is taken out");
    World_EventsClear(sea.deck);
    sea_free(&sea);
}

static void
test_wire_leaves_the_reader_its_half(void)
{
    struct World* writer = make_world();
    struct World* reader = World_New();
    struct World_AreaSound sound;
    static int const ids[2] = { 11, 12 };
    struct ToriDraw_WireOut out;
    struct ToriDraw_WireIn in;
    struct World_WireReader reading;
    uint8_t* bytes;
    size_t size;
    struct WorldEntity_Scenery* rec;
    uint64_t head;

    head = writer->scenery_journal_head;
    CHECK(World_SceneryRegister(writer, 7, 0x40001234, 900, 4, 5, 0, 1, 1, 10, 0, 0, "Door", NULL, 1) == 7,
          "scenery lands in the caller's slot");
    CHECK(writer->scenery_journal_head == head + 1, "and the journal records it");
    memset(&sound, 0, sizeof(sound));
    sound.loc_id = 900;
    sound.sound_ids = ids;
    sound.sound_id_count = 2;
    World_AddAreaSound(writer, &sound);

    ToriDraw_WireOutCount(&out);
    World_WireScenePut(&out, writer);
    World_WireProvenancePut(&out, writer);
    size = out.at;
    bytes = malloc(size);
    assert(bytes);
    ToriDraw_WireOutInto(&out, bytes, size);
    World_WireScenePut(&out, writer);
    World_WireProvenancePut(&out, writer);
    World_ResetScene(reader, 50, 50, 104);
    ToriDraw_WireIn(&in, bytes, size);
    World_WireReader_Begin(&reading, &in);
    CHECK(in.at == in.size, "the read takes the whole stream");
    World_WireReader_Read(&reading, reader, NULL, World_WireReader_Units(&reading));
    World_WireReader_End(&reading, reader);
    rec = World_EntityPoolGet(&reader->entities.scenery, 7);
    CHECK(rec && rec->element_id == 0x40001234, "the record still names the writer's element");
    CHECK(reader->area_sound_count == 1 && reader->area_sounds[0].sound_ids == NULL &&
              reader->area_sounds[0].sound_id_count == 2 && reader->area_sounds[0].loc_id == 900,
          "an area sound arrives with its loc and count, its ids left for the reader");
    free(bytes);
    World_Free(writer);
    World_Free(reader);
}

int
main(void)
{
    test_seq_rows_and_events();
    test_spotanim_answered();
    ToriDraw_InitSinTable();
    ToriDraw_InitCosTable();
    test_wev_heights_and_root_frame();
    test_projectile_ends_on_a_deck();
    test_projectile_homes_on_an_actor_aboard();
    test_deck_graphics_run();
    test_wire_leaves_the_reader_its_half();
    if( g_failures )
    {
        printf("world_module_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("world_module_test: OK (src/world linked alone)\n");
    return 0;
}

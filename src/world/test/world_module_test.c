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
test_curve_table(void)
{
    struct World_CurveTables tables = { 0 };
    int* values = World_CurveTablesAdd(&tables, 10017);

    for( int p = 0; p <= WORLD_CURVE_PROGRESS_MAX; p++ )
        values[p] = p;
    CHECK(World_CurveTablesHas(&tables, 10017), "the table is there");
    CHECK(World_CurveAt(&tables, 10017, 32768) == 32768, "and answers its progress");
    World_CurveTablesFree(&tables);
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
    test_curve_table();
    test_wev_heights_and_root_frame();
    test_wire_leaves_the_reader_its_half();
    if( g_failures )
    {
        printf("world_module_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("world_module_test: OK (src/world linked alone)\n");
    return 0;
}

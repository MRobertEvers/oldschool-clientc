/*
 * The way to a tile, for the servers of 2004 (world/routes.h): `make -C v4 test-world_alone`. A
 * small map with a wall, a house without a door and a counter; and he stands in it. What is
 * expected was worked out by hand from Client.java, tryMove: the corners alone, the nearest to him
 * last.
 */
#include "engine/world_builder/world_ask.h"
#include "features/features.h"
#include "game/rs_loc_tasks.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "toridraw_alloc.h"
#include "world/combat_areas_2004.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/pending_models.h"
#include "world/routes.h"
#include "world/sequence_timing.h"
#include "world/world.h"

#include <rscache.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

enum
{
    SIZE = 104,
    ME = 1,
    WALL_STRAIGHT = 0
};

static struct GameWorld* g_world;
static struct WorldRoute g_route;

static struct CollisionMap*
map(void)
{
    return g_world->root->collision_maps[0];
}

static void
stand(
    int x,
    int z)
{
    struct WorldEntity_Player* const me = GameWorld_LocalPlayer(g_world);

    me->pathing.route_x[0] = x;
    me->pathing.route_z[0] = z;
}

static bool
goes(struct WorldGoal goal)
{
    return GameWorld_FindRoute(g_world, &goal, &g_route);
}

static bool
ends_at(
    int x,
    int z)
{
    if( g_route.x[0] == x && g_route.z[0] == z )
        return true;
    printf("     it ends at %d,%d\n", g_route.x[0], g_route.z[0]);
    return false;
}

static int
sign(int n)
{
    return n > 0 ? 1 : n < 0 ? -1 : 0;
}

/* From corner to corner, a tile at a time: never through the wall of test_ground. */
static bool
walks_round(
    int x,
    int z)
{
    for( int i = g_route.count - 1; i >= 0; i-- )
        while( x != g_route.x[i] || z != g_route.z[i] )
        {
            int const was = x;

            x += sign(g_route.x[i] - x);
            z += sign(g_route.z[i] - z);
            if( was == 14 && x == 15 && z >= 5 && z <= 15 )
                return false;
        }
    return x == 20 && z == 10;
}

static void
test_ground(void)
{
    stand(10, 10);
    CHECK(goes(GameWorld_MakeGroundGoal(20, 10)));
    CHECK(g_route.count == 1);
    CHECK(ends_at(20, 10));
    CHECK(!g_route.ends_beside);
    printf("ok   straight on: the end alone\n");

    /* A wall on the east side of x = 14, from z = 5 to 15. */
    for( int z = 5; z <= 15; z++ )
        collision_map_add_wall(map(), 14, z, WALL_STRAIGHT, COLL_ANGLE_EAST, 0);
    CHECK(goes(GameWorld_MakeGroundGoal(20, 10)));
    CHECK(g_route.count >= 2);
    CHECK(ends_at(20, 10));
    CHECK(g_route.x[g_route.count - 1] <= 14);
    CHECK(walks_round(10, 10));
    printf("ok   round a wall: %d corners, the first before it\n", g_route.count);
}

static void
test_no_way(void)
{
    /* A house, 3 by 3, that nobody can enter. */
    for( int i = 0; i < 3; i++ )
    {
        collision_map_add_wall(map(), 40 + i, 40, WALL_STRAIGHT, COLL_ANGLE_SOUTH, 0);
        collision_map_add_wall(map(), 40 + i, 42, WALL_STRAIGHT, COLL_ANGLE_NORTH, 0);
        collision_map_add_wall(map(), 40, 40 + i, WALL_STRAIGHT, COLL_ANGLE_WEST, 0);
        collision_map_add_wall(map(), 42, 40 + i, WALL_STRAIGHT, COLL_ANGLE_EAST, 0);
    }
    stand(35, 41);
    CHECK(goes(GameWorld_MakeGroundGoal(40, 41)));
    CHECK(g_route.ends_beside);
    CHECK(ends_at(39, 40));                         /* as near as 39,41, and looked at before it */
    CHECK(!goes(GameWorld_MakeGroundGoal(41, 41))); /* two tiles from where he could stand */
    CHECK(!goes(GameWorld_MakeItemGoal(40, 41, false)));
    CHECK(!goes(GameWorld_MakeGroundGoal(-1, 41)));
    CHECK(!goes(GameWorld_MakeGroundGoal(41, SIZE)));
    printf(
        "ok   where nobody comes: one tile beside it, for ground alone; and nothing off the map\n");
}

static void
test_things(void)
{
    struct WorldEntity_Scenery counter = {
        .shape = RSCACHE_LOC_SHAPE_SCENERY, .size_x = 2, .size_z = 1, .angle = 0
    };
    struct WorldEntity_Scenery door = {
        .shape = WALL_STRAIGHT, .size_x = 1, .size_z = 1, .angle = COLL_ANGLE_WEST
    };

    collision_map_add_loc(map(), 60, 60, 2, 1, COLL_ANGLE_WEST, 0);
    stand(55, 60);
    CHECK(goes(GameWorld_MakeLocGoal(&counter, 60, 60)));
    CHECK(ends_at(59, 60));
    /* From the east he comes to its other end. */
    stand(66, 60);
    CHECK(goes(GameWorld_MakeLocGoal(&counter, 60, 60)));
    CHECK(ends_at(62, 60));
    /* It may be used from the north alone: the bits are of the sides that are shut. */
    counter.force_approach = 0xf & ~1;
    stand(55, 60);
    CHECK(goes(GameWorld_MakeLocGoal(&counter, 60, 60)));
    CHECK(g_route.z[0] == 61);
    /* An item on it cannot be stood on: from beside it. */
    CHECK(!goes(GameWorld_MakeItemGoal(60, 60, false)));
    CHECK(goes(GameWorld_MakeItemGoal(60, 60, true)));
    CHECK(ends_at(59, 60));
    printf(
        "ok   a counter: from its nearest side, or the one that is open; an item on it from "
        "beside\n");

    collision_map_add_wall(map(), 80, 80, WALL_STRAIGHT, COLL_ANGLE_WEST, 0);
    stand(75, 80);
    CHECK(goes(GameWorld_MakeLocGoal(&door, 80, 80)));
    CHECK(ends_at(79, 80));
    stand(85, 80);
    CHECK(goes(GameWorld_MakeLocGoal(&door, 80, 80)));
    CHECK(ends_at(80, 80));
    printf("ok   a door: from the side on which he is\n");
}

static void
test_nobody(void)
{
    g_world->root->load_complete = false;
    CHECK(!goes(GameWorld_MakeGroundGoal(76, 76)));
    g_world->root->load_complete = true;
    CHECK(goes(GameWorld_MakeGroundGoal(76, 76)));
    RS_EntitySync_RemovePlayer(&g_world->sync, g_world->root, ME);
    CHECK(!goes(GameWorld_MakeGroundGoal(76, 76)));
    printf("ok   no map, or nobody there: no way\n");
}

/* A step near the edge of the map, for the map round it is on its way: the local player is set down
 * at its end, anybody else walks there. (class95.method3189) */
static bool
is_set_down(int pid)
{
    struct WorldEntityFacet_IdleAnimations const none = { 0 };
    int const at = World_PlayerSpawn(g_world->root, GameWorld_NewEntityId(g_world), 0, 5, 50, none);

    World_PlayerSetServerPid(g_world->root, at, pid);
    World_PlayerPathJumpCollisionAware(g_world->root, at, NULL, true, 5, 50, WORLD_PATHSTEP_WALK);
    World_PlayerPathJumpCollisionAware(g_world->root, at, NULL, false, 6, 50, WORLD_PATHSTEP_WALK);
    return GameWorld_GetPlayer(g_world, at)->pathing.route_length == 0;
}

static void
test_local_pid(void)
{
    GameWorld_SetLocalPid(g_world, 7);
    CHECK(is_set_down(7));
    CHECK(!is_set_down(8));
    GameWorld_Reset(g_world);
    CHECK(g_world->root->local_pid == GameWorld_LocalPid(g_world));
    printf("ok   v3's World knows who the local player is, from UPDATE_PID on\n");
}

static void
install_empty_map(void)
{
    int const squares[2] = { 50, 50 };
    struct WorldAsk ask = { 0 };
    struct World* const made = World_New();

    WorldAsk_Centre(&ask, 402, 402, SIZE, squares, 1, NULL);
    GameWorld_RequestMap(g_world, &ask);
    World_ResetScene(made, 402, 402, SIZE);
    World_SetLoadComplete(made, true);
    GameWorld_InstallMap(g_world, WORLDVIEW_ROOT, made, NULL, 0);
    World_Free(made);
}

/* In low memory mode the map has the player's level alone. A change on another one is made on no
 * map now, and on the next one that has the place. */
static void
test_change_on_another_level(void)
{
    char const no_ops[5][32] = { 0 };
    struct RS_LocChange door;
    struct RS_LocChange kept;

    install_empty_map();
    CHECK(!GameWorld_TakeCarriedLocChange(g_world, WORLDVIEW_ROOT, &kept));
    RS_LocChange_Fill(&door, 30, 31, 1, 1530, 0, 2, 0x1f, no_ops);
    GameWorld_RecordLocChange(g_world, WORLDVIEW_ROOT, &door, -1);
    CHECK(!GameWorld_FindLoc(g_world, WORLDVIEW_ROOT, 30, 31, 1, 0));
    install_empty_map();
    CHECK(GameWorld_TakeCarriedLocChange(g_world, WORLDVIEW_ROOT, &kept));
    CHECK(kept.x == 30 && kept.z == 31 && kept.level == 1);
    CHECK(kept.loc_id == 1530 && kept.angle == 2);
    CHECK(!GameWorld_TakeCarriedLocChange(g_world, WORLDVIEW_ROOT, &kept));
    printf("ok   a loc changes on a level that is not loaded: it is for the next map\n");
}

static void
test_pending_locs(void)
{
    struct PendingLoc loc = { .is_same_loc = true };

    for( int i = 0; i < 20; i++ )
    {
        loc.view = i % 2;
        loc.entity = 100 + i;
        GameWorld_AddPendingLoc(g_world, &loc);
    }
    /* Another change before the first one's model was there. */
    GameWorld_SetPendingLocEntity(g_world, 103, 200);
    CHECK(GameWorld_GetPendingLoc(g_world, 3)->entity == 200);
    CHECK(!GameWorld_GetPendingLoc(g_world, 3)->is_same_loc);
    CHECK(GameWorld_GetPendingLoc(g_world, 4)->is_same_loc);
    /* The order of the others stays. */
    GameWorld_RemovePendingLoc(g_world, 1);
    CHECK(GameWorld_GetPendingLoc(g_world, 0)->entity == 100);
    CHECK(GameWorld_GetPendingLoc(g_world, 1)->entity == 102);
    CHECK(GameWorld_GetPendingLoc(g_world, 18)->entity == 119);
    CHECK(!GameWorld_GetPendingLoc(g_world, 19));
    while( GameWorld_GetPendingLoc(g_world, 0) )
        GameWorld_RemovePendingLoc(g_world, 0);
}

static void
test_hand_items(void)
{
    enum
    {
        SAWING = 7
    };
    struct WorldEntity_Player* const me =
        (struct WorldEntity_Player*)GameWorld_LocalPlayer(g_world);
    int at = -1;

    CHECK(me);
    /* It waits for its delay: nothing is in the hands yet, and it is watched all the same. */
    me->animation.primary.anim_id = SAWING;
    me->animation.primary.delay = 2;
    GameWorld_WatchHandItems(g_world, ME, SAWING);
    CHECK(!GameWorld_NextHandItemsChange(g_world, &at));
    me->animation.primary.delay = 0;
    at = -1;
    CHECK(GameWorld_NextHandItemsChange(g_world, &at) == me);
    CHECK(!GameWorld_NextHandItemsChange(g_world, &at));
    at = -1;
    CHECK(!GameWorld_NextHandItemsChange(g_world, &at)); /* it goes on */
    me->animation.primary.anim_id = -1;
    at = -1;
    CHECK(GameWorld_NextHandItemsChange(g_world, &at) == me); /* its end is said once */
    CHECK(!GameWorld_NextHandItemsChange(g_world, &at));
    me->animation.primary.anim_id = SAWING;
    at = -1;
    CHECK(!GameWorld_NextHandItemsChange(g_world, &at)); /* and it is watched no more */
    me->animation.primary.anim_id = -1;
    /* One who is not here. */
    GameWorld_WatchHandItems(g_world, ME + 1, SAWING);
    at = -1;
    CHECK(!GameWorld_NextHandItemsChange(g_world, &at));
}

static void
test_sequence_timing(void)
{
    static int const k_delays[] = { 2, 3, 4 };
    struct World_SeqInfo seq = { .frame_count = 3, .frame_step = 2, .frame_delays = k_delays };

    CHECK(SequenceTiming_MeasureDuration(&seq) == 10); /* its first frame is a cycle longer */
    CHECK(SequenceTiming_FindFrame(&seq, 0, false) == 0);
    CHECK(SequenceTiming_FindFrame(&seq, 2, false) == 0);
    CHECK(SequenceTiming_FindFrame(&seq, 3, false) == 1);
    CHECK(SequenceTiming_FindFrame(&seq, 9, false) == 2);
    CHECK(SequenceTiming_FindFrame(&seq, 10, false) == 1); /* the last two go round */
    CHECK(SequenceTiming_FindFrame(&seq, 10, true) == 0);
    seq.frame_step = 0;
    CHECK(SequenceTiming_FindFrame(&seq, 9, false) == 2);
    CHECK(SequenceTiming_FindFrame(&seq, 10, false) == -1);
    seq.frame_delays = NULL; /* by bones: a frame for each cycle */
    CHECK(SequenceTiming_MeasureDuration(&seq) == 3);
    CHECK(SequenceTiming_FindFrame(&seq, 2, false) == 2);
    CHECK(SequenceTiming_FindFrame(&seq, 3, false) == -1);
    CHECK(SequenceTiming_FindFrame(&seq, 4, true) == 1);
}

/* Client.java 245.2, updateWorldLocation. */
static void
test_combat_areas_2004(void)
{
    CHECK(CombatAreas2004_FindAreaAt(3200, 3519).wilderness_level == 0);
    CHECK(CombatAreas2004_FindAreaAt(3200, 3520).wilderness_level == 1);
    CHECK(CombatAreas2004_FindAreaAt(3200, 3528).wilderness_level == 2);
    CHECK(CombatAreas2004_FindAreaAt(3200, 9920).wilderness_level == 1); /* its dungeons */
    CHECK(CombatAreas2004_FindAreaAt(3392, 3520).wilderness_level == 0);
    CHECK(CombatAreas2004_FindAreaAt(3332, 3206).is_arena);
    CHECK(!CombatAreas2004_FindAreaAt(3332, 3206).is_duel_lobby);
    CHECK(!CombatAreas2004_FindAreaAt(3331, 3206).is_arena);
    CHECK(CombatAreas2004_FindAreaAt(3331, 3206).is_duel_lobby);
    CHECK(!CombatAreas2004_FindAreaAt(3331, 3202).is_duel_lobby);
}

static void
test_pending_graphics(void)
{
    struct PendingGraphic pending = { 5, 50, 51 };

    CHECK(!GameWorld_FindPendingGraphic(g_world, 5));
    GameWorld_AddPendingGraphic(g_world, &pending);
    pending = (struct PendingGraphic){ 6, 60, 61 };
    GameWorld_AddPendingGraphic(g_world, &pending);
    CHECK(GameWorld_FindPendingGraphic(g_world, 5)->sequence == 51);
    GameWorld_RemovePendingGraphic(g_world, 5);
    CHECK(!GameWorld_FindPendingGraphic(g_world, 5));
    CHECK(GameWorld_TakePendingGraphic(g_world, &pending) && pending.model == 60);
    CHECK(!GameWorld_TakePendingGraphic(g_world, &pending));
}

int
main(void)
{
    struct WorldEntityFacet_IdleAnimations const none = { 0 };
    int index;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    g_world = GameWorld_New();
    g_world->root->_scene_size = SIZE;
    for( int i = 0; i < COLLISION_LEVELS; i++ )
    {
        if( !g_world->root->collision_maps[i] )
            g_world->root->collision_maps[i] = collision_map_new(ToriMem_Scene(), SIZE, SIZE);
        collision_map_reset(g_world->root->collision_maps[i]);
    }
    g_world->root->load_complete = true;
    GameWorld_SetRules(
        g_world, (struct GameWorldRules){ .nearest_tile_rule = TORIRS_NEAREST_RING3_STEPS });
    g_world->sync.local_pid = ME;
    index = World_PlayerSpawn(g_world->root, 1, 0, 10, 10, none);
    RS_EntitySync_RegisterPlayer(&g_world->sync, ME, 1, index);
    CHECK(GameWorld_LocalPlayer(g_world));
    test_pending_locs();
    test_hand_items();
    test_pending_graphics();
    test_sequence_timing();
    test_combat_areas_2004();
    test_ground();
    test_no_way();
    test_things();
    test_nobody();
    test_local_pid();
    test_change_on_another_level();
    GameWorld_Free(g_world);
    printf("world_alone: PASS\n");
    return 0;
}

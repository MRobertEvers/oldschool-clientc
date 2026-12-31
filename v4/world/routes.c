#include "world/routes.h"

#include "mem/torirs_mem.h"
#include "rscache.h"
#include "world/game_world.h"
#include "world/world.h"

#include <assert.h>

enum
{
    ROUTE_MOST = 4000 /* corners, as many as the client of 2004 had room for */
};

struct WorldGoal
GameWorld_GroundGoal(
    int x,
    int z)
{
    return (struct WorldGoal){ .x = x, .z = z, .is_ground = true };
}

/* The client of 2004 takes an npc of any size for one tile. */
static struct WorldGoal
beside_tile(
    int x,
    int z)
{
    return (struct WorldGoal){
        .x = x,
        .z = z,
        .approach = { .kind = COLL_APPROACH_LEGACY_SHAPE,
                     .loc_width = 1,
                     .loc_length = 1,
                     .mover_size = 1 },
    };
}

struct WorldGoal
GameWorld_ItemGoal(
    int x,
    int z,
    bool beside)
{
    if( beside )
        return beside_tile(x, z);
    return (struct WorldGoal){
        .x = x, .z = z, .approach = { .kind = COLL_APPROACH_EXACT, .mover_size = 1 }
    };
}

struct WorldGoal
GameWorld_LocGoal(
    struct WorldEntity_Scenery const* loc,
    int x,
    int z)
{
    struct WorldGoal goal = {
        .x = x, .z = z, .approach = { .kind = COLL_APPROACH_LEGACY_SHAPE, .mover_size = 1 }
    };

    assert(loc);
    if( loc->shape == RSCACHE_LOC_SHAPE_SCENERY ||
        loc->shape == RSCACHE_LOC_SHAPE_SCENERY_DIAGONAL ||
        loc->shape == RSCACHE_LOC_SHAPE_FLOOR_DECORATION )
    {
        goal.approach.loc_width = loc->size_x;
        goal.approach.loc_length = loc->size_z;
        goal.approach.forceapproach = loc->force_approach;
    }
    else
    {
        goal.approach.loc_angle = loc->angle;
        goal.approach.loc_shape = loc->shape + 1;
    }
    return goal;
}

struct WorldGoal
GameWorld_NpcGoal(struct WorldEntity_NPC const* npc)
{
    assert(npc);
    return beside_tile(npc->pathing.route_x[0], npc->pathing.route_z[0]);
}

struct WorldGoal
GameWorld_PlayerGoal(struct WorldEntity_Player const* player)
{
    assert(player);
    return beside_tile(player->pathing.route_x[0], player->pathing.route_z[0]);
}

static bool
is_on_map(
    struct World const* world,
    int x,
    int z)
{
    return x >= 0 && z >= 0 && x < world->_scene_size && z < world->_scene_size;
}

bool
GameWorld_FindRoute(
    struct GameWorld* w,
    struct WorldGoal const* goal,
    struct WorldRoute* route)
{
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(w);
    struct World* const world = w->root;
    struct CollisionNearestOpts near_ground;
    struct CollisionMap* map;
    int* z;
    int near = 0;
    int count;

    assert(goal);
    assert(route);
    if( !me || me->view_placement.parked || !world->load_complete ||
        !is_on_map(world, goal->x, goal->z) )
        return false;
    assert(me->grid_position.level >= 0);
    assert(me->grid_position.level < COLLISION_LEVELS);
    map = world->collision_maps[me->grid_position.level];
    if( !w->route )
        w->route = ToriMem_Alloc(ToriMem_Scene(), 2 * ROUTE_MOST * sizeof(*w->route));
    assert(w->route);
    z = w->route + ROUTE_MOST;
    collision_nearest_opts_from_model(w->rules.near_ground, &near_ground);
    count = goal->is_ground ? collision_map_try_route(
                                  map,
                                  me->pathing.route_x[0],
                                  me->pathing.route_z[0],
                                  goal->x,
                                  goal->z,
                                  &near_ground,
                                  w->route,
                                  z,
                                  ROUTE_MOST,
                                  &near)
                            : collision_map_try_route_op(
                                  map,
                                  me->pathing.route_x[0],
                                  me->pathing.route_z[0],
                                  goal->x,
                                  goal->z,
                                  &goal->approach,
                                  NULL,
                                  w->route,
                                  z,
                                  ROUTE_MOST,
                                  NULL);
    *route = (struct WorldRoute){ .x = w->route, .z = z, .count = count, .is_near = near != 0 };
    return count > 0;
}

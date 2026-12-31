/*
 * Which players are painted when several stand in the middle of one tile (painter/add_entities.c):
 * `make -C v4 test-painter`. One of them is: the local player if they are there, else the first in
 * World's order. What a whole picture looks like is picture_test.c's.
 */
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "painter/painter_internal.h"
#include "painter/world_painter.h"
#include "world/entities.h"
#include "world/game_world.h"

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
    MAP_SIZE = 104,
    FIRST_PID = 3,
    LOCAL_PID = 7,
    TILE_X = 50,
    TILE_Z = 51
};

static struct GameWorld* g_world;

static int
add_player(int pid)
{
    struct WorldEntityFacet_IdleAnimations const stances = { 0 };
    int const index = World_PlayerSpawn(
        g_world->root, GameWorld_NewEntityId(g_world), 0, TILE_X, TILE_Z, stances);

    World_PlayerSetServerPid(g_world->root, index, pid);
    World_PlayerPathJumpCollisionAware(
        g_world->root, index, NULL, true, TILE_X, TILE_Z, WORLD_PATHSTEP_WALK);
    return index;
}

static bool
is_painted(
    struct WorldPainter const* painter,
    int index)
{
    return WorldPainter_IsPlayerPainted(
        painter, index, GameWorld_GetPlayer(g_world, index)->element_id);
}

int
main(void)
{
    struct WorldPainterView const view = { .has_player = true };
    struct Painter* grid;
    struct WorldPainter* painter;
    struct PainterPass put;
    int first;
    int local;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    g_world = GameWorld_New();
    g_world->root->_scene_size = MAP_SIZE;
    grid = painter_new(MAP_SIZE, MAP_SIZE, 4, PAINTER_NEW_CTX_BUCKET);
    painter = WorldPainter_New();
    painter->side = MAP_SIZE;
    painter->occupied_in =
        ToriMem_Calloc(ToriMem_Render(), MAP_SIZE * MAP_SIZE, sizeof(*painter->occupied_in));
    put = (struct PainterPass){ .painter = painter,
                                .world = g_world->root,
                                .actors = g_world->root,
                                .grid = grid,
                                .entity_models = &g_world->entity_models,
                                .view_settings = &view };
    first = add_player(FIRST_PID);
    local = add_player(LOCAL_PID);

    painter->picture++;
    WorldPainter_AddEntities(&put);
    CHECK(is_painted(painter, first));
    CHECK(!is_painted(painter, local));
    printf("ok   the local player is not there: the first on the tile is painted\n");

    GameWorld_SetLocalPid(g_world, LOCAL_PID);
    painter->picture++;
    WorldPainter_AddEntities(&put);
    CHECK(is_painted(painter, local));
    CHECK(!is_painted(painter, first));
    printf("ok   the local player is painted, and hides the other\n");

    WorldPainter_Free(painter);
    painter_free(grid);
    GameWorld_Free(g_world);
    printf("painter: PASS\n");
    return 0;
}

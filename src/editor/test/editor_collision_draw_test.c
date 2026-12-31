/*
 * What the World view draws of the collision layers, headless
 * (editor/editor_collision_draw.h). The owner's acceptance rules for the
 * look, as properties of the geometry before anything is projected:
 *
 *   - one blocked edge is at most ONE segment (the edge two tiles share is
 *     not drawn twice), centred when both tiles block it, inset toward the
 *     one tile otherwise;
 *   - every endpoint is a tile corner inside the box: nothing overshoots;
 *   - no two segments intersect except at an endpoint both share: a wall
 *     corner, a T and a crossing are runs that meet, never lines that cross;
 *   - a fully blocked 1x1 tile is ONE fill and no outline; one fill per
 *     tile when several layers are on (by priority, never stacked);
 *   - a fill rectangle or a run spans one plane / one straight line of
 *     ground only, so its projected corners lie on the terrain;
 *   - a pillar is one dot, not ticks, and none where a line already ends.
 *
 * make -C src test-editor-view-state (runs after editor_view_state_test)
 */

#include "editor/editor_collision_draw.h"
#include "editor/editor_collision_view.h"
#include "editor/editor_view_state.h"
#include "world/map/collision_map.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks;
static int g_failed;

static void
check(
    int ok,
    const char* what)
{
    g_checks++;
    if( !ok )
    {
        g_failed++;
        printf("FAIL: %s\n", what);
    }
}

#define W 24
#define H 24

static uint32_t g_cells[W * H];
static int32_t g_heights[(W + 1) * (H + 1)];
static struct EditorCollDrawOut g_out;

static void
reset(void)
{
    memset(g_cells, 0, sizeof(g_cells));
    memset(g_heights, 0, sizeof(g_heights));
}

static uint32_t*
cell(
    int x,
    int z)
{
    return &g_cells[x * H + z];
}

/** A wall on tile (x, z)'s `dir` edge as collision_map stamps it: the bit
 *  on the tile and the opposite bit on the neighbour across the edge. */
static void
wall(
    int x,
    int z,
    char dir,
    int proj)
{
    int const s = proj ? EDITOR_COLL_CELL_PROJ_WALLS_SHIFT : 0;
    switch( dir )
    {
    case 'N':
        *cell(x, z) |= (uint32_t)COLL_FLAG_WALL_NORTH << s;
        *cell(x, z + 1) |= (uint32_t)COLL_FLAG_WALL_SOUTH << s;
        break;
    case 'S':
        *cell(x, z) |= (uint32_t)COLL_FLAG_WALL_SOUTH << s;
        *cell(x, z - 1) |= (uint32_t)COLL_FLAG_WALL_NORTH << s;
        break;
    case 'E':
        *cell(x, z) |= (uint32_t)COLL_FLAG_WALL_EAST << s;
        *cell(x + 1, z) |= (uint32_t)COLL_FLAG_WALL_WEST << s;
        break;
    default:
        *cell(x, z) |= (uint32_t)COLL_FLAG_WALL_WEST << s;
        *cell(x - 1, z) |= (uint32_t)COLL_FLAG_WALL_EAST << s;
        break;
    }
}

static int32_t g_tolerance;

static void
build(uint32_t layers)
{
    struct EditorCollDrawIn in;

    memset(&in, 0, sizeof(in));
    in.w = W;
    in.h = H;
    in.cells = g_cells;
    in.heights = g_heights;
    in.layers = layers;
    in.plane_tolerance = g_tolerance;
    EditorCollDraw_Build(&in, &g_out);
}

/** The properties every output must have; returns 1 when all hold. */
static int
geometry_ok(const char* what)
{
    static uint8_t hx[W * (H + 1)];
    static uint8_t vz[(W + 1) * H];
    static uint8_t tiles[W * H];
    char line[200];
    int ok = 1;

    memset(hx, 0, sizeof(hx));
    memset(vz, 0, sizeof(vz));
    memset(tiles, 0, sizeof(tiles));
    for( int i = 0; i < g_out.edge_count; i++ )
    {
        struct EditorCollDrawEdge const* e = &g_out.edges[i];
        int const along_x = e->z0 == e->z1;
        if( !(e->x0 >= 0 && e->z0 >= 0 && e->x1 <= W && e->z1 <= H) || !(along_x || e->x0 == e->x1)
            || !(e->x0 < e->x1 || e->z0 < e->z1) || e->side < -1 || e->side > 1 || e->cls == 0 )
        {
            snprintf(line, sizeof(line), "%s: edge %d is a tile-corner segment in the box", what, i);
            check(0, line);
            ok = 0;
            continue;
        }
        for( int k = along_x ? e->x0 : e->z0; k < (along_x ? e->x1 : e->z1); k++ )
        {
            uint8_t* slot = along_x ? &hx[k * (H + 1) + e->z0] : &vz[e->x0 * H + k];
            if( ++*slot > 1 )
            {
                snprintf(line, sizeof(line), "%s: unit edge at %d,%d drawn once", what, along_x ? k : e->x0,
                    along_x ? e->z0 : k);
                check(0, line);
                ok = 0;
            }
        }
    }
    /* No two segments meet anywhere but at a point that is an end of both. */
    for( int i = 0; i < g_out.edge_count; i++ )
    {
        for( int j = i + 1; j < g_out.edge_count; j++ )
        {
            struct EditorCollDrawEdge const* a = &g_out.edges[i];
            struct EditorCollDrawEdge const* b = &g_out.edges[j];
            int const x0 = a->x0 > b->x0 ? a->x0 : b->x0;
            int const x1 = a->x1 < b->x1 ? a->x1 : b->x1;
            int const z0 = a->z0 > b->z0 ? a->z0 : b->z0;
            int const z1 = a->z1 < b->z1 ? a->z1 : b->z1;
            int a_end;
            int b_end;
            if( x0 > x1 || z0 > z1 )
                continue;
            /* They touch. A shared stretch longer than a point is overlap; a
             * point must be an end of both. */
            if( x0 != x1 || z0 != z1 )
                a_end = b_end = 0;
            else
            {
                a_end = (a->x0 == x0 && a->z0 == z0) || (a->x1 == x0 && a->z1 == z0);
                b_end = (b->x0 == x0 && b->z0 == z0) || (b->x1 == x0 && b->z1 == z0);
            }
            if( !a_end || !b_end )
            {
                snprintf(line, sizeof(line), "%s: segments %d,%d-%d,%d and %d,%d-%d,%d meet only at a shared end", what,
                    a->x0, a->z0, a->x1, a->z1, b->x0, b->z0, b->x1, b->z1);
                check(0, line);
                ok = 0;
            }
        }
    }
    /* Fills: disjoint, one per tile, exactly the tiles that have a class. */
    for( int i = 0; i < g_out.fill_count; i++ )
    {
        struct EditorCollDrawFillRect const* r = &g_out.fills[i];
        for( int x = r->x0; x < r->x1; x++ )
            for( int z = r->z0; z < r->z1; z++ )
            {
                if( tiles[x * H + z]++ || g_out.tile_cls[x * H + z] != r->cls )
                {
                    snprintf(line, sizeof(line), "%s: tile %d,%d has one fill of its class", what, x, z);
                    check(0, line);
                    ok = 0;
                }
            }
    }
    for( int i = 0; i < W * H; i++ )
        if( g_out.tile_cls[i] && !tiles[i] )
        {
            snprintf(line, sizeof(line), "%s: tile %d,%d of class %d is filled", what, i / H, i % H, g_out.tile_cls[i]);
            check(0, line);
            ok = 0;
        }
    check(ok, what);
    return ok;
}

static uint32_t const k_walk = EDITOR_VIEW_STATE_LAYER_COLL_WALK_WALLS | EDITOR_VIEW_STATE_LAYER_COLL_WALK_LOCS
                               | EDITOR_VIEW_STATE_LAYER_COLL_WALK_FLOOR;

static void
test_single_tile(void)
{
    reset();
    *cell(5, 5) |= EDITOR_COLL_CELL_WALK_LOC;
    build(k_walk);
    geometry_ok("1x1 loc");
    check(g_out.fill_count == 1, "a 1x1 blocked tile is one fill");
    check(g_out.edge_count == 0, "a 1x1 blocked tile has no outline segment");
    check(g_out.dot_count == 0, "a 1x1 blocked tile has no dot");
    check(g_out.fills[0].x0 == 5 && g_out.fills[0].z0 == 5 && g_out.fills[0].x1 == 6 && g_out.fills[0].z1 == 6,
        "its fill is the tile");
    check(g_out.fills[0].cls == EDITOR_COLL_DRAW_FILL_WALK_LOC, "a walk loc's class");

    /* A 3x2 block of locs on flat ground: one rectangle, still no outline. */
    reset();
    for( int x = 3; x < 6; x++ )
        for( int z = 7; z < 9; z++ )
            *cell(x, z) |= EDITOR_COLL_CELL_WALK_LOC;
    build(k_walk);
    geometry_ok("3x2 locs");
    check(g_out.fill_count == 1 && g_out.edge_count == 0, "a flat 3x2 region is one fill and no lines");
}

static void
test_shared_edge(void)
{
    reset();
    wall(4, 4, 'N', 0);
    build(k_walk);
    geometry_ok("one wall");
    check(g_out.edge_count == 1, "a wall both tiles carry is one segment");
    check(g_out.edges[0].side == 0, "and centred on the edge");
    check(g_out.edges[0].x0 == 4 && g_out.edges[0].x1 == 5 && g_out.edges[0].z0 == 5 && g_out.edges[0].z1 == 5,
        "on the north edge of 4,4, corner to corner");

    /* Only the south tile carries it (the other is outside the map's say). */
    reset();
    *cell(4, 4) |= COLL_FLAG_WALL_NORTH;
    build(k_walk);
    geometry_ok("one-sided wall");
    check(g_out.edge_count == 1 && g_out.edges[0].side == -1, "a one-sided edge is one segment inset to the south");
    reset();
    *cell(4, 5) |= COLL_FLAG_WALL_SOUTH;
    build(k_walk);
    check(g_out.edge_count == 1 && g_out.edges[0].side == 1, "and to the north when the north tile carries it");
}

static void
test_runs_and_corners(void)
{
    /* A wall along five tiles' north edges: one run. */
    reset();
    for( int x = 2; x < 7; x++ )
        wall(x, 10, 'N', 0);
    build(k_walk);
    geometry_ok("a run");
    check(g_out.edge_count == 1 && g_out.edges[0].x0 == 2 && g_out.edges[0].x1 == 7, "five collinear edges, one run");

    /* An L: the run along x and the run along z share the corner (7, 11). */
    for( int z = 11; z < 14; z++ )
        wall(6, z, 'E', 0);
    build(k_walk);
    geometry_ok("an L");
    check(g_out.edge_count == 2, "an L is two runs");

    /* A T: a wall leaving the middle of the run breaks it there. */
    for( int z = 11; z < 13; z++ )
        wall(3, z, 'E', 0);
    build(k_walk);
    geometry_ok("a T");
    check(g_out.edge_count == 4, "a T breaks the run at the junction (2 + 1 + 1)");

    /* A cross: four runs meeting at one corner, none through it. */
    reset();
    for( int x = 2; x < 8; x++ )
        wall(x, 10, 'N', 0);
    for( int z = 7; z < 14; z++ )
        wall(4, z, 'E', 0);
    build(k_walk);
    geometry_ok("a cross");
    check(g_out.edge_count == 4, "a cross is four runs that meet at the corner");

    /* A fenced 1x1 pen: four segments that meet at the four corners. */
    reset();
    wall(12, 12, 'N', 0);
    wall(12, 12, 'S', 0);
    wall(12, 12, 'E', 0);
    wall(12, 12, 'W', 0);
    build(k_walk);
    geometry_ok("a pen");
    check(g_out.edge_count == 4 && g_out.fill_count == 0, "a walled-in tile is four edges and no fill");
}

static void
test_layers_priority(void)
{
    uint32_t const all = EDITOR_VIEW_STATE_LAYER_COLL_ALL;

    /* A wall that blocks walk and projectiles: ONE line, the stronger class. */
    reset();
    wall(4, 4, 'N', 0);
    wall(4, 4, 'N', 1);
    build(all);
    geometry_ok("walk + projectile wall");
    check(g_out.edge_count == 1 && g_out.edges[0].cls == EDITOR_COLL_DRAW_LINE_PROJ,
        "a walk and projectile wall is one projectile-coloured line");
    build(k_walk);
    check(g_out.edge_count == 1 && g_out.edges[0].cls == EDITOR_COLL_DRAW_LINE_WALK, "walk layers alone: a walk line");
    build(EDITOR_VIEW_STATE_LAYER_COLL_SIGHT);
    check(g_out.edge_count == 1 && g_out.edges[0].cls == EDITOR_COLL_DRAW_LINE_SIGHT, "sight alone: a sight line");

    /* A loc that blocks both, on water with a Block setting: one fill. */
    reset();
    *cell(8, 8) |= EDITOR_COLL_CELL_WALK_LOC | EDITOR_COLL_CELL_PROJ_LOC | EDITOR_COLL_CELL_WALK_FLOOR
                   | EDITOR_COLL_CELL_SIGHT | (1u << EDITOR_COLL_CELL_SETTINGS_SHIFT);
    build(all);
    geometry_ok("every layer on one tile");
    check(g_out.fill_count == 1 && g_out.fills[0].cls == EDITOR_COLL_DRAW_FILL_PROJ_LOC,
        "every layer on: one fill, the projectile loc's");
    check(EditorCollDraw_TileClass(*cell(8, 8), k_walk) == EDITOR_COLL_DRAW_FILL_WALK_LOC, "walk layers: the loc");
    check(EditorCollDraw_TileClass(*cell(8, 8), EDITOR_VIEW_STATE_LAYER_COLL_WALK_FLOOR) == EDITOR_COLL_DRAW_FILL_FLOOR,
        "floor alone: the floor");
    check(EditorCollDraw_TileClass(*cell(8, 8), EDITOR_VIEW_STATE_LAYER_COLL_TILE_FLAGS)
              == EDITOR_COLL_DRAW_FILL_SETTINGS + 1,
        "tile flags alone: settings 1");
    check(!EditorCollDraw_FillBlocks(EDITOR_COLL_DRAW_FILL_SETTINGS + 1), "a settings fill does not hide edges");

    /* An edge between two filled tiles is inside the region: not drawn. */
    reset();
    *cell(8, 8) |= EDITOR_COLL_CELL_WALK_LOC;
    *cell(8, 9) |= EDITOR_COLL_CELL_WALK_LOC;
    wall(8, 8, 'N', 0);
    build(k_walk);
    geometry_ok("wall inside a filled region");
    check(g_out.edge_count == 0, "an edge between two filled tiles is not drawn");
}

static void
test_dots(void)
{
    /* A pillar: NW on (2,2) and SE on (1,3) name the same corner (2,3). */
    reset();
    *cell(2, 2) |= COLL_FLAG_WALL_NORTH_WEST;
    *cell(1, 3) |= COLL_FLAG_WALL_SOUTH_EAST;
    build(k_walk);
    geometry_ok("a pillar");
    check(g_out.dot_count == 1 && g_out.dots[0].x == 2 && g_out.dots[0].z == 3, "a pillar is one dot at its corner");
    check(g_out.edge_count == 0, "and no ticks");

    /* At the end of a wall the dot is the line's end already. */
    wall(2, 2, 'N', 0);
    build(k_walk);
    check(g_out.dot_count == 0, "no dot where a line ends");
}

static void
test_slopes(void)
{
    /* A hill: corner heights that are not one plane. */
    reset();
    for( int cx = 0; cx <= W; cx++ )
        for( int cz = 0; cz <= H; cz++ )
            g_heights[cx * (H + 1) + cz] = (cx - 10) * (cx - 10) * 8;
    for( int x = 6; x < 14; x++ )
        for( int z = 4; z < 6; z++ )
            *cell(x, z) |= EDITOR_COLL_CELL_WALK_FLOOR;
    build(k_walk);
    geometry_ok("floor on a hill");
    for( int i = 0; i < g_out.fill_count; i++ )
    {
        struct EditorCollDrawFillRect const* r = &g_out.fills[i];
        int planar = 1;
        int32_t const h0 = g_heights[r->x0 * (H + 1) + r->z0];
        int32_t const sx = g_heights[(r->x0 + 1) * (H + 1) + r->z0] - h0;
        for( int cx = r->x0; cx <= r->x1; cx++ )
            planar &= g_heights[cx * (H + 1) + r->z0] == h0 + (cx - r->x0) * sx;
        check(planar, "a fill rectangle spans one plane of ground");
    }
    check(g_out.fill_count >= 8, "a parabola splits the fill per column");

    /* A run over a ridge: split where the slope changes. */
    reset();
    for( int cx = 0; cx <= W; cx++ )
        for( int cz = 0; cz <= H; cz++ )
            g_heights[cx * (H + 1) + cz] = cx < 5 ? cx * 16 : (10 - cx) * 16;
    for( int x = 2; x < 9; x++ )
        wall(x, 10, 'N', 0);
    build(k_walk);
    geometry_ok("a wall over a ridge");
    check(g_out.edge_count == 2, "a run breaks where the ground bends");

    /* Ground that rolls by a few units: exact merging gives a quad a tile,
     * the tolerance one quad (and its seams none). */
    reset();
    for( int cx = 0; cx <= W; cx++ )
        for( int cz = 0; cz <= H; cz++ )
            g_heights[cx * (H + 1) + cz] = ((cx * 7 + cz * 3) % 3) * 2;
    for( int x = 4; x < 10; x++ )
        for( int z = 4; z < 10; z++ )
            *cell(x, z) |= EDITOR_COLL_CELL_WALK_FLOOR;
    build(k_walk);
    check(g_out.fill_count > 1, "rolling ground, exact: split");
    g_tolerance = 6;
    build(k_walk);
    geometry_ok("rolling ground within the tolerance");
    check(g_out.fill_count == 1, "rolling ground within the tolerance: one fill");
    g_tolerance = 0;
}

static void
test_regions(void)
{
    int regions = 0;

    /* A 6x6 pond: a region, washed, with a thin edge round it; a single
     * blocked tile beside it stays a plain fill. */
    reset();
    for( int x = 4; x < 10; x++ )
        for( int z = 4; z < 10; z++ )
            *cell(x, z) |= EDITOR_COLL_CELL_WALK_FLOOR;
    *cell(14, 14) |= EDITOR_COLL_CELL_WALK_LOC;
    build(k_walk);
    geometry_ok("a pond and a crate");
    for( int i = 0; i < g_out.fill_count; i++ )
    {
        if( g_out.fills[i].cls == EDITOR_COLL_DRAW_FILL_FLOOR )
            regions += g_out.fill_region[i];
        else
            check(!g_out.fill_region[i], "an isolated blocked tile is not a region");
    }
    check(regions == 1, "the pond is one region fill");
    check(g_out.edge_count == 4, "the pond's edge is four runs that meet at its corners");
    for( int i = 0; i < g_out.edge_count; i++ )
        check(g_out.edges[i].cls == EDITOR_COLL_DRAW_LINE_REGION + EDITOR_COLL_DRAW_FILL_FLOOR,
            "a region edge carries the region's class");

    /* A wall on the pond's edge is drawn instead of the region's line. */
    wall(4, 9, 'N', 0);
    build(k_walk);
    geometry_ok("a pond with a wall on its edge");
    {
        int walls = 0;
        for( int i = 0; i < g_out.edge_count; i++ )
            walls += g_out.edges[i].cls == EDITOR_COLL_DRAW_LINE_WALK;
        check(walls == 1, "the wall replaces the region edge on its unit edge");
    }
}

static void
test_random(void)
{
    char what[64];

    srand(1234);
    for( int round = 0; round < 60; round++ )
    {
        reset();
        for( int i = 0; i < W * H; i++ )
        {
            int const r = rand() % 100;
            if( r < 8 )
                g_cells[i] |= EDITOR_COLL_CELL_WALK_LOC | (r < 4 ? EDITOR_COLL_CELL_PROJ_LOC : 0);
            else if( r < 12 )
                g_cells[i] |= EDITOR_COLL_CELL_WALK_FLOOR;
            else if( r < 14 )
                g_cells[i] |= (uint32_t)(rand() % 16) << EDITOR_COLL_CELL_SETTINGS_SHIFT;
        }
        for( int k = 0; k < 40; k++ )
        {
            int const x = 1 + rand() % (W - 2);
            int const z = 1 + rand() % (H - 2);
            int const proj = rand() % 2;
            wall(x, z, "NSEW"[rand() % 4], 0);
            if( proj )
                wall(x, z, "NSEW"[rand() % 4], 1);
            if( rand() % 4 == 0 )
                *cell(x, z) |= (uint32_t)(COLL_FLAG_WALL_NORTH_WEST << (2 * (rand() % 4)));
        }
        for( int c = 0; c < (W + 1) * (H + 1); c++ )
            g_heights[c] = (round % 3) ? (rand() % 3) * 8 : 0;
        snprintf(what, sizeof(what), "random round %d, walk", round);
        build(k_walk);
        geometry_ok(what);
        snprintf(what, sizeof(what), "random round %d, all", round);
        build(EDITOR_VIEW_STATE_LAYER_COLL_ALL);
        geometry_ok(what);
    }
}

int
main(void)
{
    test_single_tile();
    test_shared_edge();
    test_runs_and_corners();
    test_layers_priority();
    test_dots();
    test_slopes();
    test_regions();
    test_random();
    printf("editor_collision_draw_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

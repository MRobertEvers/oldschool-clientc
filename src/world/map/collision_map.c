#include "mem/torirs_mem.h"
#include "collision_map.h"

#include "features/features.h" /* enum ToriRS_NearestModel */

#include <rscache.h>

#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Collision map logic must match Client-TS:
 *   Client-TS/src/dash3d/CollisionMap.ts (addLoc, addWall, blockGround/unblockGround)
 *   Client-TS/src/dash3d/ClientBuild.ts (addLoc -> shape/blockwalk checks)
 * Reset: border = BOUNDS, interior = OPEN (walkable). We only add FLOOR for floor decor (block),
 * LOC for scenery/roof/centrepiece, WALL_* for walls. BFS uses BLOCK_* composite flags.
 */

/* Direction encoding: match Client.ts DirectionFlag (direction TO parent when backtracking).
 * NORTH=1, EAST=2, SOUTH=4, WEST=8. When we step to (x-1,z), parent is east -> store EAST (2). */
#define DIR_NORTH 1
#define DIR_EAST 2
#define DIR_SOUTH 4
#define DIR_WEST 8
#define DIR_NORTH_EAST (DIR_NORTH | DIR_EAST) /* 3: step to (x-1,z-1), parent NE */
#define DIR_NORTH_WEST (DIR_NORTH | DIR_WEST) /* 9: step to (x+1,z-1), parent NW */
#define DIR_SOUTH_EAST (DIR_SOUTH | DIR_EAST) /* 6: step to (x-1,z+1), parent SE */
#define DIR_SOUTH_WEST (DIR_SOUTH | DIR_WEST) /* 12: step to (x+1,z+1), parent SW */

struct CollisionMap*
collision_map_new(
    struct ToriMem_Group* group,
    int size_x,
    int size_z)
{
    assert(group);
    struct CollisionMap* cm = (struct CollisionMap*)ToriMem_Alloc(group, sizeof(struct CollisionMap));
    memset(cm, 0, sizeof(struct CollisionMap));
    cm->mem = group;
    cm->size_x = size_x;
    cm->size_z = size_z;
    cm->route_window = 0; /* whole map, until the owner states a window */
    cm->flags = (int*)ToriMem_Alloc(group, (size_t)(size_x * size_z) * sizeof(int));
    collision_map_reset(cm);
    return cm;
}

void
collision_map_set_route_window(
    struct CollisionMap* cm,
    int window)
{
    assert(cm);
    assert(window >= 0);
    cm->route_window = window;
}

void
collision_map_free(struct CollisionMap* cm)
{
    if( !cm )
        return;
    struct ToriMem_Group* group = cm->mem;
    ToriMem_Free(group, cm->flags);
    cm->flags = NULL;
    ToriMem_Free(group, cm);
}

void
collision_map_reset(struct CollisionMap* cm)
{
    for( int x = 0; x < cm->size_x; x++ )
    {
        for( int z = 0; z < cm->size_z; z++ )
        {
            int idx = collision_map_index_at(cm, x, z);
            if( x == 0 || z == 0 || x == cm->size_x - 1 || z == cm->size_z - 1 )
                cm->flags[idx] = COLL_FLAG_BOUNDS;
            else
                cm->flags[idx] = COLL_FLAG_OPEN;
        }
    }
}

static void
collision_map_add(
    struct CollisionMap* cm,
    int x,
    int z,
    int flags)
{
    if( x < 0 || x >= cm->size_x || z < 0 || z >= cm->size_z )
        return;
    cm->flags[collision_map_index_at(cm, x, z)] |= flags;
}

static void
collision_map_remove(
    struct CollisionMap* cm,
    int x,
    int z,
    int flags)
{
    if( x < 0 || x >= cm->size_x || z < 0 || z >= cm->size_z )
        return;
    cm->flags[collision_map_index_at(cm, x, z)] &= ~flags;
}

void
collision_map_add_floor(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z)
{
    collision_map_add(cm, tile_x, tile_z, COLL_FLAG_FLOOR);
}

void
collision_map_set_water(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z)
{
    assert(cm);

    /* The border ring carries the map's own sentinel (collision_map_reset
     * paints it COLL_FLAG_BOUNDS); flooding it would open the edge of the
     * world. Clipping at the scene window is a legitimate state for a caller
     * stamping a patch near it, so this is a guard and not an assert. */
    if( tile_x <= 0 || tile_x >= cm->size_x - 1 )
        return;
    if( tile_z <= 0 || tile_z >= cm->size_z - 1 )
        return;

    {
        int idx = collision_map_index_at(cm, tile_x, tile_z);

        cm->flags[idx] = (cm->flags[idx] & ~COLL_FLAG_BOUNDS) | COLL_FLAG_FLOOR;
    }
}

void
collision_map_change_roof(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z,
    int add)
{
    if( add )
        collision_map_add(cm, tile_x, tile_z, COLL_FLAG_ROOF);
    else
        collision_map_remove(cm, tile_x, tile_z, COLL_FLAG_ROOF);
}

/*
 * rsmod CollisionStrategy.canMove, verbatim per branch.
 *
 * NORMAL is the mask test every other reader of this file already does; the
 * other four are the moverestrict cases. LINE_OF_SIGHT is the one worth
 * reading twice: it does not consult a separate flag tier, it *reinterprets*
 * the mask, shifting the wall and loc bits up into their projectile twins
 * (0x1 << 9 == WALL_NORTH_WEST_PROJ, 0x100 << 9 == LOC_PROJ_BLOCKER), so a
 * mover walks exactly where a projectile could fly.
 */
int
collision_can_move(
    int coll_type,
    int tile_flag,
    int block_flag)
{
    static const int k_los_movement = COLL_FLAG_WALL_NORTH_WEST | COLL_FLAG_WALL_NORTH |
                                      COLL_FLAG_WALL_NORTH_EAST | COLL_FLAG_WALL_EAST |
                                      COLL_FLAG_WALL_SOUTH_EAST | COLL_FLAG_WALL_SOUTH |
                                      COLL_FLAG_WALL_SOUTH_WEST | COLL_FLAG_WALL_WEST |
                                      COLL_FLAG_LOC;

    switch( coll_type )
    {
    case COLL_TYPE_NORMAL:
        return (tile_flag & block_flag) == COLL_FLAG_OPEN;
    case COLL_TYPE_BLOCKED:
    {
        int mask = block_flag & ~COLL_FLAG_FLOOR;
        return (tile_flag & mask) == COLL_FLAG_OPEN &&
               (tile_flag & COLL_FLAG_FLOOR) != COLL_FLAG_OPEN;
    }
    case COLL_TYPE_INDOORS:
        return (tile_flag & block_flag) == COLL_FLAG_OPEN &&
               (tile_flag & COLL_FLAG_ROOF) != COLL_FLAG_OPEN;
    case COLL_TYPE_OUTDOORS:
        return (tile_flag & (block_flag | COLL_FLAG_ROOF)) == COLL_FLAG_OPEN;
    case COLL_TYPE_LINE_OF_SIGHT:
    {
        /* The proj twins are exactly nine bits above the walk bits in this
         * layout too, which is what makes the reference's shift portable here.
         */
        _Static_assert(
            (COLL_FLAG_WALL_NORTH_WEST << 9) == COLL_FLAG_WALL_NORTH_WEST_PROJ,
            "wall bits must sit nine below their proj twins");
        _Static_assert(
            (COLL_FLAG_LOC << 9) == COLL_FLAG_LOC_PROJ_BLOCKER,
            "LOC must sit nine below LOC_PROJ_BLOCKER");
        return (tile_flag & ((block_flag & k_los_movement) << 9)) == COLL_FLAG_OPEN;
    }
    default:
        return 0;
    }
}

/* Shared core for add_loc / del_loc: `add` selects OR (add) vs AND-NOT (del) so
 * the two are guaranteed exact inverses. */
static void
collision_map_loc_apply(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z,
    int size_x,
    int size_z,
    enum CollisionLocAngle angle,
    int blockrange,
    int add)
{
    void (*op)(struct CollisionMap*, int, int, int) =
        add ? collision_map_add : collision_map_remove;
    int flags = COLL_FLAG_LOC;
    if( blockrange )
        flags |= COLL_FLAG_LOC_PROJ_BLOCKER;

    if( angle == COLL_ANGLE_NORTH || angle == COLL_ANGLE_SOUTH )
    {
        int tmp = size_x;
        size_x = size_z;
        size_z = tmp;
    }

    for( int tx = tile_x; tx < tile_x + size_x; tx++ )
    {
        for( int tz = tile_z; tz < tile_z + size_z; tz++ )
            op(cm, tx, tz, flags);
    }
}

void
collision_map_add_loc(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z,
    int size_x,
    int size_z,
    enum CollisionLocAngle angle,
    int blockrange)
{
    collision_map_loc_apply(cm, tile_x, tile_z, size_x, size_z, angle, blockrange, 1);
}

void
collision_map_del_loc(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z,
    int size_x,
    int size_z,
    enum CollisionLocAngle angle,
    int blockrange)
{
    collision_map_loc_apply(cm, tile_x, tile_z, size_x, size_z, angle, blockrange, 0);
}

void
collision_map_del_floor(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z)
{
    collision_map_remove(cm, tile_x, tile_z, COLL_FLAG_FLOOR);
}

/* Shared core for add_wall / del_wall: `add` selects OR vs AND-NOT so the two
 * are guaranteed exact inverses. */
static void
collision_map_wall_apply(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z,
    int shape,
    enum CollisionLocAngle angle,
    int blockrange,
    int add)
{
    void (*op)(struct CollisionMap*, int, int, int) =
        add ? collision_map_add : collision_map_remove;
    int west = blockrange ? COLL_FLAG_WALL_WEST_PROJ : COLL_FLAG_WALL_WEST;
    int east = blockrange ? COLL_FLAG_WALL_EAST_PROJ : COLL_FLAG_WALL_EAST;
    int north = blockrange ? COLL_FLAG_WALL_NORTH_PROJ : COLL_FLAG_WALL_NORTH;
    int south = blockrange ? COLL_FLAG_WALL_SOUTH_PROJ : COLL_FLAG_WALL_SOUTH;
    int nw = blockrange ? COLL_FLAG_WALL_NORTH_WEST_PROJ : COLL_FLAG_WALL_NORTH_WEST;
    int se = blockrange ? COLL_FLAG_WALL_SOUTH_EAST_PROJ : COLL_FLAG_WALL_SOUTH_EAST;
    int ne = blockrange ? COLL_FLAG_WALL_NORTH_EAST_PROJ : COLL_FLAG_WALL_NORTH_EAST;
    int sw = blockrange ? COLL_FLAG_WALL_SOUTH_WEST_PROJ : COLL_FLAG_WALL_SOUTH_WEST;

    if( shape == RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE )
    {
        if( angle == COLL_ANGLE_WEST )
        {
            op(cm, tile_x, tile_z, west);
            op(cm, tile_x - 1, tile_z, east);
        }
        else if( angle == COLL_ANGLE_NORTH )
        {
            op(cm, tile_x, tile_z, north);
            op(cm, tile_x, tile_z + 1, south);
        }
        else if( angle == COLL_ANGLE_EAST )
        {
            op(cm, tile_x, tile_z, east);
            op(cm, tile_x + 1, tile_z, west);
        }
        else if( angle == COLL_ANGLE_SOUTH )
        {
            op(cm, tile_x, tile_z, south);
            op(cm, tile_x, tile_z - 1, north);
        }
    }
    else if( shape == RSCACHE_LOC_SHAPE_WALL_TRI_CORNER || shape == RSCACHE_LOC_SHAPE_WALL_RECT_CORNER )
    {
        if( angle == COLL_ANGLE_WEST )
        {
            op(cm, tile_x, tile_z, nw);
            op(cm, tile_x - 1, tile_z + 1, se);
        }
        else if( angle == COLL_ANGLE_NORTH )
        {
            op(cm, tile_x, tile_z, ne);
            op(cm, tile_x + 1, tile_z + 1, sw);
        }
        else if( angle == COLL_ANGLE_EAST )
        {
            op(cm, tile_x, tile_z, se);
            op(cm, tile_x + 1, tile_z - 1, nw);
        }
        else if( angle == COLL_ANGLE_SOUTH )
        {
            op(cm, tile_x, tile_z, sw);
            op(cm, tile_x - 1, tile_z - 1, ne);
        }
    }
    else if( shape == RSCACHE_LOC_SHAPE_WALL_TWO_SIDES )
    {
        if( angle == COLL_ANGLE_WEST )
        {
            op(cm, tile_x, tile_z, north | west);
            op(cm, tile_x - 1, tile_z, east);
            op(cm, tile_x, tile_z + 1, south);
        }
        else if( angle == COLL_ANGLE_NORTH )
        {
            op(cm, tile_x, tile_z, north | east);
            op(cm, tile_x, tile_z + 1, south);
            op(cm, tile_x + 1, tile_z, west);
        }
        else if( angle == COLL_ANGLE_EAST )
        {
            op(cm, tile_x, tile_z, south | east);
            op(cm, tile_x + 1, tile_z, west);
            op(cm, tile_x, tile_z - 1, north);
        }
        else if( angle == COLL_ANGLE_SOUTH )
        {
            op(cm, tile_x, tile_z, south | west);
            op(cm, tile_x, tile_z - 1, north);
            op(cm, tile_x - 1, tile_z, east);
        }
    }
    if( blockrange )
        collision_map_wall_apply(cm, tile_x, tile_z, shape, angle, 0, add);
}

void
collision_map_add_wall(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z,
    int shape,
    enum CollisionLocAngle angle,
    int blockrange)
{
    collision_map_wall_apply(cm, tile_x, tile_z, shape, angle, blockrange, 1);
}

void
collision_map_del_wall(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z,
    int shape,
    enum CollisionLocAngle angle,
    int blockrange)
{
    collision_map_wall_apply(cm, tile_x, tile_z, shape, angle, blockrange, 0);
}

/* Reference CollisionMap.testWall (CollisionMap.ts:236): can the mover, standing
 * on (src) and facing a wall loc at (dst) of the given reference shape/angle,
 * interact from here? The C collision map is scene-local (startX/startZ = 0), so
 * sx/sz are the raw src coords and the flag lookup is the src tile. */
static bool
collision_test_wall(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    int shape,
    int angle)
{
    if( src_x == dst_x && src_z == dst_z )
        return true;

    int f = cm->flags[collision_map_index_at(cm, src_x, src_z)];
    int sx = src_x, sz = src_z, dx = dst_x, dz = dst_z;

    if( shape == RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE ) /* LocShape.WALL_STRAIGHT (0) */
    {
        if( angle == COLL_ANGLE_WEST )
        {
            if( sx == dx - 1 && sz == dz )
                return true;
            if( sx == dx && sz == dz + 1 && (f & COLL_FLAG_BLOCK_NORTH) == COLL_FLAG_OPEN )
                return true;
            if( sx == dx && sz == dz - 1 && (f & COLL_FLAG_BLOCK_SOUTH) == COLL_FLAG_OPEN )
                return true;
        }
        else if( angle == COLL_ANGLE_NORTH )
        {
            if( sx == dx && sz == dz + 1 )
                return true;
            if( sx == dx - 1 && sz == dz && (f & COLL_FLAG_BLOCK_WEST) == COLL_FLAG_OPEN )
                return true;
            if( sx == dx + 1 && sz == dz && (f & COLL_FLAG_BLOCK_EAST) == COLL_FLAG_OPEN )
                return true;
        }
        else if( angle == COLL_ANGLE_EAST )
        {
            if( sx == dx + 1 && sz == dz )
                return true;
            if( sx == dx && sz == dz + 1 && (f & COLL_FLAG_BLOCK_NORTH) == COLL_FLAG_OPEN )
                return true;
            if( sx == dx && sz == dz - 1 && (f & COLL_FLAG_BLOCK_SOUTH) == COLL_FLAG_OPEN )
                return true;
        }
        else if( angle == COLL_ANGLE_SOUTH )
        {
            if( sx == dx && sz == dz - 1 )
                return true;
            if( sx == dx - 1 && sz == dz && (f & COLL_FLAG_BLOCK_WEST) == COLL_FLAG_OPEN )
                return true;
            if( sx == dx + 1 && sz == dz && (f & COLL_FLAG_BLOCK_EAST) == COLL_FLAG_OPEN )
                return true;
        }
    }
    else if( shape == RSCACHE_LOC_SHAPE_WALL_TWO_SIDES ) /* LocShape.WALL_L (2) */
    {
        if( angle == COLL_ANGLE_WEST )
        {
            if( sx == dx - 1 && sz == dz )
                return true;
            if( sx == dx && sz == dz + 1 )
                return true;
            if( sx == dx + 1 && sz == dz && (f & COLL_FLAG_BLOCK_EAST) == COLL_FLAG_OPEN )
                return true;
            if( sx == dx && sz == dz - 1 && (f & COLL_FLAG_BLOCK_SOUTH) == COLL_FLAG_OPEN )
                return true;
        }
        else if( angle == COLL_ANGLE_NORTH )
        {
            if( sx == dx - 1 && sz == dz && (f & COLL_FLAG_BLOCK_WEST) == COLL_FLAG_OPEN )
                return true;
            if( sx == dx && sz == dz + 1 )
                return true;
            if( sx == dx + 1 && sz == dz )
                return true;
            if( sx == dx && sz == dz - 1 && (f & COLL_FLAG_BLOCK_SOUTH) == COLL_FLAG_OPEN )
                return true;
        }
        else if( angle == COLL_ANGLE_EAST )
        {
            if( sx == dx - 1 && sz == dz && (f & COLL_FLAG_BLOCK_WEST) == COLL_FLAG_OPEN )
                return true;
            if( sx == dx && sz == dz + 1 && (f & COLL_FLAG_BLOCK_NORTH) == COLL_FLAG_OPEN )
                return true;
            if( sx == dx + 1 && sz == dz )
                return true;
            if( sx == dx && sz == dz - 1 )
                return true;
        }
        else if( angle == COLL_ANGLE_SOUTH )
        {
            if( sx == dx - 1 && sz == dz )
                return true;
            if( sx == dx && sz == dz + 1 && (f & COLL_FLAG_BLOCK_NORTH) == COLL_FLAG_OPEN )
                return true;
            if( sx == dx + 1 && sz == dz && (f & COLL_FLAG_BLOCK_EAST) == COLL_FLAG_OPEN )
                return true;
            if( sx == dx && sz == dz - 1 )
                return true;
        }
    }
    else if( shape == RSCACHE_LOC_SHAPE_WALL_DIAGONAL ) /* LocShape.WALL_DIAGONAL (9) */
    {
        if( sx == dx && sz == dz + 1 && (f & COLL_FLAG_WALL_SOUTH) == COLL_FLAG_OPEN )
            return true;
        if( sx == dx && sz == dz - 1 && (f & COLL_FLAG_WALL_NORTH) == COLL_FLAG_OPEN )
            return true;
        if( sx == dx - 1 && sz == dz && (f & COLL_FLAG_WALL_EAST) == COLL_FLAG_OPEN )
            return true;
        if( sx == dx + 1 && sz == dz && (f & COLL_FLAG_WALL_WEST) == COLL_FLAG_OPEN )
            return true;
    }
    return false;
}

/* Is (x, z) a square nobody can stand on because its FLOOR is blocked (map
 * tile setting 1, or a blockwalk floor decoration)? Off the map answers false:
 * the two reach extensions below only ever widen reach, so an unknown square
 * must not count as the gap or the blocked square they need. */
static bool
collision_floor_blocked_at(
    struct CollisionMap* cm,
    int x,
    int z)
{
    if( x < 0 || z < 0 || x >= cm->size_x || z >= cm->size_z )
        return false;
    return (cm->flags[collision_map_index_at(cm, x, z)] & COLL_FLAG_FLOOR) != COLL_FLAG_OPEN;
}

/* Reference CollisionMap.testWDecor (CollisionMap.ts:337): approach test for a
 * diagonal wall-decoration loc. shape is the reference locShape (locShape - 1 as
 * the caller passes). Uses the raw WALL_* bits (not BLOCK_*).
 *
 * The straight shapes (4 WALLDECOR_STRAIGHT_NOOFFSET, 5 _OFFSET) have no arm in
 * the reference, nor in rsmod's ReachStrategy.reachWallDeco1: a straight wall
 * decoration is reached from its own square and nowhere else. That breaks the
 * moment the square is not walkable. OSRS 239's map blocks the floor under all
 * three Hemenster wall pipes (m41_53 0 12..14 54 'f1'; LostCity's 2004 map left
 * 0 14 54 walkable, which is how its pipe worked), yet the OSRS quest has you
 * "put the garlic into the pipes on the south wall of the north building"
 * (oldschool.runescape.wiki/w/Fishing_Contest). So when -- and only when -- the
 * decoration's own square is floor-blocked, the square in front of it (the side
 * it faces, away from its wall) reaches it, provided no wall stands between the
 * two. Every decoration on a walkable square keeps the reference behaviour. */
static bool
collision_test_wdecor_straight_front(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    int angle)
{
    int f;

    if( !collision_floor_blocked_at(cm, dst_x, dst_z) )
        return false;
    f = cm->flags[collision_map_index_at(cm, src_x, src_z)];
    switch( angle & 0x3 )
    {
    case COLL_ANGLE_WEST: /* wall on the west edge: faces east */
        return src_x == dst_x + 1 && src_z == dst_z && (f & COLL_FLAG_WALL_WEST) == COLL_FLAG_OPEN;
    case COLL_ANGLE_NORTH: /* wall on the north edge: faces south */
        return src_x == dst_x && src_z == dst_z - 1 && (f & COLL_FLAG_WALL_NORTH) == COLL_FLAG_OPEN;
    case COLL_ANGLE_EAST: /* wall on the east edge: faces west */
        return src_x == dst_x - 1 && src_z == dst_z && (f & COLL_FLAG_WALL_EAST) == COLL_FLAG_OPEN;
    default: /* COLL_ANGLE_SOUTH -- wall on the south edge: faces north */
        return src_x == dst_x && src_z == dst_z + 1 && (f & COLL_FLAG_WALL_SOUTH) == COLL_FLAG_OPEN;
    }
}

static bool
collision_test_wdecor(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    int shape,
    int angle)
{
    if( src_x == dst_x && src_z == dst_z )
        return true;

    int f = cm->flags[collision_map_index_at(cm, src_x, src_z)];
    int sx = src_x, sz = src_z, dx = dst_x, dz = dst_z;

    if( shape == RSCACHE_LOC_SHAPE_WALL_DECOR_INSIDE ||  /* 4 */
        shape == RSCACHE_LOC_SHAPE_WALL_DECOR_OUTSIDE )  /* 5 */
        return collision_test_wdecor_straight_front(cm, src_x, src_z, dst_x, dst_z, angle);

    if( shape == RSCACHE_LOC_SHAPE_WALL_DECOR_DIAGONAL_OUTSIDE || /* 6 */
        shape == RSCACHE_LOC_SHAPE_WALL_DECOR_DIAGONAL_INSIDE )   /* 7 */
    {
        if( shape == RSCACHE_LOC_SHAPE_WALL_DECOR_DIAGONAL_INSIDE )
            angle = (angle + 2) & 0x3;

        if( angle == COLL_ANGLE_WEST )
        {
            if( sx == dx + 1 && sz == dz && (f & COLL_FLAG_WALL_WEST) == COLL_FLAG_OPEN )
                return true;
            if( sx == dx && sz == dz - 1 && (f & COLL_FLAG_WALL_NORTH) == COLL_FLAG_OPEN )
                return true;
        }
        else if( angle == COLL_ANGLE_NORTH )
        {
            if( sx == dx - 1 && sz == dz && (f & COLL_FLAG_WALL_EAST) == COLL_FLAG_OPEN )
                return true;
            if( sx == dx && sz == dz - 1 && (f & COLL_FLAG_WALL_NORTH) == COLL_FLAG_OPEN )
                return true;
        }
        else if( angle == COLL_ANGLE_EAST )
        {
            if( sx == dx - 1 && sz == dz && (f & COLL_FLAG_WALL_EAST) == COLL_FLAG_OPEN )
                return true;
            if( sx == dx && sz == dz + 1 && (f & COLL_FLAG_WALL_SOUTH) == COLL_FLAG_OPEN )
                return true;
        }
        else if( angle == COLL_ANGLE_SOUTH )
        {
            if( sx == dx + 1 && sz == dz && (f & COLL_FLAG_WALL_WEST) == COLL_FLAG_OPEN )
                return true;
            if( sx == dx && sz == dz + 1 && (f & COLL_FLAG_WALL_SOUTH) == COLL_FLAG_OPEN )
                return true;
        }
    }
    else if( shape == RSCACHE_LOC_SHAPE_WALL_DECOR_DIAGONAL_DOUBLE ) /* 8 */
    {
        if( sx == dx && sz == dz + 1 && (f & COLL_FLAG_WALL_SOUTH) == COLL_FLAG_OPEN )
            return true;
        if( sx == dx && sz == dz - 1 && (f & COLL_FLAG_WALL_NORTH) == COLL_FLAG_OPEN )
            return true;
        if( sx == dx - 1 && sz == dz && (f & COLL_FLAG_WALL_EAST) == COLL_FLAG_OPEN )
            return true;
        if( sx == dx + 1 && sz == dz && (f & COLL_FLAG_WALL_WEST) == COLL_FLAG_OPEN )
            return true;
    }
    return false;
}

/* Reference CollisionMap.testLoc (CollisionMap.ts:392): a tile inside the loc's
 * (size_x x size_z) footprint, or beside an edge whose wall is open and whose
 * approach direction isn't blocked by forceapproach (DirectionFlag bits). */
static bool
collision_test_loc(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    int size_x,
    int size_z,
    int forceapproach)
{
    int max_x = dst_x + size_x - 1;
    int max_z = dst_z + size_z - 1;
    int f = cm->flags[collision_map_index_at(cm, src_x, src_z)];

    if( src_x >= dst_x && src_x <= max_x && src_z >= dst_z && src_z <= max_z )
        return true;
    if( src_x == dst_x - 1 && src_z >= dst_z && src_z <= max_z &&
        (f & COLL_FLAG_WALL_EAST) == COLL_FLAG_OPEN && (forceapproach & DIR_WEST) == 0 )
        return true;
    if( src_x == max_x + 1 && src_z >= dst_z && src_z <= max_z &&
        (f & COLL_FLAG_WALL_WEST) == COLL_FLAG_OPEN && (forceapproach & DIR_EAST) == 0 )
        return true;
    if( src_z == dst_z - 1 && src_x >= dst_x && src_x <= max_x &&
        (f & COLL_FLAG_WALL_NORTH) == COLL_FLAG_OPEN && (forceapproach & DIR_SOUTH) == 0 )
        return true;
    if( src_z == max_z + 1 && src_x >= dst_x && src_x <= max_x &&
        (f & COLL_FLAG_WALL_SOUTH) == COLL_FLAG_OPEN && (forceapproach & DIR_NORTH) == 0 )
        return true;
    return false;
}

/* Does a size x size mover footprint anchored at (src) overlap the rect
 * [min_x..max_x] x [min_z..max_z]? */
static bool
collision_footprint_overlaps(
    int src_x,
    int src_z,
    int size,
    int min_x,
    int min_z,
    int max_x,
    int max_z)
{
    return src_x <= max_x && src_x + size - 1 >= min_x && src_z <= max_z &&
           src_z + size - 1 >= min_z;
}

/*
 * rsmod reachRectangle1 / reachRectangleN — source-tile wall bits for size 1,
 * dest-edge wall bits for size N. blocked_sides is BlockAccessFlag /
 * forceapproach (1 N, 2 E, 4 S, 8 W), naming the side the mover stands on.
 *
 * The earlier both-tiles check was an XRSPS invention; do not reinstate it.
 */
static bool
collision_test_rect_adjacent(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach)
{
    int size = approach->mover_size > 0 ? approach->mover_size : 1;
    int width = approach->loc_width > 0 ? approach->loc_width : 1;
    int length = approach->loc_length > 0 ? approach->loc_length : 1;
    int min_x = dst_x;
    int min_z = dst_z;
    int max_x = dst_x + width - 1;
    int max_z = dst_z + length - 1;
    int blocked = approach->blocked_sides;

    if( collision_footprint_overlaps(src_x, src_z, size, min_x, min_z, max_x, max_z) )
        return approach->allow_overlap != 0;

    if( size == 1 )
    {
        int f = cm->flags[collision_map_index_at(cm, src_x, src_z)];

        if( src_x == dst_x - 1 && src_z >= dst_z && src_z <= max_z &&
            (f & COLL_FLAG_WALL_EAST) == COLL_FLAG_OPEN && (blocked & DIR_WEST) == 0 )
            return true;
        if( src_x == max_x + 1 && src_z >= dst_z && src_z <= max_z &&
            (f & COLL_FLAG_WALL_WEST) == COLL_FLAG_OPEN && (blocked & DIR_EAST) == 0 )
            return true;
        if( src_z + 1 == dst_z && src_x >= dst_x && src_x <= max_x &&
            (f & COLL_FLAG_WALL_NORTH) == COLL_FLAG_OPEN && (blocked & DIR_SOUTH) == 0 )
            return true;
        if( src_z == max_z + 1 && src_x >= dst_x && src_x <= max_x &&
            (f & COLL_FLAG_WALL_SOUTH) == COLL_FLAG_OPEN && (blocked & DIR_NORTH) == 0 )
            return true;
        return false;
    }

    /* size-N: rsmod reachRectangleN — scan the shared edge reading the
     * destination's facing wall bit. */
    {
        int src_east = src_x + size;
        int src_north = src_z + size;
        int dest_east = dst_x + width;
        int dest_north = dst_z + length;

        if( dest_east == src_x && (blocked & DIR_EAST) == 0 )
        {
            int from_z = src_z > dst_z ? src_z : dst_z;
            int to_z = src_north < dest_north ? src_north : dest_north;
            for( int side_z = from_z; side_z < to_z; side_z++ )
            {
                if( (cm->flags[collision_map_index_at(cm, dest_east - 1, side_z)] &
                     COLL_FLAG_WALL_EAST) == COLL_FLAG_OPEN )
                    return true;
            }
        }
        else if( src_east == dst_x && (blocked & DIR_WEST) == 0 )
        {
            int from_z = src_z > dst_z ? src_z : dst_z;
            int to_z = src_north < dest_north ? src_north : dest_north;
            for( int side_z = from_z; side_z < to_z; side_z++ )
            {
                if( (cm->flags[collision_map_index_at(cm, dst_x, side_z)] &
                     COLL_FLAG_WALL_WEST) == COLL_FLAG_OPEN )
                    return true;
            }
        }
        else if( src_z == dest_north && (blocked & DIR_NORTH) == 0 )
        {
            int from_x = src_x > dst_x ? src_x : dst_x;
            int to_x = src_east < dest_east ? src_east : dest_east;
            for( int side_x = from_x; side_x < to_x; side_x++ )
            {
                if( (cm->flags[collision_map_index_at(cm, side_x, dest_north - 1)] &
                     COLL_FLAG_WALL_NORTH) == COLL_FLAG_OPEN )
                    return true;
            }
        }
        else if( dst_z == src_north && (blocked & DIR_SOUTH) == 0 )
        {
            int from_x = src_x > dst_x ? src_x : dst_x;
            int to_x = src_east < dest_east ? src_east : dest_east;
            for( int side_x = from_x; side_x < to_x; side_x++ )
            {
                if( (cm->flags[collision_map_index_at(cm, side_x, dst_z)] &
                     COLL_FLAG_WALL_SOUTH) == COLL_FLAG_OPEN )
                    return true;
            }
        }
    }
    return false;
}

/*
 * A floor-decoration obstacle standing alone in a gap: "Jump-across" stepping
 * stones in the middle of a three-square chasm (Lumbridge Swamp Caves,
 * swamp_cave_steppingstone_a at 3206,9572 between banks 3204 and 3208, _b at
 * 3221,9554 between 9552 and 9556). reachRectangle wants the square beside the
 * stone, which is chasm: the reference geometry can never reach it, yet the
 * shortcut is taken from the bank -- shortest-path's transport rows (our
 * maplink_agility.dbrow src 3204,9572 / 3208,9572 / 3221,9552 / 3221,9556)
 * record the player on the bank square two tiles off, and 2009scape's
 * LumbridgeBasementPlugin.getDestination walks the player to that same bank
 * square before the leap.
 *
 * So: when EVERY square edge-adjacent to a shape-22 rect is floor-blocked (it
 * is an island, nothing can stand beside it), the square directly across one
 * blocked square from an edge reaches it, if no wall stands on the way. A
 * floor decoration anyone can stand beside is untouched.
 */
static bool
collision_test_rect_across_gap(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach)
{
    int width = approach->loc_width > 0 ? approach->loc_width : 1;
    int length = approach->loc_length > 0 ? approach->loc_length : 1;
    int max_x = dst_x + width - 1;
    int max_z = dst_z + length - 1;
    int blocked = approach->blocked_sides;
    int f;
    int gap;

    if( approach->loc_shape != RSCACHE_LOC_SHAPE_FLOOR_DECORATION )
        return false;
    if( approach->mover_size > 1 )
        return false;

    /* Island test: nothing stands beside the rect on any side. */
    for( int x = dst_x; x <= max_x; x++ )
    {
        if( !collision_floor_blocked_at(cm, x, dst_z - 1) ||
            !collision_floor_blocked_at(cm, x, max_z + 1) )
            return false;
    }
    for( int z = dst_z; z <= max_z; z++ )
    {
        if( !collision_floor_blocked_at(cm, dst_x - 1, z) ||
            !collision_floor_blocked_at(cm, max_x + 1, z) )
            return false;
    }

    if( src_x < 0 || src_z < 0 || src_x >= cm->size_x || src_z >= cm->size_z )
        return false;
    f = cm->flags[collision_map_index_at(cm, src_x, src_z)];

    if( src_x == dst_x - 2 && src_z >= dst_z && src_z <= max_z && (blocked & DIR_WEST) == 0 )
    {
        gap = cm->flags[collision_map_index_at(cm, dst_x - 1, src_z)];
        return (f & COLL_FLAG_WALL_EAST) == COLL_FLAG_OPEN &&
               (gap & (COLL_FLAG_WALL_WEST | COLL_FLAG_WALL_EAST)) == COLL_FLAG_OPEN;
    }
    if( src_x == max_x + 2 && src_z >= dst_z && src_z <= max_z && (blocked & DIR_EAST) == 0 )
    {
        gap = cm->flags[collision_map_index_at(cm, max_x + 1, src_z)];
        return (f & COLL_FLAG_WALL_WEST) == COLL_FLAG_OPEN &&
               (gap & (COLL_FLAG_WALL_WEST | COLL_FLAG_WALL_EAST)) == COLL_FLAG_OPEN;
    }
    if( src_z == dst_z - 2 && src_x >= dst_x && src_x <= max_x && (blocked & DIR_SOUTH) == 0 )
    {
        gap = cm->flags[collision_map_index_at(cm, src_x, dst_z - 1)];
        return (f & COLL_FLAG_WALL_NORTH) == COLL_FLAG_OPEN &&
               (gap & (COLL_FLAG_WALL_NORTH | COLL_FLAG_WALL_SOUTH)) == COLL_FLAG_OPEN;
    }
    if( src_z == max_z + 2 && src_x >= dst_x && src_x <= max_x && (blocked & DIR_NORTH) == 0 )
    {
        gap = cm->flags[collision_map_index_at(cm, src_x, max_z + 1)];
        return (f & COLL_FLAG_WALL_SOUTH) == COLL_FLAG_OPEN &&
               (gap & (COLL_FLAG_WALL_NORTH | COLL_FLAG_WALL_SOUTH)) == COLL_FLAG_OPEN;
    }
    return false;
}

/* rsmod reachExclusiveRectangle: adjacent and must NOT overlap. */
static bool
collision_test_rect_exclusive(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach)
{
    int size = approach->mover_size > 0 ? approach->mover_size : 1;
    int width = approach->loc_width > 0 ? approach->loc_width : 1;
    int length = approach->loc_length > 0 ? approach->loc_length : 1;
    struct CollisionApproach adj = *approach;

    if( collision_footprint_overlaps(
            src_x, src_z, size, dst_x, dst_z, dst_x + width - 1, dst_z + length - 1) )
        return false;
    adj.allow_overlap = 0;
    return collision_test_rect_adjacent(cm, src_x, src_z, dst_x, dst_z, &adj);
}

/* rsmod RectRouteStrategy: stand anywhere on the rect. */
static bool
collision_test_rect_inside(
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach)
{
    int size = approach->mover_size > 0 ? approach->mover_size : 1;
    return collision_footprint_overlaps(
        src_x, src_z, size, dst_x, dst_z, dst_x + (approach->loc_width > 0 ? approach->loc_width : 1) - 1,
        dst_z + (approach->loc_length > 0 ? approach->loc_length : 1) - 1);
}

/* rsmod RectWithinRangeRouteStrategy: never on the rect, else rect-to-rect
 * Chebyshev distance within range. */
static bool
collision_test_rect_within_range(
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach)
{
    int size = approach->mover_size > 0 ? approach->mover_size : 1;
    int min_x = dst_x;
    int min_z = dst_z;
    int max_x = dst_x + (approach->loc_width > 0 ? approach->loc_width : 1) - 1;
    int max_z = dst_z + (approach->loc_length > 0 ? approach->loc_length : 1) - 1;
    int src_max_x = src_x + size - 1;
    int src_max_z = src_z + size - 1;

    if( collision_footprint_overlaps(src_x, src_z, size, min_x, min_z, max_x, max_z) )
        return false;

    int dx = src_x > max_x ? src_x - max_x : (min_x > src_max_x ? min_x - src_max_x : 0);
    int dz = src_z > max_z ? src_z - max_z : (min_z > src_max_z ? min_z - src_max_z : 0);
    int chebyshev = dx > dz ? dx : dz;
    return chebyshev <= (approach->range > 0 ? approach->range : 1);
}

/* Client-TS tryMove's per-popped-tile arrival tests (Client.ts:6034-6058). */
static bool
collision_test_legacy_shape(
    struct CollisionMap* cm,
    int x,
    int z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach)
{
    int shape = approach->loc_shape;
    int angle = approach->loc_angle;

    if( shape != RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE ) /* locShape !== WALL_STRAIGHT */
    {
        if( (shape < RSCACHE_LOC_SHAPE_WALL_DECOR_OUTSIDE /* WALLDECOR_STRAIGHT_OFFSET (5) */ ||
             shape == RSCACHE_LOC_SHAPE_SCENERY /* CENTREPIECE_STRAIGHT (10) */) &&
            collision_test_wall(cm, x, z, dst_x, dst_z, shape - 1, angle) )
            return true;
        if( shape < RSCACHE_LOC_SHAPE_SCENERY /* CENTREPIECE_STRAIGHT (10) */ &&
            collision_test_wdecor(cm, x, z, dst_x, dst_z, shape - 1, angle) )
            return true;
    }

    if( approach->loc_width != 0 && approach->loc_length != 0 &&
        collision_test_loc(
            cm, x, z, dst_x, dst_z, approach->loc_width, approach->loc_length,
            approach->forceapproach) )
        return true;

    return false;
}

/*
 * Arrival predicate for the flood.
 *
 * Exact-tile shortcut: rsmod / LostCity ReachStrategy.reached opens with
 * `if (exitStrategy != RECTANGLE_EXCLUSIVE && srcX == destX && srcZ == destZ)
 * return true`. Exclusive-rectangle is the only strategy that refuses it —
 * that is what keeps a player from "reaching" an NPC by standing on it.
 * The earlier claim that "rsmod has no such test" described XRSPS, not rsmod.
 */
static bool
collision_flood_arrived(
    struct CollisionMap* cm,
    int x,
    int z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach)
{
    /* null-sentinel: no approach rule: the exact tile */
    if( !approach )
        return x == dst_x && z == dst_z;

    switch( approach->kind )
    {
    case COLL_APPROACH_LEGACY_SHAPE:
        return (x == dst_x && z == dst_z) ||
               collision_test_legacy_shape(cm, x, z, dst_x, dst_z, approach);
    case COLL_APPROACH_WALL:
        return (x == dst_x && z == dst_z) ||
               collision_test_wall(
                   cm, x, z, dst_x, dst_z, approach->loc_shape, approach->loc_angle);
    case COLL_APPROACH_WALL_DECOR:
        return (x == dst_x && z == dst_z) ||
               collision_test_wdecor(
                   cm, x, z, dst_x, dst_z, approach->loc_shape, approach->loc_angle);
    case COLL_APPROACH_RECT_ADJACENT:
        /* reachRectangle = intersects OR adjacent. allow_overlap carries the
         * intersects half; the exact-tile shortcut would bypass allow_overlap=0
         * so it is not applied here. Under exitStrategy RECTANGLE the filler
         * always sets allow_overlap. */
        return collision_test_rect_adjacent(cm, x, z, dst_x, dst_z, approach) ||
               collision_test_rect_across_gap(cm, x, z, dst_x, dst_z, approach);
    case COLL_APPROACH_RECT_INSIDE:
        return (x == dst_x && z == dst_z) ||
               collision_test_rect_inside(x, z, dst_x, dst_z, approach);
    case COLL_APPROACH_RECT_WITHIN_RANGE:
        return collision_test_rect_within_range(x, z, dst_x, dst_z, approach);
    case COLL_APPROACH_RECT_EXCLUSIVE:
        /* No exact-tile shortcut — exclusive means not overlapping. */
        return collision_test_rect_exclusive(cm, x, z, dst_x, dst_z, approach);
    case COLL_APPROACH_EXACT:
    default:
        return x == dst_x && z == dst_z;
    }
}

int
collision_exit_strategy(int loc_shape)
{
    if( loc_shape == -2 )
        return COLL_EXIT_RECTANGLE_EXCLUSIVE;
    if( loc_shape == -1 )
        return COLL_EXIT_NONE;
    if( (loc_shape >= 0 && loc_shape <= 3) || loc_shape == 9 )
        return COLL_EXIT_WALL;
    if( loc_shape < 9 )
        return COLL_EXIT_WALL_DECOR;
    if( (loc_shape >= 10 && loc_shape <= 11) || loc_shape == 22 )
        return COLL_EXIT_RECTANGLE;
    return COLL_EXIT_NONE;
}

void
collision_approach_from_shape(
    int loc_shape,
    int loc_angle,
    int width,
    int length,
    int forceapproach_rotated,
    int mover_size,
    struct CollisionApproach* out)
{
    int exit;

    assert(out);
    memset(out, 0, sizeof(*out));
    out->mover_size = mover_size > 0 ? mover_size : 1;
    out->loc_width = width > 0 ? width : 1;
    out->loc_length = length > 0 ? length : 1;
    out->loc_angle = loc_angle;
    out->loc_shape = loc_shape;
    out->blocked_sides = forceapproach_rotated & 0xf;
    out->forceapproach = forceapproach_rotated & 0xf;

    exit = collision_exit_strategy(loc_shape);
    switch( exit )
    {
    case COLL_EXIT_WALL:
        out->kind = COLL_APPROACH_WALL;
        out->loc_width = 1;
        out->loc_length = 1;
        break;
    case COLL_EXIT_WALL_DECOR:
        out->kind = COLL_APPROACH_WALL_DECOR;
        out->loc_width = 1;
        out->loc_length = 1;
        break;
    case COLL_EXIT_RECTANGLE:
        /* reachRectangle = intersects OR adjacent. */
        out->kind = COLL_APPROACH_RECT_ADJACENT;
        out->allow_overlap = 1;
        break;
    case COLL_EXIT_RECTANGLE_EXCLUSIVE:
        out->kind = COLL_APPROACH_RECT_EXCLUSIVE;
        out->allow_overlap = 0;
        break;
    case COLL_EXIT_NONE:
    default:
        out->kind = COLL_APPROACH_EXACT;
        break;
    }
}

void
collision_nearest_opts_from_model(int nearest_model, struct CollisionNearestOpts* out)
{
    /* Every arm writes every field: `unbounded` is a feature-flag overlay the
     * production callers set afterwards, and a caller that does not (the route
     * tests) must not read stack garbage as "search the whole flood". */
    assert(out);
    switch( nearest_model )
    {
    case TORIRS_NEAREST_NONE:
        /* Client-TS passes tryNearest=false for every interaction tryMove:
         * unreachable is simply no route, and no map flag is drawn. */
        out->range = 0;
        out->max_dist = 0;
        out->rank_by_rect_distance = 0;
        out->unbounded = 0;
        return;

    case TORIRS_NEAREST_BOX10_RECT:
        /* Official OSRS. rev-239 client Statics.method5592, `!arrived` branch:
         *   byte radius = 10; bestCost = bestDist = Integer.MAX_VALUE;
         *   ... if (distMap[lx][lz] >= 100) continue;
         *   cost = dx*dx + dz*dz  (dx/dz measured to the target RECTANGLE)
         *   if (cost < bestCost || (cost == bestCost && dist < bestDist)) ...
         * The same routine is rsmod / LostCity findClosestApproachPoint on the
         * server, which is what actually answers a modern MOVE_GAMECLICK. */
        out->range = 10;
        out->max_dist = 100;
        out->rank_by_rect_distance = 1;
        out->unbounded = 0;
        return;

    case TORIRS_NEAREST_RING3_STEPS:
    default:
        /* Client-TS tryMove: `for (padding = 1; padding < 2; padding++)` over
         * the 3x3 ring, `min = 100`, strictly-lower step count wins. An
         * unrecognised model lands here on purpose — see the header. */
        out->range = 1;
        out->max_dist = 100;
        out->rank_by_rect_distance = 0;
        out->unbounded = 0;
        return;
    }
}

/*
 * One ranked scan of the flood over the box [x0,x1] x [z0,z1]. The body of
 * collision_nearest_fallback, factored out because the unbounded last resort
 * runs the same scan over the whole map.
 */
static int
collision_nearest_scan(
    struct CollisionMap* cm,
    int dst_x,
    int dst_z,
    int x0,
    int x1,
    int z0,
    int z1,
    int rect_w,
    int rect_l,
    int max_dist,
    int rank_by_rect_distance,
    int const* dist_map,
    int* out_x,
    int* out_z)
{
    int best_cost = INT_MAX;
    int best_dist = INT_MAX;
    int found = 0;

    for( int px = x0; px <= x1; px++ )
    {
        for( int pz = z0; pz <= z1; pz++ )
        {
            if( px < 0 || pz < 0 || px >= cm->size_x || pz >= cm->size_z )
                continue;
            int dist = dist_map[collision_map_index_at(cm, px, pz)];
            if( dist >= max_dist )
                continue;

            if( !rank_by_rect_distance )
            {
                /* Reference 3x3 ring: strictly-lower step count wins, so the
                 * first tile at the minimum is kept (scan order is the
                 * reference's px-then-pz). */
                if( dist >= best_dist )
                    continue;
                best_dist = dist;
                *out_x = px;
                *out_z = pz;
                found = 1;
                continue;
            }

            /* XRSPS alternative route: squared distance to the target
             * rectangle first, step count only as a tie-break. */
            int dx = 0;
            if( px < dst_x )
                dx = dst_x - px;
            else if( px > dst_x + rect_w - 1 )
                dx = px - (dst_x + rect_w - 1);
            int dz = 0;
            if( pz < dst_z )
                dz = dst_z - pz;
            else if( pz > dst_z + rect_l - 1 )
                dz = pz - (dst_z + rect_l - 1);
            int cost = dx * dx + dz * dz;

            if( cost < best_cost || (cost == best_cost && dist < best_dist) )
            {
                best_cost = cost;
                best_dist = dist;
                *out_x = px;
                *out_z = pz;
                found = 1;
            }
        }
    }
    return found;
}

/*
 * The unreachable fallback, shared by ground clicks and (under the modern era)
 * interaction clicks. Scans a (2*range+1)-square box around the destination for
 * the best flooded tile and writes it through out_x / out_z. Returns 1 when one
 * was found.
 *
 * Two rankings, because the references rank differently and the choice only
 * makes sense alongside the box size — see struct CollisionNearestOpts.
 *
 * `opts->unbounded` adds a second, non-reference pass over the whole flood when
 * the box came up empty: a click far outside anything walkable then walks as
 * close to it as the map allows instead of doing nothing.
 */
static int
collision_nearest_fallback(
    struct CollisionMap* cm,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach,
    struct CollisionNearestOpts const* opts,
    int const* dist_map,
    int* out_x,
    int* out_z)
{
    assert(opts);
    if( opts->range <= 0 )
        return 0;

    int max_dist = opts->max_dist > 0 ? opts->max_dist : 100;
    int rect_w = approach && approach->loc_width > 0 ? approach->loc_width : 1;
    int rect_l = approach && approach->loc_length > 0 ? approach->loc_length : 1;

    if( collision_nearest_scan(
            cm,
            dst_x,
            dst_z,
            dst_x - opts->range,
            dst_x + opts->range,
            dst_z - opts->range,
            dst_z + opts->range,
            rect_w,
            rect_l,
            max_dist,
            opts->rank_by_rect_distance,
            dist_map,
            out_x,
            out_z) )
        return 1;

    if( !opts->unbounded )
        return 0;

    /* Whole flood, always ranked by distance to the destination — a step-count
     * ranking over an unbounded set answers "the tile next to you". */
    return collision_nearest_scan(
        cm,
        dst_x,
        dst_z,
        0,
        cm->size_x - 1,
        0,
        cm->size_z - 1,
        rect_w,
        rect_l,
        max_dist,
        1,
        dist_map,
        out_x,
        out_z);
}

/* The tile range the flood may expand into: cm->route_window tiles centred on
 * the source (rsmod `baseX = srcX - searchHalfMapSize`), clipped to the map. A
 * window of 0, or one at least as wide as the map, is the whole map — which is
 * what the 2004 client does and why a 104-tile scene sees no difference. */
struct CollisionFloodWindow
{
    int min_x;
    int min_z;
    int max_x; /* inclusive */
    int max_z; /* inclusive */
};

static void
collision_flood_window(
    struct CollisionMap const* cm,
    int src_x,
    int src_z,
    struct CollisionFloodWindow* out)
{
    int half;

    assert(cm && out);
    out->min_x = 0;
    out->min_z = 0;
    out->max_x = cm->size_x - 1;
    out->max_z = cm->size_z - 1;
    if( cm->route_window <= 0 )
        return;

    half = cm->route_window / 2;
    if( src_x - half > out->min_x )
        out->min_x = src_x - half;
    if( src_z - half > out->min_z )
        out->min_z = src_z - half;
    if( src_x - half + cm->route_window - 1 < out->max_x )
        out->max_x = src_x - half + cm->route_window - 1;
    if( src_z - half + cm->route_window - 1 < out->max_z )
        out->max_z = src_z - half + cm->route_window - 1;
}

/* Reference tryMove flood (Client.ts:5860-6008 ground-click arrival): fills
 * dir_map with the DirectionFlag toward each tile's parent and dist_map with
 * step counts, stopping early when a tile satisfies `approach` (or is the exact
 * destination when approach is NULL). The arrival tile is written to
 * *out_arrive_x/z. All four scratch arrays are size_x*size_z ints. Returns 1
 * when arrival was reached; on 0 the maps are fully flooded (needed for the
 * try-nearest fallback).
 *
 * Expansion is confined to the router's window (above), so the reachable set is
 * the mover's neighbourhood rather than "however much scene is loaded". */
/*
 * One flood step from (x, z) by (dx, dz) for a mover `size` tiles square.
 * Size 1 is the 2004 client's own per-direction test (can_step_*); bigger is
 * rsmod StepValidator.canTravel over the whole footprint (corners + edge), the
 * step test a size-N npc's own movement already makes -- so a route never
 * asks it to stand anywhere its footprint cannot.
 *
 * `enter_block` (size 1 only) is the occupancy a 1-tile mover's own step
 * refuses on top of that test: the tile it enters and, on a diagonal, both
 * tiles it cuts past -- rsmod's canTravel for size 1 with that extra flag.
 * A player's route passes `COLL_FLAG_BLOCK_NPC_AND_PLAYERS`, the bit a
 * `blockwalk=all` npc stamps and `player_travel_extra` already refuses, so
 * the route goes around such an npc instead of into it.
 */
static int
collision_flood_step(
    struct CollisionMap* cm,
    int x,
    int z,
    int dx,
    int dz,
    int size,
    int extra_flag,
    int coll_type,
    int enter_block)
{
    if( size > 1 )
        return collision_map_can_travel_typed(cm, x, z, dx, dz, size, extra_flag, coll_type);
    if( enter_block != 0 )
    {
        if( collision_map_tile(cm, x + dx, z + dz) & enter_block )
            return 0;
        if( dx != 0 && dz != 0 &&
            ((collision_map_tile(cm, x + dx, z) & enter_block) ||
             (collision_map_tile(cm, x, z + dz) & enter_block)) )
            return 0;
    }
    if( dx == -1 && dz == 0 )
        return collision_map_can_step_west(cm, x, z);
    if( dx == 1 && dz == 0 )
        return collision_map_can_step_east(cm, x, z);
    if( dx == 0 && dz == -1 )
        return collision_map_can_step_south(cm, x, z);
    if( dx == 0 && dz == 1 )
        return collision_map_can_step_north(cm, x, z);
    if( dx == -1 && dz == -1 )
        return collision_map_can_step_diagonal_south_west(cm, x, z);
    if( dx == 1 && dz == -1 )
        return collision_map_can_step_diagonal_south_east(cm, x, z);
    if( dx == -1 && dz == 1 )
        return collision_map_can_step_diagonal_north_west(cm, x, z);
    assert(dx == 1 && dz == 1);
    return collision_map_can_step_diagonal_north_east(cm, x, z);
}

static int
collision_flood(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach,
    int mover_size,
    int extra_flag,
    int coll_type,
    int enter_block,
    int* dir_map,
    int* dist_map,
    int* queue_x,
    int* queue_z,
    int* out_arrive_x,
    int* out_arrive_z)
{
    const int buf_size = cm->size_x * cm->size_z;
    struct CollisionFloodWindow win;

    collision_flood_window(cm, src_x, src_z, &win);

    memset(dir_map, 0, (size_t)buf_size * sizeof(int));
    for( int i = 0; i < buf_size; i++ )
        dist_map[i] = 99999999;

    int src_idx = collision_map_index_at(cm, src_x, src_z);
    dir_map[src_idx] = 99;
    dist_map[src_idx] = 0;

    int steps = 0;
    int length = 0;
    queue_x[steps] = src_x;
    queue_z[steps++] = src_z;

    while( length != steps )
    {
        int x = queue_x[length];
        int z = queue_z[length];
        length = (length + 1) % buf_size;

        if( collision_flood_arrived(cm, x, z, dst_x, dst_z, approach) )
        {
            if( out_arrive_x )
                *out_arrive_x = x;
            if( out_arrive_z )
                *out_arrive_z = z;
            return 1;
        }

        int next_cost = dist_map[collision_map_index_at(cm, x, z)] + 1;
        int idx = 0;

        if( x - 1 >= win.min_x && collision_flood_step(cm, x, z, -1, 0, mover_size, extra_flag, coll_type, enter_block) )
        {
            idx = collision_map_index_at(cm, x - 1, z);
            if( dir_map[idx] == 0 )
            {
                queue_x[steps] = x - 1;
                queue_z[steps] = z;
                steps = (steps + 1) % buf_size;
                dir_map[idx] = DIR_EAST;
                dist_map[idx] = next_cost;
            }
        }

        if( x + 1 <= win.max_x && collision_flood_step(cm, x, z, 1, 0, mover_size, extra_flag, coll_type, enter_block) )
        {
            idx = collision_map_index_at(cm, x + 1, z);
            if( dir_map[idx] == 0 )
            {
                queue_x[steps] = x + 1;
                queue_z[steps] = z;
                steps = (steps + 1) % buf_size;
                dir_map[idx] = DIR_WEST;
                dist_map[idx] = next_cost;
            }
        }

        if( z - 1 >= win.min_z && collision_flood_step(cm, x, z, 0, -1, mover_size, extra_flag, coll_type, enter_block) )
        {
            idx = collision_map_index_at(cm, x, z - 1);
            if( dir_map[idx] == 0 )
            {
                queue_x[steps] = x;
                queue_z[steps] = z - 1;
                steps = (steps + 1) % buf_size;
                dir_map[idx] = DIR_NORTH;
                dist_map[idx] = next_cost;
            }
        }

        if( z + 1 <= win.max_z && collision_flood_step(cm, x, z, 0, 1, mover_size, extra_flag, coll_type, enter_block) )
        {
            idx = collision_map_index_at(cm, x, z + 1);
            if( dir_map[idx] == 0 )
            {
                queue_x[steps] = x;
                queue_z[steps] = z + 1;
                steps = (steps + 1) % buf_size;
                dir_map[idx] = DIR_SOUTH;
                dist_map[idx] = next_cost;
            }
        }

        if( x - 1 >= win.min_x && z - 1 >= win.min_z &&
            collision_flood_step(cm, x, z, -1, -1, mover_size, extra_flag, coll_type, enter_block) )
        {
            idx = collision_map_index_at(cm, x - 1, z - 1);
            if( dir_map[idx] == 0 )
            {
                queue_x[steps] = x - 1;
                queue_z[steps] = z - 1;
                steps = (steps + 1) % buf_size;
                dir_map[idx] = DIR_NORTH_EAST;
                dist_map[idx] = next_cost;
            }
        }
        if( x + 1 <= win.max_x && z - 1 >= win.min_z &&
            collision_flood_step(cm, x, z, 1, -1, mover_size, extra_flag, coll_type, enter_block) )
        {
            idx = collision_map_index_at(cm, x + 1, z - 1);
            if( dir_map[idx] == 0 )
            {
                queue_x[steps] = x + 1;
                queue_z[steps] = z - 1;
                steps = (steps + 1) % buf_size;
                dir_map[idx] = DIR_NORTH_WEST;
                dist_map[idx] = next_cost;
            }
        }
        if( x - 1 >= win.min_x && z + 1 <= win.max_z &&
            collision_flood_step(cm, x, z, -1, 1, mover_size, extra_flag, coll_type, enter_block) )
        {
            idx = collision_map_index_at(cm, x - 1, z + 1);
            if( dir_map[idx] == 0 )
            {
                queue_x[steps] = x - 1;
                queue_z[steps] = z + 1;
                steps = (steps + 1) % buf_size;
                dir_map[idx] = DIR_SOUTH_EAST;
                dist_map[idx] = next_cost;
            }
        }
        if( x + 1 <= win.max_x && z + 1 <= win.max_z &&
            collision_flood_step(cm, x, z, 1, 1, mover_size, extra_flag, coll_type, enter_block) )
        {
            idx = collision_map_index_at(cm, x + 1, z + 1);
            if( dir_map[idx] == 0 )
            {
                queue_x[steps] = x + 1;
                queue_z[steps] = z + 1;
                steps = (steps + 1) % buf_size;
                dir_map[idx] = DIR_SOUTH_WEST;
                dist_map[idx] = next_cost;
            }
        }
    }
    return 0;
}

/* Backtrace a flooded dir_map from the arrival tile toward the source, writing
 * route[0] = arrival tile and one entry per direction change, ascending toward
 * the source (the source tile itself is never stored — reference routeX/routeZ
 * layout). Returns route length (>= 1), or -1 on overflow of max_route. */
static int
collision_route_backtrace(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int end_x,
    int end_z,
    int const* dir_map,
    int* route_x,
    int* route_z,
    int max_route)
{
    int x = end_x;
    int z = end_z;
    int length = 0;
    route_x[length] = x;
    route_z[length++] = z;

    int dir = dir_map[collision_map_index_at(cm, x, z)];
    int next = dir;
    while( x != src_x || z != src_z )
    {
        if( next != dir )
        {
            dir = next;
            if( length >= max_route )
                return -1;
            route_x[length] = x;
            route_z[length++] = z;
        }

        if( (next & DIR_EAST) != 0 )
            x++;
        else if( (next & DIR_WEST) != 0 )
            x--;
        if( (next & DIR_NORTH) != 0 )
            z++;
        else if( (next & DIR_SOUTH) != 0 )
            z--;

        next = dir_map[collision_map_index_at(cm, x, z)];
    }
    return length;
}

int
collision_map_bfs_path(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    int* path_x,
    int* path_z,
    int max_path)
{
    return collision_map_route_tiles(
        cm, src_x, src_z, dst_x, dst_z, NULL, NULL, path_x, path_z, max_path, NULL, NULL, NULL);
}

/*
 * Backtrace every tile from arrival toward the source into a heap buffer, then
 * emit the first min(len, max_path) tiles in walk order (source end first).
 *
 * Truncating at the destination end is the load-bearing property: an over-long
 * path must still start on a tile adjacent to the mover, or the next step is
 * not a legal direction and the walk aborts. The previous fixed 256-entry
 * scratch truncated at the source end and produced exactly that failure on any
 * route longer than the caller's budget.
 */
static int
collision_tiles_backtrace(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int end_x,
    int end_z,
    int const* dir_map,
    int* path_x,
    int* path_z,
    int max_path)
{
    const int buf_size = cm->size_x * cm->size_z;
    int* tmp_x;
    int* tmp_z;
    int path_len = 0;
    int n;
    int trace_x = end_x;
    int trace_z = end_z;

    if( max_path <= 0 )
        return 0;
    if( end_x == src_x && end_z == src_z )
        return 0;

    /* Route scratch: one mark, released by the rewind before returning. */
    struct ToriMem_Group* frame = ToriMem_Frame();
    struct ToriMem_Mark scratch = ToriMem_Mark(frame);
    tmp_x = ToriMem_Alloc(frame, (size_t)buf_size * sizeof(int));
    tmp_z = ToriMem_Alloc(frame, (size_t)buf_size * sizeof(int));

    while( path_len < buf_size && (trace_x != src_x || trace_z != src_z) )
    {
        int dir = dir_map[collision_map_index_at(cm, trace_x, trace_z)];
        tmp_x[path_len] = trace_x;
        tmp_z[path_len] = trace_z;
        path_len++;

        if( (dir & DIR_EAST) != 0 )
            trace_x++;
        else if( (dir & DIR_WEST) != 0 )
            trace_x--;
        if( (dir & DIR_NORTH) != 0 )
            trace_z++;
        else if( (dir & DIR_SOUTH) != 0 )
            trace_z--;
    }

    /* path_len tiles, dest-first in tmp. Walk order is the reverse; keep the
     * source end when truncating. */
    n = path_len < max_path ? path_len : max_path;
    for( int i = 0; i < n; i++ )
    {
        path_x[i] = tmp_x[path_len - 1 - i];
        path_z[i] = tmp_z[path_len - 1 - i];
    }

    ToriMem_Rewind(frame, scratch);
    return n;
}

int
collision_map_reached(
    struct CollisionMap* cm,
    int x,
    int z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach)
{
    return collision_flood_arrived(cm, x, z, dst_x, dst_z, approach) ? 1 : 0;
}

/*
 * Route cost, read by the embedded server's tick breakdown (torirs_server_world.c).
 *
 * A flood is the one unbounded thing a game tick does -- it scales with the
 * whole collision map, not with the distance walked -- so when a tick runs long
 * the first question is how many of these it ran and how wide they were. Two
 * clock reads per flood are far below the flood itself, so this is always on
 * rather than gated; nothing reads it unless the breakdown is.
 */
uint64_t g_collision_route_us;
int g_collision_route_calls;
int g_collision_route_tiles;

static uint64_t
route_now_us(void)
{
    struct timespec ts;

    if( clock_gettime(CLOCK_MONOTONIC, &ts) != 0 )
        return 0;
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static int
route_tiles_impl(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach,
    int mover_size,
    int extra_flag,
    int coll_type,
    int enter_block,
    struct CollisionNearestOpts const* nearest,
    int* path_x,
    int* path_z,
    int max_path,
    int* out_used_nearest,
    int* out_arrive_x,
    int* out_arrive_z)
{
    const int buf_size = cm->size_x * cm->size_z;
    int end_x = dst_x;
    int end_z = dst_z;
    int arrived;
    int n;
    int* dir_map;
    int* dist_map;
    int* queue_x;
    int* queue_z;

    if( out_used_nearest )
        *out_used_nearest = 0;
    if( max_path < 0 )
        return -1;
    assert(cm);
    assert(path_x);
    assert(path_z);
    if( src_x < 0 || src_z < 0 || src_x >= cm->size_x || src_z >= cm->size_z || dst_x < 0 ||
        dst_z < 0 || dst_x >= cm->size_x || dst_z >= cm->size_z )
        return -1;

    if( collision_flood_arrived(cm, src_x, src_z, dst_x, dst_z, approach) )
    {
        if( out_arrive_x )
            *out_arrive_x = src_x;
        if( out_arrive_z )
            *out_arrive_z = src_z;
        return 0;
    }

    /* About 170 KB at a 104x104 scene, every step and click: FRAME scratch,
     * released by the rewind on each way out. */
    struct ToriMem_Group* frame = ToriMem_Frame();
    struct ToriMem_Mark scratch = ToriMem_Mark(frame);
    dir_map = ToriMem_Alloc(frame, (size_t)buf_size * sizeof(int));
    dist_map = ToriMem_Alloc(frame, (size_t)buf_size * sizeof(int));
    queue_x = ToriMem_Alloc(frame, (size_t)buf_size * sizeof(int));
    queue_z = ToriMem_Alloc(frame, (size_t)buf_size * sizeof(int));

    arrived = collision_flood(
        cm, src_x, src_z, dst_x, dst_z, approach, mover_size, extra_flag, coll_type, enter_block,
        dir_map, dist_map, queue_x, queue_z, &end_x, &end_z);

    /* `nearest` NULL is "no fallback" (collision_map.h); the helper asserts it. */
    if( !arrived && nearest &&
        collision_nearest_fallback(cm, dst_x, dst_z, approach, nearest, dist_map, &end_x, &end_z) )
    {
        arrived = 1;
        if( out_used_nearest )
            *out_used_nearest = 1;
    }

    if( !arrived )
    {
        ToriMem_Rewind(frame, scratch);
        return -1;
    }

    if( out_arrive_x )
        *out_arrive_x = end_x;
    if( out_arrive_z )
        *out_arrive_z = end_z;

    n = collision_tiles_backtrace(cm, src_x, src_z, end_x, end_z, dir_map, path_x, path_z, max_path);

    ToriMem_Rewind(frame, scratch);
    return n;
}

int
collision_map_route_tiles(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach,
    struct CollisionNearestOpts const* nearest,
    int* path_x,
    int* path_z,
    int max_path,
    int* out_used_nearest,
    int* out_arrive_x,
    int* out_arrive_z)
{
    return collision_map_route_tiles_blocked(cm, src_x, src_z, dst_x, dst_z, approach, nearest, 0,
                                             path_x, path_z, max_path, out_used_nearest,
                                             out_arrive_x, out_arrive_z);
}

int
collision_map_route_tiles_blocked(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach,
    struct CollisionNearestOpts const* nearest,
    int enter_block,
    int* path_x,
    int* path_z,
    int max_path,
    int* out_used_nearest,
    int* out_arrive_x,
    int* out_arrive_z)
{
    uint64_t t0 = route_now_us();
    int n = route_tiles_impl(cm, src_x, src_z, dst_x, dst_z, approach, 1, 0, COLL_TYPE_NORMAL,
                             enter_block, nearest, path_x, path_z, max_path, out_used_nearest,
                             out_arrive_x, out_arrive_z);

    g_collision_route_us += route_now_us() - t0;
    g_collision_route_calls++;
    if( cm )
        g_collision_route_tiles += cm->size_x * cm->size_z;
    return n;
}

int
collision_map_route_tiles_sized(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach,
    int mover_size,
    int extra_flag,
    int coll_type,
    int* path_x,
    int* path_z,
    int max_path,
    int* out_arrive_x,
    int* out_arrive_z)
{
    uint64_t t0;
    int n;

    assert(cm);
    assert(approach);
    assert(mover_size >= 1);
    assert(approach->mover_size == mover_size);
    t0 = route_now_us();
    /* No nearest fallback: a mover that cannot reach the target's reach does
     * not walk somewhere else instead. */
    n = route_tiles_impl(cm, src_x, src_z, dst_x, dst_z, approach, mover_size, extra_flag,
                         coll_type, 0, NULL, path_x, path_z, max_path, NULL, out_arrive_x,
                         out_arrive_z);
    g_collision_route_us += route_now_us() - t0;
    g_collision_route_calls++;
    g_collision_route_tiles += cm->size_x * cm->size_z;
    return n;
}

int
collision_map_try_route(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionNearestOpts const* nearest,
    int* route_x,
    int* route_z,
    int max_route,
    int* out_used_nearest)
{
    const int buf_size = cm->size_x * cm->size_z;
    int end_x = dst_x;
    int end_z = dst_z;

    if( out_used_nearest )
        *out_used_nearest = 0;
    if( src_x < 0 || src_z < 0 || src_x >= cm->size_x || src_z >= cm->size_z || dst_x < 0 ||
        dst_z < 0 || dst_x >= cm->size_x || dst_z >= cm->size_z )
        return -1;

    struct ToriMem_Group* frame = ToriMem_Frame();
    struct ToriMem_Mark scratch = ToriMem_Mark(frame);
    int* dir_map = ToriMem_Alloc(frame, (size_t)buf_size * sizeof(int));
    int* dist_map = ToriMem_Alloc(frame, (size_t)buf_size * sizeof(int));
    int* queue_x = ToriMem_Alloc(frame, (size_t)buf_size * sizeof(int));
    int* queue_z = ToriMem_Alloc(frame, (size_t)buf_size * sizeof(int));

    int arrived = collision_flood(
        cm, src_x, src_z, dst_x, dst_z, NULL, 1, 0, COLL_TYPE_NORMAL, 0, dir_map, dist_map,
        queue_x, queue_z, NULL, NULL);

    /* The ground/minimap unreachable fallback. Which model this is belongs to
     * the caller's era table (ground_click_nearest_model), not to the router —
     * the 2004 client's 3x3 ring and the official 21x21 rect search are both
     * "walk as close as you can" and they disagree on most real clicks. */
    /* `nearest` NULL is "no fallback" (collision_map.h); the helper asserts it. */
    if( !arrived && nearest &&
        collision_nearest_fallback(cm, dst_x, dst_z, NULL, nearest, dist_map, &end_x, &end_z) )
    {
        arrived = 1;
        if( out_used_nearest )
            *out_used_nearest = 1;
    }

    int length = arrived
        ? collision_route_backtrace(cm, src_x, src_z, end_x, end_z, dir_map, route_x, route_z, max_route)
        : -1;

    ToriMem_Rewind(frame, scratch);
    return length;
}

int
collision_map_try_route_op(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach,
    struct CollisionNearestOpts const* nearest,
    int* route_x,
    int* route_z,
    int max_route,
    int* out_used_nearest)
{
    const int buf_size = cm->size_x * cm->size_z;

    if( out_used_nearest )
        *out_used_nearest = 0;
    if( src_x < 0 || src_z < 0 || src_x >= cm->size_x || src_z >= cm->size_z || dst_x < 0 ||
        dst_z < 0 || dst_x >= cm->size_x || dst_z >= cm->size_z )
        return -1;

    struct ToriMem_Group* frame = ToriMem_Frame();
    struct ToriMem_Mark scratch = ToriMem_Mark(frame);
    int* dir_map = ToriMem_Alloc(frame, (size_t)buf_size * sizeof(int));
    int* dist_map = ToriMem_Alloc(frame, (size_t)buf_size * sizeof(int));
    int* queue_x = ToriMem_Alloc(frame, (size_t)buf_size * sizeof(int));
    int* queue_z = ToriMem_Alloc(frame, (size_t)buf_size * sizeof(int));

    /* Arrival is whichever approach tile the flood reaches first (or the exact
     * tile). Client-TS passes tryNearest = false for every type-2 tryMove, so
     * with `nearest` NULL/range 0 an unreachable target yields no route at all
     * — the reference behaviour. The modern era supplies the XRSPS
     * alternative-route box instead. */
    int end_x = dst_x;
    int end_z = dst_z;
    int arrived = collision_flood(
        cm, src_x, src_z, dst_x, dst_z, approach, 1, 0, COLL_TYPE_NORMAL, 0, dir_map, dist_map,
        queue_x, queue_z, &end_x, &end_z);

    /* `nearest` NULL is "no fallback" (collision_map.h); the helper asserts it. */
    if( !arrived && nearest &&
        collision_nearest_fallback(cm, dst_x, dst_z, approach, nearest, dist_map, &end_x, &end_z) )
    {
        arrived = 1;
        if( out_used_nearest )
            *out_used_nearest = 1;
    }

    int length = arrived
        ? collision_route_backtrace(cm, src_x, src_z, end_x, end_z, dir_map, route_x, route_z, max_route)
        : -1;

    ToriMem_Rewind(frame, scratch);
    return length;
}

/* =========================================================================
 * Line of sight / line of walk — rsmod LineValidator.rayCastLine
 * ========================================================================= */

/* Fixed-point helpers: tiles << 16, HALF_TILE = 0x8000. */
#define COLL_HALF_TILE 0x8000

static int
collision_scale_up(int tiles)
{
    /* A multiply, not a shift: a negative delta shifted left is undefined
     * (UBSan, 2026-10-09) and the ray caster passes negative deltas. */
    return tiles * 65536;
}

static int
collision_scale_down(int tiles)
{
    return tiles >> 16;
}

int
collision_line_coordinate(
    int a,
    int b,
    int size)
{
    if( a >= b )
        return a;
    if( a + size - 1 <= b )
        return a + size - 1;
    return b;
}

static int
collision_is_flagged(
    struct CollisionMap* cm,
    int x,
    int z,
    int masks)
{
    if( x < 0 || z < 0 || x >= cm->size_x || z >= cm->size_z )
        return 1;
    return (cm->flags[collision_map_index_at(cm, x, z)] & masks) != COLL_FLAG_OPEN;
}

static int
collision_ray_cast(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dest_x,
    int dest_z,
    int src_width,
    int src_height,
    int dest_width,
    int dest_height,
    int flag_west,
    int flag_east,
    int flag_south,
    int flag_north,
    int flag_loc,
    int flag_proj,
    int los)
{
    int start_x = collision_line_coordinate(src_x, dest_x, src_width);
    int start_z = collision_line_coordinate(src_z, dest_z, src_height);
    int end_x = collision_line_coordinate(dest_x, src_x, dest_width);
    int end_z = collision_line_coordinate(dest_z, src_z, dest_height);
    int delta_x;
    int delta_z;
    int abs_dx;
    int abs_dz;
    int travel_east;
    int travel_north;
    int x_flags;
    int z_flags;

    assert(cm);
    assert(src_width >= 1 && src_height >= 1);
    assert(dest_width >= 1 && dest_height >= 1);

    if( start_x == end_x && start_z == end_z )
        return 1;

    if( los && collision_is_flagged(cm, start_x, start_z, flag_loc) )
        return 0;

    delta_x = end_x - start_x;
    delta_z = end_z - start_z;
    abs_dx = delta_x < 0 ? -delta_x : delta_x;
    abs_dz = delta_z < 0 ? -delta_z : delta_z;
    travel_east = delta_x >= 0;
    travel_north = delta_z >= 0;
    x_flags = travel_east ? flag_west : flag_east;
    z_flags = travel_north ? flag_south : flag_north;

    if( abs_dx > abs_dz )
    {
        int offset_x = travel_east ? 1 : -1;
        int offset_z = travel_north ? 0 : -1;
        int scaled_z = collision_scale_up(start_z) + COLL_HALF_TILE + offset_z;
        int tangent = abs_dx == 0 ? 0 : (collision_scale_up(delta_z) / abs_dx);
        int curr_x = start_x;

        while( curr_x != end_x )
        {
            int curr_z;
            int next_z;

            curr_x += offset_x;
            curr_z = collision_scale_down(scaled_z);
            if( los && curr_x == end_x && curr_z == end_z )
                x_flags &= ~flag_proj;
            if( collision_is_flagged(cm, curr_x, curr_z, x_flags) )
                return 0;

            scaled_z += tangent;
            next_z = collision_scale_down(scaled_z);
            if( los && curr_x == end_x && next_z == end_z )
                z_flags &= ~flag_proj;
            if( next_z != curr_z && collision_is_flagged(cm, curr_x, next_z, z_flags) )
                return 0;
        }
    }
    else
    {
        int offset_x = travel_east ? 0 : -1;
        int offset_z = travel_north ? 1 : -1;
        int scaled_x = collision_scale_up(start_x) + COLL_HALF_TILE + offset_x;
        int tangent = abs_dz == 0 ? 0 : (collision_scale_up(delta_x) / abs_dz);
        int curr_z = start_z;

        while( curr_z != end_z )
        {
            int curr_x;
            int next_x;

            curr_z += offset_z;
            curr_x = collision_scale_down(scaled_x);
            if( los && curr_x == end_x && curr_z == end_z )
                z_flags &= ~flag_proj;
            if( collision_is_flagged(cm, curr_x, curr_z, z_flags) )
                return 0;

            scaled_x += tangent;
            next_x = collision_scale_down(scaled_x);
            if( los && next_x == end_x && curr_z == end_z )
                x_flags &= ~flag_proj;
            if( next_x != curr_x && collision_is_flagged(cm, next_x, curr_z, x_flags) )
                return 0;
        }
    }

    return 1;
}

int
collision_map_line_of_sight(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dest_x,
    int dest_z,
    int src_width,
    int src_height,
    int dest_width,
    int dest_height,
    int extra_flag)
{
    return collision_ray_cast(
        cm, src_x, src_z, dest_x, dest_z, src_width, src_height, dest_width, dest_height,
        COLL_FLAG_SIGHT_BLOCKED_WEST | extra_flag, COLL_FLAG_SIGHT_BLOCKED_EAST | extra_flag,
        COLL_FLAG_SIGHT_BLOCKED_SOUTH | extra_flag, COLL_FLAG_SIGHT_BLOCKED_NORTH | extra_flag,
        COLL_FLAG_LOC | extra_flag, COLL_FLAG_LOC_PROJ_BLOCKER | extra_flag, 1);
}

int
collision_map_line_of_walk(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dest_x,
    int dest_z,
    int src_width,
    int src_height,
    int dest_width,
    int dest_height,
    int extra_flag)
{
    /*
     * Walk masks: WALK_BLOCKED_WEST == BLOCK_EAST, WALK_BLOCKED_EAST ==
     * BLOCK_WEST, WALK_BLOCKED_SOUTH == BLOCK_NORTH, WALK_BLOCKED_NORTH ==
     * BLOCK_SOUTH. Compile-time pinned so a flag-layout change cannot silently
     * break LoW.
     */
    _Static_assert(
        COLL_FLAG_BLOCK_EAST == (COLL_FLAG_WALL_WEST | COLL_FLAG_WALK_BLOCKED),
        "WALK_BLOCKED_WEST must equal BLOCK_EAST");
    _Static_assert(
        COLL_FLAG_BLOCK_WEST == (COLL_FLAG_WALL_EAST | COLL_FLAG_WALK_BLOCKED),
        "WALK_BLOCKED_EAST must equal BLOCK_WEST");
    _Static_assert(
        COLL_FLAG_BLOCK_NORTH == (COLL_FLAG_WALL_SOUTH | COLL_FLAG_WALK_BLOCKED),
        "WALK_BLOCKED_SOUTH must equal BLOCK_NORTH");
    _Static_assert(
        COLL_FLAG_BLOCK_SOUTH == (COLL_FLAG_WALL_NORTH | COLL_FLAG_WALK_BLOCKED),
        "WALK_BLOCKED_NORTH must equal BLOCK_SOUTH");

    return collision_ray_cast(
        cm, src_x, src_z, dest_x, dest_z, src_width, src_height, dest_width, dest_height,
        COLL_FLAG_BLOCK_EAST | extra_flag, COLL_FLAG_BLOCK_WEST | extra_flag,
        COLL_FLAG_BLOCK_NORTH | extra_flag, COLL_FLAG_BLOCK_SOUTH | extra_flag,
        COLL_FLAG_LOC | extra_flag, COLL_FLAG_LOC_PROJ_BLOCKER | extra_flag, 0);
}

static int
collision_footprints_intersect(
    int ax,
    int az,
    int aw,
    int ah,
    int bx,
    int bz,
    int bw,
    int bh)
{
    return !(bx >= ax + aw || bx + bw <= ax || bz >= az + ah || bz + bh <= az);
}

int
collision_map_approached(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dest_x,
    int dest_z,
    int src_width,
    int src_height,
    int dest_width,
    int dest_height)
{
    assert(cm);
    if( collision_footprints_intersect(
            src_x, src_z, src_width, src_height, dest_x, dest_z, dest_width, dest_height) )
        return 0;
    return collision_map_line_of_sight(
        cm, src_x, src_z, dest_x, dest_z, src_width, src_height, dest_width, dest_height,
        COLL_FLAG_BLOCK_NPC_AND_PLAYERS);
}

int
collision_map_approached_symmetric(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dest_x,
    int dest_z,
    int src_width,
    int src_height,
    int dest_width,
    int dest_height)
{
    assert(cm);
    if( !collision_map_approached(
            cm, src_x, src_z, dest_x, dest_z, src_width, src_height, dest_width, dest_height) )
        return 0;
    return collision_map_approached(
        cm, dest_x, dest_z, src_x, src_z, dest_width, dest_height, src_width, src_height);
}

/* =========================================================================
 * Entity occupancy — rsmod CollisionEngine.changeSquare
 * ========================================================================= */

void
collision_map_change_square(
    struct CollisionMap* cm,
    int tile_x,
    int tile_z,
    int size,
    int mask,
    int add)
{
    int area;
    int i;

    assert(cm);
    assert(size >= 1);
    assert(mask != 0);

    area = size * size;
    for( i = 0; i < area; i++ )
    {
        int dx = tile_x + (i % size);
        int dz = tile_z + (i / size);
        if( add )
            collision_map_add(cm, dx, dz, mask);
        else
            collision_map_remove(cm, dx, dz, mask);
    }
}

/* =========================================================================
 * Step validator — rsmod StepValidator.canTravel (size 1 primary path)
 * ========================================================================= */

static int
collision_tile_open(
    struct CollisionMap* cm,
    int coll_type,
    int x,
    int z,
    int masks)
{
    if( x < 0 || z < 0 || x >= cm->size_x || z >= cm->size_z )
        return 0;
    return collision_can_move(coll_type, cm->flags[collision_map_index_at(cm, x, z)], masks);
}

int
collision_map_can_travel(
    struct CollisionMap* cm,
    int x,
    int z,
    int offset_x,
    int offset_z,
    int size,
    int extra_flag)
{
    return collision_map_can_travel_typed(
        cm, x, z, offset_x, offset_z, size, extra_flag, COLL_TYPE_NORMAL);
}

int
collision_map_can_travel_typed(
    struct CollisionMap* cm,
    int x,
    int z,
    int offset_x,
    int offset_z,
    int size,
    int extra_flag,
    int coll_type)
{
    assert(cm);
    assert(size >= 1);

    /* Size > 1 is supported for the composites the plan requires, but NPCs /
     * players today are size 1 through the naive pathfinder. */
    if( size == 1 )
    {
        if( offset_x == 0 && offset_z == -1 )
            return collision_tile_open(cm, coll_type, x, z - 1, COLL_FLAG_BLOCK_SOUTH | extra_flag);
        if( offset_x == 0 && offset_z == 1 )
            return collision_tile_open(cm, coll_type, x, z + 1, COLL_FLAG_BLOCK_NORTH | extra_flag);
        if( offset_x == -1 && offset_z == 0 )
            return collision_tile_open(cm, coll_type, x - 1, z, COLL_FLAG_BLOCK_WEST | extra_flag);
        if( offset_x == 1 && offset_z == 0 )
            return collision_tile_open(cm, coll_type, x + 1, z, COLL_FLAG_BLOCK_EAST | extra_flag);
        if( offset_x == -1 && offset_z == -1 )
            return collision_tile_open(cm, coll_type, x - 1, z - 1, COLL_FLAG_BLOCK_SOUTH_WEST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x - 1, z, COLL_FLAG_BLOCK_WEST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x, z - 1, COLL_FLAG_BLOCK_SOUTH | extra_flag);
        if( offset_x == -1 && offset_z == 1 )
            return collision_tile_open(cm, coll_type, x - 1, z + 1, COLL_FLAG_BLOCK_NORTH_WEST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x - 1, z, COLL_FLAG_BLOCK_WEST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x, z + 1, COLL_FLAG_BLOCK_NORTH | extra_flag);
        if( offset_x == 1 && offset_z == -1 )
            return collision_tile_open(cm, coll_type, x + 1, z - 1, COLL_FLAG_BLOCK_SOUTH_EAST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x + 1, z, COLL_FLAG_BLOCK_EAST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x, z - 1, COLL_FLAG_BLOCK_SOUTH | extra_flag);
        if( offset_x == 1 && offset_z == 1 )
            return collision_tile_open(cm, coll_type, x + 1, z + 1, COLL_FLAG_BLOCK_NORTH_EAST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x + 1, z, COLL_FLAG_BLOCK_EAST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x, z + 1, COLL_FLAG_BLOCK_NORTH | extra_flag);
        return 0;
    }

    if( size == 2 )
    {
        if( offset_x == 0 && offset_z == -1 )
            return collision_tile_open(cm, coll_type, x, z - 1, COLL_FLAG_BLOCK_SOUTH_WEST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x + 1, z - 1, COLL_FLAG_BLOCK_SOUTH_EAST | extra_flag);
        if( offset_x == 0 && offset_z == 1 )
            return collision_tile_open(cm, coll_type, x, z + 2, COLL_FLAG_BLOCK_NORTH_WEST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x + 1, z + 2, COLL_FLAG_BLOCK_NORTH_EAST | extra_flag);
        if( offset_x == -1 && offset_z == 0 )
            return collision_tile_open(cm, coll_type, x - 1, z, COLL_FLAG_BLOCK_SOUTH_WEST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x - 1, z + 1, COLL_FLAG_BLOCK_NORTH_WEST | extra_flag);
        if( offset_x == 1 && offset_z == 0 )
            return collision_tile_open(cm, coll_type, x + 2, z, COLL_FLAG_BLOCK_SOUTH_EAST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x + 2, z + 1, COLL_FLAG_BLOCK_NORTH_EAST | extra_flag);
        /* Diagonals for size 2: three-tile check via the size-1 style on the
         * leading corner plus the two cardinals — matches StepValidator. */
        if( offset_x == -1 && offset_z == -1 )
            return collision_tile_open(cm, coll_type, x - 1, z - 1, COLL_FLAG_BLOCK_SOUTH_WEST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x - 1, z, COLL_FLAG_BLOCK_NORTH_AND_SOUTH_EAST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x, z - 1, COLL_FLAG_BLOCK_NORTH_EAST_AND_WEST | extra_flag);
        if( offset_x == -1 && offset_z == 1 )
            return collision_tile_open(cm, coll_type, x - 1, z + 2, COLL_FLAG_BLOCK_NORTH_WEST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x - 1, z + 1, COLL_FLAG_BLOCK_NORTH_AND_SOUTH_EAST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x, z + 2, COLL_FLAG_BLOCK_SOUTH_EAST_AND_WEST | extra_flag);
        if( offset_x == 1 && offset_z == -1 )
            return collision_tile_open(cm, coll_type, x + 2, z - 1, COLL_FLAG_BLOCK_SOUTH_EAST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x + 2, z, COLL_FLAG_BLOCK_NORTH_AND_SOUTH_WEST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x + 1, z - 1, COLL_FLAG_BLOCK_NORTH_EAST_AND_WEST | extra_flag);
        if( offset_x == 1 && offset_z == 1 )
            return collision_tile_open(cm, coll_type, x + 2, z + 2, COLL_FLAG_BLOCK_NORTH_EAST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x + 2, z + 1, COLL_FLAG_BLOCK_NORTH_AND_SOUTH_WEST | extra_flag) &&
                   collision_tile_open(cm, coll_type, x + 1, z + 2, COLL_FLAG_BLOCK_SOUTH_EAST_AND_WEST | extra_flag);
        return 0;
    }

    /* size >= 3: corners + mid-edge loop (StepValidator default branch). */
    if( offset_x == 0 && offset_z == -1 )
    {
        int mid;
        if( !collision_tile_open(cm, coll_type, x, z - 1, COLL_FLAG_BLOCK_SOUTH_WEST | extra_flag) )
            return 0;
        if( !collision_tile_open(cm, coll_type, x + size - 1, z - 1, COLL_FLAG_BLOCK_SOUTH_EAST | extra_flag) )
            return 0;
        for( mid = x + 1; mid < x + size - 1; mid++ )
        {
            if( !collision_tile_open(cm, coll_type, mid, z - 1, COLL_FLAG_BLOCK_NORTH_EAST_AND_WEST | extra_flag) )
                return 0;
        }
        return 1;
    }
    if( offset_x == 0 && offset_z == 1 )
    {
        int mid;
        if( !collision_tile_open(cm, coll_type, x, z + size, COLL_FLAG_BLOCK_NORTH_WEST | extra_flag) )
            return 0;
        if( !collision_tile_open(cm, coll_type, x + size - 1, z + size, COLL_FLAG_BLOCK_NORTH_EAST | extra_flag) )
            return 0;
        for( mid = x + 1; mid < x + size - 1; mid++ )
        {
            if( !collision_tile_open(cm, coll_type, mid, z + size, COLL_FLAG_BLOCK_SOUTH_EAST_AND_WEST | extra_flag) )
                return 0;
        }
        return 1;
    }
    if( offset_x == -1 && offset_z == 0 )
    {
        int mid;
        if( !collision_tile_open(cm, coll_type, x - 1, z, COLL_FLAG_BLOCK_SOUTH_WEST | extra_flag) )
            return 0;
        if( !collision_tile_open(cm, coll_type, x - 1, z + size - 1, COLL_FLAG_BLOCK_NORTH_WEST | extra_flag) )
            return 0;
        for( mid = z + 1; mid < z + size - 1; mid++ )
        {
            if( !collision_tile_open(cm, coll_type, x - 1, mid, COLL_FLAG_BLOCK_NORTH_AND_SOUTH_EAST | extra_flag) )
                return 0;
        }
        return 1;
    }
    if( offset_x == 1 && offset_z == 0 )
    {
        int mid;
        if( !collision_tile_open(cm, coll_type, x + size, z, COLL_FLAG_BLOCK_SOUTH_EAST | extra_flag) )
            return 0;
        if( !collision_tile_open(cm, coll_type, x + size, z + size - 1, COLL_FLAG_BLOCK_NORTH_EAST | extra_flag) )
            return 0;
        for( mid = z + 1; mid < z + size - 1; mid++ )
        {
            if( !collision_tile_open(cm, coll_type, x + size, mid, COLL_FLAG_BLOCK_NORTH_AND_SOUTH_WEST | extra_flag) )
                return 0;
        }
        return 1;
    }
    /* Diagonals for size >= 3 — StepValidator isBlocked* default branches. */
    if( offset_x == -1 && offset_z == -1 )
    {
        int mid;
        if( !collision_tile_open(cm, coll_type, x - 1, z - 1, COLL_FLAG_BLOCK_SOUTH_WEST | extra_flag) )
            return 0;
        for( mid = 1; mid < size; mid++ )
        {
            if( !collision_tile_open(
                    cm, coll_type, x - 1, z + mid - 1, COLL_FLAG_BLOCK_NORTH_AND_SOUTH_EAST | extra_flag) )
                return 0;
            if( !collision_tile_open(
                    cm, coll_type, x + mid - 1, z - 1, COLL_FLAG_BLOCK_NORTH_EAST_AND_WEST | extra_flag) )
                return 0;
        }
        return 1;
    }
    if( offset_x == -1 && offset_z == 1 )
    {
        int mid;
        if( !collision_tile_open(cm, coll_type, x - 1, z + size, COLL_FLAG_BLOCK_NORTH_WEST | extra_flag) )
            return 0;
        for( mid = 1; mid < size; mid++ )
        {
            if( !collision_tile_open(
                    cm, coll_type, x - 1, z + mid, COLL_FLAG_BLOCK_NORTH_AND_SOUTH_EAST | extra_flag) )
                return 0;
            if( !collision_tile_open(
                    cm, coll_type, x + mid - 1, z + size, COLL_FLAG_BLOCK_SOUTH_EAST_AND_WEST | extra_flag) )
                return 0;
        }
        return 1;
    }
    if( offset_x == 1 && offset_z == -1 )
    {
        int mid;
        if( !collision_tile_open(cm, coll_type, x + size, z - 1, COLL_FLAG_BLOCK_SOUTH_EAST | extra_flag) )
            return 0;
        for( mid = 1; mid < size; mid++ )
        {
            if( !collision_tile_open(
                    cm, coll_type, x + size, z + mid - 1, COLL_FLAG_BLOCK_NORTH_AND_SOUTH_WEST | extra_flag) )
                return 0;
            if( !collision_tile_open(
                    cm, coll_type, x + mid, z - 1, COLL_FLAG_BLOCK_NORTH_EAST_AND_WEST | extra_flag) )
                return 0;
        }
        return 1;
    }
    if( offset_x == 1 && offset_z == 1 )
    {
        int mid;
        if( !collision_tile_open(cm, coll_type, x + size, z + size, COLL_FLAG_BLOCK_NORTH_EAST | extra_flag) )
            return 0;
        for( mid = 1; mid < size; mid++ )
        {
            if( !collision_tile_open(
                    cm, coll_type, x + mid, z + size, COLL_FLAG_BLOCK_SOUTH_EAST_AND_WEST | extra_flag) )
                return 0;
            if( !collision_tile_open(
                    cm, coll_type, x + size, z + mid, COLL_FLAG_BLOCK_NORTH_AND_SOUTH_WEST | extra_flag) )
                return 0;
        }
        return 1;
    }
    return 0;
}

/* =========================================================================
 * Naive pathfinder — rsmod NaivePathFinder.findNaivePath
 * ========================================================================= */

static int
collision_coerce_at_most(int value, int max)
{
    return value > max ? max : value;
}

static int
collision_coerce_at_least(int value, int min)
{
    return value < min ? min : value;
}

static int
collision_is_diagonal_adj(
    int src_x,
    int src_z,
    int src_w,
    int src_h,
    int dest_x,
    int dest_z,
    int dest_w,
    int dest_h)
{
    if( src_x + src_w == dest_x && src_z + src_h == dest_z )
        return 1;
    if( src_x - 1 == dest_x + dest_w - 1 && src_z - 1 == dest_z + dest_h - 1 )
        return 1;
    if( src_x + src_w == dest_x && src_z - 1 == dest_z + dest_h - 1 )
        return 1;
    return src_x - 1 == dest_x + dest_w - 1 && src_z + src_h == dest_z;
}

static unsigned
collision_rng_next(unsigned* rng)
{
    /* xorshift32 — deterministic, matches the project's "fixed seed" rule. */
    unsigned x = *rng ? *rng : 0x5eed1234u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *rng = x;
    return x;
}

static int
collision_sign(int v)
{
    return (v > 0) - (v < 0);
}

/*
 * Returns 1 and writes out_x/out_z on success; 0 when the source is exactly
 * on a corner (authentic empty path).
 */
static int
collision_naive_destination(
    int src_x,
    int src_z,
    int src_w,
    int src_h,
    int dest_x,
    int dest_z,
    int dest_w,
    int dest_h,
    int* out_x,
    int* out_z)
{
    int diagonal = src_x - dest_x + (src_z - dest_z);
    int anti = src_x - dest_x - (src_z - dest_z);
    int south_west_cw = anti < 0;
    int north_west_cw = diagonal >= dest_h - 1 - (src_w - 1);
    int north_east_cw = anti > src_w - src_h;
    int south_east_cw = diagonal <= dest_w - 1 - (src_h - 1);

    if( south_west_cw && !north_west_cw )
    {
        int off_z = 0;
        if( diagonal >= -src_w )
            off_z = collision_coerce_at_most(diagonal + src_w, dest_h - 1);
        else if( anti > -src_w )
            off_z = -(src_w + anti);
        *out_x = -src_w + dest_x;
        *out_z = off_z + dest_z;
        return 1;
    }
    if( north_west_cw && !north_east_cw )
    {
        int off_x = 0;
        if( anti >= -dest_h )
            off_x = collision_coerce_at_most(anti + dest_h, dest_w - 1);
        else if( diagonal < dest_h )
            off_x = collision_coerce_at_least(diagonal - dest_h, -(src_w - 1));
        *out_x = off_x + dest_x;
        *out_z = dest_h + dest_z;
        return 1;
    }
    if( north_east_cw && !south_east_cw )
    {
        int off_z = 0;
        if( anti <= dest_w )
            off_z = dest_h - anti;
        else if( diagonal < dest_w )
            off_z = collision_coerce_at_least(diagonal - dest_w, -(src_h - 1));
        *out_x = dest_w + dest_x;
        *out_z = off_z + dest_z;
        return 1;
    }
    if( !(south_east_cw && !south_west_cw) )
        return 0;

    {
        int off_x = 0;
        if( diagonal > -src_h )
            off_x = collision_coerce_at_most(diagonal + src_h, dest_w - 1);
        else if( anti < src_h )
            off_x = collision_coerce_at_least(anti - src_h, -(src_h - 1));
        *out_x = off_x + dest_x;
        *out_z = -src_h + dest_z;
        return 1;
    }
}

int
collision_map_naive_path(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int dest_x,
    int dest_z,
    int src_width,
    int src_height,
    int dest_width,
    int dest_height,
    int extra_flag,
    unsigned* rng,
    int* out_x,
    int* out_z)
{
    static const int k_cardinals[4][2] = { { -1, 0 }, { 1, 0 }, { 0, 1 }, { 0, -1 } };
    int dx;
    int dz;
    int curr_x;
    int curr_z;
    unsigned local_rng;

    assert(cm);
    assert(out_x && out_z);
    assert(src_width >= 1 && src_height >= 1);
    assert(dest_width >= 1 && dest_height >= 1);

    if( !rng )
    {
        local_rng = 0x5eed1234u;
        rng = &local_rng;
    }

    if( collision_footprints_intersect(
            src_x, src_z, src_width, src_height, dest_x, dest_z, dest_width, dest_height) )
    {
        int pick = (int)(collision_rng_next(rng) % 4u);
        *out_x = src_x + k_cardinals[pick][0];
        *out_z = src_z + k_cardinals[pick][1];
        return 1;
    }

    /* naiveDestination is called with dest size 1x1 in LostCity — the SW of
     * the target footprint is the anchor the perimeter walk uses. */
    if( !collision_naive_destination(
            src_x, src_z, src_width, src_height, dest_x, dest_z, 1, 1, &dx, &dz) )
        return 0;

    if( collision_is_diagonal_adj(
            dx, dz, src_width, src_height, dest_x, dest_z, dest_width, dest_height) )
    {
        *out_x = dx;
        *out_z = dz;
        return 1;
    }

    if( collision_footprints_intersect(
            dx, dz, src_width, src_height, dest_x, dest_z, dest_width, dest_height) )
    {
        *out_x = dx;
        *out_z = dz;
        return 1;
    }

    curr_x = dx;
    curr_z = dz;
    while( curr_x != dest_x && curr_z != dest_z )
    {
        int step_x = collision_sign(dest_x - curr_x);
        int step_z = collision_sign(dest_z - curr_z);
        if( collision_map_can_travel(
                cm, curr_x, curr_z, step_x, step_z, src_width, extra_flag) )
        {
            curr_x += step_x;
            curr_z += step_z;
        }
        else if(
            step_x != 0 &&
            collision_map_can_travel(cm, curr_x, curr_z, step_x, 0, src_width, extra_flag) )
        {
            curr_x += step_x;
        }
        else if(
            step_z != 0 &&
            collision_map_can_travel(cm, curr_x, curr_z, 0, step_z, src_width, extra_flag) )
        {
            curr_z += step_z;
        }
        else
        {
            break;
        }
    }

    *out_x = curr_x;
    *out_z = curr_z;
    return 1;
}

static int
collision_rect_distance(
    int x,
    int z,
    int rx,
    int rz,
    int size)
{
    int dx = x < rx ? rx - x : (x > rx + size - 1 ? x - (rx + size - 1) : 0);
    int dz = z < rz ? rz - z : (z > rz + size - 1 ? z - (rz + size - 1) : 0);
    return dx > dz ? dx : dz;
}

static int
collision_in_range_at(
    struct CollisionMap* cm,
    int x,
    int z,
    int dest_x,
    int dest_z,
    int dest_size,
    int range)
{
    if( collision_rect_distance(x, z, dest_x, dest_z, dest_size) > range )
        return 0;
    return collision_map_approached(cm, x, z, dest_x, dest_z, 1, 1, dest_size, dest_size);
}

int
collision_route_cut_in_range(
    struct CollisionMap* cm,
    int src_x,
    int src_z,
    int const* path_x,
    int const* path_z,
    int steps,
    int steps_per_tick,
    int dest_x,
    int dest_z,
    int dest_size,
    int range)
{
    assert(cm);
    assert(steps >= 0);
    assert(steps == 0 || path_x);
    assert(steps == 0 || path_z);
    assert(steps_per_tick >= 1);
    assert(dest_size >= 1);
    assert(range >= 0);

    if( collision_in_range_at(cm, src_x, src_z, dest_x, dest_z, dest_size, range) )
        return 0;
    for( int end = steps_per_tick; end < steps + steps_per_tick; end += steps_per_tick )
    {
        int k = end < steps ? end : steps;
        if( collision_in_range_at(cm, path_x[k - 1], path_z[k - 1], dest_x, dest_z, dest_size, range) )
            return k;
    }
    return steps;
}

/* ======================================================================
 * collision_plan: the raider's beam search (collision_map.h for the model).
 * ====================================================================== */

struct PlanNode
{
    int x, z;
    int cx[COLLISION_PLAN_CHASERS_MAX];
    int cz[COLLISION_PLAN_CHASERS_MAX];
    double lethal, damage, soft;
    int parent;
    int mid_x, mid_z;
    int why_kind, why_index, why_k;
    /* The tie-breaks for two plans of equal weight (owner, 2026-10-12): the
     * SHORTER path first, then the one with FEWER CLICKS. `moved` is tiles
     * walked; `clicks` counts a move that starts from standing or turns from
     * the last one's heading (a straight run is one click's worth), with
     * `dir_x`/`dir_z` that heading, 0/0 after a tick stood still. */
    int moved;
    int clicks;
    int dir_x, dir_z;
    int order; /* insertion order: the last tie-break, keeps the search deterministic */
};

enum
{
    PLAN_MOVES = 25,
    PLAN_CAND_MAX = COLLISION_PLAN_BEAM_MAX * PLAN_MOVES,
    PLAN_HASH = 4096,
    PLAN_GONE = -1000, /* a chaser that has touched and faded */
};

static struct PlanNode g_plan_kept[COLLISION_PLAN_H_MAX + 1][COLLISION_PLAN_BEAM_MAX];
static struct PlanNode g_plan_cand[PLAN_CAND_MAX];
static int g_plan_sorted[PLAN_CAND_MAX];
static int g_plan_hash[PLAN_HASH];

static int
plan_gap_rect(int x, int z, int x0, int z0, int x1, int z1)
{
    int gx = x < x0 ? x0 - x : (x > x1 ? x - x1 : 0);
    int gz = z < z0 ? z0 - z : (z > z1 ? z - z1 : 0);
    return gx > gz ? gx : gz;
}

static int
plan_step_ok(struct CollisionMap* cm, int x, int z, int dx, int dz)
{
    int nx = x + dx, nz = z + dz;
    if( nx < 0 || nz < 0 || nx >= cm->size_x || nz >= cm->size_z )
        return 0;
    if( dx == -1 && dz == 0 )
        return collision_map_can_step_west(cm, x, z);
    if( dx == 1 && dz == 0 )
        return collision_map_can_step_east(cm, x, z);
    if( dx == 0 && dz == -1 )
        return collision_map_can_step_south(cm, x, z);
    if( dx == 0 && dz == 1 )
        return collision_map_can_step_north(cm, x, z);
    if( dx == -1 && dz == -1 )
        return collision_map_can_step_diagonal_south_west(cm, x, z);
    if( dx == 1 && dz == -1 )
        return collision_map_can_step_diagonal_south_east(cm, x, z);
    if( dx == -1 && dz == 1 )
        return collision_map_can_step_diagonal_north_west(cm, x, z);
    if( dx == 1 && dz == 1 )
        return collision_map_can_step_diagonal_north_east(cm, x, z);
    return 0;
}

/* Move m: 0 stay, 1..8 one step, 9..24 two steps. Fills the end tile's
 * offset and the middle step (dx1, dz1) for a two-step move. */
static void
plan_move(int m, int* dx, int* dz, int* steps)
{
    static const int one[8][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 }, { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 } };
    int n = 0;
    if( m == 0 )
    {
        *dx = *dz = 0;
        *steps = 0;
        return;
    }
    if( m <= 8 )
    {
        *dx = one[m - 1][0];
        *dz = one[m - 1][1];
        *steps = 1;
        return;
    }
    m -= 9;
    for( *dx = -2; *dx <= 2; (*dx)++ )
    {
        for( *dz = -2; *dz <= 2; (*dz)++ )
        {
            if( *dx != -2 && *dx != 2 && *dz != -2 && *dz != 2 )
                continue;
            if( n == m )
            {
                *steps = 2;
                return;
            }
            n++;
        }
    }
    assert(0 && "plan_move: move index out of range");
}

static void
plan_charge(
    struct PlanNode* n,
    const struct CollisionPlanSpec* spec,
    int tier,
    double cost,
    int kind,
    int index,
    int k)
{
    if( tier == COLLISION_PLAN_LETHAL )
    {
        n->lethal += (double)(spec->h - k + 1);
        if( n->why_kind == 0 )
        {
            n->why_kind = kind;
            n->why_index = index;
            n->why_k = k;
        }
    }
    else if( tier == COLLISION_PLAN_DAMAGE )
        n->damage += cost;
    else
        n->soft += cost;
}

static void
plan_charge_forbid(struct PlanNode* n, const struct CollisionPlanSpec* spec, int x, int z, int t, int k)
{
    int i;
    for( i = 0; i < spec->n_forbid; i++ )
    {
        const struct CollisionPlanForbid* f = &spec->forbid[i];
        if( f->x == x && f->z == z && t >= f->t0 && t <= f->t1 )
            plan_charge(n, spec, f->tier, f->cost, 1, i, k);
    }
}

/* Does watcher `w` see (x, z)? The near-edge rule of collision_map.h's
 * watcher note: under the footprint, or a clear ray from any tile of the
 * near column (x outside the span) or near row (z outside the span). */
static int
plan_seen(struct CollisionMap* cm, const struct CollisionPlanWatcher* w, int x, int z)
{
    int x1 = w->x + w->size - 1, z1 = w->z + w->size - 1;
    int out_x = x < w->x || x > x1;
    int out_z = z < w->z || z > z1;
    int i;
    if( !out_x && !out_z )
        return 1;
    if( out_x )
    {
        int cx = x < w->x ? w->x : x1;
        for( i = w->z; i <= z1; i++ )
        {
            if( collision_map_line_of_sight(cm, cx, i, x, z, 1, 1, 1, 1, 0) )
                return 1;
        }
    }
    if( out_z )
    {
        int cz = z < w->z ? w->z : z1;
        for( i = w->x; i <= x1; i++ )
        {
            if( collision_map_line_of_sight(cm, i, cz, x, z, 1, 1, 1, 1, 0) )
                return 1;
        }
    }
    return 0;
}

int
collision_plan_watcher_sees(struct CollisionMap* cm, int wx, int wz, int size, int x, int z)
{
    struct CollisionPlanWatcher w;
    assert(cm);
    assert(size >= 1);
    assert(wx >= 0);
    assert(wz >= 0);
    assert(wx + size <= cm->size_x);
    assert(wz + size <= cm->size_z);
    memset(&w, 0, sizeof(w));
    w.x = wx;
    w.z = wz;
    w.size = size;
    return plan_seen(cm, &w, x, z);
}

static void
plan_score(
    struct CollisionMap* cm,
    struct PlanNode* n,
    const struct CollisionPlanSpec* spec,
    int k,
    int steps)
{
    int t = spec->now + k;
    int i;
    plan_charge_forbid(n, spec, n->x, n->z, t, k);
    if( n->mid_x >= 0 )
        plan_charge_forbid(n, spec, n->mid_x, n->mid_z, t, k);
    for( i = 0; i < spec->n_zones; i++ )
    {
        const struct CollisionPlanZone* zn = &spec->zones[i];
        int gap, inside;
        if( t < zn->t0 || t > zn->t1 )
            continue;
        gap = plan_gap_rect(n->x, n->z, zn->x0, zn->z0, zn->x1, zn->z1);
        inside = gap >= zn->lo && gap <= zn->hi;
        /* A ranged reach ring counts a tile only if it SEES the target: by
         * gap alone the plan stood behind a lane wall in range and the order
         * found no shot (Nylocas: 291 of 462 held ticks, 2026-10-12). */
        if( inside && zn->sight &&
            !collision_map_line_of_sight(cm, n->x, n->z, zn->x0, zn->z0, 1, 1,
                                         zn->x1 - zn->x0 + 1, zn->z1 - zn->z0 + 1, 0) )
            inside = 0;
        if( zn->require ? !inside : inside )
            plan_charge(n, spec, zn->tier, zn->cost, 2, i, k);
    }
    for( i = 0; i < spec->n_pulls; i++ )
    {
        const struct CollisionPlanPull* p = &spec->pulls[i];
        if( t < p->t0 || t > p->t1 )
            continue;
        n->soft += p->weight * plan_gap_rect(n->x, n->z, p->x, p->z, p->x + p->size - 1, p->z + p->size - 1);
    }
    if( spec->goal.present )
    {
        const struct CollisionPlanGoal* g = &spec->goal;
        int x1 = g->x + g->size - 1, z1 = g->z + g->size - 1;
        int gx = n->x < g->x ? g->x - n->x : (n->x > x1 ? n->x - x1 : 0);
        int gz = n->z < g->z ? g->z - n->z : (n->z > z1 ? n->z - z1 : 0);
        if( (gx == 1 && gz == 0) || (gx == 0 && gz == 1) )
        {
            int side = gx == 1 ? (n->x < g->x ? 0 : 2) : (n->z > z1 ? 1 : 3);
            if( g->side >= 0 && side != g->side )
                n->soft += g->off_side;
        }
        else if( gx == 0 && gz == 0 && g->under_ok )
            n->soft += g->under;
        else
            n->soft += g->pull * (double)(gx > gz ? gx : gz);
    }
    if( spec->edge.present )
    {
        const struct CollisionPlanEdge* e = &spec->edge;
        int d = n->x - e->x0;
        if( e->x1 - n->x < d )
            d = e->x1 - n->x;
        if( n->z - e->z0 < d )
            d = n->z - e->z0;
        if( e->z1 - n->z < d )
            d = e->z1 - n->z;
        if( d < e->margin )
            n->soft += e->weight * (double)(e->margin - d);
    }
    for( i = 0; i < spec->n_chasers; i++ )
    {
        if( n->cx[i] == n->x && n->cz[i] == n->z )
            plan_charge(n, spec, spec->chasers[i].tier, spec->chasers[i].cost, 3, i, k);
    }
    for( i = 0; i < spec->n_watchers; i++ )
    {
        const struct CollisionPlanWatcher* w = &spec->watchers[i];
        if( t < w->t0 || t > w->t1 )
            continue;
        if( plan_seen(cm, w, n->x, n->z) )
            plan_charge(n, spec, w->tier, w->cost, 4, i, k);
    }
    n->soft += spec->move_cost * (double)steps;
}

static int
plan_better(const struct PlanNode* a, const struct PlanNode* b)
{
    if( a->lethal != b->lethal )
        return a->lethal < b->lethal;
    if( a->damage != b->damage )
        return a->damage < b->damage;
    if( a->soft != b->soft )
        return a->soft < b->soft;
    if( a->moved != b->moved )
        return a->moved < b->moved;
    if( a->clicks != b->clicks )
        return a->clicks < b->clicks;
    return a->order < b->order;
}

static int
plan_cmp(const void* pa, const void* pb)
{
    const struct PlanNode* a = &g_plan_cand[*(const int*)pa];
    const struct PlanNode* b = &g_plan_cand[*(const int*)pb];
    if( plan_better(a, b) )
        return -1;
    if( plan_better(b, a) )
        return 1;
    return 0;
}

static int
plan_same_state(const struct PlanNode* a, const struct PlanNode* b, int n_chasers)
{
    int i;
    if( a->x != b->x || a->z != b->z )
        return 0;
    for( i = 0; i < n_chasers; i++ )
        if( a->cx[i] != b->cx[i] || a->cz[i] != b->cz[i] )
            return 0;
    return 1;
}

static unsigned
plan_hash_state(const struct PlanNode* a, int n_chasers)
{
    unsigned h = (unsigned)a->x * 73856093u ^ (unsigned)a->z * 19349663u;
    int i;
    for( i = 0; i < n_chasers; i++ )
        h = h * 31u + (unsigned)(a->cx[i] + 2000) * 83492791u + (unsigned)(a->cz[i] + 2000) * 2654435761u;
    return h & (PLAN_HASH - 1);
}

int
collision_plan(
    struct CollisionMap* cm,
    const struct CollisionPlanSpec* spec,
    struct CollisionPlanResult* out)
{
    int k, i, m, kept_n, best;
    assert(cm);
    assert(spec);
    assert(out);
    assert(spec->h >= 1 && spec->h <= COLLISION_PLAN_H_MAX);
    assert(spec->beam >= 1 && spec->beam <= COLLISION_PLAN_BEAM_MAX);
    assert(spec->steps_per_tick >= 1 && spec->steps_per_tick <= 2);
    assert(spec->n_chasers >= 0 && spec->n_chasers <= COLLISION_PLAN_CHASERS_MAX);
    assert(spec->n_forbid >= 0 && spec->n_forbid <= COLLISION_PLAN_FORBID_MAX);
    assert(spec->n_zones >= 0 && spec->n_zones <= COLLISION_PLAN_ZONES_MAX);
    assert(spec->n_pulls >= 0 && spec->n_pulls <= COLLISION_PLAN_PULLS_MAX);
    assert(spec->n_watchers >= 0 && spec->n_watchers <= COLLISION_PLAN_WATCHERS_MAX);
    for( i = 0; i < spec->n_watchers; i++ )
    {
        /* every tile a watcher casts from is inside the map */
        assert(spec->watchers[i].size >= 1);
        assert(spec->watchers[i].x >= 0);
        assert(spec->watchers[i].z >= 0);
        assert(spec->watchers[i].x + spec->watchers[i].size <= cm->size_x);
        assert(spec->watchers[i].z + spec->watchers[i].size <= cm->size_z);
    }
    assert(spec->src_x >= 0 && spec->src_x < cm->size_x);
    assert(spec->src_z >= 0 && spec->src_z < cm->size_z);

    memset(out, 0, sizeof(*out));
    {
        struct PlanNode* root = &g_plan_kept[0][0];
        memset(root, 0, sizeof(*root));
        root->x = spec->src_x;
        root->z = spec->src_z;
        root->parent = -1;
        root->mid_x = root->mid_z = -1;
        for( i = 0; i < spec->n_chasers; i++ )
        {
            root->cx[i] = spec->chasers[i].x;
            root->cz[i] = spec->chasers[i].z;
        }
    }
    kept_n = 1;
    for( k = 1; k <= spec->h; k++ )
    {
        int cand_n = 0;
        int moves = spec->steps_per_tick == 2 ? PLAN_MOVES : 9;
        for( i = 0; i < kept_n; i++ )
        {
            const struct PlanNode* from = &g_plan_kept[k - 1][i];
            int ncx[COLLISION_PLAN_CHASERS_MAX], ncz[COLLISION_PLAN_CHASERS_MAX];
            int c;
            /* the chasers' step this tick: toward the tile the raider ended
             * the last tick on; one that stands on it has touched and fades */
            for( c = 0; c < spec->n_chasers; c++ )
            {
                int cx = from->cx[c], cz = from->cz[c];
                if( cx == PLAN_GONE )
                    ;
                else if( cx == from->x && cz == from->z )
                    cx = cz = PLAN_GONE;
                else
                {
                    cx += from->x > cx ? 1 : (from->x < cx ? -1 : 0);
                    cz += from->z > cz ? 1 : (from->z < cz ? -1 : 0);
                }
                ncx[c] = cx;
                ncz[c] = cz;
            }
            for( m = 0; m < moves; m++ )
            {
                struct PlanNode* n;
                int dx, dz, steps, mx = -1, mz = -1;
                plan_move(m, &dx, &dz, &steps);
                if( steps == 1 )
                {
                    if( !plan_step_ok(cm, from->x, from->z, dx, dz) )
                        continue;
                }
                else if( steps == 2 )
                {
                    int ax = dx < 0 ? -dx : dx, az = dz < 0 ? -dz : dz;
                    int d1x, d1z;
                    if( ax == 2 && az == 2 )
                    {
                        d1x = dx / 2;
                        d1z = dz / 2;
                    }
                    else if( ax == 2 )
                    {
                        d1x = dx / 2;
                        d1z = 0;
                    }
                    else
                    {
                        d1x = 0;
                        d1z = dz / 2;
                    }
                    if( !plan_step_ok(cm, from->x, from->z, d1x, d1z) )
                        continue;
                    mx = from->x + d1x;
                    mz = from->z + d1z;
                    if( !plan_step_ok(cm, mx, mz, dx - d1x, dz - d1z) )
                        continue;
                }
                assert(cand_n < PLAN_CAND_MAX);
                n = &g_plan_cand[cand_n];
                n->x = from->x + dx;
                n->z = from->z + dz;
                for( c = 0; c < spec->n_chasers; c++ )
                {
                    n->cx[c] = ncx[c];
                    n->cz[c] = ncz[c];
                }
                n->lethal = from->lethal;
                n->damage = from->damage;
                n->soft = from->soft;
                n->parent = i;
                n->mid_x = mx;
                n->mid_z = mz;
                n->why_kind = from->why_kind;
                n->why_index = from->why_index;
                n->why_k = from->why_k;
                n->moved = from->moved + steps;
                n->clicks = from->clicks;
                if( steps == 0 )
                {
                    n->dir_x = 0;
                    n->dir_z = 0;
                }
                else
                {
                    n->dir_x = (dx > 0) - (dx < 0);
                    n->dir_z = (dz > 0) - (dz < 0);
                    if( n->dir_x != from->dir_x || n->dir_z != from->dir_z )
                        n->clicks++;
                }
                n->order = cand_n;
                plan_score(cm, n, spec, k, steps);
                cand_n++;
            }
        }
        out->expanded += cand_n;
        assert(cand_n > 0);
        for( i = 0; i < cand_n; i++ )
            g_plan_sorted[i] = i;
        qsort(g_plan_sorted, (size_t)cand_n, sizeof(int), plan_cmp);
        /* the best per state, up to the beam width */
        for( i = 0; i < PLAN_HASH; i++ )
            g_plan_hash[i] = -1;
        kept_n = 0;
        for( i = 0; i < cand_n && kept_n < spec->beam; i++ )
        {
            const struct PlanNode* n = &g_plan_cand[g_plan_sorted[i]];
            unsigned h = plan_hash_state(n, spec->n_chasers);
            int dup = 0;
            while( g_plan_hash[h] >= 0 )
            {
                if( plan_same_state(&g_plan_kept[k][g_plan_hash[h]], n, spec->n_chasers) )
                {
                    dup = 1;
                    break;
                }
                h = (h + 1) & (PLAN_HASH - 1);
            }
            if( dup )
                continue;
            g_plan_hash[h] = kept_n;
            g_plan_kept[k][kept_n] = *n;
            kept_n++;
        }
    }
    /* the best leaf, and its path back to the root */
    best = 0;
    for( i = 1; i < kept_n; i++ )
        if( plan_better(&g_plan_kept[spec->h][i], &g_plan_kept[spec->h][best]) )
            best = i;
    out->n = spec->h;
    out->lethal = g_plan_kept[spec->h][best].lethal;
    out->damage = g_plan_kept[spec->h][best].damage;
    out->soft = g_plan_kept[spec->h][best].soft;
    out->why_kind = g_plan_kept[spec->h][best].why_kind;
    out->why_index = g_plan_kept[spec->h][best].why_index;
    out->why_k = g_plan_kept[spec->h][best].why_k;
    for( k = spec->h; k >= 1; k-- )
    {
        const struct PlanNode* n = &g_plan_kept[k][best];
        out->path_x[k - 1] = n->x;
        out->path_z[k - 1] = n->z;
        if( k == 1 )
        {
            out->mid_x = n->mid_x;
            out->mid_z = n->mid_z;
        }
        best = n->parent;
    }
    return 0;
}

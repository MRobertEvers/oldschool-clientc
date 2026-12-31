#ifndef V4_PAINTER_DRAWN_MAP_H
#define V4_PAINTER_DRAWN_MAP_H

/*
 * What is drawn of a map: for each zone of 8 x 8 tiles the group that Scene has of it, and which of
 * its things is which loc or tile. It outlives the build it came from, for the next map may have
 * the same zones.
 *
 * THE GRID (v3's WorldPaint) says what stands on which tile. Every loc of the map has its element
 * in it from the start, and that holds:
 *     less than 0           a number of its own: nothing is drawn of it yet
 *     a SceneId             its model, a thing of its zone's group
 *     a look | <a bit>      a loc that plays a sequence: it is posed for each picture
 *                           (painter/world_painter.h)
 * A tile's is in World::terrain_element: -1 no ground, 0 not yet, or its SceneId.
 * A zone's group has the locs as the map has them, whatever has changed since: a changed one is
 * taken out of the grid and not out of the group, and so its zone is still good for the next map.
 */
#include "painters/painters.h"
#include "toridraw_wire.h"

#include <stdbool.h>
#include <stdint.h>

struct World;
struct WorldPaint;

enum
{
    DRAWN_TILES = 8 * 8 * 4 /* level * 64 + z * 8 + x */
};

struct DrawnLoc
{
    uint32_t name; /* what it is and where in its zone: the same in every map that has it */
    int id;        /* its SceneId; 0: it is no thing of the group */
};

struct DrawnZone
{
    int group; /* of Scene. 0: there is none (yet) */
    /* Of the map before, and drawn until this one's own is up. */
    bool stands_in;
    /* On which sides it was the last one of its map: it was made without the ground and the light
     * behind. */
    uint8_t edges;
    uint64_t since; /* the cycle: its flags wave from then on */
    int tiles[DRAWN_TILES];
    int loc_count;
    struct DrawnLoc* locs; /* in the order of the map */
};

struct DrawnMap
{
    struct WorldPaint* grid;
    /* In zones. */
    int base_x;
    int base_z;
    int side;
    struct DrawnZone* zones; /* x + z * side */
    /* By a loc's place in World's pool, as the map was made: its element of the grid. -1: it has
     * none, or it is another loc's place now. */
    int* in_grid;
    int in_grid_count;
    /* The grid, while it is read. */
    struct PainterWireReader from;
    uint32_t left; /* of the reader's units */
    int* same;     /* it asks which element here is the writer's: the same */
};

/* Of `world`, which has all its locs. `bytes`: the grid as v3's builder leaves it
 * (RegionBuild_PainterGrid), good until all of it is read. */
struct DrawnMap*
DrawnMap_New(
    struct World* world,
    struct ToriDraw_WireIn bytes);
void
DrawnMap_Free(struct DrawnMap* map); /* its groups are the caller's. NULL is fine */
/* One piece. True: all of it is read. */
bool
DrawnMap_Read(struct DrawnMap* map);
/* The builder's grid knows each loc by its number: nothing is drawn of it yet. */
void
DrawnMap_Begin(
    struct DrawnMap* map,
    struct World* world);
/* It is not the map that is used any more: only its zones are still wanted. */
void
DrawnMap_DropGrid(struct DrawnMap* map);

/* Zones of the world. NULL: not of this map. */
struct DrawnZone*
DrawnMap_Zone(
    struct DrawnMap const* map,
    int zone_x,
    int zone_z);
uint8_t
DrawnMap_FixEdges(
    struct DrawnMap const* map,
    int zone_x,
    int zone_z);

/* All that the grid shows of the map: SceneIds, and looks (painter/world_painter.h). NULL: only how
 * many. */
int
DrawnMap_ListIds(
    struct DrawnMap const* map,
    struct World const* world,
    int* out);

/* `id` is drawn for the loc from now on. One that was taken out stays out. */
void
DrawnMap_Put(
    struct DrawnMap* map,
    int loc,
    int id);
/* Another loc has its place now, or none. `x`, `z`: of the map; `paint_level`:
 * World_LocPaintLevel. */
void
DrawnMap_RemoveLoc(
    struct DrawnMap* map,
    int loc,
    int x,
    int z,
    int paint_level);

/* Whose the drawn thing `id` is: a loc's place in World's pool. -1: no loc's, or one that was taken
 * out. */
int
DrawnMap_LocOf(
    struct DrawnMap const* map,
    int id);

/* What is drawn of the loc at this place in World's pool, as it stands in the grid: a SceneId, or a
 * look. 0: nothing. */
int
DrawnMap_ThingOf(
    struct DrawnMap const* map,
    int loc);

#endif

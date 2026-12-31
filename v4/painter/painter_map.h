#ifndef V4_PAINTER_PAINTER_MAP_H
#define V4_PAINTER_PAINTER_MAP_H

/*
 * What is drawn of a map: for each zone of 8 x 8 tiles the group that Scene has of it, and which of
 * its things is which loc or tile. It outlives the build it came from, for the next map may have
 * the same zones.
 *
 * THE GRID (v3's Painter) says what stands on which tile. Every loc of the map has its element
 * in it from the start, and that holds:
 *     less than 0           a number of its own: nothing is drawn of it yet
 *     a SceneId             its model, a thing of its zone's group
 *     a look | <a bit>      a loc that plays a sequence: it is posed for each picture
 *                           (painter/world_painter.h)
 * A tile's is in `ground`: -1 no ground, 0 not yet, or its SceneId.
 * A zone's group has the locs as the map has them, whatever has changed since: a changed one is
 * taken out of the grid and not out of the group, and so its zone is still good for the next map.
 */
#include "painters/painters.h"
#include "toridraw_wire.h"

#include <stdbool.h>
#include <stdint.h>

struct Painter;
struct PaintersCullMap;
struct World;

enum
{
    PAINTER_MAP_ZONE_TILES = 8 * 8 * 4 /* level * 64 + z * 8 + x */
};

struct PainterMapLoc
{
    uint32_t
        placement_hash; /* what it is and where in its zone: the same in every map that has it */
    int instance;       /* its SceneId; 0: it is no thing of the group */
};

struct PainterMapZone
{
    int group; /* of Scene. 0: there is none (yet). It may be the one of the map before */
    uint64_t shown_cycle; /* the cycle: its flags wave from then on */
    int tiles[PAINTER_MAP_ZONE_TILES];
    int loc_count;
    struct PainterMapLoc* locs; /* in the order of the map */
};

struct PainterMap
{
    struct Painter* grid;
    struct PaintersCullMap* no_cull_map; /* v3's: nothing is left out by it */
    int32_t* ground;                     /* level * side * side + z * side + x, in tiles */
    /* In zones. */
    int base_x;
    int base_z;
    int side;
    struct PainterMapZone* zones; /* x + z * side */
    /* By a loc's place in World's pool, as the map was made: its element of the grid. -1: it has
     * none, or it is another loc's place now. */
    int* loc_elements;
    int loc_count;
    /* The grid, while it is read. */
    struct PainterWireReader reader;
    uint32_t units_left; /* of the reader's units */
    int* identity;       /* it asks which element here is the writer's: the same */
};

/* Of `world`, which has all its locs. Its heights are read as long as there is a grid. `bytes`: the
 * grid as v3's builder leaves it (RegionBuild_PainterGrid), good until all of it is read. */
struct PainterMap*
PainterMap_New(
    struct World const* world,
    struct ToriDraw_WireIn bytes);
void
PainterMap_Free(struct PainterMap* map); /* its groups are the caller's. NULL is fine */
/* One piece. True: all of it is read. */
bool
PainterMap_ReadStep(struct PainterMap* map);
/* Once the grid is read: no loc and no tile has anything to draw yet. */
void
PainterMap_ClearIds(struct PainterMap* map);
/* The models of its zones are about to be freed: as after PainterMap_ClearIds nothing is drawn of
 * any loc or tile, but for the locs that play a sequence. One that has its grid. */
void
PainterMap_ClearModelIds(struct PainterMap* map);
/* The map is replaced: only its zones are still used. */
void
PainterMap_FreeGrid(struct PainterMap* map);

/* `zone_x`, `zone_z` count from the world's corner. NULL: the zone is not on this map. */
struct PainterMapZone*
PainterMap_GetZone(
    struct PainterMap const* map,
    int zone_x,
    int zone_z);

/* Lists the ids of everything in the grid: scene instances and entity models
 * (painter/world_painter.h). `out` NULL: only counts. */
int
PainterMap_ListIds(
    struct PainterMap const* map,
    int* out);

/* What is drawn of the zone's ground from now on: SceneIds, 0 where there is none. */
void
PainterMap_SetZoneGround(
    struct PainterMap* map,
    int zone,
    int const tiles[PAINTER_MAP_ZONE_TILES]);
/* Draws `id` for this loc from now on. Does nothing if the loc was removed. */
void
PainterMap_SetLocId(
    struct PainterMap* map,
    int loc,
    int id);
/* The loc was removed or replaced. `x`, `z`: tile of the map; `paint_level`:
 * World_LocPaintLevel. */
void
PainterMap_RemoveLoc(
    struct PainterMap* map,
    int loc,
    int x,
    int z,
    int paint_level);

/* The loc (its place in World's pool) that is drawn as `id`. -1: none, or it was removed. */
int
PainterMap_FindLoc(
    struct PainterMap const* map,
    int id);

/* What is drawn for this loc: a scene instance or an entity model. 0: nothing. */
int
PainterMap_GetLocId(
    struct PainterMap const* map,
    int loc);

#endif

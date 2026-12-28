#ifndef ZONELIGHT_ZONE_LIGHTS_H
#define ZONELIGHT_ZONE_LIGHTS_H

/*
 * ZoneLights: the sharelight placements anchored in one 8 x 8-tile zone, in
 * world coordinates. One block, no pointers, no models and no normals: a zone
 * keeps it for as long as it is loaded, and a zone that comes in beside it
 * asks it who touches the border.
 *
 * TWO PLACEMENTS JOIN when the GATHER of one covers the tile the other is
 * anchored on. A gather of a placement of w x h tiles at (x, z, level) covers
 *
 *     its own level        the column x + w and the row z + h, from (x, z - 1)
 *                          to (x + w, z + h): the far edges
 *     the level above      everything from (x - 1, z - 1) to (x + w, z + h)
 *
 * It is not symmetric: of two placements beside each other one covers the
 * other, and which is an accident of where they stand. What a join does is: each side takes the
 * other's own normals, and seams are hidden on both. So a placement is lit from every placement its
 * gather covers AND from every one whose gather covers it, and ZoneLights_Joins answers both.
 *
 * Includes and links: ZoneLights is itself and libc.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ZONE_LIGHTS_TILES 8
#define ZONE_LIGHTS_LEVELS 4
/* The widest footprint a placement may have, in tiles. */
#define ZONE_LIGHTS_MAX_FOOTPRINT 32

/* One placement. */
struct ZoneLight
{
    /* The owner's: which model it draws, and which of its records it is. Not
     * read here. */
    uint32_t model;
    uint32_t place;
    int16_t ambient; /* the loc's, added to the scene's */
    int16_t contrast;
    int16_t height; /* of the ground at the middle of its anchor tile */
    uint8_t tile;   /* ZoneLight_Tile */
    uint8_t size_x;
    uint8_t size_z;
    uint8_t form; /* the owner's: shape and rotation. Not read here. */
};

static inline uint8_t
ZoneLight_Tile(
    int x,
    int z,
    int level)
{
    return (uint8_t)((x & 7) | (z & 7) << 3 | level << 6);
}

struct ZoneLights
{
    int32_t zone_x; /* world tile >> 3 */
    int32_t zone_z;
    int32_t count;
    /* The widest footprint in it: how far away a zone can be and still be
     * covered from here. */
    uint8_t reach_x;
    uint8_t reach_z;
    /* The lights are in order of level, z, x; row [level * 8 + z] is
     * lights[row_first[r] .. row_first[r + 1]). */
    uint16_t row_first[ZONE_LIGHTS_LEVELS * ZONE_LIGHTS_TILES + 1];
    struct ZoneLight lights[];
};

/* The bytes of a list of `count`. */
size_t
ZoneLights_Bytes(int count);

/* Write the list of zone (zone_x, zone_z) into `block`, ZoneLights_Bytes(count)
 * bytes: `lights` in any order. `block` may not overlap it. */
struct ZoneLights*
ZoneLights_Write(
    void* block,
    int zone_x,
    int zone_z,
    struct ZoneLight const* lights,
    int count);

static inline int
ZoneLights_X(
    struct ZoneLights const* list,
    struct ZoneLight const* light)
{
    return list->zone_x * ZONE_LIGHTS_TILES + (light->tile & 7);
}

static inline int
ZoneLights_Z(
    struct ZoneLights const* list,
    struct ZoneLight const* light)
{
    return list->zone_z * ZONE_LIGHTS_TILES + (light->tile >> 3 & 7);
}

static inline int
ZoneLight_Level(struct ZoneLight const* light)
{
    return light->tile >> 6;
}

/* A rectangle of zones to look for joins in: the borrowed lists, row by row
 * from (zone_x, zone_z); NULL where a zone is not here, or has none. */
struct ZoneLightsAround
{
    int zone_x;
    int zone_z;
    int size_x;
    int size_z;
    struct ZoneLights const* const* lists;
    /* ZoneLightsAround_Make's: the widest footprint in any of them. */
    int reach_x;
    int reach_z;
};

struct ZoneLightsAround
ZoneLightsAround_Make(
    struct ZoneLights const* const* lists,
    int zone_x,
    int zone_z,
    int size_x,
    int size_z);

/* How many zones out from a zone a join can reach, for the footprints a world
 * has at most: ZoneLights_ReachZones(1) is 1. */
int
ZoneLights_ReachZones(int footprint);

/* One placement `other` that joins the one asked about. */
struct ZoneLightJoin
{
    struct ZoneLights const* list;
    struct ZoneLight const* other;
    /* A vertex v of the asked one and a vertex o of `other` are one point of
     * the world when v - offset == o. */
    int32_t offset_x;
    int32_t offset_y;
    int32_t offset_z;
    /* The gathers that make the join, each a merge of its own: 1. Two cover
     * each other only when a footprint is 0 tiles a side. */
    uint8_t times;
    /* The two are on one level, so the faces of a seam are hidden. */
    bool hides;
};

/*
 * Every placement of `around` that joins `list`'s light `index`, whichever of
 * the two gathers covers the other. `list` itself, where `around` has its zone,
 * must be the same block. Returns how many; the first `cap` of them are in
 * `out`.
 */
int
ZoneLights_Joins(
    struct ZoneLightsAround const* around,
    struct ZoneLights const* list,
    int index,
    struct ZoneLightJoin* out,
    int cap);

#endif

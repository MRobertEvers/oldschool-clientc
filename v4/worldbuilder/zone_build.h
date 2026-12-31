#ifndef V4_WORLDBUILDER_ZONE_BUILD_H
#define V4_WORLDBUILDER_ZONE_BUILD_H

/*
 * The zones of a region: the ground meshes and the models of the locs, bent and lit where they
 * stand. Each is made on the background thread, or as if it were (mapmaking/world_kind.h), and read
 * here from its bytes, a few models at a time, in any order:
 *
 *     RegionBuild_ZoneBegin(b, zone, made);
 *     while( (count = RegionBuild_ZoneNext(b, drawn, things)) >= 0 ) ... each into a group of Scene
 *
 * Which of them the map before had already is asked by name (RegionBuild_LocName).
 */
#include "engine/world_builder/world_builder.h"
#include "toridraw_types.h"

#include <stdbool.h>

struct RegionBuild;
struct TaskParcel;
struct ToriDraw_Scene;

enum
{
    /* Of one piece. */
    ZONE_PIECE = 32,
    ZONE_TILES = 8 * 8 * 4 /* level * 64 + z * 8 + x */
};

struct ZoneThing
{
    int loc;                           /* where it is among the zone's locs, or -1 */
    int tile;                          /* or which of its tiles it is the ground of */
    struct ToriDraw_ModelHandle model; /* the caller's */
    struct ToriDraw_Position place;    /* counted from the world's corner */
    void const* baked; /* its vertices for the renderer, whose format they are; good until the next
                        * RegionBuild_ZoneBegin. NULL: there are none */
};

/* ---- its locs ---- */

/* How many, and the first one's: RegionBuild_LocOf(b, zone, 0). */
int
RegionBuild_LocCount(
    struct RegionBuild const* b,
    int zone);
/* Its place in World's pool as the map was made. */
int
RegionBuild_LocOf(
    struct RegionBuild const* b,
    int zone,
    int at);
uint32_t
RegionBuild_LocName(
    struct RegionBuild const* b,
    int zone,
    int at);
struct MovingLoc
{
    int sequence;
    bool second; /* of two that have the same loc and tile: of a wall round a corner, its other half
                  */
    struct ToriDraw_Position place;
};
/* It plays a sequence: no model comes for it here. */
bool
RegionBuild_IsLocAnimated(
    struct RegionBuild const* b,
    int zone,
    int at,
    struct MovingLoc* out);

/* ---- the zones of the map before ---- */

/* What its zones were made of. They change as zones are made: what those lack is known only
 * then. */
struct WorldZoneFacts const*
RegionBuild_GetZoneFacts(struct RegionBuild const* b);
/* The zone (of the world) was made of the same squares by the same rules in the map with these
 * facts. Whether nothing of it was missing then, v3's builder says (WorldZoneFacts_Same). */
bool
RegionBuild_IsSameZone(
    struct RegionBuild const* b,
    struct WorldZoneFacts const* before,
    int x,
    int z);

/* ---- made ---- */

/* Takes `made`. */
void
RegionBuild_ZoneBegin(
    struct RegionBuild* b,
    int zone,
    struct TaskParcel* made);
/* Of that zone: another one of the same place, made for another map, with the same number is the
 * same, model by model (Scene_SetContent). */
uint64_t
RegionBuild_ZoneContent(struct RegionBuild const* b);
/* The next few. What many locs share of their models is kept in the stores of `drawn`. 0 is some
 * that draw nothing; -1: that was all. */
int
RegionBuild_ZoneNext(
    struct RegionBuild* b,
    struct ToriDraw_Scene* drawn,
    struct ZoneThing out[ZONE_PIECE]);

#endif

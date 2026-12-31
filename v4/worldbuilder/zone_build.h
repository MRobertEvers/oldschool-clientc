#ifndef V4_WORLDBUILDER_ZONE_BUILD_H
#define V4_WORLDBUILDER_ZONE_BUILD_H

/*
 * The zones of a region: the ground meshes and the models of the locs, bent and lit where they
 * stand. Each is made on the background thread, or as if it were (mapmaking/world_kind.h), and read
 * here from its bytes, a few models at a time, in any order:
 *
 *     RegionBuild_BeginZone(b, zone, made);
 *     while( (count = RegionBuild_NextZoneModels(b, drawn, things)) >= 0 ) ... each into a group of
 *     Scene
 *
 * Which of them the map before had already is asked by name (RegionBuild_GetLocHash).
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
    ZONE_MODELS_PER_STEP = 32,
    ZONE_TILES = 8 * 8 * 4 /* level * 64 + z * 8 + x */
};

struct ZoneModel
{
    int loc;                           /* where it is among the zone's locs, or -1 */
    int tile;                          /* or which of its tiles it is the ground of */
    struct ToriDraw_ModelHandle model; /* the caller's */
    struct ToriDraw_Position place;    /* counted from the world's corner */
    void const* vertices; /* its vertices for the renderer, whose format they are; good until the
                           * next RegionBuild_BeginZone. NULL: there are none */
};

/* ---- its locs ---- */

/* How many, and the first one's: RegionBuild_GetLocPoolIndex(b, zone, 0). */
int
RegionBuild_CountLocs(
    struct RegionBuild const* b,
    int zone);
/* The place of loc number `at` of this zone in World's pool. */
int
RegionBuild_GetLocPoolIndex(
    struct RegionBuild const* b,
    int zone,
    int at);

/* Identifies loc number `at` of this zone across maps (BuiltLoc::placement_hash). */
uint32_t
RegionBuild_GetLocHash(
    struct RegionBuild const* b,
    int zone,
    int at);
struct AnimatedLoc
{
    int sequence;
    bool second; /* of two that have the same loc and tile: of a wall round a corner, its other half
                  */
    struct ToriDraw_Position place;
};
/* The loc plays an animation, so its model does not come with the zone: which animation, and
 * where. False: it does not. */
bool
RegionBuild_GetAnimatedLoc(
    struct RegionBuild const* b,
    int zone,
    int at,
    struct AnimatedLoc* out);

/* ---- the zones of the map before ---- */

/* What its zones were made of. They change as zones are made: what those lack is known only
 * then. */
struct WorldZoneFacts const*
RegionBuild_GetZoneFacts(struct RegionBuild const* b);
/* Whether the zone at `x`, `z` of the world was made of the same map squares by the same rules
 * as in the map with the facts `before`. `whole`: and nothing of it was missing. */
bool
RegionBuild_IsSameZone(
    struct RegionBuild const* b,
    struct WorldZoneFacts const* before,
    int x,
    int z);

/* ---- made ---- */

/* Starts reading a zone that the worker has built. Takes `made`. */
void
RegionBuild_BeginZone(
    struct RegionBuild* b,
    int zone,
    struct TaskParcel* made);
/* A number for the contents of the zone being read: a zone of another map with the same number
 * has the same models (Scene_SetGroupHash). */
uint64_t
RegionBuild_GetZoneHash(struct RegionBuild const* b);
/* The next few models of the zone. What many locs share is kept in the stores of `drawn`. 0:
 * these have none; -1: that was all. */
int
RegionBuild_NextZoneModels(
    struct RegionBuild* b,
    struct ToriDraw_Scene* drawn,
    struct ZoneModel out[ZONE_MODELS_PER_STEP]);

#endif

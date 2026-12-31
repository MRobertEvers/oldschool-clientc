#ifndef V4_WORLDBUILDER_BUILD_INTERNAL_H
#define V4_WORLDBUILDER_BUILD_INTERNAL_H

/* worldbuilder/ alone. */
#include "mapmaking/world_kind.h"
#include "task/task_parcel.h"
#include "toridraw_wire.h"
#include "world/world_wire.h"
#include "worldbuilder/region_build.h"
#include "worldbuilder/zone_build.h"

struct RegionBuild
{
    struct TaskParcel* parcel;
    struct World* world; /* its own, until it is put in; then the live one, which has its map now */
    struct World* previous_map;
    bool installed;
    struct WorldZoneFacts facts;

    /* ---- while it is read ---- */
    bool reading_begun;
    struct World_WireReader world_reader;
    uint32_t world_units_left;           /* of the reader's units */
    struct ToriDraw_WireIn painter_grid; /* the bytes behind the World's */

    /* ---- the zone that is being read ---- */
    int zone;
    struct TaskParcel* zone_parcel;
    struct ToriDraw_WireIn zone_reader;
    int next_loc;
    int next_tile;
    int next_model;
};

static inline struct BuiltRegion const*
RegionBuild_GetHeader(struct RegionBuild const* b)
{
    return TASK_PARCEL_READ_ROOT(b->parcel, struct BuiltRegion);
}

#endif

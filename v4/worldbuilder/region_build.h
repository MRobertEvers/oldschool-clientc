#ifndef V4_WORLDBUILDER_REGION_BUILD_H
#define V4_WORLDBUILDER_REGION_BUILD_H

/*
 * The region of a WorldWindow: all that the game must know of a map (heights, what blocks, which
 * loc stands where), in a World that is nobody's yet. It touches nothing that is in use. It is made
 * on the background thread, or as if it were (mapmaking/world_kind.h), and read here from its
 * bytes, a piece at a time. What is drawn of it is read afterwards, zone by zone (zone_build.h).
 *
 *     b = RegionBuild_New(made);
 *     while( !RegionBuild_Step(b) ) ... another turn
 *     ... World_SwapScene(live, RegionBuild_World(b)), and the multilocs are taken
 *     RegionBuild_SetInstalled(b, live);
 *     ... its zones ...
 *     RegionBuild_Free(b);
 */
#include "game/rs_loc_tasks.h"
#include "toridraw_wire.h"

#include <stdbool.h>

struct RegionBuild;
struct TaskParcel;
struct World;

/* Reads a region that the worker has built. Takes `made`. */
struct RegionBuild*
RegionBuild_New(struct TaskParcel* made);
void
RegionBuild_Free(struct RegionBuild* b); /* at any time; NULL is fine */
/* Reads the next piece. True: all is read. */
bool
RegionBuild_Step(struct RegionBuild* b);

/* ---- read ---- */

/* The World with this map. It knows only how many sounds a loc has; who knows its type fills in
 * which (World_AreaSound::sound_ids). */
struct World*
RegionBuild_World(struct RegionBuild* b);
/* The locs whose shape a varp chooses, also those that show nothing now. The caller frees them
 * (ToriMem_Scene). */
struct RS_LocChange*
RegionBuild_TakeMultilocs(
    struct RegionBuild* b,
    int* out_count);
/* Which loc stands on which tile, in bytes for the painter (painter/painter_map.h). Valid as
 * long as `b`. */
struct ToriDraw_WireIn
RegionBuild_PainterGrid(struct RegionBuild const* b);
/* The World and the grid are read: their bytes, some megabytes, are freed. What stays says which
 * locs there are. */
void
RegionBuild_FreeMapBytes(struct RegionBuild* b);

/* The map was put into `live`: from now on that is the World with this map. */
void
RegionBuild_SetInstalled(
    struct RegionBuild* b,
    struct World* live);
/* Frees the map that was replaced. Called apart, because it can take a millisecond. */
void
RegionBuild_FreePreviousMap(struct RegionBuild* b);

#endif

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

/* Takes `made`. */
struct RegionBuild*
RegionBuild_New(struct TaskParcel* made);
void
RegionBuild_Free(struct RegionBuild* b); /* at any time; NULL is fine */
/* One piece. True: all of it is read. */
bool
RegionBuild_Step(struct RegionBuild* b);

/* ---- read ---- */

/* Of a loc that sounds, World has only how many sounds it has: whoever knows its type says which
 * (World_AreaSound::sound_ids). */
struct World*
RegionBuild_World(struct RegionBuild* b);
/* The locs that varps choose, those that are nothing now included: what stands at such a place
 * changes without a packet for it. The caller's (ToriMem_Scene). */
struct RS_LocChange*
RegionBuild_TakeMultilocs(
    struct RegionBuild* b,
    int* out_count);
/* What stands on which tile, in bytes that are the Painter's to read (painter/drawn_map.h). They go
 * with `b`. */
struct ToriDraw_WireIn
RegionBuild_PainterGrid(struct RegionBuild const* b);

/* `live` has its map now. */
void
RegionBuild_SetInstalled(
    struct RegionBuild* b,
    struct World* live);
/* The map that `live` had before: it can take a millisecond. */
void
RegionBuild_FreeOldMap(struct RegionBuild* b);

#endif

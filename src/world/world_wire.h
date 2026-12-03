#ifndef WORLD_WIRE_H
#define WORLD_WIRE_H

/*
 * A built World's scene half as bytes: what World_SwapScene exchanges --
 * the window, the height and collision maps, the minimap, the painter (with
 * its occluders), the tile flags and raises, the scenery and terrain pools,
 * the info table, the map icons and area sounds. The world rebuild's worker
 * half writes it from the World it built; its client reads it into a staging
 * World that World_ResetScene* has just allocated for the same window.
 *
 * Element ids are the writer's (its own scene's): the reader maps each one
 * through `remap`, the client's table from the worker's ids to the ones its
 * scene gave the same elements.
 */

#include "toridraw_wire.h"

#include <stdint.h>

struct World;
struct ToriRS_Location;

/* The id the reader's scene gave the writer's element `element_id` (>= 0). */
typedef int (*WorldWire_RemapFn)(
    void* userdata,
    int element_id);

/* The random ambient sound ids of loc `loc_id`, borrowed from a config that
 * outlives the scene (an area sound borrows them, World_AddAreaSound), and
 * their count in *count; NULL when it has none. */
typedef int const* (*WorldWire_SoundIdsFn)(
    void* userdata,
    int loc_id,
    int* count);

void
World_WireScenePut(
    struct ToriDraw_WireOut* out,
    struct World const* world);

/*
 * Read into `world`, which World_ResetScene / World_ResetSceneChunkList has
 * allocated for the same window (asserted against the stream), with no
 * scenery listener and empty pools. Leaves it load_complete.
 */
void
World_WireSceneGet(
    struct ToriDraw_WireIn* in,
    struct World* world,
    WorldWire_RemapFn remap,
    WorldWire_SoundIdsFn sound_ids,
    void* userdata);

/*
 * What a built scene holds, counted and checksummed: the game thread's view of
 * a world after a swap, for a log line, the page's black box (world_swap) and
 * a test to compare a threaded World with an inline one of the same zone.
 * Every checksum is of the scene-built tables the wire carries; the scenery's
 * is order-free (its slots are element indices, which differ between scenes).
 * `scenery_pickable`: live entities World_SceneryGetByElementId finds by their
 * own element (a pick reaches them); `minimap_ground`: tiles of any level with
 * a ground colour (an underlay or a coloured overlay) -- 0 is a black minimap.
 */
struct World_SceneSummary
{
    int scenery;
    int scenery_pickable;
    int scenery_interactive;
    int terrain;
    int minimap_ground;
    int minimap_underlay;
    int minimap_walls;
    int minimap_locs;
    int mapfuncs;
    int mapscenes;
    int area_sounds;
    uint32_t sum_scenery;
    uint32_t sum_heights;
    uint32_t sum_collision;
    uint32_t sum_tile_flags;
    uint32_t sum_obj_raise;
    uint32_t sum_minimap;
    uint32_t sum_icons;
};

void
World_SceneSummaryOf(
    struct World* world,
    struct World_SceneSummary* out);

#endif

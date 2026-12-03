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

#endif

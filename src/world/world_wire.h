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

void
World_WireScenePut(
    struct ToriDraw_WireOut* out,
    struct World const* world);

/*
 * Read into `world`, which World_ResetScene / World_ResetSceneChunkList has
 * allocated for the same window (asserted against the stream), with empty
 * pools. Leaves it load_complete.
 *
 * What only the reader's side can know is left for it, before anything reads
 * the world: every scenery and terrain record still names the WRITER's scene
 * element, and every area sound with ids has `sound_ids` NULL (its loc_id and
 * sound_id_count are read). The bridge rewrites both (app_world_job.c).
 */
void
World_WireSceneGet(
    struct ToriDraw_WireIn* in,
    struct World* world);

#endif

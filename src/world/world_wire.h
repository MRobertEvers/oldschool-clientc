#ifndef WORLD_WIRE_H
#define WORLD_WIRE_H

/*
 * A built World's scene half as bytes: what World_SwapScene exchanges --
 * the window, the height and collision maps, the minimap, the tile flags
 * and raises, the scenery and terrain pools, the info table, the map icons
 * and area sounds. The world rebuild's region task writes it from the World
 * it built (the painter travels beside it, painter_wire_put); its client
 * reads it into a staging World that World_ResetScene* has just allocated
 * for the same window.
 *
 * Element ids on the wire are the writer's, its own scene's.
 */

#include "toridraw_wire.h"
#include "toridraw_wire_sections.h"

#include <stdint.h>

struct World;
struct ToriRS_Location;

void
World_WireScenePut(
    struct ToriDraw_WireOut* out,
    struct World const* world);

/*
 * THE READER, some units at a time, and any number of worlds beside each other.
 * Begin looks over the stream (the scene half and the provenance) and copies
 * nothing: how many units there are is known then, and `bytes` stay to the end.
 *
 * `world` is one World_ResetScene / World_ResetSceneChunkList has allocated for
 * the same window (asserted), with empty pools; End leaves it load_complete.
 *
 * The MAP says which element here the writer's is, and a record goes to the slot
 * of its element's index; NULL: the ids and slots stay the writer's.
 *
 * An area sound with ids has `sound_ids` NULL (its loc_id and sound_id_count
 * are read): whoever reads attaches its own config's.
 */
enum World_WireSection
{
    WORLD_WIRE_HEAD = 0,
    WORLD_WIRE_HEIGHTS,
    WORLD_WIRE_COLLISION, /* a level each */
    WORLD_WIRE_FLAGS = WORLD_WIRE_COLLISION + 4,
    WORLD_WIRE_RAISE,
    WORLD_WIRE_MINIMAP,
    WORLD_WIRE_MAPSCENES,
    WORLD_WIRE_SOUNDS,
    WORLD_WIRE_INFOS,
    WORLD_WIRE_SLOTS,
    WORLD_WIRE_RECORDS,
    WORLD_WIRE_TERRAIN,
    WORLD_WIRE_SECTIONS
};

struct World_WireReader
{
    struct ToriDraw_WireSection sections[WORLD_WIRE_SECTIONS];
    struct ToriDraw_WireCursor cursor;
    int window[9];
    int route_window[4];
    int minimap[3];
    int colour_count;
    int mapfunc_count;
    int record_slots;
    int record_next;
    uint8_t const* colours;
    uint8_t const* mapfuncs;
    uint8_t const* nodes;
    uint8_t const* provenance;
};

void
World_WireReader_Begin(
    struct World_WireReader* self,
    struct ToriDraw_WireIn* in);

uint32_t
World_WireReader_Units(struct World_WireReader const* self);

void
World_WireReader_Read(
    struct World_WireReader* self,
    struct World* world,
    struct ToriDraw_WireMap const* map,
    uint32_t units);

/* All of it is read. */
void
World_WireReader_End(
    struct World_WireReader const* self,
    struct World* world);

/* The scenery's provenance (TORIRS_LOC_PROVENANCE), which is not the scene's: right
 * after the scene's own. Nothing in a build without it. */
void
World_WireProvenancePut(
    struct ToriDraw_WireOut* out,
    struct World const* world);

/*
 * What a built scene holds, counted and checksummed: the game thread's view of
 * a world after a swap, for a log line, the page's black box (world_swap) and
 * a test to compare a threaded World with an inline one of the same zone.
 * Every checksum is of the scene-built tables the wire carries; the scenery's
 * is order-free (its slots are element indices, which differ between scenes).
 * `scenery_pickable`: live entities a lookup by their own element finds (a
 * pick reaches them) -- left 0 here, counted by the caller with the bridge's
 * SceneryElement_PickableCount, since World does not decode element ids;
 * `minimap_ground`: tiles of any level with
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

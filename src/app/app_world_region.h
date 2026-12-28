#ifndef APP_WORLD_REGION_H
#define APP_WORLD_REGION_H

/*
 * The regions of worlds coming, in use and going (app_world_region.c). Each call
 * is one command of the world stream (worldstream/worldstream.h) carried out.
 */

#include "coop/coop_parcel.h"
#include "engine/world_builder/world_ask.h"
#include "engine/world_builder/world_wire_parts.h"
#include "toridraw_scene_zones.h"
#include "world/world_wire.h"
#include "worldstream/worldstream.h"

#include <stdint.h>

struct App;
struct ToriRS_Task;
struct World;
struct WorldBuilder;

struct AppWorldRegion
{
    WorldStreamId id;
    struct WorldStreamWindow at;
    /* What was asked for; of kind NONE: built in place, and nothing of it is made
     * elsewhere. */
    struct WorldAsk ask;
    /* `ask` on the coop shelf, for whoever makes the region and its zones; 0: not
     * there, and what made it is let go (app_world_region_made_whole). */
    uint64_t window;
    /* What makes it, until it has. */
    struct ToriRS_Task* task;
    struct CoopParcel* part;
    struct WorldRegionReader reader;
    uint32_t read_units;
    uint32_t units;
    /* What it holds, for the line that says so; nothing unless that is on. */
    struct World_SceneSummary sum;
    /* What it is read into, until it is in use; from the commit of the next one,
     * the scene it was. */
    struct World* world;
    struct WorldBuilder* builder;
    /* By place: the scene's zone it takes over, or NONE; its zone is of this
     * region's making; a version of it was begun as this region's. */
    ToriDraw_ZoneId* carried;
    uint8_t* made;
    uint8_t* begun;
    /* Zones made of it, or being made, that are not on their elements yet: which
     * element is which is kept for them when the rest is gone. */
    int readers;
    bool gone;
};

struct AppWorldRegion*
app_world_region_named(
    struct App* app,
    WorldStreamId id);

/* The place of a world zone in its window; -1: not in it. */
int
app_world_region_place(
    struct AppWorldRegion const* region,
    int zone_x,
    int zone_z);

/* Its key on the coop shelf, for one more zone of it. */
uint64_t
app_world_region_window(
    struct App* app,
    struct AppWorldRegion* region);

/* Every zone of it is made: what it was made with goes, 10 MB and more on whichever
 * thread that was. A zone made of it later has the region made again there. */
void
app_world_region_made_whole(
    struct App* app,
    WorldStreamId id);

/* MAKE_REGION: of what the stream was asked for last. */
void
app_world_region_make(
    struct App* app,
    WorldStreamId id,
    struct WorldStreamWindow window);

/* The same, of a world that was built in place. */
void
app_world_region_built(
    struct App* app,
    WorldStreamId id,
    struct WorldStreamWindow window);

/* LAND_REGION. */
void
app_world_region_land(
    struct App* app,
    WorldStreamId id,
    uint32_t from,
    uint32_t amount);

/* LEAVE, the scene's half: `id` is in use, and the game's World has no scene after it.
 * The region has it, to be freed with it. */
void
app_world_region_leave(
    struct App* app,
    WorldStreamId id);

/* COMMIT, the scene's half: `before` was in use, or NONE. */
void
app_world_region_commit(
    struct App* app,
    WorldStreamId id,
    WorldStreamId before);

/* The World of a region that is all read and not in use yet; NULL: it is not, or
 * there is no such region. */
struct World const*
app_world_region_read(
    struct App const* app,
    WorldStreamId id);

/* CANCEL_REGION. */
void
app_world_region_cancel(
    struct App* app,
    WorldStreamId id);

/* FREE_REGION: units [from, from + amount) of `total`. */
void
app_world_region_free(
    struct App* app,
    WorldStreamId id,
    uint32_t from,
    uint32_t amount,
    uint32_t total);

/* A zone is begun as place `place` of it; and that zone needs nothing of it any
 * more. */
void
app_world_region_read_by(
    struct App* app,
    WorldStreamId id,
    int place);

void
app_world_region_read_done(
    struct App* app,
    WorldStreamId id);

#endif

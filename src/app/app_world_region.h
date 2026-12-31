#ifndef APP_WORLD_REGION_H
#define APP_WORLD_REGION_H

/*
 * The regions of worlds coming, in use and going (app_world_region.c). Each call
 * is one command of the world stream (worldstream/worldstream.h) carried out.
 */

#include "task/task_parcel.h"
#include "engine/world_builder/world_ask.h"
#include "engine/world_builder/world_patch.h"
#include "engine/world_builder/world_wire_parts.h"
#include "toridraw_scene_zones.h"
#include "world/world_wire.h"
#include "worldstream/worldstream.h"

#include <stdint.h>

struct App;
struct AppWorldStream;
struct ToriRS_Task;
struct World;
struct WorldBuilder;

/* A minimap image baked before its World is in use (app_world_load.c). */
struct WorldMapAhead
{
    uint32_t* argb;
    int w;
    int h;
    int level;
    bool whole;
};

struct AppWorldRegion
{
    WorldStreamId id;
    struct WorldStreamWindow at;
    /* What was asked for. */
    struct WorldAsk ask;
    /* `ask` on the sealed tasks' shelf, for whoever makes the region and its zones; 0: not
     * there, and what made it is let go (app_world_region_made_whole). */
    uint64_t window;
    /* What makes it, until it has. */
    struct ToriRS_Task* task;
    struct TaskParcel* part;
    struct WorldRegionReader reader;
    uint32_t read_units;
    uint32_t units;
    /* What its making cost, for the commit's lines. */
    double t_make_ms;
    double t_made_ms;
    int build_units;
    int rounds;
    int locs;
    int models;
    /* What it holds, for the line that says so; nothing unless that is on. */
    struct World_SceneSummary sum;
    /* From the reading to the commit. */
    struct WorldMapAhead map;
    /* What it is read into, until it is in use; from the commit of the next one,
     * the scene it was. */
    struct World* world;
    struct WorldBuilder* builder;
    /* By place: the scene's zone it takes over, or NONE; its zone is of this
     * region's making; a version of it was begun as this region's; and it is this region's
     * to free (worldstream/zone_owners.h). */
    ToriDraw_ZoneId* carried;
    uint8_t* made;
    uint8_t* begun;
    uint8_t* owns;
    /* Zones made of it, or being made, that are not on their elements yet: which
     * element is which is kept for them when the rest is gone. */
    int readers;
    bool gone;
    /*
     * AN EDIT'S: the same window as the one in use, of which only the zones `plan`
     * marks are other. They are made of `patch`, the small window round them, a region
     * of its own that is in no list (`id` NONE) and is made and read as any; the
     * commit takes the rest from the region that was in use. NULL: the window is made
     * whole.
     */
    struct WorldPatchPlan* plan;
    struct AppWorldRegion* patch;
};

struct AppWorldRegion*
app_world_region_named(
    struct AppWorldStream* s,
    WorldStreamId id);

/* Of the root view's region in use, which has one while it is being committed; NULL:
 * there is no region. */
struct WorldMapAhead*
app_world_region_map_ahead(struct App const* app);

/* The place of a world zone in its window; -1: not in it. */
int
app_world_region_place(
    struct AppWorldRegion const* region,
    int zone_x,
    int zone_z);

/* Its key on the sealed tasks' shelf, for one more zone of it. */
uint64_t
app_world_region_window(
    struct AppWorldStream* s,
    struct AppWorldRegion* region);

/* Every zone of it is made: what it was made with goes, 10 MB and more on whichever
 * thread that was. A zone made of it later has the region made again there. */
void
app_world_region_made_whole(
    struct AppWorldStream* s,
    WorldStreamId id);

/* What place `place` of it is made of -- itself, or its patch -- and which place of
 * that it is. */
struct AppWorldRegion*
app_world_region_source(
    struct AppWorldRegion* region,
    int place,
    int* place_in);

/* ZoneOwners::zone_at. */
uint32_t
app_world_region_zone_at(
    void* region,
    int place);

/* The scene's zone at place `place`, once it is read; NONE before. */
ToriDraw_ZoneId
app_world_region_zone(
    struct AppWorldRegion* region,
    int place);

/* MAKE_REGION: of what the stream was asked for last. */
void
app_world_region_make(
    struct AppWorldStream* s,
    WorldStreamId id,
    struct WorldStreamWindow window);

/* LAND_REGION. */
void
app_world_region_land(
    struct AppWorldStream* s,
    WorldStreamId id,
    uint32_t from,
    uint32_t amount);

/* LEAVE, the scene's half: `id` is in use, and the game's World has no scene after it.
 * The region has it, to be freed with it. */
void
app_world_region_leave(
    struct AppWorldStream* s,
    WorldStreamId id);

/* COMMIT of an edit's, the scene's half: what `before` had is `id`'s, but for the zones
 * that were touched. */
void
app_world_region_commit_patch(
    struct AppWorldStream* s,
    WorldStreamId id,
    WorldStreamId before);

/* COMMIT, the scene's half: `before` was in use, or NONE. */
void
app_world_region_commit(
    struct AppWorldStream* s,
    WorldStreamId id,
    WorldStreamId before);

/* The World of a region that is all read and not in use yet; NULL: it is not, or
 * there is no such region. */
struct World const*
app_world_region_read(
    struct AppWorldStream const* s,
    WorldStreamId id);

/* CANCEL_REGION. */
void
app_world_region_cancel(
    struct AppWorldStream* s,
    WorldStreamId id);

/* FREE_REGION: units [from, from + amount) of `total`. */
void
app_world_region_free(
    struct AppWorldStream* s,
    WorldStreamId id,
    uint32_t from,
    uint32_t amount,
    uint32_t total);

/* A zone is begun as place `place` of it; it is let go before it was made; and it needs
 * nothing of the region any more. */
void
app_world_region_read_by(
    struct AppWorldStream* s,
    WorldStreamId id,
    int place);

void
app_world_region_not_begun(
    struct AppWorldStream* s,
    WorldStreamId id,
    int place);

void
app_world_region_read_done(
    struct AppWorldStream* s,
    WorldStreamId id);

#endif

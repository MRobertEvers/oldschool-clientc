#ifndef APP_WORLD_STREAM_H
#define APP_WORLD_STREAM_H

/*
 * THE WORLD OF ONE VIEW, as it comes in: the root scene's, or that of a boat's deck.
 * Which region and which zones are made, read, shown and freed is decided by the
 * module (worldstream/worldstream.h); this is what the client keeps beside it
 * (app_world_stream.c), and the regions there are (app_world_region.c).
 *
 * There is one for as long as its view wants a world or has one. All of a deck's is
 * the root's but for what only the root has: a renderer that keeps its zones, packets
 * held, a map image, a camera to look from.
 */

#include "app/app_world_region.h"
#include "engine/world_builder/world_ask.h"
#include "game/rs_pending.h"
#include "task/task_runner.h"
#include "worldstream/worldstream.h"
#include "worldstream/zone_owners.h"

#include <stdbool.h>
#include <stdint.h>

struct App;
struct AppWorldFound;
struct AppWorldZone;

/* The module's bound of regions at once, and as many that are kept for the zones still
 * to be read. */
#define APP_WORLD_REGIONS_MAX 16
_Static_assert(APP_WORLD_REGIONS_MAX <= ZONE_OWNERS_REGIONS_MAX, "each of them has a place there");

struct AppWorldStream
{
    struct App* app;
    int view;
    struct AppWorldRegion* regions[APP_WORLD_REGIONS_MAX];
    /* Who frees the scene's zones that they name. */
    struct ZoneOwners owners;
    /* The rebuild in progress: listed for whoever waits it out, and the owner of the
     * view's built trigger (app_world_stream_begin). */
    struct RS_Continuation rebuild;
    struct ToriRS_TriggerOwner owner;
    struct WorldStream* module;
    int side_max;
    /* By WorldStream_Slot, `slots` of them. */
    struct AppWorldZone* zones;
    int slots;
    /* The slots something is to come for: a made zone, its parts. */
    int* busy;
    int busy_count;
    /* The region in use, and the one wanted last. */
    WorldStreamId region;
    WorldStreamId wanted;
    /* What that one is, until its region is begun and has it; and for an edit's, what
     * is made of it (`ask` is the small window's then). */
    struct WorldAsk ask;
    struct WorldPatchPlan* plan;
    /* A command the renderer could not do yet. */
    struct WorldStreamCommand retry;
    bool retries;
    /* The renderer it was last told of, and the zones that one may hold still. */
    bool sends;
    uint32_t losses;
    struct AppWorldFound* found;
    unsigned found_next;
    /* The changes of zones the module was last told of
     * (ToriDraw_Scene::zones_changed). */
    unsigned changes;
    bool changes_told;
    int player_x;
    int player_z;
    /* The middle of the window wanted last. */
    int middle_x;
    int middle_z;
    /* A picture of the committed window could be drawn once. */
    bool near_seen;
    /* The last region whose zones have all been shown, and the figures of the
     * one that streams (TORIRS_REBUILD_TIMING). */
    WorldStreamId whole;
    /* What the next picture is to have of the window: what the renderer is still to
     * have of that goes to it before (App_WorldStreamRendered). All of it, when the
     * caller waits for it (App_WorldStreamFinish). */
    enum
    {
        APP_WORLD_PICTURE_AS_IT_COMES = 0,
        APP_WORLD_PICTURE_NEAR,
        APP_WORLD_PICTURE_WHOLE,
    } picture;
    /* How far letting go of what only its making needed is (enum StreamTidy), and how
     * far its caches are. */
    int tidies;
    int caches_at;
    int frames;
    int frames_near;
    uint64_t t_want_us;
    uint64_t t_begin_us;
    uint64_t t_region_us;
    uint64_t t_near_us;
};

/* The one of `view`, made if there is none. */
struct AppWorldStream*
app_world_stream_open(
    struct App* app,
    int view);

/* The one of `view`, or NULL. */
struct AppWorldStream*
app_world_stream_of(
    struct App const* app,
    int view);

/* The view's builder. */
struct WorldBuilder*
app_world_stream_builder(struct AppWorldStream const* s);

/* The scene's zone the window that is coming takes over at a world zone, or NONE. */
ToriDraw_ZoneId
app_world_stream_carried(
    struct AppWorldStream* s,
    int zone_x,
    int zone_z);

/* The one drawn at a world zone now, or NONE. */
ToriDraw_ZoneId
app_world_stream_drawn(
    struct AppWorldStream* s,
    int zone_x,
    int zone_z);

/* By place of `region`'s window: 1, its map is the one in use there. */
void
app_world_stream_same(
    struct AppWorldStream* s,
    struct AppWorldRegion const* region,
    uint8_t* same);

/* An edit of the world `s` has in use: the same window is wanted, and only what `edits`
 * touch of it is made. False: not now, some of it is still being made. */
bool
app_world_stream_edit(
    struct AppWorldStream* s,
    struct WorldEdits const* edits);

/* The game's half of a COMMIT, whose window is `region`'s: of an edit
 * (app_world_edit.c). */
void
app_world_edit_commit(
    struct AppWorldStream* s,
    WorldStreamId region,
    WorldStreamId before);

/* The game's half of a COMMIT, whose window is `region`'s: of a deck
 * (app_world_deck.c). */
void
app_world_deck_commit(
    struct AppWorldStream* s,
    WorldStreamId region,
    WorldStreamId before);

#endif

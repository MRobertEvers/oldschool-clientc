#ifndef WORLD_PATCH_H
#define WORLD_PATCH_H

/*
 * A PATCH: what an edit of a world that is in use changes, made anew.
 *
 * The records the world was made from have changed somewhere (the map editor's
 * tiles and locs, in the client's caches). The zones something of which reads what
 * changed are TOUCHED. A small window round them, with room for all that they read,
 * is made like any other (WorldAsk, the sealed tasks), and of it only the touched
 * zones are taken: what the game reads of them goes into the World in use
 * (WorldPatch_Apply), what is drawn of them is a new version of each zone. So the
 * work follows the edit and not the window, and an edited world is what the same
 * records give when it is made whole.
 */

#include "engine/world_builder/world_ask.h"
#include "engine/world_builder/world_builder.h"
#include "toridraw_scene_zones.h"
#include "worldstream/worldstream.h"

#include <stdbool.h>
#include <stdint.h>

struct ToriRS_Location;

/* The rectangles kept apart: one more is joined to the last. */
#define WORLD_EDITS_MAX 64

/* What about them changed: what reads it is not the same. */
enum WorldEditKind
{
    WORLD_EDIT_HEIGHT = 1,
    /* An underlay or an overlay. */
    WORLD_EDIT_PAINT = 2,
    /* A tile's settings: a bridge, a roof, what blocks. Taken for both. */
    WORLD_EDIT_SETTINGS = 4,
    WORLD_EDIT_LOC = 8,
    /* A loc that may share its light with those beside it. */
    WORLD_EDIT_LIGHT = 16,
};

/* What changed since the world was made: tiles of the world, both ends in it. */
struct WorldEdits
{
    int count;
    struct WorldEditRect
    {
        /* WorldEditKind, or-ed. */
        unsigned kinds;
        int x0;
        int z0;
        int x1;
        int z1;
    } rects[WORLD_EDITS_MAX];
};

/* The ground of these tiles. */
void
WorldEdits_Add(
    struct WorldEdits* edits,
    unsigned kinds,
    int x0,
    int z0,
    int x1,
    int z1);

/* A loc that came or went: the tiles it stood on, from its south-west one. `config`
 * NULL: it is not here yet. */
void
WorldEdits_AddLoc(
    struct WorldEdits* edits,
    struct ToriRS_Location const* config,
    int x,
    int z,
    int angle);

struct WorldPatchPlan
{
    /* The window to make, inside the one in use. */
    struct WorldStreamWindow at;
    /* By place of it: 1, the zone is touched. */
    uint8_t zones[WORLD_STREAM_SIDE_MAX * WORLD_STREAM_SIDE_MAX];
};

/* What `edits` touch of the world `ask` says, which `live` has: from the locs that
 * stand there by the records of now. False: nothing of the window. */
bool
WorldPatch_Plan(
    struct WorldPatchPlan* plan,
    struct WorldBuilder* live,
    struct WorldAsk const* ask,
    struct WorldEdits const* edits);

/* The small window's own ask: `ask`'s rules, squares and varps. */
void
WorldPatch_Ask(
    struct WorldPatchPlan const* plan,
    struct WorldAsk const* ask,
    struct WorldAsk* out);

/*
 * The touched zones of `made`, the small window read into a World of its own beside
 * `live` in the same scene, into `live`. `now`, by place of the small window: the
 * scene's zone `made` has there; `old`: the one `live` had. The elements of `old`
 * are still there, for the picture and for whoever frees the zone.
 */
void
WorldPatch_Apply(
    struct WorldBuilder* live,
    struct WorldBuilder* made,
    uint8_t const* zones,
    ToriDraw_ZoneId const* old,
    ToriDraw_ZoneId const* now);

#endif

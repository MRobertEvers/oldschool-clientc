#ifndef WORLD_ASK_H
#define WORLD_ASK_H

/*
 * WHICH WORLD IS WANTED, as data: the window, the map squares it reads, an
 * instance's grid, the rules it is built by and the varps its multilocs are
 * resolved against. Whoever wants a world fills one in -- a REBUILD, a boat's
 * deck, a list of squares with no server, the map editor -- and whoever makes it
 * reads nothing else of the client's.
 *
 * It holds no pointer into its owner: the varps' values are its own copy, and
 * their type tables are the client's, which stay as long as it is connected.
 * The sealed tasks are told it as a parcel (WorldAsk_Parcel).
 */

#include "coop/coop_parcel.h"
#include "engine/torirs_lowmem.h"
#include "engine/world_builder/world_builder.h"
#include "library/cache_library_words.h"
#include "varp/varp_manager.h"
#include "worldstream/worldstream.h"

#include <stdint.h>

struct WorldAsk
{
    /* NONE: nothing is asked for. */
    enum WorldBuildKind kind;
    /* The world view it is for. */
    int view;
    /* The side in tiles, a multiple of 8, and the centre zone: of a list of squares
     * -1, -1, for they alone say where it is. */
    int zone_x;
    int zone_z;
    int scene_size;
    /* The squares it reads: (map x, map z) pairs. */
    int square_count;
    int squares[CACHE_LIBRARY_SQUARES_MAX * 2];
    /* An instance's: which zone each of its zones is a copy of
     * (PKT_MAP_REBUILD_ZONES). */
    int32_t templates[CACHE_LIBRARY_TEMPLATES];
    /* The low-memory rules, and the level they build. */
    struct ToriRS_LowMem lowmem;
    int lowmem_level;
    int loc_occluders_off;
    int ground_decor_blocks_inactive;
    /* The values are its own (WorldAsk_TakeVarps). */
    struct VarPManager varps;
};

/* A window round a centre zone. `templates` NULL: of the map as it lies. */
void
WorldAsk_Centre(
    struct WorldAsk* ask,
    int zone_x,
    int zone_z,
    int scene_size,
    int const* squares_xz,
    int square_count,
    int32_t const* templates);

/* The squares listed: the window is the smallest that holds them all. */
void
WorldAsk_Squares(
    struct WorldAsk* ask,
    int const* squares_xz,
    int square_count);

/* The values `live` has now. */
void
WorldAsk_TakeVarps(
    struct WorldAsk* ask,
    struct VarPManager const* live);

/* What it owns goes, and it asks for nothing. Accepts one that was only zeroed. */
void
WorldAsk_Clear(struct WorldAsk* ask);

/* `to`, which asked for nothing, has what `from` had, and `from` nothing. */
void
WorldAsk_Move(
    struct WorldAsk* to,
    struct WorldAsk* from);

/* The world `from` asked for, once more: by which rules and varps is not said. */
void
WorldAsk_Again(
    struct WorldAsk* ask,
    struct WorldAsk const* from);

/* In zones of the world. */
struct WorldStreamWindow
WorldAsk_Window(struct WorldAsk const* ask);

/* The rules, onto a builder that builds or reads it. */
void
WorldAsk_Rules(
    struct WorldAsk const* ask,
    struct WorldBuilder* builder);

/* The sealed tasks' window (struct CoopWorldWindow). */
struct CoopParcel*
WorldAsk_Parcel(
    struct WorldAsk const* ask,
    struct CacheLibraryCache const* cache);

#endif

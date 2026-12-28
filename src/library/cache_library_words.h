#ifndef CACHE_LIBRARY_WORDS_H
#define CACHE_LIBRARY_WORDS_H

/*
 * What a sealed task says to its loop's library, and what it is answered
 * (task/task_sealed.h, RECORDS): plain parcels, no address in them.
 *
 * Includes: the parcel, the wire profile, libc.
 */

#include "task/task_parcel.h"
#include "task/kinds/task_cache_profile.h"

#include <stdint.h>

/* The most map squares a window reads. */
#define CACHE_LIBRARY_SQUARES_MAX 64
/* An instance's template grid, by level, zone x, zone z. */
#define CACHE_LIBRARY_TEMPLATES (4 * 13 * 13)

/* The cache a need is of. A worker's library opens it by this; the client's
 * has it open. */
struct CacheLibraryCache
{
    struct TaskCacheProfile profile;
    /* The persisted store: a label in the browser. */
    char dir[1024];
};

enum CacheLibraryWhat
{
    /* Everything the region of a window is built from: its squares, their
     * floors, its locs and what they may turn into. Not their models. */
    CACHE_LIBRARY_WINDOW = 1,
    /* The records listed. */
    CACHE_LIBRARY_RECORDS,
};

/* A record, as the asset table names it (engine/asset_requests.h). */
struct CacheLibraryRecord
{
    int32_t kind;
    int32_t id;
    int32_t variant;
};

struct CacheLibraryNeed
{
    struct CacheLibraryCache cache;
    int32_t what;
    /* A window. `zone_x` < 0: its squares alone say what it is. */
    int32_t zone_x;
    int32_t zone_z;
    int32_t scene_size;
    int32_t square_count;
    int32_t squares[CACHE_LIBRARY_SQUARES_MAX * 2];
    int32_t instance;
    int32_t templates[CACHE_LIBRARY_TEMPLATES];
    /* Records. */
    int32_t record_count;
    TaskOffset records;
};

/* What only the client can say of a texture or a sequence: it draws them, and
 * no other library loads one. */
struct CacheLibraryTexture
{
    int32_t id;
    int32_t present;
    int32_t average_hsl;
};

struct CacheLibrarySequence
{
    int32_t id;
    /* It can be bound to an element now. */
    int32_t present;
    int32_t frame_count;
    int32_t skeletal;
};

enum CacheLibraryWord
{
    /* The client cannot have it either: the cache has none, or nobody can read
     * it. What is built without it is what the client would build. */
    CACHE_LIBRARY_NOWHERE = 1,
    /* A square's scenery, in a cache that encrypts it: there, and the client has
     * no key of it. It is one that reads plain. */
    CACHE_LIBRARY_NO_KEY,
};

/* What the client says of a record that a worker asked for, where it is not that
 * the store has it now. */
struct CacheLibrarySaid
{
    struct CacheLibraryRecord record;
    int32_t word;
};

struct CacheLibraryHave
{
    int32_t texture_count;
    TaskOffset textures;
    int32_t sequence_count;
    TaskOffset sequences;
    /* With a window: of the materials, those that are not for a model drawn in SD: int32_t. */
    int32_t hd_count;
    TaskOffset hd;
    /* A window's locs, what they may turn into with them: int32_t. */
    int32_t loc_count;
    TaskOffset locs;
    int32_t model_count;
    /* The client's, to a worker's library: struct CacheLibrarySaid. */
    int32_t said_count;
    TaskOffset said;
    /* Records a worker's store has not got, or has and could not read, that the
     * client has and could not put there: what is built without them is not what
     * the client would build. And the kind of the first (engine/asset_requests.h).
     * The client's own library says 0. */
    int32_t missing;
    int32_t missing_kind;
    /* Records nobody can read: built without. */
    int32_t failed;
    /* Times the client was asked. */
    int32_t rounds;
};

#endif

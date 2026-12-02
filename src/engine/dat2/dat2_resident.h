#ifndef DAT2_RESIDENT_H
#define DAT2_RESIDENT_H

/*
 * A cache table held in memory whole, as its raw containers.
 *
 * WHY. A client script never waits on an asset (task_cs2_run.c, the yield
 * table): what it calls and what it reaches into must be answerable while it
 * runs. The reference keeps two archives resident from its loading screen for
 * exactly that -- the clientscripts and the interfaces, loaded before it says
 * "Loaded interfaces" (deob Statics.java 38779-38783) -- and decodes a script
 * or an interface group from those bytes synchronously the first time it is
 * named (Statics.method6974, class340.method7901). This is that store.
 *
 * WHAT IS KEPT. Each group's container exactly as the cache's idx record
 * addresses it: the compression byte, the lengths and the compressed payload.
 * A script is its own group and an interface group its own container, so
 * this is "compressed per group with random access" -- the densest form a
 * single group can still be decoded from on its own. Decoding one is a
 * bzip2/gzip pass over a few hundred bytes (Dat2Resident_Decode), done on the
 * calling thread.
 *
 * HOW IT IS FILLED. By the boot's preload (task_dat2_preload.c): the table's
 * reference table, then TORIRS_IOK_CACHE_GATHER waves that hand the bytes
 * over, on every platform -- the desktop reads them off its disk, the browser
 * out of the store its prefetch filled or from the page's host. Each wave's
 * answer is copied once into this table's own block and the item freed.
 */

#include <rscache.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct Dat2ResidentTable
{
    /** Which table (enum RSCache_Dat2Table). */
    int table_id;
    /** Ids [0, id_count) are addressable; an id at or past it is absent. */
    int id_count;
    /** Per id: its container, or NULL where the cache has no such group. */
    uint8_t const** bytes;
    uint32_t* sizes;
    /** The blocks the containers live in, one per gather wave. */
    uint8_t** blocks;
    int block_count;
    int block_cap;
    /** Container bytes held, and groups held. */
    size_t held_bytes;
    int held_groups;
    /** Every wave the boot asked for has landed. */
    bool filled;
};

/** An empty table for `table_id`, addressing ids below `id_count`. */
struct Dat2ResidentTable*
Dat2Resident_New(
    int table_id,
    int id_count);

void
Dat2Resident_Free(struct Dat2ResidentTable* table);

/**
 * File one gather answer (asyncio.h TORIRS_IOK_CACHE_GATHER: a uint32 count,
 * the sizes, the containers) for ids [first_id, first_id + count). The answer
 * is copied; the caller still frees it. An id already held keeps its bytes.
 * Returns how many groups it held.
 */
int
Dat2Resident_AddGather(
    struct Dat2ResidentTable* table,
    int first_id,
    void const* answer,
    int answer_size);

/** Drop the group's container (a live reload rebuilt it): until a gather
 *  files it again, the group reads as not held. Its bytes stay in their
 *  block until the table is freed. */
void
Dat2Resident_Forget(
    struct Dat2ResidentTable* table,
    int id);

/** The group's container is held. */
bool
Dat2Resident_Has(
    struct Dat2ResidentTable const* table,
    int id);

/**
 * The group decoded: decompressed, with its file list from `listing` (the
 * table's reference table). NULL when the group is not held or its container
 * does not decode. The caller frees it (RSCache_Dat2DiskArchiveFree).
 * Synchronous: no IO, no wait.
 */
struct RSCache_Dat2DiskArchive*
Dat2Resident_Decode(
    struct Dat2ResidentTable const* table,
    int id,
    struct RSCache_ReferenceTable* listing);

/** What the table holds, including its index, in bytes. */
size_t
Dat2Resident_Bytes(struct Dat2ResidentTable const* table);

#endif

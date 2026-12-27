#ifndef COOP_ARCHIVE_BYTES_H
#define COOP_ARCHIVE_BYTES_H

/*
 * What a sealed task asks the store for, and what it is answered: a group of
 * the cache, decompressed, with the ids of the files in it.
 */

#include "coop/coop_parcel.h"

#include <rscache.h>

#include <assert.h>
#include <stdint.h>

/* `table` is the cache library's logical table (RSCACHE_DAT2_TABLE_*). */
static inline uint64_t
CoopArchiveBytes_Key(
    int table,
    int archive)
{
    assert(table >= 0);
    assert(archive >= 0);
    return (uint64_t)(uint32_t)table << 32 | (uint32_t)archive;
}

static inline int
CoopArchiveBytes_KeyTable(uint64_t key)
{
    return (int)(key >> 32);
}

static inline int
CoopArchiveBytes_KeyArchive(uint64_t key)
{
    return (int)(uint32_t)key;
}

struct CoopArchiveBytes
{
    int32_t size;
    int32_t file_count;
    CoopOffset data;
    /* int32_t each; 0: the archive lists none. */
    CoopOffset file_ids;
};

/* The answer that is `archive`, which stays the caller's. */
struct CoopParcel*
CoopArchiveBytes_New(struct RSCache_Dat2DiskArchive const* archive);

/* The bytes, for a decoder that takes a `char*` and only reads. */
static inline char*
CoopArchiveBytes_Data(struct CoopParcel const* answer)
{
    return (char*)COOP_PARCEL_READ_AT(answer, COOP_PARCEL_READ_ROOT(answer, struct CoopArchiveBytes)->data, char);
}

#endif

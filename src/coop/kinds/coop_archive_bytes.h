#ifndef COOP_ARCHIVE_BYTES_H
#define COOP_ARCHIVE_BYTES_H

/*
 * What is asked of the store, and what it answers: an archive of the cache,
 * decompressed, with the ids of the files in it, or what a table lists.
 */

#include "coop/coop_parcel.h"
#include "coop/coop_port.h"

#include <rscache.h>

#include <assert.h>
#include <stdint.h>

/* Where an archive's number means what it does. */
enum CoopArchiveSpace
{
    /* A group of a dat2 table: the cache library's logical one
     * (RSCACHE_DAT2_TABLE_*). */
    COOP_ARCHIVE_DAT2 = 0,
    /* A file of a dat1 table (RSCACHE_DAT1_DISK_TABLE_*). */
    COOP_ARCHIVE_DAT1,
    /* A map square's file of a dat1 cache, by the square's id. */
    COOP_ARCHIVE_DAT1_TERRAIN,
    COOP_ARCHIVE_DAT1_SCENERY,
    /* A dat2 group encrypted with the key of a map square. */
    COOP_ARCHIVE_DAT2_KEYED,
    /* A dat2 group as it is stored, for a task that unpacks it itself, a step at a
     * time. */
    COOP_ARCHIVE_DAT2_STORED,
    /* What a dat2 table lists (its "reference table"), decoded: a table, and no
     * archive. Lent (CoopArchiveBytes_LendListing), so for this thread's tasks. */
    COOP_ARCHIVE_DAT2_LISTING,
    COOP_ARCHIVE_SPACE_COUNT,
};

/* An archive's key: where it is, in 60 bits. */
static inline uint64_t
CoopArchiveBytes_SpaceKey(
    enum CoopArchiveSpace space,
    int table,
    int archive)
{
    assert(table >= 0);
    assert(table < 256);
    assert(archive >= 0);
    return (uint64_t)space << 40 | (uint64_t)(uint32_t)table << 32 | (uint32_t)archive;
}

static inline uint64_t
CoopArchiveBytes_Key(
    int table,
    int archive)
{
    return CoopArchiveBytes_SpaceKey(COOP_ARCHIVE_DAT2, table, archive);
}

/* `archive` of `table`, encrypted with the key of square (`map_x`, `map_z`). */
static inline uint64_t
CoopArchiveBytes_KeyedKey(
    int table,
    int archive,
    int map_x,
    int map_z)
{
    assert(map_x >= 0);
    assert(map_x < 256);
    assert(map_z >= 0);
    assert(map_z < 256);
    return (uint64_t)(uint32_t)(map_x << 8 | map_z) << 44 |
           CoopArchiveBytes_SpaceKey(COOP_ARCHIVE_DAT2_KEYED, table, archive);
}

static inline uint64_t
CoopArchiveBytes_ListingKey(int table)
{
    return CoopArchiveBytes_SpaceKey(COOP_ARCHIVE_DAT2_LISTING, table, 0);
}

static inline enum CoopArchiveSpace
CoopArchiveBytes_KeySpace(uint64_t key)
{
    return (enum CoopArchiveSpace)(key >> 40 & 15u);
}

/* 1: what is read for it is a stored group, and its answer that group unpacked
 * (coop_archive_unpack.h). */
static inline int
CoopArchiveBytes_KeyUnpacks(uint64_t key)
{
    enum CoopArchiveSpace const space = CoopArchiveBytes_KeySpace(key);

    return space == COOP_ARCHIVE_DAT2 || space == COOP_ARCHIVE_DAT2_KEYED;
}

static inline int
CoopArchiveBytes_KeyTable(uint64_t key)
{
    return (int)(key >> 32 & 255u);
}

static inline int
CoopArchiveBytes_KeyArchive(uint64_t key)
{
    return (int)(uint32_t)key;
}

static inline int
CoopArchiveBytes_KeyMapX(uint64_t key)
{
    return (int)(key >> 52 & 255u);
}

static inline int
CoopArchiveBytes_KeyMapZ(uint64_t key)
{
    return (int)(key >> 44 & 255u);
}

struct CoopArchiveBytes
{
    int32_t size;
    int32_t file_count;
    /* enum RSCache_ArchiveFormat. */
    int32_t format;
    CoopOffset data;
    /* int32_t each; 0: the archive lists none. */
    CoopOffset file_ids;
    /* The group's, as its table lists it. */
    int32_t revision;
    /* As whoever read it numbers them. */
    int32_t table_id;
    int32_t archive_id;
    /* COOP_OK, or why there is nothing. */
    int32_t status;
    /* 1: the bytes are the container a dat2 group is stored in, encrypted with `key`
     * when it says so. */
    int32_t is_stored;
    int32_t is_keyed;
    int32_t key[4];
    /* 1: the archive itself is what the parcel is lent, and `data` and
     * `file_ids` are nothing: CoopArchiveBytes_Data and _Archive read both
     * kinds. */
    int32_t is_lent;
};

/* The answer that is `archive`, which stays the caller's. */
struct CoopParcel*
CoopArchiveBytes_New(struct RSCache_Dat2DiskArchive const* archive);

/* The same without a copy: it takes `archive`, and stays on this thread. */
struct CoopParcel*
CoopArchiveBytes_Lend(struct RSCache_Dat2DiskArchive* archive);

/* The same of `stored`, an archive whose data is the group's container; `key`: four
 * words, or NULL. */
struct CoopParcel*
CoopArchiveBytes_LendStored(
    struct RSCache_Dat2DiskArchive* stored,
    int32_t const* key);

struct CoopParcel*
CoopArchiveBytes_LendDat1(struct RSCache_Dat1DiskArchive* archive);

/* `answer` (taken) as one that may leave this thread: itself, or a copy of what it is
 * lent. */
struct CoopParcel*
CoopArchiveBytes_Crossing(struct CoopParcel* answer);

/* A listing: takes `table`, or this holder of it. */
struct CoopParcel*
CoopArchiveBytes_LendListing(struct RSCache_ReferenceTable* table);

/* An answer that has no bytes. */
struct CoopParcel*
CoopArchiveBytes_NewNothing(enum CoopStatus status);

/* The bytes, for a decoder that takes a `char*` and only reads. */
char*
CoopArchiveBytes_Data(struct CoopParcel const* answer);

/* `answer` as the archive a decoder takes, which only reads it: it borrows. */
struct RSCache_Dat2DiskArchive
CoopArchiveBytes_Archive(
    struct CoopParcel const* answer,
    uint64_t key);

#endif

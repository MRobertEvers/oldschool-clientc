#ifndef COOP_ARCHIVE_BYTES_H
#define COOP_ARCHIVE_BYTES_H

/*
 * What a sealed task asks the store for, and what it is answered: an archive of
 * the cache, decompressed, with the ids of the files in it.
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

static inline enum CoopArchiveSpace
CoopArchiveBytes_KeySpace(uint64_t key)
{
    return (enum CoopArchiveSpace)(key >> 40 & 15u);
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
    /* COOP_OK, or why there is nothing. */
    int32_t status;
    int32_t reserved;
};

/* The answer that is `archive`, which stays the caller's. */
struct CoopParcel*
CoopArchiveBytes_New(struct RSCache_Dat2DiskArchive const* archive);

struct CoopParcel*
CoopArchiveBytes_NewDat1(struct RSCache_Dat1DiskArchive const* archive);

/* An answer that has no bytes. */
struct CoopParcel*
CoopArchiveBytes_NewNothing(enum CoopStatus status);

/* The bytes, for a decoder that takes a `char*` and only reads. */
static inline char*
CoopArchiveBytes_Data(struct CoopParcel const* answer)
{
    return (char*)COOP_PARCEL_READ_AT(answer, COOP_PARCEL_READ_ROOT(answer, struct CoopArchiveBytes)->data, char);
}

/* `answer` as the archive a decoder takes, which only reads it: it borrows. */
static inline struct RSCache_Dat2DiskArchive
CoopArchiveBytes_Archive(
    struct CoopParcel const* answer,
    uint64_t key)
{
    struct CoopArchiveBytes const* const head = COOP_PARCEL_READ_ROOT(answer, struct CoopArchiveBytes);

    return (struct RSCache_Dat2DiskArchive){ .data = CoopArchiveBytes_Data(answer),
        .data_size = head->size,
        .archive_id = CoopArchiveBytes_KeyArchive(key),
        .table_id = CoopArchiveBytes_KeyTable(key),
        .revision = head->revision,
        .file_count = head->file_count,
        .file_ids = head->file_ids ? (int*)COOP_PARCEL_READ_AT(answer, head->file_ids, int) : NULL };
}

#endif

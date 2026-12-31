#ifndef TASK_ARCHIVE_BYTES_H
#define TASK_ARCHIVE_BYTES_H

/*
 * What is asked of the store, and what it answers: an archive of the cache,
 * decompressed, with the ids of the files in it, or what a table lists.
 */

#include "task/task_parcel.h"
#include "task/task_port.h"

#include <rscache.h>

#include <assert.h>
#include <stdint.h>

/* Where an archive's number means what it does. */
enum TaskArchiveSpace
{
    /* A group of a dat2 table: the cache library's logical one
     * (RSCACHE_DAT2_TABLE_*). */
    TASK_ARCHIVE_DAT2 = 0,
    /* A file of a dat1 table (RSCACHE_DAT1_DISK_TABLE_*). */
    TASK_ARCHIVE_DAT1,
    /* A map square's file of a dat1 cache, by the square's id. */
    TASK_ARCHIVE_DAT1_TERRAIN,
    TASK_ARCHIVE_DAT1_SCENERY,
    /* A dat2 group encrypted with the key of a map square. */
    TASK_ARCHIVE_DAT2_KEYED,
    /* A dat2 group as it is stored, for a task that unpacks it itself, a step at a
     * time. */
    TASK_ARCHIVE_DAT2_STORED,
    /* What a dat2 table lists (its "reference table"), decoded: a table, and no
     * archive. Lent (TaskArchiveBytes_LendListing), so for this thread's tasks. */
    TASK_ARCHIVE_DAT2_LISTING,
    TASK_ARCHIVE_SPACE_COUNT,
};

/* An archive's key: where it is, in 60 bits. */
static inline uint64_t
TaskArchiveBytes_SpaceKey(
    enum TaskArchiveSpace space,
    int table,
    int archive)
{
    assert(table >= 0);
    assert(table < 256);
    assert(archive >= 0);
    return (uint64_t)space << 40 | (uint64_t)(uint32_t)table << 32 | (uint32_t)archive;
}

static inline uint64_t
TaskArchiveBytes_Key(
    int table,
    int archive)
{
    return TaskArchiveBytes_SpaceKey(TASK_ARCHIVE_DAT2, table, archive);
}

/* `archive` of `table`, encrypted with the key of square (`map_x`, `map_z`). */
static inline uint64_t
TaskArchiveBytes_KeyedKey(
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
           TaskArchiveBytes_SpaceKey(TASK_ARCHIVE_DAT2_KEYED, table, archive);
}

static inline uint64_t
TaskArchiveBytes_ListingKey(int table)
{
    return TaskArchiveBytes_SpaceKey(TASK_ARCHIVE_DAT2_LISTING, table, 0);
}

static inline enum TaskArchiveSpace
TaskArchiveBytes_KeySpace(uint64_t key)
{
    return (enum TaskArchiveSpace)(key >> 40 & 15u);
}

/* 1: what is read for it is a stored group, and its answer that group unpacked
 * (task_archive_unpack.h). */
static inline int
TaskArchiveBytes_KeyUnpacks(uint64_t key)
{
    enum TaskArchiveSpace const space = TaskArchiveBytes_KeySpace(key);

    return space == TASK_ARCHIVE_DAT2 || space == TASK_ARCHIVE_DAT2_KEYED;
}

static inline int
TaskArchiveBytes_KeyTable(uint64_t key)
{
    return (int)(key >> 32 & 255u);
}

static inline int
TaskArchiveBytes_KeyArchive(uint64_t key)
{
    return (int)(uint32_t)key;
}

static inline int
TaskArchiveBytes_KeyMapX(uint64_t key)
{
    return (int)(key >> 52 & 255u);
}

static inline int
TaskArchiveBytes_KeyMapZ(uint64_t key)
{
    return (int)(key >> 44 & 255u);
}

struct TaskArchiveBytes
{
    int32_t size;
    int32_t file_count;
    /* enum RSCache_ArchiveFormat. */
    int32_t format;
    TaskOffset data;
    /* int32_t each; 0: the archive lists none. */
    TaskOffset file_ids;
    /* The group's, as its table lists it. */
    int32_t revision;
    /* As whoever read it numbers them. */
    int32_t table_id;
    int32_t archive_id;
    /* TASK_OK, or why there is nothing. */
    int32_t status;
    /* 1: the bytes are the container a dat2 group is stored in, encrypted with `key`
     * when it says so. */
    int32_t is_stored;
    int32_t is_keyed;
    int32_t key[4];
    /* 1: the archive itself is what the parcel is lent, and `data` and
     * `file_ids` are nothing: TaskArchiveBytes_Data and _Archive read both
     * kinds. */
    int32_t is_lent;
};

/* The answer that is `archive`, which stays the caller's. */
struct TaskParcel*
TaskArchiveBytes_New(struct RSCache_Dat2DiskArchive const* archive);

/* The same without a copy: it takes `archive`, and stays on this thread. */
struct TaskParcel*
TaskArchiveBytes_Lend(struct RSCache_Dat2DiskArchive* archive);

/* The same of `stored`, an archive whose data is the group's container; `key`: four
 * words, or NULL. */
struct TaskParcel*
TaskArchiveBytes_LendStored(
    struct RSCache_Dat2DiskArchive* stored,
    int32_t const* key);

struct TaskParcel*
TaskArchiveBytes_LendDat1(struct RSCache_Dat1DiskArchive* archive);

/* `answer` (taken) as one that may leave this thread: itself, or a copy of what it is
 * lent. */
struct TaskParcel*
TaskArchiveBytes_Crossing(struct TaskParcel* answer);

/* A listing: takes `table`, or this holder of it. */
struct TaskParcel*
TaskArchiveBytes_LendListing(struct RSCache_ReferenceTable* table);

/* An answer that has no bytes. */
struct TaskParcel*
TaskArchiveBytes_NewNothing(enum TaskStatus status);

/* The bytes, for a decoder that takes a `char*` and only reads. */
char*
TaskArchiveBytes_Data(struct TaskParcel const* answer);

/* `answer` as the archive a decoder takes, which only reads it: it borrows. */
struct RSCache_Dat2DiskArchive
TaskArchiveBytes_Archive(
    struct TaskParcel const* answer,
    uint64_t key);

#endif

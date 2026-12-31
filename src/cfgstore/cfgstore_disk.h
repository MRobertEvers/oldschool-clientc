#ifndef CFGSTORE_CFGSTORE_DISK_H
#define CFGSTORE_CFGSTORE_DISK_H

/*
 * A CfgStore_Input from the cache's stored containers: the config groups the
 * store holds and the db index archive, decompressed and split.
 *
 * Two steps: the containers (read from a dat2 directory, or handed over by
 * the client's IO queue -- the boot gathers exactly these bytes on every
 * platform, engine/dat2/task_dat2_cfgstore_gather.c), then the input. The
 * input can be made at once (CfgStore_DiskInputFromContainers: the tests and
 * the benchmark) or a bounded piece at a time together with the build
 * (CfgStore_Staged*: the boot, under the loading bar). Both give the same
 * bytes.
 */

#include "cfgstore/cfgstore_build.h"

struct RSCache;
struct RSCache_Dat2Disk;

/* One stored group: its container bytes as the cache holds them and its file
 * ids from the reference table. */
struct CfgStore_Container
{
    int table;   /* 2 = configs, 21 = db table index */
    int archive; /* config kind, or db table id */
    int size;
    const uint8_t* bytes;
    int file_count;
    const int* file_ids;
};

/* The containers the store reads. Config groups first in
 * CfgStore_ConfigGroups' order, then the db index groups ascending. */
struct CfgStore_Containers
{
    int count;
    struct CfgStore_Container* items;
    void* owned;
};

/* The config groups (cache table 2) the store is built from, in the order
 * the containers list them. Returns the count. */
int
CfgStore_ConfigGroups(const int** out_groups);

/* Config groups the store holds that a cache may predate: struct (34),
 * area (35), dbrow (38) and dbtable (39) arrived years into OldSchool, and
 * the launch cache (revision 1) has none of them. Their absence is an era,
 * not a broken cache, and the store builds with those groups empty. Every
 * other group the store names is in every OldSchool cache. */
int
CfgStore_ConfigGroupMayBeAbsent(int group);

#define CFGSTORE_TABLE_CONFIGS 2
#define CFGSTORE_TABLE_DBINDEX 21

/* The containers the store reads, from a dat2 directory. */
void
CfgStore_ContainersRead(
    struct CfgStore_Containers* out,
    struct RSCache_Dat2Disk* disk);

/* An empty list with room for `cap` containers, for CfgStore_ContainersAdd. */
void
CfgStore_ContainersInit(
    struct CfgStore_Containers* out,
    int cap);

/* Append one container: `size` bytes as a reference table's idx record
 * addresses them (a revision trailer is allowed and dropped) and its file
 * ids. Both are copied. The caller adds them in CfgStore_Containers' order. */
void
CfgStore_ContainersAdd(
    struct CfgStore_Containers* c,
    int table,
    int archive,
    const uint8_t* bytes,
    int size,
    int file_count,
    const int* file_ids);

/* Bytes the containers hold. */
uint64_t
CfgStore_ContainersBytes(const struct CfgStore_Containers* c);

/* Accepts a list that was never filled. */
void
CfgStore_ContainersFree(struct CfgStore_Containers* c);

struct CfgStore_DiskInput
{
    struct CfgStore_Input input;
    uint64_t bytes_compressed; /* the containers as stored */
    uint64_t bytes_raw;        /* after decompression */
    void* owned;               /* the decompressed groups and file lists */
};

/* Decompresses and splits every container. `profile` must outlive `out`. */
void
CfgStore_DiskInputFromContainers(
    struct CfgStore_DiskInput* out,
    const struct CfgStore_Containers* containers,
    const struct RSCache* profile);

void
CfgStore_DiskInputFree(struct CfgStore_DiskInput* in);

/*
 * The whole road from containers to a store, one bounded step at a time: each
 * container's decompress (CFGSTORE_STAGED_UNPACK_WORK a step, rscache's unpack.h),
 * its split (at most CFGSTORE_STAGED_SPLIT_ENTRIES entries a step), then the
 * build (CfgStore_BuilderStep, CFGSTORE_STAGED_RECORDS records a step). The
 * containers and `profile` must outlive the staged build; Finish frees
 * everything it made and hands back the store, byte for byte the one
 * CfgStore_Build makes from CfgStore_DiskInputFromContainers' input.
 */
#define CFGSTORE_STAGED_UNPACK_WORK 3000000u
#define CFGSTORE_STAGED_SPLIT_ENTRIES 20000
#define CFGSTORE_STAGED_RECORDS 2000

struct CfgStore_Staged;

struct CfgStore_Staged*
CfgStore_StagedNew(
    const struct CfgStore_Containers* containers,
    const struct RSCache* profile);

/* One step. Returns 1 when the store is ready for CfgStore_StagedFinish. */
int
CfgStore_StagedStep(struct CfgStore_Staged* staged);

/* What the decompress made (for a boot report): stored and raw bytes. */
void
CfgStore_StagedBytes(
    const struct CfgStore_Staged* staged,
    uint64_t* out_compressed,
    uint64_t* out_raw);

/* The store; frees the staged build. `stats` may be NULL. */
struct CfgStore*
CfgStore_StagedFinish(
    struct CfgStore_Staged* staged,
    struct CfgStore_BuildStats* stats);

/* Gives up a staged build that will not be finished. Accepts NULL. */
void
CfgStore_StagedFree(struct CfgStore_Staged* staged);

#endif

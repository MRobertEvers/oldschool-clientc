#ifndef CFGSTORE_CFGSTORE_DISK_H
#define CFGSTORE_CFGSTORE_DISK_H

/*
 * A CfgStore_Input from the cache's stored containers: the config groups the
 * store holds and the db index archive, decompressed and split
 * synchronously. For the tests, the benchmark and the native boot switch.
 *
 * Two steps so the decompress can be timed with the build: the containers
 * (read from a dat2 directory, or from anywhere else: the web's resident
 * store holds exactly these bytes), then CfgStore_DiskInputFromContainers.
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

/* The containers the store reads, from a dat2 directory. */
struct CfgStore_Containers
{
    int count;
    struct CfgStore_Container* items;
    void* owned;
};

void
CfgStore_ContainersRead(
    struct CfgStore_Containers* out,
    struct RSCache_Dat2Disk* disk);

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

#endif

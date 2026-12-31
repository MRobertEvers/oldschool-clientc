#ifndef DEVSTORE_DEVSTORE_WRITE_H
#define DEVSTORE_DEVSTORE_WRITE_H

/*
 * The store's writing half, for the packers only (torirspack): making a
 * generation, importing a packed pair as one, and materializing one back into
 * a packed pair. Readers never need this header: they read a generation
 * through the dat2 reader (devstore.h).
 *
 * A writer holds the generation being made: per half, the overlay of its
 * parent (or an empty one over the base) with the groups put and removed since.
 * Puts are compared with the base first, so a group put back to the base's
 * bytes stops being an override, and with the parent's bytes, so a group put
 * unchanged appends nothing. Commit writes gen/<n>.tmp/, renames it to
 * gen/<n>/ and then replaces `current`; until then nothing a reader can see
 * has changed.
 */

#include "devstore.h"

#include <stddef.h>
#include <stdint.h>

struct DevStore_Writer;

/**
 * Begin generation current + 1 of `session_dir` on `parent` (the current
 * generation, or DEVSTORE_GEN_NONE to start from the bases). `client_base` /
 * `server_base` are the halves' base cache folders ("" for none), used when
 * `parent` is NONE; a parent's halves keep their own bases. NULL with why.
 */
struct DevStore_Writer*
DevStore_WriterBegin(
    const char* session_dir,
    uint32_t parent,
    const char* client_base,
    const char* server_base,
    char* why,
    size_t why_size);

/** The number the generation will have. */
uint32_t
DevStore_WriterGeneration(const struct DevStore_Writer* writer);

/**
 * (index, group) of `half` is now `bytes` (the exact idx-record bytes). Sets
 * `*out_change` to what this did against the PARENT: 0 nothing (the same
 * bytes), else DEVSTORE_ADDED or DEVSTORE_CHANGED. 1, or 0 on an I/O failure.
 */
int
DevStore_WriterPut(
    struct DevStore_Writer* writer,
    enum DevStore_Half half,
    int index,
    uint32_t group,
    const uint8_t* bytes,
    uint32_t size,
    char* out_change);

/** (index, group) of `half` is gone; `*out_change` 0 when it was not there,
 *  else DEVSTORE_REMOVED. */
int
DevStore_WriterRemove(
    struct DevStore_Writer* writer,
    enum DevStore_Half half,
    int index,
    uint32_t group,
    char* out_change);

/** The bytes of (index, group) as the generation being made has them (its
 *  puts, else the parent's, else the base's): 1 with a copy (the caller's; RSCACHE_FREE, as a store's get), 0 when
 *  absent, -1 on an I/O failure. */
int
DevStore_WriterGet(
    struct DevStore_Writer* writer,
    enum DevStore_Half half,
    int index,
    uint32_t group,
    uint8_t** out,
    uint32_t* out_size);

/** The order a materialize writes the half's indexes in. Inherited from the
 *  parent, else taken from the base's own layout, unless set. */
void
DevStore_WriterSetOrder(
    struct DevStore_Writer* writer,
    enum DevStore_Half half,
    const uint8_t* order,
    int count);

/** A side file of the half's folder (pack.stamp, xteas.json): replaces the
 *  parent's of that name. `bytes` NULL removes it. */
void
DevStore_WriterSideFile(
    struct DevStore_Writer* writer,
    enum DevStore_Half half,
    const char* name,
    const uint8_t* bytes,
    size_t size);

/**
 * Publish: `delta` (its generation and parent are set here) and the halves.
 * Frees the writer. 1 with the generation published, 0 with why (nothing
 * published, the previous generation as it was).
 */
int
DevStore_WriterCommit(
    struct DevStore_Writer* writer,
    struct DevStore_Delta* delta,
    char* why,
    size_t why_size);

/** Throw the generation away. Accepts NULL. */
void
DevStore_WriterAbort(struct DevStore_Writer* writer);

/**
 * Write the packed cache of the generation half in `half_dir` into `out_dir`
 * (which must exist and hold no cache): main_file_cache.dat2 and idx files laid
 * out as a from-nothing exact build lays them out (indexes in the overlay's
 * order, each one's groups ascending then its reference table), and the side
 * files. 1, or 0 with why.
 */
int
DevStore_Materialize(
    const char* half_dir,
    const char* out_dir,
    char* why,
    size_t why_size);

/**
 * The writer's generation becomes the packed pair in `pair_dir` (its client/
 * and server/): index by index, only where the pair's reference table differs
 * from the parent's (or the base's), and there only the groups whose entries
 * differ; the side files are the pair's. Fills `delta` (whose lists it owns
 * from here) with the groups that changed and what they mean: config records
 * by file, scripts by id and name, map squares by name, spawn squares by
 * file, and a restart sentence for each server-only group a world reads at
 * boot. 1, or 0 with why.
 */
int
DevStore_WriterTakePair(
    struct DevStore_Writer* writer,
    const char* pair_dir,
    struct DevStore_Delta* delta,
    char* why,
    size_t why_size);

/**
 * One half of DevStore_WriterTakePair, from the cache folder `cache_dir`,
 * appending to `delta`'s lists. `partial`: the folder holds only the indexes
 * a build wrote (cachepack's gen_partial); every index it lacks is the
 * parent's as it was, and the half's side files are kept, replaced by the
 * folder's of the same name.
 */
int
DevStore_WriterTakeHalf(
    struct DevStore_Writer* writer,
    enum DevStore_Half half,
    const char* cache_dir,
    int partial,
    struct DevStore_Delta* delta,
    char* why,
    size_t why_size);

struct RSCache_Dat2Disk;

/** The generation being made, half `half`, as a cache to read (its master
 *  index, its reference tables): valid while the writer is. Free with
 *  RSCache_Dat2DiskFree. */
struct RSCache_Dat2Disk*
DevStore_WriterView(
    struct DevStore_Writer* writer,
    enum DevStore_Half half);

/**
 * Make a generation of `session_dir` from a packed pair (`pair_dir`/client,
 * `pair_dir`/server) over the given bases: every group the pair holds that the
 * base does not hold byte for byte becomes an override, every base group the
 * pair lacks an absence, the side files are copied, each half's index order is
 * read from its layout. A walk of the whole pair: for tests, and as the
 * session's first generation until the base is built (d). The delta of an
 * import lists the groups only. 1 with `*out_generation`, 0 with why.
 */
int
DevStore_ImportPair(
    const char* session_dir,
    const char* pair_dir,
    const char* client_base,
    const char* server_base,
    uint32_t* out_generation,
    char* why,
    size_t why_size);

#endif

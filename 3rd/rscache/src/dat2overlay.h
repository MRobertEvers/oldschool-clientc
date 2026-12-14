#ifndef RSCACHE_DAT2OVERLAY_H
#define RSCACHE_DAT2OVERLAY_H

/*
 * A cache folder that is a GENERATION of the development store
 * (src/devstore/devstore.h): no main_file_cache.*, but a `devstore.overlay`
 * file naming a base cache (a plain dat2 folder, or none), an append-only blob
 * file, and per (index, group) the generation's own bytes or the group's
 * absence. Every other group is the base's.
 *
 * The dat2 constructors (dat2disk.h) open such a folder through
 * RSCache_Dat2OverlayStore, so every reader of a cache folder reads a
 * generation unchanged. One implementation of the file, here, for both ends:
 * the store writes it through RSCache_Dat2OverlayEncode and the reader reads it
 * through RSCache_Dat2OverlayLoad. The layout is in devstore.h.
 */

#include "dat2disk.h"

#include <stddef.h>
#include <stdint.h>

#define RSCACHE_DAT2_OVERLAY_FILE "devstore.overlay"
#define RSCACHE_DAT2_OVERLAY_VERSION 1u

enum
{
    /** The group's bytes are in the blob file. */
    RSCACHE_DAT2_OVERLAY_BYTES = 1,
    /** The group is absent from the generation though the base has it. */
    RSCACHE_DAT2_OVERLAY_ABSENT = 2,
};

/** The last sector of a group names the sector after it as its next (what
 *  RSCache_Dat2DiskWriteArchive writes: a server output); clear, it names 0
 *  (cachepack's exact finish: a client output). Readers never follow it; a
 *  materialize must write it as the half's own build did. */
#define RSCACHE_DAT2_OVERLAY_FLAG_LAST_NEXT 1u

struct RSCache_Dat2OverlayEntry
{
    uint8_t index;
    uint8_t kind;
    uint32_t group;
    uint64_t offset;
    uint32_t size;
};

struct RSCache_Dat2Overlay
{
    uint32_t generation;
    /** As written in the file: possibly relative to the file's folder; ""
     *  for no base. */
    char* base_path;
    char* blobs_path;
    /** The same, resolved against `dir` (what the reader opens). */
    char* base_dir;
    char* blobs_file;
    uint64_t blobs_bound;
    /** RSCACHE_DAT2_OVERLAY_FLAG_*: how the half's packed form is laid out. */
    uint32_t flags;
    int order_count;
    uint8_t order[256];
    int entry_count;
    /** Ascending by (index, group). */
    struct RSCache_Dat2OverlayEntry* entries;
};

/** 1 when `dir` holds a devstore.overlay. */
int
RSCache_Dat2OverlayPresent(const char* dir);

/** Read `dir`/devstore.overlay. NULL with why in `why` when it is absent or
 *  does not check (magic, version, CRC, order of the entries). */
struct RSCache_Dat2Overlay*
RSCache_Dat2OverlayLoad(
    const char* dir,
    char* why,
    size_t why_size);

void
RSCache_Dat2OverlayFree(struct RSCache_Dat2Overlay* overlay);

/** The entry for (index, group), or NULL: the base's group. */
const struct RSCache_Dat2OverlayEntry*
RSCache_Dat2OverlayFind(
    const struct RSCache_Dat2Overlay* overlay,
    int index,
    uint32_t group);

/**
 * The overlay file's bytes for `overlay` (its paths as given in base_path /
 * blobs_path, entries ascending, asserted), malloc'd, `*out_size` long.
 */
uint8_t*
RSCache_Dat2OverlayEncode(
    const struct RSCache_Dat2Overlay* overlay,
    size_t* out_size);

/**
 * The store a dat2 disk reads a generation folder through. Takes `overlay`
 * (freed with the store). Opens the base read-only; 1, or 0 with why (the base
 * or the blob file does not open).
 */
int
RSCache_Dat2OverlayStore(
    struct RSCache_Dat2Overlay* overlay,
    struct RSCache_Dat2Store* out,
    char* why,
    size_t why_size);

/** A plain dat2 folder (never a generation), read-only, reference tables
 *  loaded lazily: what an overlay reads its base through. NULL when there is
 *  no main_file_cache.dat2 in `dir`. (dat2disk.c) */
struct RSCache_Dat2Disk*
RSCache_Dat2DiskOpenPlainReadOnly(const char* dir);

/** A cache folder of either kind (plain or a generation), read-only, its
 *  reference tables loaded on first use. (dat2disk.c) */
struct RSCache_Dat2Disk*
RSCache_Dat2DiskOpenReadOnlyLazy(const char* dir);

/** The overlay a disk opened on a generation folder reads through, or NULL
 *  for any other disk. */
const struct RSCache_Dat2Overlay*
RSCache_Dat2DiskOverlay(const struct RSCache_Dat2Disk* disk);

/** The base disk under an overlay disk (NULL: none, or not an overlay). Read
 *  only; owned by the overlay disk. */
struct RSCache_Dat2Disk*
RSCache_Dat2DiskOverlayBase(const struct RSCache_Dat2Disk* disk);

#endif

#ifndef RSCACHE_PACKBUILD_H
#define RSCACHE_PACKBUILD_H

/*
 * Writing a dat2 cache from a pack layout (rscache_packrevconfig.h) and a
 * source of bytes.
 *
 * The layout says which indexes and groups an output has and what their ids
 * are; the source says what is in them. rscache does the dat2 part: the group
 * containers (one file, or several with the standard size trailer), the idx
 * files, the reference tables in idx255, and the master-index CRC of the
 * result. It knows nothing of what the bytes mean.
 *
 * A source is a vtable the caller implements. Two shapes fit it:
 *
 *   - bytes produced on demand: `file` compiles (or looks up) a file and hands
 *     back a buffer it frees in `close_group`;
 *   - bytes already on disk: RSCache_PackFileSourceNew, below.
 */

#include "rscache_packrevconfig.h"

#include <stdint.h>

/** Which group the source is asked about. */
struct RSCache_PackBuildRef
{
    const struct RSCache_PackRevConfig* config;
    /** The output being built (its ordinal). */
    int output;
    const struct RSCache_PackRevIndex* index;
    const struct RSCache_PackRevGroup* group;
};

/** How one index's reference table is written. */
struct RSCache_PackIndexFormat
{
    /** 6, or 7 (file and group ids as smarts: any id past 65535 needs 7).
     *  Default 7. */
    int protocol;
    /** The table's own version. Default 1. */
    uint32_t version;
    /** Store group and file name hashes (the identifiers flag). Default 0. */
    int named;
    /** Store each group's container and payload lengths. Default 0. */
    int sizes;
    /** Store each group's whirlpool digest. Default 0. */
    int whirlpool;
    /** The reference table's own container compression. Default gzip. */
    int compression;
    /** Set by index_format: the index is not written at all (no group, no
     *  reference table, no idx file). The development store's build leaves
     *  an index nothing changed to the previous generation this way. Default
     *  0. */
    int skip;
};

/** How one group is written; the source may change any of it. */
struct RSCache_PackGroupFormat
{
    /** RSCACHE_ARCHIVE_COMPRESSION_*. Default gzip. */
    int compression;
    /** The group's version in the reference table (and trailer). Default 0. */
    uint32_t version;
    /** The group's name hash, when the index is named. Default: the dat2 name
     *  hash of the group's name. */
    int32_t name_hash;
    /** The group's file ids, ascending. Default: a type's records that this
     *  output holds, by id; one file, id 0, for any other group. A source
     *  that replaces them keeps the array alive until close_group. */
    int file_count;
    const uint32_t* file_ids;
    /** One per file when the index is named, or NULL: a record's name hashed,
     *  0 for a file that is not a record. */
    const int32_t* file_name_hashes;
};

/**
 * A group supplied whole: its container as stored, which rscache writes as
 * given instead of compressing the group's files. For bytes the source already
 * holds in container form (a group carried from another cache) or must
 * frame itself (an encrypted group: rscache does not encrypt).
 *
 * `data` is a container (compression byte, length, [uncompressed length],
 * body) optionally followed by a 2- or 4-byte version trailer, which is
 * written too: `RSCache_PackBuildOptions.trailer` is not added to it. The
 * reference table's CRC covers the container without the trailer, and its
 * sizes (when the index stores them) are the container's length and
 * `payload_size`.
 */
struct RSCache_PackWhole
{
    const uint8_t* data;
    uint32_t size;
    /** The decompressed size the reference table states (an encrypted
     *  container's header cannot say it). */
    uint32_t payload_size;
};

struct RSCache_PackSource
{
    void* ctx;
    /** Optional: adjust `format` before the group's files are asked for. 1,
     *  or 0 with why in `err`. */
    int (*open_group)(
        void* ctx,
        const struct RSCache_PackBuildRef* ref,
        struct RSCache_PackGroupFormat* format,
        struct RSCache_PackRevError* err);
    /** Required: the bytes of file `file_id` (`record` is the type's record
     *  with that id, or NULL). The bytes stay valid until close_group. 1, or
     *  0 with why in `err`. */
    int (*file)(
        void* ctx,
        const struct RSCache_PackBuildRef* ref,
        uint32_t file_id,
        const struct RSCache_PackRevRecord* record,
        const uint8_t** data,
        uint32_t* size,
        struct RSCache_PackRevError* err);
    /** Optional: the group whole (RSCache_PackWhole), asked after open_group
     *  and before any `file`. 1 with `whole->data` set: written as given, and
     *  `file` is not asked; 1 with `whole->data` NULL: the group is built from
     *  its files as usual; 0 with why in `err`. The bytes stay valid until
     *  close_group. `format` (as open_group left it) still gives the group's
     *  version, name hash and file ids for the reference table. */
    int (*group)(
        void* ctx,
        const struct RSCache_PackBuildRef* ref,
        const struct RSCache_PackGroupFormat* format,
        struct RSCache_PackWhole* whole,
        struct RSCache_PackRevError* err);
    /** Optional: the group is written (or failed); release its bytes. */
    void (*close_group)(
        void* ctx,
        const struct RSCache_PackBuildRef* ref);
    /** Optional, with RSCache_PackBuildOptions.previous_table: 1 when the
     *  group is exactly the previous build's (the source knows nothing it is
     *  made from moved). Its entry is copied from the previous table as it
     *  stands (CRC, version, files, name hashes, sizes, whirlpool) and nothing
     *  is asked of the source or written: group-level inheritance, the cost
     *  of a group that did not move is none. Asked only for a group the
     *  previous table lists. */
    int (*inherit)(
        void* ctx,
        const struct RSCache_PackBuildRef* ref);
};

struct RSCache_PackBuildOptions
{
    /** Optional: an index's format; `format` arrives holding the defaults. */
    void* ctx;
    void (*index_format)(
        void* ctx,
        const struct RSCache_PackRevConfig* config,
        int output,
        const struct RSCache_PackRevIndex* index,
        struct RSCache_PackIndexFormat* format);
    /** 0, 2 or 4: the bytes of the group's version written after each group
     *  container (local caches carry one; the CRC never covers it). */
    int trailer;
    /** Optional: the previous build's reference table of `index` (NULL: none).
     *  A group whose container comes out with the CRC and version that table
     *  states for it is entered in the new table as usual and NOT written:
     *  the development store's partial build, whose previous generation holds
     *  those bytes. */
    const struct RSCache_ReferenceTable* (*previous_table)(
        void* ctx,
        const struct RSCache_PackRevIndex* index);
};

/**
 * Write the output named `output_name` of `config` as a complete dat2 cache in
 * `out_dir`, which must exist and hold no main_file_cache.dat2. Every index of
 * the output gets an idx file and a reference table, every group of it a
 * container. `*out_master_crc` is the CRC of the result's 255/255
 * (RSCache_MasterIndexBuild over what was written). 1, or 0 with why in `err`.
 */
int
RSCache_PackBuild(
    const struct RSCache_PackRevConfig* config,
    const char* output_name,
    const struct RSCache_PackSource* source,
    const char* out_dir,
    const struct RSCache_PackBuildOptions* options,
    uint32_t* out_master_crc,
    struct RSCache_PackRevError* err);

/**
 * While set (NULL: none), every container RSCache_PackBuild encodes is the
 * hook's: the same bytes RSCache_ArchiveEncode writes for (`data`, `size`,
 * `compression`, no key), in RSCACHE_MALLOC'd memory, or NULL when it did not
 * encode. torirspack's server output takes a container its previous build
 * made of the same payload instead of compressing it again.
 */
void
RSCache_PackBuildEncodeHook(
    uint8_t* (*hook)(void* user, const uint8_t* data, uint32_t size, int compression,
                     uint32_t* out_size),
    void* user);

/*
 * The file-backed source: bytes from files under `root`.
 *
 *   <root>/<index>/<group name>              a group that is not a type: when a
 *                                            regular file, the group's one file
 *                                            (id 0); when a directory, its
 *                                            entries named by decimal file id
 *                                            are the group's files
 *   <root>/<index>/<type>/<record name>      a type's record, by NAME, so a
 *                                            writer need not know the ids
 *   <root>/<index>/<type>/<file id>          a type's file that is no record
 *
 * `<index>` is decimal; a group name's `/` is a directory. A missing file is
 * an error naming its path.
 */
struct RSCache_PackSource*
RSCache_PackFileSourceNew(const char* root);

/** NULL is fine. */
void
RSCache_PackFileSourceFree(struct RSCache_PackSource* source);

#endif /* RSCACHE_PACKBUILD_H */

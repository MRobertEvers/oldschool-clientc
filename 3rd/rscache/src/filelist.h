#ifndef RSCACHE_FILELIST_H
#define RSCACHE_FILELIST_H

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct RSCache_FileList
{
    char** files;
    int* file_sizes;
    int file_count;
};

struct RSCache_FileList*
RSCache_FileListNewFromDecode(
    char* data,
    int data_size,
    int num_files);

/**
 * A group split without copying it: where each member ends, and nothing else.
 *
 * Member i is the bytes [end(i-1), end(i)) of `data` (end(-1) = 0). `data` is
 * the group's own decompressed bytes -- the caller's, borrowed, and it must
 * outlive this -- except for a group written in several interleaved chunks,
 * whose members are not contiguous there; for one of those the split copies
 * the payload once, into the same block as the ends, and `data` points into
 * that. Either way one allocation, `ends`, freed by RSCache_FileListPackedFree.
 *
 * This replaced a per-member pointer array, a per-member size array and a
 * copy of the whole payload: 12 bytes a member on a 64-bit build (8 on
 * 32-bit) and a second copy of every byte, for groups the client keeps
 * resident (the loc group alone is 63,926 members and 5 MB). The ends cost 4
 * bytes a member and the payload is the archive the caller already holds.
 */
struct RSCache_FileListPacked
{
    const char* data;
    uint32_t* ends;
    int count;
};

/** Member `i`'s first byte. The decoders take `char*`; nothing writes it. */
static inline char*
RSCache_FileListPackedMember(
    const struct RSCache_FileListPacked* packed,
    int i)
{
    assert(packed);
    assert(i >= 0);
    assert(i < packed->count);
    return (char*)(uintptr_t)(packed->data + (i ? packed->ends[i - 1] : 0u));
}

/** Member `i`'s length in bytes. */
static inline int
RSCache_FileListPackedSize(
    const struct RSCache_FileListPacked* packed,
    int i)
{
    assert(packed);
    assert(i >= 0);
    assert(i < packed->count);
    return (int)(packed->ends[i] - (i ? packed->ends[i - 1] : 0u));
}

/** The split run to its end: 0, or -1 for a malformed group (nothing to free). */
int
RSCache_FileListPackedDecode(
    const char* data,
    int data_size,
    int num_files,
    struct RSCache_FileListPacked* out);

/** Free the block. NULL, and a packed list already freed, are accepted. */
void
RSCache_FileListPackedFree(struct RSCache_FileListPacked* packed);

/** The block's bytes: the ends, plus the payload copy an interleaved group made. */
size_t
RSCache_FileListPackedBlockBytes(const struct RSCache_FileListPacked* packed);

/**
 * RSCache_FileListPackedDecode a bounded amount at a time, for a caller that
 * must not spend a whole group's split in one go (a client's time-sliced
 * queue: the loc config group is 64,000 members). One "entry" is one member
 * in one pass over the group: the size table (chunks x members), the check
 * (members), and for an interleaved group the copy (chunks x members). The
 * result is RSCache_FileListPackedDecode's -- that function is this one run
 * to its end.
 *
 * `data` is read until the split ends and, for a one-chunk group, for as long
 * as the result lives; it stays the caller's.
 *   Begin: 0, or -1 when the group is malformed (nothing to free).
 *   Step:  1 when the list is ready, 0 when entries remain, -1 when the group
 *          turned out malformed (everything is freed).
 *   Take:  the list (free with RSCache_FileListPackedFree); the split is spent.
 *   Abandon: frees a split that will not be finished. Accepts one that ended.
 */
struct RSCache_FileListSplit
{
    const char* data;
    int data_size;
    int num_files;
    int phase;
    int chunks;
    int chunk;
    int id;
    int chunk_size;
    uint32_t position;
    uint32_t payload_bytes;
    uint64_t total;
    /** chunks x members chunk lengths: an interleaved group only. */
    int* chunk_sizes;
    /** Bytes of each member copied so far: an interleaved group only. */
    int* file_offsets;
    /** The result's block: each member's length, then its end; then the copy. */
    uint32_t* block;
    const char* payload;
};

int
RSCache_FileListSplitBegin(
    struct RSCache_FileListSplit* split,
    const char* data,
    int data_size,
    int num_files);

int
RSCache_FileListSplitStep(
    struct RSCache_FileListSplit* split,
    int entries);

void
RSCache_FileListSplitTake(
    struct RSCache_FileListSplit* split,
    struct RSCache_FileListPacked* out);

void
RSCache_FileListSplitAbandon(struct RSCache_FileListSplit* split);

/**
 * Encode a dat2 group: the member payloads followed by the size table.
 *
 * Layout mirrored from the decoder:
 *   - A single-file group is just that file's bytes, with no table and no
 *     trailer. The decoder special-cases `num_files == 1` and would otherwise
 *     read the last byte as a chunk count.
 *   - Otherwise: all payloads concatenated, then `chunks * file_count` big-endian
 *     int32 deltas, then a one-byte chunk count.
 *
 * Always writes a single chunk. Multi-chunk groups exist (Jagex uses them to
 * interleave updates) and decode correctly, but one chunk is the simplest valid
 * encoding and what a freshly packed group wants.
 *
 * Returns bytes written, or 0 on failure.
 */
uint32_t
RSCache_FileListEncode(
    const struct RSCache_FileList* filelist,
    uint8_t* out,
    uint32_t out_capacity);

/** Safe `out_capacity` for RSCache_FileListEncode. */
uint32_t
RSCache_FileListEncodeBound(const struct RSCache_FileList* filelist);

void
RSCache_FileListFree(struct RSCache_FileList* filelist);
// Refered to as "JagFile" in many rsps codebases.
struct RSCache_FileListDat
{
    char** files;
    int* file_sizes;
    int* file_name_hashes;
    int file_count;
};

struct RSCache_FileListDat*
RSCache_FileListDatNewFromDecode(
    char* data,
    int data_size);

/**
 * Encode a dat1 jagfile.
 *
 * The format offers two compression arrangements and **no stored mode** — this is
 * why authoring a jagfile requires a bzip2 encoder at all:
 *
 *   - Whole-archive: header sizes differ, the entire body (file table included)
 *     is one bzip2 stream, and each file's bytes sit in it uncompressed.
 *   - Per-file: header sizes are equal, the file table is plain, and every file
 *     is individually bzip2 compressed.
 *
 * `whole_archive` picks between them. Whole-archive compresses better on the many
 * small files a config jagfile holds; per-file lets a reader extract one file
 * without inflating everything.
 *
 * Note the jagfile carries only name *hashes*, not names — so a round trip
 * preserves lookup by name but cannot recover the original strings.
 *
 * Returns bytes written, or 0 on failure.
 */
uint32_t
RSCache_FileListDatEncode(
    const struct RSCache_FileListDat* filelist,
    bool whole_archive,
    uint8_t* out,
    uint32_t out_capacity);

/** Safe `out_capacity` for RSCache_FileListDatEncode. */
uint32_t
RSCache_FileListDatEncodeBound(const struct RSCache_FileListDat* filelist);

void
RSCache_FileListDatFree(struct RSCache_FileListDat* filelist);

int
RSCache_FileListDatFindFileByName(
    struct RSCache_FileListDat* filelist,
    const char* name);

/** ".dat" + ".idx" files inside the config table config archive. */
struct RSCache_FileListDatIndexed
{
    char* data;
    int data_size;

    int* offsets;
    int offset_count;
};

struct RSCache_FileListDatIndexed*
RSCache_FileListDatIndexedNewFromDecode(
    char* index_data,
    int index_data_size,
    char* data,
    int data_size);

/**
 * Encode the ".idx" side of a ".dat"/".idx" pair: a u16 entry count followed by
 * one u16 per entry.
 *
 * The ".dat" side is `filelist->data` verbatim — it has no structure of its own,
 * which is why only the index needs encoding.
 *
 * The on-disk offsets are u16 *lengths* accumulated by the decoder into absolute
 * offsets, so this writes the successive differences back out. Returns 0 if any
 * entry's length exceeds 65535, which the format cannot express.
 */
uint32_t
RSCache_FileListDatIndexedEncodeIndex(
    const struct RSCache_FileListDatIndexed* filelist,
    uint8_t* out,
    uint32_t out_capacity);

/** Safe `out_capacity` for RSCache_FileListDatIndexedEncodeIndex. */
uint32_t
RSCache_FileListDatIndexedEncodeIndexBound(const struct RSCache_FileListDatIndexed* filelist);

void
RSCache_FileListDatIndexedFree(struct RSCache_FileListDatIndexed* filelist);

#endif

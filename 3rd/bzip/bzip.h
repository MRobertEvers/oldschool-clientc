#ifndef _H_BZIP
#define _H_BZIP

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Every heap allocation bzip makes goes through one replaceable allocator.
 * The default is libc. A host that installs its own does so before the first
 * call into the library, and installs the same allocator in every library it
 * links, or none, when blocks cross between them: a block allocated by one allocator
 * and freed by another is heap corruption.
 */
struct BZip_Allocator
{
    void* (*malloc_fn)(size_t size, void* user);
    void* (*calloc_fn)(size_t count, size_t size, void* user);
    void* (*realloc_fn)(void* ptr, size_t size, void* user);
    void (*free_fn)(void* ptr, void* user);
    void* user;
};

extern struct BZip_Allocator g_bzip_allocator;

/** Every field but `user` is required. */
void
bzip_set_allocator(const struct BZip_Allocator* allocator);

#define BZIP_MALLOC(size) g_bzip_allocator.malloc_fn((size), g_bzip_allocator.user)
#define BZIP_CALLOC(count, size) g_bzip_allocator.calloc_fn((count), (size), g_bzip_allocator.user)
#define BZIP_REALLOC(ptr, size) g_bzip_allocator.realloc_fn((ptr), (size), g_bzip_allocator.user)
#define BZIP_FREE(ptr) g_bzip_allocator.free_fn((ptr), g_bzip_allocator.user)

/* Constants for huffman coding */
#define MAX_GROUPS 6
#define GROUP_SIZE 50       /* 64 would have been more efficient */
#define MAX_HUFCODE_BITS 20 /* Longest huffman code allowed */
#define MAX_SYMBOLS 258     /* 256 literals + RUNA + RUNB */
#define SYMBOL_RUNA 0
#define SYMBOL_RUNB 1

/* Status return values */
#define RETVAL_OK 0
#define RETVAL_LAST_BLOCK (-1)
#define RETVAL_NOT_BZIP_DATA (-2)
#define RETVAL_UNEXPECTED_INPUT_EOF (-3)
#define RETVAL_UNEXPECTED_OUTPUT_EOF (-4)
#define RETVAL_DATA_ERROR (-5)
#define RETVAL_OUT_OF_MEMORY (-6)
#define RETVAL_OBSOLETE_INPUT (-7)

/*
 * A cache's bzip2 payload -- a bzip2 stream of 100,000-byte blocks without its
 * "BZh1" -- decoded as far at a time as the caller likes. A step stops inside a
 * block: in its symbols, in its inverse transform, in its output.
 *
 * `payload` is not copied: it stays until the close. A stream is about 480 KB
 * whatever its size, asserted, not refused. Close accepts NULL.
 */
struct bzip_stream;

/* What bzip_stream_step returns, besides a RETVAL_* for a corrupt stream. */
#define BZIP_STREAM_MORE 0 /* the work is used up */
#define BZIP_STREAM_FULL 1 /* there is another byte, and no room for it */
#define BZIP_STREAM_END 2

struct bzip_stream *bzip_stream_open(const uint8_t *payload, size_t size);

/* Decode into `out` until `*work` is used up, `capacity` bytes are written or the
 * stream ends. `*work` is what the step may cost, about a nanosecond a unit on an
 * Apple M4 (10 for a byte of output); what it cost is taken off. A step
 * goes over it by a block's tables at most. */
int bzip_stream_step(struct bzip_stream *s, uint8_t *out, size_t capacity,
                     uint64_t *work, size_t *written);

void bzip_stream_close(struct bzip_stream *s);

/* What a stream allocates. */
size_t bzip_stream_bytes(void);

/* --- compression (bzip_encode.c) --- */

/* bzip2's internal checksum is the *unreflected* CRC-32 (poly 0x04C11DB7,
   MSB-first), which is a different function from zlib's reflected CRC-32 of the
   same polynomial family. Seed with RSCACHE_BZIP_CRC_INIT and complement the
   result to finish. */
#define RSCACHE_BZIP_CRC_INIT 0xFFFFFFFFu

uint32_t bzip_crc32_update(uint32_t crc, const uint8_t *data, uint32_t length);

/** Compress `data` into a complete bzip2 stream, magic included.

    `level` is the block-size multiplier 1..9 (level 1 == 100k blocks, which is
    what the RuneScape cache formats use). Returns bytes written, or 0 on
    failure — including `out_capacity` being too small.

    Output is a valid stream that any bzip2 decompressor accepts, but is not
    byte-identical to the reference `bzip2` binary's output: table selection and
    refinement are heuristic. */
uint32_t bzip_compress(uint8_t *out, uint32_t out_capacity, const uint8_t *data,
                       uint32_t data_length, int level);

/** Safe `out_capacity` for bzip_compress over `data_length` bytes. */
uint32_t bzip_compress_bound(uint32_t data_length);

#endif

#ifndef _H_BZIP
#define _H_BZIP

#include <limits.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef NXDK
#include <fileapi.h>
#elif defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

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

/* Other housekeeping constants */
#define IOBUF_SIZE 4096

/* This is what we know about each huffman coding group */
struct group_data {
    /* We have an extra slot at the end of limit[] for a sentinal value. */
    uint32_t limit[MAX_HUFCODE_BITS + 1], base[MAX_HUFCODE_BITS],
        permute[MAX_SYMBOLS];

    uint32_t minLen, maxLen;
};

/* Structure holding all the housekeeping data, including IO buffers and
   memory that persists between calls to bunzip */
typedef struct {
    /* State for interrupting output loop */
    int writeCopies, writePos, writeRunCountdown, writeCount, writeCurrent;

    /* I/O tracking data (file handles, buffers, positions, etc.) */
    int in_fd, out_fd, inbufCount, inbufPos;
    uint8_t *inbuf;
    uint32_t inbufBitCount, inbufBits;

    /* The CRC values stored in the block header and calculated from the data */
    uint32_t crc32Table[256], headerCRC, totalCRC, writeCRC;

    /* Intermediate buffer and its size (in bytes) */
    uint32_t *dbuf, dbufSize;

    /* These things are a bit too big to go on the stack */
    uint8_t selectors[32768];             /* nSelectors=15 bits */
    struct group_data groups[MAX_GROUPS]; /* huffman coding tables */

    /* For I/O error handling */
    jmp_buf jmpbuf;
} bunzip_data;

extern const char BZIP_HEADER[];
extern const char *bunzip_errors[];

/* Returns RETVAL_OK, or a negative RETVAL_* on a corrupt or over-long stream.
 * Never exits: corrupt container bytes are recoverable data to the caller.
 * `file_capacity` bounds every write into `file_data`. */
int bzip_decompress(int8_t *file_data, int file_capacity, int8_t *archive_data,
                    int archive_size, int offset);

/* The same decode a piece at a time, so a caller can bound how much work one
 * call does (a boot step under the loading bar). `archive_data` is a cache
 * bzip2 payload without its "BZh1" magic, as bzip_decompress takes it; it is
 * copied. bzip_stream_read writes at most `capacity` bytes and returns how
 * many (> 0), 0 at the end of the stream, or a negative RETVAL_* on corrupt
 * input. Open returns NULL on bad input or no memory. Close accepts NULL. */
struct bzip_stream;
struct bzip_stream *bzip_stream_open(const int8_t *archive_data, int archive_size);
int bzip_stream_read(struct bzip_stream *s, int8_t *out, int capacity);
void bzip_stream_close(struct bzip_stream *s);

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

#ifndef RSCACHE_CONTAINER_EXACT_H
#define RSCACHE_CONTAINER_EXACT_H

/*
 * The dat2 container exactly as Jagex's packer writes it.
 *
 * Jagex's compression is reproducible. Over cache.osrs1 and cache.osrs243 every
 * stored container is one of
 *
 *   0  none
 *   1  bzip2, block size 1, workFactor 30: libbz2 1.0.x's output with its
 *      4-byte "BZh1" magic removed
 *   2  gzip: the fixed header 1f 8b 08 00 00 00 00 00 00 00, raw deflate from
 *      zlib at level 6 / memLevel 8 / window 15 / default strategy, then the
 *      CRC-32 and ISIZE trailer
 *
 * followed by a 2-byte version trailer (the reference table's version & 0xffff)
 * on every group, and none on a reference table. Compressing those bytes again
 * with libbz2 and zlib gives back the stored container byte for byte.
 *
 * miniz's tdefl and 3rd/bzip/bzip_encode.c are valid compressors but not those
 * two (EXCEPTIONS.md A1), so this file is built on the vendored reference
 * sources instead: 3rd/zlib (1.3.1, compiled with Z_PREFIX so it cannot collide
 * with miniz's zlib-compatible names) and 3rd/bzip2 (1.0.8).
 *
 * NOT part of rscache_unity.c. The client never writes a cache, and putting
 * zlib and libbz2 into every build that compiles the unity (the client, the
 * editor, the web build) for a tool's sake is the wrong trade. Whatever links
 * this file links $(THIRD)/zlib and $(THIRD)/bzip2 with it: the offline tools
 * (3rd/rscache/tools/makefile) and the rscache tests (3rd/rscache/makefile).
 */

#include <stdbool.h>
#include <stdint.h>

/* The container's compression byte: RSCACHE_ARCHIVE_COMPRESSION_* (archive.h). */

/** Bytes RSCache_ContainerEncodeExact may need for `data_size` bytes. */
uint32_t
RSCache_ContainerExactBound(
    uint32_t data_size,
    int compression);

/**
 * Write the container: compression byte, stored length, the uncompressed length
 * when compressed, the payload compressed as Jagex compresses it, and — when
 * `with_trailer` (every group; never a reference table) — the 2-byte trailer
 * `version & 0xffff`.
 *
 * `xtea_key_nullable` encrypts what the client decrypts: everything after the
 * 5-byte header up to the trailer, in whole 8-byte blocks.
 *
 * Returns the bytes written. `out` must hold RSCache_ContainerExactBound bytes;
 * `compression` must be one of the three; both are asserted.
 */
uint32_t
RSCache_ContainerEncodeExact(
    uint8_t* out,
    uint32_t out_capacity,
    const uint8_t* data,
    uint32_t data_size,
    int compression,
    bool with_trailer,
    int version,
    const int32_t* xtea_key_nullable);

/** The two compressors on their own. Each returns the bytes written to `out`,
 *  which must hold RSCache_ContainerExactBound(data_size, type) bytes. */
uint32_t
RSCache_CompressGzipExact(
    uint8_t* out,
    uint32_t out_capacity,
    const uint8_t* data,
    uint32_t data_size);

uint32_t
RSCache_CompressBzip2Exact(
    uint8_t* out,
    uint32_t out_capacity,
    const uint8_t* data,
    uint32_t data_size);

#endif

/*
 * The dat2 container exactly as Jagex's packer writes it. See container_exact.h
 * for what "exactly" was measured against and why this is not in the unity.
 */
#include "container_exact.h"

#include "archive.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* Z_PREFIX is a command-line define on every object of 3rd/zlib and on this
 * file, so the names below are z_deflateInit2_ & co. and never miniz's. */
#include "../../zlib/zlib.h"
#include "../../bzip2/bzlib.h"
#include "../../xteas/xteas.h"

#ifndef Z_PREFIX
#error "container_exact.c needs -DZ_PREFIX, like the 3rd/zlib objects it links"
#endif

/* BZ_NO_STDIO leaves libbz2's internal-consistency failure to the caller. It
 * is libbz2 finding its own state corrupt: nothing to return, so stop. */
void bz_internal_error(int errcode);
void
bz_internal_error(int errcode)
{
    (void)errcode;
    assert(!"libbz2 internal error");
    abort();
}

#define GZIP_HEADER_SIZE 10
#define GZIP_FOOTER_SIZE 8

/* bzip2's documented worst case: 1% over the input plus 600 bytes. */
static uint32_t
bzip2_bound(uint32_t n)
{
    return n + n / 100u + 600u;
}

static uint32_t
gzip_bound(uint32_t n)
{
    /* zlib's compressBound (compress.c, not vendored: nothing else of it is
     * used), plus the 18 bytes of gzip framing. */
    return n + (n >> 12) + (n >> 14) + (n >> 25) + 13u + GZIP_HEADER_SIZE + GZIP_FOOTER_SIZE;
}

uint32_t
RSCache_ContainerExactBound(
    uint32_t data_size,
    int compression)
{
    uint32_t framing = 1u + 4u + 4u + 2u;
    switch( compression )
    {
    case RSCACHE_ARCHIVE_COMPRESSION_NONE:
        return framing + data_size;
    case RSCACHE_ARCHIVE_COMPRESSION_BZIP2:
        return framing + bzip2_bound(data_size);
    case RSCACHE_ARCHIVE_COMPRESSION_GZIP:
        return framing + gzip_bound(data_size);
    default:
        assert(!"RSCache_ContainerExactBound: compression is not 0, 1 or 2");
        return 0;
    }
}

uint32_t
RSCache_CompressGzipExact(
    uint8_t* out,
    uint32_t out_capacity,
    const uint8_t* data,
    uint32_t data_size)
{
    assert(out);
    assert(data || data_size == 0);
    assert(out_capacity >= gzip_bound(data_size));

    /* java.util.zip.GZIPOutputStream's header: no flags, no mtime, XFL 0, OS 0. */
    static const uint8_t header[GZIP_HEADER_SIZE] = { 0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 0 };
    memcpy(out, header, sizeof(header));

    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    /* Level 6, raw deflate (window -15), memLevel 8, default strategy: what
     * Deflater(DEFAULT_COMPRESSION, nowrap=true) asks zlib for. */
    int rc = deflateInit2(&zs, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
    assert(rc == Z_OK);
    zs.next_in = (Bytef*)data;
    zs.avail_in = (uInt)data_size;
    zs.next_out = out + GZIP_HEADER_SIZE;
    zs.avail_out = (uInt)(out_capacity - GZIP_HEADER_SIZE - GZIP_FOOTER_SIZE);
    rc = deflate(&zs, Z_FINISH);
    /* The bound says it fits; anything else is this function's bug. */
    assert(rc == Z_STREAM_END);
    uint32_t body = (uint32_t)zs.total_out;
    deflateEnd(&zs);

    uint32_t crc = (uint32_t)crc32(0L, Z_NULL, 0);
    crc = (uint32_t)crc32(crc, data, (uInt)data_size);
    uint8_t* footer = out + GZIP_HEADER_SIZE + body;
    for( int i = 0; i < 4; i++ )
    {
        footer[i] = (uint8_t)(crc >> (8 * i));
        footer[4 + i] = (uint8_t)(data_size >> (8 * i));
    }
    return GZIP_HEADER_SIZE + body + GZIP_FOOTER_SIZE;
}

uint32_t
RSCache_CompressBzip2Exact(
    uint8_t* out,
    uint32_t out_capacity,
    const uint8_t* data,
    uint32_t data_size)
{
    assert(out);
    assert(data || data_size == 0);
    assert(out_capacity >= bzip2_bound(data_size));

    /* libbz2 writes the "BZh1" magic the cache leaves out; compress into
     * scratch and drop it. */
    unsigned int scratch_size = bzip2_bound(data_size) + 4u;
    char* scratch = malloc(scratch_size);
    assert(scratch);
    /* Block size 1 (100k), quiet, workFactor 0 = the default 30. */
    int rc = BZ2_bzBuffToBuffCompress(
        scratch, &scratch_size, (char*)data, (unsigned int)data_size, 1, 0, 0);
    assert(rc == BZ_OK);
    assert(scratch_size > 4u);
    assert(memcmp(scratch, "BZh1", 4) == 0);

    uint32_t payload = scratch_size - 4u;
    memcpy(out, scratch + 4, payload);
    free(scratch);
    return payload;
}

uint32_t
RSCache_ContainerEncodeExact(
    uint8_t* out,
    uint32_t out_capacity,
    const uint8_t* data,
    uint32_t data_size,
    int compression,
    bool with_trailer,
    int version,
    const int32_t* xtea_key_nullable)
{
    assert(out);
    assert(data || data_size == 0);
    assert(out_capacity >= RSCache_ContainerExactBound(data_size, compression));

    uint32_t header = compression == RSCACHE_ARCHIVE_COMPRESSION_NONE ? 5u : 9u;
    uint8_t* body = out + header;
    uint32_t body_capacity = out_capacity - header - 2u;
    uint32_t body_size = 0;

    switch( compression )
    {
    case RSCACHE_ARCHIVE_COMPRESSION_NONE:
        if( data_size )
            memcpy(body, data, data_size);
        body_size = data_size;
        break;
    case RSCACHE_ARCHIVE_COMPRESSION_BZIP2:
        body_size = RSCache_CompressBzip2Exact(body, body_capacity, data, data_size);
        break;
    case RSCACHE_ARCHIVE_COMPRESSION_GZIP:
        body_size = RSCache_CompressGzipExact(body, body_capacity, data, data_size);
        break;
    default:
        assert(!"RSCache_ContainerEncodeExact: compression is not 0, 1 or 2");
    }

    out[0] = (uint8_t)compression;
    out[1] = (uint8_t)(body_size >> 24);
    out[2] = (uint8_t)(body_size >> 16);
    out[3] = (uint8_t)(body_size >> 8);
    out[4] = (uint8_t)body_size;
    if( header == 9u )
    {
        out[5] = (uint8_t)(data_size >> 24);
        out[6] = (uint8_t)(data_size >> 16);
        out[7] = (uint8_t)(data_size >> 8);
        out[8] = (uint8_t)data_size;
    }
    uint32_t end = header + body_size;

    if( xtea_key_nullable )
    {
        int32_t key[4];
        memcpy(key, xtea_key_nullable, sizeof(key));
        xteas_encrypt((char*)out + 5, (int)(end - 5u), key);
    }

    if( with_trailer )
    {
        out[end] = (uint8_t)((uint32_t)version >> 8);
        out[end + 1] = (uint8_t)version;
        end += 2u;
    }
    return end;
}

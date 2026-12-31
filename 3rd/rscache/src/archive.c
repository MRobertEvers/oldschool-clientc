#include "archive.h"
#include "rscache_alloc.h"

#include "checksum.h"
#include "compression.h"
#include "dat2disk.h"
#include "rsbuffer.h"
#include "unpack.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xteas.h>

#include "rscache_log.h"
#define NON_OSRS_PACKED_ARCHIVE_FORMAT 5

static uint32_t
archive_read_be_u32(const uint8_t* data)
{
    return ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
           ((uint32_t)data[2] << 8) | (uint32_t)data[3];
}

static uint16_t
archive_read_be_u16(const uint8_t* data)
{
    return (uint16_t)(((uint16_t)data[0] << 8) | (uint16_t)data[1]);
}

bool
RSCache_ArchiveRawContainerLength(
    const uint8_t* data,
    size_t data_size,
    size_t* out_container_size)
{
    if( data_size < 5u )
        return false;
    assert(data);
    assert(out_container_size);

    uint8_t compression = data[0];
    size_t header_size;
    switch( compression )
    {
    case NON_OSRS_PACKED_ARCHIVE_FORMAT:
    case RSCACHE_ARCHIVE_COMPRESSION_NONE:
        header_size = 5u;
        break;
    case RSCACHE_ARCHIVE_COMPRESSION_BZIP2:
    case RSCACHE_ARCHIVE_COMPRESSION_GZIP:
        header_size = 9u;
        break;
    default:
        return false;
    }

    if( data_size < header_size )
        return false;

    size_t payload_size = (size_t)archive_read_be_u32(data + 1);
    if( payload_size > SIZE_MAX - header_size )
        return false;

    size_t container_size = header_size + payload_size;
    if( container_size > data_size )
        return false;

    *out_container_size = container_size;
    return true;
}

bool
RSCache_ArchiveRawValidate(
    const uint8_t* data,
    size_t data_size,
    uint32_t expected_crc,
    uint32_t expected_version,
    size_t* out_container_size)
{
    size_t container_size;
    if( !RSCache_ArchiveRawContainerLength(data, data_size, &container_size) )
        return false;
    if( RSCache_Crc32Buffer(data, container_size) != expected_crc )
        return false;

    size_t trailer_size = data_size - container_size;
    bool version_matches = false;
    if( trailer_size == 4u )
        version_matches = archive_read_be_u32(data + container_size) == expected_version;
    else if( trailer_size == 2u )
        version_matches =
            archive_read_be_u16(data + container_size) == (uint16_t)expected_version;

    if( !version_matches )
        return false;

    if( out_container_size )
        *out_container_size = container_size;
    return true;
}

/* Java int arithmetic: the hash wraps. Done in uint32_t, where wrapping is
 * defined, and cast back to the two's-complement int. */
static int
hash_djb2(char* name)
{
    uint32_t hash = 0;
    for( int i = 0; name[i] != '\0'; i++ )
        hash = (hash << 5) - hash + (uint32_t)name[i];
    return (int)hash;
}

static int
hash_rolling_polynomial_uppercase(const char* name)
{
    char c = 0;
    uint32_t hash = 0;
    for( int i = 0; name[i] != '\0'; i++ )
    {
        c = name[i];
        if( c >= 'a' && c <= 'z' )
            c = (char)(c - 'a' + 'A');
        hash = hash * 61u + (uint32_t)c - 32u;
    }
    return (int)hash;
}

int
RSCache_ArchiveNameHashDat2(char* name)
{
    return hash_djb2(name);
}

int
RSCache_ArchiveNameHashDat(const char* name)
{
    return hash_rolling_polynomial_uppercase(name);
}

/* Run `unpack`, which it frees, and give `archive` the result. False: `archive`
 * is as it was. */
static bool
archive_unpack(
    struct RSCache_Dat2DiskArchive* archive,
    struct RSCache_Unpack* unpack)
{
    bool const is_done = RSCache_UnpackStep(unpack, RSCACHE_UNPACK_ALL) == RSCACHE_UNPACK_DONE;

    if( is_done )
    {
        (void)RSCache_UnpackRevision(unpack, &archive->revision);
        RSCACHE_FREE(archive->data);
        archive->data = (char*)RSCache_UnpackTake(unpack, &archive->data_size);
    }
    RSCache_UnpackFree(unpack);
    return is_done;
}

bool
RSCache_ArchiveDecryptDecompress(
    struct RSCache_Dat2DiskArchive* archive,
    uint32_t* xtea_key_nullable)
{
    assert(archive);

    return archive_unpack(
        archive, RSCache_UnpackBegin((const uint8_t*)archive->data, (size_t)archive->data_size, xtea_key_nullable));
}

uint32_t
RSCache_ArchiveEncodeBound(
    uint32_t data_size,
    int compression)
{
    /* 1 compression byte + 2 length fields, plus room for the payload to grow
     * slightly when a compressor cannot win. */
    uint32_t framing = 1u + 4u + 4u + 16u;
    switch( compression )
    {
    case RSCACHE_ARCHIVE_COMPRESSION_NONE:
        return framing + data_size;
    case RSCACHE_ARCHIVE_COMPRESSION_BZIP2:
        return framing + RSCache_CompressionBzipCompressBound((int)data_size);
    case RSCACHE_ARCHIVE_COMPRESSION_GZIP:
        return framing + RSCache_CompressionGzipCompressBound((int)data_size);
    default:
        return 0;
    }
}

uint32_t
RSCache_ArchiveEncode(
    uint8_t* out,
    uint32_t out_capacity,
    const uint8_t* data,
    uint32_t data_size,
    int compression,
    uint32_t* xtea_key_nullable)
{
    if( (!data && data_size != 0) )
        return 0;
    assert(out);

    uint8_t* payload = NULL;
    uint32_t payload_size = 0;

    switch( compression )
    {
    case RSCACHE_ARCHIVE_COMPRESSION_NONE:
        payload_size = data_size;
        break;

    case RSCACHE_ARCHIVE_COMPRESSION_BZIP2:
    {
        uint32_t bound = RSCache_CompressionBzipCompressBound((int)data_size);
        payload = RSCACHE_MALLOC(bound ? bound : 1);
        if( !payload )
            return 0;
        payload_size =
            RSCache_CompressionBzipCompress(payload, (int)bound, data, (int)data_size);
        if( payload_size == 0 )
        {
            RSCACHE_FREE(payload);
            return 0;
        }
        break;
    }

    case RSCACHE_ARCHIVE_COMPRESSION_GZIP:
    {
        uint32_t bound = RSCache_CompressionGzipCompressBound((int)data_size);
        payload = RSCACHE_MALLOC(bound ? bound : 1);
        if( !payload )
            return 0;
        payload_size =
            RSCache_CompressionGzipCompress(payload, (int)bound, data, (int)data_size);
        if( payload_size == 0 )
        {
            RSCACHE_FREE(payload);
            return 0;
        }
        break;
    }

    default:
        return 0;
    }

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);

    bool uncompressed_field = compression != RSCACHE_ARCHIVE_COMPRESSION_NONE;
    uint32_t needed = 1u + 4u + (uncompressed_field ? 4u : 0u) + payload_size;
    if( out_capacity < needed )
    {
        RSCACHE_FREE(payload);
        return 0;
    }

    p1(&buffer, compression);
    /* The stored length counts the payload only, not the uncompressed-length
     * field that precedes it — the decoder reads that field separately and then
     * consumes `size` payload bytes. */
    p4_1234(&buffer, (int)payload_size);

    /* Everything from here is what XTEA covers. */
    uint32_t encrypted_start = buffer.position;

    if( uncompressed_field )
        p4_1234(&buffer, (int)data_size);

    pdata(&buffer, payload ? payload : data, (int)payload_size);
    RSCACHE_FREE(payload);

    if( xtea_key_nullable )
    {
        /* The decoder decrypts `size + 4` bytes starting right after the length
         * field, which is the uncompressed-length field plus the payload. For an
         * uncompressed archive there is no such field, so the span is just the
         * payload. */
        uint32_t span = buffer.position - encrypted_start;
        xteas_encrypt((char*)out + encrypted_start, (int)span, (int32_t*)xtea_key_nullable);
    }

    return buffer.position;
}

bool
RSCache_ArchiveDecompressDat(
    struct RSCache_Dat2DiskArchive* archive,
    enum RSCache_ArchiveFormat format)
{
    assert(archive);

    switch( format )
    {
    case RSCACHE_ARCHIVE_FORMAT_DAT:
        return archive_unpack(
            archive, RSCache_UnpackBeginDat((const uint8_t*)archive->data, (size_t)archive->data_size));
    case RSCACHE_ARCHIVE_FORMAT_DAT_MULTIFILE:
        return true;
    default:
        assert(false && "Unknown archive format");
    }

    return false;
}

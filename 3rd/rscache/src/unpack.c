#include "unpack.h"

#include "archive.h"
#include "bzip.h"
#include "compression.h"
#include "miniz.h"
#include "rscache_alloc.h"

#include <assert.h>
#include <string.h>
#include <xteas.h>

/* What `format` a container is when it is stored as it is. */
#define UNPACK_STORED_NON_OSRS 5
/* A dat1 file's size is not known: where its room begins and where it is given
 * up. */
#define UNPACK_DAT_ROOM_FIRST 65536u
#define UNPACK_DAT_ROOM_MOST (1u << 26)
/* Deflate makes at most this many bytes of one. */
#define UNPACK_DEFLATE_RATIO 1032u

/* Work for a byte: of the container decrypted, of the result inflated, of the
 * result un-bzipped. Sixteen bytes copied. */
#define UNPACK_COST_XTEA 12u
#define UNPACK_COST_DEFLATE 2u
#define UNPACK_COST_BZIP 11u
#define UNPACK_COPY_BYTES 16u

enum unpack_stage
{
    UNPACK_DECRYPT = 0,
    /* The sizes and the first bytes are readable: make room for the result. */
    UNPACK_OPEN,
    UNPACK_COPY,
    UNPACK_BZIP,
    UNPACK_DEFLATE,
    UNPACK_END,
};

struct RSCache_Unpack
{
    enum unpack_stage stage;
    enum RSCache_UnpackStatus status;
    int compression;
    bool is_dat;
    /* After the head: the unpacked size of a compressed one, then the payload.
     * Under a key it is `clear`, a copy decrypted up to `decrypted`. */
    const uint8_t* body;
    size_t body_size;
    uint8_t* clear;
    size_t decrypted;
    uint32_t key[4];
    const uint8_t* payload;
    size_t payload_size;
    /* The bytes behind the container. */
    const uint8_t* trailer;
    size_t trailer_size;

    uint8_t* out;
    size_t out_size;
    size_t written;

    struct bzip_stream* bzip;
    tinfl_decompressor* inflate;
    int inflate_flags;
};

static uint32_t
unpack_be32(const uint8_t* at)
{
    return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | (uint32_t)at[3];
}

static bool
unpack_is_compressed(int compression)
{
    return compression == RSCACHE_ARCHIVE_COMPRESSION_BZIP2 ||
           compression == RSCACHE_ARCHIVE_COMPRESSION_GZIP;
}

/* The bytes behind a container's head and their number. False: they are not all
 * there, or it is no container. */
static bool
unpack_body(
    const uint8_t* container,
    size_t size,
    const uint8_t** out_body,
    size_t* out_body_size)
{
    size_t container_size;

    if( !RSCache_ArchiveRawContainerLength(container, size, &container_size) )
        return false;
    *out_body = container + 5;
    *out_body_size = container_size - 5u;
    return true;
}

/* An all-zero key is no key: a server sends one for a square whose locs are not
 * encrypted, and the client decrypts only behind a key with a non-zero word
 * (rev-239 deob class532). */
static bool
unpack_is_keyed(
    int compression,
    const uint32_t* key)
{
    return key && compression != UNPACK_STORED_NON_OSRS && (key[0] | key[1] | key[2] | key[3]) != 0;
}

static uint64_t
unpack_payload_work(
    int compression,
    uint64_t unpacked)
{
    if( compression == RSCACHE_ARCHIVE_COMPRESSION_BZIP2 )
        return unpacked * UNPACK_COST_BZIP + 1u;
    if( compression == RSCACHE_ARCHIVE_COMPRESSION_GZIP )
        return unpacked * UNPACK_COST_DEFLATE + 1u;
    return unpacked / UNPACK_COPY_BYTES + 1u;
}

uint64_t
RSCache_UnpackWork(
    const uint8_t* container,
    size_t size,
    const uint32_t* xtea_key)
{
    const uint8_t* body;
    size_t body_size;
    uint64_t unpacked;
    uint64_t decrypt = 0;

    assert(container);
    if( !unpack_body(container, size, &body, &body_size) )
        return 0;
    unpacked = body_size;
    if( unpack_is_compressed(container[0]) )
        unpacked = unpack_be32(body);
    if( unpack_is_keyed(container[0], xtea_key) )
    {
        decrypt = (uint64_t)body_size * UNPACK_COST_XTEA;
        if( unpack_is_compressed(container[0]) && body_size >= 8u )
        {
            char first[8];
            memcpy(first, body, sizeof(first));
            xteas_decrypt(first, (int)sizeof(first), (int32_t*)xtea_key);
            unpacked = unpack_be32((const uint8_t*)first);
        }
    }
    if( unpacked > INT32_MAX )
        return 0;
    return decrypt + unpack_payload_work(container[0], unpacked);
}

static struct RSCache_Unpack*
unpack_new(void)
{
    struct RSCache_Unpack* const unpack = RSCACHE_CALLOC(1, sizeof(*unpack));
    assert(unpack);
    return unpack;
}

static enum RSCache_UnpackStatus
unpack_end(
    struct RSCache_Unpack* unpack,
    enum RSCache_UnpackStatus status)
{
    unpack->stage = UNPACK_END;
    unpack->status = status;
    return status;
}

struct RSCache_Unpack*
RSCache_UnpackBegin(
    const uint8_t* container,
    size_t size,
    const uint32_t* xtea_key)
{
    struct RSCache_Unpack* const unpack = unpack_new();

    assert(container);
    if( !unpack_body(container, size, &unpack->body, &unpack->body_size) )
    {
        unpack_end(unpack, RSCACHE_UNPACK_FAIL);
        return unpack;
    }
    unpack->compression = container[0];
    unpack->trailer = unpack->body + unpack->body_size;
    unpack->trailer_size = size - (size_t)(unpack->trailer - container);
    unpack->stage = UNPACK_OPEN;
    if( unpack_is_keyed(unpack->compression, xtea_key) )
    {
        memcpy(unpack->key, xtea_key, sizeof(unpack->key));
        unpack->clear = RSCACHE_MALLOC(unpack->body_size + 1u);
        assert(unpack->clear);
        unpack->stage = UNPACK_DECRYPT;
    }
    return unpack;
}

struct RSCache_Unpack*
RSCache_UnpackBeginDat(
    const uint8_t* data,
    size_t size)
{
    struct RSCache_Unpack* const unpack = unpack_new();

    assert(data);
    unpack->is_dat = true;
    unpack->compression = RSCACHE_ARCHIVE_COMPRESSION_GZIP;
    unpack->payload = data;
    unpack->payload_size = size;
    unpack->stage = UNPACK_OPEN;
    return unpack;
}

/* How many of the `left` bytes of a stage `work` allows: one at least. */
static size_t
unpack_allowed(
    uint64_t work,
    uint32_t cost,
    size_t left)
{
    uint64_t const bytes = work / cost + 1u;
    return bytes < left ? (size_t)bytes : left;
}

static uint64_t
unpack_spent(
    uint64_t work,
    uint64_t cost)
{
    return cost < work ? work - cost : 0u;
}

/* The cipher's blocks are 8 bytes; what is left behind the last stays as it is. */
static uint64_t
unpack_decrypt(
    struct RSCache_Unpack* unpack,
    uint64_t work)
{
    size_t const left = unpack->body_size - unpack->decrypted;
    size_t count = (unpack_allowed(work, UNPACK_COST_XTEA, left) + 7u) & ~(size_t)7u;
    uint8_t* const at = unpack->clear + unpack->decrypted;

    if( count > left )
        count = left;
    memcpy(at, unpack->body + unpack->decrypted, count);
    xteas_decrypt((char*)at, (int)count, (int32_t*)unpack->key);
    unpack->decrypted += count;
    if( unpack->decrypted == unpack->body_size )
    {
        unpack->body = unpack->clear;
        unpack->stage = UNPACK_OPEN;
    }
    return unpack_spent(work, (uint64_t)count * UNPACK_COST_XTEA);
}

/* A dat1 file's size as its last 4 bytes claim it. The LostCity server's packer
 * stamps 16 MiB on every one of them, whatever is in it, so a claim that
 * deflate could not have packed so small is none. 0: not known. */
static size_t
unpack_dat_claim(struct RSCache_Unpack const* unpack)
{
    size_t claim = 0;

    if( unpack->payload_size >= 8u )
        claim = RSCache_CompressionGzipUncompressedSize((uint8_t*)unpack->payload, (int)unpack->payload_size);
    return claim > (uint64_t)unpack->payload_size * UNPACK_DEFLATE_RATIO ? 0u : claim;
}

static bool
unpack_begin_deflate(struct RSCache_Unpack* unpack)
{
    size_t begin;
    size_t size;
    bool is_zlib;

    if( !RSCache_CompressionDeflateSpan(unpack->payload, unpack->payload_size, &begin, &size, &is_zlib) )
        return false;
    unpack->payload += begin;
    unpack->payload_size = size;
    unpack->inflate_flags = TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF;
    if( is_zlib )
        unpack->inflate_flags |= TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_COMPUTE_ADLER32;
    unpack->inflate = RSCACHE_MALLOC(sizeof(*unpack->inflate));
    assert(unpack->inflate);
    tinfl_init(unpack->inflate);
    return true;
}

/* A wrong key makes noise of the size and of the payload both, so the payload's
 * first bytes are looked at before room is made for the size. */
static bool
unpack_begin_bzip(struct RSCache_Unpack* unpack)
{
    static const uint8_t block[6] = { 0x31, 0x41, 0x59, 0x26, 0x53, 0x59 };
    static const uint8_t end[6] = { 0x17, 0x72, 0x45, 0x38, 0x50, 0x90 };

    if( unpack->payload_size < sizeof(block) || (memcmp(unpack->payload, block, sizeof(block)) != 0 &&
                                                    memcmp(unpack->payload, end, sizeof(end)) != 0) )
        return false;
    unpack->bzip = bzip_stream_open(unpack->payload, unpack->payload_size);
    return true;
}

static bool
unpack_open(struct RSCache_Unpack* unpack)
{
    if( unpack->is_dat )
    {
        unpack->out_size = unpack_dat_claim(unpack);
        if( unpack->out_size == 0 )
            unpack->out_size = UNPACK_DAT_ROOM_FIRST;
    }
    else if( unpack_is_compressed(unpack->compression) )
    {
        uint32_t const size = unpack_be32(unpack->body);
        if( size == 0 || size > INT32_MAX )
            return false;
        unpack->out_size = size;
        unpack->payload = unpack->body + 4;
        unpack->payload_size = unpack->body_size - 4u;
    }
    else
    {
        unpack->out_size = unpack->body_size;
        unpack->payload = unpack->body;
        unpack->payload_size = unpack->body_size;
    }

    if( unpack->compression == RSCACHE_ARCHIVE_COMPRESSION_BZIP2 )
    {
        if( !unpack_begin_bzip(unpack) )
            return false;
        unpack->stage = UNPACK_BZIP;
    }
    else if( unpack->compression == RSCACHE_ARCHIVE_COMPRESSION_GZIP )
    {
        if( !unpack_begin_deflate(unpack) )
            return false;
        unpack->stage = UNPACK_DEFLATE;
    }
    else
        unpack->stage = UNPACK_COPY;
    unpack->out = RSCACHE_MALLOC(unpack->out_size + 1u);
    assert(unpack->out);
    return true;
}

static uint64_t
unpack_copy(
    struct RSCache_Unpack* unpack,
    uint64_t work)
{
    size_t const left = unpack->out_size - unpack->written;
    size_t const count = left / UNPACK_COPY_BYTES > work ? (size_t)work * UNPACK_COPY_BYTES : left;

    memcpy(unpack->out + unpack->written, unpack->payload + unpack->written, count);
    unpack->written += count;
    if( unpack->written == unpack->out_size )
        unpack_end(unpack, RSCACHE_UNPACK_DONE);
    return unpack_spent(work, count / UNPACK_COPY_BYTES + 1u);
}

/* The stream is over. One that made less than its container says is accepted, as
 * it always was; what it did not make is zeros. */
static void
unpack_finish(struct RSCache_Unpack* unpack)
{
    if( unpack->is_dat )
    {
        if( unpack->written == 0 )
        {
            unpack_end(unpack, RSCACHE_UNPACK_FAIL);
            return;
        }
        unpack->out = RSCACHE_REALLOC(unpack->out, unpack->written);
        assert(unpack->out);
        unpack->out_size = unpack->written;
    }
    memset(unpack->out + unpack->written, 0, unpack->out_size - unpack->written);
    unpack_end(unpack, RSCACHE_UNPACK_DONE);
}

static uint64_t
unpack_bzip(
    struct RSCache_Unpack* unpack,
    uint64_t work)
{
    size_t made;
    int const result = bzip_stream_step(
        unpack->bzip, unpack->out + unpack->written, unpack->out_size - unpack->written, &work, &made);

    unpack->written += made;
    if( result == BZIP_STREAM_END )
        unpack_finish(unpack);
    /* FULL: it makes more than its container says. */
    else if( result != BZIP_STREAM_MORE )
        unpack_end(unpack, RSCACHE_UNPACK_FAIL);
    return work;
}

static uint64_t
unpack_deflate(
    struct RSCache_Unpack* unpack,
    uint64_t work)
{
    size_t const room = unpack->out_size - unpack->written;
    size_t made = unpack_allowed(work, UNPACK_COST_DEFLATE, room);
    size_t taken = unpack->payload_size;
    bool const is_all_room = made == room;
    tinfl_status const result = tinfl_decompress(
        unpack->inflate, unpack->payload, &taken, unpack->out, unpack->out + unpack->written, &made,
        (mz_uint32)unpack->inflate_flags);

    unpack->payload += taken;
    unpack->payload_size -= taken;
    unpack->written += made;
    if( result == TINFL_STATUS_DONE && unpack->written > 0 )
        unpack_finish(unpack);
    else if( result != TINFL_STATUS_HAS_MORE_OUTPUT )
        unpack_end(unpack, RSCACHE_UNPACK_FAIL);
    else if( is_all_room )
    {
        if( !unpack->is_dat || unpack->out_size >= UNPACK_DAT_ROOM_MOST )
            unpack_end(unpack, RSCACHE_UNPACK_FAIL);
        else
        {
            unpack->out_size *= 2u;
            unpack->out = RSCACHE_REALLOC(unpack->out, unpack->out_size);
            assert(unpack->out);
        }
    }
    return unpack_spent(work, (uint64_t)made * UNPACK_COST_DEFLATE + 1u);
}

enum RSCache_UnpackStatus
RSCache_UnpackStep(
    struct RSCache_Unpack* unpack,
    uint64_t work)
{
    assert(unpack);
    if( work < RSCACHE_UNPACK_STEP_MIN )
        work = RSCACHE_UNPACK_STEP_MIN;
    while( work > 0 && unpack->stage != UNPACK_END )
    {
        if( unpack->stage == UNPACK_DECRYPT )
            work = unpack_decrypt(unpack, work);
        else if( unpack->stage == UNPACK_OPEN )
        {
            if( !unpack_open(unpack) )
                unpack_end(unpack, RSCACHE_UNPACK_FAIL);
        }
        else if( unpack->stage == UNPACK_COPY )
            work = unpack_copy(unpack, work);
        else if( unpack->stage == UNPACK_BZIP )
            work = unpack_bzip(unpack, work);
        else
            work = unpack_deflate(unpack, work);
    }
    return unpack->status;
}

uint8_t*
RSCache_UnpackTake(
    struct RSCache_Unpack* unpack,
    int* out_size)
{
    uint8_t* const out = unpack->out;

    assert(unpack->status == RSCACHE_UNPACK_DONE);
    assert(out && "taken once already");
    assert(out_size);
    *out_size = (int)unpack->out_size;
    unpack->out = NULL;
    return out;
}

bool
RSCache_UnpackRevision(
    const struct RSCache_Unpack* unpack,
    int* out_revision)
{
    assert(unpack);
    assert(out_revision);
    if( unpack->trailer_size >= 4u )
        *out_revision = (int)unpack_be32(unpack->trailer);
    else if( unpack->trailer_size >= 2u )
        *out_revision = unpack->trailer[0] << 8 | unpack->trailer[1];
    else
        return false;
    return true;
}

void
RSCache_UnpackFree(struct RSCache_Unpack* unpack)
{
    if( !unpack )
        return;
    bzip_stream_close(unpack->bzip);
    RSCACHE_FREE(unpack->inflate);
    RSCACHE_FREE(unpack->clear);
    RSCACHE_FREE(unpack->out);
    RSCACHE_FREE(unpack);
}

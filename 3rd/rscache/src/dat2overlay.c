#include "dat2overlay.h"

#include "checksum.h"
#include "rscache_alloc.h"

#include <assert.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OVERLAY_MAGIC "DSOV"
/* index u8, kind u8, reserved u16, group u32, offset u64, size u32, reserved u32 */
#define OVERLAY_ENTRY_BYTES 24u

static void
overlay_why(
    char* why,
    size_t why_size,
    const char* fmt,
    ...)
{
    va_list args;

    if( !why || why_size == 0 )
        return;
    va_start(args, fmt);
    vsnprintf(why, why_size, fmt, args);
    va_end(args);
}

static uint32_t
le32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t
le64(const uint8_t* p)
{
    return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32);
}

static void
put32(
    uint8_t* p,
    uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void
put64(
    uint8_t* p,
    uint64_t v)
{
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

static int
overlay_path_absolute(const char* path)
{
    if( path[0] == '/' || path[0] == '\\' )
        return 1;
    return path[0] && path[1] == ':';
}

/* `path` as the reader opens it: as written when absolute, else under `dir`. */
static char*
overlay_resolve(
    const char* dir,
    const char* path)
{
    size_t size;
    char* out;

    if( !path[0] )
        return RSCache_Strdup("");
    if( overlay_path_absolute(path) )
        return RSCache_Strdup(path);
    size = strlen(dir) + 1 + strlen(path) + 1;
    out = RSCACHE_MALLOC(size);
    assert(out);
    snprintf(out, size, "%s/%s", dir, path);
    return out;
}

int
RSCache_Dat2OverlayPresent(const char* dir)
{
    char path[1200];
    FILE* f;

    assert(dir);
    if( snprintf(path, sizeof(path), "%s/%s", dir, RSCACHE_DAT2_OVERLAY_FILE) >= (int)sizeof(path) )
        return 0;
    f = fopen(path, "rb");
    if( !f )
        return 0;
    fclose(f);
    return 1;
}

static uint8_t*
overlay_read_file(
    const char* path,
    size_t* out_size)
{
    FILE* f = fopen(path, "rb");
    uint8_t* data;
    long size;

    *out_size = 0;
    if( !f )
        return NULL;
    if( fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0 )
    {
        fclose(f);
        return NULL;
    }
    data = RSCACHE_MALLOC((size_t)size + 1);
    assert(data);
    if( fread(data, 1, (size_t)size, f) != (size_t)size )
    {
        fclose(f);
        RSCACHE_FREE(data);
        return NULL;
    }
    fclose(f);
    *out_size = (size_t)size;
    return data;
}

/* A u32-length string at `*at`; advances. NULL when it runs past `end`. */
static char*
overlay_take_string(
    const uint8_t* data,
    size_t size,
    size_t* at)
{
    uint32_t n;
    char* s;

    if( *at + 4 > size )
        return NULL;
    n = le32(data + *at);
    *at += 4;
    if( n > size - *at )
        return NULL;
    s = RSCACHE_MALLOC((size_t)n + 1);
    assert(s);
    memcpy(s, data + *at, n);
    s[n] = '\0';
    *at += n;
    return s;
}

static int
entry_before(
    const struct RSCache_Dat2OverlayEntry* a,
    const struct RSCache_Dat2OverlayEntry* b)
{
    if( a->index != b->index )
        return a->index < b->index;
    return a->group < b->group;
}

struct RSCache_Dat2Overlay*
RSCache_Dat2OverlayLoad(
    const char* dir,
    char* why,
    size_t why_size)
{
    char path[1200];
    size_t size = 0;
    size_t at = 0;
    uint8_t* data;
    struct RSCache_Dat2Overlay* overlay;
    uint32_t count;

    assert(dir);
    snprintf(path, sizeof(path), "%s/%s", dir, RSCACHE_DAT2_OVERLAY_FILE);
    data = overlay_read_file(path, &size);
    if( !data )
    {
        overlay_why(why, why_size, "%s does not read", path);
        return NULL;
    }
    if( size < 4 + 4 + 4 + 4 + 4 + 8 + 4 + 4 + 4 + 4 || memcmp(data, OVERLAY_MAGIC, 4) != 0 )
    {
        overlay_why(why, why_size, "%s is not an overlay file", path);
        RSCACHE_FREE(data);
        return NULL;
    }
    if( RSCache_Crc32Buffer(data, size - 4) != le32(data + size - 4) )
    {
        overlay_why(why, why_size, "%s fails its CRC", path);
        RSCACHE_FREE(data);
        return NULL;
    }
    if( le32(data + 4) != RSCACHE_DAT2_OVERLAY_VERSION )
    {
        overlay_why(why, why_size, "%s is version %u (this reader reads %u)", path, le32(data + 4),
                    RSCACHE_DAT2_OVERLAY_VERSION);
        RSCACHE_FREE(data);
        return NULL;
    }
    size -= 4;
    overlay = RSCACHE_CALLOC(1, sizeof(*overlay));
    assert(overlay);
    overlay->generation = le32(data + 8);
    at = 12;
    overlay->base_path = overlay_take_string(data, size, &at);
    overlay->blobs_path = overlay->base_path ? overlay_take_string(data, size, &at) : NULL;
    if( !overlay->blobs_path || at + 8 + 4 + 4 > size )
        goto bad;
    overlay->blobs_bound = le64(data + at);
    at += 8;
    overlay->flags = le32(data + at);
    at += 4;
    count = le32(data + at);
    at += 4;
    if( count > 256 || count > size - at )
        goto bad;
    overlay->order_count = (int)count;
    memcpy(overlay->order, data + at, count);
    at += count;
    if( at + 4 > size )
        goto bad;
    count = le32(data + at);
    at += 4;
    if( (uint64_t)count * OVERLAY_ENTRY_BYTES != size - at )
        goto bad;
    overlay->entry_count = (int)count;
    overlay->entries = RSCACHE_MALLOC(((size_t)count + 1) * sizeof(*overlay->entries));
    assert(overlay->entries);
    for( uint32_t i = 0; i < count; i++ )
    {
        const uint8_t* e = data + at + (size_t)i * OVERLAY_ENTRY_BYTES;
        struct RSCache_Dat2OverlayEntry* out = &overlay->entries[i];

        out->index = e[0];
        out->kind = e[1];
        out->group = le32(e + 4);
        out->offset = le64(e + 8);
        out->size = le32(e + 16);
        if( out->kind != RSCACHE_DAT2_OVERLAY_BYTES && out->kind != RSCACHE_DAT2_OVERLAY_ABSENT )
            goto bad;
        if( out->kind == RSCACHE_DAT2_OVERLAY_BYTES &&
            (out->offset > overlay->blobs_bound || out->size > overlay->blobs_bound - out->offset) )
            goto bad;
        if( i > 0 && !entry_before(&overlay->entries[i - 1], out) )
            goto bad;
    }
    overlay->base_dir = overlay_resolve(dir, overlay->base_path);
    overlay->blobs_file = overlay_resolve(dir, overlay->blobs_path);
    RSCACHE_FREE(data);
    return overlay;

bad:
    overlay_why(why, why_size, "%s is malformed", path);
    RSCache_Dat2OverlayFree(overlay);
    RSCACHE_FREE(data);
    return NULL;
}

void
RSCache_Dat2OverlayFree(struct RSCache_Dat2Overlay* overlay)
{
    if( !overlay )
        return;
    RSCACHE_FREE(overlay->base_path);
    RSCACHE_FREE(overlay->blobs_path);
    RSCACHE_FREE(overlay->base_dir);
    RSCACHE_FREE(overlay->blobs_file);
    RSCACHE_FREE(overlay->entries);
    RSCACHE_FREE(overlay);
}

const struct RSCache_Dat2OverlayEntry*
RSCache_Dat2OverlayFind(
    const struct RSCache_Dat2Overlay* overlay,
    int index,
    uint32_t group)
{
    int lo = 0;
    int hi;
    struct RSCache_Dat2OverlayEntry key;

    assert(overlay);
    hi = overlay->entry_count;
    key.index = (uint8_t)index;
    key.group = group;
    while( lo < hi )
    {
        int mid = lo + (hi - lo) / 2;

        if( entry_before(&overlay->entries[mid], &key) )
            lo = mid + 1;
        else
            hi = mid;
    }
    if( lo < overlay->entry_count && overlay->entries[lo].index == (uint8_t)index &&
        overlay->entries[lo].group == group )
        return &overlay->entries[lo];
    return NULL;
}

uint8_t*
RSCache_Dat2OverlayEncode(
    const struct RSCache_Dat2Overlay* overlay,
    size_t* out_size)
{
    size_t base_len;
    size_t blobs_len;
    size_t size;
    size_t at = 0;
    uint8_t* out;

    assert(overlay);
    assert(overlay->base_path);
    assert(overlay->blobs_path);
    assert(out_size);
    assert(overlay->order_count >= 0);
    assert(overlay->order_count <= 256);
    base_len = strlen(overlay->base_path);
    blobs_len = strlen(overlay->blobs_path);
    size = 4 + 4 + 4 + 4 + base_len + 4 + blobs_len + 8 + 4 + 4 + (size_t)overlay->order_count + 4 +
           (size_t)overlay->entry_count * OVERLAY_ENTRY_BYTES + 4;
    out = RSCACHE_CALLOC(1, size);
    assert(out);
    memcpy(out, OVERLAY_MAGIC, 4);
    put32(out + 4, RSCACHE_DAT2_OVERLAY_VERSION);
    put32(out + 8, overlay->generation);
    at = 12;
    put32(out + at, (uint32_t)base_len);
    memcpy(out + at + 4, overlay->base_path, base_len);
    at += 4 + base_len;
    put32(out + at, (uint32_t)blobs_len);
    memcpy(out + at + 4, overlay->blobs_path, blobs_len);
    at += 4 + blobs_len;
    put64(out + at, overlay->blobs_bound);
    at += 8;
    put32(out + at, overlay->flags);
    at += 4;
    put32(out + at, (uint32_t)overlay->order_count);
    memcpy(out + at + 4, overlay->order, (size_t)overlay->order_count);
    at += 4 + (size_t)overlay->order_count;
    put32(out + at, (uint32_t)overlay->entry_count);
    at += 4;
    for( int i = 0; i < overlay->entry_count; i++ )
    {
        const struct RSCache_Dat2OverlayEntry* e = &overlay->entries[i];

        assert(i == 0 || entry_before(&overlay->entries[i - 1], e));
        out[at] = e->index;
        out[at + 1] = e->kind;
        put32(out + at + 4, e->group);
        put64(out + at + 8, e->offset);
        put32(out + at + 16, e->size);
        at += OVERLAY_ENTRY_BYTES;
    }
    put32(out + at, RSCache_Crc32Buffer(out, at));
    at += 4;
    assert(at == size);
    *out_size = size;
    return out;
}

/* ---- the store ---------------------------------------------------------- */

struct overlay_store
{
    struct RSCache_Dat2Overlay* overlay;
    struct RSCache_Dat2Disk* base;
    FILE* blobs;
    /** One bit per index the overlay has bytes in (0..255). */
    uint64_t has_bytes[4];
};

static int
overlay_seek(
    FILE* file,
    uint64_t offset)
{
#ifdef _WIN32
    if( offset > INT64_MAX )
        return -1;
    return _fseeki64(file, (__int64)offset, SEEK_SET);
#else
    if( offset > (uint64_t)LONG_MAX )
        return -1;
    return fseek(file, (long)offset, SEEK_SET);
#endif
}

static int
overlay_store_get(
    void* user,
    int table_id,
    int archive_id,
    uint8_t** data,
    int* size)
{
    struct overlay_store* s = user;
    const struct RSCache_Dat2OverlayEntry* e;
    uint8_t* bytes;

    assert(s);
    if( table_id < 0 || table_id > 255 || archive_id < 0 )
        return 0;
    e = RSCache_Dat2OverlayFind(s->overlay, table_id, (uint32_t)archive_id);
    if( !e )
    {
        if( !s->base )
            return 0;
        return s->base->store.get(s->base->store.user, table_id, archive_id, data, size);
    }
    if( e->kind == RSCACHE_DAT2_OVERLAY_ABSENT )
        return 0;
    if( e->size == 0 || e->size > INT_MAX )
        return -1;
    bytes = RSCACHE_MALLOC(e->size);
    assert(bytes);
    if( overlay_seek(s->blobs, e->offset) != 0 || fread(bytes, 1, e->size, s->blobs) != e->size )
    {
        RSCACHE_FREE(bytes);
        return -1;
    }
    *data = bytes;
    *size = (int)e->size;
    return 1;
}

static int
overlay_store_has_table(
    void* user,
    int table_id)
{
    struct overlay_store* s = user;

    assert(s);
    if( table_id < 0 || table_id > 255 )
        return 0;
    if( s->has_bytes[table_id >> 6] & ((uint64_t)1 << (table_id & 63)) )
        return 1;
    return s->base ? s->base->store.has_table(s->base->store.user, table_id) : 0;
}

static void
overlay_store_destroy(void* user)
{
    struct overlay_store* s = user;

    if( !s )
        return;
    if( s->blobs )
        fclose(s->blobs);
    RSCache_Dat2DiskFree(s->base);
    RSCache_Dat2OverlayFree(s->overlay);
    RSCACHE_FREE(s);
}

int
RSCache_Dat2OverlayStore(
    struct RSCache_Dat2Overlay* overlay,
    struct RSCache_Dat2Store* out,
    char* why,
    size_t why_size)
{
    struct overlay_store* s;

    assert(overlay);
    assert(out);
    s = RSCACHE_CALLOC(1, sizeof(*s));
    assert(s);
    s->overlay = overlay;
    if( overlay->base_dir[0] )
    {
        s->base = RSCache_Dat2DiskOpenPlainReadOnly(overlay->base_dir);
        if( !s->base )
        {
            overlay_why(why, why_size, "the generation's base %s does not open", overlay->base_dir);
            overlay_store_destroy(s);
            return 0;
        }
    }
    s->blobs = fopen(overlay->blobs_file, "rb");
    if( !s->blobs && overlay->entry_count > 0 )
    {
        overlay_why(why, why_size, "the generation's blobs %s do not open", overlay->blobs_file);
        overlay_store_destroy(s);
        return 0;
    }
    for( int i = 0; i < overlay->entry_count; i++ )
    {
        int t = overlay->entries[i].index;

        if( overlay->entries[i].kind == RSCACHE_DAT2_OVERLAY_BYTES )
            s->has_bytes[t >> 6] |= (uint64_t)1 << (t & 63);
    }
    memset(out, 0, sizeof(*out));
    out->user = s;
    out->get = overlay_store_get;
    /* A generation is never modified after it is published: no put. */
    out->put = NULL;
    out->has_table = overlay_store_has_table;
    out->destroy = overlay_store_destroy;
    return 1;
}

const struct RSCache_Dat2Overlay*
RSCache_Dat2DiskOverlay(const struct RSCache_Dat2Disk* disk)
{
    assert(disk);
    if( disk->store.get != overlay_store_get )
        return NULL;
    return ((const struct overlay_store*)disk->store.user)->overlay;
}

struct RSCache_Dat2Disk*
RSCache_Dat2DiskOverlayBase(const struct RSCache_Dat2Disk* disk)
{
    assert(disk);
    if( disk->store.get != overlay_store_get )
        return NULL;
    return ((const struct overlay_store*)disk->store.user)->base;
}

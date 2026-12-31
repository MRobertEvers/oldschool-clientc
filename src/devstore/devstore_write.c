/*
 * The store's writing half (devstore_write.h): a generation's writer, the
 * import of a packed pair, and materialize.
 */
#include "mem/torirs_mem.h"
#include "devstore_write.h"

#include "dat2disk.h"
#include "dat2overlay.h"
#include "reference_table.h"
#include "rscache_alloc.h"

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

#define SECTOR 520

static void
dw_why(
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

static char*
dw_strdup(const char* s)
{
    size_t n = strlen(s) + 1;
    char* out = ToriMem_Alloc(ToriMem_ServerContent(), n);

    assert(out);
    memcpy(out, s, n);
    return out;
}

/* `path` absolute: a generation names its base from its own folder, so a
 * base given relative to the working folder is made absolute first. */
static char*
dw_absolute(const char* path)
{
    char cwd[2048];
    size_t n;
    char* out;

    if( !path[0] || path[0] == '/' || path[0] == '\\' || (path[1] == ':') )
        return dw_strdup(path);
#ifdef _WIN32
    if( !_getcwd(cwd, sizeof(cwd)) )
        return dw_strdup(path);
#else
    if( !getcwd(cwd, sizeof(cwd)) )
        return dw_strdup(path);
#endif
    n = strlen(cwd) + 1 + strlen(path) + 1;
    out = ToriMem_Alloc(ToriMem_ServerContent(), n);
    assert(out);
    snprintf(out, n, "%s/%s", cwd, path);
    return out;
}

static int
dw_mkdir(const char* path)
{
#ifdef _WIN32
    if( _mkdir(path) == 0 )
        return 1;
#else
    if( mkdir(path, 0777) == 0 )
        return 1;
#endif
    return errno == EEXIST;
}

static int
dw_is_dir(const char* path)
{
    struct stat info;

    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

/* Remove a folder and what it holds. Only for the store's own folders, which
 * hold plain files and folders (no links). */
static void
dw_remove_tree(const char* path)
{
    DIR* dir = opendir(path);
    struct dirent* entry;

    if( !dir )
    {
        remove(path);
        return;
    }
    while( (entry = readdir(dir)) != NULL )
    {
        char child[1400];

        if( strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 )
            continue;
        snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
        if( dw_is_dir(child) )
            dw_remove_tree(child);
        else
            remove(child);
    }
    closedir(dir);
#ifdef _WIN32
    _rmdir(path);
#else
    rmdir(path);
#endif
}

/* Durable before the rename that publishes it. */
static int
dw_sync(FILE* f)
{
    if( fflush(f) != 0 )
        return 0;
#ifdef _WIN32
    return _commit(_fileno(f)) == 0;
#else
    return fsync(fileno(f)) == 0;
#endif
}

static int
dw_write_file(
    const char* path,
    const void* bytes,
    size_t size)
{
    FILE* f = fopen(path, "wb");
    int ok;

    if( !f )
        return 0;
    ok = (size == 0 || fwrite(bytes, 1, size, f) == size) && dw_sync(f);
    if( fclose(f) != 0 )
        ok = 0;
    return ok;
}

static uint8_t*
dw_read_file(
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
    data = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)size + 1);
    assert(data);
    if( fread(data, 1, (size_t)size, f) != (size_t)size )
    {
        fclose(f);
        ToriMem_Free(ToriMem_ServerContent(), data);
        return NULL;
    }
    fclose(f);
    *out_size = (size_t)size;
    return data;
}

/* Replace `to` with `from` in one step (`to` may exist). */
static int
dw_rename_replace(
    const char* from,
    const char* to)
{
#ifdef _WIN32
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return rename(from, to) == 0;
#endif
}

static int
dw_seek(
    FILE* f,
    uint64_t offset)
{
#ifdef _WIN32
    return _fseeki64(f, (__int64)offset, SEEK_SET);
#else
    return fseeko(f, (off_t)offset, SEEK_SET);
#endif
}

static int
dw_seek_end(FILE* f, uint64_t* out_end)
{
#ifdef _WIN32
    __int64 end;

    if( _fseeki64(f, 0, SEEK_END) != 0 || (end = _ftelli64(f)) < 0 )
        return 0;
#else
    off_t end;

    if( fseeko(f, 0, SEEK_END) != 0 || (end = ftello(f)) < 0 )
        return 0;
#endif
    *out_end = (uint64_t)end;
    return 1;
}

/* A side file name of a cache folder: not the cache's own files. */
static int
dw_side_file_name(const char* name)
{
    if( strncmp(name, "main_file_cache.", 16) == 0 )
        return 0;
    if( strcmp(name, RSCACHE_DAT2_OVERLAY_FILE) == 0 )
        return 0;
    /* The per-build input manifest: a generation has none (devstore.h). */
    if( strcmp(name, "inputs.stat") == 0 )
        return 0;
    return name[0] != '.';
}

/* ---- the writer ----------------------------------------------------------- */

struct dw_side
{
    char* name;
    uint8_t* bytes;
    size_t size;
    int removed;
};

struct dw_half
{
    /* The overlay being made: entries stay sorted; capacity below. */
    struct RSCache_Dat2Overlay ov;
    int entry_capacity;
    struct RSCache_Dat2Disk* base;
    int side_count;
    struct dw_side* sides;
};

struct DevStore_Writer
{
    char session[1024];
    char store[1100];
    uint32_t generation;
    uint32_t parent;
    FILE* blobs;
    uint64_t blobs_end;
    /* 1 when the stream stands at blobs_end after a write: the next write
     * needs no seek (a seek drops stdio's buffer: on Windows a WriteFile per
     * group of a large import). */
    int blobs_at_end;
    struct dw_half half[2];
};

uint32_t
DevStore_WriterGeneration(const struct DevStore_Writer* writer)
{
    assert(writer);
    return writer->generation;
}

static int
dw_entry_before(
    int ia,
    uint32_t ga,
    int ib,
    uint32_t gb)
{
    if( ia != ib )
        return ia < ib;
    return ga < gb;
}

/* The position of (index, group) in the half's entries, or where it goes. */
static int
dw_find(
    const struct dw_half* h,
    int index,
    uint32_t group,
    int* found)
{
    int lo = 0;
    int hi = h->ov.entry_count;

    while( lo < hi )
    {
        int mid = lo + (hi - lo) / 2;
        const struct RSCache_Dat2OverlayEntry* e = &h->ov.entries[mid];

        if( dw_entry_before(e->index, e->group, index, group) )
            lo = mid + 1;
        else
            hi = mid;
    }
    *found = lo < h->ov.entry_count && h->ov.entries[lo].index == index &&
             h->ov.entries[lo].group == group;
    return lo;
}

static struct RSCache_Dat2OverlayEntry*
dw_entry_set(
    struct dw_half* h,
    int index,
    uint32_t group)
{
    int found;
    int at = dw_find(h, index, group, &found);

    if( !found )
    {
        if( h->ov.entry_count == h->entry_capacity )
        {
            h->entry_capacity = h->entry_capacity ? h->entry_capacity * 2 : 256;
            h->ov.entries = RSCACHE_REALLOC(h->ov.entries, (size_t)h->entry_capacity * sizeof(*h->ov.entries));
            assert(h->ov.entries);
        }
        memmove(&h->ov.entries[at + 1], &h->ov.entries[at],
                (size_t)(h->ov.entry_count - at) * sizeof(*h->ov.entries));
        h->ov.entry_count++;
        memset(&h->ov.entries[at], 0, sizeof(h->ov.entries[at]));
        h->ov.entries[at].index = (uint8_t)index;
        h->ov.entries[at].group = group;
    }
    return &h->ov.entries[at];
}

static void
dw_entry_drop(
    struct dw_half* h,
    int index,
    uint32_t group)
{
    int found;
    int at = dw_find(h, index, group, &found);

    if( !found )
        return;
    memmove(&h->ov.entries[at], &h->ov.entries[at + 1],
            (size_t)(h->ov.entry_count - at - 1) * sizeof(*h->ov.entries));
    h->ov.entry_count--;
}

static int
dw_blob_read(
    struct DevStore_Writer* w,
    uint64_t offset,
    uint32_t size,
    uint8_t** out)
{
    uint8_t* bytes = RSCACHE_MALLOC(size ? size : 1);

    assert(bytes);
    w->blobs_at_end = 0;
    if( dw_seek(w->blobs, offset) != 0 || fread(bytes, 1, size, w->blobs) != size )
    {
        RSCACHE_FREE(bytes);
        return 0;
    }
    *out = bytes;
    return 1;
}

static int
dw_base_get(
    struct dw_half* h,
    int index,
    uint32_t group,
    uint8_t** out,
    uint32_t* out_size)
{
    uint8_t* data = NULL;
    int size = 0;
    int rc;

    if( !h->base )
        return 0;
    rc = h->base->store.get(h->base->store.user, index, (int)group, &data, &size);
    if( rc == 1 )
    {
        *out = data;
        *out_size = (uint32_t)size;
    }
    return rc;
}

int
DevStore_WriterGet(
    struct DevStore_Writer* writer,
    enum DevStore_Half half,
    int index,
    uint32_t group,
    uint8_t** out,
    uint32_t* out_size)
{
    struct dw_half* h;
    int found;
    int at;

    assert(writer);
    assert(out);
    assert(out_size);
    h = &writer->half[half];
    at = dw_find(h, index, group, &found);
    if( !found )
        return dw_base_get(h, index, group, out, out_size);
    if( h->ov.entries[at].kind == RSCACHE_DAT2_OVERLAY_ABSENT )
        return 0;
    *out_size = h->ov.entries[at].size;
    return dw_blob_read(writer, h->ov.entries[at].offset, h->ov.entries[at].size, out) ? 1 : -1;
}

int
DevStore_WriterPut(
    struct DevStore_Writer* writer,
    enum DevStore_Half half,
    int index,
    uint32_t group,
    const uint8_t* bytes,
    uint32_t size,
    char* out_change)
{
    struct dw_half* h;
    uint8_t* current = NULL;
    uint32_t current_size = 0;
    int found;
    int at;
    int have;
    int same_as_base = 0;
    struct RSCache_Dat2OverlayEntry* e;

    assert(writer);
    assert(bytes);
    assert(size > 0);
    assert(out_change);
    assert(index >= 0);
    assert(index <= 255);
    h = &writer->half[half];
    at = dw_find(h, index, group, &found);
    have = DevStore_WriterGet(writer, half, index, group, &current, &current_size);
    if( have < 0 )
        return 0;
    if( have == 1 && current_size == size && memcmp(current, bytes, size) == 0 )
    {
        RSCACHE_FREE(current);
        *out_change = 0;
        return 1;
    }
    *out_change = have == 1 ? DEVSTORE_CHANGED : DEVSTORE_ADDED;
    /* Back to the base's bytes: no override. When there was no entry the
     * current bytes ARE the base's, and they differ. */
    if( found )
    {
        uint8_t* base = NULL;
        uint32_t base_size = 0;

        if( dw_base_get(h, index, group, &base, &base_size) == 1 && base_size == size &&
            memcmp(base, bytes, size) == 0 )
            same_as_base = 1;
        RSCACHE_FREE(base);
    }
    RSCACHE_FREE(current);
    (void)at;
    if( same_as_base )
    {
        dw_entry_drop(h, index, group);
        return 1;
    }
    if( !writer->blobs_at_end && dw_seek(writer->blobs, writer->blobs_end) != 0 )
        return 0;
    if( fwrite(bytes, 1, size, writer->blobs) != size )
        return 0;
    writer->blobs_at_end = 1;
    e = dw_entry_set(h, index, group);
    e->kind = RSCACHE_DAT2_OVERLAY_BYTES;
    e->offset = writer->blobs_end;
    e->size = size;
    writer->blobs_end += size;
    return 1;
}

int
DevStore_WriterRemove(
    struct DevStore_Writer* writer,
    enum DevStore_Half half,
    int index,
    uint32_t group,
    char* out_change)
{
    struct dw_half* h;
    uint8_t* current = NULL;
    uint32_t current_size = 0;
    uint8_t* base = NULL;
    uint32_t base_size = 0;
    int have;
    int base_has;

    assert(writer);
    assert(out_change);
    h = &writer->half[half];
    have = DevStore_WriterGet(writer, half, index, group, &current, &current_size);
    RSCACHE_FREE(current);
    if( have < 0 )
        return 0;
    *out_change = have == 1 ? DEVSTORE_REMOVED : 0;
    if( have != 1 )
        return 1;
    base_has = dw_base_get(h, index, group, &base, &base_size);
    RSCACHE_FREE(base);
    if( base_has < 0 )
        return 0;
    if( base_has == 1 )
    {
        struct RSCache_Dat2OverlayEntry* e = dw_entry_set(h, index, group);

        e->kind = RSCACHE_DAT2_OVERLAY_ABSENT;
        e->offset = 0;
        e->size = 0;
    }
    else
        dw_entry_drop(h, index, group);
    return 1;
}

void
DevStore_WriterSetOrder(
    struct DevStore_Writer* writer,
    enum DevStore_Half half,
    const uint8_t* order,
    int count)
{
    assert(writer);
    assert(count >= 0);
    assert(count <= 256);
    assert(order || count == 0);
    memcpy(writer->half[half].ov.order, order, (size_t)count);
    writer->half[half].ov.order_count = count;
}

void
DevStore_WriterSideFile(
    struct DevStore_Writer* writer,
    enum DevStore_Half half,
    const char* name,
    const uint8_t* bytes,
    size_t size)
{
    struct dw_half* h;
    struct dw_side* s = NULL;

    assert(writer);
    assert(name);
    assert(!strchr(name, '/'));
    assert(dw_side_file_name(name));
    h = &writer->half[half];
    for( int i = 0; i < h->side_count; i++ )
        if( strcmp(h->sides[i].name, name) == 0 )
            s = &h->sides[i];
    if( !s )
    {
        h->sides = ToriMem_Realloc(ToriMem_ServerContent(), h->sides, (size_t)(h->side_count + 1) * sizeof(*h->sides));
        assert(h->sides);
        s = &h->sides[h->side_count++];
        memset(s, 0, sizeof(*s));
        s->name = dw_strdup(name);
    }
    ToriMem_Free(ToriMem_ServerContent(), s->bytes);
    s->bytes = NULL;
    s->size = 0;
    s->removed = bytes == NULL;
    if( bytes )
    {
        s->bytes = ToriMem_Alloc(ToriMem_ServerContent(), size ? size : 1);
        assert(s->bytes);
        memcpy(s->bytes, bytes, size);
        s->size = size;
    }
}

/* The side files of folder `dir` into the half (the parent's, or a pair's). */
static int
dw_sides_from(
    struct DevStore_Writer* w,
    enum DevStore_Half half,
    const char* dir)
{
    DIR* d = opendir(dir);
    struct dirent* entry;
    int ok = 1;

    if( !d )
        return 0;
    while( ok && (entry = readdir(d)) != NULL )
    {
        char path[1400];
        uint8_t* bytes;
        size_t size = 0;

        if( !dw_side_file_name(entry->d_name) )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        if( dw_is_dir(path) )
            continue;
        bytes = dw_read_file(path, &size);
        if( !bytes )
        {
            ok = 0;
            break;
        }
        DevStore_WriterSideFile(w, half, entry->d_name, bytes, size);
        ToriMem_Free(ToriMem_ServerContent(), bytes);
    }
    closedir(d);
    return ok;
}

/* A half's index order from a packed cache's own layout: indexes by where
 * their reference table sits in the dat2, which is right after the index's
 * last group in a from-nothing build. */
static int
dw_order_from_layout(
    const char* cache_dir,
    uint8_t* order,
    int* count)
{
    char path[1200];
    size_t size = 0;
    uint8_t* idx;
    uint32_t sectors[256];
    int n = 0;

    snprintf(path, sizeof(path), "%s/main_file_cache.idx255", cache_dir);
    idx = dw_read_file(path, &size);
    if( !idx )
        return 0;
    for( int t = 0; t < 255 && (size_t)(t + 1) * 6 <= size; t++ )
    {
        uint32_t sector = ((uint32_t)idx[t * 6 + 3] << 16) | ((uint32_t)idx[t * 6 + 4] << 8) |
                          idx[t * 6 + 5];

        if( sector == 0 )
            continue;
        sectors[t] = sector;
        order[n++] = (uint8_t)t;
    }
    ToriMem_Free(ToriMem_ServerContent(), idx);
    /* Insertion sort by sector: at most a few dozen indexes. */
    for( int i = 1; i < n; i++ )
    {
        uint8_t t = order[i];
        int j = i - 1;

        while( j >= 0 && sectors[order[j]] > sectors[t] )
        {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = t;
    }
    *count = n;
    return 1;
}

/* How a packed cache's builder ended a group's sector chain: 1 when the last
 * sector names the next one (RSCache_Dat2DiskWriteArchive), 0 when it names
 * 0 (the exact finish). Read off the first reference table's chain. */
static int
dw_chain_last_next(const char* cache_dir)
{
    char path[1200];
    size_t size = 0;
    uint8_t* idx;
    FILE* dat;
    int answer = 0;

    snprintf(path, sizeof(path), "%s/main_file_cache.idx255", cache_dir);
    idx = dw_read_file(path, &size);
    if( !idx )
        return 0;
    snprintf(path, sizeof(path), "%s/main_file_cache.dat2", cache_dir);
    dat = fopen(path, "rb");
    for( size_t t = 0; dat && (t + 1) * 6 <= size; t++ )
    {
        uint32_t length = ((uint32_t)idx[t * 6] << 16) | ((uint32_t)idx[t * 6 + 1] << 8) | idx[t * 6 + 2];
        uint32_t sector = ((uint32_t)idx[t * 6 + 3] << 16) | ((uint32_t)idx[t * 6 + 4] << 8) | idx[t * 6 + 5];
        uint32_t parts;
        uint8_t head[8];
        uint32_t next;

        if( sector == 0 || length == 0 )
            continue;
        parts = (length + SECTOR - 8 - 1) / (SECTOR - 8);
        /* Follow the chain to its last sector. */
        for( uint32_t k = 0; k < parts; k++ )
        {
            if( dw_seek(dat, (uint64_t)sector * SECTOR) != 0 || fread(head, 1, 8, dat) != 8 )
                break;
            next = ((uint32_t)head[4] << 16) | ((uint32_t)head[5] << 8) | head[6];
            if( k + 1 == parts )
                answer = next != 0;
            sector = next;
        }
        break;
    }
    if( dat )
        fclose(dat);
    ToriMem_Free(ToriMem_ServerContent(), idx);
    return answer;
}

static const char*
dw_half_name(int half)
{
    return half == DEVSTORE_HALF_CLIENT ? "client" : "server";
}

void
DevStore_WriterAbort(struct DevStore_Writer* writer)
{
    if( !writer )
        return;
    for( int k = 0; k < 2; k++ )
    {
        struct dw_half* h = &writer->half[k];

        ToriMem_Free(ToriMem_ServerContent(), h->ov.base_path);
        ToriMem_Free(ToriMem_ServerContent(), h->ov.blobs_path);
        RSCACHE_FREE(h->ov.entries); /* the overlay RSCache_Dat2OverlayRead made, grown */
        RSCache_Dat2DiskFree(h->base);
        for( int i = 0; i < h->side_count; i++ )
        {
            ToriMem_Free(ToriMem_ServerContent(), h->sides[i].name);
            ToriMem_Free(ToriMem_ServerContent(), h->sides[i].bytes);
        }
        ToriMem_Free(ToriMem_ServerContent(), h->sides);
    }
    if( writer->blobs )
        fclose(writer->blobs);
    ToriMem_Free(ToriMem_ServerContent(), writer);
}

struct DevStore_Writer*
DevStore_WriterBegin(
    const char* session_dir,
    uint32_t parent,
    const char* client_base,
    const char* server_base,
    char* why,
    size_t why_size)
{
    struct DevStore_Writer* w;
    char path[1400];
    uint32_t current;

    assert(session_dir);
    assert(client_base);
    assert(server_base);
    w = ToriMem_Calloc(ToriMem_ServerContent(), 1, sizeof(*w));
    assert(w);
    snprintf(w->session, sizeof(w->session), "%s", session_dir);
    snprintf(w->store, sizeof(w->store), "%s/%s", session_dir, DEVSTORE_DIR);
    current = DevStore_Current(session_dir);
    if( parent != current && parent != DEVSTORE_GEN_NONE )
    {
        dw_why(why, why_size, "a generation is made on the current one (%u), not on %u",
               (unsigned)current, (unsigned)parent);
        ToriMem_Free(ToriMem_ServerContent(), w);
        return NULL;
    }
    w->parent = parent;
    w->generation = current + 1;
    dw_mkdir(session_dir);
    if( !dw_mkdir(w->store) )
    {
        dw_why(why, why_size, "cannot create %s", w->store);
        ToriMem_Free(ToriMem_ServerContent(), w);
        return NULL;
    }
    snprintf(path, sizeof(path), "%s/%s", w->store, DEVSTORE_GEN_DIR);
    dw_mkdir(path);
    /* What a crash left: a generation folder never published (still .tmp),
     * or published but never made current. Nothing runs either. */
    snprintf(path, sizeof(path), "%s/%s/%u.tmp", w->store, DEVSTORE_GEN_DIR, (unsigned)w->generation);
    dw_remove_tree(path);
    snprintf(path, sizeof(path), "%s/%s/%u", w->store, DEVSTORE_GEN_DIR, (unsigned)w->generation);
    dw_remove_tree(path);

    snprintf(path, sizeof(path), "%s/%s", w->store, DEVSTORE_BLOBS_FILE);
    w->blobs = fopen(path, "a+b");
    if( w->blobs )
        setvbuf(w->blobs, NULL, _IOFBF, 1 << 20);
    if( !w->blobs || !dw_seek_end(w->blobs, &w->blobs_end) )
    {
        dw_why(why, why_size, "cannot open %s", path);
        DevStore_WriterAbort(w);
        return NULL;
    }
    for( int k = 0; k < 2; k++ )
    {
        struct dw_half* h = &w->half[k];
        const char* base_dir = k == DEVSTORE_HALF_CLIENT ? client_base : server_base;

        if( parent != DEVSTORE_GEN_NONE )
        {
            char half_dir[1200];
            struct RSCache_Dat2Overlay* prev;

            DevStore_HalfDir(session_dir, parent, (enum DevStore_Half)k, half_dir, sizeof(half_dir));
            prev = RSCache_Dat2OverlayLoad(half_dir, why, why_size);
            if( !prev )
            {
                DevStore_WriterAbort(w);
                return NULL;
            }
            h->ov.base_path = dw_strdup(prev->base_dir);
            h->ov.entries = prev->entries;
            h->ov.entry_count = prev->entry_count;
            h->entry_capacity = prev->entry_count;
            prev->entries = NULL;
            memcpy(h->ov.order, prev->order, sizeof(prev->order));
            h->ov.order_count = prev->order_count;
            h->ov.flags = prev->flags;
            RSCache_Dat2OverlayFree(prev);
            if( !dw_sides_from(w, (enum DevStore_Half)k, half_dir) )
            {
                dw_why(why, why_size, "the side files of %s do not read", half_dir);
                DevStore_WriterAbort(w);
                return NULL;
            }
        }
        else
        {
            h->ov.base_path = dw_absolute(base_dir);
            if( base_dir[0] )
            {
                dw_order_from_layout(base_dir, h->ov.order, &h->ov.order_count);
                h->ov.flags = dw_chain_last_next(base_dir) ? RSCACHE_DAT2_OVERLAY_FLAG_LAST_NEXT : 0;
            }
        }
        h->ov.blobs_path = dw_strdup("../../../" DEVSTORE_BLOBS_FILE);
        if( h->ov.base_path[0] )
        {
            h->base = RSCache_Dat2DiskOpenPlainReadOnly(h->ov.base_path);
            if( !h->base )
            {
                dw_why(why, why_size, "the %s base %s does not open", dw_half_name(k), h->ov.base_path);
                DevStore_WriterAbort(w);
                return NULL;
            }
        }
    }
    return w;
}

int
DevStore_WriterCommit(
    struct DevStore_Writer* writer,
    struct DevStore_Delta* delta,
    char* why,
    size_t why_size)
{
    char tmp[1400];
    char final[1400];
    char path[1600];
    int ok = 1;

    assert(writer);
    assert(delta);
    delta->generation = writer->generation;
    delta->parent = writer->parent;
    snprintf(tmp, sizeof(tmp), "%s/%s/%u.tmp", writer->store, DEVSTORE_GEN_DIR,
             (unsigned)writer->generation);
    snprintf(final, sizeof(final), "%s/%s/%u", writer->store, DEVSTORE_GEN_DIR,
             (unsigned)writer->generation);
    if( !dw_sync(writer->blobs) )
    {
        dw_why(why, why_size, "the blobs of %s did not reach the disk", writer->store);
        DevStore_WriterAbort(writer);
        return 0;
    }
    ok = dw_mkdir(tmp);
    for( int k = 0; ok && k < 2; k++ )
    {
        struct dw_half* h = &writer->half[k];
        uint8_t* bytes;
        size_t size = 0;

        snprintf(path, sizeof(path), "%s/%s", tmp, dw_half_name(k));
        ok = dw_mkdir(path);
        h->ov.generation = writer->generation;
        h->ov.blobs_bound = writer->blobs_end;
        bytes = RSCache_Dat2OverlayEncode(&h->ov, &size);
        snprintf(path, sizeof(path), "%s/%s/%s", tmp, dw_half_name(k), RSCACHE_DAT2_OVERLAY_FILE);
        ok = ok && dw_write_file(path, bytes, size);
        RSCACHE_FREE(bytes);
        for( int i = 0; ok && i < h->side_count; i++ )
        {
            if( h->sides[i].removed )
                continue;
            snprintf(path, sizeof(path), "%s/%s/%s", tmp, dw_half_name(k), h->sides[i].name);
            ok = dw_write_file(path, h->sides[i].bytes, h->sides[i].size);
        }
    }
    if( ok )
    {
        size_t size = 0;
        char* text = DevStore_DeltaEncode(delta, &size);

        snprintf(path, sizeof(path), "%s/%s", tmp, DEVSTORE_DELTA_FILE);
        ok = dw_write_file(path, text, size);
        ToriMem_Free(ToriMem_ServerContent(), text);
    }
    if( !ok )
    {
        dw_why(why, why_size, "generation %u did not write into %s", (unsigned)writer->generation, tmp);
        dw_remove_tree(tmp);
        DevStore_WriterAbort(writer);
        return 0;
    }
    if( rename(tmp, final) != 0 )
    {
        dw_why(why, why_size, "cannot publish %s as %s", tmp, final);
        dw_remove_tree(tmp);
        DevStore_WriterAbort(writer);
        return 0;
    }
    {
        char text[32];
        char current[1400];

        snprintf(text, sizeof(text), "%u\n", (unsigned)writer->generation);
        snprintf(path, sizeof(path), "%s/%s.tmp", writer->store, DEVSTORE_CURRENT_FILE);
        snprintf(current, sizeof(current), "%s/%s", writer->store, DEVSTORE_CURRENT_FILE);
        if( !dw_write_file(path, text, strlen(text)) || !dw_rename_replace(path, current) )
        {
            dw_why(why, why_size, "generation %u is written but %s did not move to it",
                   (unsigned)writer->generation, current);
            DevStore_WriterAbort(writer);
            return 0;
        }
    }
    DevStore_WriterAbort(writer);
    return 1;
}

/* ---- materialize ------------------------------------------------------------ */

struct dw_idx
{
    uint8_t* bytes;
    size_t size;
    int open;
};

struct dw_out
{
    FILE* dat;
    uint64_t sectors;
    /* RSCACHE_DAT2_OVERLAY_FLAG_LAST_NEXT: the last sector names the next. */
    int last_next;
    struct dw_idx idx[256];
};

static int
dw_out_put(
    struct dw_out* o,
    int table,
    uint32_t group,
    const uint8_t* data,
    uint32_t size)
{
    uint8_t s[SECTOR];
    int wide = group > 0xffff;
    uint32_t header = wide ? 10u : 8u;
    uint32_t first = (uint32_t)o->sectors;
    uint32_t done = 0;
    int part = 0;
    size_t at = (size_t)group * 6u;
    struct dw_idx* idx = &o->idx[table];

    assert(size < (1u << 24));
    do
    {
        uint32_t n = size - done;
        uint32_t next;

        if( n > SECTOR - header )
            n = SECTOR - header;
        next = done + n < size || o->last_next ? (uint32_t)o->sectors + 1u : 0u;
        memset(s, 0, sizeof(s));
        if( wide )
        {
            s[0] = (uint8_t)(group >> 24);
            s[1] = (uint8_t)(group >> 16);
            s[2] = (uint8_t)(group >> 8);
            s[3] = (uint8_t)group;
            s[4] = (uint8_t)(part >> 8);
            s[5] = (uint8_t)part;
            s[6] = (uint8_t)(next >> 16);
            s[7] = (uint8_t)(next >> 8);
            s[8] = (uint8_t)next;
            s[9] = (uint8_t)table;
        }
        else
        {
            s[0] = (uint8_t)(group >> 8);
            s[1] = (uint8_t)group;
            s[2] = (uint8_t)(part >> 8);
            s[3] = (uint8_t)part;
            s[4] = (uint8_t)(next >> 16);
            s[5] = (uint8_t)(next >> 8);
            s[6] = (uint8_t)next;
            s[7] = (uint8_t)table;
        }
        if( n )
            memcpy(s + header, data + done, n);
        if( fwrite(s, 1, SECTOR, o->dat) != SECTOR )
            return 0;
        o->sectors++;
        done += n;
        part++;
    } while( done < size );

    if( at + 6 > idx->size )
    {
        idx->bytes = ToriMem_Realloc(ToriMem_ServerContent(), idx->bytes, at + 6);
        assert(idx->bytes);
        memset(idx->bytes + idx->size, 0, at + 6 - idx->size);
        idx->size = at + 6;
    }
    idx->open = 1;
    idx->bytes[at] = (uint8_t)(size >> 16);
    idx->bytes[at + 1] = (uint8_t)(size >> 8);
    idx->bytes[at + 2] = (uint8_t)size;
    idx->bytes[at + 3] = (uint8_t)(first >> 16);
    idx->bytes[at + 4] = (uint8_t)(first >> 8);
    idx->bytes[at + 5] = (uint8_t)first;
    return 1;
}

static int
dw_put_from(
    struct dw_out* o,
    struct RSCache_Dat2Disk* disk,
    int table,
    int group,
    char* why,
    size_t why_size)
{
    uint8_t* data = NULL;
    int size = 0;
    int rc = disk->store.get(disk->store.user, table, group, &data, &size);
    int ok;

    if( rc != 1 )
    {
        dw_why(why, why_size, "idx%d group %d is listed and does not read (%d)", table, group, rc);
        return 0;
    }
    ok = dw_out_put(o, table, (uint32_t)group, data, (uint32_t)size);
    RSCACHE_FREE(data);
    if( !ok )
        dw_why(why, why_size, "the materialized dat2 did not write");
    return ok;
}

int
DevStore_Materialize(
    const char* half_dir,
    const char* out_dir,
    char* why,
    size_t why_size)
{
    struct RSCache_Dat2Disk* disk;
    const struct RSCache_Dat2Overlay* overlay;
    struct dw_out o;
    char path[1400];
    uint8_t zero[SECTOR] = { 0 };
    int ok = 1;

    assert(half_dir);
    assert(out_dir);
    snprintf(path, sizeof(path), "%s/main_file_cache.dat2", out_dir);
    {
        FILE* probe = fopen(path, "rb");

        if( probe )
        {
            fclose(probe);
            dw_why(why, why_size, "%s already holds a cache", out_dir);
            return 0;
        }
    }
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(half_dir);
    if( !disk )
    {
        dw_why(why, why_size, "%s does not open as a cache", half_dir);
        return 0;
    }
    overlay = RSCache_Dat2DiskOverlay(disk);
    if( !overlay )
    {
        dw_why(why, why_size, "%s is not a generation", half_dir);
        RSCache_Dat2DiskFree(disk);
        return 0;
    }
    memset(&o, 0, sizeof(o));
    o.dat = fopen(path, "wb");
    if( !o.dat )
    {
        dw_why(why, why_size, "cannot create %s", path);
        RSCache_Dat2DiskFree(disk);
        return 0;
    }
    setvbuf(o.dat, NULL, _IOFBF, 1 << 20);
    o.last_next = (overlay->flags & RSCACHE_DAT2_OVERLAY_FLAG_LAST_NEXT) != 0;
    ok = fwrite(zero, 1, SECTOR, o.dat) == SECTOR;
    o.sectors = 1;
    for( int i = 0; ok && i < overlay->order_count; i++ )
    {
        int t = overlay->order[i];
        struct RSCache_ReferenceTable* rt =
            t < RSCACHE_DAT2_DISK_TABLE_CAPACITY ? RSCache_Dat2DiskReferenceTable(disk, t) : NULL;

        if( !rt )
        {
            dw_why(why, why_size, "idx%d is in the order and has no reference table", t);
            ok = 0;
            break;
        }
        /* An index with no groups still has its idx file. */
        o.idx[t].open = 1;
        for( int k = 0; ok && k < rt->id_count; k++ )
            ok = dw_put_from(&o, disk, t, rt->ids[k], why, why_size);
        if( ok )
            ok = dw_put_from(&o, disk, RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID, t, why, why_size);
    }
    /* Every index the generation has must be in its order, but the scripts
     * manifest's, which only a generation has (devstore.h). */
    for( int t = 0; ok && t < RSCACHE_DAT2_DISK_TABLE_CAPACITY; t++ )
    {
        if( t == DEVSTORE_SCRIPTS_MANIFEST_INDEX )
            continue;
        if( RSCache_Dat2DiskReferenceTable(disk, t) && !o.idx[t].open )
        {
            dw_why(why, why_size, "idx%d has a reference table and is not in the order", t);
            ok = 0;
        }
    }
    if( fclose(o.dat) != 0 )
        ok = 0;
    for( int t = 0; t < 256; t++ )
    {
        if( ok && o.idx[t].open )
        {
            snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", out_dir, t);
            if( !dw_write_file(path, o.idx[t].bytes, o.idx[t].size) )
            {
                dw_why(why, why_size, "cannot write %s", path);
                ok = 0;
            }
        }
        ToriMem_Free(ToriMem_ServerContent(), o.idx[t].bytes);
    }
    RSCache_Dat2DiskFree(disk);
    if( ok )
    {
        DIR* d = opendir(half_dir);
        struct dirent* entry;

        while( ok && d && (entry = readdir(d)) != NULL )
        {
            char from[1400];
            uint8_t* bytes;
            size_t size = 0;

            if( !dw_side_file_name(entry->d_name) )
                continue;
            snprintf(from, sizeof(from), "%s/%s", half_dir, entry->d_name);
            snprintf(path, sizeof(path), "%s/%s", out_dir, entry->d_name);
            bytes = dw_read_file(from, &size);
            ok = bytes && dw_write_file(path, bytes, size);
            ToriMem_Free(ToriMem_ServerContent(), bytes);
            if( !ok )
                dw_why(why, why_size, "the side file %s did not copy", from);
        }
        if( d )
            closedir(d);
    }
    return ok;
}

/* ---- taking a packed half ------------------------------------------------------ */

#include "archive.h"
#include "filelist.h"

/* Growable lists of the delta, sorted at the end. */
struct dw_lists
{
    struct DevStore_Delta* d;
    int cap_cg, cap_sg, cap_cr, cap_sr, cap_sc, cap_sq, cap_sp, cap_rs;
};

#define DW_PUSH(array, count, capacity)                                                      \
    do                                                                                       \
    {                                                                                        \
        if( (count) == (capacity) )                                                          \
        {                                                                                    \
            (capacity) = (capacity) ? (capacity) * 2 : 16;                                   \
            (array) = ToriMem_Realloc(ToriMem_ServerContent(), (array),                      \
                                      (size_t)(capacity) * sizeof(*(array)));               \
            assert(array);                                                                   \
        }                                                                                    \
    } while( 0 )

static void
dw_add_group(
    struct dw_lists* l,
    enum DevStore_Half half,
    int index,
    int group,
    char change)
{
    struct DevStore_Delta* d = l->d;

    if( half == DEVSTORE_HALF_CLIENT )
    {
        DW_PUSH(d->client_groups, d->client_group_count, l->cap_cg);
        d->client_groups[d->client_group_count++] = (struct DevStore_DeltaGroup){ index, group, change };
    }
    else
    {
        DW_PUSH(d->server_groups, d->server_group_count, l->cap_sg);
        d->server_groups[d->server_group_count++] = (struct DevStore_DeltaGroup){ index, group, change };
    }
}

static void
dw_add_restart(
    struct dw_lists* l,
    const char* sentence)
{
    struct DevStore_Delta* d = l->d;

    DW_PUSH(d->restart, d->restart_count, l->cap_rs);
    d->restart[d->restart_count++] = dw_strdup(sentence);
}

/* A group's files by id: `*ids` / `*bytes` / `*sizes`, `*count` of them. The
 * group's payload decompressed (no key) and split by its reference entry. 1,
 * or 0 when it does not read (then nothing is listed). */
static int
dw_group_files(
    struct RSCache_Dat2Disk* disk,
    int index,
    int group,
    int** ids,
    struct RSCache_FileList** files)
{
    struct RSCache_ReferenceTable* rt = RSCache_Dat2DiskReferenceTable(disk, index);
    struct RSCache_Dat2DiskArchive* a;
    int count;

    *ids = NULL;
    *files = NULL;
    if( !rt || !RSCache_ReferenceTableHasArchive(rt, group) )
        return 0;
    a = RSCache_Dat2DiskArchiveNewLoad(disk, index, group);
    if( !a )
        return 0;
    count = RSCache_ReferenceTableChildCount(rt, group);
    if( count < 1 )
    {
        RSCache_Dat2DiskArchiveFree(a);
        return 0;
    }
    *ids = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)count * sizeof(int));
    assert(*ids);
    for( int i = 0; i < count; i++ )
        (*ids)[i] = RSCache_ReferenceTableChildId(rt, group, i);
    *files = RSCache_FileListNewFromDecode(a->data, a->data_size, count);
    RSCache_Dat2DiskArchiveFree(a);
    if( !*files || (*files)->file_count != count )
    {
        if( *files )
            RSCache_FileListFree(*files);
        ToriMem_Free(ToriMem_ServerContent(), *ids);
        *ids = NULL;
        *files = NULL;
        return 0;
    }
    return 1;
}

/* The files of (index, group) that differ between `old_disk` and `new_disk`
 * (either may lack the group), each handed to `fn` with its change. */
static void
dw_file_diff(
    struct RSCache_Dat2Disk* old_disk,
    struct RSCache_Dat2Disk* new_disk,
    int index,
    int group,
    void (*fn)(struct dw_lists* l, int group, int file, char change, const char* body, int size),
    struct dw_lists* l)
{
    int* old_ids = NULL;
    int* new_ids = NULL;
    struct RSCache_FileList* old_files = NULL;
    struct RSCache_FileList* new_files = NULL;
    int i = 0;
    int j = 0;
    int on = 0;
    int nn = 0;

    if( dw_group_files(old_disk, index, group, &old_ids, &old_files) )
        on = old_files->file_count;
    if( dw_group_files(new_disk, index, group, &new_ids, &new_files) )
        nn = new_files->file_count;
    while( i < on || j < nn )
    {
        int oid = i < on ? old_ids[i] : INT_MAX;
        int nid = j < nn ? new_ids[j] : INT_MAX;

        if( oid == nid )
        {
            if( old_files->file_sizes[i] != new_files->file_sizes[j] ||
                memcmp(old_files->files[i], new_files->files[j], (size_t)new_files->file_sizes[j]) != 0 )
                fn(l, group, nid, DEVSTORE_CHANGED, new_files->files[j], new_files->file_sizes[j]);
            i++;
            j++;
        }
        else if( nid < oid )
        {
            fn(l, group, nid, DEVSTORE_ADDED, new_files->files[j], new_files->file_sizes[j]);
            j++;
        }
        else
        {
            fn(l, group, oid, DEVSTORE_REMOVED, old_files->files[i], old_files->file_sizes[i]);
            i++;
        }
    }
    ToriMem_Free(ToriMem_ServerContent(), old_ids);
    ToriMem_Free(ToriMem_ServerContent(), new_ids);
    if( old_files )
        RSCache_FileListFree(old_files);
    if( new_files )
        RSCache_FileListFree(new_files);
}

static void
dw_client_record(
    struct dw_lists* l,
    int group,
    int file,
    char change,
    const char* body,
    int size)
{
    struct DevStore_Delta* d = l->d;

    (void)body;
    (void)size;
    DW_PUSH(d->client_records, d->client_record_count, l->cap_cr);
    d->client_records[d->client_record_count++] = (struct DevStore_DeltaRecord){ group, file, change, NULL };
}

static void
dw_server_record(
    struct dw_lists* l,
    int group,
    int file,
    char change,
    const char* body,
    int size)
{
    struct DevStore_Delta* d = l->d;

    (void)body;
    (void)size;
    DW_PUSH(d->server_records, d->server_record_count, l->cap_sr);
    d->server_records[d->server_record_count++] = (struct DevStore_DeltaRecord){ group, file, change, NULL };
}

static void
dw_spawn_square(
    struct dw_lists* l,
    int group,
    int file,
    char change,
    const char* body,
    int size)
{
    struct DevStore_Delta* d = l->d;

    (void)group;
    (void)change;
    (void)body;
    (void)size;
    DW_PUSH(d->spawn_squares, d->spawn_square_count, l->cap_sp);
    d->spawn_squares[d->spawn_square_count++] = (struct DevStore_DeltaSquare){ file >> 8, file & 0xFF };
}

/* The script's name: the cstr its blob begins with (ssvm_script.h). */
static void
dw_script(
    struct dw_lists* l,
    struct RSCache_Dat2Disk* disk,
    int group,
    char change)
{
    struct DevStore_Delta* d = l->d;
    struct RSCache_Dat2DiskArchive* a = RSCache_Dat2DiskArchiveNewLoad(disk, 33, group);
    char* name;

    if( a && a->data_size > 0 && memchr(a->data, 0, (size_t)a->data_size) )
        name = dw_strdup(a->data);
    else
        name = dw_strdup("");
    RSCache_Dat2DiskArchiveFree(a);
    DW_PUSH(d->scripts, d->script_count, l->cap_sc);
    d->scripts[d->script_count++] = (struct DevStore_DeltaScript){ group, change, name };
}

/* Map squares by their groups' name hashes (m<x>_<z>, l<x>_<z>). */
static int32_t* g_square_hash; /* 2 x 65536: m then l, indexed by (x << 8) | z */

static int
dw_square_of(
    int32_t hash,
    int* x,
    int* z)
{
    if( !g_square_hash )
    {
        g_square_hash = ToriMem_Alloc(ToriMem_ServerContent(), 2u * 65536u * sizeof(int32_t));
        assert(g_square_hash);
        for( int k = 0; k < 2; k++ )
            for( int sx = 0; sx < 256; sx++ )
                for( int sz = 0; sz < 256; sz++ )
                {
                    char name[32];

                    snprintf(name, sizeof(name), "%c%d_%d", k ? 'l' : 'm', sx, sz);
                    g_square_hash[k * 65536 + (sx << 8) + sz] = RSCache_ArchiveNameHashDat2(name);
                }
    }
    for( int i = 0; i < 2 * 65536; i++ )
    {
        if( g_square_hash[i] == hash )
        {
            *x = (i & 0xFFFF) >> 8;
            *z = i & 0xFF;
            return 1;
        }
    }
    return 0;
}

static int32_t
dw_name_hash(const char* name)
{
    char copy[64];

    snprintf(copy, sizeof(copy), "%s", name);
    return RSCache_ArchiveNameHashDat2(copy);
}

/* What a changed group means, beside the group itself (devstore.h's delta). */
static void
dw_meaning(
    struct dw_lists* l,
    enum DevStore_Half half,
    struct RSCache_Dat2Disk* old_disk,
    struct RSCache_Dat2Disk* new_disk,
    int index,
    int group,
    char change)
{
    struct RSCache_ReferenceTable* rt = RSCache_Dat2DiskReferenceTable(change == DEVSTORE_REMOVED ? old_disk : new_disk, index);
    int named = rt && (rt->flags & RSCACHE_REFTABLE_FLAG_IDENTIFIERS);
    int32_t hash = named ? RSCache_ReferenceTableIdentifier(rt, group) : 0;

    if( half == DEVSTORE_HALF_CLIENT )
    {
        if( index == 2 )
            dw_file_diff(old_disk, new_disk, index, group, dw_client_record, l);
        else if( index == 5 )
        {
            int x = -1;
            int z = -1;

            /* A named maps index names its squares' m/l groups; an unnamed
             * one (the 243 cache) keeps each square in one region group
             * whose id is the square's (RSCache_MapSquareId: x << 8 | z). */
            if( named ? dw_square_of(hash, &x, &z)
                      : (rt && group >= 0 && group <= 0xFFFF && RSCache_ReferenceTableChildCount(rt, group) >= 2) )
            {
                if( !named )
                {
                    x = group >> 8;
                    z = group & 0xFF;
                }
                struct DevStore_Delta* d = l->d;

                DW_PUSH(d->squares, d->square_count, l->cap_sq);
                d->squares[d->square_count++] = (struct DevStore_DeltaSquare){ x, z };
            }
        }
        return;
    }
    if( index == 2 )
        dw_file_diff(old_disk, new_disk, index, group, dw_server_record, l);
    else if( index == 33 )
        dw_script(l, change == DEVSTORE_REMOVED ? old_disk : new_disk, group, change);
    else if( index == 34 && hash == dw_name_hash("spawn_squares") )
        dw_file_diff(old_disk, new_disk, index, group, dw_spawn_square, l);
    else if( index == 32 && named )
    {
        static const char* const live[] = { "stamp", "client_ids", "inputs", "scripts" };
        static const char* const boot[] = { "fields", "names", "engine_ids" };
        char sentence[160];
        int known = 0;

        for( size_t i = 0; i < sizeof(live) / sizeof(live[0]); i++ )
            known |= hash == dw_name_hash(live[i]);
        for( size_t i = 0; !known && i < sizeof(boot) / sizeof(boot[0]); i++ )
        {
            if( hash == dw_name_hash(boot[i]) )
            {
                snprintf(sentence, sizeof(sentence), "the server cache's `%s` changed: the world reads it at boot",
                         boot[i]);
                dw_add_restart(l, sentence);
                known = 1;
            }
        }
        if( !known )
        {
            snprintf(sentence, sizeof(sentence),
                     "a server-only name table changed (group %d of index 32): the world reads it at boot", group);
            dw_add_restart(l, sentence);
        }
    }
}

static int
dw_cmp_square(
    const void* a,
    const void* b)
{
    const struct DevStore_DeltaSquare* p = a;
    const struct DevStore_DeltaSquare* q = b;

    if( p->x != q->x )
        return p->x < q->x ? -1 : 1;
    return p->z < q->z ? -1 : p->z > q->z;
}

static int
dw_unique_squares(
    struct DevStore_DeltaSquare* s,
    int count)
{
    int n = 0;

    qsort(s, (size_t)count, sizeof(*s), dw_cmp_square);
    for( int i = 0; i < count; i++ )
        if( n == 0 || dw_cmp_square(&s[n - 1], &s[i]) != 0 )
            s[n++] = s[i];
    return n;
}

static int
dw_same_bytes(
    const uint8_t* a,
    int a_size,
    const uint8_t* b,
    int b_size)
{
    return a_size == b_size && memcmp(a, b, (size_t)a_size) == 0;
}

/* The writer's half becomes the packed cache in `cache_dir`: index by index,
 * only where its reference table differs from the half's current one, and
 * there only the groups whose entries (CRC, version) differ. */
static int
dw_take_half(
    struct DevStore_Writer* w,
    enum DevStore_Half half,
    const char* cache_dir,
    int partial,
    struct dw_lists* l,
    char* why,
    size_t why_size)
{
    struct dw_half* h = &w->half[half];
    struct RSCache_Dat2Disk* pair;
    struct RSCache_Dat2Disk* old_disk = NULL;
    uint8_t order[256];
    int order_count = 0;
    int ok = 1;

    if( partial && !DevStore_IsCacheDir(cache_dir) )
        return 1;
    pair = RSCache_Dat2DiskOpenPlainReadOnly(cache_dir);
    if( !pair )
    {
        dw_why(why, why_size, "%s does not open as a cache", cache_dir);
        return 0;
    }
    if( w->parent != DEVSTORE_GEN_NONE )
    {
        char dir[1200];

        DevStore_HalfDir(w->session, w->parent, half, dir, sizeof(dir));
        old_disk = RSCache_Dat2DiskOpenReadOnlyLazy(dir);
    }
    else if( h->ov.base_path[0] )
        old_disk = RSCache_Dat2DiskOpenReadOnlyLazy(h->ov.base_path);
    if( partial && !DevStore_IsCacheDir(cache_dir) )
    {
        /* A partial build that wrote no index: the half is the parent's. */
        RSCache_Dat2DiskFree(pair);
        RSCache_Dat2DiskFree(old_disk);
        return 1;
    }
    if( !dw_order_from_layout(cache_dir, order, &order_count) )
    {
        dw_why(why, why_size, "%s has no idx255", cache_dir);
        RSCache_Dat2DiskFree(pair);
        RSCache_Dat2DiskFree(old_disk);
        return 0;
    }
    /* A partial build's folder holds the indexes it wrote, in their order
     * among themselves: the half keeps the order it had. */
    if( !partial || h->ov.order_count == 0 )
    {
        DevStore_WriterSetOrder(w, half, order, order_count);
        h->ov.flags = dw_chain_last_next(cache_dir) ? RSCACHE_DAT2_OVERLAY_FLAG_LAST_NEXT : 0;
    }
    for( int t = 0; ok && t < RSCACHE_DAT2_DISK_TABLE_CAPACITY; t++ )
    {
        struct RSCache_ReferenceTable* rt = RSCache_Dat2DiskReferenceTable(pair, t);
        struct RSCache_ReferenceTable* bt = old_disk ? RSCache_Dat2DiskReferenceTable(old_disk, t) : NULL;
        uint8_t* new_raw = NULL;
        uint8_t* old_raw = NULL;
        int new_size = 0;
        int old_size = 0;
        int k = 0;
        int j = 0;
        char change = 0;

        if( !rt && !bt )
            continue;
        /* Not written by a partial build: the parent's, as it was. */
        if( partial && !rt )
            continue;
        /* The scripts manifest's index is no build's: the service publishes
         * it group by group (devstore_scripts.h), a pack never holds it. */
        if( t == DEVSTORE_SCRIPTS_MANIFEST_INDEX && !rt )
            continue;
        if( rt )
            pair->store.get(pair->store.user, RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID, t, &new_raw, &new_size);
        if( bt )
            old_disk->store.get(old_disk->store.user, RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID, t, &old_raw, &old_size);
        /* The same reference table: the same groups, by CRC and version. */
        if( rt && bt && new_raw && old_raw && dw_same_bytes(new_raw, new_size, old_raw, old_size) )
        {
            RSCACHE_FREE(new_raw);
            RSCACHE_FREE(old_raw);
            continue;
        }
        RSCACHE_FREE(old_raw);
        while( ok && ((rt && k < rt->id_count) || (bt && j < bt->id_count)) )
        {
            int pid = rt && k < rt->id_count ? rt->ids[k] : INT_MAX;
            int bid = bt && j < bt->id_count ? bt->ids[j] : INT_MAX;
            int id;

            change = 0;
            if( pid == bid && RSCache_ReferenceTableCrc(rt, pid) == RSCache_ReferenceTableCrc(bt, bid) &&
                RSCache_ReferenceTableVersion(rt, pid) == RSCache_ReferenceTableVersion(bt, bid) )
            {
                k++;
                j++;
                continue;
            }
            if( pid <= bid )
            {
                uint8_t* data = NULL;
                int size = 0;

                id = pid;
                if( pair->store.get(pair->store.user, t, pid, &data, &size) != 1 )
                {
                    dw_why(why, why_size, "%s: idx%d group %d does not read", cache_dir, t, pid);
                    ok = 0;
                    break;
                }
                ok = DevStore_WriterPut(w, half, t, (uint32_t)pid, data, (uint32_t)size, &change);
                RSCACHE_FREE(data);
                k++;
                if( bid == pid )
                    j++;
            }
            else
            {
                id = bid;
                ok = DevStore_WriterRemove(w, half, t, (uint32_t)bid, &change);
                j++;
            }
            if( ok && change )
            {
                dw_add_group(l, half, t, id, change);
                if( old_disk )
                    dw_meaning(l, half, old_disk, pair, t, id, change);
            }
        }
        if( ok && rt && new_raw )
            ok = DevStore_WriterPut(w, half, RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID, (uint32_t)t, new_raw,
                                    (uint32_t)new_size, &change);
        else if( ok && !rt )
            ok = DevStore_WriterRemove(w, half, RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID, (uint32_t)t, &change);
        RSCACHE_FREE(new_raw);
    }
    RSCache_Dat2DiskFree(pair);
    RSCache_Dat2DiskFree(old_disk);
    if( ok && !partial )
    {
        /* The side files are the pair's: the parent's that it lacks go. */
        for( int i = 0; i < h->side_count; i++ )
            h->sides[i].removed = 1;
        if( !dw_sides_from(w, half, cache_dir) )
        {
            dw_why(why, why_size, "the side files of %s do not read", cache_dir);
            ok = 0;
        }
    }
    else if( ok && !dw_sides_from(w, half, cache_dir) )
    {
        dw_why(why, why_size, "the side files of %s do not read", cache_dir);
        ok = 0;
    }
    if( !ok && why && !why[0] )
        dw_why(why, why_size, "%s did not go into the generation", cache_dir);
    return ok;
}

int
DevStore_WriterTakeHalf(
    struct DevStore_Writer* writer,
    enum DevStore_Half half,
    const char* cache_dir,
    int partial,
    struct DevStore_Delta* delta,
    char* why,
    size_t why_size)
{
    struct dw_lists l;
    int ok;

    assert(writer);
    assert(cache_dir);
    assert(delta);
    memset(&l, 0, sizeof(l));
    l.d = delta;
    /* Appending to what an earlier call listed: each list is full, so the
     * next push grows it. */
    l.cap_cg = delta->client_group_count;
    l.cap_sg = delta->server_group_count;
    l.cap_cr = delta->client_record_count;
    l.cap_sr = delta->server_record_count;
    l.cap_sc = delta->script_count;
    l.cap_sq = delta->square_count;
    l.cap_sp = delta->spawn_square_count;
    l.cap_rs = delta->restart_count;
    ok = dw_take_half(writer, half, cache_dir, partial, &l, why, why_size);
    delta->square_count = dw_unique_squares(delta->squares, delta->square_count);
    delta->spawn_square_count = dw_unique_squares(delta->spawn_squares, delta->spawn_square_count);
    return ok;
}

/* ---- the writer's view, as a cache ---------------------------------------------- */

struct dw_view
{
    struct DevStore_Writer* w;
    enum DevStore_Half half;
};

static int
dw_view_get(
    void* user,
    int table_id,
    int archive_id,
    uint8_t** data,
    int* size)
{
    struct dw_view* v = user;
    uint32_t n = 0;
    int rc;

    if( table_id < 0 || table_id > 255 || archive_id < 0 )
        return 0;
    rc = DevStore_WriterGet(v->w, v->half, table_id, (uint32_t)archive_id, data, &n);
    if( rc == 1 )
        *size = (int)n;
    return rc;
}

static int
dw_view_has_table(
    void* user,
    int table_id)
{
    struct dw_view* v = user;
    uint8_t* data = NULL;
    uint32_t n = 0;
    int rc;

    if( table_id == RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID )
        return 1;
    rc = DevStore_WriterGet(v->w, v->half, RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID, (uint32_t)table_id, &data, &n);
    RSCACHE_FREE(data);
    return rc == 1;
}

static void
dw_view_destroy(void* user)
{
    ToriMem_Free(ToriMem_ServerContent(), user);
}

struct RSCache_Dat2Disk*
DevStore_WriterView(
    struct DevStore_Writer* writer,
    enum DevStore_Half half)
{
    struct RSCache_Dat2Store store;
    struct dw_view* v = ToriMem_Calloc(ToriMem_ServerContent(), 1, sizeof(*v));

    assert(writer);
    assert(v);
    v->w = writer;
    v->half = half;
    memset(&store, 0, sizeof(store));
    store.user = v;
    store.get = dw_view_get;
    store.has_table = dw_view_has_table;
    store.destroy = dw_view_destroy;
    return RSCache_Dat2DiskNewFromStore("devstore writer", &store);
}

int
DevStore_WriterTakePair(
    struct DevStore_Writer* writer,
    const char* pair_dir,
    struct DevStore_Delta* delta,
    char* why,
    size_t why_size)
{
    struct dw_lists l;
    char dir[1400];

    assert(writer);
    assert(pair_dir);
    assert(delta);
    memset(&l, 0, sizeof(l));
    l.d = delta;
    for( int k = 0; k < 2; k++ )
    {
        snprintf(dir, sizeof(dir), "%s/%s", pair_dir, dw_half_name(k));
        if( !dw_take_half(writer, (enum DevStore_Half)k, dir, 0, &l, why, why_size) )
            return 0;
    }
    delta->square_count = dw_unique_squares(delta->squares, delta->square_count);
    delta->spawn_square_count = dw_unique_squares(delta->spawn_squares, delta->spawn_square_count);
    return 1;
}

int
DevStore_ImportPair(
    const char* session_dir,
    const char* pair_dir,
    const char* client_base,
    const char* server_base,
    uint32_t* out_generation,
    char* why,
    size_t why_size)
{
    struct DevStore_Writer* w;
    struct DevStore_Delta delta;
    uint32_t generation;
    uint32_t current;

    assert(session_dir);
    assert(pair_dir);
    assert(out_generation);
    *out_generation = DEVSTORE_GEN_NONE;
    current = DevStore_Current(session_dir);
    w = DevStore_WriterBegin(session_dir, current, client_base, server_base, why, why_size);
    if( !w )
        return 0;
    memset(&delta, 0, sizeof(delta));
    if( !DevStore_WriterTakePair(w, pair_dir, &delta, why, why_size) )
    {
        DevStore_DeltaFree(&delta);
        DevStore_WriterAbort(w);
        return 0;
    }
    generation = w->generation;
    if( !DevStore_WriterCommit(w, &delta, why, why_size) )
    {
        DevStore_DeltaFree(&delta);
        return 0;
    }
    DevStore_DeltaFree(&delta);
    *out_generation = generation;
    return 1;
}

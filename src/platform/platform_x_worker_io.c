/*
 * THE WORKER THREAD'S IO HARNESS, NATIVE (macOS, Linux, Windows, Android):
 * platform/platform_worker_io.h. The persisted dat2 cache directory,
 * read-only -- never the network, never a write. It runs on the worker thread
 * (platform_worker_pthread.c / _win32.c). Its game-thread counterpart is
 * platform_x_io.c.
 *
 * Its own handles, never the game thread's disk: a worker thread shares no
 * open file (a FILE's position and buffer are state) and no decoded table
 * with it. Unbuffered, so every read asks the file system: the game thread's
 * JS5 client appends groups to the same files, and a buffered reader could
 * answer from bytes read before the append.
 *
 * A REPLACED cache (new files at the same path) is read from when its reader is
 * made again: whoever changed the cache says so (CacheLibrary_Forget).
 */
#include "platform/platform_worker_io.h"
#include "mem/torirs_mem.h"
#include "platform/platform_map_keys.h"

#include <rscache.h>

#include "dat2disk.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

#define STORE_TABLES 256

struct ToriPlatform_WorkerIO
{
    char dir[512];
    /* Opened on the first read that needs each; a file that is not there
     * yet (a sparse cache the JS5 client has not filled) is asked again. */
    FILE* dat2;
    FILE* idx[STORE_TABLES];
};

#if defined(_WIN32)
/*
 * Windows: the file is opened through the Windows API so the sharing is
 * stated, not left to the C runtime -- read, write and delete shared, so the
 * game thread's JS5 client may keep appending to (and replacing) the cache
 * while this handle is open -- and the path is wide, with the \\?\ prefix
 * for an absolute one, so a cache deeper than MAX_PATH still opens. The
 * directory is UTF-8 when it decodes as UTF-8 (the manifest's), else the
 * ANSI code page. The handle becomes a FILE (rscache reads FILEs) with
 * buffering off, as elsewhere.
 */
static FILE*
store_open(
    char const* dir,
    char const* name)
{
    char path[640];
    wchar_t wide[700];
    wchar_t full[720];
    HANDLE handle;
    int fd;
    FILE* file;
    int n;

    snprintf(path, sizeof(path), "%s\\%s", dir, name);
    for( char* c = path; *c; c++ )
        if( *c == '/' )
            *c = '\\';
    n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, (int)(sizeof(wide) / sizeof(wide[0])));
    if( n <= 0 )
        n = MultiByteToWideChar(CP_ACP, 0, path, -1, wide, (int)(sizeof(wide) / sizeof(wide[0])));
    if( n <= 0 )
        return NULL;
    /* An absolute drive path ("C:\\...") takes the long-path prefix; a UNC or
     * relative one is used as it is (the prefix needs a full path). */
    if( wide[0] && wide[1] == L':' && wide[2] == L'\\' )
        _snwprintf(full, sizeof(full) / sizeof(full[0]), L"\\\\?\\%ls", wide);
    else
        _snwprintf(full, sizeof(full) / sizeof(full[0]), L"%ls", wide);
    full[sizeof(full) / sizeof(full[0]) - 1] = 0;
    handle = CreateFileW(
        full,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS,
        NULL);
    if( handle == INVALID_HANDLE_VALUE )
        return NULL;
    fd = _open_osfhandle((intptr_t)handle, _O_RDONLY | _O_BINARY);
    if( fd < 0 )
    {
        CloseHandle(handle);
        return NULL;
    }
    file = _fdopen(fd, "rb");
    if( !file )
    {
        _close(fd);
        return NULL;
    }
    setvbuf(file, NULL, _IONBF, 0);
    return file;
}
#else
static FILE*
store_open(
    char const* dir,
    char const* name)
{
    char path[640];
    FILE* file;

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    file = fopen(path, "rb");
    if( file )
        setvbuf(file, NULL, _IONBF, 0);
    return file;
}
#endif

static void
store_close_all(struct ToriPlatform_WorkerIO* store)
{
    if( store->dat2 )
        fclose(store->dat2);
    store->dat2 = NULL;
    for( int i = 0; i < STORE_TABLES; i++ )
    {
        if( store->idx[i] )
            fclose(store->idx[i]);
        store->idx[i] = NULL;
    }
}

/* The stored container (RSCACHE_MALLOC'd, the caller's) and its size, or
 * NULL: not stored (no idx record, an empty one, or a read the sector checks
 * refused). */
static char*
store_read_raw(
    struct ToriPlatform_WorkerIO* store,
    int table,
    int archive,
    int* size)
{
    struct RSCache_Dat2DiskIndexRecord record;
    struct RSCache_Dat2DiskArchive raw;

    assert(table >= 0);
    assert(table < STORE_TABLES);
    assert(archive >= 0);
    if( !store->dat2 )
        store->dat2 = store_open(store->dir, "main_file_cache.dat2");
    if( !store->idx[table] )
    {
        char name[64];

        snprintf(name, sizeof(name), "main_file_cache.idx%d", table);
        store->idx[table] = store_open(store->dir, name);
    }
    if( !store->dat2 || !store->idx[table] )
        return NULL;
    memset(&record, 0, sizeof(record));
    if( RSCache_Dat2DiskIndexFileReadRecord(store->idx[table], archive, &record) != 0 )
        return NULL;
    if( record.length <= 0 || record.sector <= 0 )
        return NULL;
    memset(&raw, 0, sizeof(raw));
    if( RSCache_Dat2DiskDat2FileReadArchive(store->dat2, table, archive, record.sector, record.length, &raw) != 0 )
        return NULL;
    *size = raw.data_size;
    return raw.data;
}

static struct ToriPlatform_WorkerIO*
store_new(char const* dir)
{
    struct ToriPlatform_WorkerIO* store = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*store));

    assert(store);
    snprintf(store->dir, sizeof(store->dir), "%s", dir);
    return store;
}

/* The load executor's transport (platform_worker_io_exec.c): the same handles
 * and the same read, answered inside the call. */
/* THE KEY REQUEST (platform/platform_map_keys.h): a square's persisted loc
 * key, natively the cache's `map_keys.bin` in its derived directory, which
 * the game thread replaces whole (rename): one version or the other, never a
 * torn one. The 16-byte record (RSCACHE_MALLOC'd, the executor frees it), or
 * NULL: not persisted. */
static char*
map_key_read_raw(
    char const* dir,
    int square,
    int* size)
{
    char path[1100];
    int32_t key[4];
    char* raw;

    *size = 0;
    if( !ToriPlatform_MapKeys_FilePath(dir, path, sizeof(path)) ||
        !ToriPlatform_MapKeys_FileRead(path, square, key) )
        return NULL;
    raw = RSCACHE_MALLOC(TORIPLATFORM_MAP_KEY_BYTES);
    assert(raw);
    ToriPlatform_MapKeys_Encode(key, (uint8_t*)raw);
    *size = TORIPLATFORM_MAP_KEY_BYTES;
    return raw;
}

void
ToriPlatform_WorkerIO_ReadRaw(
    struct ToriPlatform_WorkerIO** backing,
    char const* dir,
    struct ToriPlatform_WorkerIOExec* exec,
    uint32_t token,
    int table,
    int archive)
{
    int size = 0;
    char* raw;

    assert(backing);
    assert(dir);
    assert(exec);
    if( !*backing )
        *backing = store_new(dir);
    if( table == TORIPLATFORM_MAP_KEYS_TABLE )
        raw = map_key_read_raw(dir, archive, &size);
    else
        raw = store_read_raw(*backing, table, archive, &size);
    ToriPlatform_WorkerIOExec_Landed(exec, token, raw, raw ? size : 0);
}

void
ToriPlatform_WorkerIO_Free(struct ToriPlatform_WorkerIO* backing)
{
    if( !backing )
        return;
    store_close_all(backing);
    ToriMem_Free(ToriMem_Assets(), backing);
}

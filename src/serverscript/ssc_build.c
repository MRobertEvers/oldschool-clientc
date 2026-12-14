/*
 * The incremental script pack build. See ssc_build.h for the contract and
 * docs/serverpack.md for the design and the measurements behind it.
 */

#include "ssc_build.h"
#include "mem/torirs_mem.h"
#include "ssc_hash.h"
#include "ssvm_provider.h"
#include "ssvm_script.h"

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <utime.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <windows.h>
#define getcwd _getcwd
#else
#include <sys/file.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

/* ------------------------------------------------------------------ */
/* Platform                                                            */
/* ------------------------------------------------------------------ */

static double
now_seconds(void)
{
#ifdef _WIN32
    LARGE_INTEGER frequency;
    LARGE_INTEGER counter;

    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart / (double)frequency.QuadPart;
#else
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
#endif
}

/*
 * A file's mtime at full resolution, ns since 1970: st_mtim on POSIX, the
 * FILETIME (100 ns) on Windows, where stat()'s st_mtime is whole seconds. The
 * same rule as TorirsPackInputs_FileMtime: the manifest's mtimes meet the
 * server pack's in inputs.stat.
 */
#ifdef _WIN32
static int64_t
filetime_ns(const FILETIME* time)
{
    uint64_t ticks = ((uint64_t)time->dwHighDateTime << 32) | time->dwLowDateTime;

    return ((int64_t)ticks - 116444736000000000LL) * 100;
}
#endif

static int64_t
stat_mtime_ns(
    const char* path,
    const struct stat* info)
{
#if defined(__APPLE__)
    (void)path;
    return (int64_t)info->st_mtimespec.tv_sec * 1000000000 + info->st_mtimespec.tv_nsec;
#elif defined(_WIN32)
    WIN32_FILE_ATTRIBUTE_DATA data;

    if( GetFileAttributesExA(path, GetFileExInfoStandard, &data) )
        return filetime_ns(&data.ftLastWriteTime);
    return (int64_t)info->st_mtime * 1000000000;
#else
    (void)path;
    return (int64_t)info->st_mtim.tv_sec * 1000000000 + info->st_mtim.tv_nsec;
#endif
}

/* Now, as stat_mtime_ns states a time. */
static int64_t
wall_ns(void)
{
#ifdef _WIN32
    FILETIME now;

    GetSystemTimeAsFileTime(&now);
    return filetime_ns(&now);
#else
    struct timespec now;

    clock_gettime(CLOCK_REALTIME, &now);
    return (int64_t)now.tv_sec * 1000000000 + now.tv_nsec;
#endif
}

/*
 * The racy rule (git's racy-clean problem): a size and mtime are proof of
 * the same bytes only when the mtime is safely older than the moment they
 * were recorded. A file saved within one timestamp tick of the build reading
 * it (whole seconds on some file systems, 2 s on FAT/exFAT: the margin) can
 * change again without moving either -- an editor's "7 to 9, Submit, 9 to 7,
 * Submit". Such an mtime is written as -1 (git's "smudge"), which no file has,
 * so the next build reads the bytes. Every mtime is compared for inequality,
 * never "newer than". Not defended: different bytes of the same size with an
 * identical full-resolution mtime outside the window (--verify-content).
 */
#define SSC_RACY_NS 2000000000LL

static int64_t
racy_smudged(
    int64_t mtime,
    int64_t recorded)
{
    return mtime + SSC_RACY_NS >= recorded ? -1 : mtime;
}

/** Replace `to` with `from` in one step, so a reader never sees half a file. */
static int
replace_file(const char* from, const char* to)
{
#ifdef _WIN32
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
#else
    return rename(from, to);
#endif
}

/*
 * The output directory's lock. Held for the whole build, so two sessions
 * building one pack take turns instead of interleaving their writes, and a
 * server that takes it shared while it reads (torirs_server_scripts.c) never
 * loads a script.dat from one build with a script.idx from another.
 */
struct BuildLock
{
#ifdef _WIN32
    HANDLE handle;
#else
    int fd;
#endif
};

static int
lock_take(struct BuildLock* lock, const char* dir)
{
    char path[1100];

    snprintf(path, sizeof(path), "%s/.pack.lock", dir);
#ifdef _WIN32
    OVERLAPPED overlapped;

    lock->handle = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                               OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if( lock->handle == INVALID_HANDLE_VALUE )
        return 0;
    memset(&overlapped, 0, sizeof(overlapped));
    return LockFileEx(lock->handle, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &overlapped) ? 1 : 0;
#else
    lock->fd = open(path, O_RDWR | O_CREAT, 0644);
    if( lock->fd < 0 )
        return 0;
    while( flock(lock->fd, LOCK_EX) != 0 )
    {
        if( errno != EINTR )
            return 0;
    }
    return 1;
#endif
}

static void
lock_release(struct BuildLock* lock)
{
#ifdef _WIN32
    if( lock->handle != INVALID_HANDLE_VALUE )
        CloseHandle(lock->handle);
#else
    if( lock->fd >= 0 )
        close(lock->fd);
#endif
}

static char*
read_whole(const char* path, size_t* out_length)
{
    FILE* file = fopen(path, "rb");
    char* data;
    long size;

    *out_length = 0;
    if( !file )
        return NULL;
    if( fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0 )
    {
        fclose(file);
        return NULL;
    }
    data = (char*)ToriMem_Alloc(ToriMem_Compiler(), (size_t)size + 1);
    assert(data);
    if( size > 0 && fread(data, 1, (size_t)size, file) != (size_t)size )
    {
        ToriMem_Free(ToriMem_Compiler(), data);
        fclose(file);
        return NULL;
    }
    data[size] = '\0';
    fclose(file);
    *out_length = (size_t)size;
    return data;
}

/** The content hash of a file, or 0 with `*ok` cleared when it cannot be read. */
static uint64_t
hash_file(const char* path, int* ok)
{
    size_t length;
    char* data = read_whole(path, &length);
    uint64_t hash;

    *ok = data != NULL;
    if( !data )
        return 0;
    hash = ssc_hash_bytes(data, length, SSC_HASH_SEED);
    ToriMem_Free(ToriMem_Compiler(), data);
    return hash;
}

uint64_t
SSC_BuildExecutableHash(const char* argv0)
{
    char path[2048];
    int ok = 0;
    uint64_t hash;

    path[0] = '\0';
#if defined(__APPLE__)
    {
        uint32_t size = sizeof(path);

        if( _NSGetExecutablePath(path, &size) != 0 )
            path[0] = '\0';
    }
#elif defined(_WIN32)
    if( !GetModuleFileNameA(NULL, path, sizeof(path)) )
        path[0] = '\0';
#else
    {
        ssize_t length = readlink("/proc/self/exe", path, sizeof(path) - 1);

        path[length > 0 ? length : 0] = '\0';
    }
#endif
    if( !path[0] && argv0 )
        snprintf(path, sizeof(path), "%s", argv0);
    hash = hash_file(path, &ok);
    return ok ? hash : 0;
}

/* ------------------------------------------------------------------ */
/* Paths                                                               */
/* ------------------------------------------------------------------ */

/*
 * Absolute and lexically normal ("a/./b/../c" is "a/c"), so a manifest path
 * reads the same whichever spelling of the content root the build was given.
 * Lexical on purpose: realpath() on every input would cost more than the rest
 * of a no-op build, and the content tree is not reached through symlinks.
 */
static void
normal_path(const char* path, char* out, size_t capacity)
{
    char joined[4096];
    char* parts[512];
    int count = 0;
    size_t used = 0;
    char* cursor;

    if( path[0] == '/' || (path[0] && path[1] == ':') )
    {
        snprintf(joined, sizeof(joined), "%s", path);
    }
    else
    {
        char cwd[2048];

        if( !getcwd(cwd, sizeof(cwd)) )
            cwd[0] = '\0';
        snprintf(joined, sizeof(joined), "%s/%s", cwd, path);
    }
    for( char* c = joined; *c; c++ )
    {
        if( *c == '\\' )
            *c = '/';
    }
    cursor = joined;
    while( *cursor )
    {
        char* part;

        while( *cursor == '/' )
            cursor++;
        if( !*cursor )
            break;
        part = cursor;
        while( *cursor && *cursor != '/' )
            cursor++;
        if( *cursor )
            *cursor++ = '\0';
        if( strcmp(part, ".") == 0 )
            continue;
        if( strcmp(part, "..") == 0 )
        {
            if( count > 0 )
                count--;
            continue;
        }
        assert(count < (int)(sizeof(parts) / sizeof(parts[0])));
        parts[count++] = part;
    }
    out[0] = '\0';
    if( joined[0] != '/' && count == 0 )
        return;
    for( int i = 0; i < count && used < capacity; i++ )
    {
        int written = snprintf(out + used, capacity - used, "%s%s",
                               (i == 0 && parts[0][1] == ':') ? "" : "/", parts[i]);

        if( written < 0 )
            break;
        used += (size_t)written;
    }
}

/** `path` relative to the content root when it is under it, else absolute. */
static char*
manifest_path(const char* content_normal, const char* path)
{
    char normal[4096];
    size_t root_length = strlen(content_normal);

    normal_path(path, normal, sizeof(normal));
    if( root_length && strncmp(normal, content_normal, root_length) == 0 &&
        normal[root_length] == '/' )
        return ToriMem_Strdup(ToriMem_Compiler(), normal + root_length + 1);
    return ToriMem_Strdup(ToriMem_Compiler(), normal);
}

/* ------------------------------------------------------------------ */
/* Growable buffer, and the state file's encoding                      */
/* ------------------------------------------------------------------ */

struct Buf
{
    uint8_t* data;
    size_t length;
    size_t capacity;
};

static void
buf_reserve(struct Buf* buf, size_t extra)
{
    if( buf->length + extra <= buf->capacity )
        return;
    while( buf->length + extra > buf->capacity )
        buf->capacity = buf->capacity ? buf->capacity * 2 : 65536;
    buf->data = (uint8_t*)ToriMem_Realloc(ToriMem_Compiler(), buf->data, buf->capacity);
    assert(buf->data);
}

static void
buf_put(struct Buf* buf, const void* data, size_t length)
{
    buf_reserve(buf, length);
    if( length )
        memcpy(buf->data + buf->length, data, length);
    buf->length += length;
}

static void
buf_u8(struct Buf* buf, uint8_t value)
{
    buf_put(buf, &value, 1);
}

static void
buf_u32(struct Buf* buf, uint32_t value)
{
    buf_put(buf, &value, 4);
}

static void
buf_u64(struct Buf* buf, uint64_t value)
{
    buf_put(buf, &value, 8);
}

static void
buf_str(struct Buf* buf, const char* text)
{
    uint32_t length = text ? (uint32_t)strlen(text) : 0;

    buf_u32(buf, length);
    buf_put(buf, text ? text : "", length);
}

static void
buf_printf(struct Buf* buf, const char* fmt, ...)
{
    va_list args;
    int needed;

    va_start(args, fmt);
    needed = vsnprintf(NULL, 0, fmt, args);
    va_end(args);
    assert(needed >= 0);
    buf_reserve(buf, (size_t)needed + 1);
    va_start(args, fmt);
    vsnprintf((char*)buf->data + buf->length, (size_t)needed + 1, fmt, args);
    va_end(args);
    buf->length += (size_t)needed;
}

/** A reader that fails closed: any read past the end sets `bad` and yields 0. */
struct Reader
{
    const uint8_t* data;
    size_t length;
    size_t at;
    int bad;
};

static const void*
rd_take(struct Reader* reader, size_t length)
{
    const void* here;

    if( reader->bad || reader->length - reader->at < length )
    {
        reader->bad = 1;
        return NULL;
    }
    here = reader->data + reader->at;
    reader->at += length;
    return here;
}

static uint8_t
rd_u8(struct Reader* reader)
{
    const uint8_t* p = (const uint8_t*)rd_take(reader, 1);

    return p ? *p : 0;
}

static uint32_t
rd_u32(struct Reader* reader)
{
    uint32_t value = 0;
    const void* p = rd_take(reader, 4);

    if( p )
        memcpy(&value, p, 4);
    return value;
}

static uint64_t
rd_u64(struct Reader* reader)
{
    uint64_t value = 0;
    const void* p = rd_take(reader, 8);

    if( p )
        memcpy(&value, p, 8);
    return value;
}

static char*
rd_str(struct Reader* reader)
{
    uint32_t length = rd_u32(reader);
    const char* p = (const char*)rd_take(reader, length);
    char* text;

    if( !p )
        return ToriMem_Strdup(ToriMem_Compiler(), "");
    text = (char*)ToriMem_Alloc(ToriMem_Compiler(), (size_t)length + 1);
    assert(text);
    memcpy(text, p, length);
    text[length] = '\0';
    return text;
}

/* ------------------------------------------------------------------ */
/* Open-addressed index from a 64-bit key hash to an int               */
/* ------------------------------------------------------------------ */

typedef int (*MapEqual)(void* context, int32_t value, const void* key);

struct Map
{
    uint64_t* hashes;
    int32_t* values; /* -1 empty */
    uint32_t capacity;
    uint32_t used;
};

static void
map_init(struct Map* map)
{
    memset(map, 0, sizeof(*map));
}

static void
map_free(struct Map* map)
{
    ToriMem_Free(ToriMem_Compiler(), map->hashes);
    ToriMem_Free(ToriMem_Compiler(), map->values);
    memset(map, 0, sizeof(*map));
}

static uint32_t
map_slot(
    const struct Map* map,
    uint64_t hash,
    const void* key,
    MapEqual equal,
    void* context)
{
    uint32_t mask = map->capacity - 1;
    uint32_t slot = (uint32_t)hash & mask;

    for( ;; )
    {
        if( map->values[slot] < 0 ||
            (map->hashes[slot] == hash && equal(context, map->values[slot], key)) )
            return slot;
        slot = (slot + 1) & mask;
    }
}

static int32_t
map_find(
    const struct Map* map,
    uint64_t hash,
    const void* key,
    MapEqual equal,
    void* context)
{
    if( !map->capacity )
        return -1;
    return map->values[map_slot(map, hash, key, equal, context)];
}

static void map_grow(struct Map* map);

/** Insert `value` under `key`; an existing entry keeps its value. */
static int32_t
map_insert(
    struct Map* map,
    uint64_t hash,
    const void* key,
    int32_t value,
    MapEqual equal,
    void* context)
{
    uint32_t slot;

    if( (map->used + 1) * 2 > map->capacity )
        map_grow(map);
    slot = map_slot(map, hash, key, equal, context);
    if( map->values[slot] >= 0 )
        return map->values[slot];
    map->hashes[slot] = hash;
    map->values[slot] = value;
    map->used++;
    return value;
}

static void
map_grow(struct Map* map)
{
    uint32_t old_capacity = map->capacity;
    uint64_t* old_hashes = map->hashes;
    int32_t* old_values = map->values;

    map->capacity = old_capacity ? old_capacity * 2 : 1024;
    map->hashes = (uint64_t*)ToriMem_Calloc(ToriMem_Compiler(), map->capacity, sizeof(uint64_t));
    map->values = (int32_t*)ToriMem_Alloc(ToriMem_Compiler(), map->capacity * sizeof(int32_t));
    assert(map->hashes);
    assert(map->values);
    memset(map->values, -1, map->capacity * sizeof(int32_t));
    for( uint32_t i = 0; i < old_capacity; i++ )
    {
        uint32_t slot;

        if( old_values[i] < 0 )
            continue;
        /* Keys are unique already, so a rehash only needs a free slot. */
        slot = (uint32_t)old_hashes[i] & (map->capacity - 1);
        while( map->values[slot] >= 0 )
            slot = (slot + 1) & (map->capacity - 1);
        map->hashes[slot] = old_hashes[i];
        map->values[slot] = old_values[i];
    }
    ToriMem_Free(ToriMem_Compiler(), old_hashes);
    ToriMem_Free(ToriMem_Compiler(), old_values);
}

/* ------------------------------------------------------------------ */
/* The build's records                                                 */
/* ------------------------------------------------------------------ */

enum
{
    STATE_MAGIC_0 = 0x54534353u, /* "SCST" */
    /* 2: each script carries its local names (script.dbg). 3: a unit has no
     * seam flag (a format-2 state is read, its byte skipped, and its ids
     * kept). */
    STATE_FORMAT = 2,
    STATE_FORMAT_SEAMLESS = 3,
};

/** One recorded question and the digest of its answer. */
struct Query
{
    uint8_t op;
    int32_t arg;
    char* name;
    uint64_t digest;      /* the answer when it was recorded */
    uint64_t now;         /* the answer in this build's tables */
    int evaluated;        /* `now` is filled in */
    int changed;          /* now != digest */
    int32_t stamp;        /* the last unit that recorded it, for per-unit dedup */
    int referenced;       /* some current unit depends on it (kept on save) */
};

struct UnitScript
{
    int32_t id;
    uint64_t hash;
    uint32_t rev;
    uint32_t length;
    uint8_t* blob; /* NULL when the slot compiled to nothing */
    /* Its locals' names as one script.dbg line's text (after the id), or
     * NULL when it has no locals. */
    uint32_t names_length;
    char* names;
};

enum UnitStatus
{
    UNIT_UNCHANGED = 0, /* same size and mtime */
    UNIT_TOUCHED,       /* mtime moved, content hash did not */
    UNIT_EDITED,
    UNIT_NEW,
};

struct Unit
{
    char* path; /* as the compiler is handed it, and as it embeds it */
    char* rel;  /* the manifest's spelling */
    int64_t size;
    int64_t mtime;
    uint64_t hash;
    uint32_t rev;

    struct SSC_Decl* decls;
    int decl_count;
    int32_t* ids; /* per decl: the id */

    uint32_t* queries;
    int query_count;
    int query_capacity;

    struct UnitScript* scripts;
    int script_count;

    struct Buf warnings; /* lines, each prefixed '0' or '1' (ambiguous) */
    int ambiguous;

    /* This build only. */
    enum UnitStatus status;
    int dirty;
    int compiled;
    int64_t previous_size;
    int32_t why_query; /* the first recorded answer that moved, or -1 */
    int changed_answers;
};

struct Input
{
    char* path; /* as opened */
    char* rel;
    int is_dir;
    int64_t size;
    int64_t mtime;
    uint64_t hash;
};

struct State
{
    int loaded;
    int units_valid; /* same config: units may be reused */
    uint64_t config_key;
    uint32_t generation;

    char** id_names; /* id -> name ever given it ("" = never) */
    int id_count;

    struct Query* queries;
    int query_count;
    int query_capacity;

    struct Input* inputs;
    int input_count;

    struct Unit* units;
    int unit_count;

    int64_t dat_size;
    uint64_t dat_hash;
    int64_t idx_size;
    uint64_t idx_hash;
};

struct Build
{
    const struct SSC_BuildOptions* options;
    char content_normal[4096];
    struct State previous;
    /* What the previous build wrote as blobs/<id>: the hash of each id's
     * bytes (previous_blob_known[id] set), and whether its blobs.stat may be
     * asked (SSC_BlobsWrite's `trust`; not under --verify-content). */
    uint64_t* previous_blob_hash;
    uint8_t* previous_blob_known;
    int previous_blob_count;
    int previous_blobs_trusted;
    /* When this build began, before it looked at any file: the racy rule's
     * moment (racy_smudged). */
    int64_t start_ns;

    /* The current tree. */
    struct Unit* units;
    int unit_count;
    int unit_capacity;
    struct Map unit_by_path; /* over previous.units */

    /* Ids. */
    char** id_names;
    int id_count;
    int id_capacity;
    struct Map id_by_name;
    int ids_new;

    /* Queries: previous ones first, then those first recorded this build. */
    struct Query* queries;
    int query_count;
    int query_capacity;
    struct Map query_by_key;

    /* Symbol inputs seen while loading. */
    struct Input* inputs;
    int input_count;
    int input_capacity;

    /* The folders the source walk listed (the --unchanged-stamp's D lines:
     * a new script in one is a new unit). */
    char** walked;
    int walked_count;
    int walked_capacity;
    struct Map input_by_path;
    struct Map previous_input_by_path;

    /* SSC_DirEntryIsDir's answer per entry path, for this build. An editor
     * lane's content is one symlink per file (d_type DT_LNK, so each answer
     * is a stat through the link), and the source walk and the inputs check
     * type the same ~56,000 entries under server/scripts: once each, not
     * twice. */
    struct EntryKind* entry_kinds;
    int entry_kind_count;
    int entry_kind_capacity;
    struct Map entry_kind_by_path;

    struct SSC_Symbols symbols;
    int symbols_loaded;
    struct SSC_Compiler* compiler;
    int32_t current_unit;

    FILE* log;
    struct Buf log_text;
};

static void
logf_(struct Build* build, int to_stdout, const char* fmt, ...)
{
    va_list args;
    char line[4096];

    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    buf_put(&build->log_text, line, strlen(line));
    if( to_stdout )
        fputs(line, stdout);
}

struct EntryKind
{
    char* path;
    int is_dir; /* SSC_DirEntryIsDir: 1, 0, or -1 when the stat failed */
};

/* --- map adaptors --- */

static int
unit_path_equal(void* context, int32_t value, const void* key)
{
    const struct State* state = (const struct State*)context;

    return strcmp(state->units[value].path, (const char*)key) == 0;
}

static int
id_name_equal(void* context, int32_t value, const void* key)
{
    const struct Build* build = (const struct Build*)context;

    return strcmp(build->id_names[value], (const char*)key) == 0;
}

struct QueryKey
{
    int op;
    int32_t arg;
    const char* name;
};

static uint64_t
query_key_hash(int op, int32_t arg, const char* name)
{
    return ssc_hash_str(ssc_hash_u64(ssc_hash_u64(SSC_HASH_SEED, (uint64_t)op), (uint64_t)(uint32_t)arg),
                        name);
}

static int
query_equal(void* context, int32_t value, const void* key)
{
    const struct Build* build = (const struct Build*)context;
    const struct QueryKey* k = (const struct QueryKey*)key;
    const struct Query* q = &build->queries[value];

    return q->op == k->op && q->arg == k->arg && strcmp(q->name, k->name) == 0;
}

static int
previous_input_equal(void* context, int32_t value, const void* key)
{
    const struct Build* build = (const struct Build*)context;

    return strcmp(build->previous.inputs[value].path, (const char*)key) == 0;
}

static int
input_path_equal(void* context, int32_t value, const void* key)
{
    const struct Build* build = (const struct Build*)context;

    return strcmp(build->inputs[value].path, (const char*)key) == 0;
}

static int
entry_kind_path_equal(void* context, int32_t value, const void* key)
{
    const struct Build* build = (const struct Build*)context;

    return strcmp(build->entry_kinds[value].path, (const char*)key) == 0;
}

static int build_entry_is_dir(struct Build* build, const struct dirent* entry, const char* path);

/** The symbol loaders' SSC_EntryIsDirAsker: the build's own answers. */
static int
symbols_entry_is_dir(void* context, const struct dirent* entry, const char* path)
{
    return build_entry_is_dir((struct Build*)context, entry, path);
}

/** SSC_DirEntryIsDir, asked once per path in a build (struct Build). */
static int
build_entry_is_dir(
    struct Build* build,
    const struct dirent* entry,
    const char* path)
{
    uint64_t hash;
    int32_t found;
    int is_dir;

#ifdef DT_DIR
    if( entry->d_type == DT_DIR )
        return 1;
    if( entry->d_type == DT_REG )
        return 0;
#endif
    hash = ssc_hash_str(SSC_HASH_SEED, path);
    found = map_find(&build->entry_kind_by_path, hash, path, entry_kind_path_equal, build);
    if( found >= 0 )
        return build->entry_kinds[found].is_dir;
    is_dir = SSC_DirEntryIsDir(entry, path);
    if( build->entry_kind_count == build->entry_kind_capacity )
    {
        build->entry_kind_capacity = build->entry_kind_capacity ? build->entry_kind_capacity * 2 : 1024;
        build->entry_kinds = (struct EntryKind*)ToriMem_Realloc(
            ToriMem_Compiler(),
            build->entry_kinds,
            (size_t)build->entry_kind_capacity * sizeof(struct EntryKind));
        assert(build->entry_kinds);
    }
    build->entry_kinds[build->entry_kind_count].path = ToriMem_Strdup(ToriMem_Compiler(), path);
    assert(build->entry_kinds[build->entry_kind_count].path);
    build->entry_kinds[build->entry_kind_count].is_dir = is_dir;
    map_insert(&build->entry_kind_by_path, hash, build->entry_kinds[build->entry_kind_count].path,
               build->entry_kind_count, entry_kind_path_equal, build);
    build->entry_kind_count++;
    return is_dir;
}

/* ------------------------------------------------------------------ */
/* Units                                                               */
/* ------------------------------------------------------------------ */

static void
unit_free(struct Unit* unit)
{
    ToriMem_Free(ToriMem_Compiler(), unit->path);
    ToriMem_Free(ToriMem_Compiler(), unit->rel);
    ToriMem_Free(ToriMem_Compiler(), unit->decls);
    ToriMem_Free(ToriMem_Compiler(), unit->ids);
    ToriMem_Free(ToriMem_Compiler(), unit->queries);
    for( int i = 0; i < unit->script_count; i++ )
    {
        ToriMem_Free(ToriMem_Compiler(), unit->scripts[i].blob);
        ToriMem_Free(ToriMem_Compiler(), unit->scripts[i].names);
    }
    ToriMem_Free(ToriMem_Compiler(), unit->scripts);
    ToriMem_Free(ToriMem_Compiler(), unit->warnings.data);
    memset(unit, 0, sizeof(*unit));
}

/** Clear what a unit compiled to, before it compiles again. */
static void
unit_clear_output(struct Unit* unit)
{
    ToriMem_Free(ToriMem_Compiler(), unit->queries);
    unit->queries = NULL;
    unit->query_count = 0;
    unit->query_capacity = 0;
    for( int i = 0; i < unit->script_count; i++ )
    {
        ToriMem_Free(ToriMem_Compiler(), unit->scripts[i].blob);
        ToriMem_Free(ToriMem_Compiler(), unit->scripts[i].names);
    }
    ToriMem_Free(ToriMem_Compiler(), unit->scripts);
    unit->scripts = NULL;
    unit->script_count = 0;
    ToriMem_Free(ToriMem_Compiler(), unit->warnings.data);
    memset(&unit->warnings, 0, sizeof(unit->warnings));
    unit->ambiguous = 0;
}

/** Take the reusable half of `from` (a previous build's record of the same file). */
static void
unit_adopt(struct Unit* unit, struct Unit* from)
{
    unit->rev = from->rev;
    unit->decls = from->decls;
    unit->decl_count = from->decl_count;
    unit->queries = from->queries;
    unit->query_count = from->query_count;
    unit->query_capacity = from->query_count;
    unit->scripts = from->scripts;
    unit->script_count = from->script_count;
    unit->warnings = from->warnings;
    unit->ambiguous = from->ambiguous;
    from->decls = NULL;
    from->decl_count = 0;
    from->queries = NULL;
    from->query_count = 0;
    from->scripts = NULL;
    from->script_count = 0;
    memset(&from->warnings, 0, sizeof(from->warnings));
}

/* ------------------------------------------------------------------ */
/* State file                                                          */
/* ------------------------------------------------------------------ */

static void
state_free(struct State* state)
{
    for( int i = 0; i < state->id_count; i++ )
        ToriMem_Free(ToriMem_Compiler(), state->id_names[i]);
    ToriMem_Free(ToriMem_Compiler(), state->id_names);
    for( int i = 0; i < state->query_count; i++ )
        ToriMem_Free(ToriMem_Compiler(), state->queries[i].name);
    ToriMem_Free(ToriMem_Compiler(), state->queries);
    for( int i = 0; i < state->input_count; i++ )
    {
        ToriMem_Free(ToriMem_Compiler(), state->inputs[i].path);
        ToriMem_Free(ToriMem_Compiler(), state->inputs[i].rel);
    }
    ToriMem_Free(ToriMem_Compiler(), state->inputs);
    for( int i = 0; i < state->unit_count; i++ )
        unit_free(&state->units[i]);
    ToriMem_Free(ToriMem_Compiler(), state->units);
    memset(state, 0, sizeof(*state));
}

/*
 * --unchanged-stamp (tools/unchanged_stamp.py's format, read back in C by
 * torirspack submit, TorirsPack_StampUnchanged): a head line with the
 * build's start and its arguments, then `F <size> <mtime ns> <path>` per file
 * it read (each unit's source, each input; -1 for one that is not there) and
 * `D <hash> <path>` per folder input, the hash of its sorted names as the
 * python twin spells it. A Submit whose stamp holds compiles nothing.
 */
static void
stamp_dir_hash(
    const char* path,
    char* out,
    size_t out_size)
{
    char** names = NULL;
    int count = 0;
    int capacity = 0;
    unsigned long long h = 1469598103934665603ULL;
    DIR* dir = opendir(path);
    struct dirent* entry;

    if( !dir )
    {
        snprintf(out, out_size, "-");
        return;
    }
    while( (entry = readdir(dir)) != NULL )
    {
        if( strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 )
            continue;
        if( count == capacity )
        {
            capacity = capacity ? capacity * 2 : 64;
            names = (char**)realloc(names, (size_t)capacity * sizeof(*names));
            assert(names);
        }
        names[count] = strdup(entry->d_name);
        assert(names[count]);
        count++;
    }
    closedir(dir);
    for( int i = 1; i < count; i++ )
    {
        /* Insertion sort by strcmp: a folder of symbol tables is small. */
        char* name = names[i];
        int j = i - 1;
        while( j >= 0 && strcmp(names[j], name) > 0 )
        {
            names[j + 1] = names[j];
            j--;
        }
        names[j + 1] = name;
    }
    for( int i = 0; i < count; i++ )
    {
        if( i > 0 )
            h = (h ^ 0u) * 1099511628211ULL;
        for( const unsigned char* p = (const unsigned char*)names[i]; *p; p++ )
            h = (h ^ *p) * 1099511628211ULL;
        free(names[i]);
    }
    free(names);
    snprintf(out, out_size, "%016llx", h);
}

static void
stamp_file_line(
    FILE* f,
    const char* path)
{
    struct stat info;

    if( stat(path, &info) != 0 )
        fprintf(f, "F -1 0 %s\n", path);
    else
        fprintf(f, "F %lld %lld %s\n", (long long)info.st_size, (long long)stat_mtime_ns(path, &info),
                path);
}

static void
unchanged_stamp_write(
    struct Build* build,
    const struct SSC_BuildOptions* options)
{
    char fresh[1100];
    FILE* f;
    int ok;

    snprintf(fresh, sizeof(fresh), "%s.new", options->unchanged_stamp);
    f = fopen(fresh, "wb");
    if( !f )
        return;
    fprintf(f, "pack-revconfig-stamp 1 %lld ", (long long)build->start_ns);
    for( int i = 0; i < options->stamp_argc; i++ )
        fprintf(f, "%s%s", i ? "\x1f" : "", options->stamp_argv[i]);
    fprintf(f, "\n");
    for( int u = 0; u < build->unit_count; u++ )
        stamp_file_line(f, build->units[u].path);
    for( int i = 0; i < build->input_count; i++ )
    {
        const struct Input* input = &build->inputs[i];

        if( input->is_dir )
        {
            char hash[32];

            stamp_dir_hash(input->path, hash, sizeof(hash));
            fprintf(f, "D %s %s\n", hash, input->path);
        }
        else
            stamp_file_line(f, input->path);
    }
    for( int i = 0; i < build->walked_count; i++ )
    {
        char hash[32];

        stamp_dir_hash(build->walked[i], hash, sizeof(hash));
        fprintf(f, "D %s %s\n", hash, build->walked[i]);
    }
    ok = fclose(f) == 0;
    remove(options->unchanged_stamp);
    if( !ok || rename(fresh, options->unchanged_stamp) != 0 )
        remove(fresh);
}

/*
 * Read `<out>/ssc.state`. Returns a short reason when it could not be used,
 * NULL when it was read. The id table is read even when the configuration
 * changed — ids outlive a compiler upgrade — and the units only when it did not:
 * their declarations are this binary's struct layout.
 */
static const char*
state_read(struct State* state, const char* path, uint64_t config_key)
{
    size_t length;
    char* data = read_whole(path, &length);
    struct Reader reader;
    uint32_t count;
    uint32_t format = 0;

    memset(state, 0, sizeof(*state));
    if( !data )
        return "no state file (first build into this directory)";
    memset(&reader, 0, sizeof(reader));
    reader.data = (const uint8_t*)data;
    reader.length = length;
    if( rd_u32(&reader) != STATE_MAGIC_0 ||
        ((format = rd_u32(&reader)) != STATE_FORMAT && format != STATE_FORMAT_SEAMLESS) )
    {
        ToriMem_Free(ToriMem_Compiler(), data);
        return "state file is from another format; numbering afresh";
    }
    state->config_key = rd_u64(&reader);
    state->generation = rd_u32(&reader);

    count = rd_u32(&reader);
    if( count > SSC_MAX_SCRIPTS )
        reader.bad = 1;
    state->id_names = (char**)ToriMem_Calloc(ToriMem_Compiler(), count ? count : 1, sizeof(char*));
    assert(state->id_names);
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
        state->id_names[state->id_count++] = rd_str(&reader);
    if( reader.bad )
    {
        ToriMem_Free(ToriMem_Compiler(), data);
        state_free(state);
        return "state file is truncated; numbering afresh";
    }
    state->loaded = 1;
    if( state->config_key != config_key )
    {
        ToriMem_Free(ToriMem_Compiler(), data);
        return "the compiler or the build configuration changed; every unit recompiles";
    }

    count = rd_u32(&reader);
    state->queries =
        (struct Query*)ToriMem_Calloc(ToriMem_Compiler(), count ? count : 1, sizeof(struct Query));
    assert(state->queries);
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        struct Query* q = &state->queries[state->query_count++];

        q->op = rd_u8(&reader);
        q->arg = (int32_t)rd_u32(&reader);
        q->name = rd_str(&reader);
        q->digest = rd_u64(&reader);
    }
    state->query_capacity = state->query_count;

    count = rd_u32(&reader);
    state->inputs =
        (struct Input*)ToriMem_Calloc(ToriMem_Compiler(), count ? count : 1, sizeof(struct Input));
    assert(state->inputs);
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        struct Input* input = &state->inputs[state->input_count++];

        input->is_dir = rd_u8(&reader);
        input->size = (int64_t)rd_u64(&reader);
        input->mtime = (int64_t)rd_u64(&reader);
        input->hash = rd_u64(&reader);
        input->path = rd_str(&reader);
        input->rel = rd_str(&reader);
    }

    count = rd_u32(&reader);
    state->units =
        (struct Unit*)ToriMem_Calloc(ToriMem_Compiler(), count ? count : 1, sizeof(struct Unit));
    assert(state->units);
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        struct Unit* unit = &state->units[state->unit_count++];
        uint32_t n;

        unit->path = rd_str(&reader);
        unit->rel = rd_str(&reader);
        if( format == STATE_FORMAT )
            (void)rd_u8(&reader); /* the retired seam flag, always 0 */
        unit->size = (int64_t)rd_u64(&reader);
        unit->mtime = (int64_t)rd_u64(&reader);
        unit->hash = rd_u64(&reader);
        unit->rev = rd_u32(&reader);

        n = rd_u32(&reader);
        if( n > SSC_MAX_SCRIPTS )
        {
            reader.bad = 1;
            break;
        }
        unit->decls = (struct SSC_Decl*)ToriMem_Calloc(
            ToriMem_Compiler(), n ? n : 1, sizeof(struct SSC_Decl));
        unit->ids = (int32_t*)ToriMem_Calloc(ToriMem_Compiler(), n ? n : 1, sizeof(int32_t));
        assert(unit->decls);
        assert(unit->ids);
        unit->decl_count = (int)n;
        {
            const void* p = rd_take(&reader, n * sizeof(struct SSC_Decl));

            if( p )
                memcpy(unit->decls, p, n * sizeof(struct SSC_Decl));
        }
        for( uint32_t d = 0; d < n; d++ )
            unit->ids[d] = (int32_t)rd_u32(&reader);

        n = rd_u32(&reader);
        if( n > (uint32_t)state->query_count )
        {
            reader.bad = 1;
            break;
        }
        unit->queries =
            (uint32_t*)ToriMem_Alloc(ToriMem_Compiler(), (n ? n : 1) * sizeof(uint32_t));
        assert(unit->queries);
        unit->query_count = (int)n;
        unit->query_capacity = (int)n;
        for( uint32_t q = 0; q < n; q++ )
        {
            unit->queries[q] = rd_u32(&reader);
            if( unit->queries[q] >= (uint32_t)state->query_count )
                reader.bad = 1;
        }

        n = rd_u32(&reader);
        if( n > SSC_MAX_SCRIPTS )
        {
            reader.bad = 1;
            break;
        }
        unit->scripts = (struct UnitScript*)ToriMem_Calloc(
            ToriMem_Compiler(), n ? n : 1, sizeof(struct UnitScript));
        assert(unit->scripts);
        unit->script_count = (int)n;
        for( uint32_t s = 0; s < n && !reader.bad; s++ )
        {
            struct UnitScript* script = &unit->scripts[s];
            const void* p;

            script->id = (int32_t)rd_u32(&reader);
            script->hash = rd_u64(&reader);
            script->rev = rd_u32(&reader);
            script->length = rd_u32(&reader);
            p = rd_take(&reader, script->length);
            if( p && script->length )
            {
                script->blob = (uint8_t*)ToriMem_Alloc(ToriMem_Compiler(), script->length);
                assert(script->blob);
                memcpy(script->blob, p, script->length);
            }
            script->names_length = rd_u32(&reader);
            p = rd_take(&reader, script->names_length);
            if( p && script->names_length )
            {
                script->names = (char*)ToriMem_Alloc(ToriMem_Compiler(), script->names_length + 1);
                assert(script->names);
                memcpy(script->names, p, script->names_length);
                script->names[script->names_length] = '\0';
            }
        }
        unit->ambiguous = (int)rd_u32(&reader);
        n = rd_u32(&reader);
        {
            const void* p = rd_take(&reader, n);

            if( p && n )
                buf_put(&unit->warnings, p, n);
        }
    }
    state->dat_size = (int64_t)rd_u64(&reader);
    state->dat_hash = rd_u64(&reader);
    state->idx_size = (int64_t)rd_u64(&reader);
    state->idx_hash = rd_u64(&reader);
    ToriMem_Free(ToriMem_Compiler(), data);
    if( reader.bad )
    {
        /* The ids are intact (read above); only the reuse is lost. */
        for( int i = 0; i < state->unit_count; i++ )
            unit_free(&state->units[i]);
        state->unit_count = 0;
        return "state file is damaged past the id table; every unit recompiles";
    }
    state->units_valid = 1;
    return NULL;
}

static int
state_write(struct Build* build, const char* path, uint32_t generation, int64_t dat_size,
            uint64_t dat_hash, int64_t idx_size, uint64_t idx_hash)
{
    struct Buf buf;
    char temporary[1200];
    uint32_t* remap;
    uint32_t kept = 0;
    FILE* file;
    int ok;

    memset(&buf, 0, sizeof(buf));
    buf_u32(&buf, STATE_MAGIC_0);
    buf_u32(&buf, STATE_FORMAT_SEAMLESS);
    buf_u64(&buf, build->options->config_key);
    buf_u32(&buf, generation);

    buf_u32(&buf, (uint32_t)build->id_count);
    for( int i = 0; i < build->id_count; i++ )
        buf_str(&buf, build->id_names[i] ? build->id_names[i] : "");

    /* Only the queries some current unit still depends on. */
    remap = (uint32_t*)ToriMem_Alloc(
        ToriMem_Compiler(), ((size_t)build->query_count + 1) * sizeof(uint32_t));
    assert(remap);
    for( int i = 0; i < build->query_count; i++ )
        build->queries[i].referenced = 0;
    for( int u = 0; u < build->unit_count; u++ )
    {
        for( int q = 0; q < build->units[u].query_count; q++ )
            build->queries[build->units[u].queries[q]].referenced = 1;
    }
    for( int i = 0; i < build->query_count; i++ )
        remap[i] = build->queries[i].referenced ? kept++ : UINT32_MAX;
    buf_u32(&buf, kept);
    for( int i = 0; i < build->query_count; i++ )
    {
        const struct Query* q = &build->queries[i];

        if( !q->referenced )
            continue;
        assert(q->evaluated);
        buf_u8(&buf, q->op);
        buf_u32(&buf, (uint32_t)q->arg);
        buf_str(&buf, q->name);
        buf_u64(&buf, q->now);
    }

    buf_u32(&buf, (uint32_t)build->input_count);
    for( int i = 0; i < build->input_count; i++ )
    {
        const struct Input* input = &build->inputs[i];

        buf_u8(&buf, (uint8_t)input->is_dir);
        buf_u64(&buf, (uint64_t)input->size);
        buf_u64(&buf, (uint64_t)racy_smudged(input->mtime, build->start_ns));
        buf_u64(&buf, input->hash);
        buf_str(&buf, input->path);
        buf_str(&buf, input->rel);
    }

    buf_u32(&buf, (uint32_t)build->unit_count);
    for( int u = 0; u < build->unit_count; u++ )
    {
        const struct Unit* unit = &build->units[u];

        buf_str(&buf, unit->path);
        buf_str(&buf, unit->rel);
        buf_u64(&buf, (uint64_t)unit->size);
        buf_u64(&buf, (uint64_t)racy_smudged(unit->mtime, build->start_ns));
        buf_u64(&buf, unit->hash);
        buf_u32(&buf, unit->rev);
        buf_u32(&buf, (uint32_t)unit->decl_count);
        buf_put(&buf, unit->decls, (size_t)unit->decl_count * sizeof(struct SSC_Decl));
        for( int d = 0; d < unit->decl_count; d++ )
            buf_u32(&buf, (uint32_t)unit->ids[d]);
        buf_u32(&buf, (uint32_t)unit->query_count);
        for( int q = 0; q < unit->query_count; q++ )
        {
            assert(remap[unit->queries[q]] != UINT32_MAX);
            buf_u32(&buf, remap[unit->queries[q]]);
        }
        buf_u32(&buf, (uint32_t)unit->script_count);
        for( int s = 0; s < unit->script_count; s++ )
        {
            const struct UnitScript* script = &unit->scripts[s];

            buf_u32(&buf, (uint32_t)script->id);
            buf_u64(&buf, script->hash);
            buf_u32(&buf, script->rev);
            buf_u32(&buf, script->length);
            buf_put(&buf, script->blob, script->length);
            buf_u32(&buf, script->names_length);
            buf_put(&buf, script->names, script->names_length);
        }
        buf_u32(&buf, (uint32_t)unit->ambiguous);
        buf_u32(&buf, (uint32_t)unit->warnings.length);
        buf_put(&buf, unit->warnings.data, unit->warnings.length);
    }
    buf_u64(&buf, (uint64_t)dat_size);
    buf_u64(&buf, dat_hash);
    buf_u64(&buf, (uint64_t)idx_size);
    buf_u64(&buf, idx_hash);
    ToriMem_Free(ToriMem_Compiler(), remap);

    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    file = fopen(temporary, "wb");
    ok = file && fwrite(buf.data, 1, buf.length, file) == buf.length;
    if( file && fclose(file) != 0 )
        ok = 0;
    if( ok )
        ok = replace_file(temporary, path) == 0;
    ToriMem_Free(ToriMem_Compiler(), buf.data);
    return ok;
}

/* ------------------------------------------------------------------ */
/* Walking the tree                                                    */
/* ------------------------------------------------------------------ */

static int
path_is_within(const char* path, const char* prefix)
{
    size_t length = strlen(prefix);

    while( length > 0 && prefix[length - 1] == '/' )
        length--;
    if( strncmp(path, prefix, length) != 0 )
        return 0;
    return path[length] == '\0' || path[length] == '/';
}

/* An exclusion that names one script: the official file a world's `--sources`
 * list replaces with its own copy (`<official> -> <copy>`, ssc_main.c). A
 * folder exclusion stops the walk before it gets here. */
static int
path_excluded(
    const char* path,
    const char* const* excludes,
    int exclude_count)
{
    for( int i = 0; i < exclude_count; i++ )
    {
        if( strcmp(path, excludes[i]) == 0 )
            return 1;
    }
    return 0;
}

struct WalkFile
{
    char* path;
    int64_t size;
    int64_t mtime;
};

struct WalkList
{
    struct WalkFile* files;
    int count;
    int capacity;
};

/* SSC_CompileRoots' collect_sources, with the same path spelling, but reading
 * d_type instead of stat()ing every entry: only a `.rs2` is stat'd. */
static void
walk_sources(
    struct Build* build,
    const char* dir,
    const char* const* excludes,
    int exclude_count,
    struct WalkList* list)
{
    DIR* handle;
    struct dirent* entry;

    for( int i = 0; i < exclude_count; i++ )
    {
        if( path_is_within(dir, excludes[i]) )
            return;
    }
    if( build->walked_count == build->walked_capacity )
    {
        build->walked_capacity = build->walked_capacity ? build->walked_capacity * 2 : 256;
        build->walked = (char**)realloc(build->walked, (size_t)build->walked_capacity * sizeof(char*));
        assert(build->walked);
    }
    build->walked[build->walked_count] = strdup(dir);
    assert(build->walked[build->walked_count]);
    build->walked_count++;
#ifdef _WIN32
    /* Windows: each `.rs2`'s size and write time from the listing itself
     * (FindFirstFileEx, large fetch): a stat() and the full-resolution mtime
     * after it were two more calls a file, most of the walk's second on a
     * Submit that changed one script (2026-12-13). The same paths, kinds and
     * mtimes (stat_mtime_ns reads the same FILETIME). */
    {
        char pattern[1100];
        WIN32_FIND_DATAA found;
        HANDLE find;

        (void)handle;
        (void)entry;
        snprintf(pattern, sizeof(pattern), "%s/*", dir);
        find = FindFirstFileExA(pattern, FindExInfoBasic, &found, FindExSearchNameMatch, NULL,
            FIND_FIRST_EX_LARGE_FETCH);
        if( find == INVALID_HANDLE_VALUE )
            return;
        do
        {
            char path[1024];
            size_t const length = strlen(found.cFileName);

            if( found.cFileName[0] == '.' )
                continue;
            snprintf(path, sizeof(path), "%s/%s", dir, found.cFileName);
            if( found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY )
            {
                if( !ssc_revision_dir(path) )
                    walk_sources(build, path, excludes, exclude_count, list);
                continue;
            }
            if( length < 4 || strcmp(found.cFileName + length - 4, ".rs2") != 0 )
                continue;
            if( path_excluded(path, excludes, exclude_count) )
                continue;
            if( list->count == list->capacity )
            {
                list->capacity = list->capacity ? list->capacity * 2 : 1024;
                list->files = (struct WalkFile*)ToriMem_Realloc(
                    ToriMem_Compiler(), list->files, (size_t)list->capacity * sizeof(*list->files));
                assert(list->files);
            }
            list->files[list->count].path = ToriMem_Strdup(ToriMem_Compiler(), path);
            list->files[list->count].size =
                (int64_t)(((uint64_t)found.nFileSizeHigh << 32) | found.nFileSizeLow);
            list->files[list->count].mtime = filetime_ns(&found.ftLastWriteTime);
            list->count++;
        } while( FindNextFileA(find, &found) );
        FindClose(find);
        return;
    }
#endif
    handle = opendir(dir);
    if( !handle )
        return;
    while( (entry = readdir(handle)) != NULL )
    {
        char path[1024];
        size_t length;
        int is_dir;
        struct stat info;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        length = strlen(entry->d_name);
        is_dir = build_entry_is_dir(build, entry, path);
        if( is_dir < 0 )
            continue;
        if( is_dir )
        {
            if( !ssc_revision_dir(path) )
                walk_sources(build, path, excludes, exclude_count, list);
            continue;
        }
        if( length < 4 || strcmp(entry->d_name + length - 4, ".rs2") != 0 )
            continue;
        if( path_excluded(path, excludes, exclude_count) )
            continue;
        if( stat(path, &info) != 0 )
            continue;
        if( list->count == list->capacity )
        {
            list->capacity = list->capacity ? list->capacity * 2 : 1024;
            list->files = (struct WalkFile*)ToriMem_Realloc(
                ToriMem_Compiler(), list->files, (size_t)list->capacity * sizeof(*list->files));
            assert(list->files);
        }
        list->files[list->count].path = ToriMem_Strdup(ToriMem_Compiler(), path);
        list->files[list->count].size = (int64_t)info.st_size;
        list->files[list->count].mtime = stat_mtime_ns(path, &info);
        list->count++;
    }
    closedir(handle);
}

static int
walk_file_compare(const void* a, const void* b)
{
    return strcmp(((const struct WalkFile*)a)->path, ((const struct WalkFile*)b)->path);
}

/* ------------------------------------------------------------------ */
/* Inputs (the symbol table's files)                                   */
/* ------------------------------------------------------------------ */

/*
 * What a directory the loaders listed (or searched) holds that they could read:
 * its subdirectories and its files with a symbol-source extension, by name.
 *
 * Not its mtime. Packs are written into server/scripts/build, a selftest drops
 * screenshots into server/scripts/osrs243/selftest, and the allocator keeps its stamp
 * in build/ — each moves a directory mtime that the symbol loaders walk, and
 * with the mtime as the test every build after one of those reloaded the whole
 * symbol table for nothing. A new `.constant` in an existing directory, or a new
 * subdirectory that may hold one, still changes this.
 */
static int
symbol_source_name(const char* name)
{
    static const char* const k_extensions[] = { ".pack", ".compack", ".names", ".constant",
                                                ".dbtable", ".varp", ".varbit" };
    size_t length = strlen(name);

    if( strncmp(name, "all.", 4) == 0 )
        return 1;
    for( size_t i = 0; i < sizeof(k_extensions) / sizeof(k_extensions[0]); i++ )
    {
        size_t ext = strlen(k_extensions[i]);

        if( length > ext && strcmp(name + length - ext, k_extensions[i]) == 0 )
            return 1;
    }
    return 0;
}

static int
compare_names(const void* a, const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

static uint64_t
dir_listing_hash(
    struct Build* build,
    const char* dir)
{
    DIR* handle = opendir(dir);
    struct dirent* entry;
    char** names = NULL;
    int count = 0;
    int capacity = 0;
    uint64_t hash = ssc_hash_u64(SSC_HASH_SEED, 0x6469726c697374ull);

    if( !handle )
        return 0;
    while( (entry = readdir(handle)) != NULL )
    {
        char path[1200];
        char name[600];
        int is_dir;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        is_dir = build_entry_is_dir(build, entry, path);
        if( is_dir < 0 || (!is_dir && !symbol_source_name(entry->d_name)) )
            continue;
        if( is_dir && ssc_revision_dir(path) )
            continue;
        snprintf(name, sizeof(name), "%s%s", entry->d_name, is_dir ? "/" : "");
        if( count == capacity )
        {
            capacity = capacity ? capacity * 2 : 64;
            names = (char**)ToriMem_Realloc(
                ToriMem_Compiler(), names, (size_t)capacity * sizeof(char*));
            assert(names);
        }
        names[count] = ToriMem_Strdup(ToriMem_Compiler(), name);
        assert(names[count]);
        count++;
    }
    closedir(handle);
    /* Not for an empty directory: `names` is still NULL there, and qsort's
     * pointer is declared nonnull, so GCC took the call as proof that it was
     * not and dropped ToriMem_Free's NULL check below -- the Linux sscompile
     * segfaulted on the first directory with no sources in it. */
    if( count > 0 )
        qsort(names, (size_t)count, sizeof(char*), compare_names);
    for( int i = 0; i < count; i++ )
    {
        hash = ssc_hash_str(hash, names[i]);
        ToriMem_Free(ToriMem_Compiler(), names[i]);
    }
    ToriMem_Free(ToriMem_Compiler(), names);
    return hash;
}

/*
 * Called by the symbol loaders as they open each file. The file is stat'd and
 * hashed here, BEFORE the loader reads it, so the record can only ever be older
 * than what was compiled: an edit landing mid-build shows up as a change next
 * time instead of being stamped as already included.
 */
static void
observe_input(void* context, const char* path, int is_dir)
{
    struct Build* build = (struct Build*)context;
    uint64_t hash = ssc_hash_str(SSC_HASH_SEED, path);
    struct Input* input;
    struct stat info;
    int32_t found;
    int32_t index;

    found = map_find(&build->input_by_path, hash, path, input_path_equal, build);
    if( found >= 0 )
        return;
    if( build->input_count == build->input_capacity )
    {
        build->input_capacity = build->input_capacity ? build->input_capacity * 2 : 1024;
        build->inputs = (struct Input*)ToriMem_Realloc(
            ToriMem_Compiler(),
            build->inputs,
            (size_t)build->input_capacity * sizeof(struct Input));
        assert(build->inputs);
    }
    index = build->input_count++;
    input = &build->inputs[index];
    memset(input, 0, sizeof(*input));
    input->path = ToriMem_Strdup(ToriMem_Compiler(), path);
    input->rel = manifest_path(build->content_normal, path);
    input->is_dir = is_dir;
    map_insert(&build->input_by_path, hash, input->path, index, input_path_equal, build);
    if( stat(path, &info) != 0 )
        return;
    input->size = is_dir ? 0 : (int64_t)info.st_size;
    input->mtime = stat_mtime_ns(path, &info);
    if( is_dir )
    {
        input->hash = dir_listing_hash(build, path);
        return;
    }
    /* The previous build's hash, when nothing about the file moved. */
    found = map_find(&build->previous_input_by_path, hash, path, previous_input_equal, build);
    if( found >= 0 )
    {
        const struct Input* old = &build->previous.inputs[found];

        if( !build->options->verify_content && old->size == input->size &&
            old->mtime == input->mtime && !old->is_dir )
        {
            input->hash = old->hash;
            return;
        }
    }
    {
        int ok;

        input->hash = hash_file(path, &ok);
    }
}

/**
 * Has any file the symbol table was built from changed since the last build?
 * Writes up to `max` names of changed inputs into `changed` for the log.
 */
#ifdef _WIN32
/*
 * Windows: a previous input's size and write time from its folder's listing
 * (FindFirstFileEx, large fetch, each folder once per check): a stat() and
 * then GetFileAttributesEx for the full-resolution mtime were two calls a
 * file, most of the check's second on a Submit that changed nothing
 * (2026-12-13). The answer is the one stat_mtime_ns reads (the same FILETIME).
 */
struct InputListed
{
    char* name;
    int64_t size;
    int64_t mtime;
    int is_dir;
};

struct InputListing
{
    char* dir;
    int found;
    struct InputListed* entries;
    int count;
};

static int
input_listed_order(const void* a, const void* b)
{
    return _stricmp(((const struct InputListed*)a)->name, ((const struct InputListed*)b)->name);
}

static const struct InputListing*
input_listing_of(struct InputListing** listings, int* count, int* capacity, const char* dir)
{
    char pattern[1200];
    WIN32_FIND_DATAA found;
    HANDLE handle;
    struct InputListing* l;
    int entry_capacity = 0;

    /* The inputs come folder by folder (they are sorted): the last listing
     * first, then the rest. */
    for( int i = *count - 1; i >= 0; i-- )
    {
        if( _stricmp((*listings)[i].dir, dir) == 0 )
            return &(*listings)[i];
    }
    if( *count == *capacity )
    {
        *capacity = *capacity ? *capacity * 2 : 64;
        *listings = (struct InputListing*)realloc(*listings, (size_t)*capacity * sizeof(**listings));
        assert(*listings);
    }
    l = &(*listings)[(*count)++];
    memset(l, 0, sizeof(*l));
    l->dir = strdup(dir);
    assert(l->dir);
    snprintf(pattern, sizeof(pattern), "%s/*", dir);
    handle = FindFirstFileExA(pattern, FindExInfoBasic, &found, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    if( handle == INVALID_HANDLE_VALUE )
        return l;
    l->found = 1;
    do
    {
        struct InputListed* e;
        if( strcmp(found.cFileName, ".") == 0 || strcmp(found.cFileName, "..") == 0 )
            continue;
        if( l->count == entry_capacity )
        {
            entry_capacity = entry_capacity ? entry_capacity * 2 : 64;
            l->entries = (struct InputListed*)realloc(l->entries, (size_t)entry_capacity * sizeof(*l->entries));
            assert(l->entries);
        }
        e = &l->entries[l->count++];
        e->name = strdup(found.cFileName);
        assert(e->name);
        e->size = (int64_t)(((uint64_t)found.nFileSizeHigh << 32) | found.nFileSizeLow);
        e->mtime = filetime_ns(&found.ftLastWriteTime);
        e->is_dir = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    } while( FindNextFileA(handle, &found) );
    FindClose(handle);
    if( l->count > 1 )
        qsort(l->entries, (size_t)l->count, sizeof(*l->entries), input_listed_order);
    return l;
}

/* 1 and the file's size and mtime when the listing of its folder holds it as
 * a file (not a folder, not a link: those are asked of stat as before). */
static int
input_listed(struct InputListing** listings, int* count, int* capacity, const char* path, int64_t* size,
    int64_t* mtime)
{
    char dir[1100];
    const char* slash = NULL;
    const struct InputListing* l;
    struct InputListed key;
    const struct InputListed* hit;

    for( const char* c = path; *c; c++ )
    {
        if( *c == '/' || *c == '\\' )
            slash = c;
    }
    if( !slash || (size_t)(slash - path) >= sizeof(dir) )
        return 0;
    snprintf(dir, sizeof(dir), "%.*s", (int)(slash - path), path);
    l = input_listing_of(listings, count, capacity, dir);
    if( !l->found || !l->count )
        return 0;
    key.name = (char*)(slash + 1);
    hit = (const struct InputListed*)bsearch(&key, l->entries, (size_t)l->count, sizeof(*l->entries),
        input_listed_order);
    if( !hit || hit->is_dir )
        return 0;
    *size = hit->size;
    *mtime = hit->mtime;
    return 1;
}
#endif

static int
inputs_changed(struct Build* build, const char** changed, int max)
{
    int count = 0;
#ifdef _WIN32
    struct InputListing* listings = NULL;
    int listing_count = 0;
    int listing_capacity = 0;
#endif

    for( int i = 0; i < build->previous.input_count; i++ )
    {
        const struct Input* input = &build->previous.inputs[i];
        struct stat info;
        int moved;

#ifdef _WIN32
        {
            int64_t size;
            int64_t mtime;
            if( !input->is_dir && !build->options->verify_content
                && input_listed(&listings, &listing_count, &listing_capacity, input->path, &size, &mtime)
                && size == input->size && mtime == input->mtime )
                continue;
        }
#endif
        if( stat(input->path, &info) != 0 )
        {
            moved = !input->is_dir || input->mtime != 0;
        }
        else if( input->is_dir )
        {
            moved = dir_listing_hash(build, input->path) != input->hash;
        }
        else if( !build->options->verify_content && (int64_t)info.st_size == input->size &&
                 stat_mtime_ns(input->path, &info) == input->mtime )
        {
            moved = 0;
        }
        else
        {
            int ok;
            uint64_t hash = hash_file(input->path, &ok);

            moved = !ok || hash != input->hash;
        }
        if( moved )
        {
            if( count < max )
                changed[count] = input->rel;
            count++;
        }
    }
#ifdef _WIN32
    for( int l = 0; l < listing_count; l++ )
    {
        for( int e = 0; e < listings[l].count; e++ )
            free(listings[l].entries[e].name);
        free(listings[l].entries);
        free(listings[l].dir);
    }
    free(listings);
#endif
    return count;
}

/* ------------------------------------------------------------------ */
/* Queries                                                             */
/* ------------------------------------------------------------------ */

static uint64_t
query_answer(struct Build* build, const struct Query* q)
{
    if( q->op == SSC_QUERY_SCRIPT )
        return SSC_ScriptQueryDigest(build->compiler, q->name);
    return SSC_SymbolsQueryDigest(&build->symbols, q->op, q->name, q->arg);
}

static int32_t
query_intern(struct Build* build, int op, int32_t arg, const char* name)
{
    struct QueryKey key;
    uint64_t hash = query_key_hash(op, arg, name);
    int32_t found;
    struct Query* q;

    key.op = op;
    key.arg = arg;
    key.name = name;
    found = map_find(&build->query_by_key, hash, &key, query_equal, build);
    if( found >= 0 )
        return found;
    if( build->query_count == build->query_capacity )
    {
        build->query_capacity = build->query_capacity ? build->query_capacity * 2 : 65536;
        build->queries = (struct Query*)ToriMem_Realloc(
            ToriMem_Compiler(),
            build->queries,
            (size_t)build->query_capacity * sizeof(struct Query));
        assert(build->queries);
    }
    q = &build->queries[build->query_count];
    memset(q, 0, sizeof(*q));
    q->op = (uint8_t)op;
    q->arg = arg;
    q->name = ToriMem_Strdup(ToriMem_Compiler(), name);
    q->stamp = -1;
    key.name = q->name;
    map_insert(&build->query_by_key, hash, &key, build->query_count, query_equal, build);
    return build->query_count++;
}

/** The compiler's observer: record the question against the unit compiling. */
static void
observe_query(void* context, int op, const char* name, int32_t arg)
{
    struct Build* build = (struct Build*)context;
    struct Unit* unit;
    int32_t index;
    struct Query* q;

    if( build->current_unit < 0 )
        return;
    index = query_intern(build, op, arg, name);
    q = &build->queries[index];
    if( !q->evaluated )
    {
        q->now = query_answer(build, q);
        q->evaluated = 1;
    }
    if( q->stamp == build->current_unit )
        return;
    q->stamp = build->current_unit;
    unit = &build->units[build->current_unit];
    if( unit->query_count == unit->query_capacity )
    {
        unit->query_capacity = unit->query_capacity ? unit->query_capacity * 2 : 64;
        unit->queries = (uint32_t*)ToriMem_Realloc(
            ToriMem_Compiler(), unit->queries, (size_t)unit->query_capacity * sizeof(uint32_t));
        assert(unit->queries);
    }
    unit->queries[unit->query_count++] = (uint32_t)index;
}

static void
warning_sink(void* context, int ambiguous, const char* text)
{
    struct Build* build = (struct Build*)context;
    struct Unit* unit;

    assert(build->current_unit >= 0);
    unit = &build->units[build->current_unit];
    buf_u8(&unit->warnings, ambiguous ? '1' : '0');
    buf_put(&unit->warnings, text, strlen(text));
    if( !text[0] || text[strlen(text) - 1] != '\n' )
        buf_u8(&unit->warnings, '\n');
}

static const char*
query_op_label(int op)
{
    switch( op )
    {
    case SSC_QUERY_FIND:
        return "symbol";
    case SSC_QUERY_VALUE:
        return "bare name";
    case SSC_QUERY_KINDS:
        return "namespaces of";
    case SSC_QUERY_CARRIER:
        return "varbits packed into varp";
    case SSC_QUERY_VARBIT_WIDTH:
        return "bits of varbit";
    case SSC_QUERY_SCRIPT:
        return "script";
    default:
        return "?";
    }
}

/** "symbol obj:bronze_axe (now obj 1351)", for the log and --explain. */
static void
describe_query(struct Build* build, const struct Query* q, char* out, size_t capacity)
{
    if( q->op == SSC_QUERY_CARRIER || q->op == SSC_QUERY_VARBIT_WIDTH )
    {
        snprintf(out, capacity, "%s %d", query_op_label(q->op), q->arg);
        return;
    }
    if( q->op == SSC_QUERY_FIND || q->op == SSC_QUERY_VALUE )
    {
        const struct SSC_Symbol* symbol;
        SSC_QueryObserver saved = build->symbols.observe;

        build->symbols.observe = NULL;
        symbol = q->op == SSC_QUERY_FIND
                     ? SSC_SymbolsFind(&build->symbols, q->name, (enum SSC_SymbolKind)q->arg)
                     : SSC_SymbolsFindValue(&build->symbols, q->name);
        build->symbols.observe = saved;
        if( !symbol )
            snprintf(out, capacity, "%s %s%s (now unresolved)", query_op_label(q->op),
                     q->op == SSC_QUERY_FIND && q->arg == SSC_SYM_CONSTANT ? "^" : "", q->name);
        else if( symbol->kind == SSC_SYM_CONSTANT )
            snprintf(out, capacity, "constant ^%s (now \"%.60s\")", q->name,
                     symbol->text ? symbol->text : "");
        else
            snprintf(out, capacity, "%s %s (now %s %d)", query_op_label(q->op), q->name,
                     SSC_SymbolKindLabel(symbol->kind), symbol->value);
        return;
    }
    snprintf(out, capacity, "%s %s", query_op_label(q->op), q->name);
}

/* ------------------------------------------------------------------ */
/* Output                                                              */
/* ------------------------------------------------------------------ */

static void
put_be32(struct Buf* buf, uint32_t value)
{
    uint8_t bytes[4] = { (uint8_t)(value >> 24), (uint8_t)(value >> 16), (uint8_t)(value >> 8),
                         (uint8_t)value };

    buf_put(buf, bytes, 4);
}

static int
write_file_atomic(const char* path, const void* data, size_t length)
{
    char temporary[1200];
    FILE* file;
    int ok;

    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    file = fopen(temporary, "wb");
    if( !file )
        return 0;
    ok = fwrite(data, 1, length, file) == length;
    if( fclose(file) != 0 )
        ok = 0;
    return ok && replace_file(temporary, path) == 0;
}

/*
 * A successful build — a no-op included — leaves script.dat and script.idx
 * newer than every source. The pack's own staleness answer is the manifest, but
 * an mtime is what a server binary from before the manifest compares (the old
 * scripts_newer_than_pack), and what tools/server_scripts_stale.py reads; an
 * incremental build that rewrote nothing must not read as stale to them.
 */
static void
touch_outputs(const char* out)
{
    static const char* const names[] = { "script.dat", "script.idx" };

    for( size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++ )
    {
        char path[1100];

        snprintf(path, sizeof(path), "%s/%s", out, names[i]);
        utime(path, NULL);
    }
}

/* ------------------------------------------------------------------ */
/* The scripts as blobs (ssc_build.h)                                  */
/* ------------------------------------------------------------------ */

int
SSC_BlobNameOk(const char* name)
{
    assert(name);
    if( !name[0] )
        return 0;
    for( const char* c = name; *c; c++ )
    {
        if( *c == ' ' || *c == '\t' || *c == '\r' || *c == '\n' || *c == '\v' || *c == '\f' ||
            *c == '=' || *c == '@' || *c == ';' )
            return 0;
    }
    return 1;
}

static int
make_directory(const char* path)
{
#ifdef _WIN32
    if( _mkdir(path) == 0 || errno == EEXIST )
        return 1;
#else
    if( mkdir(path, 0755) == 0 || errno == EEXIST )
        return 1;
#endif
    return 0;
}

/* Write `path` unless it already holds exactly these bytes. 1 written, 0 the
 * same, -1 it cannot be written.
 *
 * A file that does not read (not there yet: every blob of a first build into
 * a directory) is written under its own name, not a temporary one renamed:
 * no reader holds a name no build has written, and a write cut short leaves
 * bytes the next build compares and rewrites. On Windows each new file is
 * scanned by the virus scanner, and the temporary name and the rename were a
 * third of a first build's 57,000 blobs (1.7 ms a blob against 1.2 ms written
 * in place, measured 2026-12-13). */
static int
write_if_changed(const char* path, const void* data, size_t length)
{
    size_t have_length = 0;
    char* have = read_whole(path, &have_length);
    int same = have && have_length == length && (length == 0 || memcmp(have, data, length) == 0);
    FILE* file;
    int ok;

    if( have )
        ToriMem_Free(ToriMem_Compiler(), have);
    if( same )
        return 0;
    if( have )
        return write_file_atomic(path, data, length) ? 1 : -1;
    file = fopen(path, "wb");
    if( !file )
        return -1;
    ok = fwrite(data, 1, length, file) == length;
    if( fclose(file) != 0 )
        ok = 0;
    return ok ? 1 : -1;
}

/* A numbered blob's id from its file name: decimal, no leading zero, at most
 * 0x7FFFFFFF. 1, or 0 for any other name (not this writer's). */
static int
blob_name_id(const char* name, int32_t* out_id)
{
    long long value = 0;
    size_t length = strlen(name);

    if( length == 0 || length > 10 || (length > 1 && name[0] == '0') )
        return 0;
    for( size_t k = 0; k < length; k++ )
    {
        if( name[k] < '0' || name[k] > '9' )
            return 0;
        value = value * 10 + (name[k] - '0');
    }
    if( value > 0x7FFFFFFF )
        return 0;
    *out_id = (int32_t)value;
    return 1;
}

/* Each numbered blob's length and mtime (full resolution, stat_mtime_ns)
 * below `entry_count`, from one listing of `dir`; -1 for an id the directory
 * does not list. Windows: FindFirstFileEx's find data (one pass, no file
 * opened); elsewhere a stat() of each, which is cheap. */
static void
blob_listing(
    const char* dir,
    int32_t entry_count,
    long long* sizes,
    long long* times)
{
    for( int32_t i = 0; i < entry_count; i++ )
    {
        sizes[i] = -1;
        times[i] = -1;
    }
#ifdef _WIN32
    {
        char pattern[1200];
        WIN32_FIND_DATAA found;
        HANDLE handle;

        snprintf(pattern, sizeof(pattern), "%s/*", dir);
        handle = FindFirstFileExA(pattern, FindExInfoBasic, &found, FindExSearchNameMatch, NULL,
                                  FIND_FIRST_EX_LARGE_FETCH);
        if( handle == INVALID_HANDLE_VALUE )
            return;
        do
        {
            int32_t id;

            if( !blob_name_id(found.cFileName, &id) || id >= entry_count ||
                (found.dwFileAttributes &
                 (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) )
                continue;
            sizes[id] = ((long long)found.nFileSizeHigh << 32) | found.nFileSizeLow;
            times[id] = (long long)filetime_ns(&found.ftLastWriteTime);
        } while( FindNextFileA(handle, &found) );
        FindClose(handle);
    }
#else
    {
        DIR* handle = opendir(dir);
        struct dirent* entry;

        if( !handle )
            return;
        while( (entry = readdir(handle)) != NULL )
        {
            char path[1200];
            struct stat info;
            int32_t id;

            if( !blob_name_id(entry->d_name, &id) || id >= entry_count )
                continue;
            snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
            if( stat(path, &info) != 0 || !S_ISREG(info.st_mode) )
                continue;
            sizes[id] = (long long)info.st_size;
            times[id] = (long long)stat_mtime_ns(path, &info);
        }
        closedir(handle);
    }
#endif
}

/*
 * blobs.stat, beside the blobs: what the directory listed of each blob after
 * the build that wrote it (`id size mtime_ns`), and when (`recorded`). A blob
 * is taken as unchanged unread only when its listing now is exactly that line
 * (inequality either way is a change: an older copy put back moves an mtime
 * backwards) and its mtime was safely older than `recorded` (the racy rule,
 * SSC_RACY_NS: a blob written in the tick it was listed in is read).
 */
#define SSC_BLOB_STAT "blobs.stat"
#define SSC_BLOB_STAT_HEADER "ssc-blob-stat 1"

/* The recorded lines into sizes/times (-1: none); the recorded time, or -1
 * when the file is absent or not one. */
static long long
blob_stat_read(
    const char* out,
    int32_t entry_count,
    long long* sizes,
    long long* times)
{
    char path[1200];
    char line[256];
    long long recorded = -1;
    FILE* in;

    for( int32_t i = 0; i < entry_count; i++ )
    {
        sizes[i] = -1;
        times[i] = -1;
    }
    snprintf(path, sizeof(path), "%s/%s", out, SSC_BLOB_STAT);
    in = fopen(path, "rb");
    if( !in )
        return -1;
    if( !fgets(line, sizeof(line), in) ||
        strncmp(line, SSC_BLOB_STAT_HEADER " ", strlen(SSC_BLOB_STAT_HEADER) + 1) != 0 )
    {
        fclose(in);
        return -1;
    }
    recorded = atoll(line + strlen(SSC_BLOB_STAT_HEADER) + 1);
    while( fgets(line, sizeof(line), in) )
    {
        long long id;
        long long size;
        long long mtime;

        if( sscanf(line, "%lld %lld %lld", &id, &size, &mtime) == 3 && id >= 0 &&
            id < entry_count )
        {
            sizes[id] = size;
            times[id] = mtime;
        }
    }
    fclose(in);
    return recorded;
}

/* blobs.stat for `scripts` as `dir` lists them now. */
static int
blob_stat_write(
    const char* out,
    const char* dir,
    const struct SSC_BlobScript* scripts,
    int count,
    int32_t entry_count)
{
    char path[1200];
    long long recorded = (long long)wall_ns();
    long long* sizes = (long long*)ToriMem_Alloc(ToriMem_Compiler(),
                                                 ((size_t)entry_count + 1) * sizeof(*sizes));
    long long* times = (long long*)ToriMem_Alloc(ToriMem_Compiler(),
                                                 ((size_t)entry_count + 1) * sizeof(*times));
    struct Buf text;
    int ok;

    assert(sizes);
    assert(times);
    /* `recorded` before the listing: a blob that moves after it is racy. */
    blob_listing(dir, entry_count, sizes, times);
    memset(&text, 0, sizeof(text));
    buf_printf(&text, "%s %lld\n", SSC_BLOB_STAT_HEADER, recorded);
    for( int i = 0; i < count; i++ )
    {
        int32_t id = scripts[i].id;

        if( sizes[id] >= 0 )
            buf_printf(&text, "%d %lld %lld\n", id, sizes[id], times[id]);
    }
    snprintf(path, sizeof(path), "%s/%s", out, SSC_BLOB_STAT);
    ok = write_file_atomic(path, text.data, text.length);
    ToriMem_Free(ToriMem_Compiler(), text.data);
    ToriMem_Free(ToriMem_Compiler(), sizes);
    ToriMem_Free(ToriMem_Compiler(), times);
    return ok;
}

static int
blob_id_order(const void* a, const void* b)
{
    int32_t x = *(const int32_t*)a;
    int32_t y = *(const int32_t*)b;

    return x < y ? -1 : (x > y ? 1 : 0);
}

int
SSC_BlobsWrite(
    const char* out,
    const struct SSC_BlobScript* scripts,
    int count,
    int32_t entry_count,
    int32_t compiler_version,
    int trust,
    struct SSC_BlobStats* stats)
{
    char dir[1100];
    char path[1200];
    struct Buf pack;
    uint8_t info[8];
    int32_t* ids;
    DIR* handle;
    struct dirent* entry;
    long long* listed_sizes = NULL;
    long long* listed_times = NULL;
    long long* stated_sizes = NULL;
    long long* stated_times = NULL;
    long long recorded = -1;
    int ok = 1;
    int r;

    assert(out);
    assert(scripts || count == 0);
    assert(count >= 0);
    assert(stats);
    memset(stats, 0, sizeof(*stats));
    for( int i = 0; i < count; i++ )
    {
        if( !SSC_BlobNameOk(scripts[i].name) )
        {
            fprintf(stderr, "sscompile: script %d `%s`: a pack-file name holds no whitespace, "
                            "`=`, `@` or `;`\n",
                    scripts[i].id, scripts[i].name);
            return 0;
        }
        if( scripts[i].id < 0 || scripts[i].id >= entry_count ||
            (i > 0 && scripts[i].id <= scripts[i - 1].id) )
        {
            fprintf(stderr, "sscompile: script %d `%s`: blob ids must ascend inside [0, %d)\n",
                    scripts[i].id, scripts[i].name, entry_count);
            return 0;
        }
        assert(scripts[i].bytes);
        assert(scripts[i].length > 0);
    }

    snprintf(dir, sizeof(dir), "%s/%s", out, SSC_BLOB_DIR);
    if( !make_directory(dir) )
    {
        fprintf(stderr, "sscompile: cannot make %s\n", dir);
        return 0;
    }
    if( trust )
    {
        for( int i = 0; i < count && !listed_sizes; i++ )
        {
            if( scripts[i].written_before )
            {
                listed_sizes = (long long*)ToriMem_Alloc(
                    ToriMem_Compiler(), ((size_t)entry_count + 1) * sizeof(*listed_sizes));
                listed_times = (long long*)ToriMem_Alloc(
                    ToriMem_Compiler(), ((size_t)entry_count + 1) * sizeof(*listed_times));
                stated_sizes = (long long*)ToriMem_Alloc(
                    ToriMem_Compiler(), ((size_t)entry_count + 1) * sizeof(*stated_sizes));
                stated_times = (long long*)ToriMem_Alloc(
                    ToriMem_Compiler(), ((size_t)entry_count + 1) * sizeof(*stated_times));
                assert(listed_sizes);
                assert(listed_times);
                assert(stated_sizes);
                assert(stated_times);
                recorded = blob_stat_read(out, entry_count, stated_sizes, stated_times);
                blob_listing(dir, entry_count, listed_sizes, listed_times);
            }
        }
    }
    for( int i = 0; i < count && ok; i++ )
    {
        int32_t id = scripts[i].id;

        /* blobs.stat's line, exactly, and not racy when it was recorded. */
        if( listed_sizes && recorded >= 0 && scripts[i].written_before &&
            listed_sizes[id] == (long long)scripts[i].length &&
            listed_sizes[id] == stated_sizes[id] && listed_times[id] >= 0 &&
            listed_times[id] == stated_times[id] &&
            stated_times[id] + SSC_RACY_NS < recorded )
        {
            stats->unchanged++;
            stats->trusted++;
            continue;
        }
        snprintf(path, sizeof(path), "%s/%d", dir, id);
        r = write_if_changed(path, scripts[i].bytes, scripts[i].length);
        if( r < 0 )
        {
            fprintf(stderr, "sscompile: cannot write %s\n", path);
            ok = 0;
        }
        else if( r > 0 )
            stats->written++;
        else
            stats->unchanged++;
    }
    ToriMem_Free(ToriMem_Compiler(), listed_sizes);
    ToriMem_Free(ToriMem_Compiler(), listed_times);
    ToriMem_Free(ToriMem_Compiler(), stated_sizes);
    ToriMem_Free(ToriMem_Compiler(), stated_times);
    if( !ok )
        return 0;

    /* A numbered blob whose script is gone. Only names that are a decimal id
     * are this writer's; anything else in the directory is left alone. */
    ids = (int32_t*)ToriMem_Alloc(ToriMem_Compiler(), ((size_t)count + 1) * sizeof(*ids));
    assert(ids);
    for( int i = 0; i < count; i++ )
        ids[i] = scripts[i].id;
    handle = opendir(dir);
    if( !handle )
    {
        fprintf(stderr, "sscompile: cannot list %s\n", dir);
        ToriMem_Free(ToriMem_Compiler(), ids);
        return 0;
    }
    while( (entry = readdir(handle)) != NULL )
    {
        const char* name = entry->d_name;
        int32_t id;

        if( !blob_name_id(name, &id) )
            continue;
        if( count > 0 && bsearch(&id, ids, (size_t)count, sizeof(*ids), blob_id_order) )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, name);
        if( remove(path) != 0 )
        {
            fprintf(stderr, "sscompile: cannot remove %s\n", path);
            ok = 0;
            break;
        }
        stats->removed++;
    }
    closedir(handle);
    ToriMem_Free(ToriMem_Compiler(), ids);
    if( !ok )
        return 0;

    memset(&pack, 0, sizeof(pack));
    buf_printf(&pack, "; Written by sscompile: the server cache's scripts index\n"
                      "; (docs/PACK_REVCONFIG.md, \"Scripts\"). `<script id> = <name>`, every id\n"
                      "; the compiler's; the bytes are %s/<script id>. Do not edit.\n",
               SSC_BLOB_DIR);
    for( int i = 0; i < count; i++ )
        buf_printf(&pack, "%d = %s\n", scripts[i].id, scripts[i].name);
    snprintf(path, sizeof(path), "%s/%s", out, SSC_BLOB_PACK);
    if( write_if_changed(path, pack.data, pack.length) < 0 )
    {
        fprintf(stderr, "sscompile: cannot write %s\n", path);
        ok = 0;
    }
    ToriMem_Free(ToriMem_Compiler(), pack.data);

    info[0] = (uint8_t)((uint32_t)entry_count >> 24);
    info[1] = (uint8_t)((uint32_t)entry_count >> 16);
    info[2] = (uint8_t)((uint32_t)entry_count >> 8);
    info[3] = (uint8_t)entry_count;
    info[4] = (uint8_t)((uint32_t)compiler_version >> 24);
    info[5] = (uint8_t)((uint32_t)compiler_version >> 16);
    info[6] = (uint8_t)((uint32_t)compiler_version >> 8);
    info[7] = (uint8_t)compiler_version;
    snprintf(path, sizeof(path), "%s/%s", out, SSC_BLOB_INFO);
    if( ok && write_if_changed(path, info, sizeof(info)) < 0 )
    {
        fprintf(stderr, "sscompile: cannot write %s\n", path);
        ok = 0;
    }
    if( ok && !blob_stat_write(out, dir, scripts, count, entry_count) )
    {
        fprintf(stderr, "sscompile: cannot write %s/%s\n", out, SSC_BLOB_STAT);
        ok = 0;
    }
    return ok;
}

/* ------------------------------------------------------------------ */
/* The build                                                           */
/* ------------------------------------------------------------------ */

static void
id_table_add(struct Build* build, int id, const char* name)
{
    while( id >= build->id_capacity )
    {
        build->id_capacity = build->id_capacity ? build->id_capacity * 2 : 65536;
        build->id_names = (char**)ToriMem_Realloc(
            ToriMem_Compiler(), build->id_names, (size_t)build->id_capacity * sizeof(char*));
        assert(build->id_names);
    }
    while( build->id_count <= id )
        build->id_names[build->id_count++] = NULL;
    assert(!build->id_names[id]);
    build->id_names[id] = ToriMem_Strdup(ToriMem_Compiler(), name);
    if( name[0] )
        map_insert(&build->id_by_name, ssc_hash_str(SSC_HASH_SEED, name), build->id_names[id], id,
                   id_name_equal, build);
}

static int32_t
id_for(struct Build* build, const char* name)
{
    uint64_t hash = ssc_hash_str(SSC_HASH_SEED, name);
    int32_t id = map_find(&build->id_by_name, hash, name, id_name_equal, build);

    if( id >= 0 )
        return id;
    id = build->id_count;
    id_table_add(build, id, name);
    build->ids_new++;
    return id;
}

static const char*
status_label(const struct Unit* unit)
{
    switch( unit->status )
    {
    case UNIT_NEW:
        return "new file";
    case UNIT_EDITED:
        return "edited";
    case UNIT_TOUCHED:
        return "touched, content unchanged";
    default:
        return "unchanged";
    }
}

static int
load_symbols_once(struct Build* build)
{
    if( build->symbols_loaded )
        return 1;
    SSC_SymbolsInit(&build->symbols);
    build->symbols.observe_input = observe_input;
    build->symbols.entry_is_dir = symbols_entry_is_dir;
    build->symbols.observe_context = build;
    if( !build->options->load_symbols(build->options->load_context, &build->symbols) )
        return 0;
    build->symbols.observe_input = NULL;
    build->symbols.entry_is_dir = NULL;
    build->symbols_loaded = 1;
    return 1;
}

/** Print each unit's warnings in unit order, cutting the ambiguous family at
 *  the 20 the old compiler showed (all of them under SSCOMPILE_AMBIGUOUS=all). */
static void
replay_warnings(struct Build* build)
{
    const char* setting = getenv("SSCOMPILE_AMBIGUOUS");
    int show_all = setting && strcmp(setting, "all") == 0;
    int ambiguous = 0;

    for( int u = 0; u < build->unit_count; u++ )
    {
        const struct Buf* warnings = &build->units[u].warnings;
        size_t at = 0;

        while( at < warnings->length )
        {
            const char* line = (const char*)warnings->data + at;
            const char* end = memchr(line, '\n', warnings->length - at);
            size_t length = end ? (size_t)(end - line) + 1 : warnings->length - at;

            at += length;
            if( line[0] == '1' )
            {
                ambiguous++;
                if( !show_all && ambiguous == 20 )
                {
                    fprintf(stderr, "sscompile: further ambiguous names not shown; "
                                    "SSCOMPILE_AMBIGUOUS=all lists every one\n");
                    continue;
                }
                if( !show_all && ambiguous > 20 )
                    continue;
            }
            fwrite(line + 1, 1, length - 1, stderr);
        }
    }
}

static int
compile_unit(struct Build* build, int u, struct SSC_Diag* diag)
{
    struct Unit* unit = &build->units[u];
    int before = SSC_AmbiguousNameCount(build->compiler);
    struct SSVM_Error err;
    int ok;

    unit_clear_output(unit);
    build->current_unit = u;
    /* The blobs record the file relative to the content root (unit->rel, as
     * the manifest spells it): an absolute path made every script's bytes,
     * and the server cache's master index CRC, depend on where the tree was
     * checked out. A file outside the root stays absolute (manifest_path). */
    SSC_SetSourceSpelling(build->compiler, unit->rel);
    memset(diag, 0, sizeof(*diag));
    ok = SSC_CompileFile(build->compiler, unit->path, diag);
    SSC_SetSourceSpelling(build->compiler, "");
    build->current_unit = -1;
    unit->ambiguous = SSC_AmbiguousNameCount(build->compiler) - before;
    if( !ok )
        return 0;

    /* One blob per declared id, in declaration order: what script.dat holds. */
    unit->scripts = (struct UnitScript*)ToriMem_Calloc(
        ToriMem_Compiler(),
        unit->decl_count ? (size_t)unit->decl_count : 1,
        sizeof(struct UnitScript));
    assert(unit->scripts);
    SSVM_ErrorClear(&err);
    for( int d = 0; d < unit->decl_count; d++ )
    {
        const struct SSVM_Script* script;
        struct UnitScript* out;
        size_t needed = 0;

        if( unit->ids[d] < 0 )
            continue;
        out = &unit->scripts[unit->script_count++];
        out->id = unit->ids[d];
        script = SSC_ScriptAt(build->compiler, out->id);
        /* SSC_Write's rule: nothing compiled into the slot is an empty slot. */
        if( script && script->op_count &&
            SSVM_ScriptEncode(script, NULL, 0, &needed, &err) && needed )
        {
            out->blob = (uint8_t*)ToriMem_Alloc(ToriMem_Compiler(), needed);
            assert(out->blob);
            if( !SSVM_ScriptEncode(script, out->blob, needed, &needed, &err) )
            {
                snprintf(diag->file, sizeof(diag->file), "%s", unit->path);
                snprintf(diag->message, sizeof(diag->message), "encoding script %d: %s",
                         out->id, err.message);
                return 0;
            }
            out->length = (uint32_t)needed;
            needed = SSVM_ScriptLocalNamesFormat(script, NULL, 0);
            if( needed )
            {
                out->names = (char*)ToriMem_Alloc(ToriMem_Compiler(), needed + 1);
                assert(out->names);
                SSVM_ScriptLocalNamesFormat(script, out->names, needed + 1);
                out->names_length = (uint32_t)needed;
            }
        }
        out->hash = ssc_hash_bytes(out->blob, out->length, SSC_HASH_SEED);
    }
    return 1;
}

int
SSC_BuildPack(const struct SSC_BuildOptions* options)
{
    struct Build build_storage;
    struct Build* build = &build_storage;
    struct BuildLock lock;
    char state_path[1100];
    char path[1100];
    const char* state_note;
    double t_start = now_seconds();
    double t_walk = 0, t_symbols = 0, t_declare = 0, t_check = 0, t_compile = 0, t_write = 0;
    double t_mark;
    double t_state = 0;
    double t_inputs = 0;
    struct WalkList strong;
    int changed_files = 0;
    int removed_units = 0;
    int removed_scripts = 0;
    const char* changed_inputs[8];
    int changed_input_count = 0;
    int status = 0;
    int compiled = 0;
    int reused = 0;
    int errors = 0;
    int explain_found = 0;
    uint32_t generation;
    int outputs_changed = 0;
    struct SSC_BlobStats blob_stats;

    assert(options);
    assert(options->out);
    assert(options->content_root);
    assert(options->roots);
    assert(options->load_symbols);

    memset(build, 0, sizeof(*build));
    memset(&blob_stats, 0, sizeof(blob_stats));
    build->options = options;
    build->start_ns = wall_ns();
    build->current_unit = -1;
    normal_path(options->content_root, build->content_normal, sizeof(build->content_normal));
    map_init(&build->unit_by_path);
    map_init(&build->id_by_name);
    map_init(&build->query_by_key);
    map_init(&build->input_by_path);
    map_init(&build->entry_kind_by_path);

    /* The output folder is made here, before its lock: a fresh tree (or a
     * session's first compile) has none, and the lock file lives in it. The
     * lock is flock / LockFileEx on that file, which the system releases with
     * the process: a killed compile leaves the file, never a held lock. */
    if( !make_directory(options->out) || !lock_take(&lock, options->out) )
    {
        fprintf(stderr, "sscompile: cannot lock %s/.pack.lock: %s\n", options->out,
                strerror(errno));
        return 2;
    }

    /* --- previous state --- */
    snprintf(state_path, sizeof(state_path), "%s/ssc.state", options->out);
    t_mark = now_seconds();
    state_note = state_read(&build->previous, state_path, options->config_key);
    t_state = now_seconds() - t_mark;
    /* Before any unit is reused or replaced: each id's bytes as the previous
     * build left them in blobs/ (its units' scripts are what it wrote). */
    if( build->previous.loaded && build->previous.id_count > 0 )
    {
        build->previous_blob_count = build->previous.id_count;
        build->previous_blob_hash = (uint64_t*)ToriMem_Calloc(
            ToriMem_Compiler(), (size_t)build->previous_blob_count, sizeof(uint64_t));
        build->previous_blob_known = (uint8_t*)ToriMem_Calloc(
            ToriMem_Compiler(), (size_t)build->previous_blob_count, sizeof(uint8_t));
        assert(build->previous_blob_hash);
        assert(build->previous_blob_known);
        for( int u = 0; u < build->previous.unit_count; u++ )
        {
            const struct Unit* unit = &build->previous.units[u];

            for( int k = 0; k < unit->script_count; k++ )
            {
                const struct UnitScript* script = &unit->scripts[k];

                if( script->length && script->id >= 0 &&
                    script->id < build->previous_blob_count )
                {
                    build->previous_blob_hash[script->id] = script->hash;
                    build->previous_blob_known[script->id] = 1;
                }
            }
        }
        build->previous_blobs_trusted = !options->verify_content;
    }
    if( options->renumber )
    {
        state_free(&build->previous);
        state_note = "--renumber: the ids are numbered afresh";
    }
    if( !options->renumber && build->previous.loaded )
    {
        for( int i = 0; i < build->previous.id_count; i++ )
        {
            if( build->previous.id_names[i][0] )
                id_table_add(build, i, build->previous.id_names[i]);
            else
            {
                id_table_add(build, i, "");
            }
        }
    }
    if( options->full && build->previous.units_valid )
        state_note = "--full: every unit recompiles (ids kept)";
    map_init(&build->previous_input_by_path);
    for( int i = 0; i < build->previous.input_count; i++ )
        map_insert(&build->previous_input_by_path,
                   ssc_hash_str(SSC_HASH_SEED, build->previous.inputs[i].path),
                   build->previous.inputs[i].path, i, previous_input_equal, build);
    for( int i = 0; i < build->previous.unit_count; i++ )
        map_insert(&build->unit_by_path, ssc_hash_str(SSC_HASH_SEED, build->previous.units[i].path),
                   build->previous.units[i].path, i, unit_path_equal, &build->previous);
    /* The previous queries become this build's first ones, same indices. */
    for( int i = 0; i < build->previous.query_count; i++ )
    {
        struct Query* old = &build->previous.queries[i];
        int32_t index = query_intern(build, old->op, old->arg, old->name);

        assert(index == i);
        build->queries[index].digest = old->digest;
    }
    generation = build->previous.generation;

    snprintf(path, sizeof(path), "%s/pack.log", options->out);
    logf_(build, 0, "sscompile pack log: %s\n", options->out);
    if( state_note )
        logf_(build, !options->explain, "sscompile: %s\n", state_note);

    /* --- walk --- */
    t_mark = now_seconds();
    memset(&strong, 0, sizeof(strong));
    for( int i = 0; i < options->source_file_count; i++ )
    {
        struct stat info;
        const char* path = options->source_files[i];

        if( stat(path, &info) != 0 || !S_ISREG(info.st_mode) )
        {
            /* A listed source that is not there is the list being wrong, not
             * a script to skip. */
            fprintf(stderr, "sscompile: --sources names %s, which is not a file\n", path);
            exit(2);
        }
        if( strong.count == strong.capacity )
        {
            strong.capacity = strong.capacity ? strong.capacity * 2 : 64;
            strong.files = (struct WalkFile*)ToriMem_Realloc(
                ToriMem_Compiler(), strong.files, (size_t)strong.capacity * sizeof(*strong.files));
            assert(strong.files);
        }
        strong.files[strong.count].path = ToriMem_Strdup(ToriMem_Compiler(), path);
        assert(strong.files[strong.count].path);
        strong.files[strong.count].size = (int64_t)info.st_size;
        strong.files[strong.count].mtime = stat_mtime_ns(path, &info);
        strong.count++;
    }
    for( int i = 0; options->source_file_count == 0 && i < options->root_count; i++ )
    {
        const char* kept[128];
        int kept_count = 0;

        /* SSC_CompileRoots' rule: every other root is an exclusion too. */
        for( int j = 0; j < options->exclude_count + options->root_count; j++ )
        {
            const char* exclusion = j < options->exclude_count
                                        ? options->excludes[j]
                                        : options->roots[j - options->exclude_count].dir;

            if( path_is_within(options->roots[i].dir, exclusion) )
                continue;
            assert(kept_count < (int)(sizeof(kept) / sizeof(kept[0])));
            kept[kept_count++] = exclusion;
        }
        walk_sources(build, options->roots[i].dir, kept, kept_count, &strong);
    }
    /* An empty list has no array, and qsort's array may not be NULL even for
     * a count of 0. */
    if( strong.count > 0 )
        qsort(strong.files, (size_t)strong.count, sizeof(struct WalkFile), walk_file_compare);

    build->unit_capacity = strong.count;
    build->units = (struct Unit*)ToriMem_Calloc(
        ToriMem_Compiler(),
        build->unit_capacity ? (size_t)build->unit_capacity : 1,
        sizeof(struct Unit));
    assert(build->units);
    {
        struct WalkList* list = &strong;

        for( int i = 0; i < list->count; i++ )
        {
            struct Unit* unit = &build->units[build->unit_count++];
            const char* file = list->files[i].path;
            int32_t found = build->previous.units_valid
                                ? map_find(&build->unit_by_path, ssc_hash_str(SSC_HASH_SEED, file),
                                           file, unit_path_equal, &build->previous)
                                : -1;

            unit->path = list->files[i].path;
            list->files[i].path = NULL;
            unit->rel = manifest_path(build->content_normal, unit->path);
            unit->size = list->files[i].size;
            unit->mtime = list->files[i].mtime;
            unit->why_query = -1;
            if( found >= 0 )
            {
                struct Unit* old = &build->previous.units[found];

                unit->previous_size = old->size;
                if( !options->verify_content && old->size == unit->size &&
                    old->mtime == unit->mtime )
                {
                    unit->hash = old->hash;
                    unit->status = UNIT_UNCHANGED;
                }
                else
                {
                    int ok;

                    unit->hash = hash_file(unit->path, &ok);
                    unit->status = ok && unit->hash == old->hash
                                       ? UNIT_TOUCHED
                                       : UNIT_EDITED;
                }
                if( unit->status != UNIT_EDITED )
                {
                    unit_adopt(unit, old);
                    unit->ids = old->ids; /* checked against this build's ids below */
                    old->ids = NULL;
                }
                else
                {
                    unit->rev = old->rev;
                }
                /* Claimed: whatever is left unclaimed was removed. */
                old->path[0] = '\0';
            }
            else
            {
                int ok;

                unit->hash = hash_file(unit->path, &ok);
                unit->status = UNIT_NEW;
            }
            if( unit->status == UNIT_EDITED || unit->status == UNIT_NEW )
                changed_files++;
        }
    }
    ToriMem_Free(ToriMem_Compiler(), strong.files);
    for( int i = 0; i < build->previous.unit_count; i++ )
    {
        const struct Unit* old = &build->previous.units[i];

        if( old->path[0] )
        {
            removed_units++;
            for( int s = 0; s < old->script_count; s++ )
                removed_scripts++;
            logf_(build, !options->explain, "removed   %s — %d script id(s) retired\n", old->rel,
                  old->script_count);
        }
    }
    t_walk = now_seconds() - t_mark;
    t_mark = now_seconds();
    if( build->previous.units_valid )
        changed_input_count = inputs_changed(build, changed_inputs, 8);
    t_inputs = now_seconds() - t_mark;

    /* --- the no-op path: nothing to load, nothing to ask --- */
    if( build->previous.units_valid && !options->full && !options->explain && !options->dry_run &&
        changed_files == 0 && removed_units == 0 && changed_input_count == 0 )
    {
        struct stat info;
        int outputs_ok = 1;

        snprintf(path, sizeof(path), "%s/script.dat", options->out);
        outputs_ok = stat(path, &info) == 0 && (int64_t)info.st_size == build->previous.dat_size;
        snprintf(path, sizeof(path), "%s/script.idx", options->out);
        outputs_ok = outputs_ok && stat(path, &info) == 0 &&
                     (int64_t)info.st_size == build->previous.idx_size;
        snprintf(path, sizeof(path), "%s/pack.manifest", options->out);
        outputs_ok = outputs_ok && stat(path, &info) == 0;
        snprintf(path, sizeof(path), "%s/script.dbg", options->out);
        outputs_ok = outputs_ok && stat(path, &info) == 0;
        snprintf(path, sizeof(path), "%s/%s", options->out, SSC_BLOB_PACK);
        outputs_ok = outputs_ok && stat(path, &info) == 0;
        snprintf(path, sizeof(path), "%s/%s", options->out, SSC_BLOB_INFO);
        outputs_ok = outputs_ok && stat(path, &info) == 0;
        if( outputs_ok )
        {
            int touched = 0;

            for( int u = 0; u < build->unit_count; u++ )
            {
                touched += build->units[u].status == UNIT_TOUCHED;
                logf_(build, options->verbose, "reused    %s — %s\n", build->units[u].rel,
                      status_label(&build->units[u]));
            }
            replay_warnings(build);
            /* Inputs are carried over unchanged; mtimes of touched units are
             * refreshed so the next check does not hash them again. */
            build->inputs = build->previous.inputs;
            build->input_count = build->previous.input_count;
            build->previous.inputs = NULL;
            build->previous.input_count = 0;
            if( touched )
            {
                for( int i = 0; i < build->query_count; i++ )
                {
                    build->queries[i].now = build->queries[i].digest;
                    build->queries[i].evaluated = 1;
                }
                state_write(build, state_path, generation, build->previous.dat_size,
                            build->previous.dat_hash, build->previous.idx_size,
                            build->previous.idx_hash);
            }
            logf_(build, 1,
                  "sscompile: up to date — 0 compiled, %d reused, %d touched; %d script ids -> "
                  "%s/script.dat [state %.2fs, walk %.2fs, inputs %.2fs; total %.2fs]\n",
                  build->unit_count, touched, build->id_count, options->out, t_state, t_walk,
                  t_inputs, now_seconds() - t_start);
            snprintf(path, sizeof(path), "%s/pack.log", options->out);
            write_file_atomic(path, build->log_text.data, build->log_text.length);
            touch_outputs(options->out);
            goto done;
        }
        logf_(build, 1, "sscompile: the outputs in %s are missing or were replaced; rewriting\n",
              options->out);
    }

    /* --- symbols --- */
    t_mark = now_seconds();
    if( !load_symbols_once(build) )
    {
        status = 1;
        goto done;
    }
    t_symbols = now_seconds() - t_mark;

    /* --- declare: every unit's names, at their stable ids --- */
    t_mark = now_seconds();
    build->compiler = SSC_New(&build->symbols);
    assert(build->compiler);
    for( int u = 0; u < build->unit_count && !errors; u++ )
    {
        struct Unit* unit = &build->units[u];
        struct SSC_Diag diag;

        memset(&diag, 0, sizeof(diag));
        if( !unit->decls )
        {
            if( !SSC_ScanDeclarations(unit->path, &unit->decls, &unit->decl_count, &diag) )
            {
                fprintf(stderr, "sscompile: %s\n", diag.message);
                errors++;
                break;
            }
            ToriMem_Free(ToriMem_Compiler(), unit->ids);
            unit->ids = NULL;
        }
        {
            int32_t* ids = (int32_t*)ToriMem_Alloc(
                ToriMem_Compiler(),
                (unit->decl_count ? (size_t)unit->decl_count : 1) * sizeof(int32_t));
            int moved = 0;

            assert(ids);
            for( int d = 0; d < unit->decl_count; d++ )
            {
                int prepared = SSC_DeclarePrepare(build->compiler, &unit->decls[d], unit->path,
                                                  &diag);

                if( prepared < 0 )
                {
                    fprintf(stderr, "%s:%d: %s\n", diag.file, diag.line, diag.message);
                    errors++;
                    break;
                }
                ids[d] = id_for(build, unit->decls[d].name);
                if( !SSC_DeclareAt(build->compiler, &unit->decls[d], ids[d]) )
                {
                    errors++;
                    break;
                }
            }
            /* A reused unit whose names now sit at other ids compiles
             * again. */
            if( unit->ids && !errors )
            {
                for( int d = 0; d < unit->decl_count; d++ )
                    moved |= unit->ids[d] != ids[d];
            }
            ToriMem_Free(ToriMem_Compiler(), unit->ids);
            unit->ids = ids;
            if( moved )
                unit->dirty = 1;
        }
    }
    if( errors )
    {
        status = 1;
        goto done;
    }
    SSC_DeclareTableSize(build->compiler, build->id_count);
    t_declare = now_seconds() - t_mark;

    /* --- check: ask every recorded question again --- */
    t_mark = now_seconds();
    for( int i = 0; i < build->query_count; i++ )
    {
        struct Query* q = &build->queries[i];

        q->now = query_answer(build, q);
        q->evaluated = 1;
        q->changed = q->now != q->digest;
    }
    for( int u = 0; u < build->unit_count; u++ )
    {
        struct Unit* unit = &build->units[u];

        if( unit->status == UNIT_EDITED || unit->status == UNIT_NEW || options->full ||
            !build->previous.units_valid )
            unit->dirty = 1;
        for( int q = 0; q < unit->query_count; q++ )
        {
            if( build->queries[unit->queries[q]].changed )
            {
                if( unit->why_query < 0 )
                    unit->why_query = (int32_t)unit->queries[q];
                unit->changed_answers++;
                unit->dirty = 1;
            }
        }
    }
    t_check = now_seconds() - t_mark;

    if( options->explain || options->dry_run )
    {
        for( int u = 0; u < build->unit_count; u++ )
        {
            struct Unit* unit = &build->units[u];
            char why[512];

            if( options->explain && !strstr(unit->path, options->explain) &&
                !strstr(unit->rel, options->explain) )
                continue;
            explain_found++;
            if( !unit->dirty )
            {
                printf("fresh     %s — content hash %016llx and all %d recorded answer(s) "
                       "unchanged\n",
                       unit->rel, (unsigned long long)unit->hash, unit->query_count);
                continue;
            }
            if( unit->status == UNIT_EDITED || unit->status == UNIT_NEW )
                snprintf(why, sizeof(why), "%s (size %lld -> %lld)", status_label(unit),
                         (long long)unit->previous_size, (long long)unit->size);
            else if( unit->why_query >= 0 )
                snprintf(why, sizeof(why), "%d of %d recorded answer(s) changed",
                         unit->changed_answers, unit->query_count);
            else
                snprintf(why, sizeof(why), "%s", state_note ? state_note : "configuration");
            printf("stale     %s — %s\n", unit->rel, why);
            if( options->explain && unit->why_query >= 0 )
            {
                for( int q = 0; q < unit->query_count; q++ )
                {
                    const struct Query* query = &build->queries[unit->queries[q]];
                    char described[512];

                    if( !query->changed )
                        continue;
                    describe_query(build, query, described, sizeof(described));
                    printf("            answer changed: %s\n", described);
                }
            }
        }
        if( options->explain && !explain_found )
        {
            int hit = 0;

            for( int i = 0; i < build->previous.input_count; i++ )
            {
                if( strstr(build->previous.inputs[i].rel, options->explain) )
                {
                    printf("input     %s — read by the symbol loader; a change to it recompiles "
                           "only the units whose recorded answers it moves\n",
                           build->previous.inputs[i].rel);
                    hit = 1;
                }
            }
            if( !hit )
            {
                printf("sscompile: %s is no unit or input of %s\n", options->explain, options->out);
                status = 2;
            }
        }
        goto done;
    }

    /* --- compile the dirty units --- */
    t_mark = now_seconds();
    SSC_SetObserver(build->compiler, observe_query, build);
    SSC_SetWarningSink(build->compiler, warning_sink, build);
    for( int u = 0; u < build->unit_count; u++ )
    {
        struct Unit* unit = &build->units[u];
        struct SSC_Diag diag;
        char why[600];

        if( !unit->dirty )
        {
            reused++;
            logf_(build, options->verbose, "reused    %s — %s\n", unit->rel, status_label(unit));
            continue;
        }
        if( unit->status == UNIT_EDITED || unit->status == UNIT_NEW )
            snprintf(why, sizeof(why), "%s", status_label(unit));
        else if( unit->why_query >= 0 )
        {
            char described[512];

            describe_query(build, &build->queries[unit->why_query], described, sizeof(described));
            snprintf(why, sizeof(why), "answer changed: %s%s", described,
                     unit->changed_answers > 1 ? " (and more)" : "");
        }
        else
            snprintf(why, sizeof(why), "%s", state_note ? "full build" : "ids moved");
        if( !compile_unit(build, u, &diag) )
        {
            if( diag.file[0] )
                fprintf(stderr, "%s:%d: %s\n", diag.file, diag.line, diag.message);
            else
                fprintf(stderr, "sscompile: %s: %s\n", unit->path, diag.message);
            errors++;
            continue;
        }
        unit->compiled = 1;
        compiled++;
        /* A rebuild over a fresh state is every unit; one line each would be
         * the whole tree, so only incremental compiles name their units. */
        logf_(build, options->verbose || build->previous.units_valid, "compiled  %s — %s\n",
              unit->rel, why);
    }
    SSC_SetObserver(build->compiler, NULL, NULL);
    SSC_SetWarningSink(build->compiler, NULL, NULL);
    t_compile = now_seconds() - t_mark;
    replay_warnings(build);
    if( errors )
    {
        fprintf(stderr, "sscompile: %d unit(s) failed to compile; the pack in %s is unchanged\n",
                errors, options->out);
        status = 1;
        goto done;
    }

    /* --- write --- */
    t_mark = now_seconds();
    {
        struct Buf dat;
        struct Buf idx;
        struct Buf manifest;
        const struct UnitScript** by_id = (const struct UnitScript**)ToriMem_Calloc(
            ToriMem_Compiler(), (size_t)build->id_count + 1, sizeof(*by_id));
        int32_t* unit_of = (int32_t*)ToriMem_Alloc(
            ToriMem_Compiler(), ((size_t)build->id_count + 1) * sizeof(int32_t));
        int ambiguous = 0;
        int script_total = 0;
        uint64_t dat_hash;
        uint64_t idx_hash;
        int64_t dat_size;
        int64_t idx_size;
        uint32_t* old_rev = (uint32_t*)ToriMem_Calloc(
            ToriMem_Compiler(), (size_t)build->id_count + 1, sizeof(uint32_t));
        uint64_t* old_hash = (uint64_t*)ToriMem_Calloc(
            ToriMem_Compiler(), (size_t)build->id_count + 1, sizeof(uint64_t));

        assert(by_id);
        assert(unit_of);
        assert(old_rev);
        assert(old_hash);
        /* What each id held last time, for the per-script revision. */
        for( int i = 0; i < build->previous.unit_count; i++ )
        {
            const struct Unit* old = &build->previous.units[i];

            for( int s = 0; s < old->script_count; s++ )
            {
                if( old->scripts[s].id >= 0 && old->scripts[s].id < build->id_count )
                {
                    old_rev[old->scripts[s].id] = old->scripts[s].rev;
                    old_hash[old->scripts[s].id] = old->scripts[s].hash;
                }
            }
        }
        for( int u = 0; u < build->unit_count; u++ )
        {
            const struct Unit* unit = &build->units[u];

            for( int s = 0; s < unit->script_count; s++ )
            {
                if( unit->scripts[s].rev == 0 || unit->compiled )
                {
                    uint32_t rev = old_rev[unit->scripts[s].id];

                    ((struct UnitScript*)&unit->scripts[s])->rev =
                        (rev && old_hash[unit->scripts[s].id] == unit->scripts[s].hash) ? rev
                                                                                         : rev + 1;
                }
            }
        }
        for( int i = 0; i <= build->id_count; i++ )
            unit_of[i] = -1;
        for( int u = 0; u < build->unit_count; u++ )
        {
            struct Unit* unit = &build->units[u];
            int changed = unit->status != UNIT_UNCHANGED && unit->status != UNIT_TOUCHED;

            ambiguous += unit->ambiguous;
            for( int s = 0; s < unit->script_count; s++ )
            {
                by_id[unit->scripts[s].id] = &unit->scripts[s];
                unit_of[unit->scripts[s].id] = u;
                changed |= unit->scripts[s].rev != old_rev[unit->scripts[s].id];
            }
            if( unit->compiled && changed )
                unit->rev++;
            if( !unit->rev )
                unit->rev = 1;
        }
        ToriMem_Free(ToriMem_Compiler(), old_rev);
        ToriMem_Free(ToriMem_Compiler(), old_hash);

        memset(&dat, 0, sizeof(dat));
        memset(&idx, 0, sizeof(idx));
        put_be32(&dat, (uint32_t)build->id_count);
        put_be32(&dat, SSVM_COMPILER_VERSION); /* bytes 4..6 zero, 7 the version */
        put_be32(&idx, (uint32_t)build->id_count);
        for( int id = 0; id < build->id_count; id++ )
        {
            const struct UnitScript* script = by_id[id];

            if( !script || !script->length )
            {
                put_be32(&idx, 0);
                continue;
            }
            script_total++;
            put_be32(&idx, script->length);
            buf_put(&dat, script->blob, script->length);
        }
        dat_size = (int64_t)dat.length;
        idx_size = (int64_t)idx.length;
        dat_hash = ssc_hash_bytes(dat.data, dat.length, SSC_HASH_SEED);
        idx_hash = ssc_hash_bytes(idx.data, idx.length, SSC_HASH_SEED);
        /* The generation moves when the pack's content does; the files are
         * rewritten whenever what is on disk is not this content — a state file
         * copied into a fresh directory names outputs that are not there. */
        if( dat_hash != build->previous.dat_hash || idx_hash != build->previous.idx_hash ||
            dat_size != build->previous.dat_size || !build->previous.loaded )
            generation++;
        {
            int ok_dat;
            int ok_idx;
            uint64_t on_disk_dat;
            uint64_t on_disk_idx;

            snprintf(path, sizeof(path), "%s/script.dat", options->out);
            on_disk_dat = hash_file(path, &ok_dat);
            snprintf(path, sizeof(path), "%s/script.idx", options->out);
            on_disk_idx = hash_file(path, &ok_idx);
            outputs_changed = !ok_dat || !ok_idx || on_disk_dat != dat_hash ||
                              on_disk_idx != idx_hash;
        }

        /* The manifest: the server's staleness check and a reload's diff. */
        memset(&manifest, 0, sizeof(manifest));
        buf_printf(&manifest, "torirs-script-pack 1\n");
        buf_printf(&manifest, "# Written by sscompile. docs/serverpack.md describes every line.\n");
        buf_printf(&manifest, "config %016llx\n", (unsigned long long)options->config_key);
        buf_printf(&manifest, "generation %u\n", generation);
        buf_printf(&manifest, "output script.dat %lld %016llx\n", (long long)dat_size,
                   (unsigned long long)dat_hash);
        buf_printf(&manifest, "output script.idx %lld %016llx\n", (long long)idx_size,
                   (unsigned long long)idx_hash);
        for( int i = 0; i < options->root_count; i++ )
        {
            char* rel = manifest_path(build->content_normal, options->roots[i].dir);

            buf_printf(&manifest, "root %s\n", rel);
            ToriMem_Free(ToriMem_Compiler(), rel);
        }
        for( int i = 0; i < options->exclude_count; i++ )
        {
            char* rel = manifest_path(build->content_normal, options->excludes[i]);

            buf_printf(&manifest, "exclude %s\n", rel);
            ToriMem_Free(ToriMem_Compiler(), rel);
        }
        for( int i = 0; i < build->input_count; i++ )
        {
            const struct Input* input = &build->inputs[i];

            if( input->is_dir )
                continue;
            buf_printf(&manifest, "input %lld %lld %016llx %s\n", (long long)input->size,
                       (long long)racy_smudged(input->mtime, build->start_ns),
                       (unsigned long long)input->hash, input->rel);
        }
        for( int u = 0; u < build->unit_count; u++ )
        {
            const struct Unit* unit = &build->units[u];

            buf_printf(&manifest, "unit %lld %lld %016llx %u %s\n", (long long)unit->size,
                       (long long)racy_smudged(unit->mtime, build->start_ns),
                       (unsigned long long)unit->hash, unit->rev, unit->rel);
        }
        for( int id = 0; id < build->id_count; id++ )
        {
            const struct UnitScript* script = by_id[id];

            if( script && script->length )
                buf_printf(&manifest, "script %d %016llx %u %d %s\n", id,
                           (unsigned long long)script->hash, script->rev, unit_of[id],
                           build->id_names[id]);
            else if( build->id_names[id] && build->id_names[id][0] && unit_of[id] < 0 )
                buf_printf(&manifest, "retired %d %s\n", id, build->id_names[id]);
        }

        if( outputs_changed )
        {
            snprintf(path, sizeof(path), "%s/script.dat", options->out);
            if( !write_file_atomic(path, dat.data, dat.length) )
                status = 2;
            snprintf(path, sizeof(path), "%s/script.idx", options->out);
            if( !status && !write_file_atomic(path, idx.data, idx.length) )
                status = 2;
        }
        /* The debugger's sidecar: every script's local names. Written every
         * build -- it is small, and the server reads it only when present. */
        {
            struct Buf dbg;

            memset(&dbg, 0, sizeof(dbg));
            buf_printf(&dbg, "torirs-script-dbg 1\n");
            for( int id = 0; id < build->id_count; id++ )
            {
                const struct UnitScript* script = by_id[id];

                if( script && script->length && script->names_length )
                    buf_printf(&dbg, "%d\t%s\n", id, script->names);
            }
            snprintf(path, sizeof(path), "%s/script.dbg", options->out);
            if( !status && !write_file_atomic(path, dbg.data, dbg.length) )
                status = 2;
            ToriMem_Free(ToriMem_Compiler(), dbg.data);
        }
        /* The same scripts as blobs, for the server's packer. */
        if( !status )
        {
            struct SSC_BlobScript* blobs = (struct SSC_BlobScript*)ToriMem_Alloc(
                ToriMem_Compiler(), ((size_t)build->id_count + 1) * sizeof(*blobs));
            int blob_count = 0;

            assert(blobs);
            for( int id = 0; id < build->id_count; id++ )
            {
                const struct UnitScript* script = by_id[id];

                if( !script || !script->length )
                    continue;
                blobs[blob_count].id = id;
                blobs[blob_count].name = build->id_names[id];
                blobs[blob_count].bytes = script->blob;
                blobs[blob_count].length = script->length;
                blobs[blob_count].written_before =
                    id < build->previous_blob_count && build->previous_blob_known[id] &&
                    build->previous_blob_hash[id] == script->hash;
                blob_count++;
            }
            if( !SSC_BlobsWrite(options->out, blobs, blob_count, build->id_count,
                                SSVM_COMPILER_VERSION, build->previous_blobs_trusted,
                                &blob_stats) )
                status = 2;
            ToriMem_Free(ToriMem_Compiler(), blobs);
        }
        snprintf(path, sizeof(path), "%s/pack.manifest", options->out);
        if( !status && !write_file_atomic(path, manifest.data, manifest.length) )
            status = 2;
        if( !status && !state_write(build, state_path, generation, dat_size, dat_hash, idx_size,
                                    idx_hash) )
            status = 2;
        if( status )
            fprintf(stderr, "sscompile: cannot write the pack into %s\n", options->out);
        ToriMem_Free(ToriMem_Compiler(), dat.data);
        ToriMem_Free(ToriMem_Compiler(), idx.data);
        ToriMem_Free(ToriMem_Compiler(), manifest.data);
        ToriMem_Free(ToriMem_Compiler(), by_id);
        ToriMem_Free(ToriMem_Compiler(), unit_of);
        t_write = now_seconds() - t_mark;

        if( !status )
        {
            if( changed_input_count )
            {
                logf_(build, 1, "sscompile: %d symbol input(s) changed, e.g. %s\n",
                      changed_input_count, changed_inputs[0]);
            }
            logf_(build, 1,
                  "sscompile: %d compiled, %d reused, %d removed; %d scripts in %d ids (%d new, "
                  "%d retired) -> %s/script.dat%s\n",
                  compiled, reused, removed_units, script_total, build->id_count, build->ids_new,
                  build->id_count - script_total - 0, options->out,
                  outputs_changed ? "" : " (unchanged)");
            logf_(build, 1, "  blobs: %d written, %d unchanged, %d removed -> %s/%s\n",
                  blob_stats.written, blob_stats.unchanged, blob_stats.removed, options->out,
                  SSC_BLOB_DIR);
            if( ambiguous )
                logf_(build, 1, "  %d bare name(s) resolved by namespace sort order alone\n",
                      ambiguous);
            logf_(build, 1,
                  "  phases: walk %.2fs, symbols %.2fs, declare %.2fs, check %.2fs, compile "
                  "%.2fs, write %.2fs; total %.2fs; log %s/pack.log\n",
                  t_walk, t_symbols, t_declare, t_check, t_compile, t_write,
                  now_seconds() - t_start, options->out);
        }
    }
    snprintf(path, sizeof(path), "%s/pack.log", options->out);
    write_file_atomic(path, build->log_text.data, build->log_text.length);
    if( !status )
        touch_outputs(options->out);

done:
    (void)removed_scripts;
    if( status == 0 && options->unchanged_stamp && !options->dry_run && !options->explain )
        unchanged_stamp_write(build, options);
    lock_release(&lock);
    if( build->compiler )
        SSC_Free(build->compiler);
    if( build->symbols_loaded )
        SSC_SymbolsFree(&build->symbols);
    for( int u = 0; u < build->unit_count; u++ )
        unit_free(&build->units[u]);
    ToriMem_Free(ToriMem_Compiler(), build->units);
    for( int i = 0; i < build->id_count; i++ )
        ToriMem_Free(ToriMem_Compiler(), build->id_names[i]);
    ToriMem_Free(ToriMem_Compiler(), build->id_names);
    for( int i = 0; i < build->query_count; i++ )
        ToriMem_Free(ToriMem_Compiler(), build->queries[i].name);
    ToriMem_Free(ToriMem_Compiler(), build->queries);
    for( int i = 0; i < build->input_count; i++ )
    {
        ToriMem_Free(ToriMem_Compiler(), build->inputs[i].path);
        ToriMem_Free(ToriMem_Compiler(), build->inputs[i].rel);
    }
    ToriMem_Free(ToriMem_Compiler(), build->inputs);
    for( int i = 0; i < build->walked_count; i++ )
        free(build->walked[i]);
    free(build->walked);
    ToriMem_Free(ToriMem_Compiler(), build->log_text.data);
    map_free(&build->unit_by_path);
    map_free(&build->id_by_name);
    map_free(&build->query_by_key);
    map_free(&build->input_by_path);
    map_free(&build->previous_input_by_path);
    for( int i = 0; i < build->entry_kind_count; i++ )
        ToriMem_Free(ToriMem_Compiler(), build->entry_kinds[i].path);
    ToriMem_Free(ToriMem_Compiler(), build->entry_kinds);
    map_free(&build->entry_kind_by_path);
    state_free(&build->previous);
    ToriMem_Free(ToriMem_Compiler(), build->previous_blob_hash);
    ToriMem_Free(ToriMem_Compiler(), build->previous_blob_known);
    return status;
}

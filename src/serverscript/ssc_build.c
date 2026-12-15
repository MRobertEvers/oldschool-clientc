/*
 * The incremental script pack build. See ssc_build.h for the contract and
 * docs/serverpack.md for the design and the measurements behind it.
 */

#include "ssc_build.h"
#include "ssc_service.h"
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
SSC_BuildFileHash(
    const char* path,
    int* ok)
{
    assert(path);
    assert(ok);
    return hash_file(path, ok);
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

    /* The resident service (ssc_service.h): this unit's manifest rows as last
     * answered, whether its unit row's mtime was smudged then (it is asked
     * again by every build until it is not), and when its bytes were read (0:
     * this build's start). */
    char* row;
    size_t row_length;
    int row_smudged;
    int64_t read_ns;
    /* The mtime the manifest states for it: its mtime when the manifest was
     * last written (a build that only finds touched files writes none). */
    int64_t manifest_mtime;
};

struct Input
{
    char* path; /* as opened */
    char* rel;
    int is_dir;
    int64_t size;
    int64_t mtime;
    uint64_t hash;
    /* The mtime the manifest states for it (Unit.manifest_mtime). */
    int64_t manifest_mtime;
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
    /* The unit compiling (observe_query and warning_sink record into it), and
     * that compile's own number: a query records once per compile, and a
     * resident build reuses unit indices across builds, so the dedup stamp is
     * the compile, not the unit's place. */
    struct Unit* compiling;
    int32_t compile_stamp;

    FILE* log;
    struct Buf log_text;
    /* Where what sscompile prints goes: NULL, the process's stdout and stderr
     * (the command line); else this buffer, in order (the resident service,
     * whose caller's stdout is a protocol). */
    struct Buf* say_text;

    /* What the outputs are made of, after build_commit (the write section):
     * per id the script holding it (NULL: none) and its unit's place (-1:
     * none), the pack's generation and script.dat / script.idx stamps. */
    const struct UnitScript** by_id;
    int32_t* unit_of;
    int by_id_capacity;
    uint32_t generation;
    int64_t dat_size;
    uint64_t dat_hash;
    int64_t idx_size;
    uint64_t idx_hash;
    /* The start of the build that last wrote the manifest: what its mtimes
     * are smudged against (racy_smudged). */
    int64_t manifest_ns;
    /* The lock on the output folder, taken by build_pack. */
    struct BuildLock lock;
    int locked;
};

static void
say(struct Build* build, int to_stderr, const char* fmt, ...)
{
    va_list args;
    char line[4096];

    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    if( build->say_text )
        buf_put(build->say_text, line, strlen(line));
    else
        fputs(line, to_stderr ? stderr : stdout);
}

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
        say(build, 0, "%s", line);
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
    ToriMem_Free(ToriMem_Compiler(), unit->row);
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
        buf_u64(&buf, (uint64_t)racy_smudged(unit->mtime, unit->read_ns ? unit->read_ns : build->start_ns));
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
inputs_changed(struct Build* build, const struct Input* inputs, int input_count, const char** changed, int max)
{
    int count = 0;
#ifdef _WIN32
    struct InputListing* listings = NULL;
    int listing_count = 0;
    int listing_capacity = 0;
#endif

    for( int i = 0; i < input_count; i++ )
    {
        const struct Input* input = &inputs[i];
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

    if( !build->compiling )
        return;
    index = query_intern(build, op, arg, name);
    q = &build->queries[index];
    if( !q->evaluated )
    {
        q->now = query_answer(build, q);
        q->evaluated = 1;
    }
    if( q->stamp == build->compile_stamp )
        return;
    q->stamp = build->compile_stamp;
    unit = build->compiling;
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

    assert(build->compiling);
    unit = build->compiling;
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

/* scripts.pack's comment lines; a `<id> = <name>` line per script follows. */
static void
scripts_pack_head(struct Buf* pack)
{
    buf_printf(pack, "; Written by sscompile: the server cache's scripts index\n"
                     "; (docs/PACK_REVCONFIG.md, \"Scripts\"). `<script id> = <name>`, every id\n"
                     "; the compiler's; the bytes are %s/<script id>. Do not edit.\n",
               SSC_BLOB_DIR);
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
    scripts_pack_head(&pack);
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

static void
say_text(void* context, int to_stderr, const char* text)
{
    say((struct Build*)context, to_stderr, "%s", text);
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
    if( !build->options->load_symbols(build->options->load_context, &build->symbols, say_text, build) )
    {
        SSC_SymbolsFree(&build->symbols);
        return 0;
    }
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
                    say(build, 1, "sscompile: further ambiguous names not shown; "
                                  "SSCOMPILE_AMBIGUOUS=all lists every one\n");
                    continue;
                }
                if( !show_all && ambiguous > 20 )
                    continue;
            }
            say(build, 1, "%.*s", (int)(length - 1), line + 1);
        }
    }
}

static int
compile_unit(struct Build* build, struct Unit* unit, struct SSC_Diag* diag)
{
    int before = SSC_AmbiguousNameCount(build->compiler);
    struct SSVM_Error err;
    int ok;

    unit_clear_output(unit);
    /* A resident compiler still holds whatever these ids compiled to last
     * time; a header that compiles to nothing must read as nothing, as it
     * does in a fresh compiler. */
    for( int d = 0; d < unit->decl_count; d++ )
    {
        if( unit->ids[d] >= 0 )
            SSC_ScriptRelease(build->compiler, unit->ids[d]);
    }
    build->compiling = unit;
    build->compile_stamp++;
    /* The blobs record the file relative to the content root (unit->rel, as
     * the manifest spells it): an absolute path made every script's bytes,
     * and the server cache's master index CRC, depend on where the tree was
     * checked out. A file outside the root stays absolute (manifest_path). */
    SSC_SetSourceSpelling(build->compiler, unit->rel);
    memset(diag, 0, sizeof(*diag));
    ok = SSC_CompileFile(build->compiler, unit->path, diag);
    SSC_SetSourceSpelling(build->compiler, "");
    build->compiling = NULL;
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
    /* The bytes are the unit's now; the compiled form is not read again. */
    for( int d = 0; d < unit->decl_count; d++ )
    {
        if( unit->ids[d] >= 0 )
            SSC_ScriptRelease(build->compiler, unit->ids[d]);
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* What the outputs are made of                                        */
/* ------------------------------------------------------------------ */

/** Per id, the script holding it and its unit's place (build->by_id,
 *  build->unit_of), from the units as they are now. */
static void
build_index(struct Build* build)
{
    if( build->by_id_capacity < build->id_count + 1 )
    {
        build->by_id_capacity = build->id_count + 1 + (build->id_count + 1) / 4;
        build->by_id = (const struct UnitScript**)ToriMem_Realloc(
            ToriMem_Compiler(), (void*)build->by_id, (size_t)build->by_id_capacity * sizeof(*build->by_id));
        build->unit_of = (int32_t*)ToriMem_Realloc(
            ToriMem_Compiler(), build->unit_of, (size_t)build->by_id_capacity * sizeof(*build->unit_of));
        assert(build->by_id);
        assert(build->unit_of);
    }
    for( int i = 0; i <= build->id_count; i++ )
    {
        build->by_id[i] = NULL;
        build->unit_of[i] = -1;
    }
    for( int u = 0; u < build->unit_count; u++ )
    {
        const struct Unit* unit = &build->units[u];

        for( int s = 0; s < unit->script_count; s++ )
        {
            build->by_id[unit->scripts[s].id] = &unit->scripts[s];
            build->unit_of[unit->scripts[s].id] = u;
        }
    }
}

/*
 * The per-script and per-unit revisions, against what each id held before
 * (`old_rev` / `old_hash`, id_count + 1 entries): a compiled script keeps its
 * revision when its bytes did not move and takes the next one when they did;
 * a compiled unit moves when it was edited or new, or any of its scripts
 * moved.
 */
static void
build_revisions(
    struct Build* build,
    const uint32_t* old_rev,
    const uint64_t* old_hash)
{
    for( int u = 0; u < build->unit_count; u++ )
    {
        struct Unit* unit = &build->units[u];

        for( int s = 0; s < unit->script_count; s++ )
        {
            if( unit->scripts[s].rev == 0 || unit->compiled )
            {
                uint32_t rev = old_rev[unit->scripts[s].id];

                unit->scripts[s].rev =
                    (rev && old_hash[unit->scripts[s].id] == unit->scripts[s].hash) ? rev : rev + 1;
            }
        }
    }
    for( int u = 0; u < build->unit_count; u++ )
    {
        struct Unit* unit = &build->units[u];
        int changed = unit->status != UNIT_UNCHANGED && unit->status != UNIT_TOUCHED;

        for( int s = 0; s < unit->script_count; s++ )
            changed |= unit->scripts[s].rev != old_rev[unit->scripts[s].id];
        if( unit->compiled && changed )
            unit->rev++;
        if( !unit->rev )
            unit->rev = 1;
    }
}

/* The manifest: the server's staleness check and a reload's diff. Its head
 * rows, then a unit row per unit, then a script (or retired) row per id. */
static void
manifest_head(
    struct Build* build,
    struct Buf* manifest)
{
    const struct SSC_BuildOptions* options = build->options;

    buf_printf(manifest, "torirs-script-pack 1\n");
    buf_printf(manifest, "# Written by sscompile. docs/serverpack.md describes every line.\n");
    buf_printf(manifest, "config %016llx\n", (unsigned long long)options->config_key);
    buf_printf(manifest, "generation %u\n", build->generation);
    buf_printf(manifest, "output script.dat %lld %016llx\n", (long long)build->dat_size,
               (unsigned long long)build->dat_hash);
    buf_printf(manifest, "output script.idx %lld %016llx\n", (long long)build->idx_size,
               (unsigned long long)build->idx_hash);
    for( int i = 0; i < options->root_count; i++ )
    {
        char* rel = manifest_path(build->content_normal, options->roots[i].dir);

        buf_printf(manifest, "root %s\n", rel);
        ToriMem_Free(ToriMem_Compiler(), rel);
    }
    for( int i = 0; i < options->exclude_count; i++ )
    {
        char* rel = manifest_path(build->content_normal, options->excludes[i]);

        buf_printf(manifest, "exclude %s\n", rel);
        ToriMem_Free(ToriMem_Compiler(), rel);
    }
    for( int i = 0; i < build->input_count; i++ )
    {
        const struct Input* input = &build->inputs[i];

        if( input->is_dir )
            continue;
        buf_printf(manifest, "input %lld %lld %016llx %s\n", (long long)input->size,
                   (long long)racy_smudged(input->manifest_mtime, build->manifest_ns),
                   (unsigned long long)input->hash, input->rel);
    }
}

static void
manifest_unit_row(
    struct Build* build,
    const struct Unit* unit,
    struct Buf* manifest)
{
    buf_printf(manifest, "unit %lld %lld %016llx %u %s\n", (long long)unit->size,
               (long long)racy_smudged(unit->manifest_mtime, build->manifest_ns),
               (unsigned long long)unit->hash, unit->rev, unit->rel);
}

/** Id `id`'s row: `script` when it holds one, `retired` when its name is held
 *  by no unit, nothing otherwise. 1 when a row was written. */
static int
manifest_id_row(
    struct Build* build,
    int id,
    struct Buf* manifest)
{
    const struct UnitScript* script = build->by_id[id];

    if( script && script->length )
    {
        buf_printf(manifest, "script %d %016llx %u %d %s\n", id, (unsigned long long)script->hash,
                   script->rev, build->unit_of[id], build->id_names[id]);
        return 1;
    }
    if( build->id_names[id] && build->id_names[id][0] && build->unit_of[id] < 0 )
    {
        buf_printf(manifest, "retired %d %s\n", id, build->id_names[id]);
        return 1;
    }
    return 0;
}

static void
manifest_text(
    struct Build* build,
    struct Buf* manifest)
{
    manifest_head(build, manifest);
    for( int u = 0; u < build->unit_count; u++ )
        manifest_unit_row(build, &build->units[u], manifest);
    for( int id = 0; id < build->id_count; id++ )
        manifest_id_row(build, id, manifest);
}

/* The debugger's sidecar: every script's local names. Written every build --
 * it is small, and the server reads it only when present. */
static void
dbg_text(
    struct Build* build,
    struct Buf* dbg)
{
    buf_printf(dbg, "torirs-script-dbg 1\n");
    for( int id = 0; id < build->id_count; id++ )
    {
        const struct UnitScript* script = build->by_id[id];

        if( script && script->length && script->names_length )
            buf_printf(dbg, "%d\t%s\n", id, script->names);
    }
}

static int
build_write_dbg(struct Build* build)
{
    struct Buf dbg;
    char path[1100];
    int ok;

    memset(&dbg, 0, sizeof(dbg));
    dbg_text(build, &dbg);
    snprintf(path, sizeof(path), "%s/script.dbg", build->options->out);
    ok = write_file_atomic(path, dbg.data, dbg.length);
    ToriMem_Free(ToriMem_Compiler(), dbg.data);
    return ok;
}

/* The scripts as blobs, for the server's packer (SSC_BlobsWrite). */
static int
build_write_blobs(
    struct Build* build,
    struct SSC_BlobStats* stats)
{
    struct SSC_BlobScript* blobs = (struct SSC_BlobScript*)ToriMem_Alloc(
        ToriMem_Compiler(), ((size_t)build->id_count + 1) * sizeof(*blobs));
    int blob_count = 0;
    int ok;

    assert(blobs);
    for( int id = 0; id < build->id_count; id++ )
    {
        const struct UnitScript* script = build->by_id[id];

        if( !script || !script->length )
            continue;
        blobs[blob_count].id = id;
        blobs[blob_count].name = build->id_names[id];
        blobs[blob_count].bytes = script->blob;
        blobs[blob_count].length = script->length;
        blobs[blob_count].written_before = id < build->previous_blob_count &&
                                           build->previous_blob_known[id] &&
                                           build->previous_blob_hash[id] == script->hash;
        blob_count++;
    }
    ok = SSC_BlobsWrite(build->options->out, blobs, blob_count, build->id_count, SSVM_COMPILER_VERSION,
                        build->previous_blobs_trusted, stats);
    ToriMem_Free(ToriMem_Compiler(), blobs);
    return ok;
}

/* ------------------------------------------------------------------ */
/* The build                                                           */
/* ------------------------------------------------------------------ */

static void
build_init(
    struct Build* build,
    const struct SSC_BuildOptions* options)
{
    memset(build, 0, sizeof(*build));
    build->options = options;
    build->start_ns = wall_ns();
    normal_path(options->content_root, build->content_normal, sizeof(build->content_normal));
    map_init(&build->unit_by_path);
    map_init(&build->id_by_name);
    map_init(&build->query_by_key);
    map_init(&build->input_by_path);
    map_init(&build->previous_input_by_path);
    map_init(&build->entry_kind_by_path);
}

static void
build_release(struct Build* build)
{
    if( build->locked )
        lock_release(&build->lock);
    build->locked = 0;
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
    ToriMem_Free(ToriMem_Compiler(), (void*)build->by_id);
    ToriMem_Free(ToriMem_Compiler(), build->unit_of);
    memset(build, 0, sizeof(*build));
}

/*
 * The build of SSC_BuildPack. `resident` (the service's open, below): the
 * symbols are loaded and every unit declared even when nothing moved, the
 * outputs are computed but not written, and the build is left whole for the
 * service to keep; it is released by the caller either way.
 */
static int
build_pack(
    struct Build* build,
    int resident)
{
    const struct SSC_BuildOptions* options = build->options;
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
    assert(!resident || !options->explain);
    assert(!resident || !options->dry_run);

    memset(&blob_stats, 0, sizeof(blob_stats));

    /* The output folder is made here, before its lock: a fresh tree (or a
     * session's first compile) has none, and the lock file lives in it. The
     * lock is flock / LockFileEx on that file, which the system releases with
     * the process: a killed compile leaves the file, never a held lock. */
    if( !make_directory(options->out) || !lock_take(&build->lock, options->out) )
    {
        say(build, 1, "sscompile: cannot lock %s/.pack.lock: %s\n", options->out, strerror(errno));
        return 2;
    }
    build->locked = 1;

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
            say(build, 1, "sscompile: --sources names %s, which is not a file\n", path);
            for( int k = 0; k < strong.count; k++ )
                ToriMem_Free(ToriMem_Compiler(), strong.files[k].path);
            ToriMem_Free(ToriMem_Compiler(), strong.files);
            return 2;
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
            logf_(build, !options->explain, "removed   %s — %d script id(s) retired\n", old->rel,
                  old->script_count);
        }
    }
    t_walk = now_seconds() - t_mark;
    t_mark = now_seconds();
    if( build->previous.units_valid )
        changed_input_count =
            inputs_changed(build, build->previous.inputs, build->previous.input_count, changed_inputs, 8);
    t_inputs = now_seconds() - t_mark;

    /* --- the no-op path: nothing to load, nothing to ask --- */
    if( !resident && build->previous.units_valid && !options->full && !options->explain &&
        !options->dry_run && changed_files == 0 && removed_units == 0 && changed_input_count == 0 )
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
                say(build, 1, "sscompile: %s\n", diag.message);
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
                    say(build, 1, "%s:%d: %s\n", diag.file, diag.line, diag.message);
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
        if( !compile_unit(build, unit, &diag) )
        {
            if( diag.file[0] )
                say(build, 1, "%s:%d: %s\n", diag.file, diag.line, diag.message);
            else
                say(build, 1, "sscompile: %s: %s\n", unit->path, diag.message);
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
        say(build, 1, "sscompile: %d unit(s) failed to compile; the pack in %s is unchanged\n",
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
        int ambiguous = 0;
        int script_total = 0;
        uint32_t* old_rev = (uint32_t*)ToriMem_Calloc(
            ToriMem_Compiler(), (size_t)build->id_count + 1, sizeof(uint32_t));
        uint64_t* old_hash = (uint64_t*)ToriMem_Calloc(
            ToriMem_Compiler(), (size_t)build->id_count + 1, sizeof(uint64_t));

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
        build_revisions(build, old_rev, old_hash);
        ToriMem_Free(ToriMem_Compiler(), old_rev);
        ToriMem_Free(ToriMem_Compiler(), old_hash);
        build_index(build);
        for( int u = 0; u < build->unit_count; u++ )
            ambiguous += build->units[u].ambiguous;

        memset(&dat, 0, sizeof(dat));
        memset(&idx, 0, sizeof(idx));
        put_be32(&dat, (uint32_t)build->id_count);
        put_be32(&dat, SSVM_COMPILER_VERSION); /* bytes 4..6 zero, 7 the version */
        put_be32(&idx, (uint32_t)build->id_count);
        for( int id = 0; id < build->id_count; id++ )
        {
            const struct UnitScript* script = build->by_id[id];

            if( !script || !script->length )
            {
                put_be32(&idx, 0);
                continue;
            }
            script_total++;
            put_be32(&idx, script->length);
            buf_put(&dat, script->blob, script->length);
        }
        build->dat_size = (int64_t)dat.length;
        build->idx_size = (int64_t)idx.length;
        build->dat_hash = ssc_hash_bytes(dat.data, dat.length, SSC_HASH_SEED);
        build->idx_hash = ssc_hash_bytes(idx.data, idx.length, SSC_HASH_SEED);
        /* The generation moves when the pack's content does; the files are
         * rewritten whenever what is on disk is not this content — a state file
         * copied into a fresh directory names outputs that are not there. */
        if( build->dat_hash != build->previous.dat_hash || build->idx_hash != build->previous.idx_hash ||
            build->dat_size != build->previous.dat_size || !build->previous.loaded )
            generation++;
        build->generation = generation;
        /* This build writes the manifest: its rows state the mtimes now. */
        build->manifest_ns = build->start_ns;
        for( int u = 0; u < build->unit_count; u++ )
            build->units[u].manifest_mtime = build->units[u].mtime;
        for( int i = 0; i < build->input_count; i++ )
            build->inputs[i].manifest_mtime = build->inputs[i].mtime;
        if( resident )
        {
            ToriMem_Free(ToriMem_Compiler(), dat.data);
            ToriMem_Free(ToriMem_Compiler(), idx.data);
            goto done;
        }
        {
            int ok_dat;
            int ok_idx;
            uint64_t on_disk_dat;
            uint64_t on_disk_idx;

            snprintf(path, sizeof(path), "%s/script.dat", options->out);
            on_disk_dat = hash_file(path, &ok_dat);
            snprintf(path, sizeof(path), "%s/script.idx", options->out);
            on_disk_idx = hash_file(path, &ok_idx);
            outputs_changed = !ok_dat || !ok_idx || on_disk_dat != build->dat_hash ||
                              on_disk_idx != build->idx_hash;
        }

        memset(&manifest, 0, sizeof(manifest));
        manifest_text(build, &manifest);

        if( outputs_changed )
        {
            snprintf(path, sizeof(path), "%s/script.dat", options->out);
            if( !write_file_atomic(path, dat.data, dat.length) )
                status = 2;
            snprintf(path, sizeof(path), "%s/script.idx", options->out);
            if( !status && !write_file_atomic(path, idx.data, idx.length) )
                status = 2;
        }
        if( !status && !build_write_dbg(build) )
            status = 2;
        /* The same scripts as blobs, for the server's packer. */
        if( !status && !build_write_blobs(build, &blob_stats) )
            status = 2;
        snprintf(path, sizeof(path), "%s/pack.manifest", options->out);
        if( !status && !write_file_atomic(path, manifest.data, manifest.length) )
            status = 2;
        if( !status && !state_write(build, state_path, build->generation, build->dat_size,
                                    build->dat_hash, build->idx_size, build->idx_hash) )
            status = 2;
        if( status )
            say(build, 1, "sscompile: cannot write the pack into %s\n", options->out);
        ToriMem_Free(ToriMem_Compiler(), dat.data);
        ToriMem_Free(ToriMem_Compiler(), idx.data);
        ToriMem_Free(ToriMem_Compiler(), manifest.data);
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
    if( !resident && status == 0 && options->unchanged_stamp && !options->dry_run && !options->explain )
        unchanged_stamp_write(build, options);
    return status;
}

int
SSC_BuildPack(const struct SSC_BuildOptions* options)
{
    struct Build build;
    int status;

    build_init(&build, options);
    status = build_pack(&build, 0);
    build_release(&build);
    return status;
}

/* ================================================================== */
/* The resident build (ssc_service.h)                                  */
/* ================================================================== */

/*
 * A service is a build that did not end: build_pack's open left every unit,
 * the id table, the recorded questions, the symbol table and a compiler with
 * every unit declared in memory, and a request changes them exactly as a
 * command-line build over the same tree would have. What the command line
 * re-derives per run (the walk, the declare pass, every question asked again)
 * is replaced by what the request lists: the listed files are read, their
 * declarations swapped in the compiler, the questions whose answers those
 * declarations (or a reloaded symbol table) can move are asked again, and the
 * units that recorded a moved answer compile with the listed ones.
 *
 * Nothing in the kept build changes until every unit compiled: the compiles go
 * into copies (struct Stage), the declarations swapped are logged and swapped
 * back, new ids wait in a pending list, a reloaded symbol table keeps the old
 * one aside. So a failed request leaves the handle as it found it.
 */

struct ResultStore
{
    struct SSC_ServiceResult result;
    struct Buf diagnostics;
    struct SSC_ServiceScript* changed;
    int changed_capacity;
    struct SSC_ServiceRemoved* removed;
    int removed_capacity;
    struct SSC_ServiceUnitRows* units;
    int unit_capacity;
    struct SSC_ServiceDependent* dependents;
    int dependent_capacity;
    const char** ignored;
    int ignored_capacity;
    /* Strings the result owns (gone units' paths, why phrases, ...). */
    char** owned;
    int owned_count;
    int owned_capacity;
};

struct SSC_Service
{
    struct Build build;
    struct SSC_BuildConfig* config;
    /* ssc_service.c's configuration functions (ssc_build.h): called through
     * here so that this file links without that one (the blobs test). */
    struct SSC_BuildConfigCalls calls;
    struct ResultStore store;
    /* Per unit place: by `rel` (the manifest's spelling, what requests name). */
    struct Map unit_by_rel;
    /* Per root: its manifest spelling, to tell a new file's root. */
    char** root_rels;
    int root_rel_count;
    /* The head group's text as last answered (head rows + retired rows). */
    struct Buf head;
    /* script.dat and script.idx as sscompile would write them now, and where
     * each id's bytes start in `dat` (id_count + 1 entries). */
    struct Buf dat;
    struct Buf idx;
    uint32_t* dat_at;
    int dat_at_capacity;
};

enum StageKind
{
    STAGE_EDIT = 1, /* a unit's text moved: new declarations, compiled */
    STAGE_NEW,      /* a new unit, compiled */
    STAGE_DELETE,   /* a unit that is gone */
    STAGE_TOUCH,    /* a unit's mtime moved and its bytes did not */
    STAGE_DEPENDENT /* an answer it recorded moved: compiled, declarations kept */
};

struct Stage
{
    enum StageKind kind;
    /* The unit's place before the request; -1 for a new one. */
    int index;
    /* The unit as it compiles now (EDIT, NEW, DEPENDENT); TOUCH and
     * DEPENDENT also carry the new size and mtime here. */
    struct Unit unit;
    int compile;
    char why[600];
};

struct DeclLog
{
    int32_t id;
    /* 1: declared by this request (undo: undeclare); 0: undeclared by it
     * (undo: declare `decl` again). */
    int declared;
    struct SSC_Decl decl;
};

struct Request
{
    struct Stage* stages;
    int stage_count;
    int stage_capacity;
    struct DeclLog* log;
    int log_count;
    int log_capacity;
    char** pending; /* new names, ids id_count + k */
    int pending_count;
    int pending_capacity;
    char** names;   /* declarations swapped: whose SCRIPT answers to ask again */
    int name_count;
    int name_capacity;
    int symbols_moved;
    int config_moved;
    int config_changed;
    int catch_up;
};

static void*
grow(
    void* array,
    int* capacity,
    int count,
    size_t size)
{
    if( count < *capacity )
        return array;
    while( count >= *capacity )
        *capacity = *capacity ? *capacity * 2 : 16;
    array = ToriMem_Realloc(ToriMem_Compiler(), array, (size_t)*capacity * size);
    assert(array);
    return array;
}

static char*
store_own(
    struct ResultStore* store,
    const char* text)
{
    char* copy = ToriMem_Strdup(ToriMem_Compiler(), text);

    assert(copy);
    store->owned = (char**)grow(store->owned, &store->owned_capacity, store->owned_count, sizeof(char*));
    store->owned[store->owned_count++] = copy;
    return copy;
}

static void
store_reset(struct ResultStore* store)
{
    for( int i = 0; i < store->owned_count; i++ )
        ToriMem_Free(ToriMem_Compiler(), store->owned[i]);
    store->owned_count = 0;
    store->diagnostics.length = 0;
    memset(&store->result, 0, sizeof(store->result));
}

static void
store_free(struct ResultStore* store)
{
    store_reset(store);
    ToriMem_Free(ToriMem_Compiler(), store->owned);
    ToriMem_Free(ToriMem_Compiler(), store->diagnostics.data);
    ToriMem_Free(ToriMem_Compiler(), store->changed);
    ToriMem_Free(ToriMem_Compiler(), store->removed);
    ToriMem_Free(ToriMem_Compiler(), store->units);
    ToriMem_Free(ToriMem_Compiler(), store->dependents);
    ToriMem_Free(ToriMem_Compiler(), (void*)store->ignored);
    memset(store, 0, sizeof(*store));
}

/* The result's lists and diagnostics, pointed at the store's arrays. */
static const struct SSC_ServiceResult*
store_finish(struct ResultStore* store)
{
    buf_u8(&store->diagnostics, 0);
    store->diagnostics.length--;
    store->result.diagnostics = (const char*)store->diagnostics.data;
    store->result.diagnostics_length = store->diagnostics.length;
    store->result.changed = store->changed;
    store->result.removed = store->removed;
    store->result.units = store->units;
    store->result.dependents = store->dependents;
    store->result.ignored = store->ignored;
    return &store->result;
}

static void
store_ignored(
    struct ResultStore* store,
    const char* path)
{
    store->ignored = (const char**)grow((void*)store->ignored, &store->ignored_capacity,
                                        store->result.ignored_count, sizeof(char*));
    store->ignored[store->result.ignored_count++] = store_own(store, path);
}

static void
store_unit_rows(
    struct ResultStore* store,
    const char* path,
    const char* text,
    size_t length)
{
    struct SSC_ServiceUnitRows* rows;

    store->units = (struct SSC_ServiceUnitRows*)grow(store->units, &store->unit_capacity,
                                                     store->result.unit_count, sizeof(*store->units));
    rows = &store->units[store->result.unit_count++];
    rows->path = path;
    rows->text = text;
    rows->length = length;
}

static int
unit_rows_order(const void* a, const void* b)
{
    return strcmp(((const struct SSC_ServiceUnitRows*)a)->path, ((const struct SSC_ServiceUnitRows*)b)->path);
}

static int
unit_rel_equal(void* context, int32_t value, const void* key)
{
    const struct Build* build = (const struct Build*)context;

    return strcmp(build->units[value].rel, (const char*)key) == 0;
}

static void
service_index_units(struct SSC_Service* service)
{
    struct Build* build = &service->build;

    map_free(&service->unit_by_rel);
    map_init(&service->unit_by_rel);
    for( int u = 0; u < build->unit_count; u++ )
        map_insert(&service->unit_by_rel, ssc_hash_str(SSC_HASH_SEED, build->units[u].rel), build->units[u].rel,
                   u, unit_rel_equal, build);
}

static int
service_unit_by_rel(
    struct SSC_Service* service,
    const char* rel)
{
    return map_find(&service->unit_by_rel, ssc_hash_str(SSC_HASH_SEED, rel), rel, unit_rel_equal,
                    &service->build);
}

static void
service_root_rels(struct SSC_Service* service)
{
    struct Build* build = &service->build;

    for( int i = 0; i < service->root_rel_count; i++ )
        ToriMem_Free(ToriMem_Compiler(), service->root_rels[i]);
    ToriMem_Free(ToriMem_Compiler(), service->root_rels);
    service->root_rel_count = build->options->root_count;
    service->root_rels = (char**)ToriMem_Calloc(
        ToriMem_Compiler(), (size_t)(service->root_rel_count ? service->root_rel_count : 1), sizeof(char*));
    assert(service->root_rels);
    for( int i = 0; i < service->root_rel_count; i++ )
        service->root_rels[i] = manifest_path(build->content_normal, build->options->roots[i].dir);
}

/* A requested path as the manifest spells it (relative to the content root). */
static char*
service_rel(
    struct SSC_Service* service,
    const char* given)
{
    char joined[4096];

    if( given[0] == '/' || given[0] == '\\' || (given[0] && given[1] == ':') )
        return manifest_path(service->build.content_normal, given);
    snprintf(joined, sizeof(joined), "%s/%s", service->build.options->content_root, given);
    return manifest_path(service->build.content_normal, joined);
}

/*
 * The path a walk would hand the compiler for the `.rs2` at `rel`, when the
 * configuration compiles it: under a root that the walk enters (no exclusion
 * and no other root takes it, no `.revision` folder and no dot-name on the
 * way), or listed. NULL when it is no unit of this configuration. Malloc'd.
 */
static char*
service_unit_spelling(
    struct SSC_Service* service,
    const char* rel)
{
    const struct SSC_BuildOptions* options = service->build.options;
    size_t length = strlen(rel);

    if( length < 4 || strcmp(rel + length - 4, ".rs2") != 0 )
        return NULL;
    if( options->source_file_count > 0 )
    {
        for( int i = 0; i < options->source_file_count; i++ )
        {
            char* listed = manifest_path(service->build.content_normal, options->source_files[i]);
            int same = strcmp(listed, rel) == 0;

            ToriMem_Free(ToriMem_Compiler(), listed);
            if( same )
                return ToriMem_Strdup(ToriMem_Compiler(), options->source_files[i]);
        }
        return NULL;
    }
    for( int i = 0; i < options->root_count; i++ )
    {
        const char* root_rel = service->root_rels[i];
        size_t root_length = strlen(root_rel);
        char spelled[2048];
        const char* tail;
        int kept = 1;

        if( strncmp(rel, root_rel, root_length) != 0 || rel[root_length] != '/' )
            continue;
        tail = rel + root_length + 1;
        snprintf(spelled, sizeof(spelled), "%s/%s", options->roots[i].dir, tail);
        /* walk_sources' rules, path by path. */
        for( int j = 0; j < options->exclude_count + options->root_count && kept; j++ )
        {
            const char* exclusion = j < options->exclude_count ? options->excludes[j]
                                                               : options->roots[j - options->exclude_count].dir;

            if( path_is_within(options->roots[i].dir, exclusion) )
                continue;
            if( path_is_within(spelled, exclusion) )
                kept = 0;
        }
        for( const char* part = tail; kept && *part; )
        {
            const char* slash = strchr(part, '/');

            if( part[0] == '.' )
                kept = 0;
            if( !slash )
                break;
            {
                char dir[2048];

                snprintf(dir, sizeof(dir), "%s/%.*s", options->roots[i].dir, (int)(slash - tail), tail);
                if( ssc_revision_dir(dir) )
                    kept = 0;
            }
            part = slash + 1;
        }
        if( kept )
            return ToriMem_Strdup(ToriMem_Compiler(), spelled);
    }
    return NULL;
}

static int
name_is_symbol_source(const char* rel)
{
    const char* slash = strrchr(rel, '/');

    return symbol_source_name(slash ? slash + 1 : rel);
}

/* Is `rel` a file the symbol table was loaded from, or one where a loader
 * looked (a folder it listed)? */
static int
service_symbol_input(
    struct SSC_Service* service,
    const char* rel)
{
    struct Build* build = &service->build;
    const char* slash = strrchr(rel, '/');
    size_t dir_length = slash ? (size_t)(slash - rel) : 0;

    for( int i = 0; i < build->input_count; i++ )
    {
        const struct Input* input = &build->inputs[i];

        if( !input->is_dir && strcmp(input->rel, rel) == 0 )
            return 1;
        if( input->is_dir && strlen(input->rel) == dir_length && strncmp(input->rel, rel, dir_length) == 0 &&
            name_is_symbol_source(rel) )
            return 1;
    }
    return 0;
}

static struct Stage*
request_stage(
    struct Request* request,
    enum StageKind kind,
    int index)
{
    struct Stage* stage;

    request->stages =
        (struct Stage*)grow(request->stages, &request->stage_capacity, request->stage_count, sizeof(struct Stage));
    stage = &request->stages[request->stage_count++];
    memset(stage, 0, sizeof(*stage));
    stage->kind = kind;
    stage->index = index;
    stage->unit.why_query = -1;
    return stage;
}

static struct Stage*
request_stage_of(
    struct Request* request,
    int index)
{
    for( int i = 0; i < request->stage_count; i++ )
    {
        if( request->stages[i].index == index && index >= 0 )
            return &request->stages[i];
    }
    return NULL;
}

static void
request_name(
    struct Request* request,
    const char* name)
{
    request->names = (char**)grow(request->names, &request->name_capacity, request->name_count, sizeof(char*));
    request->names[request->name_count++] = (char*)name;
}

/*
 * One `.rs2` the request names (or the catch-up found): what it is now
 * against the unit kept for it. `known` (a stat already made: the walk's)
 * may be NULL.
 */
static void
request_source(
    struct SSC_Service* service,
    struct Request* request,
    const char* rel,
    const struct WalkFile* known)
{
    struct Build* build = &service->build;
    int index = service_unit_by_rel(service, rel);
    char* spelled;
    struct stat info;
    int64_t size = 0;
    int64_t mtime = 0;
    int exists;
    struct Stage* stage;

    if( index >= 0 && request_stage_of(request, index) )
        return;
    for( int i = 0; index < 0 && i < request->stage_count; i++ )
    {
        if( request->stages[i].kind == STAGE_NEW && strcmp(request->stages[i].unit.rel, rel) == 0 )
            return;
    }
    spelled = index >= 0 ? ToriMem_Strdup(ToriMem_Compiler(), build->units[index].path)
                         : service_unit_spelling(service, rel);
    if( !spelled )
    {
        store_ignored(&service->store, rel);
        return;
    }
    if( known )
    {
        exists = 1;
        size = known->size;
        mtime = known->mtime;
    }
    else
    {
        exists = stat(spelled, &info) == 0 && S_ISREG(info.st_mode);
        if( exists )
        {
            size = (int64_t)info.st_size;
            mtime = stat_mtime_ns(spelled, &info);
        }
    }
    if( index < 0 )
    {
        if( !exists )
        {
            /* Listed, and neither there nor ever compiled: nothing to do. */
            ToriMem_Free(ToriMem_Compiler(), spelled);
            return;
        }
        stage = request_stage(request, STAGE_NEW, -1);
        stage->unit.path = spelled;
        stage->unit.rel = ToriMem_Strdup(ToriMem_Compiler(), rel);
        stage->unit.size = size;
        stage->unit.mtime = mtime;
        stage->unit.status = UNIT_NEW;
        return;
    }
    if( !exists )
    {
        ToriMem_Free(ToriMem_Compiler(), spelled);
        request_stage(request, STAGE_DELETE, index);
        return;
    }
    {
        const struct Unit* kept = &build->units[index];
        int64_t read_at = kept->read_ns ? kept->read_ns : build->start_ns;
        uint64_t hash;
        int ok;

        /* The racy rule, as the walk applies it: a size and mtime vouch for
         * the bytes only when that mtime was safely older than their reading. */
        if( !build->options->verify_content && size == kept->size && mtime == kept->mtime &&
            racy_smudged(kept->mtime, read_at) != -1 )
        {
            ToriMem_Free(ToriMem_Compiler(), spelled);
            return;
        }
        hash = hash_file(spelled, &ok);
        if( !ok )
        {
            ToriMem_Free(ToriMem_Compiler(), spelled);
            request_stage(request, STAGE_DELETE, index);
            return;
        }
        stage = request_stage(request, hash == kept->hash ? STAGE_TOUCH : STAGE_EDIT, index);
        stage->unit.path = spelled;
        stage->unit.rel = ToriMem_Strdup(ToriMem_Compiler(), kept->rel);
        stage->unit.size = size;
        stage->unit.mtime = mtime;
        stage->unit.hash = hash;
        stage->unit.rev = kept->rev;
        stage->unit.previous_size = kept->size;
        stage->unit.status = stage->kind == STAGE_TOUCH ? UNIT_TOUCHED : UNIT_EDITED;
    }
}

/* Every unit and symbol input against the kept build (an open's walk). */
static void
request_catch_up(
    struct SSC_Service* service,
    struct Request* request)
{
    struct Build* build = &service->build;
    const struct SSC_BuildOptions* options = build->options;
    struct WalkList list;
    uint8_t* seen = (uint8_t*)ToriMem_Calloc(ToriMem_Compiler(), (size_t)build->unit_count + 1, 1);
    const char* changed_inputs[1];

    assert(seen);
    memset(&list, 0, sizeof(list));
    /* The walk's answers are this walk's: a folder may have become a file. */
    for( int i = 0; i < build->entry_kind_count; i++ )
        ToriMem_Free(ToriMem_Compiler(), build->entry_kinds[i].path);
    build->entry_kind_count = 0;
    map_free(&build->entry_kind_by_path);
    map_init(&build->entry_kind_by_path);
    for( int i = 0; i < build->walked_count; i++ )
        free(build->walked[i]);
    build->walked_count = 0;
    for( int i = 0; i < options->source_file_count; i++ )
    {
        struct stat info;

        list.files = (struct WalkFile*)grow(list.files, &list.capacity, list.count, sizeof(struct WalkFile));
        list.files[list.count].path = ToriMem_Strdup(ToriMem_Compiler(), options->source_files[i]);
        if( stat(options->source_files[i], &info) == 0 && S_ISREG(info.st_mode) )
        {
            list.files[list.count].size = (int64_t)info.st_size;
            list.files[list.count].mtime = stat_mtime_ns(options->source_files[i], &info);
            list.count++;
        }
        else
            ToriMem_Free(ToriMem_Compiler(), list.files[list.count].path);
    }
    for( int i = 0; options->source_file_count == 0 && i < options->root_count; i++ )
    {
        const char* kept[128];
        int kept_count = 0;

        for( int j = 0; j < options->exclude_count + options->root_count; j++ )
        {
            const char* exclusion = j < options->exclude_count ? options->excludes[j]
                                                               : options->roots[j - options->exclude_count].dir;

            if( path_is_within(options->roots[i].dir, exclusion) )
                continue;
            assert(kept_count < (int)(sizeof(kept) / sizeof(kept[0])));
            kept[kept_count++] = exclusion;
        }
        walk_sources(build, options->roots[i].dir, kept, kept_count, &list);
    }
    if( list.count > 0 )
        qsort(list.files, (size_t)list.count, sizeof(struct WalkFile), walk_file_compare);
    for( int i = 0; i < list.count; i++ )
    {
        char* rel = manifest_path(build->content_normal, list.files[i].path);
        int index = service_unit_by_rel(service, rel);

        if( index >= 0 )
            seen[index] = 1;
        request_source(service, request, rel, &list.files[i]);
        ToriMem_Free(ToriMem_Compiler(), rel);
        ToriMem_Free(ToriMem_Compiler(), list.files[i].path);
    }
    ToriMem_Free(ToriMem_Compiler(), list.files);
    for( int u = 0; u < build->unit_count; u++ )
    {
        if( !seen[u] && !request_stage_of(request, u) )
            request_stage(request, STAGE_DELETE, u);
    }
    ToriMem_Free(ToriMem_Compiler(), seen);
    if( inputs_changed(build, build->inputs, build->input_count, changed_inputs, 1) )
        request->symbols_moved = 1;
}

/* A new name's id: its old one when it ever had one, else the next unused,
 * handed out in the order the command line would (unit order, then header
 * order), but only taken when the request commits. */
static int32_t
request_id_for(
    struct Build* build,
    struct Request* request,
    const char* name)
{
    int32_t id = map_find(&build->id_by_name, ssc_hash_str(SSC_HASH_SEED, name), name, id_name_equal, build);

    if( id >= 0 )
        return id;
    for( int k = 0; k < request->pending_count; k++ )
    {
        if( strcmp(request->pending[k], name) == 0 )
            return build->id_count + k;
    }
    request->pending =
        (char**)grow(request->pending, &request->pending_capacity, request->pending_count, sizeof(char*));
    request->pending[request->pending_count] = ToriMem_Strdup(ToriMem_Compiler(), name);
    assert(request->pending[request->pending_count]);
    return build->id_count + request->pending_count++;
}

static void
request_log(
    struct Request* request,
    int32_t id,
    int declared,
    const struct SSC_Decl* decl)
{
    struct DeclLog* entry;

    request->log = (struct DeclLog*)grow(request->log, &request->log_capacity, request->log_count, sizeof(*entry));
    entry = &request->log[request->log_count++];
    entry->id = id;
    entry->declared = declared;
    entry->decl = *decl;
}

static int
stage_order(const void* a, const void* b)
{
    const struct Stage* x = *(const struct Stage* const*)a;
    const struct Stage* y = *(const struct Stage* const*)b;

    return strcmp(x->unit.path, y->unit.path);
}

/* One unit's manifest rows: its `unit` row, then its `script` rows by id. */
static void
unit_rows_text(
    struct Build* build,
    const struct Unit* unit,
    struct Buf* out)
{
    int32_t ids[256];
    int32_t* sorted = unit->script_count <= 256
                          ? ids
                          : (int32_t*)ToriMem_Alloc(ToriMem_Compiler(), (size_t)unit->script_count * sizeof(int32_t));
    int count = 0;

    assert(sorted);
    manifest_unit_row(build, unit, out);
    for( int s = 0; s < unit->script_count; s++ )
    {
        int32_t id = unit->scripts[s].id;
        int at = count++;

        while( at > 0 && sorted[at - 1] > id )
        {
            sorted[at] = sorted[at - 1];
            at--;
        }
        sorted[at] = id;
    }
    for( int i = 0; i < count; i++ )
    {
        const struct UnitScript* script = build->by_id[sorted[i]];

        if( script && script->length )
            manifest_id_row(build, sorted[i], out);
    }
    if( sorted != ids )
        ToriMem_Free(ToriMem_Compiler(), sorted);
}

/* The head group: the head rows, then every `retired` row. */
static void
head_text(
    struct Build* build,
    struct Buf* out)
{
    manifest_head(build, out);
    for( int id = 0; id < build->id_count; id++ )
    {
        if( !(build->by_id[id] && build->by_id[id]->length) && build->id_names[id] && build->id_names[id][0] &&
            build->unit_of[id] < 0 )
            manifest_id_row(build, id, out);
    }
}

/* The unit's rows as they are now; 1 when they differ from what it last
 * answered (and the cache is the new text). */
static int
unit_rows_refresh(
    struct Build* build,
    struct Unit* unit)
{
    struct Buf text;

    memset(&text, 0, sizeof(text));
    unit_rows_text(build, unit, &text);
    unit->row_smudged = racy_smudged(unit->manifest_mtime, build->manifest_ns) == -1;
    if( unit->row && text.length == unit->row_length && memcmp(unit->row, text.data, text.length) == 0 )
    {
        ToriMem_Free(ToriMem_Compiler(), text.data);
        return 0;
    }
    ToriMem_Free(ToriMem_Compiler(), unit->row);
    buf_u8(&text, 0);
    unit->row = (char*)text.data;
    unit->row_length = text.length - 1;
    return 1;
}

/*
 * script.dat and script.idx as sscompile would write them, kept in the handle
 * (`dat`, `idx`, and where each id's bytes start), so a build's stamps cost one
 * pass of the hash over contiguous bytes, not an assembly of 57,000 scripts.
 */
static void
service_images_build(struct SSC_Service* service)
{
    struct Build* build = &service->build;

    service->dat.length = 0;
    service->idx.length = 0;
    put_be32(&service->dat, (uint32_t)build->id_count);
    put_be32(&service->dat, SSVM_COMPILER_VERSION); /* bytes 4..6 zero, 7 the version */
    put_be32(&service->idx, (uint32_t)build->id_count);
    service->dat_at = (uint32_t*)grow(service->dat_at, &service->dat_at_capacity, build->id_count + 1,
                                      sizeof(uint32_t));
    for( int id = 0; id < build->id_count; id++ )
    {
        const struct UnitScript* script = build->by_id[id];
        uint32_t length = script ? script->length : 0;

        service->dat_at[id] = (uint32_t)service->dat.length;
        put_be32(&service->idx, length);
        if( length )
            buf_put(&service->dat, script->blob, length);
    }
    service->dat_at[build->id_count] = (uint32_t)service->dat.length;
    build->dat_size = (int64_t)service->dat.length;
    build->dat_hash = ssc_hash_bytes(service->dat.data, service->dat.length, SSC_HASH_SEED);
    build->idx_size = (int64_t)service->idx.length;
    build->idx_hash = ssc_hash_bytes(service->idx.data, service->idx.length, SSC_HASH_SEED);
}

/* After a build: the images follow the scripts that moved (the result's
 * changed and removed ids, and every id new since `old_id_count`). */
static void
service_images_update(
    struct SSC_Service* service,
    int32_t old_id_count)
{
    struct Build* build = &service->build;
    const struct ResultStore* store = &service->store;
    const struct SSC_ServiceResult* result = &store->result;
    int32_t* ids;
    int count = 0;
    int c = 0;
    int r = 0;
    int same_lengths;

    if( result->changed_count == 0 && result->removed_count == 0 && build->id_count == old_id_count )
        return;
    /* The moved ids, ascending: the two lists merged, then the new ids. */
    ids = (int32_t*)ToriMem_Alloc(ToriMem_Compiler(),
                                  ((size_t)result->changed_count + (size_t)result->removed_count +
                                   (size_t)(build->id_count - old_id_count) + 1) *
                                      sizeof(int32_t));
    assert(ids);
    while( c < result->changed_count || r < result->removed_count )
    {
        int32_t next = r >= result->removed_count ||
                               (c < result->changed_count && store->changed[c].id < store->removed[r].id)
                           ? store->changed[c++].id
                           : store->removed[r++].id;

        if( next < old_id_count )
            ids[count++] = next;
    }
    for( int32_t id = old_id_count; id < build->id_count; id++ )
        ids[count++] = id;

    /* script.idx: its count, and the lengths that moved. */
    {
        size_t want = (size_t)4 * ((size_t)build->id_count + 1);

        if( want > service->idx.length )
            buf_reserve(&service->idx, want - service->idx.length);
        service->idx.length = want;
    }
    for( int k = -1; k < count; k++ )
    {
        uint32_t value = (uint32_t)build->id_count;
        size_t at = 0;

        if( k >= 0 )
        {
            const struct UnitScript* script = build->by_id[ids[k]];

            value = script ? script->length : 0;
            at = 4 + (size_t)4 * (size_t)ids[k];
        }
        service->idx.data[at] = (uint8_t)(value >> 24);
        service->idx.data[at + 1] = (uint8_t)(value >> 16);
        service->idx.data[at + 2] = (uint8_t)(value >> 8);
        service->idx.data[at + 3] = (uint8_t)value;
    }

    /* script.dat: in place when no length moved, else everything from the
     * first moved id on laid again, the unmoved runs copied as blocks. */
    same_lengths = build->id_count == old_id_count;
    for( int k = 0; k < count && same_lengths; k++ )
    {
        const struct UnitScript* script = build->by_id[ids[k]];

        same_lengths = (script ? script->length : 0) == service->dat_at[ids[k] + 1] - service->dat_at[ids[k]];
    }
    service->dat.data[0] = (uint8_t)((uint32_t)build->id_count >> 24);
    service->dat.data[1] = (uint8_t)((uint32_t)build->id_count >> 16);
    service->dat.data[2] = (uint8_t)((uint32_t)build->id_count >> 8);
    service->dat.data[3] = (uint8_t)build->id_count;
    if( same_lengths )
    {
        for( int k = 0; k < count; k++ )
        {
            const struct UnitScript* script = build->by_id[ids[k]];

            if( script && script->length )
                memcpy(service->dat.data + service->dat_at[ids[k]], script->blob, script->length);
        }
    }
    else
    {
        int32_t first = ids[0];
        uint32_t from = service->dat_at[first < old_id_count ? first : old_id_count];
        size_t tail_length = service->dat.length - from;
        int32_t old_span = first < old_id_count ? old_id_count - first : 0;
        uint8_t* tail = (uint8_t*)ToriMem_Alloc(ToriMem_Compiler(), tail_length ? tail_length : 1);
        uint32_t* old_at = (uint32_t*)ToriMem_Alloc(ToriMem_Compiler(), ((size_t)old_span + 1) * sizeof(uint32_t));
        int k = 0;
        int32_t id = first;

        assert(tail);
        assert(old_at);
        memcpy(tail, service->dat.data + from, tail_length);
        memcpy(old_at, service->dat_at + (first < old_id_count ? first : old_id_count),
               ((size_t)old_span + 1) * sizeof(uint32_t));
        service->dat_at = (uint32_t*)grow(service->dat_at, &service->dat_at_capacity, build->id_count + 1,
                                          sizeof(uint32_t));
        service->dat.length = from;
        while( id < build->id_count )
        {
            if( k < count && ids[k] == id )
            {
                const struct UnitScript* script = build->by_id[id];

                service->dat_at[id] = (uint32_t)service->dat.length;
                if( script && script->length )
                    buf_put(&service->dat, script->blob, script->length);
                k++;
                id++;
                continue;
            }
            {
                /* A run of ids that did not move: one copy. */
                int32_t start = id;
                uint32_t shift;

                while( id < old_id_count && !(k < count && ids[k] == id) )
                    id++;
                shift = (uint32_t)service->dat.length - old_at[start - first];
                buf_put(&service->dat, tail + (old_at[start - first] - from),
                        old_at[id - first] - old_at[start - first]);
                for( int32_t moved = start; moved < id; moved++ )
                    service->dat_at[moved] = old_at[moved - first] + shift;
            }
        }
        service->dat_at[build->id_count] = (uint32_t)service->dat.length;
        ToriMem_Free(ToriMem_Compiler(), tail);
        ToriMem_Free(ToriMem_Compiler(), old_at);
    }
    ToriMem_Free(ToriMem_Compiler(), ids);
    build->dat_size = (int64_t)service->dat.length;
    build->dat_hash = ssc_hash_bytes(service->dat.data, service->dat.length, SSC_HASH_SEED);
    build->idx_size = (int64_t)service->idx.length;
    build->idx_hash = ssc_hash_bytes(service->idx.data, service->idx.length, SSC_HASH_SEED);
}

static void
request_free(struct Request* request)
{
    for( int i = 0; i < request->stage_count; i++ )
        unit_free(&request->stages[i].unit);
    ToriMem_Free(ToriMem_Compiler(), request->stages);
    ToriMem_Free(ToriMem_Compiler(), request->log);
    for( int i = 0; i < request->pending_count; i++ )
        ToriMem_Free(ToriMem_Compiler(), request->pending[i]);
    ToriMem_Free(ToriMem_Compiler(), request->pending);
    ToriMem_Free(ToriMem_Compiler(), request->names);
    memset(request, 0, sizeof(*request));
}

static double
ms_since(double mark)
{
    return (now_seconds() - mark) * 1000.0;
}

static void
service_store_script(
    struct ResultStore* store,
    struct Build* build,
    int32_t id,
    char change)
{
    const struct UnitScript* script = build->by_id[id];
    struct SSC_ServiceScript* out;

    store->changed = (struct SSC_ServiceScript*)grow(store->changed, &store->changed_capacity,
                                                     store->result.changed_count, sizeof(*store->changed));
    out = &store->changed[store->result.changed_count++];
    out->id = id;
    out->name = build->id_names[id];
    out->bytes = script->blob;
    out->length = script->length;
    out->hash = script->hash;
    out->local_names = script->names_length ? script->names : NULL;
    out->change = change;
}

/*
 * The request. Returns the result; the handle is unchanged unless it is OK.
 */
static const struct SSC_ServiceResult*
service_build(
    struct SSC_Service* service,
    const char* const* changed,
    int changed_count,
    const char* const* deleted,
    int deleted_count,
    uint32_t flags)
{
    struct Build* build = &service->build;
    struct ResultStore* store = &service->store;
    struct SSC_ServiceResult* result = &store->result;
    struct Request request;
    struct SSC_BuildConfig* old_config = NULL;
    const struct SSC_BuildOptions* old_options = build->options;
    struct SSC_Symbols old_symbols;
    struct Input* old_inputs = NULL;
    int old_input_count = 0;
    int old_input_capacity = 0;
    int64_t old_start_ns = build->start_ns;
    int32_t query_start = build->query_count;
    int any_answer_moved = 0;
    int inputs_moved = 0;
    int errors = 0;
    int status = SSC_SERVICE_OK;
    double t_start = now_seconds();
    double t_mark;

    memset(&request, 0, sizeof(request));
    memset(&old_symbols, 0, sizeof(old_symbols));
    store_reset(store);
    build->say_text = &store->diagnostics;
    build->log_text.length = 0;
    build->start_ns = wall_ns();
    SSC_ResetAmbiguousCount(build->compiler);

    /* --- the listed files --- */
    t_mark = now_seconds();
    for( int list = 0; list < 2; list++ )
    {
        const char* const* paths = list ? deleted : changed;
        int count = list ? deleted_count : changed_count;

        for( int i = 0; i < count; i++ )
        {
            char* rel;
            size_t length;
            const struct SSC_ServiceConfig* given = service->calls.given(service->config);
            int constant_listed = 0;

            assert(paths[i]);
            rel = service_rel(service, paths[i]);
            length = strlen(rel);
            if( length > 4 && strcmp(rel + length - 4, ".rs2") == 0 )
            {
                request_source(service, &request, rel, NULL);
                ToriMem_Free(ToriMem_Compiler(), rel);
                continue;
            }
            /* The world's lists (script, dbtable, varp and varbit packsources) and a
             * `.constant` they name: all are part of the configuration (and
             * its key). */
            if( given->sources_list )
            {
                char* list_rel = manifest_path(build->content_normal, given->sources_list);
                const char* slash = strrchr(list_rel, '/');
                size_t dir_length = slash ? (size_t)(slash - list_rel) + 1 : 0;

                constant_listed = length > 9 && strcmp(rel + length - 9, ".constant") == 0;
                constant_listed |= strcmp(list_rel, rel) == 0;
                constant_listed |= strncmp(list_rel, rel, dir_length) == 0 &&
                                   (strcmp(rel + dir_length, "dbtable.packsources") == 0 ||
                                    strcmp(rel + dir_length, "varp.packsources") == 0 ||
                                    strcmp(rel + dir_length, "varbit.packsources") == 0);
                ToriMem_Free(ToriMem_Compiler(), list_rel);
            }
            if( constant_listed )
                request.config_moved = 1;
            else if( service_symbol_input(service, rel) )
                request.symbols_moved = 1;
            else
                store_ignored(store, paths[i]);
            ToriMem_Free(ToriMem_Compiler(), rel);
        }
    }

    /* --- the configuration, when the script list or its constants moved --- */
    if( request.config_moved )
    {
        char why[1400];
        struct SSC_BuildConfig* parsed = service->calls.parse(service->calls.given(service->config), why, sizeof(why));

        if( !parsed )
        {
            say(build, 1, "sscompile: %s\n", why);
            status = SSC_SERVICE_IO_ERROR;
            goto rollback;
        }
        {
            struct SSC_BuildOptions* options = service->calls.options(parsed);

            /* What the open was asked, carried; the rest is the new parse's. */
            options->verify_content = old_options->verify_content;
            options->verbose = old_options->verbose;
        }
        old_config = service->config;
        service->config = parsed;
        build->options = service->calls.options(parsed);
        service_root_rels(service);
        request.config_changed = build->options->config_key != old_options->config_key;
        request.symbols_moved = 1;
        request.catch_up = 1;
    }
    if( (flags & SSC_SERVICE_CATCH_UP) || request.catch_up )
    {
        /* What was staged from the list is staged again by the walk. */
        for( int i = 0; i < request.stage_count; i++ )
            unit_free(&request.stages[i].unit);
        request.stage_count = 0;
        request_catch_up(service, &request);
    }
    for( int i = 0; i < request.stage_count; i++ )
    {
        struct Stage* stage = &request.stages[i];

        if( stage->kind == STAGE_EDIT || stage->kind == STAGE_NEW )
        {
            struct SSC_Diag diag;
            int ok;

            memset(&diag, 0, sizeof(diag));
            if( stage->kind == STAGE_NEW )
            {
                stage->unit.hash = hash_file(stage->unit.path, &ok);
                if( !ok )
                {
                    say(build, 1, "sscompile: cannot read %s\n", stage->unit.path);
                    status = SSC_SERVICE_IO_ERROR;
                    goto rollback;
                }
            }
            if( !SSC_ScanDeclarations(stage->unit.path, &stage->unit.decls, &stage->unit.decl_count, &diag) )
            {
                say(build, 1, "sscompile: %s\n", diag.message);
                status = SSC_SERVICE_IO_ERROR;
                goto rollback;
            }
        }
        if( stage->kind != STAGE_DELETE )
            stage->unit.read_ns = build->start_ns;
    }
    result->ms_scan = ms_since(t_mark);

    /* --- the symbol table, when an input moved --- */
    t_mark = now_seconds();
    if( request.symbols_moved )
    {
        old_symbols = build->symbols;
        old_inputs = build->inputs;
        old_input_count = build->input_count;
        old_input_capacity = build->input_capacity;
        build->inputs = NULL;
        build->input_count = 0;
        build->input_capacity = 0;
        map_free(&build->input_by_path);
        map_init(&build->input_by_path);
        /* An input whose stamp did not move keeps its hash (observe_input). */
        build->previous.inputs = old_inputs;
        build->previous.input_count = old_input_count;
        map_free(&build->previous_input_by_path);
        map_init(&build->previous_input_by_path);
        for( int i = 0; i < old_input_count; i++ )
            map_insert(&build->previous_input_by_path, ssc_hash_str(SSC_HASH_SEED, old_inputs[i].path),
                       old_inputs[i].path, i, previous_input_equal, build);
        build->symbols_loaded = 0;
        if( !load_symbols_once(build) )
        {
            build->previous.inputs = NULL;
            build->previous.input_count = 0;
            status = SSC_SERVICE_COMPILE_ERROR;
            goto rollback;
        }
        /* Whether an input's bytes really moved (sscompile's inputs_changed:
         * a stamp that moved over the same bytes is no change). */
        inputs_moved = build->input_count != old_input_count;
        for( int i = 0; i < build->input_count && !inputs_moved; i++ )
        {
            int32_t found = map_find(&build->previous_input_by_path,
                                     ssc_hash_str(SSC_HASH_SEED, build->inputs[i].path), build->inputs[i].path,
                                     previous_input_equal, build);

            inputs_moved = found < 0 || old_inputs[found].hash != build->inputs[i].hash ||
                           old_inputs[found].is_dir != build->inputs[i].is_dir;
        }
        for( int i = 0; i < build->input_count; i++ )
        {
            int32_t found = map_find(&build->previous_input_by_path,
                                     ssc_hash_str(SSC_HASH_SEED, build->inputs[i].path), build->inputs[i].path,
                                     previous_input_equal, build);

            build->inputs[i].manifest_mtime = found >= 0 ? old_inputs[found].manifest_mtime : build->inputs[i].mtime;
        }
        build->previous.inputs = NULL;
        build->previous.input_count = 0;
        for( int i = 0; i < query_start; i++ )
        {
            struct Query* q = &build->queries[i];

            if( !q->evaluated || q->op == SSC_QUERY_SCRIPT )
                continue;
            q->now = query_answer(build, q);
            q->changed = q->now != q->digest;
            any_answer_moved |= q->changed;
        }
    }
    result->ms_symbols = ms_since(t_mark);

    /* --- declarations: out with the old, in with the new --- */
    t_mark = now_seconds();
    for( int i = 0; i < request.stage_count; i++ )
    {
        struct Stage* stage = &request.stages[i];
        const struct Unit* kept;

        if( stage->kind != STAGE_EDIT && stage->kind != STAGE_DELETE )
            continue;
        kept = &build->units[stage->index];
        for( int d = 0; d < kept->decl_count; d++ )
        {
            if( kept->ids[d] < 0 )
                continue;
            request_log(&request, kept->ids[d], 0, &kept->decls[d]);
            request_name(&request, kept->decls[d].name);
            SSC_Undeclare(build->compiler, kept->ids[d]);
        }
    }
    {
        struct Stage** order = (struct Stage**)ToriMem_Alloc(
            ToriMem_Compiler(), (size_t)(request.stage_count ? request.stage_count : 1) * sizeof(*order));
        int order_count = 0;

        assert(order);
        for( int i = 0; i < request.stage_count; i++ )
        {
            if( request.stages[i].kind == STAGE_EDIT || request.stages[i].kind == STAGE_NEW )
                order[order_count++] = &request.stages[i];
        }
        if( order_count > 1 )
            qsort(order, (size_t)order_count, sizeof(*order), stage_order);
        for( int k = 0; k < order_count && !errors; k++ )
        {
            struct Unit* unit = &order[k]->unit;

            unit->ids = (int32_t*)ToriMem_Alloc(ToriMem_Compiler(),
                                                (unit->decl_count ? (size_t)unit->decl_count : 1) * sizeof(int32_t));
            assert(unit->ids);
            for( int d = 0; d < unit->decl_count; d++ )
            {
                struct SSC_Diag diag;
                int32_t id;

                memset(&diag, 0, sizeof(diag));
                if( SSC_DeclarePrepare(build->compiler, &unit->decls[d], unit->path, &diag) < 0 )
                {
                    say(build, 1, "%s:%d: %s\n", diag.file, diag.line, diag.message);
                    errors++;
                    break;
                }
                id = request_id_for(build, &request, unit->decls[d].name);
                if( !SSC_DeclareAt(build->compiler, &unit->decls[d], id) )
                {
                    say(build, 1, "sscompile: %s: more than %d scripts\n", unit->path, SSC_MAX_SCRIPTS);
                    errors++;
                    break;
                }
                unit->ids[d] = id;
                request_log(&request, id, 1, &unit->decls[d]);
                request_name(&request, unit->decls[d].name);
            }
        }
        ToriMem_Free(ToriMem_Compiler(), order);
    }
    if( errors )
    {
        status = SSC_SERVICE_COMPILE_ERROR;
        goto rollback;
    }
    /* The script answers those declarations can move: the swapped names'. */
    for( int i = 0; i < request.name_count; i++ )
    {
        struct QueryKey key;
        const char* name = request.names[i];
        int32_t found;

        key.op = SSC_QUERY_SCRIPT;
        key.arg = 0;
        key.name = name;
        found = map_find(&build->query_by_key, query_key_hash(SSC_QUERY_SCRIPT, 0, name), &key, query_equal, build);
        if( found < 0 || found >= query_start || !build->queries[found].evaluated )
            continue;
        build->queries[found].now = SSC_ScriptQueryDigest(build->compiler, name);
        build->queries[found].changed = build->queries[found].now != build->queries[found].digest;
        any_answer_moved |= build->queries[found].changed;
    }

    /* --- who else compiles: every unit that recorded a moved answer --- */
    for( int u = 0; any_answer_moved && u < build->unit_count; u++ )
    {
        struct Unit* unit = &build->units[u];
        struct Stage* stage = request_stage_of(&request, u);
        int32_t why = -1;
        int moved = 0;

        if( stage && stage->kind != STAGE_TOUCH )
            continue;
        for( int q = 0; q < unit->query_count; q++ )
        {
            if( build->queries[unit->queries[q]].changed )
            {
                if( why < 0 )
                    why = (int32_t)unit->queries[q];
                moved++;
            }
        }
        if( !moved )
            continue;
        if( !stage )
        {
            stage = request_stage(&request, STAGE_DEPENDENT, u);
            stage->unit.path = ToriMem_Strdup(ToriMem_Compiler(), unit->path);
            stage->unit.rel = ToriMem_Strdup(ToriMem_Compiler(), unit->rel);
            stage->unit.size = unit->size;
            stage->unit.mtime = unit->mtime;
            stage->unit.hash = unit->hash;
            stage->unit.read_ns = unit->read_ns;
            stage->unit.manifest_mtime = unit->manifest_mtime;
            stage->unit.status = UNIT_UNCHANGED;
        }
        else
            stage->kind = STAGE_DEPENDENT; /* touched, and an answer moved */
        stage->unit.rev = unit->rev;
        stage->unit.decl_count = unit->decl_count;
        stage->unit.decls = (struct SSC_Decl*)ToriMem_Alloc(
            ToriMem_Compiler(), (unit->decl_count ? (size_t)unit->decl_count : 1) * sizeof(struct SSC_Decl));
        stage->unit.ids = (int32_t*)ToriMem_Alloc(ToriMem_Compiler(),
                                                  (unit->decl_count ? (size_t)unit->decl_count : 1) * sizeof(int32_t));
        assert(stage->unit.decls);
        assert(stage->unit.ids);
        memcpy(stage->unit.decls, unit->decls, (size_t)unit->decl_count * sizeof(struct SSC_Decl));
        memcpy(stage->unit.ids, unit->ids, (size_t)unit->decl_count * sizeof(int32_t));
        {
            char described[512];

            describe_query(build, &build->queries[why], described, sizeof(described));
            snprintf(stage->why, sizeof(stage->why), "answer changed: %s%s", described,
                     moved > 1 ? " (and more)" : "");
        }
    }
    result->ms_check = ms_since(t_mark);

    /* --- compile --- */
    t_mark = now_seconds();
    {
        struct Stage** order = (struct Stage**)ToriMem_Alloc(
            ToriMem_Compiler(), (size_t)(request.stage_count ? request.stage_count : 1) * sizeof(*order));
        int order_count = 0;

        assert(order);
        for( int i = 0; i < request.stage_count; i++ )
        {
            struct Stage* stage = &request.stages[i];

            if( stage->kind == STAGE_EDIT || stage->kind == STAGE_NEW || stage->kind == STAGE_DEPENDENT )
                order[order_count++] = stage;
        }
        if( order_count > 1 )
            qsort(order, (size_t)order_count, sizeof(*order), stage_order);
        SSC_SetObserver(build->compiler, observe_query, build);
        SSC_SetWarningSink(build->compiler, warning_sink, build);
        for( int k = 0; k < order_count; k++ )
        {
            struct Stage* stage = order[k];
            struct SSC_Diag diag;

            if( !compile_unit(build, &stage->unit, &diag) )
            {
                if( diag.file[0] )
                    say(build, 1, "%s:%d: %s\n", diag.file, diag.line, diag.message);
                else
                    say(build, 1, "sscompile: %s: %s\n", stage->unit.path, diag.message);
                errors++;
                continue;
            }
            stage->compile = 1;
            stage->unit.compiled = 1;
            say(build, 0, "compiled  %s — %s\n", stage->unit.rel,
                stage->kind == STAGE_DEPENDENT ? stage->why : status_label(&stage->unit));
        }
        SSC_SetObserver(build->compiler, NULL, NULL);
        SSC_SetWarningSink(build->compiler, NULL, NULL);
        /* Their warnings, in unit order, as a build of them would print. */
        for( int k = 0; k < order_count; k++ )
        {
            const struct Buf* warnings = &order[k]->unit.warnings;
            size_t at = 0;

            while( at < warnings->length )
            {
                const char* line = (const char*)warnings->data + at;
                const char* end = memchr(line, '\n', warnings->length - at);
                size_t length = end ? (size_t)(end - line) + 1 : warnings->length - at;

                at += length;
                say(build, 1, "%.*s", (int)(length - 1), line + 1);
            }
        }
        result->compiled_count = order_count;
        ToriMem_Free(ToriMem_Compiler(), order);
    }
    result->ms_compile = ms_since(t_mark);
    if( errors )
    {
        say(build, 1, "sscompile: %d unit(s) failed to compile; the build is unchanged\n", errors);
        status = SSC_SERVICE_COMPILE_ERROR;
        goto rollback;
    }

    /* --- commit --- */
    t_mark = now_seconds();
    {
        int32_t old_id_count = build->id_count;
        const struct UnitScript** old_by_id;
        uint32_t* old_rev;
        uint64_t* old_hash;
        struct Unit* graveyard;
        int grave_count = 0;
        int inserted = 0;
        int removed = 0;
        int first_moved = build->unit_count;
        int64_t old_dat_size = build->dat_size;
        uint64_t old_dat_hash = build->dat_hash;
        uint64_t old_idx_hash = build->idx_hash;

        for( int k = 0; k < request.pending_count; k++ )
            id_table_add(build, build->id_count, request.pending[k]);
        build->ids_new += request.pending_count;
        SSC_DeclareTableSize(build->compiler, build->id_count);

        /* What every id held before, for the revisions and the result. */
        old_by_id = (const struct UnitScript**)ToriMem_Calloc(ToriMem_Compiler(), (size_t)build->id_count + 1,
                                                              sizeof(*old_by_id));
        old_rev = (uint32_t*)ToriMem_Calloc(ToriMem_Compiler(), (size_t)build->id_count + 1, sizeof(uint32_t));
        old_hash = (uint64_t*)ToriMem_Calloc(ToriMem_Compiler(), (size_t)build->id_count + 1, sizeof(uint64_t));
        graveyard = (struct Unit*)ToriMem_Calloc(ToriMem_Compiler(), (size_t)request.stage_count + 1,
                                                 sizeof(struct Unit));
        assert(old_by_id);
        assert(old_rev);
        assert(old_hash);
        assert(graveyard);
        for( int id = 0; id < old_id_count; id++ )
            old_by_id[id] = build->by_id[id];
        /*
         * The revisions a command-line build compares with are those of the
         * units it did NOT reuse: an edited or removed unit's scripts. A
         * reused unit hands its scripts over (unit_adopt) before the
         * comparison is made, so a reused unit that compiles again (an answer
         * moved) finds no previous revision and starts its scripts at 1, and
         * moves its own revision. The same here, so the manifests agree.
         */
        for( int i = 0; i < request.stage_count && !request.config_changed; i++ )
        {
            const struct Stage* stage = &request.stages[i];
            const struct Unit* old;

            if( stage->kind != STAGE_EDIT && stage->kind != STAGE_DELETE )
                continue;
            old = &build->units[stage->index];
            for( int s = 0; s < old->script_count; s++ )
            {
                old_rev[old->scripts[s].id] = old->scripts[s].rev;
                old_hash[old->scripts[s].id] = old->scripts[s].hash;
            }
        }

        /* The units: staged versions in, gone ones out, new ones at their
         * place in path order. The replaced ones wait in the graveyard until
         * the result has compared against them. */
        for( int i = 0; i < request.stage_count; i++ )
        {
            struct Stage* stage = &request.stages[i];

            if( stage->kind == STAGE_NEW )
                inserted++;
            else if( stage->kind == STAGE_DELETE )
                removed++;
            if( stage->index >= 0 && stage->index < first_moved &&
                (stage->kind == STAGE_DELETE) )
                first_moved = stage->index;
        }
        if( inserted || removed )
        {
            int new_count = build->unit_count - removed + inserted;
            struct Unit* units = (struct Unit*)ToriMem_Calloc(ToriMem_Compiler(), (size_t)(new_count ? new_count : 1),
                                                              sizeof(struct Unit));
            struct Stage** fresh = (struct Stage**)ToriMem_Alloc(ToriMem_Compiler(),
                                                                 (size_t)(inserted ? inserted : 1) * sizeof(*fresh));
            uint8_t* gone = (uint8_t*)ToriMem_Calloc(ToriMem_Compiler(), (size_t)build->unit_count + 1, 1);
            int fresh_count = 0;
            int at = 0;
            int f = 0;

            assert(units);
            assert(fresh);
            assert(gone);
            for( int i = 0; i < request.stage_count; i++ )
            {
                if( request.stages[i].kind == STAGE_NEW )
                    fresh[fresh_count++] = &request.stages[i];
                else if( request.stages[i].kind == STAGE_DELETE )
                    gone[request.stages[i].index] = 1;
            }
            if( fresh_count > 1 )
                qsort(fresh, (size_t)fresh_count, sizeof(*fresh), stage_order);
            for( int u = 0; u <= build->unit_count; u++ )
            {
                while( f < fresh_count &&
                       (u == build->unit_count || strcmp(fresh[f]->unit.path, build->units[u].path) < 0) )
                {
                    if( at < first_moved )
                        first_moved = at;
                    units[at++] = fresh[f]->unit;
                    memset(&fresh[f]->unit, 0, sizeof(fresh[f]->unit));
                    f++;
                }
                if( u == build->unit_count )
                    break;
                if( gone[u] )
                {
                    graveyard[grave_count++] = build->units[u];
                    continue;
                }
                {
                    struct Stage* stage = request_stage_of(&request, u);

                    units[at] = build->units[u];
                    if( stage )
                        stage->index = at; /* its new place */
                    at++;
                }
            }
            assert(at == new_count);
            ToriMem_Free(ToriMem_Compiler(), build->units);
            build->units = units;
            build->unit_count = new_count;
            build->unit_capacity = new_count;
            ToriMem_Free(ToriMem_Compiler(), fresh);
            ToriMem_Free(ToriMem_Compiler(), gone);
            service_index_units(service);
        }
        for( int i = 0; i < request.stage_count; i++ )
        {
            struct Stage* stage = &request.stages[i];
            struct Unit* unit;

            if( stage->kind == STAGE_NEW || stage->kind == STAGE_DELETE )
                continue;
            unit = &build->units[stage->index];
            if( stage->kind == STAGE_TOUCH )
            {
                unit->size = stage->unit.size;
                unit->mtime = stage->unit.mtime;
                unit->read_ns = stage->unit.read_ns;
                unit->status = UNIT_TOUCHED;
                continue;
            }
            /* EDIT, DEPENDENT: the compiled copy replaces the kept unit. */
            stage->unit.row = unit->row;
            stage->unit.row_length = unit->row_length;
            unit->row = NULL;
            graveyard[grave_count++] = *unit;
            *unit = stage->unit;
            memset(&stage->unit, 0, sizeof(stage->unit));
        }

        if( request.config_changed )
        {
            /* A new configuration is, to the command line, a state it cannot
             * use: every unit compiles as new, and every revision starts at 1.
             * The bytes are the same either way. */
            for( int u = 0; u < build->unit_count; u++ )
            {
                build->units[u].status = UNIT_NEW;
                build->units[u].compiled = 1;
                build->units[u].rev = 0;
                for( int s = 0; s < build->units[u].script_count; s++ )
                    build->units[u].scripts[s].rev = 0;
            }
        }
        build_revisions(build, old_rev, old_hash);
        build_index(build);
        /* sscompile writes its manifest unless all it found was touched files
         * (its "up to date" path, which leaves the manifest as it was); when
         * it writes, every row states the mtimes of now. */
        {
            int writes_manifest = inputs_moved || request.config_moved;

            for( int i = 0; i < request.stage_count && !writes_manifest; i++ )
                writes_manifest = request.stages[i].kind != STAGE_TOUCH;
            if( writes_manifest )
            {
                build->manifest_ns = build->start_ns;
                for( int u = 0; u < build->unit_count; u++ )
                {
                    struct Unit* unit = &build->units[u];

                    if( unit->manifest_mtime != unit->mtime )
                        unit->status = unit->status == UNIT_UNCHANGED ? UNIT_TOUCHED : unit->status;
                    unit->manifest_mtime = unit->mtime;
                }
                for( int i = 0; i < build->input_count; i++ )
                    build->inputs[i].manifest_mtime = build->inputs[i].mtime;
            }
        }

        /* The result: the scripts that moved... */
        for( int id = 0; id < build->id_count; id++ )
        {
            const struct UnitScript* now = build->by_id[id];
            const struct UnitScript* was = id < old_id_count ? old_by_id[id] : NULL;
            int has_now = now && now->length;
            int had = was && was->length;
            const char* names_now = has_now && now->names_length ? now->names : NULL;
            const char* names_was = had && was->names_length ? was->names : NULL;

            if( now == was )
                continue;
            if( has_now && (!had || was->hash != now->hash || was->length != now->length ||
                            memcmp(was->blob, now->blob, now->length) != 0) )
                service_store_script(store, build, id, had ? 'c' : 'a');
            else if( had && !has_now )
            {
                struct SSC_ServiceRemoved* gone;

                store->removed = (struct SSC_ServiceRemoved*)grow(store->removed, &store->removed_capacity,
                                                                  result->removed_count, sizeof(*store->removed));
                gone = &store->removed[result->removed_count++];
                gone->id = id;
                gone->name = build->id_names[id];
            }
            if( (names_now != NULL) != (names_was != NULL) || (names_now && strcmp(names_now, names_was) != 0) )
                result->dbg_changed = 1;
        }
        result->entry_count = build->id_count;
        result->compiler_version = SSVM_COMPILER_VERSION;
        result->info_changed = build->id_count != old_id_count;

        /* script.dat's and script.idx's stamps, and the generation they move. */
        service_images_update(service, old_id_count);
        if( request.config_changed || build->dat_hash != old_dat_hash || build->idx_hash != old_idx_hash ||
            build->dat_size != old_dat_size )
            build->generation++;

        /* ...the manifest groups that moved... */
        for( int u = 0; u < build->unit_count; u++ )
        {
            struct Unit* unit = &build->units[u];

            if( !(u >= first_moved || unit->compiled || unit->status != UNIT_UNCHANGED || unit->row_smudged ||
                  !unit->row) )
                continue;
            if( unit_rows_refresh(build, unit) )
                store_unit_rows(store, unit->rel, unit->row, unit->row_length);
        }
        for( int g = 0; g < grave_count; g++ )
        {
            int still = service_unit_by_rel(service, graveyard[g].rel) >= 0;

            if( !still )
                store_unit_rows(store, store_own(store, graveyard[g].rel), NULL, 0);
        }
        if( result->unit_count > 1 )
            qsort(store->units, (size_t)result->unit_count, sizeof(*store->units), unit_rows_order);
        {
            struct Buf head;

            memset(&head, 0, sizeof(head));
            head_text(build, &head);
            result->head_changed = head.length != service->head.length ||
                                   memcmp(head.data, service->head.data, head.length) != 0;
            ToriMem_Free(ToriMem_Compiler(), service->head.data);
            service->head = head;
            buf_u8(&service->head, 0);
            service->head.length--;
            result->head_text = (const char*)service->head.data;
            result->head_length = service->head.length;
        }

        /* ...and why the unlisted units compiled. */
        for( int i = 0; i < request.stage_count; i++ )
        {
            struct Stage* stage = &request.stages[i];
            struct SSC_ServiceDependent* dependent;

            if( stage->kind != STAGE_DEPENDENT )
                continue;
            store->dependents = (struct SSC_ServiceDependent*)grow(
                store->dependents, &store->dependent_capacity, result->dependent_count, sizeof(*store->dependents));
            dependent = &store->dependents[result->dependent_count++];
            dependent->path = build->units[stage->index].rel;
            dependent->why = store_own(store, stage->why);
        }

        /* The answers asked are the recorded ones now. */
        for( int i = 0; i < build->query_count; i++ )
        {
            struct Query* q = &build->queries[i];

            if( q->evaluated )
                q->digest = q->now;
            q->changed = 0;
        }
        for( int u = 0; u < build->unit_count; u++ )
        {
            build->units[u].status = UNIT_UNCHANGED;
            build->units[u].compiled = 0;
            build->units[u].dirty = 0;
        }
        if( old_symbols.entries || old_symbols.count )
            SSC_SymbolsFree(&old_symbols);
        if( request.symbols_moved )
        {
            for( int i = 0; i < old_input_count; i++ )
            {
                ToriMem_Free(ToriMem_Compiler(), old_inputs[i].path);
                ToriMem_Free(ToriMem_Compiler(), old_inputs[i].rel);
            }
            ToriMem_Free(ToriMem_Compiler(), old_inputs);
            map_free(&build->previous_input_by_path);
            map_init(&build->previous_input_by_path);
        }
        if( old_config )
            service->calls.free(old_config);
        for( int g = 0; g < grave_count; g++ )
            unit_free(&graveyard[g]);
        ToriMem_Free(ToriMem_Compiler(), graveyard);
        ToriMem_Free(ToriMem_Compiler(), (void*)old_by_id);
        ToriMem_Free(ToriMem_Compiler(), old_rev);
        ToriMem_Free(ToriMem_Compiler(), old_hash);
        {
            int scripts = 0;

            for( int id = 0; id < build->id_count; id++ )
                scripts += build->by_id[id] && build->by_id[id]->length;
            say(build, 0,
                "sscompile: %d compiled (%d not listed), %d removed; %d scripts in %d ids (%d new); "
                "%d script(s) changed, %d removed\n",
                result->compiled_count, result->dependent_count, removed, scripts, build->id_count,
                request.pending_count, result->changed_count, result->removed_count);
        }
    }
    result->ms_output = ms_since(t_mark);
    request_free(&request);
    result->status = SSC_SERVICE_OK;
    result->ms_total = ms_since(t_start);
    build->say_text = NULL;
    return store_finish(store);

rollback:
    /* Declarations back as they were, newest first. */
    for( int i = request.log_count - 1; i >= 0; i-- )
    {
        const struct DeclLog* entry = &request.log[i];

        if( entry->declared )
            SSC_Undeclare(build->compiler, entry->id);
        else
            SSC_DeclareAt(build->compiler, &entry->decl, entry->id);
    }
    if( request.symbols_moved && old_inputs )
    {
        if( build->symbols_loaded )
            SSC_SymbolsFree(&build->symbols);
        build->symbols = old_symbols;
        build->symbols_loaded = 1;
        for( int i = 0; i < build->input_count; i++ )
        {
            ToriMem_Free(ToriMem_Compiler(), build->inputs[i].path);
            ToriMem_Free(ToriMem_Compiler(), build->inputs[i].rel);
        }
        ToriMem_Free(ToriMem_Compiler(), build->inputs);
        build->inputs = old_inputs;
        build->input_count = old_input_count;
        build->input_capacity = old_input_capacity;
        map_free(&build->input_by_path);
        map_init(&build->input_by_path);
        for( int i = 0; i < build->input_count; i++ )
            map_insert(&build->input_by_path, ssc_hash_str(SSC_HASH_SEED, build->inputs[i].path),
                       build->inputs[i].path, i, input_path_equal, build);
        map_free(&build->previous_input_by_path);
        map_init(&build->previous_input_by_path);
    }
    for( int i = 0; i < build->query_count; i++ )
    {
        struct Query* q = &build->queries[i];

        if( i >= query_start )
        {
            /* Asked first by a compile that is thrown away: asked again
             * when a unit records it. */
            q->evaluated = 0;
            q->now = 0;
        }
        else
            q->now = q->digest;
        q->changed = 0;
        q->stamp = -1;
    }
    if( old_config )
    {
        service->calls.free(service->config);
        service->config = old_config;
        build->options = old_options;
        service_root_rels(service);
    }
    build->start_ns = old_start_ns;
    request_free(&request);
    result->status = (enum SSC_ServiceStatus)status;
    result->ms_total = ms_since(t_start);
    build->say_text = NULL;
    return store_finish(store);
}

/* ------------------------------------------------------------------ */
/* The handle                                                          */
/* ------------------------------------------------------------------ */

const struct SSC_ServiceResult*
SSC_ResidentFailure(
    int status,
    const char* why)
{
    struct ResultStore* store = (struct ResultStore*)ToriMem_Calloc(ToriMem_Compiler(), 1, sizeof(*store));

    assert(store);
    assert(why);
    buf_printf(&store->diagnostics, "sscompile: %s\n", why);
    store->result.status = (enum SSC_ServiceStatus)status;
    return store_finish(store);
}

void
SSC_ServiceResultRelease(const struct SSC_ServiceResult* result)
{
    /* The result is the first member of its store. */
    struct ResultStore* store = (struct ResultStore*)(void*)result;

    if( !store )
        return;
    store_free(store);
    ToriMem_Free(ToriMem_Compiler(), store);
}

struct SSC_Service*
SSC_ResidentOpen(
    struct SSC_BuildConfig* config,
    const struct SSC_BuildConfigCalls* calls,
    uint32_t flags,
    const struct SSC_ServiceResult** out_result)
{
    struct SSC_Service* service = (struct SSC_Service*)ToriMem_Calloc(ToriMem_Compiler(), 1, sizeof(*service));
    struct SSC_BuildOptions* options;
    struct Build* build;
    struct ResultStore* store;
    struct SSC_ServiceResult* result;
    double t_start = now_seconds();
    int status;

    assert(service);
    assert(config);
    assert(calls);
    assert(out_result);
    service->calls = *calls;
    options = service->calls.options(config);
    options->full = (flags & SSC_SERVICE_FULL) != 0;
    options->verify_content = (flags & SSC_SERVICE_VERIFY_CONTENT) != 0;
    options->renumber = (flags & SSC_SERVICE_RENUMBER) != 0;
    options->verbose = (flags & SSC_SERVICE_VERBOSE) != 0;
    service->config = config;
    build = &service->build;
    store = &service->store;
    result = &store->result;
    build_init(build, options);
    map_init(&service->unit_by_rel);
    build->say_text = &store->diagnostics;
    status = build_pack(build, 1);
    if( status != 0 )
    {
        struct ResultStore* failure = (struct ResultStore*)ToriMem_Calloc(ToriMem_Compiler(), 1, sizeof(*failure));

        assert(failure);
        failure->diagnostics = store->diagnostics;
        memset(&store->diagnostics, 0, sizeof(store->diagnostics));
        failure->result.status = status == 1 ? SSC_SERVICE_COMPILE_ERROR : SSC_SERVICE_IO_ERROR;
        *out_result = store_finish(failure);
        build_release(build);
        store_free(store);
        map_free(&service->unit_by_rel);
        service->calls.free(config);
        ToriMem_Free(ToriMem_Compiler(), service);
        return NULL;
    }
    /* The folder's lock is held only while the folder is read or written (the
     * open, a save): a command-line sscompile on the same folder waits for
     * those, not for the service's lifetime. */
    lock_release(&build->lock);
    build->locked = 0;
    /* Kept from here: the build as the command line would leave it, less what
     * only the command line reads again. */
    options->full = 0;
    options->renumber = 0;
    state_free(&build->previous);
    ToriMem_Free(ToriMem_Compiler(), build->previous_blob_hash);
    ToriMem_Free(ToriMem_Compiler(), build->previous_blob_known);
    build->previous_blob_hash = NULL;
    build->previous_blob_known = NULL;
    build->previous_blob_count = 0;
    map_free(&build->previous_input_by_path);
    map_init(&build->previous_input_by_path);
    map_free(&build->unit_by_path);
    map_init(&build->unit_by_path);
    for( int i = 0; i < build->query_count; i++ )
    {
        build->queries[i].digest = build->queries[i].now;
        build->queries[i].changed = 0;
    }
    service_index_units(service);
    service_root_rels(service);
    service_images_build(service);
    for( int u = 0; u < build->unit_count; u++ )
    {
        struct Unit* unit = &build->units[u];

        if( unit->compiled || unit->status != UNIT_UNCHANGED )
            unit->read_ns = build->start_ns;
        unit_rows_refresh(build, unit);
        store_unit_rows(store, unit->rel, unit->row, unit->row_length);
        result->compiled_count += unit->compiled;
        unit->status = UNIT_UNCHANGED;
        unit->compiled = 0;
        unit->dirty = 0;
    }
    head_text(build, &service->head);
    buf_u8(&service->head, 0);
    service->head.length--;
    for( int id = 0; id < build->id_count; id++ )
    {
        if( build->by_id[id] && build->by_id[id]->length )
            service_store_script(store, build, id, 'a');
    }
    result->complete = 1;
    result->head_text = (const char*)service->head.data;
    result->head_length = service->head.length;
    result->head_changed = 1;
    result->entry_count = build->id_count;
    result->compiler_version = SSVM_COMPILER_VERSION;
    result->info_changed = 1;
    result->dbg_changed = 1;
    say(build, 0, "sscompile: open: %d units (%d compiled), %d scripts in %d ids\n", build->unit_count,
        result->compiled_count, result->changed_count, build->id_count);
    build->say_text = NULL;
    result->ms_total = ms_since(t_start);
    *out_result = store_finish(store);
    return service;
}

const struct SSC_ServiceResult*
SSC_ServiceBuild(
    struct SSC_Service* service,
    const char* const* changed,
    int changed_count,
    const char* const* deleted,
    int deleted_count,
    uint32_t flags)
{
    assert(service);
    assert(changed_count >= 0);
    assert(deleted_count >= 0);
    assert(changed_count == 0 || changed);
    assert(deleted_count == 0 || deleted);
    return service_build(service, changed, changed_count, deleted, deleted_count, flags);
}

int32_t
SSC_ServiceEntryCount(const struct SSC_Service* service)
{
    assert(service);
    return service->build.id_count;
}

int
SSC_ServiceScriptAt(
    const struct SSC_Service* service,
    int32_t id,
    struct SSC_ServiceScript* out)
{
    const struct UnitScript* script;

    assert(service);
    assert(out);
    memset(out, 0, sizeof(*out));
    if( id < 0 || id >= service->build.id_count )
        return 0;
    script = service->build.by_id[id];
    if( !script || !script->length )
        return 0;
    out->id = id;
    out->name = service->build.id_names[id];
    out->bytes = script->blob;
    out->length = script->length;
    out->hash = script->hash;
    out->local_names = script->names_length ? script->names : NULL;
    return 1;
}

static char*
buf_take(
    struct Buf* buf,
    size_t* out_length)
{
    buf_u8(buf, 0);
    if( out_length )
        *out_length = buf->length - 1;
    return (char*)buf->data;
}

/* The text readers hand out plain malloc'd memory: the caller frees it with
 * free(), outside the compiler's allocator. */
static char*
plain_copy(
    struct Buf* buf,
    size_t* out_length)
{
    size_t length;
    char* text = buf_take(buf, &length);
    char* copy = (char*)malloc(length + 1);

    assert(copy);
    memcpy(copy, text, length + 1);
    ToriMem_Free(ToriMem_Compiler(), text);
    if( out_length )
        *out_length = length;
    return copy;
}

char*
SSC_ServiceManifestText(
    const struct SSC_Service* service,
    size_t* out_length)
{
    struct Buf text;

    assert(service);
    memset(&text, 0, sizeof(text));
    manifest_text((struct Build*)&service->build, &text);
    return plain_copy(&text, out_length);
}

char*
SSC_ServiceManifestUnit(
    const struct SSC_Service* service,
    const char* path,
    size_t* out_length)
{
    struct Buf text;
    int index;

    assert(service);
    assert(path);
    index = service_unit_by_rel((struct SSC_Service*)service, path);
    if( index < 0 )
        return NULL;
    memset(&text, 0, sizeof(text));
    unit_rows_text((struct Build*)&service->build, &service->build.units[index], &text);
    return plain_copy(&text, out_length);
}

char*
SSC_ServiceDbgText(
    const struct SSC_Service* service,
    size_t* out_length)
{
    struct Buf text;

    assert(service);
    memset(&text, 0, sizeof(text));
    dbg_text((struct Build*)&service->build, &text);
    return plain_copy(&text, out_length);
}

char*
SSC_ServiceScriptsPackText(
    const struct SSC_Service* service,
    size_t* out_length)
{
    const struct Build* build;
    struct Buf text;

    assert(service);
    build = &service->build;
    memset(&text, 0, sizeof(text));
    scripts_pack_head(&text);
    for( int id = 0; id < build->id_count; id++ )
    {
        if( build->by_id[id] && build->by_id[id]->length )
            buf_printf(&text, "%d = %s\n", id, build->id_names[id]);
    }
    return plain_copy(&text, out_length);
}

static int
service_save_locked(
    struct SSC_Service* service,
    uint32_t flags,
    char* why,
    size_t why_size)
{
    struct Build* build;
    const char* out;
    char path[1100];

    assert(service);
    assert(why);
    build = &service->build;
    out = build->options->out;
    why[0] = '\0';
    snprintf(path, sizeof(path), "%s/ssc.state", out);
    if( !state_write(build, path, build->generation, build->dat_size, build->dat_hash, build->idx_size,
                     build->idx_hash) )
    {
        snprintf(why, why_size, "cannot write %s", path);
        return 0;
    }
    if( flags & SSC_SERVICE_SAVE_OUTPUTS )
    {
        struct Buf dat;
        struct Buf idx;
        struct Buf manifest;
        struct SSC_BlobStats stats;
        int ok = 1;

        memset(&dat, 0, sizeof(dat));
        memset(&idx, 0, sizeof(idx));
        memset(&manifest, 0, sizeof(manifest));
        put_be32(&dat, (uint32_t)build->id_count);
        put_be32(&dat, SSVM_COMPILER_VERSION);
        put_be32(&idx, (uint32_t)build->id_count);
        for( int id = 0; id < build->id_count; id++ )
        {
            const struct UnitScript* script = build->by_id[id];

            put_be32(&idx, script && script->length ? script->length : 0);
            if( script && script->length )
                buf_put(&dat, script->blob, script->length);
        }
        snprintf(path, sizeof(path), "%s/script.dat", out);
        ok = write_file_atomic(path, dat.data, dat.length);
        snprintf(path, sizeof(path), "%s/script.idx", out);
        ok = ok && write_file_atomic(path, idx.data, idx.length);
        ok = ok && build_write_dbg(build);
        ok = ok && build_write_blobs(build, &stats);
        manifest_text(build, &manifest);
        snprintf(path, sizeof(path), "%s/pack.manifest", out);
        ok = ok && write_file_atomic(path, manifest.data, manifest.length);
        ToriMem_Free(ToriMem_Compiler(), dat.data);
        ToriMem_Free(ToriMem_Compiler(), idx.data);
        ToriMem_Free(ToriMem_Compiler(), manifest.data);
        if( !ok )
        {
            snprintf(why, why_size, "cannot write the outputs into %s", out);
            return 0;
        }
        touch_outputs(out);
    }
    return 1;
}

int
SSC_ServiceSave(
    struct SSC_Service* service,
    uint32_t flags,
    char* why,
    size_t why_size)
{
    struct BuildLock lock;
    int ok;

    assert(service);
    assert(why);
    if( !make_directory(service->build.options->out) || !lock_take(&lock, service->build.options->out) )
    {
        snprintf(why, why_size, "cannot lock %s/.pack.lock", service->build.options->out);
        return 0;
    }
    ok = service_save_locked(service, flags, why, why_size);
    lock_release(&lock);
    return ok;
}

void
SSC_ServiceClose(struct SSC_Service* service)
{
    if( !service )
        return;
    build_release(&service->build);
    store_free(&service->store);
    map_free(&service->unit_by_rel);
    for( int i = 0; i < service->root_rel_count; i++ )
        ToriMem_Free(ToriMem_Compiler(), service->root_rels[i]);
    ToriMem_Free(ToriMem_Compiler(), service->root_rels);
    ToriMem_Free(ToriMem_Compiler(), service->head.data);
    ToriMem_Free(ToriMem_Compiler(), service->dat.data);
    ToriMem_Free(ToriMem_Compiler(), service->idx.data);
    ToriMem_Free(ToriMem_Compiler(), service->dat_at);
    service->calls.free(service->config);
    ToriMem_Free(ToriMem_Compiler(), service);
}

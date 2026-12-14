/*
 * The server cache's input manifest: see torirs_pack_inputs.h.
 */
#include "torirs_pack_inputs.h"

#include "../serverscript/ssc_hash.h"
#include "torirs_server_revconfig.h"
#include "torirs_spawn_text.h"

#include "rscache_alloc.h"
#include "rscache_dirkind.h"
#include "rscache_serverpack.h"

#include <assert.h>
#include <dirent.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#if defined(_WIN32)
#include <direct.h>
#include <time.h>
#include <windows.h>
#define pack_inputs_getcwd _getcwd
#else
#include <unistd.h>
#define pack_inputs_getcwd getcwd
#endif

enum
{
    PATH_CAP = 2048,
};

struct Entry
{
    char* path;
    long long size;
    long long mtime;
    uint64_t hash;
};

struct TorirsPackInputs
{
    /* As given (for reading) and canonical (for spelling paths against). */
    char content[PATH_CAP];
    char content_canon[PATH_CAP];
    /* TorirsPackInputs_SetRoot: the tree the content root sits in, and the
     * way up to it from the content root (`../..`). Empty: none. */
    char root_canon[PATH_CAP];
    char root_up[PATH_CAP];
    /* TorirsPackInputs_SetOutside: a directory outside the content root whose
     * files keep their absolute paths. Empty: none. */
    char outside_canon[PATH_CAP];
    char spawns[PATH_CAP];
    char blobs[PATH_CAP];
    /* TorirsPackInputs_SetWalk: the directories walked in place of the
     * tree's server-pack inputs, space-separated. Empty: the tree's. */
    char walk[PATH_CAP];
    struct Entry* entries;
    int count;
    int capacity;
    /* TorirsPackInputs_SetPrevious: the previous build's `input` lines, by
     * path, and its inputs.stat. NULL: every input is read. */
    struct Entry* previous;
    int previous_count;
    int32_t* previous_slots;
    uint32_t previous_mask;
    struct TorirsPackInputsStat* previous_stat;
    /* When this build began looking at its inputs (inputs.stat's `built`). */
    long long built;
    /* The paths (as added) whose hash the previous build vouched for. */
    char** vouched;
    int vouched_count;
    int vouched_capacity;
    int32_t* vouched_slots;
    uint32_t vouched_mask;
};

static uint32_t
path_hash(const char* path);

/* ---- paths ------------------------------------------------------------------ */

static int
path_is_absolute(const char* path)
{
    return path[0] == '/' || path[0] == '\\' ||
           (path[0] && path[1] == ':' && (path[2] == '/' || path[2] == '\\'));
}

/* `path` made absolute (against the working directory) and lexically
 * normalised: `/` separators, no `.`, no `..`, no doubled or trailing `/`.
 * Links are not followed: an editor save lane's mirror of symlinks keeps its
 * own paths. */
static void
path_canon(
    const char* path,
    char* out,
    size_t cap)
{
    char joined[PATH_CAP * 2];
    char* segments[512];
    int count = 0;
    size_t at = 0;
    char* cursor;
    int drive = 0;

    assert(path);
    assert(out);
    if( path_is_absolute(path) )
        snprintf(joined, sizeof(joined), "%s", path);
    else
    {
        char cwd[PATH_CAP];

        if( !pack_inputs_getcwd(cwd, sizeof(cwd)) )
            snprintf(cwd, sizeof(cwd), "%s", ".");
        snprintf(joined, sizeof(joined), "%s/%s", cwd, path);
    }
    for( char* c = joined; *c; c++ )
    {
        if( *c == '\\' )
            *c = '/';
    }
    cursor = joined;
    if( cursor[0] && cursor[1] == ':' )
    {
        drive = 1;
        cursor += 2;
    }
    /* Split in place on `/` (no strtok: the check calls this from inside a
     * walk, and its caller's parse must not be disturbed). */
    while( *cursor )
    {
        char* token;

        while( *cursor == '/' )
            cursor++;
        if( !*cursor )
            break;
        token = cursor;
        while( *cursor && *cursor != '/' )
            cursor++;
        if( *cursor )
            *cursor++ = '\0';
        if( strcmp(token, ".") == 0 )
            continue;
        if( strcmp(token, "..") == 0 )
        {
            if( count > 0 )
                count--;
            continue;
        }
        assert(count < (int)(sizeof(segments) / sizeof(segments[0])));
        segments[count++] = token;
    }
    out[0] = '\0';
    if( drive )
        at += (size_t)snprintf(out, cap, "%c:", joined[0]);
    if( count == 0 )
        snprintf(out + at, cap - at, "%s", "/");
    for( int s = 0; s < count && at < cap; s++ )
        at += (size_t)snprintf(out + at, cap - at, "/%s", segments[s]);
}

/* A canonical path as the manifest spells it: relative to the content root
 * when it is under it; else, with a root (`root_canon`, `root_up` the way up
 * to it), relative to the content root through `root_up` when it is under the
 * root; else canonical and absolute. Both ends spell with this. */
static void
spell_canon(
    const char* content_canon,
    const char* root_canon,
    const char* root_up,
    const char* canon,
    char* out,
    size_t cap)
{
    size_t length = strlen(content_canon);
    size_t root_length = strlen(root_canon);

    if( strncmp(canon, content_canon, length) == 0 && canon[length] == '/' )
        snprintf(out, cap, "%s", canon + length + 1);
    else if( root_length && strncmp(canon, root_canon, root_length) == 0 &&
             canon[root_length] == '/' )
        snprintf(out, cap, "%s/%s", root_up, canon + root_length + 1);
    else
        snprintf(out, cap, "%s", canon);
}

/* How the manifest spells `path` (spell_canon). */
static void
path_spell(
    const struct TorirsPackInputs* inputs,
    const char* path,
    char* out,
    size_t cap)
{
    char canon[PATH_CAP];

    path_canon(path, canon, sizeof(canon));
    spell_canon(inputs->content_canon, inputs->root_canon, inputs->root_up, canon, out, cap);
}

/* `up` is `..` segments only (`..`, `../..`): the root line's grammar. */
static int
up_ok(const char* up)
{
    int segments = 0;

    while( *up )
    {
        if( strncmp(up, "..", 2) != 0 || (up[2] != '/' && up[2] != '\0') )
            return 0;
        segments++;
        up += up[2] ? 3 : 2;
    }
    return segments > 0;
}

/* A manifest path back to one this process can open. */
static void
path_open(
    const char* content_dir,
    const char* spelled,
    char* out,
    size_t cap)
{
    if( path_is_absolute(spelled) )
        snprintf(out, cap, "%s", spelled);
    else
        snprintf(out, cap, "%s/%s", content_dir, spelled);
}

/* ---- one file ------------------------------------------------------------- */

/*
 * An mtime at full resolution, nanoseconds since 1970: st_mtim on POSIX, the
 * FILETIME (100 ns) on Windows, where stat()'s st_mtime is whole seconds (and
 * msvcrt's an hour off for a summer file read in winter). The same function
 * in sscompile (ssc_build.c) and the server's boot check
 * (torirs_server_packcheck.c): their mtimes meet in inputs.stat.
 */
#if defined(_WIN32)
static long long
filetime_ns(const FILETIME* time)
{
    uint64_t ticks = ((uint64_t)time->dwHighDateTime << 32) | time->dwLowDateTime;

    return ((long long)ticks - 116444736000000000LL) * 100;
}
#endif

static long long file_mtime_ns(const char* path, const struct stat* info);

long long
TorirsPackInputs_FileMtime(
    const char* path,
    const struct stat* info)
{
    assert(path);
    assert(info);
    return file_mtime_ns(path, info);
}

static long long
file_mtime_ns(
    const char* path,
    const struct stat* info)
{
#if defined(__APPLE__)
    (void)path;
    return (long long)info->st_mtimespec.tv_sec * 1000000000 + info->st_mtimespec.tv_nsec;
#elif defined(_WIN32)
    WIN32_FILE_ATTRIBUTE_DATA data;

    if( GetFileAttributesExA(path, GetFileExInfoStandard, &data) )
        return filetime_ns(&data.ftLastWriteTime);
    return (long long)info->st_mtime * 1000000000;
#else
    (void)path;
    return (long long)info->st_mtim.tv_sec * 1000000000 + info->st_mtim.tv_nsec;
#endif
}

/* Now, as file_mtime_ns states a time. */
static long long
now_ns(void)
{
#if defined(_WIN32)
    FILETIME now;

    GetSystemTimeAsFileTime(&now);
    return filetime_ns(&now);
#else
    struct timespec now;

    clock_gettime(CLOCK_REALTIME, &now);
    return (long long)now.tv_sec * 1000000000 + now.tv_nsec;
#endif
}

/* The hash of the file's bytes. 1, or 0 when it does not read. */
static int
file_hash(
    const char* path,
    uint64_t* out_hash,
    long long* out_size)
{
    FILE* file = fopen(path, "rb");
    unsigned char* data;
    long size;

    if( !file )
        return 0;
    if( fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0 )
    {
        fclose(file);
        return 0;
    }
    data = malloc(size > 0 ? (size_t)size : 1);
    assert(data);
    if( size > 0 && fread(data, 1, (size_t)size, file) != (size_t)size )
    {
        free(data);
        fclose(file);
        return 0;
    }
    fclose(file);
    *out_hash = ssc_hash_bytes(data, (size_t)size, SSC_HASH_SEED);
    *out_size = size;
    free(data);
    return 1;
}

static void
entry_push(
    struct TorirsPackInputs* inputs,
    const char* spelled,
    long long size,
    long long mtime,
    uint64_t hash)
{
    struct Entry* entry;

    if( inputs->count == inputs->capacity )
    {
        inputs->capacity = inputs->capacity ? inputs->capacity * 2 : 1024;
        inputs->entries = realloc(inputs->entries, (size_t)inputs->capacity * sizeof(*entry));
        assert(inputs->entries);
    }
    entry = &inputs->entries[inputs->count++];
    entry->path = strdup(spelled);
    assert(entry->path);
    entry->size = size;
    entry->mtime = mtime;
    entry->hash = hash;
}

/* ---- writing ---------------------------------------------------------------- */

struct TorirsPackInputs*
TorirsPackInputs_New(const char* content_dir)
{
    struct TorirsPackInputs* inputs = calloc(1, sizeof(*inputs));

    assert(content_dir);
    assert(inputs);
    /* Before any input is looked at: the racy rule's moment (inputs.stat). */
    inputs->built = now_ns();
    snprintf(inputs->content, sizeof(inputs->content), "%s", content_dir);
    path_canon(content_dir, inputs->content_canon, sizeof(inputs->content_canon));
    return inputs;
}

int
TorirsPackInputs_IsAncestor(
    const char* dir,
    const char* path)
{
    char a[PATH_CAP];
    char b[PATH_CAP];
    size_t length;

    assert(dir);
    assert(path);
    path_canon(dir, a, sizeof(a));
    path_canon(path, b, sizeof(b));
    length = strlen(a);
    return strncmp(b, a, length) == 0 && b[length] == '/';
}

void
TorirsPackInputs_SetOutside(
    struct TorirsPackInputs* inputs,
    const char* dir)
{
    assert(inputs);
    assert(dir);
    path_canon(dir, inputs->outside_canon, sizeof(inputs->outside_canon));
}

/** 1 when absolute `path` is under TorirsPackInputs_SetOutside's directory. */
static int
path_outside_allowed(
    const struct TorirsPackInputs* inputs,
    const char* path)
{
    size_t const length = strlen(inputs->outside_canon);
    return length > 0 && strncmp(path, inputs->outside_canon, length) == 0 && path[length] == '/';
}

void
TorirsPackInputs_SetRoot(
    struct TorirsPackInputs* inputs,
    const char* root_dir)
{
    char canon[PATH_CAP];
    size_t length;
    int depth = 0;
    size_t at = 0;

    assert(inputs);
    assert(root_dir);
    path_canon(root_dir, canon, sizeof(canon));
    length = strlen(canon);
    /* An ancestor of the content root, strictly. */
    assert(strncmp(inputs->content_canon, canon, length) == 0);
    assert(inputs->content_canon[length] == '/');
    for( const char* c = inputs->content_canon + length; *c; c++ )
    {
        if( *c == '/' )
            depth++;
    }
    snprintf(inputs->root_canon, sizeof(inputs->root_canon), "%s", canon);
    inputs->root_up[0] = '\0';
    for( int d = 0; d < depth; d++ )
        at += (size_t)snprintf(inputs->root_up + at, sizeof(inputs->root_up) - at, "%s..",
                               d ? "/" : "");
}

void
TorirsPackInputs_Free(struct TorirsPackInputs* inputs)
{
    if( !inputs )
        return;
    for( int i = 0; i < inputs->count; i++ )
        free(inputs->entries[i].path);
    free(inputs->entries);
    for( int i = 0; i < inputs->previous_count; i++ )
        free(inputs->previous[i].path);
    free(inputs->previous);
    for( int i = 0; i < inputs->vouched_count; i++ )
        free(inputs->vouched[i]);
    free(inputs->vouched);
    free(inputs->vouched_slots);
    free(inputs->previous_slots);
    if( inputs->previous_stat )
    {
        TorirsPackInputsStat_Free(inputs->previous_stat);
        free(inputs->previous_stat);
    }
    free(inputs);
}

void
TorirsPackInputs_SetPrevious(
    struct TorirsPackInputs* inputs,
    const char* manifest,
    size_t length,
    const char* previous_cache_dir)
{
    const char* at;
    const char* end;
    uint32_t slot_count = 1024;

    assert(inputs);
    assert(manifest);
    assert(previous_cache_dir);
    assert(inputs->count == 0);
    assert(!inputs->previous);
    at = manifest;
    end = manifest + length;
    while( at < end )
    {
        const char* line_end = memchr(at, '\n', (size_t)(end - at));
        size_t line_length = line_end ? (size_t)(line_end - at) : (size_t)(end - at);
        char line[PATH_CAP + 64];
        long long size;
        uint64_t hash;
        int offset = 0;

        if( line_length < sizeof(line) )
        {
            memcpy(line, at, line_length);
            line[line_length] = '\0';
            if( sscanf(line, "input %lld %" SCNx64 " %n", &size, &hash, &offset) == 2 && offset > 0 &&
                line[offset] )
            {
                struct Entry* entry;

                if( inputs->previous_count % 1024 == 0 )
                {
                    inputs->previous = realloc(inputs->previous,
                                               ((size_t)inputs->previous_count + 1024) *
                                                   sizeof(*inputs->previous));
                    assert(inputs->previous);
                }
                entry = &inputs->previous[inputs->previous_count++];
                entry->path = strdup(line + offset);
                assert(entry->path);
                entry->size = size;
                entry->mtime = 0;
                entry->hash = hash;
            }
        }
        at += line_length + 1;
    }
    while( slot_count < (uint32_t)inputs->previous_count * 2 + 16 )
        slot_count *= 2;
    inputs->previous_mask = slot_count - 1;
    inputs->previous_slots = malloc(slot_count * sizeof(*inputs->previous_slots));
    assert(inputs->previous_slots);
    memset(inputs->previous_slots, -1, slot_count * sizeof(*inputs->previous_slots));
    for( int i = 0; i < inputs->previous_count; i++ )
    {
        uint32_t slot = path_hash(inputs->previous[i].path) & inputs->previous_mask;

        while( inputs->previous_slots[slot] >= 0 )
            slot = (slot + 1) & inputs->previous_mask;
        inputs->previous_slots[slot] = i;
    }
    inputs->previous_stat = calloc(1, sizeof(*inputs->previous_stat));
    assert(inputs->previous_stat);
    TorirsPackInputsStat_Load(inputs->previous_stat, previous_cache_dir);
}

/* The previous build's hash of `spelled`, when its inputs.stat vouches for
 * the file at this size and mtime and its manifest lists it at this size:
 * the rule the server's boot check reads inputs.stat by. 1, or 0: read it. */
static int
previous_hash(
    const struct TorirsPackInputs* inputs,
    const char* spelled,
    long long size,
    long long mtime,
    uint64_t* out_hash)
{
    long long vouched = 0;
    uint32_t slot;

    if( !inputs->previous_stat ||
        !TorirsPackInputsStat_Hint(inputs->previous_stat, spelled, size, &vouched) ||
        vouched != mtime )
        return 0;
    slot = path_hash(spelled) & inputs->previous_mask;
    while( inputs->previous_slots[slot] >= 0 )
    {
        const struct Entry* entry = &inputs->previous[inputs->previous_slots[slot]];

        if( strcmp(entry->path, spelled) == 0 )
        {
            if( entry->size != size )
                return 0;
            *out_hash = entry->hash;
            return 1;
        }
        slot = (slot + 1) & inputs->previous_mask;
    }
    return 0;
}

void
TorirsPackInputs_SetSpawns(
    struct TorirsPackInputs* inputs,
    const char* spawns_dir)
{
    assert(inputs);
    assert(spawns_dir);
    assert(!path_is_absolute(spawns_dir));
    snprintf(inputs->spawns, sizeof(inputs->spawns), "%s", spawns_dir);
}

void
TorirsPackInputs_SetListed(struct TorirsPackInputs* inputs)
{
    assert(inputs);
    assert(!inputs->walk[0]);
    snprintf(inputs->walk, sizeof(inputs->walk), "%s", TORIRS_PACK_INPUTS_LISTED);
}

void
TorirsPackInputs_SetWalk(
    struct TorirsPackInputs* inputs,
    const char* dir)
{
    size_t at;

    assert(inputs);
    assert(dir);
    assert(dir[0]);
    assert(!path_is_absolute(dir));
    assert(!strchr(dir, ' '));
    at = strlen(inputs->walk);
    assert(at + 1 + strlen(dir) < sizeof(inputs->walk));
    snprintf(inputs->walk + at, sizeof(inputs->walk) - at, "%s%s", at ? " " : "", dir);
}

void
TorirsPackInputs_SetBlobs(
    struct TorirsPackInputs* inputs,
    const char* blobs_dir)
{
    assert(inputs);
    assert(blobs_dir);
    path_spell(inputs, blobs_dir, inputs->blobs, sizeof(inputs->blobs));
}

static void
vouched_index(struct TorirsPackInputs* inputs)
{
    uint32_t capacity = 1024;

    while( capacity < (uint32_t)inputs->vouched_count * 2 + 16 )
        capacity *= 2;
    free(inputs->vouched_slots);
    inputs->vouched_slots = malloc(capacity * sizeof(*inputs->vouched_slots));
    assert(inputs->vouched_slots);
    memset(inputs->vouched_slots, -1, capacity * sizeof(*inputs->vouched_slots));
    inputs->vouched_mask = capacity - 1;
    for( int i = 0; i < inputs->vouched_count; i++ )
    {
        uint32_t slot = path_hash(inputs->vouched[i]) & inputs->vouched_mask;

        while( inputs->vouched_slots[slot] >= 0 )
            slot = (slot + 1) & inputs->vouched_mask;
        inputs->vouched_slots[slot] = i;
    }
}

static void
vouched_add(
    struct TorirsPackInputs* inputs,
    const char* path)
{
    if( inputs->vouched_count == inputs->vouched_capacity )
    {
        inputs->vouched_capacity = inputs->vouched_capacity ? inputs->vouched_capacity * 2 : 4096;
        inputs->vouched = realloc(inputs->vouched,
                                  (size_t)inputs->vouched_capacity * sizeof(*inputs->vouched));
        assert(inputs->vouched);
    }
    inputs->vouched[inputs->vouched_count] = strdup(path);
    assert(inputs->vouched[inputs->vouched_count]);
    inputs->vouched_count++;
    if( !inputs->vouched_slots || (uint32_t)inputs->vouched_count * 2 > inputs->vouched_mask + 1 )
        vouched_index(inputs);
    else
    {
        uint32_t slot = path_hash(path) & inputs->vouched_mask;

        while( inputs->vouched_slots[slot] >= 0 )
            slot = (slot + 1) & inputs->vouched_mask;
        inputs->vouched_slots[slot] = inputs->vouched_count - 1;
    }
}

int
TorirsPackInputs_Vouched(
    const struct TorirsPackInputs* inputs,
    const char* path)
{
    char spelled[PATH_CAP];
    uint32_t slot;

    assert(inputs);
    assert(path);
    if( !inputs->vouched_slots )
        return 0;
    path_spell(inputs, path, spelled, sizeof(spelled));
    slot = path_hash(spelled) & inputs->vouched_mask;
    while( inputs->vouched_slots[slot] >= 0 )
    {
        if( strcmp(inputs->vouched[inputs->vouched_slots[slot]], spelled) == 0 )
            return 1;
        slot = (slot + 1) & inputs->vouched_mask;
    }
    return 0;
}

/*
 * What a walk's directory listing said of the file it hands on, so the
 * callback need not stat it: Windows' listing carries each file's size and
 * write time (61,000 stat() calls were most of a following build's manifest
 * on Windows). `path` is the very pointer handed to the callback.
 */
#if defined(_WIN32)
static _Thread_local struct
{
    const char* path;
    long long size;
    long long mtime;
} g_listed;

#endif

/* The size and mtime of `path`: the listing's (g_listed), else stat()'s. */
static int
input_stat(
    const char* path,
    long long* out_size,
    long long* out_mtime)
{
    struct stat info;

#if defined(_WIN32)
    if( g_listed.path == path && g_listed.mtime >= 0 )
    {
        *out_size = g_listed.size;
        *out_mtime = g_listed.mtime;
        return 1;
    }
#endif
    if( stat(path, &info) != 0 )
        return 0;
    *out_size = (long long)info.st_size;
    *out_mtime = file_mtime_ns(path, &info);
    return 1;
}

int
TorirsPackInputs_AddFile(
    struct TorirsPackInputs* inputs,
    const char* path)
{
    char spelled[PATH_CAP];
    long long stat_size = 0;
    long long mtime = 0;
    uint64_t hash = 0;
    long long size = 0;

    assert(inputs);
    assert(path);
    if( !input_stat(path, &stat_size, &mtime) )
        return 0;
    path_spell(inputs, path, spelled, sizeof(spelled));
    if( previous_hash(inputs, spelled, stat_size, mtime, &hash) )
    {
        size = stat_size;
        vouched_add(inputs, spelled);
    }
    else if( !file_hash(path, &hash, &size) )
        return 0;
    entry_push(inputs, spelled, size, mtime, hash);
    return 1;
}

/* A path under the content root (`<content>/<rel>`) as the walk named it. */
struct WalkAdd
{
    struct TorirsPackInputs* inputs;
    int added;
};

static void
walk_add_file(
    void* user,
    const char* path)
{
    struct WalkAdd* walk = user;

    walk->added += TorirsPackInputs_AddFile(walk->inputs, path);
}

int
TorirsPackInputs_IsCacheInput(const char* path)
{
    const char* name;
    size_t prefix = strlen(TORIRSSERVER_REVCONFIG_FILE_PREFIX);
    size_t length;

    assert(path);
    name = strrchr(path, '/');
    name = name ? name + 1 : path;
    length = strlen(name);
    return !(length > prefix + 4 && strncmp(name, TORIRSSERVER_REVCONFIG_FILE_PREFIX, prefix) == 0 &&
             strcmp(name + length - 4, ".ini") == 0);
}

#if defined(_WIN32)
/* `dir`'s entries from one listing (FindFirstFileEx, large fetch): each
 * regular file to `file` with g_listed set, each directory to `subdir`
 * (NULL: skipped). A reparse point is left to stat(), which follows it. */
static void
walk_listing(
    const char* dir,
    int cache_inputs_only,
    void (*file)(
        void* user,
        const char* path),
    void (*subdir)(
        const char* dir,
        void (*file)(
            void* user,
            const char* path),
        void* user),
    void* user)
{
    char pattern[PATH_CAP * 2 + 4];
    char path[PATH_CAP * 2 + 260];
    WIN32_FIND_DATAA found;
    HANDLE handle;

    snprintf(pattern, sizeof(pattern), "%s/*", dir);
    handle = FindFirstFileExA(pattern, FindExInfoBasic, &found, FindExSearchNameMatch, NULL,
                              FIND_FIRST_EX_LARGE_FETCH);
    if( handle == INVALID_HANDLE_VALUE )
        return;
    do
    {
        int kind;

        if( found.cFileName[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, found.cFileName);
        if( found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT )
        {
            struct stat info;

            if( stat(path, &info) != 0 )
                continue;
            kind = S_ISDIR(info.st_mode) ? 1 : S_ISREG(info.st_mode) ? 0 : -1;
            g_listed.path = NULL;
        }
        else
        {
            kind = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 1 : 0;
            g_listed.path = path;
            g_listed.size = ((long long)found.nFileSizeHigh << 32) | found.nFileSizeLow;
            g_listed.mtime = filetime_ns(&found.ftLastWriteTime);
        }
        if( kind == 1 )
        {
            g_listed.path = NULL;
            if( subdir )
                subdir(path, file, user);
        }
        else if( kind == 0 && (!cache_inputs_only || TorirsPackInputs_IsCacheInput(path)) )
            file(user, path);
        g_listed.path = NULL;
    } while( FindNextFileA(handle, &found) );
    FindClose(handle);
}

static void walk_dir(
    const char* dir,
    void (*file)(
        void* user,
        const char* path),
    void* user);

static void
walk_blobs(
    const char* dir,
    void (*file)(
        void* user,
        const char* path),
    void* user)
{
    walk_listing(dir, 0, file, NULL, user);
}

static void
walk_dir(
    const char* dir,
    void (*file)(
        void* user,
        const char* path),
    void* user)
{
    walk_listing(dir, 1, file, walk_dir, user);
}
#else
/* The blob directory's files, sorted, each as `<dir>/<name>`. */
static void
walk_blobs(
    const char* dir,
    void (*file)(
        void* user,
        const char* path),
    void* user)
{
    DIR* handle = opendir(dir);
    struct dirent* entry;
    char path[PATH_CAP * 2 + 260];

    if( !handle )
        return;
    while( (entry = readdir(handle)) != NULL )
    {
        struct stat info;
        int kind;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        /* The listing's type when it gives one: 57,000 blobs were a stat()
         * each, at the build and again at every boot's check. */
        kind = RSCache_DirEntryKind(handle, entry);
        if( kind == 1 )
            continue;
        if( kind < 0 && (stat(path, &info) != 0 || (info.st_mode & S_IFDIR)) )
            continue;
        file(user, path);
    }
    closedir(handle);
}

/* Every regular file under `dir`, recursively (a `walk` directory). */
static void
walk_dir(
    const char* dir,
    void (*file)(
        void* user,
        const char* path),
    void* user)
{
    DIR* handle = opendir(dir);
    struct dirent* entry;

    while( handle && (entry = readdir(handle)) != NULL )
    {
        char path[PATH_CAP * 2];
        struct stat info;
        int kind;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        kind = RSCache_DirEntryKind(handle, entry);
        if( kind < 0 )
        {
            if( stat(path, &info) != 0 )
                continue;
            kind = S_ISDIR(info.st_mode) ? 1 : S_ISREG(info.st_mode) ? 0 : -1;
        }
        if( kind == 1 )
            walk_dir(path, file, user);
        else if( kind == 0 && TorirsPackInputs_IsCacheInput(path) )
            file(user, path);
    }
    if( handle )
        closedir(handle);
}
#endif

/* The walks both ends make: `file` gets a path it can open. `walk`, when not
 * empty, names the directories walked in place of the tree's server-pack
 * inputs (a revision that keeps its own names: TorirsPackInputs_SetWalk). */
static void
walk_all(
    const char* content_dir,
    const char* spawns,
    const char* blobs,
    const char* walk,
    void (*file)(
        void* user,
        const char* path),
    void* user)
{
    char path[PATH_CAP * 2];

    /* `walk -`: a listed build (every input a world's lists name, each its
     * own `input` line, and the lists among them): nothing to walk. */
    if( walk && strcmp(walk, TORIRS_PACK_INPUTS_LISTED) == 0 )
        ;
    else if( walk && walk[0] )
    {
        const char* word = walk;

        /* Split by hand (no strtok: the check calls this from inside its own
         * line parse). */
        while( *word )
        {
            size_t length = strcspn(word, " ");

            if( length > 0 )
            {
                snprintf(path, sizeof(path), "%s/%.*s", content_dir, (int)length, word);
                walk_dir(path, file, user);
            }
            word += length;
            while( *word == ' ' )
                word++;
        }
    }
    else
    {
        char** listed = NULL;
        int listed_count = RSCache_ServerPackInputs(content_dir, &listed);

        for( int i = 0; i < listed_count; i++ )
        {
            snprintf(path, sizeof(path), "%s/%s", content_dir, listed[i]);
            if( TorirsPackInputs_IsCacheInput(listed[i]) )
                file(user, path);
            RSCACHE_FREE(listed[i]); /* RSCache_ServerPackInputs' */
        }
        RSCACHE_FREE(listed);
    }
    if( spawns && spawns[0] )
    {
        /* One or more directories (a world names its own spawn folder, which
         * the tree's walk does not enter, after the tree's). */
        const char* word = spawns;

        while( *word )
        {
            size_t length = strcspn(word, " ");

            if( length > 0 )
            {
                snprintf(path, sizeof(path), "%s/%.*s", content_dir, (int)length, word);
                ToriRSSpawnText_Walk(path, file, user);
            }
            word += length;
            while( *word == ' ' )
                word++;
        }
    }
    if( blobs && blobs[0] )
    {
        path_open(content_dir, blobs, path, sizeof(path));
        walk_blobs(path, file, user);
    }
}

int
TorirsPackInputs_AddWalks(struct TorirsPackInputs* inputs)
{
    struct WalkAdd walk;

    assert(inputs);
    walk.inputs = inputs;
    walk.added = 0;
    walk_all(inputs->content, inputs->spawns, inputs->blobs,
             inputs->walk, walk_add_file, &walk);
    return walk.added;
}

static int
entry_order(
    const void* a,
    const void* b)
{
    return strcmp(((const struct Entry*)a)->path, ((const struct Entry*)b)->path);
}

char*
TorirsPackInputs_Text(
    struct TorirsPackInputs* inputs,
    size_t* out_length)
{
    size_t capacity = 256 + sizeof(inputs->spawns) + sizeof(inputs->blobs) +
                      sizeof(inputs->walk);
    size_t at = 0;
    char* text;
    int kept = 0;

    assert(inputs);
    assert(out_length);
    if( inputs->count > 1 )
        qsort(inputs->entries, (size_t)inputs->count, sizeof(*inputs->entries), entry_order);
    /* One line per path: a file two walks reach (a name table under pack/ that
     * the layout also lists) was read once. */
    for( int i = 0; i < inputs->count; i++ )
    {
        if( kept > 0 && strcmp(inputs->entries[kept - 1].path, inputs->entries[i].path) == 0 )
        {
            free(inputs->entries[i].path);
            continue;
        }
        inputs->entries[kept++] = inputs->entries[i];
    }
    inputs->count = kept;
    for( int i = 0; i < inputs->count; i++ )
    {
        if( path_is_absolute(inputs->entries[i].path) &&
            !path_outside_allowed(inputs, inputs->entries[i].path) )
        {
            fprintf(stderr,
                    "torirspack: %s is outside the content root %s and no `root` reaches it: "
                    "the server cache names its inputs relative to the tree, so that one built "
                    "elsewhere is the same cache. Move it under the tree, or give the layout a "
                    "registers tree that holds both (TorirsPackInputs_SetRoot)\n",
                    inputs->entries[i].path, inputs->content);
            return NULL;
        }
        capacity += strlen(inputs->entries[i].path) + 80;
    }
    if( inputs->blobs[0] && path_is_absolute(inputs->blobs) && !path_outside_allowed(inputs, inputs->blobs) )
    {
        fprintf(stderr,
                "torirspack: the scripts' blobs %s are outside the content root %s and no "
                "`root` reaches them (see above)\n",
                inputs->blobs, inputs->content);
        return NULL;
    }
    text = malloc(capacity);
    assert(text);
    at += (size_t)snprintf(text + at, capacity - at, "%s\nspawns %s\nblobs %s\n",
                           TORIRS_PACK_INPUTS_HEADER,
                           inputs->spawns[0] ? inputs->spawns : "-",
                           inputs->blobs[0] ? inputs->blobs : "-");
    if( inputs->root_up[0] )
        at += (size_t)snprintf(text + at, capacity - at, "root %s\n", inputs->root_up);
    if( inputs->walk[0] )
        at += (size_t)snprintf(text + at, capacity - at, "walk %s\n", inputs->walk);
    for( int i = 0; i < inputs->count; i++ )
    {
        const struct Entry* entry = &inputs->entries[i];

        at += (size_t)snprintf(text + at, capacity - at, "input %lld %016" PRIx64 " %s\n",
                               entry->size, entry->hash, entry->path);
    }
    assert(at < capacity);
    *out_length = at;
    return text;
}

/* ---- inputs.stat and the stored script manifest ------------------------------- */

static uint32_t
path_hash(const char* path);

struct StatLine
{
    char* path;
    long long size;
    long long mtime;
};

static int
stat_line_order(
    const void* a,
    const void* b)
{
    return strcmp(((const struct StatLine*)a)->path, ((const struct StatLine*)b)->path);
}

static void
stat_line_push(
    struct StatLine** lines,
    int* count,
    int* capacity,
    const char* path,
    size_t path_length,
    long long size,
    long long mtime)
{
    if( *count == *capacity )
    {
        *capacity = *capacity ? *capacity * 2 : 4096;
        *lines = realloc(*lines, (size_t)*capacity * sizeof(**lines));
        assert(*lines);
    }
    (*lines)[*count].path = malloc(path_length + 1);
    assert((*lines)[*count].path);
    memcpy((*lines)[*count].path, path, path_length);
    (*lines)[*count].path[path_length] = '\0';
    (*lines)[*count].size = size;
    (*lines)[*count].mtime = mtime;
    (*count)++;
}

/* The `input` / `unit` lines of sscompile's pack.manifest, one at a time:
 * 1 with the fields, 0 for any other line. `*path`/`*path_length` point into
 * `line` (which is `length` bytes, no newline). */
static int
script_manifest_line(
    const char* line,
    size_t length,
    int* is_unit,
    long long* size,
    long long* mtime,
    uint64_t* hash,
    const char** path,
    size_t* path_length)
{
    char buffer[PATH_CAP + 128];
    unsigned rev = 0;
    int at = 0;

    if( length >= sizeof(buffer) )
        return 0;
    memcpy(buffer, line, length);
    buffer[length] = '\0';
    if( strncmp(buffer, "input ", 6) == 0 )
    {
        *is_unit = 0;
        if( sscanf(buffer + 6, "%lld %lld %" SCNx64 " %n", size, mtime, hash, &at) != 3 || at <= 0 )
            return 0;
        at += 6;
    }
    else if( strncmp(buffer, "unit ", 5) == 0 )
    {
        *is_unit = 1;
        if( sscanf(buffer + 5, "%lld %lld %" SCNx64 " %u %n", size, mtime, hash, &rev, &at) != 4 ||
            at <= 0 )
            return 0;
        at += 5;
    }
    else
        return 0;
    if( !buffer[at] )
        return 0;
    *path = line + at;
    *path_length = length - (size_t)at;
    return 1;
}

char*
TorirsPackInputs_StatText(
    struct TorirsPackInputs* inputs,
    const char* script_manifest,
    size_t script_size,
    size_t* out_length)
{
    struct StatLine* lines = NULL;
    int count = 0;
    int capacity = 0;
    size_t text_capacity = 64;
    size_t at = 0;
    char* text;
    int kept = 0;

    assert(inputs);
    assert(out_length);
    for( int i = 0; i < inputs->count; i++ )
        stat_line_push(&lines, &count, &capacity, inputs->entries[i].path,
                       strlen(inputs->entries[i].path), inputs->entries[i].size,
                       inputs->entries[i].mtime);
    if( script_size > 0 )
    {
        const char* line = script_manifest;
        const char* end = script_manifest + script_size;

        assert(script_manifest);
        while( line < end )
        {
            const char* newline = memchr(line, '\n', (size_t)(end - line));
            size_t length = newline ? (size_t)(newline - line) : (size_t)(end - line);
            int is_unit;
            long long size;
            long long mtime;
            uint64_t hash;
            const char* path;
            size_t path_length;

            if( script_manifest_line(line, length, &is_unit, &size, &mtime, &hash, &path,
                                     &path_length) )
                stat_line_push(&lines, &count, &capacity, path, path_length, size, mtime);
            line += length + 1;
        }
    }
    if( count > 1 )
        qsort(lines, (size_t)count, sizeof(*lines), stat_line_order);
    for( int i = 0; i < count; i++ )
    {
        if( kept > 0 && strcmp(lines[kept - 1].path, lines[i].path) == 0 )
        {
            free(lines[i].path);
            continue;
        }
        lines[kept++] = lines[i];
    }
    count = kept;
    for( int i = 0; i < count; i++ )
        text_capacity += strlen(lines[i].path) + 64;
    text = malloc(text_capacity);
    assert(text);
    at += (size_t)snprintf(text + at, text_capacity - at, "%s\nbuilt %lld\n",
                           TORIRS_PACK_INPUTS_STAT_HEADER, inputs->built);
    for( int i = 0; i < count; i++ )
    {
        at += (size_t)snprintf(text + at, text_capacity - at, "stat %lld %lld %s\n", lines[i].size,
                               lines[i].mtime, lines[i].path);
        free(lines[i].path);
    }
    free(lines);
    assert(at < text_capacity);
    *out_length = at;
    return text;
}

char*
TorirsPackInputs_ScriptManifestStored(
    const char* text,
    size_t size,
    size_t* out_length)
{
    static const char header[] = "torirs-script-pack 1";
    const char* line;
    const char* end;
    char* out;
    size_t at = 0;
    size_t capacity;

    assert(text);
    assert(out_length);
    if( size < sizeof(header) - 1 || memcmp(text, header, sizeof(header) - 1) != 0 )
        return NULL;
    capacity = size + 64;
    out = malloc(capacity);
    assert(out);
    at += (size_t)snprintf(out, capacity, "%s\n", TORIRS_SCRIPT_PACK_STORED_HEADER);
    end = text + size;
    for( line = text; line < end; )
    {
        const char* newline = memchr(line, '\n', (size_t)(end - line));
        size_t length = newline ? (size_t)(newline - line) : (size_t)(end - line);
        int is_unit;
        long long fsize;
        long long mtime;
        uint64_t hash;
        const char* path;
        size_t path_length;

        if( script_manifest_line(line, length, &is_unit, &fsize, &mtime, &hash, &path,
                                 &path_length) )
        {
            at += (size_t)snprintf(out + at, capacity - at, "%s %lld %016" PRIx64 " %.*s\n",
                                   is_unit ? "unit" : "input", fsize, hash, (int)path_length, path);
        }
        else if( (length > 5 && strncmp(line, "root ", 5) == 0) ||
                 (length > 8 && strncmp(line, "exclude ", 8) == 0) ||
                 (length > 7 && strncmp(line, "output ", 7) == 0) )
        {
            at += (size_t)snprintf(out + at, capacity - at, "%.*s\n", (int)length, line);
        }
        assert(at < capacity);
        line += length + 1;
    }
    *out_length = at;
    return out;
}

/* ---- the mtime hints ------------------------------------------------------------ */

struct TorirsPackInputsStatEntry
{
    char* path;
    long long size;
    long long mtime;
};

void
TorirsPackInputsStat_Load(
    struct TorirsPackInputsStat* stat,
    const char* cache_dir)
{
    char path[PATH_CAP + 32];
    char raw[PATH_CAP + 96];
    FILE* in;
    int capacity = 0;
    int line_number = 0;
    uint32_t slot_count = 1024;

    assert(stat);
    assert(cache_dir);
    memset(stat, 0, sizeof(*stat));
    snprintf(path, sizeof(path), "%s/%s", cache_dir, TORIRS_PACK_INPUTS_STAT_FILE);
    in = fopen(path, "rb");
    if( !in )
    {
        snprintf(stat->why, sizeof(stat->why), "no %s beside it", TORIRS_PACK_INPUTS_STAT_FILE);
        return;
    }
    while( fgets(raw, sizeof(raw), in) )
    {
        struct TorirsPackInputsStatEntry entry;
        size_t length = strlen(raw);
        int at = 0;

        while( length && (raw[length - 1] == '\n' || raw[length - 1] == '\r') )
            raw[--length] = '\0';
        line_number++;
        if( line_number == 1 )
        {
            if( strcmp(raw, TORIRS_PACK_INPUTS_STAT_HEADER) != 0 )
            {
                snprintf(stat->why, sizeof(stat->why), "%s is not `%s`",
                         TORIRS_PACK_INPUTS_STAT_FILE, TORIRS_PACK_INPUTS_STAT_HEADER);
                break;
            }
            stat->present = 1;
            continue;
        }
        if( strncmp(raw, "built ", 6) == 0 )
        {
            stat->built = atoll(raw + 6);
            continue;
        }
        if( strncmp(raw, "stat ", 5) != 0 ||
            sscanf(raw + 5, "%lld %lld %n", &entry.size, &entry.mtime, &at) != 2 || at <= 0 ||
            !raw[5 + at] )
            continue;
        entry.path = strdup(raw + 5 + at);
        assert(entry.path);
        if( stat->count == capacity )
        {
            capacity = capacity ? capacity * 2 : 4096;
            stat->entries = realloc(stat->entries, (size_t)capacity * sizeof(*stat->entries));
            assert(stat->entries);
        }
        stat->entries[stat->count++] = entry;
    }
    fclose(in);
    if( !stat->present )
    {
        if( !stat->why[0] )
            snprintf(stat->why, sizeof(stat->why), "%s is empty", TORIRS_PACK_INPUTS_STAT_FILE);
        return;
    }
    while( slot_count < (uint32_t)stat->count * 2 + 16 )
        slot_count *= 2;
    stat->slot_mask = slot_count - 1;
    stat->slots = malloc(slot_count * sizeof(*stat->slots));
    assert(stat->slots);
    memset(stat->slots, -1, slot_count * sizeof(*stat->slots));
    for( int i = 0; i < stat->count; i++ )
    {
        uint32_t slot = path_hash(stat->entries[i].path) & stat->slot_mask;

        while( stat->slots[slot] >= 0 )
            slot = (slot + 1) & stat->slot_mask;
        stat->slots[slot] = i;
    }
}

int
TorirsPackInputsStat_Hint(
    const struct TorirsPackInputsStat* stat,
    const char* path,
    long long size,
    long long* out_mtime)
{
    uint32_t slot;

    assert(stat);
    assert(path);
    assert(out_mtime);
    if( !stat->present || stat->count == 0 )
        return 0;
    slot = path_hash(path) & stat->slot_mask;
    while( stat->slots[slot] >= 0 )
    {
        const struct TorirsPackInputsStatEntry* entry = &stat->entries[stat->slots[slot]];

        if( strcmp(entry->path, path) == 0 )
        {
            /* The racy rule: an mtime not 2 s older than the moment the build
             * that recorded it began (or a file without one) vouches for
             * nothing: the bytes are read. */
            if( entry->size != size || entry->mtime < 0 ||
                entry->mtime + TORIRS_PACK_INPUTS_RACY_NS >= stat->built )
                return 0;
            *out_mtime = entry->mtime;
            return 1;
        }
        slot = (slot + 1) & stat->slot_mask;
    }
    return 0;
}

int
TorirsPackInputsStat_Holds(
    const struct TorirsPackInputsStat* hints,
    const char* content_dir,
    int index)
{
    const struct TorirsPackInputsStatEntry* entry;
    char path[4096];
    struct stat info;

    assert(hints);
    assert(content_dir);
    assert(index >= 0);
    assert(index < hints->count);
    entry = &hints->entries[index];
    if( entry->mtime < 0 || entry->mtime + TORIRS_PACK_INPUTS_RACY_NS >= hints->built )
        return 0;
    /* The compiled scripts are named whole (they are outside the tree). */
    if( entry->path[0] == '/' || (entry->path[0] && entry->path[1] == ':') )
        snprintf(path, sizeof(path), "%s", entry->path);
    else
        snprintf(path, sizeof(path), "%s/%s", content_dir, entry->path);
    if( stat(path, &info) != 0 )
        return 0;
    return (long long)info.st_size == entry->size && TorirsPackInputs_FileMtime(path, &info) == entry->mtime;
}

void
TorirsPackInputsStat_Stated(
    const struct TorirsPackInputsStat* stat,
    int index,
    long long* size,
    long long* mtime)
{
    assert(stat);
    assert(index >= 0);
    assert(index < stat->count);
    assert(size);
    assert(mtime);
    *size = stat->entries[index].size;
    *mtime = stat->entries[index].mtime;
}

const char*
TorirsPackInputsStat_Path(
    const struct TorirsPackInputsStat* hints,
    int index)
{
    assert(hints);
    assert(index >= 0);
    assert(index < hints->count);
    return hints->entries[index].path;
}

void
TorirsPackInputsStat_Free(struct TorirsPackInputsStat* stat)
{
    if( !stat )
        return;
    for( int i = 0; i < stat->count; i++ )
        free(stat->entries[i].path);
    free(stat->entries);
    free(stat->slots);
    memset(stat, 0, sizeof(*stat));
}

/* ---- checking ----------------------------------------------------------------- */

struct Check
{
    const char* content_dir;
    char content_canon[PATH_CAP];
    char root_canon[PATH_CAP];
    char root_up[PATH_CAP];
    struct Entry* entries;
    int count;
    int32_t* slots;
    uint32_t slot_mask;
    TorirsPackInputsReport report;
    void* user;
    int differences;
};

static uint32_t
path_hash(const char* path)
{
    uint32_t h = 2166136261u;

    for( ; *path; path++ )
        h = (h ^ (uint8_t)*path) * 16777619u;
    return h;
}

static int
check_known(
    const struct Check* check,
    const char* spelled)
{
    uint32_t slot = path_hash(spelled) & check->slot_mask;

    while( check->slots[slot] >= 0 )
    {
        if( strcmp(check->entries[check->slots[slot]].path, spelled) == 0 )
            return 1;
        slot = (slot + 1) & check->slot_mask;
    }
    return 0;
}

static void
check_new(
    void* user,
    const char* path)
{
    struct Check* check = user;
    char canon[PATH_CAP];
    char spelled[PATH_CAP];

    path_canon(path, canon, sizeof(canon));
    spell_canon(check->content_canon, check->root_canon, check->root_up, canon, spelled,
                sizeof(spelled));
    if( check_known(check, spelled) )
        return;
    check->differences++;
    check->report(check->user, "new", spelled);
}

static int
check_fail(
    char* why,
    size_t why_size,
    const char* message,
    int line)
{
    if( why && why_size )
        snprintf(why, why_size, "line %d: %s", line, message);
    return -1;
}

#if defined(_WIN32)
/*
 * The check's answer for an input from its folder's listing, each folder
 * listed once (FindFirstFileEx, large fetch): a stat() and then
 * GetFileAttributesEx for the full-resolution mtime were two calls for each
 * of ~60,000 inputs, most of the ~13-25 s a game server's reload spent
 * "prepared off the tick" on Windows after a Submit that changed nothing
 * (2026-12-13). The same size and FILETIME (file_mtime_ns reads it). A
 * reparse point, or anything not a plain file, is left to stat().
 */
struct ListedEntry
{
    char* name;
    long long size;
    long long mtime;
    int plain;
};

struct ListedDir
{
    char* dir;
    int found;
    struct ListedEntry* entries;
    int count;
};

struct ListedDirs
{
    struct ListedDir* dirs;
    int count;
    int capacity;
};

static int
listed_order(const void* a, const void* b)
{
    return _stricmp(((const struct ListedEntry*)a)->name, ((const struct ListedEntry*)b)->name);
}

static const struct ListedDir*
listed_dir(struct ListedDirs* cache, const char* dir)
{
    char pattern[PATH_CAP * 2 + 4];
    WIN32_FIND_DATAA found;
    HANDLE handle;
    struct ListedDir* l;
    int capacity = 0;

    /* The manifest lists a folder's files together: the last folder first. */
    for( int i = cache->count - 1; i >= 0; i-- )
    {
        if( _stricmp(cache->dirs[i].dir, dir) == 0 )
            return &cache->dirs[i];
    }
    if( cache->count == cache->capacity )
    {
        cache->capacity = cache->capacity ? cache->capacity * 2 : 256;
        cache->dirs = realloc(cache->dirs, (size_t)cache->capacity * sizeof(*cache->dirs));
        assert(cache->dirs);
    }
    l = &cache->dirs[cache->count++];
    memset(l, 0, sizeof(*l));
    l->dir = strdup(dir);
    assert(l->dir);
    snprintf(pattern, sizeof(pattern), "%s/*", dir);
    handle = FindFirstFileExA(pattern, FindExInfoBasic, &found, FindExSearchNameMatch, NULL,
                              FIND_FIRST_EX_LARGE_FETCH);
    if( handle == INVALID_HANDLE_VALUE )
        return l;
    l->found = 1;
    do
    {
        struct ListedEntry* e;

        if( strcmp(found.cFileName, ".") == 0 || strcmp(found.cFileName, "..") == 0 )
            continue;
        if( l->count == capacity )
        {
            capacity = capacity ? capacity * 2 : 64;
            l->entries = realloc(l->entries, (size_t)capacity * sizeof(*l->entries));
            assert(l->entries);
        }
        e = &l->entries[l->count++];
        e->name = strdup(found.cFileName);
        assert(e->name);
        e->size = ((long long)found.nFileSizeHigh << 32) | found.nFileSizeLow;
        e->mtime = filetime_ns(&found.ftLastWriteTime);
        e->plain = !(found.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
    } while( FindNextFileA(handle, &found) );
    FindClose(handle);
    if( l->count > 1 )
        qsort(l->entries, (size_t)l->count, sizeof(*l->entries), listed_order);
    return l;
}

/* 1 and `path`'s size and mtime when its folder's listing holds it as a
 * plain file. */
static int
listed_file(struct ListedDirs* cache, const char* path, long long* size, long long* mtime)
{
    char dir[PATH_CAP * 2];
    const char* slash = NULL;
    const struct ListedDir* l;
    struct ListedEntry key;
    const struct ListedEntry* hit;

    for( const char* c = path; *c; c++ )
    {
        if( *c == '/' || *c == '\\' )
            slash = c;
    }
    if( !slash || (size_t)(slash - path) >= sizeof(dir) )
        return 0;
    snprintf(dir, sizeof(dir), "%.*s", (int)(slash - path), path);
    l = listed_dir(cache, dir);
    if( !l->found || !l->count )
        return 0;
    key.name = (char*)(slash + 1);
    hit = bsearch(&key, l->entries, (size_t)l->count, sizeof(*l->entries), listed_order);
    if( !hit || !hit->plain )
        return 0;
    *size = hit->size;
    *mtime = hit->mtime;
    return 1;
}

static void
listed_free(struct ListedDirs* cache)
{
    for( int i = 0; i < cache->count; i++ )
    {
        for( int e = 0; e < cache->dirs[i].count; e++ )
            free(cache->dirs[i].entries[e].name);
        free(cache->dirs[i].entries);
        free(cache->dirs[i].dir);
    }
    free(cache->dirs);
    memset(cache, 0, sizeof(*cache));
}
#endif

int
TorirsPackInputs_Check(
    const char* text,
    size_t length,
    const char* content_dir,
    struct TorirsPackInputsStat* hints,
    TorirsPackInputsReport report,
    void* user,
    char* why,
    size_t why_size)
{
    struct Check check;
    char* copy;
    char* line;
    char* next;
    const char* spawns = NULL;
    const char* blobs = NULL;
    const char* walk = NULL;
    int capacity = 0;
    int line_number = 0;
    int result = 0;
    uint32_t slot_count = 1024;

    assert(text);
    assert(content_dir);
    assert(hints);
    assert(report);
    memset(&check, 0, sizeof(check));
    check.content_dir = content_dir;
    check.report = report;
    check.user = user;
    path_canon(content_dir, check.content_canon, sizeof(check.content_canon));
    copy = malloc(length + 1);
    assert(copy);
    memcpy(copy, text, length);
    copy[length] = '\0';

    for( line = copy; line && *line && result == 0; line = next )
    {
        next = strchr(line, '\n');
        if( next )
            *next++ = '\0';
        line_number++;
        if( line_number == 1 )
        {
            if( strcmp(line, TORIRS_PACK_INPUTS_HEADER) != 0 )
                result = check_fail(why, why_size, "not `" TORIRS_PACK_INPUTS_HEADER "`",
                                    line_number);
            continue;
        }
        if( strncmp(line, "spawns ", 7) == 0 )
        {
            spawns = strcmp(line + 7, "-") == 0 ? NULL : line + 7;
            continue;
        }
        if( strncmp(line, "blobs ", 6) == 0 )
        {
            blobs = strcmp(line + 6, "-") == 0 ? NULL : line + 6;
            continue;
        }
        if( strncmp(line, "walk ", 5) == 0 )
        {
            walk = line + 5;
            continue;
        }
        if( strncmp(line, "root ", 5) == 0 )
        {
            char joined[PATH_CAP * 2];

            if( !up_ok(line + 5) )
            {
                result = check_fail(why, why_size, "a `root` line that is not `..` segments",
                                    line_number);
                continue;
            }
            snprintf(check.root_up, sizeof(check.root_up), "%s", line + 5);
            snprintf(joined, sizeof(joined), "%s/%s", content_dir, line + 5);
            path_canon(joined, check.root_canon, sizeof(check.root_canon));
            continue;
        }
        if( strncmp(line, "input ", 6) == 0 )
        {
            struct Entry entry;
            int at = 0;

            memset(&entry, 0, sizeof(entry));
            /* No mtime: inputs.stat's, when it vouches, is filled in below;
             * -1 matches no file, so the bytes are read. */
            entry.mtime = -1;
            if( sscanf(line + 6, "%lld %" SCNx64 " %n", &entry.size, &entry.hash, &at) != 2 ||
                at <= 0 || !line[6 + at] )
            {
                result = check_fail(why, why_size, "an `input` line that does not read",
                                    line_number);
                continue;
            }
            entry.path = line + 6 + at;
            TorirsPackInputsStat_Hint(hints, entry.path, entry.size, &entry.mtime);
            if( check.count == capacity )
            {
                capacity = capacity ? capacity * 2 : 4096;
                check.entries = realloc(check.entries, (size_t)capacity * sizeof(entry));
                assert(check.entries);
            }
            check.entries[check.count++] = entry;
            continue;
        }
        if( line[0] )
            result = check_fail(why, why_size, "a line that is not spawns, blobs, root, walk or input",
                                line_number);
    }
    if( result == 0 && line_number == 0 )
        result = check_fail(why, why_size, "empty", 1);
    if( result != 0 )
    {
        free(check.entries);
        free(copy);
        return result;
    }

    while( slot_count < (uint32_t)check.count * 2 + 16 )
        slot_count *= 2;
    check.slot_mask = slot_count - 1;
    check.slots = malloc(slot_count * sizeof(*check.slots));
    assert(check.slots);
    memset(check.slots, -1, slot_count * sizeof(*check.slots));
    for( int i = 0; i < check.count; i++ )
    {
        uint32_t slot = path_hash(check.entries[i].path) & check.slot_mask;

        while( check.slots[slot] >= 0 )
            slot = (slot + 1) & check.slot_mask;
        check.slots[slot] = i;
    }

#if defined(_WIN32)
    struct ListedDirs listed;

    memset(&listed, 0, sizeof(listed));
#endif
    for( int i = 0; i < check.count; i++ )
    {
        const struct Entry* entry = &check.entries[i];
        char path[PATH_CAP * 2];
        struct stat info;
        uint64_t hash = 0;
        long long size = 0;

        path_open(content_dir, entry->path, path, sizeof(path));
#if defined(_WIN32)
        {
            long long listed_size;
            long long listed_mtime;

            if( listed_file(&listed, path, &listed_size, &listed_mtime) && listed_size == entry->size &&
                listed_mtime == entry->mtime )
            {
                hints->checked++;
                continue;
            }
        }
#endif
        if( stat(path, &info) != 0 || (info.st_mode & S_IFDIR) )
        {
            check.differences++;
            report(user, "removed", entry->path);
            continue;
        }
        hints->checked++;
        if( (long long)info.st_size == entry->size && file_mtime_ns(path, &info) == entry->mtime )
            continue;
        /* Touched, not changed: the same bytes the build read. */
        if( (long long)info.st_size == entry->size )
        {
            hints->hashed++;
            hints->hashed_bytes += entry->size;
        }
        if( (long long)info.st_size == entry->size && file_hash(path, &hash, &size) &&
            hash == entry->hash && size == entry->size )
            continue;
        check.differences++;
        report(user, "edited", entry->path);
    }
#if defined(_WIN32)
    listed_free(&listed);
#endif
    walk_all(content_dir, spawns, blobs, walk, check_new, &check);

    free(check.slots);
    free(check.entries);
    free(copy);
    return check.differences;
}

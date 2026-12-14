#include "cp_prevbuild.h"

#include "cp_exact.h"
#include "rscache_dirkind.h"

#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define getcwd _getcwd
#else
#include <unistd.h>
#endif

/* Force-included cp_track_hook.h reroutes these to the hooks below; this file
 * is where the real calls are made. */
#ifdef CP_TRACK_HOOK
#undef fopen
#undef opendir
#undef stat
#endif

/* ------------------------------------------------------------------------ */
/* What the file system says of a path                                      */
/* ------------------------------------------------------------------------ */

static uint64_t
fnv64(
    uint64_t hash,
    const void* data,
    size_t size)
{
    const uint8_t* bytes = data;

    for( size_t i = 0; i < size; i++ )
    {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

static int
name_order(
    const void* a,
    const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

/* A name no unit a following build reuses reads by listing: an .rs2 (a script
 * source: sscompile compiles it, and torirspack reads the compiled blobs, each
 * by its own read) or a .spawn (read fresh by every build's spawn pass). Left
 * out of a directory's signature, a spawn file the editor creates beside the
 * records of a world's folder no longer moves the session (2026-12-13: the
 * first spawn in a square rebuilt the whole pair). */
static int
dir_name_ignored(const char* name)
{
    size_t length = strlen(name);

    return (length > 4 && strcmp(name + length - 4, ".rs2") == 0) ||
           (length > 6 && strcmp(name + length - 6, ".spawn") == 0);
}

/* 1 when `dir` holds, at any depth, a file whose name is not ignored
 * (dir_name_ignored); remembered per path for the life of the build. A folder
 * the editor makes to hold a world's first spawns (areas/edited/configs/) has
 * none, and its name leaves its parent's signature alone. */
static struct
{
    char** paths;
    int* answers;
    int32_t* slots;
    uint32_t mask;
    int count;
    int capacity;
} g_relevant;

static void
relevant_index(void)
{
    uint32_t capacity = g_relevant.slots ? (g_relevant.mask + 1) * 2 : 1024;

    free(g_relevant.slots);
    g_relevant.slots = malloc(capacity * sizeof(*g_relevant.slots));
    assert(g_relevant.slots);
    memset(g_relevant.slots, -1, capacity * sizeof(*g_relevant.slots));
    g_relevant.mask = capacity - 1;
    for( int i = 0; i < g_relevant.count; i++ )
    {
        uint32_t slot = (uint32_t)fnv64(1469598103934665603ull, g_relevant.paths[i],
                                        strlen(g_relevant.paths[i])) &
                        g_relevant.mask;

        while( g_relevant.slots[slot] >= 0 )
            slot = (slot + 1) & g_relevant.mask;
        g_relevant.slots[slot] = i;
    }
}

static int
dir_relevant(const char* dir)
{
    DIR* handle;
    struct dirent* entry;
    int relevant = 0;

    if( g_relevant.slots )
    {
        uint32_t slot = (uint32_t)fnv64(1469598103934665603ull, dir, strlen(dir)) &
                        g_relevant.mask;

        while( g_relevant.slots[slot] >= 0 )
        {
            if( strcmp(g_relevant.paths[g_relevant.slots[slot]], dir) == 0 )
                return g_relevant.answers[g_relevant.slots[slot]];
            slot = (slot + 1) & g_relevant.mask;
        }
    }
    handle = opendir(dir);
    while( handle && !relevant && (entry = readdir(handle)) != NULL )
    {
        char path[2400];
        int kind;

        if( strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 ||
            dir_name_ignored(entry->d_name) )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        kind = RSCache_DirEntryKind(handle, entry);
        if( kind < 0 )
        {
            struct stat info;

            kind = stat(path, &info) == 0 && S_ISDIR(info.st_mode) ? 1 : 0;
        }
        relevant = kind == 1 ? dir_relevant(path) : 1;
    }
    if( handle )
        closedir(handle);
    if( g_relevant.count == g_relevant.capacity )
    {
        g_relevant.capacity = g_relevant.capacity ? g_relevant.capacity * 2 : 256;
        g_relevant.paths =
            realloc(g_relevant.paths, (size_t)g_relevant.capacity * sizeof(*g_relevant.paths));
        g_relevant.answers =
            realloc(g_relevant.answers, (size_t)g_relevant.capacity * sizeof(*g_relevant.answers));
        assert(g_relevant.paths);
        assert(g_relevant.answers);
    }
    g_relevant.paths[g_relevant.count] = strdup(dir);
    assert(g_relevant.paths[g_relevant.count]);
    g_relevant.answers[g_relevant.count++] = relevant;
    if( !g_relevant.slots || (uint32_t)g_relevant.count * 2 > g_relevant.mask + 1 )
        relevant_index();
    else
    {
        uint32_t slot = (uint32_t)fnv64(1469598103934665603ull, dir, strlen(dir)) &
                        g_relevant.mask;

        while( g_relevant.slots[slot] >= 0 )
            slot = (slot + 1) & g_relevant.mask;
        g_relevant.slots[slot] = g_relevant.count - 1;
    }
    return relevant;
}

/* A directory's names, sorted, folded into one hash; its entry count in
 * `*out_count`. 0 when it does not list. "." and ".." are not names, nor is a
 * name dir_name_ignored says no reused unit reads by listing, nor a folder
 * that holds nothing else (dir_relevant). */
#ifdef _WIN32
/* Below, with the listings: the signature from a listing the check filled. */
static int g_listing_dirs;
static int listing_signature(const char* path, int64_t* out_count, uint64_t* out_hash);
#endif

static int
dir_signature(
    const char* path,
    int64_t* out_count,
    uint64_t* out_hash)
{
#ifdef _WIN32
    if( g_listing_dirs )
        return listing_signature(path, out_count, out_hash);
#endif
    DIR* handle = opendir(path);
    struct dirent* entry;
    char** names = NULL;
    int count = 0;
    int capacity = 0;
    uint64_t hash = 1469598103934665603ull;

    if( !handle )
        return 0;
    while( (entry = readdir(handle)) != NULL )
    {
        if( strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 ||
            dir_name_ignored(entry->d_name) )
            continue;
        {
            char child[2400];
            int kind = RSCache_DirEntryKind(handle, entry);

            snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
            if( kind < 0 )
            {
                struct stat info;

                kind = stat(child, &info) == 0 && S_ISDIR(info.st_mode) ? 1 : 0;
            }
            if( kind == 1 && !dir_relevant(child) )
                continue;
        }
        if( count == capacity )
        {
            capacity = capacity ? capacity * 2 : 64;
            names = realloc(names, (size_t)capacity * sizeof(*names));
            assert(names);
        }
        names[count] = strdup(entry->d_name);
        assert(names[count]);
        count++;
    }
    closedir(handle);
    if( count > 0 )
        qsort(names, (size_t)count, sizeof(*names), name_order);
    for( int i = 0; i < count; i++ )
    {
        hash = fnv64(hash, names[i], strlen(names[i]) + 1);
        free(names[i]);
    }
    free(names);
    *out_count = count;
    *out_hash = hash;
    return 1;
}

#ifdef _WIN32
/*
 * Windows: a file's size and mtime from its directory's listing, each
 * directory listed once per build (FindFirstFileEx, basic info, large
 * fetch): a stat() per file is FindFirstFile + FindClose on that one path,
 * ~25 us, and a group's few files times 120,000 groups added seconds.
 */
struct listed
{
    char* name;
    int64_t size;
    uint64_t mtime;
    int is_dir;
};

struct listing
{
    char* dir;
    int found;
    struct listed* entries;
    int count;
};

static struct listing* g_listings;
static int g_listing_count;
static int g_listing_capacity;
static int32_t* g_listing_slots;
static uint32_t g_listing_mask;

static uint32_t
dir_hash(const char* dir)
{
    uint32_t hash = 2166136261u;

    for( const char* c = dir; *c; c++ )
    {
        char ch = *c == '\\' ? '/' : *c;

        if( ch >= 'A' && ch <= 'Z' )
            ch = (char)(ch - 'A' + 'a');
        hash = (hash ^ (uint8_t)ch) * 16777619u;
    }
    return hash;
}

/* _stricmp in the "C" locale (ASCII letters folded), without msvcrt's locale
 * lookups: a folder of 30,000 models is sorted with it (2026-12-14). */
static int
ascii_icmp(
    const char* a,
    const char* b)
{
    for( ;; a++, b++ )
    {
        int x = (unsigned char)*a;
        int y = (unsigned char)*b;

        if( x >= 'A' && x <= 'Z' )
            x += 'a' - 'A';
        if( y >= 'A' && y <= 'Z' )
            y += 'a' - 'A';
        if( x != y || !x )
            return x - y;
    }
}

static int
listed_order(
    const void* a,
    const void* b)
{
    return ascii_icmp(((const struct listed*)a)->name, ((const struct listed*)b)->name);
}

static void
listing_index_grow(void)
{
    uint32_t capacity = g_listing_slots ? (g_listing_mask + 1) * 2 : 1024;

    free(g_listing_slots);
    g_listing_slots = malloc(capacity * sizeof(*g_listing_slots));
    assert(g_listing_slots);
    memset(g_listing_slots, 0, capacity * sizeof(*g_listing_slots));
    g_listing_mask = capacity - 1;
    for( int i = 0; i < g_listing_count; i++ )
    {
        uint32_t slot = dir_hash(g_listings[i].dir) & g_listing_mask;

        while( g_listing_slots[slot] )
            slot = (slot + 1) & g_listing_mask;
        g_listing_slots[slot] = i + 1;
    }
}

/* `dir`'s listing, filled from the file system into `l` (no table). */
static void
listing_fill(
    struct listing* l,
    const char* dir)
{
    char pattern[2200];
    WIN32_FIND_DATAA found;
    HANDLE handle;
    int capacity = 0;

    memset(l, 0, sizeof(*l));
    l->dir = strdup(dir);
    assert(l->dir);
    snprintf(pattern, sizeof(pattern), "%s/*", dir[0] ? dir : ".");
    handle = FindFirstFileExA(pattern, FindExInfoBasic, &found, FindExSearchNameMatch, NULL,
                              FIND_FIRST_EX_LARGE_FETCH);
    if( handle == INVALID_HANDLE_VALUE )
        return;
    l->found = 1;
    do
    {
        struct listed* e;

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
        e->size = ((int64_t)found.nFileSizeHigh << 32) | found.nFileSizeLow;
        e->mtime = ((uint64_t)found.ftLastWriteTime.dwHighDateTime << 32) |
                   found.ftLastWriteTime.dwLowDateTime;
        e->is_dir = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    } while( FindNextFileA(handle, &found) );
    FindClose(handle);
    if( l->count > 1 )
        qsort(l->entries, (size_t)l->count, sizeof(*l->entries), listed_order);
}

static struct listing*
listing_find(const char* dir)
{
    uint32_t slot;

    if( !g_listing_slots )
        listing_index_grow();
    for( slot = dir_hash(dir) & g_listing_mask; g_listing_slots[slot];
         slot = (slot + 1) & g_listing_mask )
    {
        struct listing* l = &g_listings[g_listing_slots[slot] - 1];

        if( ascii_icmp(l->dir, dir) == 0 )
            return l;
    }
    return NULL;
}

/* `l` (filled) into the table, which owns it from here. */
static struct listing*
listing_insert(const struct listing* l)
{
    uint32_t slot;

    if( g_listing_count == g_listing_capacity )
    {
        g_listing_capacity = g_listing_capacity ? g_listing_capacity * 2 : 256;
        g_listings = realloc(g_listings, (size_t)g_listing_capacity * sizeof(*g_listings));
        assert(g_listings);
    }
    g_listings[g_listing_count++] = *l;
    if( (uint32_t)g_listing_count * 2 > g_listing_mask + 1 )
        listing_index_grow();
    else
    {
        slot = dir_hash(l->dir) & g_listing_mask;
        while( g_listing_slots[slot] )
            slot = (slot + 1) & g_listing_mask;
        g_listing_slots[slot] = g_listing_count;
    }
    return &g_listings[g_listing_count - 1];
}

/* Every listing forgotten: a build starts. The table is "each directory
 * listed once per build"; a resident service (torirspack serve) runs many
 * builds in one process, and a listing kept from the previous one answered
 * a file edited since with its old size and mtime: a square's first copy
 * (5_maps.pack edited) built nothing of index 5 (2026-12-14). */
static void
listings_drop(void)
{
    for( int i = 0; i < g_listing_count; i++ )
    {
        for( int k = 0; k < g_listings[i].count; k++ )
            free(g_listings[i].entries[k].name);
        free(g_listings[i].entries);
        free(g_listings[i].dir);
    }
    free(g_listings);
    free(g_listing_slots);
    g_listings = NULL;
    g_listing_slots = NULL;
    g_listing_count = 0;
    g_listing_capacity = 0;
    g_listing_mask = 0;
}

static const struct listing*
listing_of(const char* dir)
{
    struct listing* l = listing_find(dir);
    struct listing fresh;

    if( l )
        return l;
    listing_fill(&fresh, dir);
    return listing_insert(&fresh);
}

/*
 * The folders a following build is about to ask of, listed side by side
 * before it asks (cp_prevbuild_all_same): one FindFirstFileEx per folder was
 * still a second of a Windows Submit where nothing changed, one folder after
 * another on the main thread (2026-12-13, package p6). The workers each fill
 * their own listing; the table is filled after, on this thread.
 */
struct listing_job
{
    const char* dir;
    struct listing l;
};

static void
listing_prefetch_one(
    void* user,
    int i)
{
    struct listing_job* job = &((struct listing_job*)user)[i];

    listing_fill(&job->l, job->dir);
}

static void
listings_prefetch(
    struct listing_job* jobs,
    int count)
{
    cp_parallel_for(count, listing_prefetch_one, jobs);
    for( int i = 0; i < count; i++ )
    {
        /* Two jobs for one folder (spelled with another case): the first. */
        if( listing_find(jobs[i].dir) )
        {
            for( int k = 0; k < jobs[i].l.count; k++ )
                free(jobs[i].l.entries[k].name);
            free(jobs[i].l.entries);
            free(jobs[i].l.dir);
            continue;
        }
        listing_insert(&jobs[i].l);
    }
}

/* dir_signature's answer from `path`'s listing (the same names, kinds and
 * order: FindFirstFile is what MinGW's readdir lists with), used while
 * g_listing_dirs is set (cp_prevbuild_all_same, which filled the listings
 * side by side). */
static int
listing_signature(
    const char* path,
    int64_t* out_count,
    uint64_t* out_hash)
{
    const struct listing* l = listing_of(path);
    char** names;
    int count = 0;
    uint64_t hash = 1469598103934665603ull;

    if( !l->found )
        return 0;
    names = malloc((size_t)(l->count + 1) * sizeof(*names));
    assert(names);
    for( int i = 0; i < l->count; i++ )
    {
        const struct listed* e = &l->entries[i];

        if( dir_name_ignored(e->name) )
            continue;
        if( e->is_dir )
        {
            char child[2400];

            snprintf(child, sizeof(child), "%s/%s", path, e->name);
            if( !dir_relevant(child) )
                continue;
        }
        names[count++] = e->name;
    }
    if( count > 1 )
        qsort(names, (size_t)count, sizeof(*names), name_order);
    for( int i = 0; i < count; i++ )
        hash = fnv64(hash, names[i], strlen(names[i]) + 1);
    free(names);
    *out_count = count;
    *out_hash = hash;
    return 1;
}

/* The folders a check is about to ask of, gathered once each (prefetch_add),
 * then listed side by side (prefetch_run). */
struct prefetch
{
    struct listing_job* jobs;
    int count;
    int capacity;
    int32_t* seen;
    uint32_t mask;
    /* The folder of the path before: reads come a folder at a time, so most
     * need no lookup at all. */
    char last[2048];
    size_t last_length;
};

static void
prefetch_add(
    struct prefetch* p,
    const char* path,
    int is_dir)
{
    char dir[2048];
    const char* slash = NULL;
    size_t length;
    uint32_t slot;

    if( is_dir )
        length = strlen(path);
    else
    {
        for( const char* c = path; *c; c++ )
        {
            if( *c == '/' || *c == '\\' )
                slash = c;
        }
        length = slash ? (size_t)(slash - path) : 0;
    }
    if( length >= sizeof(dir) )
        length = sizeof(dir) - 1;
    if( length == p->last_length && memcmp(path, p->last, length) == 0 )
        return;
    memcpy(dir, path, length);
    dir[length] = '\0';
    memcpy(p->last, dir, length + 1);
    p->last_length = length;
    if( listing_find(dir) )
        return;
    if( (uint32_t)p->count * 2 + 2 > p->mask )
    {
        p->mask = p->mask ? p->mask * 2 + 1 : 4095;
        free(p->seen);
        p->seen = calloc((size_t)p->mask + 1, sizeof(*p->seen));
        assert(p->seen);
        for( int k = 0; k < p->count; k++ )
        {
            slot = dir_hash(p->jobs[k].dir) & p->mask;
            while( p->seen[slot] )
                slot = (slot + 1) & p->mask;
            p->seen[slot] = k + 1;
        }
    }
    for( slot = dir_hash(dir) & p->mask; p->seen[slot]; slot = (slot + 1) & p->mask )
    {
        if( ascii_icmp(p->jobs[p->seen[slot] - 1].dir, dir) == 0 )
            return;
    }
    if( p->count == p->capacity )
    {
        p->capacity = p->capacity ? p->capacity * 2 : 256;
        p->jobs = realloc(p->jobs, (size_t)p->capacity * sizeof(*p->jobs));
        assert(p->jobs);
    }
    memset(&p->jobs[p->count], 0, sizeof(p->jobs[p->count]));
    p->jobs[p->count].dir = strdup(dir);
    assert(p->jobs[p->count].dir);
    p->seen[slot] = ++p->count;
}

static void
prefetch_run(struct prefetch* p)
{
    if( p->count > 0 )
        listings_prefetch(p->jobs, p->count);
    for( int k = 0; k < p->count; k++ )
        free((char*)p->jobs[k].dir);
    free(p->jobs);
    free(p->seen);
    memset(p, 0, sizeof(*p));
}

/* Every folder the previous build's client units read in (a file's folder,
 * a listed folder), listed side by side; `all`: every unit's, the session's
 * and the server's too (the "no change" check asks every read). */
static void
listing_prefetch_reads(
    const struct CP_Units* units,
    int all)
{
    struct prefetch p;

    memset(&p, 0, sizeof(p));
    p.last_length = (size_t)-1;
    for( int i = 0; i < units->count; i++ )
    {
        const struct CP_Unit* u = &units->units[i];

        if( !all && (u->kind == CP_UNIT_SESSION || u->table < 0) )
            continue;
        for( int r = 0; r < u->reads.count; r++ )
        {
            const struct CP_Read* read = &u->reads.reads[r];

            if( read->path[0] == '@' || (read->kind != CP_READ_FILE && read->kind != CP_READ_DIR) )
                continue;
            prefetch_add(&p, read->path, read->kind == CP_READ_DIR);
        }
    }
    prefetch_run(&p);
}

static void
file_info(
    const char* path,
    int* found,
    int64_t* size,
    uint64_t* stamp)
{
    char dir[2048];
    const char* slash = NULL;
    const struct listing* l;
    struct listed key;
    const struct listed* hit;

    for( const char* c = path; *c; c++ )
    {
        if( *c == '/' || *c == '\\' )
            slash = c;
    }
    if( slash )
        snprintf(dir, sizeof(dir), "%.*s", (int)(slash - path), path);
    else
        dir[0] = '\0';
    l = listing_of(dir);
    key.name = (char*)(slash ? slash + 1 : path);
    hit = l->found && l->count
              ? bsearch(&key, l->entries, (size_t)l->count, sizeof(*l->entries), listed_order)
              : NULL;
    /* A directory is there or not: its size and mtime move with every file
     * made in it (a compile's temporary names) and say nothing of what the
     * build reads. What it holds is a CP_READ_DIR's business. */
    *found = hit ? (hit->is_dir ? 2 : 1) : 0;
    *size = hit && !hit->is_dir ? hit->size : 0;
    *stamp = hit && !hit->is_dir ? hit->mtime : 0;
}
#else
/*
 * A following build asks the file system of every read the previous one made
 * (cp_prevbuild_all_same: ~170,000 files of the torirs pair, a stat each, a
 * second of a Submit). Asked side by side first, into this table, which
 * file_info answers from while it is filled; one at a time it was a quarter
 * of a build where nothing changed.
 */
/* Defined with the sets below; the snapshot holds it while its workers ask. */
static int g_busy;

struct stat_answer
{
    const char* path;
    int found;
    int is_dir;
    int64_t size;
    uint64_t stamp;
};

static struct
{
    struct stat_answer* answers;
    int count;
    int32_t* slots;
    uint32_t mask;
    int active;
} g_stats;

static uint32_t
stat_slot_hash(const char* path)
{
    return (uint32_t)fnv64(1469598103934665603ull, path, strlen(path));
}

static const struct stat_answer*
stat_snapshot_find(const char* path)
{
    uint32_t slot;

    if( !g_stats.active )
        return NULL;
    for( slot = stat_slot_hash(path) & g_stats.mask; g_stats.slots[slot]; slot = (slot + 1) & g_stats.mask )
    {
        const struct stat_answer* a = &g_stats.answers[g_stats.slots[slot] - 1];

        if( strcmp(a->path, path) == 0 )
            return a;
    }
    return NULL;
}

static void
stat_snapshot_one(
    void* user,
    int i)
{
    struct stat_answer* a = &((struct stat_answer*)user)[i];
    struct stat info;

    a->found = stat(a->path, &info) == 0;
    if( !a->found )
        return;
    a->is_dir = S_ISDIR(info.st_mode);
    a->size = (int64_t)info.st_size;
#if defined(__APPLE__)
    a->stamp = (uint64_t)info.st_mtimespec.tv_sec * 1000000000ull + (uint64_t)info.st_mtimespec.tv_nsec;
#else
    a->stamp = (uint64_t)info.st_mtim.tv_sec * 1000000000ull + (uint64_t)info.st_mtim.tv_nsec;
#endif
}

/* Every file read of the previous build's client units, asked side by side;
 * `all`: every unit's (listing_prefetch_reads). */
static void
stat_snapshot_take(
    const struct CP_Units* units,
    int all)
{
    int capacity = 0;
    uint32_t slots = 1024;

    memset(&g_stats, 0, sizeof(g_stats));
    for( int i = 0; i < units->count; i++ )
        capacity += units->units[i].reads.count;
    g_stats.answers = calloc((size_t)capacity + 1, sizeof(*g_stats.answers));
    assert(g_stats.answers);
    while( slots < (uint32_t)capacity * 2u + 16u )
        slots *= 2u;
    g_stats.slots = calloc(slots, sizeof(*g_stats.slots));
    assert(g_stats.slots);
    g_stats.mask = slots - 1u;
    g_stats.active = 1;
    for( int i = 0; i < units->count; i++ )
    {
        const struct CP_Unit* u = &units->units[i];

        if( !all && (u->kind == CP_UNIT_SESSION || u->table < 0) )
            continue;
        for( int r = 0; r < u->reads.count; r++ )
        {
            const struct CP_Read* read = &u->reads.reads[r];
            uint32_t slot;

            if( read->kind != CP_READ_FILE || read->path[0] == '@' ||
                stat_snapshot_find(read->path) )
                continue;
            g_stats.answers[g_stats.count].path = read->path;
            slot = stat_slot_hash(read->path) & g_stats.mask;
            while( g_stats.slots[slot] )
                slot = (slot + 1) & g_stats.mask;
            g_stats.slots[slot] = ++g_stats.count;
        }
    }
    g_busy++;
    cp_parallel_for(g_stats.count, stat_snapshot_one, g_stats.answers);
    g_busy--;
}

static void
stat_snapshot_drop(void)
{
    free(g_stats.answers);
    free(g_stats.slots);
    memset(&g_stats, 0, sizeof(g_stats));
}

static void
file_info(
    const char* path,
    int* found,
    int64_t* size,
    uint64_t* stamp)
{
    struct stat info;
    const struct stat_answer* answer = stat_snapshot_find(path);

    if( answer )
    {
        *found = answer->found ? (answer->is_dir ? 2 : 1) : 0;
        *size = answer->found && !answer->is_dir ? answer->size : 0;
        *stamp = answer->found && !answer->is_dir ? answer->stamp : 0;
        return;
    }
    *found = stat(path, &info) == 0;
    /* A directory is there or not (as on Windows, above). */
    if( *found && S_ISDIR(info.st_mode) )
    {
        *found = 2;
        *size = 0;
        *stamp = 0;
        return;
    }
    *size = *found ? (int64_t)info.st_size : 0;
#if defined(__APPLE__)
    *stamp = *found ? (uint64_t)info.st_mtimespec.tv_sec * 1000000000ull +
                          (uint64_t)info.st_mtimespec.tv_nsec
                    : 0;
#else
    *stamp = *found ? (uint64_t)info.st_mtim.tv_sec * 1000000000ull + (uint64_t)info.st_mtim.tv_nsec
                    : 0;
#endif
}

/* Nothing held between builds: the stat snapshot lives only while a check
 * fills and asks it (stat_snapshot_take .. stat_snapshot_drop). */
static void
listings_drop(void)
{
}
#endif

/* file_info for a worker thread: nothing shared is changed. On Windows a
 * folder the listings do not hold yet is listed for this one answer. */
static void
file_info_quiet(
    const char* path,
    int* found,
    int64_t* size,
    uint64_t* stamp)
{
#ifdef _WIN32
    char dir[2048];
    const char* slash = NULL;
    const struct listing* l = NULL;
    struct listing own;
    struct listed key;
    const struct listed* hit;

    for( const char* c = path; *c; c++ )
    {
        if( *c == '/' || *c == '\\' )
            slash = c;
    }
    if( slash )
        snprintf(dir, sizeof(dir), "%.*s", (int)(slash - path), path);
    else
        dir[0] = '\0';
    if( g_listing_slots )
        l = listing_find(dir);
    if( !l )
    {
        listing_fill(&own, dir);
        l = &own;
    }
    key.name = (char*)(slash ? slash + 1 : path);
    hit = l->found && l->count
              ? bsearch(&key, l->entries, (size_t)l->count, sizeof(*l->entries), listed_order)
              : NULL;
    *found = hit ? (hit->is_dir ? 2 : 1) : 0;
    *size = hit && !hit->is_dir ? hit->size : 0;
    *stamp = hit && !hit->is_dir ? hit->mtime : 0;
    if( l == &own )
    {
        for( int k = 0; k < own.count; k++ )
            free(own.entries[k].name);
        free(own.entries);
        free(own.dir);
    }
#else
    file_info(path, found, size, stamp);
#endif
}

void
cp_files_prefetch(
    const char* const* paths,
    int count)
{
    assert(paths || count == 0);
#ifdef _WIN32
    {
        struct prefetch p;

        memset(&p, 0, sizeof(p));
        p.last_length = (size_t)-1;
        for( int i = 0; i < count; i++ )
            prefetch_add(&p, paths[i], 0);
        prefetch_run(&p);
    }
#endif
}

void
cp_file_now(
    const char* path,
    int* found,
    int64_t* size,
    int64_t* mtime_ns)
{
    uint64_t stamp = 0;

    assert(path);
    assert(found);
    assert(size);
    assert(mtime_ns);
    file_info_quiet(path, found, size, &stamp);
#ifdef _WIN32
    *mtime_ns = ((int64_t)stamp - 116444736000000000LL) * 100;
#else
    *mtime_ns = (int64_t)stamp;
#endif
}

/* ------------------------------------------------------------------------ */
/* The sets                                                                  */
/* ------------------------------------------------------------------------ */

/* Set while this file asks the file system itself: the wrappers call back
 * into cp_track_note, and those asks are not the build's reads. */
static int g_busy;
static struct CP_ReadSet* g_stack[32];
static int g_depth;
static int g_probe;
static int g_probe_noted;

/*
 * The racy rule (git's racy-clean problem). A read is trusted by its size and
 * mtime only when the mtime is safely older than the moment this build began:
 * a file written in the same timestamp tick as it was read (a save and a
 * Submit within one second on a file system that keeps whole seconds, an
 * editor's "change 7 to 9 and back") can change again later without moving
 * either. Such a read is "racy": its bytes are hashed when it is noted and
 * compared again by the next build. The margin is 2 s, the coarsest common
 * granularity (FAT/exFAT; some network and WSL mounts keep whole seconds).
 * Every comparison is for inequality, never "newer than": a `git checkout` of
 * an older version, `cp -p` or an unzip moves an mtime backwards. What is not
 * defended against: different bytes of the same size with an identical
 * full-resolution mtime outside that window (torirspack --verify-content).
 */
static uint64_t g_start;

#ifdef _WIN32
#define RACY_MARGIN 20000000ull /* FILETIME, 100 ns */
static uint64_t
stamp_now(void)
{
    FILETIME now;

    GetSystemTimeAsFileTime(&now);
    return ((uint64_t)now.dwHighDateTime << 32) | now.dwLowDateTime;
}
#else
#define RACY_MARGIN 2000000000ull /* ns */
static uint64_t
stamp_now(void)
{
    struct timespec now;

    clock_gettime(CLOCK_REALTIME, &now);
    return (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
}
#endif

void
cp_track_begin_time(void)
{
    g_start = stamp_now();
}

/* The hash of a file's bytes; 0 when it does not read. */
static uint64_t
content_hash(const char* path)
{
    uint8_t buffer[65536];
    uint64_t hash = 1469598103934665603ull;
    size_t got;
    FILE* f = fopen(path, "rb");

    if( !f )
        return 0;
    while( (got = fread(buffer, 1, sizeof(buffer), f)) > 0 )
        hash = fnv64(hash, buffer, got);
    fclose(f);
    return hash;
}

/* `hash`: when the read is racy, hash its bytes (a read being noted; a read
 * being checked hashes only once its size and mtime matched). */
static void
describe(
    struct CP_Read* read,
    int kind,
    const char* path,
    int hash)
{
    g_busy++;
    read->kind = kind;
    read->racy = 0;
    read->content = 0;
    /* A folder of nothing but .rs2 and .spawn files reads as absent: the
     * listing no reused unit cares for (dir_relevant), made or removed. */
    if( kind == CP_READ_DIR )
        read->found = dir_signature(path, &read->size, &read->stamp) && dir_relevant(path);
    else
        file_info(path, &read->found, &read->size, &read->stamp);
    if( !read->found )
    {
        read->size = 0;
        read->stamp = 0;
    }
    if( !g_start )
        g_start = stamp_now();
    if( kind == CP_READ_FILE && read->found == 1 && read->stamp + RACY_MARGIN >= g_start )
    {
        read->racy = 1;
        if( hash )
            read->content = content_hash(path);
    }
    g_busy--;
}

void
cp_read_describe_file(
    const char* path,
    struct CP_Read* out)
{
    assert(path);
    assert(out);
    memset(out, 0, sizeof(*out));
    describe(out, CP_READ_FILE, path, 1);
}

static uint32_t
read_key(
    int kind,
    const char* path)
{
    return (uint32_t)fnv64(1469598103934665603ull + (uint64_t)kind, path, strlen(path));
}

static void
set_index_grow(struct CP_ReadSet* set)
{
    uint32_t capacity = set->slots ? (set->slot_mask + 1) * 2 : 64;

    free(set->slots);
    set->slots = calloc(capacity, sizeof(*set->slots));
    assert(set->slots);
    set->slot_mask = capacity - 1;
    for( int i = 0; i < set->count; i++ )
    {
        uint32_t slot = read_key(set->reads[i].kind, set->reads[i].path) & set->slot_mask;

        while( set->slots[slot] )
            slot = (slot + 1) & set->slot_mask;
        set->slots[slot] = i + 1;
    }
}

/* The set's index made afresh for its reads as they stand (cp_units_read). */
static void
set_index_build(struct CP_ReadSet* set)
{
    uint32_t capacity = 64;

    while( capacity < (uint32_t)set->count * 2u + 2u )
        capacity *= 2u;
    free(set->slots);
    set->slots = calloc(capacity, sizeof(*set->slots));
    assert(set->slots);
    set->slot_mask = capacity - 1u;
    for( int i = 0; i < set->count; i++ )
    {
        uint32_t slot = read_key(set->reads[i].kind, set->reads[i].path) & set->slot_mask;

        while( set->slots[slot] )
            slot = (slot + 1) & set->slot_mask;
        set->slots[slot] = i + 1;
    }
}

static int
set_has(
    const struct CP_ReadSet* set,
    int kind,
    const char* path)
{
    uint32_t slot;

    if( !set->slots )
        return 0;
    slot = read_key(kind, path) & set->slot_mask;
    while( set->slots[slot] )
    {
        const struct CP_Read* r = &set->reads[set->slots[slot] - 1];

        if( r->kind == kind && strcmp(r->path, path) == 0 )
            return 1;
        slot = (slot + 1) & set->slot_mask;
    }
    return 0;
}

void
cp_read_set_add(
    struct CP_ReadSet* set,
    const struct CP_Read* read)
{
    uint32_t slot;

    assert(set);
    assert(read);
    assert(read->path);
    assert(!set->borrowed_paths);
    if( set_has(set, read->kind, read->path) )
        return;
    free(set->names);
    set->names = NULL;
    set->names_mask = 0;
    if( set->count == set->capacity )
    {
        set->capacity = set->capacity ? set->capacity * 2 : 16;
        set->reads = realloc(set->reads, (size_t)set->capacity * sizeof(*set->reads));
        assert(set->reads);
    }
    set->reads[set->count] = *read;
    set->reads[set->count].path = strdup(read->path);
    assert(set->reads[set->count].path);
    set->count++;
    if( !set->slots || (uint32_t)set->count * 2 > set->slot_mask + 1 )
        set_index_grow(set);
    else
    {
        slot = read_key(read->kind, read->path) & set->slot_mask;
        while( set->slots[slot] )
            slot = (slot + 1) & set->slot_mask;
        set->slots[slot] = set->count;
    }
}

void
cp_read_set_free(struct CP_ReadSet* set)
{
    if( !set )
        return;
    for( int i = 0; !set->borrowed_paths && i < set->count; i++ )
        free(set->reads[i].path);
    free(set->reads);
    free(set->slots);
    free(set->names);
    memset(set, 0, sizeof(*set));
}

static char** g_ignored;
static int g_ignored_count;

static int
same_char(
    char a,
    char b)
{
    if( a == '\\' )
        a = '/';
    if( b == '\\' )
        b = '/';
#ifdef _WIN32
    if( a >= 'A' && a <= 'Z' )
        a = (char)(a - 'A' + 'a');
    if( b >= 'A' && b <= 'Z' )
        b = (char)(b - 'A' + 'a');
#endif
    return a == b;
}

void
cp_track_ignore(const char* prefix)
{
    size_t length;

    assert(prefix);
    length = strlen(prefix);
    while( length > 1 && (prefix[length - 1] == '/' || prefix[length - 1] == '\\') )
        length--;
    if( length == 0 )
        return;
    g_ignored = realloc(g_ignored, ((size_t)g_ignored_count + 1) * sizeof(*g_ignored));
    assert(g_ignored);
    g_ignored[g_ignored_count] = malloc(length + 1);
    assert(g_ignored[g_ignored_count]);
    memcpy(g_ignored[g_ignored_count], prefix, length);
    g_ignored[g_ignored_count][length] = '\0';
    g_ignored_count++;
}

static int
under_prefix(
    const char* path,
    const char* prefix)
{
    size_t k = 0;

    while( prefix[k] && path[k] && same_char(prefix[k], path[k]) )
        k++;
    return !prefix[k] && (path[k] == '\0' || path[k] == '/' || path[k] == '\\' || path[k] == '.');
}

int
cp_track_ignored(const char* path)
{
    assert(path);
    for( int i = 0; i < g_ignored_count; i++ )
    {
        const char* p = g_ignored[i];
        size_t k = 0;

        while( p[k] && path[k] && same_char(p[k], path[k]) )
            k++;
        if( !p[k] && (path[k] == '\0' || path[k] == '/' || path[k] == '\\' || path[k] == '.') )
            return 1;
    }
    return 0;
}

static char** g_protected;
static int g_protected_count;
static char* g_stand_in;
static int g_stand_in_read;

void
cp_track_stand_in(const char* prefix)
{
    assert(prefix);
    free(g_stand_in);
    g_stand_in = strdup(prefix);
    assert(g_stand_in);
}

static int under_prefix(const char* path, const char* prefix);

void
cp_track_protect(const char* prefix)
{
    size_t length;

    assert(prefix);
    length = strlen(prefix);
    while( length > 1 && (prefix[length - 1] == '/' || prefix[length - 1] == '\\') )
        length--;
    if( length == 0 )
        return;
    g_protected = realloc(g_protected, ((size_t)g_protected_count + 1) * sizeof(*g_protected));
    assert(g_protected);
    g_protected[g_protected_count] = malloc(length + 1);
    assert(g_protected[g_protected_count]);
    memcpy(g_protected[g_protected_count], prefix, length);
    g_protected[g_protected_count][length] = '\0';
    g_protected_count++;
}

void
cp_track_check_write(const char* path)
{
    if( !path )
        return;
    for( int i = 0; i < g_protected_count; i++ )
    {
        const char* p = g_protected[i];
        size_t k = 0;

        while( p[k] && path[k] && same_char(p[k], path[k]) )
            k++;
        if( !p[k] && (path[k] == '\0' || path[k] == '/' || path[k] == '\\') )
        {
            fprintf(stderr, "torirspack: %s is in a published pair (%s) and was opened to be "
                            "written: a following build only reads the previous one\n",
                    path, p);
            fflush(stderr);
            abort();
        }
    }
}

void
cp_track_suspend(void)
{
    g_busy++;
}

void
cp_track_resume(void)
{
    assert(g_busy > 0);
    g_busy--;
}

void
cp_track_note(
    int kind,
    const char* path)
{
    struct CP_ReadSet* set;
    struct CP_Read read;

    if( g_busy || !path )
        return;
    if( g_probe )
        g_probe_noted = 1;
    if( g_stand_in && under_prefix(path, g_stand_in) )
        g_stand_in_read = 1;
    if( g_depth == 0 || cp_track_ignored(path) )
        return;
    set = g_stack[g_depth - 1];
    if( set_has(set, kind, path) )
        return;
    memset(&read, 0, sizeof(read));
    read.path = (char*)path;
    describe(&read, kind, path, 1);
    cp_read_set_add(set, &read);
}

void
cp_track_open(struct CP_ReadSet* set)
{
    assert(set);
    assert(g_depth < (int)(sizeof(g_stack) / sizeof(g_stack[0])));
    g_stack[g_depth++] = set;
}

void
cp_track_close(struct CP_ReadSet* set)
{
    assert(set);
    assert(g_depth > 0);
    assert(g_stack[g_depth - 1] == set);
    g_depth--;
}

int
cp_track_works(void)
{
    FILE* probe;

    g_probe = 1;
    g_probe_noted = 0;
    /* Through the hook when it is compiled in (this file calls the real
     * fopen), else through whatever the linker made of fopen. */
#ifdef CP_TRACK_HOOK
    probe = cp_hook_fopen("cp_track_probe.does-not-exist", "rb");
#else
    probe = fopen("cp_track_probe.does-not-exist", "rb");
#endif
    if( probe )
        fclose(probe);
    g_probe = 0;
    return g_probe_noted;
}

/* ---- a trusted list of the files that changed ------------------------------ */

int
cp_path_canonical(
    const char* path,
    char* out,
    size_t out_size)
{
    char joined[4096];
    size_t at = 0;
    size_t n;
    const char* p;
    int absolute;

    assert(path);
    assert(out);
    absolute = path[0] == '/' || path[0] == '\\' || (path[0] && path[1] == ':');
    if( absolute )
        n = (size_t)snprintf(joined, sizeof(joined), "%s", path);
    else
    {
        char cwd[2048];

        if( !getcwd(cwd, sizeof(cwd)) )
            return 0;
        n = (size_t)snprintf(joined, sizeof(joined), "%s/%s", cwd, path);
    }
    if( n >= sizeof(joined) )
        return 0;
    for( size_t i = 0; i < n; i++ )
        if( joined[i] == '\\' )
            joined[i] = '/';
    /* A drive letter is kept as written, and stays the root. */
    p = joined;
    if( p[0] && p[1] == ':' )
    {
        if( out_size < 3 )
            return 0;
        out[at++] = p[0];
        out[at++] = ':';
        p += 2;
    }
    while( *p )
    {
        const char* end;
        size_t length;

        while( *p == '/' )
            p++;
        if( !*p )
            break;
        end = strchr(p, '/');
        length = end ? (size_t)(end - p) : strlen(p);
        if( length == 1 && p[0] == '.' )
            ;
        else if( length == 2 && p[0] == '.' && p[1] == '.' )
        {
            while( at > 0 && out[at - 1] != '/' )
                at--;
            if( at > 0 && !(at == 3 && out[1] == ':') )
                at--;
        }
        else
        {
            if( at + 1 + length + 1 > out_size )
                return 0;
            out[at++] = '/';
            memcpy(out + at, p, length);
            at += length;
        }
        p += length;
    }
    if( at == 0 || (at == 2 && out[1] == ':') )
    {
        if( at + 2 > out_size )
            return 0;
        out[at++] = '/';
    }
    out[at] = '\0';
    return 1;
}

static struct
{
    int on;
    /* Open addressing over the canonical paths of the files and of their
     * folders: a slot holds an index into `paths` + 1. */
    char** paths;
    int count;
    uint32_t* file_slots;
    uint32_t* dir_slots;
    char** dirs;
    int dir_count;
    /* The last component of every listed path and folder: a read whose last
     * component is none of them cannot be listed, and is answered without
     * making its path canonical (300,000 reads a build). */
    char** names;
    int name_count;
    uint32_t* name_slots;
    uint32_t mask;
} g_trust;

/* Per index: 1 when a trusted-changed path is among the previous build's
 * reads of it (its index unit and its group units). Made once per build. */
static int8_t g_table_touched[64];
static int g_table_touched_made;

static uint32_t
trust_hash(const char* s)
{
    uint32_t h = 2166136261u;

    while( *s )
        h = (h ^ (uint8_t)*s++) * 16777619u;
    return h;
}

static void
trust_insert(
    uint32_t* slots,
    char** strings,
    int index)
{
    uint32_t at = trust_hash(strings[index]) & g_trust.mask;

    while( slots[at] )
    {
        if( strcmp(strings[slots[at] - 1], strings[index]) == 0 )
            return;
        at = (at + 1) & g_trust.mask;
    }
    slots[at] = (uint32_t)index + 1;
}

static int
trust_has(
    const uint32_t* slots,
    char* const* strings,
    const char* s)
{
    uint32_t at = trust_hash(s) & g_trust.mask;

    while( slots[at] )
    {
        if( strcmp(strings[slots[at] - 1], s) == 0 )
            return 1;
        at = (at + 1) & g_trust.mask;
    }
    return 0;
}

void
cp_prevbuild_trust_changed(
    const char* const* paths,
    int count)
{
    uint32_t capacity = 16;

    for( int i = 0; i < g_trust.count; i++ )
        free(g_trust.paths[i]);
    for( int i = 0; i < g_trust.dir_count; i++ )
        free(g_trust.dirs[i]);
    for( int i = 0; i < g_trust.name_count; i++ )
        free(g_trust.names[i]);
    free(g_trust.names);
    free(g_trust.name_slots);
    free(g_trust.paths);
    free(g_trust.dirs);
    free(g_trust.file_slots);
    free(g_trust.dir_slots);
    memset(&g_trust, 0, sizeof(g_trust));
    g_table_touched_made = 0;
    if( !paths || count <= 0 )
        return;
    while( capacity < (uint32_t)count * 4u )
        capacity *= 2;
    g_trust.mask = capacity - 1;
    g_trust.paths = calloc((size_t)count, sizeof(char*));
    g_trust.dirs = calloc((size_t)count, sizeof(char*));
    g_trust.file_slots = calloc(capacity, sizeof(uint32_t));
    g_trust.dir_slots = calloc(capacity, sizeof(uint32_t));
    g_trust.names = calloc((size_t)count * 2 + 1, sizeof(char*));
    g_trust.name_slots = calloc(capacity, sizeof(uint32_t));
    assert(g_trust.names);
    assert(g_trust.name_slots);
    assert(g_trust.paths);
    assert(g_trust.dirs);
    assert(g_trust.file_slots);
    assert(g_trust.dir_slots);
    for( int i = 0; i < count; i++ )
    {
        char canon[4096];
        char* slash;

        assert(paths[i]);
        if( !cp_path_canonical(paths[i], canon, sizeof(canon)) )
            continue;
        g_trust.paths[g_trust.count] = strdup(canon);
        assert(g_trust.paths[g_trust.count]);
        trust_insert(g_trust.file_slots, g_trust.paths, g_trust.count++);
        slash = strrchr(canon, '/');
        if( slash )
        {
            g_trust.names[g_trust.name_count] = strdup(slash + 1);
            assert(g_trust.names[g_trust.name_count]);
            trust_insert(g_trust.name_slots, g_trust.names, g_trust.name_count++);
            /* And the folder's own name, for a listing of it. */
            if( slash != canon )
            {
                const char* up;

                *slash = '\0';
                up = strrchr(canon, '/');
                g_trust.names[g_trust.name_count] = strdup(up ? up + 1 : canon);
                assert(g_trust.names[g_trust.name_count]);
                trust_insert(g_trust.name_slots, g_trust.names, g_trust.name_count++);
                *slash = '/';
            }
        }
        if( slash && slash != canon )
            *slash = '\0';
        else if( slash )
            slash[1] = '\0';
        g_trust.dirs[g_trust.dir_count] = strdup(canon);
        assert(g_trust.dirs[g_trust.dir_count]);
        trust_insert(g_trust.dir_slots, g_trust.dirs, g_trust.dir_count++);
    }
    g_trust.on = 1;
}

const char* const*
cp_prevbuild_trusted_paths(int* out_count)
{
    assert(out_count);
    *out_count = g_trust.on ? g_trust.count : 0;
    return g_trust.on ? (const char* const*)g_trust.paths : NULL;
}

/* 1 when the trusted list says `read` cannot have moved. */
static int
trusted_same(const struct CP_Read* read)
{
    char canon[4096];

    if( !g_trust.on || read->path[0] == '@' )
        return 0;
    {
        const char* last = read->path + strlen(read->path);
        char name[512];
        size_t n;

        /* Trailing separators belong to no name. */
        while( last > read->path && (last[-1] == '/' || last[-1] == '\\') )
            last--;
        n = (size_t)(last - read->path);
        {
            const char* start = last;

            while( start > read->path && start[-1] != '/' && start[-1] != '\\' )
                start--;
            n = (size_t)(last - start);
            if( n == 0 || n >= sizeof(name) || (n == 1 && start[0] == '.') || (n == 2 && start[0] == '.' && start[1] == '.') )
                goto canonical;
            memcpy(name, start, n);
            name[n] = '\0';
        }
        if( !trust_has(g_trust.name_slots, g_trust.names, name) )
            return 1;
    }
canonical:
    if( !cp_path_canonical(read->path, canon, sizeof(canon)) )
        return 0;
    if( read->kind == CP_READ_DIR )
        return !trust_has(g_trust.dir_slots, g_trust.dirs, canon);
    return !trust_has(g_trust.file_slots, g_trust.paths, canon);
}

/* NULL when the read is the same now; else what moved, for the explain lines. */
static const char*
read_moved(const struct CP_Read* read)
{
    struct CP_Read now;

    if( trusted_same(read) )
        return NULL;
    memset(&now, 0, sizeof(now));
    describe(&now, read->kind, read->path, 0);
    if( now.found != read->found )
        return !now.found ? "gone" : !read->found ? "new" : "a file now, or a directory";
    if( read->kind == CP_READ_DIR && (now.size != read->size || now.stamp != read->stamp) )
        return "its names changed";
    if( now.size != read->size )
        return "size changed";
    if( now.stamp != read->stamp )
        return "mtime changed";
    /* Racy when it was read: the bytes say, not the stamp. */
    if( read->racy )
    {
        uint64_t content;

        g_busy++;
        content = content_hash(read->path);
        g_busy--;
        if( content != read->content )
            return "bytes changed under the same size and mtime (racy when read)";
    }
    return NULL;
}

int
cp_read_same(const struct CP_Read* read)
{
    assert(read);
    return read_moved(read) == NULL;
}

/* The checker of the pseudo-reads a caller notes about what it asked of the
 * build's own memory (cp_prevbuild_pseudo_checker). */
static int (*g_pseudo_same)(void* user, const struct CP_Read* read);
static void* g_pseudo_user;

void
cp_prevbuild_pseudo_checker(
    int (*same)(void* user, const struct CP_Read* read),
    void* user)
{
    g_pseudo_same = same;
    g_pseudo_user = user;
}

/* A caller's pseudo-read: `@` and an upper-case letter (the build's own
 * markers -- @line, @index, @state, @stand-in -- are lower case and checked
 * where they are made). */
static int
pseudo_checked(const char* path)
{
    return path[0] == '@' && path[1] >= 'A' && path[1] <= 'Z';
}

/* NULL when `read` is the same now, else what moved. A pseudo-read with no
 * checker registered is never the same. */
static const char*
read_moved_any(const struct CP_Read* read)
{
    if( pseudo_checked(read->path) )
        return g_pseudo_same && g_pseudo_same(g_pseudo_user, read) ? NULL : "its answer changed";
    return read->path[0] == '@' ? NULL : read_moved(read);
}

/* ---- the service's check: only the reads that bear a listed name ---------- */

static int g_fast_same;

void
cp_prevbuild_fast_same(int on)
{
    g_fast_same = on;
}

/* The last component of `path` (trailing separators aside): its start, and
 * its length in `*out_n` (0: none worth a name, `.` or `..`). */
static const char*
last_component(
    const char* path,
    size_t* out_n)
{
    const char* last = path + strlen(path);
    const char* start;

    while( last > path && (last[-1] == '/' || last[-1] == '\\') )
        last--;
    start = last;
    while( start > path && start[-1] != '/' && start[-1] != '\\' )
        start--;
    *out_n = (size_t)(last - start);
    if( (*out_n == 1 && start[0] == '.') || (*out_n == 2 && start[0] == '.' && start[1] == '.') )
        *out_n = 0;
    return start;
}

static uint32_t
name_hash(
    const char* s,
    size_t n)
{
    uint32_t h = 2166136261u;

    for( size_t i = 0; i < n; i++ )
        h = (h ^ (uint8_t)s[i]) * 16777619u;
    return h | 1u; /* 0 marks an empty slot */
}

static void
set_names_make(struct CP_ReadSet* set)
{
    uint32_t capacity = 16;

    while( capacity < (uint32_t)set->count * 2u + 2u )
        capacity *= 2;
    set->names = calloc(capacity, sizeof(*set->names));
    assert(set->names);
    set->names_mask = capacity - 1;
    for( int i = 0; i < set->count; i++ )
    {
        size_t n;
        const char* name = last_component(set->reads[i].path, &n);
        uint32_t h;
        uint32_t at;

        if( set->reads[i].path[0] == '@' || n == 0 )
            continue;
        h = name_hash(name, n);
        at = h & set->names_mask;
        while( set->names[at] && set->names[at] != h )
            at = (at + 1) & set->names_mask;
        set->names[at] = h;
    }
}

static int
set_names_has(
    const struct CP_ReadSet* set,
    uint32_t h)
{
    uint32_t at = h & set->names_mask;

    while( set->names[at] )
    {
        if( set->names[at] == h )
            return 1;
        at = (at + 1) & set->names_mask;
    }
    return 0;
}

/* The fast form of the check: NULL when no read bearing a listed name moved;
 * else the read that did (in `*out_read`) and what. */
static const char*
set_fast_moved(
    const struct CP_ReadSet* set_const,
    const struct CP_Read** out_read)
{
    struct CP_ReadSet* set = (struct CP_ReadSet*)set_const;

    if( set->count == 0 )
        return NULL;
    if( !set->names )
        set_names_make(set);
    for( int k = 0; k < g_trust.name_count; k++ )
    {
        const char* listed = g_trust.names[k];
        size_t length = strlen(listed);

        if( !set_names_has(set, name_hash(listed, length)) )
            continue;
        for( int i = 0; i < set->count; i++ )
        {
            size_t n;
            const char* name = last_component(set->reads[i].path, &n);
            const char* moved;

            if( set->reads[i].path[0] == '@' || n != length || memcmp(name, listed, n) != 0 )
                continue;
            moved = read_moved(&set->reads[i]);
            if( moved )
            {
                *out_read = &set->reads[i];
                return moved;
            }
        }
    }
    return NULL;
}

/*
 * Why a unit is not reused, one line each on stdout: the session, an index, the
 * gathering and the client folder always (a handful per build: what a Submit
 * that was slow rebuilt, and why); each group's only under
 * TORIRSPACK_REUSE_WHY=1 (thousands).
 */
static int
read_set_same_explained(
    const struct CP_ReadSet* set,
    const char* what)
{
    static int why = -1;

    if( why < 0 )
        why = getenv("TORIRSPACK_REUSE_WHY") != NULL;
    if( g_fast_same && g_trust.on )
    {
        const struct CP_Read* read = NULL;
        const char* moved = set_fast_moved(set, &read);

        if( moved && what )
            printf("torirspack: %s not reused: %s: %s\n", what, read->path, moved);
        else if( moved && why )
            printf("torirspack: a group not reused: %s: %s\n", read->path, moved);
        return moved == NULL;
    }
    for( int i = 0; i < set->count; i++ )
    {
        const char* moved = read_moved_any(&set->reads[i]);

        if( moved )
        {
            if( what )
                printf("torirspack: %s not reused: %s: %s\n", what, set->reads[i].path, moved);
            else if( why )
                printf("torirspack: a group not reused: %s: %s\n", set->reads[i].path, moved);
            return 0;
        }
    }
    return 1;
}

int
cp_read_set_same(const struct CP_ReadSet* set)
{
    assert(set);
    return read_set_same_explained(set, NULL);
}

/* ------------------------------------------------------------------------ */
/* The units                                                                 */
/* ------------------------------------------------------------------------ */

/* Version 3 (2026-12-14): each read's path stored as the length it shares
 * with the read before it in the file and the rest (one folder's reads share
 * nearly all of theirs), its numbers packed, and the paths' total length in
 * the head so a reader puts every path in one block. Version 2 (every path
 * whole, five fixed fields a read) is still read: a pair a build before this
 * one wrote is followed, not rebuilt. */
#define UNITS_MAGIC "TRPUNIT3"
#define UNITS_MAGIC_2 "TRPUNIT2"

static uint32_t
unit_key(
    int kind,
    int32_t table,
    int32_t group)
{
    uint64_t k = ((uint64_t)(uint32_t)kind << 48) ^ ((uint64_t)(uint32_t)table << 32) ^
                 (uint32_t)group;

    k *= 0x9E3779B97F4A7C15ull;
    return (uint32_t)(k >> 32);
}

static void
units_index_grow(struct CP_Units* units)
{
    uint32_t capacity = units->slots ? (units->slot_mask + 1) * 2 : 1024;

    free(units->slots);
    units->slots = calloc(capacity, sizeof(*units->slots));
    assert(units->slots);
    units->slot_mask = capacity - 1;
    for( int i = 0; i < units->count; i++ )
    {
        const struct CP_Unit* u = &units->units[i];
        uint32_t slot = unit_key(u->kind, u->table, u->group) & units->slot_mask;

        while( units->slots[slot] )
            slot = (slot + 1) & units->slot_mask;
        units->slots[slot] = i + 1;
    }
}

const struct CP_Unit*
cp_units_find(
    const struct CP_Units* units,
    int kind,
    int32_t table,
    int32_t group)
{
    uint32_t slot;

    assert(units);
    if( !units->slots )
        return NULL;
    slot = unit_key(kind, table, group) & units->slot_mask;
    while( units->slots[slot] )
    {
        const struct CP_Unit* u = &units->units[units->slots[slot] - 1];

        if( u->kind == kind && u->table == table && u->group == group )
            return u;
        slot = (slot + 1) & units->slot_mask;
    }
    return NULL;
}

struct CP_Unit*
cp_units_get(
    struct CP_Units* units,
    int kind,
    int32_t table,
    int32_t group)
{
    struct CP_Unit* u = (struct CP_Unit*)cp_units_find(units, kind, table, group);
    uint32_t slot;

    if( u )
        return u;
    if( units->count == units->capacity )
    {
        units->capacity = units->capacity ? units->capacity * 2 : 1024;
        units->units = realloc(units->units, (size_t)units->capacity * sizeof(*units->units));
        assert(units->units);
    }
    u = &units->units[units->count++];
    memset(u, 0, sizeof(*u));
    u->kind = kind;
    u->table = table;
    u->group = group;
    if( !units->slots || (uint32_t)units->count * 2 > units->slot_mask + 1 )
        units_index_grow(units);
    else
    {
        slot = unit_key(kind, table, group) & units->slot_mask;
        while( units->slots[slot] )
            slot = (slot + 1) & units->slot_mask;
        units->slots[slot] = units->count;
    }
    return u;
}

void
cp_units_free(struct CP_Units* units)
{
    if( !units )
        return;
    for( int i = 0; i < units->count; i++ )
    {
        free(units->units[i].file_ids);
        cp_read_set_free(&units->units[i].reads);
    }
    free(units->units);
    free(units->slots);
    free(units->arena);
    memset(units, 0, sizeof(*units));
}

/* Written as the host lays the numbers out: the file is read back only by the
 * same tool on the same machine, beside the outputs it describes. */
int
cp_units_write(
    const struct CP_Units* units,
    const char* path)
{
    char temporary[1200];
    FILE* f;
    int ok;
    uint32_t count = (uint32_t)units->count;
    uint64_t path_bytes = 0;
    const char* last = "";
    size_t last_length = 0;

    assert(units);
    assert(path);
    for( int i = 0; i < units->count; i++ )
    {
        for( int r = 0; r < units->units[i].reads.count; r++ )
            path_bytes += strlen(units->units[i].reads.reads[r].path) + 1;
    }
    g_busy++;
    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    f = fopen(temporary, "wb");
    ok = f != NULL;
    if( ok )
        setvbuf(f, NULL, _IOFBF, 1 << 20);
    ok = ok && fwrite(UNITS_MAGIC, 1, 8, f) == 8 && fwrite(&count, sizeof(count), 1, f) == 1 &&
         fwrite(&path_bytes, sizeof(path_bytes), 1, f) == 1;
    for( int i = 0; ok && i < units->count; i++ )
    {
        const struct CP_Unit* u = &units->units[i];
        /* A count with no ids is written as -(count + 1). */
        int32_t head[5] = { u->kind, u->table, u->group,
                            u->file_ids ? u->file_count : -u->file_count - 1, u->reads.count };

        ok = fwrite(head, sizeof(head), 1, f) == 1 &&
             (!u->file_ids || u->file_count == 0 ||
              fwrite(u->file_ids, sizeof(*u->file_ids), (size_t)u->file_count, f) ==
                  (size_t)u->file_count);
        for( int r = 0; ok && r < u->reads.count; r++ )
        {
            const struct CP_Read* read = &u->reads.reads[r];
            size_t length = strlen(read->path);
            size_t shared = 0;
            uint8_t small[8];

            assert(length < 0xffff);
            while( shared < length && shared < last_length && read->path[shared] == last[shared] &&
                   shared < 0xffff )
                shared++;
            small[0] = (uint8_t)read->kind;
            small[1] = (uint8_t)read->found;
            small[2] = (uint8_t)(read->racy != 0);
            small[3] = 0;
            small[4] = (uint8_t)shared;
            small[5] = (uint8_t)(shared >> 8);
            small[6] = (uint8_t)(length - shared);
            small[7] = (uint8_t)((length - shared) >> 8);
            ok = fwrite(small, sizeof(small), 1, f) == 1 &&
                 fwrite(&read->size, sizeof(read->size), 1, f) == 1 &&
                 fwrite(&read->stamp, sizeof(read->stamp), 1, f) == 1 &&
                 (!read->racy || fwrite(&read->content, sizeof(read->content), 1, f) == 1) &&
                 fwrite(read->path + shared, 1, length - shared, f) == length - shared;
            last = read->path;
            last_length = length;
        }
    }
    if( f && fclose(f) != 0 )
        ok = 0;
    remove(path);
    if( ok && rename(temporary, path) != 0 )
        ok = 0;
    if( !ok )
        remove(temporary);
    g_busy--;
    return ok;
}

/* The whole file (malloc'd), or NULL. */
static uint8_t*
units_file_load(
    const char* path,
    uint64_t* out_size)
{
    FILE* f = fopen(path, "rb");
    uint8_t* data = NULL;
    uint64_t size = 0;
    int ok = f != NULL;

#ifdef _WIN32
    ok = ok && _fseeki64(f, 0, SEEK_END) == 0 && (size = (uint64_t)_ftelli64(f)) >= 12 &&
         _fseeki64(f, 0, SEEK_SET) == 0;
#else
    ok = ok && fseeko(f, 0, SEEK_END) == 0 && (size = (uint64_t)ftello(f)) >= 12 &&
         fseeko(f, 0, SEEK_SET) == 0;
#endif
    if( ok )
    {
        data = malloc((size_t)size);
        assert(data);
        ok = fread(data, 1, (size_t)size, f) == (size_t)size;
    }
    if( f )
        fclose(f);
    if( !ok )
    {
        free(data);
        return NULL;
    }
    *out_size = size;
    return data;
}

/*
 * The whole file in one read, taken apart in memory, every path into one
 * block: a following build (and torirspack submit's "no change") reads the
 * previous build's ~400,000 reads; six freads a read through a locked stdio
 * stream, a lookup and a strdup each were a second of a Windows "no change"
 * (2026-12-14, package p8).
 */
int
cp_units_read(
    struct CP_Units* units,
    const char* path)
{
    uint8_t* data;
    uint64_t size = 0;
    uint64_t at;
    uint64_t path_bytes = 0;
    uint64_t arena_at = 0;
    uint32_t count = 0;
    int version;
    int ok;
    char last[4096];
    size_t last_length = 0;

    assert(units);
    assert(path);
    memset(units, 0, sizeof(*units));
    g_busy++;
    data = units_file_load(path, &size);
    g_busy--;
    if( !data )
        return 0;
    version = memcmp(data, UNITS_MAGIC, 8) == 0 ? 3 : memcmp(data, UNITS_MAGIC_2, 8) == 0 ? 2 : 0;
    ok = version != 0;
    if( ok )
    {
        memcpy(&count, data + 8, sizeof(count));
        ok = count < 0x1000000u;
        at = 12;
        if( ok && version == 3 )
        {
            ok = size >= 20;
            if( ok )
            {
                memcpy(&path_bytes, data + 12, sizeof(path_bytes));
                at = 20;
                ok = path_bytes < ((uint64_t)1 << 34);
            }
        }
    }
    if( ok && version == 2 )
    {
        /* No total stated: the file's size bounds it. */
        path_bytes = size;
    }
    if( ok )
    {
        units->arena = malloc((size_t)path_bytes + 1);
        assert(units->arena);
    }
    for( uint32_t i = 0; ok && i < count; i++ )
    {
        int32_t head[5];
        struct CP_Unit* u;

        ok = size - at >= sizeof(head);
        if( !ok )
            break;
        memcpy(head, data + at, sizeof(head));
        at += sizeof(head);
        ok = head[3] > -0x1000000 && head[3] < 0x1000000 && head[4] >= 0 && head[4] < 0x1000000;
        if( !ok )
            break;
        u = cp_units_get(units, head[0], head[1], head[2]);
        /* The file names each unit once. */
        ok = u->reads.count == 0 && u->file_ids == NULL;
        if( !ok )
            break;
        u->file_count = head[3] < 0 ? -head[3] - 1 : head[3];
        if( head[3] > 0 )
        {
            size_t bytes = (size_t)u->file_count * sizeof(*u->file_ids);

            ok = size - at >= bytes;
            if( !ok )
                break;
            u->file_ids = malloc(bytes);
            assert(u->file_ids);
            memcpy(u->file_ids, data + at, bytes);
            at += bytes;
        }
        u->reads.borrowed_paths = 1;
        if( head[4] > 0 )
        {
            u->reads.capacity = head[4];
            u->reads.reads = malloc((size_t)head[4] * sizeof(*u->reads.reads));
            assert(u->reads.reads);
        }
        for( int32_t r = 0; ok && r < head[4]; r++ )
        {
            struct CP_Read* read = &u->reads.reads[r];
            size_t shared = 0;
            size_t rest;

            memset(read, 0, sizeof(*read));
            if( version == 3 )
            {
                uint8_t small[8];

                ok = size - at >= sizeof(small) + 16;
                if( !ok )
                    break;
                memcpy(small, data + at, sizeof(small));
                read->kind = small[0];
                read->found = small[1];
                read->racy = small[2] != 0;
                shared = (size_t)small[4] | ((size_t)small[5] << 8);
                rest = (size_t)small[6] | ((size_t)small[7] << 8);
                memcpy(&read->size, data + at + 8, sizeof(read->size));
                memcpy(&read->stamp, data + at + 16, sizeof(read->stamp));
                at += sizeof(small) + 16;
                if( read->racy )
                {
                    ok = size - at >= 8;
                    if( !ok )
                        break;
                    memcpy(&read->content, data + at, sizeof(read->content));
                    at += 8;
                }
            }
            else
            {
                int32_t small[4];

                ok = size - at >= sizeof(small) + 24;
                if( !ok )
                    break;
                memcpy(small, data + at, sizeof(small));
                memcpy(&read->size, data + at + 16, sizeof(read->size));
                memcpy(&read->stamp, data + at + 24, sizeof(read->stamp));
                memcpy(&read->content, data + at + 32, sizeof(read->content));
                at += sizeof(small) + 24;
                read->kind = small[0];
                read->found = small[1];
                read->racy = small[3] != 0;
                ok = small[2] > 0;
                rest = ok ? (size_t)small[2] : 0;
            }
            ok = ok && shared <= last_length && shared + rest > 0 && shared + rest < sizeof(last) &&
                 size - at >= rest && arena_at + shared + rest + 1 <= path_bytes + 1;
            if( !ok )
                break;
            memcpy(last + shared, data + at, rest);
            last_length = shared + rest;
            last[last_length] = '\0';
            at += rest;
            read->path = units->arena + arena_at;
            memcpy(read->path, last, last_length + 1);
            arena_at += last_length + 1;
            u->reads.count++;
        }
        if( ok && u->reads.count > 0 )
            set_index_build(&u->reads);
    }
    free(data);
    if( !ok )
        cp_units_free(units);
    return ok;
}

int
cp_units_dump(
    const char* path,
    FILE* out)
{
    struct CP_Units units;
    static const char* const kinds[] = { "session", "index", "group" };

    assert(path);
    assert(out);
    if( !cp_units_read(&units, path) )
        return 0;
    fprintf(out, "# %s: %d unit(s)\n", path, units.count);
    for( int i = 0; i < units.count; i++ )
    {
        const struct CP_Unit* u = &units.units[i];

        fprintf(out, "unit %s table %d group %d files %d%s reads %d\n",
                u->kind >= 0 && u->kind <= 2 ? kinds[u->kind] : "?", u->table, u->group,
                u->file_count, u->file_ids ? "" : " (no ids)", u->reads.count);
        if( u->file_ids )
        {
            fprintf(out, "  ids");
            for( int k = 0; k < u->file_count; k++ )
                fprintf(out, " %d", u->file_ids[k]);
            fprintf(out, "\n");
        }
        for( int r = 0; r < u->reads.count; r++ )
        {
            const struct CP_Read* read = &u->reads.reads[r];

            fprintf(out, "  %s %s size %lld stamp %llu", read->kind == CP_READ_DIR ? "dir " : "file",
                    read->found == 0 ? "absent" : read->found == 2 ? "folder" : "found",
                    (long long)read->size, (unsigned long long)read->stamp);
            if( read->racy )
                fprintf(out, " racy %016llx", (unsigned long long)read->content);
            fprintf(out, " %s\n", read->path);
        }
    }
    cp_units_free(&units);
    return 1;
}

/* ------------------------------------------------------------------------ */
/* One build against the previous one                                        */
/* ------------------------------------------------------------------------ */

static void
unit_take_reads(
    struct CP_Unit* unit,
    const struct CP_ReadSet* reads)
{
    for( int i = 0; i < reads->count; i++ )
        cp_read_set_add(&unit->reads, &reads->reads[i]);
}

void
cp_prevbuild_start(
    struct CP_PrevBuild* pb,
    const char* previous_path)
{
    assert(pb);
    memset(pb, 0, sizeof(*pb));
    pb->tracking = cp_track_works();
    if( !pb->tracking )
        return;
    listings_drop();
    if( previous_path && !cp_units_read(&pb->previous, previous_path) )
        printf("torirspack: no record of what the previous build read (%s): every group is "
               "built\n",
               previous_path);
    cp_track_open(&pb->session);
}

void
cp_prevbuild_start_units(
    struct CP_PrevBuild* pb,
    struct CP_Units* previous)
{
    assert(pb);
    assert(previous);
    memset(pb, 0, sizeof(*pb));
    pb->tracking = cp_track_works();
    if( !pb->tracking )
    {
        cp_units_free(previous);
        return;
    }
    /* A file the previous build listed may have been edited since. */
    listings_drop();
    pb->previous = *previous;
    memset(previous, 0, sizeof(*previous));
    cp_track_open(&pb->session);
}

/* `path` with `.`, `..` and doubled separators folded, `\\` as `/`. */
static void
path_fold(
    const char* path,
    char* out,
    size_t cap)
{
    char copy[2400];
    char* parts[256];
    int count = 0;
    size_t at = 0;
    int absolute = path[0] == '/' || path[0] == '\\';

    snprintf(copy, sizeof(copy), "%s", path);
    for( char* c = copy; *c; c++ )
    {
        if( *c == '\\' )
            *c = '/';
    }
    for( char* word = strtok(copy, "/"); word && count < 256; word = strtok(NULL, "/") )
    {
        if( strcmp(word, ".") == 0 )
            continue;
        if( strcmp(word, "..") == 0 && count > 0 && strcmp(parts[count - 1], "..") != 0 )
        {
            count--;
            continue;
        }
        parts[count++] = word;
    }
    out[0] = '\0';
    if( absolute )
        at += (size_t)snprintf(out + at, cap - at, "/");
    for( int i = 0; i < count && at < cap; i++ )
        at += (size_t)snprintf(out + at, cap - at, "%s%s", i ? "/" : "", parts[i]);
}

static void
layout_add(
    struct CP_PrevBuild* pb,
    const char* path,
    int32_t table,
    int prefix)
{
    char folded[2400];

    assert(pb);
    assert(path);
    if( !pb->tracking )
        return;
    path_fold(path, folded, sizeof(folded));
    pb->table_paths = realloc(pb->table_paths, ((size_t)pb->table_count + 1) * sizeof(char*));
    pb->table_indexes =
        realloc(pb->table_indexes, ((size_t)pb->table_count + 1) * sizeof(*pb->table_indexes));
    pb->table_prefix =
        realloc(pb->table_prefix, ((size_t)pb->table_count + 1) * sizeof(*pb->table_prefix));
    assert(pb->table_paths);
    assert(pb->table_indexes);
    assert(pb->table_prefix);
    pb->table_paths[pb->table_count] = strdup(folded);
    assert(pb->table_paths[pb->table_count]);
    pb->table_prefix[pb->table_count] = (uint8_t)prefix;
    pb->table_indexes[pb->table_count++] = table;
}

void
cp_prevbuild_layout_table(
    struct CP_PrevBuild* pb,
    const char* path,
    int32_t table)
{
    layout_add(pb, path, table, 0);
}

void
cp_prevbuild_layout_root(
    struct CP_PrevBuild* pb,
    const char* dir,
    int32_t table)
{
    layout_add(pb, dir, table, 1);
}

/* The index a name table is read for, or -1 when `path` is none. */
static int32_t
layout_table_index(
    const struct CP_PrevBuild* pb,
    const char* path)
{
    char folded[2400];

    if( pb->table_count == 0 )
        return -1;
    path_fold(path, folded, sizeof(folded));
    for( int i = 0; i < pb->table_count; i++ )
    {
        size_t length = strlen(pb->table_paths[i]);

        if( strcmp(pb->table_paths[i], folded) == 0 ||
            (pb->table_prefix[i] && strncmp(pb->table_paths[i], folded, length) == 0 &&
             folded[length] == '/') )
            return pb->table_indexes[i];
    }
    return -1;
}

/* 1 when `path` is one of index `table`'s name tables, 2 when it is under one
 * of its folders of records (cp_prevbuild_layout_root), else 0. */
static int
layout_kind(
    const struct CP_PrevBuild* pb,
    const char* path,
    int32_t table)
{
    char folded[2400];
    int kind = 0;

    if( pb->table_count == 0 )
        return 0;
    path_fold(path, folded, sizeof(folded));
    for( int i = 0; i < pb->table_count && kind != 1; i++ )
    {
        size_t length = strlen(pb->table_paths[i]);

        if( pb->table_indexes[i] != table )
            continue;
        if( !pb->table_prefix[i] && strcmp(pb->table_paths[i], folded) == 0 )
            kind = 1;
        else if( pb->table_prefix[i] && strncmp(pb->table_paths[i], folded, length) == 0 &&
                 (folded[length] == '/' || folded[length] == '\0') )
            kind = 2;
    }
    return kind;
}

/* A statement file's index: its leading number. */
static int
statement_index(const char* path)
{
    const char* name = path;

    for( const char* c = path; *c; c++ )
    {
        if( *c == '/' || *c == '\\' )
            name = c + 1;
    }
    return atoi(name);
}

/* An asset index's statements (the client's kinds: animations to animayas,
 * not configs (2), the db index (21), gamevals (24) or the server's): no
 * record the gathering collects comes from them. */
static int
asset_statement(const char* path)
{
    int index = statement_index(path);

    return index != 2 && index != 21 && index < 23;
}

/* `<digits>_<name>.pack`: a statement file of the layout. */
static int
statement_file(const char* path)
{
    const char* name = path;
    size_t length;
    size_t digits = 0;

    for( const char* c = path; *c; c++ )
    {
        if( *c == '/' || *c == '\\' )
            name = c + 1;
    }
    while( name[digits] >= '0' && name[digits] <= '9' )
        digits++;
    length = strlen(name);
    return digits > 0 && name[digits] == '_' && length > 5 &&
           strcmp(name + length - 5, ".pack") == 0;
}

void
cp_prevbuild_note_line(
    struct CP_PrevBuild* pb,
    int32_t group,
    uint64_t hash)
{
    assert(pb);
    pb->line_group = group;
    pb->line_hash = hash;
}

int
cp_prevbuild_line_same(
    const struct CP_Unit* previous,
    uint64_t hash)
{
    assert(previous);
    for( int i = 0; i < previous->reads.count; i++ )
    {
        if( strcmp(previous->reads.reads[i].path, "@line") == 0 )
            return previous->reads.reads[i].stamp == hash;
    }
    return 0;
}

/* The pending line into `unit` (a group built or reused just now). */
static void
line_record(
    struct CP_PrevBuild* pb,
    struct CP_Unit* unit,
    int32_t group)
{
    struct CP_Read read;

    if( pb->line_group != group )
        return;
    for( int i = 0; i < unit->reads.count; i++ )
    {
        if( strcmp(unit->reads.reads[i].path, "@line") == 0 )
        {
            unit->reads.reads[i].stamp = pb->line_hash;
            pb->line_group = -1;
            return;
        }
    }
    memset(&read, 0, sizeof(read));
    read.path = "@line";
    read.kind = CP_READ_FILE;
    read.found = 1;
    read.stamp = pb->line_hash;
    cp_read_set_add(&unit->reads, &read);
    pb->line_group = -1;
}

void
cp_prevbuild_note_index(
    struct CP_PrevBuild* pb,
    uint64_t hash)
{
    const struct CP_Unit* previous;
    struct CP_Read read;
    int same = 0;

    assert(pb);
    if( !pb->tracking )
        return;
    previous = cp_units_find(&pb->previous, CP_UNIT_INDEX, pb->index_table, 0);
    for( int i = 0; previous && i < previous->reads.count; i++ )
    {
        if( strcmp(previous->reads.reads[i].path, "@index") == 0 )
            same = previous->reads.reads[i].stamp == hash;
    }
    pb->index_statements_same = same;
    if( pb->index_same && !same )
    {
        printf("torirspack: index %d not reused: its statements say other things of it\n",
               (int)pb->index_table);
        pb->index_same = 0;
    }
    memset(&read, 0, sizeof(read));
    read.path = "@index";
    read.kind = CP_READ_FILE;
    read.found = 1;
    read.stamp = hash;
    cp_read_set_add(&pb->index, &read);
}

void
cp_prevbuild_forget_under(
    struct CP_PrevBuild* pb,
    const char* dir)
{
    struct CP_ReadSet kept;

    assert(pb);
    assert(dir);
    if( !pb->tracking )
        return;
    char folded_dir[2400];
    size_t length;

    /* Compared folded: the layout spells a folder `pack/<w>/../../server/...`,
     * a read of a file in it may come spelled straight. */
    path_fold(dir, folded_dir, sizeof(folded_dir));
    length = strlen(folded_dir);
    memset(&kept, 0, sizeof(kept));
    for( int i = 0; i < pb->session.count; i++ )
    {
        char folded[2400];

        path_fold(pb->session.reads[i].path, folded, sizeof(folded));
        if( !(strncmp(folded, folded_dir, length) == 0 &&
              (folded[length] == '/' || folded[length] == '\0')) )
            cp_read_set_add(&kept, &pb->session.reads[i]);
    }
    cp_read_set_free(&pb->session);
    pb->session = kept;
}

void
cp_prevbuild_note_bytes(
    struct CP_PrevBuild* pb,
    const char* name,
    const void* data,
    size_t size)
{
    struct CP_Read read;

    assert(pb);
    assert(name);
    if( !pb->tracking )
        return;
    memset(&read, 0, sizeof(read));
    read.path = (char*)name;
    read.kind = CP_READ_FILE;
    read.found = data != NULL;
    read.size = data ? (int64_t)size : 0;
    read.stamp = data ? fnv64(1469598103934665603ull, data, size) : 0;
    cp_read_set_add(&pb->session, &read);
}

/* A pseudo-read (cp_prevbuild_note_bytes) is checked by its bytes, which only
 * the caller has: the previous unit's entry must equal this build's. */
static int
unit_same(
    const struct CP_Unit* previous,
    const struct CP_ReadSet* now)
{
    for( int i = 0; i < previous->reads.count; i++ )
    {
        const struct CP_Read* read = &previous->reads.reads[i];

        if( read->path[0] == '@' )
        {
            int found = 0;

            for( int k = 0; k < now->count && !found; k++ )
                found = strcmp(now->reads[k].path, read->path) == 0 &&
                        now->reads[k].found == read->found && now->reads[k].size == read->size &&
                        now->reads[k].stamp == read->stamp;
            if( !found )
            {
                printf("torirspack: the session not reused: %s changed\n", read->path);
                return 0;
            }
        }
        else
        {
            const char* moved = read_moved(read);

            if( moved )
            {
                printf("torirspack: the session not reused (every index is packed): %s: %s\n",
                       read->path, moved);
                return 0;
            }
        }
    }
    return 1;
}

int
cp_prevbuild_session_replay(struct CP_PrevBuild* pb)
{
    const struct CP_Unit* units[3];

    assert(pb);
    if( !pb->tracking )
        return 0;
    units[0] = cp_units_find(&pb->previous, CP_UNIT_SESSION, 0, 0);
    units[1] = cp_units_find(&pb->previous, CP_UNIT_INDEX, -3, 0);
    units[2] = cp_units_find(&pb->previous, CP_UNIT_INDEX, -4, 0);
    if( !units[0] || !units[1] || !units[2] )
        return 0;
    for( int k = 0; k < 3; k++ )
    {
        for( int i = 0; i < units[k]->reads.count; i++ )
        {
            const struct CP_Read* read = &units[k]->reads.reads[i];
            const char* moved = read->path[0] == '@' ? NULL : read_moved(read);

            if( moved )
            {
                printf("torirspack: the layout is loaded again: %s: %s\n", read->path, moved);
                return 0;
            }
        }
    }
    for( int k = 0; k < 3; k++ )
    {
        for( int i = 0; i < units[k]->reads.count; i++ )
        {
            if( strcmp(units[k]->reads.reads[i].path, "@state") != 0 )
                cp_read_set_add(&pb->session, &units[k]->reads.reads[i]);
        }
    }
    return 1;
}

void
cp_prevbuild_session_end(struct CP_PrevBuild* pb)
{
    const struct CP_Unit* previous;

    assert(pb);
    if( !pb->tracking )
        return;
    cp_track_close(&pb->session);
    /* The statement files leave the session: a world's first copy of a
     * square changes one line of 5_maps.pack, which said what one group is;
     * the groups (cp_prevbuild_note_line) and the indexes
     * (cp_prevbuild_note_index) are compared by what their lines say. The
     * files themselves are a unit of their own (table -3): the client folder
     * is linked and the gathering reused only when none of them moved. */
    {
        struct CP_ReadSet kept;
        struct CP_Unit* statements = cp_units_get(&pb->current, CP_UNIT_INDEX, -3, 0);
        struct CP_Unit* assets = cp_units_get(&pb->current, CP_UNIT_INDEX, -4, 0);
        const struct CP_Unit* before = cp_units_find(&pb->previous, CP_UNIT_INDEX, -3, 0);
        const struct CP_Unit* assets_before = cp_units_find(&pb->previous, CP_UNIT_INDEX, -4, 0);

        memset(&kept, 0, sizeof(kept));
        for( int i = 0; i < pb->session.count; i++ )
        {
            int32_t index = layout_table_index(pb, pb->session.reads[i].path);

            if( pb->session.reads[i].kind == CP_READ_FILE &&
                statement_file(pb->session.reads[i].path) &&
                asset_statement(pb->session.reads[i].path) )
                cp_read_set_add(&assets->reads, &pb->session.reads[i]);
            else if( (pb->session.reads[i].kind == CP_READ_FILE &&
                      statement_file(pb->session.reads[i].path)) ||
                     index >= 0 )
                cp_read_set_add(&statements->reads, &pb->session.reads[i]);
            else
                cp_read_set_add(&kept, &pb->session.reads[i]);
            /* A name table's read waits for its index (cp_prevbuild_index_begin). */
            if( index >= 0 )
            {
                pb->pending_indexes = realloc(pb->pending_indexes,
                                              ((size_t)pb->pending.count + 1) *
                                                  sizeof(*pb->pending_indexes));
                assert(pb->pending_indexes);
                pb->pending_indexes[pb->pending.count] = index;
                cp_read_set_add(&pb->pending, &pb->session.reads[i]);
            }
        }
        cp_read_set_free(&pb->session);
        pb->session = kept;
        pb->records_same = before && read_set_same_explained(
                                         &before->reads, "the records' statements and names");
        pb->statements_same =
            pb->records_same && assets_before &&
            read_set_same_explained(&assets_before->reads, "the asset indexes' statements");
        /* An asset index's statement file (`<index>_<name>.pack`: a world's
         * first copy of a square adds a line to 5_maps.pack) says what that
         * index's groups are, and nothing of another's: the indexes whose
         * statement file moved, one bit each. */
        pb->asset_statements_moved = 0;
        for( int i = 0; assets_before && pb->records_same && i < assets_before->reads.count; i++ )
        {
            const struct CP_Read* read = &assets_before->reads.reads[i];
            int index = statement_index(read->path);

            if( read->path[0] != '@' && index >= 0 && index < 64 && read_moved(read) )
                pb->asset_statements_moved |= (uint64_t)1 << index;
        }
    }
    pb->line_group = -1;
    previous = cp_units_find(&pb->previous, CP_UNIT_SESSION, 0, 0);
    pb->session_same = previous && unit_same(previous, &pb->session);
    pb->earlier_same = pb->session_same;
    pb->earlier_same_but_configs = pb->session_same;
    unit_take_reads(cp_units_get(&pb->current, CP_UNIT_SESSION, 0, 0), &pb->session);
    cp_read_set_free(&pb->session);
}

void
cp_prevbuild_index_begin(
    struct CP_PrevBuild* pb,
    int32_t table)
{
    const struct CP_Unit* previous;

    assert(pb);
    if( !pb->tracking )
        return;
    previous = cp_units_find(&pb->previous, CP_UNIT_INDEX, table, 0);
    pb->index_table = table;
    pb->index_reused = 0;
    /* An index that read the stand-in cache (the configs the earlier indexes
     * put there: the scripts compile against them) depends on every earlier
     * index; any other only on the session and its own reads. */
    /* An index whose build stated what it asks of the configs in the stand-in
     * (`@stand-env`: the client scripts' compile, which reads the config
     * types' names, the params' types and the dbtables' columns, and no record
     * else) depends on the configs index only through that: a record edit
     * that moves none of it leaves the scripts as they were. */
    /* When only the names moved (Copy to new: a name added) and the previous
     * build noted every group's config-name lookups (`@stand-lookups`), the
     * index is the same but for that: each group is asked again
     * (cp_prevbuild_stand_in_names_moved). */
    pb->stand_in_names_moved = 0;
    {
        char what[64];
        int stand_in = previous && set_has(&previous->reads, CP_READ_FILE, "@stand-in");
        int earlier = pb->earlier_same;

        if( !earlier && stand_in && pb->stand_in_env_set && pb->earlier_same_but_configs )
        {
            int records = 0;
            int names = 0;
            int lookups = set_has(&previous->reads, CP_READ_FILE, "@stand-lookups");

            for( int i = 0; i < previous->reads.count; i++ )
            {
                if( strcmp(previous->reads.reads[i].path, "@stand-env") == 0 )
                    records = previous->reads.reads[i].stamp == pb->stand_in_env;
                if( strcmp(previous->reads.reads[i].path, "@stand-names") == 0 )
                    names = previous->reads.reads[i].stamp == pb->stand_in_names;
            }
            earlier = records && (names || lookups);
            pb->stand_in_names_moved = records && !names && lookups;
        }
        snprintf(what, sizeof(what), "index %d", (int)table);
        pb->index_same = previous && (stand_in ? earlier : pb->session_same) &&
                         read_set_same_explained(&previous->reads, what);
        if( previous && pb->session_same && !earlier && !pb->index_same && stand_in )
            printf("torirspack: index %d not reused: it reads the configs an earlier index that "
                   "moved put in the stand-in cache\n",
                   (int)table);
    }
    g_stand_in_read = 0;
    cp_track_open(&pb->index);
    /* The name tables read for this index, in its unit from now on. */
    for( int i = 0; i < pb->pending.count; i++ )
    {
        if( pb->pending_indexes[i] == table )
            cp_read_set_add(&pb->index, &pb->pending.reads[i]);
    }
}

void
cp_prevbuild_index_end(struct CP_PrevBuild* pb)
{
    struct CP_Unit* unit;
    const struct CP_Unit* previous;

    assert(pb);
    if( !pb->tracking )
        return;
    cp_track_close(&pb->index);
    unit = cp_units_get(&pb->current, CP_UNIT_INDEX, pb->index_table, 0);
    unit_take_reads(unit, &pb->index);
    /* A reused group did not read what its first build read on first use (a
     * name table): the previous index's reads stay this index's. */
    previous = cp_units_find(&pb->previous, CP_UNIT_INDEX, pb->index_table, 0);
    if( pb->index_reused && previous )
        unit_take_reads(cp_units_get(&pb->current, CP_UNIT_INDEX, pb->index_table, 0),
                        &previous->reads);
    cp_read_set_free(&pb->index);
    if( g_stand_in_read || (pb->index_reused && previous &&
                            set_has(&previous->reads, CP_READ_FILE, "@stand-in")) )
    {
        struct CP_Read marker;

        memset(&marker, 0, sizeof(marker));
        marker.path = "@stand-in";
        marker.kind = CP_READ_FILE;
        cp_read_set_add(&unit->reads, &marker);
        if( pb->stand_in_env_set )
        {
            int carried_lookups = previous && set_has(&previous->reads, CP_READ_FILE,
                                                      "@stand-lookups");

            /* Replaces a carried one: this build's environment. */
            for( int i = 0; i < unit->reads.count; i++ )
            {
                if( strcmp(unit->reads.reads[i].path, "@stand-env") == 0 )
                    unit->reads.reads[i].stamp = pb->stand_in_env;
                if( strcmp(unit->reads.reads[i].path, "@stand-names") == 0 )
                    unit->reads.reads[i].stamp = pb->stand_in_names;
            }
            marker.path = "@stand-env";
            marker.stamp = pb->stand_in_env;
            cp_read_set_add(&unit->reads, &marker);
            marker.path = "@stand-names";
            marker.stamp = pb->stand_in_names;
            cp_read_set_add(&unit->reads, &marker);
            /* Every group's lookups are in its unit: the ones built noted them,
             * and the ones taken carried a previous build's that had. */
            if( !(pb->stand_in_lookups && (!pb->index_reused || carried_lookups)) )
            {
                struct CP_ReadSet kept;

                memset(&kept, 0, sizeof(kept));
                for( int i = 0; i < unit->reads.count; i++ )
                {
                    if( strcmp(unit->reads.reads[i].path, "@stand-lookups") != 0 )
                        cp_read_set_add(&kept, &unit->reads.reads[i]);
                }
                cp_read_set_free(&unit->reads);
                unit->reads = kept;
            }
            else
            {
                marker.path = "@stand-lookups";
                marker.stamp = 0;
                cp_read_set_add(&unit->reads, &marker);
            }
        }
    }
    /* What a later index that reads the stand-in may depend on moved. */
    pb->earlier_same = pb->earlier_same && pb->index_same;
    if( !pb->configs_known || pb->index_table != pb->configs_table )
        pb->earlier_same_but_configs = pb->earlier_same_but_configs && pb->index_same;
    pb->stand_in_env_set = 0;
    pb->stand_in_lookups = 0;
    pb->stand_in_names_moved = 0;
}

int
cp_prevbuild_index_reusable(const struct CP_PrevBuild* pb)
{
    assert(pb);
    return pb->tracking && pb->index_same;
}

const struct CP_Unit*
cp_prevbuild_previous_group(
    const struct CP_PrevBuild* pb,
    int32_t group)
{
    assert(pb);
    return cp_units_find(&pb->previous, CP_UNIT_GROUP, pb->index_table, group);
}

const struct CP_Unit*
cp_prevbuild_group_reusable(
    struct CP_PrevBuild* pb,
    int32_t group)
{
    const struct CP_Unit* previous;

    assert(pb);
    if( !pb->tracking || !pb->index_same )
        return NULL;
    previous = cp_units_find(&pb->previous, CP_UNIT_GROUP, pb->index_table, group);
    if( !previous || !cp_read_set_same(&previous->reads) )
        return NULL;
    /* Its statement line: as the previous build recorded it, or every
     * statement file the same when the caller states none. */
    if( pb->line_group == group ? !cp_prevbuild_line_same(previous, pb->line_hash)
                                : !pb->statements_same )
    {
        if( getenv("TORIRSPACK_REUSE_WHY") )
            printf("torirspack: a group not reused: index %d group %d: its statement line "
                   "changed\n",
                   (int)pb->index_table, (int)group);
        return NULL;
    }
    return previous;
}

void
cp_prevbuild_group_reused(
    struct CP_PrevBuild* pb,
    const struct CP_Unit* previous)
{
    struct CP_Unit* unit;

    assert(pb);
    assert(previous);
    unit = cp_units_get(&pb->current, CP_UNIT_GROUP, previous->table, previous->group);
    unit_take_reads(unit, &previous->reads);
    line_record(pb, unit, previous->group);
    if( previous->file_count && previous->file_ids )
    {
        unit->file_ids = malloc((size_t)previous->file_count * sizeof(*unit->file_ids));
        assert(unit->file_ids);
        memcpy(unit->file_ids, previous->file_ids,
               (size_t)previous->file_count * sizeof(*unit->file_ids));
    }
    unit->file_count = previous->file_count;
    pb->index_reused = 1;
    pb->reused++;
}

static int
under_stem(
    const char* path,
    const char* stem)
{
    size_t k = 0;

    while( stem[k] && path[k] && same_char(stem[k], path[k]) )
        k++;
    return !stem[k] && (path[k] == '\0' || path[k] == '.' || path[k] == '/' || path[k] == '\\');
}

void
cp_prevbuild_group_built(
    struct CP_PrevBuild* pb,
    int32_t group,
    const char* stem,
    const struct CP_ReadSet* reads,
    const int* file_ids,
    int file_count)
{
    struct CP_Unit* unit;

    assert(pb);
    assert(stem);
    assert(reads);
    if( !pb->tracking )
        return;
    unit = cp_units_get(&pb->current, CP_UNIT_GROUP, pb->index_table, group);
    for( int i = 0; i < reads->count; i++ )
    {
        if( under_stem(reads->reads[i].path, stem) )
            cp_read_set_add(&unit->reads, &reads->reads[i]);
        else
            cp_read_set_add(&pb->index, &reads->reads[i]);
    }
    free(unit->file_ids);
    unit->file_ids = NULL;
    /* A count with no ids is a codec's "this many files, ids from 0" (font_read
     * states 1 and no list); kept as such, and handed back the same way. */
    if( file_count > 0 && file_ids )
    {
        unit->file_ids = malloc((size_t)file_count * sizeof(*unit->file_ids));
        assert(unit->file_ids);
        memcpy(unit->file_ids, file_ids, (size_t)file_count * sizeof(*unit->file_ids));
    }
    unit->file_count = file_count > 0 ? file_count : 0;
    line_record(pb, unit, group);
    pb->built++;
}

int
cp_prevbuild_unit_same(
    struct CP_PrevBuild* pb,
    int32_t table)
{
    const struct CP_Unit* previous;

    assert(pb);
    assert(table < 0);
    if( !pb->tracking || !pb->session_same || !pb->records_same )
        return 0;
    previous = cp_units_find(&pb->previous, CP_UNIT_INDEX, table, 0);
    if( !previous || !read_set_same_explained(&previous->reads, table == -2
                                                                     ? "the server's gathering"
                                                                     : "a server unit") )
        return 0;
    /* And each of its types' own (the gathering kept type by type: a
     * group per config type id, CP_TYPE_COUNT of them at most). */
    for( int32_t g = 0; g < 256; g++ )
    {
        const struct CP_Unit* u = cp_units_find(&pb->previous, CP_UNIT_GROUP, table, g);

        if( u && !read_set_same_explained(&u->reads, table == -2 ? "the server's gathering"
                                                                   : "a server unit") )
            return 0;
    }
    return 1;
}

void
cp_prevbuild_unit_keep(
    struct CP_PrevBuild* pb,
    int32_t table,
    const struct CP_ReadSet* reads)
{
    assert(pb);
    assert(reads);
    if( !pb->tracking )
        return;
    unit_take_reads(cp_units_get(&pb->current, CP_UNIT_INDEX, table, 0), reads);
}

void
cp_prevbuild_unit_carry(
    struct CP_PrevBuild* pb,
    int32_t table)
{
    const struct CP_Unit* previous;

    assert(pb);
    if( !pb->tracking )
        return;
    previous = cp_units_find(&pb->previous, CP_UNIT_INDEX, table, 0);
    assert(previous);
    unit_take_reads(cp_units_get(&pb->current, CP_UNIT_INDEX, table, 0), &previous->reads);
    for( int32_t g = 0; g < 256; g++ )
    {
        struct CP_Unit* u = (struct CP_Unit*)cp_units_find(&pb->previous, CP_UNIT_GROUP, table, g);
        struct CP_Unit* unit;

        if( !u )
            continue;
        unit = cp_units_get(&pb->current, CP_UNIT_GROUP, table, g);
        /* Asked of nothing more in this build: moved when its paths are its
         * own (cp_prevbuild_carry_table's rule). */
        if( !u->reads.borrowed_paths && unit->reads.count == 0 )
        {
            cp_read_set_free(&unit->reads);
            unit->reads = u->reads;
            memset(&u->reads, 0, sizeof(u->reads));
            continue;
        }
        unit_take_reads(unit, &u->reads);
    }
}

/* A file read's check on a worker (cp_prevbuild_reads_unchanged): what moved,
 * as read_moved says it, or NULL. Shares nothing it changes: the caller holds
 * g_busy, so the racy rule's re-read is no tracked read. */
static const char*
file_read_moved_quiet(const struct CP_Read* read)
{
    int found;
    int64_t size;
    uint64_t stamp;

    file_info_quiet(read->path, &found, &size, &stamp);
    if( !found )
    {
        size = 0;
        stamp = 0;
    }
    if( found != read->found )
        return !found ? "gone" : !read->found ? "new" : "a file now, or a directory";
    if( size != read->size )
        return "size changed";
    if( stamp != read->stamp )
        return "mtime changed";
    if( read->racy && content_hash(read->path) != read->content )
        return "bytes changed under the same size and mtime (racy when read)";
    return NULL;
}

struct reads_check
{
    const struct CP_Read** reads;
    const char** moved;
};

static void
reads_check_one(
    void* user,
    int i)
{
    struct reads_check* check = user;

    check->moved[i] = file_read_moved_quiet(check->reads[i]);
}

int
cp_prevbuild_reads_unchanged(
    const char* units_path,
    char* why,
    size_t why_size)
{
    struct CP_Units units;
    struct reads_check check;
    int total = 0;
    int files = 0;
    int same = 1;
    int const times = getenv("TORIRSPACK_REUSE_WHY") != NULL;
    uint64_t mark = stamp_now();

    assert(units_path);
    assert(why);
    why[0] = '\0';
    memset(&units, 0, sizeof(units));
    if( !cp_units_read(&units, units_path) )
    {
        snprintf(why, why_size, "%s does not read", units_path);
        return 0;
    }
    for( int i = 0; i < units.count; i++ )
        total += units.units[i].reads.count;
    check.reads = malloc(((size_t)total + 1) * sizeof(*check.reads));
    check.moved = malloc(((size_t)total + 1) * sizeof(*check.moved));
    assert(check.reads);
    assert(check.moved);
    if( times )
        printf("torirspack: reads: %d read back in %.3f s\n", total, (double)(stamp_now() - mark) / (RACY_MARGIN / 2));
    mark = stamp_now();
#ifndef _WIN32
    stat_snapshot_take(&units, 1);
#else
    listing_prefetch_reads(&units, 1);
    g_listing_dirs = 1;
#endif
    if( times )
        printf("torirspack: reads: asked of the file system side by side in %.3f s\n",
               (double)(stamp_now() - mark) / (RACY_MARGIN / 2));
    mark = stamp_now();
    /* The folders' listings here, one after another (a listing's signature
     * remembers which folders hold anything, for the life of the process);
     * the files after, side by side. A pseudo-read is an answer of the
     * build's memory, made from what the files say: it moves only when one
     * of them does. */
    for( int i = 0; same && i < units.count; i++ )
    {
        const struct CP_ReadSet* reads = &units.units[i].reads;

        for( int r = 0; same && r < reads->count; r++ )
        {
            const struct CP_Read* read = &reads->reads[r];

            if( read->path[0] == '@' )
                continue;
            if( read->kind != CP_READ_FILE )
            {
                if( !cp_read_same(read) )
                {
                    snprintf(why, why_size, "%s moved", read->path);
                    same = 0;
                }
                continue;
            }
            check.reads[files++] = read;
        }
    }
    if( times )
        printf("torirspack: reads: folders checked in %.3f s\n", (double)(stamp_now() - mark) / (RACY_MARGIN / 2));
    mark = stamp_now();
    if( same && files > 0 )
    {
        g_busy++;
        cp_parallel_for(files, reads_check_one, &check);
        g_busy--;
        for( int i = 0; same && i < files; i++ )
        {
            if( check.moved[i] )
            {
                snprintf(why, why_size, "%s moved", check.reads[i]->path);
                same = 0;
            }
        }
    }
    if( times )
        printf("torirspack: reads: %d file(s) checked in %.3f s\n", files, (double)(stamp_now() - mark) / (RACY_MARGIN / 2));
#ifndef _WIN32
    stat_snapshot_drop();
#else
    g_listing_dirs = 0;
#endif
    free(check.reads);
    free(check.moved);
    cp_units_free(&units);
    return same;
}

int
cp_prevbuild_all_same(struct CP_PrevBuild* pb)
{
    struct reads_check check;
    int total = 0;
    int files = 0;
    int at = 0;
    int same = 1;

    assert(pb);
    if( !pb->tracking || !pb->session_same || !pb->statements_same )
        return 0;
#ifndef _WIN32
    stat_snapshot_take(&pb->previous, 0);
#else
    listing_prefetch_reads(&pb->previous, 0);
    g_listing_dirs = 1;
#endif
    /* The client's units (the server's, table < 0, are not its reads): every
     * file read asked side by side first (one after another it was most of a
     * second of a Windows Submit where only a script moved; 2026-12-14), then
     * the reads in order, so the one said is the first that moved. */
    for( int i = 0; i < pb->previous.count; i++ )
        total += pb->previous.units[i].reads.count;
    check.reads = malloc(((size_t)total + 1) * sizeof(*check.reads));
    check.moved = malloc(((size_t)total + 1) * sizeof(*check.moved));
    assert(check.reads);
    assert(check.moved);
    for( int i = 0; i < pb->previous.count; i++ )
    {
        const struct CP_Unit* u = &pb->previous.units[i];

        if( u->kind == CP_UNIT_SESSION || u->table < 0 )
            continue;
        for( int r = 0; r < u->reads.count; r++ )
        {
            if( u->reads.reads[r].kind == CP_READ_FILE && u->reads.reads[r].path[0] != '@' )
                check.reads[files++] = &u->reads.reads[r];
        }
    }
    g_busy++;
    cp_parallel_for(files, reads_check_one, &check);
    g_busy--;
    for( int i = 0; same && i < pb->previous.count; i++ )
    {
        const struct CP_Unit* u = &pb->previous.units[i];

        if( u->kind == CP_UNIT_SESSION || u->table < 0 )
            continue;
        for( int r = 0; same && r < u->reads.count; r++ )
        {
            const struct CP_Read* read = &u->reads.reads[r];
            const char* moved;

            if( read->kind == CP_READ_FILE && read->path[0] != '@' )
                moved = check.moved[at++];
            else
                moved = read_moved_any(read);
            if( moved )
            {
                printf("torirspack: %s not reused: %s: %s\n", "the client folder (linked whole)",
                       read->path, moved);
                same = 0;
            }
        }
    }
    free(check.reads);
    free(check.moved);
    if( !same )
    {
        /* The build asks each group's reads again, one at a time: from the
         * answers just taken side by side (a loc edit's following build spent
         * 2 s of 8 asking them again; package p7). They are the file system
         * as the build began, as a fresh stat would be a moment later;
         * cp_prevbuild_end drops them. */
#ifdef _WIN32
        g_listing_dirs = 0;
#endif
        return 0;
    }
#ifndef _WIN32
    stat_snapshot_drop();
#else
    g_listing_dirs = 0;
#endif
    return pb->previous.count > 0;
}

void
cp_prevbuild_carry_all(struct CP_PrevBuild* pb)
{
    assert(pb);
    for( int i = 0; i < pb->previous.count; i++ )
    {
        const struct CP_Unit* u = &pb->previous.units[i];
        struct CP_Unit* unit;

        if( u->kind == CP_UNIT_SESSION || u->table < 0 )
            continue; /* this build's own, kept as it goes */
        unit = cp_units_get(&pb->current, u->kind, u->table, u->group);
        unit_take_reads(unit, &u->reads);
        if( u->file_count && u->file_ids && !unit->file_ids )
        {
            unit->file_ids = malloc((size_t)u->file_count * sizeof(*unit->file_ids));
            assert(unit->file_ids);
            memcpy(unit->file_ids, u->file_ids, (size_t)u->file_count * sizeof(*unit->file_ids));
        }
        unit->file_count = u->file_count;
        if( u->kind == CP_UNIT_GROUP )
            pb->reused++;
    }
}

static void
table_touched_make(struct CP_PrevBuild* pb)
{
    memset(g_table_touched, 0, sizeof(g_table_touched));
    for( int i = 0; i < pb->previous.count; i++ )
    {
        const struct CP_Unit* u = &pb->previous.units[i];

        if( u->kind == CP_UNIT_SESSION || u->table < 0 || u->table >= 64 || g_table_touched[u->table] )
            continue;
        if( g_fast_same )
        {
            const struct CP_Read* read = NULL;
            const char* moved = set_fast_moved(&u->reads, &read);
            size_t n = moved ? strlen(read->path) : 0;

            /* A server script: no client index compiles or packs one. */
            if( moved && !(n > 4 && strcmp(read->path + n - 4, ".rs2") == 0) )
            {
                g_table_touched[u->table] = 1;
                printf("torirspack: index %d is written: %s moved\n", (int)u->table, read->path);
            }
            continue;
        }
        for( int r = 0; r < u->reads.count; r++ )
        {
            const struct CP_Read* read = &u->reads.reads[r];

            if( read->path[0] == '@' )
                continue;
            /* A server script: no client index compiles or packs one (the
             * record walk stats it in passing, under a configs root). */
            {
                size_t n = strlen(read->path);

                if( n > 4 && strcmp(read->path + n - 4, ".rs2") == 0 )
                    continue;
            }
            /* The trusted list first; a listed path (or its folder) is then
             * asked of the file system: a folder listing an edited file names
             * the same files as before. */
            if( read_moved(read) )
            {
                g_table_touched[u->table] = 1;
                printf("torirspack: index %d is written: %s moved\n", (int)u->table, read->path);
                break;
            }
        }
    }
    g_table_touched_made = 1;
}

int
cp_prevbuild_table_untouched(
    struct CP_PrevBuild* pb,
    int32_t table)
{
    assert(pb);
    if( !g_trust.on || !pb->tracking || table < 0 || table >= 64 )
        return 0;
    /* What every index hangs on: the session, the records' statements and
     * the name tables, which a listed file may be; and its own statements
     * (another asset index's moving says nothing of it). */
    if( !pb->session_same || !pb->records_same || !(pb->statements_same || pb->asset_statements_moved) ||
        (pb->asset_statements_moved & ((uint64_t)1 << table)) )
        return 0;
    if( !cp_units_find(&pb->previous, CP_UNIT_INDEX, table, 0) )
    {
        printf("torirspack: index %d is written: the previous build kept no record of what it read\n",
               (int)table);
        return 0;
    }
    if( !g_table_touched_made )
        table_touched_make(pb);
    return !g_table_touched[table];
}

int
cp_prevbuild_table_reads_stand_in(
    const struct CP_PrevBuild* pb,
    int32_t table)
{
    const struct CP_Unit* previous;

    assert(pb);
    previous = cp_units_find(&pb->previous, CP_UNIT_INDEX, table, 0);
    return previous && set_has(&previous->reads, CP_READ_FILE, "@stand-in");
}

int
cp_prevbuild_stand_in_stamps(
    const struct CP_PrevBuild* pb,
    int32_t table,
    uint64_t* out_env,
    uint64_t* out_names)
{
    const struct CP_Unit* previous;
    int have = 0;

    assert(pb);
    assert(out_env);
    assert(out_names);
    previous = cp_units_find(&pb->previous, CP_UNIT_INDEX, table, 0);
    for( int i = 0; previous && i < previous->reads.count; i++ )
    {
        if( strcmp(previous->reads.reads[i].path, "@stand-env") == 0 )
        {
            *out_env = previous->reads.reads[i].stamp;
            have |= 1;
        }
        if( strcmp(previous->reads.reads[i].path, "@stand-names") == 0 )
        {
            *out_names = previous->reads.reads[i].stamp;
            have |= 2;
        }
    }
    return have == 3;
}

void
cp_prevbuild_carry_table(
    struct CP_PrevBuild* pb,
    int32_t table)
{
    assert(pb);
    for( int i = 0; i < pb->previous.count; i++ )
    {
        struct CP_Unit* u = &pb->previous.units[i];
        struct CP_Unit* unit;

        if( u->kind == CP_UNIT_SESSION || u->table != table )
            continue;
        unit = cp_units_get(&pb->current, u->kind, u->table, u->group);
        /* A group's unit is asked of nothing more in this build once its
         * index is carried: moved, not copied (an index of 63,000 models is
         * that many units a build), when its paths are its own (not a units
         * file's block). The index's own unit is still asked (whether it
         * read the stand-in): copied. */
        if( u->kind == CP_UNIT_GROUP && !u->reads.borrowed_paths && unit->reads.count == 0 &&
            !unit->file_ids )
        {
            cp_read_set_free(&unit->reads);
            unit->reads = u->reads;
            memset(&u->reads, 0, sizeof(u->reads));
            unit->file_ids = u->file_ids;
            unit->file_count = u->file_count;
            u->file_ids = NULL;
            pb->reused++;
            continue;
        }
        unit_take_reads(unit, &u->reads);
        if( u->file_count && u->file_ids && !unit->file_ids )
        {
            unit->file_ids = malloc((size_t)u->file_count * sizeof(*unit->file_ids));
            assert(unit->file_ids);
            memcpy(unit->file_ids, u->file_ids, (size_t)u->file_count * sizeof(*unit->file_ids));
        }
        unit->file_count = u->file_count;
        if( u->kind == CP_UNIT_GROUP )
            pb->reused++;
    }
}

int
cp_prevbuild_index_common_same(struct CP_PrevBuild* pb)
{
    const struct CP_Unit* previous;

    assert(pb);
    if( !pb->tracking || !pb->session_same || !pb->index_statements_same )
        return 0;
    previous = cp_units_find(&pb->previous, CP_UNIT_INDEX, pb->index_table, 0);
    if( !previous )
        return 0;
    for( int i = 0; i < previous->reads.count; i++ )
    {
        const struct CP_Read* read = &previous->reads.reads[i];
        int kind = read->path[0] == '@' ? 0 : layout_kind(pb, read->path, pb->index_table);
        const char* moved;

        /* A name table (each type's lookups say what of it the type asked),
         * and a listing of a folder of the records (each type's walk says
         * which files of its own it found). */
        if( kind == 1 || (kind == 2 && read->kind == CP_READ_DIR) )
            continue;
        moved = read_moved_any(read);
        if( moved )
        {
            printf("torirspack: index %d's records not reused type by type: %s: %s\n",
                   (int)pb->index_table, read->path, moved);
            return 0;
        }
    }
    return 1;
}

void
cp_prevbuild_index_add(
    struct CP_PrevBuild* pb,
    const struct CP_ReadSet* reads)
{
    assert(pb);
    assert(reads);
    if( !pb->tracking )
        return;
    for( int i = 0; i < reads->count; i++ )
        cp_read_set_add(&pb->index, &reads->reads[i]);
}

void
cp_prevbuild_group_built_own(
    struct CP_PrevBuild* pb,
    int32_t group,
    const struct CP_ReadSet* reads,
    const int* file_ids,
    int file_count)
{
    struct CP_Unit* unit;

    assert(pb);
    assert(reads);
    if( !pb->tracking )
        return;
    unit = cp_units_get(&pb->current, CP_UNIT_GROUP, pb->index_table, group);
    unit_take_reads(unit, reads);
    free(unit->file_ids);
    unit->file_ids = NULL;
    if( file_count > 0 && file_ids )
    {
        unit->file_ids = malloc((size_t)file_count * sizeof(*unit->file_ids));
        assert(unit->file_ids);
        memcpy(unit->file_ids, file_ids, (size_t)file_count * sizeof(*unit->file_ids));
    }
    unit->file_count = file_count > 0 ? file_count : 0;
    line_record(pb, unit, group);
    pb->built++;
}

const struct CP_Unit*
cp_prevbuild_previous_unit(
    const struct CP_PrevBuild* pb,
    int kind,
    int32_t table,
    int32_t group)
{
    assert(pb);
    if( !pb->tracking )
        return NULL;
    return cp_units_find(&pb->previous, kind, table, group);
}

void
cp_prevbuild_unit_put(
    struct CP_PrevBuild* pb,
    int kind,
    int32_t table,
    int32_t group,
    const struct CP_ReadSet* reads)
{
    assert(pb);
    assert(reads);
    if( !pb->tracking )
        return;
    unit_take_reads(cp_units_get(&pb->current, kind, table, group), reads);
}

void
cp_prevbuild_configs_table(
    struct CP_PrevBuild* pb,
    int32_t table)
{
    assert(pb);
    pb->configs_table = table;
    pb->configs_known = 1;
}

void
cp_prevbuild_stand_in_env(
    struct CP_PrevBuild* pb,
    uint64_t env,
    uint64_t names)
{
    assert(pb);
    pb->stand_in_env = env;
    pb->stand_in_names = names;
    pb->stand_in_env_set = 1;
}

void
cp_prevbuild_stand_in_lookups(struct CP_PrevBuild* pb)
{
    assert(pb);
    pb->stand_in_lookups = 1;
}

int
cp_prevbuild_stand_in_names_moved(const struct CP_PrevBuild* pb)
{
    assert(pb);
    return pb->tracking && pb->stand_in_names_moved;
}

int
cp_prevbuild_end(
    struct CP_PrevBuild* pb,
    const char* path)
{
    return cp_prevbuild_end_units(pb, path, NULL, 0);
}

int
cp_prevbuild_end_units(
    struct CP_PrevBuild* pb,
    const char* path,
    struct CP_Units* keep,
    int keep_previous)
{
    int ok = 1;

    assert(pb);
    if( pb->tracking && path )
        ok = cp_units_write(&pb->current, path);
    if( keep )
    {
        struct CP_Units* kept = keep_previous ? &pb->previous : &pb->current;

        cp_units_free(keep);
        if( pb->tracking )
        {
            *keep = *kept;
            memset(kept, 0, sizeof(*kept));
        }
    }
#ifndef _WIN32
    /* Its answers name the previous units' paths. */
    stat_snapshot_drop();
#endif
    cp_units_free(&pb->previous);
    cp_units_free(&pb->current);
    cp_read_set_free(&pb->session);
    cp_read_set_free(&pb->index);
    cp_read_set_free(&pb->pending);
    free(pb->pending_indexes);
    for( int i = 0; i < pb->table_count; i++ )
        free(pb->table_paths[i]);
    free(pb->table_paths);
    free(pb->table_indexes);
    free(pb->table_prefix);
    return ok;
}

/* ------------------------------------------------------------------------ */
/* The compile-time hooks (cp_track_hook.h)                                  */
/* ------------------------------------------------------------------------ */

FILE*
cp_hook_fopen(
    const char* path,
    const char* mode)
{
    if( mode && mode[0] == 'r' && !strchr(mode, '+') )
        cp_track_note(CP_READ_FILE, path);
    else
        cp_track_check_write(path);
    return fopen(path, mode);
}

DIR*
cp_hook_opendir(const char* path)
{
    cp_track_note(CP_READ_DIR, path);
    return opendir(path);
}

int
cp_hook_stat(
    const char* path,
    struct stat* info)
{
    cp_track_note(CP_READ_FILE, path);
    return stat(path, info);
}

/*
 * The changed set (torirs_maped_watch_set.h): a sorted, unique list of
 * content-relative paths and whether the next build owes the catch-up.
 */
#include "mem/torirs_mem.h"
#include "torirs_maped_watch_set.h"

#include "torirs_maped_dirlist.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A path the last build took, as it was then. */
struct SetEcho
{
    char* path;
    int64_t size;
    int64_t mtime_ns;
};

struct ToriRSMapEdChangeSet
{
    char** paths;
    int count;
    int cap;
    int catch_up;
    /** The content tree (echo filtering), or "" for none. */
    char root[1024];
    struct SetEcho* echo;
    int echo_count;
};

static void
set_echo_free(struct ToriRSMapEdChangeSet* set)
{
    for( int i = 0; i < set->echo_count; i++ )
        ToriMem_Free(ToriMem_Editor(), set->echo[i].path);
    ToriMem_Free(ToriMem_Editor(), set->echo);
    set->echo = NULL;
    set->echo_count = 0;
}

/** Whether `rel` is a path the last build took and its file is as it was
 *  then: a watcher's late echo of a write the build already read. */
static int
set_is_echo(
    const struct ToriRSMapEdChangeSet* set,
    const char* rel)
{
    char full[2200];
    int64_t size;
    int64_t mtime;
    int is_dir = 0;

    if( !set->root[0] )
        return 0;
    for( int i = 0; i < set->echo_count; i++ )
    {
        if( strcmp(set->echo[i].path, rel) != 0 )
            continue;
        snprintf(full, sizeof(full), "%s/%s", set->root, rel);
        if( !TRDir_Stat(full, &size, &mtime, &is_dir) )
            return set->echo[i].size < 0;
        return size == set->echo[i].size && mtime == set->echo[i].mtime_ns;
    }
    return 0;
}

static char*
set_strdup(const char* text)
{
    size_t const n = strlen(text);
    char* copy = ToriMem_Alloc(ToriMem_Editor(), n + 1);
    assert(copy);
    memcpy(copy, text, n + 1);
    return copy;
}

/** The index of `rel`, or -(insertion point) - 1. */
static int
set_find(
    const struct ToriRSMapEdChangeSet* set,
    const char* rel)
{
    int lo = 0;
    int hi = set->count - 1;
    while( lo <= hi )
    {
        int const mid = lo + (hi - lo) / 2;
        int const c = strcmp(set->paths[mid], rel);
        if( c == 0 )
            return mid;
        if( c < 0 )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -lo - 1;
}

/** Whether `rel` is a content path: relative, '/'-separated, no part that
 *  starts with '.' (a VCS folder, an editor's temporary file). */
static int
set_path_kept(const char* rel)
{
    if( !rel[0] || rel[0] == '/' )
        return 0;
    for( const char* p = rel; *p; p++ )
    {
        if( (p == rel || p[-1] == '/') && *p == '.' )
            return 0;
        if( *p == '\\' || (*p == '/' && p[1] == '\0') )
            return 0;
    }
    {
        size_t const n = strlen(rel);
        if( n > 4 && strcmp(rel + n - 4, ".tmp") == 0 )
            return 0;
    }
    return 1;
}

struct ToriRSMapEdChangeSet*
ToriRSMapEdChangeSet_New(const char* content_root)
{
    struct ToriRSMapEdChangeSet* set = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*set));
    assert(set);
    set->catch_up = 1;
    if( content_root )
    {
        assert(strlen(content_root) < sizeof(set->root));
        snprintf(set->root, sizeof(set->root), "%s", content_root);
    }
    return set;
}

void
ToriRSMapEdChangeSet_Free(struct ToriRSMapEdChangeSet* set)
{
    if( !set )
        return;
    for( int i = 0; i < set->count; i++ )
        ToriMem_Free(ToriMem_Editor(), set->paths[i]);
    ToriMem_Free(ToriMem_Editor(), set->paths);
    set_echo_free(set);
    ToriMem_Free(ToriMem_Editor(), set);
}

/** Whether `rel` is a folder of the tree: NTFS reports a folder "modified"
 *  when a file in it is written; its files are named by their own events. */
static int
set_is_folder(
    const struct ToriRSMapEdChangeSet* set,
    const char* rel)
{
    char full[2200];
    int64_t size;
    int64_t mtime;
    int is_dir = 0;

    if( !set->root[0] )
        return 0;
    snprintf(full, sizeof(full), "%s/%s", set->root, rel);
    return TRDir_Stat(full, &size, &mtime, &is_dir) && is_dir;
}

/* Add `rel` (sorted, once), whatever the echo table says. */
static void
set_add(
    struct ToriRSMapEdChangeSet* set,
    const char* rel)
{
    int at = set_find(set, rel);
    if( at >= 0 )
        return;
    at = -at - 1;
    if( set->count == set->cap )
    {
        int const cap = set->cap ? set->cap * 2 : 64;
        set->paths = ToriMem_Realloc(ToriMem_Editor(), set->paths, (size_t)cap * sizeof(*set->paths));
        assert(set->paths);
        set->cap = cap;
    }
    memmove(&set->paths[at + 1], &set->paths[at], (size_t)(set->count - at) * sizeof(*set->paths));
    set->paths[at] = set_strdup(rel);
    set->count++;
}

void
ToriRSMapEdChangeSet_Note(
    struct ToriRSMapEdChangeSet* set,
    const char* rel)
{
    assert(set);
    assert(rel);
    if( !set_path_kept(rel) || set_is_echo(set, rel) || set_is_folder(set, rel) )
        return;
    set_add(set, rel);
}

void
ToriRSMapEdChangeSet_Lost(struct ToriRSMapEdChangeSet* set)
{
    assert(set);
    set->catch_up = 1;
}

int
ToriRSMapEdChangeSet_Count(const struct ToriRSMapEdChangeSet* set)
{
    assert(set);
    return set->count;
}

int
ToriRSMapEdChangeSet_CatchUpOwed(const struct ToriRSMapEdChangeSet* set)
{
    assert(set);
    return set->catch_up;
}

const char*
ToriRSMapEdChangeSet_Path(
    const struct ToriRSMapEdChangeSet* set,
    int i)
{
    assert(set);
    assert(i >= 0);
    assert(i < set->count);
    return set->paths[i];
}

void
ToriRSMapEdChangeSet_Take(
    struct ToriRSMapEdChangeSet* set,
    struct ToriRSMapEdChangeList* out)
{
    assert(set);
    assert(out);
    /* What the build reads now: a later event for the same unchanged file
     * is its echo (set_is_echo). */
    set_echo_free(set);
    if( set->root[0] && set->count > 0 )
    {
        set->echo = ToriMem_Calloc(ToriMem_Editor(), (size_t)set->count, sizeof(*set->echo));
        assert(set->echo);
        for( int i = 0; i < set->count; i++ )
        {
            char full[2200];
            int is_dir = 0;
            struct SetEcho* e = &set->echo[set->echo_count++];
            e->path = ToriMem_Alloc(ToriMem_Editor(), strlen(set->paths[i]) + 1);
            assert(e->path);
            strcpy(e->path, set->paths[i]);
            snprintf(full, sizeof(full), "%s/%s", set->root, set->paths[i]);
            if( !TRDir_Stat(full, &e->size, &e->mtime_ns, &is_dir) )
            {
                e->size = -1;
                e->mtime_ns = -1;
            }
        }
    }
    out->paths = set->paths;
    out->count = set->count;
    out->catch_up = set->catch_up;
    set->paths = NULL;
    set->count = 0;
    set->cap = 0;
    set->catch_up = 0;
}

void
ToriRSMapEdChangeList_Free(struct ToriRSMapEdChangeList* list)
{
    if( !list )
        return;
    for( int i = 0; i < list->count; i++ )
        ToriMem_Free(ToriMem_Editor(), list->paths[i]);
    ToriMem_Free(ToriMem_Editor(), list->paths);
    memset(list, 0, sizeof(*list));
}

void
ToriRSMapEdChangeSet_Commit(
    struct ToriRSMapEdChangeSet* set,
    struct ToriRSMapEdChangeList* list)
{
    assert(set);
    assert(list);
    (void)set;
    ToriRSMapEdChangeList_Free(list);
}

void
ToriRSMapEdChangeSet_Return(
    struct ToriRSMapEdChangeSet* set,
    struct ToriRSMapEdChangeList* list)
{
    assert(set);
    assert(list);
    /* Owed as taken: the echo table describes these very files. */
    for( int i = 0; i < list->count; i++ )
        set_add(set, list->paths[i]);
    if( list->catch_up )
        set->catch_up = 1;
    ToriRSMapEdChangeList_Free(list);
}

void
ToriRSMapEdChangeSet_Owe(
    struct ToriRSMapEdChangeSet* set,
    const char* rel)
{
    assert(set);
    assert(rel);
    if( set_path_kept(rel) )
        set_add(set, rel);
}

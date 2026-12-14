/*
 * The changed set (torirs_maped_watch_set.h): a sorted, unique list of
 * content-relative paths and whether the next build owes the catch-up.
 */
#include "torirs_maped_watch_set.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

struct ToriRSMapEdChangeSet
{
    char** paths;
    int count;
    int cap;
    int catch_up;
};

static char*
set_strdup(const char* text)
{
    size_t const n = strlen(text);
    char* copy = malloc(n + 1);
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
    return 1;
}

struct ToriRSMapEdChangeSet*
ToriRSMapEdChangeSet_New(void)
{
    struct ToriRSMapEdChangeSet* set = calloc(1, sizeof(*set));
    assert(set);
    set->catch_up = 1;
    return set;
}

void
ToriRSMapEdChangeSet_Free(struct ToriRSMapEdChangeSet* set)
{
    if( !set )
        return;
    for( int i = 0; i < set->count; i++ )
        free(set->paths[i]);
    free(set->paths);
    free(set);
}

void
ToriRSMapEdChangeSet_Note(
    struct ToriRSMapEdChangeSet* set,
    const char* rel)
{
    int at;
    assert(set);
    assert(rel);
    if( !set_path_kept(rel) )
        return;
    at = set_find(set, rel);
    if( at >= 0 )
        return;
    at = -at - 1;
    if( set->count == set->cap )
    {
        int const cap = set->cap ? set->cap * 2 : 64;
        set->paths = realloc(set->paths, (size_t)cap * sizeof(*set->paths));
        assert(set->paths);
        set->cap = cap;
    }
    memmove(&set->paths[at + 1], &set->paths[at], (size_t)(set->count - at) * sizeof(*set->paths));
    set->paths[at] = set_strdup(rel);
    set->count++;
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
        free(list->paths[i]);
    free(list->paths);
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
    for( int i = 0; i < list->count; i++ )
        ToriRSMapEdChangeSet_Note(set, list->paths[i]);
    if( list->catch_up )
        set->catch_up = 1;
    ToriRSMapEdChangeList_Free(list);
}

void
ToriRSMapEdChangeSet_Owe(
    struct ToriRSMapEdChangeSet* set,
    const char* rel)
{
    ToriRSMapEdChangeSet_Note(set, rel);
}

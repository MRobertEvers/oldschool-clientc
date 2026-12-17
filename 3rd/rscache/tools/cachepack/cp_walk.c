#include "cp_walk.h"

#include "cachepack.h"
#include "rscache_packsources.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int
push(struct CP_Walk* walk, const char* path)
{
    struct CP_WalkFile* slot;
    const char* base;
    const char* dot;

    if( walk->count == walk->capacity )
    {
        int next = walk->capacity ? walk->capacity * 2 : 64;
        struct CP_WalkFile* grown =
            (struct CP_WalkFile*)realloc(walk->files, (size_t)next * sizeof(*grown));

        if( !grown )
            return 0;
        walk->files = grown;
        walk->capacity = next;
    }
    slot = &walk->files[walk->count++];
    memset(slot, 0, sizeof(*slot));
    snprintf(slot->path, sizeof(slot->path), "%s", path);

    /*
     * The extension is what follows the *final* dot of the basename. Searching the
     * whole path would let a directory called `worldmap/areas` donate an extension
     * to a file that has none.
     */
    base = strrchr(path, '/');
    base = base ? base + 1 : path;
    dot = strrchr(base, '.');
    if( dot && dot[1] )
        snprintf(slot->ext, sizeof(slot->ext), "%s", dot + 1);
    return 1;
}

/* Every file `list` names, in the list's order. */
static int
listed_push(
    struct CP_Walk* walk,
    const char* srcdir,
    const char* list,
    const char* const* tails,
    int tail_count,
    int only_kind,
    char* why,
    size_t why_size)
{
    struct RSCache_PackSources listed;

    if( !RSCache_PackSourcesRead(list, tails, tail_count, &listed, why, why_size) )
        return 0;
    for( int i = 0; i < listed.count; i++ )
    {
        char path[CP_WALK_PATH];

        if( only_kind >= 0 && listed.kinds[i] != only_kind )
            continue;
        snprintf(path, sizeof(path), "%s/%s", srcdir, listed.paths[i]);
        if( !push(walk, path) )
            assert(0 && "the walk's list does not grow");
    }
    RSCache_PackSourcesFree(&listed);
    return 1;
}

int
cp_walk_listed(
    struct CP_Walk* walk,
    const char* srcdir,
    const char* listdir,
    char* why,
    size_t why_size)
{
    char list[CP_WALK_PATH];

    assert(walk);
    assert(srcdir);
    assert(listdir);
    assert(why);
    memset(walk, 0, sizeof(*walk));
    for( int t = 0; t < CP_TYPE_COUNT; t++ )
    {
        char tail[64];
        const char* const tails[1] = { tail };

        snprintf(list, sizeof(list), "%s/%s.packsources", listdir, cp_type((enum CP_TypeId)t)->name);
        snprintf(tail, sizeof(tail), ".%s", cp_type((enum CP_TypeId)t)->name);
        if( !listed_push(walk, srcdir, list, tails, 1, -1, why, why_size) )
            return 0;
    }
    /* The `^constants` records state: the world's constant files. */
    {
        static const char* const tails[2] = { ".rs2", ".constant" };

        snprintf(list, sizeof(list), "%s/script.packsources", listdir);
        if( !listed_push(walk, srcdir, list, tails, 2, 1, why, why_size) )
            return 0;
    }
    return 1;
}

static void (*g_observer)(void* user, const char* ext, const char* const* paths, int count);
static void* g_observer_user;

int
cp_walk_find(
    const struct CP_Walk* walk,
    const char* ext,
    const char** out_paths,
    int out_capacity)
{
    int matched = 0;

    for( int i = 0; i < walk->count; i++ )
    {
        const struct CP_WalkFile* file = &walk->files[i];

        if( strcmp(file->ext, ext) != 0 )
            continue;
        /* A file past the caller's room would be every record in it gone. */
        assert(matched < out_capacity);
        out_paths[matched++] = file->path;
    }
    if( g_observer )
        g_observer(g_observer_user, ext, out_paths, matched);
    return matched;
}

void
cp_walk_observe(
    void (*observer)(void* user, const char* ext, const char* const* paths, int count),
    void* user)
{
    g_observer = observer;
    g_observer_user = user;
}

void
cp_walk_free(struct CP_Walk* walk)
{
    free(walk->files);
    memset(walk, 0, sizeof(*walk));
}

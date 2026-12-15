#include "cp_walk.h"

#include "cachepack.h"
#include "rscache_packsources.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int
push(struct CP_Walk* walk, const char* path, int revision, int copy_tail)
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
    slot->revision = revision;
    slot->copy_tail = copy_tail;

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

static int
listed_push(
    struct CP_Walk* walk,
    const char* srcdir,
    const char* rank0_root,
    const char* list,
    const char* tail,
    char* why,
    size_t why_size)
{
    const char* const tails[1] = { tail };
    struct RSCache_PackSources listed;
    size_t root_length = strlen(rank0_root);
    const char* rev = strrchr(rank0_root, '/');
    char export_path[CP_WALK_PATH];
    char revision_root[CP_WALK_PATH];
    size_t revision_length;
    int organized = 1;

    if( !RSCache_PackSourcesRead(list, tails, 1, &listed, why, why_size) )
        return 0;
    /* Organized (docs/PACK_REVCONFIG.md, "Organized records"): the list names
     * no export (`<rank0_root>/all.<type>`), so the revision's records are
     * whole in its own folder, server/scripts/<rev>/, and in the copies a
     * world makes of its files (server/scripts/<world>/replaces/<path>). */
    snprintf(export_path, sizeof(export_path), "%s/all%s", rank0_root, tail);
    snprintf(revision_root, sizeof(revision_root), "server/scripts/%s/", rev ? rev + 1 : rank0_root);
    revision_length = strlen(revision_root);
    snprintf(walk->revision_root, sizeof(walk->revision_root), "%s/%s", srcdir, revision_root);
    for( int i = 0; i < listed.count && organized; i++ )
        organized = strcmp(listed.paths[i], export_path) != 0;
    if( organized )
    {
        int type = cp_type_by_name(tail + 1);

        assert(type >= 0);
        walk->organized_mask |= 1u << type;
    }
    for( int i = 0; i < listed.count; i++ )
    {
        char path[CP_WALK_PATH];
        const char* rel = listed.paths[i];
        int revision = strncmp(rel, rank0_root, root_length) == 0 && rel[root_length] == '/';
        int copy_tail = 0;

        if( organized && strncmp(rel, revision_root, revision_length) == 0 )
            revision = 1;
        /* THE ONE PATH RULE LEFT, AND TEMPORARY. A world's file under
         * server/scripts/<world>/replaces/ is taken as the revision's (its
         * records reach the world's client the way the revision's do). The
         * owner has ruled any such rule out ("The pack file specifies the
         * file. There's no overriding or replacing"): a record's client
         * membership and encoding must come from what its block states and
         * the id tables, never from its file's folder. The membership and
         * encoding rewrite (package PK12) removes it; until then a world's
         * file at another path loses its records from the world's client
         * (tools/test_world_copies.sh, the expected failure). */
        if( organized && strncmp(rel, "server/scripts/", 15) == 0 )
        {
            const char* world_end = strchr(rel + 15, '/');

            if( world_end && strncmp(world_end, "/replaces/", 10) == 0 )
            {
                revision = 1;
                copy_tail = (int)strlen(srcdir) + 1 + (int)(world_end + 10 - rel);
            }
        }
        snprintf(path, sizeof(path), "%s/%s", srcdir, rel);
        if( !push(walk, path, revision, copy_tail) )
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
    const char* rank0_root,
    char* why,
    size_t why_size)
{
    char list[CP_WALK_PATH];

    assert(walk);
    assert(srcdir);
    assert(listdir);
    assert(rank0_root);
    assert(why);
    memset(walk, 0, sizeof(*walk));
    for( int t = 0; t < CP_TYPE_COUNT; t++ )
    {
        const struct CP_Type* type = cp_type((enum CP_TypeId)t);
        char tail[64];

        snprintf(list, sizeof(list), "%s/%s.packsources", listdir, type->name);
        snprintf(tail, sizeof(tail), ".%s", type->name);
        if( !listed_push(walk, srcdir, rank0_root, list, tail, why, why_size) )
            return 0;
    }
    /* The `^constants` records state: the world's constant files. */
    {
        static const char* const tails[2] = { ".rs2", ".constant" };
        struct RSCache_PackSources listed;

        snprintf(list, sizeof(list), "%s/script.packsources", listdir);
        if( !RSCache_PackSourcesRead(list, tails, 2, &listed, why, why_size) )
            return 0;
        for( int i = 0; i < listed.count; i++ )
        {
            char path[CP_WALK_PATH];

            if( listed.kinds[i] != 1 )
                continue;
            snprintf(path, sizeof(path), "%s/%s", srcdir, listed.paths[i]);
            if( !push(walk, path, 0, 0) )
                assert(0 && "the walk's list does not grow");
        }
        RSCache_PackSourcesFree(&listed);
    }
    return 1;
}

static const struct CP_Walk* g_compare_walk;
static void (*g_observer)(void* user, const char* ext, const char* const* paths, int count);
static void* g_observer_user;

/* A file's place in the order: a world's file under replaces/ sorts as the
 * revision's file of the same path (server/scripts/<rev>/<path>), so naming it
 * in place of that one leaves every record where it was (the path rule above,
 * temporary). */
static void
sort_path(const struct CP_Walk* walk, const struct CP_WalkFile* file, char* out, size_t out_size)
{
    if( file->copy_tail )
        snprintf(out, out_size, "%s%s", walk->revision_root, file->path + file->copy_tail);
    else
        snprintf(out, out_size, "%s", file->path);
}

static int
compare(const void* a, const void* b)
{
    const struct CP_WalkFile* x = &g_compare_walk->files[*(const int*)a];
    const struct CP_WalkFile* y = &g_compare_walk->files[*(const int*)b];
    char xp[CP_WALK_PATH * 2];
    char yp[CP_WALK_PATH * 2];
    int order;

    if( x->revision != y->revision )
        return y->revision - x->revision;
    sort_path(g_compare_walk, x, xp, sizeof(xp));
    sort_path(g_compare_walk, y, yp, sizeof(yp));
    order = strcmp(xp, yp);
    return order ? order : strcmp(x->path, y->path);
}

int
cp_walk_find(
    const struct CP_Walk* walk,
    const char* ext,
    const char** out_paths,
    int out_capacity)
{
    /* The order is a cache over a walk that never changes after cp_walk_tree,
     * so building it is not a change a caller can see; hence the cast. */
    struct CP_Walk* cache = (struct CP_Walk*)walk;
    int matched = 0;

    if( walk->count <= 0 )
        return 0;
    /*
     * The revision's files first, then path: the order records are met in. Sorted once per walk
     * now; it was sorted per call, over a copy of every entry, and each match
     * then searched the whole walk for its own path again — a few seconds per
     * server pack once server/scripts held 54,000 files.
     */
    if( !walk->ordered )
    {
        cache->order = (int*)malloc((size_t)walk->count * sizeof(int));
        if( !cache->order )
            return 0;
        for( int i = 0; i < walk->count; i++ )
            cache->order[i] = i;
        g_compare_walk = walk;
        qsort(cache->order, (size_t)walk->count, sizeof(int), compare);
        g_compare_walk = NULL;
        cache->ordered = 1;
    }
    for( int i = 0; i < walk->count; i++ )
    {
        const struct CP_WalkFile* file = &walk->files[walk->order[i]];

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

int
cp_walk_revision(
    const struct CP_Walk* walk,
    const char* path)
{
    ptrdiff_t at;

    assert(walk);
    assert(path);
    assert(walk->count > 0);
    /* `path` is a CP_WalkFile's own `path` (cp_walk_find answers those):
     * its index is where it sits in `files`. */
    at = ((const char*)path - (const char*)walk->files) / (ptrdiff_t)sizeof(walk->files[0]);
    assert(at >= 0);
    assert(at < walk->count);
    assert(walk->files[at].path == path);
    return walk->files[at].revision;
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
    free(walk->order);
    memset(walk, 0, sizeof(*walk));
}

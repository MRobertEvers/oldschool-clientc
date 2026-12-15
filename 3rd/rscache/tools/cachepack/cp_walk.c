#include "cp_walk.h"

#include "cachepack.h"
#include "rscache_dirkind.h"
#include "rscache_packsources.h"
#include "rscache_serverpack.h"

#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int
push(struct CP_Walk* walk, const char* path, int rank)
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
    slot->rank = rank;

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

static void
walk_dir(
    struct CP_Walk* walk,
    struct RSCache_EntryKinds* kinds,
    const char* dir,
    int rank)
{
    DIR* handle = opendir(dir);
    struct dirent* entry;

    if( !handle )
        return;
    while( (entry = readdir(handle)) != NULL )
    {
        char path[CP_WALK_PATH];
        int is_dir = -1;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        /* The listing's own type (d_type, or MinGW's find data): a stat()
         * per entry is what made the walk pay for every selftest screenshot
         * under server/scripts. */
        is_dir = RSCache_DirEntryKind(handle, entry);
        /* A symlink (an editor lane's mirror is one per file) is typed
         * through `kinds`, which the server pack's input walk shares. */
        if( is_dir < 0 )
        {
            is_dir = RSCache_EntryKindsIsDir(kinds, path);
            if( is_dir < 0 )
                continue;
        }
        if( is_dir )
        {
            /* A revision's own folder (`configs/osrs1/`, holding `.revision`)
             * is that revision's records, not this tree's: a walk does not
             * enter it. Its pack revconfig names it as a root instead. */
            char marker[CP_WALK_PATH + 16];
            struct stat st;

            snprintf(marker, sizeof(marker), "%s/.revision", path);
            if( stat(marker, &st) == 0 )
                continue;
            walk_dir(walk, kinds, path, rank);
        }
        else
            push(walk, path, rank);
    }
    closedir(handle);
}

int
cp_walk_tree(
    struct CP_Walk* walk,
    struct RSCache_EntryKinds* kinds,
    const char* srcdir,
    const char* const* roots,
    const int* ranks,
    int root_count)
{
    assert(kinds);
    memset(walk, 0, sizeof(*walk));
    for( int i = 0; i < root_count && i < CP_WALK_MAX_ROOTS; i++ )
    {
        char dir[CP_WALK_PATH];

        snprintf(dir, sizeof(dir), "%s/%s", srcdir, roots[i]);
        /* A missing root is not an error: a tree with no `server/` is a normal
         * tree, and so is one exported without configs. */
        walk_dir(walk, kinds, dir, ranks[i]);
    }
    return walk->count;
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
     * whole in its own folder, server/scripts/<rev>/, which then sorts first,
     * as the export did. */
    snprintf(export_path, sizeof(export_path), "%s/all%s", rank0_root, tail);
    snprintf(revision_root, sizeof(revision_root), "server/scripts/%s/", rev ? rev + 1 : rank0_root);
    revision_length = strlen(revision_root);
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
        int rank = strncmp(rel, rank0_root, root_length) == 0 && rel[root_length] == '/' ? 0 : 1;

        if( organized && strncmp(rel, revision_root, revision_length) == 0 )
            rank = 0;
        snprintf(path, sizeof(path), "%s/%s", srcdir, rel);
        if( !push(walk, path, rank) )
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
            if( !push(walk, path, 1) )
                assert(0 && "the walk's list does not grow");
        }
        RSCache_PackSourcesFree(&listed);
    }
    return 1;
}

static const struct CP_Walk* g_compare_walk;
static void (*g_observer)(void* user, const char* ext, const char* const* paths, int count);
static void* g_observer_user;

static int
compare(const void* a, const void* b)
{
    const struct CP_WalkFile* x = &g_compare_walk->files[*(const int*)a];
    const struct CP_WalkFile* y = &g_compare_walk->files[*(const int*)b];

    if( x->rank != y->rank )
        return x->rank - y->rank;
    return strcmp(x->path, y->path);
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
     * Rank first, then path: the order a merge depends on. Sorted once per walk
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

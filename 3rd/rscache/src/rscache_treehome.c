#include "rscache_treehome.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* A world or revision: one folder name. */
static void
treehome_assert_folder_name(const char* world)
{
    assert(world);
    assert(world[0] != '\0');
    assert(strchr(world, '/') == NULL);
}

/* A file name below a folder: may name subfolders, never absolute. */
static void
treehome_assert_name(const char* name)
{
    assert(name);
    assert(name[0] != '\0');
    assert(name[0] != '/');
}

static const char*
treehome_print(
    char* out,
    size_t cap,
    int written)
{
    assert(written >= 0);
    assert((size_t)written < cap);
    return out;
}

const char*
RSCache_TreeFolder(
    const char* feature,
    const char* world,
    char* out,
    size_t cap)
{
    assert(feature);
    assert(feature[0] != '\0');
    assert(feature[0] != '/');
    assert(feature[strlen(feature) - 1] != '/');
    treehome_assert_folder_name(world);
    assert(out);
    assert(cap > 0);
    return treehome_print(out, cap, snprintf(out, cap, "%s/%s/%s", RSCACHE_TREE_SCRIPTS, feature, world));
}

const char*
RSCache_TreeHome(
    const char* feature,
    const char* world,
    const char* name,
    char* out,
    size_t cap)
{
    char folder[1024];
    treehome_assert_name(name);
    RSCache_TreeFolder(feature, world, folder, sizeof(folder));
    assert(out);
    assert(cap > 0);
    return treehome_print(out, cap, snprintf(out, cap, "%s/%s", folder, name));
}

static void
treehome_copy(
    char* out,
    size_t cap,
    const char* from,
    size_t len)
{
    assert(out);
    assert(len < cap);
    memcpy(out, from, len);
    out[len] = '\0';
}

bool
RSCache_TreeSplit(
    const char* path,
    const char* const* worlds,
    int world_count,
    char* feature,
    size_t feature_cap,
    char* world,
    size_t world_cap,
    char* name,
    size_t name_cap)
{
    assert(path);
    assert(world_count >= 0);
    if( world_count > 0 )
        assert(worlds);
    assert(feature);
    assert(world);
    assert(name);

    /* parts[0] must be "scripts" and parts[1] must not be "_unpack". */
    size_t root_len = strlen(RSCACHE_TREE_SCRIPTS);
    if( strncmp(path, RSCACHE_TREE_SCRIPTS, root_len) != 0 || path[root_len] != '/' )
        return false;
    const char* rest = path + root_len + 1; /* parts[1:] */
    size_t unpack_len = strlen(RSCACHE_TREE_UNPACK);
    if( strncmp(rest, RSCACHE_TREE_UNPACK, unpack_len) == 0 &&
        (rest[unpack_len] == '/' || rest[unpack_len] == '\0') )
        return false;

    /* Skip parts[1] (the feature has at least one folder), then try each part
     * that is followed by another as the world. */
    const char* seg = strchr(rest, '/');
    if( !seg )
        return false;
    seg++;
    for( ;; )
    {
        const char* slash = strchr(seg, '/');
        if( !slash )
            return false; /* the last part is the file, never the world */
        size_t seg_len = (size_t)(slash - seg);
        for( int w = 0; w < world_count; w++ )
        {
            assert(worlds[w]);
            if( strlen(worlds[w]) == seg_len && memcmp(worlds[w], seg, seg_len) == 0 )
            {
                treehome_copy(feature, feature_cap, rest, (size_t)(seg - 1 - rest));
                treehome_copy(world, world_cap, seg, seg_len);
                treehome_copy(name, name_cap, slash + 1, strlen(slash + 1));
                return true;
            }
        }
        seg = slash + 1;
    }
}

const char*
RSCache_TreeUnpackDir(
    const char* rev,
    char* out,
    size_t cap)
{
    treehome_assert_folder_name(rev);
    assert(out);
    assert(cap > 0);
    return treehome_print(
        out, cap, snprintf(out, cap, "%s/%s/%s", RSCACHE_TREE_SCRIPTS, RSCACHE_TREE_UNPACK, rev));
}

const char*
RSCache_TreeClientscript(
    const char* world,
    const char* name,
    char* out,
    size_t cap)
{
    treehome_assert_folder_name(world);
    treehome_assert_name(name);
    assert(out);
    assert(cap > 0);
    return treehome_print(out, cap, snprintf(out, cap, "%s/%s/%s", RSCACHE_TREE_CLIENTSCRIPTS, world, name));
}

const char*
RSCache_TreeBuildScripts(
    const char* world,
    char* out,
    size_t cap)
{
    treehome_assert_folder_name(world);
    assert(out);
    assert(cap > 0);
    return treehome_print(out, cap, snprintf(out, cap, "%s/%s", RSCACHE_TREE_BUILD_SCRIPTS, world));
}

const char*
RSCache_TreeEvidence(
    const char* world,
    char* out,
    size_t cap)
{
    treehome_assert_folder_name(world);
    assert(out);
    assert(cap > 0);
    return treehome_print(out, cap, snprintf(out, cap, "%s/%s", RSCACHE_TREE_EVIDENCE, world));
}

const char*
RSCache_TreeServerPack(void)
{
    return RSCACHE_TREE_BUILD_SERVERPACK;
}

bool
RSCache_TreeIsDump(const char* path)
{
    assert(path);
    char prefix[64];
    int n = snprintf(prefix, sizeof(prefix), "%s/%s/", RSCACHE_TREE_SCRIPTS, RSCACHE_TREE_UNPACK);
    assert(n > 0);
    assert((size_t)n < sizeof(prefix));
    if( strncmp(path, prefix, (size_t)n) != 0 )
        return false;
    const char* rev = path + n;
    const char* slash = strchr(rev, '/');
    return slash != NULL && slash != rev;
}

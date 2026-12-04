#include "decor_buildmap.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static inline int
buildmap_idx(
    struct DecorBuildMap* build_map,
    int x,
    int z,
    int level)
{
    assert(x >= 0);
    assert(x < build_map->size_x);
    assert(z >= 0);
    assert(z < build_map->size_z);
    assert(level >= 0);
    assert(level < build_map->levels);
    return x + z * build_map->size_x + level * build_map->size_x * build_map->size_z;
}

struct DecorBuildMap*
decor_buildmap_new(
    int size_x,
    int size_z,
    int levels)
{
    struct DecorBuildMap* build_map = ToriMem_Alloc(ToriMem_Scene(), sizeof(struct DecorBuildMap));
    memset(build_map, 0, sizeof(struct DecorBuildMap));
    build_map->entries = NULL;
    build_map->entry_count = 0;
    build_map->entry_cap = 0;
    build_map->offsets = ToriMem_Alloc(ToriMem_Scene(), sizeof(int16_t) * size_x * size_z * levels);
    memset(build_map->offsets, 0, sizeof(int16_t) * size_x * size_z * levels);
    build_map->size_x = size_x;
    build_map->size_z = size_z;
    build_map->levels = levels;
    return build_map;
}

void
decor_buildmap_free(struct DecorBuildMap* build_map)
{
    if( !build_map )
        return;
    ToriMem_Free(ToriMem_Scene(), build_map->entries);
    ToriMem_Free(ToriMem_Scene(), build_map->offsets);
    ToriMem_Free(ToriMem_Scene(), build_map);
}

int
decor_buildmap_get_wall_offset(
    struct DecorBuildMap* build_map,
    int x,
    int z,
    int level)
{
    /* Build-only (freed at build end). A runtime loc spawn has no build map at
     * all; that case is answered by the caller (world_scenery.u.c's
     * scenery_decor_* shims), so reaching here without one is a bug. */
    assert(build_map);
    int index = buildmap_idx(build_map, x, z, level);
    return build_map->offsets[index];
}

void
decor_buildmap_set_wall_offset(
    struct DecorBuildMap* build_map,
    int x,
    int z,
    int level,
    int wall_offset)
{
    assert(build_map);
    int index = buildmap_idx(build_map, x, z, level);
    build_map->offsets[index] = wall_offset;
}

void
decor_buildmap_add_element(
    struct DecorBuildMap* build_map,
    int x,
    int z,
    int level,
    int element_id,
    int orientation,
    enum DecorDisplacementKind displacement_kind)
{
    struct DecorBuildEntry* e;

    assert(build_map);
    if( build_map->entry_count >= build_map->entry_cap )
    {
        int const cap = build_map->entry_cap > 0 ? build_map->entry_cap * 2 : 256;
        struct DecorBuildEntry* grown =
            ToriMem_Alloc(ToriMem_Scene(), (size_t)cap * sizeof(*grown));
        assert(grown);
        if( build_map->entry_count > 0 )
            memcpy(grown, build_map->entries, (size_t)build_map->entry_count * sizeof(*grown));
        ToriMem_Free(ToriMem_Scene(), build_map->entries);
        build_map->entries = grown;
        build_map->entry_cap = cap;
    }
    e = &build_map->entries[build_map->entry_count++];
    e->cell = buildmap_idx(build_map, x, z, level);
    e->element_id = element_id;
    e->displacement_kind = (int8_t)displacement_kind;
    e->orientation = (int8_t)orientation;
}

int
decor_buildmap_entry_count(struct DecorBuildMap const* build_map)
{
    assert(build_map);
    return build_map->entry_count;
}

struct DecorBuildEntry const*
decor_buildmap_entry(
    struct DecorBuildMap const* build_map,
    int index)
{
    assert(build_map);
    assert(index >= 0);
    assert(index < build_map->entry_count);
    return &build_map->entries[index];
}

int
decor_buildmap_entry_wall_offset(
    struct DecorBuildMap const* build_map,
    struct DecorBuildEntry const* entry)
{
    assert(build_map);
    assert(entry);
    return build_map->offsets[entry->cell];
}

#include "sharelight_map.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <stddef.h>

struct SharelightMap*
sharelight_map_new(void)
{
    struct SharelightMap* const map = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*map));

    assert(map);
    return map;
}

void
sharelight_map_free(struct SharelightMap* map)
{
    if( !map )
        return;
    for( int i = 0; i < map->zone_count; i++ )
        ToriMem_Free(ToriMem_Scene(), map->zones[i]);
    ToriMem_Free(ToriMem_Scene(), map->zones);
    ToriMem_Free(ToriMem_Scene(), map->alone);
    ZoneLightTask_Free(&map->task);
    ToriMem_Free(ToriMem_Scene(), map->pool);
    ToriMem_Free(ToriMem_Scene(), map);
}

void
sharelight_map_listed(struct SharelightMap* map)
{
    assert(map);
    ToriMem_Free(ToriMem_Scene(), map->pool);
    map->pool = NULL;
    map->pool_count = 0;
    map->pool_capacity = 0;
}

int
sharelight_map_push(
    struct SharelightMap* map,
    struct SharelightMapElement element)
{
    assert(map);
    if( map->pool_count == map->pool_capacity )
    {
        map->pool_capacity = map->pool_capacity ? map->pool_capacity * 2 : 256;
        map->pool = ToriMem_Realloc(
            ToriMem_Scene(), map->pool, (size_t)map->pool_capacity * sizeof(*map->pool));
        assert(map->pool);
    }
    map->pool[map->pool_count] = element;
    return map->pool_count++;
}

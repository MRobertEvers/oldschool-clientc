/*
 * A built World's scene half as bytes. See world_wire.h.
 */
#include "world/world_wire.h"

#include "engine/world_builder/collision_map.h"
#include "engine/world_builder/heightmap.h"
#include "engine/world_builder/minimap.h"
#include "mem/torirs_mem.h"
#include "painters/painters.h"
#include "toridraw_alloc.h"
#include "world/world.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

/* ---- the info table: an entry's index for its pointer ------------------------ */

struct WorldWireInfoIndex
{
    void const** keys;
    int* values;
    int mask;
};

static uint32_t
world_wire_ptr_hash(void const* p)
{
    uint64_t v = (uint64_t)(uintptr_t)p;

    v ^= v >> 33;
    v *= 0xff51afd7ed558ccdull;
    v ^= v >> 33;
    return (uint32_t)v;
}

static void
world_wire_info_index_build(
    struct WorldWireInfoIndex* index,
    struct World_SceneryInfoTable const* table)
{
    int cap = 16;

    while( cap < table->count * 2 )
        cap *= 2;
    index->mask = cap - 1;
    index->keys = ToriMem_Calloc(ToriMem_Scene(), (size_t)cap, sizeof(*index->keys));
    index->values = ToriMem_Calloc(ToriMem_Scene(), (size_t)cap, sizeof(*index->values));
    assert(index->keys);
    assert(index->values);
    for( int i = 0; i < table->count; i++ )
    {
        uint32_t at = world_wire_ptr_hash(table->entries[i]) & (uint32_t)index->mask;

        while( index->keys[at] )
            at = (at + 1) & (uint32_t)index->mask;
        index->keys[at] = table->entries[i];
        index->values[at] = i;
    }
}

static int
world_wire_info_index_find(
    struct WorldWireInfoIndex const* index,
    void const* info)
{
    uint32_t at = world_wire_ptr_hash(info) & (uint32_t)index->mask;

    while( index->keys[at] )
    {
        if( index->keys[at] == info )
            return index->values[at];
        at = (at + 1) & (uint32_t)index->mask;
    }
    assert(0 && "a scenery record names an info its world's table does not hold");
    return -1;
}

static void
world_wire_info_index_free(struct WorldWireInfoIndex* index)
{
    ToriMem_Free(ToriMem_Scene(), index->keys);
    ToriMem_Free(ToriMem_Scene(), index->values);
}

/* ---- pools ---------------------------------------------------------------------- */

static void
world_wire_pool_put(
    struct ToriDraw_WireOut* out,
    struct World_EntityPool const* pool)
{
    ToriDraw_WirePutI32(out, pool->element_size);
    ToriDraw_WirePutI32(out, pool->count);
    ToriDraw_WirePutI32(out, pool->active_count);
    ToriDraw_WirePutI32(out, pool->head);
    ToriDraw_WirePutI32(out, pool->tail);
    ToriDraw_WirePutI32(out, pool->free_head);
    /* Field by field: a node's padding is whatever the grow's realloc left. */
    for( int i = 0; i < pool->count; i++ )
    {
        ToriDraw_WirePutI32(out, pool->nodes[i].prev);
        ToriDraw_WirePutI32(out, pool->nodes[i].next);
        ToriDraw_WirePutI32(out, pool->nodes[i].active ? 1 : 0);
    }
}

/* The pool's bookkeeping, and room for its entities, whose bytes the caller
 * reads one at a time. */
static void
world_wire_pool_get(
    struct ToriDraw_WireIn* in,
    struct World_EntityPool* pool)
{
    int element_size = ToriDraw_WireGetI32(in);
    int count = ToriDraw_WireGetI32(in);

    assert(element_size == pool->element_size);
    (void)element_size;
    assert(pool->active_count == 0);
    /* Reserve marks the slots inactive; the nodes read next say which are
     * live and in what order. */
    if( !World_EntityPoolReserve(pool, count) )
        assert(0 && "the scene's entity pool did not grow");
    assert(pool->count >= count);
    pool->count = count;
    pool->active_count = ToriDraw_WireGetI32(in);
    pool->head = ToriDraw_WireGetI32(in);
    pool->tail = ToriDraw_WireGetI32(in);
    pool->free_head = ToriDraw_WireGetI32(in);
    for( int i = 0; i < count; i++ )
    {
        pool->nodes[i].prev = ToriDraw_WireGetI32(in);
        pool->nodes[i].next = ToriDraw_WireGetI32(in);
        pool->nodes[i].active = ToriDraw_WireGetI32(in) != 0;
    }
    pool->epoch++;
}

/* ---- the scene half --------------------------------------------------------------- */

void
World_WireScenePut(
    struct ToriDraw_WireOut* out,
    struct World const* world)
{
    int const n = world->_scene_size * world->_scene_size * WORLD_MAP_TERRAIN_LEVELS;
    struct WorldWireInfoIndex index;

    assert(out);
    assert(world);
    assert(world->load_complete);
    /* A build places only static scenery. */
    assert(world->runtime_spawn_count == 0);

    ToriDraw_WirePutI32(out, world->_base_tile_x);
    ToriDraw_WirePutI32(out, world->_base_tile_z);
    ToriDraw_WirePutI32(out, world->_chunk_sw_x);
    ToriDraw_WirePutI32(out, world->_chunk_sw_z);
    ToriDraw_WirePutI32(out, world->_chunk_ne_x);
    ToriDraw_WirePutI32(out, world->_chunk_ne_z);
    ToriDraw_WirePutI32(out, world->_offset_x);
    ToriDraw_WirePutI32(out, world->_offset_z);
    ToriDraw_WirePutI32(out, world->_scene_size);

    ToriDraw_WirePut(
        out,
        world->heightmap->heights,
        (size_t)world->heightmap->size_x * (size_t)world->heightmap->size_z * (size_t)world->heightmap->levels *
            sizeof(int16_t));
    for( int i = 0; i < COLLISION_LEVELS; i++ )
    {
        struct CollisionMap const* cm = world->collision_maps[i];

        ToriDraw_WirePutI32(out, cm->route_window);
        ToriDraw_WirePut(out, cm->flags, (size_t)cm->size_x * (size_t)cm->size_z * sizeof(int));
    }
    ToriDraw_WirePut(out, world->tile_flags, (size_t)n);
    ToriDraw_WirePut(out, world->obj_raise, (size_t)n * sizeof(int16_t));

    ToriDraw_WirePutI32(out, world->minimap->width);
    ToriDraw_WirePutI32(out, world->minimap->height);
    ToriDraw_WirePutI32(out, world->minimap->levels);
    ToriDraw_WirePutI32(out, world->minimap->tiles_count);
    ToriDraw_WirePutI32(out, world->minimap->locs_count);
    ToriDraw_WirePutI32(out, world->minimap->locs_capacity);
    ToriDraw_WirePut(
        out,
        world->minimap->tiles,
        (size_t)world->minimap->width * (size_t)world->minimap->height * MINIMAP_LEVELS *
            sizeof(struct MinimapTile));
    ToriDraw_WirePut(out, world->minimap->locs, (size_t)world->minimap->locs_count * sizeof(struct MinimapLoc));

    ToriDraw_WirePutI32(out, world->mapfunc_count);
    ToriDraw_WirePut(out, world->mapfuncs, (size_t)world->mapfunc_count * sizeof(world->mapfuncs[0]));
    ToriDraw_WirePutI32(out, world->mapscene_count);
    ToriDraw_WirePut(out, world->mapscenes, (size_t)world->mapscene_count * sizeof(world->mapscenes[0]));
    /* An area sound's random ids are its loc config's: the reader borrows its
     * own scene's (WorldWire_SoundIdsFn). */
    ToriDraw_WirePutI32(out, world->area_sound_count);
    for( int i = 0; i < world->area_sound_count; i++ )
    {
        struct World_AreaSound sound;

        memcpy(&sound, &world->area_sounds[i], sizeof(sound));
        sound.sound_ids = NULL;
        ToriDraw_WirePut(out, &sound, sizeof(sound));
    }

    /* The info table, in its order: interning it again in the same order
     * rebuilds the same table. */
    ToriDraw_WirePutI32(out, world->scenery_info.count);
    for( int i = 0; i < world->scenery_info.count; i++ )
        ToriDraw_WirePut(out, world->scenery_info.entries[i], sizeof(struct WorldEntity_SceneryInfo));

    world_wire_info_index_build(&index, &world->scenery_info);
    world_wire_pool_put(out, &world->entities.scenery);
    for( int i = 0; i < world->entities.scenery.count; i++ )
    {
        struct WorldEntity_Scenery rec;

        memcpy(&rec, World_EntityPoolAt(&world->entities.scenery, i), sizeof(rec));
        /* The info pointer travels as its index in the table. */
        rec.info = (struct WorldEntity_SceneryInfo const*)(intptr_t)(
            rec.info ? world_wire_info_index_find(&index, rec.info) + 1 : 0);
        ToriDraw_WirePut(out, &rec, sizeof(rec));
    }
    world_wire_info_index_free(&index);

    world_wire_pool_put(out, &world->entities.terrain);
    for( int i = 0; i < world->entities.terrain.count; i++ )
        ToriDraw_WirePut(out, World_EntityPoolAt(&world->entities.terrain, i), sizeof(struct WorldEntity_Terrain));

    painter_wire_put(out, world->painter);
}

void
World_WireSceneGet(
    struct ToriDraw_WireIn* in,
    struct World* world,
    WorldWire_RemapFn remap,
    WorldWire_SoundIdsFn sound_ids,
    void* userdata)
{
    int n;
    int count;

    assert(in);
    assert(world);
    assert(remap);
    assert(sound_ids);
    assert(!world->scenery_listener);
    assert(world->entities.scenery.active_count == 0);
    assert(world->scenery_info.count == 0);

    /* The window World_ResetScene* gave the same request. */
    {
        int window[9];

        for( int i = 0; i < 9; i++ )
            window[i] = ToriDraw_WireGetI32(in);
        assert(window[0] == world->_base_tile_x);
        assert(window[1] == world->_base_tile_z);
        assert(window[2] == world->_chunk_sw_x);
        assert(window[3] == world->_chunk_sw_z);
        assert(window[4] == world->_chunk_ne_x);
        assert(window[5] == world->_chunk_ne_z);
        assert(window[6] == world->_offset_x);
        assert(window[7] == world->_offset_z);
        assert(window[8] == world->_scene_size);
        (void)window;
    }
    n = world->_scene_size * world->_scene_size * WORLD_MAP_TERRAIN_LEVELS;

    ToriDraw_WireGet(
        in,
        world->heightmap->heights,
        (size_t)world->heightmap->size_x * (size_t)world->heightmap->size_z * (size_t)world->heightmap->levels *
            sizeof(int16_t));
    for( int i = 0; i < COLLISION_LEVELS; i++ )
    {
        struct CollisionMap* cm = world->collision_maps[i];

        cm->route_window = ToriDraw_WireGetI32(in);
        ToriDraw_WireGet(in, cm->flags, (size_t)cm->size_x * (size_t)cm->size_z * sizeof(int));
    }
    ToriDraw_WireGet(in, world->tile_flags, (size_t)n);
    ToriDraw_WireGet(in, world->obj_raise, (size_t)n * sizeof(int16_t));

    {
        struct Minimap built;
        struct Minimap* mm = world->minimap;

        memset(&built, 0, sizeof(built));
        built.width = ToriDraw_WireGetI32(in);
        built.height = ToriDraw_WireGetI32(in);
        built.levels = ToriDraw_WireGetI32(in);
        built.tiles_count = ToriDraw_WireGetI32(in);
        built.locs_count = ToriDraw_WireGetI32(in);
        built.locs_capacity = ToriDraw_WireGetI32(in);
        assert(built.width == mm->width);
        assert(built.height == mm->height);
        assert(built.levels == mm->levels);
        ToriDraw_WireGet(
            in, mm->tiles, (size_t)mm->width * (size_t)mm->height * MINIMAP_LEVELS * sizeof(struct MinimapTile));
        mm->tiles_count = built.tiles_count;
        if( built.locs_count > mm->locs_capacity )
        {
            mm->locs = ToriMem_Realloc(ToriMem_Scene(), mm->locs, (size_t)built.locs_capacity * sizeof(struct MinimapLoc));
            assert(mm->locs);
            mm->locs_capacity = built.locs_capacity;
        }
        ToriDraw_WireGet(in, mm->locs, (size_t)built.locs_count * sizeof(struct MinimapLoc));
        mm->locs_count = built.locs_count;
    }

    world->mapfunc_count = ToriDraw_WireGetI32(in);
    assert(world->mapfunc_count >= 0);
    assert(world->mapfunc_count <= WORLD_MAPFUNC_MAX);
    ToriDraw_WireGet(in, world->mapfuncs, (size_t)world->mapfunc_count * sizeof(world->mapfuncs[0]));
    count = ToriDraw_WireGetI32(in);
    for( int i = 0; i < count; i++ )
    {
        struct World_MapSceneIcon icon;

        ToriDraw_WireGet(in, &icon, sizeof(icon));
        World_AddMapSceneIcon(world, icon.x, icon.z, icon.level, icon.mapscene, icon.width, icon.length);
    }
    count = ToriDraw_WireGetI32(in);
    for( int i = 0; i < count; i++ )
    {
        struct World_AreaSound sound;
        int ids = 0;

        ToriDraw_WireGet(in, &sound, sizeof(sound));
        sound.sound_ids = NULL;
        if( sound.sound_id_count > 0 )
        {
            sound.sound_ids = sound_ids(userdata, sound.loc_id, &ids);
            /* The config this scene's loc was built from, as the reader's
             * scene holds it: the same record. */
            assert(sound.sound_ids);
            assert(ids == sound.sound_id_count);
        }
        World_AddAreaSound(world, &sound);
    }

    count = ToriDraw_WireGetI32(in);
    for( int i = 0; i < count; i++ )
    {
        struct WorldEntity_SceneryInfo info;
        struct WorldEntity_SceneryInfo const* interned;

        ToriDraw_WireGet(in, &info, sizeof(info));
        interned = World_SceneryInfoIntern(world, &info);
        /* Distinct entries, interned in their order: the same table. */
        assert(world->scenery_info.count == i + 1);
        assert(interned == world->scenery_info.entries[i]);
        (void)interned;
    }

    world_wire_pool_get(in, &world->entities.scenery);
    for( int i = 0; i < world->entities.scenery.count; i++ )
    {
        struct WorldEntity_Scenery* rec = World_EntityPoolAt(&world->entities.scenery, i);
        intptr_t info_plus1;

        ToriDraw_WireGet(in, rec, sizeof(*rec));
        info_plus1 = (intptr_t)rec->info;
        assert(info_plus1 >= 0);
        assert(info_plus1 <= world->scenery_info.count);
        rec->info = info_plus1 > 0 ? world->scenery_info.entries[info_plus1 - 1] : NULL;
        if( world->entities.scenery.nodes[i].active && rec->element_id >= 0 )
        {
            rec->element_id = remap(userdata, rec->element_id);
            assert(rec->element_id >= 0);
        }
    }

    world_wire_pool_get(in, &world->entities.terrain);
    for( int i = 0; i < world->entities.terrain.count; i++ )
    {
        struct WorldEntity_Terrain* rec = World_EntityPoolAt(&world->entities.terrain, i);

        ToriDraw_WireGet(in, rec, sizeof(*rec));
        if( world->entities.terrain.nodes[i].active && rec->element_id >= 0 )
        {
            rec->element_id = remap(userdata, rec->element_id);
            assert(rec->element_id >= 0);
        }
    }

    painter_wire_get(in, world->painter, remap, userdata);
    world->scenery_changed_count = 0;
    world->scenery_changed_overflow = true;
    world->geometry_serial++;
    World_SetLoadComplete(world, true);
}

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
#include "toridraw_element_id.h"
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

/*
 * The scenery pool, RE-SLOTTED. The pool is indexed by element index: an
 * entity lives in the slot its element's index names, and
 * World_SceneryGetByElementId -- every pick, every loc op, the minimenu --
 * is an identity check on that slot. The reader's scene hands the elements
 * indices of its own (the remap), so the writer's slots are not this world's:
 * copied as they came, every lookup found another entity or none, and a click
 * picked no scenery after a threaded swap -- except where the reader's scene
 * happened to hand out the writer's own indices (the remap the identity),
 * which is why some swaps picked and some did not
 * (logs/taskq/painter_nocopy/WEB_MINIMAP_BLACK.md). Each live entity goes to
 * the slot of its remapped element, in the writer's live order.
 */
static void
world_wire_scenery_get(
    struct ToriDraw_WireIn* in,
    struct World* world,
    WorldWire_RemapFn remap,
    void* userdata)
{
    struct World_EntityPool* pool = &world->entities.scenery;
    int const element_size = ToriDraw_WireGetI32(in);
    int const count = ToriDraw_WireGetI32(in);
    int const active_count = ToriDraw_WireGetI32(in);
    int const head = ToriDraw_WireGetI32(in);
    struct World_EntityPoolNode* nodes;
    struct WorldEntity_Scenery* recs;
    int placed = 0;

    assert(element_size == pool->element_size);
    assert(element_size == (int)sizeof(struct WorldEntity_Scenery));
    assert(pool->active_count == 0);
    assert(count >= 0);
    (void)element_size;
    (void)ToriDraw_WireGetI32(in); /* tail */
    (void)ToriDraw_WireGetI32(in); /* free_head */
    nodes = ToriMem_Calloc(ToriMem_Scene(), (size_t)(count > 0 ? count : 1), sizeof(*nodes));
    recs = ToriMem_Calloc(ToriMem_Scene(), (size_t)(count > 0 ? count : 1), sizeof(*recs));
    for( int i = 0; i < count; i++ )
    {
        nodes[i].prev = ToriDraw_WireGetI32(in);
        nodes[i].next = ToriDraw_WireGetI32(in);
        nodes[i].active = ToriDraw_WireGetI32(in) != 0;
    }
    for( int i = 0; i < count; i++ )
        ToriDraw_WireGet(in, &recs[i], sizeof(recs[i]));

    for( int i = head; i != WORLD_ENTITY_NIL; i = nodes[i].next )
    {
        struct WorldEntity_Scenery* rec = &recs[i];
        intptr_t const info_plus1 = (intptr_t)rec->info;
        int slot;

        assert(i >= 0);
        assert(i < count);
        assert(nodes[i].active);
        assert(info_plus1 >= 0);
        assert(info_plus1 <= world->scenery_info.count);
        rec->info = info_plus1 > 0 ? world->scenery_info.entries[info_plus1 - 1] : NULL;
        /* A build registers scenery only with an element (World_SceneryRegister). */
        assert(rec->element_id >= 0);
        rec->element_id = remap(userdata, rec->element_id);
        assert(rec->element_id >= 0);
        slot = ToriDraw_ElementIndexOfRaw(rec->element_id);
        assert(slot >= 0);
        /* Two of the writer's entities on one element: not a build. */
        assert(slot >= pool->count || !World_EntityPoolIsActive(pool, slot));
        if( !World_EntityPoolEnsureSlot(pool, slot) )
            assert(0 && "the scene's entity pool did not grow");
        memcpy(World_EntityPoolAt(pool, slot), rec, sizeof(*rec));
        placed++;
    }
    assert(placed == active_count);
    (void)active_count;
    (void)placed;
    ToriMem_Free(ToriMem_Scene(), recs);
    ToriMem_Free(ToriMem_Scene(), nodes);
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

        /* A slot no entity holds (an element index that is terrain, or
         * freed) is whatever its page held: it travels as zeroes. */
        memset(&rec, 0, sizeof(rec));
        if( world->entities.scenery.nodes[i].active )
        {
            memcpy(&rec, World_EntityPoolAt(&world->entities.scenery, i), sizeof(rec));
            /* The info pointer travels as its index in the table. */
            rec.info = (struct WorldEntity_SceneryInfo const*)(intptr_t)(
                rec.info ? world_wire_info_index_find(&index, rec.info) + 1 : 0);
        }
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
        int ids;

        ToriDraw_WireGet(in, &sound, sizeof(sound));
        sound.sound_ids = NULL;
        if( sound.sound_id_count > 0 )
        {
            /* Primed with the writer's count: the reader answers with its
             * own, and the two must agree (a reader with no configs -- a test
             * comparing tables -- may leave it and answer zeroes). */
            ids = sound.sound_id_count;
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

    world_wire_scenery_get(in, world, remap, userdata);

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

/* ---- the summary (World_SceneSummaryOf) --------------------------------------------- */

/* FNV-1a over 32-bit words (the tail's bytes as one word): a checksum, not a
 * hash table's. */
static uint32_t
world_wire_sum(
    uint32_t h,
    void const* bytes,
    size_t size)
{
    uint8_t const* p = (uint8_t const*)bytes;
    size_t i = 0;

    for( ; i + 4u <= size; i += 4u )
    {
        uint32_t w;

        memcpy(&w, p + i, 4u);
        h = (h ^ w) * 16777619u;
    }
    if( i < size )
    {
        uint32_t w = 0u;

        memcpy(&w, p + i, size - i);
        h = (h ^ w) * 16777619u;
    }
    return h;
}

void
World_SceneSummaryOf(
    struct World* world,
    struct World_SceneSummary* out)
{
    struct World_EntityPool* pool;
    int n;

    assert(world);
    assert(out);
    n = world->_scene_size * world->_scene_size * WORLD_MAP_TERRAIN_LEVELS;
    memset(out, 0, sizeof(*out));
    pool = &world->entities.scenery;
    for( int i = pool->head; i != WORLD_ENTITY_NIL; i = pool->nodes[i].next )
    {
        struct WorldEntity_Scenery const* rec = World_EntityPoolAt(pool, i);
        uint32_t fields[9];

        out->scenery++;
        if( World_SceneryGetByElementId(world, rec->element_id) == rec )
            out->scenery_pickable++;
        if( rec->interactive )
            out->scenery_interactive++;
        fields[0] = (uint32_t)rec->loc_id;
        fields[1] = (uint32_t)rec->grid_position.x;
        fields[2] = (uint32_t)rec->grid_position.z;
        fields[3] = (uint32_t)rec->grid_position.level;
        fields[4] = (uint32_t)rec->shape;
        fields[5] = (uint32_t)rec->angle;
        fields[6] = (uint32_t)rec->interactive;
        fields[7] = (uint32_t)rec->size_x;
        fields[8] = (uint32_t)rec->size_z;
        /* Order-free: added, each entity's own checksum. */
        out->sum_scenery += world_wire_sum(2166136261u, fields, sizeof(fields));
    }
    out->terrain = world->entities.terrain.active_count;
    if( world->heightmap )
        out->sum_heights = world_wire_sum(
            2166136261u,
            world->heightmap->heights,
            (size_t)world->heightmap->size_x * (size_t)world->heightmap->size_z * (size_t)world->heightmap->levels *
                sizeof(int16_t));
    out->sum_collision = 2166136261u;
    for( int i = 0; i < COLLISION_LEVELS; i++ )
        if( world->collision_maps[i] )
            out->sum_collision = world_wire_sum(
                out->sum_collision,
                world->collision_maps[i]->flags,
                (size_t)world->collision_maps[i]->size_x * (size_t)world->collision_maps[i]->size_z * sizeof(int));
    if( world->tile_flags )
        out->sum_tile_flags = world_wire_sum(2166136261u, world->tile_flags, (size_t)n);
    if( world->obj_raise )
        out->sum_obj_raise = world_wire_sum(2166136261u, world->obj_raise, (size_t)n * sizeof(int16_t));
    if( world->minimap )
    {
        struct Minimap const* mm = world->minimap;
        int const tiles = mm->width * mm->height * MINIMAP_LEVELS;

        for( int i = 0; i < tiles; i++ )
        {
            struct MinimapTile const* t = &mm->tiles[i];

            if( t->background_rgb != 0u || t->foreground_rgb != 0u )
                out->minimap_ground++;
            if( t->background_rgb != 0u )
                out->minimap_underlay++;
            if( t->wall != 0u )
                out->minimap_walls++;
            /* Field by field: a tile's padding is not the build's. */
            out->sum_minimap = world_wire_sum(out->sum_minimap ? out->sum_minimap : 2166136261u,
                &t->background_rgb, sizeof(t->background_rgb));
            out->sum_minimap = world_wire_sum(out->sum_minimap, &t->foreground_rgb, sizeof(t->foreground_rgb));
            out->sum_minimap = world_wire_sum(out->sum_minimap, &t->wall, sizeof(t->wall));
            out->sum_minimap = world_wire_sum(out->sum_minimap, &t->shape, 2u);
        }
        out->minimap_locs = mm->locs_count;
    }
    out->mapfuncs = world->mapfunc_count;
    out->mapscenes = world->mapscene_count;
    out->area_sounds = world->area_sound_count;
    out->sum_icons = world_wire_sum(
        2166136261u, world->mapfuncs, (size_t)world->mapfunc_count * sizeof(world->mapfuncs[0]));
    if( world->mapscene_count > 0 )
        out->sum_icons = world_wire_sum(
            out->sum_icons, world->mapscenes, (size_t)world->mapscene_count * sizeof(world->mapscenes[0]));
}

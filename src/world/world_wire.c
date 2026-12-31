/*
 * A built World's scene half as bytes. See world_wire.h.
 */
#include "world/world_wire.h"

#include "world/map/collision_map.h"
#include "world/map/heightmap.h"
#include "world/map/minimap.h"
#include "mem/torirs_mem.h"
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
    struct World_EntityPool const* pool,
    size_t record_bytes)
{
    ToriDraw_WirePutI32(out, (int32_t)record_bytes);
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

/* ---- the scene half --------------------------------------------------------------- */

/* A scenery record on the wire: without its provenance, the last member, which
 * only some builds have (World_WireProvenancePut). */
#if TORIRS_LOC_PROVENANCE
#define WORLD_WIRE_SCENERY_ALIGN _Alignof(struct WorldEntity_Scenery)
#define WORLD_WIRE_SCENERY_BYTES                                                                   \
    ((offsetof(struct WorldEntity_Scenery, debug) + WORLD_WIRE_SCENERY_ALIGN - 1u) /               \
     WORLD_WIRE_SCENERY_ALIGN * WORLD_WIRE_SCENERY_ALIGN)
#else
#define WORLD_WIRE_SCENERY_BYTES sizeof(struct WorldEntity_Scenery)
#endif

void
World_WireProvenancePut(
    struct ToriDraw_WireOut* out,
    struct World const* world)
{
    assert(out);
    assert(world);
#if TORIRS_LOC_PROVENANCE
    for( int i = 0; i < world->entities.scenery.count; i++ )
    {
        struct WorldEntity_SceneryDebug debug = { 0 };

        if( world->entities.scenery.nodes[i].active )
            debug =
                ((struct WorldEntity_Scenery const*)World_EntityPoolAt(&world->entities.scenery, i))
                    ->debug;
        /* Its model's, noted by whoever puts one on it. */
        debug.model_min_x = 0;
        debug.model_max_x = 0;
        debug.model_min_z = 0;
        debug.model_max_z = 0;
        ToriDraw_WirePut(out, &debug, sizeof(debug));
    }
#endif
}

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
    ToriDraw_WirePutI32(out, world->minimap->colour_count);
    ToriDraw_WirePut(out, world->minimap->colours, (size_t)world->minimap->colour_count * sizeof(uint32_t));
    ToriDraw_WirePut(
        out,
        world->minimap->cells,
        (size_t)world->minimap->width * (size_t)world->minimap->height * MINIMAP_LEVELS *
            sizeof(struct MinimapCell));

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
    world_wire_pool_put(out, &world->entities.scenery, WORLD_WIRE_SCENERY_BYTES);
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
#if TORIRS_LOC_PROVENANCE
            memset(&rec.debug, 0, sizeof(rec.debug));
#endif
        }
        ToriDraw_WirePut(out, &rec, WORLD_WIRE_SCENERY_BYTES);
    }
    world_wire_info_index_free(&index);

    ToriDraw_WirePut(out, world->terrain_element, (size_t)n * sizeof(int32_t));

}

/* ---- read ----------------------------------------------------------------- */

enum
{
    WIRE_POOL_NODE_INTS = 3,
    /* Items a unit: about what 4 KB of plain bytes cost. */
    WIRE_BYTES_A_UNIT = 4096,
    WIRE_TILES_A_UNIT = 512,
    /* The pool's room, in so many steps. */
    WIRE_ROOM_UNITS = 32,
    WIRE_RECORDS_A_UNIT = 12,
    WIRE_ICONS_A_UNIT = 64,
};

static void
section_set(
    struct World_WireReader* self,
    enum World_WireSection which,
    void const* at,
    uint32_t count,
    uint32_t per_unit)
{
    self->sections[which] = (struct ToriDraw_WireSection){ at, count, per_unit };
}

static void
section_bytes(
    struct World_WireReader* self,
    struct ToriDraw_WireIn* in,
    enum World_WireSection which,
    size_t bytes)
{
    section_set(self, which, ToriDraw_WireTake(in, bytes), (uint32_t)bytes, WIRE_BYTES_A_UNIT);
}

/* An array the World takes as it is, by its own call an item. */
static void
section_items(
    struct World_WireReader* self,
    struct ToriDraw_WireIn* in,
    enum World_WireSection which,
    size_t item_bytes)
{
    int const count = ToriDraw_WireGetI32(in);

    assert(count >= 0);
    section_set(
        self,
        which,
        ToriDraw_WireTake(in, (size_t)count * item_bytes),
        (uint32_t)count,
        WIRE_ICONS_A_UNIT);
}

void
World_WireReader_Begin(
    struct World_WireReader* self,
    struct ToriDraw_WireIn* in)
{
    size_t tiles;
    size_t minimap_cells;
    int record_bytes;

    assert(self);
    assert(in);
    memset(self, 0, sizeof(*self));
    for( int i = 0; i < 9; i++ )
        self->window[i] = ToriDraw_WireGetI32(in);
    tiles = (size_t)self->window[8] * (size_t)self->window[8] * WORLD_MAP_TERRAIN_LEVELS;
    section_bytes(
        self,
        in,
        WORLD_WIRE_HEIGHTS,
        (size_t)(self->window[8] + 1) * (size_t)(self->window[8] + 1) * WORLD_MAP_TERRAIN_LEVELS *
            sizeof(int16_t));
    for( int i = 0; i < COLLISION_LEVELS; i++ )
    {
        self->route_window[i] = ToriDraw_WireGetI32(in);
        section_bytes(
            self,
            in,
            (enum World_WireSection)(WORLD_WIRE_COLLISION + i),
            tiles / WORLD_MAP_TERRAIN_LEVELS * sizeof(int));
    }
    section_bytes(self, in, WORLD_WIRE_FLAGS, tiles);
    section_bytes(self, in, WORLD_WIRE_RAISE, tiles * sizeof(int16_t));

    for( int i = 0; i < 3; i++ )
        self->minimap[i] = ToriDraw_WireGetI32(in);
    self->colour_count = ToriDraw_WireGetI32(in);
    self->colours = ToriDraw_WireTake(in, (size_t)self->colour_count * sizeof(uint32_t));
    minimap_cells = (size_t)self->minimap[0] * (size_t)self->minimap[1] * MINIMAP_LEVELS;
    section_bytes(self, in, WORLD_WIRE_MINIMAP, minimap_cells * sizeof(struct MinimapCell));

    self->mapfunc_count = ToriDraw_WireGetI32(in);
    assert(self->mapfunc_count >= 0);
    assert(self->mapfunc_count <= WORLD_MAPFUNC_MAX);
    self->mapfuncs = ToriDraw_WireTake(
        in, (size_t)self->mapfunc_count * sizeof(((struct World*)NULL)->mapfuncs[0]));
    section_items(self, in, WORLD_WIRE_MAPSCENES, sizeof(struct World_MapSceneIcon));
    section_items(self, in, WORLD_WIRE_SOUNDS, sizeof(struct World_AreaSound));
    section_items(self, in, WORLD_WIRE_INFOS, sizeof(struct WorldEntity_SceneryInfo));

    record_bytes = ToriDraw_WireGetI32(in);
    assert(record_bytes == (int)WORLD_WIRE_SCENERY_BYTES);
    (void)record_bytes;
    self->record_slots = ToriDraw_WireGetI32(in);
    self->record_next = 0;
    {
        int const live = ToriDraw_WireGetI32(in);

        self->record_next = ToriDraw_WireGetI32(in);
        (void)ToriDraw_WireTake(in, 2 * sizeof(int32_t));
        self->nodes = ToriDraw_WireTake(
            in, (size_t)self->record_slots * WIRE_POOL_NODE_INTS * sizeof(int32_t));
        section_set(
            self,
            WORLD_WIRE_RECORDS,
            ToriDraw_WireTake(in, (size_t)self->record_slots * WORLD_WIRE_SCENERY_BYTES),
            (uint32_t)live,
            WIRE_RECORDS_A_UNIT);
    }
    section_set(
        self,
        WORLD_WIRE_TERRAIN,
        ToriDraw_WireTake(in, tiles * sizeof(int32_t)),
        (uint32_t)tiles,
        WIRE_TILES_A_UNIT);
    section_set(self, WORLD_WIRE_SLOTS, NULL, WIRE_ROOM_UNITS, 1);
#if TORIRS_LOC_PROVENANCE
    self->provenance =
        ToriDraw_WireTake(in, (size_t)self->record_slots * sizeof(struct WorldEntity_SceneryDebug));
#endif
    /* The window, the palette and the few icons, before anything else. */
    section_set(self, WORLD_WIRE_HEAD, NULL, 1, 1);
}

uint32_t
World_WireReader_Units(struct World_WireReader const* self)
{
    assert(self);
    return ToriDraw_WireSectionsUnits(self->sections, WORLD_WIRE_SECTIONS);
}

static void
read_head(
    struct World_WireReader const* self,
    struct World* world)
{
    assert(world->entities.scenery.active_count == 0);
    assert(world->scenery_info.count == 0);
    /* The window World_ResetScene* gave the same request. */
    assert(self->window[0] == world->_base_tile_x);
    assert(self->window[1] == world->_base_tile_z);
    assert(self->window[2] == world->_chunk_sw_x);
    assert(self->window[3] == world->_chunk_sw_z);
    assert(self->window[4] == world->_chunk_ne_x);
    assert(self->window[5] == world->_chunk_ne_z);
    assert(self->window[6] == world->_offset_x);
    assert(self->window[7] == world->_offset_z);
    assert(self->window[8] == world->_scene_size);
    assert(world->heightmap->size_x == world->_scene_size + 1);
    assert(world->heightmap->levels == WORLD_MAP_TERRAIN_LEVELS);
    for( int i = 0; i < COLLISION_LEVELS; i++ )
        world->collision_maps[i]->route_window = self->route_window[i];
    assert(self->minimap[0] == world->minimap->width);
    assert(self->minimap[1] == world->minimap->height);
    assert(self->minimap[2] == world->minimap->levels);
    {
        uint32_t* const colours =
            ToriMem_Alloc(ToriMem_Scene(), (size_t)self->colour_count * sizeof(uint32_t));

        assert(colours);
        memcpy(colours, self->colours, (size_t)self->colour_count * sizeof(uint32_t));
        minimap_palette_restore(world->minimap, colours, self->colour_count);
        ToriMem_Free(ToriMem_Scene(), colours);
    }
    world->mapfunc_count = self->mapfunc_count;
    memcpy(
        world->mapfuncs, self->mapfuncs, (size_t)self->mapfunc_count * sizeof(world->mapfuncs[0]));
}

static void
read_infos(
    struct World* world,
    uint8_t const* at,
    uint32_t from,
    uint32_t to)
{
    for( uint32_t i = from; i < to; i++ )
    {
        struct WorldEntity_SceneryInfo info;
        struct WorldEntity_SceneryInfo const* interned;

        memcpy(&info, at + i * sizeof(info), sizeof(info));
        interned = World_SceneryInfoIntern(world, &info);
        /* Distinct entries, interned in their order: the same table. */
        assert(world->scenery_info.count == (int)i + 1);
        assert(interned == world->scenery_info.entries[i]);
        (void)interned;
    }
}

static int
read_node(
    struct World_WireReader const* self,
    int slot,
    int which)
{
    int32_t v;

    memcpy(
        &v,
        self->nodes + ((size_t)slot * WIRE_POOL_NODE_INTS + (size_t)which) * sizeof(v),
        sizeof(v));
    return v;
}

/* The next `count` records in the writer's order, each in the slot of its
 * element here. */
static void
read_records(
    struct World_WireReader* self,
    struct World* world,
    struct ToriDraw_WireMap const* map,
    uint32_t count)
{
    struct World_EntityPool* const pool = &world->entities.scenery;

    for( ; count > 0; count-- )
    {
        int const from = self->record_next;
        struct WorldEntity_Scenery rec;
        intptr_t info_plus1;
        int slot = from;

        assert(from >= 0);
        assert(from < self->record_slots);
        assert(read_node(self, from, 2) != 0);
        self->record_next = read_node(self, from, 1);
        memset(&rec, 0, sizeof(rec));
        memcpy(
            &rec,
            self->sections[WORLD_WIRE_RECORDS].at + (size_t)from * WORLD_WIRE_SCENERY_BYTES,
            WORLD_WIRE_SCENERY_BYTES);
        info_plus1 = (intptr_t)rec.info;
        assert(info_plus1 >= 0);
        assert(info_plus1 <= world->scenery_info.count);
        rec.info = info_plus1 > 0 ? world->scenery_info.entries[info_plus1 - 1] : NULL;
#if TORIRS_LOC_PROVENANCE
        memcpy(&rec.debug, self->provenance + (size_t)from * sizeof(rec.debug), sizeof(rec.debug));
#endif
        if( map )
        {
            /* A build registers scenery only with an element. */
            assert(rec.element_id >= 0);
            rec.element_id = ToriDraw_WireMapElement(map, rec.element_id);
            assert(rec.element_id >= 0);
            slot = (int)((uint32_t)rec.element_id & map->index_mask);
        }
        /* Two of the writer's on one element: not a build. */
        assert(slot >= pool->count || !World_EntityPoolIsActive(pool, slot));
        (void)World_EntityPoolEnsureSlot(pool, slot);
        memcpy(World_EntityPoolAt(pool, slot), &rec, sizeof(rec));
    }
}

static void
read_terrain(
    struct World* world,
    uint8_t const* at,
    struct ToriDraw_WireMap const* map,
    uint32_t from,
    uint32_t to)
{
    memcpy(
        world->terrain_element + from,
        at + from * sizeof(int32_t),
        (size_t)(to - from) * sizeof(int32_t));
    for( uint32_t i = from; map && i < to; i++ )
        if( world->terrain_element[i] >= 0 )
        {
            world->terrain_element[i] = ToriDraw_WireMapElement(map, world->terrain_element[i]);
            assert(world->terrain_element[i] >= 0);
        }
}

/* Where a section of plain bytes goes. */
static uint8_t*
read_bytes_to(
    struct World* world,
    int which)
{
    if( which == WORLD_WIRE_HEIGHTS )
        return (uint8_t*)world->heightmap->heights;
    if( which >= WORLD_WIRE_COLLISION && which < WORLD_WIRE_COLLISION + COLLISION_LEVELS )
        return (uint8_t*)world->collision_maps[which - WORLD_WIRE_COLLISION]->flags;
    if( which == WORLD_WIRE_FLAGS )
        return world->tile_flags;
    if( which == WORLD_WIRE_RAISE )
        return (uint8_t*)world->obj_raise;
    assert(which == WORLD_WIRE_MINIMAP);
    return (uint8_t*)world->minimap->cells;
}

static void
read_mapscenes(
    struct World* world,
    uint8_t const* at,
    uint32_t from,
    uint32_t to)
{
    for( uint32_t i = from; i < to; i++ )
    {
        struct World_MapSceneIcon icon;

        memcpy(&icon, at + i * sizeof(icon), sizeof(icon));
        World_AddMapSceneIcon(
            world, icon.x, icon.z, icon.level, icon.mapscene, icon.width, icon.length);
    }
}

static void
read_sounds(
    struct World* world,
    uint8_t const* at,
    uint32_t from,
    uint32_t to)
{
    for( uint32_t i = from; i < to; i++ )
    {
        struct World_AreaSound sound;

        memcpy(&sound, at + i * sizeof(sound), sizeof(sound));
        /* The writer's pointer means nothing here: whoever reads attaches its own
         * config's ids. */
        sound.sound_ids = NULL;
        World_AddAreaSound(world, &sound);
    }
}

static void
read_section(
    struct World_WireReader* self,
    struct World* world,
    struct ToriDraw_WireMap const* map,
    int which,
    uint32_t from,
    uint32_t to)
{
    uint8_t const* const at = self->sections[which].at;

    switch( which )
    {
    case WORLD_WIRE_HEAD:
        read_head(self, world);
        return;
    case WORLD_WIRE_MAPSCENES:
        read_mapscenes(world, at, from, to);
        return;
    case WORLD_WIRE_SOUNDS:
        read_sounds(world, at, from, to);
        return;
    case WORLD_WIRE_INFOS:
        read_infos(world, at, from, to);
        return;
    case WORLD_WIRE_SLOTS:
        World_EntityPoolGrowTo(
            &world->entities.scenery,
            map ? map->slots : self->record_slots,
            (int)to,
            WIRE_ROOM_UNITS);
        return;
    case WORLD_WIRE_RECORDS:
        read_records(self, world, map, to - from);
        return;
    case WORLD_WIRE_TERRAIN:
        read_terrain(world, at, map, from, to);
        return;
    default:
        memcpy(read_bytes_to(world, which) + from, at + from, to - from);
    }
}

void
World_WireReader_Read(
    struct World_WireReader* self,
    struct World* world,
    struct ToriDraw_WireMap const* map,
    uint32_t units)
{
    int which;
    uint32_t from;
    uint32_t to;

    assert(self);
    assert(world);
    while( ToriDraw_WireSectionsNext(
        self->sections, WORLD_WIRE_SECTIONS, &self->cursor, &units, &which, &from, &to) )
        read_section(self, world, map, which, from, to);
}

void
World_WireReader_End(
    struct World_WireReader const* self,
    struct World* world)
{
    struct ToriDraw_WireCursor const* const cursor = &self->cursor;

    assert(self);
    assert(world);
    assert(cursor->section >= WORLD_WIRE_SECTIONS - 1);
    assert(self->record_next == WORLD_ENTITY_NIL);
    (void)cursor;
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
        /* scenery_pickable is the caller's to count: finding a record by its
         * element is the bridge's (SceneryElement_Get). */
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
    out->terrain = World_TerrainCount(world);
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
            struct MinimapCell const* t = &mm->cells[i];
            uint32_t const background_rgb = mm->colours[t->background];
            uint32_t const foreground_rgb = mm->colours[t->foreground];
            uint32_t const wall = t->bits & MINIMAP_CELL_WALL_MASK;
            uint8_t const shape_rotation[2] = {
                (uint8_t)((t->bits & MINIMAP_CELL_SHAPE_MASK) >> MINIMAP_CELL_SHAPE_SHIFT),
                (uint8_t)((t->bits & MINIMAP_CELL_ROTATION_MASK) >> MINIMAP_CELL_ROTATION_SHIFT),
            };

            if( background_rgb != 0u || foreground_rgb != 0u )
                out->minimap_ground++;
            if( background_rgb != 0u )
                out->minimap_underlay++;
            if( wall != 0u )
                out->minimap_walls++;
            /* The values, not the cell: the palette's order is the build's. */
            out->sum_minimap = world_wire_sum(out->sum_minimap ? out->sum_minimap : 2166136261u,
                &background_rgb, sizeof(background_rgb));
            out->sum_minimap = world_wire_sum(out->sum_minimap, &foreground_rgb, sizeof(foreground_rgb));
            out->sum_minimap = world_wire_sum(out->sum_minimap, &wall, sizeof(wall));
            out->sum_minimap = world_wire_sum(out->sum_minimap, shape_rotation, 2u);
        }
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

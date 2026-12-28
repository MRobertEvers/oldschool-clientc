#ifndef WORLD_ZONE_WIRE_U_C
#define WORLD_ZONE_WIRE_U_C

#include "world_builder.h"
#include "world_wire_parts.h"
#include "toridraw_shared_model.h"

/*
 * ONE ZONE AS BYTES: the models of its locs and of its tiles, each by the
 * writer's element index. A model many placements share, and the faces they
 * lend, are written where a zone first names them and by key after that; what
 * another zone brought is passed over where it is read. The reader keeps the
 * zone's own in the zone's memory and the rest in its scene's.
 */

enum WorldWireModel
{
    WORLD_WIRE_NONE = 0,
    WORLD_WIRE_OWNED,
    WORLD_WIRE_SHARED,
    WORLD_WIRE_LENT,
};

/* A shared thing's words in a zone: its key, then how many bytes of it follow,
 * 0 when the zone named it before. */
struct WorldWireSeen
{
    int64_t* keys;
    int cap;
    int count;
};

#define WORLD_WIRE_LENT_TAG ((int64_t)1 << 62)
#define WORLD_WIRE_COLOURS_TAG INT64_MIN

/* What a zone says of the sequence an element has none of yet. */
enum
{
    WORLD_WIRE_NO_SEQ = -1,
    /* It has one, that had not come. */
    WORLD_WIRE_SEQ_TO_COME = -2,
};

static int
world_wire_seen(
    struct WorldWireSeen* seen,
    int64_t key)
{
    uint32_t at;

    if( (seen->count + 1) * 2 > seen->cap )
    {
        struct WorldWireSeen grown = { .cap = seen->cap ? seen->cap * 2 : 256 };

        grown.keys = ToriMem_Calloc(ToriMem_Scene(), (size_t)grown.cap, sizeof(*grown.keys));
        assert(grown.keys);
        for( int i = 0; i < seen->cap; i++ )
            if( seen->keys[i] != 0 )
                (void)world_wire_seen(&grown, seen->keys[i]);
        ToriMem_Free(ToriMem_Scene(), seen->keys);
        *seen = grown;
    }
    assert(key != 0);
    at = (uint32_t)(((uint64_t)key * 0x9e3779b97f4a7c15ull) >> 32) & (uint32_t)(seen->cap - 1);
    for( ; seen->keys[at] != 0; at = (at + 1u) & (uint32_t)(seen->cap - 1) )
        if( seen->keys[at] == key )
            return 1;
    seen->keys[at] = key;
    seen->count++;
    return 0;
}

/* ---- written -------------------------------------------------------------- */

/* `bytes_at` is where the size of what follows it goes. */
static void
world_wire_size_begin(
    struct ToriDraw_WireOut* out,
    size_t* bytes_at)
{
    *bytes_at = out->at;
    ToriDraw_WirePutI32(out, 0);
}

static void
world_wire_size_end(
    struct ToriDraw_WireOut* out,
    size_t bytes_at)
{
    int32_t const size = (int32_t)(out->at - bytes_at - sizeof(int32_t));

    if( out->base )
        memcpy(out->base + bytes_at, &size, sizeof(size));
}

static void
world_zone_put_model(
    struct WorldBuilder* builder,
    struct ToriDraw_WireOut* out,
    struct WorldWireSeen* seen,
    int element_id,
    int no_seq)
{
    struct ToriDraw_SceneElement const* const el =
        ToriDraw_SceneElementGet(builder->scene, element_id);
    size_t bytes_at;

    assert(el);
    ToriDraw_WirePutI32(out, ToriDraw_ElementIndexOfRaw(element_id));
    ToriDraw_WirePutI32(out, el->animation ? el->anim_seq_id : no_seq);
    if( el->model.kind == TORIDRAWMK_MODEL )
    {
        ToriDraw_WirePutI32(out, WORLD_WIRE_OWNED);
        ToriDraw_WireModelPut(out, el->model.u.model.model);
        return;
    }
    if( el->model.kind == TORIDRAWMK_MODEL_SHARED )
    {
        ToriDraw_WirePutI32(out, WORLD_WIRE_SHARED);
        ToriDraw_WirePutI64(out, el->model.u.shared->key);
        world_wire_size_begin(out, &bytes_at);
        if( !world_wire_seen(seen, el->model.u.shared->key) )
            ToriDraw_WireModelPut(out, &el->model.u.shared->base);
        world_wire_size_end(out, bytes_at);
        return;
    }
    if( el->model.kind == TORIDRAWMK_MODEL_LENT_FACES )
    {
        int64_t const key = ToriDraw_ModelLentFacesKey(el->model.u.lent);
        uint64_t const colours = ToriDraw_ModelLentColoursName(el->model.u.lent);

        ToriDraw_WirePutI32(out, WORLD_WIRE_LENT);
        ToriDraw_WirePutI64(out, key);
        world_wire_size_begin(out, &bytes_at);
        if( !world_wire_seen(seen, key | WORLD_WIRE_LENT_TAG) )
            ToriDraw_WireSharedFacesPut(out, el->model.u.lent);
        world_wire_size_end(out, bytes_at);
        ToriDraw_WirePutI64(out, (int64_t)colours);
        if( colours )
        {
            world_wire_size_begin(out, &bytes_at);
            if( !world_wire_seen(seen, (int64_t)(colours >> 1) | WORLD_WIRE_COLOURS_TAG) )
                ToriDraw_WireLitColoursPut(out, el->model.u.lent);
            world_wire_size_end(out, bytes_at);
        }
        ToriDraw_WireLentPut(out, el->model.u.lent);
        return;
    }
    /* A loc whose model never came. */
    assert(el->model.kind == TORIDRAWMK_NONE);
    ToriDraw_WirePutI32(out, WORLD_WIRE_NONE);
}

/* The element of each tile of zone `zone`, `use`d in order. Returns how many. */
static int
world_zone_tiles(
    struct WorldBuilder* builder,
    int zone,
    int* out)
{
    struct World* const world = builder->world;
    int const x0 = zone % builder->zones.size * 8;
    int const z0 = zone / builder->zones.size * 8;
    int count = 0;

    for( int level = 0; level < WORLD_MAP_TERRAIN_LEVELS; level++ )
        for( int z = z0; z < z0 + 8 && z < world->_scene_size; z++ )
            for( int x = x0; x < x0 + 8 && x < world->_scene_size; x++ )
            {
                int const id = World_TerrainElementAt(world, x, z, level);

                if( id >= 0 )
                    out[count++] = id;
            }
    return count;
}

#define WORLD_ZONE_TILES_MAX (WORLD_MAP_TERRAIN_LEVELS * 64)

void
WorldBuilder_ZonePut(
    struct WorldBuilder* builder,
    int zone,
    struct ToriDraw_WireOut* out)
{
    struct WorldBuildZones const* z;
    struct WorldZoneFacts const* f;
    struct WorldWireSeen seen = { 0 };
    int tiles[WORLD_ZONE_TILES_MAX];
    int tile_count;

    assert(builder);
    assert(out);
    z = &builder->zones;
    f = &builder->zone_facts;
    assert(zone >= 0);
    assert(zone < z->size * z->size);
    tile_count = world_zone_tiles(builder, zone, tiles);
    ToriDraw_WirePutI32(out, zone);
    /* Making a zone can only find a zone less safe to keep. */
    ToriDraw_WirePut(out, f->safe, sizeof(f->safe));
    ToriDraw_WirePut(out, f->not_into, sizeof(f->not_into));
    ToriDraw_WirePut(out, &f->marks, sizeof(f->marks));
    ToriDraw_WirePutI32(out, z->member_first[zone + 1] - z->member_first[zone] + tile_count);
    for( int m = z->member_first[zone]; m < z->member_first[zone + 1]; m++ )
    {
        struct WorldBuildPlacement const* const p = &z->placements[z->members[m]];

        world_zone_put_model(
            builder,
            out,
            &seen,
            p->element_id,
            p->seq_id >= 0 ? WORLD_WIRE_SEQ_TO_COME : WORLD_WIRE_NO_SEQ);
    }
    for( int i = 0; i < tile_count; i++ )
        world_zone_put_model(builder, out, &seen, tiles[i], WORLD_WIRE_NO_SEQ);
    ToriMem_Free(ToriMem_Scene(), seen.keys);
}

/* ---- made ----------------------------------------------------------------- */

static void
world_zone_want_locs(
    struct WorldBuilder* builder,
    struct WorldZoneWants* wants,
    struct WorldBuildPlacement const* p)
{
    if( p->modelled )
        return;
    world_want_id(builder, wants, p->config_id);
    world_want_id(builder, wants, p->loc_id);
}

int
WorldBuilder_ZoneLocs(
    struct WorldBuilder* builder,
    int zone,
    int* ids,
    int cap)
{
    struct WorldZoneWants wants = { ids, cap, 0 };

    assert(builder);
    assert(WorldBuilder_RegionComplete(builder));
    world_wants_begin(builder);
    world_zone_each_model(builder, zone, world_zone_want_locs, &wants);
    return wants.count;
}

int
WorldBuilder_ZoneModels(
    struct WorldBuilder* builder,
    int zone,
    int* ids,
    int cap)
{
    struct WorldZoneWants wants = { ids, cap, 0 };

    assert(builder);
    assert(WorldBuilder_RegionComplete(builder));
    world_wants_begin(builder);
    world_zone_each_model(builder, zone, world_want_placement, &wants);
    return wants.count;
}

void
WorldBuilder_ZoneMake(
    struct WorldBuilder* builder,
    int zone)
{
    struct WorldBuildZones* z;

    assert(builder);
    assert(WorldBuilder_RegionComplete(builder));
    z = &builder->zones;
    assert(zone >= 0);
    assert(zone < z->size * z->size);
    world_zone_finish(builder, &builder->build.lighting, zone);
    z->made++;
}

/* ---- let go --------------------------------------------------------------- */

/* Zone `zone` and every zone lit with its shape are written. */
static int
world_zone_unused(
    struct WorldBuildZones const* z,
    int zone,
    int reach)
{
    for( int dz = -reach; dz <= reach; dz++ )
        for( int dx = -reach; dx <= reach; dx++ )
        {
            int const x = zone % z->size + dx;
            int const zz = zone / z->size + dz;

            if( x >= 0 && zz >= 0 && x < z->size && zz < z->size &&
                z->written[x + zz * z->size] == 0 )
                return 0;
        }
    return z->written[zone] == 1;
}

void
WorldBuilder_ZonePutDone(
    struct WorldBuilder* builder,
    int zone)
{
    struct WorldBuildZones* z;
    int tiles[WORLD_ZONE_TILES_MAX];
    int tile_count;
    int reach;

    assert(builder);
    z = &builder->zones;
    if( !z->written )
    {
        z->written = ToriMem_Calloc(ToriMem_Scene(), (size_t)(z->size * z->size), 1);
        assert(z->written);
    }
    tile_count = world_zone_tiles(builder, zone, tiles);
    for( int i = 0; i < tile_count; i++ )
        ToriDraw_SceneElementRemove(builder->scene, tiles[i]);
    z->written[zone] = 1;
    reach = world_zone_light_reach(builder);
    for( int dz = -reach; dz <= reach; dz++ )
        for( int dx = -reach; dx <= reach; dx++ )
        {
            int const x = zone % z->size + dx;
            int const zz = zone / z->size + dz;
            int const near = x + zz * z->size;

            if( x < 0 || zz < 0 || x >= z->size || zz >= z->size ||
                !world_zone_unused(z, near, reach) )
                continue;
            z->written[near] = 2;
            for( int m = z->member_first[near]; m < z->member_first[near + 1]; m++ )
                ToriDraw_SceneElementRemove(
                    builder->scene, z->placements[z->members[m]].element_id);
            world_zone_mem_seal(z, near);
        }
}

/* ---- read ----------------------------------------------------------------- */

/* The model of one element, in the reader's scene. */
static struct ToriDraw_ModelHandle
world_zone_get_model(
    struct WorldBuilder* builder,
    struct ToriDraw_WireIn* in,
    struct ToriMem_Group* zone_mem)
{
    struct ToriDraw_SharedModelStore* const models = ToriDraw_SceneSharedModels(builder->scene);
    struct ToriDraw_SharedFacesStore* const faces = ToriDraw_SceneSharedFaces(builder->scene);
    struct ToriDraw_LitColoursStore* const colours = ToriDraw_SceneLitColours(builder->scene);
    struct ToriDraw_ModelHandle hnd = { 0 };
    struct ToriDraw_LitColours* lit = NULL;
    int const kind = ToriDraw_WireGetI32(in);
    uint64_t name;
    struct ToriMem_Scope scope;
    int64_t key;
    int32_t size;

    if( kind == WORLD_WIRE_NONE )
        return hnd;
    if( kind == WORLD_WIRE_OWNED )
    {
        scope = ToriMem_ScopeEnter(zone_mem);
        hnd = ToriDraw_ModelHandleOwned(ToriDraw_WireModelGet(in));
        ToriMem_ScopeLeave(scope);
        return hnd;
    }
    /* The writer's generation is its own. */
    key = world_shared_key(ToriDraw_WireGetI64(in) & (((int64_t)1 << 40) - 1));
    size = ToriDraw_WireGetI32(in);
    scope = ToriMem_ScopeEnter(ToriMem_Scene());
    if( kind == WORLD_WIRE_SHARED )
    {
        hnd = ToriDraw_SharedModelStoreAcquire(models, key);
        if( hnd.kind != TORIDRAWMK_NONE )
            (void)ToriDraw_WireTake(in, (size_t)size);
        else
        {
            assert(size > 0);
            hnd = ToriDraw_SharedModelStorePublish(
                models, key, ToriDraw_ModelHandleOwned(ToriDraw_WireModelGet(in)));
        }
        ToriMem_ScopeLeave(scope);
        return hnd;
    }
    assert(kind == WORLD_WIRE_LENT);
    if( ToriDraw_SharedFacesStoreHasTemplate(faces, key) || size == 0 )
        (void)ToriDraw_WireTake(in, (size_t)size);
    else
        ToriDraw_WireSharedFacesGet(in, faces, key);
    name = (uint64_t)ToriDraw_WireGetI64(in);
    if( name )
    {
        size = ToriDraw_WireGetI32(in);
        lit = ToriDraw_WireLitColoursGet(in, (size_t)size, colours, name, world_shared_key(0));
    }
    ToriMem_ScopeLeave(scope);
    scope = ToriMem_ScopeEnter(zone_mem);
    hnd = ToriDraw_WireLentGet(in, faces, key, lit);
    ToriMem_ScopeLeave(scope);
    return hnd;
}

/* The sequence the writer posed it with, or one that has come since; one the
 * writer had may have gone. */
static void
world_zone_get_animation(
    struct WorldBuilder* builder,
    int element_id,
    int seq_id)
{
    struct World_EntityPool* const pool = &builder->world->entities.scenery;
    int const slot = SceneryElement_Slot(element_id);
    struct ToriRS_Location storage;
    struct ToriRS_Location* cfg;
    struct WorldEntity_Scenery const* sc;

    if( seq_id >= 0 )
    {
        scenery_bind_animation(builder, element_id, seq_id);
        return;
    }
    if( seq_id == WORLD_WIRE_NO_SEQ )
        return;
    if( slot >= pool->count || !World_EntityPoolIsActive(pool, slot) )
        return;
    sc = World_EntityPoolGet(pool, slot);
    cfg = scenery_entry_loc(builder, sc, &storage);
    if( cfg && cfg->seq_id >= 0 )
        scenery_bind_late(builder, element_id, cfg, 0);
}

int
WorldBuilder_ZoneGet(
    struct WorldBuilder* live,
    struct ToriDraw_WireIn* in,
    int const* map,
    int map_limit)
{
    struct WorldZoneFacts* f;
    struct ToriMem_Group* mem;
    uint8_t const* safe;
    uint8_t const* not_into;
    struct WorldZoneFactsMarks marks;
    int zone;
    int count;
    int late = 0;

    assert(live);
    assert(in);
    assert(map);
    f = &live->zone_facts;
    zone = ToriDraw_WireGetI32(in);
    safe = ToriDraw_WireTake(in, sizeof(f->safe));
    not_into = ToriDraw_WireTake(in, sizeof(f->not_into));
    for( size_t i = 0; i < sizeof(f->safe); i++ )
    {
        f->safe[i] &= safe[i];
        f->not_into[i] |= not_into[i];
    }
    /* They only grow: the zone made last has them all. */
    ToriDraw_WireGet(in, &marks, sizeof(marks));
    if( marks.missing_loc + marks.missing_seq + marks.missing_texture + marks.unsafe_large +
            marks.unsafe_edge >
        f->marks.missing_loc + f->marks.missing_seq + f->marks.missing_texture +
            f->marks.unsafe_large + f->marks.unsafe_edge )
        f->marks = marks;
    count = ToriDraw_WireGetI32(in);
    mem = ToriMem_ArenaNew("zone", ToriMem_Worlds(), 0);
    for( int i = 0; i < count; i++ )
    {
        int const index = ToriDraw_WireGetI32(in);
        int const seq_id = ToriDraw_WireGetI32(in);
        struct ToriDraw_ModelHandle const hnd = world_zone_get_model(live, in, mem);
        int id;

        assert(index >= 0);
        assert(index < map_limit);
        id = map[index];
        assert(id >= 0);
        if( hnd.kind == TORIDRAWMK_NONE )
            continue;
        scenery_mount_model(live, id, hnd);
        ToriDraw_ModelNoteTextureWants(ToriDraw_ModelRead(hnd));
        world_zone_get_animation(live, id, seq_id);
        late += ToriDraw_SceneElementGet(live->scene, id)->seq_late;
    }
    assert(in->at == in->size);
    ToriMem_ArenaSeal(mem);
    ToriDraw_SceneStreamFacts(live->scene, f, sizeof(*f));
    ToriDraw_SceneStreamZoneArrived(live->scene, zone);
    return late;
}

#endif

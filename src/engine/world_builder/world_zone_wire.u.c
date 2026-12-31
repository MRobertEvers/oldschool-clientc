#ifndef WORLD_ZONE_WIRE_U_C
#define WORLD_ZONE_WIRE_U_C

#include "world_builder.h"
#include "world_wire_parts.h"
#include "toridraw_shared_model.h"

/*
 * ONE ZONE AS BYTES: its head, the writer's element indices, and the models of its
 * locs and of its tiles in that order. A model many placements share, and the faces they
 * lend, are written where a zone first names them, and after that it says where that
 * was; what another zone brought is passed over where it is read. The reader keeps the
 * zone's own in the zone's memory and the rest in its scene's, which lets go of what
 * nobody uses: the game may have taken out the loc that brought it, before it was read or
 * after, so the reader goes back for it.
 */

enum WorldWireModel
{
    WORLD_WIRE_NONE = 0,
    WORLD_WIRE_OWNED,
    WORLD_WIRE_SHARED,
    WORLD_WIRE_LENT,
};

/* A shared thing's words in a zone: its key, then how many bytes of it follow, or,
 * less than 0, where in the zone that number stands for one it named before. */
struct WorldWireSeen
{
    int64_t* keys;
    /* Where each key's number of bytes stands. */
    int32_t* places;
    int cap;
    int count;
};

#define WORLD_WIRE_LENT_TAG ((int64_t)1 << 62)
#define WORLD_WIRE_COLOURS_TAG INT64_MIN
/* A key without the writer's generation, which is its own. */
#define WORLD_WIRE_KEY_MASK (((int64_t)1 << 40) - 1)

/* What a zone says of the sequence an element has none of yet. */
enum
{
    WORLD_WIRE_NO_SEQ = -1,
    /* It has one, that had not come. */
    WORLD_WIRE_SEQ_TO_COME = -2,
};

/* Where `key`'s number of bytes stands; 0 when it had none, and `place` is it. */
static int32_t
world_wire_seen(
    struct WorldWireSeen* seen,
    int64_t key,
    int32_t place)
{
    uint32_t at;

    if( (seen->count + 1) * 2 > seen->cap )
    {
        struct WorldWireSeen grown = { .cap = seen->cap ? seen->cap * 2 : 256 };

        grown.keys = ToriMem_Calloc(ToriMem_Scene(), (size_t)grown.cap, sizeof(*grown.keys));
        assert(grown.keys);
        grown.places = ToriMem_Calloc(ToriMem_Scene(), (size_t)grown.cap, sizeof(*grown.places));
        assert(grown.places);
        for( int i = 0; i < seen->cap; i++ )
            if( seen->keys[i] != 0 )
                (void)world_wire_seen(&grown, seen->keys[i], seen->places[i]);
        ToriMem_Free(ToriMem_Scene(), seen->keys);
        ToriMem_Free(ToriMem_Scene(), seen->places);
        *seen = grown;
    }
    assert(key != 0);
    assert(place > 0);
    at = (uint32_t)(((uint64_t)key * 0x9e3779b97f4a7c15ull) >> 32) & (uint32_t)(seen->cap - 1);
    for( ; seen->keys[at] != 0; at = (at + 1u) & (uint32_t)(seen->cap - 1) )
        if( seen->keys[at] == key )
            return seen->places[at];
    seen->keys[at] = key;
    seen->places[at] = place;
    seen->count++;
    return 0;
}

/* ---- written -------------------------------------------------------------- */

/* The number of bytes of the shared thing `key`: they are to follow it (true, and
 * `bytes_at` is where it stands), or it says where in the zone, which begins at
 * `zone_at`, they are. */
static bool
world_wire_size_begin(
    struct ToriDraw_WireOut* out,
    struct WorldWireSeen* seen,
    size_t zone_at,
    int64_t key,
    size_t* bytes_at)
{
    int32_t const before = world_wire_seen(seen, key, (int32_t)(out->at - zone_at));

    *bytes_at = out->at;
    ToriDraw_WirePutI32(out, -before);
    return before == 0;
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
    size_t zone_at,
    int element_id,
    int no_seq)
{
    struct ToriDraw_SceneElement const* el;
    size_t bytes_at;

    /* A loc whose model never came. */
    if( element_id < 0 )
    {
        ToriDraw_WirePutI32(out, no_seq);
        ToriDraw_WirePutI32(out, WORLD_WIRE_NONE);
        return;
    }
    el = ToriDraw_SceneElementGet(builder->scene, element_id);
    assert(el);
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
        ToriDraw_WirePutI64(out, el->model.u.shared->key & WORLD_WIRE_KEY_MASK);
        if( world_wire_size_begin(out, seen, zone_at, el->model.u.shared->key, &bytes_at) )
        {
            ToriDraw_WireModelPut(out, &el->model.u.shared->base);
            world_wire_size_end(out, bytes_at);
        }
        return;
    }
    assert(el->model.kind == TORIDRAWMK_MODEL_LENT_FACES);
    {
        int64_t const key = ToriDraw_ModelLentFacesKey(el->model.u.lent);
        uint64_t const colours = ToriDraw_ModelLentColoursName(el->model.u.lent);

        ToriDraw_WirePutI32(out, WORLD_WIRE_LENT);
        ToriDraw_WirePutI64(out, key & WORLD_WIRE_KEY_MASK);
        if( world_wire_size_begin(out, seen, zone_at, key | WORLD_WIRE_LENT_TAG, &bytes_at) )
        {
            ToriDraw_WireSharedFacesPut(out, el->model.u.lent);
            world_wire_size_end(out, bytes_at);
        }
        ToriDraw_WirePutI64(out, (int64_t)colours);
        if( colours &&
            world_wire_size_begin(
                out, seen, zone_at, (int64_t)(colours >> 1) | WORLD_WIRE_COLOURS_TAG, &bytes_at) )
        {
            ToriDraw_WireLitColoursPut(out, el->model.u.lent);
            world_wire_size_end(out, bytes_at);
        }
        ToriDraw_WireLentPut(out, el->model.u.lent);
    }
}

/* A tile of a zone that has a ground, and its number. */
struct WorldZoneTile
{
    int x;
    int z;
    int level;
    int id;
};

#define WORLD_ZONE_TILES_MAX (WORLD_MAP_TERRAIN_LEVELS * 64)

/* Those of zone `zone`, in order. Returns how many. */
static int
world_zone_tiles(
    struct WorldBuilder* builder,
    int zone,
    struct WorldZoneTile* out)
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
                    out[count++] =
                        (struct WorldZoneTile){ x, z, level, ToriDraw_ElementIndexOfRaw(id) };
            }
    return count;
}

/* Its mesh, made and written and gone. Returns its faces. */
static int
world_zone_put_tile(
    struct WorldBuilder* builder,
    struct ToriDraw_WireOut* out,
    struct WorldZoneTile const* tile,
    uint64_t* content)
{
    int32_t const place[3] = { tile->x % 8, tile->z % 8, tile->level };
    struct ToriDraw_Model* mesh;
    int faces;

    (void)world_terrain_build_tile(builder, tile->x, tile->z, tile->level, &mesh);
    assert(mesh);
    faces = mesh->face_count;
    ToriDraw_WirePutI32(out, WORLD_WIRE_NO_SEQ);
    ToriDraw_WirePutI32(out, WORLD_WIRE_OWNED);
    ToriDraw_WireModelPut(out, mesh);
    *content = ToriDraw_WireModelContent(ToriDraw_WireContent(*content, place, sizeof(place)), mesh);
    ToriDraw_ModelFree(mesh);
    return faces;
}

/* The same models in the same places, the same number: it says that a zone is what the
 * renderer holds still. Not of the bytes they are written in: one and the same model
 * goes with arrays of its own, or as another one's, by what the stores have just then.
 * And where a model stands is not in them. */
static uint64_t
world_zone_loc_content(
    struct WorldBuilder* builder,
    struct WorldBuildPlacement const* p,
    int x0,
    int z0,
    uint64_t sum)
{
    int32_t const place[5] = { p->pos_x - x0 * 128, p->pos_y, p->pos_z - z0 * 128, p->yaw, p->seq_id };
    struct ToriDraw_SceneElement const* const el =
        p->element_id >= 0 ? ToriDraw_SceneElementGet(builder->scene, p->element_id) : NULL;

    sum = ToriDraw_WireContent(sum, place, sizeof(place));
    return el ? ToriDraw_WireModelContent(sum, ToriDraw_ModelRead(el->model)) : sum;
}

static int
world_zone_faces(
    struct WorldBuilder* builder,
    int element_id)
{
    if( element_id < 0 )
        return 0;
    return ToriDraw_ModelRead(ToriDraw_SceneElementGet(builder->scene, element_id)->model)->face_count;
}

void
WorldBuilder_ZonePut(
    struct WorldBuilder* builder,
    int zone,
    struct ToriDraw_WireOut* out)
{
    struct WorldBuildZones const* z;
    struct WorldWireSeen seen = { 0 };
    struct WorldZoneHead head = { 0 };
    struct WorldZoneTile tiles[WORLD_ZONE_TILES_MAX];
    int tile_count;
    size_t const head_at = out->at;
    uint64_t content = 0x9e3779b97f4a7c15ull;

    assert(builder);
    assert(out);
    z = &builder->zones;
    assert(zone >= 0);
    assert(zone < z->size * z->size);
    tile_count = world_zone_tiles(builder, zone, tiles);
    head.zone = zone;
    head.models = z->member_first[zone + 1] - z->member_first[zone] + tile_count;
    head.lacks = WorldZoneFacts_Lacks(&builder->zone_facts, zone);
    ToriDraw_WirePut(out, &head, sizeof(head));
    for( int m = z->member_first[zone]; m < z->member_first[zone + 1]; m++ )
        ToriDraw_WirePutI32(out, z->members[m]);
    for( int i = 0; i < tile_count; i++ )
        ToriDraw_WirePutI32(out, tiles[i].id);
    for( int m = z->member_first[zone]; m < z->member_first[zone + 1]; m++ )
    {
        struct WorldBuildPlacement const* const p = &z->placements[z->members[m]];

        head.faces += world_zone_faces(builder, p->element_id);
        content = world_zone_loc_content(
            builder, p, zone % z->size * 8, zone / z->size * 8, content);
        world_zone_put_model(
            builder,
            out,
            &seen,
            head_at,
            p->element_id,
            p->seq_id >= 0 ? WORLD_WIRE_SEQ_TO_COME : WORLD_WIRE_NO_SEQ);
    }
    for( int i = 0; i < tile_count; i++ )
        head.faces += world_zone_put_tile(builder, out, &tiles[i], &content);
    ToriMem_Free(ToriMem_Scene(), seen.keys);
    ToriMem_Free(ToriMem_Scene(), seen.places);
    if( !out->base )
        return;
    head.content = content ? content : 1u;
    memcpy(out->base + head_at, &head, sizeof(head));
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
    world_zone_finish(builder, zone);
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
    int reach;

    assert(builder);
    z = &builder->zones;
    if( !z->written )
    {
        z->written = ToriMem_Calloc(ToriMem_Scene(), (size_t)(z->size * z->size), 1);
        assert(z->written);
    }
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
            {
                struct WorldBuildPlacement* const p = &z->placements[z->members[m]];

                if( p->element_id >= 0 )
                    ToriDraw_SceneElementRemove(builder->scene, p->element_id);
                p->element_id = -1;
            }
            world_zone_mem_seal(z, near);
        }
}

/* ---- read ----------------------------------------------------------------- */

/* The bytes of a shared thing, whose number `in` is at: that follow, and `in` goes past
 * them, or that the zone gave before. */
static struct ToriDraw_WireIn
world_zone_shared(
    struct ToriDraw_WireIn* in,
    int32_t* size)
{
    struct ToriDraw_WireIn bytes;

    *size = ToriDraw_WireGetI32(in);
    bytes = *in;
    if( *size > 0 )
        (void)ToriDraw_WireTake(in, (size_t)*size);
    else
    {
        bytes.at = (size_t)-(int64_t)*size;
        assert(bytes.at < in->at);
        *size = ToriDraw_WireGetI32(&bytes);
        assert(*size > 0);
    }
    return bytes;
}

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
    struct ToriDraw_WireIn shared;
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
    key = world_shared_key(ToriDraw_WireGetI64(in) & WORLD_WIRE_KEY_MASK);
    shared = world_zone_shared(in, &size);
    scope = ToriMem_ScopeEnter(ToriMem_Scene());
    if( kind == WORLD_WIRE_SHARED )
    {
        hnd = ToriDraw_SharedModelStoreAcquire(models, key);
        if( hnd.kind == TORIDRAWMK_NONE )
            hnd = ToriDraw_SharedModelStorePublish(
                models, key, ToriDraw_ModelHandleOwned(ToriDraw_WireModelGet(&shared)));
        ToriMem_ScopeLeave(scope);
        return hnd;
    }
    assert(kind == WORLD_WIRE_LENT);
    if( !ToriDraw_SharedFacesStoreHasTemplate(faces, key) )
        ToriDraw_WireSharedFacesGet(&shared, faces, key);
    name = (uint64_t)ToriDraw_WireGetI64(in);
    if( name )
    {
        shared = world_zone_shared(in, &size);
        lit = ToriDraw_WireLitColoursGet(&shared, (size_t)size, colours, name, world_shared_key(0));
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
    sc = scenery_of_element(builder->world, element_id);
    if( !sc )
        return;
    cfg = scenery_entry_loc(builder, sc, &storage);
    if( cfg && cfg->seq_id >= 0 )
        scenery_bind_late(builder, element_id, cfg, 0);
}

void
WorldZoneReader_Begin(
    struct WorldZoneReader* self,
    void const* bytes,
    size_t size)
{
    assert(self);
    assert(bytes);
    memset(self, 0, sizeof(*self));
    ToriDraw_WireIn(&self->in, bytes, size);
    ToriDraw_WireGet(&self->in, &self->head, sizeof(self->head));
    self->elements =
        ToriDraw_WireTake(&self->in, (size_t)self->head.models * sizeof(*self->elements));
}

bool
WorldZoneReader_Read(
    struct WorldZoneReader* self,
    struct WorldBuilder* live,
    struct WorldRegionReader const* region,
    size_t to)
{
    assert(self);
    assert(live);
    assert(region);
    assert(self->at < self->head.models);
    if( !self->mem )
        self->mem = ToriMem_ArenaNew("zone", ToriMem_Worlds(), 0);
    while( self->at < self->head.models && self->in.at < to )
    {
        int const index = self->elements[self->at++];
        int const seq_id = ToriDraw_WireGetI32(&self->in);
        struct ToriDraw_ModelHandle const hnd = world_zone_get_model(live, &self->in, self->mem);
        int id;

        assert(index >= 0);
        assert(index < region->limit);
        id = region->map[index];
        assert(id >= 0);
        if( hnd.kind == TORIDRAWMK_NONE )
            continue;
        /* The game took it out before it came. */
        if( ToriDraw_SceneElementGet(live->scene, id)->withdrawn )
        {
            ToriDraw_ModelHandleFree(hnd);
            continue;
        }
        scenery_mount_model(live, id, hnd);
        ToriDraw_ModelNoteTextureWants(ToriDraw_ModelRead(hnd));
        world_zone_get_animation(live, id, seq_id);
    }
    if( self->at < self->head.models )
        return false;
    assert(self->in.at == self->in.size);
    ToriMem_ArenaSeal(self->mem);
    self->mem = NULL;
    return true;
}

void
WorldZoneReader_End(struct WorldZoneReader* self)
{
    assert(self);
    if( self->mem )
        ToriMem_ArenaSeal(self->mem);
    memset(self, 0, sizeof(*self));
}

#endif

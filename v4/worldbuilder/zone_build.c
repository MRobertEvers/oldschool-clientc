#include "engine/world_builder/world_wire_parts.h"
#include "mapmaking/zone_models.h"
#include "mem/torirs_mem.h"
#include "toridraw_model.h"
#include "world/world.h"
#include "worldbuilder/build_internal.h"

#include <assert.h>
#include <string.h>

/* ---- its locs ---- */

static struct BuiltLoc const*
get_loc(
    struct RegionBuild const* b,
    int zone,
    int at)
{
    struct BuiltRegion const* const head = RegionBuild_GetHeader(b);

    assert(at >= 0);
    assert(at < RegionBuild_CountLocs(b, zone));
    return TASK_PARCEL_READ_AT(b->parcel, head->locs, struct BuiltLoc) +
           TASK_PARCEL_READ_AT(b->parcel, head->zone_first, int32_t)[zone] + at;
}

int
RegionBuild_CountLocs(
    struct RegionBuild const* b,
    int zone)
{
    struct BuiltRegion const* const head = RegionBuild_GetHeader(b);
    int32_t const* const first = TASK_PARCEL_READ_AT(b->parcel, head->zone_first, int32_t) + zone;

    assert(zone >= 0);
    assert(zone < head->side * head->side);
    return first[1] - first[0];
}

int
RegionBuild_GetLocPoolIndex(
    struct RegionBuild const* b,
    int zone,
    int at)
{
    return get_loc(b, zone, at)->number;
}

uint32_t
RegionBuild_GetLocHash(
    struct RegionBuild const* b,
    int zone,
    int at)
{
    return get_loc(b, zone, at)->placement_hash;
}

bool
RegionBuild_GetAnimatedLoc(
    struct RegionBuild const* b,
    int zone,
    int at,
    struct AnimatedLoc* out)
{
    struct BuiltLoc const* const loc = get_loc(b, zone, at);

    if( loc->sequence < 0 )
        return false;
    *out = (struct AnimatedLoc){ loc->sequence, loc->second != 0, loc->place };
    return true;
}

/* ---- the zones of the map before ---- */

struct WorldZoneFacts const*
RegionBuild_GetZoneFacts(struct RegionBuild const* b)
{
    assert(b);
    return &b->facts;
}

bool
RegionBuild_IsSameZone(
    struct RegionBuild const* b,
    struct WorldZoneFacts const* before,
    int x,
    int z)
{
    struct WorldZoneFacts const* const now = &b->facts;
    int const was = x - before->base_tile_x / 8 + (z - before->base_tile_z / 8) * before->size;
    int const is = x - now->base_tile_x / 8 + (z - now->base_tile_z / 8) * now->size;

    if( before->kind != now->kind )
        return false;
    for( int level = 0; now->kind == WORLD_BUILD_INSTANCE && level < 4; level++ )
        if( before->templates[level][was] != now->templates[level][is] )
            return false;
    return true;
}

/* ---- made ---- */

/* Zones may be answered in any order, and by a builder that was made again: what one of them
 * said is lacking stays said. */
static void
merge_zone_facts(
    struct RegionBuild* b,
    struct WorldZoneFacts const* facts)
{
    for( int i = 0; i < facts->size * facts->size; i++ )
    {
        b->facts.safe[i] &= facts->safe[i];
        b->facts.edge_bound[i] |= facts->edge_bound[i];
    }
}

void
RegionBuild_BeginZone(
    struct RegionBuild* b,
    int zone,
    struct TaskParcel* made)
{
    struct BuiltZone const* head;
    struct WorldZoneHead of;

    assert(b->installed);
    assert(made);
    TaskParcel_Free(b->zone_parcel);
    b->zone_parcel = made;
    b->zone = zone;
    b->next_loc = 0;
    b->next_tile = 0;
    b->next_model = 0;
    head = TASK_PARCEL_READ_ROOT(made, struct BuiltZone);
    merge_zone_facts(b, &head->facts);
    ToriDraw_WireIn(
        &b->zone_reader, TASK_PARCEL_READ_AT(made, head->bytes, uint8_t), (size_t)head->bytes_size);
    ToriDraw_WireGet(&b->zone_reader, &of, sizeof(of));
    assert(of.zone == zone);
    (void)ToriDraw_WireTake(&b->zone_reader, (size_t)of.models * sizeof(int32_t));
}

uint64_t
RegionBuild_GetZoneHash(struct RegionBuild const* b)
{
    assert(b);
    assert(b->zone_parcel);
    return TASK_PARCEL_READ_ROOT(b->zone_parcel, struct BuiltZone)->content;
}

/* Every model of the bytes is taken here. `vertices`: those that came with it, or NULL. */
static struct ToriDraw_ModelHandle
read_next_model(
    struct RegionBuild* b,
    struct ToriDraw_Scene* drawn,
    void const** vertices)
{
    struct BuiltZone const* const head = TASK_PARCEL_READ_ROOT(b->zone_parcel, struct BuiltZone);
    int const at = b->next_model++;

    *vertices = NULL;
    if( head->vertices )
    {
        int32_t const* const from =
            TASK_PARCEL_READ_AT(b->zone_parcel, head->vertices_from, int32_t) + at;

        if( from[1] > from[0] )
            *vertices = TASK_PARCEL_READ_AT(b->zone_parcel, head->vertices, uint8_t) + from[0];
    }
    return ZoneModels_ReadNext(&b->zone_reader, drawn);
}

int
RegionBuild_NextZoneModels(
    struct RegionBuild* b,
    struct ToriDraw_Scene* drawn,
    struct ZoneModel out[ZONE_MODELS_PER_STEP])
{
    int const locs = RegionBuild_CountLocs(b, b->zone);
    int const side = RegionBuild_GetHeader(b)->side;
    int count = 0;
    struct ToriMem_Scope scope;

    assert(b->installed);
    if( b->next_tile == ZONE_TILES )
    {
        assert(b->zone_reader.at == b->zone_reader.size);
        return -1;
    }
    scope = ToriMem_ScopeEnter(ToriMem_Scene());
    for( int read = 0; read < ZONE_MODELS_PER_STEP && b->next_loc < locs; read++, b->next_loc++ )
    {
        struct BuiltLoc const* const loc = get_loc(b, b->zone, b->next_loc);
        void const* vertices;
        struct ToriDraw_ModelHandle const model = read_next_model(b, drawn, &vertices);

        /* The model of one that plays a sequence was made for its neighbours' light alone.
         * Another may be missing in the cache. */
        if( loc->sequence >= 0 )
            ToriDraw_ModelHandleFree(model);
        else if( model.kind != TORIDRAWMK_NONE )
        {
            out[count++] = (struct ZoneModel){
                .loc = b->next_loc,
                .tile = -1,
                .model = model,
                .place = loc->place,
                .vertices = vertices,
            };
        }
    }
    /* Then the ground, in the order level, z, x. */
    for( ; b->next_loc == locs && b->next_tile < ZONE_TILES && count < ZONE_MODELS_PER_STEP;
         b->next_tile++ )
    {
        int const x = b->zone % side * 8 + b->next_tile % 8;
        int const z = b->zone / side * 8 + b->next_tile / 8 % 8;

        struct ToriDraw_ModelHandle model;
        void const* vertices;

        if( World_TerrainElementAt(b->world, x, z, b->next_tile / 64) < 0 )
            continue;
        model = read_next_model(b, drawn, &vertices);
        out[count++] = (struct ZoneModel){
            .loc = -1,
            .tile = b->next_tile,
            .model = model,
            .place = { .x = (b->world->_base_tile_x + x) * 128,
                      .z = (b->world->_base_tile_z + z) * 128 },
            .vertices = vertices,
        };
    }
    ToriMem_ScopeLeave(scope);
    return count;
}

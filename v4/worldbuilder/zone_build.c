#include "engine/world_builder/world_wire_parts.h"
#include "mem/torirs_mem.h"
#include "toridraw_model.h"
#include "worker/zone_models.h"
#include "world/world.h"
#include "worldbuilder/build_internal.h"

#include <assert.h>
#include <string.h>

/* ---- its locs ---- */

static struct MadeLoc const*
loc_at(
    struct RegionBuild const* b,
    int zone,
    int at)
{
    struct MadeRegion const* const head = RegionBuild_Head(b);

    assert(at >= 0);
    assert(at < RegionBuild_LocCount(b, zone));
    return TASK_PARCEL_READ_AT(b->made, head->locs, struct MadeLoc) +
           TASK_PARCEL_READ_AT(b->made, head->zone_first, int32_t)[zone] + at;
}

int
RegionBuild_LocCount(
    struct RegionBuild const* b,
    int zone)
{
    struct MadeRegion const* const head = RegionBuild_Head(b);
    int32_t const* const first = TASK_PARCEL_READ_AT(b->made, head->zone_first, int32_t) + zone;

    assert(zone >= 0);
    assert(zone < head->side * head->side);
    return first[1] - first[0];
}

int
RegionBuild_LocOf(
    struct RegionBuild const* b,
    int zone,
    int at)
{
    return loc_at(b, zone, at)->number;
}

uint32_t
RegionBuild_LocName(
    struct RegionBuild const* b,
    int zone,
    int at)
{
    return loc_at(b, zone, at)->name;
}

bool
RegionBuild_IsLocAnimated(
    struct RegionBuild const* b,
    int zone,
    int at,
    struct MovingLoc* out)
{
    struct MadeLoc const* const loc = loc_at(b, zone, at);

    if( loc->sequence < 0 )
        return false;
    *out = (struct MovingLoc){ loc->sequence, loc->second != 0, loc->place };
    return true;
}

/* ---- the zones of the map before ---- */

void
RegionBuild_ZoneFacts(
    struct RegionBuild const* b,
    struct WorldZoneFacts* out)
{
    *out = b->facts;
}

bool
RegionBuild_IsSameZone(
    struct RegionBuild const* b,
    struct WorldZoneFacts const* before,
    int x,
    int z,
    bool whole)
{
    struct WorldZoneFacts const* const now = &b->facts;
    int const was = x - before->base_tile_x / 8 + (z - before->base_tile_z / 8) * before->size;
    int const is = x - now->base_tile_x / 8 + (z - now->base_tile_z / 8) * now->size;

    if( whole )
        return WorldZoneFacts_Same(before, now, x, z);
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
add_facts(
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
RegionBuild_ZoneBegin(
    struct RegionBuild* b,
    int zone,
    struct TaskParcel* made)
{
    struct MadeZone const* head;
    struct WorldZoneHead of;

    assert(b->installed);
    assert(made);
    TaskParcel_Free(b->zone_made);
    b->zone_made = made;
    b->zone = zone;
    b->next_loc = 0;
    b->next_tile = 0;
    b->next_model = 0;
    head = TASK_PARCEL_READ_ROOT(made, struct MadeZone);
    add_facts(b, &head->facts);
    ToriDraw_WireIn(
        &b->in, TASK_PARCEL_READ_AT(made, head->bytes, uint8_t), (size_t)head->bytes_size);
    ToriDraw_WireGet(&b->in, &of, sizeof(of));
    assert(of.zone == zone);
    (void)ToriDraw_WireTake(&b->in, (size_t)of.models * sizeof(int32_t));
}

uint64_t
RegionBuild_ZoneContent(struct RegionBuild const* b)
{
    assert(b);
    assert(b->zone_made);
    return TASK_PARCEL_READ_ROOT(b->zone_made, struct MadeZone)->content;
}

/* Every model of the bytes is taken here. `vertices`: those that came with it, or NULL. */
static struct ToriDraw_ModelHandle
next_model(
    struct RegionBuild* b,
    struct ToriDraw_Scene* drawn,
    void const** vertices)
{
    struct MadeZone const* const head = TASK_PARCEL_READ_ROOT(b->zone_made, struct MadeZone);
    int const at = b->next_model++;

    *vertices = NULL;
    if( head->vertices )
    {
        int32_t const* const from =
            TASK_PARCEL_READ_AT(b->zone_made, head->vertices_from, int32_t) + at;

        if( from[1] > from[0] )
            *vertices = TASK_PARCEL_READ_AT(b->zone_made, head->vertices, uint8_t) + from[0];
    }
    return ZoneModels_ReadNext(&b->in, drawn);
}

int
RegionBuild_ZoneNext(
    struct RegionBuild* b,
    struct ToriDraw_Scene* drawn,
    struct ZoneThing out[ZONE_PIECE])
{
    int const locs = RegionBuild_LocCount(b, b->zone);
    int const side = RegionBuild_Head(b)->side;
    int count = 0;
    struct ToriMem_Scope scope;

    assert(b->installed);
    if( b->next_tile == ZONE_TILES )
    {
        assert(b->in.at == b->in.size);
        return -1;
    }
    scope = ToriMem_ScopeEnter(ToriMem_Scene());
    for( int read = 0; read < ZONE_PIECE && b->next_loc < locs; read++, b->next_loc++ )
    {
        struct MadeLoc const* const loc = loc_at(b, b->zone, b->next_loc);
        void const* vertices;
        struct ToriDraw_ModelHandle const model = next_model(b, drawn, &vertices);

        /* The model of one that plays a sequence was made for its neighbours' light alone.
         * Another may be missing in the cache. */
        if( loc->sequence >= 0 )
            ToriDraw_ModelHandleFree(model);
        else if( model.kind != TORIDRAWMK_NONE )
        {
            out[count++] = (struct ZoneThing){
                .loc = b->next_loc,
                .tile = -1,
                .model = model,
                .place = loc->place,
                .baked = vertices,
            };
        }
    }
    /* Then the ground, in the order level, z, x. */
    for( ; b->next_loc == locs && b->next_tile < ZONE_TILES && count < ZONE_PIECE; b->next_tile++ )
    {
        int const x = b->zone % side * 8 + b->next_tile % 8;
        int const z = b->zone / side * 8 + b->next_tile / 8 % 8;

        struct ToriDraw_ModelHandle model;
        void const* vertices;

        if( World_TerrainElementAt(b->world, x, z, b->next_tile / 64) < 0 )
            continue;
        model = next_model(b, drawn, &vertices);
        out[count++] = (struct ZoneThing){
            .loc = -1,
            .tile = b->next_tile,
            .model = model,
            .place = { .x = (b->world->_base_tile_x + x) * 128,
                      .z = (b->world->_base_tile_z + z) * 128 },
            .baked = vertices,
        };
    }
    ToriMem_ScopeLeave(scope);
    return count;
}

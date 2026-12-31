#include "mem/torirs_mem.h"
#include "world/world.h"
#include "worldbuilder/build_internal.h"

#include <assert.h>
#include <string.h>

/* Of v3's reader's units, in one piece: about what a phone does in half a millisecond. */
#define UNITS_A_PIECE 48

struct RegionBuild*
RegionBuild_New(struct TaskParcel* made)
{
    struct RegionBuild* const b = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*b));

    assert(b);
    assert(made);
    b->parcel = made;
    b->facts = RegionBuild_GetHeader(b)->facts;
    b->world = World_New();
    return b;
}

void
RegionBuild_Free(struct RegionBuild* b)
{
    if( !b )
        return;
    RegionBuild_FreePreviousMap(b);
    TaskParcel_Free(b->zone_parcel);
    TaskParcel_Free(b->parcel);
    ToriMem_Free(ToriMem_Scene(), b);
}

/* An empty map of that size, and the bytes looked over. */
static void
begin_reading(struct RegionBuild* b)
{
    struct BuiltRegion const* const head = RegionBuild_GetHeader(b);
    struct ToriDraw_WireIn in;

    World_ResetScene(b->world, head->zone_x, head->zone_z, head->scene_size);
    ToriDraw_WireIn(
        &in, TASK_PARCEL_READ_AT(b->parcel, head->bytes, uint8_t), (size_t)head->bytes_size);
    World_WireReader_Begin(&b->world_reader, &in);
    b->painter_grid = in;
    b->world_units_left = World_WireReader_Units(&b->world_reader);
    b->reading_begun = true;
}

bool
RegionBuild_Step(struct RegionBuild* b)
{
    uint32_t units;

    assert(b);
    if( !b->reading_begun )
    {
        begin_reading(b);
        return false;
    }
    units = b->world_units_left < UNITS_A_PIECE ? b->world_units_left : UNITS_A_PIECE;
    World_WireReader_Read(&b->world_reader, b->world, NULL, units);
    b->world_units_left -= units;
    if( b->world_units_left > 0 )
        return false;
    World_WireReader_End(&b->world_reader, b->world);
    return true;
}

struct World*
RegionBuild_World(struct RegionBuild* b)
{
    assert(b);
    assert(b->reading_begun);
    assert(b->world_units_left == 0);
    assert(!b->installed);
    return b->world;
}

struct ToriDraw_WireIn
RegionBuild_PainterGrid(struct RegionBuild const* b)
{
    assert(b);
    assert(b->reading_begun);
    return b->painter_grid;
}

void
RegionBuild_SetInstalled(
    struct RegionBuild* b,
    struct World* live)
{
    assert(b);
    assert(live);
    assert(!b->installed);
    b->installed = true;
    b->old_map = b->world;
    b->world = live;
}

void
RegionBuild_FreePreviousMap(struct RegionBuild* b)
{
    World_Free(b->installed ? b->old_map : b->world);
    if( b->installed )
        b->old_map = NULL;
}

struct RS_LocChange*
RegionBuild_TakeMultilocs(
    struct RegionBuild* b,
    int* out_count)
{
    struct BuiltRegion const* const head = RegionBuild_GetHeader(b);
    size_t const size = (size_t)head->multiloc_count * sizeof(struct RS_LocChange);
    struct RS_LocChange* const taken = ToriMem_Alloc(ToriMem_Scene(), size + 1);

    assert(taken);
    memcpy(taken, TASK_PARCEL_READ_AT(b->parcel, head->multilocs, void), size);
    *out_count = head->multiloc_count;
    return taken;
}

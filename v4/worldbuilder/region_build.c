#include "mem/torirs_mem.h"
#include "toridraw_brightness.h"
#include "world/map/minimap.h"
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
    ToriDraw_WireIn(&in, BuiltRegion_GetMapBytes(b->parcel), (size_t)head->bytes_size);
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
    if( !ToriDraw_IsBrightnessDefault() )
        minimap_palette_change_levels(b->world->minimap, g_toridraw_brightness_levels);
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
RegionBuild_FreeMapBytes(struct RegionBuild* b)
{
    struct BuiltRegion const* const old = RegionBuild_GetHeader(b);
    struct BuiltRegion head = *old;
    size_t const firsts = (size_t)(old->side * old->side + 1) * sizeof(int32_t);
    size_t const locs = (size_t)old->loc_count * sizeof(struct BuiltLoc);
    size_t const multilocs = (size_t)old->multiloc_count * sizeof(struct RS_LocChange);
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct TaskParcel* kept;

    assert(b->reading_begun);
    assert(b->world_units_left == 0);
    head.zone_first = TaskLayout_Add(&layout, firsts);
    head.locs = TaskLayout_Add(&layout, locs);
    head.multilocs = TaskLayout_Add(&layout, multilocs);
    head.bytes = 0;
    head.bytes_size = 0;
    kept = TaskParcel_New(&layout);
    TaskParcel_Write(kept, at, &head, sizeof(head));
    TaskParcel_Write(
        kept, head.zone_first, TASK_PARCEL_READ_AT(b->parcel, old->zone_first, void), firsts);
    TaskParcel_Write(kept, head.locs, TASK_PARCEL_READ_AT(b->parcel, old->locs, void), locs);
    TaskParcel_Write(
        kept, head.multilocs, TASK_PARCEL_READ_AT(b->parcel, old->multilocs, void), multilocs);
    TaskParcel_Free(b->parcel);
    b->parcel = kept;
    b->painter_grid = (struct ToriDraw_WireIn){ 0 };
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
    b->previous_map = b->world;
    b->world = live;
}

void
RegionBuild_FreePreviousMap(struct RegionBuild* b)
{
    World_Free(b->installed ? b->previous_map : b->world);
    if( b->installed )
        b->previous_map = NULL;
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

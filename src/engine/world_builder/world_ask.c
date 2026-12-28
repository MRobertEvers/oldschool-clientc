#include "engine/world_builder/world_ask.h"

#include "coop/kinds/coop_world.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

/* ---- filled in ------------------------------------------------------------- */

static void
take_squares(
    struct WorldAsk* ask,
    int const* squares_xz,
    int square_count)
{
    assert(squares_xz);
    assert(square_count > 0);
    assert(square_count <= CACHE_LIBRARY_SQUARES_MAX);
    ask->square_count = square_count;
    memcpy(ask->squares, squares_xz, (size_t)square_count * 2 * sizeof(ask->squares[0]));
}

/* The smallest square of map squares that holds the listed ones, as
 * World_ResetSceneChunkList makes it. */
static struct WorldStreamWindow
squares_window(struct WorldAsk const* ask)
{
    int x0 = ask->squares[0];
    int z0 = ask->squares[1];
    int x1 = x0;
    int z1 = z0;
    int side;

    assert(ask->square_count > 0);
    for( int i = 1; i < ask->square_count; i++ )
    {
        int const x = ask->squares[i * 2];
        int const z = ask->squares[i * 2 + 1];

        x0 = x < x0 ? x : x0;
        z0 = z < z0 ? z : z0;
        x1 = x > x1 ? x : x1;
        z1 = z > z1 ? z : z1;
    }
    side = x1 - x0 > z1 - z0 ? x1 - x0 + 1 : z1 - z0 + 1;
    return (struct WorldStreamWindow){ x0 * 8, z0 * 8, side * 8 };
}

void
WorldAsk_Centre(
    struct WorldAsk* ask,
    int zone_x,
    int zone_z,
    int scene_size,
    int const* squares_xz,
    int square_count,
    int32_t const* templates)
{
    assert(ask);
    assert(zone_x >= 0);
    assert(zone_z >= 0);
    assert(scene_size > 0);
    assert(scene_size % 8 == 0);
    ask->kind = templates ? WORLD_BUILD_INSTANCE : WORLD_BUILD_CENTERZONE;
    ask->zone_x = zone_x;
    ask->zone_z = zone_z;
    ask->scene_size = scene_size;
    take_squares(ask, squares_xz, square_count);
    if( templates )
        memcpy(ask->templates, templates, sizeof(ask->templates));
}

void
WorldAsk_Squares(
    struct WorldAsk* ask,
    int const* squares_xz,
    int square_count)
{
    assert(ask);
    ask->kind = WORLD_BUILD_CHUNKLIST;
    ask->zone_x = -1;
    ask->zone_z = -1;
    take_squares(ask, squares_xz, square_count);
    ask->scene_size = squares_window(ask).side * 8;
}

void
WorldAsk_TakeVarps(
    struct WorldAsk* ask,
    struct VarPManager const* live)
{
    size_t bytes;

    assert(ask);
    assert(live);
    assert(!ask->varps.var);
    bytes = (size_t)live->varp_count * sizeof(int);
    /* What a build reads: the values, and the tables that say where a varbit is
     * (VarPManager_ResolveTransform). Nothing writes through it. */
    ask->varps = *live;
    ask->varps.var_serv = NULL;
    ask->varps.var_long = NULL;
    ask->varps.var_long_serv = NULL;
    ask->varps.var_long_set = NULL;
    ask->varps.var_long_count = 0;
    ask->varps.change_fn = NULL;
    ask->varps.change_userdata = NULL;
    ask->varps.server_update_fn = NULL;
    ask->varps.server_update_userdata = NULL;
    ask->varps.var = ToriMem_Alloc(ToriMem_Scene(), bytes + 1u);
    assert(ask->varps.var);
    if( bytes > 0u )
        memcpy(ask->varps.var, live->var, bytes);
}

void
WorldAsk_Clear(struct WorldAsk* ask)
{
    assert(ask);
    ToriMem_Free(ToriMem_Scene(), ask->varps.var);
    memset(ask, 0, sizeof(*ask));
}

void
WorldAsk_Move(
    struct WorldAsk* to,
    struct WorldAsk* from)
{
    assert(to);
    assert(from);
    assert(to->kind == WORLD_BUILD_NONE);
    assert(from->kind != WORLD_BUILD_NONE);
    *to = *from;
    memset(from, 0, sizeof(*from));
}

/* ---- what it says ---------------------------------------------------------- */

void
WorldAsk_Again(
    struct WorldAsk* ask,
    struct WorldAsk const* from)
{
    assert(ask);
    assert(from);
    assert(!ask->varps.var);
    *ask = *from;
    memset(&ask->varps, 0, sizeof(ask->varps));
}

struct WorldStreamWindow
WorldAsk_Window(struct WorldAsk const* ask)
{
    assert(ask);
    assert(ask->kind != WORLD_BUILD_NONE);
    if( ask->kind == WORLD_BUILD_CHUNKLIST )
        return squares_window(ask);
    /* World_ResetScene's. */
    return (struct WorldStreamWindow){ ask->zone_x - ask->scene_size / 16,
                                       ask->zone_z - ask->scene_size / 16,
                                       ask->scene_size / 8 };
}

void
WorldAsk_Rules(
    struct WorldAsk const* ask,
    struct WorldBuilder* builder)
{
    assert(ask);
    assert(builder);
    builder->lowmem = ask->lowmem;
    builder->lowmem_level = ask->lowmem_level;
    builder->loc_occluders_off = ask->loc_occluders_off;
    builder->ground_decor_blocks_inactive = ask->ground_decor_blocks_inactive;
}

/* ---- the parcel ------------------------------------------------------------ */

static void
put_varps(
    struct CoopParcel* parcel,
    struct CoopWorldWindow const* head,
    struct VarPManager const* varps)
{
    struct CoopWorldVarbit* const varbits =
        COOP_PARCEL_AT(parcel, head->varbits, struct CoopWorldVarbit);

    for( int i = 0; i < varps->varp_count; i++ )
        COOP_PARCEL_AT(parcel, head->varps, int32_t)[i] = varps->var[i];
    if( varps->varp_high_count > 0 )
        CoopParcel_Write(
            parcel,
            head->varp_high,
            varps->varp_high_ids,
            (size_t)varps->varp_high_count * sizeof(int32_t));
    for( int i = 0; i < varps->varbit_count; i++ )
        varbits[i] = (struct CoopWorldVarbit){
            varps->varbit_types[i].basevar,
            varps->varbit_types[i].startbit,
            varps->varbit_types[i].endbit,
        };
}

struct CoopParcel*
WorldAsk_Parcel(
    struct WorldAsk const* ask,
    struct CacheLibraryCache const* cache)
{
    struct VarPManager const* varps;
    struct CoopWorldWindow head = { 0 };
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));
    struct CoopParcel* parcel;

    assert(ask);
    assert(cache);
    assert(ask->kind != WORLD_BUILD_NONE);
    varps = &ask->varps;
    head.need = (struct CacheLibraryNeed){ .cache = *cache,
                                           .what = CACHE_LIBRARY_WINDOW,
                                           .zone_x = ask->zone_x,
                                           .zone_z = ask->zone_z,
                                           .scene_size = ask->scene_size,
                                           .square_count = ask->square_count,
                                           .instance = ask->kind == WORLD_BUILD_INSTANCE };
    for( int i = 0; i < ask->square_count * 2; i++ )
        head.need.squares[i] = ask->squares[i];
    _Static_assert(
        sizeof(head.need.templates) == sizeof(ask->templates), "the grid travels whole");
    memcpy(head.need.templates, ask->templates, sizeof(ask->templates));
    head.kind = ask->kind;
    head.lowmem = ask->lowmem;
    head.lowmem_level = ask->lowmem_level;
    head.loc_occluders_off = ask->loc_occluders_off;
    head.ground_decor_blocks_inactive = ask->ground_decor_blocks_inactive;
    head.varp_count = varps->varp_count;
    head.varp_direct_count = varps->varp_direct_count;
    head.varp_high_count = varps->varp_high_count;
    head.varbit_count = varps->varbit_count;
    _Static_assert(sizeof(head.readbit) == sizeof(varps->readbit), "the masks travel whole");
    memcpy(head.readbit, varps->readbit, sizeof(head.readbit));
    head.varps = CoopLayout_Add(&layout, (size_t)varps->varp_count * sizeof(int32_t));
    head.varp_high = CoopLayout_Add(&layout, (size_t)varps->varp_high_count * sizeof(int32_t));
    head.varbits =
        CoopLayout_Add(&layout, (size_t)varps->varbit_count * sizeof(struct CoopWorldVarbit));
    parcel = CoopParcel_New(&layout);
    CoopParcel_Write(parcel, at, &head, sizeof(head));
    put_varps(parcel, &head, varps);
    return parcel;
}

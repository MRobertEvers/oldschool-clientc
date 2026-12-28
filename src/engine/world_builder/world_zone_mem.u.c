#ifndef WORLD_ZONE_MEM_U_C
#define WORLD_ZONE_MEM_U_C

#include "world_builder.h"

#include "mem/torirs_mem.h"

/*
 * Whose memory a scene's models are in. What one placement or one tile alone
 * draws is its ZONE's: an arena a zone, sealed when the zone is finished, so
 * it ends when the last of the zone's elements lets its model go
 * (ToriMem_ArenaSeal) -- whichever window, of whichever rebuild, that zone was
 * still drawn in. What placements share -- models lent whole, faces, lit
 * colours -- is the scene heap's, a block at a time: it goes with its last
 * holder, in any zone of any window.
 *
 * The editor's builds have no zones of their own (EDIT keeps maps and captures
 * across bakes), nor has a loc that changes while it is drawn: the scene heap.
 */

struct WorldMemScope
{
    int entered;
    struct ToriMem_Scope scope;
};

static void
world_zone_mem_begin(
    struct WorldBuilder* builder,
    int scene_size)
{
    struct WorldBuildZones* z = &builder->zones;
    int const size = (scene_size + 7) / 8;

    assert(!z->mem);
    z->mem = ToriMem_Calloc(ToriMem_Scene(), (size_t)(size * size), sizeof(*z->mem));
    assert(z->mem);
    z->mem_size = size;
}

/* Nothing more is made for zone `zone`. */
static void
world_zone_mem_seal(
    struct WorldBuildZones* z,
    int zone)
{
    if( !z->mem || !z->mem[zone] )
        return;
    ToriMem_ArenaSeal(z->mem[zone]);
    z->mem[zone] = NULL;
}

static void
world_zone_mem_release(struct WorldBuildZones* z)
{
    for( int zone = 0; z->mem && zone < z->mem_size * z->mem_size; zone++ )
        world_zone_mem_seal(z, zone);
    ToriMem_Free(ToriMem_Scene(), z->mem);
    z->mem = NULL;
}

/* Allocate for zone `zone` alone. */
static struct WorldMemScope
world_zone_scope(
    struct WorldBuilder* builder,
    int zone)
{
    struct WorldBuildZones* z = &builder->zones;
    struct WorldMemScope s = { 0 };

    if( !z->mem )
    {
        if( builder->edit )
            return s;
        s.entered = 1;
        s.scope = ToriMem_ScopeEnter(ToriMem_Scene());
        return s;
    }
    assert(zone >= 0);
    assert(zone < z->mem_size * z->mem_size);
    if( !z->mem[zone] )
    {
        z->mem[zone] = ToriMem_ArenaNew("zone", ToriMem_Worlds(), 0);
        ToriMem_ArenaRecycle(z->mem[zone]);
    }
    s.entered = 1;
    s.scope = ToriMem_ScopeEnter(z->mem[zone]);
    return s;
}

/* Allocate for whoever will hold it. */
static struct WorldMemScope
world_shared_scope(struct WorldBuilder* builder)
{
    struct WorldMemScope s = { 0 };

    if( builder->edit )
        return s;
    s.entered = 1;
    s.scope = ToriMem_ScopeEnter(ToriMem_Scene());
    return s;
}

static void
world_mem_scope_leave(struct WorldMemScope s)
{
    if( s.entered )
        ToriMem_ScopeLeave(s.scope);
}

/*
 * The generation of the configs the shared models were made from. Two windows
 * share a model only when both were built from the same: a build in place
 * starts a new one, for it is how an edited or reloaded config is shown, and so
 * does a config that is dropped (WorldBuilder_SharedModelsForget).
 */
static _Thread_local uint32_t g_wb_model_generation = 1;

static int64_t
world_shared_key(int64_t key)
{
    /* The low 40 bits are the key's (scenery_model_key). */
    return key | ((int64_t)(g_wb_model_generation & 0xFFFFu) << 40);
}

void
WorldBuilder_SharedModelsForget(void)
{
    g_wb_model_generation++;
}

#endif

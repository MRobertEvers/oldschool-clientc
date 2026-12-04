#include "entity_registry.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

void
World_EntityRegistryInit(
    struct World_EntityRegistry* reg,
    int initial_cap)
{
    assert(reg);
    memset(reg, 0, sizeof(*reg));
    if( initial_cap <= 0 )
        initial_cap = WORLD_ENTITY_REGISTRY_INITIAL_CAP;
    reg->cap = initial_cap;
    reg->records = ToriMem_Calloc(ToriMem_Scene(), (size_t)initial_cap, sizeof(*reg->records));
    assert(reg->records);
}

void
World_EntityRegistryFree(struct World_EntityRegistry* reg)
{
    if( !reg )
        return;
    ToriMem_Free(ToriMem_Scene(), reg->records);
    for( int k = 0; k < WORLD_ENTITY_REGISTRY_KINDS; k++ )
    {
        ToriMem_Free(ToriMem_Scene(), reg->slot_index[k]);
        reg->slot_index[k] = NULL;
        reg->slot_cap[k] = 0;
    }
    reg->records = NULL;
    reg->count = 0;
    reg->cap = 0;
}

/* The table cell of `entity_id`'s slot, or NULL when its kind's table has
 * never reached that slot (nothing of it is registered). */
static uint16_t*
registry_cell(
    struct World_EntityRegistry const* reg,
    int entity_id)
{
    int const kind = WORLD_ENTITY_KIND_OF(entity_id);
    int const slot = WORLD_ENTITY_INDEX_OF(entity_id);

    assert(kind < WORLD_ENTITY_REGISTRY_KINDS);
    if( slot >= reg->slot_cap[kind] )
        return NULL;
    return &reg->slot_index[kind][slot];
}

/* The cell, growing its kind's table to hold the slot. */
static uint16_t*
registry_cell_grow(
    struct World_EntityRegistry* reg,
    int entity_id)
{
    int const kind = WORLD_ENTITY_KIND_OF(entity_id);
    int const slot = WORLD_ENTITY_INDEX_OF(entity_id);

    assert(kind < WORLD_ENTITY_REGISTRY_KINDS);
    if( slot >= reg->slot_cap[kind] )
    {
        int const old_cap = reg->slot_cap[kind];
        int new_cap = old_cap ? old_cap : 256;
        uint16_t* grown;

        while( new_cap <= slot )
            new_cap *= 2;
        grown = ToriMem_Realloc(
            ToriMem_Scene(), reg->slot_index[kind], (size_t)new_cap * sizeof(*grown));
        assert(grown);
        memset(grown + old_cap, 0, (size_t)(new_cap - old_cap) * sizeof(*grown));
        reg->slot_index[kind] = grown;
        reg->slot_cap[kind] = new_cap;
    }
    return &reg->slot_index[kind][slot];
}

struct World_EntityRecord*
World_EntityRegistryFind(
    struct World_EntityRegistry* reg,
    int entity_id)
{
    uint16_t const* cell;

    assert(reg);
    cell = registry_cell(reg, entity_id);
    if( !cell || *cell == 0 )
        return NULL;
    assert(*cell <= reg->count);
    assert(reg->records[*cell - 1].entity_id == entity_id);
    return &reg->records[*cell - 1];
}

struct World_EntityRecord const*
World_EntityRegistryFindConst(
    struct World_EntityRegistry const* reg,
    int entity_id)
{
    return World_EntityRegistryFind((struct World_EntityRegistry*)reg, entity_id);
}

bool
World_EntityRegistryRegister(
    struct World_EntityRegistry* reg,
    int entity_id,
    int element_id,
    int world_index)
{
    struct World_EntityRecord* existing;
    uint16_t* cell;

    assert(reg);

    existing = World_EntityRegistryFind(reg, entity_id);
    if( existing )
    {
        existing->element_id = element_id;
        existing->world_index = world_index;
        return true;
    }

    if( reg->count >= reg->cap )
    {
        int new_cap = reg->cap ? reg->cap * 2 : WORLD_ENTITY_REGISTRY_INITIAL_CAP;
        struct World_EntityRecord* grown =
            ToriMem_Realloc(ToriMem_Scene(), reg->records, (size_t)new_cap * sizeof(*grown));
        assert(grown);
        reg->records = grown;
        reg->cap = new_cap;
    }
    /* The cell holds index + 1 in 16 bits. */
    assert(reg->count < 0xFFFF);

    cell = registry_cell_grow(reg, entity_id);
    reg->records[reg->count++] = (struct World_EntityRecord){
        .entity_id = entity_id,
        .element_id = element_id,
        .world_index = world_index,
    };
    *cell = (uint16_t)reg->count;
    return true;
}

void
World_EntityRegistryRemove(
    struct World_EntityRegistry* reg,
    int entity_id)
{
    uint16_t* cell;
    int index;
    int last;

    assert(reg);
    cell = registry_cell(reg, entity_id);
    if( !cell || *cell == 0 )
        return;
    index = *cell - 1;
    last = reg->count - 1;
    *cell = 0;
    if( index != last )
    {
        uint16_t* moved_cell;

        reg->records[index] = reg->records[last];
        moved_cell = registry_cell(reg, reg->records[index].entity_id);
        assert(moved_cell);
        assert(*moved_cell == (uint16_t)(last + 1));
        *moved_cell = (uint16_t)(index + 1);
    }
    reg->count--;
}

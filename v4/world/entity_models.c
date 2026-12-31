#include "world/entity_models.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

void
EntityModels_Free(struct EntityModels* l)
{
    assert(l);
    ToriMem_Free(ToriMem_Scene(), l->rows);
    ToriMem_Free(ToriMem_Scene(), l->entities);
    ToriMem_Free(ToriMem_Scene(), l->unused);
    ToriMem_Free(ToriMem_Scene(), l->waiting);
    memset(l, 0, sizeof(*l));
}

/* EntityIds count up, so neighbours are far apart by this. */
static int
hash_row(
    struct EntityModels const* l,
    int entity)
{
    return (int)(((uint32_t)entity * 2654435769u) >> 8) & (l->row_count - 1);
}

/* Its row, or the free one where it would be. */
static struct EntityModel*
find_row(
    struct EntityModels const* l,
    int entity)
{
    int at = hash_row(l, entity);

    while( l->rows[at].entity && l->rows[at].entity != entity )
        at = (at + 1) & (l->row_count - 1);
    return &l->rows[at];
}

struct EntityModel*
EntityModels_FindModel(
    struct EntityModels const* l,
    int entity)
{
    struct EntityModel* look;

    assert(l);
    assert(entity > 0);
    if( l->row_count == 0 )
        return NULL;
    look = find_row(l, entity);
    return look->entity ? look : NULL;
}

struct EntityModel*
EntityModels_FindByNumber(
    struct EntityModels const* l,
    int number)
{
    assert(l);
    assert(number > 0);
    assert(number < l->number_count);
    assert(l->entities[number] > 0);
    return find_row(l, l->entities[number]);
}

static int
allocate_number(
    struct EntityModels* l,
    int entity)
{
    int number = l->free_number;

    if( number == 0 )
    {
        int const from = l->number_count ? l->number_count : 1;

        l->number_count = l->number_count ? l->number_count * 2 : 256;
        l->entities =
            ToriMem_Realloc(ToriMem_Scene(), l->entities, (size_t)l->number_count * sizeof(int));
        assert(l->entities);
        for( int i = from; i < l->number_count; i++ )
            l->entities[i] = i + 1 < l->number_count ? -(i + 1) : 0;
        number = from;
    }
    l->free_number = -l->entities[number];
    l->entities[number] = entity;
    return number;
}

static void
release_number(
    struct EntityModels* l,
    int number)
{
    l->entities[number] = -l->free_number;
    l->free_number = number;
}

static void
grow_rows(struct EntityModels* l)
{
    struct EntityModels larger = *l;

    larger.row_count = l->row_count ? l->row_count * 2 : 256;
    larger.rows = ToriMem_Calloc(ToriMem_Scene(), (size_t)larger.row_count, sizeof(*larger.rows));
    assert(larger.rows);
    for( int i = 0; i < l->row_count; i++ )
        if( l->rows[i].entity )
            *find_row(&larger, l->rows[i].entity) = l->rows[i];
    ToriMem_Free(ToriMem_Scene(), l->rows);
    *l = larger;
}

static void
add_unused(
    struct EntityModels* l,
    int id,
    bool thing)
{
    if( id == 0 )
        return;
    if( l->unused_count == l->unused_capacity )
    {
        l->unused_capacity = l->unused_capacity ? l->unused_capacity * 2 : 64;
        l->unused = ToriMem_Realloc(
            ToriMem_Scene(), l->unused, (size_t)l->unused_capacity * sizeof(*l->unused));
        assert(l->unused);
    }
    l->unused[l->unused_count++] = (struct EntityModelUnused){ id, thing };
}

static void
add_waiting(
    struct EntityModels* l,
    struct EntityModel* look)
{
    if( look->is_waiting || !look->requested_asset || look->requested_asset == look->shown_asset )
        return;
    if( l->waiting_count == l->waiting_capacity )
    {
        l->waiting_capacity = l->waiting_capacity ? l->waiting_capacity * 2 : 64;
        l->waiting = ToriMem_Realloc(
            ToriMem_Scene(), l->waiting, (size_t)l->waiting_capacity * sizeof(*l->waiting));
        assert(l->waiting);
    }
    look->is_waiting = true;
    l->waiting[l->waiting_count++] = look->entity;
}

void
EntityModels_RequestModel(
    struct EntityModels* l,
    int entity,
    int asset)
{
    struct EntityModel* look;

    assert(l);
    assert(entity > 0);
    assert(asset >= 0);
    if( l->used * 2 >= l->row_count )
        grow_rows(l);
    look = find_row(l, entity);
    if( look->entity == 0 )
    {
        l->used++;
        look->entity = entity;
        look->number = allocate_number(l, entity);
    }
    /* The one that is shown stays, and with it its lock. */
    if( look->requested_asset != look->shown_asset )
        add_unused(l, look->requested_asset, false);
    look->requested_asset = asset;
    if( asset == look->shown_asset )
        add_unused(l, asset, false); /* it is locked twice now */
    add_waiting(l, look);
}

void
EntityModels_ShowLoaded(
    struct EntityModels* l,
    int asset,
    int height,
    int reach)
{
    int count = 0;

    assert(l);
    assert(asset > 0);
    for( int i = 0; i < l->waiting_count; i++ )
    {
        struct EntityModel* const look = EntityModels_FindModel(l, l->waiting[i]);

        if( !look )
            continue;
        if( look->requested_asset == asset && look->shown_asset != asset )
        {
            add_unused(l, look->shown_asset, false);
            look->shown_asset = asset;
            look->height = height;
            look->radius = reach;
        }
        look->is_waiting = look->requested_asset && look->requested_asset != look->shown_asset;
        if( look->is_waiting )
            l->waiting[count++] = look->entity;
    }
    l->waiting_count = count;
}

/* Whoever stands behind it because it was here moves up. */
static void
remove_row(
    struct EntityModels* l,
    struct EntityModel* look)
{
    int hole = (int)(look - l->rows);

    for( int at = (hole + 1) & (l->row_count - 1); l->rows[at].entity;
         at = (at + 1) & (l->row_count - 1) )
        if( ((at - hash_row(l, l->rows[at].entity)) & (l->row_count - 1)) >=
            ((at - hole) & (l->row_count - 1)) )
        {
            l->rows[hole] = l->rows[at];
            hole = at;
        }
    l->rows[hole] = (struct EntityModel){ 0 };
    l->used--;
}

void
EntityModels_MoveToEntity(
    struct EntityModels* l,
    int from,
    int to)
{
    struct EntityModel* const look = EntityModels_FindModel(l, from);
    struct EntityModel was;

    assert(!EntityModels_FindModel(l, to));
    if( !look )
        return;
    was = *look;
    remove_row(l, look);
    was.entity = to;
    was.is_waiting = false; /* it was `from` that did */
    l->entities[was.number] = to;
    *find_row(l, to) = was;
    l->used++;
    add_waiting(l, find_row(l, to));
}

void
EntityModels_RemoveModel(
    struct EntityModels* l,
    int entity)
{
    struct EntityModel* const look = EntityModels_FindModel(l, entity);

    if( !look )
        return;
    add_unused(l, look->instance, true);
    add_unused(l, look->shown_asset, false);
    if( look->requested_asset != look->shown_asset )
        add_unused(l, look->requested_asset, false);
    release_number(l, look->number);
    remove_row(l, look);
}

bool
EntityModels_TakeUnused(
    struct EntityModels* l,
    struct EntityModelUnused* out)
{
    assert(l);
    assert(out);
    if( l->unused_count == 0 )
        return false;
    *out = l->unused[--l->unused_count];
    return true;
}

#include "world/looks.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

void
Looks_Free(struct Looks* l)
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
row_of(
    struct Looks const* l,
    int entity)
{
    return (int)(((uint32_t)entity * 2654435769u) >> 8) & (l->row_count - 1);
}

/* Its row, or the free one where it would be. */
static struct WorldLook*
find(
    struct Looks const* l,
    int entity)
{
    int at = row_of(l, entity);

    while( l->rows[at].entity && l->rows[at].entity != entity )
        at = (at + 1) & (l->row_count - 1);
    return &l->rows[at];
}

struct WorldLook*
Looks_Find(
    struct Looks const* l,
    int entity)
{
    struct WorldLook* look;

    assert(l);
    assert(entity > 0);
    if( l->row_count == 0 )
        return NULL;
    look = find(l, entity);
    return look->entity ? look : NULL;
}

struct WorldLook*
Looks_ByNumber(
    struct Looks const* l,
    int number)
{
    assert(l);
    assert(number > 0);
    assert(number < l->number_count);
    assert(l->entities[number] > 0);
    return find(l, l->entities[number]);
}

static int
take_number(
    struct Looks* l,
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
free_number(
    struct Looks* l,
    int number)
{
    l->entities[number] = -l->free_number;
    l->free_number = number;
}

static void
grow(struct Looks* l)
{
    struct Looks larger = *l;

    larger.row_count = l->row_count ? l->row_count * 2 : 256;
    larger.rows = ToriMem_Calloc(ToriMem_Scene(), (size_t)larger.row_count, sizeof(*larger.rows));
    assert(larger.rows);
    for( int i = 0; i < l->row_count; i++ )
        if( l->rows[i].entity )
            *find(&larger, l->rows[i].entity) = l->rows[i];
    ToriMem_Free(ToriMem_Scene(), l->rows);
    *l = larger;
}

static void
hand_back(
    struct Looks* l,
    int id,
    bool thing)
{
    if( id == 0 )
        return;
    if( l->unused_count == l->unused_cap )
    {
        l->unused_cap = l->unused_cap ? l->unused_cap * 2 : 64;
        l->unused =
            ToriMem_Realloc(ToriMem_Scene(), l->unused, (size_t)l->unused_cap * sizeof(*l->unused));
        assert(l->unused);
    }
    l->unused[l->unused_count++] = (struct LookUnused){ id, thing };
}

static void
wait_for_wanted(
    struct Looks* l,
    struct WorldLook* look)
{
    if( look->waits || !look->wanted || look->wanted == look->shown )
        return;
    if( l->waiting_count == l->waiting_cap )
    {
        l->waiting_cap = l->waiting_cap ? l->waiting_cap * 2 : 64;
        l->waiting = ToriMem_Realloc(
            ToriMem_Scene(), l->waiting, (size_t)l->waiting_cap * sizeof(*l->waiting));
        assert(l->waiting);
    }
    look->waits = true;
    l->waiting[l->waiting_count++] = look->entity;
}

void
Looks_SetWanted(
    struct Looks* l,
    int entity,
    int asset)
{
    struct WorldLook* look;

    assert(l);
    assert(entity > 0);
    assert(asset >= 0);
    if( l->used * 2 >= l->row_count )
        grow(l);
    look = find(l, entity);
    if( look->entity == 0 )
    {
        l->used++;
        look->entity = entity;
        look->number = take_number(l, entity);
    }
    /* The one that is shown stays, and with it its lock. */
    if( look->wanted != look->shown )
        hand_back(l, look->wanted, false);
    look->wanted = asset;
    if( asset == look->shown )
        hand_back(l, asset, false); /* it is locked twice now */
    wait_for_wanted(l, look);
}

void
Looks_ShowFilled(
    struct Looks* l,
    int asset,
    int height,
    int reach)
{
    int count = 0;

    assert(l);
    assert(asset > 0);
    for( int i = 0; i < l->waiting_count; i++ )
    {
        struct WorldLook* const look = Looks_Find(l, l->waiting[i]);

        if( !look )
            continue;
        if( look->wanted == asset && look->shown != asset )
        {
            hand_back(l, look->shown, false);
            look->shown = asset;
            look->height = height;
            look->reach = reach;
        }
        look->waits = look->wanted && look->wanted != look->shown;
        if( look->waits )
            l->waiting[count++] = look->entity;
    }
    l->waiting_count = count;
}

/* Whoever stands behind it because it was here moves up. */
static void
free_row(
    struct Looks* l,
    struct WorldLook* look)
{
    int hole = (int)(look - l->rows);

    for( int at = (hole + 1) & (l->row_count - 1); l->rows[at].entity;
         at = (at + 1) & (l->row_count - 1) )
        if( ((at - row_of(l, l->rows[at].entity)) & (l->row_count - 1)) >=
            ((at - hole) & (l->row_count - 1)) )
        {
            l->rows[hole] = l->rows[at];
            hole = at;
        }
    l->rows[hole] = (struct WorldLook){ 0 };
    l->used--;
}

void
Looks_Replace(
    struct Looks* l,
    int from,
    int to)
{
    struct WorldLook* const look = Looks_Find(l, from);
    struct WorldLook was;

    assert(!Looks_Find(l, to));
    if( !look )
        return;
    was = *look;
    free_row(l, look);
    was.entity = to;
    was.waits = false; /* it was `from` that did */
    l->entities[was.number] = to;
    *find(l, to) = was;
    l->used++;
    wait_for_wanted(l, find(l, to));
}

void
Looks_Remove(
    struct Looks* l,
    int entity)
{
    struct WorldLook* const look = Looks_Find(l, entity);

    if( !look )
        return;
    hand_back(l, look->thing, true);
    hand_back(l, look->shown, false);
    if( look->wanted != look->shown )
        hand_back(l, look->wanted, false);
    free_number(l, look->number);
    free_row(l, look);
}

bool
Looks_NextUnused(
    struct Looks* l,
    struct LookUnused* out)
{
    assert(l);
    assert(out);
    if( l->unused_count == 0 )
        return false;
    *out = l->unused[--l->unused_count];
    return true;
}

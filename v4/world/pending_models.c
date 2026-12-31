#include "world/pending_models.h"

#include "mem/torirs_mem.h"
#include "world/entities.h"
#include "world/world_internal.h"

#include <assert.h>
#include <string.h>

/* Room for one more row. */
static void*
grow_table(
    void* rows,
    int count,
    int* capacity,
    size_t row_size)
{
    if( count < *capacity )
        return rows;
    *capacity = *capacity ? *capacity * 2 : 8;
    rows = ToriMem_Realloc(ToriMem_Scene(), rows, (size_t)*capacity * row_size);
    assert(rows);
    return rows;
}

void
PendingModels_Free(struct PendingModels* p)
{
    assert(p);
    ToriMem_Free(ToriMem_Scene(), p->locs);
    ToriMem_Free(ToriMem_Scene(), p->hand_items);
    ToriMem_Free(ToriMem_Scene(), p->graphics);
    *p = (struct PendingModels){ 0 };
}

/* ---- locs ---- */

void
GameWorld_AddPendingLoc(
    struct GameWorld* w,
    struct PendingLoc const* loc)
{
    struct PendingModels* const p = &w->pending;

    assert(loc);
    p->locs = grow_table(p->locs, p->loc_count, &p->loc_capacity, sizeof(*p->locs));
    p->locs[p->loc_count++] = *loc;
}

void
GameWorld_SetPendingLocEntity(
    struct GameWorld* w,
    int from,
    int to)
{
    assert(w);
    for( int i = 0; i < w->pending.loc_count; i++ )
        if( w->pending.locs[i].entity == from )
        {
            w->pending.locs[i].entity = to;
            w->pending.locs[i].is_same_loc = false;
        }
}

struct PendingLoc const*
GameWorld_GetPendingLoc(
    struct GameWorld const* w,
    int index)
{
    assert(w);
    assert(index >= 0);
    return index < w->pending.loc_count ? &w->pending.locs[index] : NULL;
}

void
GameWorld_RemovePendingLoc(
    struct GameWorld* w,
    int index)
{
    struct PendingModels* const p = &w->pending;

    assert(index >= 0);
    assert(index < p->loc_count);
    p->loc_count--;
    memmove(
        p->locs + index, p->locs + index + 1, (size_t)(p->loc_count - index) * sizeof(*p->locs));
}

void
GameWorld_ClearPendingLocs(
    struct GameWorld* w,
    int view)
{
    int count = 0;

    for( int i = 0; i < w->pending.loc_count; i++ )
        if( w->pending.locs[i].view != view )
            w->pending.locs[count++] = w->pending.locs[i];
    w->pending.loc_count = count;
}

/* ---- hands ---- */

void
GameWorld_WatchHandItems(
    struct GameWorld* w,
    int pid,
    int sequence)
{
    struct PendingModels* const p = &w->pending;

    p->hand_items = grow_table(
        p->hand_items, p->hand_item_count, &p->hand_item_capacity, sizeof(*p->hand_items));
    p->hand_items[p->hand_item_count++] = (struct HandItems){ .pid = pid, .sequence = sequence };
}

struct WorldEntity_Player const*
GameWorld_NextHandItemsChange(
    struct GameWorld* w,
    int* at)
{
    struct PendingModels* const p = &w->pending;

    assert(at);
    for( int i = (*at < 0 ? p->hand_item_count : *at) - 1; i >= 0; i-- )
    {
        struct HandItems* const h = &p->hand_items[i];
        struct WorldEntity_Player const* const player = GameWorld_FindPlayer(w, h->pid);
        struct WorldEntityFacet_Animation const* const anim = player ? &player->animation : NULL;
        bool const has_sequence = anim && anim->primary.anim_id == h->sequence;
        bool const changed =
            player && h->is_held != (has_sequence && GameWorld_IsActionPlaying(anim));

        h->is_held ^= changed;
        if( !has_sequence && !(anim && anim->pending_set && anim->pending_anim_id == h->sequence) )
            *h = p->hand_items[--p->hand_item_count];
        if( !changed || player->transmog_npc_id >= 0 )
            continue;
        *at = i;
        return player;
    }
    *at = 0;
    return NULL;
}

/* ---- graphics ---- */

static int
find_graphic_row(
    struct GameWorld const* w,
    int graphic)
{
    assert(w);
    for( int i = 0; i < w->pending.graphic_count; i++ )
        if( w->pending.graphics[i].graphic == graphic )
            return i;
    return -1;
}

void
GameWorld_AddPendingGraphic(
    struct GameWorld* w,
    struct PendingGraphic const* pending)
{
    struct PendingModels* const p = &w->pending;

    assert(pending);
    assert(find_graphic_row(w, pending->graphic) < 0);
    p->graphics =
        grow_table(p->graphics, p->graphic_count, &p->graphic_capacity, sizeof(*p->graphics));
    p->graphics[p->graphic_count++] = *pending;
}

struct PendingGraphic const*
GameWorld_FindPendingGraphic(
    struct GameWorld const* w,
    int graphic)
{
    int const row = find_graphic_row(w, graphic);

    return row >= 0 ? &w->pending.graphics[row] : NULL;
}

void
GameWorld_RemovePendingGraphic(
    struct GameWorld* w,
    int graphic)
{
    int const row = find_graphic_row(w, graphic);

    assert(row >= 0);
    w->pending.graphics[row] = w->pending.graphics[--w->pending.graphic_count];
}

bool
GameWorld_TakePendingGraphic(
    struct GameWorld* w,
    struct PendingGraphic* out)
{
    assert(w);
    assert(out);
    if( w->pending.graphic_count == 0 )
        return false;
    *out = w->pending.graphics[--w->pending.graphic_count];
    return true;
}

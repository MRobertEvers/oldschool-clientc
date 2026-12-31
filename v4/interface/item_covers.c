/* Which icons are hidden under a plugin's (interface_internal.h, struct ItemCovers). */
#include "interface/interface_internal.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

/* 0: none. */
static int
find_first_row(
    struct ItemCovers const* covers,
    int32_t node)
{
    assert(node >= 0);
    return node < covers->first_cap ? covers->first[node] : 0;
}

void
ItemCovers_RemoveNode(
    struct Interface* ui,
    int32_t node)
{
    struct ItemCovers* const covers = &ui->item_covers;
    int next = find_first_row(covers, node);

    if( !next )
        return;
    covers->first[node] = 0;
    while( next )
    {
        int const row = next;

        next = covers->rows[row - 1].next;
        covers->rows[row - 1] = (struct ItemCover){ .next = covers->free };
        covers->free = row;
    }
}

static void
remove_cover(
    struct ItemCovers* covers,
    int32_t node,
    uint64_t owner)
{
    int* link = find_first_row(covers, node) ? &covers->first[node] : NULL;

    while( link && *link )
    {
        int const row = *link;

        if( covers->rows[row - 1].owner != owner )
        {
            link = &covers->rows[row - 1].next;
            continue;
        }
        *link = covers->rows[row - 1].next;
        covers->rows[row - 1] = (struct ItemCover){ .next = covers->free };
        covers->free = row;
        return;
    }
}

void
ItemCovers_RemoveOwner(
    struct Interface* ui,
    int32_t node,
    uint64_t owner)
{
    struct ItemCovers* const covers = &ui->item_covers;

    assert(owner);
    if( node >= 0 )
        remove_cover(covers, node, owner);
    else
        for( int i = 0; i < covers->count; i++ )
            if( covers->rows[i].owner == owner )
                remove_cover(covers, covers->rows[i].node.index, owner);
}

void
ItemCovers_RemoveStale(struct Interface* ui)
{
    for( int i = 0; i < ui->item_covers.count; i++ )
        if( ui->item_covers.rows[i].node.incarnation &&
            UITree_ResolveRef(ui->tree, ui->item_covers.rows[i].node) < 0 )
            ItemCovers_RemoveNode(ui, ui->item_covers.rows[i].node.index);
}

static int
allocate_row(struct ItemCovers* covers)
{
    int const row = covers->free;

    if( row )
    {
        covers->free = covers->rows[row - 1].next;
        return row;
    }
    if( covers->count == covers->cap )
    {
        covers->cap = covers->cap ? covers->cap * 2 : 64;
        covers->rows = ToriMem_Realloc(
            ToriMem_Ui(), covers->rows, (size_t)covers->cap * sizeof(*covers->rows));
        assert(covers->rows);
    }
    return ++covers->count;
}

static void
reserve_nodes(
    struct ItemCovers* covers,
    int places)
{
    if( places <= covers->first_cap )
        return;
    covers->first =
        ToriMem_Realloc(ToriMem_Ui(), covers->first, (size_t)places * sizeof(*covers->first));
    assert(covers->first);
    memset(
        covers->first + covers->first_cap,
        0,
        (size_t)(places - covers->first_cap) * sizeof(*covers->first));
    covers->first_cap = places;
}

void
ItemCovers_AddCover(
    struct Interface* ui,
    int32_t node,
    uint64_t owner,
    int icon,
    int shown)
{
    struct ItemCovers* const covers = &ui->item_covers;
    struct UITreeNodeRef const ref = UITree_RefAt(ui->tree, node);
    int row = find_first_row(covers, node);

    assert(owner);
    if( row && covers->rows[row - 1].node.incarnation != ref.incarnation )
    {
        ItemCovers_RemoveNode(ui, node); /* another node was there */
        row = 0;
    }
    if( row )
        shown = covers->rows[row - 1].game_icon;
    while( row && covers->rows[row - 1].owner != owner )
        row = covers->rows[row - 1].next;
    if( !row )
    {
        reserve_nodes(covers, (int)ui->tree->component_capacity);
        row = allocate_row(covers);
        covers->rows[row - 1] = (struct ItemCover){ ref, owner, icon, shown, covers->first[node] };
        covers->first[node] = row;
    }
    covers->rows[row - 1].icon = icon;
}

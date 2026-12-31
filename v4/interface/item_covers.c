/* Which icons are hidden under a plugin's (interface_own.h, struct ItemCovers). */
#include "interface/interface_own.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

/* 0: none. */
static int
first_row(
    struct ItemCovers const* covers,
    int32_t node)
{
    assert(node >= 0);
    return node < covers->first_cap ? covers->first[node] : 0;
}

void
ItemCovers_DropNode(
    struct Interface* ui,
    int32_t node)
{
    struct ItemCovers* const covers = &ui->covers;
    int next = first_row(covers, node);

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
drop_one(
    struct ItemCovers* covers,
    int32_t node,
    uint64_t owner)
{
    int* link = first_row(covers, node) ? &covers->first[node] : NULL;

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
ItemCovers_DropOwner(
    struct Interface* ui,
    int32_t node,
    uint64_t owner)
{
    struct ItemCovers* const covers = &ui->covers;

    assert(owner);
    if( node >= 0 )
        drop_one(covers, node, owner);
    else
        for( int i = 0; i < covers->count; i++ )
            if( covers->rows[i].owner == owner )
                drop_one(covers, covers->rows[i].node.index, owner);
}

void
ItemCovers_DropGone(struct Interface* ui)
{
    for( int i = 0; i < ui->covers.count; i++ )
        if( ui->covers.rows[i].node.incarnation &&
            UITree_ResolveRef(ui->tree, ui->covers.rows[i].node) < 0 )
            ItemCovers_DropNode(ui, ui->covers.rows[i].node.index);
}

static int
new_row(struct ItemCovers* covers)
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
make_room(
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
ItemCovers_Note(
    struct Interface* ui,
    int32_t node,
    uint64_t owner,
    int icon,
    int shown)
{
    struct ItemCovers* const covers = &ui->covers;
    struct UITreeNodeRef const ref = UITree_RefAt(ui->tree, node);
    int row = first_row(covers, node);

    assert(owner);
    if( row && covers->rows[row - 1].node.incarnation != ref.incarnation )
    {
        ItemCovers_DropNode(ui, node); /* another node was there */
        row = 0;
    }
    if( row )
        shown = covers->rows[row - 1].game_icon;
    while( row && covers->rows[row - 1].owner != owner )
        row = covers->rows[row - 1].next;
    if( !row )
    {
        make_room(covers, (int)ui->tree->component_capacity);
        row = new_row(covers);
        covers->rows[row - 1] = (struct ItemCover){ ref, owner, icon, shown, covers->first[node] };
        covers->first[node] = row;
    }
    covers->rows[row - 1].icon = icon;
}

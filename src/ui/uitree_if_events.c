#include "ui/uitree_if_events.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdlib.h>

void
UIIfEventTable_Free(struct UIIfEventTable* table)
{
    assert(table);
    ToriMem_Free(ToriMem_Ui(), table->ranges);
    table->ranges = NULL;
    table->count = 0;
    table->cap = 0;
}

void
UIIfEventTable_Set(
    struct UIIfEventTable* table,
    int com_id,
    int from,
    int to,
    int events)
{
    struct UIIfEventRange* replacement;
    int replacement_count = 0;
    int replacement_cap;

    assert(table);
    if( from > to )
    {
        int swap = from;
        from = to;
        to = swap;
    }

    /* IfSetEventsV2 replaces only the addressed interval. Preserve the pieces
     * on either side of an overlap; one component may have many independently
     * armed dynamic-child ranges. */
    replacement_cap = table->count + 3;
    replacement = ToriMem_Alloc(ToriMem_Ui(), (size_t)replacement_cap * sizeof(*replacement));
    assert(replacement);
    for( int i = 0; i < table->count; i++ )
    {
        struct UIIfEventRange old = table->ranges[i];
        int old_from = old.from;
        int old_to = old.to;

        if( old.com_id != com_id || old.to < from || old.from > to )
        {
            replacement[replacement_count++] = old;
            continue;
        }
        if( old_from < from )
        {
            old.from = old_from;
            old.to = from - 1;
            replacement[replacement_count++] = old;
        }
        if( old_to > to )
        {
            old.to = old_to;
            old.from = to + 1;
            replacement[replacement_count++] = old;
        }
    }
    replacement[replacement_count].com_id = com_id;
    replacement[replacement_count].from = from;
    replacement[replacement_count].to = to;
    replacement[replacement_count].events = events;
    replacement_count++;
    ToriMem_Free(ToriMem_Ui(), table->ranges);
    table->ranges = replacement;
    table->count = replacement_count;
    table->cap = replacement_cap;
}

void
UIIfEventTable_Clear(struct UIIfEventTable* table)
{
    assert(table);
    table->count = 0;
}

void
UIIfEventTable_DropGroup(
    struct UIIfEventTable* table,
    int group_id)
{
    int kept = 0;

    assert(table);
    for( int i = 0; i < table->count; i++ )
    {
        if( ((table->ranges[i].com_id >> 16) & 0xffff) == group_id )
            continue;
        table->ranges[kept++] = table->ranges[i];
    }
    table->count = kept;
}

int
UIIfEventTable_At(
    struct UIIfEventTable const* table,
    int com_id,
    int sub_id)
{
    assert(table);
    for( int i = 0; i < table->count; i++ )
    {
        if( table->ranges[i].com_id == com_id && table->ranges[i].from <= sub_id &&
            table->ranges[i].to >= sub_id )
            return table->ranges[i].events;
    }
    return 0;
}

int
UIIfEventTable_Lookup(
    struct UIIfEventTable const* table,
    int com_id,
    int sub_id,
    unsigned* out_events)
{
    assert(table);
    for( int i = 0; i < table->count; i++ )
    {
        if( table->ranges[i].com_id == com_id && table->ranges[i].from <= sub_id &&
            table->ranges[i].to >= sub_id )
        {
            if( out_events )
                *out_events = (unsigned)table->ranges[i].events;
            return 1;
        }
    }
    return 0;
}

void
UIIfEventTable_ButtonTarget(
    struct UITree const* tree,
    int com_id,
    int* out_com_id,
    int* out_sub_id)
{
    int32_t idx;
    int node;
    int32_t parent;

    assert(tree);
    assert(out_com_id);
    assert(out_sub_id);
    *out_com_id = com_id;
    *out_sub_id = -1;

    idx = UITree_FindByComponentId(tree, com_id);
    if( idx < 0 )
        return;
    node = idx;
    if( !UITree_CompDynamic(tree, node) )
        return;

    parent = UITree_CompParent(tree, node);
    if( parent < 0 || (uint32_t)parent >= tree->component_count )
        return;
    *out_com_id = UITree_CompComponentId(tree, parent);
    *out_sub_id = UITree_CompDynamicChildIndex(tree, node);
}

unsigned
UIIfEventTable_EffectiveOf(
    struct UIIfEventTable const* table,
    int com_id,
    int target,
    int sub,
    unsigned click_mask)
{
    unsigned events;

    assert(table);
    /* An override whose value is zero is meaningful: it disables
     * cache-authored ops and must not be confused with an absent entry, which
     * is why this is the presence lookup and not the value one. */
    if( UIIfEventTable_Lookup(table, com_id, -1, &events) )
        return events;
    if( target != com_id && UIIfEventTable_Lookup(table, target, sub, &events) )
        return events;
    return click_mask;
}

unsigned
UIIfEventTable_Effective(
    struct UIIfEventTable const* table,
    struct UITree const* tree,
    int com_id)
{
    int target;
    int sub;
    int32_t node;

    assert(table);
    assert(tree);
    UIIfEventTable_ButtonTarget(tree, com_id, &target, &sub);
    node = UITree_FindByComponentId(tree, com_id);
    return UIIfEventTable_EffectiveOf(
        table, com_id, target, sub, node >= 0 ? (unsigned)UITree_CompClickMask(tree, node) : 0);
}

/* --- session checkpoint (replay/replay_checkpoint.h) --------------------- */

#include "replay/replay_checkpoint_util.h"

void
UIIfEventTable_CheckpointCopy(
    struct UIIfEventTable* dst,
    struct UIIfEventTable const* src)
{
    assert(dst);
    assert(src);
    *dst = *src;
    dst->ranges = Ckpt_Dup(ToriMem_Ui(), src->ranges, (size_t)src->cap * sizeof(src->ranges[0]));
}

int
UIIfEventTable_CheckpointEqual(
    struct UIIfEventTable const* a,
    struct UIIfEventTable const* b,
    char* why,
    int why_cap)
{
    assert(a);
    assert(b);
    CKPT_EQ_INT(a, b, count, why, why_cap);
    for( int i = 0; i < a->count; i++ )
        if( a->ranges[i].com_id != b->ranges[i].com_id || a->ranges[i].from != b->ranges[i].from ||
            a->ranges[i].to != b->ranges[i].to || a->ranges[i].events != b->ranges[i].events )
        {
            Ckpt_Why(why, why_cap, "range %d (com 0x%08x %d..%d)", i, (unsigned)a->ranges[i].com_id,
                     a->ranges[i].from, a->ranges[i].to);
            return 0;
        }
    return 1;
}

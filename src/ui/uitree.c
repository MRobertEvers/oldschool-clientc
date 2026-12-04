#include "uitree.h"
#include "mem/torirs_mem.h"
#include "telemetry/telemetry.h"

#include "uitree_frame.h"
#include "uitree_input.h"
#include "uitree_host.h"
#include "uitree_minimenu.h"

#include "cs2vm2/cs2vm2_profiling.h"
#include "uitree_layout.h"
#include "uitree_scroll.h"
#include "uitree_canvas_measure.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"


struct UITreeWidgetGeometry
{
    struct UITreeWidgetGeometry* next;
    uint64_t owner, position_serial, size_serial, hidden_serial;
    uint64_t projection_serial;
    uint64_t outline_serial;
    int projection_height;
    int x, y, width, height;
    bool hidden;
    bool outline;
    /* Depth relation to another widget; anchor_serial 0 = never stated. */
    uint64_t anchor_serial;
    int anchor_relation;
    struct UITreeNodeRef anchor_target;
    /* Native re-skin: serial 0 = never stated. */
    uint64_t art_serial, mask_serial;
    int art_scene_id, mask_scene_id;
    /* Native text / colour (UITree_WidgetSetNativeText/Color): serial 0 =
     * never stated. `text` is this edit's own copy (ToriMem_Ui), freed with
     * the edit. */
    uint64_t text_serial, text_color_serial;
    char* text;
    int text_color;
    /* Native obj / transparency (UITree_WidgetSetNativeObject /
     * SetNativeTransparency): WRITTEN THROUGH to the node, so every reader of
     * a cell (the emit's icon and stack count, the minimenu, detail) sees the
     * plugin's obj with no override path of its own. `native_*` is the game's
     * value from before the first edit of that aspect on this node -- every
     * edit of the aspect carries the same copy -- and is what a reset puts
     * back once no edit is left. Serial 0 = never stated. */
    uint64_t obj_serial;
    int obj_id, obj_count, obj_scene_id, obj_atlas_index;
    /* The count rule the edit draws with (item_num_mode: 0 stackable-only,
     * 1 always, 2 never); -1 = the game's own (native_obj_num_mode). */
    int obj_num_mode;
    bool obj_native_saved;
    int native_obj_id, native_obj_count, native_obj_scene_id, native_obj_atlas_index, native_obj_num_mode;
    uint64_t trans_serial;
    int trans;
    bool trans_native_saved;
    int native_trans;
    /* Native hide (UITree_WidgetSetNativeHidden): the node's own hide bits,
     * written through the same way. */
    uint64_t hide_serial;
    bool hide;
    bool hide_native_saved;
    uint8_t native_hide_behavior, native_hide_native;
};
static uint64_t widget_geometry_serial;
static bool uitree_set_object(struct UITree* tree, int32_t idx, int obj_id, int obj_count,
                              int scene_id, int atlas_index, int num_mode);
static bool uitree_set_transparency(struct UITree* tree, int32_t idx, int transparency);
static bool uitree_set_hide(struct UITree* tree, int32_t idx, uint8_t behavior_hide, uint8_t native_hide);

static int canvas_query_compact=-1;
void UITree_CanvasQuerySetCompact(int enabled) { canvas_query_compact=enabled!=0; }
int UITree_CanvasQueryCompactEnabled(void)
{
    if( canvas_query_compact<0 ) {
        const char* value=getenv("TORIRS_UI_CANVAS_COMPACT");
        /* On everywhere. The scan it replaces walked every node on every frame
         * whose layout moved -- two whole-tree walks per frame on the desktop,
         * found by the scan meter (@see UITREE_SCAN_METER) -- and the two
         * answer the same numbers (uitree_test_canvas_floor runs every case
         * both ways). TORIRS_UI_CANVAS_COMPACT=0 keeps the scan reachable. */
        canvas_query_compact=value ? atoi(value)!=0 : 1;
    }
    return canvas_query_compact;
}



#define UITREE_NATIVE_GEOMETRY_FIELDS(F) \
    F(PositionKind, position.kind) F(X, position.x) F(Y, position.y) \
    F(Width, position.width) F(Height, position.height) \
    F(RelativeFlags, position.relative_flags) F(AnchorX, anchor_x) F(AnchorY, anchor_y) \
    F(Left, position.left) F(Top, position.top) F(Right, position.right) F(Bottom, position.bottom) \
    F(XMode, position.x_mode) F(YMode, position.y_mode) F(WidthMode, position.width_mode) \
    F(HeightMode, position.height_mode) F(AspectW, position.aspect_w) F(AspectH, position.aspect_h) \
    F(SafeAreaSource, position.safe_area_source) F(SafeAreaFlags, position.safe_area_flags) \
    F(SafeAreaMargin, position.safe_area_margin) F(ScrollX, scroll_x) F(ScrollY, scroll_y)
#define AUDIT_NAME(acc, field) #field,
static char const* const geometry_field_names[] = {
    UITREE_NATIVE_GEOMETRY_FIELDS(AUDIT_NAME) "scroll_width", "scroll_height"
};
#undef AUDIT_NAME
#define GEOMETRY_FIELD_COUNT (sizeof(geometry_field_names) / sizeof(geometry_field_names[0]))
struct UITreeGeometryRecord
{
    uint64_t incarnation;
    int32_t values[GEOMETRY_FIELD_COUNT];
};
struct UITreeGeometryAudit
{
    struct UITreeGeometryRecord* records;
    uint32_t capacity;
};

static void
uitree_geometry_values(struct UITree const* tree, int c, int32_t* values)
{
    int i = 0;
#define AUDIT_VALUE(acc, field) values[i++] = (int32_t)UITree_Comp##acc(tree, c);
    UITREE_NATIVE_GEOMETRY_FIELDS(AUDIT_VALUE)
#undef AUDIT_VALUE
    values[i++] = UITree_CompType(tree, c) == UIELEM_RS_LAYER ? UITree_CompRsLayer(tree, c)->scroll_width : 0;
    values[i++] = UITree_CompType(tree, c) == UIELEM_RS_LAYER ? UITree_CompRsLayer(tree, c)->scroll_height : 0;
}

static void
uitree_geometry_audit_stamp(struct UITree* tree, int32_t idx)
{
    struct UITreeGeometryAudit* audit = tree->geometry_audit;
    if( !audit || idx < 0 || (uint32_t)idx >= tree->component_count ) return;
    if( audit->capacity < tree->component_capacity )
    {
        uint32_t old = audit->capacity;
        audit->capacity = tree->component_capacity;
        audit->records = ToriMem_Realloc(ToriMem_Ui(), audit->records, (size_t)audit->capacity * sizeof(*audit->records));
        memset(audit->records + old, 0, (size_t)(audit->capacity-old) * sizeof(*audit->records));
    }
    audit->records[idx].incarnation = UITree_CompIncarnation(tree, idx);
    uitree_geometry_values(tree, idx, audit->records[idx].values);
}

static bool
uitree_geometry_audit_node(struct UITree const* tree, int32_t idx, char const* where)
{
    struct UITreeGeometryAudit const* audit = tree->geometry_audit;
    if( !audit || idx < 0 || (uint32_t)idx >= audit->capacity ) return true;
    struct UITreeGeometryRecord const* record = &audit->records[idx];
    /* A new incarnation is unsealed only until its constructor returns. */
    if( UITree_CompFreed(tree, idx) || record->incarnation != UITree_CompIncarnation(tree, idx) ) return true;
    int32_t current[GEOMETRY_FIELD_COUNT];
    uitree_geometry_values(tree, idx, current);
    for( size_t i = 0; i < GEOMETRY_FIELD_COUNT; ++i )
        if( current[i] != record->values[i] )
        {
            TORIRS_REPORT("MUTATION_AUDIT unclassified geometry com=%d node=%d field=%s old=%d new=%d observed=%s\n",
                UITree_CompComponentId(tree, idx), idx, geometry_field_names[i], record->values[i], current[i], where);
            return false;
        }
    return true;
}

void
UITree_GeometryAuditEnable(struct UITree* tree)
{
    assert(tree);
    if( tree->geometry_audit ) return;
    tree->geometry_audit = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*tree->geometry_audit));
    /* tree-walk-exempt: debug geometry audit, opt-in */
    for( uint32_t i = 0; i < tree->component_count; ++i )
        if( !UITree_CompFreed(tree, i) ) uitree_geometry_audit_stamp(tree, (int32_t)i);
}

bool
UITree_GeometryAuditCheck(struct UITree const* tree, char const* where)
{
    assert(tree);
    if( !tree->geometry_audit ) return true;
    /* tree-walk-exempt: debug geometry audit, opt-in */
    for( uint32_t i = 0; i < tree->component_count; ++i )
        if( !uitree_geometry_audit_node(tree, (int32_t)i, where) ) return false;
    return true;
}

static void
uitree_topo_bump(struct UITree* tree, int line)
{
    tree->dirty_gen++;
    CS2VM2_ProfNoteDirtyTopo(line);
}

/* ---- UITreeNodeSet ------------------------------------------------------- */

static void
UITreeNodeSet_Init(struct UITreeNodeSet* set)
{
    assert(set);
    set->slots = NULL;
    set->pos = NULL;
    set->count = 0;
    set->cap = 0;
    set->pos_cap = 0;
}

static void
UITreeNodeSet_Free(struct UITreeNodeSet* set)
{
    assert(set);
    ToriMem_Free(ToriMem_Ui(), set->slots);
    ToriMem_Free(ToriMem_Ui(), set->pos);
    UITreeNodeSet_Init(set);
}

static void
UITreeNodeSet_Clear(struct UITreeNodeSet* set)
{
    uint32_t i;
    assert(set);
    if( set->pos )
    {
        for( i = 0; i < set->pos_cap; i++ )
            set->pos[i] = -1;
    }
    set->count = 0;
}

static void
UITreeNodeSet_EnsurePosCap(
    struct UITreeNodeSet* set,
    uint32_t need_cap)
{
    uint32_t old_cap;
    uint32_t ncap;
    int32_t* p;
    uint32_t i;

    assert(set);
    if( need_cap <= set->pos_cap )
        return;
    old_cap = set->pos_cap;
    ncap = old_cap == 0 ? 16 : old_cap;
    while( ncap < need_cap )
        ncap *= 2;
    p = (int32_t*)ToriMem_Realloc(ToriMem_Ui(), set->pos, (size_t)ncap * sizeof(int32_t));
    assert(p);
    for( i = old_cap; i < ncap; i++ )
        p[i] = -1;
    set->pos = p;
    set->pos_cap = ncap;
}

static int
UITreeNodeSet_Contains(
    struct UITreeNodeSet const* set,
    int32_t slot)
{
    assert(set);
    if( slot < 0 || set->pos == NULL || (uint32_t)slot >= set->pos_cap )
        return 0;
    return set->pos[slot] >= 0;
}

static void
UITreeNodeSet_Add(
    struct UITreeNodeSet* set,
    int32_t slot)
{
    int32_t* slots;
    assert(set);
    assert(slot >= 0);
    UITreeNodeSet_EnsurePosCap(set, (uint32_t)slot + 1u);
    if( UITreeNodeSet_Contains(set, slot) )
        return;
    if( set->count >= set->cap )
    {
        int ncap = set->cap == 0 ? 16 : set->cap * 2;
        slots = (int32_t*)ToriMem_Realloc(ToriMem_Ui(), set->slots, (size_t)ncap * sizeof(int32_t));
        assert(slots);
        set->slots = slots;
        set->cap = ncap;
    }
    set->pos[slot] = set->count;
    set->slots[set->count++] = slot;
}

static void
UITreeNodeSet_Remove(
    struct UITreeNodeSet* set,
    int32_t slot)
{
    int32_t at;
    int32_t last_slot;
    assert(set);
    if( slot < 0 || set->pos == NULL || (uint32_t)slot >= set->pos_cap )
        return;
    at = set->pos[slot];
    if( at < 0 )
        return;
    assert(at < set->count);
    last_slot = set->slots[set->count - 1];
    set->slots[at] = last_slot;
    set->pos[last_slot] = at;
    set->pos[slot] = -1;
    set->count--;
}

/* ---- Per-tree live-set bookkeeping --------------------------------------- */

static void
uitree_all_sets_ensure_pos(
    struct UITree* tree,
    uint32_t need_cap)
{
    uint32_t i;
    assert(tree);
    UITreeNodeSet_EnsurePosCap(&tree->models, need_cap);
    UITreeNodeSet_EnsurePosCap(&tree->timer_hooks, need_cap);
    UITreeNodeSet_EnsurePosCap(&tree->key_hooks, need_cap);
    UITreeNodeSet_EnsurePosCap(&tree->wheel_hooks, need_cap);
    UITreeNodeSet_EnsurePosCap(&tree->opkeys, need_cap);
    UITreeNodeSet_EnsurePosCap(&tree->client_code, need_cap);
    UITreeNodeSet_EnsurePosCap(&tree->resize_hooks, need_cap);
    UITreeNodeSet_EnsurePosCap(&tree->sub_change_hooks, need_cap);
    UITreeNodeSet_EnsurePosCap(&tree->scroll_layers, need_cap);
    UITreeNodeSet_EnsurePosCap(&tree->debug_overlays, need_cap);
    if( tree->group_map )
    {
        for( i = 0; i < tree->group_map_cap; i++ )
        {
            if( tree->group_map[i].group_id >= 0 )
                UITreeNodeSet_EnsurePosCap(&tree->group_map[i].nodes, need_cap);
        }
    }
}

/* Cut a set's arrays to what the trimmed tree can name: none at all once it is
 * empty (Add allocates them again), else `pos` to `cap` slots. Every slot in a
 * set is a live node, so below the tree's count. */
static void
UITreeNodeSet_Trim(
    struct UITreeNodeSet* set,
    uint32_t cap)
{
    assert(set);
    if( set->count == 0 )
    {
        UITreeNodeSet_Free(set);
        return;
    }
    if( set->pos_cap > cap )
    {
        int32_t* p = (int32_t*)ToriMem_Realloc(ToriMem_Ui(), set->pos, (size_t)cap * sizeof(int32_t));
        assert(p);
        set->pos = p;
        set->pos_cap = cap;
    }
}

static void
uitree_all_sets_trim(struct UITree* tree)
{
    uint32_t const cap = tree->component_capacity;
    UITreeNodeSet_Trim(&tree->models, cap);
    UITreeNodeSet_Trim(&tree->timer_hooks, cap);
    UITreeNodeSet_Trim(&tree->key_hooks, cap);
    UITreeNodeSet_Trim(&tree->wheel_hooks, cap);
    UITreeNodeSet_Trim(&tree->opkeys, cap);
    UITreeNodeSet_Trim(&tree->client_code, cap);
    UITreeNodeSet_Trim(&tree->resize_hooks, cap);
    UITreeNodeSet_Trim(&tree->sub_change_hooks, cap);
    UITreeNodeSet_Trim(&tree->scroll_layers, cap);
    UITreeNodeSet_Trim(&tree->debug_overlays, cap);
    for( uint32_t i = 0; tree->group_map && i < tree->group_map_cap; i++ )
    {
        if( tree->group_map[i].group_id >= 0 )
            UITreeNodeSet_Trim(&tree->group_map[i].nodes, cap);
    }
}

static void
uitree_all_sets_free(struct UITree* tree)
{
    uint32_t i;
    assert(tree);
    UITreeNodeSet_Free(&tree->models);
    UITreeNodeSet_Free(&tree->timer_hooks);
    UITreeNodeSet_Free(&tree->key_hooks);
    UITreeNodeSet_Free(&tree->wheel_hooks);
    UITreeNodeSet_Free(&tree->opkeys);
    UITreeNodeSet_Free(&tree->client_code);
    UITreeNodeSet_Free(&tree->resize_hooks);
    UITreeNodeSet_Free(&tree->sub_change_hooks);
    UITreeNodeSet_Free(&tree->scroll_layers);
    UITreeNodeSet_Free(&tree->debug_overlays);
    if( tree->group_map )
    {
        for( i = 0; i < tree->group_map_cap; i++ )
            UITreeNodeSet_Free(&tree->group_map[i].nodes);
        ToriMem_Free(ToriMem_Ui(), tree->group_map);
        tree->group_map = NULL;
        tree->group_map_cap = 0;
        tree->group_map_live = 0;
    }
}

static void
uitree_all_sets_clear(struct UITree* tree)
{
    uint32_t i;
    assert(tree);
    UITreeNodeSet_Clear(&tree->models);
    UITreeNodeSet_Clear(&tree->timer_hooks);
    tree->timer_walk_order_stale = 1;
    UITreeNodeSet_Clear(&tree->key_hooks);
    UITreeNodeSet_Clear(&tree->wheel_hooks);
    UITreeNodeSet_Clear(&tree->opkeys);
    UITreeNodeSet_Clear(&tree->client_code);
    UITreeNodeSet_Clear(&tree->resize_hooks);
    UITreeNodeSet_Clear(&tree->sub_change_hooks);
    UITreeNodeSet_Clear(&tree->scroll_layers);
    UITreeNodeSet_Clear(&tree->debug_overlays);
    if( tree->group_map )
    {
        for( i = 0; i < tree->group_map_cap; i++ )
        {
            UITreeNodeSet_Free(&tree->group_map[i].nodes);
            tree->group_map[i].group_id = -1;
        }
        tree->group_map_live = 0;
    }
    tree->world_index = -1;
    tree->worldmap_index = -1;
    tree->entity_overlay_index = -1;
    tree->mount_root_group = -1;
}

static uint32_t
uitree_group_hash(int group_id)
{
    return (uint32_t)group_id * 2654435761u;
}

/* Double the group map and re-seat every live bucket. */
static void
uitree_group_map_grow(struct UITree* tree)
{
    uint32_t i;
    uint32_t const ncap = tree->group_map_cap * 2u;
    struct UITreeGroupBucket* nmap =
        (struct UITreeGroupBucket*)ToriMem_Calloc(ToriMem_Ui(), ncap, sizeof(*nmap));
    assert(nmap);
    for( i = 0; i < ncap; i++ )
        nmap[i].group_id = -1;
    for( i = 0; i < tree->group_map_cap; i++ )
    {
        if( tree->group_map[i].group_id < 0 )
            continue;
        uint32_t j = uitree_group_hash(tree->group_map[i].group_id) & (ncap - 1u);
        while( nmap[j].group_id >= 0 )
            j = (j + 1u) & (ncap - 1u);
        nmap[j] = tree->group_map[i];
    }
    ToriMem_Free(ToriMem_Ui(), tree->group_map);
    tree->group_map = nmap;
    tree->group_map_cap = ncap;
}

/*
 * The bucket for `group_id`, claimed when `create` and there is none.
 *
 * A create costs a probe: the map is grown only when a bucket is about to be
 * CLAIMED and that would take it past half full, read off group_map_live. It
 * used to count the live buckets on every call with `create` -- every
 * cc_create, 1,491 of them per bank open, each a walk of the whole map to
 * learn that a group the tree already holds still fits.
 */
static struct UITreeGroupBucket*
uitree_group_bucket(
    struct UITree* tree,
    int group_id,
    int create)
{
    uint32_t i;
    uint32_t cap;
    uint32_t start;
    struct UITreeGroupBucket* map;

    assert(tree);
    assert(group_id >= 0);
    if( tree->group_map_cap == 0 )
    {
        if( !create )
            return NULL;
        cap = 16;
        map = (struct UITreeGroupBucket*)ToriMem_Calloc(ToriMem_Ui(), cap, sizeof(*map));
        assert(map);
        for( i = 0; i < cap; i++ )
            map[i].group_id = -1;
        tree->group_map = map;
        tree->group_map_cap = cap;
        tree->group_map_live = 0;
    }

    for( ;; )
    {
        cap = tree->group_map_cap;
        start = uitree_group_hash(group_id) & (cap - 1u);
        i = start;
        for( ;; )
        {
            struct UITreeGroupBucket* b = &tree->group_map[i];
            if( b->group_id == group_id )
                return b;
            if( b->group_id < 0 )
                break;
            i = (i + 1u) & (cap - 1u);
            assert(i != start && "group map full");
        }
        if( !create )
            return NULL;
        /* The load the probe above was written for: a map already half full
         * is doubled before it takes another (the old test, made at the
         * claim). Grown, the free slot moved: probe again. */
        if( tree->group_map_live * 2u >= cap )
        {
            uitree_group_map_grow(tree);
            continue;
        }
        {
            struct UITreeGroupBucket* b = &tree->group_map[i];
            b->group_id = group_id;
            b->close_serial = 0;
            UITreeNodeSet_Init(&b->nodes);
            if( tree->component_capacity > 0 )
                UITreeNodeSet_EnsurePosCap(&b->nodes, tree->component_capacity);
            tree->group_map_live++;
            return b;
        }
    }
}

static void
uitree_group_add(
    struct UITree* tree,
    int group_id,
    int32_t idx)
{
    struct UITreeGroupBucket* b;
    if( group_id < 0 )
        return;
    b = uitree_group_bucket(tree, group_id, 1);
    assert(b);
    UITreeNodeSet_Add(&b->nodes, idx);
}

static void
uitree_group_remove(
    struct UITree* tree,
    int group_id,
    int32_t idx)
{
    struct UITreeGroupBucket* b;
    if( group_id < 0 || !tree->group_map )
        return;
    b = uitree_group_bucket(tree, group_id, 0);
    if( !b )
        return;
    UITreeNodeSet_Remove(&b->nodes, idx);
}

/* `idx` is about to be linked, unlinked or moved. That moves the walk position
 * of the timers at and under it and of nothing else, so only a node that is a
 * timer or has children can reorder the timer set. A fresh leaf -- every
 * cc_create -- cannot. */
static void
uitree_timer_order_note_link(
    struct UITree* tree,
    int32_t idx)
{
    if( UITree_CompFirstChild(tree, idx) >= 0 ||
        UITreeNodeSet_Contains(&tree->timer_hooks, idx) )
        tree->timer_walk_order_stale = 1;
}

static void
uitree_sync_hook_sets(
    struct UITree* tree,
    int32_t idx)
{
    int c;
    struct UITreeRuntimeHooks const* h;
    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);
    c = idx;
    h = UITree_CompRuntimeHooks(tree, c);
    {
        int const want = h && h->on_timer.script_id > 0;
        /* A re-armed timer (the same node, every cycle) is not a change. */
        if( want != UITreeNodeSet_Contains(&tree->timer_hooks, idx) )
            tree->timer_walk_order_stale = 1;
        if( want )
            UITreeNodeSet_Add(&tree->timer_hooks, idx);
        else
            UITreeNodeSet_Remove(&tree->timer_hooks, idx);
    }
    /* One set for all three keyboard hooks: they are collected in the same
     * scan and a component that carries any of them is rare enough that
     * splitting the set would only add bookkeeping. */
    if( h && (h->on_key.script_id > 0 || h->on_key_down.script_id > 0 ||
              h->on_key_up.script_id > 0) )
        UITreeNodeSet_Add(&tree->key_hooks, idx);
    else
        UITreeNodeSet_Remove(&tree->key_hooks, idx);
    if( h && h->on_scroll_wheel.script_id > 0 )
        UITreeNodeSet_Add(&tree->wheel_hooks, idx);
    else
        UITreeNodeSet_Remove(&tree->wheel_hooks, idx);
    if( h && h->on_resize.script_id > 0 )
        UITreeNodeSet_Add(&tree->resize_hooks, idx);
    else
        UITreeNodeSet_Remove(&tree->resize_hooks, idx);
    if( h && h->on_sub_change.script_id > 0 )
        UITreeNodeSet_Add(&tree->sub_change_hooks, idx);
    else
        UITreeNodeSet_Remove(&tree->sub_change_hooks, idx);
}

static void
uitree_live_unregister(
    struct UITree* tree,
    int32_t idx)
{
    int c;
    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);
    c = idx;
    UITreeNodeSet_Remove(&tree->models, idx);
    if( UITreeNodeSet_Contains(&tree->timer_hooks, idx) )
        tree->timer_walk_order_stale = 1;
    UITreeNodeSet_Remove(&tree->timer_hooks, idx);
    UITreeNodeSet_Remove(&tree->key_hooks, idx);
    UITreeNodeSet_Remove(&tree->wheel_hooks, idx);
    UITreeNodeSet_Remove(&tree->opkeys, idx);
    UITreeNodeSet_Remove(&tree->client_code, idx);
    UITreeNodeSet_Remove(&tree->resize_hooks, idx);
    UITreeNodeSet_Remove(&tree->sub_change_hooks, idx);
    UITreeNodeSet_Remove(&tree->scroll_layers, idx);
    UITreeNodeSet_Remove(&tree->debug_overlays, idx);
    if( UITree_CompComponentId(tree, c) >= 0 )
        uitree_group_remove(tree, (UITree_CompComponentId(tree, c) >> 16) & 0xffff, idx);
    if( tree->world_index == idx )
        tree->world_index = -1;
    if( tree->worldmap_index == idx )
        tree->worldmap_index = -1;
    if( tree->entity_overlay_index == idx )
        tree->entity_overlay_index = -1;
}

static void
uitree_live_register(
    struct UITree* tree,
    int32_t idx)
{
    int c;
    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);
    c = idx;
    if( UITree_CompType(tree, c) == UIELEM_RS_MODEL )
        UITreeNodeSet_Add(&tree->models, idx);
    if( UITree_CompType(tree, c) == UIELEM_RS_LAYER )
        UITreeNodeSet_Add(&tree->scroll_layers, idx);
    if( UITree_CompType(tree, c) == UIELEM_BUILTIN_DEBUG_OVERLAY )
        UITreeNodeSet_Add(&tree->debug_overlays, idx);
    if( UITree_CompClientCode(tree, c) > 0 )
        UITreeNodeSet_Add(&tree->client_code, idx);
    if( UITree_HasOpKeys(tree, c) )
        UITreeNodeSet_Add(&tree->opkeys, idx);
    if( UITree_CompComponentId(tree, c) >= 0 )
        uitree_group_add(tree, (UITree_CompComponentId(tree, c) >> 16) & 0xffff, idx);
    if( UITree_CompType(tree, c) == UIELEM_BUILTIN_WORLD )
        tree->world_index = idx;
    if( UITree_CompType(tree, c) == UIELEM_BUILTIN_WORLDMAP )
        tree->worldmap_index = idx;
    if( UITree_CompType(tree, c) == UIELEM_BUILTIN_ENTITY_OVERLAY )
        tree->entity_overlay_index = idx;
    uitree_sync_hook_sets(tree, idx);
}

void
UITree_SyncHookMembership(
    struct UITree* tree,
    int32_t idx)
{
    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);
    uitree_sync_hook_sets(tree, idx);
}

void
UITree_FreeHooksAt(
    struct UITree* tree,
    int32_t idx)
{
    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);
    if( UITreeNodeSet_Contains(&tree->timer_hooks, idx) )
        tree->timer_walk_order_stale = 1;
    UITreeNodeSet_Remove(&tree->timer_hooks, idx);
    UITreeNodeSet_Remove(&tree->key_hooks, idx);
    UITreeNodeSet_Remove(&tree->wheel_hooks, idx);
    UITreeNodeSet_Remove(&tree->resize_hooks, idx);
    UITreeNodeSet_Remove(&tree->sub_change_hooks, idx);
    UITree_HooksFree(tree, idx);
}

struct UITreeNodeSet const*
UITree_GroupNodes(
    struct UITree const* tree,
    int group_id)
{
    struct UITreeGroupBucket* b;
    assert(tree);
    if( group_id < 0 || !tree->group_map )
        return NULL;
    b = uitree_group_bucket((struct UITree*)tree, group_id, 0);
    if( !b || b->nodes.count <= 0 )
        return NULL;
    return &b->nodes;
}

uint32_t
UITree_GroupCloseSerial(
    struct UITree const* tree,
    int group_id)
{
    struct UITreeGroupBucket* b;
    assert(tree);
    if( group_id < 0 || !tree->group_map )
        return 0;
    b = uitree_group_bucket((struct UITree*)tree, group_id, 0);
    return b ? b->close_serial : 0;
}

int
UITree_GroupPresent(
    struct UITree const* tree,
    int group_id)
{
    return UITree_GroupNodes(tree, group_id) != NULL;
}

#ifdef UITREE_NODE_SET_VERIFY
static int
uitree_set_has_slot(
    struct UITreeNodeSet const* set,
    int32_t slot)
{
    int i;
    for( i = 0; i < set->count; i++ )
        if( set->slots[i] == slot )
            return 1;
    return 0;
}

void
UITree_VerifyLiveSets(struct UITree const* tree)
{
    uint32_t i;
    assert(tree);
    /* tree-walk-exempt: UITREE_NODE_SET_VERIFY oracle */
    for( i = 0; i < tree->component_count; i++ )
    {
        int expect;
        if( UITree_CompFreed(tree, i) )
        {
            assert(!UITreeNodeSet_Contains(&tree->models, (int32_t)i));
            assert(!UITreeNodeSet_Contains(&tree->timer_hooks, (int32_t)i));
            assert(!UITreeNodeSet_Contains(&tree->client_code, (int32_t)i));
            continue;
        }
        expect = UITree_CompType(tree, i) == UIELEM_RS_MODEL;
        assert(!!UITreeNodeSet_Contains(&tree->models, (int32_t)i) == !!expect);
        expect = UITree_CompType(tree, i) == UIELEM_RS_LAYER;
        assert(!!UITreeNodeSet_Contains(&tree->scroll_layers, (int32_t)i) == !!expect);
        expect = UITree_CompType(tree, i) == UIELEM_BUILTIN_DEBUG_OVERLAY;
        assert(!!UITreeNodeSet_Contains(&tree->debug_overlays, (int32_t)i) == !!expect);
        expect = UITree_CompClientCode(tree, i) > 0;
        assert(!!UITreeNodeSet_Contains(&tree->client_code, (int32_t)i) == !!expect);
        expect = UITree_CompOpKeys(tree, i) != 0;
        assert(!!UITreeNodeSet_Contains(&tree->opkeys, (int32_t)i) == !!expect);
        expect = UITree_CompRuntimeHooks(tree, i) && UITree_CompRuntimeHooks(tree, i)->on_timer.script_id > 0;
        assert(!!UITreeNodeSet_Contains(&tree->timer_hooks, (int32_t)i) == !!expect);
        expect = UITree_CompRuntimeHooks(tree, i) && UITree_CompRuntimeHooks(tree, i)->on_key.script_id > 0;
        assert(!!UITreeNodeSet_Contains(&tree->key_hooks, (int32_t)i) == !!expect);
        expect = UITree_CompRuntimeHooks(tree, i) && UITree_CompRuntimeHooks(tree, i)->on_scroll_wheel.script_id > 0;
        assert(!!UITreeNodeSet_Contains(&tree->wheel_hooks, (int32_t)i) == !!expect);
        expect = UITree_CompRuntimeHooks(tree, i) && UITree_CompRuntimeHooks(tree, i)->on_resize.script_id > 0;
        assert(!!UITreeNodeSet_Contains(&tree->resize_hooks, (int32_t)i) == !!expect);
        expect = UITree_CompRuntimeHooks(tree, i) && UITree_CompRuntimeHooks(tree, i)->on_sub_change.script_id > 0;
        assert(!!UITreeNodeSet_Contains(&tree->sub_change_hooks, (int32_t)i) == !!expect);
        if( UITree_CompComponentId(tree, i) >= 0 )
        {
            int group = (UITree_CompComponentId(tree, i) >> 16) & 0xffff;
            struct UITreeNodeSet const* g = UITree_GroupNodes(tree, group);
            assert(g && uitree_set_has_slot(g, (int32_t)i));
        }
        if( UITree_CompType(tree, i) == UIELEM_BUILTIN_WORLD )
            assert(tree->world_index == (int32_t)i);
        if( UITree_CompType(tree, i) == UIELEM_BUILTIN_WORLDMAP )
            assert(tree->worldmap_index == (int32_t)i);
        if( UITree_CompType(tree, i) == UIELEM_BUILTIN_ENTITY_OVERLAY )
            assert(tree->entity_overlay_index == (int32_t)i);
    }
}
#endif

struct UITreeRuntimeHooks const uitree_hooks_none;

/* Not the zeroed block: an absent background is -1, not 0. */
struct UITreeInvSlots const uitree_inv_slots_none = {
    .bg_scene_id = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
                     -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 },
};

struct UITreeInvSlots const*
UITree_InvSlots(struct UITree const* tree, int c)
{
    assert(c >= 0);
    return UITree_CompRsInv(tree, c)->slots ? UITree_CompRsInv(tree, c)->slots : &uitree_inv_slots_none;
}

struct UITreeInvSlots*
UITree_InvSlotsMut(struct UITree* tree, int c)
{
    assert(c >= 0);
    if( !UITree_CompRsInv(tree, c)->slots )
    {
        UITree_CompRsInvMut(tree, c)->slots = ToriMem_Alloc(ToriMem_Ui(), sizeof(struct UITreeInvSlots));
        assert(UITree_CompRsInv(tree, c)->slots);
        *UITree_CompRsInv(tree, c)->slots = uitree_inv_slots_none;
    }
    return UITree_CompRsInv(tree, c)->slots;
}

struct UITreeChatConfig const uitree_chat_none = { 0 };
struct UITreeDebugOverlayConfig const uitree_debug_overlay_none = { 0 };
struct UITreeChatButtonConfig const uitree_chat_button_none = { 0 };
struct UITreeLoginInputConfig const uitree_login_input_none = { 0 };

struct UITreeChatConfig const*
UITree_Chat(struct UITree const* tree, int c)
{
    assert(c >= 0);
    return UITree_CompChatPtr(tree, c) ? UITree_CompChatPtr(tree, c) : &uitree_chat_none;
}

struct UITreeChatConfig*
UITree_ChatMut(struct UITree* tree, int c)
{
    assert(c >= 0);
    if( !UITree_CompChatPtr(tree, c) )
    {
        UITree_CompSetChatPtr(tree, c, ToriMem_Alloc(ToriMem_Ui(), sizeof(struct UITreeChatConfig)));
        assert(UITree_CompChatPtr(tree, c));
        *UITree_CompChatPtr(tree, c) = uitree_chat_none;
    }
    return UITree_CompChatPtr(tree, c);
}

struct UITreeDebugOverlayConfig const*
UITree_DebugOverlay(struct UITree const* tree, int c)
{
    assert(c >= 0);
    return UITree_CompDebugOverlayPtr(tree, c) ? UITree_CompDebugOverlayPtr(tree, c) : &uitree_debug_overlay_none;
}

struct UITreeDebugOverlayConfig*
UITree_DebugOverlayMut(struct UITree* tree, int c)
{
    assert(c >= 0);
    if( !UITree_CompDebugOverlayPtr(tree, c) )
    {
        UITree_CompSetDebugOverlayPtr(tree, c, ToriMem_Alloc(ToriMem_Ui(), sizeof(struct UITreeDebugOverlayConfig)));
        assert(UITree_CompDebugOverlayPtr(tree, c));
        *UITree_CompDebugOverlayPtr(tree, c) = uitree_debug_overlay_none;
    }
    return UITree_CompDebugOverlayPtr(tree, c);
}

struct UITreeChatButtonConfig const*
UITree_ChatButton(struct UITree const* tree, int c)
{
    assert(c >= 0);
    return UITree_CompChatButtonPtr(tree, c) ? UITree_CompChatButtonPtr(tree, c) : &uitree_chat_button_none;
}

struct UITreeChatButtonConfig*
UITree_ChatButtonMut(struct UITree* tree, int c)
{
    assert(c >= 0);
    if( !UITree_CompChatButtonPtr(tree, c) )
    {
        UITree_CompSetChatButtonPtr(tree, c, ToriMem_Alloc(ToriMem_Ui(), sizeof(struct UITreeChatButtonConfig)));
        assert(UITree_CompChatButtonPtr(tree, c));
        *UITree_CompChatButtonPtr(tree, c) = uitree_chat_button_none;
    }
    return UITree_CompChatButtonPtr(tree, c);
}

struct UITreeLoginInputConfig const*
UITree_LoginInput(struct UITree const* tree, int c)
{
    assert(c >= 0);
    return UITree_CompLoginInputPtr(tree, c) ? UITree_CompLoginInputPtr(tree, c) : &uitree_login_input_none;
}

struct UITreeLoginInputConfig*
UITree_LoginInputMut(struct UITree* tree, int c)
{
    assert(c >= 0);
    if( !UITree_CompLoginInputPtr(tree, c) )
    {
        UITree_CompSetLoginInputPtr(tree, c, ToriMem_Alloc(ToriMem_Ui(), sizeof(struct UITreeLoginInputConfig)));
        assert(UITree_CompLoginInputPtr(tree, c));
        *UITree_CompLoginInputPtr(tree, c) = uitree_login_input_none;
    }
    return UITree_CompLoginInputPtr(tree, c);
}

struct UITreeRuntimeHooks*
UITree_HooksMut(struct UITree* tree, int c)
{
    assert(c >= 0);
    if( !UITree_CompRuntimeHooks(tree, c) )
        UITree_CompSetRuntimeHooks(tree, c, UITree_HooksBlockNew());
    return UITree_CompRuntimeHooks(tree, c);
}

void
UITree_HooksFree(struct UITree* tree, int c)
{
    assert(c >= 0);
    UITree_HooksBlockFree(UITree_CompRuntimeHooks(tree, c));
    UITree_CompSetRuntimeHooks(tree, c, NULL);
}

struct UITreeRuntimeHooks*
UITree_HooksMutIn(
    struct UITree* tree,
    int c)
{
    assert(tree);
    assert(c >= 0);
    if( !UITree_CompRuntimeHooks(tree, c) )
    {
        UITree_CompSetRuntimeHooks(tree, c, (struct UITreeRuntimeHooks*)UITreeBlockPool_Take(
            &tree->hooks_pool, sizeof(struct UITreeRuntimeHooks)));
        if( !UITree_CompRuntimeHooks(tree, c) )
            UITree_CompSetRuntimeHooks(tree, c, UITree_HooksBlockNew());
        assert(UITree_CompRuntimeHooks(tree, c));
    }
    return UITree_CompRuntimeHooks(tree, c);
}

void
UITree_HooksReleaseTo(
    struct UITree* tree,
    int c)
{
    struct UITreeRuntimeHooks* hooks;
    assert(tree);
    assert(c >= 0);
    hooks = UITree_CompRuntimeHooks(tree, c);
    if( !hooks )
        return;
    UITree_CompSetRuntimeHooks(tree, c, NULL);
    UITree_HooksBlockClearTo(&tree->hook_argv_pool, hooks);
    if( !UITreeBlockPool_Give(&tree->hooks_pool, hooks, UITREE_BLOCK_POOL_MAX) )
        ToriMem_Free(ToriMem_Ui(), hooks);
}

/* The key UITree_FindChildBySubid matches a child on: its dynamic slot for
 * cc_create'd children, the low half of its uid for cache-baked ones. Immutable
 * while the child is linked (both fields are set once, at push). */
static int32_t
uitree_child_key(struct UITree const* tree, int child)
{
    if( UITree_CompPluginOwner(tree, child) ) return -1;
    return UITree_CompDynamic(tree, child) ? UITree_CompDynamicChildIndex(tree, child) : (UITree_CompComponentId(tree, child) & 0xFFFF);
}

/* Slot a key occupies in `child_key_index`: the dynamic half or the static one. */
static inline int32_t
uitree_child_key_slot(struct UITree const* tree, int child, int32_t key, int32_t cap)
{
    return UITree_CompDynamic(tree, child) ? key : cap + key;
}

static void
uitree_child_index_drop(struct UITree* tree, int parent)
{
    ToriMem_Free(ToriMem_Ui(), UITree_CompChildKeyIndex(tree, parent));
    UITree_CompSetChildKeyIndex(tree, parent, NULL);
    UITree_CompSetChildKeyIndexCap(tree, parent, 0);
}

/* ---- the reachable-children sidecar (UITreeComponent::visible_children) --- */

static void
uitree_visible_children_invalidate(struct UITree* tree, int32_t parent)
{
    if( parent < 0 || (uint32_t)parent >= tree->component_count )
        return;
    UITree_CompSetVisibleChildrenValid(tree, parent, 0);
}

static void
uitree_visible_children_push(struct UITree* tree, int p, int32_t child)
{
    if( UITree_CompVisibleChildCount(tree, p) == UITree_CompVisibleChildCapacity(tree, p) )
    {
        int32_t cap = UITree_CompVisibleChildCapacity(tree, p) ? UITree_CompVisibleChildCapacity(tree, p) * 2 : 8;
        int32_t* grown = ToriMem_Realloc(ToriMem_Ui(), UITree_CompVisibleChildren(tree, p), (size_t)cap * sizeof(int32_t));
        assert(grown);
        UITree_CompSetVisibleChildren(tree, p, grown);
        UITree_CompSetVisibleChildCapacity(tree, p, cap);
    }
    int32_t const n = UITree_CompVisibleChildCount(tree, p);
    UITree_CompVisibleChildren(tree, p)[n] = child;
    UITree_CompSetVisibleChildCount(tree, p, n + 1);
}

static void
uitree_visible_children_rebuild(struct UITree* tree, int32_t parent)
{
    UITree_CompSetVisibleChildCount(tree, parent, 0);
    for( int32_t child = UITree_CompFirstChild(tree, parent); child >= 0; child = UITree_CompNextSibling(tree, child) )
        if( !UITree_ChildHiddenForWalks(tree, child) )
            uitree_visible_children_push(tree, parent, child);
    UITree_CompSetVisibleChildrenValid(tree, parent, 1);
}

/* A child appended at the tail of `parent`'s sibling list (uitree_append_child):
 * the same position at the tail of the sidecar. */
static void
uitree_visible_children_appended(struct UITree* tree, int32_t parent, int32_t child)
{
    if( !UITree_CompVisibleChildrenValid(tree, parent) )
        return;
    if( !UITree_ChildHiddenForWalks(tree, child) )
        uitree_visible_children_push(tree, parent, child);
}

static int32_t
uitree_visible_children_find(struct UITree const* tree, int p, int32_t child)
{
    for( int32_t i = 0; i < UITree_CompVisibleChildCount(tree, p); i++ )
        if( UITree_CompVisibleChildren(tree, p)[i] == child )
            return i;
    return -1;
}

/* A child leaving `parent`'s sibling list, or becoming unreachable in place. */
static void
uitree_visible_children_removed(struct UITree* tree, int32_t parent, int32_t child)
{
    int p;
    int32_t at;
    if( parent < 0 || (uint32_t)parent >= tree->component_count )
        return;
    p = parent;
    if( !UITree_CompVisibleChildrenValid(tree, p) )
        return;
    at = uitree_visible_children_find(tree, p, child);
    if( at < 0 )
        return;
    memmove(&UITree_CompVisibleChildren(tree, p)[at], &UITree_CompVisibleChildren(tree, p)[at + 1],
            (size_t)(UITree_CompVisibleChildCount(tree, p) - at - 1) * sizeof(int32_t));
    UITree_CompSetVisibleChildCount(tree, p, UITree_CompVisibleChildCount(tree, p) - 1);
}

/* A reachability flag on `idx` changed (uitree_note_mutation). Becoming
 * unreachable is a removal in place; becoming reachable needs its sibling
 * position, which only the chain knows, so that direction rebuilds -- it is
 * the rare direction (a hidden chat line is hidden for good). */
static void
uitree_visible_children_reconcile(struct UITree* tree, int32_t idx)
{
    int32_t const parent = UITree_CompParent(tree, idx);
    int p;
    bool hidden;
    bool present;
    if( parent < 0 || (uint32_t)parent >= tree->component_count )
        return;
    p = parent;
    if( !UITree_CompVisibleChildrenValid(tree, p) )
        return;
    hidden = UITree_ChildHiddenForWalks(tree, idx);
    present = uitree_visible_children_find(tree, p, idx) >= 0;
    if( hidden && present )
        uitree_visible_children_removed(tree, parent, idx);
    else if( !hidden && !present )
        UITree_CompSetVisibleChildrenValid(tree, p, 0);
}

int32_t const*
UITree_VisibleChildren(struct UITree const* tree, int32_t parent, int32_t* out_count)
{
    /* Scratch, not tree state -- the same argument as UITree::emit_visited. */
    struct UITree* mut = (struct UITree*)tree;
    int p;
    assert(tree);
    assert(out_count);
    assert(parent >= 0);
    assert((uint32_t)parent < tree->component_count);
    p = parent;
    if( !UITree_CompVisibleChildrenValid(mut, p) )
        uitree_visible_children_rebuild(mut, parent);
    *out_count = UITree_CompVisibleChildCount(mut, p);
    return UITree_CompVisibleChildren(mut, p);
}

/* Fold a newly appended child into its parent's key ceiling. Leaves an unknown
 * ceiling unknown — the next lookup recomputes it once. */
static void
uitree_child_key_added(
    struct UITree* tree,
    int32_t parent_index,
    int32_t child_index)
{
    if( parent_index < 0 || (uint32_t)parent_index >= tree->component_count )
        return;

    int32_t const key = uitree_child_key(tree, child_index);
    if( key < 0 ) return;

    if( UITree_CompChildKeyIndex(tree, parent_index) )
    {
        int32_t const cap = UITree_CompChildKeyIndexCap(tree, parent_index);
        if( key < 0 || key >= cap )
        {
            /* Outside the built range: the next long walk sizes a new map. */
            uitree_child_index_drop(tree, parent_index);
        }
        else
        {
            int32_t const slot = uitree_child_key_slot(tree, child_index, key, cap);
            if( UITree_CompChildKeyIndex(tree, parent_index)[slot] >= 0 )
            {
                /* A second live child on this key: only the walk can say which
                 * one comes first in sibling order. */
                UITree_CompSetChildKeyIndexBad(tree, parent_index, 1);
                uitree_child_index_drop(tree, parent_index);
            }
            else
            {
                UITree_CompChildKeyIndex(tree, parent_index)[slot] = child_index;
            }
        }
    }

    if( UITree_CompChildKeyMax(tree, parent_index) == UITREE_CHILD_KEY_UNKNOWN )
        return;
    if( UITree_CompChildKeyMax(tree, parent_index) == UITREE_CHILD_KEY_NONE || key > UITree_CompChildKeyMax(tree, parent_index) )
        UITree_CompSetChildKeyMax(tree, parent_index, key);
}

/* Removing a child can only lower the ceiling, and only if it *was* the ceiling —
 * so replace-in-slot rebuilds (which delete a row below the ceiling and re-create
 * it) keep a usable ceiling instead of invalidating it every row. */
static void
uitree_child_key_removed(
    struct UITree* tree,
    int32_t parent_index,
    int32_t child_index)
{
    if( parent_index < 0 || (uint32_t)parent_index >= tree->component_count )
        return;

    int32_t const key = uitree_child_key(tree, child_index);
    if( key < 0 ) return;

    if( UITree_CompChildKeyIndex(tree, parent_index) && key >= 0 && key < UITree_CompChildKeyIndexCap(tree, parent_index) )
    {
        int32_t const cap = UITree_CompChildKeyIndexCap(tree, parent_index);
        int32_t const slot = uitree_child_key_slot(tree, child_index, key, cap);
        /* Only clear the slot this child actually owns: a replace-in-slot
         * rebuild reclaims the old row before pushing the new one, so leaving
         * the map allocated (and merely emptied) is what keeps the rebuild
         * linear instead of dropping the map 500 times. */
        if( UITree_CompChildKeyIndex(tree, parent_index)[slot] == child_index )
            UITree_CompChildKeyIndex(tree, parent_index)[slot] = -1;
    }

    if( UITree_CompChildKeyMax(tree, parent_index) == UITREE_CHILD_KEY_UNKNOWN )
        return;
    if( key >= UITree_CompChildKeyMax(tree, parent_index) )
        UITree_CompSetChildKeyMax(tree, parent_index, UITREE_CHILD_KEY_UNKNOWN);
}

/* Build the key->child map for `parent_index` from one sibling walk. Called
 * only after a lookup has already had to walk a long list, so short containers
 * (the overwhelming majority) never pay for it. A parent whose children carry
 * duplicate keys is marked bad and keeps walking: the map cannot express "first
 * in sibling order wins" between two children on one key. */
static void
uitree_child_index_build(struct UITree* tree, int32_t parent_index)
{
    if( UITree_CompChildKeyIndexBad(tree, parent_index) )
        return;

    int32_t max_key = -1;
    for( int32_t child = UITree_CompFirstChild(tree, parent_index); child >= 0;
         child = UITree_CompNextSibling(tree, child) )
    {
        int32_t const key = uitree_child_key(tree, child);
        if( key > max_key )
            max_key = key;
    }
    /* Keys above the masked comparison's range are not addressable through the
     * map (UITree_FindChildBySubid only takes the fast path for sub_id <= 0xFFFF). */
    if( max_key < 0 || max_key > 0xFFFF )
        return;

    int32_t const cap = max_key + 1;
    int32_t* index = ToriMem_Alloc(ToriMem_Ui(), (size_t)cap * 2u * sizeof(int32_t));
    assert(index);
    for( int32_t i = 0; i < cap * 2; i++ )
        index[i] = -1;

    for( int32_t child = UITree_CompFirstChild(tree, parent_index); child >= 0;
         child = UITree_CompNextSibling(tree, child) )
    {
        int32_t const key = uitree_child_key(tree, child);
        if( key < 0 || key >= cap )
            continue;
        int32_t const slot = uitree_child_key_slot(tree, child, key, cap);
        if( index[slot] >= 0 )
        {
            UITree_CompSetChildKeyIndexBad(tree, parent_index, 1);
            ToriMem_Free(ToriMem_Ui(), index);
            return;
        }
        index[slot] = child;
    }

    uitree_child_index_drop(tree, parent_index);
    UITree_CompSetChildKeyIndex(tree, parent_index, index);
    UITree_CompSetChildKeyIndexCap(tree, parent_index, cap);
}

/* Ceiling for `parent_index`, walking the sibling list once if it is unknown.
 * The walk costs what a single by-sub-id scan costs, and every lookup until the
 * next invalidating mutation is then O(1). */
static int32_t
uitree_child_key_ceiling(
    struct UITree* tree,
    int32_t parent_index)
{
    if( UITree_CompChildKeyMax(tree, parent_index) != UITREE_CHILD_KEY_UNKNOWN )
        return UITree_CompChildKeyMax(tree, parent_index);

    int32_t max = UITREE_CHILD_KEY_NONE;
    for( int32_t child = UITree_CompFirstChild(tree, parent_index); child >= 0;
         child = UITree_CompNextSibling(tree, child) )
    {
        int32_t const key = uitree_child_key(tree, child);
        if( max == UITREE_CHILD_KEY_NONE || key > max )
            max = key;
    }
    UITree_CompSetChildKeyMax(tree, parent_index, max);
    return max;
}

/* Append `child_index` to `parent_index`'s sibling list. The parent's
 * last_child_hint short-circuits the walk to the tail; it is only trusted when
 * it still looks like a live last child of this parent (and is not the node
 * being linked, which a recycled slot can make it), so a stale hint costs one
 * validation and falls back to the walk. */
static void
uitree_append_child(
    struct UITree* tree,
    int32_t parent_index,
    int32_t child_index)
{
    if( UITree_CompFirstChild(tree, parent_index) < 0 )
    {
        UITree_CompSetFirstChild(tree, parent_index, child_index);
        UITree_CompSetLastChildHint(tree, parent_index, child_index);
        uitree_visible_children_appended(tree, parent_index, child_index);
        return;
    }

    int32_t walk = UITree_CompLastChildHint(tree, parent_index);
    if( walk < 0 || (uint32_t)walk >= tree->component_count || walk == child_index ||
        UITree_CompFreed(tree, walk) || UITree_CompParent(tree, walk) != parent_index ||
        UITree_CompNextSibling(tree, walk) >= 0 )
    {
        walk = UITree_CompFirstChild(tree, parent_index);
        while( UITree_CompNextSibling(tree, walk) >= 0 )
            walk = UITree_CompNextSibling(tree, walk);
    }
    if( walk == child_index )
        return; /* already the tail */
    UITree_CompSetNextSibling(tree, walk, child_index);
    UITree_CompSetLastChildHint(tree, parent_index, child_index);
    uitree_visible_children_appended(tree, parent_index, child_index);
}

static int32_t
link_under_parent(
    struct UITree* tree,
    int32_t parent_index,
    int32_t new_index)
{
    tree->canvas_candidates_valid = 0;
    uitree_timer_order_note_link(tree, new_index);
    UITree_CompSetParent(tree, new_index, parent_index);
    /* Preserve first_child (bake may attach children before the parent is
     * linked into the root list). */
    UITree_CompSetNextSibling(tree, new_index, -1);

    if( parent_index >= 0 && (uint32_t)parent_index >= tree->component_count )
    {
        TORIRS_ERR("uitree: invalid parent index %d for child %d (count=%u)\n",
            (int)parent_index,
            (int)new_index,
            tree->component_count);
        parent_index = -1;
        UITree_CompSetParent(tree, new_index, -1);
    }

    if( parent_index < 0 )
    {
        UITree_CompSetParent(tree, new_index, -1);
        if( tree->root_index < 0 )
        {
            tree->root_index = new_index;
            tree->last_root_index = new_index;
        }
        else
        {
            int32_t walk = tree->last_root_index;
            if( walk < 0 || (uint32_t)walk >= tree->component_count || walk == new_index ||
                UITree_CompParent(tree, walk) >= 0 )
            {
                walk = tree->root_index;
                while( UITree_CompNextSibling(tree, walk) >= 0 )
                    walk = UITree_CompNextSibling(tree, walk);
            }
            if( walk != new_index )
                UITree_CompSetNextSibling(tree, walk, new_index);
            tree->last_root_index = new_index;
        }
        return new_index;
    }

    uitree_append_child(tree, parent_index, new_index);
    return new_index;
}

void
UITree_LinkUnderParent(
    struct UITree* tree,
    int32_t parent_index,
    int32_t child_index)
{
    assert(tree);
    assert(child_index >= 0);
    assert((uint32_t)child_index < tree->component_count);
    if( parent_index == UITREE_PARENT_UNLINKED )
        return;
    link_under_parent(tree, parent_index, child_index);
}

static void uitree_slot_live_link(struct UITree* tree, int32_t idx);
static void uitree_slot_free_unlink(struct UITree* tree, int32_t idx);

static int32_t
push_element_unlinked(struct UITree* tree)
{
    int32_t idx;
    bool from_free_list = false;
    (void)from_free_list; /* read only by an assert */

    /* Reuse a reclaimed slot before growing — keeps the array bounded under the
     * CC_DELETEALL + CC_CREATE rebuild pattern (TS parity: deleted widgets leave
     * the uid map and their storage is recycled). */
    if( tree->free_head >= 0 )
    {
        idx = tree->free_head;
        from_free_list = true;
        uitree_slot_free_unlink(tree, idx);
        /* A freed slot has not been touched since its node was reclaimed, so
         * it is cold; a rebuild takes hundreds in a row. Ask for the next one
         * now and it has arrived by the time the next node is pushed. */
        if( tree->free_head >= 0 )
            __builtin_prefetch(&tree->components[tree->free_head], 1);
    }
    else
    {
        if( tree->component_count >= tree->component_capacity )
        {
            /*
             * Three-halves, not double. The array grows to the high-water of
             * SIMULTANEOUS components (the free list is used first) and gives
             * the tail back only at a close (UITree_Trim), so doubling would
             * round that high-water up to the next power of two for as long as
             * the interface stays open. Three-halves lands nearer the true
             * count and halves the copy that a grow has to hold live.
             *
             * The step stays at least one so the sequence cannot stall on a
             * small capacity where integer division rounds the growth away.
             */
            uint32_t new_capacity =
                tree->component_capacity == 0
                    ? 16
                    : tree->component_capacity + (tree->component_capacity >> 1) + 1;
            struct UITreeComponent* new_components =
                ToriMem_Realloc(ToriMem_Ui(), tree->components, new_capacity * sizeof(struct UITreeComponent));
            tree->components = new_components;
            tree->component_capacity = new_capacity;
            uitree_all_sets_ensure_pos(tree, new_capacity);
        }
        idx = (int32_t)tree->component_count++;
    }

    /* Retained native caches may outlive the tree they originally read.
     * A process-wide nonce prevents their index/incarnation pairs from ever
     * matching a component allocated in another tree.
     *
     * Taken BEFORE the node is cleared. On x86 an atomic add cannot complete
     * until every earlier store has left the store buffer, and the 568 bytes
     * cleared below are stores to a cold slot: taken after them, this one
     * add waited on all of those cache misses, once a node. */
    static _Atomic uint64_t next_incarnation = 1;
    uint64_t const incarnation = atomic_fetch_add(&next_incarnation, 1);
    if( !incarnation ) abort();
    /* A recycled slot gave its ext record back when it was reclaimed. */
    assert(!from_free_list || uitree_comp_at(tree, idx)->ext == 0);
    memset(uitree_comp_at_mut(tree, idx), 0, sizeof(struct UITreeComponent));
    UITree_CompSetIncarnation(tree, idx, incarnation);
    UITree_CompSetParent(tree, idx, -1);
    UITree_CompSetFirstChild(tree, idx, -1);
    UITree_CompSetNextSibling(tree, idx, -1);
    UITree_CompSetLastChildHint(tree, idx, -1);
    UITree_CompSetChildKeyMax(tree, idx, UITREE_CHILD_KEY_NONE);
    uitree_slot_live_link(tree, idx);
    UITree_CompSetComponentId(tree, idx, -1);
    UITree_CompSetItemId(tree, idx, UITREE_NO_OBJ);
    UITree_CompSetOverLayerId(tree, idx, -1);
    UITree_CompSetDragRenderAreaUid(tree, idx, -1);
    UITree_CompSetDragRenderAreaChildIndex(tree, idx, -1);
    UITree_CompSetDragVisualTrans(tree, idx, -1);
    /* Widget.field4122 starts at 4 in the rev239 gamepack.  method5229 uses
     * that value as the boundary between ordinary component operations and
     * CC_OP_LOW_PRIORITY: leaving calloc's zero here incorrectly demoted ops
     * 2..4 on every script-created item cell (including the bank's default
     * Deposit operation), so a short left click found no normal default row. */
    UITree_CompSetTargetPriority(tree, idx, 4);
    UITree_CompSetIsDirty(tree, idx, 1);
    uitree_topo_bump(tree, __LINE__);
    tree->canvas_candidates_valid = 0;
    tree->generation++;
    return idx;
}

static int32_t
push_element(
    struct UITree* tree,
    int32_t parent_index)
{
    int32_t idx = push_element_unlinked(tree);
    if( idx < 0 )
        return -1;
    if( parent_index == UITREE_PARENT_UNLINKED )
        return idx;
    link_under_parent(tree, parent_index, idx);
    return idx;
}

static uint32_t uitree_id_hash(int component_id);

static int
UITree_AllocateDynamicComponentId(
    struct UITree* tree,
    int iface_id)
{
    assert(tree);

    uint16_t next = tree->next_dynamic_uid;
    /* Good only while the map is in step: that is when they are maintained. */
    uint16_t const* const counts =
        tree->id_index_valid && tree->id_index_gen == tree->id_generation ? tree->id_high_counts
                                                                           : NULL;
    if( next < 0x8000u )
        next = 0x8000u;

    for( int i = 0; i < 0x8000; i++ )
    {
        uint16_t const child_id = next;
        int const uid = (iface_id << 16) | (int)child_id;
        next = (uint16_t)((child_id + 1u) & 0xffffu);
        if( next < 0x8000u )
            next = 0x8000u;
        /* No live node in any interface has this low id: the id is free, and
         * the map need not be asked (see id_high_counts). */
        if( counts && counts[child_id - 0x8000u] == 0 )
        {
            /* The node about to be pushed is indexed under this id a moment
             * from now, at a slot of the map nothing has touched lately: ask
             * for it, so the insert does not wait on it. */
            uint32_t const h = uitree_id_hash(uid) & (tree->id_index_cap - 1);
            __builtin_prefetch(&tree->id_index_keys[h], 1);
            __builtin_prefetch(&tree->id_index_vals[h], 1);
            tree->next_dynamic_uid = next;
            return uid;
        }
        if( UITree_FindByComponentId(tree, uid) < 0 )
        {
            tree->next_dynamic_uid = next;
            return uid;
        }
    }

    for( uint16_t child_id = 0x8000u; child_id != 0u; child_id++ )
    {
        int const uid = (iface_id << 16) | (int)child_id;
        if( UITree_FindByComponentId(tree, uid) < 0 )
            return uid;
    }
    return (iface_id << 16) | 0xffff;
}

static int32_t
UITree_ResolveComponentTarget(
    struct UITree const* tree,
    int component_id,
    int active_component)
{
    if( component_id >= 0 )
        return UITree_FindByComponentId(tree, component_id);
    if( active_component >= 0 )
        return UITree_FindByComponentId(tree, active_component);
    return -1;
}

static void
UITree_UnlinkChild(
    struct UITree* tree,
    int32_t parent_index,
    int32_t child_index)
{
    if( parent_index < 0 || child_index < 0 || (uint32_t)parent_index >= tree->component_count ||
        (uint32_t)child_index >= tree->component_count )
        return;

    int32_t prev = -1;
    int32_t walk = UITree_CompFirstChild(tree, parent_index);
    while( walk >= 0 )
    {
        if( walk == child_index )
        {
            int32_t const next = UITree_CompNextSibling(tree, walk);
            if( prev < 0 )
                UITree_CompSetFirstChild(tree, parent_index, next);
            else
                UITree_CompSetNextSibling(tree, prev, next);
            uitree_child_key_removed(tree, parent_index, walk);
            uitree_visible_children_removed(tree, parent_index, walk);
            uitree_timer_order_note_link(tree, walk);
            UITree_CompSetParent(tree, walk, -1);
            UITree_CompSetNextSibling(tree, walk, -1);
            UITree_CompSetIsDirty(tree, parent_index, 1);
            uitree_topo_bump(tree, __LINE__);
            tree->canvas_candidates_valid = 0;
            tree->generation++;
            return;
        }
        prev = walk;
        walk = UITree_CompNextSibling(tree, walk);
    }
}

static void
UITree_UnlinkFromRootList(
    struct UITree* tree,
    int32_t child_index)
{
    assert(tree);
    assert(child_index >= 0);
    assert((uint32_t)child_index < tree->component_count);

    if( tree->root_index < 0 )
        return;
    uitree_timer_order_note_link(tree, child_index);

    if( tree->root_index == child_index )
    {
        tree->root_index = UITree_CompNextSibling(tree, child_index);
        if( tree->last_root_index == child_index )
            tree->last_root_index = tree->root_index;
        UITree_CompSetNextSibling(tree, child_index, -1);
        UITree_CompSetParent(tree, child_index, -1);
        tree->canvas_candidates_valid = 0;
        tree->generation++;
        return;
    }

    int32_t prev = tree->root_index;
    int32_t walk = UITree_CompNextSibling(tree, prev);
    while( walk >= 0 )
    {
        if( walk == child_index )
        {
            UITree_CompSetNextSibling(tree, prev, UITree_CompNextSibling(tree, walk));
            if( tree->last_root_index == child_index )
                tree->last_root_index = prev;
            UITree_CompSetNextSibling(tree, walk, -1);
            UITree_CompSetParent(tree, walk, -1);
            tree->canvas_candidates_valid = 0;
            tree->generation++;
            return;
        }
        prev = walk;
        walk = UITree_CompNextSibling(tree, walk);
    }
}

bool
UITree_Reparent(
    struct UITree* tree,
    int32_t child_index,
    int32_t new_parent_index)
{
    assert(tree);
    if( child_index < 0 ||
        (uint32_t)child_index >= tree->component_count ||
        UITree_CompFreed(tree, child_index) ||
        new_parent_index < -1 )
        return false;
    if( new_parent_index >= 0 && (uint32_t)new_parent_index < tree->component_count &&
        UITree_CompPluginOwner(tree, new_parent_index) &&
        UITree_CompPluginOwner(tree, new_parent_index) != UITree_CompPluginOwner(tree, child_index) )
        return false;
    /* Validate the entire proposed ancestor chain before changing any links. */
    int32_t ancestor = new_parent_index;
    uint32_t visited = 0;
    while( ancestor >= 0 )
    {
        if( (uint32_t)ancestor >= tree->component_count || ancestor == child_index ||
            UITree_CompFreed(tree, ancestor) || visited++ >= tree->component_count )
            return false;
        ancestor = UITree_CompParent(tree, ancestor);
    }

    int32_t old_parent = UITree_CompParent(tree, child_index);
    if( old_parent == new_parent_index )
        return true;

    if( old_parent >= 0 )
        UITree_UnlinkChild(tree, old_parent, child_index);
    else
        UITree_UnlinkFromRootList(tree, child_index);
    uitree_timer_order_note_link(tree, child_index);

    /* Preserve first_child subtree; only splice into new sibling list. */
    UITree_CompSetParent(tree, child_index, new_parent_index);
    UITree_CompSetNextSibling(tree, child_index, -1);
    UITree_CompSetIsDirty(tree, child_index, 1);
    uitree_topo_bump(tree, __LINE__);
    UITree_CompSetLayoutResolved(tree, child_index, 0);
    /* The node that moved is known, and a box depends only on its ancestors:
     * the resolve recomputes it and its descendants. Without a node this cost
     * a sweep of the whole tree for every interface mounted. */
    UITree_LayoutInvalidateNode(tree, child_index);

    if( new_parent_index < 0 )
    {
        if( tree->root_index < 0 )
        {
            tree->root_index = child_index;
            tree->last_root_index = child_index;
        }
        else
        {
            int32_t walk = tree->last_root_index;
            if( walk < 0 || (uint32_t)walk >= tree->component_count ||
                UITree_CompParent(tree, walk) >= 0 )
            {
                walk = tree->root_index;
                while( UITree_CompNextSibling(tree, walk) >= 0 )
                    walk = UITree_CompNextSibling(tree, walk);
            }
            UITree_CompSetNextSibling(tree, walk, child_index);
            tree->last_root_index = child_index;
        }
    }
    else
    {
        uitree_append_child(tree, new_parent_index, child_index);
        uitree_child_key_added(tree, new_parent_index, child_index);
        UITree_CompSetIsDirty(tree, new_parent_index, 1);
        uitree_topo_bump(tree, __LINE__);
    }
    tree->canvas_candidates_valid = 0;
    tree->generation++;
    return true;
}

uint32_t
UITree_HotkeyEffectFromName(char const* name)
{
    assert(name);
    if( name[0] == '\0' )
        return 0;
    if( strcmp(name, "select_tab") == 0 )
        return UITREE_HOTKEY_EFFECT_SELECT_TAB;
    return 0;
}

int
UITree_ComponentHiddenOrOrphaned(
    struct UITree const* tree,
    int32_t idx)
{
    int guard;

    assert(tree);
    for( guard = 0; idx >= 0 && guard < 256; guard++ )
    {
        int component;

        assert((uint32_t)idx < tree->component_count);
        component = idx;
        if( UITree_CompFreed(tree, component) || UITree_CompHide(tree, component) || UITree_CompMountHidden(tree, component) )
            return 1;
        idx = UITree_CompParent(tree, component);
    }
    return 0;
}

char const*
UITree_ComponentTypeStr(enum UITreeComponentType type)
{
    switch( type )
    {
    case UIELEM_BUILTIN_COMPASS:
        return "compass";
    case UIELEM_BUILTIN_CROSS:
        return "cross";
    case UIELEM_BUILTIN_INKWELL:
        return "inkwell";
    case UIELEM_BUILTIN_LOGIN_INPUT:
        return "login_input";
    case UIELEM_BUILTIN_LOGIN_BUTTON:
        return "login_button";
    case UIELEM_BUILTIN_LOGIN_TOGGLE:
        return "login_toggle";
    case UIELEM_BUILTIN_LOGIN_MESSAGE:
        return "login_message";
    case UIELEM_BUILTIN_TITLE_PROGRESS:
        return "title_progress";
    case UIELEM_BUILTIN_TITLE_PROGRESS_TEXT:
        return "title_progress_text";
    case UIELEM_BUILTIN_TITLE_FLAMES:
        return "title_flames";
    case UIELEM_BUILTIN_MINIMENU:
        return "minimenu";
    case UIELEM_BUILTIN_HOVERTEXT:
        return "hovertext";
    case UIELEM_BUILTIN_MULTIWAY:
        return "multiway";
    case UIELEM_BUILTIN_REBOOT_TIMER:
        return "reboot_timer";
    case UIELEM_BUILTIN_ENTITY_OVERLAY:
        return "entity_overlay";
    case UIELEM_BUILTIN_DEBUG_OVERLAY:
        return "debug_overlay";
    case UIELEM_BUILTIN_MINIMAP:
        return "minimap";
    case UIELEM_BUILTIN_WORLD:
        return "world";
    case UIELEM_BUILTIN_SIDEBAR:
        return "sidebar";
    case UIELEM_BUILTIN_CHAT:
        return "chat";
    case UIELEM_BUILTIN_CHAT_BUTTON:
        return "chat_button";
    case UIELEM_BUILTIN_SPRITE:
        return "sprite";
    case UIELEM_BUILTIN_REDSTONE_TAB:
        return "redstone_tab";
    case UIELEM_BUILTIN_TAB_ICONS:
        return "tab_icons";
    case UIELEM_BUILTIN_PLAYERMODEL:
        return "playermodel";
    case UIELEM_BUILTIN_WORLDMAP:
        return "worldmap";
    case UIELEM_BUILTIN_WORLDMAP_OVERVIEW:
        return "worldmap_overview";
    case UIELEM_RS_TEXT:
        return "rs_text";
    case UIELEM_RS_GRAPHIC:
        return "rs_graphic";
    case UIELEM_RS_MODEL:
        return "rs_model";
    case UIELEM_RS_INV:
        return "rs_inv";
    case UIELEM_RS_LAYER:
        return "rs_layer";
    case UIELEM_RS_RECT:
        return "rs_rect";
    case UIELEM_RS_LINE:
        return "rs_line";
    case UIELEM_RS_ARC:
        return "rs_arc";
    case UIELEM_RS_INV_TEXT:
        return "rs_inv_text";
    case UIELEM_CC_OBJ:
        return "cc_obj";
    }
    return "unknown";
}

/* ---- ext records ----------------------------------------------------------
 * @see struct UITreeComponentExt. Record 0 holds the defaults and is never
 * handed out; a released record goes on the free list, linked through
 * `free_next`, and is the next one handed out. */

#define UITREE_EXT_MAX 0xffffu

static void
uitree_ext_defaults(struct UITreeComponentExt* e)
{
    memset(e, 0, sizeof(*e));
    e->node = -1;
    e->last_child_hint = -1;
    e->child_key_max = UITREE_CHILD_KEY_NONE;
    e->drag_render_area_uid = -1;
    e->drag_render_area_child_index = -1;
    e->drag_visual_trans = -1;
    /* Widget.field4122 starts at 4 in the rev239 gamepack. method5229 uses
     * that value as the boundary between ordinary component operations and
     * CC_OP_LOW_PRIORITY: a zero here demoted ops 2..4 on every
     * script-created item cell (including the bank's default Deposit
     * operation), so a short left click found no normal default row. */
    e->target_priority = 4;
}

static void
uitree_ext_init(struct UITree* tree)
{
    assert(tree);
    tree->ext_capacity = 16;
    tree->exts = ToriMem_Alloc(ToriMem_Ui(), tree->ext_capacity * sizeof(struct UITreeComponentExt));
    assert(tree->exts);
    uitree_ext_defaults(&tree->exts[0]);
    tree->ext_count = 1;
    tree->ext_live = 0;
    tree->ext_free_head = 0;
}

/* The ext records' two intrusive lists, through list_prev / list_next; 0 ends
 * a list. Within this module on purpose: the tree owns its lists. */
static void
uitree_ext_list_push(
    struct UITree* tree,
    uint16_t* head,
    uint32_t e)
{
    struct UITreeComponentExt* r = &tree->exts[e];
    r->list_prev = 0;
    r->list_next = *head;
    if( *head )
        tree->exts[*head].list_prev = (uint16_t)e;
    *head = (uint16_t)e;
}

static void
uitree_ext_list_unlink(
    struct UITree* tree,
    uint16_t* head,
    uint32_t e)
{
    struct UITreeComponentExt* r = &tree->exts[e];
    if( r->list_prev )
        tree->exts[r->list_prev].list_next = r->list_next;
    else
    {
        assert(*head == e);
        *head = r->list_next;
    }
    if( r->list_next )
        tree->exts[r->list_next].list_prev = r->list_prev;
    r->list_prev = 0;
    r->list_next = 0;
}

struct UITreeComponentExt*
UITree_ExtMut(struct UITree* tree, int node)
{
    struct UITreeComponent* c = uitree_comp_at_mut(tree, node);
    uint32_t e;

    if( c->ext )
    {
        assert(tree->exts[c->ext].node == node);
        return &tree->exts[c->ext];
    }
    /* A freed slot has no fields to write; a write here is a use after free. */
    assert(!c->freed);
    if( tree->ext_free_head )
    {
        e = tree->ext_free_head;
        assert(tree->exts[e].node == -1);
        uitree_ext_list_unlink(tree, &tree->ext_free_head, e);
    }
    else
    {
        if( tree->ext_count >= tree->ext_capacity )
        {
            uint32_t cap = tree->ext_capacity + (tree->ext_capacity >> 1) + 1;
            if( cap > UITREE_EXT_MAX + 1u )
                cap = UITREE_EXT_MAX + 1u;
            /* 65,535 records is 65,535 live nodes carrying cold state. */
            assert(tree->ext_count < cap);
            struct UITreeComponentExt* grown =
                ToriMem_Realloc(ToriMem_Ui(), tree->exts, cap * sizeof(struct UITreeComponentExt));
            assert(grown);
            tree->exts = grown;
            tree->ext_capacity = cap;
        }
        e = tree->ext_count++;
    }
    uitree_ext_defaults(&tree->exts[e]);
    tree->exts[e].node = node;
    uitree_ext_list_push(tree, &tree->ext_use_head, e);
    c->ext = (uint16_t)e;
    tree->ext_live++;
    return &tree->exts[e];
}

/* Give back the node's record, if it has one. Its heap must already be freed
 * (uitree_component_free_owned). Exactly once per record: the node points at
 * it, and the record names the node, until this. */
static void
uitree_ext_release(struct UITree* tree, int node)
{
    struct UITreeComponent* c = uitree_comp_at_mut(tree, node);
    uint32_t const e = c->ext;

    if( !e )
        return;
    assert(e < tree->ext_count);
    assert(tree->exts[e].node == node);
    uitree_ext_list_unlink(tree, &tree->ext_use_head, e);
    tree->exts[e].node = -1;
    uitree_ext_list_push(tree, &tree->ext_free_head, e);
    assert(tree->ext_live > 0);
    tree->ext_live--;
    c->ext = 0;
}

/* The node slots' two intrusive lists, through list_prev / list_next; -1 ends
 * a list. The live list keeps a tail so it stays in push order. */
static void
uitree_slot_live_link(struct UITree* tree, int32_t idx)
{
    struct UITreeComponent* c = &tree->components[idx];
    c->list_prev = tree->live_tail;
    c->list_next = -1;
    if( tree->live_tail >= 0 )
        tree->components[tree->live_tail].list_next = idx;
    else
        tree->live_head = idx;
    tree->live_tail = idx;
    tree->live_count++;
}

static void
uitree_slot_live_unlink(struct UITree* tree, int32_t idx)
{
    struct UITreeComponent* c = &tree->components[idx];
    if( c->list_prev >= 0 )
        tree->components[c->list_prev].list_next = c->list_next;
    else
    {
        assert(tree->live_head == idx);
        tree->live_head = c->list_next;
    }
    if( c->list_next >= 0 )
        tree->components[c->list_next].list_prev = c->list_prev;
    else
    {
        assert(tree->live_tail == idx);
        tree->live_tail = c->list_prev;
    }
    c->list_prev = -1;
    c->list_next = -1;
    assert(tree->live_count > 0);
    tree->live_count--;
}

static void
uitree_slot_free_push(struct UITree* tree, int32_t idx)
{
    struct UITreeComponent* c = &tree->components[idx];
    c->list_prev = -1;
    c->list_next = tree->free_head;
    if( tree->free_head >= 0 )
        tree->components[tree->free_head].list_prev = idx;
    tree->free_head = idx;
}

static void
uitree_slot_free_unlink(struct UITree* tree, int32_t idx)
{
    struct UITreeComponent* c = &tree->components[idx];
    assert(c->freed);
    if( c->list_prev >= 0 )
        tree->components[c->list_prev].list_next = c->list_next;
    else
    {
        assert(tree->free_head == idx);
        tree->free_head = c->list_next;
    }
    if( c->list_next >= 0 )
        tree->components[c->list_next].list_prev = c->list_prev;
    c->list_prev = -1;
    c->list_next = -1;
}

struct UITree*
UITree_New(uint32_t hint)
{
    (void)hint;
    struct UITree* tree = ToriMem_Alloc(ToriMem_Ui(), sizeof(struct UITree));
    assert(tree);

    memset(tree, 0, sizeof(struct UITree));
    tree->root_index = -1;
    tree->last_root_index = -1;
    tree->free_head = -1;
    tree->live_head = -1;
    tree->live_tail = -1;
    tree->world_index = -1;
    tree->worldmap_index = -1;
    tree->entity_overlay_index = -1;
    uitree_ext_init(tree);
    static _Atomic uint64_t next_tree_instance = 1;
    tree->instance_id = atomic_fetch_add(&next_tree_instance, 1);
    if( !tree->instance_id ) abort(); /* Never recycle identity, even on overflow. */
    if( getenv("TORIRS_UI_MUTATION_AUDIT") ) UITree_GeometryAuditEnable(tree);
    return tree;
}

/* One fewer node carries CS1 scripts. The count exists so the per-tick CS1 pass
 * can skip its whole-tree scan on an if3/CS2 tree, where nothing has any — see
 * UITree_HasCS1Scripts. */
static void
uitree_cs1_script_nodes_drop(struct UITree* tree)
{
    assert(tree->cs1_script_nodes > 0);
    tree->cs1_script_nodes--;
}

struct UITreeModelRenderCache*
UITree_ModelRenderCacheMut(struct UITree* tree, int component)
{
    assert(component >= 0);
    assert(UITree_CompType(tree, component) == UIELEM_RS_MODEL);
    if( !UITree_CompModelRenderCache(tree, component) )
    {
        UITree_CompSetModelRenderCache(tree, component, ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(struct UITreeModelRenderCache)));
    }
    return UITree_CompModelRenderCache(tree, component);
}

/* Free a component's heap-owned resources and NULL the pointers so the slot is
 * safe to reuse and UITree_Free cannot double-free. */
static struct UITreeOwnedCount*
uitree_owned_count_find(struct UITree* tree, uint64_t owner, bool create)
{
    assert(tree);
    assert(owner);
    for( int i = 0; i < tree->owned_count_entries; i++ )
        if( tree->owned_counts[i].owner == owner )
            return &tree->owned_counts[i];
    if( !create || tree->owned_count_entries >= UITREE_OWNED_OWNERS_MAX )
        return NULL;
    struct UITreeOwnedCount* slot = &tree->owned_counts[tree->owned_count_entries++];
    slot->owner = owner;
    slot->live = 0;
    return slot;
}

/* Free a node's plugin widget edits -- or a parked list of them -- keeping the
 * tree's anchor edit count true. */
static void
uitree_widget_geometry_free_list(struct UITree* tree, struct UITreeWidgetGeometry* edit)
{
    assert(tree);
    while( edit )
    {
        struct UITreeWidgetGeometry* next = edit->next;
        if( edit->anchor_serial )
        {
            tree->widget_anchor_edits--;
            tree->anchor_generation++;
        }
        ToriMem_Free(ToriMem_Ui(), edit->text);
        ToriMem_Free(ToriMem_Ui(), edit);
        edit = next;
    }
}

void
UITree_ParkedEditsDrop(struct UITree* tree)
{
    assert(tree);
    for( int i = 0; i < tree->parked_edit_count; i++ )
        uitree_widget_geometry_free_list(tree, tree->parked_edits[i].edits);
    tree->parked_edit_count = 0;
}

/*
 * Take the plugin edits off a dynamic child a script is about to reclaim, and
 * park them under its identity. @see UITree::parked_edits.
 *
 * `parent_index` is passed because the delete paths unlink before they
 * reclaim. A node with no edits parks nothing, which is every node on a lane
 * no plugin dresses. A full table gives up its OLDEST entry: that is a node
 * deleted earliest in the frame, and the likeliest to stay deleted.
 */
static void
uitree_park_edits(struct UITree* tree, int32_t parent_index, int32_t idx)
{
    int c;
    struct UITreeParkedEdits* slot;

    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);
    assert(parent_index >= 0);
    assert((uint32_t)parent_index < tree->component_count);
    c = idx;
    if( !UITree_CompDynamic(tree, c) || UITree_CompPluginOwner(tree, c) || !UITree_CompWidgetGeometry(tree, c) )
        return;
    if( tree->parked_edit_count == UITREE_PARKED_EDITS_MAX )
    {
        uitree_widget_geometry_free_list(tree, tree->parked_edits[0].edits);
        memmove(tree->parked_edits, tree->parked_edits + 1,
                sizeof(tree->parked_edits[0]) * (UITREE_PARKED_EDITS_MAX - 1));
        tree->parked_edit_count--;
    }
    /* A native TEXT edit is about the string the script is about to rewrite
     * (a dialogue page's options are deleted and created again), so it does
     * not survive the rebuild: carried over it would draw the old option's
     * words over the new one, and nothing would ever take them back. */
    for( struct UITreeWidgetGeometry* e = UITree_CompWidgetGeometry(tree, c); e; e = e->next )
    {
        ToriMem_Free(ToriMem_Ui(), e->text);
        e->text = NULL;
        e->text_serial = 0;
        e->text_color_serial = 0;
        e->text_color = 0;
        /* Same for an obj or transparency re-lay: about the cell that is
         * going, and the copy of its native value with it. */
        e->obj_serial = 0;
        e->obj_native_saved = false;
        e->trans_serial = 0;
        e->trans_native_saved = false;
        e->hide_serial = 0;
        e->hide_native_saved = false;
    }
    slot = &tree->parked_edits[tree->parked_edit_count++];
    slot->parent_index = parent_index;
    slot->parent_component_id = UITree_CompComponentId(tree, parent_index);
    slot->sub_id = UITree_CompDynamicChildIndex(tree, c);
    slot->type = (int)UITree_CompType(tree, c);
    slot->edits = UITree_CompWidgetGeometry(tree, c);
    UITree_CompSetWidgetGeometry(tree, c, NULL);
}

static void uitree_anchor_node_remember(struct UITree* tree, int32_t idx);

/* A freshly created dynamic child takes back the edits its predecessor at the
 * same identity carried. */
static void
uitree_adopt_edits(struct UITree* tree, int32_t idx)
{
    int c;

    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);
    c = idx;
    for( int i = 0; i < tree->parked_edit_count; i++ )
    {
        struct UITreeParkedEdits const* slot = &tree->parked_edits[i];
        bool anchored = false;

        if( slot->parent_index != UITree_CompParent(tree, c) || slot->sub_id != UITree_CompDynamicChildIndex(tree, c) ||
            slot->type != (int)UITree_CompType(tree, c) ||
            slot->parent_component_id != UITree_CompComponentId(tree, UITree_CompParent(tree, c)) )
            continue;
        assert(!UITree_CompWidgetGeometry(tree, c));
        UITree_CompSetWidgetGeometry(tree, c, slot->edits);
        for( struct UITreeWidgetGeometry* e = UITree_CompWidgetGeometry(tree, c); e; e = e->next )
            anchored = anchored || e->anchor_serial != 0;
        if( anchored )
        {
            tree->anchor_generation++;
            uitree_anchor_node_remember(tree, idx);
        }
        tree->parked_edit_count--;
        memmove(tree->parked_edits + i, tree->parked_edits + i + 1,
                sizeof(tree->parked_edits[0]) * (size_t)(tree->parked_edit_count - i));
        return;
    }
}

/* ---- the tree's string pool (ui/uitree_pool.h) ---- */

char*
UITreeStringPool_Dup(struct UITreeStringPool* pool, char const* text)
{
    char* cell;
    size_t n;
    assert(pool);
    assert(text);
    n = strlen(text) + 1;
    if( !UITREE_POOLS_ON || n > UITREE_STRING_CELL )
        return NULL;
    cell = (char*)pool->free_cells;
    if( cell )
    {
        memcpy(&pool->free_cells, cell, sizeof(void*));
    }
    else
    {
        if( pool->fresh == 0 )
        {
            struct UITreeStringChunk* chunk =
                (struct UITreeStringChunk*)ToriMem_Alloc(ToriMem_Ui(), sizeof(*chunk));
            assert(chunk);
            chunk->next = pool->chunks;
            pool->chunks = chunk;
            pool->fresh = UITREE_STRING_CHUNK_CELLS;
        }
        pool->fresh--;
        cell = pool->chunks->cells + (size_t)pool->fresh * UITREE_STRING_CELL;
    }
    /* A whole cell every time, so nothing of the last string is left in it. */
    memset(cell, 0, UITREE_STRING_CELL);
    memcpy(cell, text, n);
    pool->live++;
    return cell;
}

bool
UITreeStringPool_Free(struct UITreeStringPool* pool, char* text)
{
    assert(pool);
    assert(text);
    for( struct UITreeStringChunk* chunk = pool->chunks; chunk; chunk = chunk->next )
    {
        if( text >= chunk->cells && text < chunk->cells + sizeof(chunk->cells) )
        {
            assert(((size_t)(text - chunk->cells) % UITREE_STRING_CELL) == 0);
            assert(pool->live > 0);
            memcpy(text, &pool->free_cells, sizeof(void*));
            pool->free_cells = text;
            pool->live--;
            return true;
        }
    }
    return false;
}

void
UITreeStringPool_Release(struct UITreeStringPool* pool)
{
    assert(pool);
    assert(pool->live == 0);
    while( pool->chunks )
    {
        struct UITreeStringChunk* const chunk = pool->chunks;
        pool->chunks = chunk->next;
        ToriMem_Free(ToriMem_Ui(), chunk);
    }
    memset(pool, 0, sizeof(*pool));
}

/* A node's text: in the tree's string pool when it is short, an allocation of
 * its own when it is not. */
static char*
uitree_text_dup(struct UITree* tree, char const* text)
{
    char* copy;
    assert(tree);
    assert(text);
    copy = UITreeStringPool_Dup(&tree->string_pool, text);
    if( !copy )
    {
        copy = ToriMem_Strdup(ToriMem_Ui(), text);
        assert(copy);
    }
    return copy;
}

static void
uitree_text_free(struct UITree* tree, char* text)
{
    assert(tree);
    if( !text )
        return;
    if( !UITreeStringPool_Free(&tree->string_pool, text) )
        ToriMem_Free(ToriMem_Ui(), text);
}

/* Free a node's CS1 value scripts and comparators (on its ext record) and
 * zero their counts. The caller keeps UITree::cs1_script_nodes. */
static void
uitree_behavior_scripts_free(struct UITree* tree, int c)
{
    assert(tree);
    int const scripts_count = UITree_CompScriptsCount(tree, c);
    UITree_CompSetScriptsCount(tree, c, 0);
    if( !uitree_comp_at(tree, c)->ext )
        return;
    struct UITreeComponentExt* b = UITree_ExtMut(tree, c);
    if( b->scripts )
    {
        for( int s = 0; s < scripts_count; s++ )
            ToriMem_Free(ToriMem_Ui(), b->scripts[s]);
        ToriMem_Free(ToriMem_Ui(), b->scripts);
        b->scripts = NULL;
    }
    ToriMem_Free(ToriMem_Ui(), b->scripts_lengths);
    b->scripts_lengths = NULL;
    ToriMem_Free(ToriMem_Ui(), b->script_comparator);
    b->script_comparator = NULL;
    ToriMem_Free(ToriMem_Ui(), b->script_operand);
    b->script_operand = NULL;
    b->comparator_count = 0;
    b->script_kind = 0;
}

static void
uitree_component_free_owned(struct UITree* tree, int c)
{
    assert(tree);
    assert(c >= 0);
    if( UITree_CompPluginOwner(tree, c) )
    {
        struct UITreeOwnedCount* owned = uitree_owned_count_find(tree, UITree_CompPluginOwner(tree, c), false);
        /* No slot only when the owner table overflowed, which also makes the
         * create path count by hand; a slot that exists must not go negative. */
        if( owned )
        {
            assert(owned->live > 0);
            owned->live--;
        }
    }
    ToriMem_Free(ToriMem_Ui(), UITree_CompPluginKey(tree, c));
    UITree_CompSetPluginKey(tree, c, NULL);
    ToriMem_Free(ToriMem_Ui(), UITree_CompVisibleChildren(tree, c));
    UITree_CompSetVisibleChildren(tree, c, NULL);
    UITree_CompSetVisibleChildCount(tree, c, 0);
    UITree_CompSetVisibleChildCapacity(tree, c, 0);
    UITree_CompSetVisibleChildrenValid(tree, c, 0);
    uitree_widget_geometry_free_list(tree, UITree_CompWidgetGeometry(tree, c));
    UITree_CompSetWidgetGeometry(tree, c, NULL);
    if( UITree_CompModelRenderCache(tree, c) )
    {
        if( UITree_CompModelRenderCache(tree, c)->release )
            UITree_CompModelRenderCache(tree, c)->release(UITree_CompModelRenderCache(tree, c)->data);
        ToriMem_Free(ToriMem_Ui(), UITree_CompModelRenderCache(tree, c));
        UITree_CompSetModelRenderCache(tree, c, NULL);
    }
    if( UITree_CompType(tree, c) == UIELEM_RS_TEXT && UITree_CompRsText(tree, c)->text )
    {
        uitree_text_free(tree, (char*)UITree_CompRsText(tree, c)->text);
        UITree_CompRsTextMut(tree, c)->text = NULL;
    }
    if( UITree_CompType(tree, c) == UIELEM_RS_TEXT && UITree_CompRsText(tree, c)->text_active )
    {
        uitree_text_free(tree, (char*)UITree_CompRsText(tree, c)->text_active);
        UITree_CompRsTextMut(tree, c)->text_active = NULL;
    }
    if( UITree_CompType(tree, c) == UIELEM_RS_INV )
    {
        ToriMem_Free(ToriMem_Ui(), UITree_CompRsInv(tree, c)->slots);
        UITree_CompRsInvMut(tree, c)->slots = NULL;
    }
    if( UITree_CompType(tree, c) == UIELEM_BUILTIN_CHAT )
    {
        ToriMem_Free(ToriMem_Ui(), UITree_CompChatPtr(tree, c));
        UITree_CompSetChatPtr(tree, c, NULL);
    }
    if( UITree_CompType(tree, c) == UIELEM_BUILTIN_DEBUG_OVERLAY )
    {
        ToriMem_Free(ToriMem_Ui(), UITree_CompDebugOverlayPtr(tree, c));
        UITree_CompSetDebugOverlayPtr(tree, c, NULL);
    }
    if( UITree_CompType(tree, c) == UIELEM_BUILTIN_CHAT_BUTTON )
    {
        ToriMem_Free(ToriMem_Ui(), UITree_CompChatButtonPtr(tree, c));
        UITree_CompSetChatButtonPtr(tree, c, NULL);
    }
    if( UITree_CompType(tree, c) == UIELEM_BUILTIN_LOGIN_INPUT )
    {
        ToriMem_Free(ToriMem_Ui(), UITree_CompLoginInputPtr(tree, c));
        UITree_CompSetLoginInputPtr(tree, c, NULL);
    }
    ToriMem_Free(ToriMem_Ui(), UITree_CompChildKeyIndex(tree, c));
    UITree_CompSetChildKeyIndex(tree, c, NULL);
    UITree_CompSetChildKeyIndexCap(tree, c, 0);
    UITree_CompSetChildKeyIndexBad(tree, c, 0);
    uitree_text_free(tree, UITree_CompDataText(tree, c));
    UITree_CompSetDataText(tree, c, NULL);
    for( int i = 0; i < UITree_CompParamsCount(tree, c); i++ )
        ToriMem_Free(ToriMem_Ui(), UITree_CompParams(tree, c)[i].str);
    ToriMem_Free(ToriMem_Ui(), UITree_CompParams(tree, c));
    UITree_CompSetParams(tree, c, NULL);
    UITree_CompSetParamsCount(tree, c, 0);
    UITree_CompSetParamsCapacity(tree, c, 0);
    uitree_behavior_scripts_free(tree, c);
    /* Both runs, and the submenu block -- see ui/uitree_component_options.h. */
    UITree_MenuOptionsRelease(tree, c);
    UITree_MenuSubmenuFree(tree, c);
    UITree_OpKeysRelease(tree, c);
    UITree_HooksReleaseTo(tree, c);
}

static void uitree_id_index_note_removed(struct UITree* tree, int32_t idx);

/* Reclaim an already-unlinked component and its entire subtree: free owned
 * resources, clear the slot (component_id=-1 removes it from id lookups and
 * frees its uid for reuse), and push it onto the tree free-list. */
static void
uitree_reclaim_subtree(
    struct UITree* tree,
    int32_t idx)
{
    if( idx < 0 || (uint32_t)idx >= tree->component_count )
        return;

    if( UITree_CompFreed(tree, idx) )
        return;

    /* Callers unlink before reclaiming, but a reclaim of a still-linked node must
     * not leave its parent claiming a key that just went away. */
    uitree_child_key_removed(tree, UITree_CompParent(tree, idx), idx);
    uitree_visible_children_removed(tree, UITree_CompParent(tree, idx), idx);

    int32_t child = UITree_CompFirstChild(tree, idx);
    while( child >= 0 )
    {
        int32_t const next = UITree_CompNextSibling(tree, child);
        uitree_reclaim_subtree(tree, child);
        child = next;
    }

    if( UITree_CompScriptsCount(tree, idx) > 0 )
        uitree_cs1_script_nodes_drop(tree);
    /* A CC_DELETEALL can reclaim the node a drag is still running on. */
    UITree_SetComponentDragActive(tree, idx, 0);
    /* Drop live-set membership before clearing type/id/hooks. */
    uitree_live_unregister(tree, idx);
    /* Must read the id, so before the memset clears it. */
    uitree_id_index_note_removed(tree, idx);
    uitree_component_free_owned(tree, idx);
    /* The ext record goes back with the node, in the same step. */
    uitree_ext_release(tree, idx);
    uitree_slot_live_unlink(tree, idx);
    memset(uitree_comp_at_mut(tree, idx), 0, sizeof(struct UITreeComponent));
    UITree_CompSetParent(tree, idx, -1);
    UITree_CompSetFirstChild(tree, idx, -1);
    UITree_CompSetNextSibling(tree, idx, -1);
    UITree_CompSetLastChildHint(tree, idx, -1);
    UITree_CompSetChildKeyMax(tree, idx, UITREE_CHILD_KEY_NONE);
    UITree_CompSetComponentId(tree, idx, -1);
    UITree_CompSetItemId(tree, idx, UITREE_NO_OBJ);
    UITree_CompSetFreed(tree, idx, 1);
    uitree_slot_free_push(tree, idx);
    /* The id_generation bump lives in uitree_id_index_note_removed above, which
     * needs the id this memset has now cleared. */
}

void*
UITree_WalkScratchAcquire(struct UITree const* tree, int slot, size_t bytes)
{
    assert(tree);
    assert(slot >= 0);
    assert(slot < UITREE_WALK_SCRATCH_COUNT);
    assert(bytes > 0);

    /* Scratch, not tree state — see UITree::walk_scratch. */
    struct UITreeWalkScratch* scratch = &((struct UITree*)tree)->walk_scratch[slot];
    /* A nested acquire would hand the inner walk the outer walk's live events.
     * Nothing in the client does that today; if something starts to, it stops
     * here instead of returning a corrupt hit. */
    assert(!scratch->busy);
    if( scratch->bytes < bytes )
    {
        void* grown = ToriMem_Realloc(ToriMem_Ui(), scratch->mem, bytes);
        assert(grown);
        scratch->mem = grown;
        scratch->bytes = bytes;
        scratch->allocs++;
    }
    scratch->busy = 1;
    return scratch->mem;
}

void
UITree_WalkScratchRelease(struct UITree const* tree, int slot)
{
    assert(tree);
    assert(slot >= 0);
    assert(slot < UITREE_WALK_SCRATCH_COUNT);

    struct UITreeWalkScratch* scratch = &((struct UITree*)tree)->walk_scratch[slot];
    assert(scratch->busy);
    scratch->busy = 0;
}

uint32_t
UITree_WalkScratchAllocs(struct UITree const* tree)
{
    assert(tree);

    uint32_t total = 0;
    for( int i = 0; i < UITREE_WALK_SCRATCH_COUNT; i++ )
        total += tree->walk_scratch[i].allocs;
    return total;
}

uint32_t
UITree_WalkNodeVisits(struct UITree const* tree)
{
    assert(tree);
    return tree->walk_node_visits;
}

void
UITree_WalkCountNodeVisit(struct UITree const* tree)
{
    assert(tree);
    ((struct UITree*)tree)->walk_node_visits++;
}

void
UITree_Free(struct UITree* tree)
{
    assert(tree);

    /* The live list, not the array: a freed slot owns nothing. */
    for( int32_t i = UITree_LiveFirst(tree); i >= 0; i = UITree_LiveNext(tree, i) )
        uitree_component_free_owned(tree, i);
    UITreeRuns_Release(&tree->runs);
    UITreeBlockPool_Drain(&tree->hooks_pool);
    UITreeBlockPool_Drain(&tree->hook_argv_pool);
    UITreeStringPool_Release(&tree->string_pool);
    UITree_ParkedEditsDrop(tree);
    ToriMem_Free(ToriMem_Ui(), tree->id_index_keys);
    ToriMem_Free(ToriMem_Ui(), tree->id_index_vals);
    ToriMem_Free(ToriMem_Ui(), tree->id_high_counts);
    ToriMem_Free(ToriMem_Ui(), tree->timer_walk_order);
    ToriMem_Free(ToriMem_Ui(), tree->layout_order);
    ToriMem_Free(ToriMem_Ui(), tree->layout_depth);
    ToriMem_Free(ToriMem_Ui(), tree->layout_changed);
    ToriMem_Free(ToriMem_Ui(), tree->layout_dirty);
    ToriMem_Free(ToriMem_Ui(), tree->emit_visited);
    for( int i = 0; i < UITREE_WALK_SCRATCH_COUNT; i++ )
        ToriMem_Free(ToriMem_Ui(), tree->walk_scratch[i].mem);
    ToriMem_Free(ToriMem_Ui(), tree->canvas_candidate_ids);
    ToriMem_Free(ToriMem_Ui(), tree->anchor_nodes);
    UITree_FrameAnchorPlanFree(tree);
    uitree_all_sets_free(tree);
    UITree_FrameForget(tree);
    ToriMem_Free(ToriMem_Ui(), tree->components);
    ToriMem_Free(ToriMem_Ui(), tree->exts);
    if( tree->geometry_audit )
    {
        ToriMem_Free(ToriMem_Ui(), tree->geometry_audit->records);
        ToriMem_Free(ToriMem_Ui(), tree->geometry_audit);
    }
    ToriMem_Free(ToriMem_Ui(), tree);
}

/* ---- session checkpoint helpers (ui/uitree_checkpoint.c) ------------------
 * The checkpoint's copy lives in uitree_checkpoint.c; these are the parts of
 * it that need this file's private types and teardown. */

void
UITree_CheckpointFreeContents(struct UITree* tree)
{
    assert(tree);

    for( int32_t i = UITree_LiveFirst(tree); i >= 0; i = UITree_LiveNext(tree, i) )
        uitree_component_free_owned(tree, i);
    UITreeRuns_Release(&tree->runs);
    UITreeBlockPool_Drain(&tree->hooks_pool);
    UITreeBlockPool_Drain(&tree->hook_argv_pool);
    UITreeStringPool_Release(&tree->string_pool);
    UITree_ParkedEditsDrop(tree);
    ToriMem_Free(ToriMem_Ui(), tree->id_index_keys);
    ToriMem_Free(ToriMem_Ui(), tree->id_index_vals);
    ToriMem_Free(ToriMem_Ui(), tree->timer_walk_order);
    ToriMem_Free(ToriMem_Ui(), tree->layout_order);
    ToriMem_Free(ToriMem_Ui(), tree->layout_depth);
    ToriMem_Free(ToriMem_Ui(), tree->layout_changed);
    ToriMem_Free(ToriMem_Ui(), tree->layout_dirty);
    ToriMem_Free(ToriMem_Ui(), tree->canvas_candidate_ids);
    ToriMem_Free(ToriMem_Ui(), tree->anchor_nodes);
    UITree_FrameAnchorPlanFree(tree);
    uitree_all_sets_free(tree);
    UITree_FrameForget(tree);
    ToriMem_Free(ToriMem_Ui(), tree->components);
    tree->components = NULL;
    tree->component_count = 0;
    tree->component_capacity = 0;
    ToriMem_Free(ToriMem_Ui(), tree->exts);
    tree->exts = NULL;
    tree->ext_count = 0;
    tree->ext_capacity = 0;
    tree->ext_live = 0;
    tree->ext_free_head = 0;
    tree->ext_use_head = 0;
    tree->live_head = -1;
    tree->live_tail = -1;
    tree->live_count = 0;
    tree->free_head = -1;
    tree->id_index_keys = NULL;
    tree->id_index_vals = NULL;
    tree->id_index_cap = 0;
    tree->id_index_valid = 0;
    memset(tree->id_cache, 0, sizeof(tree->id_cache));
    ToriMem_Free(ToriMem_Ui(), tree->id_high_counts);
    tree->id_high_counts = NULL;
    tree->timer_walk_order = NULL;
    tree->timer_walk_order_cap = 0;
    tree->timer_walk_order_count = 0;
    tree->timer_walk_order_stale = 1;
    tree->layout_order = NULL;
    tree->layout_depth = NULL;
    tree->layout_changed = NULL;
    tree->layout_cap = 0;
    tree->layout_order_valid = 0;
    tree->layout_dirty = NULL;
    tree->layout_dirty_cap = 0;
    tree->layout_dirty_count = 0;
    tree->canvas_candidate_ids = NULL;
    tree->canvas_candidate_count = 0;
    tree->canvas_candidate_capacity = 0;
    tree->canvas_candidates_valid = 0;
    tree->anchor_nodes = NULL;
    tree->anchor_node_count = 0;
    tree->anchor_node_capacity = 0;
    tree->widget_anchor_edits = 0;
}

struct UITreeWidgetGeometry*
UITree_CheckpointGeometryDup(struct UITreeWidgetGeometry const* list)
{
    struct UITreeWidgetGeometry* head = NULL;
    struct UITreeWidgetGeometry** tail = &head;

    for( ; list; list = list->next )
    {
        struct UITreeWidgetGeometry* copy = ToriMem_Memdup(ToriMem_Ui(), list, sizeof(*copy));

        assert(copy);
        copy->next = NULL;
        if( list->text )
        {
            copy->text = ToriMem_Strdup(ToriMem_Ui(), list->text);
            assert(copy->text);
        }
        *tail = copy;
        tail = &copy->next;
    }
    return head;
}

int
UITree_CheckpointGeometryCount(struct UITreeWidgetGeometry const* list)
{
    int count = 0;

    for( ; list; list = list->next )
        count++;
    return count;
}

int
UITree_CheckpointGeometryEqual(
    struct UITreeWidgetGeometry const* a,
    struct UITreeWidgetGeometry const* b)
{
    for( ; a && b; a = a->next, b = b->next )
    {
        /* The serials are a process-wide clock; what was stated is compared. */
        if( a->owner != b->owner || a->projection_height != b->projection_height || a->x != b->x ||
            a->y != b->y || a->width != b->width || a->height != b->height || a->hidden != b->hidden ||
            a->outline != b->outline || a->anchor_relation != b->anchor_relation ||
            a->anchor_target.index != b->anchor_target.index || a->art_scene_id != b->art_scene_id ||
            a->mask_scene_id != b->mask_scene_id || a->text_color != b->text_color ||
            (a->text_serial != 0) != (b->text_serial != 0) ||
            strcmp(a->text ? a->text : "", b->text ? b->text : "") != 0 )
            return 0;
    }
    return a == b;
}

/* A tree root that is an interface group's pack root a script loaded and
 * nothing has opened: task_cs2_run's speculative bake (or a root the
 * spillover sweep hid), which sits at the root list with mount_hidden. */
static bool
uitree_root_is_unopened_group(
    struct UITree const* tree,
    int32_t root)
{
    return UITree_CompMountHidden(tree, root) && UITree_CompComponentId(tree, root) > 0 && (UITree_CompComponentId(tree, root) & 0xffff) == 0;
}

static void
uitree_live_register_subtree(
    struct UITree* tree,
    int32_t idx)
{
    uitree_live_register(tree, idx);
    for( int32_t child = UITree_CompFirstChild(tree, idx); child >= 0;
         child = UITree_CompNextSibling(tree, child) )
        uitree_live_register_subtree(tree, child);
}

static void
uitree_clear(
    struct UITree* tree,
    bool keep_unopened_groups)
{
    int32_t kept_first = -1;
    int32_t kept_last = -1;

    assert(tree);

    while( tree->root_index >= 0 )
    {
        int32_t root = tree->root_index;
        tree->root_index = UITree_CompNextSibling(tree, root);
        if( tree->last_root_index == root )
            tree->last_root_index = tree->root_index;
        UITree_CompSetNextSibling(tree, root, -1);
        UITree_CompSetParent(tree, root, -1);
        if( keep_unopened_groups && uitree_root_is_unopened_group(tree, root) )
        {
            if( kept_last >= 0 )
                UITree_CompSetNextSibling(tree, kept_last, root);
            else
                kept_first = root;
            kept_last = root;
            continue;
        }
        uitree_reclaim_subtree(tree, root);
    }
    tree->root_index = kept_first;
    tree->last_root_index = kept_last;
    /* A kept group was never opened, so no mount record names it as a child.
     * Every mount the table held, and the toplevel, closes with the tree. */
    if( tree->mount_listener )
    {
        for( int i = 0; i < tree->interface_parent_count; i++ )
            if( tree->interface_parents[i].group_id > 0 )
                tree->mount_listener(tree->mount_listener_user, tree->interface_parents[i].group_id, 0);
        if( tree->mount_root_group > 0 )
            tree->mount_listener(tree->mount_listener_user, tree->mount_root_group, 0);
    }
    tree->mount_root_group = -1;
    tree->interface_parent_count = 0;
    tree->canvas_candidates_valid = 0;
    tree->generation++;
    /* Every parent a parked entry names is gone, and its index may be reused. */
    UITree_ParkedEditsDrop(tree);
    /* Reclaim already unregistered each node; clear empties any leftover buckets. */
    uitree_all_sets_clear(tree);
    for( int32_t root = kept_first; root >= 0; root = UITree_CompNextSibling(tree, root) )
        uitree_live_register_subtree(tree, root);
    /* A plugin layout's hold names NODES, and every one of them has just
     * stopped existing. Dropping it rather than releasing it is deliberate:
     * there is nothing left to restore, and the frame's provider is asked
     * again once the new tree is baked. */
    UITree_FrameForget(tree);
    UITree_Trim(tree);
}

/* Grow-only would keep, for the life of the process, the largest number of
 * nodes and records ever open at once; these bound both arrays by what is open
 * now. Below half full, an array is cut to one and a half times its use. */
#define UITREE_TRIM_MIN_CAPACITY 16u

static uint32_t
uitree_trim_target(uint32_t used)
{
    uint32_t const target = used + (used >> 1) + 1u;
    return target < UITREE_TRIM_MIN_CAPACITY ? UITREE_TRIM_MIN_CAPACITY : target;
}

void
UITree_Trim(struct UITree* tree)
{
    uint32_t n;

    assert(tree);

    /* The main array. A live node keeps its index: an index is what the id
     * map, the mount records, every NodeRef, a plugin binding and the app's
     * held hits name it by, so live nodes are never moved. What goes is the
     * run of freed slots past the last live one, each taken off the free
     * list (doubly linked for this). Only those slots are visited. */
    n = tree->component_count;
    while( n > 0 && tree->components[n - 1].freed )
    {
        uitree_slot_free_unlink(tree, (int32_t)(n - 1));
        n--;
    }
    if( n != tree->component_count )
    {
        tree->component_count = n;
        /* Everything keyed on the count or the topology recomputes; a held
         * index past the new count reads as gone (every resolver bounds it
         * by component_count before it reads the slot). */
        tree->generation++;
        tree->canvas_candidates_valid = 0;
        tree->timer_walk_order_stale = 1;
        tree->layout_order_valid = 0;
    }
    if( tree->component_capacity > UITREE_TRIM_MIN_CAPACITY && n < tree->component_capacity / 2u )
    {
        uint32_t const cap = uitree_trim_target(n);
        struct UITreeComponent* shrunk =
            ToriMem_Realloc(ToriMem_Ui(), tree->components, (size_t)cap * sizeof(struct UITreeComponent));
        assert(shrunk);
        tree->components = shrunk;
        tree->component_capacity = cap;
    }
    /* The live sets' slot-indexed arrays were sized to the old capacity; a
     * group's bucket outlives its group, so its arrays go once it is empty. */
    uitree_all_sets_trim(tree);

    /* The ext array. A record is named by exactly one node, so it can move:
     * the top record, if free, comes off the free list; if live, it moves
     * into the free record at the free list's head, its use-list neighbours
     * and its node following. Until every record below the top is live. */
    while( tree->ext_count > 1u + tree->ext_live )
    {
        uint32_t const top = tree->ext_count - 1u;
        struct UITreeComponentExt const* r = &tree->exts[top];
        if( r->node < 0 )
        {
            uitree_ext_list_unlink(tree, &tree->ext_free_head, top);
            tree->ext_count--;
            continue;
        }
        uint32_t const to = tree->ext_free_head;
        assert(to > 0);
        assert(to < top);
        uitree_ext_list_unlink(tree, &tree->ext_free_head, to);
        tree->exts[to] = *r;
        struct UITreeComponentExt const* moved = &tree->exts[to];
        if( moved->list_prev )
            tree->exts[moved->list_prev].list_next = (uint16_t)to;
        else
        {
            assert(tree->ext_use_head == top);
            tree->ext_use_head = (uint16_t)to;
        }
        if( moved->list_next )
            tree->exts[moved->list_next].list_prev = (uint16_t)to;
        assert(tree->components[moved->node].ext == top);
        tree->components[moved->node].ext = (uint16_t)to;
        tree->ext_count--;
    }
    if( tree->ext_capacity > UITREE_TRIM_MIN_CAPACITY && tree->ext_count < tree->ext_capacity / 2u )
    {
        uint32_t const cap = uitree_trim_target(tree->ext_count);
        struct UITreeComponentExt* shrunk =
            ToriMem_Realloc(ToriMem_Ui(), tree->exts, (size_t)cap * sizeof(struct UITreeComponentExt));
        assert(shrunk);
        tree->exts = shrunk;
        tree->ext_capacity = cap;
    }
}

void
UITree_Clear(struct UITree* tree)
{
    uitree_clear(tree, false);
}

void
UITree_ClearKeepingUnopenedGroups(struct UITree* tree)
{
    uitree_clear(tree, true);
}


void
UITree_MarkAllDirty(struct UITree* tree)
{
    assert(tree);

    UITREE_SCAN_METER(tree);
    for( uint32_t i = 0; i < tree->component_count; i++ )
        UITree_CompSetIsDirty(tree, i, 1);
    /* Outside the loop deliberately: dirty_gen is a tree-level generation, so a
     * blanket mark is one change to it, not one per node. Braces above are not
     * optional here — without them this line reads as loop body. */
    uitree_topo_bump(tree, __LINE__);
}


void
UITree_MarkNodeDirty(
    struct UITree* tree,
    int32_t idx)
{
    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);
    UITree_CompSetIsDirty(tree, idx, 1);
    /* `is_dirty` is unconditional above: it is this node's repaint bit and the
     * caller is right about it either way. Only the emit-retention generation
     * is filtered, and only by reachability — a mark on a node the last walk
     * never entered cannot change the next walk's output, because the next walk
     * will not enter it either unless an ancestor moved, and that ancestor
     * bumps. See UITree::emit_visited for why this is a bitmap rather than a
     * hidden-ancestor query, and why a node past the bitmap counts as reached. */
    if( (uint32_t)idx >= tree->emit_visited_cap || tree->emit_visited[idx] == tree->emit_epoch )
    {
        tree->dirty_gen++;
        /* Only the reached branch is counted for TORIRS_CS2_PROFILE: an
         * unreached mark cannot change the next emit, and counting it would
         * attribute harmless writes to a script. */
        CS2VM2_ProfNoteDirtyMark();
    }
}

/*
 * Runtime component writes have more than one cache consequence.  Keeping the
 * mapping here means a typed setter cannot remember the repaint bit while
 * forgetting the layout cache (or vice versa), which is exactly the class of
 * bug the scripted entity-overlay position update exposed.
 *
 * These are effects, not events: callers describe the field they are setting
 * through UITree_Set*At, and those setters choose the effects.  External
 * dependencies such as camera or inventory epochs belong one level above this
 * API; after recomputing a value they finish by calling a typed setter.
 */
enum UITreeMutationImpact
{
    UITREE_IMPACT_EMIT_SELF = 1u << 0,
    /** This node's own layout inputs changed.  A changed resolved box is
     * propagated to descendants by UITree_LayoutResolve. */
    UITREE_IMPACT_LAYOUT_SELF = 1u << 1,
    /** No box changed, but the next UITree_LayoutResolve must still run
     * rather than skip (UITree_LayoutRequestPass).  A mount flag is not a
     * layout input -- layout_compute_node never reads it -- so nothing is
     * unresolved; the pass is kept because layout_resolve_seq, which the emit
     * retain gate and the canvas-floor memo key on, advanced here before. */
    UITREE_IMPACT_LAYOUT_PASS = 1u << 2,
    /** Traversal reachability changed.  This bump cannot use the previous
     * emit-visited bitmap, because an unhide invalidates that very answer. */
    UITREE_IMPACT_REACHABILITY = 1u << 3,
    UITREE_IMPACT_GEOMETRY_STATE = 1u << 4,
};

#if defined(TORIRS_UI_RETAIN_TRACE)
unsigned g_ui_retain_trace_mutations;
#endif

static void
uitree_note_mutation(
    struct UITree* tree,
    int32_t idx,
    uint32_t impacts)
{
    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);
    assert(!UITree_CompFreed(tree, idx));

#if defined(TORIRS_UI_RETAIN_TRACE)
    if( g_ui_retain_trace_mutations )
    {
        g_ui_retain_trace_mutations--;
        TORIRS_REPORT("ui-retain-mutation: node=%d id=%d parent=%d type=%d impact=%u hide=%d xy=%d,%d wh=%d,%d resolved=%d\n",
            idx, UITree_CompComponentId(tree, idx), UITree_CompParent(tree, idx), UITree_CompType(tree, idx),
            impacts, UITree_CompHide(tree, idx), UITree_CompX(tree, idx), UITree_CompY(tree, idx),
            UITree_CompWidth(tree, idx), UITree_CompHeight(tree, idx), UITree_CompLayoutResolved(tree, idx));
    }
#endif

    if( impacts & UITREE_IMPACT_LAYOUT_SELF )
    {
        UITree_CompSetLayoutResolved(tree, idx, 0);
        UITree_LayoutInvalidateNode(tree, idx);
    }
    else if( impacts & UITREE_IMPACT_LAYOUT_PASS )
        UITree_LayoutRequestPass(tree);

    if( impacts & UITREE_IMPACT_EMIT_SELF )
        UITree_MarkNodeDirty(tree, idx);
    if( impacts & UITREE_IMPACT_REACHABILITY )
    {
        uitree_topo_bump(tree, __LINE__);
        uitree_visible_children_reconcile(tree, idx);
    }
    if( impacts & (UITREE_IMPACT_LAYOUT_SELF | UITREE_IMPACT_LAYOUT_PASS | UITREE_IMPACT_GEOMETRY_STATE) )
        uitree_geometry_audit_stamp(tree, idx);
}

/* `idx` when it names a live node of `tree` (audited), else -1. */
static int
uitree_component_at_mutable_checked(
    struct UITree* tree,
    int32_t idx,
    char const* where)
{
    assert(tree);
    if( idx < 0 || (uint32_t)idx >= tree->component_count || UITree_CompFreed(tree, idx) )
        return -1;
    if( !uitree_geometry_audit_node(tree, idx, where) ) abort();
    return idx;
}

#define uitree_component_at_mutable(tree, idx) uitree_component_at_mutable_checked(tree, idx, __func__)

void
UITree_MarkNodeVisibilityDirty(
    struct UITree* tree,
    int32_t idx)
{
    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);
    UITree_CompSetIsDirty(tree, idx, 1);
    /* Visibility is also reachability. In particular, an unhidden node has a
     * zero emit_visited bit precisely because it was hidden last walk, so the
     * ordinary filtered mark cannot describe this transition. */
    uitree_topo_bump(tree, __LINE__);
}

void
UITree_ClearNodeDirty(
    struct UITree* tree,
    int32_t idx)
{
    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);
    UITree_CompSetIsDirty(tree, idx, 0);
}

bool
UITree_NodeNeedsEmit(struct UITree const* tree, int component)
{
    assert(component >= 0);
    return UITree_CompIsDirty(tree, component) || UITree_CompAlwaysDirty(tree, component);
}

bool
UITree_TypeIsAlwaysDirtyFrame(enum UITreeComponentType type)
{
    return type == UIELEM_BUILTIN_WORLD || type == UIELEM_BUILTIN_MINIMAP ||
           type == UIELEM_BUILTIN_COMPASS || type == UIELEM_BUILTIN_CROSS ||
           type == UIELEM_BUILTIN_MINIMENU || type == UIELEM_BUILTIN_HOVERTEXT ||
           type == UIELEM_BUILTIN_MULTIWAY || type == UIELEM_BUILTIN_REBOOT_TIMER;
}

void
UITree_MarkFrameAlwaysDirtyTypes(struct UITree* tree)
{
    assert(tree);

    UITREE_SCAN_METER(tree);
    for( uint32_t i = 0; i < tree->component_count; i++ )
    {
        if( UITree_TypeIsAlwaysDirtyFrame(UITree_CompType(tree, i)) )
        {
            UITree_CompSetIsDirty(tree, i, 1);
            /* No dirty_gen bump. This is the one place where "repaint this
             * node" and "this node's emit descriptor changed" genuinely come
             * apart, and conflating them is what defeated the Opt 11 retention
             * gate on every single frame: this runs per frame over the compass,
             * cross, minimenu and hovertext nodes, so it was contributing ~34
             * of the ~45 bumps/frame all on its own. Saying a node always
             * repaints says nothing about whether what it emits changed — and
             * when it does change, the setter that changed it marks it. */
            if( !UITree_CompAlwaysDirty(tree, i) )
                UITree_CompSetAlwaysDirty(tree, i, 1);
        }
    }
}

/*
 * @see UITREE_SCAN_METER in uitree.h. One meter for the process: the UI is
 * single-threaded and one tree is live at a time; a scan of another tree, a
 * pack or a subtree is still work the frame paid for, and it is priced in
 * nodes and judged in walks of the live tree.
 */
struct UITreeScanMeterSites
{
    struct UITreeScanMeterSite rows[UITREE_SCAN_METER_SITES_MAX];
    int count;
};

static struct
{
    uint64_t nodes;
    uint32_t scans;
    struct UITreeScanMeterSites frame;  /* this frame, reset every frame */
    struct UITreeScanMeterSites window_sites; /* steady frames since the window turned */
    struct UITree const* last_tree;
    uint64_t last_instance;
    uint32_t last_generation;
    uint32_t last_count;
    uint32_t last_stamp_serial;
    uint32_t last_id_generation;
    /* Walks per steady frame, in units of 1/1024 walk, as a ring. */
    uint32_t window[UITREE_SCAN_METER_WINDOW];
    int window_next;
    int window_filled;
    uint64_t window_sum;
} uitree_scan_meter;

int g_uitree_scan_meter_armed = 1;

static void
uitree_scan_meter_add(
    struct UITreeScanMeterSites* sites,
    char const* site,
    uint32_t scans,
    uint64_t nodes)
{
    struct UITreeScanMeterSite* row = NULL;

    for( int i = 0; i < sites->count; i++ )
    {
        if( sites->rows[i].site == site )
        {
            row = &sites->rows[i];
            break;
        }
    }
    if( !row )
    {
        /* A full table folds the rest into its last row rather than losing
         * the count: the total is what the verdict reads. */
        if( sites->count < UITREE_SCAN_METER_SITES_MAX )
        {
            row = &sites->rows[sites->count++];
            row->site = site;
            row->scans = 0;
            row->nodes = 0;
        }
        else
            row = &sites->rows[UITREE_SCAN_METER_SITES_MAX - 1];
    }
    row->scans += scans;
    row->nodes += nodes;
}

void
UITree_ScanMeterCountNodes(
    char const* site,
    uint64_t nodes)
{
    assert(site);
    /* The self-meter's count of the walks metered (telemetry.h). */
    ToriTelemetry_Hook(TORI_TELEM_SRC_SCAN_METER);
    uitree_scan_meter.nodes += nodes;
    uitree_scan_meter.scans++;
    uitree_scan_meter_add(&uitree_scan_meter.frame, site, 1, nodes);
}

void
UITree_ScanMeterCount(
    struct UITree const* tree,
    char const* site)
{
    assert(tree);
    UITree_ScanMeterCountNodes(site, tree->component_count);
}

struct UITreeScanMeterSite const*
UITree_ScanMeterFrameSites(int* out_count)
{
    assert(out_count);
    *out_count = uitree_scan_meter.frame.count;
    return uitree_scan_meter.frame.rows;
}

int
UITree_ScanMeterEndFrame(
    struct UITree const* tree,
    struct UITreeScanMeterReport* out)
{
    int steady;
    int over = 0;

    assert(tree);
    assert(out);
    steady = uitree_scan_meter.last_tree == tree &&
             uitree_scan_meter.last_instance == tree->instance_id &&
             uitree_scan_meter.last_generation == tree->generation &&
             uitree_scan_meter.last_count == tree->component_count &&
             uitree_scan_meter.last_stamp_serial == tree->frame_stamp_serial &&
             uitree_scan_meter.last_id_generation == tree->id_generation;

    /* Another tree -- a new boot, a test's fresh fixture -- starts a fresh
     * window: its walks are measured against its own size. */
    if( uitree_scan_meter.last_tree != tree ||
        uitree_scan_meter.last_instance != tree->instance_id )
    {
        memset(uitree_scan_meter.window, 0, sizeof(uitree_scan_meter.window));
        uitree_scan_meter.window_next = 0;
        uitree_scan_meter.window_filled = 0;
        uitree_scan_meter.window_sum = 0;
        uitree_scan_meter.window_sites.count = 0;
    }

    memset(out, 0, sizeof(*out));
    out->nodes = uitree_scan_meter.nodes;
    out->scans = uitree_scan_meter.scans;
    out->component_count = tree->component_count;
    out->steady = steady;

    /* Measured in walks of THIS tree, so the budget does not move with its
     * size: two walks of 7,000 nodes and two of 700 are the same verdict. */
    if( steady && tree->component_count > 0 )
    {
        uint64_t walks = (uitree_scan_meter.nodes * 1024u) / tree->component_count;
        if( walks > UINT32_MAX )
            walks = UINT32_MAX;
        if( uitree_scan_meter.window_next == 0 )
            uitree_scan_meter.window_sites.count = 0;
        for( int i = 0; i < uitree_scan_meter.frame.count; i++ )
            uitree_scan_meter_add(
                &uitree_scan_meter.window_sites,
                uitree_scan_meter.frame.rows[i].site,
                uitree_scan_meter.frame.rows[i].scans,
                uitree_scan_meter.frame.rows[i].nodes);
        uitree_scan_meter.window_sum -= uitree_scan_meter.window[uitree_scan_meter.window_next];
        uitree_scan_meter.window[uitree_scan_meter.window_next] = (uint32_t)walks;
        uitree_scan_meter.window_sum += walks;
        uitree_scan_meter.window_next =
            (uitree_scan_meter.window_next + 1) % UITREE_SCAN_METER_WINDOW;
        if( uitree_scan_meter.window_next == 0 )
            uitree_scan_meter.window_filled = 1;
        if( uitree_scan_meter.window_filled )
        {
            out->window_walks =
                (double)uitree_scan_meter.window_sum / (1024.0 * UITREE_SCAN_METER_WINDOW);
            over = uitree_scan_meter.window_sum >
                   (uint64_t)UITREE_SCAN_METER_STEADY_WALKS * 1024u * UITREE_SCAN_METER_WINDOW;
        }
    }
    /* Name the site that ran up the WINDOW, not this frame's: the verdict is
     * an average, and the frame that tips it may have scanned nothing. */
    for( int i = 0; i < uitree_scan_meter.window_sites.count; i++ )
        if( uitree_scan_meter.window_sites.rows[i].nodes > out->top.nodes )
            out->top = uitree_scan_meter.window_sites.rows[i];

    uitree_scan_meter.nodes = 0;
    uitree_scan_meter.scans = 0;
    uitree_scan_meter.frame.count = 0;
    uitree_scan_meter.last_tree = tree;
    uitree_scan_meter.last_instance = tree->instance_id;
    uitree_scan_meter.last_generation = tree->generation;
    uitree_scan_meter.last_count = tree->component_count;
    uitree_scan_meter.last_stamp_serial = tree->frame_stamp_serial;
    uitree_scan_meter.last_id_generation = tree->id_generation;
    return over;
}

#ifdef UITREE_ID_INDEX_VERIFY
/* Original O(n) semantics, the correctness oracle for the index. */
static int32_t
UITree_FindByComponentId_Linear(
    struct UITree const* tree,
    int component_id)
{
    int32_t fallback = -1;
    UITREE_SCAN_METER(tree);
    for( uint32_t i = 0; i < tree->component_count; i++ )
    {
        if( UITree_CompComponentId(tree, (int)i) != component_id )
            continue;
        if( UITree_CompDynamic(tree, (int)i) )
            return (int32_t)i;
        if( fallback < 0 )
            fallback = (int32_t)i;
    }
    return fallback;
}
#endif

static inline uint32_t
uitree_id_hash(int component_id)
{
    /*
     * Fibonacci multiply, then fold the high half down before the caller masks.
     *
     * The fold is the part that matters, and leaving it out made this hash
     * ignore the interface id outright. Callers index with `hash & (cap - 1)`,
     * and the low n bits of `x * K` are a function of the low n bits of `x`
     * alone — multiplication never carries information downwards. Fibonacci
     * hashing puts its quality in the *high* bits for exactly that reason and is
     * normally read as `>> (32 - n)`.
     *
     * So with cap 16384 the old hash keyed on bits 0..13 of the id and discarded
     * every bit above them. Ids are `(iface_id << 16) | child_id`
     * (UITree_ComponentUid), which puts the whole interface id in the discarded
     * half: every component sharing a child index, across every resident
     * interface, hashed to one slot. Measured cost was 3.59 probes per lookup
     * against the ~1.4 the 0.44 load factor should give.
     *
     * Keep the result full-width so the existing `& mask` callers stay correct.
     */
    uint32_t h = (uint32_t)component_id * 2654435761u;
    h ^= h >> 16;
    return h;
}

/* id_high_counts (ui/uitree.h): one node with this id came or went. */
#define UITREE_ID_HIGH_FIRST 0x8000
#define UITREE_ID_HIGH_COUNT 0x8000u
static inline void
uitree_id_high_count(struct UITree* tree, int id, int delta)
{
    int const low = id & 0xffff;
    uint16_t* count;
    if( !tree->id_high_counts || low < UITREE_ID_HIGH_FIRST )
        return;
    count = &tree->id_high_counts[low - UITREE_ID_HIGH_FIRST];
    if( delta > 0 )
    {
        if( *count < UINT16_MAX )
            (*count)++;
    }
    else if( *count > 0 && *count < UINT16_MAX ) /* a saturated count stays: it is no longer exact */
        (*count)--;
}

/* Carry the recent-answers table across one id assignment or reclaim, for the
 * callers that carried the map across it. `old_gen` is the generation before
 * the bump; a table that was not good for it is emptied. Only `id`'s answer
 * can have changed: `winner` is the node the map now answers with, or -1 to
 * leave the map to answer. */
static void
uitree_id_cache_carry(struct UITree* tree, uint32_t old_gen, int id, int32_t winner)
{
    if( tree->id_cache_gen != old_gen )
        memset(tree->id_cache, 0, sizeof(tree->id_cache));
    if( id >= 0 )
    {
        struct UITreeIdCacheEntry* const e = &tree->id_cache[UITREE_ID_CACHE_SLOT(id)];
        if( winner >= 0 )
        {
            e->id_plus1 = id + 1;
            e->idx = winner;
        }
        else if( e->id_plus1 == id + 1 )
            e->id_plus1 = 0;
    }
    tree->id_cache_gen = tree->id_generation;
}

/* Insert (or resolve a tie for) one component into the open-addressed map.
 * Returns the node the map answers with for the id afterwards.
 * Reproduces the linear scan's winner for an id: a dynamic node beats a
 * non-dynamic one, and within a class the lowest array index wins. The rule is
 * stated in terms of the two candidates rather than insertion order, because
 * incremental inserts (UITree_Push reusing a free-list slot) do not arrive in
 * ascending index order the way a full rebuild's sweep does. */
static int32_t
uitree_id_index_put(struct UITree* tree, int component_id, int32_t idx)
{
    uint32_t const mask = tree->id_index_cap - 1;
    uint32_t h = uitree_id_hash(component_id) & mask;
    for( ;; )
    {
        int32_t const k = tree->id_index_keys[h];
        if( k < 0 )
        {
            tree->id_index_keys[h] = component_id;
            tree->id_index_vals[h] = idx;
            return idx;
        }
        if( k == component_id )
        {
            int32_t const cur = tree->id_index_vals[h];
            if( cur < 0 )
            {
                /* Reclaimed slot: this id has no incumbent to beat. */
                tree->id_index_vals[h] = idx;
                if( tree->id_index_tombs )
                    tree->id_index_tombs--;
                return idx;
            }
            int const new_dyn = UITree_CompDynamic(tree, idx) ? 1 : 0;
            int const cur_dyn = UITree_CompDynamic(tree, cur) ? 1 : 0;
            if( new_dyn && cur_dyn )
                tree->id_dynamic_dups++;
            if( new_dyn != cur_dyn ? new_dyn : idx < cur )
                tree->id_index_vals[h] = idx;
            return tree->id_index_vals[h];
        }
        h = (h + 1) & mask;
    }
}

/* Rebuild the id->index map from the current component array. */
static void
UITree_RebuildIdIndex(struct UITree* tree)
{
    uint32_t cap = tree->id_index_cap ? tree->id_index_cap : 16;
    while( cap < tree->component_count * 2u )
        cap <<= 1;

    if( cap != tree->id_index_cap || !tree->id_index_keys )
    {
        int32_t* keys = ToriMem_Realloc(ToriMem_Ui(), tree->id_index_keys, cap * sizeof(int32_t));
        int32_t* vals = ToriMem_Realloc(ToriMem_Ui(), tree->id_index_vals, cap * sizeof(int32_t));
        assert(keys);
        assert(vals);
        tree->id_index_keys = keys;
        tree->id_index_vals = vals;
        tree->id_index_cap = cap;
    }

    for( uint32_t i = 0; i < tree->id_index_cap; i++ )
        tree->id_index_keys[i] = -1;

    tree->id_dynamic_dups = 0;
    if( !tree->id_high_counts )
    {
        tree->id_high_counts =
            (uint16_t*)ToriMem_Alloc(ToriMem_Ui(), UITREE_ID_HIGH_COUNT * sizeof(uint16_t));
        assert(tree->id_high_counts);
    }
    memset(tree->id_high_counts, 0, UITREE_ID_HIGH_COUNT * sizeof(uint16_t));

    UITREE_SCAN_METER(tree);
    for( uint32_t i = 0; i < tree->component_count; i++ )
    {
        int const id = UITree_CompComponentId(tree, i);
        if( id >= 0 )
        {
            uitree_id_index_put(tree, id, (int32_t)i);
            uitree_id_high_count(tree, id, 1);
        }
    }

    tree->id_index_gen = tree->id_generation;
    tree->id_index_tombs = 0;
    tree->id_index_valid = 1;
}

/* Record that `idx` is about to lose its component_id (reclaim). Must be called
 * while the component still holds it. Tombstones only the slot this component
 * won, so a rebuild is not needed per reclaim — which is what a container
 * rebuild does once per row it replaces. */
static void
uitree_id_index_note_removed(struct UITree* tree, int32_t idx)
{
    bool const in_step = tree->id_index_valid && tree->id_index_gen == tree->id_generation;
    int const id = UITree_CompComponentId(tree, idx);
    uint32_t const old_gen = tree->id_generation;
    tree->id_generation++;
    if( !in_step || id < 0 )
        return;

    uint32_t const mask = tree->id_index_cap - 1;
    uint32_t h = uitree_id_hash(id) & mask;
    for( ;; )
    {
        int32_t const k = tree->id_index_keys[h];
        if( k < 0 )
            break; /* never inserted — nothing to undo */
        if( k == id )
        {
            /* Only the winner's departure changes an answer; a duplicate that
             * lost the tie-break leaves the map correct as it stands. */
            if( tree->id_index_vals[h] == idx )
            {
                tree->id_index_vals[h] = -1;
                tree->id_index_tombs++;
            }
            break;
        }
        h = (h + 1) & mask;
    }

    /* Markers hold their slot, so a table that filled with them could probe
     * forever. Hand it back for a rebuild well before that. */
    if( (tree->component_count + tree->id_index_tombs) * 2u > tree->id_index_cap )
    {
        tree->id_index_valid = 0;
        return;
    }
    tree->id_index_gen = tree->id_generation;
    uitree_id_high_count(tree, id, -1);
    uitree_id_cache_carry(tree, old_gen, id, -1);
}

/* Record that `idx` just had its component_id assigned (UITree_Push). Bumps
 * id_generation and, when the map is currently in step with it and has room,
 * folds the new id in so the map stays usable — otherwise the bump alone leaves
 * it stale and the next lookup rebuilds. Must be called after component_id and
 * `dynamic` are both set, since the tie-break reads both. */

void
UITree_DebugOverlaySetFontIds(
    struct UITree* tree,
    int font_id_small,
    int font_id_menu,
    int font_id_body)
{
    assert(tree);
    /* Every overlay component, not the first: a tree may carry more than one,
     * and a scale change that reached only one of them would put two chromes
     * at two sizes on one screen. The live set holds exactly those nodes, so
     * this asks the question without a scan. */
    for( int32_t s = 0; s < tree->debug_overlays.count; s++ )
    {
        int c = tree->debug_overlays.slots[s];
        assert(UITree_CompType(tree, c) == UIELEM_BUILTIN_DEBUG_OVERLAY);
        struct UITreeDebugOverlayConfig* overlay = UITree_DebugOverlayMut(tree, c);
        overlay->font_id_small = font_id_small;
        overlay->font_id_menu = font_id_menu;
        overlay->font_id_body = font_id_body;
    }
}

void
UITree_DebugOverlaySetUiFontIds(
    struct UITree* tree,
    int const* font_ids)
{
    assert(tree);
    assert(font_ids);
    /* Every overlay component, as UITree_DebugOverlaySetFontIds. */
    for( int32_t s = 0; s < tree->debug_overlays.count; s++ )
    {
        int c = tree->debug_overlays.slots[s];
        assert(UITree_CompType(tree, c) == UIELEM_BUILTIN_DEBUG_OVERLAY);
        struct UITreeDebugOverlayConfig* overlay = UITree_DebugOverlayMut(tree, c);
        for( int slot = TORIRS_CHROME_FONT_GAME_COUNT; slot < TORIRS_CHROME_FONT_SLOT_COUNT; slot++ )
            overlay->font_id_ui[slot - TORIRS_CHROME_FONT_GAME_COUNT] = font_ids[slot];
    }
}

static void
uitree_id_index_note_added(struct UITree* tree, int32_t idx)
{
    bool const in_step = tree->id_index_valid && tree->id_index_gen == tree->id_generation;
    uint32_t const old_gen = tree->id_generation;
    int32_t winner = -1;
    tree->id_generation++;
    if( !in_step )
        return;

    int const id = UITree_CompComponentId(tree, idx);
    /* Keep load factor <= 0.5; growing means rehashing, so leave that to the
     * next lookup's rebuild (which also picks the new capacity). */
    if( id >= 0 )
    {
        if( tree->id_index_cap < tree->component_count * 2u )
            return;
        winner = uitree_id_index_put(tree, id, idx);
        uitree_id_high_count(tree, id, 1);
    }
    tree->id_index_gen = tree->id_generation;
    /* The script that created this node sets its properties next, by id. */
    uitree_id_cache_carry(tree, old_gen, id, winner);
}

void
UITree_NoteDynamicChild(
    struct UITree* tree,
    int32_t idx)
{
    struct UITreeIdCacheEntry* e;
    int id;
    assert(tree);
    if( idx < 0 || (uint32_t)idx >= tree->component_count )
        return;
    id = UITree_CompComponentId(tree, idx);
    /* Certain only when the map is in step (so the duplicate count is
     * current), no dynamic node shares an id with another, and this node is
     * dynamic: then it is the node the map answers with for its id. */
    if( id < 0 || !UITree_CompDynamic(tree, idx) || tree->id_dynamic_dups != 0 ||
        !tree->id_index_valid || tree->id_index_gen != tree->id_generation )
        return;
#ifdef UITREE_ID_INDEX_VERIFY
    assert(UITree_FindByComponentId_Linear(tree, id) == idx);
#endif
    if( tree->id_cache_gen != tree->id_generation )
    {
        memset(tree->id_cache, 0, sizeof(tree->id_cache));
        tree->id_cache_gen = tree->id_generation;
    }
    e = &tree->id_cache[UITREE_ID_CACHE_SLOT(id)];
    e->id_plus1 = id + 1;
    e->idx = idx;
}

int32_t
UITree_FindByComponentIdSlow(
    struct UITree const* tree,
    int component_id)
{
    assert(tree);
    if( component_id < 0 || !tree->components )
        return -1;

    /* The map is a cache; refreshing it does not change the tree's logical state,
     * so mutate through the const handle. Keyed on id_generation (id assignments
     * and reclaims only) — topology churn does not invalidate id lookups. */
    struct UITree* t = (struct UITree*)tree;
    if( !t->id_index_valid || t->id_index_gen != t->id_generation )
        UITree_RebuildIdIndex(t);

    int32_t result = -1;
    uint32_t const mask = t->id_index_cap - 1;
    uint32_t h = uitree_id_hash(component_id) & mask;
    for( ;; )
    {
        int32_t const k = t->id_index_keys[h];
        if( k < 0 )
            break;
        if( k == component_id )
        {
            result = t->id_index_vals[h];
            if( result == -1 )
            {
                /* The winner was reclaimed and the replacement -- a duplicate
                 * id that lost the original tie-break -- can only be found by
                 * walking the tree. Walk it ONCE for every tombstone at a
                 * time: a rebuild settles them all, where a scan per dead id
                 * paid a whole tree for each (113 walks in one frame when an
                 * interface closed and its ids were asked for). After it the
                 * map holds no tombstone, so the second probe answers. */
                UITree_RebuildIdIndex(t);
                return UITree_FindByComponentIdSlow(tree, component_id);
            }
            else if( result == -2 )
            {
                result = -1;
            }
            break;
        }
        h = (h + 1) & mask;
    }

#ifdef UITREE_ID_INDEX_VERIFY
    assert(result == UITree_FindByComponentId_Linear(tree, component_id));
#endif
    if( result >= 0 )
    {
        struct UITreeIdCacheEntry* const e = &t->id_cache[UITREE_ID_CACHE_SLOT(component_id)];
        if( t->id_cache_gen != t->id_generation )
        {
            memset(t->id_cache, 0, sizeof(t->id_cache));
            t->id_cache_gen = t->id_generation;
        }
        e->id_plus1 = component_id + 1;
        e->idx = result;
    }
    return result;
}

void
UITree_WalkAdvance(
    struct UITree const* tree,
    int32_t* io_current,
    int32_t* stack,
    int* io_stack_top,
    int stack_max,
    bool current_visible)
{
    assert(tree);
    assert(io_current);
    if( *io_current < 0 )
        return;

    int c = *io_current;

    if( UITree_CompFirstChild(tree, c) >= 0 && current_visible && io_stack_top && stack &&
        *io_stack_top + 1 < stack_max )
    {
        stack[++(*io_stack_top)] = *io_current;
        *io_current = UITree_CompFirstChild(tree, c);
        return;
    }

    if( UITree_CompNextSibling(tree, c) >= 0 )
    {
        *io_current = UITree_CompNextSibling(tree, c);
        return;
    }

    if( !io_stack_top || !stack )
    {
        *io_current = -1;
        return;
    }

    while( *io_stack_top >= 0 )
    {
        int32_t parent_index = stack[(*io_stack_top)--];
        if( UITree_CompNextSibling(tree, parent_index) >= 0 )
        {
            *io_current = UITree_CompNextSibling(tree, parent_index);
            return;
        }
    }
    *io_current = -1;
}

void
UITree_SetBehavior(
    struct UITree* tree,
    int32_t idx,
    struct UITreeBehavior const* src)
{
    assert(tree);
    assert(src);
    if( idx < 0 || (uint32_t)idx >= tree->component_count )
        return;

    int c = idx;
    if( UITree_CompFreed(tree, c) )
        return;
    int const old_client_code = UITree_CompClientCode(tree, c);
    uint8_t const old_hide = UITree_CompHide(tree, c);

    if( UITree_CompScriptsCount(tree, c) > 0 )
        uitree_cs1_script_nodes_drop(tree);
    uitree_behavior_scripts_free(tree, c);

    UITree_CompSetHide(tree, c, src->hide);
    UITree_CompSetButtonType(tree, c, src->button_type);
    UITree_CompSetClientCode(tree, c, src->client_code);
    UITree_CompSetClickMask(tree, c, src->click_mask);
    UITree_CompSetTargetMask(tree, c, src->target_mask);
    UITree_CompSetOverLayerId(tree, c, src->over_layer_id);
    UITree_CompSetOverColor(tree, c, src->over_color);
    UITree_CompSetActiveColor(tree, c, src->active_color);
    UITree_CompSetActiveOverColor(tree, c, src->active_over_color);
    UITree_CompSetScriptsCount(tree, c, src->scripts_count);
    UITree_CompSetComparatorCount(tree, c, src->comparator_count);
    UITree_CompSetScriptKind(tree, c, src->script_kind);
    if( src->scripts_count > 0 )
        tree->cs1_script_nodes++;

    if( (old_client_code > 0) != (src->client_code > 0) )
    {
        if( src->client_code > 0 )
            UITreeNodeSet_Add(&tree->client_code, idx);
        else
            UITreeNodeSet_Remove(&tree->client_code, idx);
    }

    if( src->scripts_count <= 0 || !src->scripts )
    {
        uitree_note_mutation(
            tree,
            idx,
            UITREE_IMPACT_EMIT_SELF |
                (old_hide != src->hide ? UITREE_IMPACT_REACHABILITY : 0));
        return;
    }

    struct UITreeComponentExt* dst = UITree_ExtMut(tree, c);
    dst->scripts = ToriMem_Calloc(ToriMem_Ui(), (size_t)src->scripts_count, sizeof(int*));
    dst->scripts_lengths = ToriMem_Calloc(ToriMem_Ui(), (size_t)src->scripts_count, sizeof(int));
    assert(dst->scripts);
    assert(dst->scripts_lengths);

    for( int i = 0; i < src->scripts_count; i++ )
    {
        if( !src->scripts[i] )
            continue;
        int len =
            (src->scripts_lengths && src->scripts_lengths[i] > 0) ? src->scripts_lengths[i] : 0;
        if( len <= 0 )
            continue;
        dst->scripts[i] = ToriMem_Alloc(ToriMem_Ui(), (size_t)len * sizeof(int));
        assert(dst->scripts[i]);
        memcpy(dst->scripts[i], src->scripts[i], (size_t)len * sizeof(int));
        dst->scripts_lengths[i] = len;
    }

    /* Comparator arrays are sized by their own count, not scripts_count. */
    if( src->script_comparator && src->comparator_count > 0 )
    {
        dst->script_comparator = ToriMem_Alloc(ToriMem_Ui(), (size_t)src->comparator_count * sizeof(int));
        assert(dst->script_comparator);
        memcpy(
            dst->script_comparator,
            src->script_comparator,
            (size_t)src->comparator_count * sizeof(int));
    }

    if( src->script_operand && src->comparator_count > 0 )
    {
        dst->script_operand = ToriMem_Alloc(ToriMem_Ui(), (size_t)src->comparator_count * sizeof(int));
        assert(dst->script_operand);
        memcpy(
            dst->script_operand, src->script_operand, (size_t)src->comparator_count * sizeof(int));
    }

    /* SetBehavior is mostly a construction API today, but it is public and can
     * replace fields consumed by emit (active/hover colours and CS1 scripts) or
     * traversal (`hide`). Keep it on the same mutation seam as the typed runtime
     * setters so a post-publication call cannot leave a retained list stale. */
    uitree_note_mutation(
        tree,
        idx,
        UITREE_IMPACT_EMIT_SELF |
            (old_hide != src->hide ? UITREE_IMPACT_REACHABILITY : 0));
}

int32_t
UITree_Push(
    struct UITree* tree,
    int32_t parent_index,
    struct UITreeNodeSpec const* spec)
{
    assert(tree);
    assert(spec);

    char* text_owned = NULL;
    char* text_active_owned = NULL;
    if( spec->type == UIELEM_RS_TEXT && spec->u.rs_text.text )
    {
        text_owned = uitree_text_dup(tree, spec->u.rs_text.text);
    }
    if( spec->type == UIELEM_RS_TEXT && spec->u.rs_text.text_active )
    {
        text_active_owned = uitree_text_dup(tree, spec->u.rs_text.text_active);
    }

    int32_t idx = push_element(tree, parent_index);
    if( idx < 0 )
    {
        ToriMem_Free(ToriMem_Ui(), text_owned);
        ToriMem_Free(ToriMem_Ui(), text_active_owned);
        return -1;
    }

    UITree_CompSetType(tree, idx, spec->type);
    UITree_CompSetPluginOwner(tree, idx, spec->plugin_owner);
    if( UITree_CompPluginOwner(tree, idx) )
    {
        struct UITreeOwnedCount* owned =
            uitree_owned_count_find(tree, UITree_CompPluginOwner(tree, idx), true);
        if( owned )
            owned->live++;
    }
    UITree_CompSetComponentId(tree, idx, spec->component_id);
    UITree_CompSetDynamic(tree, idx, spec->dynamic ? 1 : 0);
    uitree_id_index_note_added(tree, idx);
    UITree_CompSetDynamicChildIndex(tree, idx, spec->dynamic ? spec->dynamic_child_index : -1);
    /* Both halves of the sub-id key are set now, so the parent's key ceiling can
     * absorb this child (push_element already linked it). */
    uitree_child_key_added(tree, UITree_CompParent(tree, idx), idx);
    /* Specs carry labels and ops by value, encoded into the node's run here
     * (submenus only arrive later, via CC/IF_SETOPSUBMENU). */
    if( spec->no_menu_options )
        UITree_MenuOptionsRelease(tree, idx);
    else
        UITree_MenuOptionsSet(tree, idx, &spec->menu_options);
    UITree_CompSetSlotTag(tree, idx, spec->slot_tag);
    UITree_CompSetRoleId(tree, idx, spec->role_id);
    UITree_CompSetNoClickThrough(tree, idx, spec->no_click_through);
    UITree_CompSetHotkeyEffects(tree, idx, spec->hotkey_effects);

    if( spec->has_position )
    {
        *UITree_CompPositionMut(tree, idx) = spec->position;
        UITree_CompSetAnchorX(tree, idx, spec->anchor_x);
        UITree_CompSetAnchorY(tree, idx, spec->anchor_y);
        UITree_CompSetLayoutResolved(tree, idx, 0);
        UITree_CompSetAbsX(tree, idx, 0);
        UITree_CompSetAbsY(tree, idx, 0);
        UITree_CompSetAbsW(tree, idx, 0);
        UITree_CompSetAbsH(tree, idx, 0);
    }
    else
    {
        UITree_CompSetPositionKind(tree, idx, UIPOS_XY);
        UITree_CompSetX(tree, idx, spec->x);
        UITree_CompSetY(tree, idx, spec->y);
        UITree_CompSetWidth(tree, idx, spec->width);
        UITree_CompSetHeight(tree, idx, spec->height);
        UITree_CompSetAnchorX(tree, idx, spec->anchor_x);
        UITree_CompSetAnchorY(tree, idx, spec->anchor_y);
        UITree_CompSetXMode(tree, idx, -1);
        UITree_CompSetYMode(tree, idx, -1);
        UITree_CompSetWidthMode(tree, idx, -1);
        UITree_CompSetHeightMode(tree, idx, -1);
        /* Slots come off the free list with whatever the previous occupant left
         * behind; the resolve treats a set flag as "box is already correct". */
        UITree_CompSetLayoutResolved(tree, idx, 0);
    }
    /* Only the new node is unresolved. A box is a pure function of the
     * node's own fields and its PARENT's box, so gaining a child moves
     * neither the parent nor the new node's siblings. */
    UITree_LayoutInvalidateNode(tree, idx);

    switch( spec->type )
    {
    case UIELEM_BUILTIN_SPRITE:
    case UIELEM_BUILTIN_COMPASS:
    case UIELEM_BUILTIN_CROSS:
    case UIELEM_BUILTIN_MULTIWAY:
        UITree_CompSpriteMut(tree, idx)->scene_id = spec->u.sprite.scene_id;
        UITree_CompSpriteMut(tree, idx)->atlas_index = spec->u.sprite.atlas_index;
        UITree_CompSpriteMut(tree, idx)->mask_scene_id = spec->u.sprite.mask_scene_id;
        UITree_CompSpriteMut(tree, idx)->mask_atlas_index = spec->u.sprite.mask_atlas_index;
        break;

    /* The inkwell's style and colours use -1 for "the profile said nothing"
     * so the host can substitute its own defaults (yellow walks, red
     * interacts). Falling through to the memset
     * push_element_unlinked left behind does not mean "unstated": it means
     * style=SPLASH, walk=YELLOW and interact=YELLOW, all stated. The first two
     * happen to equal the defaults, which is why only the third showed --
     * every interact marker came out yellow however red the cross beside it
     * was, and `style=` in a profile was silently ignored. */
    case UIELEM_BUILTIN_INKWELL:
        UITree_CompInkwellMut(tree, idx)->scene_id = spec->u.inkwell.scene_id;
        UITree_CompInkwellMut(tree, idx)->style = spec->u.inkwell.style;
        UITree_CompInkwellMut(tree, idx)->walk_color = spec->u.inkwell.walk_color;
        UITree_CompInkwellMut(tree, idx)->interact_color = spec->u.inkwell.interact_color;
        break;

    case UIELEM_BUILTIN_MINIMENU:
        UITree_CompMinimenuMut(tree, idx)->font_id = spec->u.minimenu.font_id;
        break;

    case UIELEM_BUILTIN_HOVERTEXT:
        UITree_CompHovertextMut(tree, idx)->font_id = spec->u.hovertext.font_id;
        break;

    case UIELEM_BUILTIN_REBOOT_TIMER:
        UITree_CompRebootTimerMut(tree, idx)->font_id = spec->u.reboot_timer.font_id;
        UITree_CompRebootTimerMut(tree, idx)->color = spec->u.reboot_timer.color;
        break;

    case UIELEM_BUILTIN_DEBUG_OVERLAY:
        /* The spec arm is the same struct now, so the field-by-field copy
         * this replaced is one assignment. */
        *UITree_DebugOverlayMut(tree, idx) = spec->u.debug_overlay;
        break;

    case UIELEM_BUILTIN_CHAT:
        *UITree_ChatMut(tree, idx) = spec->u.chat;
        break;

    case UIELEM_BUILTIN_CHAT_BUTTON:
        *UITree_ChatButtonMut(tree, idx) = spec->u.chat_button;
        UITree_CompSetIsDirty(tree, idx, 1);
        uitree_topo_bump(tree, __LINE__);
        break;

    case UIELEM_BUILTIN_LOGIN_INPUT:
        *UITree_LoginInputMut(tree, idx) = spec->u.login_input;
        break;

    case UIELEM_BUILTIN_LOGIN_BUTTON:
        UITree_CompLoginButtonMut(tree, idx)->scene_id = spec->u.login_button.scene_id;
        UITree_CompLoginButtonMut(tree, idx)->atlas_index = spec->u.login_button.atlas_index;
        UITree_CompLoginButtonMut(tree, idx)->action = spec->u.login_button.action;
        UITree_CompLoginButtonMut(tree, idx)->index = spec->u.login_button.index;
        break;

    case UIELEM_BUILTIN_LOGIN_TOGGLE:
        UITree_CompLoginToggleMut(tree, idx)->scene_id = spec->u.login_toggle.scene_id;
        UITree_CompLoginToggleMut(tree, idx)->atlas_index = spec->u.login_toggle.atlas_index;
        UITree_CompLoginToggleMut(tree, idx)->scene_id_on = spec->u.login_toggle.scene_id_on;
        UITree_CompLoginToggleMut(tree, idx)->atlas_index_on = spec->u.login_toggle.atlas_index_on;
        UITree_CompLoginToggleMut(tree, idx)->scene_id_hover = spec->u.login_toggle.scene_id_hover;
        UITree_CompLoginToggleMut(tree, idx)->atlas_index_hover = spec->u.login_toggle.atlas_index_hover;
        UITree_CompLoginToggleMut(tree, idx)->scene_id_on_hover = spec->u.login_toggle.scene_id_on_hover;
        UITree_CompLoginToggleMut(tree, idx)->atlas_index_on_hover =
            spec->u.login_toggle.atlas_index_on_hover;
        UITree_CompLoginToggleMut(tree, idx)->action = spec->u.login_toggle.action;
        UITree_CompLoginToggleMut(tree, idx)->toggle = spec->u.login_toggle.toggle;
        UITree_CompLoginToggleMut(tree, idx)->song = spec->u.login_toggle.song;
        break;

    case UIELEM_BUILTIN_LOGIN_MESSAGE:
        UITree_CompLoginMessageMut(tree, idx)->index = spec->u.login_message.index;
        UITree_CompLoginMessageMut(tree, idx)->font_id = spec->u.login_message.font_id;
        UITree_CompLoginMessageMut(tree, idx)->color = spec->u.login_message.color;
        UITree_CompLoginMessageMut(tree, idx)->center = spec->u.login_message.center;
        UITree_CompLoginMessageMut(tree, idx)->shadowed = spec->u.login_message.shadowed;
        break;

    case UIELEM_BUILTIN_TITLE_PROGRESS:
        UITree_CompTitleProgressMut(tree, idx)->color = spec->u.title_progress.color;
        UITree_CompTitleProgressMut(tree, idx)->px_per_percent = spec->u.title_progress.px_per_percent;
        break;

    case UIELEM_BUILTIN_TITLE_FLAMES:
        UITree_CompTitleFlamesMut(tree, idx)->side = spec->u.title_flames.side;
        UITree_CompTitleFlamesMut(tree, idx)->bias = spec->u.title_flames.bias;
        UITree_CompTitleFlamesMut(tree, idx)->sway = spec->u.title_flames.sway;
        UITree_CompTitleFlamesMut(tree, idx)->run = spec->u.title_flames.run;
        UITree_CompTitleFlamesMut(tree, idx)->row = spec->u.title_flames.row;
        UITree_CompTitleFlamesMut(tree, idx)->blur = spec->u.title_flames.blur;
        break;

    case UIELEM_BUILTIN_TITLE_PROGRESS_TEXT:
        UITree_CompTitleProgressTextMut(tree, idx)->font_id = spec->u.title_progress_text.font_id;
        UITree_CompTitleProgressTextMut(tree, idx)->color = spec->u.title_progress_text.color;
        UITree_CompTitleProgressTextMut(tree, idx)->center = spec->u.title_progress_text.center;
        UITree_CompTitleProgressTextMut(tree, idx)->shadowed = spec->u.title_progress_text.shadowed;
        break;

    case UIELEM_BUILTIN_REDSTONE_TAB:
        UITree_CompRedstoneTabMut(tree, idx)->tabno = spec->u.redstone_tab.tabno;
        UITree_CompRedstoneTabMut(tree, idx)->scene_id = spec->u.redstone_tab.scene_id;
        UITree_CompRedstoneTabMut(tree, idx)->atlas_index = spec->u.redstone_tab.atlas_index;
        UITree_CompRedstoneTabMut(tree, idx)->scene_id_active = spec->u.redstone_tab.scene_id_active;
        UITree_CompRedstoneTabMut(tree, idx)->atlas_index_active = spec->u.redstone_tab.atlas_index_active;
        break;

    case UIELEM_BUILTIN_MINIMAP:
        UITree_CompMinimapMut(tree, idx)->scene_id = spec->u.minimap.scene_id;
        UITree_CompMinimapMut(tree, idx)->mask_scene_id = spec->u.minimap.mask_scene_id;
        UITree_CompMinimapMut(tree, idx)->mask_atlas_index = spec->u.minimap.mask_atlas_index;
        break;

    case UIELEM_BUILTIN_WORLD:
        UITree_CompWorldMut(tree, idx)->level_mask = spec->u.world.level_mask;
        break;

    case UIELEM_BUILTIN_SIDEBAR:
        UITree_CompSidebarMut(tree, idx)->tabno = spec->u.sidebar.tabno;
        UITree_CompSidebarMut(tree, idx)->componentno = spec->u.sidebar.componentno;
        UITree_CompSidebarMut(tree, idx)->inv_source_id = spec->u.sidebar.inv_source_id;
        UITree_CompSidebarMut(tree, idx)->selected = spec->u.sidebar.selected;
        break;

    case UIELEM_RS_LAYER:
        UITree_CompRsLayerMut(tree, idx)->scroll_height = spec->u.rs_layer.scroll_height;
        UITree_CompRsLayerMut(tree, idx)->scroll_width = spec->u.rs_layer.scroll_width;
        break;

    case UIELEM_RS_TEXT:
    {
        int font_id = spec->u.rs_text.font_id;
        if( font_id < 0 )
            font_id = 1;
        UITree_CompRsTextMut(tree, idx)->font_id = font_id;
        UITree_CompRsTextMut(tree, idx)->color = spec->u.rs_text.color;
        /*
         * The GENERIC colour too, and for the same reason on the three types
         * below: `IF_GETCOLOUR` answers `node->colour`, which until now only
         * `UITree_ApplyColour` ever wrote — so a script asking a
         * cache-authored component for its colour got 0.
         *
         * `brew_tools_init` opens with `if_getcolour($component21)` and hands
         * the answer to all ten of its buttons, so every label was drawn black
         * instead of the authored grey.
         */
        UITree_CompSetColour(tree, idx, spec->u.rs_text.color);
        UITree_CompRsTextMut(tree, idx)->center = spec->u.rs_text.center;
        UITree_CompRsTextMut(tree, idx)->y_align = spec->u.rs_text.y_align;
        UITree_CompRsTextMut(tree, idx)->baseline = spec->u.rs_text.baseline;
        UITree_CompRsTextMut(tree, idx)->line_height = spec->u.rs_text.line_height;
        UITree_CompRsTextMut(tree, idx)->shadowed = spec->u.rs_text.shadowed;
        UITree_CompRsTextMut(tree, idx)->text = text_owned;
        UITree_CompRsTextMut(tree, idx)->text_active = text_active_owned;
        text_owned = NULL;
        text_active_owned = NULL;
        break;
    }

    case UIELEM_RS_GRAPHIC:
        UITree_CompRsGraphicMut(tree, idx)->scene_id = spec->u.rs_graphic.scene_id;
        UITree_CompRsGraphicMut(tree, idx)->atlas_index = spec->u.rs_graphic.atlas_index;
        UITree_CompRsGraphicMut(tree, idx)->scene_id_active = spec->u.rs_graphic.scene_id_active;
        UITree_CompRsGraphicMut(tree, idx)->atlas_index_active = spec->u.rs_graphic.atlas_index_active;
        UITree_CompRsGraphicMut(tree, idx)->graphic_hitbox_only = spec->u.rs_graphic.graphic_hitbox_only;
        UITree_CompRsGraphicMut(tree, idx)->tiled = spec->u.rs_graphic.tiled;
        UITree_CompRsGraphicMut(tree, idx)->outline = spec->u.rs_graphic.outline;
        UITree_CompRsGraphicMut(tree, idx)->graphic_shadow = spec->u.rs_graphic.graphic_shadow;
        UITree_CompRsGraphicMut(tree, idx)->flip_h = spec->u.rs_graphic.flip_h;
        UITree_CompRsGraphicMut(tree, idx)->flip_v = spec->u.rs_graphic.flip_v;
        UITree_CompRsGraphicMut(tree, idx)->sprite_angle_r2pi65536 =
            spec->u.rs_graphic.sprite_angle_r2pi65536;
        break;

    case UIELEM_RS_RECT:
        UITree_CompRsRectMut(tree, idx)->color = spec->u.rs_rect.color;
        UITree_CompSetColour(tree, idx, spec->u.rs_rect.color);
        UITree_CompRsRectMut(tree, idx)->filled = spec->u.rs_rect.filled;
        break;

    case UIELEM_RS_ARC:
        UITree_CompRsArcMut(tree, idx)->color = spec->u.rs_arc.color;
        UITree_CompSetColour(tree, idx, spec->u.rs_arc.color);
        UITree_CompRsArcMut(tree, idx)->filled = spec->u.rs_arc.filled;
        UITree_CompRsArcMut(tree, idx)->line_width =
            spec->u.rs_arc.line_width > 0 ? spec->u.rs_arc.line_width : 1;
        UITree_CompRsArcMut(tree, idx)->arc_start = spec->u.rs_arc.arc_start;
        UITree_CompRsArcMut(tree, idx)->arc_end = spec->u.rs_arc.arc_end;
        break;

    case UIELEM_RS_MODEL:
        UITree_CompRsModelMut(tree, idx)->gamecache_model_id = spec->u.rs_model.gamecache_model_id;
        UITree_CompRsModelMut(tree, idx)->active_model_id = spec->u.rs_model.active_model_id;
        UITree_CompRsModelMut(tree, idx)->zoom = spec->u.rs_model.zoom;
        UITree_CompRsModelMut(tree, idx)->xan = spec->u.rs_model.xan;
        UITree_CompRsModelMut(tree, idx)->yan = spec->u.rs_model.yan;
        UITree_CompRsModelMut(tree, idx)->zan = spec->u.rs_model.zan;
        UITree_CompRsModelMut(tree, idx)->rotate_x_speed = spec->u.rs_model.rotate_x_speed;
        UITree_CompRsModelMut(tree, idx)->rotate_y_speed = spec->u.rs_model.rotate_y_speed;
        UITree_CompRsModelMut(tree, idx)->x_offset = spec->u.rs_model.x_offset;
        UITree_CompRsModelMut(tree, idx)->y_offset = spec->u.rs_model.y_offset;
        UITree_CompRsModelMut(tree, idx)->orthog = spec->u.rs_model.orthog;
        UITree_CompRsModelMut(tree, idx)->fixed_zoom = spec->u.rs_model.fixed_zoom;
        UITree_CompRsModelMut(tree, idx)->anim_seq_id = spec->u.rs_model.anim_seq_id;
        UITree_CompRsModelMut(tree, idx)->active_anim_seq_id = spec->u.rs_model.active_anim_seq_id;
        UITree_CompRsModelMut(tree, idx)->anim_frame = spec->u.rs_model.anim_frame;
        UITree_CompRsModelMut(tree, idx)->anim_frame_cycle = 0;
        UITree_CompRsModelMut(tree, idx)->anim_hold = spec->u.rs_model.anim_hold;
        break;

    case UIELEM_RS_INV:
        UITree_CompRsInvMut(tree, idx)->inv_source_id = spec->u.rs_inv.inv_source_id;
        UITree_CompRsInvMut(tree, idx)->cols = spec->u.rs_inv.cols;
        UITree_CompRsInvMut(tree, idx)->rows = spec->u.rs_inv.rows;
        UITree_CompRsInvMut(tree, idx)->margin_x = spec->u.rs_inv.margin_x;
        UITree_CompRsInvMut(tree, idx)->margin_y = spec->u.rs_inv.margin_y;
        UITree_CompRsInvMut(tree, idx)->can_drag = spec->u.rs_inv.can_drag;
        UITree_CompRsInvMut(tree, idx)->obj_ops = spec->u.rs_inv.obj_ops;
        UITree_CompRsInvMut(tree, idx)->obj_use = spec->u.rs_inv.obj_use;
        /* The block is only allocated when a spec actually carries per-slot
         * data. The no-override case is uitree_inv_slots_none, which already
         * reads as offset 0 and background -1 -- the same answer the explicit
         * -1 fill used to write into every inv component. */
        if( spec->u.rs_inv.inv_slot_offset_x && spec->u.rs_inv.inv_slot_offset_y )
        {
            struct UITreeInvSlots* slots = UITree_InvSlotsMut(tree, idx);
            memcpy(
                slots->offset_x,
                spec->u.rs_inv.inv_slot_offset_x,
                (size_t)UI_INV_SLOT_OFFSET_MAX * sizeof(int));
            memcpy(
                slots->offset_y,
                spec->u.rs_inv.inv_slot_offset_y,
                (size_t)UI_INV_SLOT_OFFSET_MAX * sizeof(int));
        }
        if( spec->u.rs_inv.inv_slot_bg_scene_id && spec->u.rs_inv.inv_slot_bg_atlas_index )
        {
            struct UITreeInvSlots* slots = UITree_InvSlotsMut(tree, idx);
            memcpy(
                slots->bg_scene_id,
                spec->u.rs_inv.inv_slot_bg_scene_id,
                (size_t)UI_INV_SLOT_OFFSET_MAX * sizeof(int));
            memcpy(
                slots->bg_atlas_index,
                spec->u.rs_inv.inv_slot_bg_atlas_index,
                (size_t)UI_INV_SLOT_OFFSET_MAX * sizeof(int));
        }
        break;

    case UIELEM_CC_OBJ:
        UITree_CompSetItemId(tree, idx, spec->u.cc_obj.obj_id);
        UITree_CompSetItemCount(tree, idx, spec->u.cc_obj.obj_count);
        UITree_CompSetItemSceneId(tree, idx, spec->u.cc_obj.scene_id);
        UITree_CompSetItemAtlasIndex(tree, idx, spec->u.cc_obj.atlas_index);
        break;

    case UIELEM_BUILTIN_TAB_ICONS:
        UITree_CompTabIconMut(tree, idx)->scene_id = spec->u.tab_icon.scene_id;
        UITree_CompTabIconMut(tree, idx)->atlas_index = spec->u.tab_icon.atlas_index;
        UITree_CompTabIconMut(tree, idx)->tabno = spec->u.tab_icon.tabno;
        UITree_CompSetIsDirty(tree, idx, 1);
        uitree_topo_bump(tree, __LINE__);
        break;

    case UIELEM_RS_LINE:
        UITree_CompRsLineMut(tree, idx)->color = spec->u.rs_line.color;
        UITree_CompSetColour(tree, idx, spec->u.rs_line.color);
        UITree_CompRsLineMut(tree, idx)->line_width =
            spec->u.rs_line.line_width > 0 ? spec->u.rs_line.line_width : 1;
        UITree_CompRsLineMut(tree, idx)->horizontal = spec->u.rs_line.horizontal ? 1 : 0;
        break;

    case UIELEM_RS_INV_TEXT:
        UITree_CompRsInvTextMut(tree, idx)->inv_source_id = spec->u.rs_inv_text.inv_source_id;
        UITree_CompRsInvTextMut(tree, idx)->cols = spec->u.rs_inv_text.cols;
        UITree_CompRsInvTextMut(tree, idx)->rows = spec->u.rs_inv_text.rows;
        UITree_CompRsInvTextMut(tree, idx)->margin_x = spec->u.rs_inv_text.margin_x;
        UITree_CompRsInvTextMut(tree, idx)->margin_y = spec->u.rs_inv_text.margin_y;
        UITree_CompRsInvTextMut(tree, idx)->font_id = spec->u.rs_inv_text.font_id;
        UITree_CompRsInvTextMut(tree, idx)->color = spec->u.rs_inv_text.color;
        UITree_CompRsInvTextMut(tree, idx)->center = spec->u.rs_inv_text.center;
        UITree_CompRsInvTextMut(tree, idx)->shadowed = spec->u.rs_inv_text.shadowed;
        break;

    default:
        break;
    }

    if( spec->always_dirty )
        UITree_CompSetAlwaysDirty(tree, idx, 1);

    if( spec->behavior )
        UITree_SetBehavior(tree, idx, spec->behavior);

    uitree_live_register(tree, idx);
    uitree_geometry_audit_stamp(tree, idx);
    return idx;
}

void
UITree_ClearSidebarChildren(
    struct UITree* tree,
    int32_t sidebar_idx)
{
    assert(tree);
    if( sidebar_idx < 0 || (uint32_t)sidebar_idx >= tree->component_count )
        return;
    if( UITree_CompType(tree, sidebar_idx) != UIELEM_BUILTIN_SIDEBAR )
        return;
    UITree_ClearChildren(tree, sidebar_idx);
}

void
UITree_ClearChildren(
    struct UITree* tree,
    int32_t owner_idx)
{
    assert(tree);
    if( owner_idx < 0 || (uint32_t)owner_idx >= tree->component_count )
        return;
    /* Reclaim the detached subtree, not just unlink it: an orphaned copy
     * keeps its component_id and shadows the remounted nodes in
     * FindByComponentId/ResolveComponentTarget (server IF_SETTEXT then lands
     * on the invisible orphan — the "Weapon:%1" bug).
     *
     * PROFILE-AUTHORED children are kept, and that exception is the whole
     * reason this loop rebuilds the list instead of truncating it.
     *
     * What this function is for is emptying a SLOT before the server's
     * interface goes into it (task_slot_mount), and a slot's contents are the
     * server's to replace. A control the profile authored into that slot is
     * not: it was placed by the boot manifest's RevConfig, no server knows it
     * exists, and nothing will ever put it back. The symptom is exact and
     * confusing -- the control is there in an offline boot and gone the moment
     * a real server sends its login burst of IF_SETTABs, which looks like the
     * control failing to build rather than like something sweeping it away.
     *
     * Recognised by id band (TORIRS_REVCONFIG_GROUP). */
    {
        int32_t child = UITree_CompFirstChild(tree, owner_idx);
        int32_t kept_head = -1;
        int32_t kept_tail = -1;

        while( child >= 0 )
        {
            int32_t const next = UITree_CompNextSibling(tree, child);
            int const id = UITree_CompComponentId(tree, child);
            if( UITree_CompPluginOwner(tree, child) ||
                (id >= 0 && ((id >> 16) & 0xFFFF) == TORIRS_REVCONFIG_GROUP) )
            {
                UITree_CompSetNextSibling(tree, child, -1);
                if( kept_tail >= 0 )
                    UITree_CompSetNextSibling(tree, kept_tail, child);
                else
                    kept_head = child;
                kept_tail = child;
            }
            else
            {
                uitree_reclaim_subtree(tree, child);
            }
            child = next;
        }
        UITree_CompSetFirstChild(tree, owner_idx, kept_head);
        UITree_CompSetLastChildHint(tree, owner_idx, kept_tail);
    }
    UITree_CompSetChildKeyMax(tree, owner_idx, UITREE_CHILD_KEY_NONE); /* nothing left to match by key */
    uitree_child_index_drop(tree, owner_idx);               /* ... and none left to index */
    UITree_CompSetVisibleChildrenValid(tree, owner_idx, 0);
    UITree_CompSetIsDirty(tree, owner_idx, 1);
    uitree_topo_bump(tree, __LINE__);
    tree->canvas_candidates_valid = 0;
    tree->generation++;
    /* Emptying a slot is closing the interface that was in it. */
    UITree_Trim(tree);
}

/* Sibling steps beyond which a lookup pays for the parent's key->child map.
 * Below it the walk is already cheaper than building and holding the index. */
#define UITREE_CHILD_INDEX_MIN_STEPS 32

int32_t
UITree_FindChildBySubid(
    struct UITree const* tree,
    int32_t parent_index,
    int parent_component_id,
    int sub_id)
{
    (void)parent_component_id;
    assert(tree);
    if( parent_index < 0 || (uint32_t)parent_index >= tree->component_count )
        return -1;

    /* cc_create asks this once per row it builds, and a rebuild is a run of
     * misses (the rows do not exist yet), so answering a miss without walking
     * the list is what keeps a rebuild linear. The ceiling is a cache on the
     * parent; refreshing it does not change the tree's logical state, so mutate
     * through the const handle (same as UITree_FindByComponentId).
     *
     * Only sub_ids that fit the masked comparison below take this path: for a
     * wider one, a non-dynamic child's masked key can match a key numerically
     * far below the ceiling. */
    if( sub_id >= 0 && sub_id <= 0xFFFF )
    {
        if( sub_id > uitree_child_key_ceiling((struct UITree*)tree, parent_index) )
        {
            return -1;
        }
    }

    /* A hit is what the ceiling cannot make cheap, and a container rebuild is a
     * run of hits. Answer those from the parent's key->child map when one has
     * been built; it reproduces the walk below exactly (dynamic first, static
     * as the fallback), and is only ever built for a duplicate-free child list. */
    {
        if( UITree_CompChildKeyIndex(((struct UITree*)tree), parent_index) && sub_id >= 0 && sub_id < UITree_CompChildKeyIndexCap(((struct UITree*)tree), parent_index) )
        {
            int32_t const cap = UITree_CompChildKeyIndexCap(((struct UITree*)tree), parent_index);
            int32_t hit = UITree_CompChildKeyIndex(((struct UITree*)tree), parent_index)[sub_id];
            if( hit < 0 )
                hit = UITree_CompChildKeyIndex(((struct UITree*)tree), parent_index)[cap + sub_id];
            return hit;
        }
    }

    /* Dynamic children win over cache-baked ones. The reference's cc_find only
     * ever sees the dynamic array (`component.children[sub]`, filled by
     * cc_create) — a static subcomponent is addressed as group<<16|index by the
     * if_* ops instead, so the two namespaces never collide there. They share a
     * child list here, so a static child whose low uid equals `sub_id` would
     * shadow the dynamic child the script actually built: the world map's
     * cc_find(595|2, 4/5) matched the static 595|4/595|5 — the map frame — and
     * the grip sizing that followed collapsed it to 6x6, leaving a grey screen.
     * The static match stays as a fallback for the trees that rely on it. */
    int32_t static_match = -1;
    int32_t found = -1;
    int32_t steps = 0;
    for( int32_t child = UITree_CompFirstChild(tree, parent_index); child >= 0;
         child = UITree_CompNextSibling(tree, child) )
    {
        steps++;
        if( UITree_CompPluginOwner(tree, child) ) continue;
        if( UITree_CompDynamic(tree, child) && UITree_CompDynamicChildIndex(tree, child) == sub_id )
        {
            found = child;
            break;
        }
        if( !UITree_CompDynamic(tree, child) && static_match < 0 && (UITree_CompComponentId(tree, child) & 0xFFFF) == (sub_id & 0xFFFF) )
            static_match = child;
    }
    if( found < 0 )
    {
        found = static_match;
    }

    /* This list is long enough that walking it per lookup is the cost; index it
     * so the rest of the rebuild is O(1) per row. */
    if( steps > UITREE_CHILD_INDEX_MIN_STEPS )
        uitree_child_index_build((struct UITree*)tree, parent_index);
    return found;
}

int32_t
UITree_FindDynamicChildBySubid(
    struct UITree const* tree,
    int32_t parent_index,
    int sub_id)
{
    assert(tree);
    assert(parent_index >= 0);
    assert((uint32_t)parent_index < tree->component_count);
    /* A slot is never negative; a script can still ask for one. */
    if( sub_id < 0 )
        return -1;

    /* The same two caches UITree_FindChildBySubid keeps, read for the dynamic
     * half only: the ceiling covers every key, and the map's first half is the
     * dynamic slots. */
    if( sub_id <= 0xFFFF &&
        sub_id > uitree_child_key_ceiling((struct UITree*)tree, parent_index) )
    {
        return -1;
    }
    {
        if( UITree_CompChildKeyIndex(tree, parent_index) && sub_id < UITree_CompChildKeyIndexCap(tree, parent_index) )
        {
            int32_t const hit = UITree_CompChildKeyIndex(tree, parent_index)[sub_id];
            return hit;
        }
    }

    int32_t found = -1;
    int32_t steps = 0;
    for( int32_t child = UITree_CompFirstChild(tree, parent_index); child >= 0;
         child = UITree_CompNextSibling(tree, child) )
    {
        steps++;
        if( UITree_CompPluginOwner(tree, child) ) continue;
        if( UITree_CompDynamic(tree, child) && UITree_CompDynamicChildIndex(tree, child) == sub_id )
        {
            found = child;
            break;
        }
    }
    if( steps > UITREE_CHILD_INDEX_MIN_STEPS )
        uitree_child_index_build((struct UITree*)tree, parent_index);
    return found;
}

int32_t
UITree_CcCreate(
    struct UITree* tree,
    int32_t parent_index,
    int parent_component_id,
    int widget_type,
    int sub_id)
{
    assert(tree);
    /* TORIRS_CS2_PROFILE attributes creates to the running script. */
    CS2VM2_ProfNoteCcCreate();
    if( parent_index < 0 || (uint32_t)parent_index >= tree->component_count )
        return -1;

    int const iface_id = parent_component_id >= 0 ? (parent_component_id >> 16) : 0;

    /* Replace-in-slot semantics: reclaim any existing dynamic child with this
     * sub_id BEFORE allocating a uid, so the freed slot and uid are immediately
     * reusable and repeated rebuild scripts don't grow the array. */
    int32_t existing = UITree_FindDynamicChildBySubid(tree, parent_index, sub_id);
    if( existing >= 0 )
    {
        uitree_park_edits(tree, parent_index, existing);
        UITree_UnlinkChild(tree, parent_index, existing);
        uitree_reclaim_subtree(tree, existing);
    }

    int const child_component_id = UITree_AllocateDynamicComponentId(tree, iface_id);

    struct UITreeNodeSpec spec;
    /* A script-created node has no menu options yet; see no_menu_options. */
    memset(&spec, 0, offsetof(struct UITreeNodeSpec, menu_options));
    spec.no_menu_options = 1;
    spec.component_id = child_component_id;
    spec.dynamic = 1;
    spec.dynamic_child_index = sub_id;
    spec.always_dirty = 1;
    spec.width = 0;
    spec.height = 0;

    switch( widget_type )
    {
    case 0: /* TORIRS_COMPONENT_LAYER */
        /*
         * A script-created LAYER, which is the one type that must never fall
         * through to the default below.
         *
         * A layer is chrome: it groups children and is pass-through for input.
         * CC_OBJ is an item box, which is a MENU TARGET on the strength of
         * being one -- so a layer answered as CC_OBJ becomes the topmost
         * interactive hit over every pixel it covers. The cache's own
         * `ui_highlight_update` (script 8477) creates exactly that and then
         * sizes it `cc_setsize(0, 0, ^setsize_minus, ^setsize_minus)` against
         * `toplevel_osrs_stretch:ui_highlights`, whose own width/height modes
         * make it the WHOLE CANVAS: one invisible item box over the entire
         * screen, drawing nothing (item_id stays UITREE_NO_OBJ) and swallowing every click
         * and every hover the client has -- world, sidebar, minimap and chat
         * alike -- while the frame loop carries on rendering.
         *
         * Tutorial Island reaches it first: `~tutorial_open_tab` sets
         * `%flashside` to flash the Stats tab the moment a fire is lit, which
         * is the session's first UI highlight.
         */
        spec.type = UIELEM_RS_LAYER;
        break;
    case 5: /* TORIRS_COMPONENT_GRAPHIC */
        spec.type = UIELEM_RS_GRAPHIC;
        break;
    case 3: /* TORIRS_COMPONENT_RECT */
        /* Default is outline, not fill. Scripts that want a filled tint call
         * cc_setfill(true) (and usually cc_settrans); those that leave the
         * default get a 1px border. Filled=1 here painted opaque black over
         * the XP tracker's trans=128 row tint (script5364). */
        spec.type = UIELEM_RS_RECT;
        spec.u.rs_rect.color = 0;
        spec.u.rs_rect.filled = 0;
        break;
    case 4: /* TORIRS_COMPONENT_TEXT */
        spec.type = UIELEM_RS_TEXT;
        break;
    case 6: /* TORIRS_COMPONENT_MODEL */
        /* World map key/overview toggles (and ~96 other cc_create sites) use
         * iftype_model. Mapping to CC_OBJ left ApplyModel a no-op and emit
         * skipped the node (obj_id stays 0). Ids -1 so the gap between create
         * and setmodel does not draw scene model 0; zoom 100 is the reference
         * default when no setmodelangle has run yet. */
        spec.type = UIELEM_RS_MODEL;
        spec.u.rs_model.gamecache_model_id = -1;
        spec.u.rs_model.active_model_id = -1;
        spec.u.rs_model.anim_seq_id = -1;
        spec.u.rs_model.active_anim_seq_id = -1;
        spec.u.rs_model.zoom = 100;
        break;
    case 9: /* TORIRS_COMPONENT_LINE */
        spec.type = UIELEM_RS_LINE;
        break;
    case 12: /* TORIRS_COMPONENT_INPUT — the IF3 text-entry field */
        /* An editable field is a TYPE_TEXT that also takes the caret: the
         * scripts that build one set its font, colour and alignment with the
         * ordinary cc_settextfont / cc_setcolour / cc_settextalign and read it
         * back with cc_gettext, so anything else here would be a second text
         * node to teach the whole renderer about. The `input` flag is stamped
         * after the push, below. See `rs_text.input` in uitree.h. */
        spec.type = UIELEM_RS_TEXT;
        break;
    case 10: /* TORIRS_COMPONENT_ARC */
        /* An arc with no CC_SETARC yet is a zero-width sector, which draws
         * nothing -- the reference's own default, and the right one: 5480
         * creates all three children before it shapes any of them, so a
         * full-turn default would flash a disc for the width of a rebuild. */
        spec.type = UIELEM_RS_ARC;
        spec.u.rs_arc.color = 0;
        spec.u.rs_arc.filled = 0;
        spec.u.rs_arc.line_width = 1;
        break;
    default:
        /* Type 2 (INV) and any unknown: item box until SETOBJECT fills it.
         * Empty is UITREE_NO_OBJ, not the memset's 0: obj 0 is a real item. */
        spec.type = UIELEM_CC_OBJ;
        spec.u.cc_obj.obj_id = UITREE_NO_OBJ;
        spec.u.cc_obj.scene_id = -1;
        break;
    }

    int32_t idx = UITree_Push(tree, parent_index, &spec);
    if( idx < 0 )
        return -1;
    /* Soft3D stretches IF3 graphics to layout size; CC_CREATE children must
     * inherit the parent's if3 flag (interfacex forces if3=1 on create). */
    UITree_CompSetIf3(tree, idx, UITree_CompIf3(tree, parent_index));
    if( widget_type == 12 )
        UITree_CompRsTextMut(tree, idx)->input = 1;
    if( tree->parked_edit_count > 0 )
        uitree_adopt_edits(tree, idx);
    return idx;
}

int32_t
UITree_EntityOverlayCreateLayer(struct UITree* tree, int sub_id, int width, int height)
{
    assert(tree);

    int32_t const parent = tree->entity_overlay_index;
    if( parent < 0 )
        return -1;

    int const parent_component_id = UITree_CompComponentId(tree, parent);
    int const iface_id = parent_component_id >= 0 ? (parent_component_id >> 16) : 0;

    /* Replace in slot, like CC_CREATE: a script that rebuilds its overlay every
     * tick must cost one node, not one per tick. */
    int32_t existing = UITree_FindDynamicChildBySubid(tree, parent, sub_id);
    if( existing >= 0 )
    {
        UITree_UnlinkChild(tree, parent, existing);
        uitree_reclaim_subtree(tree, existing);
    }

    struct UITreeNodeSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = UITree_AllocateDynamicComponentId(tree, iface_id);
    spec.dynamic = 1;
    spec.dynamic_child_index = sub_id;
    spec.always_dirty = 1;
    spec.has_position = 1;
    spec.position.kind = UIPOS_XY;
    spec.position.width = width;
    spec.position.height = height;

    int32_t const idx = UITree_Push(tree, parent, &spec);
    if( idx < 0 )
        return -1;
    /* The children the script creates inherit this, and every overlay this
     * cache builds is IF3 -- an if3=0 layer lays its graphics out at native
     * sprite size and ignores the cc_setsize the script just made. */
    UITree_CompSetIf3(tree, idx, 1);
    return idx;
}

bool
UITree_EntityOverlaySetLayerPosition(
    struct UITree* tree,
    int32_t idx,
    int x,
    int y)
{
    int c;

    assert(tree);
    if( idx < 0 || (uint32_t)idx >= tree->component_count )
        return false;
    c = idx;
    if( UITree_CompFreed(tree, c) || UITree_CompType(tree, c) != UIELEM_RS_LAYER || UITree_CompParent(tree, c) != tree->entity_overlay_index )
        return false;
    uint32_t dirty = tree->dirty_gen, layout = tree->layout_dirty_count;
    bool result = UITree_SetPositionAt(tree, idx, x, y);
    if( tree->overlay_motion_tracking )
    {
        tree->overlay_motion_dirty += tree->dirty_gen - dirty;
        tree->overlay_motion_layout += tree->layout_dirty_count - layout;
    }
    return result;
}

int32_t
UITree_CcCopy(
    struct UITree* tree,
    int32_t parent_index,
    int parent_component_id,
    int src_sub_id,
    int dst_sub_id)
{
    assert(tree);
    if( parent_index < 0 || (uint32_t)parent_index >= tree->component_count )
        return -1;
    if( src_sub_id == dst_sub_id )
        return -1;

    int32_t const src_idx = UITree_FindDynamicChildBySubid(tree, parent_index, src_sub_id);
    if( src_idx < 0 )
        return -1;

    /* Copy the payload out before any push/reclaim: both can move or free the
     * components array. Owned strings are re-duplicated below, never shared. */
    struct UITreeComponent const src = tree->components[src_idx];
    struct UITreeComponentExt const srcx = *uitree_ext_at(tree, src_idx);

    int const iface_id = parent_component_id >= 0 ? (parent_component_id >> 16) : 0;

    int32_t existing = UITree_FindDynamicChildBySubid(tree, parent_index, dst_sub_id);
    if( existing >= 0 )
    {
        UITree_UnlinkChild(tree, parent_index, existing);
        uitree_reclaim_subtree(tree, existing);
    }

    struct UITreeNodeSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.type = src.type;
    spec.component_id = UITree_AllocateDynamicComponentId(tree, iface_id);
    spec.dynamic = 1;
    spec.dynamic_child_index = dst_sub_id;
    spec.always_dirty = src.always_dirty;

    int32_t const idx = UITree_Push(tree, parent_index, &spec);
    if( idx < 0 )
        return -1;

    int dst = idx;

    /* Push owns default lazy blocks for builtin arms. Drop those before
     * installing an independently owned payload; identity/topology stay new. */
    uitree_component_free_owned(tree, dst);
    uitree_comp_at_mut(tree, dst)->u = src.u;
    /* Derived per node, never copied. */
    if( src.type == UIELEM_RS_MODEL )
        UITree_CompRsModelMut(tree, dst)->model_render_cache = NULL;
    if( src.type == UIELEM_RS_TEXT )
    {
        /* Push allocated nothing for text (spec carried none); own fresh copies. */
        UITree_CompRsTextMut(tree, dst)->text = src.u.rs_text.text ? ToriMem_Strdup(ToriMem_Ui(), src.u.rs_text.text) : NULL;
        UITree_CompRsTextMut(tree, dst)->text_active =
            src.u.rs_text.text_active ? ToriMem_Strdup(ToriMem_Ui(), src.u.rs_text.text_active) : NULL;
    }

    /* Every pointer-bearing union arm must own its allocation. Native CC_COPY
     * normally copies IF3 payloads, but this internal operation also accepts
     * dynamic engine-created nodes. Never alias their inventory/chrome data. */
#define COPY_OWNED_ARM(arm) do { \
    uitree_comp_at_mut(tree, dst)->u.arm = src.u.arm ? ToriMem_Alloc(ToriMem_Ui(), sizeof(*src.u.arm)) : NULL; \
    if( src.u.arm ) { \
        *uitree_comp_at_mut(tree, dst)->u.arm = *src.u.arm; \
    } \
} while( 0 )
    switch( src.type )
    {
    case UIELEM_RS_INV: COPY_OWNED_ARM(rs_inv.slots); break;
    case UIELEM_BUILTIN_CHAT: COPY_OWNED_ARM(chat); break;
    case UIELEM_BUILTIN_CHAT_BUTTON: COPY_OWNED_ARM(chat_button); break;
    case UIELEM_BUILTIN_DEBUG_OVERLAY: COPY_OWNED_ARM(debug_overlay); break;
    case UIELEM_BUILTIN_LOGIN_INPUT: COPY_OWNED_ARM(login_input); break;
    default: break;
    }
#undef COPY_OWNED_ARM

    /* Native state copies independently of the source's placement, claims,
     * focus, mount bookkeeping, derived indexes and active gesture. Those
     * remain the freshly allocated destination's values. */
    struct UITreeBehavior const src_behavior = {
        .hide = src.hide,
        .script_kind = srcx.script_kind,
        .scripts_count = src.scripts_count,
        .scripts = srcx.scripts,
        .scripts_lengths = srcx.scripts_lengths,
        .comparator_count = srcx.comparator_count,
        .script_comparator = srcx.script_comparator,
        .script_operand = srcx.script_operand,
        .button_type = src.button_type,
        .client_code = src.client_code,
        .click_mask = src.click_mask,
        .target_mask = srcx.target_mask,
        .over_layer_id = src.over_layer_id,
        .over_color = src.over_color,
        .active_color = src.active_color,
        .active_over_color = src.active_over_color,
    };
    UITree_SetBehavior(tree, idx, &src_behavior);
    UITree_CompSetNativeHide(tree, dst, src.native_hide);
    UITree_CompSetColour(tree, dst, src.colour);
    UITree_CompSetFillColour(tree, dst, srcx.fill_colour);
    UITree_CompSetDataText(tree, dst, srcx.data_text ? ToriMem_Strdup(ToriMem_Ui(), srcx.data_text) : NULL);
    UITree_CompSetCs1Active(tree, dst, src.cs1_active);
    memcpy(UITree_CompCs1ValuesMut(tree, dst), srcx.cs1_values, sizeof(srcx.cs1_values));
    UITree_CompSetScrollX(tree, dst, src.scroll_x);
    UITree_CompSetScrollY(tree, dst, src.scroll_y);
    UITree_CompSetTransBot(tree, dst, srcx.trans_bot);
    UITree_CompSetHotkeyEffects(tree, dst, srcx.hotkey_effects);
    UITree_CompSetDragRenderAreaUid(tree, dst, srcx.drag_render_area_uid);
    UITree_CompSetDragRenderAreaChildIndex(tree, dst, srcx.drag_render_area_child_index);
    UITree_CompSetItemNumMode(tree, dst, src.item_num_mode);
    for( int i = 0; i < srcx.params_count; ++i )
    {
        struct UITreeComponentParam const* param = &srcx.params[i];
        if( !UITree_ApplyComponentParam(tree, UITree_CompComponentId(tree, dst), param->id, param->value,
                                       param->str) )
            abort();
    }

    UITree_CompSetTrans(tree, dst, src.trans);
    UITree_CompSetIf3(tree, dst, src.if3);
    UITree_CompSetNoClickThrough(tree, dst, src.no_click_through);
    UITree_CompSetDraggable(tree, dst, srcx.draggable);
    UITree_CompSetDragBehavior(tree, dst, srcx.drag_behavior);
    UITree_CompSetDragDeadZone(tree, dst, srcx.drag_dead_zone);
    UITree_CompSetDragDeadTime(tree, dst, srcx.drag_dead_time);
    UITree_CompSetModelTransparent(tree, dst, srcx.model_transparent);
    UITree_CompSetItemId(tree, dst, src.item_id);
    UITree_CompSetItemCount(tree, dst, src.item_count);
    UITree_CompSetItemSceneId(tree, dst, src.item_scene_id);
    UITree_CompSetItemAtlasIndex(tree, dst, src.item_atlas_index);
    UITree_CompSetTargetPriority(tree, dst, srcx.target_priority);
    UITree_CompSetForceLeftClick(tree, dst, srcx.force_left_click);
    *UITree_CompPositionMut(tree, dst) = src.position;
    /* The copy hangs off a different parent than the template row, so the box
     * that came with `position` is not its box — the resolve treats a set flag
     * as "already correct" and would keep it. */
    UITree_CompSetLayoutResolved(tree, dst, 0);
    /* Deep: a run and the submenu block are owned per component, so the copy
     * must not alias the source's (both are reclaimed independently). A
     * template row with no menu options copies as none -- dst was just pushed,
     * so it has none yet. */
    UITree_MenuOptionsCopy(tree, dst, src_idx);
    if( srcx.menu_submenus )
    {
        UITree_CompSetMenuSubmenus(tree, dst, ToriMem_Memdup(ToriMem_Ui(), srcx.menu_submenus, sizeof(*srcx.menu_submenus)));
        assert(UITree_CompMenuSubmenus(tree, dst));
    }
    /* Deep for the same reason as the submenu block above: the hook block is
     * owned per component. A template row with no hooks copies as none. */
    if( src.runtime_hooks )
    {
        struct UITreeRuntimeHooks* hooks = UITree_HooksMut(tree, dst);
        if( hooks )
            UITree_HooksBlockCopy(hooks, src.runtime_hooks);
    }
    /* Plain data, but it must be listed explicitly: this function copies field
     * by field rather than by struct assignment, so a template row that binds
     * op keys would silently lose them on copy. */
    UITree_OpKeysCopy(tree, dst, src_idx);
    uitree_sync_hook_sets(tree, idx);
    if( UITree_HasOpKeys(tree, dst) )
        UITreeNodeSet_Add(&tree->opkeys, idx);
    else
        UITreeNodeSet_Remove(&tree->opkeys, idx);

    /* The copy above wrote reachability flags (native_hide, if3) straight into a
     * node the link seam already recorded as reachable. */
    uitree_visible_children_invalidate(tree, UITree_CompParent(tree, dst));
    UITree_CompSetIsDirty(tree, dst, 1);
    uitree_topo_bump(tree, __LINE__);
    tree->canvas_candidates_valid = 0;
    tree->generation++;
    uitree_geometry_audit_stamp(tree, idx);
    return idx;
}

/*
 * CC_DELETE — remove one dynamic child, not a parent's whole list.
 *
 * The splice is `UITree_CcDeleteAll`'s per-child body, applied to a node the
 * caller already resolved. Static children are refused outright: `cc_delete`
 * addresses whatever `cc_find` selected, and a script that has selected a
 * component it did not create is a script bug — deleting a cache-built widget
 * would leave a hole nothing rebuilds.
 *
 * The surviving siblings keep their sub-ids. That is what a list deleting one
 * row expects, and it is why this cannot be "delete all and re-add": the child
 * key ceiling is dropped so the next by-sub-id lookup recomputes it, exactly as
 * the batch form does.
 */
void
UITree_CcDelete(
    struct UITree* tree,
    int32_t index)
{
    assert(tree);
    if( index < 0 || (uint32_t)index >= tree->component_count )
        return;

    int32_t parent_index = UITree_CompParent(tree, index);
    int parent;
    int32_t child;
    int32_t prev = -1;

    if( !UITree_CompDynamic(tree, index) )
        return;
    if( parent_index < 0 || (uint32_t)parent_index >= tree->component_count )
        return;

    parent = parent_index;
    for( child = UITree_CompFirstChild(tree, parent); child >= 0; child = UITree_CompNextSibling(tree, child) )
    {
        if( child == index )
            break;
        prev = child;
    }
    if( child < 0 )
        return;
    uitree_park_edits(tree, parent_index, index);

    if( prev < 0 )
        UITree_CompSetFirstChild(tree, parent, UITree_CompNextSibling(tree, index));
    else
        UITree_CompSetNextSibling(tree, prev, UITree_CompNextSibling(tree, index));
    /* Out of the reachable-children sidecar HERE: `parent` is cleared below,
     * so the reclaim's own hook cannot find it, and a stale entry is worse
     * than a missed saving -- the slot is recycled by the next cc_create, which
     * appends it again, and the walks then enter one node once per copy. */
    uitree_visible_children_removed(tree, parent_index, index);
    UITree_CompSetParent(tree, index, -1);
    UITree_CompSetNextSibling(tree, index, -1);
    uitree_reclaim_subtree(tree, index);

    UITree_CompSetLastChildHint(tree, parent, -1);
    UITree_CompSetChildKeyMax(tree, parent, UITREE_CHILD_KEY_UNKNOWN);
    /* Clearing `parent` above means the reclaim's per-child hook could not find
     * this parent, so the key->child map still points at the freed slot. It goes
     * with the ceiling, and the next long lookup rebuilds both. */
    uitree_child_index_drop(tree, parent);
    UITree_CompSetIsDirty(tree, parent, 1);
    uitree_topo_bump(tree, __LINE__);
    tree->canvas_candidates_valid = 0;
    tree->generation++;
}

void
UITree_CcDeleteAll(
    struct UITree* tree,
    int32_t parent_index)
{
    assert(tree);
    if( parent_index < 0 || (uint32_t)parent_index >= tree->component_count )
        return;

    int32_t child = UITree_CompFirstChild(tree, parent_index);
    int32_t prev = -1;
    int removed_any = 0;
    while( child >= 0 )
    {
        int32_t const next = UITree_CompNextSibling(tree, child);
        if( UITree_CompDynamic(tree, child) )
        {
            removed_any = 1;
            uitree_park_edits(tree, parent_index, child);
            if( prev < 0 )
                UITree_CompSetFirstChild(tree, parent_index, next);
            else
                UITree_CompSetNextSibling(tree, prev, next);
            UITree_CompSetParent(tree, child, -1);
            UITree_CompSetNextSibling(tree, child, -1);
            /* Really delete (TS unregisterWidgetTree parity): recycle the slot
             * and free the uid instead of leaking an orphan that lookups,
             * layout, and uid allocation would keep paying for. */
            uitree_reclaim_subtree(tree, child);
        }
        else
        {
            prev = child;
        }
        child = next;
    }
    /* A deleteall that found nothing dynamic to delete changed nothing: no slot
     * was recycled, `first_child` still points where it did, and the key ceiling
     * and key->child map are still correct for the static children. Invalidating
     * them anyway — and bumping dirty_gen — is not merely wasted work, it is the
     * write that made the whole tree look modified every frame.
     *
     * The reference client rebuilds a list by clearing it and re-adding rows, so
     * the common steady-state call is deleteall on a parent that is *already*
     * empty. Measured on the login-screen scene: one per-tick onTimer script did
     * exactly one topology bump per call, 2004 in 2000 frames, and it was this
     * line. That single bump held the emit retention gate (targets 11, 12 and
     * 14) at zero hits for the entire run. Making the no-op case a real no-op is
     * the general fix — it is a property of deleteall, not of that script. */
    if( !removed_any )
        return;

    /* The splicing above bypasses UITree_UnlinkChild, so the key ceiling and the
     * key->child map are dropped once for the whole batch rather than per row;
     * the next by-sub-id lookup recomputes them over the static children that
     * survived. Both must go: the reclaim's per-child hook ran with an already
     * cleared `parent` and so could not retire either one. */
    /* And the reachable-children sidecar, for the same reason: every removed
     * row was reclaimed with `parent` already cleared, so none of them left it.
     * Kept, the recycled slots were appended a second time by the rows the
     * script created next -- the quest list re-emitted each row once per
     * rebuild, 18,000 text descs by a quest's end. */
    uitree_visible_children_invalidate(tree, parent_index);
    UITree_CompSetLastChildHint(tree, parent_index, -1);
    UITree_CompSetChildKeyMax(tree, parent_index, UITREE_CHILD_KEY_UNKNOWN);
    uitree_child_index_drop(tree, parent_index);
    UITree_CompSetIsDirty(tree, parent_index, 1);
    uitree_topo_bump(tree, __LINE__);
    tree->canvas_candidates_valid = 0;
    tree->generation++;
}

int
UITree_CollectDynamicChildIndices(
    struct UITree const* tree,
    int parent_component_id,
    int start_index,
    int* out_indices,
    int out_cap)
{
    assert(tree);
    assert(out_indices);
    if( parent_component_id < 0 || out_cap <= 0 )
        return 0;

    int32_t parent_idx = UITree_FindByComponentId(tree, parent_component_id);
    if( parent_idx < 0 )
        return 0;

    int count = 0;
    for( int32_t child = UITree_CompFirstChild(tree, parent_idx); child >= 0;
         child = UITree_CompNextSibling(tree, child) )
    {
        /* Keep static / unset slots out: they store dynamic_child_index = -1. */
        if( !UITree_CompDynamic(tree, child) )
            continue;
        /*
         * Inclusive lower bound: scripts pass start=1 to walk children whose
         * sub-ids are 1..N (skill-guide Overview tab chrome in 9179). xrsps
         * documents `i > start` for FINDNEXTID-era ops, but that drops the
         * first real child when the allocator's first slot is 1 and leaves
         * 9179 one short of the cc_setonop arm — Overview could not switch
         * back from Quest XP. `i >= start` matches the call sites.
         */
        if( UITree_CompDynamicChildIndex(tree, child) < start_index )
            continue;
        if( count < out_cap )
            out_indices[count++] = UITree_CompDynamicChildIndex(tree, child);
    }

    for( int i = 1; i < count; i++ )
    {
        int key = out_indices[i];
        int j = i - 1;
        while( j >= 0 && out_indices[j] > key )
        {
            out_indices[j + 1] = out_indices[j];
            j--;
        }
        out_indices[j + 1] = key;
    }
    return count;
}

bool
UITree_SetMountHiddenAt(struct UITree* tree, int32_t idx, int hidden)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 ) return false;
    hidden = hidden ? 1 : 0;
    if( UITree_CompMountHidden(tree, c) == hidden ) return true;
    UITree_CompSetMountHidden(tree, c, (uint8_t)hidden);
    /* Hidden or not, every box under it lays out the same (hit testing, the
     * emit walk and the chrome-strip measure read the flag, not the layout).
     * This used to unresolve every node in the tree, so each group mount and
     * each open re-laid the whole tree out: two full passes per group, ~34,000
     * node computes per bank open on a 9,800-node tree. */
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF | UITREE_IMPACT_REACHABILITY |
                                  UITREE_IMPACT_LAYOUT_PASS);
    return true;
}

bool
UITree_SetHideAt(
    struct UITree* tree,
    int32_t idx,
    int hide)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 )
        return false;
    /* The game's own hide write drops a plugin's native hide edit. */
    for( struct UITreeWidgetGeometry* e = UITree_CompWidgetGeometry(tree, c); e; e = e->next )
    {
        e->hide_serial = 0;
        e->hide_native_saved = false;
    }
    hide = hide ? 1 : 0;
    /*
     * Writing the value that is already there and marking the node dirty anyway
     * is what makes a quiet frame repaint. Scripts restate their whole interface
     * on every transmit — an inventory's 28 cells come back with the same object,
     * the same colour and the same hide flag — so the mutation volume the emit
     * walk sees is far larger than the number of things that actually moved.
     * Every applier below therefore compares first and leaves the node clean
     * when nothing changed; the position/size ones already did.
     */
    if( UITree_CompHide(tree, c) == (uint8_t)hide && UITree_CompNativeHide(tree, c) == (uint8_t)hide )
    {
        return true;
    }
    UITree_CompSetHide(tree, c, (uint8_t)hide);
    UITree_CompSetNativeHide(tree, c, (uint8_t)hide);
    uitree_note_mutation(
        tree,
        idx,
        UITREE_IMPACT_EMIT_SELF | UITREE_IMPACT_REACHABILITY);
    return true;
}

/* The hide bits as a plugin's native hide edit writes them (no drop). */
static bool
uitree_set_hide(struct UITree* tree, int32_t idx, uint8_t behavior_hide, uint8_t native_hide)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 )
        return false;
    if( UITree_CompHide(tree, c) == behavior_hide && UITree_CompNativeHide(tree, c) == native_hide )
        return true;
    UITree_CompSetHide(tree, c, behavior_hide);
    UITree_CompSetNativeHide(tree, c, native_hide);
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF | UITREE_IMPACT_REACHABILITY);
    return true;
}

bool
UITree_SetCS1ActiveAt(
    struct UITree* tree,
    int32_t idx,
    int active)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 )
        return false;
    active = active ? 1 : 0;
    if( UITree_CompCs1Active(tree, c) == (uint8_t)active )
        return true;
    UITree_CompSetCs1Active(tree, c, (uint8_t)active);
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_SetCS1ValueAt(
    struct UITree* tree,
    int32_t idx,
    int value_index,
    int value)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( (c < 0) || value_index < 0 || value_index >= UITREE_CS1_VALUE_MAX )
        return false;
    if( UITree_CompCs1Values(tree, c)[value_index] == value )
        return true;
    UITree_CompCs1ValuesMut(tree, c)[value_index] = value;
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_SetScreenHiddenAt(
    struct UITree* tree,
    int32_t idx,
    int hidden)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 )
        return false;
    hidden = hidden ? 1 : 0;
    if( UITree_CompScreenHidden(tree, c) == (uint8_t)hidden )
        return true;
    UITree_CompSetScreenHidden(tree, c, (uint8_t)hidden);
    uitree_note_mutation(
        tree,
        idx,
        UITREE_IMPACT_EMIT_SELF | UITREE_IMPACT_REACHABILITY);
    return true;
}

bool
UITree_SetProjectionHiddenAt(
    struct UITree* tree,
    int32_t idx,
    int hidden)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( (c < 0) || UITree_CompType(tree, c) != UIELEM_RS_LAYER || UITree_CompParent(tree, c) != tree->entity_overlay_index )
        return false;
    hidden = hidden ? 1 : 0;
    if( UITree_CompProjectionHidden(tree, c) == (uint8_t)hidden )
        return true;
    UITree_CompSetProjectionHidden(tree, c, (uint8_t)hidden);
    uitree_note_mutation(
        tree,
        idx,
        UITREE_IMPACT_EMIT_SELF | UITREE_IMPACT_REACHABILITY);
    return true;
}

bool
UITree_ApplyHide(
    struct UITree* tree,
    int component_id,
    int hide)
{
    int32_t const idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    return UITree_SetHideAt(tree, idx, hide);
}

bool
UITree_ApplyComponentParam(
    struct UITree* tree,
    int component_id,
    int param_id,
    int value,
    char const* str)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 )
        return false;

    char* owned;

    for( int i = 0; i < UITree_CompParamsCount(tree, idx); i++ )
    {
        if( UITree_CompParams(tree, idx)[i].id != param_id )
            continue;
        /* Restating a param that is already there was a strdup and a free to
         * arrive back where it started; the gameframe re-tags its rows on every
         * rebuild. Both-NULL is caught by the pointer compare. */
        if( UITree_CompParams(tree, idx)[i].value == value &&
            (UITree_CompParams(tree, idx)[i].str == str ||
             (UITree_CompParams(tree, idx)[i].str && str && strcmp(UITree_CompParams(tree, idx)[i].str, str) == 0)) )
        {
            return true;
        }
        owned = NULL;
        if( str )
        {
            owned = ToriMem_Strdup(ToriMem_Ui(), str);
            assert(owned);
        }
        ToriMem_Free(ToriMem_Ui(), UITree_CompParams(tree, idx)[i].str);
        UITree_CompParams(tree, idx)[i].str = owned;
        UITree_CompParams(tree, idx)[i].value = value;
        return true;
    }

    owned = NULL;
    if( str )
    {
        owned = ToriMem_Strdup(ToriMem_Ui(), str);
        assert(owned);
    }

    if( UITree_CompParamsCount(tree, idx) == UITree_CompParamsCapacity(tree, idx) )
    {
        /* Four covers the tagging the gameframe scripts actually do (the widest
         * site writes four params onto one row), so the usual component never
         * reallocs. */
        int capacity = UITree_CompParamsCapacity(tree, idx) ? UITree_CompParamsCapacity(tree, idx) * 2 : 4;
        struct UITreeComponentParam* grown =
            ToriMem_Realloc(ToriMem_Ui(), UITree_CompParams(tree, idx), (size_t)capacity * sizeof(*grown));
        UITree_CompSetParams(tree, idx, grown);
        UITree_CompSetParamsCapacity(tree, idx, capacity);
    }
    UITree_CompParams(tree, idx)[UITree_CompParamsCount(tree, idx)].id = param_id;
    UITree_CompParams(tree, idx)[UITree_CompParamsCount(tree, idx)].value = value;
    UITree_CompParams(tree, idx)[UITree_CompParamsCount(tree, idx)].str = owned;
    UITree_CompSetParamsCount(tree, idx, UITree_CompParamsCount(tree, idx) + 1);
    return true;
}

char const*
UITree_ComponentParamGetStr(
    struct UITree const* tree,
    int component_id,
    int param_id)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 )
        return NULL;

    for( int i = 0; i < UITree_CompParamsCount(tree, idx); i++ )
    {
        if( UITree_CompParams(tree, idx)[i].id == param_id )
            return UITree_CompParams(tree, idx)[i].str;
    }
    return NULL;
}

bool
UITree_ComponentParamGet(
    struct UITree const* tree,
    int component_id,
    int param_id,
    int* out_value)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 )
        return false;

    for( int i = 0; i < UITree_CompParamsCount(tree, idx); i++ )
    {
        if( UITree_CompParams(tree, idx)[i].id == param_id )
        {
            /* A string entry is not an int answer: the int getter has to treat it
             * as absent so the caller falls through to the ParamType default. */
            if( UITree_CompParams(tree, idx)[i].str )
                return false;
            if( out_value )
                *out_value = UITree_CompParams(tree, idx)[i].value;
            return true;
        }
    }
    return false;
}

bool
UITree_ApplyClickMask(
    struct UITree* tree,
    int component_id,
    int32_t click_mask)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 )
        return false;
    if( UITree_CompClickMask(tree, idx) == click_mask )
    {
        return true;
    }
    UITree_CompSetClickMask(tree, idx, click_mask);
    UITree_MarkNodeDirty(tree, idx);
    return true;
}

/*
 * The game wrote this node's string (or colour) itself: a plugin's retained
 * native edit of that aspect was about the value it replaced, and goes --
 * RuneLite's order, where a script's setText overwrites a plugin's and the
 * plugin writes again if it still wants to. Nothing to walk on a node no
 * plugin edits.
 */
static void
uitree_widget_native_write_drops_edits(struct UITree* tree, int c, bool text, bool colour)
{
    for( struct UITreeWidgetGeometry* e = UITree_CompWidgetGeometry(tree, c); e; e = e->next )
    {
        if( text && e->text_serial )
        {
            ToriMem_Free(ToriMem_Ui(), e->text);
            e->text = NULL;
            e->text_serial = 0;
        }
        if( colour && e->text_color_serial )
        {
            e->text_color_serial = 0;
            e->text_color = 0;
        }
    }
}

/* Does this text end in the input caret, '*', once any closing markup after it
 * (`render<col=ffffff>*</col>`: the caret is drawn in its own colour) is
 * stepped over? */
static bool
uitree_text_ends_in_caret(char const* text)
{
    size_t len = strlen(text);

    while( len > 0 && text[len - 1] == '>' )
    {
        size_t open = len - 1;
        while( open > 0 && text[open - 1] != '<' )
            open--;
        if( open == 0 )
            return false;
        len = open - 1;
    }
    return len > 0 && text[len - 1] == '*';
}

bool
UITree_SetTextAt(
    struct UITree* tree,
    int32_t idx,
    char const* text)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 )
        return false;
    char const* text_now = UITree_CompType(tree, c) == UIELEM_RS_TEXT ? UITree_CompRsText(tree, c)->text : UITree_CompDataText(tree, c);
    char* copy;

    if( !text )
        text = "";
    /* Before the strdup, not after: the chatbox's 500 line components are
     * rewritten with their current contents on every chat transmit, and a text
     * that has not changed is a malloc, a free and a repaint for nothing. */
    if( text_now && strcmp(text_now, text) == 0 )
    {
        return true;
    }

    copy = uitree_text_dup(tree, text);

    if( UITree_CompType(tree, c) == UIELEM_RS_TEXT )
    {
        uitree_text_free(tree, (char*)UITree_CompRsText(tree, c)->text);
        UITree_CompRsTextMut(tree, c)->text = copy;
        uitree_widget_native_write_drops_edits(tree, c, true, false);
        if( uitree_text_ends_in_caret(text) )
            tree->caret_text = UITree_RefAt(tree, idx);
    }
    else
    {
        /* Layers (and other non-TEXT types) still accept if_settext — loot
         * script 4298 stores the source name on info-slot layers this way. */
        uitree_text_free(tree, UITree_CompDataText(tree, c));
        UITree_CompSetDataText(tree, c, copy);
    }
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_ApplyText(
    struct UITree* tree,
    int component_id,
    char const* text)
{
    int32_t const idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    return UITree_SetTextAt(tree, idx, text);
}

/* ------------------------------------------------------------------ */
/* IF3 text-entry fields (component type 12)                           */
/* ------------------------------------------------------------------ */

int
UITree_IsInputNode(struct UITree const* tree, int c)
{
    assert(c >= 0);
    return UITree_CompType(tree, c) == UIELEM_RS_TEXT && UITree_CompRsText(tree, c)->input;
}

struct UITreeNodeRef
UITree_RefAt(struct UITree const* tree, int32_t index)
{
    assert(tree);
    if( index < 0 || (uint32_t)index >= tree->component_count || UITree_CompFreed(tree, index) )
        return (struct UITreeNodeRef){0};
    return (struct UITreeNodeRef){tree->instance_id, UITree_CompIncarnation(tree, index), index};
}

int32_t
UITree_ResolveRef(struct UITree const* tree, struct UITreeNodeRef ref)
{
    assert(tree);
    if( !ref.tree_instance ||
        ref.tree_instance != tree->instance_id ||
        !ref.incarnation ||
        ref.index < 0 ||
        (uint32_t)ref.index >= tree->component_count )
        return -1;
    return !UITree_CompFreed(tree, ref.index) && UITree_CompIncarnation(tree, ref.index) == ref.incarnation ? ref.index : -1;
}

static uint64_t
action_hash_int(uint64_t hash, uint64_t value)
{
    for( int i = 0; i < 8; ++i )
    {
        hash = (hash ^ (uint8_t)value) * UINT64_C(1099511628211);
        value >>= 8;
    }
    return hash;
}

static uint64_t
action_hash_text(uint64_t hash, char const* text)
{
    if( text )
        for( unsigned char const* p = (unsigned char const*)text; *p; ++p )
            hash = (hash ^ *p) * UINT64_C(1099511628211);
    return hash * UINT64_C(1099511628211); /* delimiter */
}

static uint64_t
action_hash_hook(uint64_t hash, struct UITreeRuntimeScriptHook const* hook)
{
    hash = action_hash_int(hash, hook->script_id > 0 ? hook->script_id : 0);
    if( hook->script_id <= 0 ) return hash;
    hash = action_hash_int(hash, hook->argc);
    hash = action_hash_int(hash, hook->str_argc);
    hash = action_hash_int(hash, hook->str_mask);
    for( int i = 0; i < hook->argc; ++i )
        if( !(hook->str_mask & (UINT64_C(1) << i)) )
            hash = action_hash_int(hash, UITree_HookArg(hook, i));
    for( int i = 0; i < hook->str_argc; ++i )
        hash = action_hash_text(hash, UITree_HookStr(hook, i));
    return hash;
}

uint64_t
UITree_ActionSignatureAt(struct UITree const* tree, int32_t idx)
{
    struct UITreeNodeRef ref = UITree_RefAt(tree, idx);
    if( !ref.incarnation ) return 0;
    struct UITreeMenuView options_view;
    struct UITreeMenuView const* options = &options_view;
    struct UITreeRuntimeHooks const* hooks = UITree_Hooks(tree, idx);
    uint64_t hash = UINT64_C(14695981039346656037);
    UITree_MenuOptionsView(tree, idx, &options_view);
#define ACTION_FIELD(Name) hash = action_hash_int(hash, (uint64_t)UITree_Comp##Name(tree, idx))
    ACTION_FIELD(Incarnation); ACTION_FIELD(Type); ACTION_FIELD(If3);
    ACTION_FIELD(ButtonType); ACTION_FIELD(ClientCode);
    ACTION_FIELD(ClickMask); ACTION_FIELD(TargetMask);
    ACTION_FIELD(TargetPriority); ACTION_FIELD(ForceLeftClick);
    ACTION_FIELD(ItemId); ACTION_FIELD(ItemCount); ACTION_FIELD(PluginOpSerial);
#undef ACTION_FIELD
    hash = action_hash_text(hash, UITree_CompDataText(tree, idx));
    /* Native social rows and server-armed continue prompts derive their
     * action label/target from the text, even without an explicit opbase. */
    if( UITree_CompType(tree, idx) == UIELEM_RS_TEXT )
        hash = action_hash_text(hash, UITree_CompRsText(tree, idx)->text);
    hash = action_hash_text(hash, options->option.text);
    hash = action_hash_text(hash, options->target_verb.text);
    hash = action_hash_text(hash, options->target_base.text);
    hash = action_hash_int(hash, options->option_action);
    for( int i = 0; i < UITREE_MENU_OPTION_SLOTS; ++i )
    {
        hash = action_hash_text(hash, options->ops[i].text);
        hash = action_hash_int(hash, options->op_actions[i]);
    }
    if( UITree_CompMenuSubmenus(tree, idx) )
        for( int op = 1; op <= UITREE_SUBMENU_OP_SLOTS; ++op )
            for( int entry = 1; entry <= UITREE_SUBMENU_ENTRY_SLOTS; ++entry )
            {
                char const* text = UITree_MenuSubmenuEntry(tree, idx, op, entry);
                if( !text[0] ) continue;
                hash = action_hash_int(hash, (uint64_t)(op * 256 + entry));
                hash = action_hash_text(hash, text);
            }
    hash = action_hash_int(hash, 0);
    hash = action_hash_hook(hash, &hooks->on_op);
    hash = action_hash_hook(hash, &hooks->on_click);
    hash = action_hash_hook(hash, &hooks->on_target_enter);
    hash = action_hash_hook(hash, &hooks->on_target_leave);
    hash = action_hash_int(hash, UITree_CompParamsCount(tree, idx));
    for( int i = 0; i < UITree_CompParamsCount(tree, idx); ++i )
    {
        hash = action_hash_int(hash, UITree_CompParams(tree, idx)[i].id);
        hash = action_hash_int(hash, UITree_CompParams(tree, idx)[i].str != NULL);
        if( UITree_CompParams(tree, idx)[i].str ) hash = action_hash_text(hash, UITree_CompParams(tree, idx)[i].str);
        else hash = action_hash_int(hash, UITree_CompParams(tree, idx)[i].value);
    }
    if( UITree_CompType(tree, idx) == UIELEM_RS_INV )
    {
        hash = action_hash_int(hash, UITree_CompRsInv(tree, idx)->inv_source_id);
        hash = action_hash_int(hash, UITree_CompRsInv(tree, idx)->obj_ops);
        hash = action_hash_int(hash, UITree_CompRsInv(tree, idx)->obj_use);
    }
    else if( UITree_CompType(tree, idx) == UIELEM_RS_INV_TEXT ) hash = action_hash_int(hash, UITree_CompRsInvText(tree, idx)->inv_source_id);
    else if( UITree_CompType(tree, idx) == UIELEM_BUILTIN_SIDEBAR ) hash = action_hash_int(hash, UITree_CompSidebar(tree, idx)->inv_source_id);
    return hash ? hash : 1;
}

void
UITree_StampMenuPick(struct UITree const* tree, int32_t idx, struct UIMinimenuPick* pick)
{
    struct UITreeNodeRef ref = UITree_RefAt(tree, idx);
    if( !ref.incarnation ) return;
    pick->has_node_identity = 1;
    pick->node_index = idx;
    pick->node_incarnation = ref.incarnation;
    pick->action_signature = UITree_ActionSignatureAt(tree, idx);
}

bool
UITree_MenuPickCurrent(struct UITree const* tree, struct UIMinimenuPick const* pick)
{
    if( !pick->has_node_identity ) return true;
    return tree && pick->node_index >= 0 && (uint32_t)pick->node_index < tree->component_count &&
        !UITree_CompFreed(tree, pick->node_index) &&
        UITree_CompIncarnation(tree, pick->node_index) == pick->node_incarnation &&
        (!pick->action_signature || pick->action_signature == UITree_ActionSignatureAt(tree, pick->node_index));
}

static struct UITreeWidgetGeometry*
uitree_widget_geometry(struct UITree* tree, int c, uint64_t owner)
{
    int count = 0;
    for( struct UITreeWidgetGeometry* edit = UITree_CompWidgetGeometry(tree, c); edit; edit = edit->next )
    {
        if( edit->owner == owner ) return edit;
        ++count;
    }
    if( count >= 32 ) return NULL;
    struct UITreeWidgetGeometry* edit = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*edit));
    if( !edit ) return NULL;
    edit->owner = owner;
    edit->next = UITree_CompWidgetGeometry(tree, c);
    UITree_CompSetWidgetGeometry(tree, c, edit);
    return edit;
}

/* The aspects a retained edit can state. Each carries its own serial, and the
 * EFFECTIVE value of an aspect is the edit holding the highest serial for it. */
enum UITreeWidgetAspect
{
    UITREE_WIDGET_ASPECT_POSITION,
    UITREE_WIDGET_ASPECT_SIZE,
    UITREE_WIDGET_ASPECT_HIDDEN,
    UITREE_WIDGET_ASPECT_ART,
    UITREE_WIDGET_ASPECT_MASK,
    UITREE_WIDGET_ASPECT_ANCHOR,
};

static uint64_t
uitree_widget_aspect_serial(
    struct UITreeWidgetGeometry const* edit,
    enum UITreeWidgetAspect aspect)
{
    assert(edit);
    switch( aspect )
    {
    case UITREE_WIDGET_ASPECT_POSITION: return edit->position_serial;
    case UITREE_WIDGET_ASPECT_SIZE:     return edit->size_serial;
    case UITREE_WIDGET_ASPECT_HIDDEN:   return edit->hidden_serial;
    case UITREE_WIDGET_ASPECT_ART:      return edit->art_serial;
    case UITREE_WIDGET_ASPECT_MASK:     return edit->mask_serial;
    case UITREE_WIDGET_ASPECT_ANCHOR:   return edit->anchor_serial;
    }
    assert(0 && "unknown widget aspect");
    return 0;
}

/* Whether restating `edit`'s current value for `aspect` could change what the
 * readers see. It cannot only when this edit already holds the top serial for
 * the aspect -- then it IS the effective value, and a bumped serial would buy
 * nothing but a dirty node.
 *
 * An edit that is NOT the winner must still write even when its own stored
 * value is unchanged: re-asserting is precisely how a losing owner takes the
 * aspect back, and that is load-bearing behaviour. */
static bool
uitree_widget_edit_wins_aspect(
    struct UITree const* tree,
    int c,
    struct UITreeWidgetGeometry const* edit,
    enum UITreeWidgetAspect aspect)
{
    assert(c >= 0);
    assert(edit);
    uint64_t const mine = uitree_widget_aspect_serial(edit, aspect);
    /* Serial 0 means "never stated": there is no value to have been the same. */
    if( !mine ) return false;
    for( struct UITreeWidgetGeometry const* e = UITree_CompWidgetGeometry(tree, c); e; e = e->next )
        if( e != edit && uitree_widget_aspect_serial(e, aspect) > mine ) return false;
    return true;
}

static bool
uitree_widget_ref_same(struct UITreeNodeRef a, struct UITreeNodeRef b)
{
    return a.tree_instance == b.tree_instance && a.incarnation == b.incarnation &&
           a.index == b.index;
}

static bool
uitree_widget_set_geometry(struct UITree* tree, struct UITreeNodeRef ref,
                          uint64_t owner, int a, int b, bool size)
{
    int32_t idx = UITree_ResolveRef(tree, ref);
    if( idx < 0 || !owner || (size && (a < 0 || b < 0)) || widget_geometry_serial == UINT64_MAX )
        return false;
    if( UITree_CompPluginOwner(tree, idx) )
    {
        if( UITree_CompPluginOwner(tree, idx) != owner ) return false;
        if( size )
            return UITree_SetSizeAt(tree,idx,a,b);
        /* A parent-local position is the other placement: it ends a canvas pin. */
        if( UITree_CompPluginCanvasPinned(tree, idx) )
        {
            UITree_CompSetPluginCanvasPinned(tree, idx, 0);
            UITree_CompSetLayoutResolved(tree, idx, 0);
            uitree_note_mutation(tree, idx, UITREE_IMPACT_LAYOUT_SELF | UITREE_IMPACT_EMIT_SELF);
        }
        return UITree_SetPositionAt(tree,idx,a,b);
    }
    struct UITreeWidgetGeometry* edit = uitree_widget_geometry(tree, idx, owner);
    if( !edit ) return false;
    if( size )
    {
        if( edit->width == a && edit->height == b &&
            uitree_widget_edit_wins_aspect(tree, idx, edit, UITREE_WIDGET_ASPECT_SIZE) )
            return true;
        edit->width = a; edit->height = b;
        edit->size_serial = ++widget_geometry_serial;
    }
    else
    {
        if( edit->x == a && edit->y == b &&
            uitree_widget_edit_wins_aspect(tree, idx, edit, UITREE_WIDGET_ASPECT_POSITION) )
            return true;
        edit->x = a; edit->y = b;
        edit->position_serial = ++widget_geometry_serial;
    }
    uitree_note_mutation(tree, idx, UITREE_IMPACT_LAYOUT_SELF | UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool UITree_WidgetSetPosition(struct UITree* t, struct UITreeNodeRef r, uint64_t owner, int x, int y)
{ return uitree_widget_set_geometry(t, r, owner, x, y, false); }
bool UITree_WidgetSetSize(struct UITree* t, struct UITreeNodeRef r, uint64_t owner, int w, int h)
{ return uitree_widget_set_geometry(t, r, owner, w, h, true); }

bool
UITree_WidgetSetCanvasPosition(struct UITree* tree, struct UITreeNodeRef ref, uint64_t owner, int x, int y)
{
    int32_t idx;
    int c;

    assert(tree);
    idx = UITree_ResolveRef(tree, ref);
    if( idx < 0 || !owner )
        return false;
    c = idx;
    /* Native nodes keep their authored place; only a control this owner made
     * can be pinned. */
    if( UITree_CompPluginOwner(tree, c) != owner )
        return false;
    if( UITree_CompPluginCanvasPinned(tree, c) && UITree_CompPluginCanvasX(tree, c) == x && UITree_CompPluginCanvasY(tree, c) == y )
        return true;
    UITree_CompSetPluginCanvasPinned(tree, c, 1);
    UITree_CompSetPluginCanvasX(tree, c, x);
    UITree_CompSetPluginCanvasY(tree, c, y);
    uitree_note_mutation(tree, idx, UITREE_IMPACT_LAYOUT_SELF | UITREE_IMPACT_EMIT_SELF);
    return true;
}

static void uitree_widget_refresh_hidden(struct UITree* tree,int32_t idx)
{
    struct UITreeWidgetGeometry const* last=NULL;
    for( struct UITreeWidgetGeometry const* e=UITree_CompWidgetGeometry(tree, idx);e;e=e->next )
    {
        if( e->hidden_serial && (!last || e->hidden_serial>last->hidden_serial) ) last=e; }
    bool hidden=last && last->hidden;
    last=NULL;
    for( struct UITreeWidgetGeometry const* e=UITree_CompWidgetGeometry(tree, idx);e;e=e->next )
        if( e->outline_serial && (!last || e->outline_serial>last->outline_serial) ) last=e;
    bool outline=last && last->outline;
    if( UITree_CompWidgetHidden(tree, idx)==hidden && UITree_CompWidgetTextOutline(tree, idx)==outline ) return;
    bool visibility_changed=UITree_CompWidgetHidden(tree, idx)!=hidden;
    UITree_CompSetWidgetHidden(tree, idx, hidden);
    UITree_CompSetWidgetTextOutline(tree, idx, outline);
    uitree_note_mutation(tree,idx,UITREE_IMPACT_EMIT_SELF|(visibility_changed ? UITREE_IMPACT_REACHABILITY : 0));
}

bool UITree_WidgetSetHidden(struct UITree* tree,struct UITreeNodeRef ref,uint64_t owner,bool hidden)
{
    int32_t idx=UITree_ResolveRef(tree,ref);
    if( idx<0 || !owner || widget_geometry_serial==UINT64_MAX ) return false;
    if( UITree_CompPluginOwner(tree, idx) && UITree_CompPluginOwner(tree, idx)!=owner ) return false;
    struct UITreeWidgetGeometry* edit=uitree_widget_geometry(tree, idx,owner);
    if( !edit ) return false;
    if( edit->hidden==hidden && uitree_widget_edit_wins_aspect(tree, idx,edit,UITREE_WIDGET_ASPECT_HIDDEN) )
        return true;
    edit->hidden=hidden;
    edit->hidden_serial=++widget_geometry_serial;
    uitree_widget_refresh_hidden(tree,idx);
    return true;
}

enum UITreeWidgetRelation UITree_WidgetAnchorAt(struct UITree const* tree, int32_t idx, int32_t* out_target)
{
    assert(tree);
    assert(out_target);
    *out_target = -1;
    if( idx < 0 || (uint32_t)idx >= tree->component_count || UITree_CompFreed(tree, idx) )
        return UITREE_WIDGET_RELATION_NATIVE;
    struct UITreeWidgetGeometry const* last = NULL;
    for( struct UITreeWidgetGeometry const* e = UITree_CompWidgetGeometry(tree, idx); e; e = e->next )
        if( e->anchor_serial && (!last || e->anchor_serial > last->anchor_serial) ) last = e;
    if( !last || last->anchor_relation == UITREE_WIDGET_RELATION_NATIVE )
        return UITREE_WIDGET_RELATION_NATIVE;
    /* A target that died leaves the edit standing and binding nothing; a fresh
     * incarnation at the same index is a different widget and never inherits it. */
    int32_t target = UITree_ResolveRef(tree, last->anchor_target);
    if( target < 0 )
        return UITREE_WIDGET_RELATION_NATIVE;
    *out_target = target;
    return (enum UITreeWidgetRelation)last->anchor_relation;
}

int UITree_WidgetAnchorCount(struct UITree const* tree)
{
    assert(tree);
    return tree->widget_anchor_edits;
}

/* Remember a node as a possible anchor source. Duplicates are the common call
 * (a plugin restating the same anchor every frame), so membership is tested
 * first; the list is bounded by the number of distinct anchored nodes, which
 * the depth gate already keeps small. */
static void
uitree_anchor_node_remember(struct UITree* tree, int32_t idx)
{
    assert(tree);
    assert(idx >= 0);
    for( uint32_t i = 0; i < tree->anchor_node_count; i++ )
        if( tree->anchor_nodes[i] == idx )
            return;
    if( tree->anchor_node_count == tree->anchor_node_capacity )
    {
        uint32_t const cap = tree->anchor_node_capacity ? tree->anchor_node_capacity * 2u : 8u;
        int32_t* grown = ToriMem_Realloc(ToriMem_Ui(), tree->anchor_nodes, (size_t)cap * sizeof(*grown));
        assert(grown);
        tree->anchor_nodes = grown;
        tree->anchor_node_capacity = cap;
    }
    tree->anchor_nodes[tree->anchor_node_count++] = idx;
}

uint64_t UITree_WidgetEditSerial(void)
{
    return widget_geometry_serial;
}

enum UITreeWidgetAnchorResult
UITree_WidgetSetAnchor(struct UITree* tree, struct UITreeNodeRef ref, uint64_t owner,
                       struct UITreeNodeRef target, enum UITreeWidgetRelation relation)
{
    assert(tree);
    assert(owner);
    int32_t idx = UITree_ResolveRef(tree, ref);
    if( idx < 0 || widget_geometry_serial == UINT64_MAX )
        return UITREE_WIDGET_ANCHOR_STALE;
    if( UITree_CompPluginOwner(tree, idx) && UITree_CompPluginOwner(tree, idx) != owner )
        return UITREE_WIDGET_ANCHOR_BLOCKED;
    if( relation < UITREE_WIDGET_RELATION_NATIVE || relation > UITREE_WIDGET_RELATION_REPLACE )
        return UITREE_WIDGET_ANCHOR_INVALID;
    int32_t t = -1;
    if( relation != UITREE_WIDGET_RELATION_NATIVE )
    {
        t = UITree_ResolveRef(tree, target);
        if( t < 0 )
            return UITREE_WIDGET_ANCHOR_STALE;
        if( t == idx )
            return UITREE_WIDGET_ANCHOR_INVALID;
        /* An ordering unit is a subtree, and units must be disjoint: neither
         * side may contain the other. */
        for( int32_t p = UITree_CompParent(tree, t); p >= 0; p = UITree_CompParent(tree, p) )
            if( p == idx ) return UITREE_WIDGET_ANCHOR_INVALID;
        for( int32_t p = UITree_CompParent(tree, idx); p >= 0; p = UITree_CompParent(tree, p) )
            if( p == t ) return UITREE_WIDGET_ANCHOR_INVALID;
        /* No cycle through the effective anchors the target already has. */
        int32_t at = t;
        /* tree-walk-exempt: ancestor chain, bounded by the count */
        for( uint32_t guard = 0; guard < tree->component_count; ++guard )
        {
            int32_t next;
            if( UITree_WidgetAnchorAt(tree, at, &next) == UITREE_WIDGET_RELATION_NATIVE ) break;
            if( next == idx ) return UITREE_WIDGET_ANCHOR_INVALID;
            at = next;
        }
    }
    struct UITreeWidgetGeometry* edit = uitree_widget_geometry(tree, idx, owner);
    if( !edit )
        return UITREE_WIDGET_ANCHOR_BUDGET;
    struct UITreeNodeRef const stated = t >= 0 ? UITree_RefAt(tree, t) : (struct UITreeNodeRef){0};
    if( edit->anchor_relation == (int)relation && uitree_widget_ref_same(edit->anchor_target, stated) &&
        uitree_widget_edit_wins_aspect(tree, idx, edit, UITREE_WIDGET_ASPECT_ANCHOR) )
    {
        return UITREE_WIDGET_ANCHOR_OK;
    }
    if( !edit->anchor_serial )
        tree->widget_anchor_edits++;
    edit->anchor_serial = ++widget_geometry_serial;
    edit->anchor_relation = relation;
    edit->anchor_target = stated;
    /* The reorder's plan reads these two and nothing else to decide whether its
     * unit list is still the truth. See UITree::anchor_generation. */
    tree->anchor_generation++;
    uitree_anchor_node_remember(tree, idx);
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF | UITREE_IMPACT_REACHABILITY);
    return UITREE_WIDGET_ANCHOR_OK;
}

static bool uitree_widget_art_type(enum UITreeComponentType type)
{ return type == UIELEM_BUILTIN_SPRITE || type == UIELEM_RS_GRAPHIC || type == UIELEM_BUILTIN_COMPASS; }
static bool uitree_widget_mask_type(enum UITreeComponentType type)
{ return type == UIELEM_BUILTIN_MINIMAP || type == UIELEM_BUILTIN_COMPASS || type == UIELEM_BUILTIN_SPRITE; }

static bool uitree_widget_set_skin(struct UITree* tree, struct UITreeNodeRef ref, uint64_t owner, int scene_id, bool mask)
{
    assert(tree);
    assert(owner);
    int32_t idx = UITree_ResolveRef(tree, ref);
    if( idx < 0 || widget_geometry_serial == UINT64_MAX ) return false;
    /* Owned controls carry their picture directly (UITree_WidgetSetGraphic). */
    if( UITree_CompPluginOwner(tree, idx) ) return false;
    if( mask ? (!uitree_widget_mask_type(UITree_CompType(tree, idx)) || scene_id < 0)
             : (!uitree_widget_art_type(UITree_CompType(tree, idx)) || scene_id <= 0) ) return false;
    struct UITreeWidgetGeometry* edit = uitree_widget_geometry(tree, idx, owner);
    if( !edit ) return false;
    if( mask )
    {
        if( edit->mask_scene_id == scene_id &&
            uitree_widget_edit_wins_aspect(tree, idx, edit, UITREE_WIDGET_ASPECT_MASK) )
            return true;
        edit->mask_scene_id = scene_id; edit->mask_serial = ++widget_geometry_serial;
    }
    else
    {
        if( edit->art_scene_id == scene_id &&
            uitree_widget_edit_wins_aspect(tree, idx, edit, UITREE_WIDGET_ASPECT_ART) )
            return true;
        edit->art_scene_id = scene_id; edit->art_serial = ++widget_geometry_serial;
    }
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool UITree_WidgetSetArt(struct UITree* tree, struct UITreeNodeRef ref, uint64_t owner, int scene_id)
{ return uitree_widget_set_skin(tree, ref, owner, scene_id, false); }
bool UITree_WidgetSetMask(struct UITree* tree, struct UITreeNodeRef ref, uint64_t owner, int scene_id)
{ return uitree_widget_set_skin(tree, ref, owner, scene_id, true); }

int UITree_WidgetSkinAt(struct UITree const* tree, int32_t idx, int* out_art_scene_id, int* out_mask_scene_id)
{
    assert(tree);
    assert(out_art_scene_id);
    assert(out_mask_scene_id);
    if( idx < 0 || (uint32_t)idx >= tree->component_count || UITree_CompFreed(tree, idx) ) return 0;
    struct UITreeWidgetGeometry const* art = NULL;
    struct UITreeWidgetGeometry const* mask = NULL;
    for( struct UITreeWidgetGeometry const* e = UITree_CompWidgetGeometry(tree, idx); e; e = e->next )
    {
        if( e->art_serial && (!art || e->art_serial > art->art_serial) ) art = e;
        if( e->mask_serial && (!mask || e->mask_serial > mask->mask_serial) ) mask = e;
    }
    if( art ) *out_art_scene_id = art->art_scene_id;
    if( mask ) *out_mask_scene_id = mask->mask_scene_id;
    return (art ? 1 : 0) | (mask ? 2 : 0);
}

int UITree_WidgetClearSkin(struct UITree* tree, int scene_id)
{
    assert(tree);
    int cleared = 0;
    if( scene_id <= 0 ) return 0;
    UITREE_SCAN_METER(tree);
    for( uint32_t i = 0; i < tree->component_count; ++i )
    {
        if( UITree_CompFreed(tree, i) ) continue;
        for( struct UITreeWidgetGeometry* e = UITree_CompWidgetGeometry(tree, i); e; e = e->next )
        {
            if( e->art_serial && e->art_scene_id == scene_id ) { e->art_serial = 0; e->art_scene_id = 0; ++cleared; }
            if( e->mask_serial && e->mask_scene_id == scene_id ) { e->mask_serial = 0; e->mask_scene_id = 0; ++cleared; }
        }
        if( cleared ) uitree_note_mutation(tree, (int32_t)i, UITREE_IMPACT_EMIT_SELF);
    }
    return cleared;
}

/* `edit` has just left node `idx`'s list: if it held the obj or the
 * transparency the node shows, show the next newest edit's, or the game's own
 * value when none is left. */
static void
uitree_widget_native_content_restore(struct UITree* tree, int32_t idx, struct UITreeWidgetGeometry const* edit)
{
    if( edit->obj_serial )
    {
        struct UITreeWidgetGeometry const* next = NULL;
        bool won = true;
        for( struct UITreeWidgetGeometry const* e = UITree_CompWidgetGeometry(tree, idx); e; e = e->next )
        {
            if( e->obj_serial > edit->obj_serial ) won = false;
            if( e->obj_serial && (!next || e->obj_serial > next->obj_serial) ) next = e;
        }
        if( won && next )
            (void)uitree_set_object(tree, idx, next->obj_id, next->obj_count, next->obj_scene_id,
                                    next->obj_atlas_index,
                                    next->obj_num_mode >= 0 ? next->obj_num_mode : next->native_obj_num_mode);
        else if( won && edit->obj_native_saved )
            (void)uitree_set_object(tree, idx, edit->native_obj_id, edit->native_obj_count,
                                    edit->native_obj_scene_id, edit->native_obj_atlas_index,
                                    edit->native_obj_num_mode);
    }
    if( edit->hide_serial )
    {
        struct UITreeWidgetGeometry const* next = NULL;
        bool won = true;
        for( struct UITreeWidgetGeometry const* e = UITree_CompWidgetGeometry(tree, idx); e; e = e->next )
        {
            if( e->hide_serial > edit->hide_serial ) won = false;
            if( e->hide_serial && (!next || e->hide_serial > next->hide_serial) ) next = e;
        }
        if( won && next )
            (void)uitree_set_hide(tree, idx, next->hide, next->hide);
        else if( won && edit->hide_native_saved )
            (void)uitree_set_hide(tree, idx, edit->native_hide_behavior, edit->native_hide_native);
    }
    if( edit->trans_serial )
    {
        struct UITreeWidgetGeometry const* next = NULL;
        bool won = true;
        for( struct UITreeWidgetGeometry const* e = UITree_CompWidgetGeometry(tree, idx); e; e = e->next )
        {
            if( e->trans_serial > edit->trans_serial ) won = false;
            if( e->trans_serial && (!next || e->trans_serial > next->trans_serial) ) next = e;
        }
        if( won && next )
            (void)uitree_set_transparency(tree, idx, next->trans);
        else if( won && edit->trans_native_saved )
            (void)uitree_set_transparency(tree, idx, edit->native_trans);
    }
}

/* A native node whose obj a plugin may re-lay: a graphic or objbox cell. */
static int32_t
uitree_widget_native_cell(struct UITree* tree, struct UITreeNodeRef ref)
{
    int32_t idx = UITree_ResolveRef(tree, ref);
    if( idx < 0 || widget_geometry_serial == UINT64_MAX )
        return -1;
    if( UITree_CompPluginOwner(tree, idx) || (UITree_CompType(tree, idx) != UIELEM_RS_GRAPHIC && UITree_CompType(tree, idx) != UIELEM_CC_OBJ) )
        return -1;
    return idx;
}

bool UITree_WidgetSetNativeObject(struct UITree* tree, struct UITreeNodeRef ref, uint64_t owner,
                                  int obj_id, int obj_count, int scene_id, int num_mode)
{
    assert(num_mode >= -1);
    assert(num_mode <= 2);
    assert(tree);
    assert(owner);
    int32_t const idx = uitree_widget_native_cell(tree, ref);
    if( idx < 0 )
        return false;
    struct UITreeWidgetGeometry* edit = uitree_widget_geometry(tree, idx, owner);
    if( !edit )
        return false;
    if( obj_id < 0 )
    {
        obj_id = UITREE_NO_OBJ;
        obj_count = 0;
        scene_id = -1;
    }
    bool wins = edit->obj_serial != 0;
    for( struct UITreeWidgetGeometry const* e = UITree_CompWidgetGeometry(tree, idx); e; e = e->next )
        if( e != edit && e->obj_serial > edit->obj_serial ) wins = false;
    /* A restatement already in force writes nothing. */
    if( wins && edit->obj_id == obj_id && edit->obj_count == obj_count && edit->obj_scene_id == scene_id &&
        edit->obj_num_mode == num_mode )
        return true;
    if( !edit->obj_native_saved )
    {
        /* The game's value: another edit's copy when there is one (the node
         * shows THAT edit now), else what the node holds. */
        struct UITreeWidgetGeometry const* held = NULL;
        for( struct UITreeWidgetGeometry const* e = UITree_CompWidgetGeometry(tree, idx); e; e = e->next )
            if( e != edit && e->obj_native_saved ) held = e;
        edit->native_obj_id = held ? held->native_obj_id : UITree_CompItemId(tree, idx);
        edit->native_obj_count = held ? held->native_obj_count : UITree_CompItemCount(tree, idx);
        edit->native_obj_scene_id = held ? held->native_obj_scene_id : UITree_CompItemSceneId(tree, idx);
        edit->native_obj_atlas_index = held ? held->native_obj_atlas_index : UITree_CompItemAtlasIndex(tree, idx);
        edit->native_obj_num_mode = held ? held->native_obj_num_mode : UITree_CompItemNumMode(tree, idx);
        edit->obj_native_saved = true;
    }
    edit->obj_id = obj_id;
    edit->obj_count = obj_count;
    edit->obj_scene_id = scene_id;
    edit->obj_atlas_index = 0;
    edit->obj_num_mode = num_mode;
    edit->obj_serial = ++widget_geometry_serial;
    (void)uitree_set_object(tree, idx, obj_id, obj_count, scene_id, 0,
                            num_mode >= 0 ? num_mode : edit->native_obj_num_mode);
    return true;
}

bool UITree_WidgetSetNativeHidden(struct UITree* tree, struct UITreeNodeRef ref, uint64_t owner, bool hidden)
{
    assert(tree);
    assert(owner);
    int32_t const idx = UITree_ResolveRef(tree, ref);
    if( idx < 0 || widget_geometry_serial == UINT64_MAX || UITree_CompPluginOwner(tree, idx) )
        return false;
    struct UITreeWidgetGeometry* edit = uitree_widget_geometry(tree, idx, owner);
    if( !edit )
        return false;
    bool wins = edit->hide_serial != 0;
    for( struct UITreeWidgetGeometry const* e = UITree_CompWidgetGeometry(tree, idx); e; e = e->next )
        if( e != edit && e->hide_serial > edit->hide_serial ) wins = false;
    if( wins && edit->hide == hidden )
        return true;
    if( !edit->hide_native_saved )
    {
        struct UITreeWidgetGeometry const* held = NULL;
        for( struct UITreeWidgetGeometry const* e = UITree_CompWidgetGeometry(tree, idx); e; e = e->next )
            if( e != edit && e->hide_native_saved ) held = e;
        edit->native_hide_behavior = held ? held->native_hide_behavior : UITree_CompHide(tree, idx);
        edit->native_hide_native = held ? held->native_hide_native : UITree_CompNativeHide(tree, idx);
        edit->hide_native_saved = true;
    }
    edit->hide = hidden;
    edit->hide_serial = ++widget_geometry_serial;
    (void)uitree_set_hide(tree, idx, hidden ? 1 : 0, hidden ? 1 : 0);
    return true;
}

bool UITree_WidgetSetNativeTransparency(struct UITree* tree, struct UITreeNodeRef ref, uint64_t owner,
                                        int transparency)
{
    assert(tree);
    assert(owner);
    assert(transparency >= 0);
    assert(transparency <= 255);
    int32_t const idx = UITree_ResolveRef(tree, ref);
    if( idx < 0 || widget_geometry_serial == UINT64_MAX || UITree_CompPluginOwner(tree, idx) )
        return false;
    struct UITreeWidgetGeometry* edit = uitree_widget_geometry(tree, idx, owner);
    if( !edit )
        return false;
    bool wins = edit->trans_serial != 0;
    for( struct UITreeWidgetGeometry const* e = UITree_CompWidgetGeometry(tree, idx); e; e = e->next )
        if( e != edit && e->trans_serial > edit->trans_serial ) wins = false;
    if( wins && edit->trans == transparency )
        return true;
    if( !edit->trans_native_saved )
    {
        struct UITreeWidgetGeometry const* held = NULL;
        for( struct UITreeWidgetGeometry const* e = UITree_CompWidgetGeometry(tree, idx); e; e = e->next )
            if( e != edit && e->trans_native_saved ) held = e;
        edit->native_trans = held ? held->native_trans : UITree_CompTrans(tree, idx);
        edit->trans_native_saved = true;
    }
    edit->trans = transparency;
    edit->trans_serial = ++widget_geometry_serial;
    (void)uitree_set_transparency(tree, idx, transparency);
    return true;
}

bool UITree_WidgetReset(struct UITree* tree, struct UITreeNodeRef ref, uint64_t owner)
{
    int32_t idx = UITree_ResolveRef(tree, ref);
    if( idx < 0 || !owner ) return false;
    struct UITreeWidgetGeometry* prev = NULL;
    for( struct UITreeWidgetGeometry* edit = UITree_CompWidgetGeometry(tree, idx); edit; edit = edit->next )
    {
        if( edit->owner == owner )
        {
            bool const anchored = edit->anchor_serial != 0;
            if( prev )
                prev->next = edit->next;
            else
                UITree_CompSetWidgetGeometry(tree, idx, edit->next);
            uitree_widget_native_content_restore(tree, idx, edit);
            if( anchored )
            {
                tree->widget_anchor_edits--;
                tree->anchor_generation++;
            }
            ToriMem_Free(ToriMem_Ui(), edit->text);
            ToriMem_Free(ToriMem_Ui(), edit);
            uitree_widget_refresh_hidden(tree,idx);
            uitree_note_mutation(tree, idx, UITREE_IMPACT_LAYOUT_SELF | UITREE_IMPACT_EMIT_SELF |
                                            (anchored ? UITREE_IMPACT_REACHABILITY : 0));
            break;
        }
        prev = edit;
    }
    return true;
}

bool UITree_WidgetSetTextOutline(struct UITree* tree,struct UITreeNodeRef ref,uint64_t owner,bool outline)
{
    int32_t idx=UITree_ResolveRef(tree,ref);
    if( idx<0 || !owner || widget_geometry_serial==UINT64_MAX ) return false;
    if( UITree_CompType(tree, idx)!=UIELEM_RS_TEXT || (UITree_CompPluginOwner(tree, idx) && UITree_CompPluginOwner(tree, idx)!=owner) ) return false;
    struct UITreeWidgetGeometry* edit=uitree_widget_geometry(tree, idx,owner);
    if( !edit ) return false;
    edit->outline=outline;edit->outline_serial=++widget_geometry_serial;
    uitree_widget_refresh_hidden(tree,idx);
    return true;
}

/* A native text node this owner may edit, or -1. Owned controls carry their
 * own text (UITree_SetTextAt through set_text) and are refused here. */
static int32_t
uitree_widget_native_text_node(struct UITree* tree, struct UITreeNodeRef ref)
{
    int32_t idx = UITree_ResolveRef(tree, ref);
    if( idx < 0 || widget_geometry_serial == UINT64_MAX )
        return -1;
    if( UITree_CompType(tree, idx) != UIELEM_RS_TEXT || UITree_CompPluginOwner(tree, idx) )
        return -1;
    return idx;
}

bool UITree_WidgetSetNativeText(struct UITree* tree, struct UITreeNodeRef ref, uint64_t owner, char const* text)
{
    assert(tree);
    assert(owner);
    assert(text);
    assert(strlen(text) <= UITREE_WIDGET_NATIVE_TEXT_MAX);
    int32_t const idx = uitree_widget_native_text_node(tree, ref);
    if( idx < 0 )
        return false;
    struct UITreeWidgetGeometry* edit = uitree_widget_geometry(tree, idx, owner);
    if( !edit )
        return false;
    /* A restated string the readers already see changes nothing: no serial,
     * no dirty node, so a plugin may restate its highlight every frame. */
    bool const same = edit->text_serial && edit->text && strcmp(edit->text, text) == 0;
    if( same )
    {
        bool wins = true;
        for( struct UITreeWidgetGeometry const* e = UITree_CompWidgetGeometry(tree, idx); e; e = e->next )
            if( e != edit && e->text_serial > edit->text_serial ) wins = false;
        if( wins )
            return true;
    }
    if( !same )
    {
        char* copy = ToriMem_Strdup(ToriMem_Ui(), text);
        assert(copy);
        ToriMem_Free(ToriMem_Ui(), edit->text);
        edit->text = copy;
    }
    edit->text_serial = ++widget_geometry_serial;
    /* The string can change the line count, so the node re-lays itself. */
    uitree_note_mutation(tree, idx, UITREE_IMPACT_LAYOUT_SELF | UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool UITree_WidgetSetNativeTextColor(struct UITree* tree, struct UITreeNodeRef ref, uint64_t owner, int rgb)
{
    assert(tree);
    assert(owner);
    assert(rgb >= 0);
    assert(rgb <= 0xffffff);
    int32_t const idx = uitree_widget_native_text_node(tree, ref);
    if( idx < 0 )
        return false;
    struct UITreeWidgetGeometry* edit = uitree_widget_geometry(tree, idx, owner);
    if( !edit )
        return false;
    if( edit->text_color_serial && edit->text_color == rgb )
    {
        bool wins = true;
        for( struct UITreeWidgetGeometry const* e = UITree_CompWidgetGeometry(tree, idx); e; e = e->next )
            if( e != edit && e->text_color_serial > edit->text_color_serial ) wins = false;
        if( wins )
            return true;
    }
    edit->text_color = rgb;
    edit->text_color_serial = ++widget_geometry_serial;
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

int UITree_WidgetNativeTextAt(struct UITree const* tree, int32_t idx, char const** out_text, int* out_rgb)
{
    assert(tree);
    assert(out_text);
    assert(out_rgb);
    if( idx < 0 || (uint32_t)idx >= tree->component_count || UITree_CompFreed(tree, idx) )
        return 0;
    struct UITreeWidgetGeometry const* text = NULL;
    struct UITreeWidgetGeometry const* color = NULL;
    for( struct UITreeWidgetGeometry const* e = UITree_CompWidgetGeometry(tree, idx); e; e = e->next )
    {
        if( e->text_serial && (!text || e->text_serial > text->text_serial) ) text = e;
        if( e->text_color_serial && (!color || e->text_color_serial > color->text_color_serial) ) color = e;
    }
    if( text ) *out_text = text->text;
    if( color ) *out_rgb = color->text_color;
    return (text ? 1 : 0) | (color ? 2 : 0);
}

bool UITree_WidgetSetProjectionHeight(struct UITree* tree,struct UITreeNodeRef ref,uint64_t owner,int height)
{
    int32_t idx=UITree_ResolveRef(tree,ref);
    if( idx<0 || !owner || height<0 || height>32767 || widget_geometry_serial==UINT64_MAX ) return false;
    if( tree->entity_overlay_index<0 || UITree_CompType(tree, idx)!=UIELEM_RS_LAYER || UITree_CompParent(tree, idx)!=tree->entity_overlay_index ||
        (UITree_CompPluginOwner(tree, idx) && UITree_CompPluginOwner(tree, idx)!=owner) ) return false;
    struct UITreeWidgetGeometry* edit=uitree_widget_geometry(tree, idx,owner);
    if( !edit ) return false;
    edit->projection_height=height;edit->projection_serial=++widget_geometry_serial;
    uitree_note_mutation(tree,idx,UITREE_IMPACT_EMIT_SELF|UITREE_IMPACT_REACHABILITY);
    return true;
}

int UITree_WidgetProjectionHeight(struct UITree const* tree,int32_t idx)
{
    assert(tree);
    if( idx<0 || (uint32_t)idx>=tree->component_count ) return 0;
    struct UITreeWidgetGeometry const* last=NULL;
    for( struct UITreeWidgetGeometry const* e=UITree_CompWidgetGeometry(tree, idx);e;e=e->next )
        if( e->projection_serial && (!last || e->projection_serial>last->projection_serial) ) last=e;
    return last ? last->projection_height : 0;
}

int32_t UITree_WidgetCreateText(struct UITree* tree, struct UITreeNodeRef parent, uint64_t owner,
                               char const* key, int font_id)
{
    int32_t p = UITree_ResolveRef(tree,parent);
    assert(key);
    if( p < 0 ||
        !owner ||
        !*key ||
        strlen(key) > 63 ||
        (UITree_CompPluginOwner(tree, p) && UITree_CompPluginOwner(tree, p) != owner) ) return -1;
    for( int32_t child=UITree_CompFirstChild(tree, p); child>=0; child=UITree_CompNextSibling(tree, child) )
    {
        if( UITree_CompPluginOwner(tree, child) == owner && UITree_CompPluginKey(tree, child) &&
            strcmp(UITree_CompPluginKey(tree, child),key)==0 ) return child; }
    struct UITreeOwnedCount const* owned=uitree_owned_count_find(tree,owner,true);
    int count;
    if( owned ) count=owned->live;
    else
    {   /* The owner table is full: count the way this always did. */
        count=0;
        UITREE_SCAN_METER(tree);
        for( uint32_t i=0; i<tree->component_count; ++i )
            if( !UITree_CompFreed(tree, i) && UITree_CompPluginOwner(tree, i)==owner ) ++count; }
    if( count>=128 ) return -1;
    char* saved_key=ToriMem_Strdup(ToriMem_Ui(), key);
    struct UITreeNodeSpec spec={0};
    spec.type=UIELEM_RS_TEXT; spec.component_id=-1; spec.plugin_owner=owner;
    spec.width=180; spec.height=16;
    spec.u.rs_text.font_id=font_id;
    spec.u.rs_text.color=0xffffff;
    spec.u.rs_text.shadowed=1;
    int32_t index=UITree_Push(tree,p,&spec);
    if( index<0 ) { ToriMem_Free(ToriMem_Ui(), saved_key); return -1; }
    UITree_CompSetPluginKey(tree, index, saved_key);
    return index;
}

/* The owned-child creation shared by text and graphic controls: owner/key
 * scoped, idempotent per parent, capped at 128 owned nodes per owner. */
static int32_t uitree_widget_create_owned(struct UITree* tree, struct UITreeNodeRef parent, uint64_t owner,
                                          char const* key, struct UITreeNodeSpec* spec)
{
    int32_t p = UITree_ResolveRef(tree,parent);
    assert(key);
    if( p < 0 ||
        !owner ||
        !*key ||
        strlen(key) > 63 ||
        (UITree_CompPluginOwner(tree, p) && UITree_CompPluginOwner(tree, p) != owner) ) return -1;
    for( int32_t child=UITree_CompFirstChild(tree, p); child>=0; child=UITree_CompNextSibling(tree, child) )
    {
        if( UITree_CompPluginOwner(tree, child) == owner && UITree_CompPluginKey(tree, child) &&
            strcmp(UITree_CompPluginKey(tree, child),key)==0 ) return child; }
    struct UITreeOwnedCount const* owned=uitree_owned_count_find(tree,owner,true);
    int count;
    if( owned ) count=owned->live;
    else
    {   /* The owner table is full: count the way this always did. */
        count=0;
        UITREE_SCAN_METER(tree);
        for( uint32_t i=0; i<tree->component_count; ++i )
            if( !UITree_CompFreed(tree, i) && UITree_CompPluginOwner(tree, i)==owner ) ++count; }
    if( count>=128 ) return -1;
    char* saved_key=ToriMem_Strdup(ToriMem_Ui(), key);
    assert(saved_key);
    spec->component_id=-1; spec->plugin_owner=owner;
    int32_t index=UITree_Push(tree,p,spec);
    if( index<0 ) { ToriMem_Free(ToriMem_Ui(), saved_key); return -1; }
    UITree_CompSetPluginKey(tree, index, saved_key);
    return index;
}

int32_t UITree_WidgetCreateGraphic(struct UITree* tree, struct UITreeNodeRef parent, uint64_t owner, char const* key)
{
    struct UITreeNodeSpec spec={0};
    spec.type=UIELEM_RS_GRAPHIC;
    return uitree_widget_create_owned(tree,parent,owner,key,&spec);
}

/* Owned RECTANGLE: an outlined black box until set; colour/fill through
 * UITree_SetColourAt / UITree_SetNativeIntAt(FILL), transparency through
 * UITree_WidgetSetTransparency -- the same fields a cc_create'd rect has. */
int32_t UITree_WidgetCreateRect(struct UITree* tree, struct UITreeNodeRef parent, uint64_t owner, char const* key)
{
    struct UITreeNodeSpec spec={0};
    spec.type=UIELEM_RS_RECT;
    spec.u.rs_rect.color=0;
    spec.u.rs_rect.filled=0;
    return uitree_widget_create_owned(tree,parent,owner,key,&spec);
}

/* Owned MODEL: draws nothing until a scene model is bound (UITree_SetModelAt);
 * the cc_create defaults otherwise (zoom 100, no animation). */
int32_t UITree_WidgetCreateModel(struct UITree* tree, struct UITreeNodeRef parent, uint64_t owner, char const* key)
{
    struct UITreeNodeSpec spec={0};
    spec.type=UIELEM_RS_MODEL;
    spec.u.rs_model.gamecache_model_id=-1;
    spec.u.rs_model.active_model_id=-1;
    spec.u.rs_model.anim_seq_id=-1;
    spec.u.rs_model.active_anim_seq_id=-1;
    spec.u.rs_model.zoom=100;
    return uitree_widget_create_owned(tree,parent,owner,key,&spec);
}

bool UITree_WidgetSetGraphic(struct UITree* tree,struct UITreeNodeRef ref,uint64_t owner,
                             int scene_id,int width,int height)
{
    int32_t idx=UITree_ResolveRef(tree,ref);
    if( idx<0 || !owner || scene_id<0 || width<0 || height<0 || width>4096 || height>4096 ) return false;
    if( UITree_CompPluginOwner(tree, idx)!=owner || UITree_CompType(tree, idx)!=UIELEM_RS_GRAPHIC ) return false;
    UITree_SetGraphicAt(tree,idx,scene_id,0);
    UITree_SetSizeModesAt(tree,idx,width,height,0,0);
    return true;
}

int UITree_WidgetClearGraphic(struct UITree* tree, int scene_id)
{
    assert(tree);
    int cleared=0;
    if( scene_id<=0 ) return 0;
    UITREE_SCAN_METER(tree);
    for( uint32_t i=0; i<tree->component_count; ++i )
    {
        if( UITree_CompFreed(tree, i) || !UITree_CompPluginOwner(tree, i) || UITree_CompType(tree, i)!=UIELEM_RS_GRAPHIC || UITree_CompRsGraphic(tree, i)->scene_id!=scene_id ) continue;
        UITree_SetGraphicAt(tree,(int32_t)i,0,0);
        ++cleared;
    }
    return cleared;
}

bool UITree_WidgetSetTransparency(struct UITree* tree,struct UITreeNodeRef ref,uint64_t owner,int transparency)
{
    int32_t idx=UITree_ResolveRef(tree,ref);
    if( idx<0 || !owner || transparency<0 || transparency>255 ) return false;
    if( UITree_CompPluginOwner(tree, idx)!=owner ) return false;
    return UITree_SetTransparencyAt(tree,idx,transparency);
}

/*
 * One op slot of an owned control.
 *
 * The labels go in `ops[op-1]`, which is where a NATIVE component's op strings
 * live -- not in the single `option` field this used to write. That field held
 * one row, and one row is what a plugin cover could offer in place of the
 * component it hid: minimap-orbs covers `orbs:prayerbutton`, which the cache
 * gives `op1=*` (Quick-prayers) and `op2=Setup`, and the Setup row -- the only
 * way to the quick-prayer panel -- was gone wherever the cover stood.
 *
 * An empty label clears that slot alone. `serial` is the owner's current
 * listener registration for the whole control and is carried on the node, not
 * per slot: one listener answers for every op, the way one [if_button] handler
 * answers for every op of a component, and which op was chosen travels back in
 * the menu row's action_index. The runtime passes 0 only once no slot is left.
 */
bool UITree_WidgetSetOperation(struct UITree* tree,struct UITreeNodeRef ref,uint64_t owner,
                                uint64_t serial,int op,char const* label)
{
    int32_t idx=UITree_ResolveRef(tree,ref);
    assert(label);
    if( idx<0 ||
        !owner ||
        UITree_CompPluginOwner(tree, idx)!=owner ||
        op<1 ||
        op>UITREE_MENU_OPTION_SLOTS ||
        strlen(label)>=UITREE_MENU_OPTION_LEN ) return false;
    struct UITreeMenuOptions options;
    UITree_MenuOptionsGet(tree,idx,&options);
    UITree_StringSetC(&options.ops[op-1],label);
    UITree_MenuOptionsSet(tree,idx,&options);
    UITree_CompSetPluginOpSerial(tree, idx, serial);
    uitree_note_mutation(tree,idx,UITREE_IMPACT_EMIT_SELF|UITREE_IMPACT_REACHABILITY);
    return true;
}

bool UITree_WidgetRemove(struct UITree* tree, struct UITreeNodeRef ref, uint64_t owner)
{
    int32_t idx=UITree_ResolveRef(tree,ref);
    if( idx<0 || !owner || UITree_CompPluginOwner(tree, idx)!=owner ) return false;
    if( UITree_CompParent(tree, idx)>=0 ) UITree_UnlinkChild(tree,UITree_CompParent(tree, idx),idx);
    else UITree_UnlinkFromRootList(tree,idx);
    uitree_reclaim_subtree(tree,idx);
    tree->generation++;
    return true;
}

bool
UITree_WidgetMoveAfter(struct UITree* tree, struct UITreeNodeRef ref, uint64_t owner,
                       struct UITreeNodeRef sibling_ref)
{
    int32_t idx;
    int32_t sibling;
    int32_t parent_index;
    int parent;
    int32_t prev = -1;

    assert(tree);
    idx = UITree_ResolveRef(tree, ref);
    sibling = UITree_ResolveRef(tree, sibling_ref);
    if( idx < 0 || sibling < 0 || !owner || idx == sibling )
        return false;
    if( UITree_CompPluginOwner(tree, idx) != owner )
        return false;
    parent_index = UITree_CompParent(tree, idx);
    /* An order among SIBLINGS: re-parenting is a remove and a create. */
    if( parent_index < 0 || UITree_CompParent(tree, sibling) != parent_index )
        return false;
    /* Already there: no topology change, so no publication for a restatement. */
    if( UITree_CompNextSibling(tree, sibling) == idx )
        return true;

    parent = parent_index;
    uitree_timer_order_note_link(tree, idx);
    for( int32_t walk = UITree_CompFirstChild(tree, parent); walk >= 0; walk = UITree_CompNextSibling(tree, walk) )
    {
        if( walk == idx )
            break;
        prev = walk;
    }
    if( prev < 0 )
        UITree_CompSetFirstChild(tree, parent, UITree_CompNextSibling(tree, idx));
    else
        UITree_CompSetNextSibling(tree, prev, UITree_CompNextSibling(tree, idx));
    UITree_CompSetNextSibling(tree, idx, UITree_CompNextSibling(tree, sibling));
    UITree_CompSetNextSibling(tree, sibling, idx);
    /* The tail hint is validated on use; a moved tail simply costs one walk. */
    UITree_CompSetLastChildHint(tree, parent, -1);
    UITree_CompSetVisibleChildrenValid(tree, parent, 0);
    UITree_CompSetIsDirty(tree, parent, 1);
    uitree_topo_bump(tree, __LINE__);
    tree->canvas_candidates_valid = 0;
    tree->generation++;
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

void UITree_WidgetResetOwner(struct UITree* tree, uint64_t owner)
{
    if( !owner ) return;
    assert(tree);
    UITREE_SCAN_METER(tree);
    for( uint32_t i = 0; i < tree->component_count; ++i )
    {
        if( UITree_CompFreed(tree, i) ) continue;
        if( UITree_CompPluginOwner(tree, i)==owner )
            UITree_WidgetRemove(tree,UITree_RefAt(tree,(int32_t)i),owner);
        else if( UITree_CompWidgetGeometry(tree, i) )
            UITree_WidgetReset(tree,UITree_RefAt(tree,(int32_t)i),owner);
    }
}

/* Bit 1: forced position, bit 2: forced dimensions, including an exact zero.
 * Modify a local layout specification; never overwrite current native inputs.
 * `owner` 0 merges every owner's retained edits, latest serial winning; a
 * non-zero owner reads that owner's edit alone. */
static int
uitree_widget_position_override(struct UITree const* tree, int32_t idx, uint64_t owner,
                                struct UITreeElemPosition* out)
{
    assert(tree);
    assert(out);
    if( idx < 0 || (uint32_t)idx >= tree->component_count ) return 0;
    struct UITreeWidgetGeometry const* position = NULL;
    struct UITreeWidgetGeometry const* size = NULL;
    for( struct UITreeWidgetGeometry const* edit = UITree_CompWidgetGeometry(tree, idx);
         edit; edit = edit->next )
    {
        if( owner && edit->owner != owner ) continue;
        if( edit->position_serial && (!position || edit->position_serial > position->position_serial) ) position = edit;
        if( edit->size_serial && (!size || edit->size_serial > size->size_serial) ) size = edit;
    }
    if( position )
    {
        out->x = position->x; out->y = position->y;
        out->x_mode = out->y_mode = 0;
        if( out->kind == UIPOS_RELATIVE )
        {
            out->relative_flags = UITREE_RELATIVE_FLAG_LEFT | UITREE_RELATIVE_FLAG_TOP;
            out->left = position->x; out->top = position->y;
        }
    }
    if( size )
    {
        out->width = size->width; out->height = size->height;
        out->width_mode = out->height_mode = 0;
    }
    return (position ? 1 : 0) | (size ? 2 : 0);
}

int UITree_WidgetPositionOverride(struct UITree const* tree, int32_t idx, struct UITreeElemPosition* out)
{ return uitree_widget_position_override(tree, idx, 0, out); }

int UITree_WidgetPositionOverrideByOwner(struct UITree const* tree, int32_t idx, uint64_t owner,
                                         struct UITreeElemPosition* out)
{
    assert(owner);
    return uitree_widget_position_override(tree, idx, owner, out);
}

bool
UITree_StageDragPickup(struct UITree* tree, int32_t index, int x, int y)
{
    struct UITreeNodeRef ref = UITree_RefAt(tree, index);
    if( !ref.incarnation ) return false;
    tree->pending_drag_pickup_ref = ref;
    tree->pending_drag_pickup_x = x;
    tree->pending_drag_pickup_y = y;
    tree->pending_drag_pickup = 1;
    return true;
}

int
UITree_InputFocusId(struct UITree const* tree)
{
    assert(tree);
    int32_t idx = UITree_ResolveRef(tree, tree->input_focus);
    if( idx < 0 || !UITree_IsInputNode(tree, idx) )
        return -1;
    return UITree_CompComponentId(tree, idx);
}

int32_t
UITree_PausePendingIndex(struct UITree const* tree)
{
    assert(tree);
    return UITree_ResolveRef(tree, tree->pause_pending);
}

int
UITree_PausePendingActive(struct UITree const* tree)
{
    assert(tree);
    return UITree_PausePendingIndex(tree) >= 0;
}

void
UITree_SetPausePending(
    struct UITree* tree,
    int com_id)
{
    int32_t const was = UITree_PausePendingIndex(tree);

    assert(tree);
    /* The node that stops saying "Please wait..." has to be repainted as surely
     * as the one that starts, and a stale ref names nobody -- which is why this
     * resolves through UITree_PausePendingIndex rather than trusting the ref's
     * index. */
    if( was >= 0 )
        UITree_MarkNodeDirty(tree, was);
    tree->pause_pending = (struct UITreeNodeRef){ 0 };
    if( com_id >= 0 )
    {
        int32_t const idx = UITree_FindByComponentId(tree, com_id);
        if( idx >= 0 && !UITree_CompFreed(tree, idx) )
        {
            tree->pause_pending = UITree_RefAt(tree, idx);
            UITree_MarkNodeDirty(tree, idx);
        }
    }
}

int
UITree_InputSetFocusId(
    struct UITree* tree,
    int com_id)
{
    int const lost = UITree_InputFocusId(tree);

    assert(tree);
    if( lost == com_id )
        return -1;
    if( lost >= 0 )
    {
        int32_t const lost_idx = UITree_FindByComponentId(tree, lost);
        if( lost_idx >= 0 )
            UITree_MarkNodeDirty(tree, lost_idx);
    }
    /* Also where a stale id is finally dropped -- UITree_InputFocusId only
     * refuses to believe one. */
    tree->input_focus = (struct UITreeNodeRef){0};
    if( com_id >= 0 )
    {
        int32_t const idx = UITree_FindByComponentId(tree, com_id);
        int c;
        if( idx < 0 || UITree_CompFreed(tree, idx) ||
            !UITree_IsInputNode(tree, idx) )
            return lost;
        c = idx;
        tree->input_focus = UITree_RefAt(tree, idx);
        /* The caret lands at the END of what is already there. Clicking a box
         * that holds a half-typed name has to let you finish it, and the
         * reference puts the cursor at the tail for the same reason. */
        UITree_CompRsTextMut(tree, c)->caret = UITree_CompRsText(tree, c)->text ? (int)strlen(UITree_CompRsText(tree, c)->text) : 0;
        UITree_MarkNodeDirty(tree, idx);
    }
    return lost;
}

int
UITree_InputHitTest(
    struct UITree* tree,
    struct UITreeHost const* host,
    int px,
    int py)
{
    int32_t hits[UITREE_INPUT_HIT_STACK_MAX];
    int count;

    assert(tree);
    count = UITree_CollectNodesAt(tree, host, px, py, hits, UITREE_INPUT_HIT_STACK_MAX);
    /*
     * The field takes the click only when it is the TOP-MOST target, not merely
     * one of them. CollectNodesAt reports targets top-most first and has
     * already dropped everything decorative, so the test is the first entry.
     *
     * Not "the first input node in the stack", which was the obvious spelling
     * and is wrong: `settings_create_drop_down` builds a type-12 field for a
     * custom value and puts the row's own `Input` op on a DIFFERENT component
     * (`cc_setonop` after a `cc_find($component6, $int31)`). Taking the click
     * for any field found anywhere in the stack would give the caret to that
     * field and never run the op the row is built around.
     */
    if( count > 0 && UITree_IsInputNode(tree, hits[0]) )
        return UITree_CompComponentId(tree, hits[0]);
    return -1;
}

bool
UITree_SetGraphicAt(
    struct UITree* tree,
    int32_t idx,
    int scene_id,
    int atlas_index)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( (c < 0) || UITree_CompType(tree, c) != UIELEM_RS_GRAPHIC )
        return false;
    if( UITree_CompRsGraphic(tree, c)->scene_id == scene_id &&
        UITree_CompRsGraphic(tree, c)->atlas_index == atlas_index &&
        UITree_CompRsGraphic(tree, c)->graphic_hitbox_only == 0 )
    {
        return true;
    }
    UITree_CompRsGraphicMut(tree, c)->scene_id = scene_id;
    UITree_CompRsGraphicMut(tree, c)->atlas_index = atlas_index;
    UITree_CompRsGraphicMut(tree, c)->graphic_hitbox_only = 0;
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_ApplyGraphic(
    struct UITree* tree,
    int component_id,
    int scene_id,
    int atlas_index)
{
    int32_t const idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    return UITree_SetGraphicAt(tree, idx, scene_id, atlas_index);
}

bool
UITree_SetColourAt(
    struct UITree* tree,
    int32_t idx,
    int colour)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 )
        return false;
    /* Both the generic field and the type's own copy — they can be written from
     * different places, so "the generic one already matches" is not enough. */
    int const colour_now_matches =
        UITree_CompColour(tree, c) == colour &&
        (UITree_CompType(tree, c) != UIELEM_RS_TEXT || UITree_CompRsText(tree, c)->color == colour) &&
        (UITree_CompType(tree, c) != UIELEM_RS_RECT || UITree_CompRsRect(tree, c)->color == colour) &&
        (UITree_CompType(tree, c) != UIELEM_RS_ARC || UITree_CompRsArc(tree, c)->color == colour) &&
        (UITree_CompType(tree, c) != UIELEM_RS_LINE || UITree_CompRsLine(tree, c)->color == colour);
    if( colour_now_matches )
    {
        return true;
    }
    UITree_CompSetColour(tree, c, colour);
    if( UITree_CompType(tree, c) == UIELEM_RS_TEXT )
    {
        UITree_CompRsTextMut(tree, c)->color = colour;
        uitree_widget_native_write_drops_edits(tree, c, false, true);
    }
    else if( UITree_CompType(tree, c) == UIELEM_RS_RECT )
        UITree_CompRsRectMut(tree, c)->color = colour;
    else if( UITree_CompType(tree, c) == UIELEM_RS_ARC )
        UITree_CompRsArcMut(tree, c)->color = colour;
    /* A LINE keeps its own copy too, and the emit arm reads THAT
     * (`out->color = component->u.rs_line.color`). Missing it here meant
     * `cc_setcolour` on a line was accepted, stored in the generic field and
     * then never drawn: every script-built divider rule came out black. */
    else if( UITree_CompType(tree, c) == UIELEM_RS_LINE )
        UITree_CompRsLineMut(tree, c)->color = colour;
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_ApplyColour(
    struct UITree* tree,
    int component_id,
    int colour)
{
    int32_t const idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    return UITree_SetColourAt(tree, idx, colour);
}

bool
UITree_SetFillColourAt(
    struct UITree* tree,
    int32_t idx,
    int colour)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 )
        return false;
    if( UITree_CompFillColour(tree, c) == colour )
    {
        return true;
    }
    UITree_CompSetFillColour(tree, c, colour);
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_ApplyFillColour(
    struct UITree* tree,
    int component_id,
    int colour)
{
    int32_t const idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    return UITree_SetFillColourAt(tree, idx, colour);
}

/* As UITree_SetObjectAt: the game's write drops a plugin's native
 * transparency edit. */
bool
UITree_SetTransparencyAt(
    struct UITree* tree,
    int32_t idx,
    int transparency)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 )
        return false;
    for( struct UITreeWidgetGeometry* e = UITree_CompWidgetGeometry(tree, c); e; e = e->next )
    {
        e->trans_serial = 0;
        e->trans_native_saved = false;
    }
    return uitree_set_transparency(tree, idx, transparency);
}

static bool
uitree_set_transparency(
    struct UITree* tree,
    int32_t idx,
    int transparency)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 )
        return false;
    if( UITree_CompTrans(tree, c) == transparency )
    {
        return true;
    }
    UITree_CompSetTrans(tree, c, transparency);
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_SetMinimenuFontAt(
    struct UITree* tree,
    int32_t idx,
    int font_id)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( (c < 0) || UITree_CompType(tree, c) != UIELEM_BUILTIN_MINIMENU )
        return false;
    if( UITree_CompMinimenu(tree, c)->font_id == font_id )
    {
        return true;
    }
    UITree_CompMinimenuMut(tree, c)->font_id = font_id;
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_SetArcAnglesAt(
    struct UITree* tree,
    int32_t idx,
    int arc_start,
    int arc_end)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( (c < 0) || UITree_CompType(tree, c) != UIELEM_RS_ARC )
        return false;
    if( UITree_CompRsArc(tree, c)->arc_start == arc_start && UITree_CompRsArc(tree, c)->arc_end == arc_end )
    {
        return true;
    }
    UITree_CompRsArcMut(tree, c)->arc_start = arc_start;
    UITree_CompRsArcMut(tree, c)->arc_end = arc_end;
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_SetModelAt(
    struct UITree* tree,
    int32_t idx,
    int model_id)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( (c < 0) || UITree_CompType(tree, c) != UIELEM_RS_MODEL )
        return false;
    if( UITree_CompRsModel(tree, c)->gamecache_model_id == model_id )
    {
        return true;
    }
    UITree_CompRsModelMut(tree, c)->gamecache_model_id = model_id;
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_SetModelPoseAt(
    struct UITree* tree,
    int32_t idx,
    int x_offset,
    int y_offset,
    int x_angle,
    int y_angle,
    int z_angle,
    int zoom)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( (c < 0) || UITree_CompType(tree, c) != UIELEM_RS_MODEL )
        return false;
    if( UITree_CompRsModel(tree, c)->x_offset == x_offset && UITree_CompRsModel(tree, c)->y_offset == y_offset &&
        UITree_CompRsModel(tree, c)->xan == x_angle && UITree_CompRsModel(tree, c)->yan == y_angle &&
        UITree_CompRsModel(tree, c)->zan == z_angle && (zoom <= 0 || UITree_CompRsModel(tree, c)->zoom == zoom) )
    {
        return true;
    }
    UITree_CompRsModelMut(tree, c)->x_offset = x_offset;
    UITree_CompRsModelMut(tree, c)->y_offset = y_offset;
    UITree_CompRsModelMut(tree, c)->xan = x_angle;
    UITree_CompRsModelMut(tree, c)->yan = y_angle;
    UITree_CompRsModelMut(tree, c)->zan = z_angle;
    if( zoom > 0 )
        UITree_CompRsModelMut(tree, c)->zoom = zoom;
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_SetPositionAt(
    struct UITree* tree,
    int32_t idx,
    int x,
    int y)
{
    int com = uitree_component_at_mutable(tree, idx);
    if( com < 0 )
        return false;
    if( UITree_CompX(tree, com) == x && UITree_CompY(tree, com) == y &&
        UITree_CompLayoutResolved(tree, com) )
    {
        return true;
    }
    UITree_CompSetX(tree, com, x);
    UITree_CompSetY(tree, com, y);
    uitree_note_mutation(
        tree,
        idx,
        UITREE_IMPACT_LAYOUT_SELF | UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_ApplyPosition(
    struct UITree* tree,
    int component_id,
    int x,
    int y)
{
    int32_t const idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    return UITree_SetPositionAt(tree, idx, x, y);
}

bool
UITree_SetXYBoxAt(
    struct UITree* tree,
    int32_t idx,
    int x,
    int y,
    int width,
    int height)
{
    int com = uitree_component_at_mutable(tree, idx);
    if( com < 0 )
        return false;
    if( UITree_CompPositionKind(tree, com) == UIPOS_XY && UITree_CompX(tree, com) == x && UITree_CompY(tree, com) == y &&
        UITree_CompWidth(tree, com) == width && UITree_CompHeight(tree, com) == height )
    {
        return true;
    }
    UITree_CompSetPositionKind(tree, com, UIPOS_XY);
    UITree_CompSetX(tree, com, x);
    UITree_CompSetY(tree, com, y);
    UITree_CompSetWidth(tree, com, width);
    UITree_CompSetHeight(tree, com, height);
    uitree_note_mutation(
        tree,
        idx,
        UITREE_IMPACT_LAYOUT_SELF | UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_SetSizeAt(
    struct UITree* tree,
    int32_t idx,
    int width,
    int height)
{
    int com = uitree_component_at_mutable(tree, idx);
    if( com < 0 )
        return false;
    if( UITree_CompWidth(tree, com) == width && UITree_CompHeight(tree, com) == height &&
        UITree_CompLayoutResolved(tree, com) )
    {
        return true;
    }
    UITree_CompSetWidth(tree, com, width);
    UITree_CompSetHeight(tree, com, height);
    uitree_note_mutation(
        tree,
        idx,
        UITREE_IMPACT_LAYOUT_SELF | UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_ApplySize(
    struct UITree* tree,
    int component_id,
    int width,
    int height)
{
    int32_t const idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    return UITree_SetSizeAt(tree, idx, width, height);
}

bool
UITree_SetPositionModesAt(
    struct UITree* tree,
    int32_t idx,
    int x,
    int y,
    int x_mode,
    int y_mode)
{
    int com = uitree_component_at_mutable(tree, idx);
    if( com < 0 )
        return false;
    if( UITree_CompX(tree, com) == x && UITree_CompY(tree, com) == y && UITree_CompXMode(tree, com) == (int8_t)x_mode &&
        UITree_CompYMode(tree, com) == (int8_t)y_mode &&
        UITree_CompLayoutResolved(tree, com) )
    {
        return true;
    }
    UITree_CompSetX(tree, com, x);
    UITree_CompSetY(tree, com, y);
    if( UITree_CompXMode(tree, com)!=(int8_t)x_mode ) tree->canvas_candidates_valid=0;
    UITree_CompSetXMode(tree, com, (int8_t)x_mode);
    UITree_CompSetYMode(tree, com, (int8_t)y_mode);
    uitree_note_mutation(
        tree,
        idx,
        UITREE_IMPACT_LAYOUT_SELF | UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_ApplyPositionModes(
    struct UITree* tree,
    int component_id,
    int x,
    int y,
    int x_mode,
    int y_mode)
{
    int32_t const idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    return UITree_SetPositionModesAt(tree, idx, x, y, x_mode, y_mode);
}

bool
UITree_SetSizeModesAt(
    struct UITree* tree,
    int32_t idx,
    int width,
    int height,
    int width_mode,
    int height_mode)
{
    int com = uitree_component_at_mutable(tree, idx);
    if( com < 0 )
        return false;
    if( UITree_CompWidth(tree, com) == width && UITree_CompHeight(tree, com) == height &&
        UITree_CompWidthMode(tree, com) == (int8_t)width_mode &&
        UITree_CompHeightMode(tree, com) == (int8_t)height_mode &&
        UITree_CompLayoutResolved(tree, com) )
    {
        return true;
    }
    UITree_CompSetWidth(tree, com, width);
    UITree_CompSetHeight(tree, com, height);
    if( UITree_CompWidthMode(tree, com)!=(int8_t)width_mode || UITree_CompHeightMode(tree, com)!=(int8_t)height_mode )
        tree->canvas_candidates_valid=0;
    UITree_CompSetWidthMode(tree, com, (int8_t)width_mode);
    UITree_CompSetHeightMode(tree, com, (int8_t)height_mode);
    uitree_note_mutation(
        tree,
        idx,
        UITREE_IMPACT_LAYOUT_SELF | UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_ApplySizeModes(
    struct UITree* tree,
    int component_id,
    int width,
    int height,
    int width_mode,
    int height_mode)
{
    int32_t const idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    return UITree_SetSizeModesAt(tree, idx, width, height, width_mode, height_mode);
}

bool
UITree_ApplyGraphicTiled(
    struct UITree* tree,
    int component_id,
    int tiled)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 || UITree_CompType(tree, idx) != UIELEM_RS_GRAPHIC )
        return false;
    tiled = tiled ? 1 : 0;
    if( UITree_CompRsGraphic(tree, idx)->tiled == tiled )
    {
        return true;
    }
    UITree_CompRsGraphicMut(tree, idx)->tiled = tiled;
    UITree_MarkNodeDirty(tree, idx);
    return true;
}

bool
UITree_ApplyGraphicOutline(
    struct UITree* tree,
    int component_id,
    int outline)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 || UITree_CompType(tree, idx) != UIELEM_RS_GRAPHIC )
        return false;
    if( UITree_CompRsGraphic(tree, idx)->outline == outline )
    {
        return true;
    }
    UITree_CompRsGraphicMut(tree, idx)->outline = outline;
    UITree_MarkNodeDirty(tree, idx);
    return true;
}

bool
UITree_ApplyGraphicShadow(
    struct UITree* tree,
    int component_id,
    int shadow_colour)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 || UITree_CompType(tree, idx) != UIELEM_RS_GRAPHIC )
        return false;
    if( UITree_CompRsGraphic(tree, idx)->graphic_shadow == shadow_colour )
    {
        return true;
    }
    UITree_CompRsGraphicMut(tree, idx)->graphic_shadow = shadow_colour;
    UITree_MarkNodeDirty(tree, idx);
    return true;
}

bool
UITree_ApplyGraphic2DAngle(
    struct UITree* tree,
    int component_id,
    int angle_r2pi65536)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 || UITree_CompType(tree, idx) != UIELEM_RS_GRAPHIC )
        return false;
    /* Wrapped, not clamped: the world map's marker timer walks the angle up
     * past a full turn, and the rotate helper's tables want 0..65535. */
    angle_r2pi65536 &= 0xFFFF;
    {
        /* A rotation that never arrives and a rotation that arrives and is then
         * discarded downstream look the same on screen, so the setter is worth
         * a trace of its own. */
        static int debug = -1;
        if( debug < 0 )
            debug = ToriTelemetry_DebugEnv("TORIRS_ANGLE_DEBUG") != NULL;
        if( debug )
            TORIRS_LOG("set2dangle: com=0x%08x angle=%d\n", component_id, angle_r2pi65536);
    }
    if( UITree_CompRsGraphic(tree, idx)->sprite_angle_r2pi65536 == angle_r2pi65536 )
    {
        return true;
    }
    UITree_CompRsGraphicMut(tree, idx)->sprite_angle_r2pi65536 = angle_r2pi65536;
    UITree_MarkNodeDirty(tree, idx);
    return true;
}

bool
UITree_SetScrollSizeAt(
    struct UITree* tree,
    int32_t idx,
    int scroll_width,
    int scroll_height)
{
    int com = uitree_component_at_mutable(tree, idx);
    int changed;
    int box_width;
    int box_height;
    int max_x;
    int max_y;
    int clamped_x;
    int clamped_y;
    int position_changed;

    if( (com < 0) || UITree_CompType(tree, com) != UIELEM_RS_LAYER )
        return false;
    UITree_EnsureLayoutFor(tree, idx);
    UITree_LayoutGetBounds(tree, com, NULL, NULL, &box_width, &box_height);
    changed = UITree_CompRsLayer(tree, com)->scroll_width != scroll_width ||
              UITree_CompRsLayer(tree, com)->scroll_height != scroll_height;
    if( changed )
    {
        UITree_CompRsLayerMut(tree, com)->scroll_width = scroll_width;
        UITree_CompRsLayerMut(tree, com)->scroll_height = scroll_height;
        /* The scroll extent is what this layer's children lay out against
         * (layout_parent_box), so it is a layout input for them and for no
         * other node: their boxes are recomputed, not the tree's. */
        uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF | UITREE_IMPACT_GEOMETRY_STATE);
        UITree_LayoutInvalidateChildrenOf(tree, idx);
    }

    /* Extent changes can make the old canonical offset invalid. The layer box
     * was resolved before invalidation, so canonicalize without resolving the
     * whole tree or turning this lazy layout mutation into an eager one. */
    max_x = scroll_width - box_width;
    max_y = scroll_height - box_height;
    if( max_x < 0 )
        max_x = 0;
    if( max_y < 0 )
        max_y = 0;
    clamped_x = UITree_CompScrollX(tree, com);
    clamped_y = UITree_CompScrollY(tree, com);
    if( clamped_x < 0 )
        clamped_x = 0;
    if( clamped_x > max_x )
        clamped_x = max_x;
    if( clamped_y < 0 )
        clamped_y = 0;
    if( clamped_y > max_y )
        clamped_y = max_y;
    position_changed = UITree_CompScrollX(tree, com) != clamped_x || UITree_CompScrollY(tree, com) != clamped_y;
    if( position_changed )
    {
        UITree_CompSetScrollX(tree, com, clamped_x);
        UITree_CompSetScrollY(tree, com, clamped_y);
        uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF | UITREE_IMPACT_GEOMETRY_STATE);
    }
    return true;
}

bool
UITree_ApplyScrollSize(
    struct UITree* tree,
    int component_id,
    int scroll_width,
    int scroll_height)
{
    int32_t const idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    return UITree_SetScrollSizeAt(tree, idx, scroll_width, scroll_height);
}

bool
UITree_SetScrollPosAt(
    struct UITree* tree,
    int32_t idx,
    int scroll_x,
    int scroll_y)
{
    int com = uitree_component_at_mutable(tree, idx);
    if( com < 0 )
        return false;
    if( UITree_CompType(tree, com) == UIELEM_RS_LAYER )
    {
        int max_x;
        int max_y;

        UITree_EnsureLayoutFor(tree, idx);
        max_x = UITree_ScrollMaxX(tree, com);
        max_y = UITree_ScrollMaxY(tree, com);
        if( scroll_x < 0 )
            scroll_x = 0;
        if( scroll_x > max_x )
            scroll_x = max_x;
        if( scroll_y < 0 )
            scroll_y = 0;
        if( scroll_y > max_y )
            scroll_y = max_y;
    }
    if( UITree_CompScrollX(tree, com) == scroll_x && UITree_CompScrollY(tree, com) == scroll_y )
    {
        return true;
    }
    UITree_CompSetScrollX(tree, com, scroll_x);
    UITree_CompSetScrollY(tree, com, scroll_y);
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF | UITREE_IMPACT_GEOMETRY_STATE);
    return true;
}

bool
UITree_ApplyScrollPos(
    struct UITree* tree,
    int component_id,
    int scroll_x,
    int scroll_y)
{
    int32_t const idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    return UITree_SetScrollPosAt(tree, idx, scroll_x, scroll_y);
}

static bool
uitree_set_object(struct UITree* tree, int32_t idx, int obj_id, int obj_count,
                  int scene_id, int atlas_index, int num_mode)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 ) return false;
    /* Negative is "no obj" (CC_SETOBJECT(-1) / an empty inv_getobj); 0 is a
     * real obj (Dwarf remains) and is stored like any other. */
    if( obj_id < 0 )
    {
        obj_id = UITREE_NO_OBJ;
        obj_count = atlas_index = 0;
        scene_id = -1;
        num_mode = UITree_CompItemNumMode(tree, c);
    }
    if( UITree_CompItemId(tree, c) == obj_id && UITree_CompItemCount(tree, c) == obj_count && UITree_CompItemSceneId(tree, c) == scene_id &&
        UITree_CompItemAtlasIndex(tree, c) == atlas_index && UITree_CompItemNumMode(tree, c) == (uint8_t)num_mode )
        return true;
    UITree_CompSetItemId(tree, c, obj_id);
    UITree_CompSetItemCount(tree, c, obj_count); /* -1 is the native icon-only count sentinel. */
    UITree_CompSetItemSceneId(tree, c, scene_id);
    UITree_CompSetItemAtlasIndex(tree, c, atlas_index);
    UITree_CompSetItemNumMode(tree, c, (uint8_t)num_mode);
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

/* The game (or the client for it) writes a cell's obj: a plugin's native obj
 * edit was about the value this replaces and goes, RuneLite's order -- the
 * script's setItemId wins until the plugin writes again. */
bool
UITree_SetObjectAt(struct UITree* tree, int32_t idx, int obj_id, int obj_count,
                   int scene_id, int atlas_index, int num_mode)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 ) return false;
    for( struct UITreeWidgetGeometry* e = UITree_CompWidgetGeometry(tree, c); e; e = e->next )
    {
        e->obj_serial = 0;
        e->obj_native_saved = false;
    }
    return uitree_set_object(tree, idx, obj_id, obj_count, scene_id, atlas_index, num_mode);
}

bool
UITree_ApplyObject(struct UITree* tree, int component_id, int obj_id, int obj_count,
                   int scene_id, int atlas_index, int num_mode)
{
    return UITree_SetObjectAt(tree, UITree_ResolveComponentTarget(tree, component_id, -1),
                              obj_id, obj_count, scene_id, atlas_index, num_mode);
}

bool
UITree_SwapObjectStateAt(struct UITree* tree, int32_t a, int32_t b)
{
    int first = uitree_component_at_mutable(tree, a);
    int second = uitree_component_at_mutable(tree, b);
    if( (first < 0) || (second < 0) ) return false;
    int id = UITree_CompItemId(tree, first), count = UITree_CompItemCount(tree, first);
    int scene = UITree_CompItemSceneId(tree, first), atlas = UITree_CompItemAtlasIndex(tree, first);
    (void)UITree_SetObjectAt(tree, a, UITree_CompItemId(tree, second), UITree_CompItemCount(tree, second),
                            UITree_CompItemSceneId(tree, second), UITree_CompItemAtlasIndex(tree, second), UITree_CompItemNumMode(tree, first));
    (void)UITree_SetObjectAt(tree, b, id, count, scene, atlas, UITree_CompItemNumMode(tree, second));
    return true;
}

bool
UITree_ApplyModel(
    struct UITree* tree,
    int component_id,
    int model_id)
{
    int32_t const idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    return UITree_SetModelAt(tree, idx, model_id);
}

bool
UITree_ApplyModelTransparent(
    struct UITree* tree,
    int component_id,
    int transparent)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 )
        return false;
    transparent = transparent ? 1 : 0;
    if( UITree_CompModelTransparent(tree, idx) == (uint8_t)transparent )
    {
        return true;
    }
    UITree_CompSetModelTransparent(tree, idx, (uint8_t)transparent);
    UITree_MarkNodeDirty(tree, idx);
    return true;
}

bool
UITree_ApplyModelOffset(
    struct UITree* tree,
    int component_id,
    int x_offset,
    int y_offset)
{
    int32_t const idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    int c = uitree_component_at_mutable(tree, idx);
    if( (c < 0) || UITree_CompType(tree, c) != UIELEM_RS_MODEL )
        return false;
    return UITree_SetModelPoseAt(
        tree,
        idx,
        x_offset,
        y_offset,
        UITree_CompRsModel(tree, c)->xan,
        UITree_CompRsModel(tree, c)->yan,
        UITree_CompRsModel(tree, c)->zan,
        0);
}

bool
UITree_ApplyModelAngle(
    struct UITree* tree,
    int component_id,
    int xan,
    int yan,
    int zoom)
{
    int32_t const idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    int c = uitree_component_at_mutable(tree, idx);
    if( (c < 0) || UITree_CompType(tree, c) != UIELEM_RS_MODEL )
        return false;
    return UITree_SetModelPoseAt(
        tree,
        idx,
        UITree_CompRsModel(tree, c)->x_offset,
        UITree_CompRsModel(tree, c)->y_offset,
        xan,
        yan,
        UITree_CompRsModel(tree, c)->zan,
        zoom);
}

bool
UITree_ApplyModelRotateSpeed(
    struct UITree* tree,
    int component_id,
    int x_speed,
    int y_speed)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 || UITree_CompType(tree, idx) != UIELEM_RS_MODEL )
        return false;
    if( UITree_CompRsModel(tree, idx)->rotate_x_speed == x_speed &&
        UITree_CompRsModel(tree, idx)->rotate_y_speed == y_speed )
    {
        return true;
    }
    UITree_CompRsModelMut(tree, idx)->rotate_x_speed = x_speed;
    UITree_CompRsModelMut(tree, idx)->rotate_y_speed = y_speed;
    UITree_MarkNodeDirty(tree, idx);
    return true;
}

bool
UITree_SetModelAnimationAt(struct UITree* tree, int32_t idx, int sequence,
                           int frame, int cycle, int hold)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( (c < 0) || UITree_CompType(tree, c) != UIELEM_RS_MODEL ) return false;
    hold = hold != 0;
    if( UITree_CompRsModel(tree, c)->anim_seq_id == sequence && UITree_CompRsModel(tree, c)->anim_frame == frame &&
        UITree_CompRsModel(tree, c)->anim_frame_cycle == cycle && UITree_CompRsModel(tree, c)->anim_hold == hold )
        return true;
    bool visual = UITree_CompRsModel(tree, c)->anim_seq_id != sequence || UITree_CompRsModel(tree, c)->anim_frame != frame;
    UITree_CompRsModelMut(tree, c)->anim_seq_id = sequence;
    UITree_CompRsModelMut(tree, c)->anim_frame = frame;
    UITree_CompRsModelMut(tree, c)->anim_frame_cycle = cycle;
    UITree_CompRsModelMut(tree, c)->anim_hold = (uint8_t)hold;
    uitree_note_mutation(tree, idx, visual ? UITREE_IMPACT_EMIT_SELF : 0);
    return true;
}

bool
UITree_SetModelAnimationCursorAt(struct UITree* tree, int32_t idx, int frame, int cycle)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( (c < 0) || UITree_CompType(tree, c) != UIELEM_RS_MODEL ) return false;
    return UITree_SetModelAnimationAt(tree, idx, UITree_CompRsModel(tree, c)->anim_seq_id, frame, cycle,
                                      UITree_CompRsModel(tree, c)->anim_hold);
}

bool
UITree_ApplyModelAnim(struct UITree* tree, int component_id, int anim_seq_id)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 || UITree_CompType(tree, idx) != UIELEM_RS_MODEL ) return false;
    if( UITree_CompRsModel(tree, idx)->anim_seq_id == anim_seq_id ) return true;
    return UITree_SetModelAnimationAt(tree, idx, anim_seq_id, 0, 0, UITree_CompRsModel(tree, idx)->anim_hold);
}

bool
UITree_SetButtonTypeAt(struct UITree* tree, int32_t idx, int button_type)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 ) return false;
    if( UITree_CompButtonType(tree, c) == button_type ) return true;
    UITree_CompSetButtonType(tree, c, button_type);
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF | UITREE_IMPACT_REACHABILITY);
    return true;
}

bool
UITree_SetNativeIntAt(struct UITree* tree, int32_t idx, enum UITreeNativeIntField field, int value)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 ) return false;
    uint32_t impacts = UITREE_IMPACT_EMIT_SELF;
#define SET_NATIVE(Name, val) do { \
    if( UITree_Comp##Name(tree, c) == (val) ) return true; \
    UITree_CompSet##Name(tree, c, (val)); \
} while( 0 )
#define SET_NATIVE_ARM(Arm, member, val) do { \
    if( UITree_Comp##Arm(tree, c)->member == (val) ) return true; \
    UITree_Comp##Arm##Mut(tree, c)->member = (val); \
} while( 0 )
    switch( field )
    {
    case UITREE_NATIVE_IF3: SET_NATIVE(If3, (uint8_t)(value != 0)); impacts |= UITREE_IMPACT_REACHABILITY; break;
    case UITREE_NATIVE_HFLIP:
        if( UITree_CompType(tree, c) != UIELEM_RS_GRAPHIC ) return false;
        SET_NATIVE_ARM(RsGraphic, flip_h, (uint8_t)(value != 0)); break;
    case UITREE_NATIVE_VFLIP:
        if( UITree_CompType(tree, c) != UIELEM_RS_GRAPHIC ) return false;
        SET_NATIVE_ARM(RsGraphic, flip_v, (uint8_t)(value != 0)); break;
    case UITREE_NATIVE_LINE_WIDTH:
        if( UITree_CompType(tree, c) == UIELEM_RS_LINE ) { SET_NATIVE_ARM(RsLine, line_width, value); }
        else if( UITree_CompType(tree, c) == UIELEM_RS_ARC ) { SET_NATIVE_ARM(RsArc, line_width, value > 0 ? value : 1); }
        else return false;
        break;
    case UITREE_NATIVE_LINE_DIRECTION:
        if( UITree_CompType(tree, c) != UIELEM_RS_LINE ) return false;
        SET_NATIVE_ARM(RsLine, horizontal, value != 0); break;
    case UITREE_NATIVE_NO_CLICK_THROUGH:
        SET_NATIVE(NoClickThrough, (uint8_t)(value != 0)); impacts |= UITREE_IMPACT_REACHABILITY; break;
    case UITREE_NATIVE_DRAG_DEAD_ZONE: SET_NATIVE(DragDeadZone, (uint8_t)value); break;
    case UITREE_NATIVE_DRAG_DEAD_TIME: SET_NATIVE(DragDeadTime, (uint8_t)value); break;
    case UITREE_NATIVE_DRAG_BEHAVIOR: SET_NATIVE(DragBehavior, value); break;
    case UITREE_NATIVE_MODEL_ORTHOG:
        if( UITree_CompType(tree, c) != UIELEM_RS_MODEL ) return false;
        SET_NATIVE_ARM(RsModel, orthog, (uint8_t)(value != 0)); break;
    case UITREE_NATIVE_TRANS_BOTTOM: SET_NATIVE(TransBot, value); break;
    case UITREE_NATIVE_INPUT_WRAP_WIDTH:
        if( UITree_CompType(tree, c) != UIELEM_RS_TEXT ) return false;
        SET_NATIVE_ARM(RsText, input_wrap_width, value); break;
    case UITREE_NATIVE_FILL:
        if( UITree_CompType(tree, c) == UIELEM_RS_RECT ) { SET_NATIVE_ARM(RsRect, filled, value != 0); }
        else if( UITree_CompType(tree, c) == UIELEM_RS_ARC ) { SET_NATIVE_ARM(RsArc, filled, value != 0); }
        else return false;
        break;
    case UITREE_NATIVE_GRAPHIC_ACTIVE:
        if( UITree_CompType(tree, c) != UIELEM_RS_GRAPHIC ) return false;
        SET_NATIVE_ARM(RsGraphic, scene_id_active, value); break;
    default: return false;
    }
#undef SET_NATIVE_ARM
#undef SET_NATIVE
    uitree_note_mutation(tree, idx, impacts);
    return true;
}

bool
UITree_SetDragAreaAt(struct UITree* tree, int32_t idx, int enabled, int uid, int child)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 ) return false;
    enabled = enabled != 0;
    if( UITree_CompDraggable(tree, c) == enabled && UITree_CompDragRenderAreaUid(tree, c) == uid &&
        UITree_CompDragRenderAreaChildIndex(tree, c) == child ) return true;
    UITree_CompSetDraggable(tree, c, (uint8_t)enabled);
    UITree_CompSetDragRenderAreaUid(tree, c, uid);
    UITree_CompSetDragRenderAreaChildIndex(tree, c, child);
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF | UITREE_IMPACT_REACHABILITY);
    return true;
}

bool
UITree_SetInputCaretAt(struct UITree* tree, int32_t idx, int caret)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( (c < 0) || !UITree_IsInputNode(tree, c) ) return false;
    int length = UITree_CompRsText(tree, c)->text ? (int)strlen(UITree_CompRsText(tree, c)->text) : 0;
    if( caret < 0 ) caret = 0;
    if( caret > length ) caret = length;
    if( UITree_CompRsText(tree, c)->caret == caret ) return true;
    UITree_CompRsTextMut(tree, c)->caret = caret;
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
    return true;
}

bool
UITree_SetInventorySourceAt(struct UITree* tree, int32_t idx, int source_id)
{
    int c = uitree_component_at_mutable(tree, idx);
    if( c < 0 ) return false;
    int* value = NULL;
    if( UITree_CompType(tree, c) == UIELEM_BUILTIN_SIDEBAR ) value = &UITree_CompSidebarMut(tree, c)->inv_source_id;
    else if( UITree_CompType(tree, c) == UIELEM_RS_INV ) value = &UITree_CompRsInvMut(tree, c)->inv_source_id;
    else if( UITree_CompType(tree, c) == UIELEM_RS_INV_TEXT ) value = &UITree_CompRsInvTextMut(tree, c)->inv_source_id;
    if( !value ) return false;
    if( *value == source_id ) return true;
    *value = source_id;
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF | UITREE_IMPACT_REACHABILITY);
    return true;
}

bool
UITree_ApplyTextFont(
    struct UITree* tree,
    int component_id,
    int font_id)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 || UITree_CompType(tree, idx) != UIELEM_RS_TEXT )
        return false;
    if( UITree_CompRsText(tree, idx)->font_id == font_id )
    {
        return true;
    }
    UITree_CompRsTextMut(tree, idx)->font_id = font_id;
    UITree_MarkNodeDirty(tree, idx);
    return true;
}

bool
UITree_SetTextAlignAt(
    struct UITree* tree,
    int32_t idx,
    int h_align,
    int v_align,
    int line_height)
{
    assert(tree);
    if( idx < 0 ||
        (uint32_t)idx >= tree->component_count ||
        UITree_CompFreed(tree, idx) ||
        UITree_CompType(tree, idx) != UIELEM_RS_TEXT )
        return false;
    if( UITree_CompRsText(tree, idx)->center == h_align &&
        UITree_CompRsText(tree, idx)->y_align == v_align &&
        UITree_CompRsText(tree, idx)->line_height == line_height )
    {
        return true;
    }
    UITree_CompRsTextMut(tree, idx)->center = h_align;
    UITree_CompRsTextMut(tree, idx)->y_align = v_align;
    UITree_CompRsTextMut(tree, idx)->line_height = line_height;
    UITree_MarkNodeDirty(tree, idx);
    return true;
}

bool UITree_ApplyTextAlign(struct UITree* tree, int id, int h, int v, int height)
{ return UITree_SetTextAlignAt(tree,UITree_ResolveComponentTarget(tree,id,-1),h,v,height); }

bool
UITree_ApplyTextShadow(
    struct UITree* tree,
    int component_id,
    int shadowed)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 || UITree_CompType(tree, idx) != UIELEM_RS_TEXT )
        return false;
    shadowed = shadowed ? 1 : 0;
    if( UITree_CompRsText(tree, idx)->shadowed == shadowed )
    {
        return true;
    }
    UITree_CompRsTextMut(tree, idx)->shadowed = shadowed;
    UITree_MarkNodeDirty(tree, idx);
    return true;
}

bool
UITree_ApplyTargetPriority(
    struct UITree* tree,
    int component_id,
    int priority)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    int stored;
    if( idx < 0 )
        return false;
    /* Reference: -1 resets to 4; 1..32 stores value-1. Other values are ignored. */
    if( priority == -1 )
        stored = 4;
    else if( priority >= 1 && priority <= 32 )
        stored = priority - 1;
    else
        return false;
    UITree_CompSetTargetPriority(tree, idx, stored);
    return true;
}

bool
UITree_ApplyForceLeftClick(
    struct UITree* tree,
    int component_id,
    int enabled)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 )
        return false;
    enabled = enabled ? 1 : 0;
    if( UITree_CompForceLeftClick(tree, idx) == (uint8_t)enabled )
    {
        return true;
    }
    UITree_CompSetForceLeftClick(tree, idx, (uint8_t)enabled);
    UITree_MarkNodeDirty(tree, idx);
    return true;
}

bool
UITree_ClearOpSubmenu(
    struct UITree* tree,
    int component_id,
    int op_index)
{
    int32_t idx;
    if( op_index < 1 || op_index > UITREE_SUBMENU_OP_SLOTS )
        return false;
    idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 )
        return false;
    UITree_MenuSubmenuClear(tree, idx, op_index);
    UITree_MarkNodeDirty(tree, idx);
    return true;
}

bool
UITree_ApplyRuntimeHook(
    struct UITree* tree,
    int component_id,
    struct UITreeRuntimeScriptHook* slot,
    int script_id,
    int const* argv,
    int argc,
    uint64_t str_mask,
    char const* const* strs,
    int str_argc)
{
    assert(tree);
    int32_t idx = UITree_FindByComponentId(tree, component_id);
    if( idx < 0 ) return false;
    assert(slot);
    struct UITreeRuntimeHooks* hooks = UITree_CompRuntimeHooks(tree, idx);
    if( !hooks ) return false;
    uintptr_t offset = (uintptr_t)slot - (uintptr_t)hooks;
    if( offset >= sizeof(*hooks) || offset % sizeof(*slot) != 0 ||
        UITree_HooksSlotAt(hooks, (int)(offset / sizeof(*slot))) != slot )
        return false;

    /*
     * A re-registration that names the binding already here has nothing to do.
     * Scripts re-arm `if_seton*` wholesale every time they rebuild an interface
     * — the inventory's per-slot hooks come back identical on every
     * inv_transmit — and setting the same thing again means freeing both tails,
     * mallocing them back at the same sizes, strdup'ing every string, then
     * resolving the component id and rewriting five set memberships to their
     * current values. `UITree_HookEquals` answers "would that change anything"
     * against post-clamp values, so a true here means byte-identical, and the
     * sets are a pure function of the slot, so they cannot have drifted while it
     * held still.
     */
    if( UITree_HookEquals(slot, script_id, argv, argc, str_mask, strs, str_argc) )
    {
        return true;
    }

    /* Clamping and the tail allocations both belong to the slot type — see
     * ui/uitree_hook.h for why they are no longer inline arrays. */
    UITree_HookSetIn(&tree->hook_argv_pool, slot, script_id, argv, argc, str_mask, strs, str_argc);
    /* The hook sets are a function of seven slots (uitree_sync_hook_sets);
     * any other slot -- the drag pair the bank arms on every cell, the clicks,
     * the ops -- cannot move a membership, so the five set updates are not
     * redone for it. */
    if( slot == &hooks->on_timer || slot == &hooks->on_key || slot == &hooks->on_key_down ||
        slot == &hooks->on_key_up || slot == &hooks->on_scroll_wheel ||
        slot == &hooks->on_resize || slot == &hooks->on_sub_change )
        uitree_sync_hook_sets(tree, idx);
    uitree_note_mutation(tree, idx, UITREE_IMPACT_REACHABILITY);
    return true;
}

/* CC/IF_SETOPBASE and CC/IF_SETTARGETVERB: `len` bytes of `text`. Texts
 * that differ only past UITREE_STRING_CAP land on the same stored string, so
 * they compare equal here too (UITree_StringEqualsBytes truncates alike). */
static bool
uitree_apply_menu_text(
    struct UITree* tree,
    int component_id,
    size_t field_offset,
    char const* text,
    size_t len)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    struct UITreeMenuOptions opts;
    if( idx < 0 )
        return false;
    UITree_MenuOptionsGet(tree, idx, &opts);
    if( UITree_StringEqualsBytes(
            (struct UITree_String const*)((char const*)&opts + field_offset), text, len) )
    {
        return true;
    }
    UITree_StringSet((struct UITree_String*)((char*)&opts + field_offset), text, len);
    UITree_MenuOptionsSet(tree, idx, &opts);
    UITree_MarkNodeDirty(tree, idx);
    return true;
}

bool
UITree_ApplyOpBaseLen(
    struct UITree* tree,
    int component_id,
    char const* text,
    size_t len)
{
    return uitree_apply_menu_text(
        tree, component_id, offsetof(struct UITreeMenuOptions, option), text, len);
}

bool
UITree_ApplyOpBase(
    struct UITree* tree,
    int component_id,
    char const* text)
{
    return UITree_ApplyOpBaseLen(tree, component_id, text, text ? strlen(text) : 0);
}

bool
UITree_ApplyTargetVerbLen(
    struct UITree* tree,
    int component_id,
    char const* text,
    size_t len)
{
    return uitree_apply_menu_text(
        tree, component_id, offsetof(struct UITreeMenuOptions, target_verb), text, len);
}

bool
UITree_ApplyTargetVerb(
    struct UITree* tree,
    int component_id,
    char const* text)
{
    return UITree_ApplyTargetVerbLen(tree, component_id, text, text ? strlen(text) : 0);
}

/* Op-key bindings have no visual effect, so unlike the op/text mutators these
 * deliberately do not mark the node dirty. */
/* The node an op-key apply addresses, and its bindings to edit (the whole
 * run decoded); -1 when the op or the node is not there. */
static int32_t
uitree_opkey_edit(
    struct UITree* tree,
    int component_id,
    int op_index,
    struct UITreeOpKeys* keys)
{
    int32_t idx;

    if( op_index < 1 || op_index > UITREE_OPKEY_SLOTS )
        return -1;
    idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 )
        return -1;
    UITree_OpKeysGet(tree, idx, keys);
    return idx;
}

/* Write the edited bindings back, and keep the node's membership of the
 * op-key set (nodes with a BOUND slot) in step. */
static void
uitree_opkey_commit(
    struct UITree* tree,
    int32_t idx,
    struct UITreeOpKeys* keys)
{
    keys->has_bindings = 0;
    for( int i = 0; i < UITREE_OPKEY_SLOTS; i++ )
        if( keys->slots[i].bound )
            keys->has_bindings = 1;
    UITree_OpKeysSet(tree, idx, keys);
    if( keys->has_bindings )
        UITreeNodeSet_Add(&tree->opkeys, idx);
    else
        UITreeNodeSet_Remove(&tree->opkeys, idx);
}

bool
UITree_ApplyOpKey(
    struct UITree* tree,
    int component_id,
    int op_index,
    int const* key_mods,
    int const* key_codes,
    int pair_count)
{
    struct UITreeOpKeys keys;
    int32_t const idx = uitree_opkey_edit(tree, component_id, op_index, &keys);
    struct UITreeOpKeyBinding* slot;

    if( idx < 0 )
        return false;
    slot = &keys.slots[op_index - 1];

    if( pair_count > UITREE_OPKEY_PAIR_MAX )
        pair_count = UITREE_OPKEY_PAIR_MAX;

    /* A negative first key code clears the slot rather than binding (the
     * deob's CC form stops reading pairs at the first negative code). */
    /* null-sentinel: no keys clears the slot */
    if( pair_count <= 0 || !key_mods || !key_codes || key_codes[0] < 0 )
    {
        memset(slot, 0, sizeof(*slot));
        uitree_opkey_commit(tree, idx, &keys);
        return true;
    }

    memset(slot, 0, sizeof(*slot));
    slot->bound = 1;
    slot->pair_count = (uint8_t)pair_count;
    for( int i = 0; i < pair_count; i++ )
    {
        slot->key_mods[i] = key_mods[i];
        slot->key_codes[i] = key_codes[i];
    }
    uitree_opkey_commit(tree, idx, &keys);
    return true;
}

bool
UITree_ApplyOpKeyRate(
    struct UITree* tree,
    int component_id,
    int op_index,
    int rate,
    int enabled)
{
    struct UITreeOpKeys keys;
    int32_t const idx = uitree_opkey_edit(tree, component_id, op_index, &keys);
    if( idx < 0 )
        return false;
    keys.slots[op_index - 1].rate = rate;
    keys.slots[op_index - 1].rate_enabled = enabled ? 1 : 0;
    uitree_opkey_commit(tree, idx, &keys);
    return true;
}

bool
UITree_ApplyOpKeyIgnoreHeld(
    struct UITree* tree,
    int component_id,
    int op_index)
{
    struct UITreeOpKeys keys;
    int32_t const idx = uitree_opkey_edit(tree, component_id, op_index, &keys);
    if( idx < 0 )
        return false;
    keys.slots[op_index - 1].ignore_held = 1;
    uitree_opkey_commit(tree, idx, &keys);
    return true;
}

int
UITree_GetLayoutWidth(
    struct UITree const* tree,
    int component_id)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 )
        return 0;
    UITree_EnsureLayoutFor(tree, idx);
    int w = 0;
    UITree_LayoutGetBounds(tree, idx, NULL, NULL, &w, NULL);
    return w > 0 ? w : 0;
}

int
UITree_GetLayoutHeight(
    struct UITree const* tree,
    int component_id)
{
    int32_t idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 )
        return 0;
    UITree_EnsureLayoutFor(tree, idx);
    int h = 0;
    UITree_LayoutGetBounds(tree, idx, NULL, NULL, NULL, &h);
    return h > 0 ? h : 0;
}

int
UITree_GetRelativeX(
    struct UITree const* tree,
    int component_id)
{
    int32_t idx;
    int32_t parent_idx;
    int node;

    assert(tree);
    idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 )
        return 0;
    UITree_EnsureLayoutFor(tree, idx);
    node = idx;
    if( !UITree_CompLayoutResolved(tree, node) )
        return UITree_CompX(tree, node);
    parent_idx = UITree_CompParent(tree, node);
    if( parent_idx < 0 || (uint32_t)parent_idx >= tree->component_count )
        return UITree_CompAbsX(tree, node);
    return UITree_CompAbsX(tree, node) - UITree_CompAbsX(tree, parent_idx);
}

int
UITree_GetRelativeY(
    struct UITree const* tree,
    int component_id)
{
    int32_t idx;
    int32_t parent_idx;
    int node;

    assert(tree);
    idx = UITree_ResolveComponentTarget(tree, component_id, -1);
    if( idx < 0 )
        return 0;
    UITree_EnsureLayoutFor(tree, idx);
    node = idx;
    if( !UITree_CompLayoutResolved(tree, node) )
        return UITree_CompY(tree, node);
    parent_idx = UITree_CompParent(tree, node);
    if( parent_idx < 0 || (uint32_t)parent_idx >= tree->component_count )
        return UITree_CompAbsY(tree, node);
    return UITree_CompAbsY(tree, node) - UITree_CompAbsY(tree, parent_idx);
}

bool
UITree_ComponentVisibleById(
    struct UITree const* tree,
    int component,
    int hovered_component_id)
{
    assert(component >= 0);
    if( UITree_CompNativeHide(tree, component) || UITree_CompMountHidden(tree, component) ) return false;
    if( !(UITree_CompHide(tree, component) || UITree_CompMountHidden(tree, component)) )
        return true;
    /* IF1 uses hide for hover-gated tooltip layers. IF3/CS2 explicit hiding
     * is not a tooltip mechanism and must not be undone by last frame's hover. */
    if( UITree_CompIf3(tree, component) ) return false;
    if( UITree_CompComponentId(tree, component) < 0 )
        return true;
    return hovered_component_id == UITree_CompComponentId(tree, component);
}

bool
UITree_ComponentHoveredByIds(
    int component_id,
    struct UITreeHoverIds const* hover_ids)
{
    assert(hover_ids);
    return hover_ids->main_com_id == component_id || hover_ids->side_com_id == component_id ||
           hover_ids->chat_com_id == component_id;
}

bool
UITree_ComponentVisibleByHoverIds(
    struct UITree const* tree,
    int component,
    struct UITreeHoverIds const* hover_ids)
{
    assert(component >= 0);
    assert(hover_ids);
    return UITree_ComponentVisibleById(tree, component, hover_ids->main_com_id) ||
           UITree_ComponentVisibleById(tree, component, hover_ids->side_com_id) ||
           UITree_ComponentVisibleById(tree, component, hover_ids->chat_com_id);
}

bool
UITree_ComponentIsClickable(struct UITree const* tree, int component)
{
    assert(component >= 0);
    return UITree_CompButtonType(tree, component) != 0 || UITree_CompClientCode(tree, component) > 0;
}

bool
UITree_ComponentHasMenuOptions(
    struct UITree const* tree,
    int component)
{
    struct UITreeMenuView view;
    assert(component >= 0);
    if( !UITree_CompMenuOptions(tree, component) )
        return false;
    UITree_MenuOptionsView(tree, component, &view);
    for( int i = 0; i < UITREE_MENU_OPTION_SLOTS; i++ )
    {
        if( view.ops[i].len != 0 )
            return true;
    }
    return false;
}

int
UITree_InterfaceParentFind(
    struct UITree const* tree,
    int container_uid)
{
    int i;
    assert(tree);
    for( i = 0; i < tree->interface_parent_count; i++ )
    {
        if( tree->interface_parents[i].container_uid == container_uid )
            return i;
    }
    return -1;
}

int
UITree_InterfaceParentSet(
    struct UITree* tree,
    int container_uid,
    int group_id,
    int type)
{
    int idx;
    assert(tree);
    assert(container_uid >= 0);
    assert(group_id > 0);

    idx = UITree_InterfaceParentFind(tree, container_uid);
    int const previous = idx >= 0 ? tree->interface_parents[idx].group_id : -1;
    if( idx < 0 )
    {
        assert(tree->interface_parent_count < UITREE_INTERFACE_PARENT_MAX);
        idx = tree->interface_parent_count++;
    }
    tree->interface_parents[idx].container_uid = container_uid;
    tree->interface_parents[idx].group_id = group_id;
    tree->interface_parents[idx].type = type;
    /* A restatement of the same mount (a type change) is no news. */
    if( tree->mount_listener && previous != group_id )
    {
        if( previous > 0 )
            tree->mount_listener(tree->mount_listener_user, previous, 0);
        tree->mount_listener(tree->mount_listener_user, group_id, 1);
    }
    return idx;
}

void
UITree_SetMountListener(
    struct UITree* tree,
    void (*listener)(void* user, int group_id, int open),
    void* user)
{
    assert(tree);
    tree->mount_listener = listener;
    tree->mount_listener_user = listener ? user : NULL;
}

void
UITree_MountNotifyRoot(
    struct UITree* tree,
    int group_id)
{
    assert(tree);
    assert(group_id > 0);
    if( tree->mount_root_group == group_id )
        return;
    int const previous = tree->mount_root_group;
    tree->mount_root_group = group_id;
    if( !tree->mount_listener )
        return;
    if( previous > 0 )
        tree->mount_listener(tree->mount_listener_user, previous, 0);
    tree->mount_listener(tree->mount_listener_user, group_id, 1);
}

void
UITree_InterfaceParentClear(
    struct UITree* tree,
    int container_uid)
{
    int idx;
    int last;
    assert(tree);
    idx = UITree_InterfaceParentFind(tree, container_uid);
    if( idx < 0 )
        return;
    int const group_id = tree->interface_parents[idx].group_id;
    last = tree->interface_parent_count - 1;
    if( idx != last )
        tree->interface_parents[idx] = tree->interface_parents[last];
    tree->interface_parent_count--;
    if( tree->mount_listener && group_id > 0 )
        tree->mount_listener(tree->mount_listener_user, group_id, 0);
}

int
UITree_InterfaceParentIsMountedGroup(
    struct UITree const* tree,
    int group_id)
{
    int i;
    assert(tree);
    for( i = 0; i < tree->interface_parent_count; i++ )
    {
        if( tree->interface_parents[i].group_id == group_id )
            return 1;
    }
    return 0;
}

static int
uitree_group_in_list(
    int const* groups,
    int count,
    int group_id)
{
    int slot;
    for( slot = 0; slot < count; slot++ )
    {
        if( groups[slot] == group_id )
            return 1;
    }
    return 0;
}

/*
 * An unloaded group takes the sub-interfaces mounted INSIDE it with it.
 *
 * uitree_reclaim_subtree has already freed those packs' nodes -- they hang off
 * a container that belonged to `group_id` -- but their mount records live in
 * `interface_parents`, keyed by a container uid that has just stopped
 * existing. A record left behind still answers
 * UITree_InterfaceParentIsMountedGroup, so uitree_builder_hide_unmounted_spillover
 * reads the group as part of the live tree and never hides the copy the CS2
 * runtime bakes the next time a script addresses it. That copy is a tree root,
 * so it draws at the canvas origin: the account-summary side panel (712,
 * mounted under side_journal's tab_container) sat on top of the character
 * creator for the rest of the session, because the login burst mounted the
 * journal tab and the tutorial's tab table closed it again a tick later.
 *
 * The cascade is ToriRSServer_IfStateCloseSub's, which is the reference
 * client's: closing a group drops the mounts addressed into it, then the
 * mounts addressed into those, to a fixed point.
 */
static void
uitree_drop_mounts_inside_group(
    struct UITree* tree,
    int group_id)
{
    int closed[UITREE_INTERFACE_PARENT_MAX];
    int closed_count = 0;
    int changed;

    assert(tree);
    closed[closed_count++] = group_id;
    do
    {
        int record;
        changed = 0;
        for( record = 0; record < tree->interface_parent_count; )
        {
            int host_group = (tree->interface_parents[record].container_uid >> 16) & 0xffff;
            int last;
            if( !uitree_group_in_list(closed, closed_count, host_group) )
            {
                record++;
                continue;
            }
            if( closed_count < UITREE_INTERFACE_PARENT_MAX &&
                !uitree_group_in_list(
                    closed, closed_count, tree->interface_parents[record].group_id) )
                closed[closed_count++] = tree->interface_parents[record].group_id;
            last = tree->interface_parent_count - 1;
            if( record != last )
                tree->interface_parents[record] = tree->interface_parents[last];
            tree->interface_parent_count--;
            changed = 1;
        }
    } while( changed );

    /* Every group this close took down is unloaded with it. */
    tree->group_close_serial++;
    for( int i = 0; i < closed_count; i++ )
    {
        struct UITreeGroupBucket* b = uitree_group_bucket(tree, closed[i], 1);
        assert(b);
        b->close_serial = tree->group_close_serial;
    }
}

void
UITree_ReclaimInterfaceGroup(
    struct UITree* tree,
    int group_id)
{
    struct UITreeNodeSet const* gset;
    enum
    {
        UITREE_RECLAIM_ROOTS_STACK = 256
    };
    int32_t stack_roots[UITREE_RECLAIM_ROOTS_STACK];
    int32_t* roots;
    int32_t* heap_roots = NULL;
    int root_n = 0;
    int gi;
    int i;

    assert(tree);
    if( group_id < 0 )
        return;

    /* Before the node walk, and whether or not there is anything left to walk:
     * a group whose nodes are already gone can still be naming mounts, and
     * those records are exactly as stale as the ones a full reclaim leaves.
     * Group 0 is not an interface — `container_uid >> 16` is 0 for the
     * builder's own nodes, and sweeping on it would take the whole table. */
    if( group_id > 0 )
        uitree_drop_mounts_inside_group(tree, group_id);

    gset = UITree_GroupNodes(tree, group_id);
    if( !gset || gset->count <= 0 )
        return;

    if( gset->count > UITREE_RECLAIM_ROOTS_STACK )
    {
        heap_roots = (int32_t*)ToriMem_Alloc(ToriMem_Ui(), (size_t)gset->count * sizeof(int32_t));
        assert(heap_roots);
        roots = heap_roots;
    }
    else
    {
        roots = stack_roots;
    }

    /* Snapshot roots first: reclaim mutates the group node set. Same selection
     * as the hide-on-close loop — pack-internal nodes ride with their root. */
    for( gi = 0; gi < gset->count; gi++ )
    {
        int32_t idx = gset->slots[gi];
        int c;
        assert(idx >= 0);
        assert((uint32_t)idx < tree->component_count);
        c = idx;
        if( UITree_CompFreed(tree, c) || UITree_CompComponentId(tree, c) < 0 )
            continue;
        if( ((UITree_CompComponentId(tree, c) >> 16) & 0xffff) != group_id )
            continue;
        if( UITree_CompParent(tree, c) >= 0 &&
            ((UITree_CompComponentId(tree, UITree_CompParent(tree, c)) >> 16) & 0xffff) == group_id )
            continue;
        roots[root_n++] = idx;
    }

    for( i = 0; i < root_n; i++ )
    {
        int32_t idx = roots[i];
        if( UITree_CompFreed(tree, idx) )
            continue;
        if( UITree_CompParent(tree, idx) >= 0 )
            UITree_UnlinkChild(tree, UITree_CompParent(tree, idx), idx);
        else
            UITree_UnlinkFromRootList(tree, idx);
        uitree_reclaim_subtree(tree, idx);
    }

    ToriMem_Free(ToriMem_Ui(), heap_roots);
    tree->canvas_candidates_valid = 0;
    tree->generation++;
    UITree_Trim(tree);
}

void
UITree_SetComponentDragActive(
    struct UITree* tree,
    int32_t idx,
    int active)
{
    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);

    uint8_t const want = active ? 1 : 0;
    if( UITree_CompDragActive(tree, idx) == want )
        return;
    UITree_CompSetDragActive(tree, idx, want);
    if( want )
        tree->drag_active_nodes++;
    else
    {
        assert(tree->drag_active_nodes > 0);
        tree->drag_active_nodes--;
    }

    /* Starting or ending a drag changes both the source subtree's position in
     * the command list and, for deferred drags, its z-order/pass membership.
     * Active frames are deliberately non-retainable because drag_visual_x/y
     * move independently below; this mark is still required for the release
     * frame, after drag_active_nodes has returned to zero. */
    uitree_note_mutation(tree, idx, UITREE_IMPACT_EMIT_SELF);
}

int
UITree_ContainerHasMounts(
    struct UITree const* tree,
    int container_uid)
{
    int i;

    assert(tree);
    if( container_uid < 0 )
        return 0;
    for( i = 0; i < tree->interface_parent_count; i++ )
    {
        if( tree->interface_parents[i].container_uid == container_uid )
            return 1;
    }
    return 0;
}

int
UITree_ChildMountType(
    struct UITree const* tree,
    int container_uid,
    int child)
{
    int group;
    int i;

    assert(tree);
    if( container_uid < 0 )
        return -1;
    assert(child >= 0);
    group = (UITree_CompComponentId(tree, child) >> 16) & 0xffff;
    for( i = 0; i < tree->interface_parent_count; i++ )
    {
        if( tree->interface_parents[i].container_uid == container_uid &&
            tree->interface_parents[i].group_id == group )
            return tree->interface_parents[i].type;
    }
    return -1;
}

/* The first root of the active gameframe. The root list leads with it except
 * after an IF_OPENTOP, which keeps the groups a script loaded but nothing
 * opened ahead of the new gameframe (UITree_ClearKeepingUnopenedGroups):
 * taking the very first root then named one of those as the top level, and
 * every gameframe root failed the display test -- each replay drew its clear
 * colour from its first IF_OPENTOP on. */
static int32_t
uitree_toplevel_root(struct UITree const* tree)
{
    for( int32_t r = tree->root_index; r >= 0; r = UITree_CompNextSibling(tree, r) )
        if( !uitree_root_is_unopened_group(tree, r) )
            return r;
    return tree->root_index;
}

int
UITree_RootIsDisplayable(
    struct UITree const* tree,
    int32_t root)
{
    int toplevel_group;
    int group;

    assert(tree);
    if( root < 0 || tree->root_index < 0 )
        return 0;

    /* A CS2 script that sets a property on an interface that isn't open yet makes
     * the host auto-mount that group as a top-level root so the property can apply
     * (loaded-for-access, NOT displayed). Such orphan roots must not render, hover,
     * or take clicks — otherwise a full-canvas panel (e.g. interface 728) covers
     * the gameframe. Displayable = the active gameframe (which is baked as several
     * roots sharing the toplevel group id), or a group actually placed into a
     * slot (InterfaceParent-mounted). */
    toplevel_group = (UITree_CompComponentId(tree, uitree_toplevel_root(tree)) >> 16) & 0xffff;
    group = (UITree_CompComponentId(tree, root) >> 16) & 0xffff;
    if( group <= 0 || group == toplevel_group )
        return 1;
    return UITree_InterfaceParentIsMountedGroup(tree, group);
}

int32_t
UITree_ResolveDragRenderArea(
    struct UITree const* tree,
    int src)
{
    int32_t parent_idx;

    assert(tree);
    assert(src >= 0);
    if( UITree_CompDragRenderAreaUid(tree, src) < 0 )
        return -1;
    parent_idx = UITree_FindByComponentId(tree, UITree_CompDragRenderAreaUid(tree, src));
    if( parent_idx < 0 )
        return -1;
    /* cc_setdraggable(parentUid, childIndex): host normally resolves to the
     * child's uid at set time (child_index left -1). Lazy form still used by
     * tests / older stores: render area is parent.children[childIndex]
     * (scrollbar track = child 0), falling back to the parent if missing. */
    if( UITree_CompDragRenderAreaChildIndex(tree, src) >= 0 )
    {
        int32_t child = UITree_FindDynamicChildBySubid(
            tree, parent_idx, UITree_CompDragRenderAreaChildIndex(tree, src));
        if( child >= 0 )
            return child;
    }
    return parent_idx;
}

int
UITree_ComponentIsDraggable(struct UITree const* tree, int c)
{
    assert(c >= 0);
    if( UITree_ClickMaskDragDepth(UITree_CompClickMask(tree, c)) != 0 )
        return 1;
    if( UITree_CompDragRenderAreaUid(tree, c) >= 0 )
        return 1;
    if( UITree_CompDraggable(tree, c) )
        return 1;
    if( UITree_Hooks(tree, c)->on_drag.script_id > 0 )
        return 1;
    return 0;
}

int
UITree_ComponentIsDropTarget(struct UITree const* tree, int c)
{
    struct UITreeRuntimeHooks const* hooks;
    assert(c >= 0);
    if( (UITree_CompClickMask(tree, c) & UITREE_FLAG_DRAG_ON) != 0 )
        return 1;
    hooks = UITree_Hooks(tree, c);
    if( hooks->on_drag.script_id > 0 )
        return 1;
    if( hooks->on_drag_complete.script_id > 0 )
        return 1;
    if( hooks->on_op.script_id > 0 )
        return 1;
    if( hooks->on_click.script_id > 0 )
        return 1;
    return 0;
}

/* The walk below, and which node and flag stopped it: `*out_node` -1 and
 * `*out_flag` NULL when nothing hid the node. */
static int
uitree_node_or_ancestor_hidden_why(
    struct UITree const* tree,
    int32_t idx,
    int include_plugin_hidden,
    int ignore_plugin_hidden,
    int32_t* out_node,
    char const** out_flag);

static int
uitree_node_or_ancestor_hidden(
    struct UITree const* tree,
    int32_t idx,
    int include_plugin_hidden,
    int ignore_plugin_hidden)
{
    int32_t node;
    char const* flag;

    return uitree_node_or_ancestor_hidden_why(
        tree, idx, include_plugin_hidden, ignore_plugin_hidden, &node, &flag);
}

static int
uitree_node_or_ancestor_hidden_why(
    struct UITree const* tree,
    int32_t idx,
    int include_plugin_hidden,
    int ignore_plugin_hidden,
    int32_t* out_node,
    char const** out_flag)
{
    int group;
    int mount_hops = 0;
    int32_t group_root = -1;
    assert(tree);
    assert(out_node);
    assert(out_flag);
    *out_node = -1;
    *out_flag = NULL;
    while( idx >= 0 && (uint32_t)idx < tree->component_count )
    {
        group = (UITree_CompComponentId(tree, idx) >> 16) & 0xffff;

        /* Walk the component's pack-local parents first. InterfaceParent
         * mounts are not represented by UITreeComponent::parent: the mounted
         * group's roots stay in the root list and the mount table supplies the
         * cross-interface edge at draw time. A visibility query has to follow
         * that same edge or a hook in an inactive side tab looks visible and
         * reacts to every transmit. The account-summary tab is particularly
         * expensive: its var listener rebuilds roughly a thousand dynamic
         * widgets when combat level changes on an XP update. */
        do
        {
            group_root = idx;
            /* The Ex form can excuse the PLUGIN LAYER's own hiding on the
             * whole walk for a caller that names a COMPONENT rather than a
             * place -- a synthesised press -- so a plugin that covers a native
             * control can still ask about the control underneath.
             * @see UITree_NodeOrAncestorDisplayHiddenEx. */
            int c = idx;
            char const* flag = UITree_CompHide(tree, c)    ? "hide"
                               : UITree_CompMountHidden(tree, c) ? "mount_hidden"
                               : !include_plugin_hidden ? NULL
                               : (UITree_CompWidgetHidden(tree, c) && !ignore_plugin_hidden) ? "widget_hidden"
                               : UITree_CompScreenHidden(tree, c) ? "screen_hidden"
                               : UITree_CompProjectionHidden(tree, c) ? "projection_hidden"
                                                      : NULL;
            if( flag )
            {
                *out_node = idx;
                *out_flag = flag;
                return 1;
            }
            idx = UITree_CompParent(tree, idx);
        } while( idx >= 0 && (uint32_t)idx < tree->component_count );

        /* Continue at the container this interface group is mounted into.
         * Nested mounts (gameframe -> side tab -> account summary) are common,
         * hence the loop rather than a single lookup. Guard malformed mount
         * cycles even though InterfaceParent construction should forbid them. */
        idx = -1;
        for( int i = 0; i < tree->interface_parent_count; i++ )
        {
            if( tree->interface_parents[i].group_id == group )
            {
                idx = UITree_FindByComponentId(tree, tree->interface_parents[i].container_uid);
                break;
            }
        }
        if( idx < 0 )
        {
            if( group_root >= 0 && !UITree_RootIsDisplayable(tree, group_root) )
            {
                *out_node = group_root;
                *out_flag = "an undisplayed root";
                return 1;
            }
            return 0;
        }
        if( ++mount_hops > UITREE_INTERFACE_PARENT_MAX )
            break;
    }
    return 0;
}

/* Parent links never form a cycle; a chain longer than this is one. */
#define UITREE_PREORDER_DEPTH_MAX 4096

static int
uitree_preorder_depth(
    struct UITree const* tree,
    int32_t idx)
{
    int depth = 0;
    while( UITree_CompParent(tree, idx) >= 0 )
    {
        idx = UITree_CompParent(tree, idx);
        assert((uint32_t)idx < tree->component_count);
        depth++;
        assert(depth < UITREE_PREORDER_DEPTH_MAX);
    }
    return depth;
}

/* <0 when `a` comes before `b` in the walk, >0 after, 0 when the same node. */
static int
uitree_preorder_compare(
    struct UITree const* tree,
    int32_t a,
    int32_t b)
{
    int da;
    int db;
    int a_deeper_by;
    int32_t sib;

    if( a == b )
        return 0;
    da = uitree_preorder_depth(tree, a);
    db = uitree_preorder_depth(tree, b);
    a_deeper_by = da - db;
    while( da > db )
    {
        a = UITree_CompParent(tree, a);
        da--;
    }
    while( db > da )
    {
        b = UITree_CompParent(tree, b);
        db--;
    }
    /* One was the other's ancestor: the walk reaches the ancestor first, and
     * the ancestor is the shallower of the two. */
    if( a == b )
        return a_deeper_by > 0 ? 1 : -1;
    while( UITree_CompParent(tree, a) != UITree_CompParent(tree, b) )
    {
        a = UITree_CompParent(tree, a);
        b = UITree_CompParent(tree, b);
    }
    /* Siblings: the parent's child list, or the root list for two roots. */
    sib = UITree_CompParent(tree, a) >= 0
              ? UITree_CompFirstChild(tree, UITree_CompParent(tree, a))
              : tree->root_index;
    for( ; sib >= 0; sib = UITree_CompNextSibling(tree, sib) )
    {
        if( sib == a )
            return -1;
        if( sib == b )
            return 1;
    }
    /* Only an unlinked root (pushed, not yet placed) is on no list; it is
     * linked -- and the order marked stale -- before it is ever walked. */
    return a < b ? -1 : 1;
}

void
UITree_SortNodesPreorder(
    struct UITree const* tree,
    int32_t* nodes,
    int count)
{
    assert(tree);
    assert(count >= 0);
    if( count < 2 )
        return;
    assert(nodes);
    /* Insertion sort: the timer set is a few dozen nodes. */
    for( int i = 1; i < count; i++ )
    {
        int32_t const key = nodes[i];
        int j = i - 1;
        while( j >= 0 && uitree_preorder_compare(tree, nodes[j], key) > 0 )
        {
            nodes[j + 1] = nodes[j];
            j--;
        }
        nodes[j + 1] = key;
    }
}

int
UITree_TimerWalkOrder(
    struct UITree* tree,
    int32_t const** out_nodes)
{
    int32_t const count = tree->timer_hooks.count;

    assert(tree);
    assert(out_nodes);
    if( tree->timer_walk_order_stale )
    {
        if( tree->timer_walk_order_cap < count )
        {
            int32_t* grown = ToriMem_Realloc(
                ToriMem_Ui(), tree->timer_walk_order, (size_t)count * sizeof(int32_t));
            assert(grown);
            tree->timer_walk_order = grown;
            tree->timer_walk_order_cap = count;
        }
        if( count > 0 )
            memcpy(tree->timer_walk_order, tree->timer_hooks.slots, (size_t)count * sizeof(int32_t));
        UITree_SortNodesPreorder(tree, tree->timer_walk_order, count);
        tree->timer_walk_order_count = count;
        tree->timer_walk_order_stale = 0;
    }
    /* Every membership change marks it stale, so a fresh copy has the set's size. */
    assert(tree->timer_walk_order_count == count);
    *out_nodes = tree->timer_walk_order;
    return count;
}

int
UITree_ComponentOrAncestorHidden(
    struct UITree const* tree,
    int component_id)
{
    /* Cache/script activity remains live beneath a plugin frame so native CS2
     * state is current the instant the effective frame layer is released. */
    return uitree_node_or_ancestor_hidden(
        tree, UITree_FindByComponentId(tree, component_id), 0, 0);
}

int
UITree_ComponentOrAncestorDisplayHidden(
    struct UITree const* tree,
    int component_id)
{
    return uitree_node_or_ancestor_hidden(
        tree, UITree_FindByComponentId(tree, component_id), 1, 0);
}

int
UITree_NodeOrAncestorDisplayHidden(
    struct UITree const* tree,
    int32_t node_index)
{
    assert(tree);
    if( node_index < 0 || (uint32_t)node_index >= tree->component_count )
        return 1;
    return uitree_node_or_ancestor_hidden(tree, node_index, 1, 0);
}

int
UITree_NodeOrAncestorDisplayHiddenWhy(
    struct UITree const* tree,
    int32_t node_index,
    int ignore_plugin_hidden,
    int32_t* out_node,
    char const** out_flag)
{
    assert(tree);
    assert(node_index >= 0);
    assert((uint32_t)node_index < tree->component_count);
    return uitree_node_or_ancestor_hidden_why(
        tree, node_index, 1, ignore_plugin_hidden, out_node, out_flag);
}

int
UITree_NodeOrAncestorDisplayHiddenEx(
    struct UITree const* tree,
    int32_t node_index,
    int ignore_plugin_hidden)
{
    assert(tree);
    if( node_index < 0 || (uint32_t)node_index >= tree->component_count )
        return 1;
    return uitree_node_or_ancestor_hidden(tree, node_index, 1, ignore_plugin_hidden);
}

uint64_t
UITree_NodeTextHash(
    struct UITree const* tree,
    int32_t node_index)
{
    int c;
    uint64_t hash;
    unsigned char const* p;

    assert(tree);
    assert(node_index >= 0);
    assert((uint32_t)node_index < tree->component_count);

    c = node_index;
    if( UITree_CompType(tree, c) != UIELEM_RS_TEXT )
        return 0;
    hash = UINT64_C(14695981039346656037);
    p = (unsigned char const*)(UITree_CompRsText(tree, c)->text ? UITree_CompRsText(tree, c)->text : "");
    for( ; *p; ++p )
        hash = (hash ^ *p) * UINT64_C(1099511628211);
    return hash;
}

/* Is `c` a drop target? Its own declaration (UITree_ComponentIsDropTarget:
 * the cache's clickmask bit 20, or a hook), or the server's: an IF_SETEVENTS
 * drag-target bit lives in the host's event table, not on the node, and is
 * how a server arms a component the cache did not (the Portal Nexus slots'
 * scroll layer, which its drop script requires as the widget dropped on). */
static int
drop_target_accepts(
    struct UITreeHost const* host,
    struct UITree const* tree,
    int c)
{
    if( UITree_ComponentIsDropTarget(tree, c) )
        return 1;
    if( host )
    {
        struct UITreeHostRequest req = {
            .kind = UITREE_HOST_GET_IF_EVENTS,
            .u.get_if_events.com_id = UITree_CompComponentId(tree, c),
        };
        if( (UITree_Host(host, &req) & UITREE_FLAG_DRAG_ON) != 0 )
            return 1;
    }
    return 0;
}

static int
drop_target_pick_in_subtree(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int32_t idx,
    int px,
    int py,
    int exclude_component_id,
    int scroll_off_x,
    int scroll_off_y,
    struct UITreeScrollClip const* clip,
    struct UITreeScrollClip const* surface,
    int* best_id,
    int32_t* best_node,
    int* best_depth,
    int depth)
{
    int c;
    int32_t child;
    int x, y, w, h;
    int hit;
    int child_scroll_x;
    int child_scroll_y;
    struct UITreeScrollClip child_clip;
    struct UITreeScrollClip child_surface;

    if( idx < 0 || (uint32_t)idx >= tree->component_count )
        return 0;
    c = idx;
    if( UITree_CompHide(tree, c) || UITree_CompMountHidden(tree, c) || UITree_CompScreenHidden(tree, c) ||
        (UITree_CompProjectionHidden(tree, c) || UITree_CompWidgetHidden(tree, c)) )
        return 0;
    if( UITree_CompComponentId(tree, c) == exclude_component_id )
        return 0;

    if( clip && clip->clip_w > 0 && clip->clip_h > 0 && !UITree_PointInClip(px, py, clip) )
        return 0;

    UITree_LayoutGetBounds(tree, c, &x, &y, &w, &h);
    /* Drop targets are picked at DRAWN positions using the same effective,
     * clamped ancestor scroll as emit and hit-testing. */
    hit = UITree_PointInScrolledBounds(px, py, x, y, w, h, scroll_off_x, scroll_off_y);

    child_scroll_x = scroll_off_x;
    child_scroll_y = scroll_off_y;
    child_clip = clip ? *clip : (struct UITreeScrollClip){ 0 };
    child_surface = surface ? *surface : (struct UITreeScrollClip){ 0 };
    /* Same shared clip rule as the emit walk (UITree_LayerChildClip), so drop
     * targets match drawn pixels: own bounds ∩ the clip it was drawn under
     * (OldSchool) or ∩ the enclosing surface (2004). */
    {
        struct UITreeScrollClip cc, cs;
        /* Collapsed clipping layer: nothing under it is drawn, so nothing under
         * it can be hit either (same rule as emit_walk_node). */
        if( UITree_LayerCullsChildren(tree, c, w, h) )
            return 0;
        enum UITreeChildClip const rule = UITree_LayerChildClip(
            tree, c, clip, surface, x - scroll_off_x, y - scroll_off_y, w, h, &cc, &cs);
        if( rule == UITREE_CHILD_CLIP_EMPTY )
            return 0;
        if( rule == UITREE_CHILD_CLIP_SET )
        {
            child_clip = cc;
            child_surface = cs;
        }
    }
    if( UITree_CompType(tree, c) == UIELEM_RS_LAYER )
    {
        int effective_scroll_x;
        int effective_scroll_y;
        UITree_ScrollGetClamped(tree, c, &effective_scroll_x, &effective_scroll_y);
        if( UITree_ScrollLayerNeedsHorizontal(tree, c) )
            child_scroll_x += effective_scroll_x;
        if( UITree_ScrollLayerNeedsVertical(tree, c) )
            child_scroll_y += effective_scroll_y;
    }

    /* Mounted roots are physical children in UITree, but reference input walks
     * them as a separate final group. Ordinary children inherit this host's
     * local scroll; InterfaceParent roots use the raw host origin. Keep the
     * existing drop-candidate semantics across a type-0 boundary: Java does
     * not clear its current dragged-on widget there. */
    int const has_mounts = UITree_ContainerHasMounts(tree, UITree_CompComponentId(tree, c));
    for( int mount_sweep = 0; mount_sweep <= has_mounts; mount_sweep++ )
    {
        for( child = UITree_CompFirstChild(tree, c); child >= 0;
             child = UITree_CompNextSibling(tree, child) )
        {
            int const is_mount =
                has_mounts &&
                UITree_ChildMountType(tree, UITree_CompComponentId(tree, c), child) >= 0;
            if( is_mount != mount_sweep )
                continue;
            drop_target_pick_in_subtree(
                tree,
                host,
                child,
                px,
                py,
                exclude_component_id,
                is_mount ? scroll_off_x : child_scroll_x,
                is_mount ? scroll_off_y : child_scroll_y,
                &child_clip,
                &child_surface,
                best_id,
                best_node,
                best_depth,
                depth + 1);
        }
    }

    if( hit && drop_target_accepts(host, tree, c) &&
        depth >= *best_depth )
    {
        *best_depth = depth;
        *best_id = UITree_CompComponentId(tree, c);
        *best_node = idx;
    }
    return *best_id >= 0;
}

int32_t
UITree_FindDropTargetNode(
    struct UITree const* tree,
    int px,
    int py,
    int exclude_component_id,
    int* out_component_id)
{
    return UITree_FindDropTargetNodeHost(tree, NULL, px, py, exclude_component_id, out_component_id);
}

int32_t
UITree_FindDropTargetNodeHost(
    struct UITree const* tree,
    struct UITreeHost const* host,
    int px,
    int py,
    int exclude_component_id,
    int* out_component_id)
{
    int32_t root;
    int32_t best_node = -1;
    int best_id = -1;
    int best_depth = -1;
    assert(tree);
    for( root = tree->root_index; root >= 0; root = UITree_CompNextSibling(tree, root) )
    {
        if( UITree_CompHide(tree, root) || UITree_CompMountHidden(tree, root) ||
            UITree_CompScreenHidden(tree, root) ||
            (UITree_CompProjectionHidden(tree, root) || UITree_CompWidgetHidden(tree, root)) )
            continue;
        drop_target_pick_in_subtree(
            tree,
            host,
            root,
            px,
            py,
            exclude_component_id,
            0,
            0,
            NULL,
            NULL,
            &best_id,
            &best_node,
            &best_depth,
            0);
    }
    if( out_component_id )
        *out_component_id = best_id;
    return best_node;
}

int
UITree_FindDropTarget(
    struct UITree const* tree,
    int px,
    int py,
    int exclude_component_id)
{
    int component_id = -1;
    (void)UITree_FindDropTargetNode(
        tree, px, py, exclude_component_id, &component_id);
    return component_id;
}

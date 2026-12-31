/*
 * A few zones of a built scene's static set replaced by another build's
 * (painter_patch): an edit's. Part of painters.c's translation unit.
 *
 * What stands on a tile is copied slot by slot and node by node, in the order the
 * other build left it, so a bridge column's pushed-down levels and a footprint that
 * straddles one come over as they are.
 */

/* A zone's tiles, and how far from its own zone a loc's footprint may reach: the
 * other build has that much round what is taken from it. */
#define PATCH_ZONE_TILES 8

/* Is what `element` names in `set` (by scene element index)? */
static int
patch_has(
    struct PaintersElement const* element,
    struct PainterPatchSet set)
{
    uint32_t entity;
    int index;

    switch( element->kind )
    {
    case PNTRELEM_SCENERY:
        entity = element->_scenery.entity;
        break;
    case PNTRELEM_WALL_A:
    case PNTRELEM_WALL_B:
        entity = element->_wall.entity;
        break;
    case PNTRELEM_GROUND_DECOR:
        entity = (uint32_t)element->_ground_decor.entity;
        break;
    case PNTRELEM_WALL_DECOR:
        entity = element->_wall_decor.entity;
        break;
    case PNTRELEM_GROUND_OBJECT:
        entity = element->_ground_object.entity;
        break;
    default:
        return 0;
    }
    index = ElementId_Index(ElementId_FromRaw((int)entity));
    return index < set.count && set.has[index];
}

static PainterIndex*
patch_slot(
    struct GridContent* content,
    int which)
{
    PainterIndex* const slots[] = { &content->wall_a,
                                    &content->wall_b,
                                    &content->wall_decor_a,
                                    &content->wall_decor_b,
                                    &content->ground_decor,
                                    &content->ground_object_bottom,
                                    &content->ground_object_middle,
                                    &content->ground_object_top };

    return which < (int)(sizeof(slots) / sizeof(slots[0])) ? slots[which] : NULL;
}

/* What of `gone` stands on a tile leaves it. */
static void
patch_clear_tile(
    struct Painter* painter,
    int tile,
    struct PainterPatchSet gone)
{
    struct GridContent* content;
    PainterIndex* slot;
    int32_t node;

    if( SceneGrid_Cell(&painter->grid, tile)->content == 0 )
        return;
    content = SceneGrid_ContentEnsure(&painter->grid, tile);
    for( int i = 0; (slot = patch_slot(content, i)); i++ )
        if( *slot >= 0 && patch_has(&painter->elements[*slot], gone) )
            *slot = -1;
    node = content->scenery_head;
    while( node != -1 )
    {
        int const element = painter->scenery_pool[node].element_idx;

        if( !patch_has(&painter->elements[element], gone) )
        {
            node = painter->scenery_pool[node].next;
            continue;
        }
        tile_unlink_scenery_element(painter, tile, element, painter->static_scenery_pool_count);
        node = SceneGrid_Content(&painter->grid, tile)->scenery_head;
    }
}

/*
 * What the static set no longer names: an edit's old elements and chain nodes. They are
 * taken again first, so that a session of edits stays as large as its world and a
 * PainterIndex goes on naming all of it.
 */
struct PatchSpares
{
    int32_t* elements;
    int element_count;
    int32_t* nodes;
    int node_count;
};

/* Every element and node a tile names: 1. */
static void
patch_mark_named(
    struct Painter const* painter,
    uint8_t* elements,
    uint8_t* nodes)
{
    int const tiles = painter->width * painter->height * painter->levels;

    for( int tile = 0; tile < tiles; tile++ )
    {
        struct GridContent held;
        PainterIndex* slot;

        if( painter->grid.cells[tile].content == 0 )
            continue;
        held = *SceneGrid_Content(&painter->grid, tile);
        for( int i = 0; (slot = patch_slot(&held, i)); i++ )
            if( *slot >= 0 )
                elements[*slot] = 1;
        for( int32_t at = held.ground_decor; at >= 0;
             at = painter->elements[at]._ground_decor.prev_slot )
            elements[at] = 1;
        for( int32_t node = held.scenery_head; node != -1; node = painter->scenery_pool[node].next )
        {
            nodes[node] = 1;
            elements[painter->scenery_pool[node].element_idx] = 1;
        }
    }
}

static struct PatchSpares
patch_spares(struct Painter* painter)
{
    size_t const elements = (size_t)painter->element_count + 1u;
    size_t const nodes = (size_t)painter->scenery_pool_count + 1u;
    uint8_t* const element_named = ToriMem_Calloc(ToriMem_Scene(), elements, 1);
    uint8_t* const node_named = ToriMem_Calloc(ToriMem_Scene(), nodes, 1);
    struct PatchSpares spares = { 0 };

    assert(element_named);
    assert(node_named);
    spares.elements = ToriMem_Alloc(ToriMem_Scene(), elements * sizeof(*spares.elements));
    spares.nodes = ToriMem_Alloc(ToriMem_Scene(), nodes * sizeof(*spares.nodes));
    assert(spares.elements);
    assert(spares.nodes);
    patch_mark_named(painter, element_named, node_named);
    for( int i = painter->element_count - 1; i >= 0; i-- )
        if( !element_named[i] )
        {
            memset(&painter->elements[i], 0, sizeof(painter->elements[i]));
            spares.elements[spares.element_count++] = i;
        }
    for( int i = painter->scenery_pool_count - 1; i >= 0; i-- )
        if( !node_named[i] )
            spares.nodes[spares.node_count++] = i;
    ToriMem_Free(ToriMem_Scene(), element_named);
    ToriMem_Free(ToriMem_Scene(), node_named);
    return spares;
}

/* As painter_room, which what is spare does not need. */
static int
patch_room(
    struct Painter* painter,
    struct PatchSpares const* spares,
    int tile,
    int nodes)
{
    int const records = SceneGrid_Cell(&painter->grid, tile)->content == 0;

    if( spares->element_count == 0 || spares->node_count < nodes )
        return painter_room(painter, nodes, records);
    if( !SceneGrid_ContentRoom(&painter->grid, records, painter->record_limit) )
        return painter_refuse(
            painter, PAINTER_POOL_RECORDS, painter->grid.content_count, painter->record_limit);
    return 1;
}

struct PatchFill
{
    struct Painter* to;
    struct Painter const* from;
    int dx;
    int dz;
    struct PainterPatchSet come;
    struct PatchSpares spares;
    /* By `from`'s element, the one here; -1 not made yet. */
    int32_t* made;
};

/* `from`'s element `at` in `to`, made the first time it is met. */
static PainterIndex
patch_element(
    struct PatchFill* self,
    int at)
{
    struct PaintersElement const* const source = &self->from->elements[at];
    int element;

    if( self->made[at] >= 0 )
        return (PainterIndex)self->made[at];
    element = self->spares.element_count > 0 ? self->spares.elements[--self->spares.element_count]
                                             : painter_push_element(self->to);
    self->to->elements[element] = *source;
    self->to->elements[element].sx = (uint16_t)(source->sx + self->dx);
    self->to->elements[element].sz = (uint16_t)(source->sz + self->dz);
    if( source->kind == PNTRELEM_GROUND_DECOR )
        self->to->elements[element]._ground_decor.prev_slot = -1;
    self->made[at] = element;
    return (PainterIndex)element;
}

/* What of `come` stands on `from`'s tile `source` stands on `tile`. */
static void
patch_fill_tile(
    struct PatchFill* self,
    int tile,
    int source)
{
    struct Painter* const to = self->to;
    struct Painter const* const from = self->from;
    struct GridContent held = *SceneGrid_Content(&from->grid, source);
    PainterIndex* slot;

    for( int i = 0; (slot = patch_slot(&held, i)); i++ )
    {
        PainterIndex element;

        if( *slot < 0 || !patch_has(&from->elements[*slot], self->come) ||
            !patch_room(to, &self->spares, tile, 0) )
            continue;
        element = patch_element(self, *slot);
        slot = patch_slot(SceneGrid_ContentEnsure(&to->grid, tile), i);
        assert(*slot < 0);
        *slot = element;
    }
    for( int32_t node = held.scenery_head; node != -1; node = from->scenery_pool[node].next )
    {
        struct SceneryNode const* const n = &from->scenery_pool[node];

        if( !patch_has(&from->elements[n->element_idx], self->come) ||
            !patch_room(to, &self->spares, tile, 1) )
            continue;
        if( self->spares.node_count > 0 )
            scenery_append_node(
                to,
                tile,
                self->spares.nodes[--self->spares.node_count],
                patch_element(self, n->element_idx),
                n->span);
        else
            scenery_append(to, tile, patch_element(self, n->element_idx), n->span);
    }
}

void
painter_patch(
    struct Painter* to,
    struct Painter const* from,
    int dx,
    int dz,
    uint8_t const* zones,
    struct PainterPatchSet gone,
    struct PainterPatchSet come)
{
    struct PatchFill fill = { .to = to, .from = from, .dx = dx, .dz = dz, .come = come };
    int side;

    assert(to);
    assert(from);
    assert(zones);
    assert(gone.has);
    assert(come.has);
    assert(!to->dyn_recording);
    assert(to->levels == from->levels);
    assert(dx >= 0);
    assert(dz >= 0);
    assert(dx + from->width <= to->width);
    assert(dz + from->height <= to->height);
    side = (from->width + PATCH_ZONE_TILES - 1) / PATCH_ZONE_TILES;
    /* This cycle's movers are registered again after it. */
    painter_reset_to_static(to);
    for( int level = 0; level < from->levels; level++ )
        for( int z = 0; z < from->height; z++ )
            for( int x = 0; x < from->width; x++ )
                patch_clear_tile(to, SceneGrid_Index(&to->grid, x + dx, z + dz, level), gone);
    fill.spares = patch_spares(to);
    fill.made =
        ToriMem_Alloc(ToriMem_Scene(), ((size_t)from->element_count + 1u) * sizeof(*fill.made));
    assert(fill.made);
    memset(fill.made, -1, ((size_t)from->element_count + 1u) * sizeof(*fill.made));
    for( int level = 0; level < from->levels; level++ )
        for( int z = 0; z < from->height; z++ )
            for( int x = 0; x < from->width; x++ )
            {
                int const source = SceneGrid_Index(&from->grid, x, z, level);
                int const tile = SceneGrid_Index(&to->grid, x + dx, z + dz, level);

                /* The tile's own levels and flags are its zone's. */
                if( zones[x / PATCH_ZONE_TILES + z / PATCH_ZONE_TILES * side] )
                {
                    struct GridCell* const cell = SceneGrid_Cell(&to->grid, tile);

                    cell->meta = from->grid.cells[source].meta;
                    cell->terrain_levels = from->grid.cells[source].terrain_levels;
                }
                patch_fill_tile(&fill, tile, source);
            }
    ToriMem_Free(ToriMem_Scene(), fill.made);
    ToriMem_Free(ToriMem_Scene(), fill.spares.elements);
    ToriMem_Free(ToriMem_Scene(), fill.spares.nodes);
    painter_mark_static_count(to);
}

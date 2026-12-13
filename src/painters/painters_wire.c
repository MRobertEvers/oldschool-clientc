/*
 * A built scene's painter as bytes, for the world rebuild's scene parts
 * (world/world_wire.h). Its own file so the targets that link the painter
 * without the scene-part codec (the painter and world tests) stay as they were.
 */
#include "painters.h"
#include "painters_i.h"
#include "scene_occluders.h"
#include "mem/torirs_mem.h"
#include "toridraw_alloc.h"
#include "toridraw_wire.h"

#include <assert.h>
#include <string.h>

/* ---- a built scene's painter as bytes (world/world_wire.h) ------------------ */

/* The scene element an element of the static set names, or NULL. */
static uint32_t*
painter_wire_entity(struct PaintersElement* el)
{
    switch( el->kind )
    {
    case PNTRELEM_SCENERY:
        /* A world entity (a deck's) is a dynamic registration, never built. */
        assert(!(el->_scenery.flags & PNTR_SCENERY_WORLDENTITY));
        return &el->_scenery.entity;
    case PNTRELEM_WALL_A:
    case PNTRELEM_WALL_B:
        return &el->_wall.entity;
    case PNTRELEM_GROUND_DECOR:
        return (uint32_t*)&el->_ground_decor.entity;
    case PNTRELEM_WALL_DECOR:
        return &el->_wall_decor.entity;
    case PNTRELEM_GROUND_OBJECT:
        return &el->_ground_object.entity;
    default:
        return NULL;
    }
}

/* One element, every byte defined: the named fields and the kind's union
 * member, the rest zero. */
static void
painter_wire_element_put(
    struct ToriDraw_WireOut* out,
    struct PaintersElement const* element)
{
    struct PaintersElement clean;

    memset(&clean, 0, sizeof(clean));
    clean.kind = element->kind;
    clean.sx = element->sx;
    clean.sz = element->sz;
    clean.source_level = element->source_level;
    /* The kind's member, field by field: a scenery's and a wall's end in
     * padding of their own. */
    switch( element->kind )
    {
    case PNTRELEM_SCENERY:
        clean._scenery.entity = element->_scenery.entity;
        clean._scenery.size_x = element->_scenery.size_x;
        clean._scenery.size_z = element->_scenery.size_z;
        clean._scenery.model_height = element->_scenery.model_height;
        clean._scenery.flags = element->_scenery.flags;
        break;
    case PNTRELEM_WALL_A:
    case PNTRELEM_WALL_B:
        clean._wall.entity = element->_wall.entity;
        clean._wall.side = element->_wall.side;
        break;
    case PNTRELEM_GROUND_DECOR:
        clean._ground_decor.entity = element->_ground_decor.entity;
        clean._ground_decor.prev_slot = element->_ground_decor.prev_slot;
        break;
    case PNTRELEM_WALL_DECOR:
        clean._wall_decor.entity = element->_wall_decor.entity;
        clean._wall_decor._bf_side = element->_wall_decor._bf_side;
        clean._wall_decor._bf_through_wall_flags = element->_wall_decor._bf_through_wall_flags;
        clean._wall_decor.model_height = element->_wall_decor.model_height;
        break;
    case PNTRELEM_GROUND_OBJECT:
        clean._ground_object.entity = element->_ground_object.entity;
        break;
    default:
        /* A ground element and an unused slot carry no member. */
        break;
    }
    ToriDraw_WirePut(out, &clean, sizeof(clean));
}

void
painter_wire_put(
    struct ToriDraw_WireOut* out,
    struct Painter const* painter)
{
    struct SceneOccluders const* occ;

    assert(out);
    assert(painter);
    /* A built scene's painter: the static set and nothing a frame added. */
    assert(painter->element_count == painter->static_element_count);
    assert(painter->scenery_pool_count == painter->static_scenery_pool_count);
    /* The counts the reader needs, not the struct: a part carries no address. */
    ToriDraw_WirePutI32(out, painter->width);
    ToriDraw_WirePutI32(out, painter->height);
    ToriDraw_WirePutI32(out, painter->levels);
    ToriDraw_WirePutI32(out, painter->tile_capacity);
    ToriDraw_WirePutI32(out, painter->grid.content_count);
    ToriDraw_WirePutI32(out, painter->scenery_pool_count);
    ToriDraw_WirePutI32(out, painter->scenery_pool_capacity);
    ToriDraw_WirePutI32(out, painter->static_scenery_pool_count);
    ToriDraw_WirePutI32(out, painter->element_count);
    ToriDraw_WirePutI32(out, painter->element_capacity);
    ToriDraw_WirePutI32(out, painter->static_element_count);
    ToriDraw_WirePutI32(out, (int32_t)painter->static_generation);
    ToriDraw_WirePutI32(out, painter->level_mask);
    ToriDraw_WirePutI32(out, painter->min_level);
    ToriDraw_WirePutI32(out, painter->draw_distance);
    ToriDraw_WirePutI32(out, painter->suppress_slot_registration);
    /* A built scene: every record the static set's. */
    assert(painter->grid.content_count == painter->grid.static_content_count);
    ToriDraw_WirePut(out, painter->grid.cells, (size_t)painter->tile_capacity * sizeof(struct GridCell));
    ToriDraw_WirePut(
        out, painter->grid.contents, (size_t)painter->grid.content_count * sizeof(struct GridContent));
    /* Field by field: a node has a padding byte nothing writes. */
    for( int i = 0; i < painter->scenery_pool_count; i++ )
    {
        ToriDraw_WirePutI32(out, painter->scenery_pool[i].element_idx);
        ToriDraw_WirePutI32(out, painter->scenery_pool[i].span);
        ToriDraw_WirePutI32(out, painter->scenery_pool[i].next);
    }
    /* Element by element, through a zeroed copy: an element is made by a
     * compound literal, which leaves its padding (after source_level) and the
     * union's bytes past the kind's member unspecified -- written raw they
     * were whatever the stack held (OPT=0 sent different bytes inline and on
     * the thread). Every byte sent is defined. */
    for( int i = 0; i < painter->element_count; i++ )
        painter_wire_element_put(out, &painter->elements[i]);
    occ = painter->occluders;
    ToriDraw_WirePutI32(out, occ ? 1 : 0);
    if( !occ )
        return;
    /* Per-frame state (the active list, the frame's verdicts) is empty at
     * the end of a build. */
    assert(occ->active_count == 0);
    ToriDraw_WirePutI32(out, occ->width);
    ToriDraw_WirePutI32(out, occ->height);
    ToriDraw_WirePutI32(out, occ->levels);
    ToriDraw_WirePut(out, occ->level_occluder_count, sizeof(occ->level_occluder_count));
    ToriDraw_WirePut(out, occ->run_start, sizeof(occ->run_start));
    ToriDraw_WirePut(out, occ->run_end, sizeof(occ->run_end));
    ToriDraw_WirePut(out, occ->packed, sizeof(occ->packed));
    ToriDraw_WirePutI32(out, occ->ground_width);
    ToriDraw_WirePutI32(out, occ->ground_height);
    ToriDraw_WirePutI32(out, occ->frame_no);
    for( int i = 0; i < occ->levels; i++ )
        ToriDraw_WirePut(
            out, occ->level_occluders[i], (size_t)occ->level_occluder_count[i] * sizeof(struct SceneOccluder));
    /* The ground heights are the world's heightmap, which World_WireScenePut
     * sends: the reader's occluders read its own (painter_bind_terrain). */
}

void
painter_wire_get(
    struct ToriDraw_WireIn* in,
    struct Painter* painter,
    int (*remap)(void* userdata, int element_id),
    void* userdata)
{
    struct Painter built;

    assert(in);
    assert(painter);
    assert(remap);
    memset(&built, 0, sizeof(built));
    built.width = ToriDraw_WireGetI32(in);
    built.height = ToriDraw_WireGetI32(in);
    built.levels = ToriDraw_WireGetI32(in);
    built.tile_capacity = ToriDraw_WireGetI32(in);
    built.grid.content_count = ToriDraw_WireGetI32(in);
    built.scenery_pool_count = ToriDraw_WireGetI32(in);
    built.scenery_pool_capacity = ToriDraw_WireGetI32(in);
    built.static_scenery_pool_count = ToriDraw_WireGetI32(in);
    built.element_count = ToriDraw_WireGetI32(in);
    built.element_capacity = ToriDraw_WireGetI32(in);
    built.static_element_count = ToriDraw_WireGetI32(in);
    built.static_generation = (uint32_t)ToriDraw_WireGetI32(in);
    built.level_mask = (uint8_t)ToriDraw_WireGetI32(in);
    built.min_level = (uint8_t)ToriDraw_WireGetI32(in);
    built.draw_distance = ToriDraw_WireGetI32(in);
    built.suppress_slot_registration = ToriDraw_WireGetI32(in);
    /* The fresh painter World_ResetScene made for the same window. */
    assert(built.width == painter->width);
    assert(built.height == painter->height);
    assert(built.levels == painter->levels);
    assert(built.tile_capacity == painter->tile_capacity);
    assert(painter->element_count == 0);
    assert(painter->scenery_pool_count == 0);

    ToriDraw_WireGet(in, painter->grid.cells, (size_t)painter->tile_capacity * sizeof(struct GridCell));
    /* The fresh painter holds only the empty record. */
    assert(painter->grid.content_count == 1);
    assert(built.grid.content_count >= 1);
    if( built.grid.content_count > painter->grid.content_capacity )
    {
        painter->grid.contents = ToriMem_Realloc(
            ToriMem_Scene(), painter->grid.contents, (size_t)built.grid.content_count * sizeof(struct GridContent));
        assert(painter->grid.contents);
        painter->grid.content_capacity = built.grid.content_count;
    }
    ToriDraw_WireGet(
        in, painter->grid.contents, (size_t)built.grid.content_count * sizeof(struct GridContent));
    painter->grid.content_count = built.grid.content_count;
    painter->grid.static_content_count = built.grid.content_count;
    /* The terrain ids are the world's plane (World_WireSceneGet, remapped by
     * SceneryElement_WireRemap); the painter reads it in place. */

    if( built.scenery_pool_count > 0 )
    {
        painter->scenery_pool = ToriMem_Realloc(
            ToriMem_Scene(), painter->scenery_pool, (size_t)built.scenery_pool_capacity * sizeof(struct SceneryNode));
        assert(painter->scenery_pool);
        painter->scenery_pool_capacity = built.scenery_pool_capacity;
        for( int i = 0; i < built.scenery_pool_count; i++ )
        {
            memset(&painter->scenery_pool[i], 0, sizeof(painter->scenery_pool[i]));
            painter->scenery_pool[i].element_idx = (PainterIndex)ToriDraw_WireGetI32(in);
            painter->scenery_pool[i].span = (uint8_t)ToriDraw_WireGetI32(in);
            painter->scenery_pool[i].next = ToriDraw_WireGetI32(in);
        }
    }
    painter->scenery_pool_count = built.scenery_pool_count;
    painter->static_scenery_pool_count = built.static_scenery_pool_count;

    if( built.element_capacity > painter->element_capacity )
    {
        painter->elements = ToriMem_Realloc(
            ToriMem_Scene(), painter->elements, (size_t)built.element_capacity * sizeof(struct PaintersElement));
        painter->element_paints = ToriMem_Realloc(
            ToriMem_Scene(), painter->element_paints, (size_t)built.element_capacity * sizeof(struct ElementPaint));
        assert(painter->elements);
        assert(painter->element_paints);
        painter->element_capacity = built.element_capacity;
    }
    ToriDraw_WireGet(in, painter->elements, (size_t)built.element_count * sizeof(struct PaintersElement));
    memset(painter->element_paints, 0, (size_t)painter->element_capacity * sizeof(struct ElementPaint));
    /* An element a release unlinked (a loc the build replaced on its tile)
     * stays in the array, unreachable, naming an element that is gone: it
     * maps to -1. Every element a tile reaches names a live one. */
    for( int i = 0; i < built.element_count; i++ )
    {
        uint32_t* entity = painter_wire_entity(&painter->elements[i]);

        if( entity && (int)*entity >= 0 )
            *entity = (uint32_t)remap(userdata, (int)*entity);
    }
#if !defined(NDEBUG)
    for( int t = 1; t < painter->grid.content_count; t++ )
    {
        struct GridContent const* tile = &painter->grid.contents[t];
        PainterIndex const slots[] = { tile->wall_a, tile->wall_b, tile->wall_decor_a, tile->wall_decor_b };

        for( int k = 0; k < 4; k++ )
            if( slots[k] >= 0 )
                assert((int)*painter_wire_entity(&painter->elements[slots[k]]) >= 0);
        for( int at = tile->ground_decor; at >= 0; at = painter->elements[at]._ground_decor.prev_slot )
            assert(painter->elements[at]._ground_decor.entity >= 0);
        for( int32_t sn = tile->scenery_head; sn != -1; sn = painter->scenery_pool[sn].next )
        {
            uint32_t* entity = painter_wire_entity(&painter->elements[painter->scenery_pool[sn].element_idx]);
            assert(!entity || (int)*entity >= 0);
            (void)entity;
        }
    }
#endif
    painter->element_count = built.element_count;
    painter->static_element_count = built.static_element_count;
    painter->static_generation = built.static_generation;
    painter->level_mask = built.level_mask;
    painter->min_level = built.min_level;
    painter->draw_distance = built.draw_distance;
    painter->suppress_slot_registration = built.suppress_slot_registration;

    if( ToriDraw_WireGetI32(in) )
    {
        struct SceneOccluders built_occ;
        struct SceneOccluders* occ;

        memset(&built_occ, 0, sizeof(built_occ));
        built_occ.width = ToriDraw_WireGetI32(in);
        built_occ.height = ToriDraw_WireGetI32(in);
        built_occ.levels = ToriDraw_WireGetI32(in);
        ToriDraw_WireGet(in, built_occ.level_occluder_count, sizeof(built_occ.level_occluder_count));
        ToriDraw_WireGet(in, built_occ.run_start, sizeof(built_occ.run_start));
        ToriDraw_WireGet(in, built_occ.run_end, sizeof(built_occ.run_end));
        ToriDraw_WireGet(in, built_occ.packed, sizeof(built_occ.packed));
        built_occ.ground_width = ToriDraw_WireGetI32(in);
        built_occ.ground_height = ToriDraw_WireGetI32(in);
        built_occ.frame_no = ToriDraw_WireGetI32(in);
        occ = scene_occluders_new(built_occ.width, built_occ.height, built_occ.levels);
        for( int i = 0; i < occ->levels; i++ )
        {
            occ->level_occluder_count[i] = built_occ.level_occluder_count[i];
            ToriDraw_WireGet(
                in, occ->level_occluders[i], (size_t)occ->level_occluder_count[i] * sizeof(struct SceneOccluder));
        }
        memcpy(occ->run_start, built_occ.run_start, sizeof(occ->run_start));
        memcpy(occ->run_end, built_occ.run_end, sizeof(occ->run_end));
        memcpy(occ->packed, built_occ.packed, sizeof(occ->packed));
        assert(painter->ground_heights);
        assert(built_occ.ground_width == painter->ground_heights_width);
        assert(built_occ.ground_height == painter->ground_heights_height);
        scene_occluders_set_ground_heights(
            occ,
            painter->ground_heights,
            painter->ground_heights_width,
            painter->ground_heights_height,
            built_occ.levels);
        occ->frame_no = built_occ.frame_no;
        painter_set_occluders(painter, occ);
    }

}

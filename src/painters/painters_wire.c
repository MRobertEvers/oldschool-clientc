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

/* ---- read ----------------------------------------------------------------- */

/* The counts painter_wire_put begins with, in its order. */
enum
{
    WIRE_WIDTH = 0,
    WIRE_HEIGHT,
    WIRE_LEVELS,
    WIRE_TILE_CAPACITY,
    WIRE_CONTENT_COUNT,
    WIRE_NODE_COUNT,
    WIRE_NODE_CAPACITY,
    WIRE_STATIC_NODE_COUNT,
    WIRE_ELEMENT_COUNT,
    WIRE_ELEMENT_CAPACITY,
    WIRE_STATIC_ELEMENT_COUNT,
    WIRE_STATIC_GENERATION,
    WIRE_LEVEL_MASK,
    WIRE_MIN_LEVEL,
    WIRE_DRAW_DISTANCE,
    WIRE_SUPPRESS_SLOTS,
    WIRE_HEAD_INTS,
};
_Static_assert(
    WIRE_HEAD_INTS == sizeof(((struct PainterWireReader*)NULL)->head) / sizeof(int),
    "the head is read whole");

enum
{
    /* Items a unit: about what 4 KB of plain bytes cost. */
    WIRE_BYTES_A_UNIT = 4096,
    WIRE_NODES_A_UNIT = 256,
    WIRE_ELEMENTS_A_UNIT = 96,
    WIRE_PAINTS_A_UNIT = 32768,
};

#define WIRE_NODE_BYTES (3 * sizeof(int32_t))

static void
section_set(
    struct PainterWireReader* self,
    enum PainterWireSection which,
    void const* at,
    size_t count,
    uint32_t per_unit)
{
    self->sections[which] = (struct ToriDraw_WireSection){ at, (uint32_t)count, per_unit };
}

void
PainterWireReader_Begin(
    struct PainterWireReader* self,
    struct ToriDraw_WireIn* in)
{
    size_t bytes;

    assert(self);
    assert(in);
    memset(self, 0, sizeof(*self));
    ToriDraw_WireGet(in, self->head, sizeof(self->head));
    section_set(self, PAINTER_WIRE_HEAD, NULL, 1, 1);
    bytes = (size_t)self->head[WIRE_TILE_CAPACITY] * sizeof(struct GridCell);
    section_set(self, PAINTER_WIRE_CELLS, ToriDraw_WireTake(in, bytes), bytes, WIRE_BYTES_A_UNIT);
    bytes = (size_t)self->head[WIRE_CONTENT_COUNT] * sizeof(struct GridContent);
    section_set(
        self, PAINTER_WIRE_CONTENTS, ToriDraw_WireTake(in, bytes), bytes, WIRE_BYTES_A_UNIT);
    section_set(
        self,
        PAINTER_WIRE_NODES,
        ToriDraw_WireTake(in, (size_t)self->head[WIRE_NODE_COUNT] * WIRE_NODE_BYTES),
        (size_t)self->head[WIRE_NODE_COUNT],
        WIRE_NODES_A_UNIT);
    section_set(
        self,
        PAINTER_WIRE_ELEMENTS,
        ToriDraw_WireTake(
            in, (size_t)self->head[WIRE_ELEMENT_COUNT] * sizeof(struct PaintersElement)),
        (size_t)self->head[WIRE_ELEMENT_COUNT],
        WIRE_ELEMENTS_A_UNIT);
    section_set(
        self,
        PAINTER_WIRE_PAINTS,
        NULL,
        (size_t)self->head[WIRE_ELEMENT_CAPACITY] * sizeof(struct ElementPaint),
        WIRE_PAINTS_A_UNIT);
    if( !ToriDraw_WireGetI32(in) )
        return;
    /* The occluders are read in one unit, where their sizes are: skipped here. */
    section_set(self, PAINTER_WIRE_OCCLUDERS, in->base + in->at, 1, 1);
    self->occluder_bytes = in->size - in->at;
    {
        struct ToriDraw_WireIn rest = *in;
        struct SceneOccluders counts;

        (void)ToriDraw_WireTake(&rest, 2 * sizeof(int32_t));
        counts.levels = ToriDraw_WireGetI32(&rest);
        ToriDraw_WireGet(&rest, counts.level_occluder_count, sizeof(counts.level_occluder_count));
        (void)ToriDraw_WireTake(
            &rest,
            sizeof(counts.run_start) + sizeof(counts.run_end) + sizeof(counts.packed) +
                3 * sizeof(int32_t));
        for( int i = 0; i < counts.levels; i++ )
            (void)ToriDraw_WireTake(
                &rest, (size_t)counts.level_occluder_count[i] * sizeof(struct SceneOccluder));
        *in = rest;
    }
}

uint32_t
PainterWireReader_Units(struct PainterWireReader const* self)
{
    assert(self);
    return ToriDraw_WireSectionsUnits(self->sections, PAINTER_WIRE_SECTIONS);
}

/* The room for all of it, and the counts. */
static void
read_head(
    struct PainterWireReader const* self,
    struct Painter* painter)
{
    int const* const head = self->head;

    /* The fresh painter World_ResetScene made for the same window. */
    assert(head[WIRE_WIDTH] == painter->width);
    assert(head[WIRE_HEIGHT] == painter->height);
    assert(head[WIRE_LEVELS] == painter->levels);
    assert(head[WIRE_TILE_CAPACITY] == painter->tile_capacity);
    assert(painter->element_count == 0);
    assert(painter->scenery_pool_count == 0);
    /* The fresh painter holds only the empty record. */
    assert(painter->grid.content_count == 1);
    assert(head[WIRE_CONTENT_COUNT] >= 1);
    if( head[WIRE_CONTENT_COUNT] > painter->grid.content_capacity )
    {
        painter->grid.contents = ToriMem_Realloc(
            ToriMem_Scene(),
            painter->grid.contents,
            (size_t)head[WIRE_CONTENT_COUNT] * sizeof(struct GridContent));
        assert(painter->grid.contents);
        painter->grid.content_capacity = head[WIRE_CONTENT_COUNT];
    }
    if( head[WIRE_NODE_COUNT] > 0 )
    {
        painter->scenery_pool = ToriMem_Realloc(
            ToriMem_Scene(),
            painter->scenery_pool,
            (size_t)head[WIRE_NODE_CAPACITY] * sizeof(struct SceneryNode));
        assert(painter->scenery_pool);
        painter->scenery_pool_capacity = head[WIRE_NODE_CAPACITY];
    }
    if( head[WIRE_ELEMENT_CAPACITY] > painter->element_capacity )
    {
        painter->elements = ToriMem_Realloc(
            ToriMem_Scene(),
            painter->elements,
            (size_t)head[WIRE_ELEMENT_CAPACITY] * sizeof(struct PaintersElement));
        painter->element_paints = ToriMem_Realloc(
            ToriMem_Scene(),
            painter->element_paints,
            (size_t)head[WIRE_ELEMENT_CAPACITY] * sizeof(struct ElementPaint));
        assert(painter->elements);
        assert(painter->element_paints);
        painter->element_capacity = head[WIRE_ELEMENT_CAPACITY];
    }
    assert(painter->element_capacity == head[WIRE_ELEMENT_CAPACITY]);
}

static void
read_nodes(
    struct Painter* painter,
    uint8_t const* at,
    uint32_t from,
    uint32_t to)
{
    for( uint32_t i = from; i < to; i++ )
    {
        int32_t node[3];

        memcpy(node, at + i * WIRE_NODE_BYTES, sizeof(node));
        memset(&painter->scenery_pool[i], 0, sizeof(painter->scenery_pool[i]));
        painter->scenery_pool[i].element_idx = (PainterIndex)node[0];
        painter->scenery_pool[i].span = (uint8_t)node[1];
        painter->scenery_pool[i].next = node[2];
    }
}

static void
read_elements(
    struct Painter* painter,
    uint8_t const* at,
    struct ToriDraw_WireMap const* map,
    uint32_t from,
    uint32_t to)
{
    memcpy(
        painter->elements + from,
        at + from * sizeof(struct PaintersElement),
        (size_t)(to - from) * sizeof(struct PaintersElement));
    /* An element a release unlinked (a loc the build replaced on its tile)
     * stays in the array, unreachable, naming an element that is gone: it
     * maps to -1. Every element a tile reaches names a live one. */
    for( uint32_t i = from; i < to; i++ )
    {
        uint32_t* const entity = painter_wire_entity(&painter->elements[i]);

        if( entity && (int)*entity >= 0 )
            *entity = (uint32_t)ToriDraw_WireMapElement(map, (int)*entity);
    }
}

static void
read_occluders(
    struct Painter* painter,
    uint8_t const* at,
    size_t bytes)
{
    struct ToriDraw_WireIn in;
    struct SceneOccluders built;
    struct SceneOccluders* occ;

    ToriDraw_WireIn(&in, at, bytes);
    memset(&built, 0, sizeof(built));
    built.width = ToriDraw_WireGetI32(&in);
    built.height = ToriDraw_WireGetI32(&in);
    built.levels = ToriDraw_WireGetI32(&in);
    ToriDraw_WireGet(&in, built.level_occluder_count, sizeof(built.level_occluder_count));
    ToriDraw_WireGet(&in, built.run_start, sizeof(built.run_start));
    ToriDraw_WireGet(&in, built.run_end, sizeof(built.run_end));
    ToriDraw_WireGet(&in, built.packed, sizeof(built.packed));
    built.ground_width = ToriDraw_WireGetI32(&in);
    built.ground_height = ToriDraw_WireGetI32(&in);
    built.frame_no = ToriDraw_WireGetI32(&in);
    occ = scene_occluders_new(built.width, built.height, built.levels);
    for( int i = 0; i < occ->levels; i++ )
    {
        occ->level_occluder_count[i] = built.level_occluder_count[i];
        ToriDraw_WireGet(
            &in,
            occ->level_occluders[i],
            (size_t)occ->level_occluder_count[i] * sizeof(struct SceneOccluder));
    }
    memcpy(occ->run_start, built.run_start, sizeof(occ->run_start));
    memcpy(occ->run_end, built.run_end, sizeof(occ->run_end));
    memcpy(occ->packed, built.packed, sizeof(occ->packed));
    assert(painter->ground_heights);
    assert(built.ground_width == painter->ground_heights_width);
    assert(built.ground_height == painter->ground_heights_height);
    scene_occluders_set_ground_heights(
        occ,
        painter->ground_heights,
        painter->ground_heights_width,
        painter->ground_heights_height,
        built.levels);
    occ->frame_no = built.frame_no;
    painter_set_occluders(painter, occ);
}

static void
read_section(
    struct PainterWireReader const* self,
    struct Painter* painter,
    struct ToriDraw_WireMap const* map,
    int which,
    uint32_t from,
    uint32_t to)
{
    uint8_t const* const at = self->sections[which].at;

    switch( (enum PainterWireSection)which )
    {
    case PAINTER_WIRE_HEAD:
        read_head(self, painter);
        return;
    case PAINTER_WIRE_CELLS:
        memcpy((uint8_t*)painter->grid.cells + from, at + from, to - from);
        return;
    case PAINTER_WIRE_CONTENTS:
        memcpy((uint8_t*)painter->grid.contents + from, at + from, to - from);
        return;
    case PAINTER_WIRE_NODES:
        read_nodes(painter, at, from, to);
        return;
    case PAINTER_WIRE_ELEMENTS:
        read_elements(painter, at, map, from, to);
        return;
    case PAINTER_WIRE_PAINTS:
        memset((uint8_t*)painter->element_paints + from, 0, to - from);
        return;
    case PAINTER_WIRE_OCCLUDERS:
        read_occluders(painter, at, self->occluder_bytes);
        return;
    case PAINTER_WIRE_SECTIONS:
        break;
    }
    assert(0 && "no such section");
}

void
PainterWireReader_Read(
    struct PainterWireReader* self,
    struct Painter* painter,
    struct ToriDraw_WireMap const* map,
    uint32_t units)
{
    int which;
    uint32_t from;
    uint32_t to;

    assert(self);
    assert(painter);
    assert(map);
    while( ToriDraw_WireSectionsNext(
        self->sections, PAINTER_WIRE_SECTIONS, &self->cursor, &units, &which, &from, &to) )
        read_section(self, painter, map, which, from, to);
}

#if !defined(NDEBUG)
/* Every element a tile reaches names a live one. */
static void
painter_wire_audit(struct Painter* painter)
{
    for( int t = 1; t < painter->grid.content_count; t++ )
    {
        struct GridContent const* const tile = &painter->grid.contents[t];
        PainterIndex const slots[] = {
            tile->wall_a, tile->wall_b, tile->wall_decor_a, tile->wall_decor_b
        };

        for( int k = 0; k < 4; k++ )
            if( slots[k] >= 0 )
                assert((int)*painter_wire_entity(&painter->elements[slots[k]]) >= 0);
        for( int at = tile->ground_decor; at >= 0;
             at = painter->elements[at]._ground_decor.prev_slot )
            assert(painter->elements[at]._ground_decor.entity >= 0);
        for( int32_t n = tile->scenery_head; n != -1; n = painter->scenery_pool[n].next )
        {
            uint32_t const* const entity =
                painter_wire_entity(&painter->elements[painter->scenery_pool[n].element_idx]);

            assert(!entity || (int)*entity >= 0);
        }
    }
}
#endif

void
PainterWireReader_End(
    struct PainterWireReader const* self,
    struct Painter* painter)
{
    int const* head;

    assert(self);
    assert(painter);
    head = self->head;
    painter->grid.content_count = head[WIRE_CONTENT_COUNT];
    painter->grid.static_content_count = head[WIRE_CONTENT_COUNT];
    painter->scenery_pool_count = head[WIRE_NODE_COUNT];
    painter->static_scenery_pool_count = head[WIRE_STATIC_NODE_COUNT];
    painter->element_count = head[WIRE_ELEMENT_COUNT];
    painter->static_element_count = head[WIRE_STATIC_ELEMENT_COUNT];
    painter->static_generation = (uint32_t)head[WIRE_STATIC_GENERATION];
    painter->level_mask = (uint8_t)head[WIRE_LEVEL_MASK];
    painter->min_level = (uint8_t)head[WIRE_MIN_LEVEL];
    painter->draw_distance = head[WIRE_DRAW_DISTANCE];
    painter->suppress_slot_registration = head[WIRE_SUPPRESS_SLOTS];
#if !defined(NDEBUG)
    painter_wire_audit(painter);
#endif
}

#include "zone_geometry.h"

#include "mem/torirs_mem.h"
#include "toridraw_face_infos.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "toridraw_shared_model.h"

#include <assert.h>
#include <string.h>

/* An array starts where every kernel may load it (TORIDRAW_VERTEX_ARRAY_ALIGN). */
#define ZG_ALIGN 8u

/* One block being sized (base NULL) or written. */
struct ZG_Out
{
    uint8_t* base;
    uint32_t at;
};

static uint32_t
zg_put(
    struct ZG_Out* out,
    void const* bytes,
    size_t size)
{
    uint32_t at;

    if( !bytes || size == 0 )
        return 0;
    at = (out->at + (ZG_ALIGN - 1u)) & ~(ZG_ALIGN - 1u);
    assert(at + size <= UINT32_MAX);
    if( out->base )
    {
        memset(out->base + out->at, 0, at - out->at);
        memcpy(out->base + at, bytes, size);
    }
    out->at = at + (uint32_t)size;
    return at;
}

/* Room for a record whose fields are known only once what it names is put. */
static uint32_t
zg_reserve(
    struct ZG_Out* out,
    size_t size)
{
    uint32_t const at = (out->at + (ZG_ALIGN - 1u)) & ~(ZG_ALIGN - 1u);

    if( out->base )
        memset(out->base + out->at, 0, at + size - out->at);
    out->at = at + (uint32_t)size;
    return at;
}

static void
zg_set(
    struct ZG_Out* out,
    uint32_t at,
    void const* bytes,
    size_t size)
{
    if( out->base )
        memcpy(out->base + at, bytes, size);
}

/* Pointer -> offset of what this zone already holds: placements lit alike
 * share one block of colours in the scene, and here. Keys -> reference index
 * goes through the same table. */
struct ZG_Seen
{
    uint64_t* keys;
    uint32_t* values;
    uint32_t mask;
};

static uint32_t*
zg_seen(
    struct ZG_Seen* seen,
    uint64_t key)
{
    uint64_t const h = key * 0x9e3779b97f4a7c15ull;
    uint32_t at = (uint32_t)(h >> 32) & seen->mask;

    assert(key != 0);
    while( seen->keys[at] && seen->keys[at] != key )
        at = (at + 1u) & seen->mask;
    seen->keys[at] = key;
    return &seen->values[at];
}

#define ZG_FACES(m) ((size_t)(m)->face_count)
#define ZG_TEXTURED(m) ((size_t)(m)->textured_face_count)

/* The face arrays placements share (TORIDRAW_SHARED_FACE_FIELDS), by side. */
static void
zg_put_faces(
    struct ZG_Out* shape_out,
    struct ZG_Out* look_out,
    struct ToriDraw_Model const* m,
    struct ZoneGeometry_Shape* shape,
    struct ZoneGeometry_Look* look)
{
    size_t const f = ZG_FACES(m);
    size_t const t = ZG_TEXTURED(m);

    shape->face_indices_a = zg_put(shape_out, m->face_indices_a, f * sizeof(*m->face_indices_a));
    shape->face_indices_b = zg_put(shape_out, m->face_indices_b, f * sizeof(*m->face_indices_b));
    shape->face_indices_c = zg_put(shape_out, m->face_indices_c, f * sizeof(*m->face_indices_c));
    shape->face_priorities =
        zg_put(shape_out, m->face_priorities, ZoneGeometry_PriorityBytes(m->face_count));
    shape->face_alphas = zg_put(shape_out, m->face_alphas, f * sizeof(*m->face_alphas));
    shape->face_z_offsets = zg_put(shape_out, m->face_z_offsets, f * sizeof(*m->face_z_offsets));
    look->face_colors = zg_put(look_out, m->face_colors, f * sizeof(*m->face_colors));
    look->face_textures = zg_put(look_out, m->face_textures, f * sizeof(*m->face_textures));
    look->textured_p_coordinate =
        zg_put(look_out, m->textured_p_coordinate, t * sizeof(*m->textured_p_coordinate));
    look->textured_m_coordinate =
        zg_put(look_out, m->textured_m_coordinate, t * sizeof(*m->textured_m_coordinate));
    look->textured_n_coordinate =
        zg_put(look_out, m->textured_n_coordinate, t * sizeof(*m->textured_n_coordinate));
    look->texture_render_types =
        zg_put(look_out, m->texture_render_types, t * sizeof(*m->texture_render_types));
    look->face_texture_coords =
        zg_put(look_out, m->face_texture_coords, f * sizeof(*m->face_texture_coords));
}

static void
zg_shape_head(
    struct ToriDraw_Model const* m,
    struct ZoneGeometry_Shape* shape)
{
    memset(shape, 0, sizeof(*shape));
    shape->flags = m->flags;
    shape->tile_sort_kernel = m->tile_sort_kernel;
    shape->model_priority = m->model_priority;
    shape->has_bounds = m->has_bounds_cylinder;
    shape->vertex_count = m->vertex_count;
    shape->face_count = m->face_count;
    shape->textured_face_count = m->textured_face_count;
    shape->bounds = m->bounds_cylinder;
    shape->info_flags = m->face_infos.flags & TORIDRAW_FACEINFOS_ANY_MASK;
}

static void
zg_put_vertices(
    struct ZG_Out* out,
    struct ToriDraw_Model const* m,
    struct ZoneGeometry_Shape* shape)
{
    size_t const n = (size_t)m->vertex_count * sizeof(*m->vertices_x);

    shape->vertices_x = zg_put(out, m->vertices_x, n);
    shape->vertices_y = zg_put(out, m->vertices_y, n);
    shape->vertices_z = zg_put(out, m->vertices_z, n);
}

static void
zg_put_infos(
    struct ZG_Out* out,
    struct ToriDraw_Model const* m,
    struct ZoneGeometry_Shape* shape)
{
    shape->face_infos = zg_put(
        out,
        m->face_infos.words,
        (size_t)ToriDraw_FaceInfosWordCount((uint32_t)m->face_count) * sizeof(uint32_t));
}

static void
zg_put_colours(
    struct ZG_Out* out,
    struct ToriDraw_Model const* m,
    struct ZoneGeometry_Look* look)
{
    size_t const n = ZG_FACES(m) * sizeof(*m->face_colors_a);

    look->face_colors_a = zg_put(out, m->face_colors_a, n);
    look->face_colors_b = zg_put(out, m->face_colors_b, n);
    look->face_colors_c = zg_put(out, m->face_colors_c, n);
}

/* What an element's model shares with others: its key (0 none), and for lent
 * faces the set's own view (its faces, rest vertices and face types). */
static int64_t
zg_template_of(
    struct ToriDraw_SceneElement const* el,
    struct ToriDraw_Model* view)
{
    if( el->model.kind == TORIDRAWMK_MODEL_SHARED )
    {
        *view = el->model.u.shared->base;
        return el->model.u.shared->key;
    }
    if( el->model.kind == TORIDRAWMK_MODEL_LENT_FACES )
    {
        ToriDraw_ModelLentFacesTemplate(el->model.u.lent, view);
        /* Apart from a prototype of the same loc: the two stores' keys. */
        return ToriDraw_ModelLentFacesKey(el->model.u.lent) ^ (int64_t)0x4c454e5400000000ll;
    }
    return 0;
}

static void
zg_put_zone(
    struct ZG_Out* shape_out,
    struct ZG_Out* look_out,
    struct ZG_Seen* seen,
    struct ToriDraw_Scene* scene,
    int zone_x,
    int zone_z,
    int const* elements,
    int element_count,
    int* skipped)
{
    struct ZoneGeometry_Head head = { 0 };
    struct ZoneGeometry_Head look_head = { 0 };
    int written = 0;

    memset(seen->keys, 0, ((size_t)seen->mask + 1u) * sizeof(*seen->keys));
    *skipped = 0;
    (void)zg_reserve(shape_out, sizeof(head));
    (void)zg_reserve(look_out, sizeof(look_head));
    head.magic = ZONE_GEOMETRY_SHAPE_MAGIC;
    look_head.magic = ZONE_GEOMETRY_LOOK_MAGIC;
    head.zone_x = look_head.zone_x = zone_x;
    head.zone_z = look_head.zone_z = zone_z;
    /* A reference an element at most, an element record each. */
    head.refs = zg_reserve(shape_out, (size_t)element_count * sizeof(int64_t));
    head.elements =
        zg_reserve(shape_out, (size_t)element_count * sizeof(struct ZoneGeometry_Element));

    for( int i = 0; i < element_count; i++ )
    {
        struct ToriDraw_SceneElement const* el = ToriDraw_SceneElementGet(scene, elements[i]);
        struct ToriDraw_Model const* m;
        struct ToriDraw_Model view;
        struct ZoneGeometry_Element rec = { 0 };
        struct ZoneGeometry_Shape shape;
        struct ZoneGeometry_Look look = { 0 };
        int64_t key;

        assert(el);
        if( !ToriDraw_ModelKindIsFull(el->model.kind) || el->anim_seq_id >= 0 || el->animation ||
            ToriDraw_ModelColdRead(ToriDraw_ModelRead(el->model))->original_vertices_x )
        {
            (*skipped)++;
            continue;
        }
        m = ToriDraw_ModelRead(el->model);
        rec.ref = -1;
        rec.x = el->world_position.x - zone_x * TORIDRAW_ZONE_UNITS;
        rec.y = el->world_position.y;
        rec.z = el->world_position.z - zone_z * TORIDRAW_ZONE_UNITS;
        rec.yaw = el->world_position.yaw;
        rec.element_id = elements[i];
        key = zg_template_of(el, &view);
        if( key )
        {
            uint32_t* at;

            /* Told from an address by the top bit. */
            assert(key > 0);
            at = zg_seen(seen, (uint64_t)key | 1ull << 63);
            if( !*at )
            {
                zg_set(
                    shape_out,
                    head.refs + (uint32_t)head.ref_count * sizeof(key),
                    &key,
                    sizeof(key));
                *at = (uint32_t)++head.ref_count;
            }
            rec.ref = (int32_t)*at - 1;
        }
        if( el->model.kind != TORIDRAWMK_MODEL_SHARED )
        {
            zg_shape_head(m, &shape);
            rec.model = zg_reserve(shape_out, sizeof(shape));
            rec.look = zg_reserve(look_out, sizeof(look));
            if( key && m->vertices_x == view.vertices_x )
                shape.from_template |= ZONE_GEOMETRY_VERTICES_FROM_TEMPLATE;
            else
                zg_put_vertices(shape_out, m, &shape);
            if( key && m->face_infos.words && m->face_infos.words == view.face_infos.words )
                shape.from_template |= ZONE_GEOMETRY_INFOS_FROM_TEMPLATE;
            else
                zg_put_infos(shape_out, m, &shape);
            if( m->face_colors_a )
            {
                uint32_t* at = zg_seen(seen, (uint64_t)(uintptr_t)m->face_colors_a);

                if( *at )
                {
                    /* One block: a, b and c follow each other alike. */
                    struct ZoneGeometry_Look const* first =
                        look_out->base ? (void const*)(look_out->base + *at) : NULL;

                    if( first )
                    {
                        look.face_colors_a = first->face_colors_a;
                        look.face_colors_b = first->face_colors_b;
                        look.face_colors_c = first->face_colors_c;
                    }
                }
                else
                {
                    zg_put_colours(look_out, m, &look);
                    *at = rec.look;
                }
            }
            if( !key )
                zg_put_faces(shape_out, look_out, m, &shape, &look);
            zg_set(shape_out, rec.model, &shape, sizeof(shape));
            zg_set(look_out, rec.look, &look, sizeof(look));
        }
        zg_set(shape_out, head.elements + (uint32_t)written * sizeof(rec), &rec, sizeof(rec));
        written++;
    }
    head.element_count = look_head.element_count = written;
    head.bytes = shape_out->at;
    look_head.bytes = look_out->at;
    zg_set(shape_out, 0, &head, sizeof(head));
    zg_set(look_out, 0, &look_head, sizeof(look_head));
}

static void
zg_blocks_new(
    struct ZoneGeometry_Blocks* blocks,
    struct ZG_Out* shape,
    struct ZG_Out* look)
{
    blocks->shape_bytes = shape->at;
    blocks->look_bytes = look->at;
    blocks->shape = ToriMem_Alloc(ToriMem_Scene(), shape->at);
    assert(blocks->shape);
    blocks->look = ToriMem_Alloc(ToriMem_Scene(), look->at);
    assert(blocks->look);
    *shape = (struct ZG_Out){ .base = blocks->shape };
    *look = (struct ZG_Out){ .base = blocks->look };
}

struct ZoneGeometry_Blocks
ZoneGeometry_WriteZone(
    struct ToriDraw_Scene* scene,
    int zone_x,
    int zone_z,
    int const* elements,
    int element_count)
{
    struct ZoneGeometry_Blocks blocks = { 0 };
    struct ZG_Out shape = { 0 };
    struct ZG_Out look = { 0 };
    struct ZG_Seen seen;
    uint32_t room = 64;

    assert(scene);
    assert(elements);
    assert(element_count >= 0);
    /* A key and a colour block an element, at half full. */
    while( room < (uint32_t)element_count * 4u )
        room *= 2u;
    seen.mask = room - 1u;
    seen.keys = ToriMem_Alloc(ToriMem_Scene(), room * sizeof(*seen.keys));
    assert(seen.keys);
    seen.values = ToriMem_Alloc(ToriMem_Scene(), room * sizeof(*seen.values));
    assert(seen.values);
    for( int pass = 0; pass < 2; pass++ )
    {
        if( pass )
            zg_blocks_new(&blocks, &shape, &look);
        memset(seen.values, 0, room * sizeof(*seen.values));
        zg_put_zone(
            &shape, &look, &seen, scene, zone_x, zone_z, elements, element_count, &blocks.skipped);
    }
    assert(shape.at == blocks.shape_bytes);
    assert(look.at == blocks.look_bytes);
    ToriMem_Free(ToriMem_Scene(), seen.keys);
    ToriMem_Free(ToriMem_Scene(), seen.values);
    return blocks;
}

int
ZoneGeometry_WriteTemplate(
    struct ToriDraw_Scene* scene,
    int element,
    int64_t* key,
    struct ZoneGeometry_Blocks* out)
{
    struct ToriDraw_SceneElement const* el = ToriDraw_SceneElementGet(scene, element);
    struct ToriDraw_Model view;
    struct ZG_Out shape_out = { 0 };
    struct ZG_Out look_out = { 0 };

    assert(el);
    assert(key);
    *key = zg_template_of(el, &view);
    if( !*key )
        return 0;
    if( !out )
        return 1;
    memset(out, 0, sizeof(*out));
    for( int pass = 0; pass < 2; pass++ )
    {
        struct ZoneGeometry_Head head = { .magic = ZONE_GEOMETRY_SHAPE_MAGIC };
        struct ZoneGeometry_Head look_head = { .magic = ZONE_GEOMETRY_LOOK_MAGIC };
        struct ZoneGeometry_Shape shape;
        struct ZoneGeometry_Look look = { 0 };

        if( pass )
            zg_blocks_new(out, &shape_out, &look_out);
        (void)zg_reserve(&shape_out, sizeof(head));
        (void)zg_reserve(&look_out, sizeof(look_head));
        head.model = zg_reserve(&shape_out, sizeof(shape));
        look_head.model = zg_reserve(&look_out, sizeof(look));
        zg_shape_head(&view, &shape);
        zg_put_vertices(&shape_out, &view, &shape);
        zg_put_infos(&shape_out, &view, &shape);
        zg_put_faces(&shape_out, &look_out, &view, &shape, &look);
        /* A prototype is lit whole; a face set's colours are its placements'. */
        if( el->model.kind == TORIDRAWMK_MODEL_SHARED )
            zg_put_colours(&look_out, &view, &look);
        head.bytes = shape_out.at;
        look_head.bytes = look_out.at;
        zg_set(&shape_out, 0, &head, sizeof(head));
        zg_set(&look_out, 0, &look_head, sizeof(look_head));
        zg_set(&shape_out, head.model, &shape, sizeof(shape));
        zg_set(&look_out, look_head.model, &look, sizeof(look));
    }
    return 1;
}

void
ZoneGeometry_Free(struct ZoneGeometry_Blocks* blocks)
{
    if( !blocks )
        return;
    ToriMem_Free(ToriMem_Scene(), blocks->shape);
    ToriMem_Free(ToriMem_Scene(), blocks->look);
    memset(blocks, 0, sizeof(*blocks));
}

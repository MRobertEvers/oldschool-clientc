/*
 * Model decode parts: the readers every model form is assembled from.
 *
 * OWNED BY THE MODEL AREA AGENT. Moved, not rewritten, from the four
 * pre-forms decoders in src/datatypes/model.c (decode_ob2, decode_ob3,
 * decode_version2__osrs_extended, decode_version3__osrs_material): each part
 * is the loop those decoders had in common, with its `RSCache_Buffer*At`
 * reads replaced by the bounded reads below. No part takes a parameter that
 * selects between layouts; where two decoders differed, there are two parts.
 */

#include "model_parts.h"

#include "../../datatypes/model.h"
#include "../../rscache_alloc.h"
#include "model_forms.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* ------------------------------------------------------- bounded reads --- */
/*
 * The `*At` readers, bounded by `b->size`. They advance the cursor by the
 * read's width whether or not it fit -- so the cursor arithmetic the old
 * decoders asserted on still holds -- and return 0 for a read that did not.
 * Every caller tests `b->short_read` once, at the end.
 */

static struct model_bytes
model_bytes_init(
    const uint8_t* data,
    int size)
{
    struct model_bytes b;
    b.data = data;
    b.size = size;
    b.short_read = false;
    return b;
}

static bool
model_bytes_fits(
    struct model_bytes* b,
    int offset,
    int width)
{
    if( offset < 0 || offset > b->size - width )
    {
        b->short_read = true;
        return false;
    }
    return true;
}

static int
model_g1(
    struct model_bytes* b,
    int* offset)
{
    int at = *offset;
    *offset += 1;
    if( !model_bytes_fits(b, at, 1) )
        return 0;
    return b->data[at] & 0xff;
}

static int
model_g2(
    struct model_bytes* b,
    int* offset)
{
    int at = *offset;
    *offset += 2;
    if( !model_bytes_fits(b, at, 2) )
        return 0;
    return ((b->data[at] << 8) | b->data[at + 1]) & 0xffff;
}

/** Big-endian 3-byte unsigned read -- the reference's `readMedium`. Only the
 *  OB3 complex texture scale block uses it (format version 14 and 15). */
static int
model_g3(
    struct model_bytes* b,
    int* offset)
{
    int at = *offset;
    *offset += 3;
    if( !model_bytes_fits(b, at, 3) )
        return 0;
    return ((int)b->data[at] << 16) | ((int)b->data[at + 1] << 8) | (int)b->data[at + 2];
}

static int
model_g4(
    struct model_bytes* b,
    int* offset)
{
    int at = *offset;
    *offset += 4;
    if( !model_bytes_fits(b, at, 4) )
        return 0;
    return (int)((uint32_t)b->data[at] << 24 | (uint32_t)b->data[at + 1] << 16 |
                 (uint32_t)b->data[at + 2] << 8 | (uint32_t)b->data[at + 3]);
}

/** Shortsmart: 1 byte over [-64, 63] when the first byte is < 128, else 2. */
static int
model_gsmart(
    struct model_bytes* b,
    int* offset)
{
    if( !model_bytes_fits(b, *offset, 1) )
    {
        *offset += 1;
        return 0;
    }
    if( b->data[*offset] < 128 )
        return model_g1(b, offset) - 64;
    return model_g2(b, offset) - 0xC000;
}

/* ------------------------------------------------------------ allocation --- */
/*
 * Allocation failure is an assertion (top-level CLAUDE.md). A zero-byte
 * request may legitimately come back NULL, so only a non-zero one is asserted:
 * the arrays are allocated with the same calls the pre-forms decoders made, so
 * a zero-length array is NULL or not exactly when it was before.
 */

static void*
model_alloc(size_t size)
{
    void* p = RSCACHE_MALLOC(size);
    assert(p || size == 0);
    return p;
}

static void*
model_alloc_zero(
    size_t count,
    size_t size)
{
    void* p = RSCACHE_CALLOC(count, size);
    assert(p || count == 0 || size == 0);
    return p;
}

static struct RSCache_Model*
model_new_empty(void)
{
    struct RSCache_Model* model = (struct RSCache_Model*)RSCACHE_MALLOC(sizeof(struct RSCache_Model));
    assert(model);
    memset(model, 0, sizeof(struct RSCache_Model));
    return model;
}

/* ----------------------------------------------------- provenance capture --- */
/*
 * Record what a decode is about to throw away. Every one is a no-op when `prov`
 * is NULL, which is the client's path -- the cost of being able to re-encode is
 * paid only by callers that ask.
 *
 * A capture copies bytes the decode itself reads, so it is in bounds whenever
 * the decode is; it is bounded anyway and latches like a read.
 */

static void
model_prov_header(
    struct RSCache_ModelProvenance* prov,
    const struct RSCache_ModelForm* form,
    const struct model_trailer* t,
    int flag_count)
{
    /* null-sentinel: NULL is the client's path: no provenance captured */
    if( !prov )
        return;
    assert(flag_count <= RSCACHE_MODEL_HEADER_FLAG_MAX);

    prov->format = form->format;
    prov->form = form;
    prov->vertex_count = t->vertex_count;
    prov->face_count = t->face_count;
    prov->textured_face_count = t->textured_face_count;
    prov->header_flag_count = flag_count;
    for( int i = 0; i < flag_count; i++ )
        prov->header_flags[i] = (uint8_t)t->flags[i];
}

/** Drop anything captured so far, for the fall-through to another form. */
static void
model_prov_reset(struct RSCache_ModelProvenance* prov)
{
    /* null-sentinel: NULL is the client's path: no provenance captured */
    if( !prov )
        return;

    RSCACHE_FREE(prov->face_index_types);
    RSCACHE_FREE(prov->face_info_bytes);
    RSCACHE_FREE(prov->tail);
    RSCACHE_FREE(prov->mapping);
    memset(prov, 0, sizeof(*prov));
}

/** Copy `count` bytes at `from` into a fresh array at `*out`. */
static void
model_prov_bytes(
    struct model_bytes* b,
    uint8_t** out,
    int from,
    int count)
{
    assert(out);
    if( count <= 0 )
        return;
    if( !model_bytes_fits(b, from, count) )
        return;

    uint8_t* copy = (uint8_t*)model_alloc((size_t)count);
    memcpy(copy, b->data + from, (size_t)count);
    *out = copy;
}

/**
 * Capture `[pre_from, pre_to)` followed by `[post_from, post_to)` as the
 * opaque tail: the bytes no section of the form decodes, by position. A form
 * with nothing in front of its decoded last section passes an empty first
 * range. Capturing whatever is there means a model carrying sections nobody
 * has identified still round-trips.
 */
static void
model_prov_tail2(
    struct model_bytes* b,
    struct RSCache_ModelProvenance* prov,
    int pre_from,
    int pre_to,
    int post_from,
    int post_to)
{
    /* null-sentinel: NULL is the client's path: no provenance captured */
    if( !prov )
        return;
    int pre = pre_to > pre_from ? pre_to - pre_from : 0;
    int post = post_to > post_from ? post_to - post_from : 0;
    if( pre + post == 0 )
        return;
    if( (pre > 0 && !model_bytes_fits(b, pre_from, pre)) ||
        (post > 0 && !model_bytes_fits(b, post_from, post)) )
        return;

    uint8_t* copy = (uint8_t*)model_alloc((size_t)(pre + post));
    if( pre > 0 )
        memcpy(copy, b->data + pre_from, (size_t)pre);
    if( post > 0 )
        memcpy(copy + pre, b->data + post_from, (size_t)post);
    prov->tail = copy;
    prov->tail_size = pre + post;
}

/** Capture `[from, to)` as the opaque tail (`to` is where the trailer
 *  begins). */
static void
model_prov_tail(
    struct model_bytes* b,
    struct RSCache_ModelProvenance* prov,
    int from,
    int to)
{
    model_prov_tail2(b, prov, from, from, from, to);
}

/**
 * The sections a trailer lays out lie in front of it. A body whose own
 * arithmetic runs into (or past) the trailer at `trailer_at` is not a model
 * of this layout: its reads would take counts and flags for data. The
 * pre-forms decoders accepted such a file as long as every read stayed
 * inside the buffer; the forms reject it, which is also what lets a stamped
 * form and OB2 be told apart by arithmetic (model_sets.c).
 */
static void
model_part_body_fits(
    struct model_bytes* b,
    int end,
    int trailer_at)
{
    if( end > trailer_at )
        b->short_read = true;
}

/* --------------------------------------------------------------- trailers --- */
/*
 * Three trailer shapes: 18 bytes (5 flags, 4 byte counts), 23 (6 flags, 5
 * counts, then the stamp) and 26 (7 flags, 6 counts, then the stamp). The
 * forms name the entries; the shapes are all a reader knows.
 */

static void
model_trailer_read(
    struct model_bytes* b,
    struct model_trailer* t,
    int trailer_size,
    int flag_count,
    int count_count)
{
    memset(t, 0, sizeof(*t));
    int offset = b->size - trailer_size;
    t->vertex_count = model_g2(b, &offset);
    t->face_count = model_g2(b, &offset);
    t->textured_face_count = model_g1(b, &offset);
    for( int i = 0; i < flag_count; i++ )
        t->flags[i] = model_g1(b, &offset);
    for( int i = 0; i < count_count; i++ )
        t->counts[i] = model_g2(b, &offset);
}

static void
model_part_trailer18_read(
    struct model_bytes* b,
    struct model_trailer* t)
{
    model_trailer_read(b, t, 18, 5, 4);
}

static void
model_part_trailer23_read(
    struct model_bytes* b,
    struct model_trailer* t)
{
    model_trailer_read(b, t, 23, 6, 5);
}

static void
model_part_trailer26_read(
    struct model_bytes* b,
    struct model_trailer* t)
{
    model_trailer_read(b, t, 26, 7, 6);
}

/* --------------------------------------------------------- section orders --- */

/**
 * Order A (OB2, ext): vertex flags, face index types, [priorities],
 * [face skins], [face infos], vertex skins, [alphas], index deltas, colours,
 * texture p/m/n, X, Y, Z.
 *
 * The vertex skin section's width is the one thing the two order-A layouts
 * size differently (one byte per vertex behind a flag in OB2, a byte count in
 * the trailer in ext), so it is passed as a width.
 */
static void
model_part_layout_order_a(
    struct model_layout* L,
    const struct model_trailer* t,
    bool has_priorities,
    bool has_face_skins,
    bool has_face_infos,
    int vertex_skin_bytes,
    bool has_alphas,
    int face_index_bytes,
    int x_bytes,
    int y_bytes,
    int z_bytes)
{
    int vc = t->vertex_count;
    int fc = t->face_count;
    int at = 0;

    memset(L, 0, sizeof(*L));
    L->vertex_flags = at;
    at += vc;
    L->face_index_types = at;
    at += fc;
    L->face_priorities = at;
    if( has_priorities )
        at += fc;
    L->face_skins = at;
    if( has_face_skins )
        at += fc;
    L->face_infos = at;
    if( has_face_infos )
        at += fc;
    L->vertex_skins = at;
    at += vertex_skin_bytes;
    L->face_alphas = at;
    if( has_alphas )
        at += fc;
    L->face_index_data = at;
    at += face_index_bytes;
    L->face_colors = at;
    at += fc * 2;
    L->texture_mapping = at;
    at += t->textured_face_count * 6;
    L->vertex_x = at;
    at += x_bytes;
    L->vertex_y = at;
    at += y_bytes;
    L->vertex_z = at;
    at += z_bytes;
    L->end = at;
}

/**
 * Order B (OB3, mat): render types, vertex flags, [face infos], face index
 * types, [priorities], [face skins], vertex skins, [alphas], index deltas,
 * [face textures], texture coordinates, colours, X, Y, Z. The texture mapping
 * blocks follow `end`; their widths are the form's.
 */
static void
model_part_layout_order_b(
    struct model_layout* L,
    const struct model_trailer* t,
    bool has_face_infos,
    bool has_priorities,
    bool has_face_skins,
    int vertex_skin_bytes,
    bool has_alphas,
    int face_index_bytes,
    bool has_face_textures,
    int texture_coord_bytes,
    int x_bytes,
    int y_bytes,
    int z_bytes)
{
    int vc = t->vertex_count;
    int fc = t->face_count;
    int at = 0;

    memset(L, 0, sizeof(*L));
    L->render_types = at;
    at += t->textured_face_count;
    L->vertex_flags = at;
    at += vc;
    L->face_infos = at;
    if( has_face_infos )
        at += fc;
    L->face_index_types = at;
    at += fc;
    L->face_priorities = at;
    if( has_priorities )
        at += fc;
    L->face_skins = at;
    if( has_face_skins )
        at += fc;
    L->vertex_skins = at;
    at += vertex_skin_bytes;
    L->face_alphas = at;
    if( has_alphas )
        at += fc;
    L->face_index_data = at;
    at += face_index_bytes;
    L->face_textures = at;
    if( has_face_textures )
        at += fc * 2;
    L->texture_coords = at;
    at += texture_coord_bytes;
    L->face_colors = at;
    at += fc * 2;
    L->texture_mapping = at;
    L->vertex_x = at;
    at += x_bytes;
    L->vertex_y = at;
    at += y_bytes;
    L->vertex_z = at;
    at += z_bytes;
    L->end = at;
}

/* ------------------------------------------------------------- vertices --- */

/** Vertex positions: a flag byte per vertex naming which axes carry a
 *  shortsmart delta, each axis in its own stream. Into preallocated arrays. */
static void
model_part_vertices_read(
    struct model_bytes* b,
    struct RSCache_Model* model,
    const struct model_layout* L)
{
    int flags_offset = L->vertex_flags;
    int x_offset = L->vertex_x;
    int y_offset = L->vertex_y;
    int z_offset = L->vertex_z;

    int previous_x = 0;
    int previous_y = 0;
    int previous_z = 0;

    for( int i = 0; i < model->vertex_count; i++ )
    {
        int vertex_flags = model_g1(b, &flags_offset);
        int dx = 0;
        int dy = 0;
        int dz = 0;

        if( (vertex_flags & 1) != 0 )
            dx = model_gsmart(b, &x_offset);
        if( (vertex_flags & 2) != 0 )
            dy = model_gsmart(b, &y_offset);
        if( (vertex_flags & 4) != 0 )
            dz = model_gsmart(b, &z_offset);

        model->vertices_x[i] = previous_x + dx;
        model->vertices_y[i] = previous_y + dy;
        model->vertices_z[i] = previous_z + dz;
        previous_x = model->vertices_x[i];
        previous_y = model->vertices_y[i];
        previous_z = model->vertices_z[i];
    }
}

/** `count` bytes, one per vertex or face, into `dst`. Priorities, alphas, face
 *  and vertex skins, and the order-B face infos are all this. */
static void
model_part_u8_column_read(
    struct model_bytes* b,
    uint8_t* dst,
    int count,
    int offset)
{
    for( int i = 0; i < count; i++ )
        dst[i] = (uint8_t)model_g1(b, &offset);
}

/** Face colours: a u16 per face. */
static void
model_part_colors_read(
    struct model_bytes* b,
    struct RSCache_Model* model,
    int offset)
{
    for( int i = 0; i < model->face_count; i++ )
        model->face_colors[i] = (uint16_t)model_g2(b, &offset);
}

/**
 * Animaya (skeletal) skins: per vertex a group count, then that many
 * (group, scale) byte pairs. Read from where the vertex bone bytes end, in
 * the same section. Allocates the three arrays.
 */
static void
model_part_animaya_read(
    struct model_bytes* b,
    struct RSCache_Model* model,
    int offset)
{
    int vertex_count = model->vertex_count;

    model->animaya_vertex_count = vertex_count;
    model->animaya_group_counts = (uint8_t*)model_alloc_zero((size_t)vertex_count, sizeof(uint8_t));
    model->animaya_groups = (uint8_t**)model_alloc_zero((size_t)vertex_count, sizeof(uint8_t*));
    model->animaya_scales = (uint8_t**)model_alloc_zero((size_t)vertex_count, sizeof(uint8_t*));

    for( int i = 0; i < vertex_count; ++i )
    {
        int group_count = model_g1(b, &offset);
        model->animaya_group_counts[i] = (uint8_t)group_count;
        if( group_count > 0 )
        {
            model->animaya_groups[i] = (uint8_t*)model_alloc((size_t)group_count);
            model->animaya_scales[i] = (uint8_t*)model_alloc((size_t)group_count);
        }
        for( int j = 0; j < group_count; ++j )
        {
            model->animaya_groups[i][j] = (uint8_t)model_g1(b, &offset);
            model->animaya_scales[i][j] = (uint8_t)model_g1(b, &offset);
        }
    }
}

/* --------------------------------------------------------- face indices --- */
/*
 * Each face reuses the previous face's indices under one of four schemes:
 *   1  three deltas, from the previous face's last index;
 *   2  (a, c_prev, c_prev + d);  3  (c_prev, b, c_prev + d);
 *   4  (b_prev, a_prev, c_prev + d).
 * Two readers because the two decoder families disagreed on a face whose type
 * byte is none of those (never seen in any cache): OB2 repeats the previous
 * triangle, the others leave the face at (0, 0, 0).
 */

/** OB2: an unknown type repeats the previous face's triangle. */
static void
model_part_face_indices_read_repeat(
    struct model_bytes* b,
    struct RSCache_Model* model,
    const struct model_layout* L)
{
    int offset = L->face_index_data;
    int types_offset = L->face_index_types;
    int previous_1 = 0;
    int previous_2 = 0;
    int previous_3 = 0;
    int previous_3_copy = 0;

    for( int i = 0; i < model->face_count; i++ )
    {
        int type = model_g1(b, &types_offset);

        if( type == 1 )
        {
            previous_1 = model_gsmart(b, &offset) + previous_3;
            previous_2 = model_gsmart(b, &offset) + previous_1;
            previous_3 = model_gsmart(b, &offset) + previous_2;
            previous_3_copy = previous_3;
        }
        else if( type == 2 )
        {
            previous_2 = previous_3;
            previous_3 = model_gsmart(b, &offset) + previous_3_copy;
            previous_3_copy = previous_3;
        }
        else if( type == 3 )
        {
            previous_1 = previous_3;
            previous_3 = model_gsmart(b, &offset) + previous_3_copy;
            previous_3_copy = previous_3;
        }
        else if( type == 4 )
        {
            int temp = previous_1;
            previous_1 = previous_2;
            previous_2 = temp;
            previous_3 = model_gsmart(b, &offset) + previous_3_copy;
            previous_3_copy = previous_3;
        }

        model->face_indices_a[i] = previous_1;
        model->face_indices_b[i] = previous_2;
        model->face_indices_c[i] = previous_3;
    }
}

/** OB3/ext/mat: an unknown type leaves the face as allocated (zeroed). */
static void
model_part_face_indices_read(
    struct model_bytes* b,
    struct RSCache_Model* model,
    const struct model_layout* L)
{
    int offset = L->face_index_data;
    int types_offset = L->face_index_types;
    int previous_1 = 0;
    int previous_2 = 0;
    int previous_3 = 0;
    int previous_3_copy = 0;

    for( int i = 0; i < model->face_count; ++i )
    {
        int type = model_g1(b, &types_offset);

        if( type == 1 )
        {
            previous_1 = model_gsmart(b, &offset) + previous_3_copy;
            previous_2 = model_gsmart(b, &offset) + previous_1;
            previous_3 = model_gsmart(b, &offset) + previous_2;
            previous_3_copy = previous_3;
            model->face_indices_a[i] = previous_1;
            model->face_indices_b[i] = previous_2;
            model->face_indices_c[i] = previous_3;
        }

        if( type == 2 )
        {
            previous_2 = previous_3;
            previous_3 = model_gsmart(b, &offset) + previous_3_copy;
            previous_3_copy = previous_3;
            model->face_indices_a[i] = previous_1;
            model->face_indices_b[i] = previous_2;
            model->face_indices_c[i] = previous_3;
        }

        if( type == 3 )
        {
            previous_1 = previous_3;
            previous_3 = model_gsmart(b, &offset) + previous_3_copy;
            previous_3_copy = previous_3;
            model->face_indices_a[i] = previous_1;
            model->face_indices_b[i] = previous_2;
            model->face_indices_c[i] = previous_3;
        }

        if( type == 4 )
        {
            int swapped = previous_1;
            previous_1 = previous_2;
            previous_2 = swapped;
            previous_3 = model_gsmart(b, &offset) + previous_3_copy;
            previous_3_copy = previous_3;
            model->face_indices_a[i] = previous_1;
            model->face_indices_b[i] = swapped;
            model->face_indices_c[i] = previous_3;
        }
    }
}

/* ------------------------------------------------------ texture columns --- */

/** Order-B texture render types, at the head of the file. Counts the simple
 *  (0), complex (1..3) and cube (2) triangles. Allocates the array. */
static void
model_part_render_types_read(
    struct model_bytes* b,
    struct RSCache_Model* model,
    int* out_simple,
    int* out_complex,
    int* out_cube)
{
    int tc = model->textured_face_count;
    int offset = 0;

    *out_simple = 0;
    *out_complex = 0;
    *out_cube = 0;

    model->texture_render_types = (uint8_t*)model_alloc((size_t)tc * sizeof(uint8_t));
    for( int i = 0; i < tc; ++i )
    {
        uint8_t type = (uint8_t)model_g1(b, &offset);
        model->texture_render_types[i] = type;
        if( type == 0 )
            ++*out_simple;
        if( type >= 1 && type <= 3 )
            ++*out_complex;
        if( type == 2 )
            ++*out_cube;
    }
}

/** Order-B face textures (u16 + 1 per face) and, for a textured face when the
 *  coordinate array exists, its coordinate byte (+ 1). A coordinate at or past
 *  the triangle count names a triangle that is not there -- the reference
 *  client indexes its p/m/n arrays with it and throws -- so it rejects the
 *  file, as the order-A settle does (F2). */
static void
model_part_face_textures_read(
    struct model_bytes* b,
    struct RSCache_Model* model,
    const struct model_layout* L)
{
    int textures_offset = L->face_textures;
    int coords_offset = L->texture_coords;

    for( int i = 0; i < model->face_count; ++i )
    {
        model->face_textures[i] = (int16_t)(model_g2(b, &textures_offset) - 1);
        if( model->face_texture_coords != NULL && model->face_textures[i] != -1 )
        {
            model->face_texture_coords[i] = (int16_t)(model_g1(b, &coords_offset) - 1);
            if( model->face_texture_coords[i] >= model->textured_face_count )
                b->short_read = true;
        }
    }
}

/** Order A: every texture triangle's p/m/n, six bytes each, in order. */
static void
model_part_texture_triangles_read(
    struct model_bytes* b,
    struct RSCache_Model* model,
    int offset)
{
    for( int i = 0; i < model->textured_face_count; i++ )
    {
        model->textured_p_coordinate[i] = (uint16_t)model_g2(b, &offset);
        model->textured_m_coordinate[i] = (uint16_t)model_g2(b, &offset);
        model->textured_n_coordinate[i] = (uint16_t)model_g2(b, &offset);
    }
}

/** Order B: p/m/n for the simple (render type 0) triangles only; the complex
 *  ones' blocks follow and are the form's. */
static void
model_part_simple_texture_triangles_read(
    struct model_bytes* b,
    struct RSCache_Model* model,
    int offset)
{
    for( int i = 0; i < model->textured_face_count; ++i )
    {
        if( (model->texture_render_types[i] & 255) != 0 )
            continue;
        model->textured_p_coordinate[i] = (uint16_t)model_g2(b, &offset);
        model->textured_m_coordinate[i] = (uint16_t)model_g2(b, &offset);
        model->textured_n_coordinate[i] = (uint16_t)model_g2(b, &offset);
    }
}

/**
 * Order-B trailing flag: a byte whose non-zero value introduces ten more
 * (three u16 and a u32), read and discarded. Returns the offset after it.
 * The block lies in front of `limit` (the trailer, or OB3's version byte);
 * one that runs into it rejects the file (model_part_body_fits).
 */
static int
model_part_trailing_flag_skip(
    struct model_bytes* b,
    int offset,
    int limit)
{
    int trailing_flag = model_g1(b, &offset);
    if( trailing_flag != 0 )
    {
        model_g2(b, &offset);
        model_g2(b, &offset);
        model_g2(b, &offset);
        model_g4(b, &offset);
    }
    model_part_body_fits(b, offset, limit);
    return offset;
}

/**
 * faceZOffsets (ext/mat): a gate byte, read only when it is still in front
 * of the trailer at `trailer_at`, and when it is 1, a signed byte per face.
 * Any other gate value is "no offsets", as the reference reads it. Returns
 * the gate (-1 when there was no room for it) for the provenance, which
 * writes it back verbatim; `*offset` is left after what was read. Offsets
 * that run into the trailer reject the file.
 */
static int
model_part_face_z_offsets_read(
    struct model_bytes* b,
    struct RSCache_Model* model,
    int* offset,
    int trailer_at)
{
    if( *offset >= trailer_at )
        return -1;

    int gate = model_g1(b, offset);
    if( gate == 1 )
    {
        model->face_z_offsets = (int8_t*)model_alloc((size_t)model->face_count);
        for( int i = 0; i < model->face_count; ++i )
            model->face_z_offsets[i] = (int8_t)model_g1(b, offset);
        model_part_body_fits(b, *offset, trailer_at);
    }
    return gate;
}

/* ---------------------------------------------------------------- checks --- */

/**
 * face_texture_coords / face_textures are NULL, or have at least one
 * non-(-1) entry: consumers test presence for "has textures". The pre-forms
 * decoders asserted this; it is a property of the data, so a file that breaks
 * it is rejected rather than aborted on.
 */
static bool
model_part_texture_invariant_holds(const struct RSCache_Model* model)
{
    if( model->face_texture_coords != NULL )
    {
        bool found = false;
        for( int i = 0; i < model->face_count && !found; i++ )
            found = model->face_texture_coords[i] != -1;
        if( !found )
            return false;
    }

    if( model->face_textures != NULL )
    {
        bool found = false;
        for( int i = 0; i < model->face_count && !found; i++ )
            found = model->face_textures[i] != -1;
        if( !found )
            return false;
    }
    return true;
}

/** End of every form's decode: a short read rejects the file. */
static struct RSCache_Model*
model_part_finish(
    struct model_bytes* b,
    struct RSCache_Model* model)
{
    if( b->short_read )
    {
        RSCache_ModelFree(model);
        return NULL;
    }
    return model;
}

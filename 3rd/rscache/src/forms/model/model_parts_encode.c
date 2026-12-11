/*
 * Model encode parts.
 *
 * OWNED BY THE MODEL AREA AGENT. Moved from the pre-forms
 * RSCache_ModelEncodeFormat in src/datatypes/model.c, split at every
 * `format == RSCACHE_MODEL_FORMAT_*` test it made: each side of such a test is
 * now its own part, and a form calls the side it is.
 *
 * Each section is built into its own growable buffer and the buffers are then
 * concatenated in the order the layout wants. The trailer carries the byte
 * counts of four to six sections, and building them separately makes those
 * counts the buffers' lengths: no backfilling, no second pass.
 */

#include "model_parts.h"

#include "../../datatypes/model.h"
#include "model_forms.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/** Section order A (OB2, ext). */
static const int MODEL_ORDER_A[] = {
    MODEL_SEC_VERTEX_FLAGS, MODEL_SEC_FACE_INDEX_TYPES, MODEL_SEC_FACE_PRIORITIES,
    MODEL_SEC_FACE_SKINS,   MODEL_SEC_FACE_INFOS,       MODEL_SEC_VERTEX_SKINS,
    MODEL_SEC_FACE_ALPHAS,  MODEL_SEC_FACE_INDEX_DATA,  MODEL_SEC_FACE_COLORS,
    MODEL_SEC_TEXTURE_MAPPING, MODEL_SEC_VERTEX_X,      MODEL_SEC_VERTEX_Y,
    MODEL_SEC_VERTEX_Z,     MODEL_SEC_TAIL,             -1
};

/** Section order B (OB3, mat). */
static const int MODEL_ORDER_B[] = {
    MODEL_SEC_RENDER_TYPES,   MODEL_SEC_VERTEX_FLAGS,    MODEL_SEC_FACE_INFOS,
    MODEL_SEC_FACE_INDEX_TYPES, MODEL_SEC_FACE_PRIORITIES, MODEL_SEC_FACE_SKINS,
    MODEL_SEC_VERTEX_SKINS,   MODEL_SEC_FACE_ALPHAS,     MODEL_SEC_FACE_INDEX_DATA,
    MODEL_SEC_FACE_TEXTURES,  MODEL_SEC_TEXTURE_COORDS,  MODEL_SEC_FACE_COLORS,
    MODEL_SEC_VERTEX_X,       MODEL_SEC_VERTEX_Y,        MODEL_SEC_VERTEX_Z,
    MODEL_SEC_TEXTURE_MAPPING, MODEL_SEC_TAIL,           -1
};

/* ------------------------------------------------------------- the model --- */

/** The arrays every layout writes are present for the counts. A model that
 *  fails this is reported (0 bytes), as the pre-forms encoder did. */
static bool
model_enc_model_complete(const struct RSCache_Model* model)
{
    if( model->vertex_count < 0 || model->face_count < 0 || model->textured_face_count < 0 )
        return false;
    if( model->face_count > 0 &&
        (!model->face_indices_a || !model->face_indices_b || !model->face_indices_c ||
         !model->face_colors) )
        return false;
    if( model->vertex_count > 0 &&
        (!model->vertices_x || !model->vertices_y || !model->vertices_z) )
        return false;
    return true;
}

/**
 * The provenance, if it describes this model in this form; otherwise NULL, and
 * the header is derived -- which costs byte-exactness but cannot read past an
 * array.
 *
 * "Describes" is: the three counts match, the format and the number of header
 * flags are this form's, and the provenance was made by this form (or by hand,
 * `form == NULL`). ext_v1 and ext_v2 share a format but not a tail, so the
 * form is what tells their provenances apart.
 */
static const struct RSCache_ModelProvenance*
model_enc_provenance_for(
    const struct RSCache_ModelProvenance* prov,
    const struct RSCache_Model* model,
    const struct RSCache_ModelForm* form,
    int flag_count)
{
    /* null-sentinel: NULL is "no provenance": the header is derived */
    if( !prov )
        return NULL;
    if( prov->vertex_count != model->vertex_count || prov->face_count != model->face_count ||
        prov->textured_face_count != model->textured_face_count )
        return NULL;
    if( prov->format != form->format || prov->header_flag_count != flag_count )
        return NULL;
    if( prov->form != NULL && prov->form != form )
        return NULL;
    return prov;
}

/* ---------------------------------------------------- header from flags --- */
/* The four trailer flag orders, read back out of a provenance. */

static void
model_enc_header_counts(
    struct model_header* h,
    const struct RSCache_ModelProvenance* prov)
{
    memset(h, 0, sizeof(*h));
    h->vertex_count = prov->vertex_count;
    h->face_count = prov->face_count;
    h->textured_face_count = prov->textured_face_count;
}

/** OB2: info, priority, alpha, face skins, vertex skins. */
static void
model_enc_header_from_flags_ob2(
    struct model_header* h,
    const struct RSCache_ModelProvenance* prov)
{
    const uint8_t* f = prov->header_flags;
    model_enc_header_counts(h, prov);
    h->face_info_flags = f[0];
    h->has_face_info = f[0];
    h->model_priority = f[1];
    h->has_alpha = f[2];
    h->has_face_labels = f[3];
    h->has_vertex_labels = f[4];
}

/** OB3: info bitmask, priority, alpha, face skins, face textures, vertex skins. */
static void
model_enc_header_from_flags_ob3(
    struct model_header* h,
    const struct RSCache_ModelProvenance* prov)
{
    const uint8_t* f = prov->header_flags;
    model_enc_header_counts(h, prov);
    h->face_info_flags = f[0];
    h->has_face_info = f[0] & 1;
    h->model_priority = f[1];
    h->has_alpha = f[2];
    h->has_face_labels = f[3];
    h->has_face_textures = f[4];
    h->has_vertex_labels = f[5];
}

/** ext: info, priority, alpha, face skins, vertex skins, animaya. */
static void
model_enc_header_from_flags_ext(
    struct model_header* h,
    const struct RSCache_ModelProvenance* prov)
{
    const uint8_t* f = prov->header_flags;
    model_enc_header_counts(h, prov);
    h->face_info_flags = f[0];
    h->has_face_info = f[0];
    h->model_priority = f[1];
    h->has_alpha = f[2];
    h->has_face_labels = f[3];
    h->has_vertex_labels = f[4];
    h->has_animaya = f[5];
}

/** mat: info bitmask, priority, alpha, face skins, face textures, vertex
 *  skins, animaya. */
static void
model_enc_header_from_flags_mat(
    struct model_header* h,
    const struct RSCache_ModelProvenance* prov)
{
    const uint8_t* f = prov->header_flags;
    model_enc_header_counts(h, prov);
    h->face_info_flags = f[0];
    h->has_face_info = f[0] & 1;
    h->model_priority = f[1];
    h->has_alpha = f[2];
    h->has_face_labels = f[3];
    h->has_face_textures = f[4];
    h->has_vertex_labels = f[5];
    h->has_animaya = f[6];
}

/* ---------------------------------------------------- header from model --- */

/** Do all `count` entries of `values` equal `probe`? True for an empty range. */
static bool
model_enc_all_equal(
    const uint8_t* values,
    int count,
    int probe)
{
    for( int i = 0; i < count; i++ )
        if( values[i] != probe )
            return false;
    return true;
}

/**
 * Reconstruct the header from the model alone, for a model encoded without
 * its provenance.
 *
 * Mostly "is the array present", but the alpha flag needs care: the decode
 * entry point invents an all-zero alpha array for any model with face bone
 * weights, so presence over-reports. An all-zero array alongside bone weights
 * is exactly what that invention produces, so it is dropped: the decoder puts
 * it back.
 *
 * Priority is "an array means per face" here; OB2 replaces it with
 * model_enc_priority_ob2. The order-B face-textures flag and the ext/mat
 * animaya flag are the forms'.
 */
static void
model_enc_header_derive(
    struct model_header* h,
    const struct RSCache_Model* model)
{
    memset(h, 0, sizeof(*h));
    h->vertex_count = model->vertex_count;
    h->face_count = model->face_count;
    h->textured_face_count = model->textured_face_count;
    h->has_face_info = model->face_infos != NULL;
    /* Derived: no particle or billboard bits, since nothing here can know about them. */
    h->face_info_flags = h->has_face_info;
    h->has_face_labels = model->face_bone_map != NULL;
    h->has_vertex_labels = model->vertex_bone_map != NULL;
    h->model_priority = model->face_priorities ? 255 : model->model_priority;

    h->has_alpha = model->face_alphas != NULL;
    if( h->has_alpha && model->face_bone_map &&
        model_enc_all_equal(model->face_alphas, model->face_count, 0) )
        h->has_alpha = 0;
}

/**
 * OB2's priority flag. The OB2 decoder always allocates per-face priorities,
 * filling them from the whole-model priority when the header named one, so
 * presence says nothing; it keeps the header byte in `model_priority`, and
 * "every face already agrees with it" tells the two cases apart.
 */
static int
model_enc_priority_ob2(const struct RSCache_Model* model)
{
    if( !model->face_priorities )
        return model->model_priority;
    if( model_enc_all_equal(model->face_priorities, model->face_count, model->model_priority) )
        return model->model_priority;
    return 255;
}

/** Everything the header claims is present has to actually be there. */
static bool
model_enc_header_satisfied(
    const struct model_header* h,
    const struct RSCache_Model* model)
{
    if( h->model_priority == 255 && model->face_count > 0 && !model->face_priorities )
        return false;
    if( h->has_alpha == 1 && model->face_count > 0 && !model->face_alphas )
        return false;
    if( h->has_face_labels == 1 && model->face_count > 0 && !model->face_bone_map )
        return false;
    if( h->has_vertex_labels == 1 && model->vertex_count > 0 && !model->vertex_bone_map )
        return false;
    if( h->has_animaya == 1 && model->vertex_count > 0 && !model->animaya_group_counts )
        return false;
    if( h->textured_face_count > 0 &&
        (!model->textured_p_coordinate || !model->textured_m_coordinate ||
         !model->textured_n_coordinate) )
        return false;
    return true;
}

/** Order B's extra columns: raw face infos, face textures, and the render
 *  types the mapping section is laid out by. */
static bool
model_enc_header_satisfied_order_b(
    const struct model_header* h,
    const struct RSCache_Model* model)
{
    if( h->has_face_info == 1 && model->face_count > 0 && !model->face_infos )
        return false;
    if( h->has_face_textures == 1 && model->face_count > 0 && !model->face_textures )
        return false;
    if( h->textured_face_count > 0 && !model->texture_render_types )
        return false;
    return true;
}

/* -------------------------------------------------------------- sections --- */

static void
model_enc_sections_init(struct model_sections* s)
{
    memset(s, 0, sizeof(*s));
    for( int i = 0; i < MODEL_SEC_COUNT; i++ )
    {
        bool ok = RSCache_BufferInitAlloc(&s->sec[i], 64);
        assert(ok);
        (void)ok;
    }
}

static void
model_enc_sections_release(struct model_sections* s)
{
    for( int i = 0; i < MODEL_SEC_COUNT; i++ )
        RSCache_BufferRelease(&s->sec[i]);
}

/** Can `value` be written as a shortsmart at all? */
static bool
model_enc_smart_fits(int value)
{
    return value >= -16384 && value <= 16383;
}

/** Vertex flag bits and the three delta streams. The flag bit is "this axis
 *  has a non-zero delta", which reproduces the stored byte exactly: across
 *  ~11,000 models in six caches no flag was ever set over a zero delta. */
static bool
model_enc_vertices(
    struct model_sections* s,
    const struct RSCache_Model* model)
{
    int prev_x = 0;
    int prev_y = 0;
    int prev_z = 0;

    for( int i = 0; i < model->vertex_count; i++ )
    {
        int dx = model->vertices_x[i] - prev_x;
        int dy = model->vertices_y[i] - prev_y;
        int dz = model->vertices_z[i] - prev_z;

        if( !model_enc_smart_fits(dx) || !model_enc_smart_fits(dy) || !model_enc_smart_fits(dz) )
            return false;

        p1(&s->sec[MODEL_SEC_VERTEX_FLAGS], (dx ? 1 : 0) | (dy ? 2 : 0) | (dz ? 4 : 0));
        if( dx )
            psmart1or2s(&s->sec[MODEL_SEC_VERTEX_X], dx);
        if( dy )
            psmart1or2s(&s->sec[MODEL_SEC_VERTEX_Y], dy);
        if( dz )
            psmart1or2s(&s->sec[MODEL_SEC_VERTEX_Z], dz);

        prev_x = model->vertices_x[i];
        prev_y = model->vertices_y[i];
        prev_z = model->vertices_z[i];
    }
    return true;
}

/**
 * The per-face index types and their delta stream: the inverse of the
 * decoders' four-way reuse machine. Types 2, 3 and 4 each claim two of the
 * face's indices carry over from the previous face in a particular
 * arrangement; the model's indices are checked against the recorded type and
 * the encode fails if they do not satisfy it, rather than emitting a triangle
 * that would decode to something else. Type 1 is always legal and is the
 * fallback when no type was recorded.
 *
 * (The pre-forms encoder based OB2's first type-1 delta on `prev3` and the
 * others' on `prev3_copy`. Every branch sets the two to the same value, so
 * one writer serves both.)
 */
static bool
model_enc_face_indices(
    struct model_sections* s,
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* prov)
{
    struct RSCache_Buffer* types_out = &s->sec[MODEL_SEC_FACE_INDEX_TYPES];
    struct RSCache_Buffer* data_out = &s->sec[MODEL_SEC_FACE_INDEX_DATA];
    const uint8_t* recorded =
        (prov && prov->face_index_types && prov->face_count == model->face_count)
            ? prov->face_index_types
            : NULL;

    int prev1 = 0;
    int prev2 = 0;
    int prev3 = 0;

    for( int i = 0; i < model->face_count; i++ )
    {
        int type = recorded ? recorded[i] : 1;
        int a = model->face_indices_a[i];
        int b = model->face_indices_b[i];
        int c = model->face_indices_c[i];

        p1(types_out, type);

        if( type == 0 )
        {
            /* Nothing in the stream and no state change. Never seen in any
             * cache measured, but the decoders accept it, so this does too. */
        }
        else if( type == 1 )
        {
            int d1 = a - prev3;
            int d2 = b - a;
            int d3 = c - b;
            if( !model_enc_smart_fits(d1) || !model_enc_smart_fits(d2) || !model_enc_smart_fits(d3) )
                return false;
            psmart1or2s(data_out, d1);
            psmart1or2s(data_out, d2);
            psmart1or2s(data_out, d3);
            prev1 = a;
            prev2 = b;
            prev3 = c;
        }
        else if( type == 2 )
        {
            if( a != prev1 || b != prev3 )
                return false;
            int d = c - prev3;
            if( !model_enc_smart_fits(d) )
                return false;
            psmart1or2s(data_out, d);
            prev2 = prev3;
            prev3 = c;
        }
        else if( type == 3 )
        {
            if( a != prev3 || b != prev2 )
                return false;
            int d = c - prev3;
            if( !model_enc_smart_fits(d) )
                return false;
            psmart1or2s(data_out, d);
            prev1 = prev3;
            prev3 = c;
        }
        else if( type == 4 )
        {
            if( a != prev2 || b != prev1 )
                return false;
            int d = c - prev3;
            if( !model_enc_smart_fits(d) )
                return false;
            psmart1or2s(data_out, d);
            int swapped = prev1;
            prev1 = prev2;
            prev2 = swapped;
            prev3 = c;
        }
        else
        {
            return false;
        }
    }
    return true;
}

/** Order B: texture render types lead the body. */
static bool
model_enc_render_types(
    struct model_sections* s,
    const struct model_header* h,
    const struct RSCache_Model* model)
{
    for( int i = 0; i < h->textured_face_count; i++ )
        p1(&s->sec[MODEL_SEC_RENDER_TYPES], model->texture_render_types[i]);
    return true;
}

/**
 * The texture coordinate index for a face whose stored index the order-A
 * decoders erased (they rewrite it to -1 when the face's own vertices equal
 * its triangle's p/m/n, and drop the array if nothing is left). Searching the
 * triangles inverts that exactly. -1 when none matches.
 */
static int
model_enc_recover_texture_coord(
    const struct RSCache_Model* model,
    int face)
{
    for( int k = 0; k < model->textured_face_count; k++ )
    {
        if( model->face_indices_a[face] == (model->textured_p_coordinate[k] & 0xFFFF) &&
            model->face_indices_b[face] == (model->textured_m_coordinate[k] & 0xFFFF) &&
            model->face_indices_c[face] == (model->textured_n_coordinate[k] & 0xFFFF) )
            return k;
    }
    return -1;
}

/**
 * The order-A per-face info byte: shading in bit 0, "textured" in bit 1, the
 * texture coordinate index in the top six. The recorded byte when there is
 * one; otherwise rebuilt, which is exact as long as every textured face's
 * coordinate index can be established.
 */
static bool
model_enc_face_info_byte(
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* prov,
    int face,
    uint8_t* out)
{
    if( prov && prov->face_info_bytes && prov->face_count == model->face_count )
    {
        *out = prov->face_info_bytes[face];
        return true;
    }

    int byte = model->face_infos ? (model->face_infos[face] & 1) : 0;
    bool textured = model->face_textures && model->face_textures[face] != -1;

    if( textured )
    {
        int coord = model->face_texture_coords ? model->face_texture_coords[face] : -1;
        if( coord < 0 )
            coord = model_enc_recover_texture_coord(model, face);
        if( coord < 0 || coord > 63 )
            return false;
        byte |= 2 | (coord << 2);
    }

    *out = (uint8_t)byte;
    return true;
}

/**
 * Order A: the packed info byte (when the header has infos) and the colour as
 * it appeared in the stream -- a textured face's colour is its texture id,
 * which the decoder moved into face_textures and left 127 behind.
 */
static bool
model_enc_face_columns_packed(
    struct model_sections* s,
    const struct model_header* h,
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* prov)
{
    for( int i = 0; i < model->face_count; i++ )
    {
        bool textured = false;
        if( h->has_face_info == 1 )
        {
            uint8_t info = 0;
            if( !model_enc_face_info_byte(model, prov, i, &info) )
                return false;
            p1(&s->sec[MODEL_SEC_FACE_INFOS], info);
            textured = (info & 2) != 0;
        }

        uint16_t colour = model->face_colors[i];
        if( textured )
        {
            if( !model->face_textures )
                return false;
            colour = (uint16_t)model->face_textures[i];
        }
        p2_12(&s->sec[MODEL_SEC_FACE_COLORS], colour);
    }
    return true;
}

/** Order B: raw face infos, colours, face textures (+ 1), and a coordinate
 *  byte (+ 1) exactly where the decoder reads one -- the array exists and the
 *  face carries a texture. */
static bool
model_enc_face_columns_split(
    struct model_sections* s,
    const struct model_header* h,
    const struct RSCache_Model* model)
{
    for( int i = 0; i < model->face_count; i++ )
    {
        if( h->has_face_info == 1 )
            p1(&s->sec[MODEL_SEC_FACE_INFOS], model->face_infos[i]);

        p2_12(&s->sec[MODEL_SEC_FACE_COLORS], model->face_colors[i]);

        if( h->has_face_textures == 1 )
            p2_12(&s->sec[MODEL_SEC_FACE_TEXTURES], (model->face_textures[i] + 1) & 0xFFFF);

        if( model->face_texture_coords && model->face_textures && model->face_textures[i] != -1 )
            p1(&s->sec[MODEL_SEC_TEXTURE_COORDS], (model->face_texture_coords[i] + 1) & 0xFF);
    }
    return true;
}

/** Per-face priorities, alphas and face skins, each behind its flag. */
static bool
model_enc_face_columns_common(
    struct model_sections* s,
    const struct model_header* h,
    const struct RSCache_Model* model)
{
    for( int i = 0; i < model->face_count; i++ )
    {
        if( h->model_priority == 255 )
            p1(&s->sec[MODEL_SEC_FACE_PRIORITIES], model->face_priorities[i]);
        if( h->has_alpha == 1 )
            p1(&s->sec[MODEL_SEC_FACE_ALPHAS], model->face_alphas[i]);
        if( h->has_face_labels == 1 )
            p1(&s->sec[MODEL_SEC_FACE_SKINS], model->face_bone_map[i]);
    }
    return true;
}

/** Vertex bone bytes. */
static bool
model_enc_vertex_skins(
    struct model_sections* s,
    const struct model_header* h,
    const struct RSCache_Model* model)
{
    if( h->has_vertex_labels == 1 )
    {
        for( int i = 0; i < model->vertex_count; i++ )
            p1(&s->sec[MODEL_SEC_VERTEX_SKINS], model->vertex_bone_map[i]);
    }
    return true;
}

/** ext/mat: the animaya skins, after the bone bytes in the same section --
 *  the decoders read both through one cursor. */
static bool
model_enc_animaya(
    struct model_sections* s,
    const struct model_header* h,
    const struct RSCache_Model* model)
{
    if( h->has_animaya != 1 )
        return true;

    for( int i = 0; i < model->animaya_vertex_count; i++ )
    {
        int count = model->animaya_group_counts[i];
        p1(&s->sec[MODEL_SEC_VERTEX_SKINS], count);
        for( int j = 0; j < count; j++ )
        {
            if( !model->animaya_groups || !model->animaya_groups[i] || !model->animaya_scales ||
                !model->animaya_scales[i] )
                return false;
            p1(&s->sec[MODEL_SEC_VERTEX_SKINS], model->animaya_groups[i][j]);
            p1(&s->sec[MODEL_SEC_VERTEX_SKINS], model->animaya_scales[i][j]);
        }
    }
    return true;
}

/** Order A: a p/m/n triple for every texture triangle. */
static bool
model_enc_texture_triangles_all(
    struct model_sections* s,
    const struct model_header* h,
    const struct RSCache_Model* model)
{
    for( int i = 0; i < h->textured_face_count; i++ )
    {
        p2_12(&s->sec[MODEL_SEC_TEXTURE_MAPPING], model->textured_p_coordinate[i]);
        p2_12(&s->sec[MODEL_SEC_TEXTURE_MAPPING], model->textured_m_coordinate[i]);
        p2_12(&s->sec[MODEL_SEC_TEXTURE_MAPPING], model->textured_n_coordinate[i]);
    }
    return true;
}

/** Order B: a p/m/n triple for the simple (render type 0) triangles only; the
 *  complex and cube payloads travel in the tail. */
static bool
model_enc_texture_triangles_simple(
    struct model_sections* s,
    const struct model_header* h,
    const struct RSCache_Model* model)
{
    for( int i = 0; i < h->textured_face_count; i++ )
    {
        if( model->texture_render_types[i] != 0 )
            continue;
        p2_12(&s->sec[MODEL_SEC_TEXTURE_MAPPING], model->textured_p_coordinate[i]);
        p2_12(&s->sec[MODEL_SEC_TEXTURE_MAPPING], model->textured_m_coordinate[i]);
        p2_12(&s->sec[MODEL_SEC_TEXTURE_MAPPING], model->textured_n_coordinate[i]);
    }
    return true;
}

/* ------------------------------------------------------------------ tails --- */

/** The provenance's opaque tail, verbatim. Nothing without one. */
static void
model_enc_tail_provenance(
    struct model_sections* s,
    const struct RSCache_ModelProvenance* prov)
{
    /* null-sentinel: NULL is "no provenance": nothing was carried */
    if( !prov )
        return;
    if( !prov->tail || prov->tail_size <= 0 )
        return;
    for( int i = 0; i < prov->tail_size; i++ )
        p1(&s->sec[MODEL_SEC_TAIL], prov->tail[i]);
}

/** `count` zero bytes: the minimal instance of a trailing structure a decoder
 *  reads unconditionally (the order-B trailing flag, the OB3 pair). */
static void
model_enc_tail_zeros(
    struct model_sections* s,
    int count)
{
    for( int i = 0; i < count; i++ )
        p1(&s->sec[MODEL_SEC_TAIL], 0);
}

/** faceZOffsets: gate 1 and a byte per face, or gate 0. */
static void
model_enc_tail_face_z_offsets(
    struct model_sections* s,
    const struct RSCache_Model* model)
{
    if( model->face_z_offsets )
    {
        p1(&s->sec[MODEL_SEC_TAIL], 1);
        for( int i = 0; i < model->face_count; i++ )
            p1(&s->sec[MODEL_SEC_TAIL], (uint8_t)model->face_z_offsets[i]);
    }
    else
    {
        p1(&s->sec[MODEL_SEC_TAIL], 0);
    }
}

/* --------------------------------------------------------------- assembly --- */

/**
 * Concatenate the sections in `order` into `out`, leaving `buffer` after the
 * body. False when the body and a `trailer_size`-byte trailer do not fit.
 */
static bool
model_enc_body(
    struct model_sections* s,
    const int* order,
    uint32_t trailer_size,
    uint8_t* out,
    uint32_t out_capacity,
    struct RSCache_Buffer* buffer)
{
    uint32_t body = 0;
    for( int i = 0; order[i] >= 0; i++ )
        body += s->sec[order[i]].position;
    if( body + trailer_size > out_capacity )
        return false;

    RSCache_BufferInit(buffer, out, out_capacity);
    for( int i = 0; order[i] >= 0; i++ )
    {
        struct RSCache_Buffer* section = &s->sec[order[i]];
        for( uint32_t k = 0; k < section->position; k++ )
            p1(buffer, section->data[k]);
    }
    return true;
}

static void
model_enc_trailer_counts(
    struct RSCache_Buffer* buffer,
    const struct model_header* h)
{
    p2_12(buffer, h->vertex_count);
    p2_12(buffer, h->face_count);
    p1(buffer, h->textured_face_count);
}

static void
model_enc_trailer_byte_counts(
    struct RSCache_Buffer* buffer,
    struct model_sections* s)
{
    p2_12(buffer, (int)s->sec[MODEL_SEC_VERTEX_X].position);
    p2_12(buffer, (int)s->sec[MODEL_SEC_VERTEX_Y].position);
    p2_12(buffer, (int)s->sec[MODEL_SEC_VERTEX_Z].position);
    p2_12(buffer, (int)s->sec[MODEL_SEC_FACE_INDEX_DATA].position);
}

/** 18 bytes, no stamp: OB2. */
static void
model_enc_trailer18_write(
    struct RSCache_Buffer* buffer,
    struct model_sections* s,
    const struct model_header* h)
{
    model_enc_trailer_counts(buffer, h);
    p1(buffer, h->face_info_flags);
    p1(buffer, h->model_priority);
    p1(buffer, h->has_alpha);
    p1(buffer, h->has_face_labels);
    p1(buffer, h->has_vertex_labels);
    model_enc_trailer_byte_counts(buffer, s);
}

/** 23 bytes, stamp FF FF: OB3. The fifth byte count is the texture
 *  coordinate section. */
static void
model_enc_trailer23_ob3_write(
    struct RSCache_Buffer* buffer,
    struct model_sections* s,
    const struct model_header* h)
{
    model_enc_trailer_counts(buffer, h);
    p1(buffer, h->face_info_flags);
    p1(buffer, h->model_priority);
    p1(buffer, h->has_alpha);
    p1(buffer, h->has_face_labels);
    p1(buffer, h->has_face_textures);
    p1(buffer, h->has_vertex_labels);
    model_enc_trailer_byte_counts(buffer, s);
    p2_12(buffer, (int)s->sec[MODEL_SEC_TEXTURE_COORDS].position);
    p1(buffer, 0xFF);
    p1(buffer, 0xFF);
}

/** 23 bytes, stamp FF FE: ext. The fifth byte count is the skin section. */
static void
model_enc_trailer23_ext_write(
    struct RSCache_Buffer* buffer,
    struct model_sections* s,
    const struct model_header* h)
{
    model_enc_trailer_counts(buffer, h);
    p1(buffer, h->face_info_flags);
    p1(buffer, h->model_priority);
    p1(buffer, h->has_alpha);
    p1(buffer, h->has_face_labels);
    p1(buffer, h->has_vertex_labels);
    p1(buffer, h->has_animaya);
    model_enc_trailer_byte_counts(buffer, s);
    p2_12(buffer, (int)s->sec[MODEL_SEC_VERTEX_SKINS].position);
    p1(buffer, 0xFF);
    p1(buffer, 0xFE);
}

/** 26 bytes, stamp FF FD: mat. Texture coordinates, then skins. */
static void
model_enc_trailer26_write(
    struct RSCache_Buffer* buffer,
    struct model_sections* s,
    const struct model_header* h)
{
    model_enc_trailer_counts(buffer, h);
    p1(buffer, h->face_info_flags);
    p1(buffer, h->model_priority);
    p1(buffer, h->has_alpha);
    p1(buffer, h->has_face_labels);
    p1(buffer, h->has_face_textures);
    p1(buffer, h->has_vertex_labels);
    p1(buffer, h->has_animaya);
    model_enc_trailer_byte_counts(buffer, s);
    p2_12(buffer, (int)s->sec[MODEL_SEC_TEXTURE_COORDS].position);
    p2_12(buffer, (int)s->sec[MODEL_SEC_VERTEX_SKINS].position);
    p1(buffer, 0xFF);
    p1(buffer, 0xFD);
}

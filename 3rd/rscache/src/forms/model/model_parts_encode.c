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
    MODEL_SEC_VERTEX_Z,     MODEL_SEC_TAIL,             MODEL_SEC_FACE_Z,
    MODEL_SEC_TAIL_POST,    -1
};

/** Section order B (OB3, mat). */
static const int MODEL_ORDER_B[] = {
    MODEL_SEC_RENDER_TYPES,   MODEL_SEC_VERTEX_FLAGS,    MODEL_SEC_FACE_INFOS,
    MODEL_SEC_FACE_INDEX_TYPES, MODEL_SEC_FACE_PRIORITIES, MODEL_SEC_FACE_SKINS,
    MODEL_SEC_VERTEX_SKINS,   MODEL_SEC_FACE_ALPHAS,     MODEL_SEC_FACE_INDEX_DATA,
    MODEL_SEC_FACE_TEXTURES,  MODEL_SEC_TEXTURE_COORDS,  MODEL_SEC_FACE_COLORS,
    MODEL_SEC_VERTEX_X,       MODEL_SEC_VERTEX_Y,        MODEL_SEC_VERTEX_Z,
    MODEL_SEC_TEXTURE_MAPPING, MODEL_SEC_COMPLEX_PMN,    MODEL_SEC_COMPLEX_SCALE,
    MODEL_SEC_COMPLEX_ROTATION, MODEL_SEC_COMPLEX_DIRECTION, MODEL_SEC_COMPLEX_TRANSLATION,
    MODEL_SEC_TAIL,           MODEL_SEC_FACE_Z,          MODEL_SEC_TAIL_POST,
    -1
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

/* -------------------------------------------------- what a layout carries --- */
/*
 * A model holding something its target layout cannot write is refused, not
 * cut down (M1). "Cannot write" means the decode of the output would give a
 * different value for a field a consumer reads; a value the layout reads back
 * as an equal one is not a refusal (model_forms.h lists both).
 */

struct model_enc_caps
{
    /** Order B: raw face-info bytes, a face-texture column, render types. */
    bool order_b;
    /** OB3: complex triangles' p/m/n and mapping parameters. */
    bool complex_mapping;
    /** ext/mat: faceZOffsets. */
    bool face_z;
    /** OB3: the version byte. */
    bool format_version;
    /** ext/mat: the animaya skins (a header flag says whether they are there). */
    bool animaya;
};

static int
model_enc_render_type(
    const struct RSCache_Model* model,
    int k)
{
    return model->texture_render_types ? model->texture_render_types[k] : 0;
}

static bool
model_enc_is_complex(int render_type)
{
    return render_type >= 1 && render_type <= 3;
}

/** A face that carries a texture: what every decoder means by it. */
static bool
model_enc_textured(
    const struct RSCache_Model* model,
    int face)
{
    return model->face_textures && model->face_textures[face] != -1;
}

static bool
model_enc_any_textured(const struct RSCache_Model* model)
{
    for( int i = 0; i < model->face_count; i++ )
        if( model_enc_textured(model, i) )
            return true;
    return false;
}

/** Any non-zero entry; an absent array has none. */
static bool
model_enc_u8_any(
    const uint8_t* values,
    int count)
{
    for( int i = 0; values && i < count; i++ )
        if( values[i] != 0 )
            return true;
    return false;
}

static bool
model_enc_i8_any(
    const int8_t* values,
    int count)
{
    for( int i = 0; values && i < count; i++ )
        if( values[i] != 0 )
            return true;
    return false;
}

/** Triangle `k`'s complex-mapping parameters are all zero (an absent array
 *  reads as zero, which is what every decoder leaves there). */
static bool
model_enc_complex_params_zero(
    const struct RSCache_Model* model,
    int k)
{
    return (!model->texture_scale_x || model->texture_scale_x[k] == 0) &&
           (!model->texture_scale_y || model->texture_scale_y[k] == 0) &&
           (!model->texture_scale_z || model->texture_scale_z[k] == 0) &&
           (!model->texture_rotation || model->texture_rotation[k] == 0) &&
           (!model->texture_direction || model->texture_direction[k] == 0) &&
           (!model->texture_speed || model->texture_speed[k] == 0) &&
           (!model->texture_trans_u || model->texture_trans_u[k] == 0) &&
           (!model->texture_trans_v || model->texture_trans_v[k] == 0);
}

static bool
model_enc_pmn_zero(
    const struct RSCache_Model* model,
    int k)
{
    return (!model->textured_p_coordinate || model->textured_p_coordinate[k] == 0) &&
           (!model->textured_m_coordinate || model->textured_m_coordinate[k] == 0) &&
           (!model->textured_n_coordinate || model->textured_n_coordinate[k] == 0);
}

/**
 * Everything in `model` that is not a header flag's business fits the
 * layout `caps` describes. (A section behind a header flag is checked by
 * model_enc_header_keeps.)
 */
static bool
model_enc_carries(
    const struct model_enc_caps* caps,
    const struct RSCache_Model* model)
{
    /* The texture invariant (model_part_texture_invariant_holds) is a
     * property of a decoded FILE, not of the model handed in: an all -1
     * coordinate array is the same model as an absent one (model_forms.h).
     * What the decoders reject -- a written coordinate column that reads back
     * all -1, an index past the triangles (M6) -- is refused where the
     * column is written (model_enc_face_info_bytes, model_enc_split_columns). */
    if( !caps->face_z && model_enc_i8_any(model->face_z_offsets, model->face_count) )
        return false;
    /* The version byte is a byte; outside OB3 there is none, and the version
     * says what unit the vertices are in (model.h), so it is not dropped. */
    if( model->format_version < 0 || model->format_version > 255 )
        return false;
    if( !caps->format_version && model->format_version > 1 )
        return false;
    /* Order A keeps bit 0 of the face info; order B's 2 and 3 (hidden faces)
     * have nowhere to go. */
    if( !caps->order_b && model->face_infos )
    {
        for( int i = 0; i < model->face_count; i++ )
            if( model->face_infos[i] > 1 )
                return false;
    }

    for( int k = 0; k < model->textured_face_count; k++ )
    {
        int type = model_enc_render_type(model, k);
        if( !caps->order_b && type != 0 )
            return false;
        if( model_enc_is_complex(type) && caps->complex_mapping )
        {
            /* The cube translation is read for type 2 only. */
            if( type != 2 && ((model->texture_trans_u && model->texture_trans_u[k] != 0) ||
                              (model->texture_trans_v && model->texture_trans_v[k] != 0)) )
                return false;
            continue;
        }
        /* Nothing writes these parameters for this triangle, and only a
         * simple triangle's p/m/n are written. */
        if( !model_enc_complex_params_zero(model, k) )
            return false;
        if( type != 0 && !model_enc_pmn_zero(model, k) )
            return false;
    }
    return true;
}

/* ------------------------------------------------------- converting --- */

static void
model_enc_free_array(void* pointer_to_array)
{
    void** array = pointer_to_array;
    if( *array )
        RSCACHE_FREE(*array);
    *array = NULL;
}

static int
model_enc_recover_texture_coord(
    const struct RSCache_Model* model,
    int face);

/** Grow a per-triangle array by one zeroed entry; NULL stays NULL. */
static void
model_enc_grow_triangle_array(
    void* pointer_to_array,
    int count,
    size_t element)
{
    void** array = pointer_to_array;
    if( !*array )
        return;
    uint8_t* grown = RSCACHE_REALLOC(*array, (size_t)(count + 1) * element);
    assert(grown);
    memset(grown + (size_t)count * element, 0, element);
    *array = grown;
}

/**
 * Order A names a textured face's triangle in its info byte and has no "-1":
 * a face whose coordinate is -1 (its own vertices, in order B) is given the
 * triangle that says so -- p/m/n = its vertices, which the order-A decoder
 * turns back into -1. Not a loss; false when the six-bit index runs out.
 */
static bool
model_enc_cut_own_vertex_triangles(struct RSCache_Model* model)
{
    for( int i = 0; i < model->face_count; i++ )
    {
        if( !model->face_textures || model->face_textures[i] == -1 )
            continue;
        int coord = model->face_texture_coords ? model->face_texture_coords[i] : -1;
        if( coord != -1 || model_enc_recover_texture_coord(model, i) != -1 )
            continue;
        int tc = model->textured_face_count;
        if( tc >= 64 )
            return false;
        if( tc == 0 )
        {
            model->textured_p_coordinate = RSCACHE_CALLOC(1, sizeof(uint16_t));
            model->textured_m_coordinate = RSCACHE_CALLOC(1, sizeof(uint16_t));
            model->textured_n_coordinate = RSCACHE_CALLOC(1, sizeof(uint16_t));
            assert(model->textured_p_coordinate);
            assert(model->textured_m_coordinate);
            assert(model->textured_n_coordinate);
        }
        else
        {
            model_enc_grow_triangle_array(&model->textured_p_coordinate, tc, sizeof(uint16_t));
            model_enc_grow_triangle_array(&model->textured_m_coordinate, tc, sizeof(uint16_t));
            model_enc_grow_triangle_array(&model->textured_n_coordinate, tc, sizeof(uint16_t));
        }
        model_enc_grow_triangle_array(&model->texture_render_types, tc, sizeof(uint8_t));
        model_enc_grow_triangle_array(&model->texture_scale_x, tc, sizeof(int32_t));
        model_enc_grow_triangle_array(&model->texture_scale_y, tc, sizeof(int32_t));
        model_enc_grow_triangle_array(&model->texture_scale_z, tc, sizeof(int32_t));
        model_enc_grow_triangle_array(&model->texture_rotation, tc, sizeof(int8_t));
        model_enc_grow_triangle_array(&model->texture_direction, tc, sizeof(int8_t));
        model_enc_grow_triangle_array(&model->texture_speed, tc, sizeof(int8_t));
        model_enc_grow_triangle_array(&model->texture_trans_u, tc, sizeof(int8_t));
        model_enc_grow_triangle_array(&model->texture_trans_v, tc, sizeof(int8_t));
        model->textured_p_coordinate[tc] = (uint16_t)model->face_indices_a[i];
        model->textured_m_coordinate[tc] = (uint16_t)model->face_indices_b[i];
        model->textured_n_coordinate[tc] = (uint16_t)model->face_indices_c[i];
        model->textured_face_count = tc + 1;
    }
    return true;
}

/**
 * RSCache_ModelCutForForm for the layout `caps` describes: drop, in place,
 * exactly what model_enc_carries refuses for want of a section, so that the
 * result is what that layout can write. Returns RSCACHE_MODEL_CUT_* bits.
 */
static uint32_t
model_enc_cut(
    const struct model_enc_caps* caps,
    struct RSCache_Model* model)
{
    assert(caps);
    assert(model);
    uint32_t cut = 0;

    if( !caps->face_z && model->face_z_offsets )
    {
        if( model_enc_i8_any(model->face_z_offsets, model->face_count) )
            cut |= RSCACHE_MODEL_CUT_FACE_Z;
        model_enc_free_array(&model->face_z_offsets);
    }

    if( !caps->animaya && model->animaya_group_counts )
    {
        if( model_enc_u8_any(model->animaya_group_counts, model->animaya_vertex_count) )
            cut |= RSCACHE_MODEL_CUT_ANIMAYA;
        for( int i = 0; i < model->animaya_vertex_count; i++ )
        {
            if( model->animaya_groups )
                RSCACHE_FREE(model->animaya_groups[i]);
            if( model->animaya_scales )
                RSCACHE_FREE(model->animaya_scales[i]);
        }
        model_enc_free_array(&model->animaya_groups);
        model_enc_free_array(&model->animaya_scales);
        model_enc_free_array(&model->animaya_group_counts);
        model->animaya_vertex_count = 0;
    }

    /* The version says what unit the vertices are in (model.h): a layout
     * without the byte reads version 1, so version-13+ vertices are brought
     * down to version-1 units, which is what the reference decode does. */
    if( !caps->format_version && model->format_version > 1 )
    {
        if( model->format_version >= 13 )
        {
            for( int i = 0; i < model->vertex_count; i++ )
            {
                model->vertices_x[i] >>= 2;
                model->vertices_y[i] >>= 2;
                model->vertices_z[i] >>= 2;
            }
        }
        model->format_version = 1;
        cut |= RSCACHE_MODEL_CUT_VERSION;
    }

    if( !caps->order_b && model->face_infos )
    {
        for( int i = 0; i < model->face_count; i++ )
        {
            if( model->face_infos[i] > 1 )
            {
                model->face_infos[i] &= 1;
                cut |= RSCACHE_MODEL_CUT_FACE_INFO;
            }
        }
    }

    for( int k = 0; k < model->textured_face_count; k++ )
    {
        int type = model_enc_render_type(model, k);
        bool keep_params = model_enc_is_complex(type) && caps->complex_mapping;
        if( !keep_params && !model_enc_complex_params_zero(model, k) )
            cut |= RSCACHE_MODEL_CUT_MAPPING;
        if( !keep_params )
        {
            int8_t* params[] = { model->texture_rotation, model->texture_direction,
                                 model->texture_speed, model->texture_trans_u,
                                 model->texture_trans_v };
            for( size_t j = 0; j < sizeof(params) / sizeof(params[0]); j++ )
                if( params[j] )
                    params[j][k] = 0;
            int32_t* scales[] = { model->texture_scale_x, model->texture_scale_y,
                              model->texture_scale_z };
            for( size_t j = 0; j < sizeof(scales) / sizeof(scales[0]); j++ )
                if( scales[j] )
                    scales[j][k] = 0;
        }
        if( !caps->order_b && type != 0 )
        {
            /* Order A has triangle mapping only: the triangle keeps its p/m/n
             * (the reference's own corner vertices for a complex triangle). */
            model->texture_render_types[k] = 0;
            cut |= RSCACHE_MODEL_CUT_MAPPING;
        }
        else if( type != 0 && !caps->complex_mapping && !model_enc_pmn_zero(model, k) )
        {
            /* mat carries the triangle's type, not its p/m/n. */
            uint16_t* corners[] = { model->textured_p_coordinate, model->textured_m_coordinate,
                                    model->textured_n_coordinate };
            for( size_t j = 0; j < sizeof(corners) / sizeof(corners[0]); j++ )
                if( corners[j] )
                    corners[j][k] = 0;
            cut |= RSCACHE_MODEL_CUT_MAPPING;
        }
    }

    /* A face left without a triangle when the index runs out is refused by
     * encode. */
    if( !caps->order_b )
        (void)model_enc_cut_own_vertex_triangles(model);
    return cut;
}

/**
 * The provenance, if it describes this model in this form; otherwise NULL, and
 * the header is derived -- which costs byte-exactness but cannot read past an
 * array.
 *
 * "Describes" is: the three counts match, the format and the number of header
 * flags are this form's, and the provenance was made by this form (or by hand,
 * `form == NULL`).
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

/** Order A's info flag: the byte carries the shading bit AND the textures,
 *  so a model with textures but no face_infos still needs it. */
static int
model_enc_info_flag_order_a(const struct RSCache_Model* model)
{
    return (model->face_infos != NULL || model_enc_any_textured(model)) ? 1 : 0;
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

/**
 * Nothing the header leaves out holds data: a section the header does not
 * announce is not written, and the decoder would read it back as absent or
 * as the whole-model value. (With a derived header this only fails for a
 * model that contradicts itself; with a provenance's, for a model edited
 * past what the recorded header can say.)
 */
static bool
model_enc_header_keeps(
    const struct model_header* h,
    const struct RSCache_Model* model)
{
    int fc = model->face_count;
    int vc = model->vertex_count;

    if( h->model_priority != 255 )
    {
        /* Every face reads back the header's priority. */
        if( model->model_priority != h->model_priority )
            return false;
        for( int i = 0; model->face_priorities && i < fc; i++ )
            if( model->face_priorities[i] != h->model_priority )
                return false;
    }
    if( h->has_alpha != 1 && model_enc_u8_any(model->face_alphas, fc) )
        return false;
    if( h->has_face_labels != 1 && model_enc_u8_any(model->face_bone_map, fc) )
        return false;
    if( h->has_vertex_labels != 1 && model_enc_u8_any(model->vertex_bone_map, vc) )
        return false;
    if( h->has_animaya != 1 &&
        model_enc_u8_any(model->animaya_group_counts, model->animaya_vertex_count) )
        return false;
    /* The decoder reads a skin entry for every vertex. */
    if( h->has_animaya == 1 && model->animaya_vertex_count != vc )
        return false;
    return true;
}

/** Order A: shading and textures both live in the info byte. */
static bool
model_enc_header_keeps_order_a(
    const struct model_header* h,
    const struct RSCache_Model* model)
{
    if( h->has_face_info != 1 &&
        (model_enc_u8_any(model->face_infos, model->face_count) || model_enc_any_textured(model)) )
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
    if( h->has_face_info != 1 && model_enc_u8_any(model->face_infos, model->face_count) )
        return false;
    if( h->has_face_textures != 1 && model_enc_any_textured(model) )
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

/** Can `value` be written as a shortsmart at all? Taken as a long long: a
 *  delta between two arbitrary ints does not fit an int. */
static bool
model_enc_smart_fits(long long value)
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
        long long ldx = (long long)model->vertices_x[i] - prev_x;
        long long ldy = (long long)model->vertices_y[i] - prev_y;
        long long ldz = (long long)model->vertices_z[i] - prev_z;

        if( !model_enc_smart_fits(ldx) || !model_enc_smart_fits(ldy) || !model_enc_smart_fits(ldz) )
            return false;
        int dx = (int)ldx;
        int dy = (int)ldy;
        int dz = (int)ldz;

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
            long long d1 = (long long)a - prev3;
            long long d2 = (long long)b - a;
            long long d3 = (long long)c - b;
            if( !model_enc_smart_fits(d1) || !model_enc_smart_fits(d2) || !model_enc_smart_fits(d3) )
                return false;
            psmart1or2s(data_out, (int)d1);
            psmart1or2s(data_out, (int)d2);
            psmart1or2s(data_out, (int)d3);
            prev1 = a;
            prev2 = b;
            prev3 = c;
        }
        else if( type == 2 )
        {
            if( a != prev1 || b != prev3 )
                return false;
            long long d = (long long)c - prev3;
            if( !model_enc_smart_fits(d) )
                return false;
            psmart1or2s(data_out, (int)d);
            prev2 = prev3;
            prev3 = c;
        }
        else if( type == 3 )
        {
            if( a != prev3 || b != prev2 )
                return false;
            long long d = (long long)c - prev3;
            if( !model_enc_smart_fits(d) )
                return false;
            psmart1or2s(data_out, (int)d);
            prev1 = prev3;
            prev3 = c;
        }
        else if( type == 4 )
        {
            if( a != prev2 || b != prev1 )
                return false;
            long long d = (long long)c - prev3;
            if( !model_enc_smart_fits(d) )
                return false;
            psmart1or2s(data_out, (int)d);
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

/** Do face `face`'s vertices equal texture triangle `k`'s p/m/n? Then the
 *  order-A decoders erase its coordinate index to -1. */
static bool
model_enc_face_is_triangle(
    const struct RSCache_Model* model,
    int face,
    int k)
{
    return model->face_indices_a[face] == (model->textured_p_coordinate[k] & 0xFFFF) &&
           model->face_indices_b[face] == (model->textured_m_coordinate[k] & 0xFFFF) &&
           model->face_indices_c[face] == (model->textured_n_coordinate[k] & 0xFFFF);
}

/**
 * Would an order-A decoder make of `info` exactly what the model holds for
 * `face`? The shading bit must match; a textured byte must name a triangle
 * (index below the count) that is the face's coordinate -- or, for a model
 * coordinate of -1, the triangle whose p/m/n are the face's own vertices,
 * which the decoder erases to -1; an untextured byte needs an untextured
 * face. The colour slot then carries face_textures (or -1), so the texture
 * reads back equal either way.
 */
static bool
model_enc_info_byte_agrees(
    const struct RSCache_Model* model,
    int face,
    int info)
{
    int shade = model->face_infos ? model->face_infos[face] : 0;
    if( (info & 1) != shade )
        return false;
    if( (info & 2) == 0 )
        return !model_enc_textured(model, face);

    int index = info >> 2;
    if( index >= model->textured_face_count )
        return false;
    int coord = model->face_texture_coords ? model->face_texture_coords[face] : -1;
    if( coord == -1 )
        return model_enc_face_is_triangle(model, face, index);
    return coord == index;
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
        if( model_enc_face_is_triangle(model, face, k) )
            return k;
    return -1;
}

/**
 * The order-A per-face info byte: shading in bit 0, "textured" in bit 1, the
 * texture coordinate index in the top six. The recorded byte when there is
 * one and it still says what the model holds (model_enc_info_byte_agrees),
 * which keeps the bits the model cannot (an untextured face's top six);
 * otherwise rebuilt. False for a textured face whose coordinate cannot be
 * written: no triangle to name, an index of 64 or more (six bits), or one at
 * or past the triangle count, which every order-A decoder rejects (M6).
 */
static bool
model_enc_face_info_byte(
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* prov,
    int face,
    uint8_t* out)
{
    if( prov && prov->face_info_bytes && prov->face_count == model->face_count &&
        model_enc_info_byte_agrees(model, face, prov->face_info_bytes[face]) )
    {
        *out = prov->face_info_bytes[face];
        return true;
    }

    int byte = model->face_infos ? (model->face_infos[face] & 1) : 0;
    if( model_enc_textured(model, face) )
    {
        int coord = model->face_texture_coords ? model->face_texture_coords[face] : -1;
        if( coord < -1 )
            return false;
        if( coord == -1 )
            coord = model_enc_recover_texture_coord(model, face);
        if( coord < 0 || coord > 63 || coord >= model->textured_face_count )
            return false;
        byte |= 2 | (coord << 2);
    }

    *out = (uint8_t)byte;
    return true;
}

/**
 * Order A: the packed info byte (when the header has infos) and the colour as
 * it appeared in the stream -- a textured face's colour is its texture id,
 * which the decoder moved into face_textures and left 127 behind. A textured
 * byte over a model without face_textures carries id -1 (0xFFFF), which is
 * what the ext decoder made of such a face.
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
            colour = model->face_textures ? (uint16_t)model->face_textures[i] : 0xFFFF;
        p2_12(&s->sec[MODEL_SEC_FACE_COLORS], colour);
    }
    return true;
}

/**
 * Order B: raw face infos, colours, face textures (+ 1), and a coordinate
 * byte (+ 1) exactly where the decoder reads one: the header has face
 * textures and triangles, and the face carries a texture. A model without a
 * coordinate array writes -1 there (the face's own vertices).
 *
 * The decoder allocates the coordinate array for every face (an untextured
 * face reads 0) and the face-texture array whenever the flag is set. Every
 * order-B decoder rejects a coordinate at or past the triangle count (F2); the
 * mat decoder (`checks_invariant`) also rejects either array when no entry is
 * other than -1 (M6), the OB3 decoder -- like the reference -- does not. What
 * the layout's decoder would reject is refused here rather than written.
 */
static bool
model_enc_face_columns_split(
    struct model_sections* s,
    const struct model_header* h,
    const struct RSCache_Model* model,
    bool checks_invariant)
{
    bool coords_read = h->has_face_textures == 1 && h->textured_face_count > 0;
    bool any_texture = false;
    bool any_coord = false;

    for( int i = 0; i < model->face_count; i++ )
    {
        if( h->has_face_info == 1 )
            p1(&s->sec[MODEL_SEC_FACE_INFOS], model->face_infos[i]);

        p2_12(&s->sec[MODEL_SEC_FACE_COLORS], model->face_colors[i]);

        if( h->has_face_textures != 1 )
            continue;
        p2_12(&s->sec[MODEL_SEC_FACE_TEXTURES], (model->face_textures[i] + 1) & 0xFFFF);
        if( model->face_textures[i] == -1 )
        {
            any_coord = true;
            continue;
        }
        any_texture = true;
        if( !coords_read )
            continue;
        int coord = model->face_texture_coords ? model->face_texture_coords[i] : -1;
        if( coord < -1 || coord >= model->textured_face_count )
            return false;
        p1(&s->sec[MODEL_SEC_TEXTURE_COORDS], coord + 1);
        if( coord != -1 )
            any_coord = true;
    }

    if( checks_invariant && h->has_face_textures == 1 && !any_texture )
        return false;
    if( checks_invariant && coords_read && !any_coord )
        return false;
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

/** Order B: a p/m/n triple for the simple (render type 0) triangles only;
 *  the complex columns are the form's. */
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

/** `size` bytes, verbatim, into section `sec`. */
static void
model_enc_bytes(
    struct model_sections* s,
    int sec,
    const uint8_t* data,
    int size)
{
    for( int i = 0; data && i < size; i++ )
        p1(&s->sec[sec], data[i]);
}

/** The provenance's opaque tail, verbatim. Nothing without one. */
static void
model_enc_tail_provenance(
    struct model_sections* s,
    const struct RSCache_ModelProvenance* prov)
{
    /* null-sentinel: NULL is "no provenance": nothing was carried */
    if( !prov )
        return;
    model_enc_bytes(s, MODEL_SEC_TAIL, prov->tail, prov->tail_size);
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

/**
 * faceZOffsets (ext/mat): gate 1 and a byte per face when the model has
 * offsets; otherwise the gate the provenance recorded -- 0 without one, any
 * value other than 1 verbatim (the reference reads it as "no offsets"), 0 for
 * a recorded 1 whose offsets have since been dropped -- or nothing when the
 * provenance recorded the section absent (-1). Returns 1 when a gate was
 * written, 0 when none was, -1 for a recorded gate that is not a byte.
 */
static int
model_enc_face_z(
    struct model_sections* s,
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* prov)
{
    struct RSCache_Buffer* out = &s->sec[MODEL_SEC_FACE_Z];
    if( model->face_z_offsets )
    {
        p1(out, 1);
        for( int i = 0; i < model->face_count; i++ )
            p1(out, (uint8_t)model->face_z_offsets[i]);
        return 1;
    }

    int gate = prov ? prov->face_z_gate : 0;
    if( gate == -1 )
        return 0;
    if( gate < 0 || gate > 255 )
        return -1;
    p1(out, gate == 1 ? 0 : gate);
    return 1;
}

/**
 * What follows faceZOffsets, verbatim. The decoder reads a gate wherever a
 * byte is left after the section's place, so bytes there need a gate in
 * front of them: false when none was written (`gate_written`).
 */
static bool
model_enc_tail_post(
    struct model_sections* s,
    const uint8_t* data,
    int size,
    bool gate_written)
{
    if( size > 0 && !gate_written )
        return false;
    model_enc_bytes(s, MODEL_SEC_TAIL_POST, data, size);
    return true;
}

/* --------------------------------------------------------------- assembly --- */

/**
 * What a form's encode wrote, the same form's decode reads (M1). Every
 * refusal is made before the bytes are assembled, so a rejection here is an
 * encoder bug, not a property of the model: it aborts.
 */
static void
model_enc_verify(
    const struct RSCache_ModelForm* form,
    const uint8_t* out,
    uint32_t size)
{
#ifndef NDEBUG
    if( size == 0 )
        return;
    struct RSCache_Model* back = form->new_decode(out, (int)size, NULL);
    /* The form's own decode rejected what its encode wrote. */
    assert(back);
    RSCache_ModelFree(back);
#else
    (void)form;
    (void)out;
    (void)size;
#endif
}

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

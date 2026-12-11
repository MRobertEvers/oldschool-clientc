/*
 * The body of model_mat_v2: stamp FF FD, a 26-byte trailer, section order B
 * plus animaya skins, up to the end of the trailing-flag block. (Kept apart
 * from the form's own file, which reads the faceZOffsets section and the
 * tail.)
 *
 * OWNED BY THE MODEL AREA AGENT. Moved from decode_version3__osrs_material in
 * the pre-forms src/datatypes/model.c, reads bounded.
 */

#include "model_parts.h"

/** Bytes the FF FD layout reserves for the complex/cube texture mapping. */
static int
model_mat_mapping_size(
    int complex,
    int cube)
{
    return complex * (6 + 6 + 2 + 1 + 2) + cube * 2;
}

struct model_mat_decode
{
    struct model_bytes b;
    struct model_trailer t;
    struct model_layout L;
    struct RSCache_Model* model;
    /** Where the texture mapping columns end and the trailing-flag block
     *  starts. */
    int mapping_end;
    /** Where the trailing-flag block ends. */
    int after_trailing_flag;
};

/**
 * Everything up to and including the trailing-flag block: trailer, render
 * types, provenance header and mapping columns, arrays, vertices, skins, face
 * columns, indices, simple texture triangles.
 *
 * The complex/cube mapping columns after the simple p/m/n are carried
 * verbatim in provenance->mapping and not decoded (M3): the reference that
 * defines FF FD (the OSRS client's decodeType3, deob class136.method4578,
 * RuneLite ModelLoader.decodeType3) sizes them -- 6, 6, 2, 1 and 2 bytes per
 * complex triangle, 2 more per cube triangle -- and never reads them; their
 * widths are not OB3's (6, 6/7/9, 1, 1, 1), so OB3's field assignment cannot
 * be transplanted. No source in this tree says which column holds what.
 */
static void
model_mat_decode_body(
    struct model_mat_decode* d,
    const uint8_t* data,
    int size,
    struct RSCache_ModelProvenance* prov,
    const struct RSCache_ModelForm* form)
{
    memset(d, 0, sizeof(*d));
    d->b = model_bytes_init(data, size);
    model_part_trailer26_read(&d->b, &d->t);

    const struct model_trailer* t = &d->t;
    int vertex_count = t->vertex_count;
    int face_count = t->face_count;
    int textured_face_count = t->textured_face_count;
    int has_face_infos = t->flags[0];
    int model_priority = t->flags[1];
    int has_alpha = t->flags[2];
    int has_face_labels = t->flags[3];
    int has_face_textures = t->flags[4];
    int has_vertex_labels = t->flags[5];
    int has_animaya = t->flags[6];

    struct RSCache_Model* model = model_new_empty();
    d->model = model;
    model->vertex_count = vertex_count;
    model->face_count = face_count;
    model->textured_face_count = textured_face_count;

    int simple = 0;
    int complex = 0;
    int cube = 0;
    if( textured_face_count > 0 )
        model_part_render_types_read(&d->b, model, &simple, &complex, &cube);

    model_part_layout_order_b(
        &d->L, t, has_face_infos == 1, model_priority == 255, has_face_labels == 1, t->counts[5],
        has_alpha == 1, t->counts[3], has_face_textures == 1, t->counts[4], t->counts[0],
        t->counts[1], t->counts[2]);

    model_part_body_fits(&d->b, d->L.end, size - 26);

    /* After the simple p/m/n the complex (render type 1..3) triangles carry
     * five columns -- 6, 6, 2, 1 and 2 bytes each -- plus 2 bytes per cube
     * triangle (deob class136.method4578; RuneLite ModelLoader.decodeType3). */
    int simple_offset = d->L.end;
    int mapping_from = simple_offset + simple * 6;
    d->mapping_end = mapping_from + model_mat_mapping_size(complex, cube);

    model_prov_header(prov, form, t, 7);
    if( prov )
    {
        model_prov_bytes(&d->b, &prov->face_index_types, d->L.face_index_types, face_count);
        model_prov_bytes(&d->b, &prov->mapping, mapping_from, d->mapping_end - mapping_from);
        if( prov->mapping )
            prov->mapping_size = d->mapping_end - mapping_from;
    }

    model->vertices_x = (int*)model_alloc((size_t)vertex_count * sizeof(int));
    model->vertices_y = (int*)model_alloc((size_t)vertex_count * sizeof(int));
    model->vertices_z = (int*)model_alloc((size_t)vertex_count * sizeof(int));
    /* Zeroed for the index-type-0 case. */
    model->face_indices_a = (int*)model_alloc_zero((size_t)face_count, sizeof(int));
    model->face_indices_b = (int*)model_alloc_zero((size_t)face_count, sizeof(int));
    model->face_indices_c = (int*)model_alloc_zero((size_t)face_count, sizeof(int));
    if( has_vertex_labels == 1 )
        model->vertex_bone_map = (uint8_t*)model_alloc((size_t)vertex_count * sizeof(uint8_t));
    if( has_face_infos == 1 )
        model->face_infos = (uint8_t*)model_alloc((size_t)face_count * sizeof(uint8_t));
    if( model_priority == 255 )
        model->face_priorities = (uint8_t*)model_alloc((size_t)face_count * sizeof(uint8_t));
    else
        model->model_priority = (uint8_t)model_priority;
    if( has_alpha == 1 )
        model->face_alphas = (uint8_t*)model_alloc((size_t)face_count * sizeof(uint8_t));
    if( has_face_labels == 1 )
        model->face_bone_map = (uint8_t*)model_alloc_zero((size_t)face_count, sizeof(uint8_t));
    if( has_face_textures == 1 )
        model->face_textures = (int16_t*)model_alloc((size_t)face_count * sizeof(int16_t));
    if( has_face_textures == 1 && textured_face_count > 0 )
        model->face_texture_coords = (int16_t*)model_alloc_zero((size_t)face_count, sizeof(int16_t));
    model->face_colors = (uint16_t*)model_alloc((size_t)face_count * sizeof(uint16_t));
    if( textured_face_count > 0 )
    {
        /* Zeroed: only render-type-0 triangles have p/m/n in the stream. */
        model->textured_p_coordinate =
            (uint16_t*)model_alloc_zero((size_t)textured_face_count, sizeof(uint16_t));
        model->textured_m_coordinate =
            (uint16_t*)model_alloc_zero((size_t)textured_face_count, sizeof(uint16_t));
        model->textured_n_coordinate =
            (uint16_t*)model_alloc_zero((size_t)textured_face_count, sizeof(uint16_t));
    }

    model_part_vertices_read(&d->b, model, &d->L);
    if( has_vertex_labels == 1 )
        model_part_u8_column_read(&d->b, model->vertex_bone_map, vertex_count, d->L.vertex_skins);
    if( has_animaya == 1 )
        model_part_animaya_read(
            &d->b, model, d->L.vertex_skins + (has_vertex_labels == 1 ? vertex_count : 0));

    model_part_colors_read(&d->b, model, d->L.face_colors);
    if( has_face_infos == 1 )
        model_part_u8_column_read(&d->b, model->face_infos, face_count, d->L.face_infos);
    if( model_priority == 255 )
        model_part_u8_column_read(&d->b, model->face_priorities, face_count, d->L.face_priorities);
    if( has_alpha == 1 )
        model_part_u8_column_read(&d->b, model->face_alphas, face_count, d->L.face_alphas);
    if( has_face_labels == 1 )
        model_part_u8_column_read(&d->b, model->face_bone_map, face_count, d->L.face_skins);
    if( has_face_textures == 1 )
        model_part_face_textures_read(&d->b, model, &d->L);

    model_part_face_indices_read(&d->b, model, &d->L);
    if( textured_face_count > 0 )
        model_part_simple_texture_triangles_read(&d->b, model, simple_offset);

    d->after_trailing_flag = model_part_trailing_flag_skip(&d->b, d->mapping_end, size - 26);
}

static struct RSCache_Model*
model_mat_decode_finish(struct model_mat_decode* d)
{
    if( !d->b.short_read && !model_part_texture_invariant_holds(d->model) )
        d->b.short_read = true;
    return model_part_finish(&d->b, d->model);
}

/** What the mat layout carries: complex triangles, but not their mapping
 *  parameters (the columns are carried verbatim, not decoded). */
static const struct model_enc_caps model_mat_caps = {
    .order_b = true,
    .complex_mapping = false,
    .face_z = true,
    .format_version = false,
    .animaya = true,
};

/** Everything a mat encode writes in front of the mapping columns. */
static bool
model_mat_encode_body(
    struct model_sections* s,
    struct model_header* h,
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* prov)
{
    if( !model_enc_carries(&model_mat_caps, model) )
        return false;
    if( prov )
    {
        model_enc_header_from_flags_mat(h, prov);
    }
    else
    {
        model_enc_header_derive(h, model);
        /* All -1 is no textures (model_forms.h), and the mat decoder rejects
         * a face-texture column with nothing in it. */
        h->has_face_textures = model_enc_any_textured(model);
        h->has_animaya = model->animaya_group_counts != NULL;
    }
    if( !model_enc_header_satisfied(h, model) || !model_enc_header_satisfied_order_b(h, model) ||
        !model_enc_header_keeps(h, model) )
        return false;

    bool ok = model_enc_vertices(s, model);
    ok = ok && model_enc_face_indices(s, model, prov);
    ok = ok && model_enc_render_types(s, h, model);
    ok = ok && model_enc_face_columns_split(s, h, model, true);
    ok = ok && model_enc_face_columns_common(s, h, model);
    ok = ok && model_enc_vertex_skins(s, h, model);
    ok = ok && model_enc_animaya(s, h, model);
    ok = ok && model_enc_texture_triangles_simple(s, h, model);
    return ok;
}

/**
 * The mapping columns, the trailing-flag block, faceZOffsets and what
 * follows it.
 *
 * Mapping: the provenance's columns when their length is what the model's
 * render types reserve; zeros when there are none (the model holds nothing
 * for them: mat_v2 decodes no complex parameter, and model_enc_carries
 * refused any); a provenance whose columns no longer fit the render types is
 * refused. Trailing block: the provenance tail's first one or eleven bytes
 * (its first byte says which), else a zero flag. Then the gate and the rest
 * of the tail (M4: by position).
 */
static bool
model_mat_encode_tail(
    struct model_sections* s,
    const struct model_header* h,
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* prov)
{
    int complex = 0;
    int cube = 0;
    for( int k = 0; k < h->textured_face_count; k++ )
    {
        int type = model->texture_render_types[k];
        complex += model_enc_is_complex(type);
        cube += type == 2;
    }
    int mapping = model_mat_mapping_size(complex, cube);

    if( prov && prov->mapping_size > 0 )
    {
        if( prov->mapping_size != mapping )
            return false;
        model_enc_bytes(s, MODEL_SEC_COMPLEX_PMN, prov->mapping, prov->mapping_size);
    }
    else
    {
        for( int i = 0; i < mapping; i++ )
            p1(&s->sec[MODEL_SEC_COMPLEX_PMN], 0);
    }

    const uint8_t* post = NULL;
    int post_size = 0;
    if( prov && prov->tail_size > 0 )
    {
        int block = prov->tail[0] != 0 ? 11 : 1;
        if( block > prov->tail_size )
            return false;
        model_enc_bytes(s, MODEL_SEC_TAIL, prov->tail, block);
        post = prov->tail + block;
        post_size = prov->tail_size - block;
    }
    else
    {
        model_enc_tail_zeros(s, 1);
    }

    int gate = model_enc_face_z(s, model, prov);
    return gate >= 0 && model_enc_tail_post(s, post, post_size, gate == 1);
}

static uint32_t
model_mat_encode_finish(
    struct model_sections* s,
    const struct model_header* h,
    uint8_t* out,
    uint32_t out_capacity)
{
    struct RSCache_Buffer buffer;
    if( !model_enc_body(s, MODEL_ORDER_B, 26u, out, out_capacity, &buffer) )
        return 0;
    model_enc_trailer26_write(&buffer, s, h);
    return buffer.position;
}

/*
 * The body of model_ext_v2: stamp FF FE, a 23-byte trailer, section order A
 * plus animaya skins, up to the end of the Z column. (Kept apart from the
 * form's own file, which reads the faceZOffsets section and the tail.)
 *
 * OWNED BY THE MODEL AREA AGENT. Moved from decode_version2__osrs_extended in
 * the pre-forms src/datatypes/model.c, reads bounded.
 */

#include "model_parts.h"

struct model_ext_decode
{
    struct model_bytes b;
    struct model_trailer t;
    struct model_layout L;
    struct RSCache_Model* model;
    bool found_face_textures;
};

/**
 * The ext face columns: colour, then the packed info byte as OB2 has it (a
 * textured face's colour is its texture id), priority, alpha and face skin.
 * Unlike OB2 a face whose texture id reads as -1 does not count as textured.
 */
static void
model_ext_face_columns_read(
    struct model_ext_decode* d,
    int has_face_render_types,
    int model_priority,
    int has_alpha,
    int has_face_labels)
{
    struct model_bytes* b = &d->b;
    struct RSCache_Model* model = d->model;
    int colors_offset = d->L.face_colors;
    int infos_offset = d->L.face_infos;
    int priorities_offset = d->L.face_priorities;
    int alphas_offset = d->L.face_alphas;
    int skins_offset = d->L.face_skins;

    for( int i = 0; i < model->face_count; ++i )
    {
        model->face_colors[i] = (uint16_t)model_g2(b, &colors_offset);

        if( has_face_render_types == 1 )
        {
            int info = model_g1(b, &infos_offset);
            model->face_infos[i] = ((info & 1) == 1) ? 1 : 0;

            if( (info & 2) == 2 )
            {
                model->face_texture_coords[i] = (int16_t)(info >> 2);
                model->face_textures[i] = (int16_t)model->face_colors[i];
                model->face_colors[i] = 127;
                if( model->face_textures[i] != -1 )
                    d->found_face_textures = true;
            }
            else
            {
                model->face_texture_coords[i] = -1;
                model->face_textures[i] = -1;
            }
        }

        if( model_priority == 255 )
            model->face_priorities[i] = (uint8_t)model_g1(b, &priorities_offset);
        if( has_alpha == 1 )
            model->face_alphas[i] = (uint8_t)model_g1(b, &alphas_offset);
        if( has_face_labels == 1 )
            model->face_bone_map[i] = (uint8_t)model_g1(b, &skins_offset);
    }
}

/**
 * Everything up to the end of the Z column: trailer, provenance header,
 * arrays, vertices, skins, face columns, indices, texture triangles. The
 * provenance tail is left to the form, which knows where its last section
 * ends.
 */
static void
model_ext_decode_body(
    struct model_ext_decode* d,
    const uint8_t* data,
    int size,
    struct RSCache_ModelProvenance* prov,
    const struct RSCache_ModelForm* form)
{
    memset(d, 0, sizeof(*d));
    d->b = model_bytes_init(data, size);
    model_part_trailer23_read(&d->b, &d->t);

    const struct model_trailer* t = &d->t;
    int vertex_count = t->vertex_count;
    int face_count = t->face_count;
    int textured_face_count = t->textured_face_count;
    int has_face_render_types = t->flags[0];
    int model_priority = t->flags[1];
    int has_alpha = t->flags[2];
    int has_face_labels = t->flags[3];
    int has_vertex_labels = t->flags[4];
    int has_animaya = t->flags[5];

    model_part_layout_order_a(
        &d->L, t, model_priority == 255, has_face_labels == 1, has_face_render_types == 1,
        t->counts[4], has_alpha == 1, t->counts[3], t->counts[0], t->counts[1], t->counts[2]);
    model_part_body_fits(&d->b, d->L.end, size - 23);

    model_prov_header(prov, form, t, 6);
    if( prov )
    {
        model_prov_bytes(&d->b, &prov->face_index_types, d->L.face_index_types, face_count);
        if( has_face_render_types == 1 )
            model_prov_bytes(&d->b, &prov->face_info_bytes, d->L.face_infos, face_count);
    }

    struct RSCache_Model* model = model_new_empty();
    d->model = model;
    model->vertex_count = vertex_count;
    model->face_count = face_count;
    model->textured_face_count = textured_face_count;

    model->vertices_x = (int*)model_alloc((size_t)vertex_count * sizeof(int));
    model->vertices_y = (int*)model_alloc((size_t)vertex_count * sizeof(int));
    model->vertices_z = (int*)model_alloc((size_t)vertex_count * sizeof(int));
    /* Zeroed for the index-type-0 case. */
    model->face_indices_a = (int*)model_alloc_zero((size_t)face_count, sizeof(int));
    model->face_indices_b = (int*)model_alloc_zero((size_t)face_count, sizeof(int));
    model->face_indices_c = (int*)model_alloc_zero((size_t)face_count, sizeof(int));
    if( textured_face_count > 0 )
    {
        /* Every ext triangle is a simple one. */
        model->texture_render_types =
            (uint8_t*)model_alloc_zero((size_t)textured_face_count, sizeof(uint8_t));
        model->textured_p_coordinate =
            (uint16_t*)model_alloc((size_t)textured_face_count * sizeof(uint16_t));
        model->textured_m_coordinate =
            (uint16_t*)model_alloc((size_t)textured_face_count * sizeof(uint16_t));
        model->textured_n_coordinate =
            (uint16_t*)model_alloc((size_t)textured_face_count * sizeof(uint16_t));
    }
    if( has_vertex_labels == 1 )
        model->vertex_bone_map = (uint8_t*)model_alloc((size_t)vertex_count * sizeof(uint8_t));
    if( has_face_render_types == 1 )
    {
        model->face_infos = (uint8_t*)model_alloc((size_t)face_count * sizeof(uint8_t));
        model->face_texture_coords = (int16_t*)model_alloc((size_t)face_count * sizeof(int16_t));
        model->face_textures = (int16_t*)model_alloc((size_t)face_count * sizeof(int16_t));
    }
    if( model_priority == 255 )
        model->face_priorities = (uint8_t*)model_alloc((size_t)face_count * sizeof(uint8_t));
    else
        model->model_priority = (uint8_t)model_priority;
    if( has_alpha == 1 )
        model->face_alphas = (uint8_t*)model_alloc((size_t)face_count * sizeof(uint8_t));
    if( has_face_labels == 1 )
        model->face_bone_map = (uint8_t*)model_alloc((size_t)face_count * sizeof(uint8_t));
    model->face_colors = (uint16_t*)model_alloc((size_t)face_count * sizeof(uint16_t));

    model_part_vertices_read(&d->b, model, &d->L);
    if( has_vertex_labels == 1 )
        model_part_u8_column_read(&d->b, model->vertex_bone_map, vertex_count, d->L.vertex_skins);
    if( has_animaya == 1 )
        model_part_animaya_read(
            &d->b, model, d->L.vertex_skins + (has_vertex_labels == 1 ? vertex_count : 0));

    model_ext_face_columns_read(d, has_face_render_types, model_priority, has_alpha, has_face_labels);
    model_part_face_indices_read(&d->b, model, &d->L);
    model_part_texture_triangles_read(&d->b, model, d->L.texture_mapping);
}

/**
 * The ext tail of the decode: a face whose coordinate index names a triangle
 * whose p/m/n are its own vertices does not need it; the arrays nothing
 * survived in are dropped. An index past the triangles rejects the file (the
 * pre-forms decoder read past the array there; the reference client throws).
 */
static struct RSCache_Model*
model_ext_decode_finish(struct model_ext_decode* d)
{
    struct RSCache_Model* model = d->model;

    if( model->face_texture_coords != NULL )
    {
        bool any_face_uses_texture_coords = false;
        for( int i = 0; i < model->face_count; ++i )
        {
            int index = model->face_texture_coords[i] & 255;
            if( index == 255 )
                continue;
            if( index >= model->textured_face_count )
            {
                d->b.short_read = true;
                break;
            }
            if( model->face_indices_a[i] == (model->textured_p_coordinate[index] & 0xFFFF) &&
                model->face_indices_b[i] == (model->textured_m_coordinate[index] & 0xFFFF) &&
                model->face_indices_c[i] == (model->textured_n_coordinate[index] & 0xFFFF) )
                model->face_texture_coords[i] = -1;
            else
                any_face_uses_texture_coords = true;
        }

        if( !any_face_uses_texture_coords )
        {
            RSCACHE_FREE(model->face_texture_coords);
            model->face_texture_coords = NULL;
        }
    }

    if( !d->found_face_textures )
    {
        RSCACHE_FREE(model->face_textures);
        model->face_textures = NULL;
    }

    if( !d->b.short_read && !model_part_texture_invariant_holds(model) )
        d->b.short_read = true;
    return model_part_finish(&d->b, model);
}

/** What the ext layout carries. */
static const struct model_enc_caps model_ext_caps = {
    .order_b = false,
    .complex_mapping = false,
    .face_z = true,
    .format_version = false,
    .animaya = true,
};

/** Everything an ext encode writes before the faceZOffsets section. */
static bool
model_ext_encode_body(
    struct model_sections* s,
    struct model_header* h,
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* prov)
{
    if( !model_enc_carries(&model_ext_caps, model) )
        return false;
    if( prov )
    {
        model_enc_header_from_flags_ext(h, prov);
    }
    else
    {
        model_enc_header_derive(h, model);
        h->has_face_info = model_enc_info_flag_order_a(model);
        h->face_info_flags = h->has_face_info;
        h->has_animaya = model->animaya_group_counts != NULL;
    }
    if( !model_enc_header_satisfied(h, model) || !model_enc_header_keeps(h, model) ||
        !model_enc_header_keeps_order_a(h, model) )
        return false;

    bool ok = model_enc_vertices(s, model);
    ok = ok && model_enc_face_indices(s, model, prov);
    ok = ok && model_enc_face_columns_packed(s, h, model, prov);
    ok = ok && model_enc_face_columns_common(s, h, model);
    ok = ok && model_enc_vertex_skins(s, h, model);
    ok = ok && model_enc_animaya(s, h, model);
    ok = ok && model_enc_texture_triangles_all(s, h, model);
    return ok;
}

static uint32_t
model_ext_encode_finish(
    struct model_sections* s,
    const struct model_header* h,
    uint8_t* out,
    uint32_t out_capacity)
{
    struct RSCache_Buffer buffer;
    if( !model_enc_body(s, MODEL_ORDER_A, 23u, out, out_capacity, &buffer) )
        return 0;
    model_enc_trailer23_ext_write(&buffer, s, h);
    return buffer.position;
}

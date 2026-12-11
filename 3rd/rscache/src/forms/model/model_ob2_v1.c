/*
 * model_ob2_v1 -- the 2004 model layout: no stamp, an 18-byte trailer,
 * section order A, texture ids packed into the per-face info byte.
 *
 * OWNED BY THE MODEL AREA AGENT. Decode moved from decode_ob2 in the
 * pre-forms src/datatypes/model.c, reads bounded; encode is the OB2 path of
 * the pre-forms RSCache_ModelEncodeFormat.
 */

/* ------------------------------------------------------------------ decode */

/**
 * The OB2 face columns: colour, the packed info byte (bit 0 flat shading,
 * bit 1 textured, the top six bits the texture coordinate index -- a textured
 * face's colour IS its texture id, and its colour becomes 127), priority,
 * alpha and face skin. Returns, through the two flags, whether any face had an
 * info byte and whether any was textured.
 */
static void
model_ob2_v1_face_columns_read(
    struct model_bytes* b,
    struct RSCache_Model* model,
    const struct model_layout* L,
    int has_face_info,
    int model_priority,
    int has_alpha,
    int has_face_labels,
    bool* out_has_faceinfos,
    bool* out_has_textures)
{
    int colors_offset = L->face_colors;
    int infos_offset = L->face_infos;
    int priorities_offset = L->face_priorities;
    int alphas_offset = L->face_alphas;
    int skins_offset = L->face_skins;

    for( int i = 0; i < model->face_count; i++ )
    {
        model->face_colors[i] = (uint16_t)model_g2(b, &colors_offset);

        if( has_face_info == 1 )
        {
            *out_has_faceinfos = true;
            int info = model_g1(b, &infos_offset);
            model->face_infos[i] = (info & 1) ? 1 : 0;

            if( info & 2 )
            {
                model->face_texture_coords[i] = (int16_t)(info >> 2);
                model->face_textures[i] = (int16_t)model->face_colors[i];
                model->face_colors[i] = 127;
                *out_has_textures = true;
            }
            else
            {
                model->face_texture_coords[i] = -1;
                model->face_textures[i] = -1;
            }
        }

        if( model_priority == 255 )
            model->face_priorities[i] = (uint8_t)model_g1(b, &priorities_offset);
        else
            model->face_priorities[i] = (uint8_t)model_priority;

        if( has_alpha == 1 )
            model->face_alphas[i] = (uint8_t)model_g1(b, &alphas_offset);

        if( has_face_labels == 1 )
            model->face_bone_map[i] = (uint8_t)model_g1(b, &skins_offset);
    }
}

/**
 * A face whose coordinate index names a triangle whose p/m/n are the face's
 * own vertices does not need it, and the index becomes -1; if no face keeps
 * one the array is dropped. Returns false for an index past the triangles,
 * which the pre-forms decoder asserted on and the reference client throws on.
 */
static bool
model_ob2_v1_texture_coords_settle(struct RSCache_Model* model)
{
    bool has_valid_tex_face = false;
    for( int i = 0; i < model->face_count; i++ )
    {
        int index = model->face_texture_coords[i] & 255;
        if( index == 255 )
            continue;
        if( index >= model->textured_face_count )
            return false;
        if( model->face_indices_a[i] == (model->textured_p_coordinate[index] & 0xffff) &&
            model->face_indices_b[i] == (model->textured_m_coordinate[index] & 0xffff) &&
            model->face_indices_c[i] == (model->textured_n_coordinate[index] & 0xffff) )
            model->face_texture_coords[i] = -1;
        else
            has_valid_tex_face = true;
    }

    if( !has_valid_tex_face )
    {
        RSCACHE_FREE(model->face_texture_coords);
        model->face_texture_coords = NULL;
    }
    return true;
}

static struct RSCache_Model*
model_ob2_v1_decode(
    const uint8_t* data,
    int size,
    struct RSCache_ModelProvenance* prov)
{
    if( size < 18 )
        return NULL;
    assert(data);

    struct model_bytes b = model_bytes_init(data, size);
    struct model_trailer t;
    model_part_trailer18_read(&b, &t);

    int vertex_count = t.vertex_count;
    int face_count = t.face_count;
    int textured_face_count = t.textured_face_count;
    int has_face_info = t.flags[0];
    int model_priority = t.flags[1];
    int has_alpha = t.flags[2];
    int has_face_labels = t.flags[3];
    int has_vertex_labels = t.flags[4];

    struct model_layout L;
    model_part_layout_order_a(
        &L, &t, model_priority == 255, has_face_labels == 1, has_face_info == 1,
        has_vertex_labels == 1 ? vertex_count : 0, has_alpha == 1, t.counts[3], t.counts[0],
        t.counts[1], t.counts[2]);

    model_part_body_fits(&b, L.end, size - 18);

    model_prov_header(prov, &RSCACHE_MODEL_FORM_OB2_V1, &t, 5);
    if( prov )
    {
        model_prov_bytes(&b, &prov->face_index_types, L.face_index_types, face_count);
        if( has_face_info == 1 )
            model_prov_bytes(&b, &prov->face_info_bytes, L.face_infos, face_count);
        model_prov_tail(&b, prov, L.end, size - 18);
    }

    struct RSCache_Model* model = model_new_empty();
    model->vertex_count = vertex_count;
    model->face_count = face_count;
    model->textured_face_count = textured_face_count;

    /* OB2 allocates every per-face array whatever the flags say, then drops
     * the ones nothing filled. */
    model->vertices_x = (int*)model_alloc_zero((size_t)vertex_count, sizeof(int));
    model->vertices_y = (int*)model_alloc_zero((size_t)vertex_count, sizeof(int));
    model->vertices_z = (int*)model_alloc_zero((size_t)vertex_count, sizeof(int));
    model->face_indices_a = (int*)model_alloc_zero((size_t)face_count, sizeof(int));
    model->face_indices_b = (int*)model_alloc_zero((size_t)face_count, sizeof(int));
    model->face_indices_c = (int*)model_alloc_zero((size_t)face_count, sizeof(int));
    model->face_colors = (uint16_t*)model_alloc_zero((size_t)face_count, sizeof(uint16_t));
    model->face_priorities = (uint8_t*)model_alloc_zero((size_t)face_count, sizeof(uint8_t));
    if( has_alpha == 1 )
        model->face_alphas = (uint8_t*)model_alloc_zero((size_t)face_count, sizeof(uint8_t));
    model->face_infos = (uint8_t*)model_alloc_zero((size_t)face_count, sizeof(uint8_t));
    model->face_textures = (int16_t*)model_alloc_zero((size_t)face_count, sizeof(int16_t));
    model->face_texture_coords = (int16_t*)model_alloc_zero((size_t)face_count, sizeof(int16_t));
    model->textured_p_coordinate =
        (uint16_t*)model_alloc_zero((size_t)textured_face_count, sizeof(uint16_t));
    model->textured_m_coordinate =
        (uint16_t*)model_alloc_zero((size_t)textured_face_count, sizeof(uint16_t));
    model->textured_n_coordinate =
        (uint16_t*)model_alloc_zero((size_t)textured_face_count, sizeof(uint16_t));
    if( has_vertex_labels == 1 )
        model->vertex_bone_map = (uint8_t*)model_alloc_zero((size_t)vertex_count, sizeof(uint8_t));
    if( has_face_labels == 1 )
        model->face_bone_map = (uint8_t*)model_alloc_zero((size_t)face_count, sizeof(uint8_t));

    model_part_vertices_read(&b, model, &L);
    if( has_vertex_labels == 1 )
        model_part_u8_column_read(&b, model->vertex_bone_map, vertex_count, L.vertex_skins);

    bool has_faceinfos = false;
    bool has_textures = false;
    model_ob2_v1_face_columns_read(
        &b, model, &L, has_face_info, model_priority, has_alpha, has_face_labels, &has_faceinfos,
        &has_textures);

    model_part_face_indices_read_repeat(&b, model, &L);
    model_part_texture_triangles_read(&b, model, L.texture_mapping);

    /* F2: also with no triangles -- a textured face then names a triangle
     * that is not there, which ext rejects the same way (the pre-forms OB2
     * decoder skipped the check and handed the index on). */
    if( has_textures && !model_ob2_v1_texture_coords_settle(model) )
        b.short_read = true;

    model->model_priority = (uint8_t)model_priority;

    if( !has_faceinfos )
    {
        RSCACHE_FREE(model->face_infos);
        model->face_infos = NULL;
    }

    if( !has_textures )
    {
        RSCACHE_FREE(model->face_textures);
        model->face_textures = NULL;
        RSCACHE_FREE(model->face_texture_coords);
        model->face_texture_coords = NULL;
    }

    if( !b.short_read && !model_part_texture_invariant_holds(model) )
        b.short_read = true;
    return model_part_finish(&b, model);
}

/**
 * Does the OB2 layout account for every byte in front of the trailer? True
 * for every OB2 file measured (3,780 of 3,780 in cache254.lostcity: none has
 * a tail). The sets use it to accept a stamped file as OB2
 * (model_sets.c): a stamp-shaped ending is an OB2 file's face-index byte
 * count, and only a real OB2 file's sections add up to exactly its length.
 */
static bool
model_ob2_v1_exact(
    const uint8_t* data,
    int size)
{
    assert(data);
    if( size < 18 )
        return false;

    struct model_bytes b = model_bytes_init(data, size);
    struct model_trailer t;
    model_part_trailer18_read(&b, &t);
    struct model_layout L;
    model_part_layout_order_a(
        &L, &t, t.flags[1] == 255, t.flags[3] == 1, t.flags[0] == 1,
        t.flags[4] == 1 ? t.vertex_count : 0, t.flags[2] == 1, t.counts[3], t.counts[0],
        t.counts[1], t.counts[2]);
    return !b.short_read && L.end == size - 18;
}

/* ------------------------------------------------------------------ encode */

/** What OB2 carries: no faceZOffsets, no animaya (no header flag for it),
 *  simple texture triangles only, shading bit only. */
static const struct model_enc_caps model_ob2_v1_caps = {
    .order_b = false,
    .complex_mapping = false,
    .face_z = false,
    .format_version = false,
};

static uint32_t
model_ob2_v1_encode(
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* provenance,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(model);
    assert(out);
    if( !model_enc_model_complete(model) || !model_enc_carries(&model_ob2_v1_caps, model) )
        return 0;

    const struct RSCache_ModelProvenance* prov =
        model_enc_provenance_for(provenance, model, &RSCACHE_MODEL_FORM_OB2_V1, 5);

    struct model_header h;
    if( prov )
    {
        model_enc_header_from_flags_ob2(&h, prov);
    }
    else
    {
        model_enc_header_derive(&h, model);
        h.model_priority = model_enc_priority_ob2(model);
        h.has_face_info = model_enc_info_flag_order_a(model);
        h.face_info_flags = h.has_face_info;
    }
    if( !model_enc_header_satisfied(&h, model) || !model_enc_header_keeps(&h, model) ||
        !model_enc_header_keeps_order_a(&h, model) )
        return 0;

    struct model_sections s;
    model_enc_sections_init(&s);

    bool ok = model_enc_vertices(&s, model);
    ok = ok && model_enc_face_indices(&s, model, prov);
    ok = ok && model_enc_face_columns_packed(&s, &h, model, prov);
    ok = ok && model_enc_face_columns_common(&s, &h, model);
    ok = ok && model_enc_vertex_skins(&s, &h, model);
    ok = ok && model_enc_texture_triangles_all(&s, &h, model);
    if( ok )
        model_enc_tail_provenance(&s, prov);

    uint32_t written = 0;
    struct RSCache_Buffer buffer;
    if( ok && model_enc_body(&s, MODEL_ORDER_A, 18u, out, out_capacity, &buffer) )
    {
        model_enc_trailer18_write(&buffer, &s, &h);
        written = buffer.position;
    }

    model_enc_sections_release(&s);
    model_enc_verify(&RSCACHE_MODEL_FORM_OB2_V1, out, written);
    return written;
}

static uint32_t
model_ob2_v1_cut(struct RSCache_Model* model)
{
    return model_enc_cut(&model_ob2_v1_caps, model);
}

const struct RSCache_ModelForm RSCACHE_MODEL_FORM_OB2_V1 = {
    .name = "model_ob2_v1",
    .format = RSCACHE_MODEL_FORMAT_OB2,
    .stamp = RSCACHE_MODEL_STAMP_NONE,
    .new_decode = model_ob2_v1_decode,
    .encode = model_ob2_v1_encode,
    .cut = model_ob2_v1_cut,
    .exact = model_ob2_v1_exact,
};

/*
 * model_ob3_v1 -- stamp FF FF, a 23-byte trailer, section order B: texture
 * render types, a separate face-texture column, and the complex/cube texture
 * mapping blocks.
 *
 * OWNED BY THE MODEL AREA AGENT. Decode moved from decode_ob3 in the
 * pre-forms src/datatypes/model.c, reads bounded; encode is the OB3 path of
 * the pre-forms RSCache_ModelEncodeFormat. Built from the parts in
 * model_parts_decode.c / model_parts_encode.c (compiled before this file).
 */

#include "model_parts.h"

/* ------------------------------------------------------------------ decode */

/*
 * The complex texture scale block. Its width is chosen by an in-file version
 * byte (in front of the trailer when header-flags bit 3 is set; 1 when not):
 * below 14 three u16, at 14 u16/u24/u16 (Y alone widened -- the asymmetry is
 * the format's), from 15 three u24. A data branch, so a table indexed by the
 * byte's band rather than a form per version.
 */
struct model_ob3_v1_scale_reader
{
    int bytes;
    int (*read_x)(struct model_bytes*, int*);
    int (*read_y)(struct model_bytes*, int*);
    int (*read_z)(struct model_bytes*, int*);
};

static const struct model_ob3_v1_scale_reader model_ob3_v1_scale_readers[3] = {
    { 6, model_g2, model_g2, model_g2 },
    { 7, model_g2, model_g3, model_g2 },
    { 9, model_g3, model_g3, model_g3 },
};

static const struct model_ob3_v1_scale_reader*
model_ob3_v1_scale_reader_for(int format_version)
{
    int band = format_version < 14 ? 0 : (format_version == 14 ? 1 : 2);
    return &model_ob3_v1_scale_readers[band];
}

/**
 * The complex (render type 1..3) triangles' mapping: from five column blocks
 * after the simple p/m/n, one cursor each, a face drawing from a block only
 * when its type calls for it. Mirrors rs-map-viewer's
 * ModelData.decodeTextureMapping. Cube (type 2) faces take two more bytes from
 * the translation block, interleaved in face order.
 */
static void
model_ob3_v1_complex_mapping_read(
    struct model_bytes* b,
    struct RSCache_Model* model,
    const struct model_ob3_v1_scale_reader* scale,
    int complex_offset,
    int scale_offset,
    int rotation_offset,
    int direction_offset,
    int translation_offset)
{
    int tc = model->textured_face_count;

    model->texture_scale_x = (int32_t*)model_alloc_zero((size_t)tc, sizeof(int32_t));
    model->texture_scale_y = (int32_t*)model_alloc_zero((size_t)tc, sizeof(int32_t));
    model->texture_scale_z = (int32_t*)model_alloc_zero((size_t)tc, sizeof(int32_t));
    model->texture_rotation = (int8_t*)model_alloc_zero((size_t)tc, sizeof(int8_t));
    model->texture_direction = (int8_t*)model_alloc_zero((size_t)tc, sizeof(int8_t));
    model->texture_speed = (int8_t*)model_alloc_zero((size_t)tc, sizeof(int8_t));
    model->texture_trans_u = (int8_t*)model_alloc_zero((size_t)tc, sizeof(int8_t));
    model->texture_trans_v = (int8_t*)model_alloc_zero((size_t)tc, sizeof(int8_t));

    for( int i = 0; i < tc; ++i )
    {
        int type = model->texture_render_types[i] & 255;
        if( type < 1 || type > 3 )
            continue;

        /* Not vertex indices here -- a raw axis triple. See model.h. */
        model->textured_p_coordinate[i] = (uint16_t)model_g2(b, &complex_offset);
        model->textured_m_coordinate[i] = (uint16_t)model_g2(b, &complex_offset);
        model->textured_n_coordinate[i] = (uint16_t)model_g2(b, &complex_offset);

        model->texture_scale_x[i] = scale->read_x(b, &scale_offset);
        model->texture_scale_y[i] = scale->read_y(b, &scale_offset);
        model->texture_scale_z[i] = scale->read_z(b, &scale_offset);

        model->texture_rotation[i] = (int8_t)model_g1(b, &rotation_offset);
        model->texture_direction[i] = (int8_t)model_g1(b, &direction_offset);
        model->texture_speed[i] = (int8_t)model_g1(b, &translation_offset);
        if( type == 2 )
        {
            model->texture_trans_u[i] = (int8_t)model_g1(b, &translation_offset);
            model->texture_trans_v[i] = (int8_t)model_g1(b, &translation_offset);
        }
    }
}

static struct RSCache_Model*
model_ob3_v1_decode(
    const uint8_t* data,
    int size,
    struct RSCache_ModelProvenance* prov)
{
    assert(data);

    struct model_bytes b = model_bytes_init(data, size);
    struct model_trailer t;
    model_part_trailer23_read(&b, &t);
    if( b.short_read )
        return NULL;

    int vertex_count = t.vertex_count;
    int face_count = t.face_count;
    int textured_face_count = t.textured_face_count;
    /*
     * A bitmask, not a boolean:
     *   0x1  face render types (face infos) present
     *   0x2  particle effects present  (data lives past everything else; not decoded)
     *   0x4  billboards present        (likewise)
     *   0x8  a version byte precedes the trailer
     * Per rs-map-viewer's ModelData.decodeV1, the only reference that handles
     * the 643 branch. Reading it as `== 1` is what broke every 643-era model.
     */
    int header_flags = t.flags[0];
    int has_face_render_types = header_flags & 0x1;
    int model_priority = t.flags[1];
    int has_alpha = t.flags[2];
    int has_face_labels = t.flags[3];
    int has_face_textures = t.flags[4];
    int has_vertex_labels = t.flags[5];

    int format_version = 1;
    if( (header_flags & 0x8) != 0 && size >= 24 )
        format_version = data[size - 24] & 0xff;

    struct RSCache_Model* model = model_new_empty();
    /* Version >= 13 vertices are stored at 4x and the reference shifts them
     * down after decode; recorded for the consumer -- see model.h. */
    model->format_version = format_version;
    model->vertex_count = vertex_count;
    model->face_count = face_count;
    model->textured_face_count = textured_face_count;

    int simple = 0;
    int complex = 0;
    int cube = 0;
    if( textured_face_count > 0 )
        model_part_render_types_read(&b, model, &simple, &complex, &cube);

    struct model_layout L;
    model_part_layout_order_b(
        &L, &t, has_face_render_types == 1, model_priority == 255, has_face_labels == 1,
        has_vertex_labels == 1 ? vertex_count : 0, has_alpha == 1, t.counts[3],
        has_face_textures == 1, t.counts[4], t.counts[0], t.counts[1], t.counts[2]);

    /* Texture mapping after the Z column: simple p/m/n, complex p/m/n, the
     * scale block, then one byte each of rotation, direction and translation
     * (speed) per complex triangle, plus two per cube triangle. */
    const struct model_ob3_v1_scale_reader* scale = model_ob3_v1_scale_reader_for(format_version);
    int simple_offset = L.end;
    int complex_offset = simple_offset + simple * 6;
    int scale_offset = complex_offset + complex * 6;
    int rotation_offset = scale_offset + complex * scale->bytes;
    int direction_offset = rotation_offset + complex;
    int translation_offset = direction_offset + complex;
    int mapping_end = translation_offset + complex + cube * 2;

    model_prov_header(prov, &RSCACHE_MODEL_FORM_OB3_V1, &t, 6);
    if( prov )
    {
        model_prov_bytes(&b, &prov->face_index_types, L.face_index_types, face_count);
        /* The simple triples are re-encoded from the model, so the tail starts
         * after them and carries the complex/cube blocks. */
        model_prov_tail(&b, prov, complex_offset, size - 23);
    }

    model->vertices_x = (int*)model_alloc((size_t)vertex_count * sizeof(int));
    model->vertices_y = (int*)model_alloc((size_t)vertex_count * sizeof(int));
    model->vertices_z = (int*)model_alloc((size_t)vertex_count * sizeof(int));
    /* Zeroed: a face whose index type is 0 has none of the three assigned. */
    model->face_indices_a = (int*)model_alloc_zero((size_t)face_count, sizeof(int));
    model->face_indices_b = (int*)model_alloc_zero((size_t)face_count, sizeof(int));
    model->face_indices_c = (int*)model_alloc_zero((size_t)face_count, sizeof(int));
    if( has_vertex_labels == 1 )
        model->vertex_bone_map = (uint8_t*)model_alloc((size_t)vertex_count * sizeof(uint8_t));
    if( has_face_render_types == 1 )
        model->face_infos = (uint8_t*)model_alloc((size_t)face_count * sizeof(uint8_t));
    if( model_priority == 255 )
        model->face_priorities = (uint8_t*)model_alloc((size_t)face_count * sizeof(uint8_t));
    else
        model->model_priority = (uint8_t)model_priority;
    if( has_alpha == 1 )
        model->face_alphas = (uint8_t*)model_alloc((size_t)face_count * sizeof(uint8_t));
    if( has_face_labels == 1 )
        model->face_bone_map = (uint8_t*)model_alloc((size_t)face_count * sizeof(uint8_t));
    if( has_face_textures == 1 )
        model->face_textures = (int16_t*)model_alloc((size_t)face_count * sizeof(int16_t));
    if( has_face_textures == 1 && textured_face_count > 0 )
        /* Only textured faces get a coordinate byte; the rest read 0, as the
         * reference's zeroed array does. */
        model->face_texture_coords = (int16_t*)model_alloc_zero((size_t)face_count, sizeof(int16_t));
    model->face_colors = (uint16_t*)model_alloc((size_t)face_count * sizeof(uint16_t));
    if( textured_face_count > 0 )
    {
        /* Zeroed: only render-type-0 (simple) triangles have p/m/n in the stream. */
        model->textured_p_coordinate =
            (uint16_t*)model_alloc_zero((size_t)textured_face_count, sizeof(uint16_t));
        model->textured_m_coordinate =
            (uint16_t*)model_alloc_zero((size_t)textured_face_count, sizeof(uint16_t));
        model->textured_n_coordinate =
            (uint16_t*)model_alloc_zero((size_t)textured_face_count, sizeof(uint16_t));
    }

    model_part_vertices_read(&b, model, &L);
    if( has_vertex_labels == 1 )
        model_part_u8_column_read(&b, model->vertex_bone_map, vertex_count, L.vertex_skins);

    model_part_colors_read(&b, model, L.face_colors);
    if( has_face_render_types == 1 )
        model_part_u8_column_read(&b, model->face_infos, face_count, L.face_infos);
    if( model_priority == 255 )
        model_part_u8_column_read(&b, model->face_priorities, face_count, L.face_priorities);
    if( has_alpha == 1 )
        model_part_u8_column_read(&b, model->face_alphas, face_count, L.face_alphas);
    if( has_face_labels == 1 )
        model_part_u8_column_read(&b, model->face_bone_map, face_count, L.face_skins);
    if( has_face_textures == 1 )
        model_part_face_textures_read(&b, model, &L);

    model_part_face_indices_read(&b, model, &L);

    if( textured_face_count > 0 )
        model_part_simple_texture_triangles_read(&b, model, simple_offset);
    if( complex > 0 && textured_face_count > 0 )
        model_ob3_v1_complex_mapping_read(
            &b, model, scale, complex_offset, scale_offset, rotation_offset, direction_offset,
            translation_offset);

    model_part_trailing_flag_skip(&b, mapping_end);

    return model_part_finish(&b, model);
}

/* ------------------------------------------------------------------ encode */

static uint32_t
model_ob3_v1_encode(
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* provenance,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(model);
    assert(out);
    if( !model_enc_model_complete(model) )
        return 0;

    const struct RSCache_ModelProvenance* prov =
        model_enc_provenance_for(provenance, model, &RSCACHE_MODEL_FORM_OB3_V1, 6);

    struct model_header h;
    if( prov )
    {
        model_enc_header_from_flags_ob3(&h, prov);
    }
    else
    {
        model_enc_header_derive(&h, model);
        h.has_face_textures = model->face_textures != NULL;
    }
    if( !model_enc_header_satisfied(&h, model) || !model_enc_header_satisfied_order_b(&h, model) )
        return 0;

    struct model_sections s;
    model_enc_sections_init(&s);

    bool ok = model_enc_vertices(&s, model);
    ok = ok && model_enc_face_indices(&s, model, prov);
    ok = ok && model_enc_render_types(&s, &h, model);
    ok = ok && model_enc_face_columns_split(&s, &h, model);
    ok = ok && model_enc_face_columns_common(&s, &h, model);
    ok = ok && model_enc_vertex_skins(&s, &h, model);
    ok = ok && model_enc_texture_triangles_simple(&s, &h, model);
    if( ok && prov )
        model_enc_tail_provenance(&s, prov);
    else if( ok )
        /* decode reads the trailing flag unconditionally; two zero bytes are the
         * minimal trailing structure (EXCEPTIONS.md B11). */
        model_enc_tail_zeros(&s, 2);

    uint32_t written = 0;
    struct RSCache_Buffer buffer;
    if( ok && model_enc_body(&s, MODEL_ORDER_B, 23u, out, out_capacity, &buffer) )
    {
        model_enc_trailer23_ob3_write(&buffer, &s, &h);
        written = buffer.position;
    }

    model_enc_sections_release(&s);
    return written;
}

const struct RSCache_ModelForm RSCACHE_MODEL_FORM_OB3_V1 = {
    .name = "model_ob3_v1",
    .format = RSCACHE_MODEL_FORMAT_OB3,
    .stamp = RSCACHE_MODEL_STAMP_FFFF,
    .new_decode = model_ob3_v1_decode,
    .encode = model_ob3_v1_encode,
};

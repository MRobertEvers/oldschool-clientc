#ifndef RSCACHE_TEST_MODEL_CANON_H
#define RSCACHE_TEST_MODEL_CANON_H

/*
 * "Reads back identically", for the model tests (test_model_fixes.c,
 * test_model_forms.c): does `back` -- a decode, by `form`, of what was
 * encoded from `src` -- hold what `src` holds, in every field a consumer
 * reads, as far as that layout can say it?
 *
 * The layouts read some values back as equal ones, and those are the only
 * differences allowed (src/forms/model/model_forms.h):
 *   - an absent array and an all-zero (or all -1, for textures) one;
 *   - a per-face priority array and the whole-model priority;
 *   - in an order-A layout (OB2, ext), a textured face's colour (the slot
 *     carries the texture id; the decoder leaves 127), and a coordinate
 *     index naming the triangle whose p/m/n are the face's own vertices,
 *     which the decoder erases to -1;
 *   - the coordinate of an untextured face;
 *   - a format_version of 0 (no layout said) and 1 (OB3's "no version").
 * Everything else must match. An encoder that cannot make it match must
 * refuse; that is what test_model_fixes.c holds every form to.
 */

#include "datatypes/model.h"
#include "forms/model/model_forms.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

static int
canon_u8(
    const uint8_t* v,
    int i)
{
    return v ? v[i] : 0;
}

static int
canon_i8(
    const int8_t* v,
    int i)
{
    return v ? v[i] : 0;
}

static int
canon_i32(
    const int32_t* v,
    int i)
{
    return v ? v[i] : 0;
}

static int
canon_texture(
    const struct RSCache_Model* m,
    int face)
{
    return m->face_textures ? m->face_textures[face] : -1;
}

static int
canon_priority(
    const struct RSCache_Model* m,
    int face)
{
    return m->face_priorities ? m->face_priorities[face] : m->model_priority;
}

static int
canon_render_type(
    const struct RSCache_Model* m,
    int k)
{
    return m->texture_render_types ? m->texture_render_types[k] : 0;
}

static int
canon_is_complex(int type)
{
    return type >= 1 && type <= 3;
}

/** A textured face's coordinate as an order-A layout reads it back. */
static int
canon_coord_order_a(
    const struct RSCache_Model* m,
    int face)
{
    int c = m->face_texture_coords ? m->face_texture_coords[face] : -1;
    if( c >= 0 && c < m->textured_face_count && m->textured_p_coordinate &&
        m->face_indices_a[face] == m->textured_p_coordinate[c] &&
        m->face_indices_b[face] == m->textured_m_coordinate[c] &&
        m->face_indices_c[face] == m->textured_n_coordinate[c] )
        return -1;
    return c;
}

static int
canon_coord(
    const struct RSCache_Model* m,
    int face,
    bool order_b)
{
    if( !order_b )
        return canon_coord_order_a(m, face);
    return m->face_texture_coords ? m->face_texture_coords[face] : -1;
}

static int
canon_version(const struct RSCache_Model* m)
{
    return m->format_version == 0 ? 1 : m->format_version;
}

#define CANON_DIFF(...)                                                                            \
    do                                                                                             \
    {                                                                                              \
        if( why )                                                                                  \
            snprintf(why, why_size, __VA_ARGS__);                                                  \
        return false;                                                                              \
    } while( 0 )

static bool
model_canon_equal(
    const struct RSCache_Model* src,
    const struct RSCache_Model* back,
    const struct RSCache_ModelForm* form,
    char* why,
    size_t why_size)
{
    bool order_b = form == &RSCACHE_MODEL_FORM_OB3_V1 || form == &RSCACHE_MODEL_FORM_MAT_V2;
    bool ob3 = form == &RSCACHE_MODEL_FORM_OB3_V1;

    if( src->vertex_count != back->vertex_count || src->face_count != back->face_count ||
        src->textured_face_count != back->textured_face_count )
        CANON_DIFF("counts");
    int vc = src->vertex_count;
    int fc = src->face_count;
    int tc = src->textured_face_count;

    for( int i = 0; i < vc; i++ )
    {
        if( src->vertices_x[i] != back->vertices_x[i] || src->vertices_y[i] != back->vertices_y[i] ||
            src->vertices_z[i] != back->vertices_z[i] )
            CANON_DIFF("vertex %d", i);
        if( canon_u8(src->vertex_bone_map, i) != canon_u8(back->vertex_bone_map, i) )
            CANON_DIFF("vertex_bone_map %d", i);
        int sa = src->animaya_group_counts && i < src->animaya_vertex_count
                     ? src->animaya_group_counts[i]
                     : 0;
        int ba = back->animaya_group_counts && i < back->animaya_vertex_count
                     ? back->animaya_group_counts[i]
                     : 0;
        if( sa != ba )
            CANON_DIFF("animaya_group_counts %d", i);
        for( int j = 0; j < sa; j++ )
            if( src->animaya_groups[i][j] != back->animaya_groups[i][j] ||
                src->animaya_scales[i][j] != back->animaya_scales[i][j] )
                CANON_DIFF("animaya %d/%d", i, j);
    }

    for( int i = 0; i < fc; i++ )
    {
        if( src->face_indices_a[i] != back->face_indices_a[i] ||
            src->face_indices_b[i] != back->face_indices_b[i] ||
            src->face_indices_c[i] != back->face_indices_c[i] )
            CANON_DIFF("face indices %d", i);
        int tex = canon_texture(src, i);
        if( tex != canon_texture(back, i) )
            CANON_DIFF("face_textures %d", i);
        bool textured = tex != -1;
        if( !(textured && !order_b) && src->face_colors[i] != back->face_colors[i] )
            CANON_DIFF("face_colors %d", i);
        if( textured && canon_coord(src, i, order_b) != canon_coord(back, i, order_b) )
            CANON_DIFF("face_texture_coords %d", i);
        if( canon_u8(src->face_infos, i) != canon_u8(back->face_infos, i) )
            CANON_DIFF("face_infos %d", i);
        if( canon_priority(src, i) != canon_priority(back, i) )
            CANON_DIFF("priority %d", i);
        if( canon_u8(src->face_alphas, i) != canon_u8(back->face_alphas, i) )
            CANON_DIFF("face_alphas %d", i);
        if( canon_u8(src->face_bone_map, i) != canon_u8(back->face_bone_map, i) )
            CANON_DIFF("face_bone_map %d", i);
        if( canon_i8(src->face_z_offsets, i) != canon_i8(back->face_z_offsets, i) )
            CANON_DIFF("face_z_offsets %d", i);
    }

    for( int k = 0; k < tc; k++ )
    {
        int type = canon_render_type(src, k);
        if( type != canon_render_type(back, k) )
            CANON_DIFF("texture_render_types %d", k);
        if( src->textured_p_coordinate[k] != back->textured_p_coordinate[k] ||
            src->textured_m_coordinate[k] != back->textured_m_coordinate[k] ||
            src->textured_n_coordinate[k] != back->textured_n_coordinate[k] )
            CANON_DIFF("texture triangle %d p/m/n", k);
        bool complex = canon_is_complex(type);
        if( canon_i32(src->texture_scale_x, k) != canon_i32(back->texture_scale_x, k) ||
            canon_i32(src->texture_scale_y, k) != canon_i32(back->texture_scale_y, k) ||
            canon_i32(src->texture_scale_z, k) != canon_i32(back->texture_scale_z, k) ||
            canon_i8(src->texture_rotation, k) != canon_i8(back->texture_rotation, k) ||
            canon_i8(src->texture_direction, k) != canon_i8(back->texture_direction, k) ||
            canon_i8(src->texture_speed, k) != canon_i8(back->texture_speed, k) ||
            canon_i8(src->texture_trans_u, k) != canon_i8(back->texture_trans_u, k) ||
            canon_i8(src->texture_trans_v, k) != canon_i8(back->texture_trans_v, k) )
            CANON_DIFF("texture triangle %d mapping (%s)", k, complex && ob3 ? "ob3" : "zero");
    }

    if( canon_version(src) != canon_version(back) )
        CANON_DIFF("format_version");
    return true;
}

#undef CANON_DIFF

#endif

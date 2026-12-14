/*
 * The reuse cross-check's records (toridraw_zone_check.h): what a zone's bake
 * reads of a model -- positions, face indices, lit colours (a, b, c and the
 * flat colour), alphas, priorities, depth biases, face infos (not their
 * SHARED bit: who owns the words is not what they say), texture ids,
 * texture coordinates, P/M/N, render types, an HD model's mappings, and the
 * per-model flags and priority -- copied, and compared field by field.
 */
#include "toridraw_zone_check.h"

#include "toridraw_alloc.h"
#include "toridraw_face_infos.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct td_check_view
{
    int count;
    struct
    {
        const char* name;
        const void* data;
        size_t bytes;
    } arrays[32];
    /* The scalars, as one array of their own. */
    int32_t scalars[9];
};

static void
td_check_add(
    struct td_check_view* v,
    const char* name,
    const void* data,
    size_t count,
    size_t element_bytes)
{
    assert(v->count < 32);
    v->arrays[v->count].name = name;
    v->arrays[v->count].data = data && count ? data : NULL;
    v->arrays[v->count].bytes = data && count ? count * element_bytes : 0u;
    v->count++;
}

/* Every array a bake reads of `handle`, in a fixed order, pointing into it. */
static void
td_check_view_of(
    struct td_check_view* v,
    struct ToriDraw_ModelHandle handle)
{
    const struct ToriDraw_Model* m;
    size_t faces;
    size_t textured;
    size_t vertices;
    assert(ToriDraw_ModelKindIsFull(handle.kind));
    m = ToriDraw_ModelRead(handle);
    assert(m);
    memset(v, 0, sizeof(*v));
    faces = m->face_count > 0 ? (size_t)m->face_count : 0u;
    textured = m->textured_face_count > 0 ? (size_t)m->textured_face_count : 0u;
    vertices = m->vertex_count > 0 ? (size_t)m->vertex_count : 0u;
    v->scalars[0] = m->vertex_count;
    v->scalars[1] = m->face_count;
    v->scalars[2] = m->textured_face_count;
    v->scalars[3] = m->flags;
    v->scalars[4] = m->tile_sort_kernel;
    v->scalars[5] = m->model_priority;
    v->scalars[6] = (int32_t)m->face_infos.count;
    v->scalars[7] = (int32_t)(m->face_infos.flags & ~TORIDRAW_FACEINFOS_SHARED);
    v->scalars[8] = handle.kind == TORIDRAWMK_MODEL_HD;
    td_check_add(v, "counts/flags/priority", v->scalars, 9u, sizeof(v->scalars[0]));
    td_check_add(v, "vertices_x", m->vertices_x, vertices, sizeof(*m->vertices_x));
    td_check_add(v, "vertices_y", m->vertices_y, vertices, sizeof(*m->vertices_y));
    td_check_add(v, "vertices_z", m->vertices_z, vertices, sizeof(*m->vertices_z));
    td_check_add(v, "face_colors_a", m->face_colors_a, faces, sizeof(*m->face_colors_a));
    td_check_add(v, "face_colors_b", m->face_colors_b, faces, sizeof(*m->face_colors_b));
    td_check_add(v, "face_colors_c", m->face_colors_c, faces, sizeof(*m->face_colors_c));
    td_check_add(v, "face_indices_a", m->face_indices_a, faces, sizeof(*m->face_indices_a));
    td_check_add(v, "face_indices_b", m->face_indices_b, faces, sizeof(*m->face_indices_b));
    td_check_add(v, "face_indices_c", m->face_indices_c, faces, sizeof(*m->face_indices_c));
    td_check_add(v, "face_colors", m->face_colors, faces, sizeof(*m->face_colors));
    td_check_add(v, "face_textures", m->face_textures, faces, sizeof(*m->face_textures));
    td_check_add(v, "face_alphas", m->face_alphas, faces, sizeof(*m->face_alphas));
    td_check_add(v, "face_priorities", m->face_priorities, (faces + 1u) / 2u, sizeof(*m->face_priorities));
    td_check_add(v, "face_z_offsets", m->face_z_offsets, faces, sizeof(*m->face_z_offsets));
    td_check_add(v, "face_infos", m->face_infos.words,
        m->face_infos.words ? ToriDraw_FaceInfosWordCount(m->face_infos.count) : 0u, sizeof(*m->face_infos.words));
    td_check_add(v, "textured_p", m->textured_p_coordinate, textured, sizeof(*m->textured_p_coordinate));
    td_check_add(v, "textured_m", m->textured_m_coordinate, textured, sizeof(*m->textured_m_coordinate));
    td_check_add(v, "textured_n", m->textured_n_coordinate, textured, sizeof(*m->textured_n_coordinate));
    td_check_add(v, "texture_render_types", m->texture_render_types, textured, sizeof(*m->texture_render_types));
    td_check_add(v, "face_texture_coords", m->face_texture_coords, faces, sizeof(*m->face_texture_coords));
    if( handle.kind == TORIDRAWMK_MODEL_HD )
    {
        const struct ToriDraw_ModelHD* hd = (const struct ToriDraw_ModelHD*)handle.u.model.model;
        td_check_add(v, "hd_texture_mappings", hd->texture_mappings, textured, sizeof(*hd->texture_mappings));
    }
}

void
ToriDraw_ZoneCheckRecordTake(
    struct ToriDraw_ZoneCheckRecord* out,
    int element_id,
    struct ToriDraw_ModelHandle model,
    const struct ToriDraw_Position* local)
{
    struct td_check_view v;
    assert(out);
    assert(local);
    td_check_view_of(&v, model);
    memset(out, 0, sizeof(*out));
    out->element_id = element_id;
    out->local = *local;
    out->array_count = v.count;
    for( int i = 0; i < v.count; i++ )
    {
        out->arrays[i].name = v.arrays[i].name;
        out->arrays[i].bytes = v.arrays[i].bytes;
        if( v.arrays[i].bytes == 0u )
            continue;
        out->arrays[i].data = TORIDRAW_MALLOC(v.arrays[i].bytes);
        assert(out->arrays[i].data);
        memcpy(out->arrays[i].data, v.arrays[i].data, v.arrays[i].bytes);
    }
}

void
ToriDraw_ZoneCheckRecordFree(struct ToriDraw_ZoneCheckRecord* record)
{
    if( !record )
        return;
    for( int i = 0; i < record->array_count; i++ )
        TORIDRAW_FREE(record->arrays[i].data);
    memset(record, 0, sizeof(*record));
}

bool
ToriDraw_ZoneCheckRecordSame(
    const struct ToriDraw_ZoneCheckRecord* kept,
    struct ToriDraw_ModelHandle model,
    const struct ToriDraw_Position* local,
    char* what,
    size_t what_size)
{
    struct td_check_view v;
    assert(kept);
    assert(local);
    assert(what);
    assert(what_size > 0u);
    what[0] = '\0';
    if( kept->local.x != local->x || kept->local.y != local->y || kept->local.z != local->z ||
        kept->local.yaw != local->yaw || kept->local.pitch != local->pitch || kept->local.roll != local->roll )
    {
        snprintf(what, what_size, "place: kept (%d,%d,%d yaw %d) now (%d,%d,%d yaw %d)", kept->local.x,
            kept->local.y, kept->local.z, kept->local.yaw, local->x, local->y, local->z, local->yaw);
        return false;
    }
    td_check_view_of(&v, model);
    assert(v.count == kept->array_count);
    for( int i = 0; i < v.count; i++ )
    {
        const unsigned char* a = (const unsigned char*)kept->arrays[i].data;
        const unsigned char* b = (const unsigned char*)v.arrays[i].data;
        if( kept->arrays[i].bytes != v.arrays[i].bytes )
        {
            snprintf(what, what_size, "%s: kept %zu bytes, now %zu", v.arrays[i].name, kept->arrays[i].bytes,
                v.arrays[i].bytes);
            return false;
        }
        if( kept->arrays[i].bytes == 0u || memcmp(a, b, kept->arrays[i].bytes) == 0 )
            continue;
        for( size_t k = 0; k < kept->arrays[i].bytes; k++ )
            if( a[k] != b[k] )
            {
                snprintf(what, what_size, "%s: byte %zu of %zu differs (kept 0x%02x, now 0x%02x)", v.arrays[i].name,
                    k, kept->arrays[i].bytes, a[k], b[k]);
                return false;
            }
    }
    return true;
}

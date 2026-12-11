#include "rscache.h"
#include "../rscache_alloc.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// face_texture_coords/face_textures must be NULL, or have at least one
// non-(-1) entry, to avoid false-positives in the has_textures check.
static void
model_assert_texture_invariant(const struct RSCache_Model* model)
{
    if( model->face_texture_coords != NULL )
    {
        bool found = false;
        for( int i = 0; i < model->face_count; i++ )
        {
            if( model->face_texture_coords[i] != -1 )
            {
                found = true;
                break;
            }
        }
        assert(found);
    }

    if( model->face_textures != NULL )
    {
        bool found = false;
        for( int i = 0; i < model->face_count; i++ )
        {
            if( model->face_textures[i] != -1 )
            {
                found = true;
                break;
            }
        }
        assert(found);
    }
}

// computeAnimationTables
//
struct RSCache_ModelBones*
RSCache_ModelBonesNewDecode(
    const uint8_t* vertex_bone_map,
    int vertex_bone_map_count)
{
    struct RSCache_ModelBones* bones =
        (struct RSCache_ModelBones*)RSCACHE_MALLOC(sizeof(struct RSCache_ModelBones));
    if( !bones )
        return NULL;

    // Initialize group counts array
    int bone_counts[256] = { 0 };
    int num_bones = 0;

    // Count occurrences of each group and find max group number
    for( int i = 0; i < vertex_bone_map_count; i++ )
    {
        int bone = vertex_bone_map[i];
        if( bone >= 0 )
        {
            bone_counts[bone]++;
            if( bone > num_bones )
                num_bones = bone;
        }
    }

    // Allocate arrays
    bones->bones_count = num_bones + 1;
    bones->bones = (uint16_t**)RSCACHE_MALLOC((num_bones + 1) * sizeof(uint16_t*));
    bones->bones_sizes = (uint16_t*)RSCACHE_MALLOC((num_bones + 1) * sizeof(uint16_t));

    if( !bones->bones || !bones->bones_sizes )
    {
        RSCACHE_FREE(bones->bones);
        RSCACHE_FREE(bones->bones_sizes);
        RSCACHE_FREE(bones);
        return NULL;
    }

    // Allocate each group array
    for( int i = 0; i <= num_bones; i++ )
    {
        bones->bones[i] = (uint16_t*)RSCACHE_MALLOC((size_t)bone_counts[i] * sizeof(uint16_t));
        bones->bones_sizes[i] = 0;
    }

    // Fill the groups
    for( int i = 0; i < vertex_bone_map_count; i++ )
    {
        int bone = vertex_bone_map[i];
        if( bone >= 0 )
            bones->bones[bone][bones->bones_sizes[bone]++] = (uint16_t)i;
    }

    return bones;
}

/* ======================================================= decode / encode === */
/*
 * The model codecs are canonical forms (src/forms/model/): six layouts, decode
 * and encode, built from shared parts. A revision's model slot is a SET of
 * forms, indexed by the stamp in a file's last two bytes, plus the form it
 * authors in (model_sets.c). The public entry points below pick the set and
 * forward to it.
 */

const struct RSCache_ModelSet*
RSCache_ModelSetFor(const struct RSCache* profile)
{
    const struct RSCache_ModelSet* set = RSCache_ProfileRev(profile)->model.models;
    assert(set);
    return set;
}

const struct RSCache_ModelForm*
RSCache_ModelAuthorForm(const struct RSCache* profile)
{
    const struct RSCache_ModelForm* author = RSCache_ModelSetFor(profile)->author;
    /* Every revision's set states the layout it writes. */
    assert(author);
    return author;
}

int
RSCache_ModelCodecVersion(const struct RSCache* cache)
{
    return RSCache_ModelAuthorForm(cache)->format;
}

struct RSCache_Model*
RSCache_ModelNewDecodeProfile(
    const struct RSCache* profile,
    const uint8_t* data,
    int data_size)
{
    return RSCache_ModelSetDecode(RSCache_ModelSetFor(profile), data, data_size, NULL);
}

struct RSCache_Model*
RSCache_ModelNewDecodeProfileProvenance(
    const struct RSCache* profile,
    const uint8_t* data,
    int data_size,
    struct RSCache_ModelProvenance** out_provenance)
{
    return RSCache_ModelSetDecode(RSCache_ModelSetFor(profile), data, data_size, out_provenance);
}

void
RSCache_ModelProvenanceFree(struct RSCache_ModelProvenance* provenance)
{
    if( !provenance )
        return;

    RSCACHE_FREE(provenance->face_index_types);
    RSCACHE_FREE(provenance->face_info_bytes);
    RSCACHE_FREE(provenance->tail);
    RSCACHE_FREE(provenance->mapping);
    RSCACHE_FREE(provenance);
}

uint32_t
RSCache_ModelEncodeBound(
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* provenance)
{
    assert(model);

    /* Per vertex: a flag byte plus up to three 2-byte deltas, plus a bone byte and
     * an animaya group byte. Per face: an index type, up to three 2-byte index
     * deltas, an info byte, a priority, an alpha, a bone byte, two colour bytes,
     * two texture bytes, a coordinate byte and a faceZOffsets byte. Per texture
     * triangle: a render type, six p/m/n bytes, and as a complex triangle up
     * to 9 scale, 3 parameter and 2 translation bytes (OB3) or 19 mapping
     * bytes (mat). The 64 covers the 26-byte trailer, the gate, the trailing
     * flag and OB3's spare byte and version byte. */
    uint32_t bound = 64u;
    bound += (uint32_t)model->vertex_count * 9u;
    bound += (uint32_t)model->face_count * 18u;
    bound += (uint32_t)model->textured_face_count * 26u;

    if( model->animaya_group_counts )
    {
        for( int i = 0; i < model->animaya_vertex_count; i++ )
            bound += 1u + 2u * (uint32_t)model->animaya_group_counts[i];
    }

    if( provenance )
        bound += (uint32_t)provenance->tail_size + (uint32_t)provenance->mapping_size;

    return bound;
}

uint32_t
RSCache_ModelEncodeFormat(
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* provenance,
    int format,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(model);
    assert(out);
    const struct RSCache_ModelForm* form = RSCache_ModelFormForFormat(format);
    if( !form )
        return 0;
    return form->encode(model, provenance, out, out_capacity);
}

uint32_t
RSCache_ModelCutForForm(
    const struct RSCache_ModelForm* form,
    struct RSCache_Model* model)
{
    assert(form);
    assert(model);
    return form->cut(model);
}

uint32_t
RSCache_ModelEncodeForm(
    const struct RSCache_ModelForm* form,
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* provenance,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(form);
    assert(model);
    assert(out);
    return form->encode(model, provenance, out, out_capacity);
}

uint32_t
RSCache_ModelEncode(
    const struct RSCache* cache,
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* provenance,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(model);
    assert(out);

    /* A provenance names the layout the source used, which beats any guess from
     * the profile -- the format travels with the file, not with the revision. */
    const struct RSCache_ModelForm* form = NULL;
    if( provenance && provenance->header_flag_count > 0 )
        form = provenance->form ? provenance->form : RSCache_ModelFormForFormat(provenance->format);
    else
        form = RSCache_ModelAuthorForm(cache);
    if( !form )
        return 0;
    return form->encode(model, provenance, out, out_capacity);
}


/** A copy of `count` elements of `size` bytes, or NULL for an absent array.
 *  Allocation failure is an assertion (top-level CLAUDE.md). */
static void*
model_copy_array(
    const void* src,
    int count,
    size_t size)
{
    /* null-sentinel: an absent array copies as absent */
    if( !src )
        return NULL;
    size_t bytes = (size_t)(count > 0 ? count : 0) * size;
    void* copy = RSCACHE_MALLOC(bytes ? bytes : 1);
    assert(copy);
    if( bytes )
        memcpy(copy, src, bytes);
    return copy;
}

struct RSCache_Model*
RSCache_ModelNewCopy(const struct RSCache_Model* model)
{
    assert(model);
    struct RSCache_Model* copy = (struct RSCache_Model*)RSCACHE_MALLOC(sizeof(struct RSCache_Model));
    assert(copy);
    memset(copy, 0, sizeof(struct RSCache_Model));

    int vc = model->vertex_count;
    int fc = model->face_count;
    int tc = model->textured_face_count;

    /* Not geometry, but load-bearing on it: the ToriRS adaptor keys the reference's
     * version-13+ scaleDown on this, and the dat2 model task adapts a COPY — dropping it
     * here silently un-scales every 643 model. */
    copy->format_version = model->format_version;

    copy->vertex_count = vc;
    copy->vertices_x = model_copy_array(model->vertices_x, vc, sizeof(int));
    copy->vertices_y = model_copy_array(model->vertices_y, vc, sizeof(int));
    copy->vertices_z = model_copy_array(model->vertices_z, vc, sizeof(int));
    copy->vertex_bone_map = model_copy_array(model->vertex_bone_map, vc, sizeof(uint8_t));
    copy->face_bone_map = model_copy_array(model->face_bone_map, fc, sizeof(uint8_t));

    copy->face_count = fc;
    copy->face_indices_a = model_copy_array(model->face_indices_a, fc, sizeof(int));
    copy->face_indices_b = model_copy_array(model->face_indices_b, fc, sizeof(int));
    copy->face_indices_c = model_copy_array(model->face_indices_c, fc, sizeof(int));
    copy->face_alphas = model_copy_array(model->face_alphas, fc, sizeof(uint8_t));
    copy->face_infos = model_copy_array(model->face_infos, fc, sizeof(uint8_t));
    copy->face_priorities = model_copy_array(model->face_priorities, fc, sizeof(uint8_t));
    copy->face_colors = model_copy_array(model->face_colors, fc, sizeof(uint16_t));
    copy->model_priority = model->model_priority;

    copy->textured_face_count = tc;
    copy->textured_p_coordinate = model_copy_array(model->textured_p_coordinate, tc, sizeof(uint16_t));
    copy->textured_m_coordinate = model_copy_array(model->textured_m_coordinate, tc, sizeof(uint16_t));
    copy->textured_n_coordinate = model_copy_array(model->textured_n_coordinate, tc, sizeof(uint16_t));
    copy->face_textures = model_copy_array(model->face_textures, fc, sizeof(int16_t));
    copy->face_texture_coords = model_copy_array(model->face_texture_coords, fc, sizeof(int16_t));
    copy->texture_render_types = model_copy_array(model->texture_render_types, tc, sizeof(uint8_t));

    /* The complex texture mapping: a copy without it maps every cylinder,
     * cube and sphere face as though its parameters were zero. */
    copy->texture_scale_x = model_copy_array(model->texture_scale_x, tc, sizeof(int32_t));
    copy->texture_scale_y = model_copy_array(model->texture_scale_y, tc, sizeof(int32_t));
    copy->texture_scale_z = model_copy_array(model->texture_scale_z, tc, sizeof(int32_t));
    copy->texture_rotation = model_copy_array(model->texture_rotation, tc, sizeof(int8_t));
    copy->texture_direction = model_copy_array(model->texture_direction, tc, sizeof(int8_t));
    copy->texture_speed = model_copy_array(model->texture_speed, tc, sizeof(int8_t));
    copy->texture_trans_u = model_copy_array(model->texture_trans_u, tc, sizeof(int8_t));
    copy->texture_trans_v = model_copy_array(model->texture_trans_v, tc, sizeof(int8_t));

    copy->face_z_offsets = model_copy_array(model->face_z_offsets, fc, sizeof(int8_t));

    copy->rotated = model->rotated;

    if( model->animaya_group_counts )
    {
        int avc = model->animaya_vertex_count;
        copy->animaya_vertex_count = avc;
        copy->animaya_group_counts = model_copy_array(model->animaya_group_counts, avc, sizeof(uint8_t));
        copy->animaya_groups = (uint8_t**)RSCACHE_CALLOC((size_t)(avc > 0 ? avc : 1), sizeof(uint8_t*));
        copy->animaya_scales = (uint8_t**)RSCACHE_CALLOC((size_t)(avc > 0 ? avc : 1), sizeof(uint8_t*));
        assert(copy->animaya_groups);
        assert(copy->animaya_scales);
        for( int i = 0; i < avc; i++ )
        {
            int cnt = (int)model->animaya_group_counts[i];
            if( cnt <= 0 )
                continue;
            copy->animaya_groups[i] =
                model_copy_array(model->animaya_groups ? model->animaya_groups[i] : NULL, cnt, 1);
            copy->animaya_scales[i] =
                model_copy_array(model->animaya_scales ? model->animaya_scales[i] : NULL, cnt, 1);
        }
    }

    return copy;
}

static int
copy_vertex(
    struct RSCache_Model* model,
    struct RSCache_Model* other,
    int vertex_index)
{
    int new_vertex_count = -1;
    int vert_x = other->vertices_x[vertex_index];
    int vert_y = other->vertices_y[vertex_index];
    int vert_z = other->vertices_z[vertex_index];

    for( int i = 0; i < model->vertex_count; i++ )
    {
        if( vert_x == model->vertices_x[i] && vert_y == model->vertices_y[i] &&
            vert_z == model->vertices_z[i] )
        {
            new_vertex_count = i;
            break;
        }
    }

    if( new_vertex_count == -1 )
    {
        new_vertex_count = model->vertex_count;
        model->vertices_x[new_vertex_count] = vert_x;
        model->vertices_y[new_vertex_count] = vert_y;
        model->vertices_z[new_vertex_count] = vert_z;

        // Vertex skins (animaya)
        if( model->animaya_group_counts && other->animaya_group_counts && other->animaya_groups &&
            other->animaya_scales )
        {
            int cnt = (int)other->animaya_group_counts[vertex_index];
            model->animaya_group_counts[new_vertex_count] = (uint8_t)cnt;
            if( cnt > 0 )
            {
                model->animaya_groups[new_vertex_count] = (uint8_t*)RSCACHE_MALLOC((size_t)cnt);
                model->animaya_scales[new_vertex_count] = (uint8_t*)RSCACHE_MALLOC((size_t)cnt);
                if( model->animaya_groups[new_vertex_count] && other->animaya_groups[vertex_index] )
                    memcpy(
                        model->animaya_groups[new_vertex_count],
                        other->animaya_groups[vertex_index],
                        (size_t)cnt);
                if( model->animaya_scales[new_vertex_count] && other->animaya_scales[vertex_index] )
                    memcpy(
                        model->animaya_scales[new_vertex_count],
                        other->animaya_scales[vertex_index],
                        (size_t)cnt);
            }
        }

        if( model->vertex_bone_map && other->vertex_bone_map )
        {
            model->vertex_bone_map[new_vertex_count] = other->vertex_bone_map[vertex_index];
        }

        new_vertex_count = model->vertex_count++;
    }

    return new_vertex_count;
}

struct RSCache_Model*
RSCache_ModelNewMerge(
    struct RSCache_Model** models,
    int model_count)
{
    struct RSCache_Model* model = (struct RSCache_Model*)RSCACHE_MALLOC(sizeof(struct RSCache_Model));
    memset(model, 0, sizeof(struct RSCache_Model));

    /* All parts of a merge come from one era; carry the version so a later adaptation
     * still applies the version-13+ scaleDown (see RSCache_ModelNewCopy). */
    if( model_count > 0 && models[0] )
        model->format_version = models[0]->format_version;

    int vertex_count = 0;
    int face_count = 0;
    int textured_face_count = 0;

    bool has_face_render_prios = false;
    bool has_face_render_infos = false;
    bool has_face_render_colors = false;
    bool has_face_render_alphas = false;
    bool has_face_z_offsets = false;
    bool has_face_render_textures = false;
    bool has_vertex_bones = false;
    bool has_face_bones = false;
    bool has_animaya = false;

    for( int i = 0; i < model_count; i++ )
    {
        vertex_count += models[i]->vertex_count;
        face_count += models[i]->face_count;
        textured_face_count += models[i]->textured_face_count;

        if( models[i]->face_priorities || models[i]->model_priority )
            has_face_render_prios = true;

        if( models[i]->face_infos )
            has_face_render_infos = true;

        if( models[i]->face_colors )
            has_face_render_colors = true;

        if( models[i]->face_alphas )
            has_face_render_alphas = true;

        if( models[i]->face_z_offsets )
            has_face_z_offsets = true;

        if( models[i]->face_textures )
            has_face_render_textures = true;

        if( models[i]->vertex_bone_map )
            has_vertex_bones = true;

        if( models[i]->face_bone_map )
            has_face_bones = true;

        if( models[i]->animaya_group_counts && models[i]->animaya_groups &&
            models[i]->animaya_scales )
            has_animaya = true;
    }

    int* vertices_x = (int*)RSCACHE_MALLOC(vertex_count * sizeof(int));
    int* vertices_y = (int*)RSCACHE_MALLOC(vertex_count * sizeof(int));
    int* vertices_z = (int*)RSCACHE_MALLOC(vertex_count * sizeof(int));
    memset(vertices_x, 0, vertex_count * sizeof(int));
    memset(vertices_y, 0, vertex_count * sizeof(int));
    memset(vertices_z, 0, vertex_count * sizeof(int));

    int* face_indices_a = (int*)RSCACHE_MALLOC(face_count * sizeof(int));
    int* face_indices_b = (int*)RSCACHE_MALLOC(face_count * sizeof(int));
    int* face_indices_c = (int*)RSCACHE_MALLOC(face_count * sizeof(int));
    memset(face_indices_a, 0, face_count * sizeof(int));
    memset(face_indices_b, 0, face_count * sizeof(int));
    memset(face_indices_c, 0, face_count * sizeof(int));

    uint8_t* face_alphas = NULL;
    if( has_face_render_alphas )
    {
        face_alphas = (uint8_t*)RSCACHE_MALLOC((size_t)face_count * sizeof(uint8_t));
        memset(face_alphas, 0, (size_t)face_count * sizeof(uint8_t));
    }

    /* A part without depth biases contributes zeros [class131's merge:
     * field1755 is allocated when any part has one, left 0 elsewhere]. */
    int8_t* face_z_offsets = NULL;
    if( has_face_z_offsets )
    {
        face_z_offsets = (int8_t*)RSCACHE_MALLOC((size_t)face_count * sizeof(int8_t));
        assert(face_z_offsets);
        memset(face_z_offsets, 0, (size_t)face_count * sizeof(int8_t));
    }

    uint8_t* face_infos = NULL;
    if( has_face_render_infos )
    {
        face_infos = (uint8_t*)RSCACHE_MALLOC((size_t)face_count * sizeof(uint8_t));
        memset(face_infos, 0, (size_t)face_count * sizeof(uint8_t));
    }

    uint8_t* face_priorities = NULL;
    if( has_face_render_prios )
    {
        face_priorities = (uint8_t*)RSCACHE_MALLOC((size_t)face_count * sizeof(uint8_t));
        memset(face_priorities, 0, (size_t)face_count * sizeof(uint8_t));
    }

    uint16_t* face_colors = NULL;
    if( has_face_render_colors )
    {
        face_colors = (uint16_t*)RSCACHE_MALLOC((size_t)face_count * sizeof(uint16_t));
        memset(face_colors, 0, (size_t)face_count * sizeof(uint16_t));
    }

    uint16_t* textured_p_coordinate = NULL;
    if( has_face_render_textures )
    {
        textured_p_coordinate = (uint16_t*)RSCACHE_MALLOC((size_t)textured_face_count * sizeof(uint16_t));
        memset(textured_p_coordinate, 0, (size_t)textured_face_count * sizeof(uint16_t));
    }

    uint16_t* textured_m_coordinate = NULL;
    if( has_face_render_textures )
    {
        textured_m_coordinate = (uint16_t*)RSCACHE_MALLOC((size_t)textured_face_count * sizeof(uint16_t));
        memset(textured_m_coordinate, 0, (size_t)textured_face_count * sizeof(uint16_t));
    }

    uint16_t* textured_n_coordinate = NULL;
    if( has_face_render_textures )
    {
        textured_n_coordinate = (uint16_t*)RSCACHE_MALLOC((size_t)textured_face_count * sizeof(uint16_t));
        memset(textured_n_coordinate, 0, (size_t)textured_face_count * sizeof(uint16_t));
    }

    uint8_t* vertex_bone_map = NULL;
    if( has_vertex_bones )
    {
        vertex_bone_map = (uint8_t*)RSCACHE_MALLOC((size_t)vertex_count * sizeof(uint8_t));
        memset(vertex_bone_map, 0, (size_t)vertex_count * sizeof(uint8_t));
    }

    uint8_t* face_bone_map = NULL;
    if( has_face_bones )
    {
        face_bone_map = (uint8_t*)RSCACHE_MALLOC((size_t)face_count * sizeof(uint8_t));
        memset(face_bone_map, 0, (size_t)face_count * sizeof(uint8_t));
    }

    uint8_t* animaya_group_counts = NULL;
    uint8_t** animaya_groups = NULL;
    uint8_t** animaya_scales = NULL;
    if( has_animaya )
    {
        animaya_group_counts = (uint8_t*)RSCACHE_CALLOC((size_t)vertex_count, sizeof(uint8_t));
        animaya_groups = (uint8_t**)RSCACHE_CALLOC((size_t)vertex_count, sizeof(uint8_t*));
        animaya_scales = (uint8_t**)RSCACHE_CALLOC((size_t)vertex_count, sizeof(uint8_t*));
    }

    int16_t* face_textures = NULL;
    int16_t* face_texture_coords = NULL;
    if( has_face_render_textures )
    {
        face_textures = (int16_t*)RSCACHE_MALLOC((size_t)face_count * sizeof(int16_t));
        face_texture_coords = (int16_t*)RSCACHE_MALLOC((size_t)face_count * sizeof(int16_t));

        memset(face_textures, 0, (size_t)face_count * sizeof(int16_t));
        memset(face_texture_coords, 0, (size_t)face_count * sizeof(int16_t));
    }

    unsigned char* texture_render_types = NULL;
    if( has_face_render_textures )
    {
        texture_render_types = (unsigned char*)RSCACHE_MALLOC(textured_face_count * sizeof(unsigned char));
        memset(texture_render_types, 0, textured_face_count * sizeof(unsigned char));
    }

    // model->vertex_count = vertex_count;
    // model->face_count = face_count;
    // model->textured_face_count = textured_face_count;

    model->texture_render_types = texture_render_types;

    model->vertices_x = vertices_x;
    model->vertices_y = vertices_y;
    model->vertices_z = vertices_z;

    model->face_indices_a = face_indices_a;
    model->face_indices_b = face_indices_b;
    model->face_indices_c = face_indices_c;

    model->face_alphas = face_alphas;
    model->face_z_offsets = face_z_offsets;
    model->face_infos = face_infos;
    model->face_priorities = face_priorities;

    model->face_colors = face_colors;

    model->textured_p_coordinate = textured_p_coordinate;
    model->textured_m_coordinate = textured_m_coordinate;
    model->textured_n_coordinate = textured_n_coordinate;

    model->face_textures = face_textures;
    model->face_texture_coords = face_texture_coords;

    model->vertex_bone_map = vertex_bone_map;
    model->face_bone_map = face_bone_map;

    if( has_animaya )
    {
        model->animaya_vertex_count = vertex_count;
        model->animaya_group_counts = animaya_group_counts;
        model->animaya_groups = animaya_groups;
        model->animaya_scales = animaya_scales;
    }

    for( int i = 0; i < model_count; i++ )
    {
        int face_count = models[i]->face_count;
        for( int j = 0; j < face_count; j++ )
        {
            if( face_alphas && models[i]->face_alphas )
                model->face_alphas[model->face_count] = models[i]->face_alphas[j];

            if( face_z_offsets && models[i]->face_z_offsets )
                model->face_z_offsets[model->face_count] = models[i]->face_z_offsets[j];

            if( face_infos && models[i]->face_infos )
                model->face_infos[model->face_count] = models[i]->face_infos[j];

            if( face_priorities )
            {
                if( models[i]->face_priorities )
                    model->face_priorities[model->face_count] = models[i]->face_priorities[j];
                else if( models[i]->model_priority )
                    model->face_priorities[model->face_count] = models[i]->model_priority;
            }

            if( face_colors && models[i]->face_colors )
                model->face_colors[model->face_count] = models[i]->face_colors[j];

            if( face_alphas && models[i]->face_alphas )
                model->face_alphas[model->face_count] = models[i]->face_alphas[j];

            if( face_bone_map )
            {
                assert(models[i]->face_count > j);
                if( models[i]->face_bone_map )
                    model->face_bone_map[model->face_count] = models[i]->face_bone_map[j];
                else
                    model->face_bone_map[model->face_count] = (uint8_t)255;
            }

            int index_a = copy_vertex(model, models[i], models[i]->face_indices_a[j]);
            int index_b = copy_vertex(model, models[i], models[i]->face_indices_b[j]);
            int index_c = copy_vertex(model, models[i], models[i]->face_indices_c[j]);

            model->face_indices_a[model->face_count] = index_a;
            model->face_indices_b[model->face_count] = index_b;
            model->face_indices_c[model->face_count] = index_c;

            if( has_face_render_textures )
            {
                if( models[i]->face_texture_coords )
                {
                    model->face_texture_coords[model->face_count] =
                        models[i]->face_texture_coords[j];
                }
                else
                {
                    model->face_texture_coords[model->face_count] = -1;
                }

                if( models[i]->face_textures )
                {
                    model->face_textures[model->face_count] = models[i]->face_textures[j];
                }
                else
                {
                    model->face_textures[model->face_count] = -1;
                }
            }

            model->face_count++;
        }

        for( int j = 0; j < models[i]->textured_face_count; j++ )
        {
            int vertex_index_p = 0;
            int vertex_index_m = 0;
            int vertex_index_n = 0;

            if( textured_p_coordinate && models[i]->textured_p_coordinate )
                vertex_index_p =
                    copy_vertex(model, models[i], (int)models[i]->textured_p_coordinate[j]);

            if( textured_m_coordinate && models[i]->textured_m_coordinate )
                vertex_index_m =
                    copy_vertex(model, models[i], (int)models[i]->textured_m_coordinate[j]);

            if( textured_n_coordinate && models[i]->textured_n_coordinate )
                vertex_index_n =
                    copy_vertex(model, models[i], (int)models[i]->textured_n_coordinate[j]);

            assert(vertex_index_p > -1);
            assert(vertex_index_m > -1);
            assert(vertex_index_n > -1);

            model->textured_p_coordinate[model->textured_face_count] = vertex_index_p;
            model->textured_m_coordinate[model->textured_face_count] = vertex_index_m;
            model->textured_n_coordinate[model->textured_face_count] = vertex_index_n;

            model->face_texture_coords[model->textured_face_count] =
                models[i]->face_texture_coords[j];

            model->textured_face_count++;
        }
    }

    model_assert_texture_invariant(model);
    return model;
}

void
RSCache_ModelBonesFree(struct RSCache_ModelBones* modelbones)
{
    if( !modelbones )
        return;

    for( int i = 0; i < modelbones->bones_count; i++ )
        RSCACHE_FREE(modelbones->bones[i]);
    RSCACHE_FREE(modelbones->bones);
    RSCACHE_FREE(modelbones->bones_sizes);

    RSCACHE_FREE(modelbones);
}

void
RSCache_ModelFree(struct RSCache_Model* model)
{
    if( !model )
        return;

    if( model->face_bone_map )
        RSCACHE_FREE(model->face_bone_map);

    if( model->vertices_x )
        RSCACHE_FREE(model->vertices_x);
    if( model->vertices_y )
        RSCACHE_FREE(model->vertices_y);
    if( model->vertices_z )
        RSCACHE_FREE(model->vertices_z);
    if( model->vertex_bone_map )
        RSCACHE_FREE(model->vertex_bone_map);
    if( model->face_indices_a )
        RSCACHE_FREE(model->face_indices_a);
    if( model->face_indices_b )
        RSCACHE_FREE(model->face_indices_b);
    if( model->face_indices_c )
        RSCACHE_FREE(model->face_indices_c);
    if( model->face_colors )
        RSCACHE_FREE(model->face_colors);
    if( model->face_priorities )
        RSCACHE_FREE(model->face_priorities);
    if( model->face_alphas )
        RSCACHE_FREE(model->face_alphas);
    if( model->face_infos )
        RSCACHE_FREE(model->face_infos);
    if( model->textured_p_coordinate )
        RSCACHE_FREE(model->textured_p_coordinate);
    if( model->textured_m_coordinate )
        RSCACHE_FREE(model->textured_m_coordinate);
    if( model->textured_n_coordinate )
        RSCACHE_FREE(model->textured_n_coordinate);
    if( model->face_texture_coords )
        RSCACHE_FREE(model->face_texture_coords);
    if( model->texture_render_types )
        RSCACHE_FREE(model->texture_render_types);
    /* The complex-mapping arrays are allocated as a set, but freed individually
     * so a partially-successful allocation still releases what it got. */
    if( model->texture_scale_x )
        RSCACHE_FREE(model->texture_scale_x);
    if( model->texture_scale_y )
        RSCACHE_FREE(model->texture_scale_y);
    if( model->texture_scale_z )
        RSCACHE_FREE(model->texture_scale_z);
    if( model->texture_rotation )
        RSCACHE_FREE(model->texture_rotation);
    if( model->texture_direction )
        RSCACHE_FREE(model->texture_direction);
    if( model->texture_speed )
        RSCACHE_FREE(model->texture_speed);
    if( model->texture_trans_u )
        RSCACHE_FREE(model->texture_trans_u);
    if( model->texture_trans_v )
        RSCACHE_FREE(model->texture_trans_v);
    if( model->face_textures )
        RSCACHE_FREE(model->face_textures);

    if( model->face_z_offsets )
        RSCACHE_FREE(model->face_z_offsets);

    if( model->animaya_groups )
    {
        for( int i = 0; i < model->animaya_vertex_count; i++ )
            RSCACHE_FREE(model->animaya_groups[i]);
        RSCACHE_FREE(model->animaya_groups);
    }
    if( model->animaya_scales )
    {
        for( int i = 0; i < model->animaya_vertex_count; i++ )
            RSCACHE_FREE(model->animaya_scales[i]);
        RSCACHE_FREE(model->animaya_scales);
    }
    RSCACHE_FREE(model->animaya_group_counts);

    RSCACHE_FREE(model);
}
#include "mem/torirs_mem.h"
#include "mem/torimem_toridraw.h"
#include "toridraw_model_from_torirs.h"

#include "cache_provider.h"
#include "torirs_types.h"

#include "toridraw_model.h"
#include "toridraw_model_transform.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* toridraw_model.h's TORIDRAW_MODEL_COPY uses the GNU `typeof` keyword, which clang rejects
 * under strict -std=c11. Redefine it with the always-available `__typeof__` spelling. */
#undef TORIDRAW_MODEL_COPY
#define TORIDRAW_MODEL_COPY(model, field, src, count)                                              \
    ((model)->field = ((src) && (count) > 0)                                                       \
                          ? (__typeof__((model)->field))ToriDraw_BufCopy(                          \
                                (src), (size_t)(count), sizeof(*(model)->field))                   \
                          : NULL)

/* Texture ids wanted by models built since the host last drained them. One flag
 * per id, so repeats collapse and the drain is a fixed-size walk regardless of
 * how much geometry was built. Sized to TORIDRAW_TEXTURE_ID_CAPACITY: 643's SD
 * materials number past 255, so the old 256 silently dropped their wants and the
 * raster then skipped those faces forever. */
#define TORIDRAW_MODEL_TEXTURE_ID_MAX 2048
static unsigned char g_texture_wants[TORIDRAW_MODEL_TEXTURE_ID_MAX];

static void
note_texture_wants(const struct ToriRS_Model* src)
{
    if( !src->face_textures )
        return;
    for( int f = 0; f < src->face_count; f++ )
    {
        int const texture_id = (int)src->face_textures[f];
        if( texture_id < 0 || texture_id >= TORIDRAW_MODEL_TEXTURE_ID_MAX )
            continue;
        g_texture_wants[texture_id] = 1;
    }
}

void
ToriDraw_ModelNoteTextureWants(const struct ToriDraw_Model* model)
{
    assert(model);
    if( !model->face_textures )
        return;
    for( int f = 0; f < model->face_count; f++ )
    {
        int const texture_id = (int)model->face_textures[f];
        if( texture_id < 0 || texture_id >= TORIDRAW_MODEL_TEXTURE_ID_MAX )
            continue;
        g_texture_wants[texture_id] = 1;
    }
}

void
ToriDraw_ModelDropNonSdTextures(
    struct CacheProvider* provider,
    struct ToriDraw_Model* model)
{
    assert(model);
    if( !model->face_textures )
        return;
    assert(provider);
    for( int face = 0; face < model->face_count; face++ )
    {
        int const texture_id = (int)model->face_textures[face];
        if( texture_id < 0 )
            continue;
        if( !CacheProvider_TextureIsSd(provider, texture_id) )
            model->face_textures[face] = (faceint_t)-1;
        /* face_texture_coords stays: with the texture gone the raster never consults it,
         * which is also the reference's arrangement (textureCoords outlives the null). */
    }
}

int
ToriDraw_ModelTextureWantsTake(
    int* out_ids,
    int max_ids)
{
    int count = 0;
    if( max_ids <= 0 )
        return 0;
    assert(out_ids);
    for( int id = 0; id < TORIDRAW_MODEL_TEXTURE_ID_MAX && count < max_ids; id++ )
    {
        if( !g_texture_wants[id] )
            continue;
        g_texture_wants[id] = 0;
        out_ids[count++] = id;
    }
    return count;
}

static struct ToriDraw_Bones*
bones_from_torirs(const struct ToriRS_Bones* src)
{
    assert(src);

    struct ToriDraw_Bones* bones = TORIDRAW_CALLOC(1, sizeof(struct ToriDraw_Bones));
    assert(bones);

    bones->bones_count = src->bones_count;
    if( src->bones_count <= 0 )
        return bones;

    bones->bones = TORIDRAW_CALLOC((size_t)src->bones_count, sizeof(boneint_t*));
    bones->bones_sizes = TORIDRAW_CALLOC((size_t)src->bones_count, sizeof(boneint_t));
    assert(bones->bones);
    assert(bones->bones_sizes);

    for( int i = 0; i < src->bones_count; i++ )
    {
        bones->bones_sizes[i] = (boneint_t)src->bones_sizes[i];
        if( src->bones_sizes[i] <= 0 )
            continue;
        bones->bones[i] = TORIDRAW_MALLOC((size_t)src->bones_sizes[i] * sizeof(boneint_t));
        assert(bones->bones[i]);
        for( int j = 0; j < src->bones_sizes[i]; j++ )
            bones->bones[i][j] = (boneint_t)src->bones[i][j];
    }
    return bones;
}

static struct ToriDraw_Model*
toridraw_model_from_torirs(
    const struct ToriRS_Model* src,
    int note_wants);

struct ToriDraw_Model*
ToriDraw_ModelFromToriRS(const struct ToriRS_Model* src)
{
    return toridraw_model_from_torirs(src, 1);
}

struct ToriDraw_Model*
ToriDraw_ModelFromToriRSQuiet(const struct ToriRS_Model* src)
{
    return toridraw_model_from_torirs(src, 0);
}

static struct ToriDraw_Model*
toridraw_model_from_torirs(
    const struct ToriRS_Model* src,
    int note_wants)
{
    assert(src);

    /* Renderer flags start clear, and are NOT inherited from src->flags.
     *
     * The two `flags` bytes are separate namespaces that happen to share a
     * field name. ToriRS_Model::flags is decode bookkeeping (TORIRS_MODEL_FLAG_*:
     * "decoded" and "has textures", set on every model the cache produces);
     * ToriDraw_Model::flags is render policy, and its bit 0 is
     * TORIDRAW_MODEL_FLAG_ZBUFFER. Forwarding the byte therefore opted EVERY
     * cache model into the depth-tested kernels the moment the app scene grew a
     * z-buffer -- and that flag also drops the model's face priorities
     * (toridraw_render.u.c), so stock geometry authored for the painter's sort
     * lost its priority layering. Depth-testing is opt-in per model, by the
     * caller that knows the model was authored for it (app_npc_wants_zbuffer). */
    struct ToriDraw_Model* dst = ToriDraw_ModelNew(src->vertex_count, src->face_count, 0);
    if( !dst )
        return NULL;

    if( note_wants )
        note_texture_wants(src);

    dst->textured_face_count = src->textured_face_count;

    TORIDRAW_MODEL_COPY(dst, vertices_x, src->vertices_x, src->vertex_count);
    TORIDRAW_MODEL_COPY(dst, vertices_y, src->vertices_y, src->vertex_count);
    TORIDRAW_MODEL_COPY(dst, vertices_z, src->vertices_z, src->vertex_count);
    TORIDRAW_MODEL_COPY(dst, face_indices_a, src->face_indices_a, src->face_count);
    TORIDRAW_MODEL_COPY(dst, face_indices_b, src->face_indices_b, src->face_count);
    TORIDRAW_MODEL_COPY(dst, face_indices_c, src->face_indices_c, src->face_count);
    TORIDRAW_MODEL_COPY(dst, face_colors_a, src->face_colors_a, src->face_count);
    TORIDRAW_MODEL_COPY(dst, face_colors_b, src->face_colors_b, src->face_count);
    TORIDRAW_MODEL_COPY(dst, face_colors_c, src->face_colors_c, src->face_count);
    TORIDRAW_MODEL_COPY(dst, face_colors, src->face_colors, src->face_count);
    TORIDRAW_MODEL_COPY(dst, face_alphas, src->face_alphas, src->face_count);
    TORIDRAW_MODEL_COPY(dst, face_z_offsets, src->face_z_offsets, src->face_count);
    if( src->face_infos && src->face_count > 0 )
        dst->face_infos = ToriDraw_FaceInfosPack(src->face_infos, src->face_count);
    TORIDRAW_MODEL_COPY(dst, face_textures, src->face_textures, src->face_count);
    TORIDRAW_MODEL_COPY(
        dst, textured_p_coordinate, src->textured_p_coordinate, src->textured_face_count);
    TORIDRAW_MODEL_COPY(
        dst, textured_m_coordinate, src->textured_m_coordinate, src->textured_face_count);
    TORIDRAW_MODEL_COPY(
        dst, textured_n_coordinate, src->textured_n_coordinate, src->textured_face_count);
    TORIDRAW_MODEL_COPY(
        dst, texture_render_types, src->texture_render_types, src->textured_face_count);
    TORIDRAW_MODEL_COPY(dst, face_texture_coords, src->face_texture_coords, src->face_count);

    if( src->face_priorities && src->face_count > 0 )
    {
        size_t nbytes = (size_t)((src->face_count + 1) / 2);
        dst->face_priorities = ToriDraw_BufCopy(src->face_priorities, nbytes, 1);
        if( !dst->face_priorities )
            goto fail;
    }

    dst->model_priority = src->model_priority;

    /* Most models are unrigged; whether there are bones is decided here. */
    if( src->vertex_bones )
        ToriDraw_ModelColdWrite(dst)->vertex_bones = bones_from_torirs(src->vertex_bones);
    if( src->face_bones )
        ToriDraw_ModelColdWrite(dst)->face_bones = bones_from_torirs(src->face_bones);

    if( src->animaya_skin && src->animaya_skin->vertex_count > 0 )
    {
        const struct ToriRS_AnimayaSkin* skin = src->animaya_skin;
        int vc = skin->vertex_count;
        struct ToriDraw_ModelCold* cold = ToriDraw_ModelColdWrite(dst);

        cold->animaya_vertex_count = vc;
        cold->animaya_group_counts = TORIDRAW_MALLOC((size_t)vc);
        cold->animaya_groups = TORIDRAW_CALLOC((size_t)vc, sizeof(uint8_t*));
        cold->animaya_scales = TORIDRAW_CALLOC((size_t)vc, sizeof(uint8_t*));
        assert(cold->animaya_group_counts);
        assert(cold->animaya_groups);
        assert(cold->animaya_scales);

        memcpy(cold->animaya_group_counts, skin->group_counts, (size_t)vc);
        for( int i = 0; i < vc; i++ )
        {
            int cnt = (int)cold->animaya_group_counts[i];
            if( cnt <= 0 )
                continue;

            cold->animaya_groups[i] = TORIDRAW_MALLOC((size_t)cnt);
            cold->animaya_scales[i] = TORIDRAW_MALLOC((size_t)cnt);
            assert(cold->animaya_groups[i]);
            assert(cold->animaya_scales[i]);

            if( skin->groups && skin->groups[i] )
                memcpy(cold->animaya_groups[i], skin->groups[i], (size_t)cnt);
            if( skin->scales && skin->scales[i] )
                memcpy(cold->animaya_scales[i], skin->scales[i], (size_t)cnt);
        }
    }

    if( src->bounds_cylinder )
    {
        /* Same bytes the ToriDraw_BufCopy used to take: the two cylinder
         * structs are layout-identical, and the size is ToriDraw's. */
        memcpy(&dst->bounds_cylinder, src->bounds_cylinder, sizeof(struct ToriDraw_BoundsCylinder));
        dst->has_bounds_cylinder = true;
    }
    else if( dst->vertex_count > 0 && dst->vertices_x && dst->vertices_y && dst->vertices_z )
        ToriDraw_ModelSetBoundsCylinder(dst);

    ToriDraw_ModelAssertPnmTextureInvariant(dst);
    return dst;

fail:
    ToriDraw_ModelFree(dst);
    return NULL;
}

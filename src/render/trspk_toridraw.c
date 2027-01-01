#include "render/trspk_toridraw.h"

#include "core/trspk_color_simd.h"
#include "core/trspk_uv_pnm.h"
#include "core/trspk_vbo.h"
#include "toridraw.h"
#include "toridraw_alloc.h"
#include "toridraw_brightness.h"
#include "toridraw_hsl16.h"
#include "toridraw_math.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stddef.h>

bool
trspk_toridraw_texture_is_animated(
    struct ToriDraw_Scene* ctx,
    int tex_id)
{
    if( tex_id < 0 )
        return false;
    assert(ctx);

    struct ToriDraw_TextureState* tex = ToriDraw_SceneTexState(ctx);
    struct ToriDraw_Texture* tex_obj =
        tex ? ToriDraw_TextureMapGet(&tex->texture_map, tex_id) : NULL;
    return tex_obj && tex_obj->animation_direction != TORIDRAW_TEXANIM_DIRECTION_NONE;
}

static inline uint32_t trspk_hsl_to_gles2(hsl16_t hsl,uint32_t alpha)
{
    uint32_t rgb=(uint32_t)ToriDraw_Hsl16ToDefaultRgb(hsl);
    return alpha | ((rgb&0xffu)<<16) | (rgb&0xff00u) | ((rgb>>16)&0xffu);
}
static inline uint32_t trspk_hsl_to_gles2_rev(hsl16_t hsl, uint32_t alpha)
{
#if defined(__GNUC__) || defined(__clang__)
    return alpha | (__builtin_bswap32((uint32_t)ToriDraw_Hsl16ToDefaultRgb(hsl)) >> 8);
#else
    return trspk_hsl_to_gles2(hsl, alpha);
#endif
}
#define TRSPK_GLES2_VERTEX struct TRSPK_VertexGLES2Os1
#define TRSPK_GLES2_METADATA(v) do { (v)->tile_col=(v)->tile_row=0; (v)->anim_u=(v)->anim_v=128; } while(0)
#define TRSPK_GLES2_STORE(v,xyz,c) do { (v)->position[0]=(xyz)[0];(v)->position[1]=(xyz)[1];(v)->position[2]=(xyz)[2]; \
    (v)->rgba=(c);(v)->texcoord[0]=(v)->texcoord[1]=0.5f;TRSPK_GLES2_METADATA(v); } while(0)
#define TRSPK_GLES2_ENCODER trspk_toridraw_gles2_untextured
#define TRSPK_GLES2_COLOR trspk_hsl_to_gles2
#include "trspk_toridraw_gles2_encode.u.h"
#undef TRSPK_GLES2_COLOR
#undef TRSPK_GLES2_ENCODER

#undef TRSPK_GLES2_METADATA
static inline void trspk_gles2_store_metadata(struct TRSPK_VertexGLES2Os1* out)
{
    _Static_assert(offsetof(struct TRSPK_VertexGLES2Os1,anim_v)==offsetof(struct TRSPK_VertexGLES2Os1,tile_col)+3,
        "GLES2 tile/animation bytes must be contiguous");
    static const uint8_t metadata[4]={0,0,128,128};
    memcpy(&out->tile_col,metadata,sizeof(metadata));
}
#define TRSPK_GLES2_METADATA(v) trspk_gles2_store_metadata(v)
#define TRSPK_GLES2_ENCODER trspk_toridraw_gles2_untextured_words
#define TRSPK_GLES2_COLOR trspk_hsl_to_gles2_rev
#include "trspk_toridraw_gles2_encode.u.h"
#undef TRSPK_GLES2_COLOR
#undef TRSPK_GLES2_ENCODER
#undef TRSPK_GLES2_METADATA
#undef TRSPK_GLES2_STORE
#undef TRSPK_GLES2_VERTEX

/* The 16-byte WebGL1 / GLES2 vertex: an untextured corner is its integer
 * position, tile 0 and the white tile's centre (s3.11 1024). */
#define TRSPK_GLES2_VERTEX struct TRSPK_VertexGLES2V16
#define TRSPK_GLES2_STORE(v,xyz,c) do { (v)->position[0]=trspk_gles2_v16_coord((xyz)[0]); \
    (v)->position[1]=trspk_gles2_v16_coord((xyz)[1]);(v)->position[2]=trspk_gles2_v16_coord((xyz)[2]); \
    (v)->tile=0;(v)->rgba=(c);(v)->texcoord[0]=(v)->texcoord[1]=1024; } while(0)
#define TRSPK_GLES2_ENCODER trspk_toridraw_gles2v16_untextured
#define TRSPK_GLES2_COLOR trspk_hsl_to_gles2
#include "trspk_toridraw_gles2_encode.u.h"
#undef TRSPK_GLES2_COLOR
#undef TRSPK_GLES2_ENCODER
#define TRSPK_GLES2_ENCODER trspk_toridraw_gles2v16_untextured_words
#define TRSPK_GLES2_COLOR trspk_hsl_to_gles2_rev
#include "trspk_toridraw_gles2_encode.u.h"
#undef TRSPK_GLES2_COLOR
#undef TRSPK_GLES2_ENCODER
#undef TRSPK_GLES2_STORE
#undef TRSPK_GLES2_VERTEX

void
trspk_toridraw_hsl16_to_rgba(
    uint16_t hsl16,
    uint8_t alpha,
    float rgba[4])
{
    const uint32_t rgb = (uint32_t)ToriDraw_Hsl16ToDefaultRgb(hsl16);
    trspk_color_unpack_rgb_alpha(rgb, alpha, rgba);
}

float
trspk_pack_gpu_uv_mode(
    int animation_direction,
    int animation_speed)
{
    if( animation_direction == 0 || animation_speed == 0 )
        return 0.0f;

    int enc;
    if( animation_direction == 2 || animation_direction == 4 )
        enc = animation_speed * 2 + 1;
    else
        enc = animation_speed * 2 + 257;

    return (float)(2 * enc);
}

float
trspk_encode_vertex_tex_id(
    int atlas_slot,
    bool cutout,
    int slot_capacity)
{
    if( atlas_slot < 0 )
        return -1.0f;
    if( cutout )
        return (float)(atlas_slot + slot_capacity);
    return (float)atlas_slot;
}

void
trspk_toridraw_uv_pnm_face(
    struct UVFaceCoords* uv_pnm_out,
    struct ToriDraw_Model* model,
    uint32_t face_index)
{
    const uint32_t face_a = (uint32_t)model->face_indices_a[face_index];
    const uint32_t face_b = (uint32_t)model->face_indices_b[face_index];
    const uint32_t face_c = (uint32_t)model->face_indices_c[face_index];

    uint32_t p_vertex = face_a;
    uint32_t m_vertex = face_b;
    uint32_t n_vertex = face_c;

    if( model->face_texture_coords && model->face_texture_coords[face_index] != -1 )
    {
        assert(model->textured_p_coordinate != NULL);
        assert(model->textured_m_coordinate != NULL);
        assert(model->textured_n_coordinate != NULL);

        const uint32_t texture_face = (uint32_t)model->face_texture_coords[face_index];
        p_vertex = (uint32_t)model->textured_p_coordinate[texture_face];
        m_vertex = (uint32_t)model->textured_m_coordinate[texture_face];
        n_vertex = (uint32_t)model->textured_n_coordinate[texture_face];
    }

    uv_pnm_compute(
        uv_pnm_out,
        (float)model->vertices_x[p_vertex],
        (float)model->vertices_y[p_vertex],
        (float)model->vertices_z[p_vertex],
        (float)model->vertices_x[m_vertex],
        (float)model->vertices_y[m_vertex],
        (float)model->vertices_z[m_vertex],
        (float)model->vertices_x[n_vertex],
        (float)model->vertices_y[n_vertex],
        (float)model->vertices_z[n_vertex],
        (float)model->vertices_x[face_a],
        (float)model->vertices_y[face_a],
        (float)model->vertices_z[face_a],
        (float)model->vertices_x[face_b],
        (float)model->vertices_y[face_b],
        (float)model->vertices_z[face_b],
        (float)model->vertices_x[face_c],
        (float)model->vertices_y[face_c],
        (float)model->vertices_z[face_c]);
}

void
trspk_toridraw_face_projector(
    const struct ToriDraw_Model* model,
    uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement,
    float out_p[3],
    float out_u[3],
    float out_v[3])
{
    uint32_t p_vertex;
    uint32_t m_vertex;
    uint32_t n_vertex;
    float m[3];
    float n[3];

    assert(model);
    assert(placement);
    assert(out_p);
    assert(out_u);
    assert(out_v);
    assert(model->face_textures);
    assert(model->face_textures[face_index] >= 0);
    p_vertex = (uint32_t)model->face_indices_a[face_index];
    m_vertex = (uint32_t)model->face_indices_b[face_index];
    n_vertex = (uint32_t)model->face_indices_c[face_index];
    if( model->face_texture_coords && model->face_texture_coords[face_index] != -1 )
    {
        const uint32_t texture_face = (uint32_t)model->face_texture_coords[face_index];
        assert(model->textured_p_coordinate);
        assert(model->textured_m_coordinate);
        assert(model->textured_n_coordinate);
        p_vertex = (uint32_t)model->textured_p_coordinate[texture_face];
        m_vertex = (uint32_t)model->textured_m_coordinate[texture_face];
        n_vertex = (uint32_t)model->textured_n_coordinate[texture_face];
    }
    trspk_toridraw_world_vertex(placement, model->vertices_x[p_vertex], model->vertices_y[p_vertex],
        model->vertices_z[p_vertex], &out_p[0], &out_p[1], &out_p[2]);
    trspk_toridraw_world_vertex(placement, model->vertices_x[m_vertex], model->vertices_y[m_vertex],
        model->vertices_z[m_vertex], &m[0], &m[1], &m[2]);
    trspk_toridraw_world_vertex(placement, model->vertices_x[n_vertex], model->vertices_y[n_vertex],
        model->vertices_z[n_vertex], &n[0], &n[1], &n[2]);
    for( int i = 0; i < 3; i++ )
    {
        out_u[i] = m[i] - out_p[i];
        out_v[i] = n[i] - out_p[i];
    }
}

/* The three vertices of a face's texture mapping: P, M, N. */
static void
trspk_toridraw_face_pmn(
    const struct ToriDraw_Model* model,
    uint32_t face_index,
    uint32_t* out_p,
    uint32_t* out_m,
    uint32_t* out_n)
{
    uint32_t const texture_face = (uint32_t)model->face_texture_coords[face_index];
    assert(model->textured_p_coordinate);
    assert(model->textured_m_coordinate);
    assert(model->textured_n_coordinate);
    *out_p = (uint32_t)model->textured_p_coordinate[texture_face];
    *out_m = (uint32_t)model->textured_m_coordinate[texture_face];
    *out_n = (uint32_t)model->textured_n_coordinate[texture_face];
}

/* One compare per vertex: the mapping is the face's own three corners (in any
 * order), so its plane is the face's. */
static bool
trspk_toridraw_mapping_is_own(
    const struct ToriDraw_Model* model,
    uint32_t face_index,
    uint32_t p,
    uint32_t m,
    uint32_t n)
{
    uint32_t const a = (uint32_t)model->face_indices_a[face_index];
    uint32_t const b = (uint32_t)model->face_indices_b[face_index];
    uint32_t const c = (uint32_t)model->face_indices_c[face_index];
    return (p == a || p == b || p == c) && (m == a || m == b || m == c) && (n == a || n == b || n == c) &&
           p != m && m != n && p != n;
}

/* The exact plane test on integer points. */
static bool
trspk_toridraw_off_plane(
    const int64_t pt[3],
    const int64_t mt[3],
    const int64_t nt[3],
    const int64_t corners[3][3])
{
    int64_t const u[3] = { mt[0] - pt[0], mt[1] - pt[1], mt[2] - pt[2] };
    int64_t const v[3] = { nt[0] - pt[0], nt[1] - pt[1], nt[2] - pt[2] };
    int64_t const normal[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
    /* A degenerate mapping: the shader's own test, U != 0, decides what the
     * client's lookup gives (texel 0,0 along every ray) against the baked
     * texcoord (U = 0, which takes it). */
    if( normal[0] == 0 && normal[1] == 0 && normal[2] == 0 )
        return u[0] != 0 || u[1] != 0 || u[2] != 0;
    for( int i = 0; i < 3; i++ )
    {
        int64_t const d = (corners[i][0] - pt[0]) * normal[0] + (corners[i][1] - pt[1]) * normal[1] +
                          (corners[i][2] - pt[2]) * normal[2];
        if( d != 0 )
            return true;
    }
    return false;
}

/* The test in the model's own frame. */
static bool
trspk_toridraw_face_off_plane_model(
    const struct ToriDraw_Model* model,
    uint32_t face_index,
    uint32_t p,
    uint32_t m,
    uint32_t n)
{
    uint32_t const idx[3] = { (uint32_t)model->face_indices_a[face_index],
        (uint32_t)model->face_indices_b[face_index], (uint32_t)model->face_indices_c[face_index] };
    int64_t const pt[3] = { model->vertices_x[p], model->vertices_y[p], model->vertices_z[p] };
    int64_t const mt[3] = { model->vertices_x[m], model->vertices_y[m], model->vertices_z[m] };
    int64_t const nt[3] = { model->vertices_x[n], model->vertices_y[n], model->vertices_z[n] };
    int64_t corners[3][3];
    for( int i = 0; i < 3; i++ )
    {
        corners[i][0] = model->vertices_x[idx[i]];
        corners[i][1] = model->vertices_y[idx[i]];
        corners[i][2] = model->vertices_z[idx[i]];
    }
    return trspk_toridraw_off_plane(pt, mt, nt, corners);
}

/* The test on the PLACED corners: what the bake writes, exactly. */
static bool
trspk_toridraw_face_off_plane_placed(
    const struct ToriDraw_Model* model,
    uint32_t face_index,
    uint32_t p,
    uint32_t m,
    uint32_t n,
    const struct TRSPK_WorldPlacement* placement)
{
    uint32_t const mapping[3] = { p, m, n };
    uint32_t const idx[3] = { (uint32_t)model->face_indices_a[face_index],
        (uint32_t)model->face_indices_b[face_index], (uint32_t)model->face_indices_c[face_index] };
    int64_t pmn[3][3];
    int64_t corners[3][3];
    for( int i = 0; i < 3; i++ )
    {
        float x;
        float y;
        float z;
        trspk_toridraw_world_vertex(placement, model->vertices_x[mapping[i]], model->vertices_y[mapping[i]],
            model->vertices_z[mapping[i]], &x, &y, &z);
        pmn[i][0] = (int64_t)x;
        pmn[i][1] = (int64_t)y;
        pmn[i][2] = (int64_t)z;
        trspk_toridraw_world_vertex(
            placement, model->vertices_x[idx[i]], model->vertices_y[idx[i]], model->vertices_z[idx[i]], &x, &y, &z);
        corners[i][0] = (int64_t)x;
        corners[i][1] = (int64_t)y;
        corners[i][2] = (int64_t)z;
    }
    return trspk_toridraw_off_plane(pmn[0], pmn[1], pmn[2], (const int64_t(*)[3])corners);
}

bool
trspk_toridraw_placement_exact(const struct TRSPK_WorldPlacement* placement)
{
    assert(placement);
    if( placement->has_pitch )
        return false;
    if( !placement->has_yaw )
        return true;
    return (placement->cos_yaw == 0 || placement->cos_yaw == 65536 || placement->cos_yaw == -65536) &&
           (placement->sin_yaw == 0 || placement->sin_yaw == 65536 || placement->sin_yaw == -65536);
}

/* A shared model's per-face answers, made the first time it is asked. */
static const uint8_t*
trspk_toridraw_shared_projector_faces(struct ToriDraw_SharedModel* shared)
{
    const struct ToriDraw_Model* model = &shared->base;
    uint8_t* faces;
    assert(shared);
    if( shared->projector_faces )
        return shared->projector_faces;
    faces = (uint8_t*)TORIDRAW_CALLOC((size_t)model->face_count, 1u);
    assert(faces);
    for( uint32_t face = 0u; face < (uint32_t)model->face_count; face++ )
    {
        uint32_t p;
        uint32_t m;
        uint32_t n;
        if( !model->face_textures || model->face_textures[face] < 0 || !model->face_texture_coords ||
            model->face_texture_coords[face] == -1 )
            continue;
        trspk_toridraw_face_pmn(model, face, &p, &m, &n);
        if( trspk_toridraw_mapping_is_own(model, face, p, m, n) )
            continue;
        faces[face] = trspk_toridraw_face_off_plane_model(model, face, p, m, n) ? 1u : 0u;
    }
    shared->projector_faces = faces;
    return faces;
}

bool
trspk_toridraw_face_needs_projector(
    struct ToriDraw_ModelHandle model_handle,
    uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement)
{
    const struct ToriDraw_Model* model;
    uint32_t p;
    uint32_t m;
    uint32_t n;
    assert(placement);
    /* A tile: its texture is mapped from its own corners. */
    if( !ToriDraw_ModelKindIsFull(model_handle.kind) )
        return false;
    model = ToriDraw_ModelRead(model_handle);
    assert(model);
    assert(face_index < (uint32_t)model->face_count);
    if( !model->face_textures || model->face_textures[face_index] < 0 )
        return false;
    if( !model->face_texture_coords || model->face_texture_coords[face_index] == -1 )
        return false;
    if( model_handle.kind == TORIDRAWMK_MODEL_SHARED && trspk_toridraw_placement_exact(placement) )
        return trspk_toridraw_shared_projector_faces(model_handle.u.shared)[face_index] != 0u;
    trspk_toridraw_face_pmn(model, face_index, &p, &m, &n);
    if( trspk_toridraw_mapping_is_own(model, face_index, p, m, n) )
        return false;
    return trspk_toridraw_face_off_plane_placed(model, face_index, p, m, n, placement);
}

const float*
trspk_toridraw_os241_face_projector(
    struct ToriDraw_ModelHandle model_handle,
    uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement,
    const struct TRSPK_ToriDrawBakeFaceVerts* verts,
    float projector[9])
{
    assert(placement);
    assert(verts);
    assert(projector);
    if( verts->tex_id < 0 )
        return NULL;
    if( ToriDraw_ModelKindIsFull(model_handle.kind) )
    {
        trspk_toridraw_face_projector(
            ToriDraw_ModelRead(model_handle), face_index, placement, projector, projector + 3, projector + 6);
        return projector;
    }
    projector[0] = verts->wx_a;
    projector[1] = verts->wy_a;
    projector[2] = verts->wz_a;
    projector[3] = verts->wx_b - verts->wx_a;
    projector[4] = verts->wy_b - verts->wy_a;
    projector[5] = verts->wz_b - verts->wz_a;
    projector[6] = verts->wx_c - verts->wx_a;
    projector[7] = verts->wy_c - verts->wy_a;
    projector[8] = verts->wz_c - verts->wz_a;
    return projector;
}

const struct TRSPK_WorldPlacement trspk_world_placement_identity = { 0, 0, 0, 0, 0, 0, 0, false, false };

void
trspk_toridraw_placement_init(
    struct TRSPK_WorldPlacement* out,
    const struct ToriDraw_Position* world_position)
{
    assert(out);

    assert(world_position);

    {
        const int pitch = ToriDraw_NormalizeAngle(world_position->pitch);
        const int yaw = ToriDraw_NormalizeAngle(world_position->yaw);

        out->has_pitch = pitch != 0;
        out->cos_pitch = out->has_pitch ? ToriDraw_Cos(pitch) : 0;
        out->sin_pitch = out->has_pitch ? ToriDraw_Sin(pitch) : 0;
        out->has_yaw = yaw != 0;
        out->cos_yaw = out->has_yaw ? ToriDraw_Cos(yaw) : 0;
        out->sin_yaw = out->has_yaw ? ToriDraw_Sin(yaw) : 0;
        out->offset_x = world_position->x;
        out->offset_y = world_position->y;
        out->offset_z = world_position->z;
    }
}

void
trspk_toridraw_world_vertex(
    const struct TRSPK_WorldPlacement* placement,
    int vx,
    int vy,
    int vz,
    float* out_x,
    float* out_y,
    float* out_z)
{
    assert(placement);

    int x_rotated = vx;
    int y_rotated = vy;
    int z_rotated = vz;

    if( placement->has_pitch )
    {
        const int cp = placement->cos_pitch;
        const int sp = placement->sin_pitch;
        y_rotated = (vy * cp - vz * sp) >> 16;
        z_rotated = (vy * sp + vz * cp) >> 16;
    }

    if( placement->has_yaw )
    {
        const int cy = placement->cos_yaw;
        const int sy = placement->sin_yaw;
        const int x_yaw = (x_rotated * cy + z_rotated * sy) >> 16;
        z_rotated = (z_rotated * cy - x_rotated * sy) >> 16;
        x_rotated = x_yaw;
    }

    *out_x = (float)(x_rotated + placement->offset_x);
    *out_y = (float)(y_rotated + placement->offset_y);
    *out_z = (float)(z_rotated + placement->offset_z);
}

/* hsl16 -> the packed 0xAARRGGBB a D3D9 vertex stores.
 *
 * ToriDraw_Hsl16ToDefaultRgb already hands back 0x00RRGGBB, so this is a shift and
 * an or. The float form below reaches the same 32 bits by way of four
 * divisions by 255 and four multiplications back up again, every one of
 * which the D3D9 vertex writer then discards. */
static inline uint32_t
trspk_toridraw_hsl16_to_argb(
    hsl16_t hsl16,
    uint8_t alpha)
{
    return ((uint32_t)alpha << 24) |
        ((uint32_t)ToriDraw_Hsl16ToDefaultRgb(hsl16) & 0x00FFFFFFu);
}

static void
trspk_toridraw_face_colors(
    hsl16_t color_a_hsl16,
    hsl16_t color_b_hsl16,
    hsl16_t color_c_hsl16,
    uint8_t alpha,
    enum TRSPK_BakeColorForm color_form,
    struct TRSPK_ToriDrawBakeFaceVerts* out)
{
    /* HIDDEN and FLAT both collapse the face onto corner A's shade; HIDDEN
     * additionally forces it transparent. Resolving that here leaves one
     * conversion site per colour form instead of one per branch. */
    bool flat = true;
    if( color_c_hsl16 == TORIDRAWHSL16_HIDDEN )
        alpha = 0u;
    else if( color_c_hsl16 != TORIDRAWHSL16_FLAT )
        flat = false;

    if( color_form == TRSPK_BAKE_COLOR_ARGB )
    {
        out->argb_a = trspk_toridraw_hsl16_to_argb(color_a_hsl16, alpha);
        if( flat )
        {
            out->argb_b = out->argb_a;
            out->argb_c = out->argb_a;
        }
        else
        {
            out->argb_b = trspk_toridraw_hsl16_to_argb(color_b_hsl16, alpha);
            out->argb_c = trspk_toridraw_hsl16_to_argb(color_c_hsl16, alpha);
        }
        return;
    }

    trspk_toridraw_hsl16_to_rgba(color_a_hsl16, alpha, out->color_a);
    if( flat )
    {
        memcpy(out->color_b, out->color_a, sizeof(out->color_b));
        memcpy(out->color_c, out->color_a, sizeof(out->color_c));
        return;
    }
    trspk_toridraw_hsl16_to_rgba(color_b_hsl16, alpha, out->color_b);
    trspk_toridraw_hsl16_to_rgba(color_c_hsl16, alpha, out->color_c);
}

static void
trspk_toridraw_bake_face_impl(
    struct ToriDraw_Model* model,
    uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement,
    struct ToriDraw_Scene* ctx,
    bool invert_face_alpha,
    enum TRSPK_BakeColorForm color_form,
    struct TRSPK_ToriDrawBakeFaceVerts* out,
    const float* world_xyz)
{
    const uint32_t face_a = (uint32_t)model->face_indices_a[face_index];
    const uint32_t face_b = (uint32_t)model->face_indices_b[face_index];
    const uint32_t face_c = (uint32_t)model->face_indices_c[face_index];

    /* Reference SceneBuffer.getModelFaces: face alpha applies only to
     * untextured faces; textured faces are always opaque at the face level. */
    int const tex_id = model->face_textures ? (int)model->face_textures[face_index] : -1;
    uint8_t alpha;
    if( tex_id != -1 )
        alpha = 0xFFu;
    else if( model->face_alphas )
        alpha = invert_face_alpha ? (uint8_t)(0xFFu - model->face_alphas[face_index])
                                  : model->face_alphas[face_index];
    else
        alpha = 0xFFu;

    /* Cull fully / near-fully transparent untextured faces (alpha === 0 || 1). */
    if( tex_id == -1 && alpha <= 1u )
        alpha = 0u;

    trspk_toridraw_face_colors(
        model->face_colors_a[face_index],
        model->face_colors_b[face_index],
        model->face_colors_c[face_index],
        alpha,
        color_form,
        out);

    out->tex_id = tex_id;
    struct ToriDraw_Texture* tex = NULL;
    out->uv_mode = 0.0f;
    out->is_animated = false;
    out->tex_cutout = false;
    out->tex_id_encoded = -1.0f;
    if( out->tex_id >= 0 && ctx )
    {
        tex = ToriDraw_TextureMapGet(&ToriDraw_SceneTexState(ctx)->texture_map, out->tex_id);
        if( tex )
        {
            out->uv_mode = trspk_pack_gpu_uv_mode(tex->animation_direction, tex->animation_speed);
            out->is_animated =
                tex->animation_direction != TORIDRAW_TEXANIM_DIRECTION_NONE;
            out->tex_cutout = !tex->opaque;
        }
    }

    /* UVs only mean something to a textured face. Every consumer -- both
     * D3D9 paths and the GL fragment shader -- returns the vertex colour
     * without sampling when there is no texture, so for an untextured face
     * the two reciprocals and ~50 multiply-adds below were computed and then
     * thrown away, and untextured faces are the majority of a scene's faces.
     * Zeroed rather than left undefined, so the bake stays deterministic. */
    if( tex_id >= 0 )
        trspk_toridraw_uv_pnm_face(&out->uv, model, face_index);
    else
        memset(&out->uv, 0, sizeof(out->uv));

    if( world_xyz )
    {
        out->wx_a=world_xyz[face_a*3];out->wy_a=world_xyz[face_a*3+1];out->wz_a=world_xyz[face_a*3+2];
        out->wx_b=world_xyz[face_b*3];out->wy_b=world_xyz[face_b*3+1];out->wz_b=world_xyz[face_b*3+2];
        out->wx_c=world_xyz[face_c*3];out->wy_c=world_xyz[face_c*3+1];out->wz_c=world_xyz[face_c*3+2];
        return;
    }
    trspk_toridraw_world_vertex(
        placement,
        model->vertices_x[face_a],
        model->vertices_y[face_a],
        model->vertices_z[face_a],
        &out->wx_a,
        &out->wy_a,
        &out->wz_a);
    trspk_toridraw_world_vertex(
        placement,
        model->vertices_x[face_b],
        model->vertices_y[face_b],
        model->vertices_z[face_b],
        &out->wx_b,
        &out->wy_b,
        &out->wz_b);
    trspk_toridraw_world_vertex(
        placement,
        model->vertices_x[face_c],
        model->vertices_y[face_c],
        model->vertices_z[face_c],
        &out->wx_c,
        &out->wy_c,
        &out->wz_c);
}

void trspk_toridraw_bake_face(struct ToriDraw_Model* model,uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement,struct ToriDraw_Scene* ctx,
    bool invert_face_alpha,enum TRSPK_BakeColorForm color_form,struct TRSPK_ToriDrawBakeFaceVerts* out)
{
    trspk_toridraw_bake_face_impl(model,face_index,placement,ctx,invert_face_alpha,color_form,out,NULL);
}
void trspk_toridraw_bake_face_cached(struct ToriDraw_Model* model,uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement,struct ToriDraw_Scene* ctx,
    bool invert_face_alpha,enum TRSPK_BakeColorForm color_form,const float* world_xyz,
    struct TRSPK_ToriDrawBakeFaceVerts* out)
{
    trspk_toridraw_bake_face_impl(model,face_index,placement,ctx,invert_face_alpha,color_form,out,world_xyz);
}
void trspk_toridraw_world_vertices(const struct ToriDraw_Model* model,
    const struct TRSPK_WorldPlacement* placement,float* xyz)
{
    for(int i=0;i<model->vertex_count;i++)
        trspk_toridraw_world_vertex(placement,model->vertices_x[i],model->vertices_y[i],model->vertices_z[i],
            xyz+i*3,xyz+i*3+1,xyz+i*3+2);
}

static void
trspk_toridraw_bake_face_ground(
    struct ToriDraw_ModelGround* ground,
    uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement,
    struct ToriDraw_Scene* ctx,
    enum TRSPK_BakeColorForm color_form,
    struct TRSPK_ToriDrawBakeFaceVerts* out)
{
    const uint32_t face_a = (uint32_t)ground->face_indices_a[face_index];
    const uint32_t face_b = (uint32_t)ground->face_indices_b[face_index];
    const uint32_t face_c = (uint32_t)ground->face_indices_c[face_index];

    trspk_toridraw_face_colors(
        ground->face_colors_a[face_index],
        ground->face_colors_b[face_index],
        ground->face_colors_c[face_index],
        0xFFu,
        color_form,
        out);

    out->tex_id = ground->face_textures ? (int)ground->face_textures[face_index] : -1;
    struct ToriDraw_Texture* tex = NULL;
    out->uv_mode = 0.0f;
    out->is_animated = false;
    out->tex_cutout = false;
    out->tex_id_encoded = -1.0f;
    if( out->tex_id >= 0 && ctx )
    {
        tex = ToriDraw_TextureMapGet(&ToriDraw_SceneTexState(ctx)->texture_map, out->tex_id);
        if( tex )
        {
            out->uv_mode = trspk_pack_gpu_uv_mode(tex->animation_direction, tex->animation_speed);
            out->is_animated =
                tex->animation_direction != TORIDRAW_TEXANIM_DIRECTION_NONE;
            out->tex_cutout = !tex->opaque;
        }
    }

    /* Ground has no textured_p/m/n -- UV from face vertices, and only for a
     * textured face; see the model bake above for why. */
    if( out->tex_id < 0 )
        memset(&out->uv, 0, sizeof(out->uv));
    else
        uv_pnm_compute(
            &out->uv,
            (float)ground->vertices_x[face_a],
            (float)ground->vertices_y[face_a],
            (float)ground->vertices_z[face_a],
            (float)ground->vertices_x[face_b],
            (float)ground->vertices_y[face_b],
            (float)ground->vertices_z[face_b],
            (float)ground->vertices_x[face_c],
            (float)ground->vertices_y[face_c],
            (float)ground->vertices_z[face_c],
            (float)ground->vertices_x[face_a],
            (float)ground->vertices_y[face_a],
            (float)ground->vertices_z[face_a],
            (float)ground->vertices_x[face_b],
            (float)ground->vertices_y[face_b],
            (float)ground->vertices_z[face_b],
            (float)ground->vertices_x[face_c],
            (float)ground->vertices_y[face_c],
            (float)ground->vertices_z[face_c]);

    trspk_toridraw_world_vertex(
        placement,
        ground->vertices_x[face_a],
        ground->vertices_y[face_a],
        ground->vertices_z[face_a],
        &out->wx_a,
        &out->wy_a,
        &out->wz_a);
    trspk_toridraw_world_vertex(
        placement,
        ground->vertices_x[face_b],
        ground->vertices_y[face_b],
        ground->vertices_z[face_b],
        &out->wx_b,
        &out->wy_b,
        &out->wz_b);
    trspk_toridraw_world_vertex(
        placement,
        ground->vertices_x[face_c],
        ground->vertices_y[face_c],
        ground->vertices_z[face_c],
        &out->wx_c,
        &out->wy_c,
        &out->wz_c);
}

/* One channel of a baked colour: level / 255. */
static float
trspk_toridraw_brighten_level(float level)
{
    return (float)g_toridraw_brightness_levels[(int)(level * 255.0f + 0.5f)] / 255.0f;
}

void
trspk_toridraw_brighten_face(struct TRSPK_ToriDrawBakeFaceVerts* face)
{
    assert(face);
    if( ToriDraw_IsBrightnessDefault() || face->tex_id != -1 )
        return;
    for( int channel = 0; channel < 3; channel++ )
    {
        face->color_a[channel] = trspk_toridraw_brighten_level(face->color_a[channel]);
        face->color_b[channel] = trspk_toridraw_brighten_level(face->color_b[channel]);
        face->color_c[channel] = trspk_toridraw_brighten_level(face->color_c[channel]);
    }
}

int
trspk_toridraw_face_count(struct ToriDraw_ModelHandle model_handle)
{
    switch( model_handle.kind )
    {
    case TORIDRAWMK_MODEL:
    case TORIDRAWMK_MODEL_HD:
    case TORIDRAWMK_MODEL_SHARED:
    case TORIDRAWMK_MODEL_LENT_FACES:
        return model_handle.u.model.model ? model_handle.u.model.model->face_count : 0;
    case TORIDRAWMK_GROUND:
        return model_handle.u.model.ground ? model_handle.u.model.ground->face_count : 0;
    default:
        return 0;
    }
}

bool
trspk_toridraw_bake_face_handle(
    struct ToriDraw_ModelHandle model_handle,
    uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement,
    struct ToriDraw_Scene* ctx,
    bool invert_face_alpha,
    enum TRSPK_BakeColorForm color_form,
    struct TRSPK_ToriDrawBakeFaceVerts* out)
{
    assert(out);
    switch( model_handle.kind )
    {
    case TORIDRAWMK_MODEL:
    case TORIDRAWMK_MODEL_HD:
    case TORIDRAWMK_MODEL_SHARED:
    case TORIDRAWMK_MODEL_LENT_FACES:
        assert(model_handle.u.model.model);
        trspk_toridraw_bake_face(
            model_handle.u.model.model,
            face_index,
            placement,
            ctx,
            invert_face_alpha,
            color_form,
            out);
        return true;
    case TORIDRAWMK_GROUND:
        assert(model_handle.u.model.ground);
        trspk_toridraw_bake_face_ground(
            model_handle.u.model.ground,
            face_index,
            placement,
            ctx,
            color_form,
            out);
        return true;
    default:
        return false;
    }
}

#ifndef SRC_RENDER_TRSPK_TORIDRAW_H
#define SRC_RENDER_TRSPK_TORIDRAW_H

#include "core/trspk_uv_pnm.h"
#include "core/trspk_vbo.h"
#include "toridraw_types.h"

#include <stdbool.h>
#include <stdint.h>

struct ToriDraw_Scene;

/* Exact ordered GLES2 output for an untextured full model whose world XYZ
 * was already computed. Invalid order entries retain transparent triplets. */
void trspk_toridraw_gles2_untextured(
    const struct ToriDraw_Model* model,const int* order,uint32_t count,
    const float* world_xyz,struct TRSPK_VertexGLES2Os1* destination);
/* Equivalent RGB byte reversal and metadata word stores; layout remains identical. */
void trspk_toridraw_gles2_untextured_words(
    const struct ToriDraw_Model* model,const int* order,uint32_t count,
    const float* world_xyz,struct TRSPK_VertexGLES2Os1* destination);
/* The same two, into the 16-byte WebGL1 / GLES2 vertex. */
void trspk_toridraw_gles2v16_untextured(
    const struct ToriDraw_Model* model,const int* order,uint32_t count,
    const float* world_xyz,struct TRSPK_VertexGLES2V16* destination);
void trspk_toridraw_gles2v16_untextured_words(
    const struct ToriDraw_Model* model,const int* order,uint32_t count,
    const float* world_xyz,struct TRSPK_VertexGLES2V16* destination);

bool
trspk_toridraw_texture_is_animated(
    struct ToriDraw_Scene* ctx,
    int tex_id);

/** A model's placement with its rotation already resolved.
 *
 * Every vertex of a model is placed by the SAME rotation, so normalising the
 * two angles and reading the four trig table entries belongs once per model,
 * not once per corner. A face has three corners and a model has hundreds of
 * faces, so done per corner that setup ran ~6x for every vertex the mesh
 * actually has -- it was the most repeated arithmetic in the bake.
 *
 * `has_pitch` / `has_yaw` keep the reference's behaviour that a zero angle
 * skips its rotation entirely rather than multiplying through by an identity.
 */
struct TRSPK_WorldPlacement
{
    int cos_pitch;
    int sin_pitch;
    int cos_yaw;
    int sin_yaw;
    int offset_x;
    int offset_y;
    int offset_z;
    bool has_pitch;
    bool has_yaw;
};

/** A model drawn in its own frame: no rotation, no translation. Widget and
 * chathead models are baked against this. */
extern const struct TRSPK_WorldPlacement trspk_world_placement_identity;

/** Resolve `world_position` once, ahead of a face loop. A NULL position is the
 * model's own frame -- the identity placement -- not a contract violation. */
void
trspk_toridraw_placement_init(
    struct TRSPK_WorldPlacement* out,
    const struct ToriDraw_Position* world_position);

void
trspk_toridraw_world_vertex(
    const struct TRSPK_WorldPlacement* placement,
    int vx,
    int vy,
    int vz,
    float* out_x,
    float* out_y,
    float* out_z);

void
trspk_toridraw_uv_pnm_face(
    struct UVFaceCoords* out,
    struct ToriDraw_Model* model,
    uint32_t face_index);

/**
 * A textured face's texture projector in world space under `placement`: P,
 * and the edges U = M - P and V = N - P, as trspk_toridraw_uv_pnm_face reads
 * them (the face's own corners when it names no projector). The client maps
 * the texel along the EYE RAY onto that plane [class171.method5476]; the
 * baked UVs drop each corner straight onto it, which agrees only for a face
 * lying in its projector's plane. The OSRS renderers carry this so the shader
 * can do what the client does. `model` must be textured at `face_index`.
 */
void
trspk_toridraw_face_projector(
    const struct ToriDraw_Model* model,
    uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement,
    float out_p[3],
    float out_u[3],
    float out_v[3]);

/**
 * Whether a face's texture lies off its own plane, so that only the client's
 * eye-ray lookup (the projector, above) maps it right and a baked texcoord
 * does not. Which vertex a face is baked into (es3/es3_os241tfa_vertex.h):
 * true sends it to the projector vertex, false to the common one.
 *
 * Cheapest first. An untextured face, a tile, and a face whose mapping is its
 * own corners or none are coplanar by construction: one compare. A face with
 * an explicit mapping on other vertices takes a plane test, exact in 64-bit
 * integers: n = (M - P) x (N - P), and any corner c with (c - P) . n != 0 is
 * off the plane. A degenerate mapping (n = 0) is off when U = M - P is not
 * zero: the shader's own projector test, so it reads exactly what it read with
 * a projector on every face. When in doubt it
 * says true, because the projector is always right and a false "coplanar" is
 * a visible fault.
 *
 * Coplanarity is the MODEL's: a translation, a quarter turn and a mirror keep
 * it exactly. So a shared model (TORIDRAWMK_MODEL_SHARED, whose geometry no
 * holder may write) computes one byte per face the first time it is asked,
 * keeps it on the model, and each exact placement reads it. A placement whose
 * transform is not exact in integers (a yaw that is not a quarter turn, any
 * pitch) and every model that owns or may rewrite its vertices (contoured,
 * resized, relit copies) runs the test on its own placed corners.
 */
bool
trspk_toridraw_face_needs_projector(
    struct ToriDraw_ModelHandle model_handle,
    uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement);

/** True when `placement` maps integers to integers exactly: no pitch, and a
 *  yaw of whole quarter turns (or none). */
bool
trspk_toridraw_placement_exact(const struct TRSPK_WorldPlacement* placement);

void
trspk_toridraw_hsl16_to_rgba(
    uint16_t hsl16,
    uint8_t alpha,
    float rgba[4]);

float
trspk_pack_gpu_uv_mode(
    int animation_direction,
    int animation_speed);

/** Encode an atlas slot for the fragment shader. Cutout is packed as
 *  `slot + slot_capacity` (was hardcoded 256 when ids were the slots). */
float
trspk_encode_vertex_tex_id(
    int atlas_slot,
    bool cutout,
    int slot_capacity);

/** Which colour representation a bake should produce.
 *
 * There is no cheap conversion between the two, so the caller picks the one
 * its vertex format actually stores and the other is never computed. The
 * float form used to be unconditional, which meant the D3D9 lane paid
 * hsl16 -> uint32 RGB -> four normalised floats and then immediately threw
 * that away again converting back to a packed uint32 ARGB.
 */
enum TRSPK_BakeColorForm
{
    /** Fill color_a/b/c. The GL and WebGL lanes upload floats, and the D3D9
     *  widget path runs them through a float clipper. */
    TRSPK_BAKE_COLOR_FLOAT = 0,
    /** Fill argb_a/b/c. This is what a D3D9 vertex stores. */
    TRSPK_BAKE_COLOR_ARGB = 1
};

struct TRSPK_ToriDrawBakeFaceVerts
{
    /** Valid only when the bake was asked for TRSPK_BAKE_COLOR_FLOAT. */
    float color_a[4];
    float color_b[4];
    float color_c[4];
    /** Valid only when the bake was asked for TRSPK_BAKE_COLOR_ARGB. */
    uint32_t argb_a;
    uint32_t argb_b;
    uint32_t argb_c;
    struct UVFaceCoords uv;
    float wx_a;
    float wy_a;
    float wz_a;
    float wx_b;
    float wy_b;
    float wz_b;
    float wx_c;
    float wy_c;
    float wz_c;
    int tex_id;
    /** True when the texture uses alpha cutout; the GL3 path encodes this with the atlas slot. */
    bool tex_cutout;
    /** Filled by the GL3 path after allocating an atlas slot; unused by soft3d. */
    float tex_id_encoded;
    float uv_mode;
    bool is_animated;
};

/** The projector a Post-TFA PROJECTOR vertex carries for the baked face
 *  `verts` (face `face_index` of `model_handle`), shared by the WebGL2/GLES3
 *  and OpenGL renderers: a textured model face's own
 *  (trspk_toridraw_face_projector), a textured tile's own corners (its
 *  mapping: A, B - A, C - A), NULL for an untextured face. `projector` holds
 *  the nine floats when it is returned. */
const float*
trspk_toridraw_os241_face_projector(
    struct ToriDraw_ModelHandle model_handle,
    uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement,
    const struct TRSPK_ToriDrawBakeFaceVerts* verts,
    float projector[9]);

/** Bake one MODEL face into GPU verts. Hidden / fully-transparent faces are
 * submitted with alpha 0 (same as TORIDRAWHSL16_HIDDEN), matching the soft
 * raster's early-out and SceneBuffer.getModelFaces cull. */
void
trspk_toridraw_bake_face(
    struct ToriDraw_Model* model,
    uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement,
    struct ToriDraw_Scene* ctx,
    bool invert_face_alpha,
    enum TRSPK_BakeColorForm color_form,
    struct TRSPK_ToriDrawBakeFaceVerts* out);

/** Bake a face from a ModelHandle (MODEL or GROUND). Returns false if unsupported. */
bool
trspk_toridraw_bake_face_handle(
    struct ToriDraw_ModelHandle model_handle,
    uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement,
    struct ToriDraw_Scene* ctx,
    bool invert_face_alpha,
    enum TRSPK_BakeColorForm color_form,
    struct TRSPK_ToriDrawBakeFaceVerts* out);

/** A baked face has the colours of the default brightness, and the world's vertex
 *  programs bring them to the one of now (toridraw_brightness.h). This does it
 *  for a face that no such program draws: a widget model's, among the sprites.
 *  TRSPK_BAKE_COLOR_FLOAT. One with a texture stays: its texels are brighter. */
void
trspk_toridraw_brighten_face(struct TRSPK_ToriDrawBakeFaceVerts* face);

int
trspk_toridraw_face_count(struct ToriDraw_ModelHandle model_handle);

/** Optional per-model world coordinates; caller owns vertex_count*3 floats. */
void trspk_toridraw_world_vertices(const struct ToriDraw_Model* model,
    const struct TRSPK_WorldPlacement* placement,float* xyz);
void trspk_toridraw_bake_face_cached(struct ToriDraw_Model* model,uint32_t face_index,
    const struct TRSPK_WorldPlacement* placement,struct ToriDraw_Scene* ctx,
    bool invert_face_alpha,enum TRSPK_BakeColorForm color_form,const float* world_xyz,
    struct TRSPK_ToriDrawBakeFaceVerts* out);

#endif

/**
 * The painter's-algorithm world path for the D3D9 renderer.
 *
 * This is the legacy RS ordering: no depth buffer at all.  Every model's faces
 * are sorted back-to-front on the CPU by ToriDraw_RenderModel2SortFaces, then
 * emitted in that order, and the hardware draws them in the order it receives
 * them.  Face priorities survive because the sort honours them.
 *
 * Correctness lives entirely in the submission order, so there is nothing to
 * cache and nothing to allocate -- the whole implementation is these four
 * functions over the core's own buffers.  It is the mode the renderer runs when
 * ToriPlatformWin32_Renderer_D3D9->zbuffer is NULL, which is also what a renderer that never
 * reached ToriPlatformWin32_Renderer_D3D9_Init gets.
 *
 * platform_win32_renderer_d3d9_zbuffer.c is the depth-tested alternative.  The
 * two are peers and neither calls the other.
 */

#include "platform/platform_win32_renderer_d3d9_core.h"
#include "impl/projection/projection.scalar_reference.h"

#include <assert.h>
#include <string.h>

static void
d3d9_painter_mat4_mul_colmajor(const float* a, const float* b, float* out)
{
    int column;
    int row;
    int k;
    for( column = 0; column < 4; column++ )
        for( row = 0; row < 4; row++ )
        {
            float sum = 0.0f;
            for( k = 0; k < 4; k++ )
                sum += a[k * 4 + row] * b[column * 4 + k];
            out[column * 4 + row] = sum;
        }
}

void
d3d9_painter_setup_projection(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Begin3D* command)
{
    /* The parallel (map-editor) matrix: with no depth test clip Z carries no
     * information, so it is folded to the constant half-range D3D expects. */
    static const float clip_z[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 0.5f, 0.0f,
        0.0f, 0.0f, 0.5f, 1.0f,
    };
    float remapped[16];
    float near_z;

    assert(renderer);
    assert(command);
    if( toridraw_projection_is_parallel((int)command->camera.projection_mode) )
    {
        d3d9_painter_mat4_mul_colmajor(clip_z, renderer->proj, remapped);
        memcpy(renderer->proj, remapped, sizeof(remapped));
        return;
    }
    /* No depth is read, but the GPU must clip where the rasterizer does: at
     * the camera's near plane (core/trspk_math.h trspk_projection_clip_near
     * is the GL spelling). trspk_compute_projection_matrix leaves w = view
     * depth and clip z constant, which clipped only at depth 1: a face
     * between depth 1 and near_plane_z (ToriDraw clips it there) went up
     * whole and projected across the viewport -- the flat grey band at the
     * Civitas bazaar (zone 208,389) on this painter, Windows 11, 2026-12-02.
     * z = depth - near makes D3D's 0 <= z <= w exactly depth >= near. */
    near_z = command->camera.near_plane_z >= 1 ? (float)command->camera.near_plane_z : D3D9_WIDGET_MODEL_NEAR;
    renderer->proj[10] = 1.0f;
    renderer->proj[14] = -near_z;
}

void
d3d9_painter_apply_world_states(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    IDirect3DDevice9_SetRenderState(renderer->device, D3DRS_ZENABLE, D3DZB_FALSE);
    IDirect3DDevice9_SetRenderState(renderer->device, D3DRS_ZWRITEENABLE, FALSE);
    /* Back faces culled, CW as the depth path measured it
     * (d3d9_zbuffer_cull_mode): the sort keeps front faces and faces with a
     * vertex in front of the near plane, whose winding ToriDraw decides only
     * after its near-plane rebuild -- the GPU's cull after its clip is that
     * test. Drawn both ways, a plane the camera passes under drew its
     * underside across the viewport. */
    IDirect3DDevice9_SetRenderState(renderer->device, D3DRS_CULLMODE, D3DCULL_CW);
}

int
d3d9_painter_sort_faces(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    int* out_sorted_face_count)
{
    int face_count = ToriDraw_RenderModel2SortFacesWithTable(
        command->model, renderer->scene, renderer->kernel);
    /* Every face this mode draws is a sorted face: the two counts are the same
     * number, and the core wants both. */
    *out_sorted_face_count = face_count;
    return face_count;
}

void
d3d9_painter_emit_model(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct D3D9ModelPlacement* placement)
{
    const uint32_t local_base = placement->local_base;
    int* face_order = ToriDraw_FaceOrder(renderer->scene);
    uint32_t written = 0u;
    int i;

    for( i = 0; i < placement->sorted_face_count; i++ )
    {
        uint32_t face;
        uint32_t base;
        if( face_order[i] < 0 )
            continue;
        face = (uint32_t)face_order[i];
        if( face > (UINT32_MAX - local_base - 2u) / 3u )
            continue;
        base = local_base + face * 3u;
        if( base + 2u > UINT16_MAX )
            continue;
        renderer->model_indices[written++] = (uint16_t)base;
        renderer->model_indices[written++] = (uint16_t)(base + 1u);
        renderer->model_indices[written++] = (uint16_t)(base + 2u);
    }
    trspk_ibochain_push16(
        renderer->ibo_chain,
        placement->binding,
        placement->page_base,
        renderer->model_indices,
        written);
}

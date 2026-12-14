/**
 * The D3D9 renderer core: device lifetime, the 2D/UI stack, textures and every
 * retained CPU/GPU buffer.
 *
 * What it deliberately does not know is how the world's triangles get ordered.
 * There are two implementations of that, they share nothing with each other,
 * and each lives in its own translation unit:
 *
 *   platform_win32_renderer_d3d9_painter.c   painter's algorithm
 *   platform_win32_renderer_d3d9_zbuffer.c   hardware depth test
 *
 * ToriPlatformWin32_Renderer_D3D9_Init picks one by creating (or not creating) the depth
 * implementation's state.  ::zbuffer is that state and doubles as the selector,
 * so the handful of places below that care read as a plain test and a direct
 * call.  See platform_win32_renderer_d3d9_core.h for the contract.
 */

#include "telemetry/telemetry.h"
#include "render/trspk_bake_telemetry.h"
#include "mem/torirs_mem.h"
#include "mem/torimem_toridraw.h"
#include "engine/boot_bar.h"
#include "platform/platform_win32_chrome.h"
#include "platform/platform_win32_renderer_d3d9_core.h"
#include "toridraw_element_id.h"
#include <assert.h>

#include "core/trspk_drawrangeex.h"
#include "core/trspk_math.h"
#include "trspk_alloc.h"
#include "perf/client_monitor.h"
#include "platform/platform_window.h"
#include "render/trspk_sprite.h"
#include "torirs_env.h"

#include "toridraw.h"
#include "toridraw_math.h"
#include "toridraw_model_sprite.h"
#include "toridraw_sprite.h"

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

static void d3d9_set_no_texture(IDirect3DDevice9* device);
static void d3d9_disable_texture_transform(IDirect3DDevice9* device);
static void d3d9_bind_modulated_texture(IDirect3DDevice9* device, IDirect3DTexture9* texture);
static void d3d9_set_full_viewport(struct ToriPlatformWin32_Renderer_D3D9* renderer);
static bool d3d9_upload_atlas(struct ToriPlatformWin32_Renderer_D3D9* renderer);
static int d3d9_texture_slot(struct ToriPlatformWin32_Renderer_D3D9* renderer, int tex_id);
static int d3d9_ensure_static_texture(struct ToriPlatformWin32_Renderer_D3D9* renderer, int tex_id);
static bool d3d9_ensure_animated_texture(struct ToriPlatformWin32_Renderer_D3D9* renderer, int tex_id);
static void d3d9_map_atlas_uv(
    int slot, float local_u, float local_v, float* out_u, float* out_v);
static void d3d9_map_animated_uv(float* u, float* v);

static void
d3d9_log_hr(const char* where, HRESULT hr)
{
    TORIRS_ERR("D3D9: %s failed (HRESULT 0x%08lx)\n", where, (unsigned long)hr);
}

static UINT
d3d9_next_pow2(UINT value)
{
    UINT out = 1u;
    while( out < value && out <= 0x40000000u )
        out <<= 1u;
    return out;
}

static int
d3d9_clampi(int value, int lo, int hi)
{
    if( value < lo )
        return lo;
    if( value > hi )
        return hi;
    return value;
}

static float
d3d9_ui_x(const struct ToriPlatformWin32_Renderer_D3D9* renderer, float logical_x)
{
    return (float)renderer->lb_x + logical_x * (float)renderer->lb_w /
            (float)renderer->width -
        0.5f;
}

static float
d3d9_ui_y(const struct ToriPlatformWin32_Renderer_D3D9* renderer, float logical_y)
{
    return (float)renderer->lb_y + logical_y * (float)renderer->lb_h /
            (float)renderer->height -
        0.5f;
}

static bool
d3d9_ui_scissor_rect(
    const struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int x,
    int y,
    int width,
    int height,
    RECT* out)
{
    int x0;
    int y0;
    int x1;
    int y1;
    assert(renderer);
    assert(out);
    if( width <= 0 ||
        height <= 0 ||
        renderer->width <= 0 ||
        renderer->height <= 0 ||
        renderer->lb_w <= 0 ||
        renderer->lb_h <= 0 )
        return false;
    x0 = d3d9_clampi(x, 0, renderer->width);
    y0 = d3d9_clampi(y, 0, renderer->height);
    x1 = d3d9_clampi(x + width, 0, renderer->width);
    y1 = d3d9_clampi(y + height, 0, renderer->height);
    if( x1 <= x0 || y1 <= y0 )
        return false;
    out->left = renderer->lb_x + (LONG)((int64_t)x0 * renderer->lb_w / renderer->width);
    out->top = renderer->lb_y + (LONG)((int64_t)y0 * renderer->lb_h / renderer->height);
    out->right = renderer->lb_x +
        (LONG)(((int64_t)x1 * renderer->lb_w + renderer->width - 1) / renderer->width);
    out->bottom = renderer->lb_y +
        (LONG)(((int64_t)y1 * renderer->lb_h + renderer->height - 1) / renderer->height);
    out->left = d3d9_clampi((int)out->left, 0, renderer->target_w);
    out->top = d3d9_clampi((int)out->top, 0, renderer->target_h);
    out->right = d3d9_clampi((int)out->right, (int)out->left, renderer->target_w);
    out->bottom = d3d9_clampi((int)out->bottom, (int)out->top, renderer->target_h);
    return out->right > out->left && out->bottom > out->top;
}

static bool
d3d9_ui_intersect_scissor_rect(
    const struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int scissor_x,
    int scissor_y,
    int scissor_w,
    int scissor_h,
    int box_x,
    int box_y,
    int box_w,
    int box_h,
    RECT* out)
{
    int x;
    int y;
    int w;
    int h;
    trspk_rect_intersect(
        scissor_x,
        scissor_y,
        scissor_w,
        scissor_h,
        box_x,
        box_y,
        box_w,
        box_h,
        &x,
        &y,
        &w,
        &h);
    return d3d9_ui_scissor_rect(renderer, x, y, w, h, out);
}

static bool
d3d9_ui_rect_equal(const RECT* a, const RECT* b)
{
    return a->left == b->left && a->top == b->top && a->right == b->right &&
        a->bottom == b->bottom;
}

/*
 * Interface art is always sampled point. The interface filter is not a
 * property of each sprite: a Linear or Bicubic interface is drawn 1:1 into the
 * interface layer and filtered once as a picture (d3d9_ui_layer_composite), and
 * a Nearest one is point either way.
 */
static void
d3d9_set_ui_sampler(struct ToriPlatformWin32_Renderer_D3D9* renderer, DWORD sampler)
{
    IDirect3DDevice9_SetSamplerState(
        renderer->device, sampler, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    IDirect3DDevice9_SetSamplerState(
        renderer->device, sampler, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
}

/*
 * The 2D (and world) blend. Colour is ordinary straight-alpha "over"; alpha
 * accumulates as a + dst*(1-a). On the back buffer the alpha channel is never
 * read. In the interface layer, cleared to transparent black, the pair leaves
 * the layer holding premultiplied colour and coverage, which is what makes it
 * filterable without dark fringes and composable with (ONE, INVSRCALPHA).
 *
 * A device without separate alpha blending keeps the plain pair; such a device
 * never opens the layer (::ui_layer_supported), so nothing reads its alpha.
 */
static void
d3d9_blend_ui(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    IDirect3DDevice9* device = renderer->device;
    IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHABLENDENABLE, TRUE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_BLENDOP, D3DBLENDOP_ADD);
    IDirect3DDevice9_SetRenderState(device, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    IDirect3DDevice9_SetRenderState(device, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    if( renderer->caps.PrimitiveMiscCaps & D3DPMISCCAPS_SEPARATEALPHABLEND )
    {
        IDirect3DDevice9_SetRenderState(device, D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
        IDirect3DDevice9_SetRenderState(device, D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
        IDirect3DDevice9_SetRenderState(device, D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
        IDirect3DDevice9_SetRenderState(device, D3DRS_DESTBLENDALPHA, D3DBLEND_INVSRCALPHA);
    }
}

static bool
d3d9_upload_ui_atlas(struct ToriPlatformWin32_Renderer_D3D9* renderer);

static void
d3d9_ui_set_states(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    IDirect3DDevice9* device = renderer->device;
    IDirect3DDevice9_SetVertexShader(device, NULL);
    IDirect3DDevice9_SetPixelShader(device, NULL);
    IDirect3DDevice9_SetFVF(device, D3D9_OVERLAY_FVF);
    IDirect3DDevice9_SetRenderState(device, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_ZWRITEENABLE, FALSE);
    d3d9_blend_ui(renderer);
    IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHATESTENABLE, TRUE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
    IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHAREF, 1u);
    IDirect3DDevice9_SetRenderState(device, D3DRS_SCISSORTESTENABLE, FALSE);
    d3d9_set_ui_sampler(renderer, 0u);
    IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetTexture(device, 1u, NULL);
    IDirect3DDevice9_SetTextureStageState(device, 1u, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DDevice9_SetTextureStageState(device, 1u, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    d3d9_disable_texture_transform(device);
}

static void
d3d9_ui_batch_reset(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    renderer->ui_batch.vertex_count = 0u;
    renderer->ui_batch.texture = NULL;
    renderer->ui_batch.uses_sprite_atlas = false;
    renderer->ui_batch.scissor_enabled = false;
    memset(&renderer->ui_batch.scissor, 0, sizeof(renderer->ui_batch.scissor));
}

static void
d3d9_ui_flush(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct D3D9UIBatch* batch;
    assert(renderer);
    if( !renderer->device )
        return;
    batch = &renderer->ui_batch;
    if( batch->vertex_count == 0u )
        return;
    if( batch->uses_sprite_atlas && trspk_atlas_is_dirty(&renderer->ui_sprite_atlas) &&
        !d3d9_upload_ui_atlas(renderer) )
    {
        batch->vertex_count = 0u;
        return;
    }
    if( batch->uses_sprite_atlas )
        batch->texture = renderer->ui_sprite_atlas_texture;
    if( batch->texture )
    {
        d3d9_bind_modulated_texture(renderer->device, batch->texture);
        /* The generic binder restores point sampling for world textures; the
         * UI choice applies after it so it cannot leak into the 3D pass. */
        d3d9_set_ui_sampler(renderer, 0u);
    }
    else
        d3d9_set_no_texture(renderer->device);
    IDirect3DDevice9_SetRenderState(
        renderer->device, D3DRS_SCISSORTESTENABLE, batch->scissor_enabled ? TRUE : FALSE);
    if( batch->scissor_enabled )
        IDirect3DDevice9_SetScissorRect(renderer->device, &batch->scissor);
    IDirect3DDevice9_DrawPrimitiveUP(
        renderer->device,
        D3DPT_TRIANGLELIST,
        batch->vertex_count / 3u,
        batch->vertices,
        (UINT)sizeof(batch->vertices[0]));
    batch->vertex_count = 0u;
}

static bool
d3d9_ui_prepare_batch(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    IDirect3DTexture9* texture,
    bool uses_sprite_atlas,
    const RECT* scissor,
    uint32_t additional_vertices)
{
    struct D3D9UIBatch* batch = &renderer->ui_batch;
    bool state_changed = batch->vertex_count > 0u &&
        (batch->texture != texture || batch->uses_sprite_atlas != uses_sprite_atlas ||
            batch->scissor_enabled != (scissor != NULL) ||
            (scissor && !d3d9_ui_rect_equal(&batch->scissor, scissor)));
    if( state_changed || batch->vertex_count + additional_vertices > D3D9_UI_BATCH_MAX_VERTS )
        d3d9_ui_flush(renderer);
    if( additional_vertices > D3D9_UI_BATCH_MAX_VERTS || !batch->vertices )
        return false;
    batch->texture = texture;
    batch->uses_sprite_atlas = uses_sprite_atlas;
    batch->scissor_enabled = scissor != NULL;
    if( scissor )
        batch->scissor = *scissor;
    return true;
}

static void
d3d9_ui_append_quad_vertices(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    IDirect3DTexture9* texture,
    bool uses_sprite_atlas,
    const RECT* scissor,
    const float positions[4][2],
    const float uv[4][2],
    D3DCOLOR color)
{
    static const uint8_t order[6] = { 0u, 1u, 2u, 0u, 2u, 3u };
    struct D3D9OverlayVertex* dst;
    uint32_t i;
    if( !d3d9_ui_prepare_batch(renderer, texture, uses_sprite_atlas, scissor, 6u) )
        return;
    dst = &renderer->ui_batch.vertices[renderer->ui_batch.vertex_count];
    for( i = 0u; i < 6u; i++ )
    {
        uint8_t corner = order[i];
        dst[i].x = d3d9_ui_x(renderer, positions[corner][0]);
        dst[i].y = d3d9_ui_y(renderer, positions[corner][1]);
        dst[i].z = 0.0f;
        dst[i].rhw = 1.0f;
        dst[i].color = color;
        dst[i].u = uv ? uv[corner][0] : 0.0f;
        dst[i].v = uv ? uv[corner][1] : 0.0f;
    }
    renderer->ui_batch.vertex_count += 6u;
}

static void
d3d9_ui_append_quad(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    IDirect3DTexture9* texture,
    bool uses_sprite_atlas,
    const RECT* scissor,
    float x0,
    float y0,
    float x1,
    float y1,
    float u0,
    float v0,
    float u1,
    float v1,
    D3DCOLOR color)
{
    const float positions[4][2] = { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 } };
    const float uv[4][2] = { { u0, v0 }, { u1, v0 }, { u1, v1 }, { u0, v1 } };
    d3d9_ui_append_quad_vertices(
        renderer, texture, uses_sprite_atlas, scissor, positions, uv, color);
}

static void
d3d9_identity(D3DMATRIX* matrix)
{
    memset(matrix, 0, sizeof(*matrix));
    matrix->_11 = 1.0f;
    matrix->_22 = 1.0f;
    matrix->_33 = 1.0f;
    matrix->_44 = 1.0f;
}

static void
d3d9_float16_to_matrix(const float* matrix, D3DMATRIX* out)
{
    /* TRSPK stores column-major matrices for column vectors.  The identical
     * bytes describe the transposed D3D row-vector matrix. */
    memcpy(out, matrix, sizeof(*out));
}

static void
d3d9_set_no_texture(IDirect3DDevice9* device)
{
    IDirect3DDevice9_SetTexture(device, 0, NULL);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    IDirect3DDevice9_SetTextureStageState(device, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DDevice9_SetTextureStageState(device, 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
}

static void
d3d9_disable_texture_transform(IDirect3DDevice9* device)
{
    D3DMATRIX identity;
    d3d9_identity(&identity);
    IDirect3DDevice9_SetTransform(device, D3DTS_TEXTURE0, &identity);
    IDirect3DDevice9_SetTextureStageState(
        device, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_TEXCOORDINDEX, 0u);
}

void
d3d9_set_world_states(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    IDirect3DDevice9* device = renderer->device;
    if( !device )
        return;

    IDirect3DDevice9_SetVertexShader(device, NULL);
    IDirect3DDevice9_SetPixelShader(device, NULL);
    IDirect3DDevice9_SetFVF(device, D3D9_WORLD_FVF);
    IDirect3DDevice9_SetRenderState(device, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_FOGENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE);
    if( renderer->zbuffer )
        d3d9_zbuffer_apply_world_states(renderer);
    else
        d3d9_painter_apply_world_states(renderer);
    IDirect3DDevice9_SetRenderState(device, D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    d3d9_blend_ui(renderer);
    IDirect3DDevice9_SetRenderState(device, D3DRS_COLORVERTEX, TRUE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
    IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHATESTENABLE, TRUE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
    /* Texture alpha is binary in the cache.  A threshold of one drops its
     * transparent texels without incorrectly dropping translucent vertex
     * colours on untextured faces. */
    IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHAREF, 1u);
    IDirect3DDevice9_SetRenderState(device, D3DRS_SCISSORTESTENABLE, FALSE);
    IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetSamplerState(device, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    d3d9_disable_texture_transform(device);
}

static void
d3d9_bind_modulated_texture(IDirect3DDevice9* device, IDirect3DTexture9* texture)
{
    IDirect3DDevice9_SetTexture(device, 0, (IDirect3DBaseTexture9*)texture);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    IDirect3DDevice9_SetTextureStageState(device, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DDevice9_SetTextureStageState(device, 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
}

static void
d3d9_texture_animation_offsets(
    int direction,
    int speed,
    float* out_u,
    float* out_v)
{
    float amount = (float)speed / 128.0f;
    *out_u = 0.0f;
    *out_v = 0.0f;
    /* Match ToriDraw_TextureAnimate's source-coordinate shift: DOWN samples
     * from the negative direction and UP from the positive direction. */
    switch( direction )
    {
    case TORIDRAW_TEXANIM_DIRECTION_U_DOWN:
        *out_u = -amount;
        break;
    case TORIDRAW_TEXANIM_DIRECTION_U_UP:
        *out_u = amount;
        break;
    case TORIDRAW_TEXANIM_DIRECTION_V_DOWN:
        *out_v = -amount;
        break;
    case TORIDRAW_TEXANIM_DIRECTION_V_UP:
        *out_v = amount;
        break;
    default:
        break;
    }
}

static void
d3d9_apply_texture_scroll(
    IDirect3DDevice9* device,
    float amount_u,
    float amount_v,
    float clock_value)
{
    D3DMATRIX matrix;
    d3d9_identity(&matrix);
    matrix._31 = fmodf(clock_value * amount_u, 1.0f);
    matrix._32 = fmodf(clock_value * amount_v, 1.0f);
    IDirect3DDevice9_SetTextureStageState(
        device, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
    IDirect3DDevice9_SetTransform(device, D3DTS_TEXTURE0, &matrix);
}

static void
d3d9_bind_atlas(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    d3d9_disable_texture_transform(renderer->device);
    if( renderer->atlas_texture )
        d3d9_bind_modulated_texture(renderer->device, renderer->atlas_texture);
    else
        d3d9_set_no_texture(renderer->device);
    IDirect3DDevice9_SetSamplerState(
        renderer->device, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetSamplerState(
        renderer->device, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
}

static void
d3d9_bind_animated(struct ToriPlatformWin32_Renderer_D3D9* renderer, int tex_id)
{
    struct ToriDraw_Texture* texture = NULL;
    float amount_u = 0.0f;
    float amount_v = 0.0f;
    if( tex_id >= 0 && tex_id < TORIDRAW_TEXTURE_ID_CAPACITY && renderer->scene )
        texture = ToriDraw_TextureMapGet(
            &ToriDraw_SceneTexState(renderer->scene)->texture_map, tex_id);
    if( texture )
        d3d9_texture_animation_offsets(
            texture->animation_direction,
            texture->animation_speed,
            &amount_u,
            &amount_v);

    d3d9_bind_modulated_texture(renderer->device, renderer->animated_textures[tex_id]);
    IDirect3DDevice9_SetSamplerState(
        renderer->device,
        0,
        D3DSAMP_ADDRESSU,
        amount_u != 0.0f ? D3DTADDRESS_WRAP : D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetSamplerState(
        renderer->device,
        0,
        D3DSAMP_ADDRESSV,
        amount_v != 0.0f ? D3DTADDRESS_WRAP : D3DTADDRESS_CLAMP);
    d3d9_apply_texture_scroll(
        renderer->device, amount_u, amount_v, (float)renderer->frame_clock);
    renderer->texture_scroll[0] = fmodf((float)renderer->frame_clock * amount_u, 1.0f);
    renderer->texture_scroll[1] = fmodf((float)renderer->frame_clock * amount_v, 1.0f);
}

void
d3d9_texture_scroll_of(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int tex_id,
    float out_scroll[2])
{
    struct ToriDraw_Texture* texture = NULL;
    float amount_u = 0.0f;
    float amount_v = 0.0f;
    if( tex_id >= 0 && tex_id < TORIDRAW_TEXTURE_ID_CAPACITY && renderer->scene )
        texture = ToriDraw_TextureMapGet(
            &ToriDraw_SceneTexState(renderer->scene)->texture_map, tex_id);
    if( texture )
        d3d9_texture_animation_offsets(
            texture->animation_direction, texture->animation_speed, &amount_u, &amount_v);
    out_scroll[0] = fmodf((float)renderer->frame_clock * amount_u, 1.0f);
    out_scroll[1] = fmodf((float)renderer->frame_clock * amount_v, 1.0f);
}

static bool
d3d9_read_client_size(struct ToriPlatformWin32_Renderer_D3D9* renderer, int* out_w, int* out_h)
{
    RECT client;
    int reserved = 0;
    if( !renderer->hwnd || !GetClientRect(renderer->hwnd, &client) )
        return false;
    /* The platform's main HWND is a container while plugin chrome is attached.
     * Class-extra storage avoids a renderer -> PlatformWindow link dependency:
     * the CPU-only D3D retained-resource test links this core without a window
     * backend, and an arbitrary probe HWND fails the magic check harmlessly. */
    if( GetWindowLongPtr(
            renderer->hwnd, TORIRS_WIN32_CHROME_EXTRA_MAGIC_OFFSET) ==
        (LONG_PTR)TORIRS_WIN32_CHROME_EXTRA_MAGIC )
        reserved = (int)GetWindowLongPtr(
            renderer->hwnd, TORIRS_WIN32_CHROME_EXTRA_RESERVED_OFFSET);
    *out_w = (int)(client.right - client.left) - reserved;
    if( *out_w < 0 )
        *out_w = 0;
    *out_h = (int)(client.bottom - client.top);
    return true;
}

static void
d3d9_release_offscreen(struct ToriPlatformWin32_Renderer_D3D9* renderer);

/* Not called inside a scene (d3d9_device_ready returns first), so the box
 * never moves under a bound target. */
static void
d3d9_update_letterbox(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct ClientScalePresent present;
    renderer->target_w = renderer->client_w;
    renderer->target_h = renderer->client_h;
    renderer->offscreen_wanted = false;
    if( renderer->width <= 0 || renderer->height <= 0 ||
        renderer->client_w <= 0 || renderer->client_h <= 0 )
    {
        renderer->lb_x = 0;
        renderer->lb_y = 0;
        renderer->lb_w = 0;
        renderer->lb_h = 0;
        return;
    }
    ClientScale_Present(
        &renderer->client_scale,
        renderer->width,
        renderer->height,
        renderer->client_w,
        renderer->client_h,
        &present);
    renderer->output = present.output;
    if( present.render_w == present.output.w && present.render_h == present.output.h )
    {
        /* The limit is off or no longer binds: give the VRAM back now rather
         * than at the next Reset. Nothing is bound outside a scene. */
        if( renderer->offscreen )
            d3d9_release_offscreen(renderer);
        renderer->lb_x = present.output.x;
        renderer->lb_y = present.output.y;
        renderer->lb_w = present.output.w;
        renderer->lb_h = present.output.h;
        return;
    }
    renderer->offscreen_wanted = true;
    renderer->lb_x = 0;
    renderer->lb_y = 0;
    renderer->lb_w = present.render_w;
    renderer->lb_h = present.render_h;
    renderer->target_w = present.render_w;
    renderer->target_h = present.render_h;
}

/* The back buffer, referenced; the caller releases it. GetBackBuffer can
 * only fail on a bad call, device loss or not. */
static IDirect3DSurface9*
d3d9_back_buffer(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    IDirect3DSurface9* back = NULL;
    HRESULT hr = IDirect3DDevice9_GetBackBuffer(
        renderer->device, 0u, 0u, D3DBACKBUFFER_TYPE_MONO, &back);
    assert(SUCCEEDED(hr));
    (void)hr;
    assert(back);
    return back;
}

/* Put the back buffer back as render target 0. The device holds a reference
 * to whatever is bound, and Reset refuses while it is a DEFAULT-pool one. */
static void
d3d9_unbind_offscreen(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    IDirect3DSurface9* back;
    HRESULT hr;
    if( !renderer->offscreen_bound || !renderer->device )
        return;
    back = d3d9_back_buffer(renderer);
    hr = IDirect3DDevice9_SetRenderTarget(renderer->device, 0u, back);
    IDirect3DSurface9_Release(back);
    assert(SUCCEEDED(hr));
    (void)hr;
    renderer->offscreen_bound = false;
}

static void
d3d9_release_offscreen(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    d3d9_unbind_offscreen(renderer);
    if( renderer->offscreen )
    {
        IDirect3DSurface9_Release(renderer->offscreen);
        renderer->offscreen = NULL;
    }
    renderer->offscreen_bound = false;
    renderer->offscreen_w = 0;
    renderer->offscreen_h = 0;
    renderer->frame_in_offscreen = false;
}

/*
 * A DEFAULT-pool create or bind that failed while the device was being lost
 * (a lock screen, UAC, alt-tab out of fullscreen) can report INVALIDCALL or
 * OUTOFVIDEOMEMORY rather than DEVICELOST. Ask the device which it was: lost
 * is a runtime state and schedules the Reset; a device that says it is fine
 * leaves the failure to the caller's assert.
 */
static bool
d3d9_offscreen_device_lost(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    HRESULT const state = IDirect3DDevice9_TestCooperativeLevel(renderer->device);
    if( state == D3D_OK )
        return false;
    renderer->reset_pending = true;
    return true;
}

/*
 * Draw into a render_w x render_h target instead of the back buffer.
 *
 * The auto depth-stencil stays bound: it is the back buffer's size, render is
 * never larger than output, and D3D9 accepts a depth surface at least as large
 * as the target. Format follows the back buffer so StretchRect can copy it.
 */
static bool
d3d9_bind_offscreen(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    HRESULT hr;
    assert(renderer->offscreen_wanted);
    assert(!renderer->offscreen_bound);
    if( renderer->offscreen &&
        (renderer->offscreen_w != renderer->lb_w || renderer->offscreen_h != renderer->lb_h) )
        d3d9_release_offscreen(renderer);
    if( !renderer->offscreen )
    {
        D3DSURFACE_DESC desc;
        IDirect3DSurface9* back = d3d9_back_buffer(renderer);
        hr = IDirect3DSurface9_GetDesc(back, &desc);
        IDirect3DSurface9_Release(back);
        assert(SUCCEEDED(hr));
        hr = IDirect3DDevice9_CreateRenderTarget(
            renderer->device,
            (UINT)renderer->lb_w,
            (UINT)renderer->lb_h,
            desc.Format,
            D3DMULTISAMPLE_NONE,
            0u,
            FALSE,
            &renderer->offscreen,
            NULL);
        if( FAILED(hr) && d3d9_offscreen_device_lost(renderer) )
        {
            renderer->offscreen = NULL;
            return false;
        }
        assert(SUCCEEDED(hr));
        assert(renderer->offscreen);
        renderer->offscreen_w = renderer->lb_w;
        renderer->offscreen_h = renderer->lb_h;
    }
    hr = IDirect3DDevice9_SetRenderTarget(renderer->device, 0u, renderer->offscreen);
    if( FAILED(hr) && d3d9_offscreen_device_lost(renderer) )
        return false;
    assert(SUCCEEDED(hr));
    renderer->offscreen_bound = true;
    return true;
}

/* After EndScene: back to the back buffer, black bars, and the offscreen
 * frame stretched onto the output rectangle. */
static void
d3d9_resolve_offscreen(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    IDirect3DSurface9* back;
    RECT source;
    RECT destination;
    D3DTEXTUREFILTERTYPE filter = D3DTEXF_POINT;
    HRESULT hr;

    d3d9_unbind_offscreen(renderer);
    /* The offscreen frame is complete whether or not the copy below works, so
     * a capture reads it rather than the cleared back buffer. */
    renderer->frame_in_offscreen = true;
    back = d3d9_back_buffer(renderer);
    /* SetRenderTarget reset the viewport to the whole back buffer. */
    IDirect3DDevice9_Clear(
        renderer->device, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0u);
    /* A device without linear StretchRect magnification can only point
     * sample; that is a capability, not a failure. */
    if( renderer->client_scale.output_filter != CLIENT_SCALE_FILTER_NEAREST &&
        (renderer->caps.StretchRectFilterCaps & D3DPTFILTERCAPS_MAGFLINEAR) )
        filter = D3DTEXF_LINEAR;
    source.left = 0;
    source.top = 0;
    source.right = renderer->offscreen_w;
    source.bottom = renderer->offscreen_h;
    destination.left = renderer->output.x;
    destination.top = renderer->output.y;
    destination.right = renderer->output.x + renderer->output.w;
    destination.bottom = renderer->output.y + renderer->output.h;
    hr = IDirect3DDevice9_StretchRect(
        renderer->device, renderer->offscreen, &source, back, &destination, filter);
    IDirect3DSurface9_Release(back);
    if( hr == D3DERR_DEVICELOST )
    {
        renderer->reset_pending = true;
        return;
    }
    if( FAILED(hr) )
        d3d9_log_hr("StretchRect(client scale)", hr);
}

static void
d3d9_mark_static_batches_dirty(struct ToriPlatformWin32_Renderer_D3D9* renderer);

static void
d3d9_ui_layer_release(struct ToriPlatformWin32_Renderer_D3D9* renderer);

/* Every zone buffer's name forgotten, as the bake module forgets them at
 * TRSPK_BAKE_EV_GPU_RESET (or as the renderer goes): their buffers were
 * released first (d3d9_release_default_pool). */
static void
d3d9_zone_buffers_forget(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    for( uint32_t i = 0u; i < renderer->zone_buffer_count; i++ )
    {
        struct D3D9ZoneBuffer* zone_buffer = &renderer->zone_buffers[i];
        assert(!zone_buffer->vbo);
        trspk_triangles_free(&zone_buffer->triangles);
        memset(zone_buffer, 0, sizeof(*zone_buffer));
    }
    renderer->zone_buffer_count = 0u;
}

static void
d3d9_release_default_pool(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    /* Baked world data goes with these: the static group and the world
     * builds' buffers (d3d9_reset_device tells the bake module once the
     * Reset succeeds). */
    if( renderer->groups[TRSPK_VBO_GROUP_STATIC].vbo_gpu )
        renderer->baked_lost = true;
    for( uint32_t side = 0u; side < renderer->static_batch_count; side++ )
        if( renderer->static_batches[side].gpu_vbo )
            renderer->baked_lost = true;
    /* The zones' buffers (core/trspk_zone.h): their names stay the bake
     * module's until the Reset succeeds and it forgets them all
     * (d3d9_reset_device); a name whose buffer went here uploads and draws
     * nothing meanwhile. */
    for( uint32_t i = 0u; i < renderer->zone_buffer_count; i++ )
    {
        struct D3D9ZoneBuffer* zone_buffer = &renderer->zone_buffers[i];
        if( !zone_buffer->vbo )
            continue;
        renderer->baked_lost = true;
        IDirect3DVertexBuffer9_Release(zone_buffer->vbo);
        zone_buffer->vbo = NULL;
        zone_buffer->used = 0u;
    }
    d3d9_release_offscreen(renderer);
    d3d9_ui_layer_release(renderer);
    if( renderer->world_hold )
        IDirect3DSurface9_Release(renderer->world_hold);
    renderer->world_hold = NULL;
    renderer->world_hold_w = 0;
    renderer->world_hold_h = 0;
    renderer->world_hold_valid = false;
    /* SetIndices retains a device-side reference. Unbind it before dropping
     * our reference or Reset can still see a live DEFAULT-pool resource. */
    if( renderer->device )
    {
        IDirect3DDevice9_SetIndices(renderer->device, NULL);
        IDirect3DDevice9_SetStreamSource(renderer->device, 0u, NULL, 0u, 0u);
    }
    if( renderer->ibo )
    {
        IDirect3DIndexBuffer9_Release(renderer->ibo);
        renderer->ibo = NULL;
    }
    renderer->gpu_ibo_capacity = 0u;
    if( renderer->groups[TRSPK_VBO_GROUP_DYNAMIC].vbo_gpu )
    {
        IDirect3DVertexBuffer9_Release(
            renderer->groups[TRSPK_VBO_GROUP_DYNAMIC].vbo_gpu);
        renderer->groups[TRSPK_VBO_GROUP_DYNAMIC].vbo_gpu = NULL;
    }
    renderer->groups[TRSPK_VBO_GROUP_DYNAMIC].gpu_capacity = 0u;
    if( renderer->groups[TRSPK_VBO_GROUP_STATIC].vbo_gpu )
    {
        IDirect3DVertexBuffer9_Release(
            renderer->groups[TRSPK_VBO_GROUP_STATIC].vbo_gpu);
        renderer->groups[TRSPK_VBO_GROUP_STATIC].vbo_gpu = NULL;
    }
    renderer->groups[TRSPK_VBO_GROUP_STATIC].gpu_capacity = 0u;
    for( uint32_t side = 0u; side < renderer->static_batch_count; side++ )
    {
        struct D3D9StaticBatch* batch = &renderer->static_batches[side];
        if( batch->gpu_vbo )
        {
            IDirect3DVertexBuffer9_Release(batch->gpu_vbo);
            batch->gpu_vbo = NULL;
        }
        batch->gpu_page_capacity = 0u;
    }
}

static void
d3d9_restore_after_reset(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    D3DMATRIX identity;
    d3d9_identity(&identity);
    IDirect3DDevice9_SetTransform(renderer->device, D3DTS_WORLD, &identity);
    renderer->zone_origin_x = 0;
    renderer->zone_origin_z = 0;
    IDirect3DDevice9_SetTransform(renderer->device, D3DTS_VIEW, &identity);
    IDirect3DDevice9_SetTransform(renderer->device, D3DTS_PROJECTION, &identity);
    d3d9_set_world_states(renderer);
}

static bool
d3d9_reset_device(struct ToriPlatformWin32_Renderer_D3D9* renderer, int width, int height)
{
    HRESULT hr;
    if( !renderer->device || width <= 0 || height <= 0 )
        return false;

    d3d9_release_default_pool(renderer);
    renderer->present.BackBufferWidth = (UINT)width;
    renderer->present.BackBufferHeight = (UINT)height;
    hr = IDirect3DDevice9_Reset(renderer->device, &renderer->present);
    if( FAILED(hr) )
    {
        renderer->reset_pending = true;
        if( hr != D3DERR_DEVICELOST )
            d3d9_log_hr("Reset", hr);
        return false;
    }
    renderer->client_w = width;
    renderer->client_h = height;
    renderer->reset_pending = false;
    d3d9_update_letterbox(renderer);
    d3d9_restore_after_reset(renderer);
    /* Reset released every DEFAULT-pool buffer, including the retained static
     * geometry (the batch arena and the static group). Their CPU copies are
     * intact; re-mark them dirty so the next draw's upload pass rebuilds the
     * buffers from them -- the drawn build's and a stage's alike. */
    d3d9_mark_static_batches_dirty(renderer);
    if( renderer->groups[TRSPK_VBO_GROUP_STATIC].vbo_cpu )
        trspk_vbo_set_dirty(renderer->groups[TRSPK_VBO_GROUP_STATIC].vbo_cpu);
    /* The bake scheduler stops believing any of it is on the GPU: nothing is
     * drawn until it is up again, and the scene hears a stage is not prepared
     * any more (TRSPK_BAKE_EV_GPU_RESET) -- only when baked data was really
     * released (d3d9_release_default_pool, by this Reset or a failed one
     * before it). A Reset with no world built yet loses nothing of it. */
    if( renderer->baked_lost )
    {
        /* The module forgets every zone buffer's name now (it does not delete
         * them: their buffers went before the Reset) and bakes every zone
         * again into buffers made anew. */
        d3d9_zone_buffers_forget(renderer);
        trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_GPU_RESET);
        renderer->stage_prepared_said = false;
        renderer->baked_lost = false;
    }
    return true;
}

/* Is the window in its modal move/size loop (the user dragging an edge)?
 * Asked of the window's own thread, so the renderer needs no message hook. */
static bool
d3d9_in_size_move(HWND hwnd)
{
    GUITHREADINFO info;
    memset(&info, 0, sizeof(info));
    info.cbSize = sizeof(info);
    if( !hwnd || !GetGUIThreadInfo(GetWindowThreadProcessId(hwnd, NULL), &info) )
        return false;
    return (info.flags & GUI_INMOVESIZE) != 0u;
}

static bool
d3d9_device_ready(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    int width;
    int height;
    HRESULT cooperative;
    bool size_changed;

    assert(renderer);
    if( !renderer->device || renderer->scene_active )
        return renderer && renderer->device && renderer->scene_active;
    if( !d3d9_read_client_size(renderer, &width, &height) || width <= 0 || height <= 0 )
        return false;

    size_changed = width != renderer->client_w || height != renderer->client_h;
    cooperative = IDirect3DDevice9_TestCooperativeLevel(renderer->device);
    if( cooperative == D3DERR_DEVICELOST )
    {
        renderer->reset_pending = true;
        return false;
    }
    if( cooperative != D3D_OK && cooperative != D3DERR_DEVICENOTRESET )
    {
        d3d9_log_hr("TestCooperativeLevel", cooperative);
        return false;
    }
    /*
     * A resize DRAG sends a size message for every few pixels; a Reset per
     * message released the world's buffers each time (review 2, finding 5:
     * the loading box flickered for the whole drag). While the drag lasts the
     * back buffer keeps its size and Present stretches it over the new client
     * area; the one Reset comes on the first frame after the drag ends. A
     * lost device (DEVICENOTRESET) or a Reset already owed is never deferred.
     */
    if( size_changed && !renderer->reset_pending && cooperative == D3D_OK && renderer->client_w > 0 &&
        renderer->client_h > 0 && d3d9_in_size_move(renderer->hwnd) )
    {
        renderer->deferred_w = width;
        renderer->deferred_h = height;
        d3d9_update_letterbox(renderer);
        return true;
    }
    renderer->deferred_w = 0;
    renderer->deferred_h = 0;
    if( size_changed || renderer->reset_pending || cooperative == D3DERR_DEVICENOTRESET )
        return d3d9_reset_device(renderer, width, height);

    d3d9_update_letterbox(renderer);
    return true;
}

static bool
d3d9_begin_frame_scene(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    HRESULT hr;
    D3DRECT logical_rect;
    if( !d3d9_device_ready(renderer) )
        return false;

    renderer->frame_in_offscreen = false;
    if( renderer->offscreen_wanted && !d3d9_bind_offscreen(renderer) )
        return false;
    IDirect3DDevice9_Clear(
        renderer->device, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0u);
    if( renderer->lb_w > 0 && renderer->lb_h > 0 )
    {
        logical_rect.x1 = renderer->lb_x;
        logical_rect.y1 = renderer->lb_y;
        logical_rect.x2 = renderer->lb_x + renderer->lb_w;
        logical_rect.y2 = renderer->lb_y + renderer->lb_h;
        IDirect3DDevice9_Clear(
            renderer->device,
            1u,
            &logical_rect,
            D3DCLEAR_TARGET,
            (D3DCOLOR)TORIRS_D3D9_BG,
            1.0f,
            0u);
    }
    hr = IDirect3DDevice9_BeginScene(renderer->device);
    if( FAILED(hr) )
    {
        d3d9_log_hr("BeginScene", hr);
        d3d9_unbind_offscreen(renderer);
        return false;
    }
    renderer->scene_active = true;
    return true;
}

static void
d3d9_end_frame_scene(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    HRESULT hr;
    assert(renderer);
    if( !renderer->device || !renderer->scene_active )
        return;
    hr = IDirect3DDevice9_EndScene(renderer->device);
    renderer->scene_active = false;
    if( FAILED(hr) )
        d3d9_log_hr("EndScene", hr);
    if( renderer->offscreen_bound )
        d3d9_resolve_offscreen(renderer);
}

static uint32_t
d3d9_ui_normalize_argb(uint32_t pixel)
{
    uint32_t rgb = pixel & 0x00ffffffu;
    uint32_t alpha = pixel >> 24;
    if( alpha == 0u && rgb != 0u )
        alpha = 255u;
    return rgb | (alpha << 24);
}

static void
d3d9_ui_rotmask_release_slot(struct D3D9UIRotmaskSlot* slot)
{
    if( !slot )
        return;
    if( slot->source_texture )
        IDirect3DTexture9_Release(slot->source_texture);
    if( slot->mask_texture )
        IDirect3DTexture9_Release(slot->mask_texture);
    memset(slot, 0, sizeof(*slot));
}

static void
d3d9_ui_rotmask_invalidate(struct ToriPlatformWin32_Renderer_D3D9* renderer, int scene_id)
{
    uint32_t i;
    if( scene_id <= 0 )
        return;
    assert(renderer);
    for( i = 0u; i < renderer->ui_rotmask_count; i++ )
    {
        struct D3D9UIRotmaskSlot* slot = &renderer->ui_rotmasks[i];
        if( slot->used &&
            (slot->scene_id == scene_id || slot->mask_scene_id == scene_id) )
            d3d9_ui_rotmask_release_slot(slot);
    }
}

static int
d3d9_ui_sprite_slot_index(struct ToriPlatformWin32_Renderer_D3D9* renderer, int scene_id, bool create)
{
    int free_index = -1;
    int i;
    for( i = 0; i < D3D9_UI_SPRITE_CAP; i++ )
    {
        if( renderer->ui_sprite_slots[i].scene_id == scene_id )
            return i;
        if( free_index < 0 && renderer->ui_sprite_slots[i].scene_id <= 0 )
            free_index = i;
    }
    if( !create )
        return -1;
    if( free_index < 0 )
    {
        renderer->ui_sprite_sheet_full = true;
        return -1;
    }
    renderer->ui_sprite_slots[free_index].scene_id = scene_id;
    renderer->ui_sprite_slots[free_index].count = 0;
    ToriMem_Free(ToriMem_Renderer(), renderer->ui_sprite_slots[free_index].uvs);
    ToriMem_Free(ToriMem_Renderer(), renderer->ui_sprite_slots[free_index].loaded);
    /* A slot being handed to a different scene id keeps none of the old
     * one's atlas tiles: they belong to whatever sprite used to live here,
     * and reusing them would overwrite it. */
    ToriMem_Free(ToriMem_Renderer(), renderer->ui_sprite_slots[free_index].tiles);
    renderer->ui_sprite_slots[free_index].uvs = NULL;
    renderer->ui_sprite_slots[free_index].loaded = NULL;
    renderer->ui_sprite_slots[free_index].tiles = NULL;
    return free_index;
}

static void
d3d9_ui_sprite_invalidate(struct ToriPlatformWin32_Renderer_D3D9* renderer, int scene_id)
{
    int slot_index;
    uint32_t i;
    slot_index = d3d9_ui_sprite_slot_index(renderer, scene_id, false);
    if( slot_index >= 0 )
    {
        struct D3D9UISpriteSlot* slot = &renderer->ui_sprite_slots[slot_index];

        /*
         * Mark the pixels stale; keep the slot and its tiles.
         *
         * Freeing them here is what made a replaced sprite consume a fresh
         * atlas tile on every upload. The next draw re-uploads into the tile
         * this slot already owns whenever the size is unchanged, which for a
         * sprite being replaced in place it always is.
         */
        if( slot->loaded )
            memset(slot->loaded, 0, (size_t)slot->count * sizeof(*slot->loaded));
    }
    for( i = 0u; i < D3D9_UI_VARIANT_CAP; i++ )
        if( renderer->ui_variants[i].valid &&
            renderer->ui_variants[i].scene_id == scene_id )
            renderer->ui_variants[i].valid = false;
    d3d9_ui_rotmask_invalidate(renderer, scene_id);
}

static bool
d3d9_ui_upload_sprite_pixels(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const uint32_t* source,
    int width,
    int height,
    struct D3D9UISpriteTile* tile_io,
    float out_uv[4])
{
    struct TRSPK_AtlasTile tile;
    uint32_t* argb;
    uint32_t padded_width;
    uint32_t padded_height;
    int x;
    int y;
    bool inserted;
    if( width <= 0 || height <= 0 ||
        !trspk_atlas_is_initialized(&renderer->ui_sprite_atlas) ||
        renderer->ui_sprite_atlas.width < 3u ||
        renderer->ui_sprite_atlas.height < 3u ||
        (uint32_t)width > renderer->ui_sprite_atlas.width - 2u ||
        (uint32_t)height > renderer->ui_sprite_atlas.height - 2u )
        return false;
    assert(source);
    padded_width = (uint32_t)width + 2u;
    padded_height = (uint32_t)height + 2u;
    argb = (uint32_t*)ToriMem_Alloc(
        ToriMem_Renderer(), (size_t)padded_width * (size_t)padded_height * sizeof(*argb));
    assert(argb);
    /* Linear filtering reaches half a texel beyond an enlarged quad's first
     * and last source pixels.  Keep that footprint inside this sprite rather
     * than letting it sample the next tightly packed atlas entry.  Repeating
     * the edge matches a dedicated texture using CLAMP_TO_EDGE. */
    for( y = 0; y < (int)padded_height; y++ )
    {
        int source_y = d3d9_clampi(y - 1, 0, height - 1);
        for( x = 0; x < (int)padded_width; x++ )
        {
            int source_x = d3d9_clampi(x - 1, 0, width - 1);
            argb[(size_t)y * padded_width + (uint32_t)x] =
                d3d9_ui_normalize_argb(
                    source[(size_t)source_y * (size_t)width + (size_t)source_x]);
        }
    }
    /*
     * Reuse the tile this sprite already holds when the replacement is the
     * same size, and only ask the packer for a new one otherwise. Without
     * this a sprite replaced every frame walks the sheet until inserts fail
     * and it silently stops drawing.
     */
    if( tile_io && tile_io->valid && tile_io->w == padded_width &&
        tile_io->h == padded_height )
    {
        inserted = trspk_atlas_update_rect(
            &renderer->ui_sprite_atlas,
            tile_io->x,
            tile_io->y,
            (const uint8_t*)argb,
            padded_width * 4u,
            padded_width,
            padded_height);
        tile.x = tile_io->x;
        tile.y = tile_io->y;
    }
    else
    {
        inserted = trspk_atlas_binpack_insert(
            &renderer->ui_sprite_atlas,
            (const uint8_t*)argb,
            padded_width * 4u,
            padded_width,
            padded_height,
            &tile);
    }
    ToriMem_Free(ToriMem_Renderer(), argb);
    if( !inserted )
    {
        renderer->ui_sprite_sheet_full = true;
        return false;
    }
    if( tile_io )
    {
        tile_io->x = tile.x;
        tile_io->y = tile.y;
        tile_io->w = padded_width;
        tile_io->h = padded_height;
        tile_io->valid = 1u;
    }
    out_uv[0] = (float)(tile.x + 1u) / (float)renderer->ui_sprite_atlas.width;
    out_uv[1] = (float)(tile.y + 1u) / (float)renderer->ui_sprite_atlas.height;
    out_uv[2] =
        (float)(tile.x + 1u + (uint32_t)width) /
        (float)renderer->ui_sprite_atlas.width;
    out_uv[3] =
        (float)(tile.y + 1u + (uint32_t)height) /
        (float)renderer->ui_sprite_atlas.height;
    return true;
}

static bool
d3d9_ui_sprite_ensure_base(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int scene_id,
    int atlas_index,
    struct ToriDraw_Sprite** out_sprite,
    float out_uv[4])
{
    struct ToriDraw_Sprite** sprites;
    struct ToriDraw_Sprite* sprite;
    struct D3D9UISpriteSlot* slot;
    int count = 0;
    int slot_index;
    if( !renderer->scene || scene_id <= 0 )
        return false;
    sprites = ToriDraw_SceneSpriteGet(renderer->scene, scene_id, &count);
    if( !sprites || atlas_index < 0 || atlas_index >= count )
        return false;
    sprite = sprites[atlas_index];
    if( !sprite || !sprite->pixels_argb || sprite->width <= 0 || sprite->height <= 0 )
        return false;
    slot_index = d3d9_ui_sprite_slot_index(renderer, scene_id, true);
    if( slot_index < 0 )
        return false;
    slot = &renderer->ui_sprite_slots[slot_index];
    if( slot->count != count || !slot->tiles )
    {
        float* uvs = (float*)ToriMem_Calloc(ToriMem_Renderer(), (size_t)count * 4u, sizeof(float));
        uint8_t* loaded =
            (uint8_t*)ToriMem_Calloc(ToriMem_Renderer(), (size_t)count, sizeof(uint8_t));
        struct D3D9UISpriteTile* tiles = (struct D3D9UISpriteTile*)ToriMem_Calloc(
            ToriMem_Renderer(), (size_t)count, sizeof(*tiles));
        assert(uvs);
        assert(loaded);
        assert(tiles);
        ToriMem_Free(ToriMem_Renderer(), slot->uvs);
        ToriMem_Free(ToriMem_Renderer(), slot->loaded);
        ToriMem_Free(ToriMem_Renderer(), slot->tiles);
        slot->uvs = uvs;
        slot->loaded = loaded;
        slot->tiles = tiles;
        slot->count = count;
    }
    if( !slot->loaded[atlas_index] )
    {
        float uv[4];
        if( !d3d9_ui_upload_sprite_pixels(
                renderer,
                sprite->pixels_argb,
                sprite->width,
                sprite->height,
                &slot->tiles[atlas_index],
                uv) )
            return false;
        memcpy(&slot->uvs[atlas_index * 4], uv, sizeof(uv));
        slot->loaded[atlas_index] = 1u;
    }
    *out_sprite = sprite;
    memcpy(out_uv, &slot->uvs[atlas_index * 4], sizeof(float) * 4u);
    return true;
}

static struct D3D9UISpriteVariant*
d3d9_ui_sprite_variant(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Sprite* command,
    bool create)
{
    struct D3D9UISpriteVariant* free_variant = NULL;
    uint32_t i;
    for( i = 0u; i < D3D9_UI_VARIANT_CAP; i++ )
    {
        struct D3D9UISpriteVariant* variant = &renderer->ui_variants[i];
        if( !variant->valid )
        {
            if( !free_variant )
                free_variant = variant;
            continue;
        }
        if( variant->scene_id == command->scene_id &&
            variant->atlas_index == command->atlas_index &&
            variant->outline == command->outline &&
            variant->graphic_shadow == command->graphic_shadow &&
            variant->angle == command->sprite_angle_r2pi65536 &&
            variant->flip_h == command->flip_h && variant->flip_v == command->flip_v &&
            variant->if3_transform == (uint8_t)(command->if3 && !command->tiled) )
            return variant;
    }
    if( !create )
        return NULL;
    if( !free_variant )
    {
        renderer->ui_sprite_sheet_full = true;
        return NULL;
    }
    memset(free_variant, 0, sizeof(*free_variant));
    free_variant->scene_id = command->scene_id;
    free_variant->atlas_index = command->atlas_index;
    free_variant->outline = command->outline;
    free_variant->graphic_shadow = command->graphic_shadow;
    free_variant->angle = command->sprite_angle_r2pi65536;
    free_variant->flip_h = command->flip_h;
    free_variant->flip_v = command->flip_v;
    free_variant->if3_transform = (uint8_t)(command->if3 && !command->tiled);
    return free_variant;
}

static uint32_t*
d3d9_ui_clamp_sprite(
    const uint32_t* source,
    int source_width,
    int source_height,
    int offset_x,
    int offset_y,
    int width,
    int height)
{
    uint32_t* result;
    int x;
    int y;
    if( source_width <= 0 || source_height <= 0 || width <= 0 || height <= 0 )
        return NULL;
    assert(source);
    result = (uint32_t*)TORIDRAW_CALLOC((size_t)width * (size_t)height, sizeof(*result));
    assert(result);
    for( y = 0; y < source_height; y++ )
    {
        int dst_y = y + offset_y;
        if( dst_y < 0 || dst_y >= height )
            continue;
        for( x = 0; x < source_width; x++ )
        {
            int dst_x = x + offset_x;
            if( dst_x >= 0 && dst_x < width )
                result[dst_y * width + dst_x] = source[y * source_width + x];
        }
    }
    return result;
}

static bool
d3d9_ui_sprite_ensure_variant(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Sprite* command,
    struct ToriDraw_Sprite** out_sprite,
    float out_uv[4],
    int* out_offset_x,
    int* out_offset_y,
    int* out_width,
    int* out_height)
{
    struct ToriDraw_Sprite* sprite;
    struct D3D9UISpriteVariant* variant;
    float base_uv[4];
    uint32_t* pixels;
    int width;
    int height;
    int offset_x;
    int offset_y;
    int nominal_width;
    int nominal_height;
    if( !d3d9_ui_sprite_ensure_base(
            renderer, command->scene_id, command->atlas_index, &sprite, base_uv) )
        return false;
    if( command->outline <= 0 && command->graphic_shadow == 0 && !command->flip_h &&
        !command->flip_v && command->sprite_angle_r2pi65536 == 0 )
    {
        *out_sprite = sprite;
        memcpy(out_uv, base_uv, sizeof(base_uv));
        *out_offset_x = sprite->crop_x;
        *out_offset_y = sprite->crop_y;
        *out_width = sprite->width;
        *out_height = sprite->height;
        return true;
    }
    variant = d3d9_ui_sprite_variant(renderer, command, true);
    if( !variant )
        return false;
    if( variant->valid )
    {
        *out_sprite = sprite;
        out_uv[0] = variant->u0;
        out_uv[1] = variant->v0;
        out_uv[2] = variant->u1;
        out_uv[3] = variant->v1;
        *out_offset_x = variant->ox;
        *out_offset_y = variant->oy;
        *out_width = variant->width;
        *out_height = variant->height;
        return true;
    }
    width = sprite->width;
    height = sprite->height;
    offset_x = sprite->crop_x;
    offset_y = sprite->crop_y;
    nominal_width = sprite->width;
    nominal_height = sprite->height;
    pixels = (uint32_t*)TORIDRAW_MALLOC((size_t)width * (size_t)height * sizeof(*pixels));
    assert(pixels);
    memcpy(pixels, sprite->pixels_argb, (size_t)width * (size_t)height * sizeof(*pixels));
    if( command->outline > 0 )
    {
        int next_width = 0;
        int next_height = 0;
        uint32_t* next = ToriDraw_SpriteNewGraphicOutline(
            pixels, width, height, command->outline, &next_width, &next_height);
        if( next )
        {
            TORIDRAW_FREE(pixels);
            pixels = next;
            width = next_width;
            height = next_height;
        }
    }
    if( command->graphic_shadow != 0 )
    {
        int next_width = 0;
        int next_height = 0;
        uint32_t* next = ToriDraw_SpriteNewGraphicShadow(
            pixels,
            width,
            height,
            command->graphic_shadow,
            &next_width,
            &next_height);
        if( next )
        {
            TORIDRAW_FREE(pixels);
            pixels = next;
            width = next_width;
            height = next_height;
        }
    }
    if( command->if3 && !command->tiled )
    {
        ToriDraw_SpriteTransformPixels(
            &pixels, &width, &height, command->flip_h, command->flip_v, 0);
        if( offset_x != 0 || offset_y != 0 || width != nominal_width ||
            height != nominal_height )
        {
            uint32_t* next = d3d9_ui_clamp_sprite(
                pixels,
                width,
                height,
                offset_x,
                offset_y,
                nominal_width,
                nominal_height);
            if( next )
            {
                TORIDRAW_FREE(pixels);
                pixels = next;
                width = nominal_width;
                height = nominal_height;
                offset_x = 0;
                offset_y = 0;
            }
        }
        ToriDraw_SpriteTransformPixels(
            &pixels, &width, &height, 0, 0, command->sprite_angle_r2pi65536);
    }
    else
        ToriDraw_SpriteTransformPixels(
            &pixels,
            &width,
            &height,
            command->flip_h,
            command->flip_v,
            command->sprite_angle_r2pi65536);
    if( !d3d9_ui_upload_sprite_pixels(renderer, pixels, width, height, NULL, out_uv) )
    {
        TORIDRAW_FREE(pixels);
        return false;
    }
    TORIDRAW_FREE(pixels);
    variant->u0 = out_uv[0];
    variant->v0 = out_uv[1];
    variant->u1 = out_uv[2];
    variant->v1 = out_uv[3];
    variant->ox = offset_x;
    variant->oy = offset_y;
    variant->width = width;
    variant->height = height;
    variant->valid = true;
    *out_sprite = sprite;
    *out_offset_x = offset_x;
    *out_offset_y = offset_y;
    *out_width = width;
    *out_height = height;
    return true;
}

static struct D3D9UIRotmaskSlot*
d3d9_ui_rotmask_slot(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int scene_id,
    int atlas_index,
    int mask_scene_id,
    int mask_atlas_index,
    int width,
    int height,
    int source_width,
    int source_height)
{
    uint32_t free_index = UINT32_MAX;
    uint32_t i;
    for( i = 0u; i < renderer->ui_rotmask_count; i++ )
    {
        struct D3D9UIRotmaskSlot* slot = &renderer->ui_rotmasks[i];
        if( slot->used && slot->scene_id == scene_id &&
            slot->atlas_index == atlas_index && slot->mask_scene_id == mask_scene_id &&
            slot->mask_atlas_index == mask_atlas_index && slot->width == width &&
            slot->height == height && slot->source_width == source_width &&
            slot->source_height == source_height )
            return slot;
        if( free_index == UINT32_MAX && !slot->used )
            free_index = i;
    }
    if( free_index == UINT32_MAX )
    {
        if( renderer->ui_rotmask_count == renderer->ui_rotmask_capacity )
        {
            uint32_t old_capacity = renderer->ui_rotmask_capacity;
            uint32_t new_capacity = old_capacity ? old_capacity * 2u
                                                 : D3D9_UI_ROTMASK_INIT_CAP;
            struct D3D9UIRotmaskSlot* grown = (struct D3D9UIRotmaskSlot*)ToriMem_Realloc(
                ToriMem_Renderer(), renderer->ui_rotmasks, (size_t)new_capacity * sizeof(*grown));
            memset(
                grown + old_capacity,
                0,
                (size_t)(new_capacity - old_capacity) * sizeof(*grown));
            renderer->ui_rotmasks = grown;
            renderer->ui_rotmask_capacity = new_capacity;
        }
        free_index = renderer->ui_rotmask_count++;
    }
    d3d9_ui_rotmask_release_slot(&renderer->ui_rotmasks[free_index]);
    renderer->ui_rotmasks[free_index].scene_id = scene_id;
    renderer->ui_rotmasks[free_index].atlas_index = atlas_index;
    renderer->ui_rotmasks[free_index].mask_scene_id = mask_scene_id;
    renderer->ui_rotmasks[free_index].mask_atlas_index = mask_atlas_index;
    renderer->ui_rotmasks[free_index].width = width;
    renderer->ui_rotmasks[free_index].height = height;
    renderer->ui_rotmasks[free_index].source_width = source_width;
    renderer->ui_rotmasks[free_index].source_height = source_height;
    renderer->ui_rotmasks[free_index].used = true;
    return &renderer->ui_rotmasks[free_index];
}

static bool
d3d9_ui_rotmask_create_texture(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int width,
    int height,
    IDirect3DTexture9** out_texture,
    UINT* out_texture_width,
    UINT* out_texture_height,
    D3DLOCKED_RECT* out_locked,
    const char* label)
{
    UINT texture_width = d3d9_next_pow2((UINT)width);
    UINT texture_height = d3d9_next_pow2((UINT)height);
    IDirect3DTexture9* texture = NULL;
    HRESULT hr;
    assert(renderer);
    assert(out_texture);
    assert(out_texture_width);
    assert(out_texture_height);
    assert(out_locked);
    if( !renderer->device ||
        width <= 0 ||
        height <= 0 ||
        texture_width > renderer->caps.MaxTextureWidth ||
        texture_height > renderer->caps.MaxTextureHeight )
        return false;
    hr = IDirect3DDevice9_CreateTexture(
        renderer->device,
        texture_width,
        texture_height,
        1u,
        0u,
        D3DFMT_A8R8G8B8,
        D3DPOOL_MANAGED,
        &texture,
        NULL);
    if( FAILED(hr) )
    {
        d3d9_log_hr(label, hr);
        return false;
    }
    hr = IDirect3DTexture9_LockRect(texture, 0u, out_locked, NULL, 0u);
    if( FAILED(hr) )
    {
        d3d9_log_hr(label, hr);
        IDirect3DTexture9_Release(texture);
        return false;
    }
    *out_texture = texture;
    *out_texture_width = texture_width;
    *out_texture_height = texture_height;
    return true;
}

static void
d3d9_ui_record_rotmask_upload(
    struct ToriPlatformWin32_Renderer_D3D9* renderer, int width, int height)
{
    uint64_t bytes = (uint64_t)width * (uint64_t)height * 4u;
    renderer->ui_texture_upload_bytes += bytes;
    renderer->ui_texture_upload_count++;
}

/* FNV-1a over the sprite's pixel buffer and the fields the uploads read.
 * The sprites behind a rotmask slot (minimap area, compass) are rewritten in
 * place without any generation counter, so content identity is the only way
 * to tell an untouched frame from a real refresh. */
static uint32_t
d3d9_ui_rotmask_content_hash(const struct ToriDraw_Sprite* sprite)
{
    uint32_t hash = 2166136261u;
    size_t count;
    size_t i;
    assert(sprite);
    assert(sprite->pixels_argb);
    count = (size_t)sprite->width * (size_t)sprite->height;
    for( i = 0; i < count; i++ )
        hash = (hash ^ sprite->pixels_argb[i]) * 16777619u;
    hash = (hash ^ (uint32_t)sprite->crop_x) * 16777619u;
    hash = (hash ^ (uint32_t)sprite->crop_y) * 16777619u;
    hash = (hash ^ (uint32_t)sprite->width) * 16777619u;
    hash = (hash ^ (uint32_t)sprite->height) * 16777619u;
    return hash;
}

static bool
d3d9_ui_rotmask_upload_source(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct D3D9UIRotmaskSlot* slot,
    const struct ToriDraw_Sprite* sprite)
{
    IDirect3DTexture9* texture;
    UINT texture_width;
    UINT texture_height;
    D3DLOCKED_RECT locked;
    uint32_t content_hash;
    int sx;
    int sy;
    int y;
    assert(sprite);
    if( !sprite->pixels_argb )
        return false;
    assert(renderer);
    assert(slot);
    content_hash = d3d9_ui_rotmask_content_hash(sprite);
    if( slot->source_texture && slot->source_hash_valid &&
        slot->source_hash == content_hash )
        return true;
    if( slot->source_texture )
    {
        /* Content refresh (e.g. minimap floor change, world map rebake): the
         * slot's cache key (scene/atlas ids, dims) is unchanged, but the
         * sprite's pixels_argb may have been rewritten in place since the
         * texture was last uploaded, so re-copy when the content hash says
         * the pixels actually changed. */
        HRESULT hr = IDirect3DTexture9_LockRect(slot->source_texture, 0u, &locked, NULL, 0u);
        if( FAILED(hr) )
        {
            d3d9_log_hr("LockTexture(rotated sprite source refresh)", hr);
            return false;
        }
        texture = slot->source_texture;
        texture_width = slot->source_texture_width;
        texture_height = slot->source_texture_height;
    }
    else if( !d3d9_ui_rotmask_create_texture(
            renderer,
            slot->source_width,
            slot->source_height,
            &texture,
            &texture_width,
            &texture_height,
            &locked,
            "Create/LockTexture(rotated sprite source)") )
        return false;
    for( y = 0; y < (int)texture_height; y++ )
        memset((uint8_t*)locked.pBits + (size_t)y * locked.Pitch, 0,
            (size_t)texture_width * sizeof(uint32_t));
    for( sy = 0; sy < slot->source_height; sy++ )
    {
        int source_y = sprite->crop_y + sy;
        uint32_t* dst;
        if( source_y < 0 || source_y >= sprite->height )
            continue;
        dst = (uint32_t*)((uint8_t*)locked.pBits + (size_t)sy * locked.Pitch);
        for( sx = 0; sx < slot->source_width; sx++ )
        {
            int source_x = sprite->crop_x + sx;
            if( source_x >= 0 && source_x < sprite->width )
                dst[sx] = d3d9_ui_normalize_argb(
                    sprite->pixels_argb[(size_t)source_y * sprite->width + source_x]);
        }
    }
    IDirect3DTexture9_UnlockRect(texture, 0u);
    slot->source_texture = texture;
    slot->source_texture_width = texture_width;
    slot->source_texture_height = texture_height;
    slot->source_hash = content_hash;
    slot->source_hash_valid = true;
    d3d9_ui_record_rotmask_upload(
        renderer, (int)texture_width, (int)texture_height);
    return true;
}

static bool
d3d9_ui_rotmask_upload_mask(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct D3D9UIRotmaskSlot* slot,
    const struct ToriDraw_Sprite* mask)
{
    IDirect3DTexture9* texture;
    UINT texture_width;
    UINT texture_height;
    D3DLOCKED_RECT locked;
    uint32_t content_hash;
    int x;
    int y;
    assert(mask);
    if( !mask->pixels_argb )
        return false;
    assert(renderer);
    assert(slot);
    content_hash = d3d9_ui_rotmask_content_hash(mask);
    if( slot->mask_texture && slot->mask_hash_valid &&
        slot->mask_hash == content_hash )
        return true;
    if( slot->mask_texture )
    {
        HRESULT hr = IDirect3DTexture9_LockRect(slot->mask_texture, 0u, &locked, NULL, 0u);
        if( FAILED(hr) )
        {
            d3d9_log_hr("LockTexture(rotated sprite mask refresh)", hr);
            return false;
        }
        texture = slot->mask_texture;
        texture_width = slot->mask_texture_width;
        texture_height = slot->mask_texture_height;
    }
    else if( !d3d9_ui_rotmask_create_texture(
            renderer,
            slot->width,
            slot->height,
            &texture,
            &texture_width,
            &texture_height,
            &locked,
            "Create/LockTexture(rotated sprite mask)") )
        return false;
    for( y = 0; y < (int)texture_height; y++ )
        memset((uint8_t*)locked.pBits + (size_t)y * locked.Pitch, 0,
            (size_t)texture_width * sizeof(uint32_t));
    for( y = 0; y < mask->height; y++ )
    {
        int dst_y = mask->crop_y + y;
        uint32_t* dst;
        if( dst_y < 0 || dst_y >= slot->height )
            continue;
        dst = (uint32_t*)((uint8_t*)locked.pBits + (size_t)dst_y * locked.Pitch);
        for( x = 0; x < mask->width; x++ )
        {
            int dst_x = mask->crop_x + x;
            if( dst_x >= 0 && dst_x < slot->width &&
                mask->pixels_argb[(size_t)y * mask->width + x] != 0u )
                dst[dst_x] = 0xffffffffu;
        }
    }
    IDirect3DTexture9_UnlockRect(texture, 0u);
    slot->mask_texture = texture;
    slot->mask_texture_width = texture_width;
    slot->mask_texture_height = texture_height;
    slot->mask_hash = content_hash;
    slot->mask_hash_valid = true;
    d3d9_ui_record_rotmask_upload(
        renderer, (int)texture_width, (int)texture_height);
    return true;
}

static void d3d9_ui_rotated_sprite_quad(
    int dst_x,
    int dst_y,
    int dst_anchor_x,
    int dst_anchor_y,
    int src_anchor_x,
    int src_anchor_y,
    int src_width,
    int src_height,
    int rotation_r2pi2048,
    const float tile_uv[4],
    float positions[4][2],
    float uv[4][2]);

static void
d3d9_ui_draw_rotmask_native(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Sprite* command,
    const struct D3D9UIRotmaskSlot* slot,
    const RECT* scissor,
    D3DCOLOR color)
{
    static const uint8_t order[6] = { 0u, 1u, 2u, 0u, 2u, 3u };
    const float source_tile_uv[4] = {
        0.0f,
        0.0f,
        (float)slot->source_width / (float)slot->source_texture_width,
        (float)slot->source_height / (float)slot->source_texture_height,
    };
    float positions[4][2];
    float source_uv[4][2];
    struct D3D9RotmaskVertex corners[4];
    struct D3D9RotmaskVertex vertices[6];
    IDirect3DDevice9* device = renderer->device;
    DWORD mask_arg = D3DTA_TEXTURE;
    int i;
    if( !device || !slot->source_texture || !slot->mask_texture )
        return;
    assert(scissor);

    /* Draw only the forward-rotated source domain.  The destination-box
     * scissor supplied by the caller removes its overhang, so stage 0 never
     * needs atlas-unsafe clamp/border sampling outside the retained texture. */
    d3d9_ui_rotated_sprite_quad(
        command->x,
        command->y,
        command->dst_anchor_x,
        command->dst_anchor_y,
        command->src_anchor_x,
        command->src_anchor_y,
        slot->source_width,
        slot->source_height,
        command->rotation_r2pi2048,
        source_tile_uv,
        positions,
        source_uv);
    for( i = 0; i < 4; i++ )
    {
        corners[i].x = d3d9_ui_x(renderer, positions[i][0]);
        corners[i].y = d3d9_ui_y(renderer, positions[i][1]);
        corners[i].z = 0.0f;
        corners[i].rhw = 1.0f;
        corners[i].color = color;
        corners[i].source_u = source_uv[i][0];
        corners[i].source_v = source_uv[i][1];
        /* The stencil is axis aligned even though these vertices are not.
         * Equal RHW values make this an affine screen-space map; after the box
         * scissor, every surviving pixel addresses the matching mask pixel. */
        corners[i].mask_u =
            (positions[i][0] - (float)command->x) /
            (float)slot->mask_texture_width;
        corners[i].mask_v =
            (positions[i][1] - (float)command->y) /
            (float)slot->mask_texture_height;
    }
    for( i = 0; i < 6; i++ )
        vertices[i] = corners[order[i]];

    d3d9_ui_flush(renderer);
    d3d9_set_full_viewport(renderer);
    d3d9_ui_set_states(renderer);
    IDirect3DDevice9_SetFVF(device, D3D9_ROTMASK_FVF);
    IDirect3DDevice9_SetRenderState(device, D3DRS_SCISSORTESTENABLE, TRUE);
    IDirect3DDevice9_SetScissorRect(device, scissor);

    IDirect3DDevice9_SetTexture(
        device, 0u, (IDirect3DBaseTexture9*)slot->source_texture);
    IDirect3DDevice9_SetTextureStageState(device, 0u, D3DTSS_COLOROP, D3DTOP_MODULATE);
    IDirect3DDevice9_SetTextureStageState(device, 0u, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    IDirect3DDevice9_SetTextureStageState(device, 0u, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    IDirect3DDevice9_SetTextureStageState(device, 0u, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    IDirect3DDevice9_SetTextureStageState(device, 0u, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    IDirect3DDevice9_SetTextureStageState(device, 0u, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    IDirect3DDevice9_SetTextureStageState(device, 0u, D3DTSS_TEXCOORDINDEX, 0u);
    d3d9_set_ui_sampler(renderer, 0u);
    IDirect3DDevice9_SetSamplerState(device, 0u, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    IDirect3DDevice9_SetSamplerState(device, 0u, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetSamplerState(device, 0u, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);

    if( !command->mask_keep_opaque )
        mask_arg |= D3DTA_COMPLEMENT;
    IDirect3DDevice9_SetTexture(
        device, 1u, (IDirect3DBaseTexture9*)slot->mask_texture);
    IDirect3DDevice9_SetTextureStageState(device, 1u, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    IDirect3DDevice9_SetTextureStageState(device, 1u, D3DTSS_COLORARG1, D3DTA_CURRENT);
    IDirect3DDevice9_SetTextureStageState(device, 1u, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    IDirect3DDevice9_SetTextureStageState(device, 1u, D3DTSS_ALPHAARG1, D3DTA_CURRENT);
    IDirect3DDevice9_SetTextureStageState(device, 1u, D3DTSS_ALPHAARG2, mask_arg);
    IDirect3DDevice9_SetTextureStageState(device, 1u, D3DTSS_TEXCOORDINDEX, 1u);
    IDirect3DDevice9_SetTextureStageState(
        device, 1u, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    d3d9_set_ui_sampler(renderer, 1u);
    IDirect3DDevice9_SetSamplerState(device, 1u, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    IDirect3DDevice9_SetSamplerState(device, 1u, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetSamplerState(device, 1u, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetTextureStageState(device, 2u, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DDevice9_SetTextureStageState(device, 2u, D3DTSS_ALPHAOP, D3DTOP_DISABLE);

    IDirect3DDevice9_DrawPrimitiveUP(
        device, D3DPT_TRIANGLELIST, 2u, vertices, (UINT)sizeof(vertices[0]));

    /* Do not leave device-owned references to slots that an unload event can
     * release before the next draw.  The normal 2D batch re-establishes every
     * state it consumes when it next flushes. */
    IDirect3DDevice9_SetTexture(device, 1u, NULL);
    IDirect3DDevice9_SetTextureStageState(device, 1u, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DDevice9_SetTextureStageState(device, 1u, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    IDirect3DDevice9_SetTexture(device, 0u, NULL);
    IDirect3DDevice9_SetSamplerState(device, 0u, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetSamplerState(device, 0u, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    d3d9_ui_set_states(renderer);
}

/* The software rotated blit inverse-maps an axis-aligned destination box and
 * skips pixels whose source coordinate falls outside the sprite.  Mapping the
 * whole box as one atlas-textured quad cannot express that skip: its corner
 * UVs leave the tile and point sampling then reads neighboring atlas entries.
 *
 * The inverse map's valid domain is the forward-rotated source rectangle.
 * Draw that rectangle and scissor it to the destination box instead.  The
 * half-pixel terms are the algebraic inverse of trspk_sprite_local_to_uv(), so
 * identity rotation still maps [dst_x,dst_x+w) exactly to [u0,u1). */
static void
d3d9_ui_rotated_sprite_quad(
    int dst_x,
    int dst_y,
    int dst_anchor_x,
    int dst_anchor_y,
    int src_anchor_x,
    int src_anchor_y,
    int src_width,
    int src_height,
    int rotation_r2pi2048,
    const float tile_uv[4],
    float positions[4][2],
    float uv[4][2])
{
    const float source_corners[4][2] = {
        { -0.5f, -0.5f },
        { (float)src_width - 0.5f, -0.5f },
        { (float)src_width - 0.5f, (float)src_height - 0.5f },
        { -0.5f, (float)src_height - 0.5f },
    };
    const int angle = ToriDraw_NormalizeAngle(rotation_r2pi2048);
    const float cosine = (float)ToriDraw_Cos(angle) / 65536.0f;
    const float sine = (float)ToriDraw_Sin(angle) / 65536.0f;
    int i;
    for( i = 0; i < 4; i++ )
    {
        float rel_x = source_corners[i][0] - (float)src_anchor_x;
        float rel_y = source_corners[i][1] - (float)src_anchor_y;
        positions[i][0] = (float)dst_x + 0.5f + (float)dst_anchor_x +
            rel_x * cosine - rel_y * sine;
        positions[i][1] = (float)dst_y + 0.5f + (float)dst_anchor_y +
            rel_x * sine + rel_y * cosine;
    }
    uv[0][0] = tile_uv[0];
    uv[0][1] = tile_uv[1];
    uv[1][0] = tile_uv[2];
    uv[1][1] = tile_uv[1];
    uv[2][0] = tile_uv[2];
    uv[2][1] = tile_uv[3];
    uv[3][0] = tile_uv[0];
    uv[3][1] = tile_uv[3];
}

/*
 * Start the UI sprite sheet over, after it ran out on the sprite being drawn.
 *
 * The sheet only ever grew. A slot keeps its scene id for the life of the
 * renderer, the bin-pack allocator has no per-tile free, and a sprite put
 * back under its id at another size takes a new tile and strands the old
 * one. So a client that keeps drawing new pictures -- the editor's Gallery
 * paging through records, its thumbnails re-rendered at S/M/L/XL/XXL under
 * the same ids, an obj icon per item browsed -- eventually fills it, and from
 * then on every sprite not already resident drew nothing, for the rest of
 * the session.
 *
 * Every tile is lazily uploaded from the scene on its first draw, so the
 * sheet can be emptied at any point: the quads already queued are drawn
 * first (they sample the old tiles), then every slot and variant is
 * forgotten and the next draw of each re-uploads it. At most once a 2D
 * pass, so a pass that does not fit even in an empty sheet evicts nothing
 * more than once.
 */
static bool
d3d9_ui_sprite_sheet_restart(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    int i;
    uint32_t v;

    assert(renderer);
    if( !renderer->ui_sprite_sheet_full || renderer->ui_sprite_sheet_restarted )
        return false;
    d3d9_ui_flush(renderer);
    trspk_atlas_binpack_reset(&renderer->ui_sprite_atlas);
    for( i = 0; i < D3D9_UI_SPRITE_CAP; i++ )
    {
        struct D3D9UISpriteSlot* slot = &renderer->ui_sprite_slots[i];
        ToriMem_Free(ToriMem_Renderer(), slot->uvs);
        ToriMem_Free(ToriMem_Renderer(), slot->loaded);
        ToriMem_Free(ToriMem_Renderer(), slot->tiles);
        memset(slot, 0, sizeof(*slot));
    }
    for( v = 0u; v < D3D9_UI_VARIANT_CAP; v++ )
        renderer->ui_variants[v].valid = false;
    renderer->ui_sprite_sheet_full = false;
    renderer->ui_sprite_sheet_restarted = true;
    if( renderer->ui_sprite_sheet_restarts++ == 0u )
        fprintf(stderr, "d3d9: the UI sprite sheet filled; started it over (it refills as sprites are drawn)\n");
    return true;
}

static void
d3d9_ui_draw_sprite(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Sprite* command)
{
    struct ToriDraw_Sprite* sprite = NULL;
    RECT scissor;
    const RECT* scissor_ptr;
    float uv[4];
    int width;
    int height;
    int offset_x;
    int offset_y;
    int alpha;
    D3DCOLOR color;
    if( !renderer->in2d || !renderer->scene || command->scene_id <= 0 )
        return;
    if( !d3d9_ui_scissor_rect(
            renderer,
            command->scissor_x,
            command->scissor_y,
            command->scissor_w,
            command->scissor_h,
            &scissor) )
        return;
    scissor_ptr = &scissor;
    alpha = d3d9_clampi(255 - command->trans, 0, 255);
    color = D3DCOLOR_ARGB(alpha, 255, 255, 255);
    if( command->rotated && command->mask_scene_id > 0 )
    {
        struct ToriDraw_Sprite** sprites;
        struct ToriDraw_Sprite** masks;
        struct ToriDraw_Sprite* mask;
        struct D3D9UIRotmaskSlot* slot;
        RECT box_scissor;
        int sprite_count = 0;
        int mask_count = 0;
        int dst_width;
        int dst_height;
        int source_width;
        int source_height;
        sprites = ToriDraw_SceneSpriteGet(renderer->scene, command->scene_id, &sprite_count);
        masks = ToriDraw_SceneSpriteGet(renderer->scene, command->mask_scene_id, &mask_count);
        if( !sprites || !masks || command->atlas_index < 0 ||
            command->atlas_index >= sprite_count || command->mask_atlas_index < 0 ||
            command->mask_atlas_index >= mask_count )
            return;
        sprite = sprites[command->atlas_index];
        mask = masks[command->mask_atlas_index];
        if( !sprite || !mask || !sprite->pixels_argb || !mask->pixels_argb )
            return;
        dst_width = command->w > 0 ? command->w : sprite->width;
        dst_height = command->h > 0 ? command->h : sprite->height;
        source_width = sprite->crop_width > 0 ? sprite->crop_width : sprite->width;
        source_height = sprite->crop_height > 0 ? sprite->crop_height : sprite->height;
        if( dst_width <= 0 || dst_height <= 0 || source_width <= 0 ||
            source_height <= 0 ||
            !d3d9_ui_intersect_scissor_rect(
                renderer,
                command->scissor_x,
                command->scissor_y,
                command->scissor_w,
                command->scissor_h,
                command->x,
                command->y,
                dst_width,
                dst_height,
                &box_scissor) )
            return;
        slot = d3d9_ui_rotmask_slot(
            renderer,
            command->scene_id,
            command->atlas_index,
            command->mask_scene_id,
            command->mask_atlas_index,
            dst_width,
            dst_height,
            source_width,
            source_height);
        if( slot && d3d9_ui_rotmask_upload_source(renderer, slot, sprite) &&
            d3d9_ui_rotmask_upload_mask(renderer, slot, mask) )
            d3d9_ui_draw_rotmask_native(
                renderer, command, slot, &box_scissor, color);
        return;
    }
    renderer->ui_sprite_sheet_full = false;
    if( !d3d9_ui_sprite_ensure_variant(
            renderer,
            command,
            &sprite,
            uv,
            &offset_x,
            &offset_y,
            &width,
            &height) &&
        (!d3d9_ui_sprite_sheet_restart(renderer) ||
         !d3d9_ui_sprite_ensure_variant(
             renderer,
             command,
             &sprite,
             uv,
             &offset_x,
             &offset_y,
             &width,
             &height)) )
        return;
    if( command->rotated )
    {
        RECT box_scissor;
        float positions[4][2];
        float rotated_uv[4][2];
        int dst_width = command->w > 0 ? command->w : width;
        int dst_height = command->h > 0 ? command->h : height;
        int src_width = sprite->crop_width > 0 ? sprite->crop_width : sprite->width;
        int src_height = sprite->crop_height > 0 ? sprite->crop_height : sprite->height;
        if( dst_width <= 0 || dst_height <= 0 || src_width <= 0 || src_height <= 0 ||
            !d3d9_ui_intersect_scissor_rect(
                renderer,
                command->scissor_x,
                command->scissor_y,
                command->scissor_w,
                command->scissor_h,
                command->x,
                command->y,
                dst_width,
                dst_height,
                &box_scissor) )
            return;
        d3d9_ui_rotated_sprite_quad(
            command->x,
            command->y,
            command->dst_anchor_x,
            command->dst_anchor_y,
            command->src_anchor_x,
            command->src_anchor_y,
            src_width,
            src_height,
            command->rotation_r2pi2048,
            uv,
            positions,
            rotated_uv);
        d3d9_ui_append_quad_vertices(
            renderer,
            renderer->ui_sprite_atlas_texture,
            true,
            &box_scissor,
            positions,
            rotated_uv,
            color);
        return;
    }
    if( command->tiled )
    {
        RECT tile_scissor;
        int tile_width = width > 0 ? width : 1;
        int tile_height = height > 0 ? height : 1;
        int dst_width = command->w > 0 ? command->w : tile_width;
        int dst_height = command->h > 0 ? command->h : tile_height;
        int start_x;
        int start_y;
        int x;
        int y;
        if( !d3d9_ui_intersect_scissor_rect(
                renderer,
                command->scissor_x,
                command->scissor_y,
                command->scissor_w,
                command->scissor_h,
                command->x,
                command->y,
                dst_width,
                dst_height,
                &tile_scissor) )
            return;
        trspk_sprite_tile_phase_origin(
            command->x,
            command->y,
            command->x + sprite->crop_x,
            command->y + sprite->crop_y,
            tile_width,
            tile_height,
            &start_x,
            &start_y);
        for( y = start_y; y < command->y + dst_height; y += tile_height )
            for( x = start_x; x < command->x + dst_width; x += tile_width )
                d3d9_ui_append_quad(
                    renderer,
                    renderer->ui_sprite_atlas_texture,
                    true,
                    &tile_scissor,
                    (float)x,
                    (float)y,
                    (float)(x + tile_width),
                    (float)(y + tile_height),
                    uv[0],
                    uv[1],
                    uv[2],
                    uv[3],
                    color);
        return;
    }
    if( command->if3 )
    {
        RECT box_scissor;
        int nominal_width = sprite->width > 0 ? sprite->width : (width > 0 ? width : 1);
        int nominal_height = sprite->height > 0 ? sprite->height : (height > 0 ? height : 1);
        int box_width = command->w > 0 ? command->w : nominal_width;
        int box_height = command->h > 0 ? command->h : nominal_height;
        float scale_x = (float)box_width / (float)nominal_width;
        float scale_y = (float)box_height / (float)nominal_height;
        float x0 = (float)command->x + offset_x * scale_x;
        float y0 = (float)command->y + offset_y * scale_y;
        if( !d3d9_ui_intersect_scissor_rect(
                renderer,
                command->scissor_x,
                command->scissor_y,
                command->scissor_w,
                command->scissor_h,
                command->x,
                command->y,
                box_width,
                box_height,
                &box_scissor) )
            return;
        d3d9_ui_append_quad(
            renderer,
            renderer->ui_sprite_atlas_texture,
            true,
            &box_scissor,
            x0,
            y0,
            x0 + width * scale_x,
            y0 + height * scale_y,
            uv[0],
            uv[1],
            uv[2],
            uv[3],
            color);
        return;
    }
    d3d9_ui_append_quad(
        renderer,
        renderer->ui_sprite_atlas_texture,
        true,
        scissor_ptr,
        (float)(command->x + offset_x),
        (float)(command->y + offset_y),
        (float)(command->x + offset_x + width),
        (float)(command->y + offset_y + height),
        uv[0],
        uv[1],
        uv[2],
        uv[3],
        color);
}

static void
d3d9_ui_draw_clear_rect(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_ClearRect* command)
{
    RECT scissor;
    if( !renderer->in2d || command->w <= 0 || command->h <= 0 ||
        !d3d9_ui_scissor_rect(
            renderer, 0, 0, renderer->width, renderer->height, &scissor) )
        return;
    d3d9_ui_append_quad(
        renderer,
        NULL,
        false,
        &scissor,
        (float)command->x,
        (float)command->y,
        (float)(command->x + command->w),
        (float)(command->y + command->h),
        0.0f,
        0.0f,
        0.0f,
        0.0f,
        (D3DCOLOR)TORIRS_D3D9_BG);
}

static void
d3d9_ui_draw_fill_rect(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_FillRect* command)
{
    RECT scissor;
    D3DCOLOR color;
    if( !renderer->in2d || command->w <= 0 || command->h <= 0 ||
        !d3d9_ui_scissor_rect(
            renderer,
            command->scissor_x,
            command->scissor_y,
            command->scissor_w,
            command->scissor_h,
            &scissor) )
        return;
    color = (D3DCOLOR)(uint32_t)command->argb;
    if( command->filled )
    {
        d3d9_ui_append_quad(
            renderer,
            NULL,
            false,
            &scissor,
            (float)command->x,
            (float)command->y,
            (float)(command->x + command->w),
            (float)(command->y + command->h),
            0.0f,
            0.0f,
            0.0f,
            0.0f,
            color);
        return;
    }
    d3d9_ui_append_quad(
        renderer, NULL, false, &scissor, (float)command->x, (float)command->y,
        (float)(command->x + command->w), (float)(command->y + 1), 0, 0, 0, 0, color);
    if( command->h > 1 )
        d3d9_ui_append_quad(
            renderer, NULL, false, &scissor, (float)command->x,
            (float)(command->y + command->h - 1), (float)(command->x + command->w),
            (float)(command->y + command->h), 0, 0, 0, 0, color);
    if( command->h > 2 )
    {
        d3d9_ui_append_quad(
            renderer, NULL, false, &scissor, (float)command->x,
            (float)(command->y + 1), (float)(command->x + 1),
            (float)(command->y + command->h - 1), 0, 0, 0, 0, color);
        if( command->w > 1 )
            d3d9_ui_append_quad(
                renderer, NULL, false, &scissor,
                (float)(command->x + command->w - 1), (float)(command->y + 1),
                (float)(command->x + command->w),
                (float)(command->y + command->h - 1), 0, 0, 0, 0, color);
    }
}

/* ---- filled polygon ------------------------------------------------------
 *
 * The shared decomposition (render/torirs_polygon.c) turns the run into
 * horizontal spans and each is one untextured quad in the UI batch -- the
 * same geometry gl3, the GLES/WebGL UI paths and soft3d draw, so a tile wash
 * or a plugin polygon covers the same pixels here as everywhere else. Before
 * this the run was dropped, so every tile wash and every filled plugin
 * polygon was missing on this backend while its outline drew. */
struct d3d9_span_ctx
{
    struct ToriPlatformWin32_Renderer_D3D9* renderer;
    RECT scissor;
    D3DCOLOR color;
};

static void
d3d9_polygon_span(
    void* user_data,
    int x,
    int y,
    int count)
{
    struct d3d9_span_ctx* ctx = user_data;
    if( count <= 0 )
        return;
    d3d9_ui_append_quad(
        ctx->renderer,
        NULL,
        false,
        &ctx->scissor,
        (float)x,
        (float)y,
        (float)(x + count),
        (float)(y + 1),
        0.0f,
        0.0f,
        0.0f,
        0.0f,
        ctx->color);
}

static void
d3d9_ui_polygon_end(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct d3d9_span_ctx ctx;
    int const sx = renderer->polygon.scissor_w > 0 ? renderer->polygon.scissor_x : 0;
    int const sy = renderer->polygon.scissor_h > 0 ? renderer->polygon.scissor_y : 0;
    int const sw = renderer->polygon.scissor_w > 0 ? renderer->polygon.scissor_w : renderer->width;
    int const sh = renderer->polygon.scissor_h > 0 ? renderer->polygon.scissor_h : renderer->height;
    int alpha;

    if( !renderer->polygon_open )
        return;
    renderer->polygon_open = 0;
    if( !renderer->in2d || !d3d9_ui_scissor_rect(renderer, sx, sy, sw, sh, &ctx.scissor) )
        return;
    /* `trans` is the sprite path's sense: 0 opaque, 255 invisible. */
    alpha = 255 - (renderer->polygon.trans & 0xFF);
    ctx.color = (D3DCOLOR)(((uint32_t)alpha << 24) | ((uint32_t)renderer->polygon.argb & 0xFFFFFFu));
    ctx.renderer = renderer;
    ToriRS_PolygonFillConvex(
        renderer->polygon_x,
        renderer->polygon_y,
        renderer->polygon_count,
        sx,
        sy,
        sw,
        sh,
        d3d9_polygon_span,
        &ctx);
}

static void
d3d9_ui_draw_line(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Line* command)
{
    RECT scissor;
    float positions[4][2];
    float dx;
    float dy;
    float length;
    float half;
    float px;
    float py;
    float x0;
    float y0;
    float x1;
    float y1;
    int thickness;
    if( !renderer->in2d ||
        !d3d9_ui_scissor_rect(
            renderer,
            command->scissor_x,
            command->scissor_y,
            command->scissor_w,
            command->scissor_h,
            &scissor) )
        return;
    thickness = command->line_width > 0 ? command->line_width : 1;
    x0 = (float)command->x;
    y0 = (float)(command->line_direction ? command->y + command->h : command->y);
    x1 = (float)(command->x + command->w);
    y1 = (float)(command->line_direction ? command->y : command->y + command->h);
    dx = x1 - x0;
    dy = y1 - y0;
    length = sqrtf(dx * dx + dy * dy);
    half = (float)thickness * 0.5f;
    if( length <= 0.0001f )
    {
        d3d9_ui_append_quad(
            renderer, NULL, false, &scissor, x0 - half, y0 - half, x0 + half,
            y0 + half, 0, 0, 0, 0, (D3DCOLOR)(uint32_t)command->argb);
        return;
    }
    px = -dy * half / length;
    py = dx * half / length;
    positions[0][0] = x0 + px;
    positions[0][1] = y0 + py;
    positions[1][0] = x1 + px;
    positions[1][1] = y1 + py;
    positions[2][0] = x1 - px;
    positions[2][1] = y1 - py;
    positions[3][0] = x0 - px;
    positions[3][1] = y0 - py;
    d3d9_ui_append_quad_vertices(
        renderer,
        NULL,
        false,
        &scissor,
        positions,
        NULL,
        (D3DCOLOR)(uint32_t)command->argb);
}

static int
d3d9_ui_font_slot_index(struct ToriPlatformWin32_Renderer_D3D9* renderer, int font_id, bool create)
{
    int free_index = -1;
    int i;
    if( font_id < 0 )
        return -1;
    for( i = 0; i < D3D9_UI_FONT_CAP; i++ )
    {
        if( renderer->ui_fonts[i].font_id == font_id )
            return i;
        if( free_index < 0 && renderer->ui_fonts[i].font_id < 0 )
            free_index = i;
    }
    if( !create || free_index < 0 )
        return -1;
    renderer->ui_fonts[free_index].font_id = font_id;
    renderer->ui_fonts[free_index].font = NULL;
    renderer->ui_fonts[free_index].baked = false;
    return free_index;
}

static void
d3d9_ui_font_release_slot(struct D3D9UIFontSlot* slot)
{
    if( slot->texture )
        IDirect3DTexture9_Release(slot->texture);
    slot->texture = NULL;
    slot->texture_width = 0u;
    slot->texture_height = 0u;
    slot->atlas_width = 0;
    slot->atlas_height = 0;
    slot->baked = false;
    memset(slot->glyph_uv, 0, sizeof(slot->glyph_uv));
}

static bool
d3d9_ui_bake_font(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct D3D9UIFontSlot* slot)
{
    struct ToriDraw_Font* font;
    uint32_t* pixels;
    D3DLOCKED_RECT locked;
    UINT texture_width;
    UINT texture_height;
    HRESULT hr;
    int atlas_width = 0;
    int atlas_height = 0;
    int atlas_y = 0;
    int i;
    int y;
    assert(slot);
    if( !(font = slot->font) )
        return false;
    if( slot->baked )
        return true;
    for( i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
    {
        if( font->glyph_width[i] > atlas_width )
            atlas_width = font->glyph_width[i];
        if( font->glyph_width[i] > 0 && font->glyph_height[i] > 0 &&
            font->glyph_alpha[i] )
            atlas_height += font->glyph_height[i] + 2;
    }
    if( atlas_width <= 0 || atlas_height <= 0 )
        return false;
    atlas_width += 2;
    texture_width = d3d9_next_pow2((UINT)atlas_width);
    texture_height = d3d9_next_pow2((UINT)atlas_height);
    if( texture_width > renderer->caps.MaxTextureWidth ||
        texture_height > renderer->caps.MaxTextureHeight )
        return false;
    d3d9_ui_flush(renderer);
    d3d9_ui_font_release_slot(slot);
    pixels = (uint32_t*)ToriMem_Calloc(
        ToriMem_Renderer(), (size_t)texture_width * (size_t)texture_height, sizeof(*pixels));
    for( i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
    {
        int glyph_width = font->glyph_width[i];
        int glyph_height = font->glyph_height[i];
        const uint8_t* alpha = font->glyph_alpha[i];
        int x;
        if( !alpha || glyph_width <= 0 || glyph_height <= 0 )
        {
            memset(&slot->glyph_uv[i * 4], 0, 4u * sizeof(float));
            continue;
        }
        /* Give every glyph its own CLAMP_TO_EDGE footprint.  Without these
         * extruded rows, linear UI scaling blends the glyph above or below
         * across the entire quad and produces the visible horizontal streaks. */
        for( y = -1; y <= glyph_height; y++ )
        {
            int source_y = d3d9_clampi(y, 0, glyph_height - 1);
            for( x = -1; x <= glyph_width; x++ )
            {
                int source_x = d3d9_clampi(x, 0, glyph_width - 1);
                pixels[(size_t)(atlas_y + y + 1) * texture_width + (size_t)(x + 1)] =
                    ((uint32_t)alpha[
                         (size_t)source_y * (size_t)glyph_width + (size_t)source_x]
                        << 24) |
                    0x00ffffffu;
            }
        }
        slot->glyph_uv[i * 4 + 0] = 1.0f / (float)texture_width;
        slot->glyph_uv[i * 4 + 1] =
            (float)(atlas_y + 1) / (float)texture_height;
        slot->glyph_uv[i * 4 + 2] =
            (float)(glyph_width + 1) / (float)texture_width;
        slot->glyph_uv[i * 4 + 3] =
            (float)(atlas_y + glyph_height + 1) / (float)texture_height;
        atlas_y += glyph_height + 2;
    }
    hr = IDirect3DDevice9_CreateTexture(
        renderer->device,
        texture_width,
        texture_height,
        1u,
        0u,
        D3DFMT_A8R8G8B8,
        D3DPOOL_MANAGED,
        &slot->texture,
        NULL);
    if( FAILED(hr) )
    {
        d3d9_log_hr("CreateTexture(font atlas)", hr);
        ToriMem_Free(ToriMem_Renderer(), pixels);
        return false;
    }
    hr = IDirect3DTexture9_LockRect(slot->texture, 0u, &locked, NULL, 0u);
    if( FAILED(hr) )
    {
        d3d9_log_hr("LockRect(font atlas)", hr);
        ToriMem_Free(ToriMem_Renderer(), pixels);
        d3d9_ui_font_release_slot(slot);
        return false;
    }
    for( y = 0; y < (int)texture_height; y++ )
        memcpy(
            (uint8_t*)locked.pBits + (size_t)y * locked.Pitch,
            pixels + (size_t)y * texture_width,
            (size_t)texture_width * 4u);
    IDirect3DTexture9_UnlockRect(slot->texture, 0u);
    ToriMem_Free(ToriMem_Renderer(), pixels);
    slot->texture_width = texture_width;
    slot->texture_height = texture_height;
    slot->atlas_width = atlas_width;
    slot->atlas_height = atlas_height;
    slot->baked = true;
    renderer->ui_texture_upload_bytes += (uint64_t)texture_width * texture_height * 4u;
    renderer->ui_texture_upload_count++;
    return true;
}

static struct D3D9UIFontSlot*
d3d9_ui_ensure_font(struct ToriPlatformWin32_Renderer_D3D9* renderer, int font_id)
{
    int slot_index = d3d9_ui_font_slot_index(renderer, font_id, true);
    struct D3D9UIFontSlot* slot;
    if( slot_index < 0 )
        return NULL;
    slot = &renderer->ui_fonts[slot_index];
    if( !slot->font && renderer->scene )
        slot->font = ToriDraw_SceneFontGet(renderer->scene, font_id);
    if( slot->font && !slot->baked && !d3d9_ui_bake_font(renderer, slot) )
        return NULL;
    return slot;
}

struct D3D9UIFontGlyphContext
{
    struct ToriPlatformWin32_Renderer_D3D9* renderer;
    struct D3D9UIFontSlot* slot;
    RECT scissor;
    /* The command's logical scissor, which an icon's sprite command takes. */
    const struct ToriRS_RenderCommand_Font* command;
    bool shadow;
};

static void
d3d9_ui_font_glyph(
    void* opaque,
    struct ToriDraw_Font* font,
    int glyph_index,
    int x,
    int y,
    int color_rgb)
{
    struct D3D9UIFontGlyphContext* context =
        (struct D3D9UIFontGlyphContext*)opaque;
    struct D3D9UIFontSlot* slot = context->slot;
    int width;
    int height;
    D3DCOLOR color;
    (void)font;
    if( glyph_index < 0 || glyph_index >= TORIDRAW_FONT_GLYPH_COUNT )
        return;
    width = slot->font->glyph_width[glyph_index];
    height = slot->font->glyph_height[glyph_index];
    if( width <= 0 || height <= 0 )
        return;
    if( context->shadow )
        color_rgb = 0;
    color = (D3DCOLOR)(0xff000000u | ((uint32_t)color_rgb & 0x00ffffffu));
    d3d9_ui_append_quad(
        context->renderer,
        slot->texture,
        false,
        &context->scissor,
        (float)x,
        (float)y,
        (float)(x + width),
        (float)(y + height),
        slot->glyph_uv[glyph_index * 4 + 0],
        slot->glyph_uv[glyph_index * 4 + 1],
        slot->glyph_uv[glyph_index * 4 + 2],
        slot->glyph_uv[glyph_index * 4 + 3],
        color);
}

static void
d3d9_ui_draw_font_rules(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct ToriDraw_Font* font,
    const RECT* scissor,
    const char* text,
    int x,
    int y,
    bool center);

/* An `<img=N>` icon goes through the sprite path, so it shares the sprite
 * atlas and the text's scissor. The shadow passes only advance past it. */
static void
d3d9_ui_font_icon(void* opaque, struct ToriDraw_FontIcon const* icon, int x, int y)
{
    struct D3D9UIFontGlyphContext* context = (struct D3D9UIFontGlyphContext*)opaque;
    struct ToriRS_RenderCommand_Sprite command = { 0 };
    if( context->shadow )
        return;
    command.scene_id = icon->scene_id;
    command.atlas_index = icon->frame;
    command.x = x;
    command.y = y;
    command.scissor_x = context->command->scissor_x;
    command.scissor_y = context->command->scissor_y;
    command.scissor_w = context->command->scissor_w;
    command.scissor_h = context->command->scissor_h;
    d3d9_ui_draw_sprite(context->renderer, &command);
}

static void
d3d9_ui_draw_font_text(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct D3D9UIFontSlot* slot,
    const struct ToriRS_RenderCommand_Font* command,
    const RECT* scissor,
    const char* text,
    int x,
    int y,
    int color,
    bool shadow,
    bool center,
    bool plain)
{
    struct D3D9UIFontGlyphContext context;
    assert(slot);
    assert(text);
    if( !text[0] || !slot->font || !slot->baked || !slot->texture )
        return;
    context.renderer = renderer;
    context.slot = slot;
    context.scissor = *scissor;
    context.command = command;
    context.shadow = shadow;
    /* Plain text (the chrome's): every byte a glyph, no icon, no rule. */
    if( plain )
    {
        ToriDraw_FontVisitGlyphsPlain(slot->font, text, x, y, color, center, d3d9_ui_font_glyph, &context);
        return;
    }
    ToriDraw_FontVisitGlyphsStyledIcons(
        slot->font,
        text,
        x,
        y,
        color,
        center,
        d3d9_ui_font_glyph,
        d3d9_ui_font_icon,
        &context);
    if( !shadow )
        d3d9_ui_draw_font_rules(renderer, slot->font, scissor, text, x, y, center);
}

static bool
d3d9_ui_char_equal_ignore_case(char a, char b)
{
    if( a >= 'A' && a <= 'Z' )
        a = (char)(a + ('a' - 'A'));
    if( b >= 'A' && b <= 'Z' )
        b = (char)(b + ('a' - 'A'));
    return a == b;
}

static bool
d3d9_ui_font_line_break(const char* text, int* advance)
{
    assert(text);
    if( !text[0] )
        return false;
    if( text[0] == '\\' && text[1] == 'n' )
    {
        *advance = 2;
        return true;
    }
    if( text[0] == '\r' && text[1] == '\n' )
    {
        *advance = 2;
        return true;
    }
    if( text[0] == '\r' || text[0] == '\n' )
    {
        *advance = 1;
        return true;
    }
    /* Guard each successive byte before looking farther ahead.  This walker is
     * called at every byte, including a trailing "<" or "<b", so fixed-index
     * tag probes must not read past the string's terminating NUL. */
    if( text[0] == '<' && text[1] != '\0' && text[2] != '\0' &&
        d3d9_ui_char_equal_ignore_case(text[1], 'b') &&
        d3d9_ui_char_equal_ignore_case(text[2], 'r') && text[3] == '>' )
    {
        *advance = 4;
        return true;
    }
    if( text[0] == '<' && text[1] != '\0' && text[2] != '\0' && text[3] != '\0' &&
        d3d9_ui_char_equal_ignore_case(text[1], 'b') &&
        d3d9_ui_char_equal_ignore_case(text[2], 'r') && text[3] == '/' &&
        text[4] == '>' )
    {
        *advance = 5;
        return true;
    }
    return false;
}

static const char*
d3d9_ui_font_next_line(const char* text, int* length, int* advance)
{
    const char* cursor = text;
    while( cursor[0] )
    {
        if( d3d9_ui_font_line_break(cursor, advance) )
        {
            *length = (int)(cursor - text);
            return cursor;
        }
        cursor++;
    }
    *length = (int)(cursor - text);
    *advance = 0;
    return cursor;
}

static int
d3d9_ui_font_measure_range(struct ToriDraw_Font* font, const char* text, int length)
{
    char buffer[4096];
    if( length <= 0 )
        return 0;
    if( length >= (int)sizeof(buffer) )
        length = (int)sizeof(buffer) - 1;
    memcpy(buffer, text, (size_t)length);
    buffer[length] = '\0';
    return ToriDraw2D_MeasureString(font, buffer);
}

static int
d3d9_ui_font_char_advance(const struct ToriDraw_Font* font, unsigned char ch)
{
    int glyph_index;
    int advance;
    if( ch == ' ' || ch == '|' )
        glyph_index = TORIDRAW_FONT_GLYPH_COUNT;
    else
    {
        glyph_index = (unsigned char)font->charcodeset[ch];
        if( glyph_index > TORIDRAW_FONT_GLYPH_COUNT )
        {
            glyph_index = (unsigned char)font->charcodeset[(unsigned char)' '];
            if( glyph_index > TORIDRAW_FONT_GLYPH_COUNT )
                glyph_index = TORIDRAW_FONT_GLYPH_COUNT;
        }
    }
    advance = font->advance[glyph_index];
    return advance > 0 ? advance : 4;
}

static void
d3d9_ui_append_rule_quad(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const RECT* scissor,
    int x,
    int y,
    int advance,
    int rgb)
{
    d3d9_ui_append_quad(
        renderer,
        NULL,
        false,
        scissor,
        (float)x,
        (float)y,
        (float)(x + advance),
        (float)(y + 1),
        0.0f,
        0.0f,
        0.0f,
        0.0f,
        (D3DCOLOR)(0xff000000u | ((uint32_t)rgb & 0x00ffffffu)));
}

/* Underline and strikethrough: the glyph pass draws glyphs only, so the rules
 * get their own walk over the same tokens. */
static void
d3d9_ui_draw_font_rule_range(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct ToriDraw_Font* font,
    const RECT* scissor,
    const char* text,
    int length,
    int x,
    int y,
    int underline_rgb,
    int strike_rgb)
{
    int ascent = font->line_height > 0 ? font->line_height : 1;
    int underline_y = y + ascent + 1;
    int strike_y = y + (ascent * 7) / 10;
    int i = 0;
    while( i < length )
    {
        unsigned char emit_char = 0;
        int consumed = ToriDraw_FontMarkupTokenLength(text, length, i, &emit_char);
        int advance;
        if( consumed > 0 )
        {
            if( consumed == 4 && strncmp(text + i, "</u>", 4) == 0 )
                underline_rgb = -1;
            else if( consumed == 3 && strncmp(text + i, "<u>", 3) == 0 )
                underline_rgb = 0;
            else if( (consumed == 10 || consumed == 12) &&
                strncmp(text + i, "<u=", 3) == 0 )
            {
                int parsed = ToriDraw_FontParseHexColor(text + i + 3, consumed - 4);
                if( parsed >= 0 )
                    underline_rgb = parsed;
            }
            else if( consumed == 6 && strncmp(text + i, "</str>", 6) == 0 )
                strike_rgb = -1;
            else if( consumed == 5 && strncmp(text + i, "<str>", 5) == 0 )
                strike_rgb = TORIDRAW_FONT_STRIKE_DEFAULT_RGB;
            else if( (consumed == 12 || consumed == 14) &&
                strncmp(text + i, "<str=", 5) == 0 )
            {
                int parsed = ToriDraw_FontParseHexColor(text + i + 5, consumed - 6);
                if( parsed >= 0 )
                    strike_rgb = parsed;
            }
            /* An `<img=N>` icon takes its width; no rule runs under it. */
            x += ToriDraw_FontMarkupIconAdvance(text, length, i);
            i += consumed;
            if( emit_char == 0 )
                continue;
        }
        else
            emit_char = (unsigned char)text[i++];

        advance = d3d9_ui_font_char_advance(font, emit_char);
        if( advance > 0 )
        {
            if( strike_rgb >= 0 )
                d3d9_ui_append_rule_quad(
                    renderer, scissor, x, strike_y, advance, strike_rgb);
            if( underline_rgb >= 0 )
                d3d9_ui_append_rule_quad(
                    renderer, scissor, x, underline_y, advance, underline_rgb);
        }
        x += advance;
    }
}

static void
d3d9_ui_draw_font_rules(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct ToriDraw_Font* font,
    const RECT* scissor,
    const char* text,
    int x,
    int y,
    bool center)
{
    int line_step = font->line_height > 0 ? font->line_height : 1;
    const char* rest = text;
    for( ;; )
    {
        int length = 0;
        int advance = 0;
        int line_x = x;
        const char* break_at = d3d9_ui_font_next_line(rest, &length, &advance);
        if( center && length > 0 )
            line_x -= d3d9_ui_font_measure_range(font, rest, length) / 2;
        if( length > 0 )
            d3d9_ui_draw_font_rule_range(
                renderer, font, scissor, rest, length, line_x, y, -1, -1);
        if( advance == 0 )
            break;
        y += line_step;
        rest = break_at + advance;
    }
}

/* One laid-out box line, from the style it starts in: a line the box wrapped
 * onto keeps the colour, underline and strike the line before it ended in. */
static void
d3d9_ui_draw_font_box_line(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct D3D9UIFontSlot* slot,
    const struct ToriRS_RenderCommand_Font* command,
    const RECT* scissor,
    const struct ToriDraw_FontBoxLine* line,
    int dx,
    int dy,
    int color,
    bool shadow)
{
    struct D3D9UIFontGlyphContext context;
    assert(slot);
    assert(slot->font);
    assert(slot->baked);
    if( !slot->texture )
        return;
    context.renderer = renderer;
    context.slot = slot;
    context.scissor = *scissor;
    context.command = command;
    context.shadow = shadow;
    ToriDraw_FontVisitBoxLine(
        slot->font, line, dx, dy, color, d3d9_ui_font_glyph, d3d9_ui_font_icon, &context);
    if( !shadow )
        d3d9_ui_draw_font_rule_range(
            renderer,
            slot->font,
            scissor,
            line->text,
            line->len,
            line->x,
            line->y,
            line->style.underline,
            line->style.strike);
}

static void
d3d9_ui_draw_font(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Font* command)
{
    struct D3D9UIFontSlot* slot;
    struct ToriDraw_Font* font;
    RECT scissor;
    if( !renderer->in2d || command->font_id < 0 || !command->text ||
        !command->text[0] ||
        !d3d9_ui_scissor_rect(
            renderer,
            command->scissor_x,
            command->scissor_y,
            command->scissor_w,
            command->scissor_h,
            &scissor) )
        return;
    slot = d3d9_ui_ensure_font(renderer, command->font_id);
    font = slot ? slot->font : NULL;
    if( !font || !slot->baked || !ToriDraw_FontValidate(font) )
        return;
    /* Plain is a baseline line (the chrome's), never a laid-out box. */
    assert(!command->plain || command->baseline);
    if( command->baseline )
    {
        int y = command->y - font->line_height;
        bool center = command->center != 0;
        for( int pass=0;pass<ToriDraw_FontShadowPassCount(command->shadowed);++pass )
        {
            int dx,dy;ToriDraw_FontShadowOffset(command->shadowed,pass,&dx,&dy);
            d3d9_ui_draw_font_text(
                renderer, slot, command, &scissor, command->text, command->x + dx, y + dy,
                command->color, true, center, command->plain != 0);
        }
        d3d9_ui_draw_font_text(
            renderer, slot, command, &scissor, command->text, command->x, y,
            command->color, false, center, command->plain != 0);
        return;
    }
    {
        struct ToriDraw_FontBoxLine lines[TORIDRAW_FONT_BOX_MAX_LINES];
        int count = ToriDraw2D_LayoutStringBox(
            font, command->x, command->y, command->w, command->h, command->text, command->color,
            command->center, command->y_align, command->line_height, lines);
        for( int i = 0; i < count; i++ )
        {
            for( int pass=0;pass<ToriDraw_FontShadowPassCount(command->shadowed);++pass )
            {
                int dx,dy;ToriDraw_FontShadowOffset(command->shadowed,pass,&dx,&dy);
                d3d9_ui_draw_font_box_line(
                    renderer, slot, command, &scissor, &lines[i], dx, dy, command->color, true);
            }
            d3d9_ui_draw_font_box_line(
                renderer, slot, command, &scissor, &lines[i], 0, 0, command->color, false);
        }
    }
}

static void
d3d9_widget_model_transform_vertex(
    const struct ToriDraw_WidgetModelTransform* transform,
    int vx,
    int vy,
    int vz,
    int* out_x,
    int* out_y,
    int* out_z)
{
    int rotated;
    if( transform->var3 != 0 )
    {
        rotated = (vy * transform->var14 + vx * transform->var15) >> 16;
        vy = (vy * transform->var15 - vx * transform->var14) >> 16;
        vx = rotated;
    }
    if( transform->var10 != 0 )
    {
        rotated = (vy * transform->var11 - vz * transform->var10) >> 16;
        vz = (vy * transform->var10 + vz * transform->var11) >> 16;
        vy = rotated;
    }
    if( transform->var2 != 0 )
    {
        rotated = (vz * transform->var12 + vx * transform->var13) >> 16;
        vz = (vz * transform->var13 - vx * transform->var12) >> 16;
        vx = rotated;
    }
    vx += transform->var5;
    vy += transform->var6;
    vz += transform->var7;
    rotated = (vy * transform->var17 - vz * transform->var16) >> 16;
    vz = (vy * transform->var16 + vz * transform->var17) >> 16;
    *out_x = vx;
    *out_y = rotated;
    *out_z = vz;
}

/* Populate the same projected arrays the reference widget rasterizer uses.
 * Besides preserving its back-face cull and priority/depth ordering, this lets
 * the native path share the scene's existing bounded face-sort workspace. */
static bool
d3d9_widget_model_project(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_ModelWidget* command,
    const struct ToriDraw_WidgetModelTransform* transform,
    float* out_origin_x,
    float* out_origin_y)
{
    struct ToriDraw_Model* model = command->model.u.model.model;
    struct ToriDraw_Scene* scene = renderer->scene;
    int vertex_count = model->vertex_count;
    int vertex;
    if( !model->vertices_x || !model->vertices_y || !model->vertices_z ||
        !model->face_indices_a || !model->face_indices_b || !model->face_indices_c ||
        !model->face_colors_a || !model->face_colors_b || !model->face_colors_c ||
        vertex_count <= 0 || vertex_count > scene->max_vertices ||
        model->face_count <= 0 || model->face_count > scene->max_faces )
        return false;
    scene->active_hnd = command->model;
    if( transform->orthographic )
    {
        int bounds_width = 0;
        int bounds_height = 0;
        int bounds_dx = 0;
        int bounds_dy = 0;
        int orthographic_scale = transform->zoom2d > 100 ? transform->zoom2d : 100;
        int64_t depth_sum = 0;
        int depth_mid;
        if( !ToriDraw_WidgetModelBounds(
                command->model,
                transform,
                &bounds_width,
                &bounds_height,
                &bounds_dx,
                &bounds_dy) )
            return false;
        (void)bounds_height;
        (void)bounds_dx;
        (void)bounds_dy;
        *out_origin_x = (float)(command->x + command->w / 2 - bounds_width / 2);
        *out_origin_y = (float)(command->y + command->h / 2 - bounds_height / 2);
        for( vertex = 0; vertex < vertex_count; vertex++ )
        {
            int cx;
            int cy;
            int cz;
            d3d9_widget_model_transform_vertex(
                transform,
                model->vertices_x[vertex],
                model->vertices_y[vertex],
                model->vertices_z[vertex],
                &cx,
                &cy,
                &cz);
            scene->orthographic_vertices_x[vertex] = cx;
            scene->orthographic_vertices_y[vertex] = cy;
            scene->orthographic_vertices_z[vertex] = cz;
            scene->screen_vertices_x[vertex] = (int)*out_origin_x +
                (int)((int64_t)cx * transform->zoom3d / orthographic_scale);
            scene->screen_vertices_y[vertex] = (int)*out_origin_y +
                (int)((int64_t)cy * transform->zoom3d / orthographic_scale);
            scene->screen_vertices_z[vertex] = cz;
            depth_sum += cz;
        }
        depth_mid = (int)(depth_sum / vertex_count);
        for( vertex = 0; vertex < vertex_count; vertex++ )
            scene->screen_vertices_z[vertex] -= depth_mid;
        return true;
    }
    else
    {
        int depth_mid =
            (transform->var6 * transform->var16 + transform->var7 * transform->var17) >>
            16;
        int visible_vertices = 0;
        *out_origin_x = (float)(command->x + command->w / 2);
        *out_origin_y = (float)(command->y + command->h / 2);
        for( vertex = 0; vertex < vertex_count; vertex++ )
        {
            int cx;
            int cy;
            int cz;
            d3d9_widget_model_transform_vertex(
                transform,
                model->vertices_x[vertex],
                model->vertices_y[vertex],
                model->vertices_z[vertex],
                &cx,
                &cy,
                &cz);
            scene->orthographic_vertices_x[vertex] = cx;
            scene->orthographic_vertices_y[vertex] = cy;
            scene->orthographic_vertices_z[vertex] = cz;
            scene->screen_vertices_z[vertex] = cz - depth_mid;
            if( (float)cz <= D3D9_WIDGET_MODEL_NEAR )
            {
                scene->screen_vertices_x[vertex] = -5000;
                scene->screen_vertices_y[vertex] = 0;
                continue;
            }
            scene->screen_vertices_x[vertex] = (int)*out_origin_x +
                (int)((int64_t)cx * transform->zoom3d / cz);
            scene->screen_vertices_y[vertex] = (int)*out_origin_y +
                (int)((int64_t)cy * transform->zoom3d / cz);
            visible_vertices++;
        }
        return visible_vertices > 0;
    }
}

static bool
d3d9_widget_model_prepare_textures(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriDraw_Model* model,
    const int* face_order,
    int face_count)
{
    uint8_t seen[TORIDRAW_TEXTURE_ID_CAPACITY] = { 0 };
    int order_index;
    for( order_index = 0; order_index < face_count; order_index++ )
    {
        int face = face_order[order_index];
        int texture_id;
        if( face < 0 || face >= model->face_count || !model->face_textures )
            continue;
        texture_id = (int)model->face_textures[face];
        if( texture_id < 0 || texture_id >= TORIDRAW_TEXTURE_ID_CAPACITY ||
            seen[texture_id] )
            continue;
        seen[texture_id] = 1u;
        if( trspk_toridraw_texture_is_animated(renderer->scene, texture_id) )
        {
            if( !d3d9_ensure_animated_texture(renderer, texture_id) )
                (void)d3d9_texture_slot(renderer, texture_id);
        }
        else
        {
            if( d3d9_texture_slot(renderer, texture_id) >= 0 )
                (void)d3d9_ensure_static_texture(renderer, texture_id);
        }
    }
    return !trspk_atlas_is_dirty(&renderer->atlas) || d3d9_upload_atlas(renderer);
}

static struct D3D9WidgetVertex
d3d9_widget_vertex_lerp(
    const struct D3D9WidgetVertex* a,
    const struct D3D9WidgetVertex* b,
    float amount)
{
    struct D3D9WidgetVertex out;
    int channel;
    out.cx = a->cx + (b->cx - a->cx) * amount;
    out.cy = a->cy + (b->cy - a->cy) * amount;
    out.cz = a->cz + (b->cz - a->cz) * amount;
    for( channel = 0; channel < 4; channel++ )
        out.color[channel] = a->color[channel] +
            (b->color[channel] - a->color[channel]) * amount;
    out.u = a->u + (b->u - a->u) * amount;
    out.v = a->v + (b->v - a->v) * amount;
    return out;
}

static int
d3d9_widget_model_clip_near(
    const struct D3D9WidgetVertex input[3],
    struct D3D9WidgetVertex output[4])
{
    int output_count = 0;
    int edge;
    for( edge = 0; edge < 3; edge++ )
    {
        const struct D3D9WidgetVertex* a = &input[edge];
        const struct D3D9WidgetVertex* b = &input[(edge + 1) % 3];
        bool a_inside = a->cz > D3D9_WIDGET_MODEL_NEAR;
        bool b_inside = b->cz > D3D9_WIDGET_MODEL_NEAR;
        if( a_inside )
            output[output_count++] = *a;
        if( a_inside != b_inside )
        {
            float amount = (D3D9_WIDGET_MODEL_NEAR - a->cz) / (b->cz - a->cz);
            output[output_count++] = d3d9_widget_vertex_lerp(a, b, amount);
        }
    }
    return output_count;
}

static void
d3d9_widget_model_overlay_vertex(
    const struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriDraw_WidgetModelTransform* transform,
    float origin_x,
    float origin_y,
    const struct D3D9WidgetVertex* source,
    struct D3D9OverlayVertex* out)
{
    float logical_x;
    float logical_y;
    if( transform->orthographic )
    {
        float scale = (float)(transform->zoom2d > 100 ? transform->zoom2d : 100);
        logical_x = origin_x + source->cx * (float)transform->zoom3d / scale;
        logical_y = origin_y + source->cy * (float)transform->zoom3d / scale;
        out->rhw = 1.0f;
    }
    else
    {
        logical_x = origin_x + source->cx * (float)transform->zoom3d / source->cz;
        logical_y = origin_y + source->cy * (float)transform->zoom3d / source->cz;
        out->rhw = 1.0f / source->cz;
    }
    out->x = d3d9_ui_x(renderer, logical_x);
    out->y = d3d9_ui_y(renderer, logical_y);
    out->z = 0.0f;
    out->color = (D3DCOLOR)trspk_d3d9_pack_argb(
        source->color[0], source->color[1], source->color[2], source->color[3]);
    out->u = source->u;
    out->v = source->v;
}

static void
d3d9_widget_model_flush_vertices(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int texture_config,
    uint32_t vertex_count)
{
    if( vertex_count == 0u )
        return;
    if( texture_config >= 0 )
        d3d9_bind_animated(renderer, texture_config);
    else if( texture_config == D3D9_WIDGET_CONFIG_ATLAS )
        d3d9_bind_atlas(renderer);
    else
        d3d9_set_no_texture(renderer->device);
    IDirect3DDevice9_DrawPrimitiveUP(
        renderer->device,
        D3DPT_TRIANGLELIST,
        vertex_count / 3u,
        renderer->ui_batch.vertices,
        (UINT)sizeof(renderer->ui_batch.vertices[0]));
}

static int
d3d9_widget_model_face_texture(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct TRSPK_ToriDrawBakeFaceVerts* face,
    float uv[3][2])
{
    if( face->tex_id < 0 )
        return D3D9_WIDGET_CONFIG_NONE;
    if( face->tex_id < TORIDRAW_TEXTURE_ID_CAPACITY && face->is_animated &&
        renderer->animated_textures[face->tex_id] )
    {
        d3d9_map_animated_uv(&uv[0][0], &uv[0][1]);
        d3d9_map_animated_uv(&uv[1][0], &uv[1][1]);
        d3d9_map_animated_uv(&uv[2][0], &uv[2][1]);
        return face->tex_id;
    }
    if( face->tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY ||
        renderer->tex_slot_of_id[face->tex_id] < 0 )
        return D3D9_WIDGET_CONFIG_SKIP;
    {
        int slot = renderer->tex_slot_of_id[face->tex_id];
        int corner;
        for( corner = 0; corner < 3; corner++ )
        {
            float mapped_u;
            float mapped_v;
            d3d9_map_atlas_uv(slot, uv[corner][0], uv[corner][1], &mapped_u, &mapped_v);
            uv[corner][0] = mapped_u;
            uv[corner][1] = mapped_v;
        }
    }
    return D3D9_WIDGET_CONFIG_ATLAS;
}

/* Widget models are drawn straight into the backbuffer as sorted transient
 * triangles.  This is one native pass: no canvas-sized raster, alpha scan, or
 * per-frame texture upload.  Perspective faces are clipped at the legacy near
 * plane before D3D receives them, and RHW retains perspective-correct UVs. */
static void
d3d9_ui_draw_model_widget(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_ModelWidget* command)
{
    struct ToriDraw_WidgetModelTransform transform;
    struct ToriDraw_Model* model;
    RECT scissor;
    const int* face_order;
    int sorted_face_count;
    float origin_x;
    float origin_y;
    bool atlas_ready;
    int current_config = INT_MIN;
    uint32_t pending_vertices = 0u;
    int order_index;
    if( !renderer->in2d || !renderer->scene || !renderer->ui_batch.vertices ||
        !ToriDraw_ModelKindIsFull(command->model.kind) ||
        !(model = command->model.u.model.model) || command->w <= 0 || command->h <= 0 )
        return;
    if( !d3d9_ui_scissor_rect(
            renderer,
            command->scissor_x,
            command->scissor_y,
            command->scissor_w,
            command->scissor_h,
            &scissor) )
        return;
    ToriDraw_WidgetModelTransformInit(
        &transform,
        command->model_zoom > 0 ? command->model_zoom : 2000,
        command->model_xan,
        command->model_yan,
        command->model_zan,
        command->model_x_offset,
        command->model_y_offset,
        command->model_center_y,
        command->model_orthog != 0,
        command->model_fixed_zoom != 0);
    if( !d3d9_widget_model_project(
            renderer, command, &transform, &origin_x, &origin_y) )
        return;
    sorted_face_count = ToriDraw_RenderModel2SortFacesWithTable(
        command->model, renderer->scene, renderer->kernel);
    if( sorted_face_count <= 0 )
        return;
    face_order = ToriDraw_FaceOrder(renderer->scene);
    d3d9_ui_flush(renderer);
    atlas_ready = d3d9_widget_model_prepare_textures(
        renderer, model, face_order, sorted_face_count);
    d3d9_set_full_viewport(renderer);
    d3d9_ui_set_states(renderer);
    IDirect3DDevice9_SetRenderState(renderer->device, D3DRS_SCISSORTESTENABLE, TRUE);
    IDirect3DDevice9_SetScissorRect(renderer->device, &scissor);
    for( order_index = 0; order_index < sorted_face_count; order_index++ )
    {
        struct TRSPK_ToriDrawBakeFaceVerts face;
        struct D3D9WidgetVertex input[3];
        struct D3D9WidgetVertex clipped[4];
        const float* colors[3];
        float uv[3][2];
        int indices[3];
        int texture_config;
        int clipped_count;
        int face_index = face_order[order_index];
        int corner;
        int triangle;
        if( face_index < 0 || face_index >= model->face_count )
            continue;
        indices[0] = (int)model->face_indices_a[face_index];
        indices[1] = (int)model->face_indices_b[face_index];
        indices[2] = (int)model->face_indices_c[face_index];
        if( indices[0] < 0 || indices[0] >= model->vertex_count || indices[1] < 0 ||
            indices[1] >= model->vertex_count || indices[2] < 0 ||
            indices[2] >= model->vertex_count )
            continue;
        if( !trspk_toridraw_bake_face_handle(
                command->model,
                (uint32_t)face_index,
                &trspk_world_placement_identity,
                renderer->scene,
                true,
                TRSPK_BAKE_COLOR_FLOAT,
                &face) ||
            (face.color_a[3] <= (1.0f / 255.0f) &&
             face.color_b[3] <= (1.0f / 255.0f) &&
             face.color_c[3] <= (1.0f / 255.0f)) )
            continue;
        colors[0] = face.color_a;
        colors[1] = face.color_b;
        colors[2] = face.color_c;
        uv[0][0] = face.uv.u1;
        uv[0][1] = face.uv.v1;
        uv[1][0] = face.uv.u2;
        uv[1][1] = face.uv.v2;
        uv[2][0] = face.uv.u3;
        uv[2][1] = face.uv.v3;
        texture_config = d3d9_widget_model_face_texture(renderer, &face, uv);
        if( texture_config == D3D9_WIDGET_CONFIG_SKIP ||
            (texture_config == D3D9_WIDGET_CONFIG_ATLAS && !atlas_ready) )
            continue;
        for( corner = 0; corner < 3; corner++ )
        {
            int channel;
            int vertex_index = indices[corner];
            input[corner].cx = (float)renderer->scene->orthographic_vertices_x[vertex_index];
            input[corner].cy = (float)renderer->scene->orthographic_vertices_y[vertex_index];
            input[corner].cz = (float)renderer->scene->orthographic_vertices_z[vertex_index];
            for( channel = 0; channel < 4; channel++ )
                input[corner].color[channel] = colors[corner][channel];
            input[corner].u = uv[corner][0];
            input[corner].v = uv[corner][1];
        }
        if( transform.orthographic )
        {
            clipped[0] = input[0];
            clipped[1] = input[1];
            clipped[2] = input[2];
            clipped_count = 3;
        }
        else
            clipped_count = d3d9_widget_model_clip_near(input, clipped);
        for( triangle = 1; triangle + 1 < clipped_count; triangle++ )
        {
            const int polygon_indices[3] = { 0, triangle, triangle + 1 };
            if( current_config != texture_config ||
                pending_vertices + 3u > D3D9_UI_BATCH_MAX_VERTS )
            {
                d3d9_widget_model_flush_vertices(
                    renderer, current_config, pending_vertices);
                pending_vertices = 0u;
                current_config = texture_config;
            }
            for( corner = 0; corner < 3; corner++ )
                d3d9_widget_model_overlay_vertex(
                    renderer,
                    &transform,
                    origin_x,
                    origin_y,
                    &clipped[polygon_indices[corner]],
                    &renderer->ui_batch.vertices[pending_vertices++]);
        }
    }
    d3d9_widget_model_flush_vertices(renderer, current_config, pending_vertices);
    d3d9_ui_set_states(renderer);
    d3d9_ui_batch_reset(renderer);
}

static void
d3d9_decode_texture_rgba(
    const struct ToriDraw_Texture* texture,
    uint32_t tile_size,
    uint8_t* rgba)
{
    uint32_t y;
    memset(rgba, 0, (size_t)tile_size * tile_size * 4u);
    assert(texture);
    if( !texture->texels || texture->width <= 0 || texture->height <= 0 )
        return;

    for( y = 0u; y < tile_size; y++ )
    {
        uint32_t sy = y * (uint32_t)texture->height / tile_size;
        uint32_t x;
        for( x = 0u; x < tile_size; x++ )
        {
            uint32_t sx = x * (uint32_t)texture->width / tile_size;
            uint32_t src = (uint32_t)texture->texels[
                sy * (uint32_t)texture->width + sx];
            uint8_t* out = rgba + ((size_t)y * tile_size + x) * 4u;
            out[0] = (uint8_t)((src >> 16) & 0xffu);
            out[1] = (uint8_t)((src >> 8) & 0xffu);
            out[2] = (uint8_t)(src & 0xffu);
            out[3] = (uint8_t)((texture->opaque || src != 0u) ? 255u : 0u);
        }
    }
}

static bool
d3d9_upload_rgba_texture(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    IDirect3DTexture9** destination,
    const uint8_t* rgba,
    UINT width,
    UINT height)
{
    IDirect3DTexture9* texture = NULL;
    D3DLOCKED_RECT locked;
    HRESULT hr;
    UINT y;

    if( *destination )
    {
        IDirect3DTexture9_Release(*destination);
        *destination = NULL;
    }
    hr = IDirect3DDevice9_CreateTexture(
        renderer->device,
        width,
        height,
        1u,
        0u,
        D3DFMT_A8R8G8B8,
        D3DPOOL_MANAGED,
        &texture,
        NULL);
    if( FAILED(hr) )
    {
        d3d9_log_hr("CreateTexture(world)", hr);
        return false;
    }
    hr = IDirect3DTexture9_LockRect(texture, 0u, &locked, NULL, 0u);
    if( FAILED(hr) )
    {
        d3d9_log_hr("LockRect(world)", hr);
        IDirect3DTexture9_Release(texture);
        return false;
    }
    for( y = 0u; y < height; y++ )
    {
        const uint8_t* src = rgba + (size_t)y * width * 4u;
        uint8_t* dst = (uint8_t*)locked.pBits + (size_t)y * locked.Pitch;
        UINT x;
        for( x = 0u; x < width; x++, src += 4, dst += 4 )
        {
            dst[0] = src[2];
            dst[1] = src[1];
            dst[2] = src[0];
            dst[3] = src[3];
        }
    }
    IDirect3DTexture9_UnlockRect(texture, 0u);
    *destination = texture;
    return true;
}

static bool
d3d9_upload_atlas(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    D3DLOCKED_RECT locked;
    struct TRSPK_AtlasDirtyRect dirty;
    RECT lock_rect;
    HRESULT hr;
    uint32_t y;
    if( !renderer->device || !trspk_atlas_is_initialized(&renderer->atlas) ||
        !renderer->atlas.pixels )
        return false;

    if( !renderer->atlas_texture )
    {
        hr = IDirect3DDevice9_CreateTexture(
            renderer->device,
            D3D9_ATLAS_DIM,
            D3D9_ATLAS_DIM,
            1u,
            0u,
            D3DFMT_A8R8G8B8,
            D3DPOOL_MANAGED,
            &renderer->atlas_texture,
            NULL);
        if( FAILED(hr) )
        {
            d3d9_log_hr("CreateTexture(world atlas)", hr);
            return false;
        }
        /* Async model baking may already reference reserved-but-not-loaded
         * slots. Initialize their GPU pixels from the CPU atlas's zeros once;
         * later writes stay bounded to the merged dirty rectangle. */
        trspk_atlas_set_dirty(&renderer->atlas);
    }
    if( !trspk_atlas_get_dirty_rect(&renderer->atlas, &dirty) )
        return true;
    lock_rect.left = (LONG)dirty.x;
    lock_rect.top = (LONG)dirty.y;
    lock_rect.right = (LONG)(dirty.x + dirty.w);
    lock_rect.bottom = (LONG)(dirty.y + dirty.h);
    hr = IDirect3DTexture9_LockRect(
        renderer->atlas_texture, 0u, &locked, &lock_rect, 0u);
    if( FAILED(hr) )
    {
        d3d9_log_hr("LockRect(world atlas)", hr);
        return false;
    }
    for( y = 0u; y < dirty.h; y++ )
    {
        const uint8_t* src = renderer->atlas.pixels +
            (size_t)(dirty.y + y) * renderer->atlas.stride + (size_t)dirty.x * 4u;
        uint8_t* dst = (uint8_t*)locked.pBits + (size_t)y * locked.Pitch;
        uint32_t x;
        for( x = 0u; x < dirty.w; x++, src += 4, dst += 4 )
        {
            dst[0] = src[2];
            dst[1] = src[1];
            dst[2] = src[0];
            dst[3] = src[3];
        }
    }
    IDirect3DTexture9_UnlockRect(renderer->atlas_texture, 0u);
    trspk_atlas_clear_dirty(&renderer->atlas);
    return true;
}

/* UI sprites are stored in the byte layout D3DFMT_A8R8G8B8 expects on
 * little-endian Windows (B,G,R,A).  Unlike the old compatibility canvas this
 * texture is retained: only the rectangle touched by a newly-seen sprite or
 * transformed variant is locked and copied. */
static bool
d3d9_upload_ui_atlas(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct TRSPK_AtlasDirtyRect dirty;
    D3DLOCKED_RECT locked;
    RECT lock_rect;
    HRESULT hr;
    uint32_t y;
    assert(renderer);
    if( !renderer->device ||
        !trspk_atlas_is_initialized(&renderer->ui_sprite_atlas) ||
        !renderer->ui_sprite_atlas.pixels )
        return false;
    if( !renderer->ui_sprite_atlas_texture )
    {
        hr = IDirect3DDevice9_CreateTexture(
            renderer->device,
            D3D9_UI_ATLAS_DIM,
            D3D9_UI_ATLAS_DIM,
            1u,
            0u,
            D3DFMT_A8R8G8B8,
            D3DPOOL_MANAGED,
            &renderer->ui_sprite_atlas_texture,
            NULL);
        if( FAILED(hr) )
        {
            d3d9_log_hr("CreateTexture(UI sprite atlas)", hr);
            return false;
        }
        hr = IDirect3DTexture9_LockRect(
            renderer->ui_sprite_atlas_texture, 0u, &locked, NULL, 0u);
        if( FAILED(hr) )
        {
            d3d9_log_hr("LockRect(clear UI sprite atlas)", hr);
            IDirect3DTexture9_Release(renderer->ui_sprite_atlas_texture);
            renderer->ui_sprite_atlas_texture = NULL;
            return false;
        }
        memset(locked.pBits, 0, (size_t)locked.Pitch * D3D9_UI_ATLAS_DIM);
        IDirect3DTexture9_UnlockRect(renderer->ui_sprite_atlas_texture, 0u);
    }
    if( !trspk_atlas_get_dirty_rect(&renderer->ui_sprite_atlas, &dirty) )
        return true;
    lock_rect.left = (LONG)dirty.x;
    lock_rect.top = (LONG)dirty.y;
    lock_rect.right = (LONG)(dirty.x + dirty.w);
    lock_rect.bottom = (LONG)(dirty.y + dirty.h);
    hr = IDirect3DTexture9_LockRect(
        renderer->ui_sprite_atlas_texture, 0u, &locked, &lock_rect, 0u);
    if( FAILED(hr) )
    {
        d3d9_log_hr("LockRect(UI sprite atlas)", hr);
        return false;
    }
    for( y = 0u; y < dirty.h; y++ )
    {
        const uint8_t* src = renderer->ui_sprite_atlas.pixels +
            (size_t)(dirty.y + y) * renderer->ui_sprite_atlas.stride +
            (size_t)dirty.x * 4u;
        uint8_t* dst = (uint8_t*)locked.pBits + (size_t)y * locked.Pitch;
        memcpy(dst, src, (size_t)dirty.w * 4u);
    }
    IDirect3DTexture9_UnlockRect(renderer->ui_sprite_atlas_texture, 0u);
    renderer->ui_texture_upload_bytes += (uint64_t)dirty.w * dirty.h * 4u;
    renderer->ui_texture_upload_count++;
    trspk_atlas_clear_dirty(&renderer->ui_sprite_atlas);
    return true;
}

static int
d3d9_texture_slot(struct ToriPlatformWin32_Renderer_D3D9* renderer, int tex_id)
{
    int slot;
    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY )
        return -1;
    slot = renderer->tex_slot_of_id[tex_id];
    if( slot >= 0 )
        return slot;
    if( renderer->tex_slot_next >= D3D9_ATLAS_SLOTS )
    {
        static bool warned;
        if( !warned )
        {
            TORIRS_LOG("D3D9: the 2048x2048 world texture atlas is full\n");
            warned = true;
        }
        return -1;
    }
    slot = (int)renderer->tex_slot_next++;
    renderer->tex_slot_of_id[tex_id] = slot;
    return slot;
}

static void
d3d9_reclassify_texture_faces(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int tex_id,
    bool animated);

/* d3d9_load_texture_object's work, the texels decoded into `rgba` (one tile). */
static bool
d3d9_load_texture_object_with(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int tex_id,
    const struct ToriDraw_Texture* texture,
    uint8_t* rgba)
{
    assert(texture);
    if( !renderer->device ||
        tex_id < 0 ||
        tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY ||
        !texture->texels )
        return false;
    d3d9_decode_texture_rgba(texture, TRSPK_ATLAS_TILE, rgba);

    if( texture->animation_direction != TORIDRAW_TEXANIM_DIRECTION_NONE )
    {
        bool loaded = d3d9_upload_rgba_texture(
            renderer,
            &renderer->animated_textures[tex_id],
            rgba,
            TRSPK_ATLAS_TILE,
            TRSPK_ATLAS_TILE);
        if( loaded )
            d3d9_reclassify_texture_faces(renderer, tex_id, true);
        return loaded;
    }
    else
    {
        int slot = d3d9_texture_slot(renderer, tex_id);
        if( slot < 0 )
            return false;
        if( !trspk_atlas_grid_insert_at(
                &renderer->atlas,
                (uint32_t)slot,
                rgba,
                TRSPK_ATLAS_TILE * 4u,
                TRSPK_ATLAS_TILE,
                TRSPK_ATLAS_TILE,
                NULL) )
            return false;
        renderer->tex_resident[slot] = 1u;
        d3d9_reclassify_texture_faces(renderer, tex_id, false);
        return true;
    }
}

static bool
d3d9_load_texture_object(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int tex_id,
    const struct ToriDraw_Texture* texture)
{
    /* One tile of RGBA per texture load (64 KB), not a static every process
     * carries whether or not it ever starts this renderer. */
    uint8_t* rgba = ToriMem_Alloc(ToriMem_Renderer(), TRSPK_ATLAS_TILE * TRSPK_ATLAS_TILE * 4u);
    bool loaded;

    assert(rgba);
    loaded = d3d9_load_texture_object_with(renderer, tex_id, texture, rgba);
    ToriMem_Free(ToriMem_Renderer(), rgba);
    return loaded;
}

static int
d3d9_ensure_static_texture(struct ToriPlatformWin32_Renderer_D3D9* renderer, int tex_id)
{
    struct ToriDraw_Texture* texture;
    int slot;
    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY || !renderer->scene )
        return -1;
    slot = d3d9_texture_slot(renderer, tex_id);
    if( slot < 0 )
        return -1;
    if( renderer->tex_resident[slot] )
        return slot;
    texture = ToriDraw_TextureMapGet(
        &ToriDraw_SceneTexState(renderer->scene)->texture_map, tex_id);
    if( !texture || texture->animation_direction != TORIDRAW_TEXANIM_DIRECTION_NONE ||
        !d3d9_load_texture_object(renderer, tex_id, texture) )
        return -1;
    return slot;
}

static bool
d3d9_ensure_animated_texture(struct ToriPlatformWin32_Renderer_D3D9* renderer, int tex_id)
{
    struct ToriDraw_Texture* texture;
    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY || !renderer->scene )
        return false;
    if( renderer->animated_textures[tex_id] )
        return true;
    texture = ToriDraw_TextureMapGet(
        &ToriDraw_SceneTexState(renderer->scene)->texture_map, tex_id);
    return texture && texture->animation_direction != TORIDRAW_TEXANIM_DIRECTION_NONE &&
           d3d9_load_texture_object(renderer, tex_id, texture);
}

/* `tex_id` as a texture of its own in `*destination` (made once; kept until
 * the caller releases it), so a sampler can clamp and wrap it as the texture
 * it is rather than as a tile of the atlas. */
bool
d3d9_texture_standalone(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int tex_id,
    IDirect3DTexture9** destination)
{
    struct ToriDraw_Texture* texture;
    uint8_t* rgba;
    bool loaded;
    assert(destination);
    if( *destination )
        return true;
    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY || !renderer->scene ||
        !renderer->device )
        return false;
    texture = ToriDraw_TextureMapGet(
        &ToriDraw_SceneTexState(renderer->scene)->texture_map, tex_id);
    if( !texture || !texture->texels )
        return false;
    /* Per upload (once per texture), not a 64 KB static. */
    rgba = ToriMem_Alloc(ToriMem_Renderer(), TRSPK_ATLAS_TILE * TRSPK_ATLAS_TILE * 4u);
    assert(rgba);
    d3d9_decode_texture_rgba(texture, TRSPK_ATLAS_TILE, rgba);
    loaded = d3d9_upload_rgba_texture(
        renderer, destination, rgba, TRSPK_ATLAS_TILE, TRSPK_ATLAS_TILE);
    ToriMem_Free(ToriMem_Renderer(), rgba);
    return loaded;
}

static void
d3d9_unload_texture(struct ToriPlatformWin32_Renderer_D3D9* renderer, int tex_id)
{
    int slot;
    bool was_animated = false;
    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY )
        return;
    if( renderer->animated_textures[tex_id] )
    {
        was_animated = true;
        IDirect3DTexture9_Release(renderer->animated_textures[tex_id]);
        renderer->animated_textures[tex_id] = NULL;
    }
    /* Keep a missing animated texture invisible.  Its retained faces cannot
     * stay on a now-unbound standalone configuration (which would render as
     * diffuse-only); remap them to a reserved transparent atlas tile until a
     * subsequent load promotes them again. */
    if( was_animated )
        d3d9_reclassify_texture_faces(renderer, tex_id, false);
    slot = renderer->tex_slot_of_id[tex_id];
    if( slot >= 0 && (uint32_t)slot < D3D9_ATLAS_SLOTS && renderer->atlas.pixels )
    {
        struct TRSPK_AtlasTile tile;
        if( trspk_atlas_grid_tile_for_slot(&renderer->atlas, (uint32_t)slot, &tile) )
        {
            (void)trspk_atlas_clear_rect(
                &renderer->atlas, tile.x, tile.y, tile.w, tile.h);
            renderer->tex_resident[slot] = 0u;
        }
    }
}

/* Where a slot's tile starts in the atlas.
 *
 * Resolving it costs a division and a modulo, and it is the SAME for all
 * three corners of a face -- so a face loop resolves it once and maps three
 * corners against it, rather than re-deriving the tile per corner. */
struct D3D9AtlasTileUV
{
    float origin_u;
    float origin_v;
    /** No slot at all: every corner collapses onto the tile centre. */
    bool untextured;
};

static void
d3d9_atlas_tile_uv_begin(int slot, struct D3D9AtlasTileUV* tile)
{
    const float cell = (float)TRSPK_ATLAS_TILE / (float)D3D9_ATLAS_DIM;
    unsigned int index;
    tile->untextured = slot < 0;
    index = tile->untextured ? 0u : (unsigned int)slot;
    /* The grid is a power of two wide, so the row and column are a shift
     * and a mask. Signed / and %% would have made the compiler emit the
     * sign-correcting sequence for a value that is never negative. */
    tile->origin_u = (float)(index & (D3D9_ATLAS_COLS - 1u)) * cell;
    tile->origin_v = (float)(index / D3D9_ATLAS_COLS) * cell;
}

static void
d3d9_atlas_tile_uv_map(
    const struct D3D9AtlasTileUV* tile,
    float local_u,
    float local_v,
    float* out_u,
    float* out_v)
{
    const float cell = (float)TRSPK_ATLAS_TILE / (float)D3D9_ATLAS_DIM;
    if( tile->untextured )
    {
        local_u = 0.5f;
        local_v = 0.5f;
    }
    /* Match v1's fixed-function path: clamp the vertex coordinates to the
     * interior of the tile.  Applying fract() here is not equivalent to the
     * GL fragment shader -- at the usual 0/1 endpoints it turns both vertices
     * into zero and collapses the interpolated texture into a streak. */
    if( local_u < 0.008f )
        local_u = 0.008f;
    else if( local_u > 0.992f )
        local_u = 0.992f;
    if( local_v < 0.008f )
        local_v = 0.008f;
    else if( local_v > 0.992f )
        local_v = 0.992f;
    *out_u = tile->origin_u + local_u * cell;
    *out_v = tile->origin_v + local_v * cell;
}

static void
d3d9_map_atlas_uv(int slot, float local_u, float local_v, float* out_u, float* out_v)
{
    struct D3D9AtlasTileUV tile;
    d3d9_atlas_tile_uv_begin(slot, &tile);
    d3d9_atlas_tile_uv_map(&tile, local_u, local_v, out_u, out_v);
}

static void
d3d9_map_animated_uv(float* u, float* v)
{
    /* Keep interpolation intact.  Animated textures live in standalone
     * buffers; D3DTADDRESS_WRAP handles V after interpolation and after the
     * fixed-function scroll transform. */
    if( *u < 0.008f )
        *u = 0.008f;
    else if( *u > 0.992f )
        *u = 0.992f;
    if( *v < 0.008f )
        *v = 0.008f;
    else if( *v > 0.992f )
        *v = 0.992f;
}

static bool
d3d9_reclassify_face_range(
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base,
    uint32_t vertex_count,
    int tex_id,
    bool animated,
    int slot,
    float cell,
    float origin_u,
    float origin_v)
{
    bool changed = false;
    uint32_t vertex_offset;

    assert(vbo);
    assert(triangles);
    if( vbo->format != TRSPK_VERTEX_FORMAT_D3D9 ||
        vbo->capacity == 0u ||
        triangles->cap == 0u ||
        vertex_count % 3u != 0u ||
        vertex_base > vbo->vertex_count ||
        vertex_count > vbo->vertex_count - vertex_base )
        return false;

    for( vertex_offset = 0u; vertex_offset < vertex_count; vertex_offset += 3u )
    {
        uint32_t vertex_index = vertex_base + vertex_offset;
        uint32_t triangle_index =
            trspk_triangles_index_from_vertex(vertex_index);
        struct TRSPK_VertexD3D9* first =
            TRSPK_VBO_AT(vbo, struct TRSPK_VertexD3D9, vertex_index);
        int baked_tex_id;
        int config;
        uint32_t corner;

        if( triangle_index >= triangles->cap || first->texdata[0] < 0.0f )
            continue;
        baked_tex_id = (int)(first->texdata[0] + 0.5f);
        if( baked_tex_id != tex_id )
            continue;
        config = trspk_triangles_get(triangles, triangle_index);

        if( animated )
        {
            if( config != TRSPK_TRIANGLES_ATLAS )
                continue;
            for( corner = 0u; corner < 3u; corner++ )
            {
                struct TRSPK_VertexD3D9* vertex =
                    TRSPK_VBO_AT(vbo, struct TRSPK_VertexD3D9, vertex_index + corner);
                vertex->texcoord[0] = (vertex->texcoord[0] - origin_u) / cell;
                vertex->texcoord[1] = (vertex->texcoord[1] - origin_v) / cell;
                d3d9_map_animated_uv(&vertex->texcoord[0], &vertex->texcoord[1]);
            }
            trspk_triangles_set(triangles, triangle_index, tex_id);
        }
        else
        {
            if( config != tex_id )
                continue;
            for( corner = 0u; corner < 3u; corner++ )
            {
                struct TRSPK_VertexD3D9* vertex =
                    TRSPK_VBO_AT(vbo, struct TRSPK_VertexD3D9, vertex_index + corner);
                float mapped_u;
                float mapped_v;
                d3d9_map_atlas_uv(
                    slot,
                    vertex->texcoord[0],
                    vertex->texcoord[1],
                    &mapped_u,
                    &mapped_v);
                vertex->texcoord[0] = mapped_u;
                vertex->texcoord[1] = mapped_v;
            }
            trspk_triangles_set(
                triangles, triangle_index, TRSPK_TRIANGLES_ATLAS);
        }
        changed = true;
    }
    return changed;
}

/* Geometry can be retained before its asynchronously requested texture is in
 * the scene map.  Unknown textures are initially mapped to their reserved
 * atlas tile.  If the eventual texture is animated, promote every already
 * baked face to the standalone texture configuration and recover its local UV
 * from that tile.  The reverse path handles a texture replacement whose class
 * changes from animated to static. */
static void
d3d9_reclassify_texture_faces(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int tex_id,
    bool animated)
{
    const float cell = (float)TRSPK_ATLAS_TILE / (float)D3D9_ATLAS_DIM;
    int slot;
    float origin_u;
    float origin_v;
    uint32_t group_index;

    if( tex_id < 0 || tex_id >= TORIDRAW_TEXTURE_ID_CAPACITY )
        return;
    assert(renderer);

    slot = renderer->tex_slot_of_id[tex_id];
    if( !animated && slot < 0 )
        slot = d3d9_texture_slot(renderer, tex_id);
    if( slot < 0 )
        return;

    origin_u = (float)(slot % (int)D3D9_ATLAS_COLS) * cell;
    origin_v = (float)(slot / (int)D3D9_ATLAS_COLS) * cell;

    for( group_index = 0u; group_index < TRSPK_VBO_GROUP_COUNT; group_index++ )
    {
        struct D3D9ModelGroup* group = &renderer->groups[group_index];
        struct TRSPK_ModelArena* arena = group->arena;
        struct TRSPK_VBO* vbo = group->vbo_cpu;
        bool changed = false;
        uint32_t slot_index;

        if( !arena || !vbo || vbo->capacity == 0u )
            continue;

        for( slot_index = 0u; slot_index < arena->slot_count; slot_index++ )
        {
            const struct TRSPK_ModelSlot* model_slot = &arena->slots[slot_index];
            if( !trspk_modelslot_is_alive(model_slot) )
                continue;
            changed = d3d9_reclassify_face_range(
                          vbo,
                          &group->triangles,
                          model_slot->vertex_base,
                          model_slot->tri_count * 3u,
                          tex_id,
                          animated,
                          slot,
                          cell,
                          origin_u,
                          origin_v) ||
                changed;
        }

        if( changed )
            trspk_vbo_set_dirty(vbo);
    }

    /* Batch pages are scanned only when a texture changes class.  Normal
     * frames keep both their CPU geometry and managed D3D9 buffers untouched. */
    /* Both builds: a stage baked before the texture arrived is drawn after
     * the swap. The drawn build's chunks go with the next upload, the
     * stage's with its prefill's. */
    for( group_index = 0u; group_index < renderer->static_batch_count; group_index++ )
    {
        struct D3D9StaticBatch* batch = &renderer->static_batches[group_index];
        uint32_t chunk_count;
        uint32_t chunk_index;
        if( !batch->cpu )
            continue;
        chunk_count = trspk_batch16_chunk_count(batch->cpu);
        for( chunk_index = 0u; chunk_index < chunk_count; chunk_index++ )
        {
            struct TRSPK_Batch16Chunk* chunk =
                trspk_batch16_get_chunk(batch->cpu, chunk_index);
            if( chunk && d3d9_reclassify_face_range(
                    chunk->vbo,
                    &chunk->triangles,
                    0u,
                    chunk->vertex_count,
                    tex_id,
                    animated,
                    slot,
                    cell,
                    origin_u,
                    origin_v) )
            {
                trspk_vbo_set_dirty(chunk->vbo);
                if( group_index == renderer->world_side )
                    renderer->static_batch_upload_pending = true;
            }
        }
    }
}


/* Copy a VBO's vertices [first, end) to `dst` end to end, a page's run at a
 * time (core/trspk_vbo.h): what one memcpy of a contiguous array did. */
static void
d3d9_copy_vbo(
    void* dst,
    const struct TRSPK_VBO* vbo,
    uint32_t first,
    uint32_t end)
{
    uint8_t* out = (uint8_t*)dst;
    assert(dst);
    assert(vbo);
    while( first < end )
    {
        uint32_t const run = trspk_vbo_run(vbo, first, end);
        size_t const bytes = (size_t)run * vbo->stride;
        memcpy(out, trspk_vbo_at(vbo, first), bytes);
        out += bytes;
        first += run;
    }
}

static bool
d3d9_upload_group(struct ToriPlatformWin32_Renderer_D3D9* renderer, struct D3D9ModelGroup* group)
{
    uint32_t vertex_count;
    UINT byte_count;
    void* locked = NULL;
    HRESULT hr;
    if( !renderer->device || !group->vbo_cpu )
        return false;
    vertex_count = group->vbo_cpu->vertex_count;
    if( vertex_count == 0u )
    {
        trspk_vbo_clear_dirty(group->vbo_cpu);
        return true;
    }
    if( !group->reset_each_frame && !trspk_vbo_is_dirty(group->vbo_cpu) )
        return group->vbo_gpu != NULL;

    if( !group->vbo_gpu || vertex_count > group->gpu_capacity )
    {
        uint32_t capacity = group->gpu_capacity ? group->gpu_capacity : D3D9_GPU_BUFFER_INIT;
        while( capacity < vertex_count )
            capacity *= 2u;
        if( group->vbo_gpu )
            IDirect3DVertexBuffer9_Release(group->vbo_gpu);
        group->vbo_gpu = NULL;
        /* DEFAULT for the static group too (was MANAGED): vbo_cpu is a full
         * copy already, so the runtime's MANAGED sysmem mirror only doubled
         * it. Reset releases this buffer and re-marks vbo_cpu dirty; this
         * same creation path then rebuilds it on the next upload. */
        hr = IDirect3DDevice9_CreateVertexBuffer(
            renderer->device,
            (UINT)(capacity * sizeof(struct TRSPK_VertexD3D9)),
            D3DUSAGE_WRITEONLY |
                (group->reset_each_frame ? D3DUSAGE_DYNAMIC : 0u),
            0u,
            D3DPOOL_DEFAULT,
            &group->vbo_gpu,
            NULL);
        if( FAILED(hr) )
        {
            group->gpu_capacity = 0u;
            d3d9_log_hr("CreateVertexBuffer", hr);
            return false;
        }
        group->gpu_capacity = capacity;
        /* Nothing is in a buffer that did not exist a moment ago, so the
         * dirty range is not the question -- all of it has to go up. */
        trspk_vbo_set_dirty(group->vbo_cpu);
    }

    /* Upload only what changed.
     *
     * The static group is one buffer holding every retained model in the
     * scene, and its dirty flag is set by any one of them re-baking -- so a
     * single loc morphing used to re-copy the entire scene to the GPU. The
     * bake records which vertices it wrote; this sends that span and no more.
     *
     * The DYNAMIC group is exempt: D3DLOCK_DISCARD hands back a fresh buffer
     * whose other contents are undefined, so a partial write there would
     * leave garbage. It is re-baked wholesale every frame anyway. */
    {
        uint32_t first = 0u;
        uint32_t end = vertex_count;

        if( !group->reset_each_frame && group->vbo_cpu->dirty_end > group->vbo_cpu->dirty_first )
        {
            first = group->vbo_cpu->dirty_first;
            end = group->vbo_cpu->dirty_end;
            if( end > vertex_count )
                end = vertex_count;
            if( first > end )
                first = end;
        }
        byte_count = (UINT)((end - first) * sizeof(struct TRSPK_VertexD3D9));
        if( byte_count == 0u )
        {
            trspk_vbo_clear_dirty(group->vbo_cpu);
            return true;
        }
        hr = IDirect3DVertexBuffer9_Lock(
            group->vbo_gpu,
            (UINT)(first * sizeof(struct TRSPK_VertexD3D9)),
            byte_count,
            &locked,
            group->reset_each_frame ? D3DLOCK_DISCARD : 0u);
        if( FAILED(hr) )
        {
            d3d9_log_hr("Lock(vertex buffer)", hr);
            return false;
        }
        d3d9_copy_vbo(locked, group->vbo_cpu, first, end);
        IDirect3DVertexBuffer9_Unlock(group->vbo_gpu);
    }
    trspk_vbo_clear_dirty(group->vbo_cpu);
    return true;
}

/*
 * The world build's two sides (struct D3D9StaticBatch): the drawn build's at
 * static_batches[world_side], the stage's at the other. The core owns the
 * builds (core/trspk_world_build.h); a side is where this renderer keeps
 * what it adds to one -- its pages, its pose table and (on the depth path)
 * its materials.
 */

static uint32_t
d3d9_world_side_index(
    const struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct TRSPK_WorldSlot* slot)
{
    assert(renderer);
    assert(slot == &renderer->build.world || slot == &renderer->build.stage);
    return slot == &renderer->build.world ? renderer->world_side : 1u - renderer->world_side;
}

static struct D3D9StaticBatch*
d3d9_world_side(struct ToriPlatformWin32_Renderer_D3D9* renderer, const struct TRSPK_WorldSlot* slot)
{
    return &renderer->static_batches[d3d9_world_side_index(renderer, slot)];
}

/* The pose table naming `slot`'s baked poses. */
static struct TRSPK_PoseTable*
d3d9_world_side_poses(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct TRSPK_WorldSlot* slot)
{
    assert(slot == &renderer->build.world || slot == &renderer->build.stage);
    return slot == &renderer->build.world ? &renderer->batch_poses : &renderer->stage_batch_poses;
}

/* The sides after the core made, emptied, swapped or released a build: each
 * names its build's pages, and only the drawn one resolves. */
static void
d3d9_world_sides_sync(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct D3D9StaticBatch* world = &renderer->static_batches[renderer->world_side];
    struct D3D9StaticBatch* stage = &renderer->static_batches[1u - renderer->world_side];
    world->cpu = renderer->build.world.pages;
    world->active = renderer->build.world.drawable;
    stage->cpu = renderer->build.stage.pages;
    stage->active = false;
}

/*
 * A batched element that has been reloaded, animated or removed since the
 * build: its batch pose is stale, so draws stop resolving it there until the
 * next build -- on the stage too, whose record must not be baked from a
 * model that may be gone. Runtime locs are not batches (world_builder), and
 * the scene hands a freed element index straight back out, so the loc a
 * script spawns over a world loc usually arrives under the world loc's id --
 * without this, batch-first resolution drew the old loc in its place.
 */
static void
d3d9_batch_detach(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id)
{
    assert(renderer);
    if( element_id < 0 )
        return;
    trspk_world_build_detach(&renderer->build, element_id);
    /* A zone's record of it is drawn no more (core/trspk_zone.h: a runtime
     * change hides its record; the replacement is drawn the retained way). */
    trspk_zone_hide(&renderer->bake, element_id);
    trspk_pose_table_remove_element(&renderer->batch_poses, element_id);
    trspk_pose_table_remove_element(&renderer->stage_batch_poses, element_id);
}

static bool
d3d9_grow_static_pages(struct ToriPlatformWin32_Renderer_D3D9* renderer, uint32_t needed)
{
    struct D3D9StaticPageRef* grown;
    uint32_t capacity;
    if( needed <= renderer->static_page_capacity )
        return true;
    if( needed > D3D9_BATCH_PAGE_LIMIT )
        return false;
    capacity = renderer->static_page_capacity ? renderer->static_page_capacity : 32u;
    while( capacity < needed )
    {
        if( capacity >= D3D9_BATCH_PAGE_LIMIT / 2u )
        {
            capacity = D3D9_BATCH_PAGE_LIMIT;
            break;
        }
        capacity *= 2u;
    }
    grown = (struct D3D9StaticPageRef*)ToriMem_Realloc(
        ToriMem_Renderer(), renderer->static_pages, (size_t)capacity * sizeof(*grown));
    assert(grown);
    memset(
        grown + renderer->static_page_capacity,
        0,
        (size_t)(capacity - renderer->static_page_capacity) * sizeof(*grown));
    renderer->static_pages = grown;
    renderer->static_page_capacity = capacity;
    return true;
}

static void
d3d9_static_batch_ensure_chunk_storage(struct D3D9StaticBatch* batch, uint32_t chunk_count)
{
    uint32_t* grown_ids;
    uint32_t old_capacity;
    uint32_t capacity;
    uint32_t i;
    assert(batch);
    if( chunk_count <= batch->page_id_capacity )
        return;
    old_capacity = batch->page_id_capacity;
    capacity = batch->page_id_capacity ? batch->page_id_capacity : 4u;
    while( capacity < chunk_count )
        capacity *= 2u;
    grown_ids = (uint32_t*)ToriMem_Realloc(
        ToriMem_Renderer(), batch->page_ids, (size_t)capacity * sizeof(*grown_ids));
    assert(grown_ids);
    batch->page_ids = grown_ids;
    for( i = old_capacity; i < capacity; i++ )
        batch->page_ids[i] = UINT32_MAX;
    batch->page_id_capacity = capacity;
}

/* Side `side_index`'s page for chunk `chunk_index`, made the first time the
 * side has that many chunks: a side keeps its pages from build to build. */
static uint32_t
d3d9_world_side_claim_page(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    uint32_t side_index,
    uint32_t chunk_index)
{
    struct D3D9StaticBatch* batch;
    uint32_t page_id;
    bool grown;
    assert(renderer);
    assert(side_index < renderer->static_batch_count);
    batch = &renderer->static_batches[side_index];
    d3d9_static_batch_ensure_chunk_storage(batch, chunk_index + 1u);
    page_id = batch->page_ids[chunk_index];
    if( page_id != UINT32_MAX )
        return page_id;
    /* A pose's locator holds the chunk in 15 bits (D3D9_BATCH_POSE_PAGE_MASK):
     * 2 TB of vertices. A build never comes near it (d3d9_world_side_claim_pages
     * caps what it asks for). */
    assert(chunk_index <= D3D9_BATCH_POSE_PAGE_MASK);
    grown = d3d9_grow_static_pages(renderer, renderer->static_page_count + 1u);
    assert(grown);
    (void)grown; /* read by the assert alone */
    page_id = renderer->static_page_count++;
    batch->page_ids[chunk_index] = page_id;
    if( chunk_index + 1u > batch->pages_claimed )
        batch->pages_claimed = chunk_index + 1u;
    renderer->static_pages[page_id].batch_slot = side_index;
    renderer->static_pages[page_id].chunk_index = chunk_index;
    renderer->static_pages[page_id].valid = false;
    return page_id;
}

/* The pages a build of `vertices` will fill, claimed before it bakes: what
 * the page buffer has to hold is then known up front, so it is made anew
 * (and everything in it re-sent) once rather than a page at a time
 * mid-build. A page holds a little under a page of poses (none crosses
 * one), hence the extra. */
static void
d3d9_world_side_claim_pages(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    uint32_t side_index,
    uint64_t vertices)
{
    uint64_t pages = vertices / TRSPK_BATCH16_MAX_VERTICES + 2u;
    uint32_t chunk;
    if( pages > 512u )
        pages = 512u;
    for( chunk = 0u; chunk < (uint32_t)pages; chunk++ )
        (void)d3d9_world_side_claim_page(renderer, side_index, chunk);
}

/* `slot`'s build is gone: its pages stop resolving, its pose table is
 * forgotten, and the core empties the slot (trspk_world_slot_drop). Its page
 * ids and their GPU ranges stay the side's. */
static void
d3d9_world_side_drop(struct ToriPlatformWin32_Renderer_D3D9* renderer, struct TRSPK_WorldSlot* slot)
{
    struct D3D9StaticBatch* side = d3d9_world_side(renderer, slot);
    uint32_t chunk;
    for( chunk = 0u; chunk < side->page_id_capacity; chunk++ )
    {
        uint32_t const page_id = side->page_ids[chunk];
        if( page_id == UINT32_MAX )
            continue;
        assert(page_id < renderer->static_page_count);
        renderer->static_pages[page_id].valid = false;
    }
    trspk_pose_table_clear(d3d9_world_side_poses(renderer, slot));
    trspk_world_slot_drop(slot);
    d3d9_world_sides_sync(renderer);
}

static bool
d3d9_ensure_static_batch_vbo(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct D3D9StaticBatch* batch,
    uint32_t required_pages,
    bool* out_recreated)
{
    IDirect3DVertexBuffer9* replacement = NULL;
    uint32_t capacity;
    uint64_t vertex_capacity;
    uint64_t byte_capacity;
    HRESULT hr;
    if( out_recreated )
        *out_recreated = false;
    if( required_pages == 0u )
        return renderer != NULL;
    assert(renderer);
    assert(batch);
    if( batch->gpu_vbo && batch->gpu_page_capacity >= required_pages )
        return true;
    if( !renderer->device )
        return true;

    /* A first buffer is the claim exactly: a side's pages are claimed whole
     * before it bakes (d3d9_world_side_claim_pages), so doubling from 4
     * only made Civitas's 140 pages a 256-page (512 MB) buffer. A buffer
     * that has to grow still doubles: the side is kept across builds. */
    capacity = batch->gpu_page_capacity ? batch->gpu_page_capacity : required_pages;
    while( capacity < required_pages )
    {
        if( capacity > D3D9_BATCH_PAGE_LIMIT / 2u )
        {
            capacity = D3D9_BATCH_PAGE_LIMIT;
            break;
        }
        capacity *= 2u;
    }
    vertex_capacity = (uint64_t)capacity * D3D9_VBO_PAGE;
    byte_capacity = vertex_capacity * sizeof(struct TRSPK_VertexD3D9);
    if( vertex_capacity > INT_MAX || byte_capacity > UINT_MAX )
        return false;
    /* DEFAULT, not MANAGED: the runtime keeps a full sysmem mirror of every
     * MANAGED resource in-process, which doubled this arena's footprint. The
     * batch16 chunks are the restore source instead -- the arena is released
     * before Reset and every chunk of both sides re-marked dirty after
     * (d3d9_reset_device), so the next uploads refill it. */
    hr = IDirect3DDevice9_CreateVertexBuffer(
        renderer->device,
        (UINT)byte_capacity,
        D3DUSAGE_WRITEONLY,
        0u,
        D3DPOOL_DEFAULT,
        &replacement,
        NULL);
    if( FAILED(hr) )
    {
        d3d9_log_hr("CreateVertexBuffer(static batch arena)", hr);
        return false;
    }
    if( renderer->device )
        IDirect3DDevice9_SetStreamSource(renderer->device, 0u, NULL, 0u, 0u);
    if( batch->gpu_vbo )
        IDirect3DVertexBuffer9_Release(batch->gpu_vbo);
    batch->gpu_vbo = replacement;
    batch->gpu_page_capacity = capacity;
    if( out_recreated )
        *out_recreated = true;
    return true;
}

/* What `chunk_index` of `batch` baked since it last went up: its dirty span,
 * at its page. True when the chunk is on the GPU (or has nothing to send). */
static bool
d3d9_upload_static_batch_chunk(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct D3D9StaticBatch* batch,
    uint32_t chunk_index)
{
    struct TRSPK_Batch16Chunk* chunk;
    uint32_t page_id;
    uint32_t first;
    uint32_t end;
    UINT byte_offset;
    UINT byte_count;
    void* locked = NULL;
    HRESULT hr;
    assert(renderer);
    assert(batch);
    assert(batch->cpu);
    chunk = trspk_batch16_get_chunk(batch->cpu, chunk_index);
    assert(chunk);
    assert(chunk->vbo);
    if( !trspk_vbo_is_dirty(chunk->vbo) )
        return true;
    if( chunk->vertex_count == 0u )
    {
        trspk_vbo_clear_dirty(chunk->vbo);
        return true;
    }
    if( !renderer->device || !batch->gpu_vbo || chunk_index >= batch->gpu_page_capacity )
        return false;
    assert(chunk_index < batch->page_id_capacity);
    page_id = batch->page_ids[chunk_index];
    if( page_id == UINT32_MAX )
        return false;
    /* The chunk's own dirty span, when it has one; a fresh page sends all. */
    first = 0u;
    end = chunk->vertex_count;
    if( chunk->vbo->dirty_end > chunk->vbo->dirty_first )
    {
        first = chunk->vbo->dirty_first;
        end = chunk->vbo->dirty_end < chunk->vertex_count ? chunk->vbo->dirty_end
                                                          : chunk->vertex_count;
        if( first > end )
            first = end;
    }
    if( first < end )
    {
        byte_offset = (UINT)(((uint64_t)chunk_index * D3D9_VBO_PAGE + first) *
                             sizeof(struct TRSPK_VertexD3D9));
        byte_count = (UINT)((end - first) * sizeof(struct TRSPK_VertexD3D9));
        hr = IDirect3DVertexBuffer9_Lock(
            batch->gpu_vbo,
            byte_offset,
            byte_count,
            &locked,
            0u);
        if( FAILED(hr) )
        {
            d3d9_log_hr("Lock(static batch vertex buffer)", hr);
            return false;
        }
        d3d9_copy_vbo(locked, chunk->vbo, first, end);
        hr = IDirect3DVertexBuffer9_Unlock(batch->gpu_vbo);
        if( FAILED(hr) )
        {
            d3d9_log_hr("Unlock(static batch vertex buffer)", hr);
            return false;
        }
    }
    trspk_vbo_clear_dirty(chunk->vbo);
    return true;
}

/* The page buffer is new (made, grown, or lost to a device Reset): no page's
 * bytes are on the GPU. Both sides' chunks go up again from their CPU
 * copies -- the drawn build's before its next draw, the stage's before it is
 * reported prepared. */
static void
d3d9_mark_static_side_dirty(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct D3D9StaticBatch* batch)
{
    uint32_t chunk_count;
    uint32_t chunk_index;
    assert(renderer);
    assert(batch);
    if( !batch->cpu )
        return;
    chunk_count = trspk_batch16_chunk_count(batch->cpu);
    for( chunk_index = 0u; chunk_index < chunk_count; chunk_index++ )
    {
        struct TRSPK_Batch16Chunk* chunk =
            trspk_batch16_get_chunk(batch->cpu, chunk_index);
        if( chunk && chunk->vbo )
            trspk_vbo_set_dirty(chunk->vbo);
    }
    if( batch == &renderer->static_batches[renderer->world_side] )
        renderer->static_batch_upload_pending = true;
}

static void
d3d9_mark_static_batches_dirty(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    uint32_t batch_slot;
    assert(renderer);
    for( batch_slot = 0u; batch_slot < renderer->static_batch_count; batch_slot++ )
        d3d9_mark_static_side_dirty(renderer, &renderer->static_batches[batch_slot]);
}

/* `batch`'s buffer holds every page the side has claimed; when it had to be
 * made anew, every chunk of the side goes up again. */
static bool
d3d9_static_pages_ensure(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct D3D9StaticBatch* batch)
{
    bool recreated = false;
    if( !d3d9_ensure_static_batch_vbo(renderer, batch, batch->pages_claimed, &recreated) )
        return false;
    if( recreated )
        d3d9_mark_static_side_dirty(renderer, batch);
    return true;
}

/* Every chunk of `batch` that baked since its last upload. True when all of
 * the side is on the GPU. */
static bool
d3d9_upload_static_side(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct D3D9StaticBatch* batch)
{
    uint32_t chunk_count;
    uint32_t chunk;
    bool whole = true;
    if( !batch->cpu )
        return true;
    chunk_count = trspk_batch16_chunk_count(batch->cpu);
    for( chunk = 0u; chunk < chunk_count; chunk++ )
        whole = d3d9_upload_static_batch_chunk(renderer, batch, chunk) && whole;
    return whole;
}

/* The drawn build's bakes since the last upload, before the draw that reads
 * them. */
static bool
d3d9_upload_dirty_static_batches(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    assert(renderer);
    if( !renderer->static_batch_upload_pending )
        return true;
    /* A device Reset releases the DEFAULT-pool arena; rebuild it before
     * uploading. If it came back fresh, no page's contents survived. */
    if( !d3d9_static_pages_ensure(renderer, d3d9_world_side(renderer, &renderer->build.world)) )
        return false;
    if( !d3d9_upload_static_side(renderer, d3d9_world_side(renderer, &renderer->build.world)) )
        return false;
    renderer->static_batch_upload_pending = false;
    return true;
}

/* The drawn build's page `chunk_index` (what a batch pose's locator names,
 * and what a draw's page base is a multiple of): its side, its CPU chunk and
 * its side's buffer. False when the drawn build has no such baked page. */
static bool
d3d9_resolve_static_page(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    uint32_t chunk_index,
    struct D3D9StaticBatch** out_batch,
    struct TRSPK_Batch16Chunk** out_chunk,
    IDirect3DVertexBuffer9** out_vbo)
{
    struct D3D9StaticBatch* batch;
    struct TRSPK_Batch16Chunk* chunk;
    uint32_t page_id;
    assert(renderer);
    batch = &renderer->static_batches[renderer->world_side];
    if( !batch->active || !batch->cpu || chunk_index >= batch->page_id_capacity ||
        chunk_index >= trspk_batch16_chunk_count(batch->cpu) )
        return false;
    page_id = batch->page_ids[chunk_index];
    if( page_id == UINT32_MAX || !renderer->static_pages[page_id].valid )
        return false;
    chunk = trspk_batch16_get_chunk(batch->cpu, chunk_index);
    if( !chunk )
        return false;
    if( out_batch )
        *out_batch = batch;
    if( out_chunk )
        *out_chunk = chunk;
    if( out_vbo )
        *out_vbo = batch->gpu_vbo;
    return true;
}

static bool
d3d9_ensure_ibo(struct ToriPlatformWin32_Renderer_D3D9* renderer, uint32_t index_count)
{
    uint32_t capacity;
    HRESULT hr;
    if( renderer->ibo && renderer->gpu_ibo_capacity >= index_count )
        return true;
    capacity = renderer->gpu_ibo_capacity ? renderer->gpu_ibo_capacity : D3D9_GPU_BUFFER_INIT;
    while( capacity < index_count )
        capacity *= 2u;
    if( renderer->ibo )
        IDirect3DIndexBuffer9_Release(renderer->ibo);
    renderer->ibo = NULL;
    hr = IDirect3DDevice9_CreateIndexBuffer(
        renderer->device,
        (UINT)(capacity * sizeof(uint16_t)),
        D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY,
        D3DFMT_INDEX16,
        D3DPOOL_DEFAULT,
        &renderer->ibo,
        NULL);
    if( FAILED(hr) )
    {
        renderer->gpu_ibo_capacity = 0u;
        d3d9_log_hr("CreateIndexBuffer", hr);
        return false;
    }
    renderer->gpu_ibo_capacity = capacity;
    return true;
}

static void
d3d9_reset_group(struct D3D9ModelGroup* group)
{
    if( group->arena )
        trspk_modelarena_clear(group->arena);
}

static void
d3d9_rebuild_static_pose_table(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct TRSPK_ModelArena* arena;
    uint32_t slot_index;

    assert(renderer);
    arena = renderer->groups[TRSPK_VBO_GROUP_STATIC].arena;
    trspk_pose_table_clear(&renderer->poses);
    if( !arena )
        return;

    for( slot_index = 0u; slot_index < arena->slot_count; slot_index++ )
    {
        const struct TRSPK_ModelSlot* slot = &arena->slots[slot_index];
        int anim_index;
        int pose_id;
        if( !trspk_modelslot_is_alive(slot) || slot->element_id < 0 ||
            slot->pose_id < 0 )
            continue;
        anim_index = slot->pose_id % TRSPK_POSE_TRACK_COUNT;
        pose_id = slot->pose_id / TRSPK_POSE_TRACK_COUNT;
        trspk_pose_table_relocate(
            &renderer->poses,
            slot->element_id,
            anim_index,
            pose_id,
            slot->vertex_base);
    }
}

static void
d3d9_compact_static_group(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct TRSPK_ModelArena* arena;
    struct TRSPK_ModelArenaGCResult result;
    assert(renderer);
    arena = renderer->groups[TRSPK_VBO_GROUP_STATIC].arena;
    if( !arena )
        return;
    result = trspk_modelarena_gc(arena);
    if( result.did_compact )
        d3d9_rebuild_static_pose_table(renderer);
}

/* The cap on cached poses -- every frame of a region's animated scenery
 * otherwise stays baked for the region's life -- once a frame, before any
 * command reads the pose table, and the gc that reclaims what it took
 * (trspk_pose_cache_trim). */
static void
d3d9_trim_static_group(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct TRSPK_ModelArena* arena;
    assert(renderer);
    arena = renderer->groups[TRSPK_VBO_GROUP_STATIC].arena;
    if( !arena )
        return;
    trspk_pose_table_tick(&renderer->poses);
    if( trspk_pose_cache_trim(&renderer->poses, arena, TRSPK_POSE_CACHE_VERTICES) )
        d3d9_compact_static_group(renderer);
}

static bool
d3d9_pose_element_is_retained(
    const struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id)
{
    uint32_t element_index;
    int track;
    if( element_id < 0 )
        return false;
    assert(renderer);
    element_index = (uint32_t)ToriDraw_ElementIndexOfRaw(element_id);
    for( track = 0; track < TRSPK_POSE_TRACK_COUNT; track++ )
        if( renderer->poses.elements &&
            element_index < renderer->poses.element_count &&
            renderer->poses.elements[element_index].tracks[track].pose_count > 0u )
            return true;
    return false;
}

static bool
d3d9_pose_track_is_retained(
    const struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id,
    int anim_index)
{
    uint32_t element_index;
    if( element_id < 0 || anim_index < 0 || anim_index >= TRSPK_POSE_TRACK_COUNT )
        return false;
    assert(renderer);
    element_index = (uint32_t)ToriDraw_ElementIndexOfRaw(element_id);
    return renderer->poses.elements && element_index < renderer->poses.element_count &&
        renderer->poses.elements[element_index].tracks[anim_index].pose_count > 0u;
}

static bool
d3d9_bake_pose_vertices(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base,
    struct ToriDraw_ModelHandle model_handle,
    const struct ToriDraw_Position* world_position)
{
    struct TRSPK_WorldPlacement placement;
    int face_count;
    uint32_t face_index;

    assert(renderer);
    assert(vbo);
    assert(triangles);
    if( !renderer->scene )
        return false;
    face_count = trspk_toridraw_face_count(model_handle);
    if( face_count <= 0 )
        return false;

    /* Every vertex of this model is placed by the same rotation, so it is
     * resolved here rather than inside the per-corner transform. */
    trspk_toridraw_placement_init(&placement, world_position);

    for( face_index = 0u; face_index < (uint32_t)face_count; face_index++ )
    {
        struct TRSPK_ToriDrawBakeFaceVerts face;
        struct D3D9AtlasTileUV tile;
        uint32_t vertex = vertex_base + face_index * 3u;
        float ua;
        float va;
        float ub;
        float vb;
        float uc;
        float vc;
        float tex_id_f;
        int triangle_config = TRSPK_TRIANGLES_ATLAS;
        int slot = 0;
        bool missing_texture_slot = false;

        /* No memset: bake_face_handle either fills every field this loop
         * reads, or returns false and the face is skipped. Zeroing 128 bytes
         * per face to then overwrite all of them is pure cost. */
        if( !trspk_toridraw_bake_face_handle(
                model_handle,
                face_index,
                &placement,
                renderer->scene,
                true,
                TRSPK_BAKE_COLOR_ARGB,
                &face) )
            continue;

        if( face.tex_id >= 0 && face.is_animated &&
            d3d9_ensure_animated_texture(renderer, face.tex_id) )
        {
            triangle_config = face.tex_id;
            ua = face.uv.u1;
            va = face.uv.v1;
            ub = face.uv.u2;
            vb = face.uv.v2;
            uc = face.uv.u3;
            vc = face.uv.v3;
            d3d9_map_animated_uv(&ua, &va);
            d3d9_map_animated_uv(&ub, &vb);
            d3d9_map_animated_uv(&uc, &vc);
        }
        else
        {
            if( face.tex_id >= 0 )
            {
                /* Reserve and encode the final tile even when the texture is
                 * still loading.  The old fallback left retained vertices on
                 * white slot zero forever after the asynchronous upload filled
                 * a different tile. */
                int assigned = d3d9_texture_slot(renderer, face.tex_id);
                if( assigned >= 0 )
                {
                    slot = assigned;
                    (void)d3d9_ensure_static_texture(renderer, face.tex_id);
                }
                else
                    missing_texture_slot = true;
            }
            /* One tile for the whole face; the three corners only clamp and
             * scale into it. */
            d3d9_atlas_tile_uv_begin(face.tex_id >= 0 ? slot : -1, &tile);
            d3d9_atlas_tile_uv_map(&tile, face.uv.u1, face.uv.v1, &ua, &va);
            d3d9_atlas_tile_uv_map(&tile, face.uv.u2, face.uv.v2, &ub, &vb);
            d3d9_atlas_tile_uv_map(&tile, face.uv.u3, face.uv.v3, &uc, &vc);
        }

        if( missing_texture_slot )
        {
            /* Slot zero is intentionally opaque white for genuinely
             * untextured faces.  An invalid/full textured face must not use it
             * as a visible fallback. */
            face.argb_a &= 0x00FFFFFFu;
            face.argb_b &= 0x00FFFFFFu;
            face.argb_c &= 0x00FFFFFFu;
        }

        tex_id_f = (float)face.tex_id;
        trspk_triangles_set(
            triangles,
            trspk_triangles_index_from_vertex(vertex),
            triangle_config);
        trspk_vbo_write_vertex_d3d9_argb(
            vbo, vertex, face.wx_a, face.wy_a, face.wz_a, face.argb_a, ua, va,
            tex_id_f);
        trspk_vbo_write_vertex_d3d9_argb(
            vbo, vertex + 1u, face.wx_b, face.wy_b, face.wz_b, face.argb_b, ub, vb,
            tex_id_f);
        trspk_vbo_write_vertex_d3d9_argb(
            vbo, vertex + 2u, face.wx_c, face.wy_c, face.wz_c, face.argb_c, uc, vc,
            tex_id_f);
        /* texdata[1]: twice the face's rev-241 depth bias [class174.field2408],
         * which the win64 OSRS renderers' vertex shader keys depth with (and
         * no fixed-function stage reads: D3D9_WORLD_FVF has one texcoord). */
        if( ToriDraw_ModelKindIsFull(model_handle.kind) &&
            model_handle.u.model.model->face_z_offsets )
        {
            float const depth_bias =
                2.0f * (float)model_handle.u.model.model->face_z_offsets[face_index];
            struct TRSPK_VertexD3D9* const corners =
                (struct TRSPK_VertexD3D9*)trspk_vbo_span(vbo, vertex, 3u);
            corners[0].texdata[1] = depth_bias;
            corners[1].texdata[1] = depth_bias;
            corners[2].texdata[1] = depth_bias;
        }
    }

    /* Once for the model rather than three times per face -- and as a
     * RANGE, because this model is the only part of a shared retained
     * buffer that changed. */
    trspk_vbo_mark_dirty_range(vbo, vertex_base, (uint32_t)face_count * 3u);
    return true;
}
static uint32_t
d3d9_bake_into_arena(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct D3D9ModelGroup* group,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle model_handle,
    const struct ToriDraw_Position* world_position,
    bool update_pose_table)
{
    int face_count;
    uint32_t vertex_count;
    int arena_element_id;
    int arena_pose_id;
    uint32_t slot_index;
    const struct TRSPK_ModelSlot* model_slot;

    assert(renderer);
    assert(group);
    if( !renderer->scene || !group->arena || !group->vbo_cpu )
        return UINT32_MAX;
    face_count = trspk_toridraw_face_count(model_handle);
    if( face_count <= 0 || (uint32_t)face_count > UINT32_MAX / 3u )
        return UINT32_MAX;
    vertex_count = (uint32_t)face_count * 3u;
    if( vertex_count > TRSPK_BATCH16_MAX_VERTICES )
    {
        TORIRS_ERR("D3D9: model has %lu vertices and cannot fit a 16-bit TRSPK page\n",
            (unsigned long)vertex_count);
        return UINT32_MAX;
    }

    anim_index = d3d9_clampi(anim_index, 0, TRSPK_POSE_TRACK_COUNT - 1);
    if( pose_id < 0 )
        pose_id = 0;
    if( pose_id > (INT_MAX - anim_index) / TRSPK_POSE_TRACK_COUNT )
        return UINT32_MAX;
    arena_element_id = element_id >= 0 ? element_id : 0;
    arena_pose_id = pose_id * TRSPK_POSE_TRACK_COUNT + anim_index;

    if( update_pose_table && element_id < 0 )
        update_pose_table = false;
    if( update_pose_table )
    {
        uint32_t old_slot =
            trspk_modelarena_find(group->arena, arena_element_id, arena_pose_id);
        if( old_slot != TRSPK_MODELSLOT_NULL_IDX )
        {
            trspk_modelarena_unload(group->arena, old_slot);
            if( group == &renderer->groups[TRSPK_VBO_GROUP_STATIC] )
                d3d9_compact_static_group(renderer);
        }
    }
    slot_index = trspk_modelarena_load(
        group->arena, arena_element_id, arena_pose_id, vertex_count);
    model_slot = trspk_modelarena_get(group->arena, slot_index);
    if( !model_slot || !d3d9_bake_pose_vertices(
            renderer,
            group->vbo_cpu,
            &group->triangles,
            model_slot->vertex_base,
            model_handle,
            world_position) )
        return UINT32_MAX;

    if( update_pose_table )
    {
        trspk_pose_table_set(
            &renderer->poses,
            element_id,
            anim_index,
            pose_id,
            model_slot->vertex_base);
        d3d9_zbuffer_pose_baked(
            renderer, element_id, anim_index, pose_id, model_handle);
        d3d9_batch_detach(renderer, element_id);
    }
    return model_slot->vertex_base;
}

static void
d3d9_model_unload(struct ToriPlatformWin32_Renderer_D3D9* renderer, int element_id)
{
    assert(renderer);
    /* The arena's copy goes here; the batch's stays in its pages until the
     * next build, but no draw resolves this element to it again. Nor is a
     * pose of its announced tracks baked from a model that may be gone. */
    d3d9_batch_detach(renderer, element_id);
    trspk_anim_track_forget_element(&renderer->anim_tracks, element_id);
    if( !renderer || element_id < 0 ||
        !renderer->groups[TRSPK_VBO_GROUP_STATIC].arena ||
        !d3d9_pose_element_is_retained(renderer, element_id) )
        return;
    trspk_modelarena_unload_element(
        renderer->groups[TRSPK_VBO_GROUP_STATIC].arena, element_id);
    trspk_pose_table_remove_element(&renderer->poses, element_id);
    d3d9_zbuffer_element_dropped(renderer, element_id);
    d3d9_compact_static_group(renderer);
}

static void
d3d9_animation_track_unload(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id,
    int anim_index)
{
    struct TRSPK_ModelArena* arena;
    uint32_t slot_index;

    /* A pose-track unload likewise must not punch holes in a committed batch. */
    if( element_id < 0 || anim_index < 0 || anim_index >= TRSPK_POSE_TRACK_COUNT )
        return;
    assert(renderer);
    /* Announced but never drawn is still announced: forgotten either way. */
    trspk_anim_track_forget(&renderer->anim_tracks, element_id, anim_index);
    arena = renderer->groups[TRSPK_VBO_GROUP_STATIC].arena;
    if( !arena || !d3d9_pose_track_is_retained(renderer, element_id, anim_index) )
        return;

    for( slot_index = 0u; slot_index < arena->slot_count; slot_index++ )
    {
        const struct TRSPK_ModelSlot* slot = &arena->slots[slot_index];
        if( trspk_modelslot_is_alive(slot) && slot->element_id == element_id &&
            slot->pose_id % TRSPK_POSE_TRACK_COUNT == anim_index )
            trspk_modelarena_unload(arena, slot_index);
    }
    trspk_pose_table_remove_track(&renderer->poses, element_id, anim_index);
    d3d9_zbuffer_track_dropped(renderer, element_id, anim_index);
    d3d9_compact_static_group(renderer);
}

static void
d3d9_model_load(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_ModelLoad* command)
{
    assert(command);
    if( command->element_id < 0 || command->model.kind == TORIDRAWMK_NONE )
        return;
    /* A model replacement invalidates every pose from the old geometry, not
     * only the rest-pose slot. */
    d3d9_model_unload(renderer, command->element_id);
    (void)d3d9_bake_into_arena(
        renderer,
        &renderer->groups[TRSPK_VBO_GROUP_STATIC],
        command->element_id,
        0,
        0,
        command->model,
        &command->world_position,
        true);
}

/*
 * One frame of ANIM_LOAD's animation, posed into a throwaway model at render
 * scale: what d3d9_animation_load baked for every frame, now baked for the
 * one a draw asks for (d3d9_bake_track_pose). NULL when the copy failed;
 * otherwise the caller bakes it and ToriDraw_ModelFree's it.
 */
static struct ToriDraw_Model*
d3d9_animation_pose_frame(
    const struct ToriRS_RenderCommand_AnimLoad* command,
    int frame)
{
    struct ToriDraw_Animation* animation = command->animation;
    struct ToriDraw_SkeletalAnim* skeletal = animation->skeletal;
    struct ToriDraw_Model* source = command->model.u.model.model;
    struct ToriDraw_Model* baked = ToriDraw_ModelCopy(source);
    const struct ToriDraw_ModelCold* source_bind = ToriDraw_ModelColdRead(source);
    bool posed = false;
    if( !baked )
        return NULL;

    /* A lazy retained bake can run after the scene model was posed for a
     * previous draw.  ModelCopy copies the current vertices, not the
     * captured rest arrays, so explicitly seed the copy from the source's
     * rest pose when one exists. */
    if( source_bind->original_vertices_x && source_bind->original_vertices_y &&
        source_bind->original_vertices_z && baked->vertex_count == source->vertex_count )
    {
        size_t vertex_bytes =
            (size_t)baked->vertex_count * sizeof(*baked->vertices_x);
        memcpy(baked->vertices_x, source_bind->original_vertices_x, vertex_bytes);
        memcpy(baked->vertices_y, source_bind->original_vertices_y, vertex_bytes);
        memcpy(baked->vertices_z, source_bind->original_vertices_z, vertex_bytes);
    }
    if( baked->face_alphas && source_bind->original_face_alphas &&
        baked->face_count == source->face_count )
        memcpy(
            baked->face_alphas,
            source_bind->original_face_alphas,
            (size_t)baked->face_count * sizeof(*baked->face_alphas));

    ToriDraw_ModelCaptureOriginalVertices(baked);
    const struct ToriDraw_ModelCold* skin = ToriDraw_ModelColdRead(baked);
    /* Missing/empty cache frames hold the rest pose.  Calling the classic
     * animator for one would assert instead of producing that pose. */
    if( skeletal )
    {
        int skeletal_frame = frame < skeletal->frame_count ? frame : 0;
        if( skeletal->frame_count > 0 && ToriDraw_SkeletalTrackBaked(&skeletal->palette) &&
            skin->animaya_vertex_count > 0 && skin->animaya_group_counts &&
            skin->animaya_groups && skin->animaya_scales )
        {
            ToriDraw_ModelAnimateSkeletal(baked, skeletal, skeletal_frame);
            posed = true;
        }
    }
    else if( animation->frames[frame].length > 0 )
    {
        ToriDraw_ModelAnimateFrame(
            baked, animation->base, &animation->frames[frame]);
        posed = true;
    }
    /* Every pose that DID run has already re-applied the model's
     * post-animation resize; the rest pose is the one path that has not,
     * and it still has to be baked at render scale. */
    if( !posed )
        ToriDraw_ModelApplyPostTransforms(baked);
    return baked;
}

static void
d3d9_animation_load(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_AnimLoad* command)
{
    struct ToriDraw_Animation* animation;
    int anim_index;
    assert(command);
    if( command->element_id < 0 ||
        !command->animation ||
        command->animation->frame_count <= 0 ||
        !ToriDraw_ModelKindIsFull(command->model.kind) ||
        !command->model.u.model.model )
        return;
    animation = command->animation;
    if( !animation->skeletal && (!animation->base || !animation->frames) )
        return;

    anim_index = d3d9_clampi(command->anim_index, 0, TRSPK_POSE_TRACK_COUNT - 1);
    /* Pose keys do not carry a sequence id.  Clear the old track so frame zero
     * cannot keep resolving to MODEL_LOAD's rest pose and a shorter replacement
     * cannot serve stale tail frames. */
    d3d9_animation_track_unload(renderer, command->element_id, anim_index);
    /* Announced, not baked: each pose is baked the first time a draw asks
     * for it (d3d9_draw_model -> d3d9_bake_track_pose). What baking every
     * frame used to do as a side effect, the build stops describing it. */
    d3d9_batch_detach(renderer, command->element_id);
    trspk_anim_track_announce(
        &renderer->anim_tracks,
        command->element_id,
        anim_index,
        command->model.u.model.model,
        command->animation,
        &command->world_position);
}

/* The draw's pose of an announced track, baked into the static arena under
 * the announced id (and classified there, d3d9_bake_into_arena). False when
 * no track matches it. */
static bool
d3d9_bake_track_pose(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    int anim_index,
    int pose_id,
    uint32_t* out_vertex_base)
{
    const struct TRSPK_AnimTrack* track;
    struct ToriRS_RenderCommand_AnimLoad load;
    struct ToriDraw_ModelHandle handle;
    struct ToriDraw_Model* baked;
    uint32_t vertex_base;

    assert(renderer);
    assert(command);
    assert(out_vertex_base);
    if( !command->animation || command->element_id < 0 ||
        !ToriDraw_ModelKindIsFull(command->model.kind) || pose_id < 0 ||
        pose_id >= command->animation->frame_count )
        return false;
    track = trspk_anim_track_match(
        &renderer->anim_tracks,
        command->element_id,
        anim_index,
        command->model.u.model.model,
        command->animation);
    if( !track )
        return false;
    /* The pose ANIM_LOAD would have baked for this frame: the announced
     * model's rest pose, posed, at the announced placement, under the
     * announced id. */
    memset(&load, 0, sizeof(load));
    load.element_id = track->announced_id;
    load.anim_index = anim_index;
    load.animation = command->animation;
    load.model = command->model;
    load.world_position = track->world_position;
    baked = d3d9_animation_pose_frame(&load, pose_id);
    if( !baked )
        return false;
    memset(&handle, 0, sizeof(handle));
    handle.kind = TORIDRAWMK_MODEL;
    handle.u.model.model = baked;
    vertex_base = d3d9_bake_into_arena(
        renderer,
        &renderer->groups[TRSPK_VBO_GROUP_STATIC],
        track->announced_id,
        anim_index,
        pose_id,
        handle,
        &track->world_position,
        true);
    ToriDraw_ModelFree(baked);
    if( vertex_base == UINT32_MAX )
        return false;
    *out_vertex_base = vertex_base;
    return true;
}

bool
d3d9_reserve_model_indices(struct ToriPlatformWin32_Renderer_D3D9* renderer, uint32_t needed)
{
    uint16_t* grown;
    uint32_t capacity;
    size_t byte_count;
    assert(renderer);
    if( needed <= renderer->model_index_capacity )
        return true;
    capacity = renderer->model_index_capacity
        ? renderer->model_index_capacity
        : 256u;
    while( capacity < needed )
    {
        if( capacity > UINT32_MAX / 2u )
        {
            capacity = needed;
            break;
        }
        capacity *= 2u;
    }
    byte_count = (size_t)capacity * sizeof(*grown);
    if( capacity != 0u && byte_count / sizeof(*grown) != capacity )
        return false;
    grown = (uint16_t*)ToriMem_Realloc(ToriMem_Renderer(), renderer->model_indices, byte_count);
    assert(grown);
    renderer->model_indices = grown;
    renderer->model_index_capacity = capacity;
    return true;
}

/*
 * BEGIN_3D's camera and viewport. False: no device, and no pass. The world
 * passes compose this, their depth clear, d3d9_begin_3d_matrices, their
 * projection depth, then d3d9_begin_3d_transforms.
 */
bool
d3d9_begin_3d_viewport(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Begin3D* command)
{
    const struct ToriDraw_ViewPort* viewport;
    int pass_w;
    int pass_h;
    int logical_x;
    int logical_y;
    D3DVIEWPORT9 d3d_viewport;

    if( !renderer->device )
        return false;
    assert(command);
    if( renderer->ibo_chain )
        trspk_ibochain_reset(renderer->ibo_chain);
    renderer->cur_3d = *command;
    renderer->has_3d = true;
    renderer->in3d = true;
    /* Publish the prepared camera block.
     *
     * The SSE2 projection kernels are gated on
     * `scene->projection_prepared_camera_source == camera`, and only the SDL2
     * soft3d renderer ever published it -- so on this lane the pointer was
     * always NULL, the gate was always false, and every model in every frame
     * took the scalar fallback. The pointer has to be the same one the
     * projection is called with, which is &renderer->cur_3d.camera below. */
    if( renderer->scene )
        ToriDraw_ScenePrepareProjectionCamera(renderer->scene, &renderer->cur_3d.camera);
    viewport = &renderer->cur_3d.view_port;
    pass_w = viewport->width > 0 ? viewport->width : renderer->width;
    pass_h = viewport->height > 0 ? viewport->height : renderer->height;
    logical_x = viewport->x_center - pass_w / 2;
    logical_y = viewport->y_center - pass_h / 2;

    memset(&d3d_viewport, 0, sizeof(d3d_viewport));
    d3d_viewport.X = (DWORD)d3d9_clampi(
        renderer->lb_x + logical_x * renderer->lb_w / renderer->width,
        0,
        renderer->target_w - 1);
    d3d_viewport.Y = (DWORD)d3d9_clampi(
        renderer->lb_y + logical_y * renderer->lb_h / renderer->height,
        0,
        renderer->target_h - 1);
    d3d_viewport.Width = (DWORD)d3d9_clampi(
        pass_w * renderer->lb_w / renderer->width,
        1,
        renderer->target_w - (int)d3d_viewport.X);
    d3d_viewport.Height = (DWORD)d3d9_clampi(
        pass_h * renderer->lb_h / renderer->height,
        1,
        renderer->target_h - (int)d3d_viewport.Y);
    d3d_viewport.MinZ = 0.0f;
    d3d_viewport.MaxZ = 1.0f;
    renderer->world_viewport = d3d_viewport;
    IDirect3DDevice9_SetViewport(renderer->device, &d3d_viewport);
    return true;
}

/* The pass's view and projection from its camera (renderer->view, ->proj). */
void
d3d9_begin_3d_matrices(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Begin3D* command)
{
    const struct ToriDraw_ViewPort* viewport = &renderer->cur_3d.view_port;
    int const pass_w = viewport->width > 0 ? viewport->width : renderer->width;
    int const pass_h = viewport->height > 0 ? viewport->height : renderer->height;
    trspk_pose_pool_tick(&renderer->pose_pool);
    trspk_compute_pass_matrices(
        renderer->view,
        renderer->proj,
        (float)command->camera_position.x,
        (float)command->camera_position.y,
        (float)command->camera_position.z,
        ToriDraw_AngleToRadians(command->camera.pitch),
        ToriDraw_AngleToRadians(command->camera.yaw),
        pass_w,
        pass_h,
        /* See the note at the GL caller: this used to project at a hardcoded
         * 512 regardless of what the camera asked for. */
        (int)command->camera.projection_mode,
        command->camera.projection_scale,
        command->camera.fov_rpi2048,
        command->camera.parallel_zoom16);
}

/* The pass's matrices to the device, and the per-frame groups emptied. */
void
d3d9_begin_3d_transforms(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    D3DMATRIX view;
    D3DMATRIX projection;
    D3DMATRIX world;
    uint32_t group;
    d3d9_float16_to_matrix(renderer->view, &view);
    d3d9_float16_to_matrix(renderer->proj, &projection);
    d3d9_identity(&world);
    IDirect3DDevice9_SetTransform(renderer->device, D3DTS_WORLD, &world);
    /* No zone placed yet; a vertex-shader lane says what it set after this
     * (d3d9_draw_range translates it for a zone). */
    renderer->zone_origin_x = 0;
    renderer->zone_origin_z = 0;
    renderer->vs_zone_constants = false;
    renderer->vs_projector_bound = false;
    IDirect3DDevice9_SetTransform(renderer->device, D3DTS_VIEW, &view);
    IDirect3DDevice9_SetTransform(renderer->device, D3DTS_PROJECTION, &projection);

    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
        if( renderer->groups[group].reset_each_frame )
            d3d9_reset_group(&renderer->groups[group]);
}

static void
d3d9_begin_3d(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Begin3D* command)
{
    if( !d3d9_begin_3d_viewport(renderer, command) )
        return;
    if( renderer->zbuffer )
        d3d9_zbuffer_begin_pass(renderer);
    d3d9_begin_3d_matrices(renderer, command);
    if( renderer->zbuffer )
        d3d9_zbuffer_setup_projection(renderer, command);
    else
        d3d9_painter_setup_projection(renderer, command);
    d3d9_begin_3d_transforms(renderer);
}

/*
 * A dynamic model into this frame's arena: from the pose pool when the same
 * model in the same pose at the same place was baked recently
 * (render/trspk_pose_pool.h), baked otherwise.
 */
static uint32_t
d3d9_bake_dynamic(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct D3D9ModelGroup* group,
    const struct ToriRS_RenderCommand_Model* command,
    int anim_index,
    int pose_id)
{
    struct TRSPK_PoseKey key;
    uint32_t vertex_base;
    bool const keyed = trspk_pose_key_for_command(renderer->scene, command, &key);
    anim_index = d3d9_clampi(anim_index, 0, TRSPK_POSE_TRACK_COUNT - 1);
    if( keyed && pose_id >= 0 && pose_id <= (INT_MAX - anim_index) / TRSPK_POSE_TRACK_COUNT )
    {
        vertex_base = trspk_pose_pool_place(&renderer->pose_pool, &key, group->arena,
            group->vbo_cpu, &group->triangles, command->element_id,
            pose_id * TRSPK_POSE_TRACK_COUNT + anim_index);
        if( vertex_base != UINT32_MAX )
            return vertex_base;
    }
    vertex_base = d3d9_bake_into_arena(
        renderer,
        group,
        command->element_id,
        anim_index,
        pose_id,
        command->model,
        &command->world_position,
        false);
    if( keyed && vertex_base != UINT32_MAX )
        trspk_pose_pool_store(&renderer->pose_pool, &key, group->vbo_cpu, &group->triangles,
            vertex_base, (uint32_t)trspk_toridraw_face_count(command->model) * 3u);
    return vertex_base;
}

/* The pick for a model whose projection is on the scene's bench. */
static void
d3d9_pick_test(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Model* command)
{
    if( renderer->pick_enabled && command->pickable && command->element_id >= 0 &&
        (command->pick_aabb
             ? ToriDraw_ProjectedModelBoxHitTest(renderer->scene, command->model, &renderer->cur_3d.view_port, renderer->pick_mouse_x, renderer->pick_mouse_y)
         : command->pick_terrain
             ? ToriDraw_ProjectedTileMouseHitTest(
                   renderer->scene,
                   command->model,
                   &renderer->cur_3d.view_port,
                   renderer->pick_mouse_x,
                   renderer->pick_mouse_y)
             : ToriDraw_ProjectedModelMouseHitTest(
                   renderer->scene,
                   command->model,
                   &renderer->cur_3d.view_port,
                   renderer->pick_mouse_x,
                   renderer->pick_mouse_y)) )
        ToriRS_PickHitsAdd(
            &renderer->pick_hits,
            command->element_id,
            command->pick_terrain,
            command->pick_tile_x,
            command->pick_tile_z,
            command->pick_tile_level,
            command->pick_view);
}

/* A draw's model up to the point a world pass takes over: false when there
 * is nothing to draw. Applies the element's animation to the scene's copy. */
bool
d3d9_model_begin(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Model* command)
{
    assert(command);
    if( !renderer->has_3d ||
        !renderer->scene ||
        !renderer->ibo_chain ||
        command->model.kind == TORIDRAWMK_NONE )
        return false;
    if( command->animation && command->element_id >= 0 )
        ToriDraw_SceneElementApplyAnimation(
            renderer->scene,
            command->element_id,
            command->anim_index == 0,
            command->anim_frame);
    return true;
}

/*
 * A depth-buffered pass's cull and pick. The pass draws the baked vertices and
 * lets the GPU test depth, so the software projection is wanted for the pick
 * only (and a blended model's face sort, which the emitter projects for
 * itself). The cylinder cull decides visibility without projecting a vertex
 * and says whether the cursor could be on the model; only then -- or for a
 * box pick, whose box can outgrow a small model -- is it projected. False:
 * not visible. `projected`: the scene's bench holds this model's projection.
 */
bool
d3d9_model_cull_depth(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    bool* projected)
{
    struct ToriDraw_Position projected_position = command->position;
    bool const pick_wanted =
        renderer->pick_enabled && command->pickable && command->element_id >= 0;
    bool cursor_inside = false;
    *projected = false;
    if( ToriDraw_RenderModel1CullPoint(
            command->model,
            renderer->scene,
            &projected_position,
            &renderer->cur_3d.view_port,
            &renderer->cur_3d.camera,
            renderer->pick_mouse_x,
            renderer->pick_mouse_y,
            pick_wanted && !command->pick_aabb ? &cursor_inside : NULL) !=
        TORIDRAW_CULL_VISIBLE )
        return false;
    if( pick_wanted && (command->pick_aabb || cursor_inside) )
    {
        if( ToriDraw_RenderModel1ProjectWithTable(
                command->model,
                renderer->scene,
                &projected_position,
                &renderer->cur_3d.view_port,
                &renderer->cur_3d.camera,
                renderer->kernel) != TORIDRAW_CULL_VISIBLE )
            return false;
        *projected = true;
        d3d9_pick_test(renderer, command);
    }
    return true;
}

/*
 * A static draw of (element, track, pose) from a presented zone
 * (core/trspk_zone.h): its zone's binding and the record's first vertex in
 * the zone's buffer. False when no zone holds it (the other paths). Asked
 * after trspk_bake_hold, which held it if its zone is not up.
 */
static bool
d3d9_zone_place(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t* out_binding,
    uint32_t* out_vertex_base)
{
    struct TRSPK_ZoneRecord const* record;
    int r;
    assert(renderer);
    assert(out_binding);
    assert(out_vertex_base);
    r = trspk_zone_find(renderer->bake.zones, element_id, anim_index, pose_id);
    if( r < 0 )
        return false;
    record = trspk_zone_record(renderer->bake.zones, r);
    /* Found and not held: its zone is up, and a record a draw resolves to
     * was baked (a hidden one never is, and stays hidden). */
    assert(record->vertex_base != UINT32_MAX);
    *out_binding = D3D9_ZONE_BINDING_BASE + record->zone;
    *out_vertex_base = record->vertex_base;
    return true;
}

/*
 * Where a draw's pose is, baked on the first draw that needs it: its binding,
 * page and local base, with the model indices sized for it. False: nowhere.
 */
bool
d3d9_model_place(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Model* command,
    int face_count,
    int sorted_face_count,
    bool projected_in_scene,
    struct D3D9ModelPlacement* placement)
{
    bool dynamic;
    int anim_index;
    int pose_id;
    uint32_t vertex_base;
    uint32_t page_base = 0u;
    uint32_t local_base;
    uint32_t binding;
    uint32_t group;
    uint32_t index_count;

    dynamic = command->dynamic || command->element_id < 0;
    anim_index = d3d9_clampi(command->anim_index, 0, TRSPK_POSE_TRACK_COUNT - 1);
    pose_id = command->animation && command->anim_frame >= 0
                  ? command->anim_frame
                  : 0;
    if( command->animation && command->animation->frame_count > 0 &&
        pose_id >= command->animation->frame_count )
        pose_id = 0;
    group = dynamic ? TRSPK_VBO_GROUP_DYNAMIC : TRSPK_VBO_GROUP_STATIC;
    binding = group;
    /* A pose the drawn build holds but has not baked and uploaded yet is not
     * drawn this frame (core/trspk_bake.h). */
    if( !dynamic && trspk_bake_hold(&renderer->bake, command->element_id, anim_index, pose_id) )
        return false;
    if( dynamic )
    {
        vertex_base = d3d9_bake_dynamic(renderer, &renderer->groups[group], command, anim_index, pose_id);
    }
    else if( d3d9_zone_place(renderer, command->element_id, anim_index, pose_id, &binding, &vertex_base) )
    {
        /* A presented zone's record (core/trspk_zone.h): its page of the
         * zone's buffer and its base in it; d3d9_draw_range adds the zone's
         * origin. */
        page_base = vertex_base & ~(D3D9_VBO_PAGE - 1u);
        vertex_base -= page_base;
    }
    else if( trspk_pose_table_get(
                 &renderer->batch_poses,
                 command->element_id,
                 anim_index,
                 pose_id,
                 &vertex_base) )
    {
        uint32_t chunk_index;
        if( (vertex_base & D3D9_BATCH_POSE_FLAG) == 0u )
            return false;
        /* The drawn build's page, in its side's buffer. */
        chunk_index = (vertex_base >> 16u) & D3D9_BATCH_POSE_PAGE_MASK;
        if( !d3d9_resolve_static_page(renderer, chunk_index, NULL, NULL, NULL) )
            return false;
        binding = D3D9_STATIC_PAGE_BINDING_BASE;
        page_base = chunk_index * D3D9_VBO_PAGE;
        vertex_base &= D3D9_BATCH_POSE_BASE_MASK;
    }
    else if( !trspk_pose_table_get(
                  &renderer->poses,
                  command->element_id,
                  anim_index,
                  pose_id,
                  &vertex_base) )
    {
        /* A pose of an announced track is baked now, on the first draw that
         * asks for it. Renderer creation or an event-queue overflow can leave
         * a live static element without its load event: its track is
         * announced here first, as its ANIM_LOAD would have. */
        bool track_baked = false;
        if( command->animation )
        {
            track_baked = d3d9_bake_track_pose(renderer, command, anim_index, pose_id, &vertex_base);
            if( !track_baked )
            {
                struct ToriRS_RenderCommand_AnimLoad load;
                memset(&load, 0, sizeof(load));
                load.element_id = command->element_id;
                load.anim_index = anim_index;
                load.animation = command->animation;
                load.model = command->model;
                load.world_position = command->world_position;
                d3d9_animation_load(renderer, &load);
                track_baked =
                    d3d9_bake_track_pose(renderer, command, anim_index, pose_id, &vertex_base);
            }
        }
        if( !track_baked &&
            !trspk_pose_table_get(
                &renderer->poses,
                command->element_id,
                anim_index,
                pose_id,
                &vertex_base) )
            vertex_base = d3d9_bake_into_arena(
                renderer,
                &renderer->groups[group],
                command->element_id,
                anim_index,
                pose_id,
                command->model,
                &command->world_position,
                true);
    }
    if( vertex_base == UINT32_MAX )
        return false;

    if( binding < D3D9_STATIC_PAGE_BINDING_BASE )
    {
        page_base = vertex_base & ~(D3D9_VBO_PAGE - 1u);
        local_base = vertex_base - page_base;
    }
    else
        local_base = vertex_base;
    if( (uint32_t)face_count > UINT32_MAX / 3u )
        return false;
    index_count = (uint32_t)face_count * 3u;
    if( !d3d9_reserve_model_indices(renderer, index_count) )
        return false;

    placement->binding = binding;
    placement->page_base = page_base;
    placement->local_base = local_base;
    placement->face_count = face_count;
    placement->sorted_face_count = sorted_face_count;
    placement->anim_index = anim_index;
    placement->pose_id = pose_id;
    placement->dynamic = dynamic;
    placement->projected_in_scene = projected_in_scene;
    return true;
}

static void
d3d9_draw_model(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Model* command)
{
    struct D3D9ModelPlacement placement;
    bool projected_in_scene = false;
    int face_count;
    int sorted_face_count = 0;

    if( !d3d9_model_begin(renderer, command) )
        return;
    if( renderer->zbuffer )
    {
        if( !d3d9_model_cull_depth(renderer, command, &projected_in_scene) )
            return;
    }
    else
    {
        struct ToriDraw_Position projected_position = command->position;
        if( ToriDraw_RenderModel1ProjectWithTable(
                command->model,
                renderer->scene,
                &projected_position,
                &renderer->cur_3d.view_port,
                &renderer->cur_3d.camera,
                renderer->kernel) != TORIDRAW_CULL_VISIBLE )
            return;
        projected_in_scene = true;
        d3d9_pick_test(renderer, command);
    }

    if( command->pick_only )
        return;
    /* The depth path classifies per face during emission and needs no order
     * up front; the painter path must sort before it can count. */
    face_count = renderer->zbuffer
                     ? trspk_toridraw_face_count(command->model)
                     : d3d9_painter_sort_faces(renderer, command, &sorted_face_count);
    if( face_count <= 0 )
        return;
    if( !d3d9_model_place(
            renderer, command, face_count, sorted_face_count, projected_in_scene, &placement) )
        return;
    if( renderer->zbuffer )
        d3d9_zbuffer_emit_model(renderer, command, &placement);
    else
        d3d9_painter_emit_model(renderer, &placement);
}

static void
d3d9_set_full_viewport(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    D3DVIEWPORT9 viewport;
    if( renderer->target_w <= 0 || renderer->target_h <= 0 )
        return;
    memset(&viewport, 0, sizeof(viewport));
    viewport.Width = (DWORD)renderer->target_w;
    viewport.Height = (DWORD)renderer->target_h;
    viewport.MinZ = 0.0f;
    viewport.MaxZ = 1.0f;
    IDirect3DDevice9_SetViewport(renderer->device, &viewport);
}

static bool
d3d9_grow_draw_ranges(struct ToriPlatformWin32_Renderer_D3D9* renderer, uint32_t needed)
{
    struct TRSPK_DrawRange* grown;
    uint32_t capacity;
    if( needed <= renderer->draw_ranges->capacity )
        return true;
    capacity = renderer->draw_ranges->capacity;
    while( capacity < needed )
        capacity *= 2u;
    /* The list's items are trspk's: trspk_drawrangelist_free releases them. */
    grown = (struct TRSPK_DrawRange*)TRSPK_REALLOC(
        renderer->draw_ranges->items, (size_t)capacity * sizeof(*grown));
    assert(grown);
    renderer->draw_ranges->items = grown;
    renderer->draw_ranges->capacity = capacity;
    return true;
}

static bool
d3d9_measure_ibo_chain(
    const struct TRSPK_IBOChain* chain,
    uint32_t* out_indices)
{
    const struct TRSPK_IBOChainNode* node;
    uint64_t indices = 0u;
    assert(chain);
    assert(out_indices);
    if( chain->index_format != TRSPK_INDEX_FORMAT_U16 )
        return false;
    for( node = chain->head; node; node = node->next )
    {
        if( node->ibo.index_format != TRSPK_INDEX_FORMAT_U16 ||
            node->ibo.index_count % 3u != 0u ||
            (node->ibo.index_count != 0u && !node->ibo.indices.as_u16) )
            return false;
        indices += node->ibo.index_count;
        if( indices > UINT32_MAX )
            return false;
    }
    *out_indices = (uint32_t)indices;
    return true;
}

/* The zone buffer named `buffer` (backend.buffer_create's name). */
static struct D3D9ZoneBuffer*
d3d9_zone_buffer(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    uint32_t buffer)
{
    assert(buffer > 0u);
    assert(buffer <= renderer->zone_buffer_count);
    assert(renderer->zone_buffers[buffer - 1u].live);
    return &renderer->zone_buffers[buffer - 1u];
}

/* What a draw from `binding` reads on the CPU: each triangle's draw config,
 * and how many vertices the binding holds (for the ranges' bounds). */
static bool
d3d9_binding_cpu_source(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    uint32_t binding,
    uint32_t base_offset,
    uint32_t* out_vertex_count,
    const struct TRSPK_Triangles** out_triangles)
{
    assert(renderer);
    assert(out_vertex_count);
    assert(out_triangles);
    if( binding < TRSPK_VBO_GROUP_COUNT )
    {
        if( !renderer->groups[binding].vbo_cpu )
            return false;
        *out_vertex_count = renderer->groups[binding].vbo_cpu->vertex_count;
        *out_triangles = &renderer->groups[binding].triangles;
        return true;
    }
    else if( d3d9_binding_is_zone(binding) )
    {
        /* A zone keeps no vertices: its triangles' configs, copied at its
         * upload (d3d9_bake_zone_upload). */
        struct TRSPK_Zone const* zone =
            trspk_zone_get(renderer->bake.zones, binding - D3D9_ZONE_BINDING_BASE);
        struct D3D9ZoneBuffer const* zone_buffer;
        if( !zone->buffer )
            return false;
        zone_buffer = d3d9_zone_buffer(renderer, zone->buffer);
        if( !zone_buffer->vbo )
            return false;
        *out_vertex_count = zone_buffer->used;
        *out_triangles = &zone_buffer->triangles;
        return true;
    }
    else
    {
        struct TRSPK_Batch16Chunk* chunk = NULL;
        uint32_t page_id;
        if( binding != D3D9_STATIC_PAGE_BINDING_BASE )
            return false;
        /* The zbuffer's opaque flush biases node offsets inside the page
         * (page_base + cluster_min) so same-cluster segments coalesce; floor
         * back to the page.  Bias < D3D9_VBO_PAGE, so this cannot land on the
         * next page. */
        page_id = base_offset / D3D9_VBO_PAGE;
        if( !d3d9_resolve_static_page(
                renderer, page_id, NULL, &chunk, NULL) )
            return false;
        if( !chunk->vbo )
            return false;
        *out_vertex_count = chunk->vbo->vertex_count;
        *out_triangles = &chunk->triangles;
        return true;
    }
}

static uint32_t
d3d9_build_draw_ranges16(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct TRSPK_IBOChain* chain,
    uint16_t* dst)
{
    const struct TRSPK_IBOChainNode* node;
    uint32_t gpu_cursor = 0u;
    assert(renderer);
    if( !renderer->draw_ranges )
        return UINT32_MAX;
    assert(chain);
    assert(dst);
    trspk_drawrangelist_clear(renderer->draw_ranges);

    for( node = chain->head; node; node = node->next )
    {
        uint32_t vertex_count;
        const struct TRSPK_Triangles* triangles;
        const uint16_t* src = node->ibo.indices.as_u16;
        uint32_t count = node->ibo.index_count;
        /* Static-page indices are stored rebased by the node's intra-page bias
         * (offset % page); add the bias back so CPU-side triangle-config and
         * bounds lookups address the chunk with original page-local vertices.
         * A group's and a zone's configs are by vertex of the whole buffer:
         * the offset is the page's base plus the bias. */
        uint32_t absolute_offset = node->group == D3D9_STATIC_PAGE_BINDING_BASE
            ? node->ibo.offset % D3D9_VBO_PAGE
            : node->ibo.offset;
        uint32_t i = 0u;
        if( !d3d9_binding_cpu_source(
                renderer, node->group, node->ibo.offset, &vertex_count, &triangles) )
            return UINT32_MAX;
        memcpy(dst + gpu_cursor, src, (size_t)count * sizeof(*dst));
        while( i < count )
        {
            uint32_t range_start = i;
            uint32_t absolute;
            uint32_t triangle;
            uint32_t config;
            uint32_t min_vertex;
            uint32_t max_vertex;
            if( i + 2u >= count || absolute_offset > UINT32_MAX - src[i] )
                return UINT32_MAX;
            absolute = absolute_offset + src[i];
            if( absolute + 2u >= vertex_count )
                return UINT32_MAX;
            triangle = trspk_triangles_index_from_vertex(absolute);
            if( triangles->cap == 0u || triangle >= triangles->cap )
                return UINT32_MAX;
            config = trspk_triangles_encode_draw_config(
                trspk_triangles_get(triangles, triangle));
            min_vertex = src[i];
            max_vertex = src[i];
            do
            {
                uint32_t corner;
                for( corner = 0u; corner < 3u; corner++ )
                {
                    uint32_t local = src[i + corner];
                    uint32_t resolved;
                    if( absolute_offset > UINT32_MAX - local )
                        return UINT32_MAX;
                    resolved = absolute_offset + local;
                    if( resolved >= vertex_count )
                        return UINT32_MAX;
                    if( local < min_vertex )
                        min_vertex = local;
                    if( local > max_vertex )
                        max_vertex = local;
                }
                i += 3u;
                if( i >= count )
                    break;
                absolute = absolute_offset + src[i];
                triangle = trspk_triangles_index_from_vertex(absolute);
                if( triangle >= triangles->cap ||
                    trspk_triangles_encode_draw_config(
                        trspk_triangles_get(triangles, triangle)) != config )
                    break;
            } while( true );
            if( !trspk_drawrangelist_push(
                    renderer->draw_ranges,
                    gpu_cursor + range_start,
                    gpu_cursor + i,
                    node->ibo.offset,
                    config,
                    node->group,
                    min_vertex,
                    max_vertex) )
                return UINT32_MAX;
        }
        gpu_cursor += count;
    }
    return gpu_cursor;
}

static void
d3d9_bind_world_config(struct ToriPlatformWin32_Renderer_D3D9* renderer, uint32_t config_idx)
{
    renderer->texture_scroll[0] = 0.0f;
    renderer->texture_scroll[1] = 0.0f;
    if( config_idx == 0u )
        d3d9_bind_atlas(renderer);
    else
    {
        int tex_id = (int)config_idx - 1;
        if( tex_id >= 0 && tex_id < TORIDRAW_TEXTURE_ID_CAPACITY &&
            renderer->animated_textures[tex_id] )
            d3d9_bind_animated(renderer, tex_id);
        else
        {
            d3d9_disable_texture_transform(renderer->device);
            d3d9_set_no_texture(renderer->device);
        }
    }
    /* The scroll again, for a vertex shader: one bound in place of the fixed
     * pipeline ignores D3DTS_TEXTURE0 (the win64 OSRS renderers' reads this
     * register). Under the fixed pipeline it is an unread constant. */
    {
        float const scroll[4] = { renderer->texture_scroll[0], renderer->texture_scroll[1], 0.0f, 0.0f };
        IDirect3DDevice9_SetVertexShaderConstantF(
            renderer->device, D3D9_VS_TEXTURE_SCROLL_REGISTER, scroll, 1u);
    }
}

/*
 * One chain's indices into the frame's index buffer and its draw ranges, the
 * groups' and the static batches' dirty spans uploaded first. False: nothing
 * to draw. The ranges are then drawn by d3d9_draw_ranges_configured (each
 * range's own texture) or d3d9_draw_ranges_bound (the texture the caller
 * bound), after the world states and the pass's own.
 */
bool
d3d9_retained_prepare(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct TRSPK_IBOChain* chain)
{
    uint32_t total_indices = 0u;
    void* locked = NULL;
    uint32_t built;
    uint32_t group;

    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
        if( !d3d9_upload_group(renderer, &renderer->groups[group]) )
            return false;
    /* The drawn build's bakes, when the bake scheduler says they are due
     * (core/trspk_bake.h; d3d9_bake_upload). */
    (void)trspk_bake_upload_world(&renderer->bake);
    if( trspk_bake_world_upload_failed(&renderer->bake) )
        return false;
    assert(chain);
    if( !chain->head )
        return false;
    if( !d3d9_measure_ibo_chain(chain, &total_indices) ||
        total_indices == 0u || !d3d9_ensure_ibo(renderer, total_indices) ||
        !d3d9_grow_draw_ranges(renderer, total_indices / 3u + 1u) )
        return false;
    if( FAILED(IDirect3DIndexBuffer9_Lock(
            renderer->ibo,
            0u,
            (UINT)(total_indices * sizeof(uint16_t)),
            &locked,
            D3DLOCK_DISCARD)) )
        return false;

    built = d3d9_build_draw_ranges16(renderer, chain, (uint16_t*)locked);
    IDirect3DIndexBuffer9_Unlock(renderer->ibo);
    if( built != total_indices )
        return false;
    IDirect3DDevice9_SetIndices(renderer->device, renderer->ibo);
    return true;
}

/* `m` with (x, 0, z) added to the position it is applied to first: a
 * row-vector matrix's last row gains x times its first and z times its third. */
static void
d3d9_matrix_translated(
    const D3DMATRIX* m,
    int x,
    int z,
    D3DMATRIX* out)
{
    *out = *m;
    for( int c = 0; c < 4; c++ )
        out->m[3][c] += (float)x * m->m[0][c] + (float)z * m->m[2][c];
}

/*
 * Where the vertices drawn next are placed: a zone's origin less the
 * presented window's base (core/trspk_zone.h), or 0, 0 for every other
 * binding. The fixed pipeline's world transform (the painter, the depth pass,
 * XP's OSRS renderers -- whose projected runs generate texcoords from
 * camera-space position, so their projector follows it), and on a
 * vertex-shader lane the constants it read the position through. Sent only
 * when it changes; every ranges loop ends back at 0, 0.
 */
static void
d3d9_zone_origin_apply(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int x,
    int z)
{
    D3DMATRIX world;
    if( renderer->zone_origin_x == x && renderer->zone_origin_z == z )
        return;
    d3d9_identity(&world);
    world.m[3][0] = (float)x;
    world.m[3][2] = (float)z;
    IDirect3DDevice9_SetTransform(renderer->device, D3DTS_WORLD, &world);
    if( renderer->vs_zone_constants )
    {
        D3DMATRIX moved;
        d3d9_matrix_translated(&renderer->vs_view_proj, x, z, &moved);
        IDirect3DDevice9_SetVertexShaderConstantF(
            renderer->device, D3D9_VS_VIEW_PROJ_REGISTER, &moved.m[0][0], 4u);
        if( renderer->vs_projector_bound )
        {
            d3d9_matrix_translated(&renderer->vs_projector, x, z, &moved);
            IDirect3DDevice9_SetVertexShaderConstantF(
                renderer->device, D3D9_VS_PROJECTOR_REGISTER, &moved.m[0][0], 4u);
        }
    }
    renderer->zone_origin_x = x;
    renderer->zone_origin_z = z;
}

/* One range's stream (when it changed) and its draws. False: the range's
 * buffer is gone, and it is skipped. */
static bool
d3d9_draw_range(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct TRSPK_DrawRange* range,
    uint32_t* last_binding)
{
    uint32_t const index_count = range->end - range->start;
    if( range->group != *last_binding )
    {
        IDirect3DVertexBuffer9* vbo = NULL;
        int origin_x = 0;
        int origin_z = 0;
        if( range->group < TRSPK_VBO_GROUP_COUNT )
            vbo = renderer->groups[range->group].vbo_gpu;
        else if( range->group == D3D9_STATIC_PAGE_BINDING_BASE )
            /* Only the drawn build is drawn. */
            vbo = renderer->static_batches[renderer->world_side].gpu_vbo;
        else if( d3d9_binding_is_zone(range->group) )
        {
            /* A zone's own buffer, its vertices zone-local. */
            uint32_t const zone = range->group - D3D9_ZONE_BINDING_BASE;
            uint32_t const buffer = trspk_zone_get(renderer->bake.zones, zone)->buffer;
            if( buffer )
                vbo = d3d9_zone_buffer(renderer, buffer)->vbo;
            trspk_zone_origin(renderer->bake.zones, zone, &origin_x, &origin_z);
        }
        if( !vbo )
            return false;
        IDirect3DDevice9_SetStreamSource(
            renderer->device,
            0u,
            vbo,
            0u,
            (UINT)sizeof(struct TRSPK_VertexD3D9));
        d3d9_zone_origin_apply(renderer, origin_x, origin_z);
        *last_binding = range->group;
    }
    {
        uint32_t first_index = range->start;
        uint32_t primitives_left = index_count / 3u;
        uint32_t primitive_cap = renderer->caps.MaxPrimitiveCount;
        if( primitive_cap == 0u )
            primitive_cap = primitives_left;
        while( primitives_left > 0u )
        {
            uint32_t primitive_count = primitives_left < primitive_cap
                ? primitives_left
                : primitive_cap;
            IDirect3DDevice9_DrawIndexedPrimitive(
                renderer->device,
                D3DPT_TRIANGLELIST,
                (INT)range->base_offset,
                (UINT)range->min_vertex,
                (UINT)(range->max_vertex - range->min_vertex + 1u),
                (UINT)first_index,
                (UINT)primitive_count);
            first_index += primitive_count * 3u;
            primitives_left -= primitive_count;
        }
    }
    return true;
}

/* The prepared ranges, each with its own texture (atlas or animated). */
void
d3d9_draw_ranges_configured(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    uint32_t last_binding = UINT32_MAX;
    uint32_t last_config = UINT32_MAX;
    const struct TRSPK_DrawRange* range = trspk_drawrangelist_head(renderer->draw_ranges);
    while( range )
    {
        if( range->end - range->start >= 3u )
        {
            if( range->config_idx != last_config )
            {
                d3d9_bind_world_config(renderer, range->config_idx);
                last_config = range->config_idx;
            }
            (void)d3d9_draw_range(renderer, range, &last_binding);
        }
        range = trspk_drawrangelist_next(renderer->draw_ranges, range);
    }
    d3d9_zone_origin_apply(renderer, 0, 0);
    d3d9_disable_texture_transform(renderer->device);
}

/* The prepared ranges, all with the texture the caller bound. */
void
d3d9_draw_ranges_bound(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    uint32_t last_binding = UINT32_MAX;
    const struct TRSPK_DrawRange* range = trspk_drawrangelist_head(renderer->draw_ranges);
    while( range )
    {
        if( range->end - range->start >= 3u )
            (void)d3d9_draw_range(renderer, range, &last_binding);
        range = trspk_drawrangelist_next(renderer->draw_ranges, range);
    }
    d3d9_zone_origin_apply(renderer, 0, 0);
    d3d9_disable_texture_transform(renderer->device);
}

void
d3d9_draw_retained(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct TRSPK_IBOChain* chain,
    bool blended_pass)
{
    if( !d3d9_retained_prepare(renderer, chain) )
        return;
    d3d9_set_world_states(renderer);
    if( renderer->zbuffer )
        d3d9_zbuffer_apply_pass_states(renderer, blended_pass);
    d3d9_draw_ranges_configured(renderer);
}

/* END_3D's atlas upload. False: no pass, or the atlas could not go up. */
bool
d3d9_end_3d_begin(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    /* The prepared block describes a camera that is about to go out of scope;
     * unpublishing it is what stops a later pass reading a stale one. */
    if( renderer->scene )
        ToriDraw_SceneClearProjectionCamera(renderer->scene);
    if( !renderer->has_3d )
        return false;
    return !trspk_atlas_is_dirty(&renderer->atlas) || d3d9_upload_atlas(renderer);
}

/* The pass closed, drawn or not. The world pass resets its own queues. */
void
d3d9_end_3d_close(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    renderer->has_3d = false;
    renderer->in3d = false;
    if( renderer->ibo_chain )
        trspk_ibochain_reset(renderer->ibo_chain);
    d3d9_set_full_viewport(renderer);
}

static void
d3d9_end_3d(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    if( d3d9_end_3d_begin(renderer) )
    {
        if( renderer->zbuffer )
            d3d9_zbuffer_flush_opaque(renderer);
        if( renderer->ibo_chain && renderer->ibo_chain->head )
            d3d9_draw_retained(renderer, renderer->ibo_chain, false);
        if( renderer->zbuffer )
            d3d9_zbuffer_end_pass(renderer);
    }
    d3d9_end_3d_close(renderer);
    if( renderer->zbuffer )
        d3d9_zbuffer_reset_pass(renderer);
}

/* ---- interface layer --------------------------------------------------- */

/*
 * Whether this device can hold the interface layer at all, asked once after
 * CreateDevice. The layer needs separate alpha blending (to accumulate
 * coverage) and a layout-sized A8R8G8B8 render-target texture, which is not a
 * power of two. A device that says no draws the interface directly, point
 * sampled, and says so in the log.
 */
static void
d3d9_ui_layer_probe(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    D3DDISPLAYMODE mode;
    DWORD const texture_caps = renderer->caps.TextureCaps;
    char const* missing = NULL;

    assert(renderer->d3d);
    renderer->ui_layer_supported = false;
    if( !(renderer->caps.PrimitiveMiscCaps & D3DPMISCCAPS_SEPARATEALPHABLEND) )
        missing = "separate alpha blending";
    else if( (texture_caps & D3DPTEXTURECAPS_POW2) &&
             !(texture_caps & D3DPTEXTURECAPS_NONPOW2CONDITIONAL) )
        missing = "non-power-of-two textures";
    else if( FAILED(IDirect3D9_GetAdapterDisplayMode(renderer->d3d, D3DADAPTER_DEFAULT, &mode)) ||
             FAILED(IDirect3D9_CheckDeviceFormat(
                 renderer->d3d,
                 D3DADAPTER_DEFAULT,
                 D3DDEVTYPE_HAL,
                 mode.Format,
                 D3DUSAGE_RENDERTARGET,
                 D3DRTYPE_TEXTURE,
                 D3DFMT_A8R8G8B8)) )
        missing = "A8R8G8B8 render-target textures";
    if( missing )
    {
        TORIRS_LOG(
            "D3D9: no %s; a Linear/Bicubic interface filter draws point sampled\n", missing);
        return;
    }
    renderer->ui_layer_supported = true;
}

/* A layer only where it changes the picture: an interface filter that is not
 * Nearest, on an interface drawn at a size other than its own. */
static bool
d3d9_ui_layer_wanted(struct ToriPlatformWin32_Renderer_D3D9 const* renderer)
{
    return renderer->interface_scale_mode != 0 && renderer->ui_layer_supported &&
        renderer->lb_w > 0 && renderer->lb_h > 0 &&
        (DWORD)renderer->width <= renderer->caps.MaxTextureWidth &&
        (DWORD)renderer->height <= renderer->caps.MaxTextureHeight &&
        (renderer->lb_w != renderer->width || renderer->lb_h != renderer->height);
}

static void
d3d9_ui_layer_release(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    assert(!renderer->ui_layer_open);
    if( renderer->ui_layer_surface )
    {
        IDirect3DSurface9_Release(renderer->ui_layer_surface);
        renderer->ui_layer_surface = NULL;
    }
    if( renderer->ui_layer_texture )
    {
        IDirect3DTexture9_Release(renderer->ui_layer_texture);
        renderer->ui_layer_texture = NULL;
    }
    renderer->ui_layer_w = 0;
    renderer->ui_layer_h = 0;
}

/* The layout-sized target. False only when the device is being lost, which
 * schedules the Reset; the segment then draws directly this frame. */
static bool
d3d9_ui_layer_ensure(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    int const w = renderer->width;
    int const h = renderer->height;
    HRESULT hr;

    if( renderer->ui_layer_texture && renderer->ui_layer_w == w && renderer->ui_layer_h == h )
        return true;
    d3d9_ui_layer_release(renderer);
    hr = IDirect3DDevice9_CreateTexture(
        renderer->device,
        (UINT)w,
        (UINT)h,
        1u,
        D3DUSAGE_RENDERTARGET,
        D3DFMT_A8R8G8B8,
        D3DPOOL_DEFAULT,
        &renderer->ui_layer_texture,
        NULL);
    if( FAILED(hr) && d3d9_offscreen_device_lost(renderer) )
    {
        renderer->ui_layer_texture = NULL;
        return false;
    }
    assert(SUCCEEDED(hr));
    assert(renderer->ui_layer_texture);
    hr = IDirect3DTexture9_GetSurfaceLevel(
        renderer->ui_layer_texture, 0u, &renderer->ui_layer_surface);
    assert(SUCCEEDED(hr));
    assert(renderer->ui_layer_surface);
    (void)hr;
    renderer->ui_layer_w = w;
    renderer->ui_layer_h = h;
    return true;
}

/*
 * Redirect the 2D segment into the layer: layout-sized, 1:1, transparent.
 *
 * The 2D mapping (d3d9_ui_x/y, d3d9_ui_scissor_rect, d3d9_set_full_viewport)
 * reads lb_* and target_*, so pointing those at the layer is the whole
 * redirect; every draw in the segment, model widgets included, lands at layout
 * resolution. The depth surface is unbound for the segment: D3D9 refuses a
 * depth surface smaller than the target, the layer can be larger than the
 * output, and nothing in a 2D segment depth tests.
 */
static void
d3d9_ui_layer_begin(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    IDirect3DDevice9* device = renderer->device;
    IDirect3DSurface9* target = NULL;
    IDirect3DSurface9* depth = NULL;
    HRESULT hr;

    assert(!renderer->ui_layer_open);
    if( !d3d9_ui_layer_ensure(renderer) )
        return;
    hr = IDirect3DDevice9_GetRenderTarget(device, 0u, &target);
    assert(SUCCEEDED(hr));
    assert(target);
    /* NOTFOUND is the painter lane, which has no depth surface. */
    hr = IDirect3DDevice9_GetDepthStencilSurface(device, &depth);
    assert(SUCCEEDED(hr) || hr == D3DERR_NOTFOUND);
    if( FAILED(hr) )
        depth = NULL;
    hr = IDirect3DDevice9_SetRenderTarget(device, 0u, renderer->ui_layer_surface);
    if( FAILED(hr) && d3d9_offscreen_device_lost(renderer) )
    {
        IDirect3DSurface9_Release(target);
        if( depth )
            IDirect3DSurface9_Release(depth);
        return;
    }
    assert(SUCCEEDED(hr));
    if( depth )
        IDirect3DDevice9_SetDepthStencilSurface(device, NULL);

    renderer->ui_layer_saved_target = target;
    renderer->ui_layer_saved_depth = depth;
    renderer->ui_layer_saved_lb_x = renderer->lb_x;
    renderer->ui_layer_saved_lb_y = renderer->lb_y;
    renderer->ui_layer_saved_lb_w = renderer->lb_w;
    renderer->ui_layer_saved_lb_h = renderer->lb_h;
    renderer->ui_layer_saved_target_w = renderer->target_w;
    renderer->ui_layer_saved_target_h = renderer->target_h;
    renderer->lb_x = 0;
    renderer->lb_y = 0;
    renderer->lb_w = renderer->width;
    renderer->lb_h = renderer->height;
    renderer->target_w = renderer->width;
    renderer->target_h = renderer->height;
    renderer->ui_layer_open = true;

    /* SetRenderTarget already reset the viewport to the layer; the scissor
     * test must be off or Clear is clipped to a stale rect. */
    d3d9_set_full_viewport(renderer);
    IDirect3DDevice9_SetRenderState(device, D3DRS_SCISSORTESTENABLE, FALSE);
    IDirect3DDevice9_Clear(device, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_ARGB(0, 0, 0, 0), 1.0f, 0u);
}

/*
 * Filter the finished segment onto the output rect it would have drawn to.
 *
 * One quad over the output rect, (ONE, INVSRCALPHA) because the layer holds
 * premultiplied colour. Its corners sit half a pixel up-left of the rect's
 * edges: D3D9 puts pixel centres on integer coordinates, so pixel lb_x + i
 * then samples u = (i + 0.5) / lb_w, exactly the GL composite's v_uv.
 */
static void
d3d9_ui_layer_composite(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    IDirect3DDevice9* device = renderer->device;
    struct D3D9OverlayVertex quad[4];
    D3DTEXTUREFILTERTYPE filter = D3DTEXF_POINT;
    DWORD const linear_caps = D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MAGFLINEAR;
    bool restored;
    float x0;
    float y0;
    float x1;
    float y1;
    HRESULT hr;

    assert(renderer->ui_layer_open);
    assert(renderer->ui_layer_saved_target);
    renderer->ui_layer_open = false;
    hr = IDirect3DDevice9_SetRenderTarget(device, 0u, renderer->ui_layer_saved_target);
    restored = SUCCEEDED(hr);
    /* Only a device being lost may refuse the restore; that schedules the
     * Reset, and the composite is skipped for this frame. */
    if( !restored && !d3d9_offscreen_device_lost(renderer) )
        assert(restored);
    IDirect3DSurface9_Release(renderer->ui_layer_saved_target);
    renderer->ui_layer_saved_target = NULL;
    if( renderer->ui_layer_saved_depth )
    {
        IDirect3DDevice9_SetDepthStencilSurface(device, renderer->ui_layer_saved_depth);
        IDirect3DSurface9_Release(renderer->ui_layer_saved_depth);
        renderer->ui_layer_saved_depth = NULL;
    }
    renderer->lb_x = renderer->ui_layer_saved_lb_x;
    renderer->lb_y = renderer->ui_layer_saved_lb_y;
    renderer->lb_w = renderer->ui_layer_saved_lb_w;
    renderer->lb_h = renderer->ui_layer_saved_lb_h;
    renderer->target_w = renderer->ui_layer_saved_target_w;
    renderer->target_h = renderer->ui_layer_saved_target_h;
    d3d9_set_full_viewport(renderer);
    if( !restored )
    {
        d3d9_ui_set_states(renderer);
        return;
    }

    /* Bicubic composites linear here. A Catmull-Rom composite needs a pixel
     * shader, and both Windows lanes are fixed-function only
     * (lane-check-fixed-function-win32); GL3 and GLES2 do the real bicubic. */
    if( (renderer->caps.TextureFilterCaps & linear_caps) == linear_caps )
        filter = D3DTEXF_LINEAR;

    x0 = (float)renderer->lb_x - 0.5f;
    y0 = (float)renderer->lb_y - 0.5f;
    x1 = (float)(renderer->lb_x + renderer->lb_w) - 0.5f;
    y1 = (float)(renderer->lb_y + renderer->lb_h) - 0.5f;
    quad[0] = (struct D3D9OverlayVertex){ x0, y0, 0.0f, 1.0f, 0xffffffffu, 0.0f, 0.0f };
    quad[1] = (struct D3D9OverlayVertex){ x1, y0, 0.0f, 1.0f, 0xffffffffu, 1.0f, 0.0f };
    quad[2] = (struct D3D9OverlayVertex){ x0, y1, 0.0f, 1.0f, 0xffffffffu, 0.0f, 1.0f };
    quad[3] = (struct D3D9OverlayVertex){ x1, y1, 0.0f, 1.0f, 0xffffffffu, 1.0f, 1.0f };

    /* The UI baseline (overlay FVF, no Z, no scissor, stage 1 off, clamp, no
     * texture transform), then what differs for the composite. */
    d3d9_ui_set_states(renderer);
    IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHATESTENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_SRCBLEND, D3DBLEND_ONE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    IDirect3DDevice9_SetTexture(device, 0u, (IDirect3DBaseTexture9*)renderer->ui_layer_texture);
    IDirect3DDevice9_SetTextureStageState(device, 0u, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    IDirect3DDevice9_SetTextureStageState(device, 0u, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    IDirect3DDevice9_SetTextureStageState(device, 0u, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    IDirect3DDevice9_SetTextureStageState(device, 0u, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    IDirect3DDevice9_SetSamplerState(device, 0u, D3DSAMP_MINFILTER, filter);
    IDirect3DDevice9_SetSamplerState(device, 0u, D3DSAMP_MAGFILTER, filter);
    IDirect3DDevice9_DrawPrimitiveUP(
        device, D3DPT_TRIANGLESTRIP, 2u, quad, (UINT)sizeof(quad[0]));
    /* The device must not keep a reference to the DEFAULT-pool layer: Reset
     * refuses while one is bound. d3d9_ui_set_states puts the 2D blend back. */
    IDirect3DDevice9_SetTexture(device, 0u, NULL);
    d3d9_ui_set_states(renderer);
}

static void
d3d9_begin_2d(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand* command)
{
    (void)command;
    if( !renderer->scene || !renderer->ui_batch.vertices )
    {
        renderer->in2d = false;
        return;
    }
    d3d9_set_full_viewport(renderer);
    d3d9_ui_set_states(renderer);
    d3d9_ui_flush(renderer);
    d3d9_ui_batch_reset(renderer);
    if( d3d9_ui_layer_wanted(renderer) )
        d3d9_ui_layer_begin(renderer);
    renderer->ui_sprite_sheet_restarted = false;
    renderer->in2d = true;
}

static void
d3d9_end_2d(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand* command)
{
    (void)command;
    if( !renderer->in2d )
        return;
    d3d9_ui_flush(renderer);
    IDirect3DDevice9_SetRenderState(renderer->device, D3DRS_SCISSORTESTENABLE, FALSE);
    if( renderer->ui_layer_open )
        d3d9_ui_layer_composite(renderer);
    renderer->in2d = false;
}

/* ---- the world build (core/trspk_world_build.h) ---------------------------------- */

static void
d3d9_world_begin(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Batch* command)
{
    assert(renderer);
    assert(command);
    if( command->batch_id < 0 )
        return;
    /* Before the build is rewritten: the materials are keyed by its poses. */
    d3d9_zbuffer_batch_dropped(renderer, &renderer->build.world);
    d3d9_world_side_drop(renderer, &renderer->build.world);
    trspk_world_slot_begin(&renderer->build.world, command->batch_id);
    renderer->static_batch_upload_pending = false;
    trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_BEGIN);
}

/* A BATCH3D_*_ADD: a record of the build it names, baked after a frame by the
 * bake scheduler (core/trspk_bake.h) and classified then. */
static void
d3d9_world_add(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Batch* command,
    bool animated)
{
    struct TRSPK_WorldSlot* slot;
    int face_count;
    assert(renderer);
    assert(command);
    slot = trspk_world_build_open_slot(&renderer->build, command->batch_id);
    if( !slot || command->element_id < 0 || command->model.kind == TORIDRAWMK_NONE )
        return;
    face_count = trspk_toridraw_face_count(command->model);
    /* A model larger than one page was never a batch pose here (Batch16
     * refused it): its draws bake it into the arena, as they always did. */
    if( face_count <= 0 || (uint32_t)face_count > TRSPK_BATCH16_MAX_VERTICES / 3u )
        return;
    trspk_world_record_add(
        slot,
        command->element_id,
        animated ? d3d9_clampi(command->anim_index, 0, TRSPK_POSE_TRACK_COUNT - 1) : 0,
        command->pose_id >= 0 ? command->pose_id : 0,
        (uint32_t)face_count * 3u,
        command->model,
        &command->world_position);
}

/* Bake record `record` of `slot` into its pages, classify it (the depth
 * path), and name it in its side's pose table. */
static void
d3d9_world_record_bake(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct TRSPK_WorldSlot* slot,
    int record)
{
    struct TRSPK_WorldRecord const* baking;
    struct TRSPK_Batch16Reservation reservation;
    uint32_t entry_index;
    uint32_t page_id;
    assert(renderer);
    assert(slot);
    baking = &slot->records[record];
    trspk_world_record_take_paged(slot, record, &reservation, &entry_index);
    (void)entry_index; /* this lane names a pose by page and base */
    page_id = d3d9_world_side_claim_page(
        renderer, d3d9_world_side_index(renderer, slot), reservation.chunk_index);
    renderer->static_pages[page_id].valid = true;
    if( d3d9_bake_pose_vertices(
            renderer,
            reservation.vbo,
            reservation.triangles,
            reservation.vertex_base,
            baking->model,
            &baking->world_position) )
        d3d9_zbuffer_batch_pose_baked(
            renderer, slot, baking->element_id, baking->anim_index, baking->pose_id, baking->model);
    if( reservation.vertex_base <= D3D9_BATCH_POSE_BASE_MASK )
        trspk_pose_table_set(
            d3d9_world_side_poses(renderer, slot),
            baking->element_id,
            baking->anim_index,
            baking->pose_id,
            D3D9_BATCH_POSE_FLAG | (reservation.chunk_index << 16u) | reservation.vertex_base);
    if( slot == &renderer->build.world )
        renderer->static_batch_upload_pending = true;
}

static void
d3d9_world_end(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Batch* command)
{
    struct TRSPK_WorldSlot* world;
    assert(renderer);
    assert(command);
    world = &renderer->build.world;
    /* Drawable now; the build keeps taking reservations until every record
     * is baked (core/trspk_bake.h, after each frame). */
    if( !trspk_world_build_end(&renderer->build, command->batch_id) )
        return;
    d3d9_world_side_claim_pages(
        renderer, renderer->world_side, trspk_world_slot_placed_vertices(world));
    d3d9_world_sides_sync(renderer);
    trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_END);
    if( renderer->rebuild_log )
        TORI_TELEM_LINE(REBUILD_TIMING, 
            "d3d9_world: end id=%d records=%u vertices=%llu (baked after each frame)\n",
            command->batch_id,
            world->record_count,
            (unsigned long long)world->record_vertices);
}

static void
d3d9_world_clear(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Batch* command)
{
    assert(renderer);
    assert(command);
    if( renderer->device )
        IDirect3DDevice9_SetStreamSource(renderer->device, 0u, NULL, 0u, 0u);
    /* Zoned, the world build is empty and stays so: the scene drops zones
     * one by one (ZONE_DROP), and a scene reset drops them all here. Its
     * BATCH3D_CLEAR(clear_all) still clears the retained models (the
     * dispatch). */
    if( renderer->bake.zones )
    {
        if( command->scene_reset )
            trspk_zone_drop_all(&renderer->bake);
        return;
    }
    /* The stage goes with a cancelled rebuild (its own id) or a whole-scene
     * reset; view 0's static pool cleared for the swap leaves it. */
    if( trspk_world_build_clear_hits_stage(&renderer->build, command->batch_id, command->scene_reset) )
    {
        d3d9_zbuffer_batch_dropped(renderer, &renderer->build.stage);
        d3d9_world_side_drop(renderer, &renderer->build.stage);
        /* Cancelled: everything it took goes now (d3d9_bake_stage_release). */
        trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_STAGE_CANCEL);
    }
    if( !trspk_world_build_clear_hits_world(&renderer->build, command->batch_id, command->clear_all) )
        return;
    d3d9_zbuffer_batch_dropped(renderer, &renderer->build.world);
    d3d9_world_side_drop(renderer, &renderer->build.world);
    renderer->static_batch_upload_pending = false;
    trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_CLEAR);
}

/*
 * STAGE_BEGIN: the next scene's build, beside the drawn one, in the other
 * side. Its pages are the side's own from earlier builds, claimed for its
 * size before its first bake (d3d9_bake_stage_reserve), so the page buffer has
 * room for it before anything of it is uploaded.
 */
static void
d3d9_world_stage_begin(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int batch_id)
{
    assert(renderer);
    assert(batch_id >= 0);
    /* A swap this frame step left the retired build: it goes first, so the
     * new stage never writes the buffer the last frame drew (core/trspk_bake.h). */
    trspk_bake_release_retired(&renderer->bake);
    (void)trspk_world_build_stage_ensure(&renderer->build);
    d3d9_world_sides_sync(renderer);
    /* A stage reused after a swap holds the retired build until dropped. */
    d3d9_zbuffer_batch_dropped(renderer, &renderer->build.stage);
    d3d9_world_side_drop(renderer, &renderer->build.stage);
    trspk_world_build_stage_begin(&renderer->build, batch_id);
    renderer->stage_prepared_said = false;
    renderer->stage_prefill_frames = 0u;
    trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_STAGE_BEGIN);
    if( renderer->rebuild_log )
        TORI_TELEM_LINE(REBUILD_TIMING, "d3d9_world: stage_begin id=%d\n", batch_id);
}

/*
 * SWAP: the stage becomes the drawn build. Its side becomes the drawn side,
 * its pose table and materials the drawn ones; its pages are already in the
 * page buffer, so nothing moves. What it had not baked yet bakes as the
 * drawn build's would, and whatever of it is not on the GPU -- not uploaded
 * yet, or lost to a device Reset since -- goes up before the first draw that
 * reads it (d3d9_upload_dirty_static_batches). The retired CPU storage and its
 * side's vertex buffer are released by the next frame's step
 * (d3d9_bake_stage_release).
 */
static void
d3d9_world_swap(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int batch_id)
{
    struct TRSPK_PoseTable poses;
    assert(renderer);
    d3d9_zbuffer_batch_dropped(renderer, &renderer->build.world);
    d3d9_world_side_drop(renderer, &renderer->build.world);
    trspk_world_build_swap(&renderer->build, batch_id);
    renderer->world_side = 1u - renderer->world_side;
    poses = renderer->batch_poses;
    renderer->batch_poses = renderer->stage_batch_poses;
    renderer->stage_batch_poses = poses;
    d3d9_world_sides_sync(renderer);
    d3d9_zbuffer_batch_swapped(renderer);
    /* The build's whole size is known here, as it is at END: its side's
     * pages are claimed once for it, as WebGL1/GLES2 do. A stage swapped in
     * before it was prebaked had claimed none, and its vertex buffer then
     * grew a doubling at a time under the bake. */
    d3d9_world_side_claim_pages(
        renderer,
        renderer->world_side,
        trspk_world_slot_placed_vertices(&renderer->build.world));
    renderer->static_batch_upload_pending = true;
    trspk_bake_event(&renderer->bake, TRSPK_BAKE_EV_SWAP);
    if( renderer->rebuild_log )
        TORI_TELEM_LINE(REBUILD_TIMING, 
            "d3d9_world: swap id=%d records=%u unbaked=%u prepared_said=%d\n",
            batch_id,
            renderer->build.world.record_count,
            renderer->build.world.unbaked,
            renderer->stage_prepared_said ? 1 : 0);
}

/* ---- the zoned world (core/trspk_zone.h) ------------------------------------------
 *
 * Every D3D9 renderer's static world is zones: the scene sends ZONE_BEGIN ..
 * WORLD_PRESENT (ToriDraw_SceneSetZoneCommands) and never a world batch, so
 * the world build above stays empty. The bake, the upload into the zone's
 * buffer, the hold and the present are the shared module's; this lane bakes
 * a record into the zone's scratch (d3d9_bake_zone_record), sends the scratch
 * into the zone's own buffer (d3d9_bake_zone_upload), places a draw in it
 * (d3d9_zone_place) and adds the zone's origin (d3d9_draw_range). */

static void
d3d9_zone_command(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand* command)
{
    struct ToriRS_RenderCommand_Zone const* zone;
    assert(renderer);
    assert(command);
    zone = &command->u.zone;
    if( command->kind == TORIRSRC_ZONE_BEGIN )
        trspk_zone_begin(&renderer->bake, zone->zone_x, zone->zone_z, zone->key);
    else if( command->kind == TORIRSRC_ZONE_END )
        trspk_zone_end(&renderer->bake, zone->zone_x, zone->zone_z);
    else if( command->kind == TORIRSRC_ZONE_DROP )
        trspk_zone_drop(&renderer->bake, zone->zone_x, zone->zone_z, zone->key);
    else
    {
        assert(command->kind == TORIRSRC_WORLD_PRESENT);
        trspk_zone_present(&renderer->bake, zone->zone_x, zone->zone_z, zone->size_zones);
    }
}

/* A zone's add (a zoned lane is sent no other): a record of the open zone,
 * its position already zone-local. */
static void
d3d9_zone_add(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand_Batch* command,
    bool animated)
{
    int face_count;
    assert(renderer);
    assert(command);
    assert(command->zoned);
    if( command->element_id < 0 || command->model.kind == TORIDRAWMK_NONE )
        return;
    face_count = trspk_toridraw_face_count(command->model);
    /* A model larger than one page was never a batch pose here (Batch16
     * refused it): its draws bake it into the arena, as they always did. A
     * record is placed whole in one page of the zone's scratch. */
    if( face_count <= 0 || (uint32_t)face_count > TRSPK_BATCH16_MAX_VERTICES / 3u )
        return;
    trspk_zone_add(
        &renderer->bake,
        command->zone_x,
        command->zone_z,
        command->element_id,
        animated ? d3d9_clampi(command->anim_index, 0, TRSPK_POSE_TRACK_COUNT - 1) : 0,
        command->pose_id >= 0 ? command->pose_id : 0,
        (uint32_t)face_count * 3u,
        command->model,
        &command->world_position);
}

/* ---- the bake scheduler's back end (core/trspk_bake.h) ------------------------ */

static uint64_t
d3d9_bake_now_us(void* ctx)
{
    (void)ctx;
    return PlatformWindow_TicksUs();
}

static void
d3d9_bake_record(
    void* ctx,
    struct TRSPK_WorldSlot* slot,
    int record)
{
    d3d9_world_record_bake((struct ToriPlatformWin32_Renderer_D3D9*)ctx, slot, record);
}

/* Both world paths draw a build from its side's page buffer. A lost device
 * (or one waiting for its Reset) uploads nothing: the drawn build is held
 * back until it is back, and a stage is not prepared until the device has
 * had all of it again. Bytes are not counted on this lane: an upload that
 * sent anything says 1. */
static uint64_t
d3d9_bake_upload(
    void* ctx,
    enum TRSPK_BakeSide side,
    bool* out_complete)
{
    struct ToriPlatformWin32_Renderer_D3D9* renderer = (struct ToriPlatformWin32_Renderer_D3D9*)ctx;
    *out_complete = false;
    if( side == TRSPK_BAKE_SIDE_WORLD )
    {
        bool const pending = renderer->static_batch_upload_pending;
        bool const ok = d3d9_upload_dirty_static_batches(renderer);
        trspk_bake_note_world_upload(&renderer->bake, ok);
        *out_complete = ok && !renderer->static_batch_upload_pending;
        return pending ? 1u : 0u;
    }
    renderer->stage_prefill_frames++;
    if( !trspk_world_build_stage_open(&renderer->build) || !renderer->device || renderer->reset_pending )
        return 0u;
    if( !d3d9_static_pages_ensure(renderer, d3d9_world_side(renderer, &renderer->build.stage)) )
        return 0u;
    /* What the stage baked goes to the page buffer, a range per chunk. */
    *out_complete = d3d9_upload_static_side(renderer, d3d9_world_side(renderer, &renderer->build.stage));
    return 1u;
}

/* Its side's pages claimed once, before the first bake, for every add exactly
 * as placed (trspk_world_build_stage_reserve_wanted: no headroom). */
static void
d3d9_bake_stage_reserve(
    void* ctx,
    uint64_t vertices)
{
    struct ToriPlatformWin32_Renderer_D3D9* renderer = (struct ToriPlatformWin32_Renderer_D3D9*)ctx;
    d3d9_world_side_claim_pages(renderer, 1u - renderer->world_side, vertices);
}

/* The stage was just reported prepared (the module told the scene, which
 * the job's swap waits for): the renderer's own record of it. */
static void
d3d9_bake_stage_prepared(
    void* ctx,
    int batch_id)
{
    struct ToriPlatformWin32_Renderer_D3D9* renderer = (struct ToriPlatformWin32_Renderer_D3D9*)ctx;
    struct TRSPK_WorldSlot* stage = &renderer->build.stage;
    /* Zoned: the pending window's zones are up (core/trspk_zone.h); there
     * is no stage build to describe. Said once a window by the module. */
    if( renderer->bake.zones )
    {
        struct TRSPK_ZoneTable const* table = renderer->bake.zones;
        uint32_t zones = 0u;
        uint64_t vertices = 0u;
        for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
            if( table->zones[z].pending )
            {
                zones++;
                vertices += table->zones[z].used_vertices;
            }
        if( renderer->rebuild_log )
            TORI_TELEM_LINE(REBUILD_TIMING,
                "d3d9_zone: stage id=%d prepared zones=%u vertices=%llu frames=%u\n",
                batch_id,
                zones,
                (unsigned long long)vertices,
                table->since_begun ? renderer->bake.frame_serial - table->since_first_frame : 0u);
        return;
    }
    if( renderer->rebuild_log && !renderer->stage_prepared_said )
        TORI_TELEM_LINE(REBUILD_TIMING, 
            "d3d9_world: stage id=%d prepared records=%u chunks=%u pages=%u gpu_pages=%u frames=%u\n",
            batch_id,
            stage->record_count,
            trspk_batch16_chunk_count(stage->pages),
            renderer->static_page_count,
            d3d9_world_side(renderer, stage)->gpu_page_capacity,
            renderer->stage_prefill_frames);
    renderer->stage_prepared_said = true;
}

/* The retired (or cancelled) stage's CPU chunks. Its side's pages were
 * invalidated when its build was dropped; its vertex buffer is KEPT, and the
 * next stage on this side uploads into it (d3d9_static_pages_ensure makes it
 * anew only when that stage claims more pages than it holds).
 *
 * Releasing it here (738d2fece) made every rebuild free one DEFAULT-pool
 * buffer of up to 512 MB and create the next: on Windows 11 (AMD Radeon
 * 8060S, measured 2026-12-02) the swap frame's Present then waited 30-98 ms,
 * growing over the session, against 9-24 ms with the buffer kept. */
static void
d3d9_bake_stage_release(void* ctx)
{
    struct ToriPlatformWin32_Renderer_D3D9* renderer = (struct ToriPlatformWin32_Renderer_D3D9*)ctx;
    trspk_world_build_stage_release(&renderer->build);
    d3d9_world_sides_sync(renderer);
}

static void
d3d9_bake_report(
    void* ctx,
    char const* kind,
    char const* json)
{
    (void)ctx;
    TORI_TELEM_LINE(BAKE_PROFILE, "d3d9_world: %s %s\n", kind, json);
}

/*
 * THE ZONED WORLD's buffers (core/trspk_zone.h): one DEFAULT-pool vertex
 * buffer a zone, written once, by one Lock of a buffer no frame in flight
 * reads (the module's rule: a dropped zone's buffer is reused only
 * TRSPK_BAKE_FRAMES_IN_FLIGHT frame steps after its last draw). Named to the
 * module by its slot + 1. None while the device is lost or owes a Reset: a
 * DEFAULT-pool buffer alive then would make the Reset fail; the module keeps
 * the zone queued and asks again on a later frame.
 */
static uint32_t
d3d9_bake_buffer_create(
    void* ctx,
    uint32_t vertices,
    bool arena)
{
    struct ToriPlatformWin32_Renderer_D3D9* renderer = (struct ToriPlatformWin32_Renderer_D3D9*)ctx;
    struct D3D9ZoneBuffer* zone_buffer = NULL;
    uint32_t slot;
    HRESULT hr;
    /* This lane's only pooled buffers are zones' (no arenas: its world build
     * is empty; no static-group pages: it keeps its own buffer). */
    assert(arena);
    (void)arena;
    assert(vertices > 0u);
    if( !renderer->device || renderer->reset_pending )
        return 0u;
    for( slot = 0u; slot < renderer->zone_buffer_count; slot++ )
        if( !renderer->zone_buffers[slot].live )
            break;
    if( slot == renderer->zone_buffer_count )
    {
        if( renderer->zone_buffer_count == renderer->zone_buffer_capacity )
        {
            uint32_t const capacity = renderer->zone_buffer_capacity ? renderer->zone_buffer_capacity * 2u : 256u;
            struct D3D9ZoneBuffer* grown = (struct D3D9ZoneBuffer*)ToriMem_Realloc(
                ToriMem_Renderer(), renderer->zone_buffers, (size_t)capacity * sizeof(*grown));
            assert(grown);
            memset(grown + renderer->zone_buffer_capacity, 0,
                (size_t)(capacity - renderer->zone_buffer_capacity) * sizeof(*grown));
            renderer->zone_buffers = grown;
            renderer->zone_buffer_capacity = capacity;
        }
        renderer->zone_buffer_count++;
    }
    zone_buffer = &renderer->zone_buffers[slot];
    hr = IDirect3DDevice9_CreateVertexBuffer(
        renderer->device,
        (UINT)((uint64_t)vertices * sizeof(struct TRSPK_VertexD3D9)),
        D3DUSAGE_WRITEONLY,
        0u,
        D3DPOOL_DEFAULT,
        &zone_buffer->vbo,
        NULL);
    if( FAILED(hr) )
    {
        zone_buffer->vbo = NULL;
        d3d9_log_hr("CreateVertexBuffer(zone)", hr);
        return 0u;
    }
    zone_buffer->vertices = vertices;
    zone_buffer->used = 0u;
    zone_buffer->live = true;
    return slot + 1u;
}

static void
d3d9_bake_buffer_delete(
    void* ctx,
    uint32_t buffer)
{
    struct ToriPlatformWin32_Renderer_D3D9* renderer = (struct ToriPlatformWin32_Renderer_D3D9*)ctx;
    struct D3D9ZoneBuffer* zone_buffer = d3d9_zone_buffer(renderer, buffer);
    /* Its buffer may have gone already, before a Reset that has not
     * succeeded yet (d3d9_release_default_pool). */
    if( zone_buffer->vbo )
        IDirect3DVertexBuffer9_Release(zone_buffer->vbo);
    trspk_triangles_free(&zone_buffer->triangles);
    memset(zone_buffer, 0, sizeof(*zone_buffer));
}

/* One record of a zone into the scratch, at its zone-local position, and
 * classified for the depth path (a no-op for the painter). */
static void
d3d9_bake_zone_record(
    void* ctx,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base)
{
    struct ToriPlatformWin32_Renderer_D3D9* renderer = (struct ToriPlatformWin32_Renderer_D3D9*)ctx;
    struct TRSPK_ZoneRecord const* baking = trspk_zone_record(renderer->bake.zones, record);
    (void)zone;
    if( d3d9_bake_pose_vertices(renderer, vbo, triangles, vertex_base, baking->model, &baking->position) )
        d3d9_zbuffer_zone_pose_baked(
            renderer, baking->element_id, baking->anim_index, baking->pose_id, baking->model);
}

/* The scratch's [0, vertices) into the zone's buffer, from offset 0, one
 * copy a scratch page; and each triangle's draw config beside it, for the
 * draw ranges (a zone keeps no vertices on the CPU). False without a device
 * to send to: the zone is baked again on a later frame. */
static bool
d3d9_bake_zone_upload(
    void* ctx,
    uint32_t buffer,
    const struct TRSPK_VBO* vbo,
    uint32_t vertices)
{
    struct ToriPlatformWin32_Renderer_D3D9* renderer = (struct ToriPlatformWin32_Renderer_D3D9*)ctx;
    struct D3D9ZoneBuffer* zone_buffer = d3d9_zone_buffer(renderer, buffer);
    struct TRSPK_Triangles const* scratch_triangles = &renderer->bake.zones->scratch_triangles;
    uint32_t const triangle_count = vertices / 3u;
    size_t const stride = sizeof(struct TRSPK_VertexD3D9);
    uint8_t* locked = NULL;
    assert(vbo);
    assert(vertices > 0u);
    assert(vertices <= zone_buffer->vertices);
    assert(vertices <= vbo->vertex_count);
    if( !renderer->device || renderer->reset_pending || !zone_buffer->vbo )
        return false;
    if( FAILED(IDirect3DVertexBuffer9_Lock(
            zone_buffer->vbo, 0u, (UINT)((uint64_t)vertices * stride), (void**)&locked, 0u)) )
        return false;
    for( uint32_t first = 0u; first < vertices; )
    {
        uint32_t const run = trspk_vbo_run(vbo, first, vertices);
        memcpy(locked + (size_t)first * stride, trspk_vbo_span(vbo, first, run), (size_t)run * stride);
        first += run;
    }
    IDirect3DVertexBuffer9_Unlock(zone_buffer->vbo);
    trspk_triangles_ensure(&zone_buffer->triangles, triangle_count);
    for( uint32_t first = 0u; first < triangle_count; )
    {
        uint32_t run = trspk_triangles_run(scratch_triangles, first, triangle_count);
        uint32_t const own = trspk_triangles_run(&zone_buffer->triangles, first, triangle_count);
        if( own < run )
            run = own;
        memcpy(trspk_triangles_span(&zone_buffer->triangles, first, run),
            trspk_triangles_span(scratch_triangles, first, run),
            (size_t)run * sizeof(int));
        first += run;
    }
    zone_buffer->used = vertices;
    return true;
}

static void
d3d9_bake_zone_dropped(
    void* ctx,
    uint32_t zone)
{
    d3d9_zbuffer_zone_dropped((struct ToriPlatformWin32_Renderer_D3D9*)ctx, zone);
}

/* TORIRS_REBUILD_TIMING: one line a window presented ("present": its zones,
 * those up, those sent for it, the uploads and bytes of those, frames from
 * the first ZONE_BEGIN) and one when it is whole ("whole": the uploads after
 * the present, frames from it). */
static void
d3d9_bake_zone_window(
    void* ctx,
    char const* what,
    const struct TRSPK_ZoneWindowStats* stats)
{
    struct ToriPlatformWin32_Renderer_D3D9* renderer = (struct ToriPlatformWin32_Renderer_D3D9*)ctx;
    if( !renderer->rebuild_log )
        return;
    TORI_TELEM_LINE(REBUILD_TIMING,
        "d3d9_zone: %s base=%d,%d size=%d zones=%u uploaded=%u fresh=%u uploads=%u kb=%llu frames=%u gpu_mb=%llu\n",
        what,
        stats->base_x,
        stats->base_z,
        stats->size,
        stats->zones,
        stats->uploaded,
        stats->fresh,
        stats->uploads,
        (unsigned long long)(stats->bytes >> 10),
        stats->frames,
        (unsigned long long)(trspk_zone_gpu_bytes(renderer->bake.zones, renderer->bake.caps.vertex_bytes) >> 20));
}

/* D3D9 locks a page of the buffer at a time: an upload into the drawn side
 * costs its pages, not the side, so the drawn build goes up every frame it
 * changed. The static world is zones (core/trspk_zone.h): a buffer each,
 * baked zone-local, the window presented the only swap. */
static void
d3d9_bake_init(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    struct TRSPK_BakeBackend backend;
    struct TRSPK_BakeCaps caps;
    memset(&backend, 0, sizeof(backend));
    backend.ctx = renderer;
    backend.now_us = d3d9_bake_now_us;
    backend.bake = d3d9_bake_record;
    backend.upload = d3d9_bake_upload;
    backend.stage_reserve = d3d9_bake_stage_reserve;
    backend.scene = &renderer->scene;
    backend.stage_prepared = d3d9_bake_stage_prepared;
    backend.stage_release = d3d9_bake_stage_release;
    backend.report = d3d9_bake_report;
    backend.prof_on = TRSPK_BAKE_PROF_HOOK(TrspkBakeTelemetry_On);
    backend.buffer_create = d3d9_bake_buffer_create;
    backend.buffer_delete = d3d9_bake_buffer_delete;
    backend.zone_bake = d3d9_bake_zone_record;
    backend.zone_upload = d3d9_bake_zone_upload;
    backend.zone_dropped = d3d9_bake_zone_dropped;
    backend.zone_window = d3d9_bake_zone_window;
    memset(&caps, 0, sizeof(caps));
    caps.stage_prebake = true;
    caps.vertex_bytes = (uint32_t)trspk_vbo_vertex_size(TRSPK_VERTEX_FORMAT_D3D9);
    caps.layout = "FVF XYZ DIFFUSE TEX1";
    /* The pool's unit, read only for arenas, which this lane never takes
     * (its world build is empty). */
    caps.arena_pages = 1u;
    caps.zoned = true;
    caps.zone_format = TRSPK_VERTEX_FORMAT_D3D9;
    trspk_bake_init(&renderer->bake, &renderer->build, &backend, caps);
}

/*
 * TORIRSRC_WORLD_HOLD (the policy is the app's, app_world_hold_op), on the
 * viewport the pass's BEGIN_3D set: KEEP StretchRects it out of the render
 * target into world_hold (made, or remade at a new size, in the target's
 * format); DRAW StretchRects it back, or clears the viewport black when
 * nothing is kept. A multisampled target is neither kept nor drawn into.
 */
static void
d3d9_world_hold(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    enum ToriRS_WorldHoldOp op)
{
    IDirect3DSurface9* target = NULL;
    D3DSURFACE_DESC desc;
    D3DVIEWPORT9 vp;
    RECT rect;
    RECT whole;
    HRESULT hr;

    assert(renderer);
    if( !renderer->device )
        return;
    vp = renderer->world_viewport;
    if( vp.Width == 0u || vp.Height == 0u )
        return;
    if( FAILED(IDirect3DDevice9_GetRenderTarget(renderer->device, 0u, &target)) )
        return;
    hr = IDirect3DSurface9_GetDesc(target, &desc);
    assert(SUCCEEDED(hr));
    rect.left = (LONG)vp.X;
    rect.top = (LONG)vp.Y;
    rect.right = (LONG)(vp.X + vp.Width);
    rect.bottom = (LONG)(vp.Y + vp.Height);
    if( desc.MultiSampleType != D3DMULTISAMPLE_NONE )
        renderer->world_hold_valid = false;
    else if( op == TORIRS_WORLD_HOLD_KEEP )
    {
        if( renderer->world_hold &&
            (renderer->world_hold_w != (int)vp.Width || renderer->world_hold_h != (int)vp.Height) )
        {
            IDirect3DSurface9_Release(renderer->world_hold);
            renderer->world_hold = NULL;
        }
        if( !renderer->world_hold )
        {
            hr = IDirect3DDevice9_CreateRenderTarget(
                renderer->device, vp.Width, vp.Height, desc.Format, D3DMULTISAMPLE_NONE, 0u, FALSE,
                &renderer->world_hold, NULL);
            if( FAILED(hr) )
            {
                /* Out of video memory or a device being lost: no picture
                 * this time, the black viewport if it is needed. */
                renderer->world_hold = NULL;
                renderer->world_hold_valid = false;
                IDirect3DSurface9_Release(target);
                return;
            }
            renderer->world_hold_w = (int)vp.Width;
            renderer->world_hold_h = (int)vp.Height;
        }
        whole.left = 0;
        whole.top = 0;
        whole.right = (LONG)vp.Width;
        whole.bottom = (LONG)vp.Height;
        hr = IDirect3DDevice9_StretchRect(
            renderer->device, target, &rect, renderer->world_hold, &whole, D3DTEXF_NONE);
        renderer->world_hold_valid = SUCCEEDED(hr);
    }
    if( op == TORIRS_WORLD_HOLD_DRAW )
    {
        if( renderer->world_hold_valid )
        {
            whole.left = 0;
            whole.top = 0;
            whole.right = renderer->world_hold_w;
            whole.bottom = renderer->world_hold_h;
            hr = IDirect3DDevice9_StretchRect(
                renderer->device, renderer->world_hold, &whole, target, &rect,
                renderer->world_hold_w == (int)vp.Width && renderer->world_hold_h == (int)vp.Height
                    ? D3DTEXF_NONE
                    : D3DTEXF_LINEAR);
            if( SUCCEEDED(hr) )
            {
                IDirect3DSurface9_Release(target);
                return;
            }
        }
        {
            D3DRECT clear;
            clear.x1 = rect.left;
            clear.y1 = rect.top;
            clear.x2 = rect.right;
            clear.y2 = rect.bottom;
            IDirect3DDevice9_Clear(renderer->device, 1u, &clear, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0u);
        }
    }
    IDirect3DSurface9_Release(target);
}

/* One command, as the painter and the depth pass take it. The OSRS
 * renderers take their world commands themselves and the rest through this. */
void
d3d9_dispatch(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const struct ToriRS_RenderCommand* command)
{
    assert(renderer);
    assert(command);
    switch( command->kind )
    {
    case TORIRSRC_BEGIN_3D:
        d3d9_begin_3d(renderer, &command->u.begin_3d);
        break;
    case TORIRSRC_END_3D:
        d3d9_end_3d(renderer);
        break;
    case TORIRSRC_WORLD_HOLD:
        d3d9_world_hold(renderer, command->u.world_hold.op);
        break;
    case TORIRSRC_BEGIN_2D:
        d3d9_begin_2d(renderer, command);
        break;
    case TORIRSRC_END_2D:
        d3d9_end_2d(renderer, command);
        break;
    case TORIRSRC_TEX_LOAD:
        if( command->u.tex_load.texture )
            (void)d3d9_load_texture_object(
                renderer,
                command->u.tex_load.texture_id,
                command->u.tex_load.texture);
        break;
    case TORIRSRC_TEX_UNLOAD:
        d3d9_unload_texture(renderer, command->u.tex_load.texture_id);
        break;
    case TORIRSRC_MODEL_LOAD:
        d3d9_model_load(renderer, &command->u.model_load);
        break;
    case TORIRSRC_MODEL_UNLOAD:
        d3d9_model_unload(renderer, command->u.model_load.element_id);
        break;
    case TORIRSRC_ANIM_LOAD:
        d3d9_animation_load(renderer, &command->u.anim_load);
        break;
    case TORIRSRC_ANIM_UNLOAD:
        d3d9_animation_track_unload(
            renderer,
            command->u.anim_load.element_id,
            command->u.anim_load.anim_index);
        break;
    case TORIRSRC_BATCH3D_BEGIN:
        d3d9_world_begin(renderer, &command->u.batch);
        break;
    case TORIRSRC_BATCH3D_MODEL_ADD:
    case TORIRSRC_BATCH3D_ANIM_ADD:
        /* Zoned (core/trspk_zone.h): every add is a zone's. */
        if( renderer->bake.zones )
            d3d9_zone_add(renderer, &command->u.batch, command->kind == TORIRSRC_BATCH3D_ANIM_ADD);
        else
            d3d9_world_add(renderer, &command->u.batch, command->kind == TORIRSRC_BATCH3D_ANIM_ADD);
        break;
    case TORIRSRC_BATCH3D_END:
        d3d9_world_end(renderer, &command->u.batch);
        break;
    case TORIRSRC_BATCH3D_STAGE_BEGIN:
        d3d9_world_stage_begin(renderer, command->u.batch.batch_id);
        break;
    case TORIRSRC_BATCH3D_SWAP:
        d3d9_world_swap(renderer, command->u.batch.batch_id);
        break;
    case TORIRSRC_ZONE_BEGIN:
    case TORIRSRC_ZONE_END:
    case TORIRSRC_ZONE_DROP:
    case TORIRSRC_WORLD_PRESENT:
        d3d9_zone_command(renderer, command);
        break;
    case TORIRSRC_BATCH3D_CLEAR:
        d3d9_world_clear(renderer, &command->u.batch);
        if( command->u.batch.clear_all )
        {
            /* A scene reset: the retained models went with it. */
            trspk_pose_table_clear(&renderer->poses);
            trspk_anim_track_forget_all(&renderer->anim_tracks);
            /* Its pages too (trspk_modelarena_release): the next region is
             * made of them. */
            if( renderer->groups[TRSPK_VBO_GROUP_STATIC].arena )
                trspk_modelarena_release(renderer->groups[TRSPK_VBO_GROUP_STATIC].arena);
        }
        break;
    case TORIRSRC_DRAW_MODEL:
        d3d9_draw_model(renderer, &command->u.model);
        break;

    case TORIRSRC_CLEAR_RECT:
        d3d9_ui_draw_clear_rect(renderer, &command->u.clear_rect);
        break;
    case TORIRSRC_FILL_RECT:
        d3d9_ui_draw_fill_rect(renderer, &command->u.fill_rect);
        break;
    case TORIRSRC_DRAW_MODEL_WIDGET:
        d3d9_ui_draw_model_widget(renderer, &command->u.model_widget);
        break;
    case TORIRSRC_SPRITE:
        d3d9_ui_draw_sprite(renderer, &command->u.sprite);
        break;
    case TORIRSRC_FONT:
        d3d9_ui_draw_font(renderer, &command->u.font);
        break;
    case TORIRSRC_LINE:
        d3d9_ui_draw_line(renderer, &command->u.line);
        break;
    case TORIRSRC_TEX_BEGIN:
    case TORIRSRC_TEX_END:
    case TORIRSRC_SPRITE_BEGIN:
    case TORIRSRC_SPRITE_END:
    case TORIRSRC_FONT_BEGIN:
    case TORIRSRC_FONT_END:
        break;

    case TORIRSRC_SPRITE_LOAD:
        /* The scene owns pixels. Upload stays lazy so assets never drawn by
         * this backend consume atlas space or transfer bandwidth. */
        break;
    case TORIRSRC_SPRITE_UNLOAD:
        d3d9_ui_flush(renderer);
        d3d9_ui_sprite_invalidate(renderer, command->u.sprite_load.element_id);
        break;
    case TORIRSRC_FONT_LOAD:
    {
        int slot_index = d3d9_ui_font_slot_index(
            renderer, command->u.font_load.font_id, true);
        if( slot_index >= 0 )
        {
            struct D3D9UIFontSlot* slot = &renderer->ui_fonts[slot_index];
            if( slot->font != command->u.font_load.font )
            {
                d3d9_ui_flush(renderer);
                d3d9_ui_font_release_slot(slot);
                slot->font = command->u.font_load.font;
            }
        }
        break;
    }
    case TORIRSRC_FONT_UNLOAD:
    {
        int slot_index = d3d9_ui_font_slot_index(
            renderer, command->u.font_load.font_id, false);
        if( slot_index >= 0 )
        {
            d3d9_ui_flush(renderer);
            d3d9_ui_font_release_slot(&renderer->ui_fonts[slot_index]);
            renderer->ui_fonts[slot_index].font = NULL;
            renderer->ui_fonts[slot_index].font_id = -1;
        }
        break;
    }
    case TORIRSRC_POLYGON_BEGIN:
        renderer->polygon = command->u.polygon_begin;
        renderer->polygon_count = 0;
        renderer->polygon_open = 1;
        break;
    case TORIRSRC_POLYGON_POINT:
        /* Points past the cap are dropped rather than growing the run, as in
         * every other backend: the emitter never sends more than the cap. */
        if( renderer->polygon_open && renderer->polygon_count < TORIRS_POLYGON_MAX_POINTS )
        {
            renderer->polygon_x[renderer->polygon_count] = command->u.polygon_point.x;
            renderer->polygon_y[renderer->polygon_count] = command->u.polygon_point.y;
            renderer->polygon_count++;
        }
        break;
    case TORIRSRC_POLYGON_END:
        d3d9_ui_polygon_end(renderer);
        break;
    case TORIRSRC_NONE:
        break;
    }
}

static void
d3d9_draw_solid_rect(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int x,
    int y,
    int width,
    int height,
    D3DCOLOR color)
{
    struct D3D9OverlayVertex quad[4];
    float x0;
    float y0;
    float x1;
    float y1;
    if( width <= 0 || height <= 0 || renderer->width <= 0 || renderer->height <= 0 )
        return;
    x0 = (float)renderer->lb_x + (float)x * renderer->lb_w / renderer->width - 0.5f;
    y0 = (float)renderer->lb_y + (float)y * renderer->lb_h / renderer->height - 0.5f;
    x1 = (float)renderer->lb_x + (float)(x + width) * renderer->lb_w / renderer->width - 0.5f;
    y1 = (float)renderer->lb_y + (float)(y + height) * renderer->lb_h / renderer->height - 0.5f;
    quad[0] = (struct D3D9OverlayVertex){ x0, y0, 0.0f, 1.0f, color, 0.0f, 0.0f };
    quad[1] = (struct D3D9OverlayVertex){ x1, y0, 0.0f, 1.0f, color, 0.0f, 0.0f };
    quad[2] = (struct D3D9OverlayVertex){ x0, y1, 0.0f, 1.0f, color, 0.0f, 0.0f };
    quad[3] = (struct D3D9OverlayVertex){ x1, y1, 0.0f, 1.0f, color, 0.0f, 0.0f };
    IDirect3DDevice9_SetVertexShader(renderer->device, NULL);
    IDirect3DDevice9_SetPixelShader(renderer->device, NULL);
    IDirect3DDevice9_SetFVF(renderer->device, D3D9_OVERLAY_FVF);
    IDirect3DDevice9_SetRenderState(renderer->device, D3DRS_ZENABLE, D3DZB_FALSE);
    IDirect3DDevice9_SetRenderState(renderer->device, D3DRS_ZWRITEENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(renderer->device, D3DRS_ALPHATESTENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(renderer->device, D3DRS_ALPHABLENDENABLE, FALSE);
    d3d9_set_no_texture(renderer->device);
    IDirect3DDevice9_DrawPrimitiveUP(
        renderer->device, D3DPT_TRIANGLESTRIP, 2u, quad, (UINT)sizeof(quad[0]));
}

struct ToriPlatformWin32_Renderer_D3D9*
ToriPlatformWin32_Renderer_D3D9_New(int width, int height)
{
    struct ToriPlatformWin32_Renderer_D3D9* renderer;
    uint8_t* white_tile;
    bool white_ok;
    uint32_t group;
    int texture;
    if( width <= 0 || height <= 0 )
        return NULL;
    renderer = (struct ToriPlatformWin32_Renderer_D3D9*)ToriMem_Calloc(
        ToriMem_Renderer(), 1u, sizeof(*renderer));
    assert(renderer);
    renderer->width = width;
    renderer->height = height;
    renderer->interface_scale_mode = 2;
    renderer->tex_slot_next = 1u;
    for( texture = 0; texture < TORIDRAW_TEXTURE_ID_CAPACITY; texture++ )
        renderer->tex_slot_of_id[texture] = -1;
    for( texture = 0; texture < D3D9_UI_FONT_CAP; texture++ )
        renderer->ui_fonts[texture].font_id = -1;

    trspk_pose_table_init(&renderer->poses);
    trspk_pose_table_init(&renderer->batch_poses);
    trspk_pose_table_init(&renderer->stage_batch_poses);
    /* The world build's two sides (struct D3D9StaticBatch); the drawn one is
     * side 0 until the first swap. */
    trspk_world_build_init_paged(&renderer->build, TRSPK_VERTEX_FORMAT_D3D9,
        torirs_env_prep_target_us(), torirs_env_prep_slice_us(),
        TRSPK_PREP_TARGET_US, TRSPK_PREP_SLICE_US);
    renderer->static_batches = (struct D3D9StaticBatch*)ToriMem_Calloc(
        ToriMem_Renderer(), 2u, sizeof(*renderer->static_batches));
    assert(renderer->static_batches);
    renderer->static_batch_count = 2u;
    renderer->world_side = 0u;
    d3d9_world_sides_sync(renderer);
    d3d9_bake_init(renderer);
    {
        /* Telemetry\'s rebuild_timing source (alias TORIRS_REBUILD_TIMING). */
        renderer->rebuild_log = TORI_TELEM_ON(REBUILD_TIMING);
    }
    renderer->ibo_chain = trspk_ibochain_create(TRSPK_INDEX_FORMAT_U16);
    renderer->draw_ranges = trspk_drawrangelist_create(D3D9_DRAWRANGE_CAP);
    renderer->ui_batch.vertices = (struct D3D9OverlayVertex*)ToriMem_Alloc(
        ToriMem_Renderer(), D3D9_UI_BATCH_MAX_VERTS * sizeof(renderer->ui_batch.vertices[0]));
    /* ::zbuffer stays NULL here, so a renderer that never reaches Init -- the
     * headless retained test API attaches a scene without one -- runs the
     * painter path, which needs no setup. */
    if( !renderer->ibo_chain || !renderer->draw_ranges ||
        !trspk_atlas_init_grid(
            &renderer->atlas,
            D3D9_ATLAS_DIM,
            D3D9_ATLAS_DIM,
            TRSPK_ATLAS_TILE,
            TRSPK_ATLAS_TILE,
            4u) ||
        !trspk_atlas_init_binpack(
            &renderer->ui_sprite_atlas, D3D9_UI_ATLAS_DIM, D3D9_UI_ATLAS_DIM, 4u) )
    {
        ToriPlatformWin32_Renderer_D3D9_Free(renderer);
        return NULL;
    }
    /* Once per renderer start: made here, not a 64 KB static. */
    white_tile = ToriMem_Alloc(ToriMem_Renderer(), TRSPK_ATLAS_TILE * TRSPK_ATLAS_TILE * 4u);
    assert(white_tile);
    memset(white_tile, 0xff, TRSPK_ATLAS_TILE * TRSPK_ATLAS_TILE * 4u);
    white_ok = trspk_atlas_grid_insert_at(
        &renderer->atlas,
        0u,
        white_tile,
        TRSPK_ATLAS_TILE * 4u,
        TRSPK_ATLAS_TILE,
        TRSPK_ATLAS_TILE,
        NULL);
    ToriMem_Free(ToriMem_Renderer(), white_tile);
    if( !white_ok )
    {
        ToriPlatformWin32_Renderer_D3D9_Free(renderer);
        return NULL;
    }
    renderer->tex_resident[0] = 1u;

    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
    {
        struct D3D9ModelGroup* model_group = &renderer->groups[group];
        model_group->vbo_cpu = trspk_vbo_create(0u, TRSPK_VERTEX_FORMAT_D3D9);
        assert(model_group->vbo_cpu);
        trspk_vbo_set_label(
            model_group->vbo_cpu, group == TRSPK_VBO_GROUP_DYNAMIC ? "dynamic models" : "static models");
        if( !model_group->vbo_cpu )
        {
            ToriPlatformWin32_Renderer_D3D9_Free(renderer);
            return NULL;
        }
        model_group->arena = trspk_modelarena_create(
            model_group->vbo_cpu, &model_group->triangles, D3D9_VBO_PAGE, 64u);
        if( !model_group->arena )
        {
            ToriPlatformWin32_Renderer_D3D9_Free(renderer);
            return NULL;
        }
        model_group->reset_each_frame = group == TRSPK_VBO_GROUP_DYNAMIC;
    }
    d3d9_ui_batch_reset(renderer);
    return renderer;
}

#if defined(TORIRS_D3D9_RETAINED_TEST_API)
_Static_assert(
    TORIRS_D3D9_RETAINED_GROUP_COUNT == TRSPK_VBO_GROUP_COUNT,
    "retained test stats must cover every D3D9 model group");

bool
ToriPlatformWin32_Renderer_D3D9_AttachSceneHeadlessForTest(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct ToriDraw_Scene* scene)
{
    assert(renderer);
    if( renderer->device )
        return false;
    assert(scene);
    renderer->scene = scene;
    renderer->kernel = ToriDraw_KernelGetGpu();
    return true;
}

bool
ToriPlatformWin32_Renderer_D3D9_GetRetainedStats(
    const struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct ToriPlatformWin32_Renderer_D3D9_RetainedStats* out_stats)
{
    uint32_t group_index;
    assert(renderer);
    assert(out_stats);
    memset(out_stats, 0, sizeof(*out_stats));
    for( group_index = 0u; group_index < TRSPK_VBO_GROUP_COUNT; group_index++ )
    {
        const struct D3D9ModelGroup* group = &renderer->groups[group_index];
        struct ToriPlatformWin32_Renderer_D3D9_RetainedGroupStats* out =
            &out_stats->groups[group_index];
        uint32_t slot_index;
        if( group->arena )
        {
            out->write_cursor = group->arena->write_cursor;
            out->slot_count = group->arena->slot_count;
            out->slot_capacity = group->arena->slot_capacity;
            for( slot_index = 0u; slot_index < group->arena->slot_count; slot_index++ )
                if( trspk_modelslot_is_alive(&group->arena->slots[slot_index]) )
                    out->alive_slot_count++;
        }
        if( group->vbo_cpu )
        {
            out->vertex_count = group->vbo_cpu->vertex_count;
            out->vertex_capacity = group->vbo_cpu->capacity;
        }
    }
    out_stats->pose_element_count = renderer->poses.element_count;
    out_stats->pose_element_capacity = renderer->poses.element_cap;
    return true;
}

bool
ToriPlatformWin32_Renderer_D3D9_GetPoseBase(
    const struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t* out_vertex_base)
{
    uint32_t locator;
    assert(renderer);
    assert(out_vertex_base);
    if( trspk_pose_table_get(
            &renderer->batch_poses,
            element_id,
            anim_index,
            pose_id,
            &locator) )
    {
        *out_vertex_base = locator & D3D9_BATCH_POSE_BASE_MASK;
        return true;
    }
    return trspk_pose_table_get(
            &renderer->poses,
            element_id,
            anim_index,
            pose_id,
            out_vertex_base);
}
#endif

static uint64_t
d3d9_pose_table_bytes(const struct TRSPK_PoseTable* table)
{
    uint64_t bytes = (uint64_t)table->element_cap * sizeof(struct TRSPK_PoseElement);
    uint32_t element_index;
    uint32_t track;
    for( element_index = 0u; element_index < table->element_count; element_index++ )
        for( track = 0u; track < TRSPK_POSE_TRACK_COUNT; track++ )
            bytes += (uint64_t)table->elements[element_index]
                         .tracks[track]
                         .pose_cap *
                sizeof(uint32_t);
    return bytes;
}

static uint64_t
d3d9_core_ibochain_bytes(const struct TRSPK_IBOChain* chain, uint32_t* out_nodes)
{
    uint64_t bytes = 0u;
    uint32_t nodes = 0u;
    const struct TRSPK_IBOChainNode* node;
    assert(chain);
    for( node = chain->head; node; node = node->next )
    {
        bytes += sizeof(*node) + (uint64_t)node->capacity * sizeof(uint16_t);
        nodes++;
    }
    for( node = chain->free_head; node; node = node->next )
    {
        bytes += sizeof(*node) + (uint64_t)node->capacity * sizeof(uint16_t);
        nodes++;
    }
    if( out_nodes )
        *out_nodes = nodes;
    return bytes;
}

/**
 * One-shot shutdown attribution of every retained pool the renderer owns.
 *
 * MANAGED-pool resources are reported apart from the CPU pools because each
 * one exists twice per process: the D3D9 runtime keeps a complete system
 * memory mirror it restores the video copy from, so their bytes hit private
 * working set even before the driver's own copy.
 */
static void
d3d9_report_retained_memory(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    uint64_t batch_vbo_cpu = 0u;
    uint64_t batch_tri_cpu = 0u;
    uint32_t batch_chunks = 0u;
    uint64_t group_vbo_cpu[TRSPK_VBO_GROUP_COUNT];
    uint64_t group_tri_cpu[TRSPK_VBO_GROUP_COUNT];
    uint64_t group_slots_cpu[TRSPK_VBO_GROUP_COUNT];
    uint64_t group_vbo_gpu[TRSPK_VBO_GROUP_COUNT];
    uint64_t chain_bytes = 0u;
    uint32_t chain_nodes = 0u;
    uint32_t batch;
    uint32_t group;
    uint32_t chunk_index;
    assert(renderer);
    for( batch = 0u; batch < renderer->static_batch_count; batch++ )
    {
        struct TRSPK_Batch16* cpu = renderer->static_batches[batch].cpu;
        uint32_t count;
        if( !cpu )
            continue;
        count = trspk_batch16_chunk_count(cpu);
        for( chunk_index = 0u; chunk_index < count; chunk_index++ )
        {
            const struct TRSPK_Batch16Chunk* chunk =
                trspk_batch16_get_chunk(cpu, chunk_index);
            if( !chunk )
                continue;
            batch_chunks++;
            if( chunk->vbo )
                batch_vbo_cpu += (uint64_t)chunk->vbo->capacity *
                    sizeof(struct TRSPK_VertexD3D9);
            batch_tri_cpu += (uint64_t)chunk->triangles.cap * sizeof(int);
        }
    }
    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
    {
        const struct D3D9ModelGroup* g = &renderer->groups[group];
        group_vbo_cpu[group] = g->vbo_cpu
            ? (uint64_t)g->vbo_cpu->capacity * sizeof(struct TRSPK_VertexD3D9)
            : 0u;
        group_tri_cpu[group] = (uint64_t)g->triangles.cap * sizeof(int);
        group_slots_cpu[group] = g->arena
            ? (uint64_t)g->arena->slot_capacity * sizeof(struct TRSPK_ModelSlot)
            : 0u;
        group_vbo_gpu[group] =
            (uint64_t)g->gpu_capacity * sizeof(struct TRSPK_VertexD3D9);
    }
    if( renderer->ibo_chain )
        chain_bytes = d3d9_core_ibochain_bytes(renderer->ibo_chain, &chain_nodes);
    TORIRS_LOG("d3d9_mem: === retained memory report ===\n"
        "d3d9_mem: batch16_cpu_vertices  %10.2f MB (%u chunks)\n"
        "d3d9_mem: batch16_cpu_configs   %10.2f MB\n"
        "d3d9_mem: static_vbo_default    %10.2f MB (%u pages; DEFAULT pool, no mirror)\n"
        "d3d9_mem: group_static_cpu      %10.2f MB (vbo) + %.2f MB (configs) + %.2f MB (slots)\n"
        "d3d9_mem: group_static_default  %10.2f MB (DEFAULT pool, no mirror)\n"
        "d3d9_mem: group_dynamic_cpu     %10.2f MB (vbo) + %.2f MB (configs)\n"
        "d3d9_mem: group_dynamic_default %10.2f MB\n"
        "d3d9_mem: ibo_default           %10.2f MB\n"
        "d3d9_mem: ibo_chain_cpu         %10.2f MB (%u nodes)\n"
        "d3d9_mem: draw_ranges_cpu       %10.2f MB\n"
        "d3d9_mem: model_indices_cpu     %10.2f MB\n"
        "d3d9_mem: atlas_cpu             %10.2f MB world + %.2f MB ui\n"
        "d3d9_mem: pose_tables_cpu       %10.2f MB\n",
        (double)batch_vbo_cpu / 1048576.0,
        batch_chunks,
        (double)batch_tri_cpu / 1048576.0,
        (double)(renderer->static_batches[0].gpu_page_capacity +
                 renderer->static_batches[1].gpu_page_capacity) * D3D9_VBO_PAGE *
            sizeof(struct TRSPK_VertexD3D9) / 1048576.0,
        renderer->static_batches[0].gpu_page_capacity + renderer->static_batches[1].gpu_page_capacity,
        (double)group_vbo_cpu[TRSPK_VBO_GROUP_STATIC] / 1048576.0,
        (double)group_tri_cpu[TRSPK_VBO_GROUP_STATIC] / 1048576.0,
        (double)group_slots_cpu[TRSPK_VBO_GROUP_STATIC] / 1048576.0,
        (double)group_vbo_gpu[TRSPK_VBO_GROUP_STATIC] / 1048576.0,
        (double)group_vbo_cpu[TRSPK_VBO_GROUP_DYNAMIC] / 1048576.0,
        (double)group_tri_cpu[TRSPK_VBO_GROUP_DYNAMIC] / 1048576.0,
        (double)group_vbo_gpu[TRSPK_VBO_GROUP_DYNAMIC] / 1048576.0,
        (double)renderer->gpu_ibo_capacity * sizeof(uint16_t) / 1048576.0,
        (double)chain_bytes / 1048576.0,
        chain_nodes,
        renderer->draw_ranges
            ? (double)renderer->draw_ranges->capacity *
                sizeof(struct TRSPK_DrawRange) / 1048576.0
            : 0.0,
        (double)renderer->model_index_capacity * sizeof(uint16_t) / 1048576.0,
        (double)renderer->atlas.stride * renderer->atlas.height / 1048576.0,
        (double)renderer->ui_sprite_atlas.stride * renderer->ui_sprite_atlas.height /
            1048576.0,
        ((double)d3d9_pose_table_bytes(&renderer->poses) +
            (double)d3d9_pose_table_bytes(&renderer->batch_poses)) /
            1048576.0);
    {
        /* The zoned world: its buffers (DEFAULT pool) and their triangles'
         * draw configs, the only CPU side a zone keeps. */
        uint64_t zone_gpu = 0u;
        uint64_t zone_configs = 0u;
        uint32_t zone_buffers = 0u;
        for( uint32_t i = 0u; i < renderer->zone_buffer_count; i++ )
        {
            if( !renderer->zone_buffers[i].live )
                continue;
            zone_buffers++;
            zone_gpu += (uint64_t)renderer->zone_buffers[i].vertices * sizeof(struct TRSPK_VertexD3D9);
            zone_configs += (uint64_t)renderer->zone_buffers[i].triangles.cap * sizeof(int);
        }
        TORIRS_LOG("d3d9_mem: zone_vbo_default      %10.2f MB (%u buffers; DEFAULT pool, no mirror)\n"
                   "d3d9_mem: zone_configs_cpu      %10.2f MB\n",
            (double)zone_gpu / 1048576.0,
            zone_buffers,
            (double)zone_configs / 1048576.0);
    }
    d3d9_zbuffer_report_memory(renderer);
}

void
ToriPlatformWin32_Renderer_D3D9_Free(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    uint32_t batch;
    uint32_t group;
    int texture;
    if( !renderer )
        return;
    d3d9_report_retained_memory(renderer);
    if( renderer->scene_active )
        d3d9_end_frame_scene(renderer);
    d3d9_release_default_pool(renderer);
    if( renderer->atlas_texture )
        IDirect3DTexture9_Release(renderer->atlas_texture);
    if( renderer->ui_sprite_atlas_texture )
        IDirect3DTexture9_Release(renderer->ui_sprite_atlas_texture);
    for( texture = 0; texture < D3D9_UI_FONT_CAP; texture++ )
        d3d9_ui_font_release_slot(&renderer->ui_fonts[texture]);
    for( texture = 0; texture < (int)renderer->ui_rotmask_count; texture++ )
        d3d9_ui_rotmask_release_slot(&renderer->ui_rotmasks[texture]);
    for( texture = 0; texture < TORIDRAW_TEXTURE_ID_CAPACITY; texture++ )
        if( renderer->animated_textures[texture] )
            IDirect3DTexture9_Release(renderer->animated_textures[texture]);
    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
    {
        if( renderer->groups[group].vbo_gpu )
            IDirect3DVertexBuffer9_Release(renderer->groups[group].vbo_gpu);
    }
    for( group = 0u; group < renderer->static_batch_count; group++ )
        if( renderer->static_batches[group].gpu_vbo )
            IDirect3DVertexBuffer9_Release(renderer->static_batches[group].gpu_vbo);
    if( renderer->device )
        IDirect3DDevice9_Release(renderer->device);
    if( renderer->d3d )
        IDirect3D9_Release(renderer->d3d);

    for( group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
    {
        if( renderer->groups[group].arena )
            trspk_modelarena_free(renderer->groups[group].arena);
        if( renderer->groups[group].vbo_cpu )
            trspk_vbo_free(renderer->groups[group].vbo_cpu);
        trspk_triangles_free(&renderer->groups[group].triangles);
    }
    if( renderer->ibo_chain )
        trspk_ibochain_free(renderer->ibo_chain);
    if( renderer->draw_ranges )
        trspk_drawrangelist_free(renderer->draw_ranges);
    trspk_pose_table_free(&renderer->poses);
    trspk_pose_table_free(&renderer->batch_poses);
    trspk_pose_table_free(&renderer->stage_batch_poses);
    trspk_pose_pool_free(&renderer->pose_pool);
    d3d9_zbuffer_destroy(renderer);
    d3d9_rev241_destroy(renderer);
    /* The sides' pages are the build's (trspk_world_build_free). */
    trspk_bake_free(&renderer->bake);
    /* The zones' buffers went with the DEFAULT pool above; their names and
     * triangle configs now. */
    d3d9_zone_buffers_forget(renderer);
    ToriMem_Free(ToriMem_Renderer(), renderer->zone_buffers);
    trspk_world_build_free(&renderer->build);
    trspk_anim_tracks_free(&renderer->anim_tracks);
    for( batch = 0u; batch < renderer->static_batch_count; batch++ )
        ToriMem_Free(ToriMem_Renderer(), renderer->static_batches[batch].page_ids);
    trspk_atlas_free(&renderer->atlas);
    trspk_atlas_free(&renderer->ui_sprite_atlas);
    for( texture = 0; texture < D3D9_UI_SPRITE_CAP; texture++ )
    {
        ToriMem_Free(ToriMem_Renderer(), renderer->ui_sprite_slots[texture].uvs);
        ToriMem_Free(ToriMem_Renderer(), renderer->ui_sprite_slots[texture].loaded);
        ToriMem_Free(ToriMem_Renderer(), renderer->ui_sprite_slots[texture].tiles);
    }
    ToriMem_Free(ToriMem_Renderer(), renderer->ui_rotmasks);
    ToriMem_Free(ToriMem_Renderer(), renderer->ui_batch.vertices);
    ToriMem_Free(ToriMem_Renderer(), renderer->model_indices);
    ToriMem_Free(ToriMem_Renderer(), renderer->static_pages);
    ToriMem_Free(ToriMem_Renderer(), renderer->static_batches);
    ToriMem_Free(ToriMem_Renderer(), renderer);
}

bool
ToriPlatformWin32_Renderer_D3D9_Init(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    void* native_window,
    struct ToriDraw_Scene* scene,
    bool z_buffer_enabled)
{
    assert(renderer);
    if( renderer->device )
        return false;
    /* This is the one place the painter and the depth pass are chosen between.
     * Creating the depth state selects d3d9_zbuffer_*; leaving it NULL selects
     * d3d9_painter_*, which has nothing to allocate. */
    d3d9_zbuffer_destroy(renderer);
    if( z_buffer_enabled && !d3d9_zbuffer_create(renderer) )
        return false;
    return d3d9_init_device(
        renderer, native_window, scene, z_buffer_enabled ? D3DFMT_D16 : D3DFMT_UNKNOWN);
}

/* The deepest depth format among `wanted` (best first) this adapter takes
 * beside its display format; D3DFMT_D16, which every D3D9 device has, when
 * none is. */
D3DFORMAT
d3d9_pick_depth_format(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    const D3DFORMAT* wanted,
    uint32_t wanted_count)
{
    D3DDISPLAYMODE mode;
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DFORMAT picked = D3DFMT_D16;
    (void)renderer;
    if( !d3d )
        return picked;
    if( SUCCEEDED(IDirect3D9_GetAdapterDisplayMode(d3d, D3DADAPTER_DEFAULT, &mode)) )
    {
        for( uint32_t i = 0u; i < wanted_count; i++ )
        {
            if( SUCCEEDED(IDirect3D9_CheckDeviceFormat(
                    d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, mode.Format, D3DUSAGE_DEPTHSTENCIL,
                    D3DRTYPE_SURFACE, wanted[i])) &&
                SUCCEEDED(IDirect3D9_CheckDepthStencilMatch(
                    d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, mode.Format, mode.Format,
                    wanted[i])) )
            {
                picked = wanted[i];
                break;
            }
        }
    }
    IDirect3D9_Release(d3d);
    return picked;
}

/*
 * The device on `native_window` and every resource the core draws with. A
 * depth buffer of `depth_format`; D3DFMT_UNKNOWN means none (the painter).
 * Each renderer's Init creates its world state first, then calls this.
 */
bool
d3d9_init_device(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    void* native_window,
    struct ToriDraw_Scene* scene,
    D3DFORMAT depth_format)
{
    DWORD behavior;
    HRESULT hr;
    int width;
    int height;
    assert(renderer);
    assert(!renderer->device);
    assert(native_window);
    assert(scene);
    renderer->hwnd = (HWND)native_window;
    renderer->scene = scene;
    renderer->kernel = ToriDraw_KernelGetGpu();
    if( !d3d9_read_client_size(renderer, &width, &height) || width <= 0 || height <= 0 )
        return false;
    renderer->client_w = width;
    renderer->client_h = height;
    renderer->d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if( !renderer->d3d )
    {
        TORIRS_ERR("D3D9: Direct3DCreate9 failed\n");
        return false;
    }
    memset(&renderer->caps, 0, sizeof(renderer->caps));
    (void)IDirect3D9_GetDeviceCaps(
        renderer->d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, &renderer->caps);
    if( renderer->caps.MaxTextureWidth < D3D9_ATLAS_DIM ||
        renderer->caps.MaxTextureHeight < D3D9_ATLAS_DIM )
    {
        TORIRS_LOG("D3D9: adapter texture cap %lux%lu is below the required 2048x2048 atlas\n",
            (unsigned long)renderer->caps.MaxTextureWidth,
            (unsigned long)renderer->caps.MaxTextureHeight);
        return false;
    }

    memset(&renderer->present, 0, sizeof(renderer->present));
    renderer->present.BackBufferWidth = (UINT)width;
    renderer->present.BackBufferHeight = (UINT)height;
    renderer->present.BackBufferFormat = D3DFMT_UNKNOWN;
    renderer->present.BackBufferCount = 1u;
    renderer->present.MultiSampleType = D3DMULTISAMPLE_NONE;
    renderer->present.SwapEffect = D3DSWAPEFFECT_DISCARD;
    renderer->present.hDeviceWindow = renderer->hwnd;
    renderer->present.Windowed = TRUE;
    renderer->present.EnableAutoDepthStencil = depth_format != D3DFMT_UNKNOWN ? TRUE : FALSE;
    renderer->present.AutoDepthStencilFormat =
        depth_format != D3DFMT_UNKNOWN ? depth_format : D3DFMT_D16;
    /* The client loop owns the 50 Hz deadline.  A second 60 Hz D3D wait
     * quantizes capped frames onto alternating refreshes (visible judder) and
     * makes --uncapped profiles advance game time while blocked in Present.
     * Classic IMMEDIATE is available on XP and keeps both Windows lanes on
     * the same pacing contract. */
    renderer->present.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    behavior = D3DCREATE_FPU_PRESERVE;
    if( renderer->caps.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT )
        behavior |= D3DCREATE_HARDWARE_VERTEXPROCESSING;
    else
        behavior |= D3DCREATE_SOFTWARE_VERTEXPROCESSING;
    hr = IDirect3D9_CreateDevice(
        renderer->d3d,
        D3DADAPTER_DEFAULT,
        D3DDEVTYPE_HAL,
        renderer->hwnd,
        behavior,
        &renderer->present,
        &renderer->device);
    if( FAILED(hr) && (behavior & D3DCREATE_HARDWARE_VERTEXPROCESSING) )
    {
        behavior &= ~D3DCREATE_HARDWARE_VERTEXPROCESSING;
        behavior |= D3DCREATE_SOFTWARE_VERTEXPROCESSING;
        hr = IDirect3D9_CreateDevice(
            renderer->d3d,
            D3DADAPTER_DEFAULT,
            D3DDEVTYPE_HAL,
            renderer->hwnd,
            behavior,
            &renderer->present,
            &renderer->device);
    }
    if( FAILED(hr) )
    {
        d3d9_log_hr("CreateDevice", hr);
        renderer->device = NULL;
        return false;
    }
    (void)IDirect3DDevice9_GetDeviceCaps(renderer->device, &renderer->caps);
    d3d9_ui_layer_probe(renderer);
    d3d9_update_letterbox(renderer);
    d3d9_restore_after_reset(renderer);
    if( !d3d9_upload_atlas(renderer) )
        return false;
    /* A device made after a build has pages: they go up with the next
     * uploads (the drawn build's before its first draw, a stage's before it
     * is reported prepared). */
    if( renderer->static_page_count > 0u )
        d3d9_mark_static_batches_dirty(renderer);
    /* Both world passes can hold a staged world build beside the drawn one
     * (TORIRSRC_BATCH3D_STAGE_BEGIN / _SWAP in render/torirs_render.h). */
    ToriDraw_SceneSetBatchStaging(scene, true);
    /* And the static world is ZONES (core/trspk_zone.h): the scene sends
     * ZONE_BEGIN .. WORLD_PRESENT and never a world batch. */
    ToriDraw_SceneSetZoneCommands(scene, true);
    return true;
}

void
ToriPlatformWin32_Renderer_D3D9_SetViewport(struct ToriPlatformWin32_Renderer_D3D9* renderer, int width, int height)
{
    assert(renderer);
    if( width <= 0 || height <= 0 || (renderer->width == width && renderer->height == height) )
        return;
    renderer->width = width;
    renderer->height = height;
    d3d9_update_letterbox(renderer);
    renderer->in2d = false;
    d3d9_ui_batch_reset(renderer);
}

void
ToriPlatformWin32_Renderer_D3D9_SetInterfaceScaleMode(struct ToriPlatformWin32_Renderer_D3D9* renderer, int mode)
{
    assert(renderer);
    if( mode < 0 )
        mode = 0;
    if( mode > 2 )
        mode = 2;
    /* Read at the next BEGIN_2D; no texture is refiltered. */
    renderer->interface_scale_mode = mode;
}

void
ToriPlatformWin32_Renderer_D3D9_SetClientScaling(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct ClientScaleSettings const* settings)
{
    assert(renderer);
    assert(settings);
    renderer->client_scale = *settings;
}

void
ToriPlatformWin32_Renderer_D3D9_SetPick(struct ToriPlatformWin32_Renderer_D3D9* renderer, int mouse_x, int mouse_y)
{
    assert(renderer);
    renderer->pick_enabled = true;
    renderer->pick_mouse_x = mouse_x;
    renderer->pick_mouse_y = mouse_y;
    ToriRS_PickHitsReset(&renderer->pick_hits);
}

struct ToriRS_PickHits const*
ToriPlatformWin32_Renderer_D3D9_PickHits(struct ToriPlatformWin32_Renderer_D3D9 const* renderer)
{
    return renderer ? &renderer->pick_hits : NULL;
}

void
ToriPlatformWin32_Renderer_D3D9_Execute(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct ToriRS_RenderCommand const* command)
{
    d3d9_dispatch(renderer, command);
}

/*
 * The bar's caption, in the 2D pass the UI text path needs.
 *
 * The same two facts the software lane draws (App_BootBarCaption), through
 * the same command struct the retained frame uses, so a boot sentence is one
 * picture and not one per renderer. Baseline + centred: the reference draws it
 * with centreString on the track's baseline, not into a widget box.
 *
 * The font id is a scene font id and d3d9_ui_ensure_font resolves it out of
 * the scene -- no TORIRSRC_FONT_LOAD reaches this lane during a boot, because
 * no frame is being walked to carry one.
 */
static void
d3d9_draw_boot_caption(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int caption_font_id,
    char const* caption)
{
    struct ToriRS_RenderCommand_Font font_command;

    assert(renderer);
    assert(caption);
    assert(caption_font_id >= 0);

    memset(&font_command, 0, sizeof(font_command));
    font_command.font_id = caption_font_id;
    font_command.x = BootBar_OriginX(renderer->width) + BOOT_BAR_W / 2;
    font_command.y = BootBar_OriginY(renderer->height) + BOOT_BAR_TEXT_BASELINE;
    font_command.color = 0xFFFFFF;
    font_command.center = 1;
    font_command.baseline = 1;
    font_command.text = caption;
    font_command.scissor_w = renderer->width;
    font_command.scissor_h = renderer->height;

    d3d9_begin_2d(renderer, NULL);
    d3d9_ui_draw_font(renderer, &font_command);
    d3d9_end_2d(renderer, NULL);
}

void
ToriPlatformWin32_Renderer_D3D9_DrawBootBar(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int progress,
    int caption_font_id,
    char const* caption)
{
    assert(renderer);
    if( !d3d9_begin_frame_scene(renderer) )
        return;
    /* progress < 0: clear only, no bar -- the post-login loading screen,
     * which is a black screen and the sentence alone on every lane. */
    if( progress >= 0 )
    {
        int bar_x;
        int bar_y;
        int fill_w;

        progress = d3d9_clampi(progress, 0, 100);
        d3d9_set_full_viewport(renderer);

        /*
         * The references' bar, not one of ours. @see engine/boot_bar.h -- the
         * constants are shared with the software lane so the same boot does not
         * draw two different pictures depending on which renderer came up.
         *
         * Three rects reach what BootBar_Draw reaches with four operations: a
         * filled red track, a black inset one pixel in that leaves the red as a
         * border and blacks the unfilled remainder, then the fill itself two
         * pixels in. The black ring between border and fill is the deob's, and
         * it is what makes the bar look recessed.
         */
        bar_x = renderer->width / 2 - BOOT_BAR_W / 2;
        bar_y = renderer->height / 2 - BOOT_BAR_ABOVE_CENTRE;
        fill_w = progress * BOOT_BAR_PX_PER_PERCENT;
        d3d9_draw_solid_rect(
            renderer, bar_x, bar_y, BOOT_BAR_W, BOOT_BAR_H, 0xff000000u | BOOT_BAR_COLOR);
        d3d9_draw_solid_rect(
            renderer, bar_x + 1, bar_y + 1, BOOT_BAR_W - 2, BOOT_BAR_H - 2, 0xff000000u);
        if( fill_w > 0 )
            d3d9_draw_solid_rect(renderer,
                                 bar_x + BOOT_BAR_INSET,
                                 bar_y + BOOT_BAR_INSET,
                                 fill_w,
                                 BOOT_BAR_FILL_H,
                                 0xff000000u | BOOT_BAR_COLOR);
    }
    if( caption && caption[0] && caption_font_id >= 0 )
        d3d9_draw_boot_caption(renderer, caption_font_id, caption);
    d3d9_end_frame_scene(renderer);
}

void
ToriPlatformWin32_Renderer_D3D9_SetFrameElapsed(struct ToriPlatformWin32_Renderer_D3D9* renderer, uint64_t elapsed_us)
{
    assert(renderer);
    renderer->build.frame_elapsed_us = elapsed_us;
}

void
ToriPlatformWin32_Renderer_D3D9_RenderFrame(struct ToriPlatformWin32_Renderer_D3D9* renderer, struct ToriRS_Frame* frame)
{
    struct ToriRS_RenderCommand command;
    uint64_t render_start_us;
    if( !d3d9_frame_begin(renderer, frame, &render_start_us) )
        return;
    while( ToriRS_FrameNextCommand(frame, &command) )
        d3d9_dispatch(renderer, &command);
    ToriRS_FrameEnd(frame);
    if( renderer->in3d )
        d3d9_end_3d(renderer);
    d3d9_frame_finish(renderer, render_start_us);
}

/* A frame up to its first command. False: the device cannot draw this frame. */
bool
d3d9_frame_begin(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct ToriRS_Frame* frame,
    uint64_t* out_render_start_us)
{
    assert(renderer);
    assert(frame);
    *out_render_start_us = PlatformWindow_TicksUs();
    if( !d3d9_begin_frame_scene(renderer) )
        return false;
    d3d9_trim_static_group(renderer);
    renderer->has_3d = false;
    renderer->in3d = false;
    renderer->in2d = false;
    renderer->frame_clock += 1.0;
    ToriRS_FrameBegin(frame);
    return true;
}

/* A frame after its commands and its world pass: the 2D pass closed, the
 * scene ended, and the world builds' prefill slice. */
void
d3d9_frame_finish(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    uint64_t render_start_us)
{
    if( renderer->in2d )
    {
        struct ToriRS_RenderCommand end_command;
        memset(&end_command, 0, sizeof(end_command));
        end_command.kind = TORIRSRC_END_2D;
        d3d9_end_2d(renderer, &end_command);
    }
    d3d9_end_frame_scene(renderer);
    /* The frame is drawn: the bake scheduler's step (core/trspk_bake.h). Both
     * world paths draw a build from the page buffer, so a stage is prepared
     * once it is baked whole AND on the GPU. */
    trspk_bake_frame(&renderer->bake, render_start_us);
}

/*
 * The finished frame, sampled back onto the canvas grid.
 *
 * The GL twin's shape (ToriPlatformSDL2_Renderer_GL3_ReadPixels), sharing its "read the finished
 * frame before presenting it" rule, with one difference that is the API's and
 * not a choice: no row flip. D3D9 surfaces are already top-down, where GL
 * reports bottom-up. Flipping here "for symmetry" would invert every capture.
 *
 * GetRenderTargetData is the GPU->system-memory copy, and it refuses a
 * multisampled source -- which is why this can use it directly: the present
 * parameters are created with D3DMULTISAMPLE_NONE.
 */
bool
ToriPlatformWin32_Renderer_D3D9_ReadPixels(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int* pixels,
    int width,
    int height)
{
    IDirect3DSurface9* target = NULL;
    IDirect3DSurface9* readback = NULL;
    D3DSURFACE_DESC desc;
    D3DLOCKED_RECT locked;
    HRESULT hr;
    bool ok = false;

    assert(renderer);
    assert(pixels);
    assert(width > 0);
    assert(height > 0);

    if( !d3d9_device_ready(renderer) )
        return false;

    /* A capped render was stretched onto the back buffer; read the render
     * itself, whose whole surface is the frame (lb is 0,0,render). */
    if( renderer->frame_in_offscreen )
    {
        assert(renderer->offscreen);
        target = renderer->offscreen;
        IDirect3DSurface9_AddRef(target);
    }
    else
    {
        hr = IDirect3DDevice9_GetRenderTarget(renderer->device, 0u, &target);
        if( FAILED(hr) || !target )
        {
            d3d9_log_hr("GetRenderTarget(readback)", hr);
            return false;
        }
    }
    hr = IDirect3DSurface9_GetDesc(target, &desc);
    if( FAILED(hr) )
    {
        d3d9_log_hr("GetDesc(readback)", hr);
        IDirect3DSurface9_Release(target);
        return false;
    }

    hr = IDirect3DDevice9_CreateOffscreenPlainSurface(
        renderer->device, desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &readback, NULL);
    if( FAILED(hr) || !readback )
    {
        d3d9_log_hr("CreateOffscreenPlainSurface(readback)", hr);
        IDirect3DSurface9_Release(target);
        return false;
    }

    hr = IDirect3DDevice9_GetRenderTargetData(renderer->device, target, readback);
    if( SUCCEEDED(hr) )
    {
        hr = IDirect3DSurface9_LockRect(readback, &locked, NULL, D3DLOCK_READONLY);
        if( SUCCEEDED(hr) )
        {
            uint8_t const* base = (uint8_t const*)locked.pBits;
            int const box_x = renderer->frame_in_offscreen ? 0 : renderer->lb_x;
            int const box_y = renderer->frame_in_offscreen ? 0 : renderer->lb_y;
            int const box_w = renderer->frame_in_offscreen ? renderer->offscreen_w : renderer->lb_w;
            int const box_h = renderer->frame_in_offscreen ? renderer->offscreen_h : renderer->lb_h;
            float const sx = (float)box_w / (float)width;
            float const sy = (float)box_h / (float)height;

            for( int y = 0; y < height; y++ )
            {
                int src_y = box_y + (int)((float)y * sy);
                uint32_t const* row;

                if( src_y < 0 )
                    src_y = 0;
                if( src_y >= (int)desc.Height )
                    src_y = (int)desc.Height - 1;
                /* Pitch is bytes and is NOT width*4: the driver pads rows. */
                row = (uint32_t const*)(base + (size_t)src_y * (size_t)locked.Pitch);

                for( int x = 0; x < width; x++ )
                {
                    int src_x = box_x + (int)((float)x * sx);

                    if( src_x < 0 )
                        src_x = 0;
                    if( src_x >= (int)desc.Width )
                        src_x = (int)desc.Width - 1;
                    pixels[y * width + x] = (int)row[src_x];
                }
            }
            IDirect3DSurface9_UnlockRect(readback);
            ok = true;
        }
        else
            d3d9_log_hr("LockRect(readback)", hr);
    }
    else
        d3d9_log_hr("GetRenderTargetData", hr);

    IDirect3DSurface9_Release(readback);
    IDirect3DSurface9_Release(target);
    return ok;
}

void
ToriPlatformWin32_Renderer_D3D9_Present(struct ToriPlatformWin32_Renderer_D3D9* renderer)
{
    HRESULT hr;
    RECT destination;
    assert(renderer);
    if( renderer->scene_active || !d3d9_device_ready(renderer) )
        return;
    destination.left = 0;
    destination.top = 0;
    /* During a resize drag the back buffer is the old size, stretched over
     * the new client area (d3d9_device_ready). */
    destination.right = renderer->deferred_w > 0 ? renderer->deferred_w : renderer->client_w;
    destination.bottom = renderer->deferred_h > 0 ? renderer->deferred_h : renderer->client_h;
    /* NULL would stretch the game-sized backbuffer across the container's
     * whole client, underneath its child chrome.  An explicit, equally-sized
     * destination keeps the one renderer inside the game region. */
    hr = IDirect3DDevice9_Present(
        renderer->device, NULL, &destination, NULL, NULL);
    if( hr == D3DERR_DEVICELOST || hr == D3DERR_DEVICENOTRESET )
        renderer->reset_pending = true;
    else if( FAILED(hr) )
        d3d9_log_hr("Present", hr);
}

#if TORIRS_CLIENT_MONITOR
void
ToriPlatformWin32_Renderer_D3D9_MonitorInfo(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    char const** out_gpu,
    char const** out_version,
    uint64_t* out_gpu_bytes,
    bool* out_lost)
{
    uint64_t bytes = 0;

    assert(renderer);
    assert(out_gpu);
    assert(out_version);
    assert(out_gpu_bytes);
    assert(out_lost);
    if( !renderer->monitor_gpu[0] && renderer->d3d )
    {
        D3DADAPTER_IDENTIFIER9 id;
        memset(&id, 0, sizeof(id));
        if( SUCCEEDED(IDirect3D9_GetAdapterIdentifier(renderer->d3d, D3DADAPTER_DEFAULT, 0, &id)) )
        {
            snprintf(renderer->monitor_gpu, sizeof(renderer->monitor_gpu), "%.63s", id.Description);
            snprintf(renderer->monitor_version, sizeof(renderer->monitor_version), "%.40s %u.%u.%u.%u", id.Driver,
                (unsigned)HIWORD(id.DriverVersion.HighPart), (unsigned)LOWORD(id.DriverVersion.HighPart),
                (unsigned)HIWORD(id.DriverVersion.LowPart), (unsigned)LOWORD(id.DriverVersion.LowPart));
        }
    }
    *out_gpu = renderer->monitor_gpu[0] ? renderer->monitor_gpu : NULL;
    *out_version = renderer->monitor_gpu[0] ? renderer->monitor_version : NULL;

    /* d3d9_report_retained_memory's GPU lines, summed: both sides' static
     * pages, the two groups, the index buffer and the two atlases. */
    bytes += (uint64_t)(renderer->static_batches[0].gpu_page_capacity + renderer->static_batches[1].gpu_page_capacity) *
             D3D9_VBO_PAGE * sizeof(struct TRSPK_VertexD3D9);
    for( uint32_t group = 0u; group < TRSPK_VBO_GROUP_COUNT; group++ )
        bytes += (uint64_t)renderer->groups[group].gpu_capacity * sizeof(struct TRSPK_VertexD3D9);
    bytes += (uint64_t)renderer->gpu_ibo_capacity * sizeof(uint16_t);
    for( uint32_t i = 0u; i < renderer->zone_buffer_count; i++ )
        if( renderer->zone_buffers[i].vbo )
            bytes += (uint64_t)renderer->zone_buffers[i].vertices * sizeof(struct TRSPK_VertexD3D9);
    if( renderer->atlas_texture )
        bytes += (uint64_t)renderer->atlas.stride * renderer->atlas.height;
    if( renderer->ui_sprite_atlas_texture )
        bytes += (uint64_t)renderer->ui_sprite_atlas.stride * renderer->ui_sprite_atlas.height;
    *out_gpu_bytes = bytes;
    *out_lost = renderer->reset_pending;
}
#endif /* TORIRS_CLIENT_MONITOR */

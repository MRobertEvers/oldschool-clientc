/*
 * The dual-core lane over the GLES2 renderers: the ES2 core's side of
 * platform_androidarmv7_renderer_dualcore.c. Nothing here waits, spins or
 * owns a thread; every line is the core telling the lane how to drive it.
 */
#include "platform/platform_androidarmv7_renderer_opengles2_dualcore.h"

#include "es2/es2_core.h"
#include "es2/trspk_es2.h"
#include "mem/torirs_mem.h"
#include "platform/platform_androidarmv7_renderer_dualcore.h"

#include <assert.h>

struct ToriPlatformAndroid_Renderer_GLES2_DualCore
{
    struct TRSPK_Renderer_ES2* renderer;
    struct ES2ModelStageSource source;
    struct ToriPlatformAndroid_Renderer_DualCore* lane;
};

/* ---- the core's stage source ----------------------------------------------- */

static void
es2dc_source_begin_3d(void* user, const struct ToriRS_RenderCommand_Begin3D* command)
{
    struct ToriPlatformAndroid_Renderer_GLES2_DualCore* adapter = user;
    assert(adapter);
    ToriPlatformAndroid_Renderer_DualCore_Begin3D(adapter->lane, command);
}

static bool
es2dc_source_take(void* user, const struct ToriRS_RenderCommand_Model* command, struct ES2ModelStage* out)
{
    struct ToriPlatformAndroid_Renderer_GLES2_DualCore* adapter = user;
    struct ToriPlatformAndroid_Renderer_DualCore_ModelStage stage;
    assert(adapter);
    assert(out);
    if( !ToriPlatformAndroid_Renderer_DualCore_Take(adapter->lane, command, &stage) )
        return false;
    out->cull = stage.cull;
    out->pick_hit = stage.pick_hit;
    out->sorted = stage.sorted;
    out->sorted_face_count = stage.sorted_face_count;
    out->face_order = stage.face_order;
    out->projected_depth = stage.projected_depth;
    return true;
}

/* ---- the ops: painter and depth --------------------------------------------- */

static bool
es2dc_painter_frame_begin(void* renderer)
{
    return es2p_render_frame_begin(renderer);
}

static void
es2dc_painter_frame_commands(void* renderer, struct ToriRS_Frame* frame)
{
    es2p_render_frame_commands(renderer, frame);
}

static void
es2dc_painter_frame_end(void* renderer)
{
    es2p_render_frame_end(renderer);
}

static void
es2dc_painter_frame_prefill(void* renderer, uint64_t render_start_us)
{
    es2p_render_frame_prefill(renderer, render_start_us);
}

static void
es2dc_painter_execute(void* renderer, struct ToriRS_RenderCommand const* command)
{
    TRSPK_Renderer_ES2_PainterExecute(renderer, command);
}

static bool
es2dc_zbuffer_frame_begin(void* renderer)
{
    return es2z_render_frame_begin(renderer);
}

static void
es2dc_zbuffer_frame_commands(void* renderer, struct ToriRS_Frame* frame)
{
    es2z_render_frame_commands(renderer, frame);
}

static void
es2dc_zbuffer_frame_end(void* renderer)
{
    es2z_render_frame_end(renderer);
}

static void
es2dc_zbuffer_frame_prefill(void* renderer, uint64_t render_start_us)
{
    es2z_render_frame_prefill(renderer, render_start_us);
}

static void
es2dc_zbuffer_execute(void* renderer, struct ToriRS_RenderCommand const* command)
{
    TRSPK_Renderer_ES2_ZBufferExecute(renderer, command);
}

/* The lane's per-command prefetch: nothing to warm. The per-element table it
 * warmed (the static world's poses) went with the static world's single
 * batch; a zone's record is found through the bake module's tables
 * (trspk_bake_hold, trspk_zone_find). The op is the lane's to call. */
static void
es2dc_prefetch_ahead_ids(void* renderer, int id_plus1, int id_plus2, int id_plus3)
{
    (void)renderer;
    (void)id_plus1;
    (void)id_plus2;
    (void)id_plus3;
}

static void
es2dc_inputs(void* renderer_ptr, struct ToriPlatformAndroid_Renderer_DualCore_Inputs* out)
{
    struct TRSPK_Renderer_ES2* renderer = renderer_ptr;
    assert(renderer);
    assert(out);
    out->scene = renderer->scene;
    out->kernel = renderer->kernel;
    out->pick_enabled = renderer->pick_enabled;
    out->pick_mouse_x = renderer->pick_mouse_x;
    out->pick_mouse_y = renderer->pick_mouse_y;
}

static void
es2dc_install_source(void* renderer_ptr, void* adapter_ptr, bool on)
{
    struct TRSPK_Renderer_ES2* renderer = renderer_ptr;
    struct ToriPlatformAndroid_Renderer_GLES2_DualCore* adapter = adapter_ptr;
    assert(renderer);
    assert(adapter);
    renderer->model_stage_source = on ? &adapter->source : NULL;
}

static void
es2dc_set_poses_prepared(void* renderer_ptr, bool prepared)
{
    struct TRSPK_Renderer_ES2* renderer = renderer_ptr;
    assert(renderer);
    renderer->poses_prepared = prepared;
}

static uint32_t
es2dc_reprojected_models(void* renderer_ptr)
{
    struct TRSPK_Renderer_ES2* renderer = renderer_ptr;
    assert(renderer);
    return renderer->stage_reprojected_models;
}

static const struct ToriPlatformAndroid_Renderer_DualCore_Ops es2dc_painter_ops = {
    .name = "gles2",
    .env_prefix = "TORIRS_GLES2_DUALCORE",
    .zbuffer = false,
    .frame_begin = es2dc_painter_frame_begin,
    .frame_commands = es2dc_painter_frame_commands,
    .frame_end = es2dc_painter_frame_end,
    .frame_prefill = es2dc_painter_frame_prefill,
    .execute = es2dc_painter_execute,
    .prefetch_ahead_ids = es2dc_prefetch_ahead_ids,
    .inputs = es2dc_inputs,
    .install_source = es2dc_install_source,
    .set_poses_prepared = es2dc_set_poses_prepared,
    .reprojected_models = es2dc_reprojected_models,
};

static const struct ToriPlatformAndroid_Renderer_DualCore_Ops es2dc_zbuffer_ops = {
    .name = "gles2",
    .env_prefix = "TORIRS_GLES2_DUALCORE",
    .zbuffer = true,
    .frame_begin = es2dc_zbuffer_frame_begin,
    .frame_commands = es2dc_zbuffer_frame_commands,
    .frame_end = es2dc_zbuffer_frame_end,
    .frame_prefill = es2dc_zbuffer_frame_prefill,
    .execute = es2dc_zbuffer_execute,
    .prefetch_ahead_ids = es2dc_prefetch_ahead_ids,
    .inputs = es2dc_inputs,
    .install_source = es2dc_install_source,
    .set_poses_prepared = es2dc_set_poses_prepared,
    .reprojected_models = es2dc_reprojected_models,
};

/* ---- lifetime ------------------------------------------------------------------ */

struct ToriPlatformAndroid_Renderer_GLES2_DualCore*
ToriPlatformAndroid_Renderer_GLES2_DualCore_New(struct TRSPK_Renderer_ES2* renderer, bool z_buffer)
{
    struct ToriPlatformAndroid_Renderer_GLES2_DualCore* adapter;

    assert(renderer);
    adapter = ToriMem_Calloc(ToriMem_Renderer(), 1u, sizeof(*adapter));
    adapter->renderer = renderer;
    adapter->source.user = adapter;
    adapter->source.take = es2dc_source_take;
    adapter->source.begin_3d = es2dc_source_begin_3d;
    adapter->lane = ToriPlatformAndroid_Renderer_DualCore_New(
        z_buffer ? &es2dc_zbuffer_ops : &es2dc_painter_ops, renderer, adapter);
    return adapter;
}

void
ToriPlatformAndroid_Renderer_GLES2_DualCore_Free(struct ToriPlatformAndroid_Renderer_GLES2_DualCore* adapter)
{
    if( !adapter )
        return;
    ToriPlatformAndroid_Renderer_DualCore_Free(adapter->lane);
    assert(adapter->renderer->model_stage_source != &adapter->source);
    ToriMem_Free(ToriMem_Renderer(), adapter);
}

void
ToriPlatformAndroid_Renderer_GLES2_DualCore_RenderFrame(
    struct ToriPlatformAndroid_Renderer_GLES2_DualCore* adapter,
    struct ToriRS_Frame* frame)
{
    assert(adapter);
    ToriPlatformAndroid_Renderer_DualCore_RenderFrame(adapter->lane, frame);
}

void
ToriPlatformAndroid_Renderer_GLES2_DualCore_SetHold(struct ToriPlatformAndroid_Renderer_GLES2_DualCore* adapter, bool hold)
{
    assert(adapter);
    ToriPlatformAndroid_Renderer_DualCore_SetHold(adapter->lane, hold);
}

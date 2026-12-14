/*
 * The dual-core lane over the GLES3 painter: the ES3 core's side of
 * platform_androidarmv7_renderer_dualcore.c. The GLES2 adapter's twin, line
 * for line (platform_androidarmv7_renderer_opengles2_dualcore.c); nothing
 * here waits, spins or owns a thread.
 */
#include "platform/platform_androidarmv7_renderer_opengles3_dualcore.h"

#include "es3/es3_core.h"
#include "es3/trspk_es3.h"
#include "mem/torirs_mem.h"
#include "platform/platform_androidarmv7_renderer_dualcore.h"

#include <assert.h>

struct ToriPlatformAndroid_Renderer_GLES3_DualCore
{
    struct TRSPK_Renderer_ES3* renderer;
    struct ES3ModelStageSource source;
    struct ToriPlatformAndroid_Renderer_DualCore* lane;
};

/* ---- the core's stage source ----------------------------------------------- */

static void
es3dc_source_begin_3d(void* user, const struct ToriRS_RenderCommand_Begin3D* command)
{
    struct ToriPlatformAndroid_Renderer_GLES3_DualCore* adapter = user;
    assert(adapter);
    ToriPlatformAndroid_Renderer_DualCore_Begin3D(adapter->lane, command);
}

static bool
es3dc_source_take(void* user, const struct ToriRS_RenderCommand_Model* command, struct ES3ModelStage* out)
{
    struct ToriPlatformAndroid_Renderer_GLES3_DualCore* adapter = user;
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

/* ---- the ops: the painter --------------------------------------------------- */

static bool
es3dc_painter_frame_begin(void* renderer)
{
    return es3p_render_frame_begin(renderer);
}

static void
es3dc_painter_frame_commands(void* renderer, struct ToriRS_Frame* frame)
{
    es3p_render_frame_commands(renderer, frame);
}

static void
es3dc_painter_frame_end(void* renderer)
{
    es3p_render_frame_end(renderer);
}

static void
es3dc_painter_frame_prefill(void* renderer, uint64_t render_start_us)
{
    es3p_render_frame_bake(renderer, render_start_us);
}

static void
es3dc_painter_execute(void* renderer, struct ToriRS_RenderCommand const* command)
{
    TRSPK_Renderer_ES3_PainterExecute(renderer, command);
}

/* The lane asks every adapter for its prefetch. The ES3 core keeps no
 * per-element descriptor to warm ahead: a zone's record is found by
 * trspk_zone_find as its draw arrives. */
static void
es3dc_prefetch_ahead_ids(void* renderer, int id_plus1, int id_plus2, int id_plus3)
{
    (void)renderer;
    (void)id_plus1;
    (void)id_plus2;
    (void)id_plus3;
}

static void
es3dc_inputs(void* renderer_ptr, struct ToriPlatformAndroid_Renderer_DualCore_Inputs* out)
{
    struct TRSPK_Renderer_ES3* renderer = renderer_ptr;
    assert(renderer);
    assert(out);
    out->scene = renderer->scene;
    out->kernel = renderer->kernel;
    out->pick_enabled = renderer->pick_enabled;
    out->pick_mouse_x = renderer->pick_mouse_x;
    out->pick_mouse_y = renderer->pick_mouse_y;
}

static void
es3dc_install_source(void* renderer_ptr, void* adapter_ptr, bool on)
{
    struct TRSPK_Renderer_ES3* renderer = renderer_ptr;
    struct ToriPlatformAndroid_Renderer_GLES3_DualCore* adapter = adapter_ptr;
    assert(renderer);
    assert(adapter);
    renderer->model_stage_source = on ? &adapter->source : NULL;
}

static void
es3dc_set_poses_prepared(void* renderer_ptr, bool prepared)
{
    struct TRSPK_Renderer_ES3* renderer = renderer_ptr;
    assert(renderer);
    renderer->poses_prepared = prepared;
}

static uint32_t
es3dc_reprojected_models(void* renderer_ptr)
{
    struct TRSPK_Renderer_ES3* renderer = renderer_ptr;
    assert(renderer);
    return renderer->stage_reprojected_models;
}

static const struct ToriPlatformAndroid_Renderer_DualCore_Ops es3dc_painter_ops = {
    .name = "gles3",
    .env_prefix = "TORIRS_GLES3_DUALCORE",
    .zbuffer = false,
    .frame_begin = es3dc_painter_frame_begin,
    .frame_commands = es3dc_painter_frame_commands,
    .frame_end = es3dc_painter_frame_end,
    .frame_prefill = es3dc_painter_frame_prefill,
    .execute = es3dc_painter_execute,
    .prefetch_ahead_ids = es3dc_prefetch_ahead_ids,
    .inputs = es3dc_inputs,
    .install_source = es3dc_install_source,
    .set_poses_prepared = es3dc_set_poses_prepared,
    .reprojected_models = es3dc_reprojected_models,
};

/* ---- lifetime ------------------------------------------------------------------ */

struct ToriPlatformAndroid_Renderer_GLES3_DualCore*
ToriPlatformAndroid_Renderer_GLES3_DualCore_New(struct TRSPK_Renderer_ES3* renderer)
{
    struct ToriPlatformAndroid_Renderer_GLES3_DualCore* adapter;

    assert(renderer);
    adapter = ToriMem_Calloc(ToriMem_Renderer(), 1u, sizeof(*adapter));
    adapter->renderer = renderer;
    adapter->source.user = adapter;
    adapter->source.take = es3dc_source_take;
    adapter->source.begin_3d = es3dc_source_begin_3d;
    /* The painter's: the depth renderer has no adapter (see the header). */
    assert(!renderer->zbuffer);
    adapter->lane = ToriPlatformAndroid_Renderer_DualCore_New(&es3dc_painter_ops, renderer, adapter);
    return adapter;
}

void
ToriPlatformAndroid_Renderer_GLES3_DualCore_Free(struct ToriPlatformAndroid_Renderer_GLES3_DualCore* adapter)
{
    if( !adapter )
        return;
    ToriPlatformAndroid_Renderer_DualCore_Free(adapter->lane);
    assert(adapter->renderer->model_stage_source != &adapter->source);
    ToriMem_Free(ToriMem_Renderer(), adapter);
}

void
ToriPlatformAndroid_Renderer_GLES3_DualCore_RenderFrame(
    struct ToriPlatformAndroid_Renderer_GLES3_DualCore* adapter,
    struct ToriRS_Frame* frame)
{
    assert(adapter);
    ToriPlatformAndroid_Renderer_DualCore_RenderFrame(adapter->lane, frame);
}

void
ToriPlatformAndroid_Renderer_GLES3_DualCore_SetHold(struct ToriPlatformAndroid_Renderer_GLES3_DualCore* adapter, bool hold)
{
    assert(adapter);
    ToriPlatformAndroid_Renderer_DualCore_SetHold(adapter->lane, hold);
}

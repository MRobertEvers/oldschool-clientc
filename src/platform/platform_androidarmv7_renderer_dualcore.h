#ifndef SRC_PLATFORM_PLATFORM_ANDROIDARMV7_RENDERER_DUALCORE_H
#define SRC_PLATFORM_PLATFORM_ANDROIDARMV7_RENDERER_DUALCORE_H

/*
 * The dual-core lane: a GPU painter renderer plus a second core.
 *
 * ONE lane, two users: the GLES2 renderers (`--gles2-dualcore`,
 * `--gles2-dualcore-zbuffer`, platform_androidarmv7_renderer_opengles2_dualcore.c)
 * and the GLES3 painter (`--gles3-dualcore`,
 * platform_androidarmv7_renderer_opengles3_dualcore.c). Everything here is
 * renderer-independent -- the worker thread, the scratch view, the command
 * feed and the results arena (platform_androidarmv7_renderer_opengles2_dualcore_stage.c,
 * GL-free and named for the renderer it was first written for), the claims,
 * the hand-off, the debug line -- so a fix to it is a fix to both. What is a
 * renderer's own is behind struct ToriPlatformAndroid_Renderer_DualCore_Ops:
 * the frame's begin/end/prefill, its command dispatch, its prefetch, and
 * the stage-source hook on its core (ES2ModelStageSource / ES3ModelStageSource,
 * which are the same contract written twice). The adapters are a page each.
 *
 * The device this targets (a 2013 Snapdragon: two Krait cores, an Adreno
 * that sits ~2% busy) spends its whole frame on one thread, and about a third
 * of that frame -- pose, cull, projection, pick test, face sort, per model --
 * is a pure function of the command list and the scene that never touches GL.
 * This lane runs that third on the other core, ahead of the draw, and leaves
 * the draw everything else: the frame bus, the gather into the vertex stream,
 * the actor bakes, the interface, and GL.
 *
 * It owns no GL state: it wraps a renderer main.c created and drives exactly
 * as main.c drives that renderer, and adds the worker thread, the scene's
 * scratch view (ToriDraw_SceneScratchViewNew), the results arena and the
 * hand-over. The renderer's only knowledge of it is its model stage source,
 * a hook it consults when installed and computes past when not; with the
 * hook out, the renderer is byte for byte its single-thread lane.
 *
 * Frame shape (ToriPlatformAndroid_Renderer_DualCore_RenderFrame):
 *
 *   draw thread                              worker thread
 *   ------------------------------------     ---------------------------------
 *   ops->frame_begin
 *   ToriRS_FrameBegin(frame)
 *   sync the scratch view
 *   ops->install_source(on)
 *   the lane's dispatch loop:
 *     scene events (loads, unloads)
 *     BEGIN_3D -> _Begin3D                   wake
 *       feed <- BEGIN_3D ------------------> begin the pass on the view
 *     translate the whole pass into the feed
 *       feed <- DRAW_MODEL j ... ----------> stage j: pose/cull/project/
 *       feed <- END_3D                       pick/sort; publish result i
 *     dispatch from the feed:                ...
 *     DRAW_MODEL -> _Take(i)                 END_3D: end the pass
 *       waits until ready > i <-----------
 *       gathers, bakes, emits
 *     ...
 *     END_3D, interface, ...
 *   close the feed -----------------------> finished
 *   join the worker <---------------------
 *   ops->install_source(off)
 *   ToriRS_FrameEnd(frame)
 *   ops->frame_end, ops->frame_prefill
 *
 * The ordering that must hold is docs/platform_quirks.md ANDROID-GLES2-002
 * (and ANDROID-GLES3-DUALCORE-001, which says the ES3 painter is held to the
 * same one):
 *
 * The draw runs the frame bus ONCE, for both threads: at each BEGIN_3D it
 * translates the pass's commands into the arena's feed, publishing each as
 * it lands, and then dispatches them from there, so the worker stages from
 * translated commands and never walks the painter list itself.
 *
 * Why the worker starts at BEGIN_3D and not at frame begin: the frame's
 * scene events -- model loads that bake, animation loads that pose every
 * frame of a sequence into the model -- run on the draw thread before its
 * first world command, and they write the models the worker would be
 * reading. BEGIN_3D is the first instant after the last of them. It is
 * also why the lookahead runs only INSIDE a pass.
 *
 * Why the worker finishes before ToriRS_FrameEnd: that is where the scene
 * frees the poses it was asked to drop this frame, and the worker may still
 * be reading one of them if the draw stopped consuming early.
 *
 * What the worker writes that the draw reads: the stage results and orders,
 * published (release) before the draw reads them (acquire). The poses are
 * prepared by the frame bus on the draw thread before a command is
 * published (ToriRS_Frame::prepare_gpu_poses), so the worker only reads
 * them. What the draw writes that the worker reads: nothing, from BEGIN_3D
 * on. A model in two commands of one frame is the one shape this does not
 * cover; the walk emits each element once.
 *
 * Environment (read once at creation; <P> is the adapter's prefix,
 * TORIRS_GLES2_DUALCORE or TORIRS_GLES3_DUALCORE):
 *   <P>=0           run single-threaded through this lane -- the A/B control
 *                   arm on one binary
 *   <P>_WARMUP=N    world frames drawn single-threaded first (default 1)
 *   <P>_PIN=1       pin the worker to the second CPU (2, 3: see the code)
 *   <P>_LEAD=N      the hand-off distance (GLES2_DUALCORE_STAGE_LEAD_DEFAULT)
 *   <P>_LOOKAHEAD=N commands translated ahead inside a pass; 0 = the whole pass
 *   <P>_HOLD=0      do not run inline while main says the frame is held
 *                   (ToriPlatformAndroid_Renderer_DualCore_SetHold)
 *   <P>_DEBUG=1     a stats line every 300 frames on stderr
 *   <P>_ENABLED_AB=1 (with _DEBUG) dual and inline on alternate 300-frame
 *                   periods of one launch; the line names the arm it measured
 */

#include "render/torirs_render.h"

#include <stdbool.h>
#include <stdint.h>

struct ToriDraw_Kernel;
struct ToriDraw_Scene;
struct ToriRS_Frame;
struct ToriRS_RenderCommand;
struct ToriRS_RenderCommand_Begin3D;
struct ToriRS_RenderCommand_Model;
struct ToriPlatformAndroid_Renderer_DualCore;

/*
 * One model's stage as the lane hands it to an adapter: the fields of
 * ES2ModelStage and ES3ModelStage, which are the same struct written twice
 * (3rd/trspk/es2/es2_core.h, 3rd/trspk/es3/es3_core.h). The adapter copies
 * it into its core's own.
 */
struct ToriPlatformAndroid_Renderer_DualCore_ModelStage
{
    int cull;
    bool pick_hit;
    bool sorted;
    int sorted_face_count;
    /** Valid until the frame is joined. */
    const int* face_order;
    int projected_depth;
};

/* What the lane reads off the renderer at the start of each frame. */
struct ToriPlatformAndroid_Renderer_DualCore_Inputs
{
    struct ToriDraw_Scene* scene;
    const struct ToriDraw_Kernel* kernel;
    bool pick_enabled;
    int pick_mouse_x;
    int pick_mouse_y;
};

/*
 * A renderer's side of the lane. Every member is required; `renderer` is
 * the adapter's core handle, passed back as is.
 */
struct ToriPlatformAndroid_Renderer_DualCore_Ops
{
    /* "gles2" / "gles3": log lines ("<name>-dualcore:"), the worker thread's
     * name ("<name>-stage"). */
    char const* name;
    /* TORIRS_GLES2_DUALCORE / TORIRS_GLES3_DUALCORE: the environment prefix. */
    char const* env_prefix;
    /* The depth-buffered world pass: the stage sorts only a model with
     * blended faces. The painter sorts every model. */
    bool zbuffer;

    /* The renderer's RenderFrame in its steps (es2p_render_frame_begin, ...). */
    bool (*frame_begin)(void* renderer);
    void (*frame_commands)(void* renderer, struct ToriRS_Frame* frame);
    void (*frame_end)(void* renderer);
    void (*frame_prefill)(void* renderer, uint64_t render_start_us);
    /* One command through the renderer's dispatch (PainterExecute). */
    void (*execute)(void* renderer, struct ToriRS_RenderCommand const* command);
    /* The renderer's prefetch pipeline, fed the element ids ahead. */
    void (*prefetch_ahead_ids)(void* renderer, int id_plus1, int id_plus2, int id_plus3);
    void (*inputs)(void* renderer, struct ToriPlatformAndroid_Renderer_DualCore_Inputs* out);
    /* Install the adapter's stage source on the core (`on`), or remove it. */
    void (*install_source)(void* renderer, void* adapter, bool on);
    /* renderer->poses_prepared: the frame bus prepared every pose. */
    void (*set_poses_prepared)(void* renderer, bool prepared);
    /* renderer->stage_reprojected_models, for the debug line. */
    uint32_t (*reprojected_models)(void* renderer);
};

/**
 * Wrap an initialised renderer. The renderer stays the caller's: it must
 * outlive this. `adapter` is what install_source is given back. Starts the
 * worker thread (unless <P>=0).
 */
struct ToriPlatformAndroid_Renderer_DualCore*
ToriPlatformAndroid_Renderer_DualCore_New(
    const struct ToriPlatformAndroid_Renderer_DualCore_Ops* ops,
    void* renderer,
    void* adapter);

/** Stops and joins the worker; does not free the wrapped renderer. */
void
ToriPlatformAndroid_Renderer_DualCore_Free(struct ToriPlatformAndroid_Renderer_DualCore* lane);

/** The renderer's RenderFrame, with the world's model stage on the other core. */
void
ToriPlatformAndroid_Renderer_DualCore_RenderFrame(
    struct ToriPlatformAndroid_Renderer_DualCore* lane,
    struct ToriRS_Frame* frame);

/**
 * Draw the next frames on the draw thread alone while `hold` is true; the
 * worker sleeps. main sets it every frame from the world rebuild job: on a
 * two-core device the job's worker thread and this lane's worker want the
 * same second core (logs/taskq/gles3_dualcore/NOTES.md). <P>_HOLD=0 ignores it.
 */
void
ToriPlatformAndroid_Renderer_DualCore_SetHold(struct ToriPlatformAndroid_Renderer_DualCore* lane, bool hold);

/* ---- the adapter's stage source (draw thread, inside RenderFrame) ---------- */

/** The core's begin_3d hook: forward it here. */
void
ToriPlatformAndroid_Renderer_DualCore_Begin3D(
    struct ToriPlatformAndroid_Renderer_DualCore* lane,
    const struct ToriRS_RenderCommand_Begin3D* command);

/** The core's take hook: forward it here. False = the draw stages this model
 *  itself (claimed, handed over, or the arena's tail). */
bool
ToriPlatformAndroid_Renderer_DualCore_Take(
    struct ToriPlatformAndroid_Renderer_DualCore* lane,
    const struct ToriRS_RenderCommand_Model* command,
    struct ToriPlatformAndroid_Renderer_DualCore_ModelStage* out);

#endif

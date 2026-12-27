#ifndef TRSPK_BAKE_H
#define TRSPK_BAKE_H

/*
 * THE BAKE SCHEDULER: when the static world's zones are baked and uploaded,
 * when a draw of one of their records may be drawn, and the GPU buffers the
 * retained renderers keep -- the POLICY every retained renderer (WebGL2,
 * GLES3, WebGL1, GLES2, GL3, D3D9) shares. No GL, GLES, WebGL or D3D call is
 * made here; a renderer supplies the mechanism through TRSPK_BakeBackend.
 *
 * WHAT THERE IS
 *
 *   THE ZONES (trspk_zone.h): view 0's static world, a set of immutable
 *   8 x 8-tile zones, each baked once into a buffer of its own, drawn when
 *   it is in the presented window. The scene sends them (ZONE_BEGIN .. adds
 *   .. ZONE_END, ZONE_DROP, WORLD_PRESENT: render/torirs_render.h); this
 *   module bakes and uploads them after the frame, holds a draw of one not up
 *   yet, tells the world job a pending window is prepared, and draws no world
 *   while the presented window is not whole (the replace path).
 *
 *   THE RETAINED GROUP's page buffers (the pool, below): animated-loc poses
 *   and changed locs, drawn per element, in TRSPK_PAGE_VERTICES buffers a
 *   page of the lane's CPU copy.
 *
 *   Dynamic models (entities) are the lane's own per-frame streams; nothing
 *   here.
 *
 * THE RULES
 *
 *   Nothing is baked inside a draw. A draw of a record whose zone is not
 *   uploaded draws nothing (trspk_bake_hold says so), and the zone is asked
 *   of the after-frame bake first.
 *
 *   A held record is still PICKED. Every lane runs the pick test on the CPU
 *   model (cull, project, hit test) before it places the model, and the hold
 *   is in the placement: a held model is under the cursor and in the menu, it
 *   is only missing from the picture for those frames. Frame locked, which
 *   frames those are is a count of vertices, not the machine's speed, so the
 *   picture is the same every run too.
 *
 *   The bake runs in the host's frame, once the picture is out, and every
 *   part of it is asked of the frame's ledger first (src/ledger/ledger.h): a
 *   record baked (LEDGER_BAKE, its vertices), a buffer made (LEDGER_BUFFER)
 *   and a piece of a zone sent (LEDGER_UPLOAD, its KB and its GPU bytes). It is
 *   not this module's to know how long a frame is. A stage waiting for its
 *   swap has no deadline, so a slow device takes more frames, not longer
 *   ones.
 *
 *   NO WRITE INTO A BUFFER A FRAME MAY BE DRAWING FROM. A zone's buffer is
 *   written once, before it is first drawn, and never again; a dropped
 *   zone's buffer is written again (reused) only once the last frame that
 *   drew from it is TRSPK_BAKE_FRAMES_IN_FLIGHT frame steps old. A
 *   retained-group page a frame in flight may read is never written: its
 *   write goes to a spare page buffer instead (trspk_bake_page_write). What
 *   still writes a drawn buffer is counted (trspk_bake_note_pose_write).
 *
 *   THE REPLACE PATH. A window presented before every zone of it is up (a
 *   build in place: the first build, a blocking rebuild, a renderer switch,
 *   an editor load; a stage presented unprepared; a GPU loss) draws no world
 *   at all until it is whole -- the scene says so (ToriDraw_SceneWorldPending)
 *   and the app shows "Loading - please wait." -- and is drawn whole on the
 *   frame after. A stage presented prepared is drawn at once.
 *
 *   THE STAGE. A background rebuild sends the next window's zones beside the
 *   drawn one, a few a frame (ToriDraw_SceneStageStep); a zone the renderer
 *   already holds under its key is KEPT, not sent, and costs nothing. With
 *   caps.stage_prebake (every lane, low memory too) the sent zones are baked
 *   and uploaded as they come, while the zones' buffers stay within
 *   caps.gpu_world_cap_bytes: the buffers the zones hold (the drawn window's
 *   and the stage's so far, not the free list's) and the next zone's size
 *   class (trspk_bake_zone_prebake_fits). Once the scene has sent them all
 *   and every one is up, the module says "prepared" (whole)
 *   (ToriDraw_SceneStageMarkPrepared), which the job's swap waits for; if the
 *   prebake stopped at the cap with zones left, it says "prepared" unbaked at
 *   once, and those are baked after the present on the replace path (the
 *   drawn window's zones the new one does not keep go at the present and
 *   give their room). Without stage_prebake nothing of the stage is baked
 *   before its present: "prepared" is said as soon as every zone has arrived.
 *   Whether a stage is held at all is the job's, asked on measured memory
 *   before anything of it is sent (WorldRebuildJob_StageDecide: the element
 *   id space, the heap's budget, a device's rule); the GPU cap is this
 *   module's, zone by zone.
 *
 * HOW A RENDERER USES IT
 *
 *   init        trspk_bake_init(&bake, &prep, &backend, caps)
 *   events      the zone commands (trspk_zone.h); a GPU loss,
 *               trspk_bake_gpu_reset
 *   draw        if( trspk_bake_hold(&bake, element, track, pose) ) draw nothing
 *   frame end   trspk_bake_drawn(&bake, render_start_us) when the frame is
 *               drawn: this is the renderer the host's step is for
 *   host        trspk_bake_host_step(ledger, can_upload) once a frame, after
 *               the draw, drawn or not: bake, upload, prepared, the replace
 *               path's end, the stage's GPU figures, the pool's step
 */

#include "trspk_zone.h"

#include "ledger/ledger.h"
#include "ledger/ledger_kinds.h"

#include <stdbool.h>
#include <stdint.h>

struct ToriDraw_Scene;

/* What changes the plan; the renderer's to say, at init. */
struct TRSPK_BakeCaps
{
    /* A pending window's zones are baked and uploaded before its present,
     * within gpu_world_cap_bytes (false: baked after it). */
    bool stage_prebake;
    /* Bytes a vertex of a zone takes on the GPU: the zones' bytes, what a
     * stage's record costs (ToriDraw_SceneSetStageRecordBytes), the profile's
     * MB. */
    uint32_t vertex_bytes;
    /* Bytes a vertex of the retained group's page buffers takes, when it is
     * not the zones' (Post-TFA OSRS: its projector vertex); 0 means
     * vertex_bytes. */
    uint32_t page_vertex_bytes;
    /* The zone vertex's attribute formats and the buffer's usage hint, for
     * the bake profile (a static string, e.g. "f32x3 un8x4 ... STATIC"). */
    char const* layout;
    /* The zones' GPU buffer bytes a stage's prebake may take the table to
     * (trspk_bake_gpu_cap_bytes; the job reports it, ToriDraw_SceneStageGpu).
     * 0: no GPU cap (GL3 and D3D9, which never held the world only on the
     * GPU). */
    uint64_t gpu_world_cap_bytes;
    /* The zone scratch's vertex: the lane's world vertex. */
    enum TRSPK_VertexFormat zone_format;
    /* A zone is sent in pieces of this many bytes, each asked for; 0: whole, in
     * one zone_upload. Pieces are for a lane whose upload is a copy into
     * another process's queue (WebGL). Under a driver on this thread the
     * second write into a buffer waits for the first to have reached the GPU:
     * Apple's GL, 540 ms of glBufferSubData a GB in pieces against 170 whole,
     * single calls of 50 to 500 ms on a busy machine. */
    uint32_t piece_bytes;
    /* The player's low memory mode (TORIRS_LOW_MEMORY): the zones' free list
     * keeps less (TRSPK_ZONE_FREE_KEEP_VERTICES_LOW). */
    bool low_memory;
};

/* The world vertex pages a scene may take (the largest seen, Falador's 67,
 * plus a fifth: logs/taskq/bake_design/NOTES.md 6.4), and the GPU cap that
 * gives: two of the largest scenes (normal: any rebuild's drawn and next
 * window prebake whole), or in low memory mode (the player's choice,
 * TORIRS_LOW_MEMORY) the largest scene and sixteen pages -- what one build
 * held before zones and a little more: a dense rebuild prebakes what fits
 * and bakes the rest after its present. */
#define TRSPK_BAKE_SCENE_PAGE_CAP 80u

uint64_t
trspk_bake_gpu_cap_bytes(
    uint32_t vertex_bytes,
    bool low_memory);

/*
 * THE POOL: the retained group's page buffers, one TRSPK_PAGE_VERTICES
 * buffer per page of its CPU copy (backend.buffer_create with zone = false).
 * A page whose buffer a frame in flight may read is never written: its write
 * goes to a spare page buffer (the back end copies the page's old contents
 * across on the GPU, then writes the new span), which becomes the page's
 * buffer, and the old one is held until the last frame that may have drawn
 * from it is TRSPK_BAKE_FRAMES_IN_FLIGHT frame steps old. After
 * TRSPK_BAKE_POOL_QUIET_FRAMES frame steps with no page made or renamed the
 * spare pages go, one a step. Frame steps and counts only: a frame-locked
 * run reads no clock here.
 */
/* Pages of the retained static group: the pose cache's cap is 32 pages on a
 * desktop (TRSPK_POSE_CACHE_VERTICES), 8 on a low-memory device. */
#define TRSPK_BAKE_POSE_PAGE_MAX 96u
/* Spare page buffers the pool keeps at most. */
#define TRSPK_BAKE_SPARE_MAX 96u
/* 600 frame steps: 5 s at 120 Hz, 10 s at 60 Hz -- the page pool's quiet
 * period (the zones' free list keeps its cap through it: trspk_zone.h THE
 * BUFFERS). */
#define TRSPK_BAKE_POOL_QUIET_FRAMES 600u

/* A spare buffer and the frame step from which it may be written. */
struct TRSPK_BakeSpare
{
    uint32_t buffer;
    uint32_t ready_frame;
};

struct TRSPK_BakePool
{
    /* The static group's page buffers; the frame step each was last drawn,
     * and the one before that (a page is marked drawn as the frame places
     * it, before the frame's upload: what may still be READING it then is
     * the earlier draw). */
    uint32_t pages[TRSPK_BAKE_POSE_PAGE_MAX];
    uint32_t page_drawn_frame[TRSPK_BAKE_POSE_PAGE_MAX];
    uint32_t page_prev_drawn_frame[TRSPK_BAKE_POSE_PAGE_MAX];
    uint32_t page_count;
    struct TRSPK_BakeSpare spare_pages[TRSPK_BAKE_SPARE_MAX];
    uint32_t spare_page_count;
    /* The frame step a page buffer was last made or renamed: spare pages go
     * after the quiet period from it. */
    uint32_t page_active_frame;
    /* Counts, for the profile and the tests. */
    uint32_t pages_made;
    uint32_t pages_deleted;
    /* Page writes that went to a fresh buffer because the page was in flight. */
    uint64_t page_renames;
};

/* The mechanism, a renderer's. `ctx` is passed back to each. */
struct TRSPK_BakeBackend
{
    void* ctx;
    /* Its clock, microseconds. */
    uint64_t (*now_us)(void* ctx);
    /* The renderer's scene: the module asks it whether a stage's zones were
     * all sent (ToriDraw_SceneStageSent), and tells it a stage is prepared,
     * the world pending, the stage's GPU figures. */
    struct ToriDraw_Scene* const* scene;
    /* Optional: the stage was just reported prepared (once per stage, and
     * again after a GPU reset), for the renderer's telemetry. */
    void (*stage_prepared)(void* ctx, int stage_id);
    /* Optional, profiling only: fences the GPU has not passed (NULL: 0). */
    uint32_t (*gpu_lag)(void* ctx);
    /* Optional, profiling only: the GPU and driver as the platform names it
     * (WebGL's unmasked renderer: "ANGLE (Intel, ... Direct3D11 ...)"). */
    char const* (*device)(void* ctx);
    /* Optional, profiling only: a capture's summary, a JSON object, for the
     * black box or the log (NULL: nowhere). */
    void (*report)(void* ctx, char const* kind, char const* json);
    /* Optional, profiling only: is the profile on (the host's telemetry
     * source), asked once a frame and handed the hooks and clock reads the
     * profile made since it was last asked (NULL: always on). */
    bool (*prof_on)(void* ctx, uint32_t hooks, uint32_t clock_reads);
    /* Make a GPU buffer of `vertices` -- a zone's (`zone`, at
     * caps.vertex_bytes) or a retained-group page (at caps.page_vertex_bytes
     * or vertex_bytes) -- contents undefined; 0 when the GPU refused (the
     * back end reports that itself). Making one is never a GPU reset. Delete
     * one. */
    uint32_t (*buffer_create)(void* ctx, uint32_t vertices, bool zone);
    void (*buffer_delete)(void* ctx, uint32_t buffer);
    /* THE ZONES (trspk_zone.h says what each must do): bake one record of a
     * zone into the scratch, send a piece of the scratch (caps.piece_bytes) into
     * a zone's buffer, and --
     * optional -- hear that a zone's records go and that a window was
     * presented or became whole. */
    void (*zone_bake)(
        void* ctx,
        uint32_t zone,
        int record,
        struct TRSPK_VBO* vbo,
        struct TRSPK_Triangles* triangles,
        uint32_t vertex_base);
    bool (*zone_upload)(
        void* ctx,
        uint32_t buffer,
        const struct TRSPK_VBO* vbo,
        uint32_t first,
        uint32_t end);
    void (*zone_dropped)(void* ctx, uint32_t zone);
    void (*zone_window)(void* ctx, char const* what, const struct TRSPK_ZoneWindowStats* stats);
};

/* Frame steps a buffer drawn from may still be read by the GPU after its
 * last draw (the per-frame stream sets keep as many). */
#define TRSPK_BAKE_FRAMES_IN_FLIGHT 3u

/* Frame locked: vertices baked a frame, and while the presented window has
 * holes a page more. Three 65,536-vertex pages are ~5 ms of bake on a
 * desktop; a 25,000-record stage (~2.5M vertices) is then prepared in ~13
 * frames, inside the job's 30-frame deadline -- at one page it was promoted
 * every time. */
#define TRSPK_BAKE_LOCKED_VERTICES (3u * 65536u)
#define TRSPK_BAKE_LOCKED_INPLACE_VERTICES (4u * 65536u)
/* Frame locked, the most a frame's last zone may run over the count before
 * the rest of it waits for the next frame (THE CHUNKED BAKE, trspk_zone.h): a
 * page of vertices. A zone that ends within it is baked as it was when a zone
 * was never split. */
#define TRSPK_BAKE_LOCKED_OVERRUN_VERTICES 65536u
/* The browser lanes' TRSPK_BakeCaps::piece_bytes: about 0.1 ms each on a
 * desktop, and the largest zone (4.5 MB) no longer one call of 2 ms. */
#define TRSPK_BAKE_PIECE_BYTES (256u * 1024u)

struct TRSPK_Bake
{
    struct TRSPK_BakeBackend backend;
    struct TRSPK_BakeCaps caps;
    /* The replace path: the presented window is not drawn until it is whole. */
    bool replacing;
    /* Frame steps so far. */
    uint32_t frame_serial;
    /* Writes into a retained-group page the GPU may be drawing from. */
    uint64_t pose_writes;
    uint64_t pose_write_bytes;
    /* After-frame steps since the stage's zones were all sent. */
    uint32_t stage_sent_frames;
    /* The scene was told the open stage is prepared. */
    bool stage_prepared_said;
    struct TRSPK_BakePool pool;
    struct TRSPK_ZoneTable* zones;
};

void
trspk_bake_init(
    struct TRSPK_Bake* bake,
    const struct TRSPK_BakeBackend* backend,
    struct TRSPK_BakeCaps caps);

void
trspk_bake_free(struct TRSPK_Bake* bake);

/*
 * The GPU no longer holds what was uploaded: a context that came back
 * (WebGL, EGL), a D3D9 device Reset. The pool's and the zones' buffers are
 * forgotten (not deleted: they went with the context), every zone is queued
 * to be baked again from its records (a zone keeps no CPU copy), a presented
 * window that is not whole now takes the replace path, and a stage the scene
 * was told is prepared is not any more until it is up again. The back end
 * marks its own copies (the retained group's) dirty.
 */
void
trspk_bake_gpu_reset(struct TRSPK_Bake* bake);

/* A back end's write into a retained-group page the GPU may be drawing from:
 * counted. */
void
trspk_bake_note_pose_write(
    struct TRSPK_Bake* bake,
    uint64_t bytes);

/* The presented window is on the replace path: draw no world. */
bool
trspk_bake_world_pending(struct TRSPK_Bake const* bake);

/* The replace path's switch (trspk_zone.c): `pending` true draws no world
 * and tells the scene so (ToriDraw_SceneSetWorldPending). */
void
trspk_bake_set_world_pending(
    struct TRSPK_Bake* bake,
    bool pending);

/*
 * THE POOL, for the back end's upload and draw.
 *
 *   page_write    the buffer to write page `page` of the static group into,
 *                 made or taken if the page has none (*out_fresh: then the
 *                 back end sends the page's whole used range). When its buffer
 *                 may still be read by a frame in flight, a spare replaces
 *                 it: *out_previous is the old one, whose contents the back
 *                 end copies across on the GPU before it writes the new span
 *                 (0: nothing to copy). Returns 0: the GPU refused.
 *   page_buffer   page `page`'s buffer for a draw (0 none); page_drawn marks
 *                 it read by this frame.
 *   pages_trim    the static group holds `count` pages now: the rest go back.
 *   pool_release  every buffer deleted, the zones' too (the renderer's GL
 *                 objects go); pool_forget, every one forgotten (the context
 *                 lost them).
 *   pool_bytes    the GPU bytes the pool's and the zones' buffers take.
 */
uint32_t
trspk_bake_page_write(
    struct TRSPK_Bake* bake,
    uint32_t page,
    uint32_t* out_previous,
    bool* out_fresh);

static inline uint32_t
trspk_bake_page_buffer(
    struct TRSPK_Bake const* bake,
    uint32_t page)
{
    return page < bake->pool.page_count ? bake->pool.pages[page] : 0u;
}

static inline void
trspk_bake_page_drawn(
    struct TRSPK_Bake* bake,
    uint32_t page)
{
    uint32_t const step = bake->frame_serial + 1u; /* this frame's */
    if( page >= bake->pool.page_count || bake->pool.page_drawn_frame[page] == step )
        return;
    bake->pool.page_prev_drawn_frame[page] = bake->pool.page_drawn_frame[page];
    bake->pool.page_drawn_frame[page] = step;
}

void
trspk_bake_pages_trim(
    struct TRSPK_Bake* bake,
    uint32_t count);

void
trspk_bake_pool_release(struct TRSPK_Bake* bake);

void
trspk_bake_pool_forget(struct TRSPK_Bake* bake);

uint64_t
trspk_bake_pool_bytes(struct TRSPK_Bake const* bake);

/* A draw of (element, track, pose): true when it resolves to a record of a
 * presented zone that is not uploaded yet, or the window is on the replace
 * path -- draw nothing (and NOT the model into another buffer in its
 * place); the zone is asked of the after-frame bake first. */
bool
trspk_bake_hold(
    struct TRSPK_Bake* bake,
    int element_id,
    int anim_index,
    int pose_id);

/* The frame is drawn: `bake` is the scheduler the host's step is for.
 * `render_start_us`: the backend clock at the render's start, for the
 * profile. */
void
trspk_bake_drawn(
    struct TRSPK_Bake* bake,
    uint64_t render_start_us);

/* A frame's step of `bake`, as `ledger` allows. */
void
trspk_bake_step(
    struct TRSPK_Bake* bake,
    struct Ledger* ledger);

/*
 * The host's step, once a frame after the draw, drawn or not (render skipped,
 * held, hidden): trspk_bake_step for the renderer that drew last.
 * `can_upload`: there is a surface.
 *
 * A counted ledger (a frame-locked run: the frames are not the wall clock's)
 * reads no clock: the bake takes TRSPK_BAKE_LOCKED_VERTICES a frame
 * (TRSPK_BAKE_LOCKED_INPLACE_VERTICES while the presented window has holes), a
 * record at a time, the last zone running over by at most
 * TRSPK_BAKE_LOCKED_OVERRUN_VERTICES; a zone whose last record is baked is
 * sent whole that frame; and two runs hold back, draw and pick the same
 * records on the same frames.
 */
void
trspk_bake_host_step(
    struct Ledger* ledger,
    bool can_upload);

/* Has it a zone to bake or send? */
bool
trspk_bake_host_waits(void);

/*
 * The heap margin a background stage leaves of a fixed heap budget (the web
 * page's reservation) beside the tracked heap and the second scene's
 * estimate: what the memory tree does not track (WorldRebuildJob_StageDecide,
 * app_world_job.c; twice this in low memory mode).
 */
#define TRSPK_BAKE_STAGE_HEAP_MARGIN_BYTES (64ull << 20)

/*
 * THE DEVICE'S CAP (a phone: logs/taskq/rebuild_bake_review3, finding 1). A
 * stage holds a second scene's world beside the drawn one -- its elements
 * and models in the heap, its vertices on the GPU, all of it the same RAM on
 * a phone -- and a device that cannot spare it kills the process inside the
 * peak. So two scenes' world bytes may take at most
 * TRSPK_BAKE_DEVICE_WORLD_SHARE-th of the memory the device reports; past
 * that the job builds in place behind the loading box. A device that reports
 * nothing (0) is taken for the smallest the client supports, a 2 GB tablet.
 *
 * At 52 bytes a vertex, one scene over every standable square of the rev 242
 * cache is 41 MiB at the median, 167 at p95, 257 at p99, 477 at most. An
 * eighth: a 2 GB device stages two median scenes (256 MiB cap) and builds a
 * p95 region in place; 3-4 GB stage to p95; 6 GB to p99; 8 GB and up stage
 * every region.
 */
#define TRSPK_BAKE_DEVICE_DEFAULT_BYTES (2ull << 30)
#define TRSPK_BAKE_DEVICE_WORLD_SHARE 8u

uint64_t
trspk_bake_device_world_cap_bytes(uint64_t device_bytes);

#endif

#ifndef TRSPK_BAKE_H
#define TRSPK_BAKE_H

/*
 * THE BAKE SCHEDULER (2026-12-01): when a world build's records are baked,
 * when what was baked goes to the GPU, and when a pose of it may be drawn --
 * the POLICY every retained renderer shares. No GL, GLES, WebGL or D3D call
 * is made here; a renderer supplies the mechanism through TRSPK_BakeBackend.
 *
 * Why it is one module. Each renderer used to carry its own copy of this
 * (es3_/es2_/gl3_/d3d9_world_prefill, *_world_bake_on_draw, the stage's
 * reserve/upload/prepared, the retired build's release), and the copies were
 * where a Windows/Intel Arc browser session spent 6-16 s at 13-15 fps after
 * each region change (2026-12-01): records not baked yet were baked inside the
 * draw with no budget; the after-frame bake got 6 ms minus the frame's work,
 * floor 0.5 ms; and every frame's baked span went up by glBufferSubData into
 * the 254 MB buffer being drawn from, which ANGLE's D3D11 backend answers with
 * a copy of the WHOLE buffer at the next draw.
 *
 * THE RULES
 *
 *   Nothing is baked inside a draw. A draw of a pose the drawn build holds but
 *   has not baked AND uploaded yet draws nothing (trspk_bake_hold says so);
 *   if it is unbaked, the record is asked of the after-frame bake, which takes
 *   the frame's asked-for records first, then the rest in arrival order.
 *
 *   A held pose is still PICKED. Every lane runs the pick test on the CPU
 *   model (cull, project, hit test) before it places the model, and the hold
 *   is in the placement: a held model is under the cursor and in the menu, it
 *   is only missing from the picture for those frames. Frame locked, which
 *   frames those are is a count of vertices, not the machine's speed, so the
 *   picture is the same every run too.
 *
 *   The after-frame bake has a real budget (trspk_world_build_slice_us): what
 *   the frame left of prep_target_us, never less than prep_floor_us (2 ms).
 *   While the DRAWN build has records left -- an in-place build (blocking
 *   rebuild, first build, a renderer or a scene that cannot stage) or a stage
 *   swapped in before it was baked -- what it lacks is missing from the
 *   screen, and nothing else can be shown in its place, so it gets
 *   prep_inplace_us (10 ms) a frame. A SENT stage -- all the swap waits for --
 *   on a frame whose own work is already twice prep_target_us (a slow
 *   device, where the floor could never bake a region before the job's swap
 *   deadline) gets prep_stage_wait_us (25 ms): trspk_world_build_stage_wait_slice_us.
 *
 * TWO PATHS, by what the build is:
 *
 *   IN PLACE   the drawn build is begun, ENDed, and baked as it is drawn.
 *              Nothing else exists: no second build's storage, no staging
 *              copy; the stage slot is not even made (trspk_world_build.h).
 *   STAGED     the next scene's build beside the drawn one, until the SWAP.
 *              Two builds exist only between STAGE_BEGIN and the first frame
 *              step after the SWAP, which releases the retired build's CPU
 *              storage AND its GPU buffer (backend.stage_release) -- or the
 *              next STAGE_BEGIN, if one comes before that step
 *              (trspk_bake_release_retired): the new stage then gets storage
 *              of its own, never the retired build's buffer the last frame
 *              drew. A stage CANCELLED (a newer rebuild replaces it) releases
 *              both at once.
 *              A stage the heap cannot hold beside the drawn build is never
 *              begun: the job builds in place instead, before anything of the
 *              stage is allocated (trspk_bake_stage_fits, asked by
 *              app_world_job_stage_begin with the scene's
 *              ToriDraw_SceneStageRecordBytes).
 *
 *   A staged build (the next scene's, beside the drawn one) is baked only once
 *   the scene has sent every one of its adds, from the frame after, so its
 *   storage is sized once for all of it (backend.stage_reserve). Its baked
 *   span goes up every frame: that buffer is not drawn from. Baked and
 *   uploaded whole, the module tells the scene
 *   (ToriDraw_SceneStageBatchMarkPrepared), which the job's swap waits for.
 *   Without caps.stage_prebake (TORIRS_LOW_MEMORY, a lane that cannot hold a
 *   second build's storage) it is not baked before the swap: the module says
 *   "prepared" as soon as every add has arrived, so the swap does not wait,
 *   and it bakes as the drawn build after it on the replace path -- the same
 *   plan, one branch shorter.
 *
 *   NO WRITE INTO A BUFFER A FRAME MAY BE DRAWING FROM. A staged build is
 *   uploaded whole into its own buffer and swapped in only when prepared
 *   (the swap waits for that, app_world_job_swap_now, holding no packet; a
 *   swap that must happen first -- a full window, the player off the old
 *   scene, its deadline -- swaps it unprepared onto the replace path). Every
 *   other build takes the REPLACE PATH: from its BEGIN (or a swap of a stage
 *   that was not prepared, or a GPU reset) nothing of the world is drawn --
 *   the scene says so (ToriDraw_SceneWorldPending) and the app shows
 *   "Loading - please wait." -- its buffer is written only once the last
 *   frame that drew from it is TRSPK_BAKE_FRAMES_IN_FLIGHT frame steps old,
 *   and the world is drawn again on the frame after it is whole and up.
 *   What still writes a drawn buffer is counted by cause
 *   (trspk_bake_note_drawn_write; the profile's "drawn_writes").
 *
 *   The retired build's storage is released by the first after-frame step
 *   after a swap, before anything of the new one is baked -- or by a
 *   STAGE_BEGIN before that step, before the stage takes any storage
 *   (trspk_bake_release_retired), on every lane, pooled or not.
 *
 * HOW A RENDERER USES IT
 *
 *   init        trspk_bake_init(&bake, &build, &backend, caps)
 *   events      trspk_bake_event(&bake, TRSPK_BAKE_EV_*) at its BEGIN, END,
 *               CLEAR of the drawn build, STAGE_BEGIN and SWAP
 *   draw        if( trspk_bake_hold(&bake, element, track, pose) ) draw nothing
 *   upload      trspk_bake_upload_world(&bake) where the renderer used to send
 *               the drawn build's dirty span before its draws
 *   frame end   trspk_bake_frame(&bake, render_start_us) after the frame is
 *               drawn: release, bake, the stage's upload and prepared, the
 *               drawn build's upload when due, the profile's row
 *   host        trspk_bake_host_frame_begin/_end around the host's frame step:
 *               the frame-locked rule, and the bake of a frame that did not
 *               draw
 *
 * A pose is drawable once its record was baked (TRSPK_WorldRecord::bake_seq)
 * no later than the slot's last upload (TRSPK_WorldSlot::uploaded_seq): the
 * module counts, the back end only uploads "what is dirty", in whatever
 * storage it has (one buffer, or pages).
 *
 * A ZONED lane (caps.zoned, WebGL2 first) has no world build at all: its
 * static world is a set of immutable zones, each in a buffer of its own, and
 * the window presented is the only swap. Its records, holds, bakes, uploads,
 * prepared and replace path are this module's too -- trspk_zone.h has the
 * rules and the contract a lane converts by.
 */

#include "trspk_world_build.h"
#include "trspk_zone.h"

#include <stdbool.h>
#include <stdint.h>

struct ToriDraw_Scene;

enum TRSPK_BakeSide
{
    TRSPK_BAKE_SIDE_WORLD,
    TRSPK_BAKE_SIDE_STAGE,
};

enum TRSPK_BakeEvent
{
    TRSPK_BAKE_EV_BEGIN, /* the drawn build was dropped and a new one begun */
    TRSPK_BAKE_EV_END, /* the drawn build is drawable (its records baked later) */
    TRSPK_BAKE_EV_CLEAR, /* the drawn build was dropped */
    TRSPK_BAKE_EV_STAGE_BEGIN, /* a staged build was begun */
    TRSPK_BAKE_EV_STAGE_CANCEL, /* the staged build was dropped unswapped */
    TRSPK_BAKE_EV_SWAP, /* the stage became the drawn build */
    /* The GPU no longer holds what was uploaded of either build: a context
     * that came back (WebGL, EGL), a D3D9 device Reset, a page buffer made
     * anew. The drawn build takes the replace path (nothing of it is drawn)
     * until it is all up again, and a stage the scene was told is
     * prepared is not any more until all of it is up again. The back end
     * marks its own copies dirty; the module only stops believing they are
     * on the GPU. */
    TRSPK_BAKE_EV_GPU_RESET,
    /* The STAGE's GPU storage alone was made anew (WebGL1/GLES2 re-make a
     * side's page buffer to grow it): the stage is not on the GPU any more
     * and is not prepared until it is up again. The drawn build is
     * untouched and stays drawn -- making a buffer is not a GPU reset
     * (logs/taskq/rebuild_bake_review2, finding 1). Only for a lane that
     * keeps its CPU copy: it re-sends, nothing is re-baked. */
    TRSPK_BAKE_EV_STAGE_GPU_RESET,
};

/* What changes the plan; the renderer's to say, at init. */
struct TRSPK_BakeCaps
{
    /* It can bake and upload a second build beside the drawn one. */
    bool stage_prebake;
    /* Bytes a vertex of a build takes on the GPU (and in its CPU copy): what
     * a staged record costs (ToriDraw_SceneSetStageRecordBytes), the pool's
     * arena bytes, and the bake profile's MB. */
    uint32_t vertex_bytes;
    /* Bytes a vertex of the static group's page buffers takes, when it is not
     * the world's (Post-TFA OSRS: its projector vertex); 0 means vertex_bytes. */
    uint32_t page_vertex_bytes;
    /* The world vertex's attribute formats and the buffer's usage hint, for
     * the bake profile (a static string, e.g. "f32x3 un8x4 ... STATIC"). */
    char const* layout;
    /* NO CPU COPY: a build's pages are given back once uploaded (its VBOs are
     * transient, trspk_vbo.h; a paged build's chunks,
     * trspk_batch16_release_uploaded), a GPU loss re-bakes it from its
     * records, and nothing reads baked vertices back (no texture scroll is
     * patched into them). Every ES3 and ES2 world pass, the painters too
     * (logs/taskq/world_cpu_copy/NOTES.md); false on a lane that keeps them
     * for a device reset (D3D9, GL3 here). */
    bool free_after_upload;
    /* THE GPU POOL's unit for a world build: whole pages, a power of two
     * up to 8 (TRSPK_BAKE_BUILD_PAGE_MAX / arena_pages arenas a build).
     * Read only with backend.buffer_create. */
    uint32_t arena_pages;
    /* The GPU world bytes two builds may hold together; with
     * free_after_upload the job's stage decision is in these bytes
     * (ToriDraw_SceneStageGpu), not the heap. trspk_bake_gpu_cap_bytes. */
    uint64_t gpu_world_cap_bytes;
    /* THE ZONED WORLD (trspk_zone.h): the lane takes ZONE_* commands, its
     * static world is zones, and its world build stays empty. Needs
     * buffer_create, buffer_delete, zone_bake and zone_upload, and
     * `zone_format`, the scratch's vertex. */
    bool zoned;
    enum TRSPK_VertexFormat zone_format;
};

/* The world vertex pages a scene may take (the largest seen, Falador's 67,
 * plus a fifth: logs/taskq/bake_design/NOTES.md 6.4), and the GPU cap that
 * gives: two scenes on a desktop, one scene and two 8-page arenas spare on a
 * low-memory device. */
#define TRSPK_BAKE_SCENE_PAGE_CAP 80u

uint64_t
trspk_bake_gpu_cap_bytes(
    uint32_t vertex_bytes,
    bool low_memory);

/*
 * THE GPU POOL (round 2b): a lane whose world lives in fixed-size GPU
 * buffers. The back end only makes and deletes buffers of the two sizes
 * below (backend.buffer_create / _delete); everything else is here.
 *
 *   ARENAS     a world build's vertices, in units the BACK END declares
 *              (caps.arena_pages whole pages: 4, 13 MiB at 52 B, on the
 *              ES3 lanes; one page would suit the paged WebGL1/GLES2): the
 *              build's vertex v is vertex trspk_bake_arena_offset(v) of
 *              arena trspk_bake_arena_of(v). A record never crosses a page,
 *              and an arena is whole pages, so a record never crosses one.
 *              Nothing here assumes the lane drops its CPU copy: a lane
 *              that keeps its pages (the painters) uses the pool as is.
 *              A build takes its arenas as its upload reaches them; a swap
 *              exchanges the two builds' lists; a retired, cancelled or
 *              cleared build gives them back; a rebuild creates NO buffer
 *              when the pool already holds enough.
 *   POSE PAGES the retained static group (animated-loc poses, changed
 *              locs), one TRSPK_PAGE_VERTICES buffer per page of its CPU
 *              copy. A page whose buffer a frame in flight may read is never
 *              written: its write goes to a spare page buffer (the back end
 *              copies the page's old contents across on the GPU, then
 *              writes the new span), which becomes the page's buffer, and
 *              the old one is held back.
 *
 * The rules:
 *   - a buffer given back is HELD until the last frame that may have drawn
 *     from it is TRSPK_BAKE_FRAMES_IN_FLIGHT frame steps old;
 *   - arenas are created within a BUDGET of TRSPK_BAKE_POOL_STEP_BYTES a
 *     frame step (at least one) -- except for a drawn build on the replace
 *     path, which draws no world;
 *   - THE FLOOR (the usage pattern: there is always a drawn scene, and the
 *     next rebuild, at a moment nobody can predict, wants a second scene of
 *     about its size within a frame or two): the pool keeps, at rest, spare
 *     arenas for a stage the size of the DRAWN build (its arenas plus a
 *     sixteenth), within the cap less what the builds hold -- made within
 *     the budget after the drawn build is whole, and after a swap the
 *     retired build's arenas ARE that floor. A stage then creates nothing;
 *   - ahead of need: while a stage is open, up to what it has placed or
 *     the scene it replaces took; while one is only EXPECTED (the job's
 *     word at the REBUILD, ToriDraw_SceneSetStageExpected), up to its
 *     estimate -- so a scene larger than the floor starts its arenas while
 *     the worker builds it, and the bake finds them;
 *   - after TRSPK_BAKE_POOL_QUIET_FRAMES frame steps with no rebuild, the
 *     spares ABOVE THE FLOOR go, one a frame step (the owner chose
 *     shrinking over keeping the high-water mark: a Civitas does not set
 *     one; the floor follows the scene drawn, and is no more than the cap
 *     leaves beside it);
 *   - the job's stage decision counts the arenas the builds hold and the
 *     held ones against the cap (ToriDraw_SceneSetStageGpu); a spare free to
 *     take costs a stage nothing, so the floor never refuses one;
 *   - the app's policy (ToriDraw_SceneSetStagePoolPolicy): a cap of its own
 *     (a phone's device cap) the floor also keeps within, and `keep` false
 *     (TORIRS_REBUILD_EARLY_ARENAS=0, and a lane that does not prebake a
 *     stage) is the pool as it was: no floor, nothing made for an expected
 *     stage, ONE arena a frame step.
 * Frame steps and counts only: a frame-locked run reads no clock here.
 */
/* Pages one build may hold, in whatever arenas: 2.9x the densest region
 * seen (67). The arena lists are sized for one-page arenas. */
#define TRSPK_BAKE_BUILD_PAGE_MAX 192u
/* Pages of the retained static group: the pose cache's cap is 32 pages on a
 * desktop (TRSPK_POSE_CACHE_VERTICES), 8 on a low-memory device. */
#define TRSPK_BAKE_POSE_PAGE_MAX 96u
/* Spare buffers of each kind the pool keeps at most. */
#define TRSPK_BAKE_SPARE_MAX 96u
/* 600 frame steps: 5 s at 120 Hz, 10 s at 60 Hz. Long enough that a rebuild
 * cancelled and begun again (a teleport chain) reuses the retired scene's
 * arenas; short enough that a spare scene (~216 MB on the GPU) goes back well
 * before the next ordinary region crossing (15-18 s apart in the reported
 * session), whose arenas are then made again one a frame ahead of need. */
#define TRSPK_BAKE_POOL_QUIET_FRAMES 600u
/* The arena bytes the pool may create a frame step: the cost the one-arena
 * rule was set for (13 MiB, 3.6 ms on an Iris Xe under ANGLE Vulkan,
 * logs/taskq/rebuild_bake/NOTES.txt). At the 16-byte Post-TFA world vertex
 * an arena is 4 MiB, so three a step; at 32 B two (8 MiB each, os235); at
 * 52 B one, as before. */
#define TRSPK_BAKE_POOL_STEP_BYTES (13ull << 20)


/* A spare buffer and the frame step from which it may be written. */
struct TRSPK_BakeSpare
{
    uint32_t buffer;
    uint32_t ready_frame;
};

struct TRSPK_BakePool
{
    /* Each build's arenas, in order (side TRSPK_BAKE_SIDE_*). */
    uint32_t arenas[2][TRSPK_BAKE_BUILD_PAGE_MAX];
    uint32_t arena_count[2];
    /* The last frame step that drew the STAGE side's arenas: after a swap
     * they are the retired build's. */
    uint32_t stage_drawn_frame;
    bool stage_drawn;
    struct TRSPK_BakeSpare spare_arenas[TRSPK_BAKE_SPARE_MAX];
    /* The back end's arena: 2^arena_shift vertices (caps.arena_pages). */
    uint32_t arena_shift;
    uint32_t spare_arena_count;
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
    /* Arena bytes made this frame step (TRSPK_BAKE_POOL_STEP_BYTES). */
    uint64_t arena_bytes_this_step;
    /* The frame step of the last rebuild event: the quiet period runs from
     * it. */
    uint32_t active_frame;
    /* The frame step a page buffer was last made or renamed: spare pages go
     * after the quiet period from it. */
    uint32_t page_active_frame;
    /* Counts, for the profile and the tests. */
    uint32_t arenas_made;
    uint32_t arenas_deleted;
    uint32_t pages_made;
    uint32_t pages_deleted;
    uint32_t arenas_high;
    /* Arenas made while a stage was open or expected, and for the floor at
     * rest (the profile's split of arenas_made). */
    uint32_t arenas_made_staged;
    uint32_t arenas_made_floor;
    /* Page writes that went to a fresh buffer because the page was in flight. */
    uint64_t page_renames;
};

/* The mechanism, a renderer's. `ctx` is passed back to each. */
struct TRSPK_BakeBackend
{
    void* ctx;
    /* Its clock, microseconds. */
    uint64_t (*now_us)(void* ctx);
    /* Bake record `record` of `slot` into its build (trspk_world_record_take
     * or _take_paged, then the renderer's vertex writer). */
    void (*bake)(void* ctx, struct TRSPK_WorldSlot* slot, int record);
    /* Send what is baked and not yet on the GPU of `side`'s build. Returns the
     * bytes sent; *out_complete: the GPU now holds all of it (false without a
     * context to send to). */
    uint64_t (*upload)(void* ctx, enum TRSPK_BakeSide side, bool* out_complete);
    /* Size the stage's storage (CPU and GPU) for `vertices` before its first
     * bake. */
    void (*stage_reserve)(void* ctx, uint64_t vertices);
    /* The renderer's scene, read when a stage is open: the module asks it
     * whether every add was sent (ToriDraw_SceneStageBatchSent), and tells
     * it the stage is prepared or, after a GPU reset, not any more. */
    struct ToriDraw_Scene* const* scene;
    /* Optional: the stage was just reported prepared (once per stage, and
     * again after a GPU reset), for the renderer's telemetry. */
    void (*stage_prepared)(void* ctx, int batch_id);
    /* Release the stage's storage, CPU and GPU: the retired build's after a
     * swap, a cancelled stage's at once (build->stage_release_pending is set;
     * trspk_world_build_stage_release, the GPU buffer given back, whatever
     * the renderer re-points at the new empty stage). */
    void (*stage_release)(void* ctx);
    /* Optional: the drawn build became whole (once per build). */
    void (*world_whole)(void* ctx);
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
    /* Optional, THE GPU POOL (both or neither): make a GPU buffer of
     * `vertices` x caps.vertex_bytes -- an arena (`arena`) or a static-group
     * page -- contents undefined; 0 when the GPU refused (the back end
     * reports that itself). Making one is never a GPU reset. Delete one.
     * Without them the lane keeps one buffer per build, no pool. */
    uint32_t (*buffer_create)(void* ctx, uint32_t vertices, bool arena);
    void (*buffer_delete)(void* ctx, uint32_t buffer);
    /* THE ZONED WORLD (caps.zoned; trspk_zone.h says what each must do):
     * bake one record of a zone into the scratch, send the scratch into a
     * zone's buffer, and -- optional -- hear that a zone's records go and
     * that a window was presented or became whole. */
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
        uint32_t vertices);
    void (*zone_dropped)(void* ctx, uint32_t zone);
    void (*zone_window)(void* ctx, char const* what, const struct TRSPK_ZoneWindowStats* stats);
};

/* Frame steps a buffer drawn from may still be read by the GPU after its
 * last draw (the per-frame stream sets keep as many). */
#define TRSPK_BAKE_FRAMES_IN_FLIGHT 3u

/* What still writes into a buffer the GPU may be drawing from. */
enum TRSPK_BakeWrite
{
    TRSPK_BAKE_WRITE_WORLD, /* records baked into a drawn build outside a rebuild */
    TRSPK_BAKE_WRITE_SCROLL, /* a late texture's scroll bytes patched into a drawn build */
    TRSPK_BAKE_WRITE_POSE, /* the retained (static) group: animated-loc poses, changed locs */
    TRSPK_BAKE_WRITE_COUNT,
};
/* Frame locked: vertices baked a frame, and while the drawn build has holes
 * a page more. Three 65,536-vertex pages are ~5 ms of bake on a desktop; a
 * 25,000-record stage (~2.5M vertices) is then prepared in ~13 frames, inside
 * the job's 30-frame deadline -- at one page it was promoted every time. */
#define TRSPK_BAKE_LOCKED_VERTICES (3u * 65536u)
#define TRSPK_BAKE_LOCKED_INPLACE_VERTICES (4u * 65536u)

struct TRSPK_Bake
{
    struct TRSPK_WorldBuild* build;
    struct TRSPK_BakeBackend backend;
    struct TRSPK_BakeCaps caps;
    /* Records of the drawn build this frame's draws held back unbaked. */
    int* wanted;
    uint32_t wanted_count;
    uint32_t wanted_cap;
    /* The replace path: the drawn build is not drawn until it is whole. */
    bool replacing;
    /* The back end's last upload of the DRAWN build failed (a buffer the GPU
     * refused): its world pass is skipped. It describes that build's storage
     * only, so it ends with it -- at BEGIN, CLEAR, SWAP and a GPU reset --
     * whether or not an upload runs after (trspk_bake_note_world_upload). */
    bool world_upload_failed;
    /* Frame steps so far, and the last one whose frame drew from the drawn
     * build's buffer. */
    uint32_t frame_serial;
    uint32_t world_drawn_frame;
    bool world_drawn_ever;
    /* Writes into a buffer the GPU may be drawing from, by cause. */
    uint64_t drawn_writes[TRSPK_BAKE_WRITE_COUNT];
    uint64_t drawn_write_bytes[TRSPK_BAKE_WRITE_COUNT];
    /* Pages given back after their upload (free_after_upload). */
    uint64_t pages_released;
    /* After-frame steps since the stage's adds were all sent. */
    uint32_t stage_sent_frames;
    /* The scene was told the open stage is prepared. */
    bool stage_prepared_said;
    bool world_whole_said;
    /* THE GPU POOL, with backend.buffer_create. */
    bool pooled;
    struct TRSPK_BakePool pool;
    /* THE ZONED WORLD (caps.zoned), NULL on every other lane. */
    struct TRSPK_ZoneTable* zones;
};

/* THE GPU POOL's arena, in this back end's unit. */
static inline uint32_t
trspk_bake_arena_vertices(struct TRSPK_Bake const* bake)
{
    return 1u << bake->pool.arena_shift;
}

static inline uint32_t
trspk_bake_arena_of(
    struct TRSPK_Bake const* bake,
    uint32_t vertex)
{
    return vertex >> bake->pool.arena_shift;
}

static inline uint32_t
trspk_bake_arena_offset(
    struct TRSPK_Bake const* bake,
    uint32_t vertex)
{
    return vertex & (trspk_bake_arena_vertices(bake) - 1u);
}

static inline uint32_t
trspk_bake_arena_max(struct TRSPK_Bake const* bake)
{
    return TRSPK_BAKE_BUILD_PAGE_MAX >> (bake->pool.arena_shift - TRSPK_PAGE_SHIFT);
}

void
trspk_bake_init(
    struct TRSPK_Bake* bake,
    struct TRSPK_WorldBuild* build,
    const struct TRSPK_BakeBackend* backend,
    struct TRSPK_BakeCaps caps);

void
trspk_bake_free(struct TRSPK_Bake* bake);

void
trspk_bake_event(
    struct TRSPK_Bake* bake,
    enum TRSPK_BakeEvent event);

/* A back end's write into a buffer the GPU may be drawing from (the
 * retained group's poses): counted, by cause. */
void
trspk_bake_note_drawn_write(
    struct TRSPK_Bake* bake,
    enum TRSPK_BakeWrite cause,
    uint64_t bytes);

/* The retired build a swap left, if no frame step has given it back yet: its
 * CPU and GPU storage (backend.stage_release) and its arenas, held. The frame
 * step does this first; a lane calls it at STAGE_BEGIN too, before it makes or
 * reuses the stage's storage, so a stage begun in the same frame step as a
 * swap never takes the buffer the last frame drew (THE RULES). */
void
trspk_bake_release_retired(struct TRSPK_Bake* bake);

/* The drawn build is on the replace path: draw no world. */
bool
trspk_bake_world_pending(struct TRSPK_Bake const* bake);

/* The replace path's switch, for the zoned world (trspk_zone.c): `pending`
 * true draws no world and tells the scene so (ToriDraw_SceneSetWorldPending). */
void
trspk_bake_set_world_pending(
    struct TRSPK_Bake* bake,
    bool pending);

/* The back end's upload of the drawn build (backend.upload, side WORLD): `ok`
 * false when the GPU refused its buffer. Asked before the world pass, which
 * is skipped while it failed; forgotten when the drawn build ends (BEGIN,
 * CLEAR, SWAP, GPU_RESET) -- a CLEAR after a failure used to leave it set,
 * with no upload to clear it, and every frame skipped the retained pass
 * (logs/taskq/rebuild_bake_review3, finding 4). */
void
trspk_bake_note_world_upload(
    struct TRSPK_Bake* bake,
    bool ok);

bool
trspk_bake_world_upload_failed(struct TRSPK_Bake const* bake);

/*
 * THE GPU POOL, for the back end's upload and draw (bake->pooled).
 *
 *   arena_take    the buffer of arena `k` of `side`'s build, taken from the
 *                 spares (or made) if the build has none yet -- and every
 *                 arena below it. 0: not this frame step (one creation a
 *                 step, spent) or the GPU refused; the upload stops there
 *                 and says it is not complete.
 *   arena_buffer  arena `k` of `side`'s build, 0 if it has none (a draw).
 *   arena_count   arenas `side`'s build holds.
 *   page_write    the buffer to write page `page` of the static group into,
 *                 made or taken if the page has none (*out_fresh: then the
 *                 back end sends the page's whole used range). When its buffer
 *                 may still be read by a frame in flight, a spare replaces
 *                 it: *out_previous is the old one, whose contents the back
 *                 end copies across on the GPU before it writes the new span
 *                 (0: nothing to copy). Returns 0: not this frame step.
 *   page_buffer   page `page`'s buffer for a draw (0 none); page_drawn marks
 *                 it read by this frame.
 *   pages_trim    the static group holds `count` pages now: the rest go back.
 *   pool_release  every buffer deleted (the renderer's GL objects go);
 *                 pool_forget, every one forgotten (the context lost them).
 *   pool_bytes    the GPU bytes the pool's buffers take, all of them.
 */
uint32_t
trspk_bake_arena_take(
    struct TRSPK_Bake* bake,
    enum TRSPK_BakeSide side,
    uint32_t k);

uint32_t
trspk_bake_arena_buffer(
    struct TRSPK_Bake const* bake,
    enum TRSPK_BakeSide side,
    uint32_t k);

uint32_t
trspk_bake_arena_count(
    struct TRSPK_Bake const* bake,
    enum TRSPK_BakeSide side);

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

/* A draw of (element, track, pose): true when the drawn build holds that pose
 * but has not baked and uploaded it yet -- draw nothing (and NOT the model
 * into an arena in its place). An unbaked record is asked of the after-frame
 * bake. One test once the build is whole and up. */
bool
trspk_bake_hold(
    struct TRSPK_Bake* bake,
    int element_id,
    int anim_index,
    int pose_id);

/* The drawn build's upload, if it is due (see the rules). The renderer calls
 * this where it sends the drawn build before its draws; trspk_bake_frame
 * calls it too. True: it uploaded. */
bool
trspk_bake_upload_world(struct TRSPK_Bake* bake);

/* After the frame is drawn. `render_start_us`: the backend clock at the
 * render's start (the budget is what the frame left). */
void
trspk_bake_frame(
    struct TRSPK_Bake* bake,
    uint64_t render_start_us);

/*
 * The host's frame, around everything the frame step does (main_frame.c's
 * draw phase):
 *
 *   begin   `frame_locked` (App_FrameLocked): the frames are not the wall
 *           clock's, so nothing the scheduler decides may read a clock: the
 *           bake takes TRSPK_BAKE_LOCKED_VERTICES a frame
 *           (TRSPK_BAKE_LOCKED_INPLACE_VERTICES while the drawn build has
 *           holes), every frame that baked something uploads it, and two runs
 *           hold back, draw and pick the same records on the same frames.
 *   end     a frame that did not reach the renderer's after-frame step (render
 *           skipped, held, hidden) steps the scheduler that baked last, so a
 *           withheld frame still bakes. `can_upload`: there is a surface.
 */
void
trspk_bake_host_frame_begin(bool frame_locked);

void
trspk_bake_host_frame_end(bool can_upload);

/*
 * Whether a staged build fits the heap beside everything already in it
 * (logs/taskq/rebuild_bake_review: the interim guard until the GPU pool's
 * cap replaces it, logs/taskq/bake_design/NOTES.md 10.5):
 *
 *   heap_in_use + estimate x record_bytes  <=  reservation - 64 MB
 *
 * `record_bytes` is what one record of the drawn build cost its CPU copy
 * (ToriDraw_SceneStageRecordBytes), `estimate` the records the stage will
 * hold (about the scene it replaces). `reservation` 0: no limit -- a host
 * whose heap is not a fixed reservation (native) is not asked; Android is
 * held to the device's cap instead (trspk_bake_device_world_cap_bytes).
 * Pure, for the job to ask before it allocates anything of the stage.
 */
#define TRSPK_BAKE_STAGE_HEAP_MARGIN_BYTES (64ull << 20)

/*
 * A cap on the world bytes two scenes may hold together -- the drawn build
 * (`in_use`) and a stage of `need` -- whether the GPU's (a lane with no CPU
 * copy, caps.gpu_world_cap_bytes) or the device's (below). Pure.
 */
bool
trspk_bake_stage_cap_fits(
    uint64_t in_use,
    uint64_t need,
    uint64_t cap);

/*
 * THE DEVICE'S CAP (a phone: logs/taskq/rebuild_bake_review3, finding 1). A
 * stage holds a second scene's world beside the drawn one -- its records and
 * models in the heap, its vertices in a CPU copy or the GPU's buffers, all
 * of it the same RAM on a phone -- and a device that cannot spare it kills
 * the process inside the peak. So two scenes' world bytes may take at most
 * TRSPK_BAKE_DEVICE_WORLD_SHARE-th of the memory the device reports; past
 * that the job builds in place behind the loading box. A device that reports
 * nothing (0) is taken for the smallest the client supports, a 2 GB tablet.
 *
 * At 52 bytes a vertex, one scene over every standable square of the rev 242
 * cache is 41 MiB at the median, 167 at p95, 257 at p99, 477 at most. An
 * eighth: a 2 GB device stages two median scenes (256 MiB cap) and builds a
 * p95 region in place; 3-4 GB stage to p95; 6 GB to p99; 8 GB and up stage
 * every region. Sized against the 65,536-element low-memory bound this
 * replaces on Android (two scenes of ~25,000 records, ~290 MB each, on every
 * phone alike).
 */
#define TRSPK_BAKE_DEVICE_DEFAULT_BYTES (2ull << 30)
#define TRSPK_BAKE_DEVICE_WORLD_SHARE 8u

uint64_t
trspk_bake_device_world_cap_bytes(uint64_t device_bytes);

uint64_t
trspk_bake_stage_heap_bytes(
    uint64_t estimate,
    uint64_t record_bytes);

bool
trspk_bake_stage_fits(
    uint64_t heap_in_use,
    uint64_t reservation,
    uint64_t stage_heap_bytes);

#endif

#ifndef TRSPK_ZONE_H
#define TRSPK_ZONE_H

/*
 * THE ZONED STATIC WORLD (2026-12-13): the renderer's static world as a set
 * of ZONES, as RuneLite's GPU plugin keeps it.
 *
 * Why. Telemetry from an iPhone (WebGL2, os241tfa) showed every scene rebuild
 * cost one 73-76 ms frame: the whole static world went to the renderer as ONE
 * batch, was reserved as one 60-80 MB CPU block, and all ~4 million vertices
 * were baked and uploaded again although consecutive scenes share about half
 * their tiles. A zone is 8 x 8 tiles on every level, named by its WORLD zone
 * coordinate (world tile >> 3); a 104-tile scene is a 13 x 13 window of them.
 * The command contract is render/torirs_render.h's (TORIRSRC_ZONE_BEGIN ..
 * TORIRSRC_WORLD_PRESENT); the scene's side is ToriDraw_SceneSetZoneCommands.
 *
 * THE RULES
 *
 *   A zone is immutable. It is baked once, into a small CPU scratch block
 *   that is reused for the next zone, and sent with one upload into a GPU
 *   buffer of its own, which is never written again. "No write into a buffer
 *   a frame may be drawing from" (trspk_bake.h) is structural here: nothing
 *   is ever written into a buffer that has been drawn.
 *
 *   Vertices are ZONE-LOCAL: a record is baked at its position relative to
 *   its zone's origin (the zone's south-west corner), and placed at draw time
 *   at the zone's origin less the presented window's base
 *   (trspk_zone_origin). Moving the scene base rewrites no vertex.
 *
 *   The window is the only swap. Zones outside the presented window are not
 *   drawn, so the next scene's zones can sit uploaded for as many frames as
 *   it takes. The zones begun since the last WORLD_PRESENT are the PENDING
 *   window; when the scene says it has sent all of them
 *   (ToriDraw_SceneStageBatchSent) and every one is uploaded, the module says
 *   "prepared" (ToriDraw_SceneStageBatchMarkPrepared), which the world job's
 *   swap waits for as it waited for a stage. A window presented before its
 *   zones are all up (a blocking rebuild, the first build, a renderer switch,
 *   a swap forced by its deadline, a GPU loss) takes the REPLACE PATH: no
 *   world is drawn and the app shows "Loading - please wait." until every
 *   zone of it is up (trspk_bake.h's replace path, unchanged).
 *
 *   The after-frame step (trspk_bake_frame) bakes QUEUED zones -- those this
 *   frame's draws were held on first, then in arrival order -- while the
 *   frame's budget lasts (trspk_world_build_slice_us and its stage-wait and
 *   in-place variants, or a vertex count when frame locked). The check is
 *   per zone, before it starts: a zone's cost is known from its vertex count,
 *   so a zone that would overrun what is left waits for the next frame (one
 *   zone is always taken on a frame that has any budget at all, or a zone
 *   larger than a frame's whole budget would never be baked).
 *
 *   A draw of a record whose zone is not uploaded is HELD (trspk_bake_hold),
 *   and the zone is asked for first by the next bake. It is still PICKED:
 *   every lane runs the pick on the CPU model before it places it.
 *
 *   Dropped zones' buffers go to a free list by size class and are reused
 *   once the last frame that drew from them is TRSPK_BAKE_FRAMES_IN_FLIGHT
 *   frame steps old.
 *
 *   Runtime changes do not go through zones: a door opening or a loc removed
 *   HIDES its record (trspk_zone_hide, the detach every lane already does on
 *   MODEL_UNLOAD, ANIM_LOAD and a retained bake) and the replacement is drawn
 *   on the retained per-element path. A WORLD_PRESENT clears the hides of the
 *   zones it keeps from the previous window.
 *
 *   Frame locked (trspk_bake.h), what is baked when is a count of vertices:
 *   the same zones are held, baked, uploaded and drawn on the same frames on
 *   every run. Nothing here reads a clock but the unlocked budget.
 *
 * HOW A LANE CONVERTS (the contract; WebGL2 is the worked example,
 * src/platform/platform_web_renderer_webgl2_core.c, es3_zone_*):
 *
 *   1. Capability. caps.zoned = true in the TRSPK_BakeCaps it gives
 *      trspk_bake_init, and ToriDraw_SceneSetZoneCommands(scene, true) where
 *      it says ToriDraw_SceneSetBatchStaging(scene, true). From then on the
 *      scene sends it ZONE_* / WORLD_PRESENT and never BATCH3D_BEGIN, _END,
 *      _STAGE_BEGIN or _SWAP. (BATCH3D_CLEAR still comes, for a scene reset:
 *      trspk_zone_drop_all there.)
 *
 *   2. Backend. Besides what every pooled lane gives (buffer_create,
 *      buffer_delete -- a zone's buffer is made with arena = true, of
 *      trspk_zone_class_vertices of its bake, at caps.vertex_bytes):
 *        zone_bake     bake record `record` of zone `zone` into the scratch
 *                      `vbo` at `vertex_base`, at trspk_zone_record()->position
 *                      (zone-local). It may append after the record (Post-TFA
 *                      OSRS appends its projector run with
 *                      trspk_os241_place_projector_run(vbo, ...)); the scratch
 *                      is sent whole, to vbo->vertex_count. Whatever the lane
 *                      keys by the record (the depth path's material class,
 *                      the projector run's place) it notes here, in ZONE terms:
 *                      binding = the zone's, base = the record's vertex_base.
 *        zone_upload   send the scratch's [0, vertices) into `buffer` (the
 *                      runs of trspk_vbo_run: a page at most each), at offset
 *                      0. False when the GPU refused: the zone is baked again
 *                      on a later frame.
 *        zone_dropped  optional: zone `zone`'s records are about to go (a
 *                      ZONE_DROP, a scene reset): forget what was keyed by
 *                      them. The buffer is the module's; do not delete it.
 *        zone_window   optional, telemetry: a window was presented ("present")
 *                      or became whole ("whole"), with its counts.
 *
 *   3. Events. ZONE_BEGIN -> trspk_zone_begin; an add -> trspk_zone_add with
 *      the command's model, element, track, pose, faces * 3 and its
 *      world_position (already zone-local); ZONE_END -> trspk_zone_end;
 *      ZONE_DROP -> trspk_zone_drop; WORLD_PRESENT -> trspk_zone_present;
 *      BATCH3D_CLEAR with scene_reset -> trspk_zone_drop_all. Every place the
 *      lane detached an element from the world build (trspk_world_build_detach)
 *      also calls trspk_zone_hide.
 *
 *   4. Draw. trspk_bake_hold as before: it answers for zone records first.
 *      Then the placement: trspk_zone_find gives the record a draw resolves
 *      to (a presented zone's, not hidden), or -1 for the lane's other paths.
 *      Its binding is the ZONE's buffer (trspk_zone_get()->buffer), its
 *      indices are relative to that buffer (record->vertex_base, and a
 *      projector run's own base), and the draw adds trspk_zone_origin to every
 *      vertex: the WebGL2 world shaders read it from a constant attribute
 *      (location 8, a_zone_origin), set when a zone's binding is bound and
 *      zero for every other binding. One buffer per zone: a lane with a fixed
 *      binding table needs one binding per table slot (TRSPK_ZONE_CAP).
 *
 *   5. Frame. trspk_bake_frame after the frame, as now: it bakes, uploads,
 *      reports prepared and ends the replace path for zones too. A GPU loss
 *      is TRSPK_BAKE_EV_GPU_RESET, as now: every zone is baked again from its
 *      records (a zone keeps no CPU copy).
 *
 *   What a lane does NOT do: reserve a build's storage (there is none: no
 *   es3_world_reserve, no cpu_storage line), keep a stage slot, or swap
 *   anything. Its world build (TRSPK_WorldBuild) stays empty.
 *
 * WHAT IS NOT HERE YET (step 2 of the plan; the next agents'):
 *
 *   - Reuse. Every rebuild sends every zone of the new window under a fresh
 *     placeholder key. To keep a zone, the scene sends no ZONE_BEGIN for a
 *     coordinate and key the renderer still holds and no ZONE_DROP for it;
 *     trspk_zone_present already draws a live zone that was uploaded for an
 *     earlier window (its `presented` is set again, its hides cleared). The
 *     catch is identity: a draw names its record by ELEMENT id, and a kept
 *     zone's records carry the element ids of the scene that sent them. The
 *     scene must keep those elements (and ids) for a kept zone, or the draw
 *     must name (zone, ordinal) -- trspk_zone_find is the one place to change.
 *   - The worker's zone parts: the scene groups elements by zone itself
 *     (toridraw_scene.c, td_scene_zone_*), from each element's position.
 */

#include "trspk_triangles.h"
#include "trspk_vbo.h"

#include "toridraw_types.h"

#include <stdbool.h>
#include <stdint.h>

/* A zone's side in tiles, and in scene units (128 a tile). */
#define TRSPK_ZONE_TILES 8
#define TRSPK_ZONE_UNITS (TRSPK_ZONE_TILES * 128)
/* Live zones at once: two 13 x 13 windows (the drawn and the pending) and
 * room for a larger scene's or an editor's. Each slot is one binding a lane
 * draws a zone's buffer through. */
#define TRSPK_ZONE_CAP 512u
/* Dropped buffers kept for reuse at most; past it the oldest is deleted. */
#define TRSPK_ZONE_FREE_MAX 256u
/* The smallest buffer size class, in vertices. */
#define TRSPK_ZONE_CLASS_MIN 1024u

enum TRSPK_ZoneState
{
    TRSPK_ZONE_FREE = 0,
    TRSPK_ZONE_RECEIVING, /* ZONE_BEGIN seen, its adds arriving */
    TRSPK_ZONE_QUEUED, /* ZONE_END seen: waiting for the after-frame bake */
    TRSPK_ZONE_UPLOADED, /* baked and in its buffer: drawable */
};

/* One add of a zone, as received. */
struct TRSPK_ZoneRecord
{
    int element_id; /* its index (ToriDraw_ElementIndexOfRaw) */
    int anim_index;
    int pose_id;
    /* The next record of the same element index (any zone), -1; while free,
     * the next free record. */
    int next;
    uint32_t zone;
    /* Detached at run time (trspk_zone_hide): never drawn from the zone. */
    bool hidden;
    uint32_t vertex_count;
    /* Its first vertex in the zone's buffer once baked, UINT32_MAX before. */
    uint32_t vertex_base;
    struct ToriDraw_ModelHandle model;
    /* Zone-local: relative to the zone's origin. */
    struct ToriDraw_Position position;
};

struct TRSPK_Zone
{
    enum TRSPK_ZoneState state;
    int zone_x;
    int zone_z;
    uint64_t key;
    /* Begun since the last WORLD_PRESENT: part of the window to come. */
    bool pending;
    /* Drawn: in the presented window. */
    bool presented;
    /* A draw was held on it since the last bake: it is baked first. */
    bool wanted;
    /* Drawn by the frame step `drawn_frame` (trspk_bake_hold). */
    bool drawn;
    uint32_t drawn_frame;
    /* Arrival order (ZONE_BEGIN), the queue's. */
    uint32_t serial;
    /* Its records, in arrival order (indices into the table's records). */
    int* records;
    uint32_t record_count;
    uint32_t record_cap;
    /* The vertices its records announce: its bake's cost. */
    uint64_t record_vertices;
    /* Its GPU buffer (the back end's name, 0 none), the vertices the buffer
     * holds room for, and the vertices its bake filled. */
    uint32_t buffer;
    uint32_t buffer_vertices;
    uint32_t used_vertices;
};

/* A dropped zone's buffer and the frame step from which it may be written. */
struct TRSPK_ZoneBuffer
{
    uint32_t buffer;
    uint32_t vertices;
    uint32_t ready_frame;
};

/* One window's counts, for the lane's telemetry (backend.zone_window). */
struct TRSPK_ZoneWindowStats
{
    int base_x;
    int base_z;
    int size;
    /* Live zones in the window, and of them those on the GPU now. */
    uint32_t zones;
    uint32_t uploaded;
    /* Of them, those begun since the previous present (sent for it). */
    uint32_t fresh;
    /* Uploads and their bytes of the zones sent for this window, before it
     * was presented ("present"), or of its zones after it ("whole"). */
    uint32_t uploads;
    uint64_t bytes;
    /* Frame steps from the first ZONE_BEGIN after the previous present to
     * this present ("present"), or from this present to whole ("whole"). */
    uint32_t frames;
};

struct TRSPK_ZoneTable
{
    struct TRSPK_Zone zones[TRSPK_ZONE_CAP];
    /* The zone taking adds (RECEIVING), TRSPK_ZONE_CAP none. */
    uint32_t open;
    struct TRSPK_ZoneRecord* records;
    uint32_t record_count; /* made; some may be free */
    uint32_t record_cap;
    int free_record;
    uint32_t live_records;
    /* By element index: the first record, -1. */
    int* element_head;
    uint32_t element_cap;
    /* QUEUED zones in arrival order. */
    uint32_t queue[TRSPK_ZONE_CAP];
    uint32_t queue_count;
    uint32_t serial;
    /* Dropped buffers, oldest first. */
    struct TRSPK_ZoneBuffer free_buffers[TRSPK_ZONE_FREE_MAX];
    uint32_t free_count;
    /* The presented window; size 0 none. */
    int window_x;
    int window_z;
    int window_size;
    /* The window has every zone up ("whole" said once a present). */
    bool window_whole;
    /* Since the last present: whether a zone was begun, the frame step the
     * first was, and the uploads and bytes. */
    bool since_begun;
    uint32_t since_first_frame;
    uint32_t since_uploads;
    uint64_t since_bytes;
    /* At the last present: its frame step and counts (for "whole"). */
    struct TRSPK_ZoneWindowStats presented_stats;
    uint32_t present_frame;
    uint32_t after_uploads;
    uint64_t after_bytes;
    /* The frame step of the last zone event, for the free list's shrink. */
    uint32_t active_frame;
    /* The scratch one zone is baked into, reused (its pages stay). */
    struct TRSPK_VBO* scratch;
    struct TRSPK_Triangles scratch_triangles;
    /* The unlocked budget's estimate: microseconds a 1,024 vertices of bake
     * took, a running average (0: none measured yet). */
    uint64_t us_per_kvertex;
    /* Counts, for the profile and the tests. */
    uint32_t zones_baked;
    uint32_t buffers_made;
    uint32_t buffers_reused;
    uint32_t buffers_deleted;
    uint64_t bytes_uploaded;
};

struct TRSPK_Bake;

/* The table, for a lane whose caps say zoned (trspk_bake_init makes it; its
 * scratch is in `format`, the lane's world vertex). */
struct TRSPK_ZoneTable*
trspk_zone_table_new(enum TRSPK_VertexFormat format);

void
trspk_zone_table_free(struct TRSPK_ZoneTable* table);

/* The vertices a buffer is made with to hold `vertices`: the next of 2^k and
 * 3 * 2^(k-1), at least TRSPK_ZONE_CLASS_MIN. A dropped buffer is reused for
 * a zone of the same class. */
uint32_t
trspk_zone_class_vertices(uint32_t vertices);

/* ---- the commands (render/torirs_render.h) ------------------------------ */

void
trspk_zone_begin(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    uint64_t key);

/* An add of the open zone. `vertex_count`: the model's faces times three;
 * `position`: zone-local. A repeated (element, track, pose) replaces the
 * record's model and position. */
void
trspk_zone_add(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t vertex_count,
    struct ToriDraw_ModelHandle model,
    const struct ToriDraw_Position* position);

void
trspk_zone_end(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z);

void
trspk_zone_drop(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    uint64_t key);

/* Every zone, pending and presented (a scene reset). */
void
trspk_zone_drop_all(struct TRSPK_Bake* bake);

void
trspk_zone_present(
    struct TRSPK_Bake* bake,
    int base_zone_x,
    int base_zone_z,
    int size_zones);

/* A runtime change: every record of the element is drawn from the zone no
 * more (until a WORLD_PRESENT keeps its zone). */
void
trspk_zone_hide(
    struct TRSPK_Bake* bake,
    int element_id);

/* ---- the draw ------------------------------------------------------------ */

/* The record a draw of (element, track, pose) resolves to: one of a
 * presented zone, not hidden. -1: none (the lane's other paths). */
int
trspk_zone_find(
    struct TRSPK_ZoneTable const* table,
    int element_id,
    int anim_index,
    int pose_id);

static inline struct TRSPK_ZoneRecord const*
trspk_zone_record(
    struct TRSPK_ZoneTable const* table,
    int record)
{
    return &table->records[record];
}

static inline struct TRSPK_Zone const*
trspk_zone_get(
    struct TRSPK_ZoneTable const* table,
    uint32_t zone)
{
    return &table->zones[zone];
}

/* Another zone than `zone` holds a record of the element's index (a lane
 * forgetting what it keyed by element when `zone` goes keeps it then: the
 * index was freed and given to an element of a later scene). */
bool
trspk_zone_element_elsewhere(
    struct TRSPK_ZoneTable const* table,
    int element_id,
    uint32_t zone);

/* Where zone `zone`'s vertices are placed in the presented scene: its origin
 * less the window's base, in scene units. */
void
trspk_zone_origin(
    struct TRSPK_ZoneTable const* table,
    uint32_t zone,
    int* out_x,
    int* out_z);

/* Every zone of the presented window is on the GPU (true with no window). */
bool
trspk_zone_window_whole(struct TRSPK_ZoneTable const* table);

/* Every pending zone is on the GPU, and none is still receiving. */
bool
trspk_zone_pending_uploaded(struct TRSPK_ZoneTable const* table);

/* Bytes of GPU buffer the table holds: its zones' and its free list's. */
uint64_t
trspk_zone_gpu_bytes(
    struct TRSPK_ZoneTable const* table,
    uint32_t vertex_bytes);

/* ---- for trspk_bake.c alone ------------------------------------------------ */

/* A buffer no zone holds any more, written again from `ready_frame`: onto the
 * free list (the oldest there deleted when it is full). */
void
trspk_zone_buffer_release(
    struct TRSPK_Bake* bake,
    uint32_t buffer,
    uint32_t vertices,
    uint32_t ready_frame);

/* Zone `zone` out of the queue (baked, or dropped). */
void
trspk_zone_queue_remove(
    struct TRSPK_ZoneTable* table,
    uint32_t zone);

#endif

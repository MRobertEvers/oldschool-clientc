#ifndef TRSPK_ZONE_H
#define TRSPK_ZONE_H

/*
 * THE STATIC WORLD, AS ZONES (2026-12-13): how every retained renderer holds
 * view 0's static scenery, as RuneLite's GPU plugin keeps it. There is no
 * other way for it to reach a GPU renderer.
 *
 * Why. Telemetry from an iPhone (WebGL2, os241tfa) showed every scene rebuild
 * cost one 73-76 ms frame: the whole static world went to the renderer as ONE
 * batch, was reserved as one 60-80 MB CPU block, and all ~4 million vertices
 * were baked and uploaded again although consecutive scenes share about half
 * their tiles. A zone is 8 x 8 tiles on every level, named by its WORLD zone
 * coordinate (world tile >> 3); a 104-tile scene is a 13 x 13 window of them.
 * The command contract is render/torirs_render.h's (TORIRSRC_ZONE_BEGIN ..
 * TORIRSRC_WORLD_PRESENT); the scene's side is toridraw_scene.c's
 * (ToriDraw_SceneWorldBegin .. End, ToriDraw_SceneStageBegin .. the adoption).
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
 *   (ToriDraw_SceneStageSent) and every one is uploaded, the module says
 *   "prepared" (ToriDraw_SceneStageMarkPrepared), which the world job's swap
 *   waits for. A window presented before its zones are all up (a build in
 *   place: a blocking rebuild, the first build, a renderer switch, an editor
 *   load; a swap forced by its deadline; a GPU loss) takes the REPLACE PATH:
 *   no world is drawn and the app shows "Loading - please wait." until every
 *   zone of it is up (trspk_bake.h).
 *
 *   The after-frame step (trspk_bake_frame) bakes QUEUED zones -- those this
 *   frame's draws were held on first, then the presented window's, then the
 *   rest in arrival order -- while the frame's budget lasts (trspk_prep.h,
 *   or a vertex count when frame locked). The check is per zone, before it
 *   starts. Frame locked, a zone starts whenever any of the count is left and
 *   the last one runs over (what is baked when is still a function of the
 *   frame count). Unlocked, a zone's cost is estimated from its vertex count,
 *   so a zone that would overrun the slice waits for the next frame (one zone
 *   is always taken on a frame that has any budget at all, or a zone larger
 *   than a frame's whole budget would never be baked).
 *
 *   A draw of a record whose zone is not uploaded is HELD (trspk_bake_hold),
 *   and the zone is asked for first by the next bake. It is still PICKED:
 *   every lane runs the pick on the CPU model before it places it.
 *
 *   THE BUFFERS. A zone's buffer is made for a size class of its vertices
 *   (trspk_zone_class_vertices: four classes an octave, at most a fifth
 *   spare). A dropped zone's buffer goes to a FREE LIST and is reused, for a
 *   zone of its class, once the last frame that drew from it is
 *   TRSPK_BAKE_FRAMES_IN_FLIGHT frame steps old. A zone dropped after it
 *   left the presented window (the drops every present is followed by) is
 *   not released in the command: it is marked DROPPING -- never drawn, found
 *   or baked again -- and released over the next frame steps
 *   (trspk_zone_drops_release, TRSPK_ZONE_DROP_RECORDS records a step: a
 *   count, so frame locked it is the same frames every run). Released in the
 *   command, a window's hundred-odd drops and the lanes' per-record state of
 *   them were 1-3 ms of the present's frame on a desktop (WebGL2,
 *   2026-12-14). The free list holds no more
 *   than one presented window's buffer bytes (the next rebuild's need) and
 *   TRSPK_ZONE_FREE_MAX buffers; past either the oldest are deleted. A zone
 *   that finds no buffer of its class makes one and deletes free buffers no
 *   frame in flight reads, of at least as many bytes -- the free list is
 *   spent as the next window grows, so a rebuild holds the drawn window, the
 *   next one and little else. After TRSPK_BAKE_POOL_QUIET_FRAMES frame steps
 *   with no zone event the rest go, one a step.
 *
 *   Runtime changes do not go through zones: a door opening or a loc removed
 *   HIDES its record (trspk_zone_hide: every lane's MODEL_UNLOAD, ANIM_LOAD
 *   and retained bake) and the replacement is drawn on the retained
 *   per-element path.
 *
 *   REUSE. A rebuild sends only the zones the scene cannot keep; a zone of
 *   the next window the renderer already holds at the same coordinate is
 *   KEPT (ZONE_KEEP, trspk_zone_keep) when the scene's reuse rules allow it
 *   (toridraw_scene.c: RuneLite's way -- rules on what the two builds read,
 *   never a hash of what they made): no bake, no upload. A zone is named by
 *   its coordinate and a serial TAG (two of one coordinate are live until a
 *   present). Its records are found by the new scene's element ids:
 *
 *     - WORLD_CLEAR (view 0's static pool cleared, trspk_zone_world_clear)
 *       UNBINDS the drawn window's records: they name no element and are
 *       found by no draw and baked no more (hidden) -- their elements, and
 *       their models, are gone.
 *     - ZONE_KEEP re-binds them, record i to the i-th element it names
 *       (the scene keeps a zone only when its members match the records one
 *       for one, in order), with the new
 *       element's model (a GPU loss bakes the zone again from it). The new
 *       elements are as built, so the old hides go; the adoption's
 *       ANIM_LOADs and the loc changes carried over hide again after it. A
 *       record that names no element (removed or changed since its zone was
 *       sent) stays hidden. A record the new scene draws that was never
 *       baked (hidden before its zone's bake) bakes the zone again.
 *     - Whatever a lane keeps per zone record (the depth pass's face classes,
 *       a Post-TFA record's projector run, D3D9's triangle configs) is keyed
 *       by the RECORD (its index in the table, or the zone), never by
 *       element: it survives the re-binding untouched.
 *
 *   A kept zone is part of the window to come (pending) and begun last at its
 *   coordinate; the present draws it with the window's new zones. Zones the
 *   window does not keep are dropped after it.
 *
 *   Frame locked (trspk_bake.h), what is baked when is a count of vertices:
 *   the same zones are held, baked, uploaded and drawn on the same frames on
 *   every run. Nothing here reads a clock but the unlocked budget.
 *
 * WHAT A LANE DOES (the contract; WebGL2 is the worked example,
 * src/platform/platform_web_renderer_webgl2_core.c, es3_zone_*):
 *
 *   1. Init. trspk_bake_init with its TRSPK_BakeCaps (zone_format: the
 *      scratch's vertex) and ToriDraw_SceneSetStageSupported(scene, true).
 *
 *   2. Backend. buffer_create / buffer_delete (a zone's buffer is made with
 *      zone = true, of trspk_zone_class_vertices of its bake, at
 *      caps.vertex_bytes; zone = false is a retained-group page), and:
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
 *                      ZONE_DROP, a scene reset) or to be baked again (a kept
 *                      zone's, trspk_zone_keep): forget what was keyed by
 *                      them -- by record, never by element. The buffer is the
 *                      module's; do not delete it.
 *        zone_window   optional, telemetry: a window was presented ("present")
 *                      or became whole ("whole"), with its counts.
 *
 *   3. Events. ZONE_BEGIN -> trspk_zone_begin; BATCH3D_MODEL_ADD ->
 *      trspk_zone_add with the command's model, element, faces * 3 and its
 *      world_position (already zone-local), for a model that
 *      trspk_zone_record_fits; ZONE_END -> trspk_zone_end; ZONE_DROP ->
 *      trspk_zone_drop; ZONE_KEEP -> trspk_zone_keep; WORLD_PRESENT ->
 *      trspk_zone_present; WORLD_CLEAR -> trspk_zone_world_clear. Every
 *      runtime change of an element (MODEL_UNLOAD, ANIM_LOAD, a retained
 *      bake) calls trspk_zone_hide.
 *
 *   4. Draw. trspk_bake_hold first. Then the placement: trspk_zone_find gives
 *      the record a draw resolves to (a presented zone's, not hidden), or -1
 *      for the lane's other paths. Its binding is the ZONE's buffer
 *      (trspk_zone_get()->buffer), its indices are relative to that buffer
 *      (record->vertex_base, and a projector run's own base), and the draw
 *      adds trspk_zone_origin to every vertex (a constant attribute or
 *      uniform set when a zone's binding is bound, zero for every other
 *      binding; D3D9's fixed pipeline folds it into the world transform). One
 *      buffer per zone: a lane with a fixed binding table needs one binding
 *      per table slot (TRSPK_ZONE_CAP).
 *
 *   5. Frame. trspk_bake_frame after the frame: it bakes, uploads, reports
 *      prepared and ends the replace path. A GPU loss is trspk_bake_gpu_reset:
 *      every zone is baked again from its records (a zone keeps no CPU copy).
 *
 * The scene groups elements by zone itself (toridraw_scene.c, td_zone_*) and
 * decides each keep from the build facts the world builder publishes
 * (world_zone_facts.u.c).
 */

#include "trspk_triangles.h"
#include "trspk_vbo.h"

#include "toridraw_types.h"

#include <stdbool.h>
#include <stdint.h>

/* A zone's side in tiles, and in scene units (128 a tile). */
#define TRSPK_ZONE_TILES 8
#define TRSPK_ZONE_UNITS (TRSPK_ZONE_TILES * 128)
/* Live zones at once: the largest window a scene sends
 * (TORIDRAW_ZONE_WINDOW_MAX_SIDE squared: a 512-tile editor or offline load,
 * built in place) and room beside it; or the drawn and the pending 104-tile
 * windows a background rebuild holds (338). Each slot is one binding a lane
 * draws a zone's buffer through (twice, Post-TFA OSRS's projector), so a
 * lane's binding space is sized by it. The table's loops run to the highest
 * slot in use (TRSPK_ZoneTable::high), not to this. */
#define TRSPK_ZONE_CAP 4352u
/* Dropped buffers kept for reuse at most, by count; the bytes are held to one
 * presented window's (TRSPK_ZoneTable::free_vertices_cap). */
#define TRSPK_ZONE_FREE_MAX 256u
/* Records of dropping zones released a frame step at most (and at least one
 * zone): a window's drops go in a few frames. */
#define TRSPK_ZONE_DROP_RECORDS 2048u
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
    /* Which zone of its coordinate it is: the scene's serial tag. */
    uint32_t tag;
    /* Begun or kept since the last WORLD_PRESENT: part of the window to
     * come. */
    bool pending;
    /* Kept (trspk_zone_keep) since the last WORLD_PRESENT. */
    bool kept;
    /* Drawn: in the presented window. */
    bool presented;
    /* A draw was held on it since the last bake: it is baked first. */
    bool wanted;
    /* Dropped (ZONE_DROP) after it left the presented window: drawn no more,
     * its records name no element, and it is released -- records, the
     * lane's state of them, its buffer onto the free list -- a few a frame
     * by trspk_zone_drops_release (THE BUFFERS). */
    bool dropping;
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
    /* Of them, those begun since the previous present (sent for it), and
     * those kept for it (ZONE_KEEP) and the bytes their buffers hold. */
    uint32_t fresh;
    uint32_t kept;
    uint64_t kept_bytes;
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
    /* One past the highest slot that is not free: every loop over the
     * zones stops here. */
    uint32_t high;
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
    /* Zones dropping (TRSPK_Zone::dropping), oldest first, and the frame
     * step of the last drop: none is released in the step that dropped it
     * (the present's frame), only from the next. */
    uint32_t drops[TRSPK_ZONE_CAP];
    uint32_t drop_count;
    uint32_t drop_frame;
    /* A draw held on a queued zone since the last bake (some zone's wanted
     * is set): the bake looks for it first. */
    bool any_wanted;
    uint32_t serial;
    /* Dropped buffers, oldest first, and the vertices they hold. */
    struct TRSPK_ZoneBuffer free_buffers[TRSPK_ZONE_FREE_MAX];
    uint32_t free_count;
    uint64_t free_vertices;
    /* The most the free list may hold: the buffer vertices of the last
     * window that became whole (0 before one has: nothing is kept). */
    uint64_t free_vertices_cap;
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
    /* Counts, for the profile and the tests: zones baked, buffers made,
     * reused and deleted, bytes uploaded, and the most buffer vertices the
     * table ever held at once (its zones' and its free list's). */
    uint32_t zones_baked;
    /* Kept zones baked again (a record never baked: trspk_zone_keep). */
    uint32_t zones_requeued;
    uint32_t buffers_made;
    uint32_t buffers_reused;
    uint32_t buffers_deleted;
    uint64_t bytes_uploaded;
    uint64_t buffer_vertices;
    uint64_t buffer_vertices_high;
};

struct TRSPK_Bake;

/* The table (trspk_bake_init makes it; its scratch is in `format`, the lane's
 * world vertex). */
struct TRSPK_ZoneTable*
trspk_zone_table_new(enum TRSPK_VertexFormat format);

void
trspk_zone_table_free(struct TRSPK_ZoneTable* table);

/* The vertices a buffer is made with to hold `vertices`: the next of 2^k,
 * 1.25, 1.5 and 1.75 x 2^k, at least TRSPK_ZONE_CLASS_MIN. A dropped buffer
 * is reused for a zone of the same class. */
uint32_t
trspk_zone_class_vertices(uint32_t vertices);

/* An add with a model of `face_count` faces is a zone record on every lane:
 * one at all, and one placed whole in a page of the scratch. */
static inline bool
trspk_zone_record_fits(int face_count)
{
    return face_count > 0 && (uint32_t)face_count <= TRSPK_POSE_MAX_VERTICES / 3u;
}

/* ---- the commands (render/torirs_render.h) ------------------------------ */

void
trspk_zone_begin(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    uint32_t tag);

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
    uint32_t tag);

/* Every zone, pending and presented (a scene reset). */
void
trspk_zone_drop_all(struct TRSPK_Bake* bake);

/* ZONE_KEEP: zone (zone_x, zone_z, tag), which the renderer holds, is the
 * window to come's; its records re-bound to the elements `keep` names
 * (render/torirs_render.h). */
void
trspk_zone_keep(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    uint32_t tag,
    const struct ToriDraw_ZoneKeepEntry* keep,
    int keep_count);

/* WORLD_CLEAR: with `scene_reset` every zone goes (trspk_zone_drop_all);
 * without, the drawn window's records are unbound from the elements cleared
 * (they await a ZONE_KEEP or a ZONE_DROP). */
void
trspk_zone_world_clear(
    struct TRSPK_Bake* bake,
    bool scene_reset);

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

/* A zone of the presented window is live (the black-world watch: something
 * is meant to be drawn). */
bool
trspk_zone_any_presented(struct TRSPK_ZoneTable const* table);

/* Bytes of GPU buffer the table holds: its zones' and its free list's. */
uint64_t
trspk_zone_gpu_bytes(
    struct TRSPK_ZoneTable const* table,
    uint32_t vertex_bytes);

/* Bytes the zones' bakes filled (not their buffers' size classes): what the
 * job's stage estimate is counted in. */
uint64_t
trspk_zone_filled_bytes(
    struct TRSPK_ZoneTable const* table,
    uint32_t vertex_bytes);

/* ---- for trspk_bake.c alone ------------------------------------------------ */

/* A buffer for `vertices` (a size class): a free one of the class no frame
 * in flight reads, or a new one -- for which free buffers no frame reads, of
 * as many bytes, are deleted. 0: the GPU refused. */
uint32_t
trspk_zone_buffer_take(
    struct TRSPK_Bake* bake,
    uint32_t vertices);

/* A buffer no zone holds any more, written again from `ready_frame`: onto the
 * free list (the oldest there deleted past its count or bytes). */
void
trspk_zone_buffer_release(
    struct TRSPK_Bake* bake,
    uint32_t buffer,
    uint32_t vertices,
    uint32_t ready_frame);

/* The presented window is whole: the free list is held to its buffers'
 * vertices (free_vertices_cap), the next rebuild's need. */
void
trspk_zone_free_cap_window(struct TRSPK_Bake* bake);

/* The free list held to its cap (free_vertices_cap, TRSPK_ZONE_FREE_MAX),
 * the oldest deleted first; with `quiet`, one more no frame reads. */
void
trspk_zone_free_trim(
    struct TRSPK_Bake* bake,
    bool quiet);

/* Dropping zones released, oldest first, until `record_budget` records went
 * (at least one zone, when any is dropping). Returns the zones left. */
uint32_t
trspk_zone_drops_release(
    struct TRSPK_Bake* bake,
    uint32_t record_budget);

/* Zone `zone` out of the queue (baked, or dropped). */
void
trspk_zone_queue_remove(
    struct TRSPK_ZoneTable* table,
    uint32_t zone);

#endif

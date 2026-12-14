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
 *   is ever written into a buffer that has been drawn -- a zone's buffer is
 *   new, or a free one no frame in flight reads (THE BUFFERS), and the zone
 *   is drawn only once its one upload is done.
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
 *   THE CHUNKED BAKE. The after-frame step (trspk_bake_frame) bakes QUEUED
 *   zones -- those this frame's draws were held on first, then the presented
 *   window's, then the rest in arrival order -- while the frame's budget
 *   lasts (trspk_prep.h, or a vertex count when frame locked), a RECORD at a
 *   time. One zone is under way at a time (TRSPK_ZoneTable::baking): its
 *   records go into the scratch one after another, and a zone the budget
 *   stops part way keeps its scratch and is carried on first the next frame.
 *   When its last record is baked the zone takes a buffer and is sent with
 *   ONE upload; until then it is QUEUED, held and never drawn. Frame locked,
 *   a zone starts whenever any of the count is left, and the frame's last
 *   zone runs over it by at most TRSPK_BAKE_LOCKED_OVERRUN_VERTICES (a zone
 *   that ends within that is baked as when a zone was never split; the rest
 *   of a longer one waits for the next frame): what is baked when is a
 *   function of the counts. Unlocked, the frame's first record is always
 *   baked, and each next one only when its time, estimated from the measured
 *   rate (the clock read every TRSPK_BAKE_CLOCK_VERTICES), fits before the
 *   deadline: one large zone no longer costs its whole bake in one frame. A
 *   bake under way is given up when its zone is dropped (the lane hears
 *   zone_dropped), kept (zone_dropped, then baked again from its first record
 *   against the new scene's ids) or lost to a GPU reset (baked again from
 *   its first record); a refused buffer or upload keeps the baked scratch and
 *   asks only the upload again.
 *
 *   A draw of a record whose zone is not uploaded is HELD (trspk_bake_hold),
 *   and the zone is asked for first by the next bake. It is still PICKED:
 *   every lane runs the pick on the CPU model before it places it.
 *
 *   THE BUFFERS. A zone's buffer is made for a size class of its vertices
 *   (trspk_zone_class_vertices: four classes an octave, at most a fifth
 *   spare). A dropped zone's buffer goes to a FREE LIST and is reused once
 *   the last frame that drew from it is TRSPK_BAKE_FRAMES_IN_FLIGHT frame
 *   steps old: by a zone of its class, or -- none of that class being free
 *   -- of up to TRSPK_ZONE_CLASS_UP classes smaller (at most a quarter more
 *   spare). Making a buffer (glBufferData, CreateVertexBuffer, and the check
 *   after it) was the larger part of a rebuild's renderer cost on a slow
 *   device: 225 ms over six rebuilds at 4x CPU throttle (WebGL2,
 *   2026-12-14). A zone dropped after it
 *   left the presented window (the drops every present is followed by) is
 *   not released in the command: it is marked DROPPING -- never drawn, found
 *   or baked again -- and released over the next frame steps
 *   (trspk_zone_drops_release, TRSPK_ZONE_DROP_RECORDS records a step: a
 *   count, so frame locked it is the same frames every run). Released in the
 *   command, a window's hundred-odd drops and the lanes' per-record state of
 *   them were 1-3 ms of the present's frame on a desktop (WebGL2,
 *   2026-12-14). The free list KEEPS what the next rebuild needs, across any
 *   quiet period: its cap (free_vertices_cap, set at each present) is the
 *   larger of the buffer vertices the last two windows took -- a walk
 *   rebuild's new zones -- and at most TRSPK_ZONE_FREE_KEEP_VERTICES
 *   (TRSPK_ZONE_FREE_KEEP_VERTICES_LOW in low memory mode), and
 *   TRSPK_ZONE_FREE_MAX buffers; past either the oldest are deleted. A zone
 *   that finds no free buffer makes one and leaves the free list alone,
 *   unless the zones' buffers would pass the lane's GPU cap
 *   (caps.gpu_world_cap_bytes): then free buffers no frame reads go first;
 *   and while the presented window has holes (a build in place, a window
 *   presented before it was up) free buffers no frame reads, of as many
 *   vertices, go first on every lane: a build in place is paid for out of
 *   the free list, which neither survives nor grows across it (D3D9 and GL3
 *   have no GPU cap). So a rebuild holds the drawn window, the next one and
 *   the free list's cap at most, and at rest the drawn window and the cap. The first
 *   rebuild after a build in place (a login, a teleport) has had no drops:
 *   once the zones are quiet for TRSPK_ZONE_PREMADE_QUIET_FRAMES with no
 *   stage, idle frame steps that baked nothing make ONE buffer each onto the
 *   free list (trspk_zone_premade_step), of the classes of the presented
 *   window's zones in turn, up to the cap: frame steps and counts, so frame
 *   locked it is the same frames every run. After
 *   TRSPK_ZONE_IDLE_RELEASE_FRAMES frame steps with no zone event the free
 *   list goes, one buffer a step, and nothing is made ahead again until the
 *   next zone event: a player idle for long gives the memory back, and the
 *   next rebuild makes its buffers again.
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
 * HOW A LANE CONVERTS (what a lane implements; the rest is this module's,
 * trspk_bake.c's and trspk_zone_lane.h's). The ES3 twins (WebGL2, Android
 * GLES3) share their back end, es3/es3_zone.u.c, and the ES2 twins (WebGL1,
 * GLES2) es2/es2_zone.u.c; GL3 and D3D9 keep theirs in their cores.
 *
 *   1. Init. trspk_bake_init with its TRSPK_BakeCaps (zone_format: the
 *      scratch's vertex; vertex_bytes; low_memory: the player's toggle;
 *      gpu_world_cap_bytes when the world is held only on the GPU) and
 *      ToriDraw_SceneSetStageSupported(scene, true).
 *
 *   2. Backend (TRSPK_BakeBackend), the lane's GL or D3D calls only:
 *        buffer_create make a buffer of `vertices` (a size class) of its
 *                      zone vertex (zone = true; zone = false is a
 *                      retained-group page), contents undefined; 0 when the
 *                      GPU refused. The module decides WHEN: a zone's buffer
 *                      is made only when the free list has none that fits
 *                      (THE BUFFERS). A lane whose buffer is several GPU
 *                      names keeps them in a TRSPK_Slots table and gives the
 *                      slot's name (GL3: buffer + vertex arrays; D3D9: vertex
 *                      buffer + triangle configs).
 *        buffer_delete delete one.
 *        zone_bake     bake ONE record `record` of zone `zone` into the
 *                      scratch `vbo` at `vertex_base`, at
 *                      trspk_zone_record()->position (zone-local). It may
 *                      append after the record (Post-TFA OSRS appends its
 *                      projector run with trspk_os241_place_projector_run).
 *                      A zone's records may be baked over several frames
 *                      (THE CHUNKED BAKE): the scratch and its triangles
 *                      keep what earlier records wrote, so the hook keeps no
 *                      state between records but what it keys by the record
 *                      (the depth path's material class, the projector run's
 *                      place, in ZONE terms: binding = the zone's, base = the
 *                      record's vertex_base). ES2's 64K pages hold: the
 *                      module places each record whole inside one page.
 *        zone_upload   send the scratch's [0, vertices) into `buffer` at
 *                      offset 0 (the runs of trspk_vbo_run: a page at most
 *                      each), once, when the zone's last record is baked;
 *                      D3D9 copies the scratch triangles' draw configs
 *                      beside it here. False when the GPU refused: the
 *                      module keeps the baked scratch and asks again on a
 *                      later frame.
 *        zone_dropped  optional: zone `zone`'s records are about to go (a
 *                      ZONE_DROP, a scene reset), to be baked again (a kept
 *                      zone's, trspk_zone_keep), or a bake of them part way
 *                      is given up: forget what was keyed by them -- by
 *                      record, never by element. The buffer is the module's;
 *                      do not delete it.
 *        zone_window   optional, telemetry: a window was presented
 *                      ("present") or became whole ("whole"), with its
 *                      counts; trspk_zone_window_json / _text format it, and
 *                      trspk_zone_stage_summary / _json say a prepared stage
 *                      (stage_prepared).
 *
 *   3. Events. ZONE_BEGIN / _END / _DROP / _KEEP and WORLD_PRESENT ->
 *      trspk_zone_command; BATCH3D_MODEL_ADD -> trspk_zone_add_batch with the
 *      model's face count (trspk_toridraw_face_count; an add that is no
 *      record is the lane's other paths'); WORLD_CLEAR ->
 *      trspk_zone_world_clear. Every runtime change of an element
 *      (MODEL_UNLOAD, ANIM_LOAD, a retained bake) calls trspk_zone_hide.
 *
 *   4. Draw. trspk_bake_hold first. Then trspk_zone_place gives the record a
 *      draw resolves to (a presented zone's, up, not hidden) with its zone,
 *      vertex_base and vertex_count, or false for the lane's other paths. Its
 *      binding is the lane's zone base + the zone (the buffer:
 *      trspk_zone_get()->buffer), its indices are relative to that buffer
 *      (vertex_base, and a projector run's own base), and the draw adds the
 *      zone's origin to every vertex: trspk_zone_origin_next says when it
 *      changed for a draw from a zone's binding (TRSPK_ZONE_CAP for any
 *      other binding: zero), and the lane sends it (a constant attribute or
 *      a uniform; D3D9's fixed pipeline folds trspk_zone_origin into the
 *      world transform). One buffer per zone: a lane with a fixed binding
 *      table needs one binding per table slot (TRSPK_ZONE_CAP).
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
/* Free buffers kept for reuse at most, by count; their bytes are held to
 * TRSPK_ZoneTable::free_vertices_cap (THE BUFFERS). */
#define TRSPK_ZONE_FREE_MAX 512u
/* The most the free list keeps, in buffer vertices: about a third of what one
 * walk rebuild sends (the rec2 recording's five walk rebuilds took 2.9-3.8 M
 * vertices of new zones' buffers, size classes included, 2026-12-14) -- 16
 * MiB at WebGL2's 16 bytes, 24 MiB at D3D9's 24 -- and in low memory mode
 * (the player's toggle, TRSPK_BakeCaps::low_memory) 10 MiB at 16 bytes. The
 * list is what a player at rest holds beyond the drawn window: at 4 M (64 MiB)
 * the pool, filled at rest by the buffers made ahead, put 52 MB on WebGL2's
 * resting GPU buffers (89-93 -> 141-145 MB) and D3D9's blocking peak went 161
 * -> 290 MB, for no clear gain in a slow device's stage frames (2026-12-14).
 * The cap in use is the lower of this and what the last two windows took
 * (TRSPK_ZoneTable::need_vertices). */
#define TRSPK_ZONE_FREE_KEEP_VERTICES (1u << 20)
#define TRSPK_ZONE_FREE_KEEP_VERTICES_LOW (5u << 17)
/* A zone with no free buffer of its class takes one of a class at most this
 * many classes larger (at most 1.25 x its class: a quarter spare on top of
 * the class's own fifth) before a new buffer is made. */
#define TRSPK_ZONE_CLASS_UP 1u
/* Frame steps with no zone event after which the free list goes, one buffer a
 * step: 10 minutes at 60 Hz, 5 at 120. A rebuild after that pays for its
 * buffers again; a player standing still gives the memory back. */
#define TRSPK_ZONE_IDLE_RELEASE_FRAMES 36000u
/* Frame steps with no zone event before idle frames make buffers ahead for
 * the next rebuild (trspk_zone_premade_step), one a step: the first rebuild
 * after a build in place (a login, a teleport) finds a free list too. */
#define TRSPK_ZONE_PREMADE_QUIET_FRAMES 120u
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
    /* Over the same span: buffers the zones took -- made new, taken off the
     * free list at their class, or a class up (TRSPK_ZONE_CLASS_UP) -- the
     * buffers made ahead onto the free list in idle frames (premade), and
     * bakes that spanned more than one frame step (chunked). */
    uint32_t buffers_made;
    uint32_t buffers_reused;
    uint32_t buffers_reused_up;
    uint32_t buffers_premade;
    uint32_t chunked;
};

/* The table's running counts a window's stats are the difference of. */
struct TRSPK_ZoneCounts
{
    uint32_t buffers_made;
    uint32_t buffers_reused;
    uint32_t buffers_reused_up;
    uint32_t buffers_premade;
    uint32_t chunked;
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
    /* The most the free list may hold: the lower of the keep vertices
     * (TRSPK_ZONE_FREE_KEEP_VERTICES, _LOW) and the larger of need_vertices
     * (the keep vertices until two windows were measured). */
    uint64_t free_vertices_cap;
    /* Buffer vertices the zones took (made or reused) between the last two
     * presents and since the last one: what a rebuild needs. */
    uint64_t need_vertices[2];
    uint64_t taken_vertices;
    /* THE CHUNKED BAKE (trspk_bake.c): the zone whose bake is under way
     * (TRSPK_ZONE_CAP none) -- its records [0, baking_next) are in the
     * scratch; baking_next == record_count: baked, its upload due -- and the
     * frame step it started on. */
    uint32_t baking;
    uint32_t baking_next;
    uint32_t baking_frame;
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
    /* The running counts when the last window line was said (a present, or
     * its window becoming whole): the next line's are the difference. */
    struct TRSPK_ZoneCounts counts_mark;
    /* The presented zone whose class the next premade buffer copies
     * (trspk_zone_premade_step). */
    uint32_t premade_cursor;
    /* Presents so far: a lane's cached zone origin is stale when it differs
     * (trspk_zone_origin_changed). */
    uint32_t present_serial;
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
    /* Of the reused, those of a larger class than the zone's; and buffers
     * made ahead in idle frames (trspk_zone_premade_step). */
    uint32_t buffers_reused_up;
    uint32_t buffers_premade;
    uint32_t buffers_deleted;
    /* Bakes that spanned more than one frame step, and bakes given up part
     * way (their zone dropped, kept or lost to a GPU reset). */
    uint32_t zones_chunked;
    uint32_t bakes_abandoned;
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

/* A buffer for `vertices` (a size class): a free one no frame in flight
 * reads, of the class or up to TRSPK_ZONE_CLASS_UP classes larger, or a new
 * one (free buffers go first only past the lane's GPU cap, or while the
 * presented window has holes: as many vertices of them). *out_vertices:
 * the class it was made for. 0: the GPU refused. */
uint32_t
trspk_zone_buffer_take(
    struct TRSPK_Bake* bake,
    uint32_t vertices,
    uint32_t* out_vertices);

/* A buffer no zone holds any more, written again from `ready_frame`: onto the
 * free list, which is held to its cap (the oldest deleted past its count or
 * bytes). */
void
trspk_zone_buffer_release(
    struct TRSPK_Bake* bake,
    uint32_t buffer,
    uint32_t vertices,
    uint32_t ready_frame);

/* At a present: the free list's cap from what the last two windows took
 * (need_vertices), at most the keep vertices; the list held to it. */
void
trspk_zone_free_cap_update(struct TRSPK_Bake* bake);

/* The free list held to its cap (free_vertices_cap, TRSPK_ZONE_FREE_MAX),
 * the oldest deleted first; with `idle`, one more no frame reads. */
void
trspk_zone_free_trim(
    struct TRSPK_Bake* bake,
    bool idle);

/* Zone `zone`'s bake under way, if it is, given up (the caller tells the
 * lane: backend.zone_dropped). */
void
trspk_zone_bake_forget(
    struct TRSPK_ZoneTable* table,
    uint32_t zone);

/* A window's buffers and chunked bakes since the last window line, into
 * `stats`, and the mark moved to now. */
void
trspk_zone_counts_take(
    struct TRSPK_ZoneTable* table,
    struct TRSPK_ZoneWindowStats* stats);

/* An idle frame step (no stage, the presented window whole, nothing queued,
 * baking or dropping, the zones quiet for TRSPK_ZONE_PREMADE_QUIET_FRAMES
 * and not yet idle for long): one buffer made onto the free list, of the
 * class of the next presented zone in turn, while the free list is under its
 * cap (and the lane's GPU cap allows). True when one was made. */
bool
trspk_zone_premade_step(struct TRSPK_Bake* bake);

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

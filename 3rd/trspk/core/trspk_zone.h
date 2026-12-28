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
 * (ToriDraw_SceneWorldBegin .. End; THE STREAM, toridraw_scene.h).
 *
 * THE RULES
 *
 *   A zone is immutable. It is cut into PARTS: whole records, those of a tile
 *   together, as many as TRSPK_ZONE_PART_BYTES holds, and each is baked once, into a small
 *   CPU scratch block that is reused for the next, and sent once, whole, into a
 *   GPU buffer of its own, which is never written again. "No write into a
 *   buffer a frame may be drawing from" (trspk_bake.h) is structural here:
 *   nothing is ever written into a buffer that has been drawn -- a part's
 *   buffer is new, or a free one no frame in flight reads (GPU MEMORY), and the
 *   zone is drawn only once its last part is up. A part is the unit of a frame's
 *   work: a zone of the busiest places is 4.5 MB, 2 ms in one call; a second
 *   write into one buffer waits for the first to have reached the GPU (Apple's
 *   GL, 50 to 500 ms). What the draws of 700 parts cost a frame against those of
 *   230 zones is in trspk_zone.c (trspk_zone_cut_order).
 *
 *   Vertices are ZONE-LOCAL: a record is baked at its position relative to
 *   its zone's origin (the zone's south-west corner), and placed at draw time
 *   at the zone's origin less the presented window's base
 *   (trspk_zone_origin). Moving the scene base rewrites no vertex.
 *
 *   Zones outside the presented window are not drawn. A build in place (a
 *   blocking rebuild, a renderer switch, an editor load) sends its window's
 *   zones and presents it at once: until every one is up it takes the REPLACE
 *   PATH, as a GPU loss does: no world is drawn and the app shows "Loading -
 *   please wait." (trspk_bake.h). A stream presents its window first, and its
 *   zones JOIN it one at a time: each is no hole in the window, and is drawn
 *   once it is up and the scene shows it (ToriDraw_SceneStreamZoneUp).
 *
 *   WHO DECIDES. The game, by core/trspk_host.h: which part is baked, given a
 *   buffer and sent next (src/worldstream). A zone it has asked the parts of is
 *   its own (TRSPK_Zone::hosted). Every other is the host step's:
 *
 *   THE CHUNKED BAKE. The host's step (trspk_bake_host_step) bakes the
 *   presented window's QUEUED zones -- those this frame's draws were held on
 *   first, then in arrival order -- as the frame's ledger allows
 *   (ledger/ledger.h), a RECORD at a time. One part is under way at a time
 *   (TRSPK_ZoneTable::baking, baking_part): its records go into the scratch one
 *   after another, then it takes a buffer and the scratch is sent into it. Each
 *   of those is asked for, and a part stopped on the way keeps its scratch and
 *   is carried on first the next frame; until its last part is up the zone is
 *   QUEUED, held and never drawn. Frame locked, a zone starts whenever any of
 *   the frame's vertices are left, and the frame's last zone runs over them by
 *   at most TRSPK_BAKE_LOCKED_OVERRUN_VERTICES: what is baked when is a
 *   function of the counts. A bake under way is given up when its zone goes
 *   (the lane hears zone_dropped), is kept (zone_dropped, then baked again from
 *   its first record against the new scene's ids) or lost to a GPU reset (baked
 *   again from its first record); a refused buffer or upload keeps the baked
 *   scratch and asks only that again.
 *
 *   A draw of a record whose zone is not uploaded is HELD (trspk_bake_hold),
 *   and the zone is asked for first by the next bake. It is still PICKED:
 *   every lane runs the pick on the CPU model before it places it.
 *
 *   GPU MEMORY. A zone is BOUND from its ZONE_BEGIN or ZONE_KEEP to its
 *   ZONE_UNBIND or ZONE_DROP: the game has elements for it -- it is drawn, or on
 *   its way, or stands in for a newer one. A bound zone is never evicted.
 *     Unbound, it is HELD: its records name no element and no draw finds them,
 *   its buffers and what the lane keyed by its records stay, until a part needs
 *   the room. Asked for again before that (trspk_zone_claim), a ZONE_KEEP of its
 *   tag draws it again, with nothing baked or sent. DROPPED -- its content is not
 *   what is there any more, or a newer zone of its place was begun -- it is
 *   released over the next frame steps (trspk_zone_drops_release,
 *   TRSPK_ZONE_DROP_RECORDS records a step: a window's hundred-odd drops were
 *   1-3 ms of the present's frame, WebGL2, 2026-12-14).
 *     A buffer is made for a size class of its vertices
 *   (trspk_zone_class_vertices: four classes an octave, at most a fifth spare),
 *   and goes to a FREE LIST with its zone. A part takes a free buffer that no
 *   frame in flight reads (the last frame that drew from it is
 *   TRSPK_BAKE_FRAMES_IN_FLIGHT frame steps old): of its class, or up to
 *   TRSPK_ZONE_CLASS_UP classes larger. Making one (glBufferData,
 *   CreateVertexBuffer, and the check after it) was the larger part of a
 *   rebuild's renderer cost on a slow device: 225 ms over six rebuilds at 4x CPU
 *   throttle (WebGL2, 2026-12-14).
 *     THE BUDGET (trspk_zone_budget_bytes) is one picture -- what is drawn now, or
 *   was at the last present, whichever is larger -- and what may be ahead or
 *   held beside it (TRSPK_BakeCaps::ahead_bytes), under the lane's cap if it has
 *   one. A new buffer that would pass it is made room for first: a free buffer
 *   of another class goes, else the held zone farthest from the player
 *   (trspk_host_player), dropped ones before all; and it is looked again. Only
 *   when nothing is left that may go is the budget passed: by what is bound and
 *   what frames in flight read. What is over it when a picture became smaller
 *   goes as the frames have room.
 *     After TRSPK_ZONE_IDLE_RELEASE_FRAMES frame steps with no zone event what is
 *   free or held goes, one a step: a player idle for long gives the memory
 *   back.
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
 *       elements are as built, so the old hides go; the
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
 *   window does not keep are dropped or unbound after it. A zone whose elements
 *   go on over a present needs no command: the present moves its origin. Two
 *   bound zones of one coordinate are both found: the scene draws the elements
 *   of the one it shows.
 *
 *   Frame locked (trspk_bake.h), what is baked when is a count of vertices:
 *   the same zones are held, baked, uploaded and drawn on the same frames on
 *   every run. Nothing here reads a clock.
 *
 * HOW A LANE CONVERTS (what a lane implements; the rest is this module's,
 * trspk_bake.c's and trspk_zone_lane.h's). The ES3 twins (WebGL2, Android
 * GLES3) share their back end, es3/es3_zone.u.c, and the ES2 twins (WebGL1,
 * GLES2) es2/es2_zone.u.c; GL3 and D3D9 keep theirs in their cores.
 *
 *   1. Init. trspk_bake_init with its TRSPK_BakeCaps (zone_format: the
 *      scratch's vertex; vertex_bytes; low_memory: the player's toggle;
 *      gpu_world_cap_bytes when the world is held only on the GPU) and
 *      ToriDraw_SceneSetRetained(scene, true).
 *
 *   2. Backend (TRSPK_BakeBackend), the lane's GL or D3D calls only:
 *        buffer_create make a buffer of `vertices` (a size class) of its
 *                      zone vertex (zone = true; zone = false is a
 *                      retained-group page), contents undefined; 0 when the
 *                      GPU refused. The module decides WHEN (GPU MEMORY). A lane whose buffer is several GPU
 *                      names keeps them in a TRSPK_Slots table and gives the
 *                      slot's name (GL3: buffer + vertex arrays; D3D9: vertex
 *                      buffer + triangle configs).
 *        buffer_delete delete one.
 *        zone_bake     bake ONE record `record` of part `part` into the
 *                      scratch `vbo` at `vertex_base`, at
 *                      trspk_zone_record()->position (zone-local). It may
 *                      append after the record (Post-TFA OSRS appends its
 *                      projector run with trspk_os241_place_projector_run).
 *                      A part's records may be baked over several frames
 *                      (THE CHUNKED BAKE): the scratch and its triangles
 *                      keep what earlier records wrote, so the hook keeps no
 *                      state between records but what it keys by the record
 *                      (the depth path's material class, the projector run's
 *                      place, in the PART's terms: binding = its, base = the
 *                      record's vertex_base). ES2's 64K pages hold: the
 *                      module places each record whole inside one page.
 *        zone_upload   send the scratch, whole ([first, end) is all of it), into
 *                      `buffer` at the same place (the runs of trspk_vbo_run: a
 *                      page at most each), once the part's last record is
 *                      baked; D3D9 copies the scratch triangles' draw configs
 *                      beside it. False when the GPU refused: the module keeps
 *                      the baked scratch and sends it again on a later frame.
 *        zone_dropped  optional: zone `zone`'s records are about to go (a
 *                      ZONE_DROP, a scene reset), to be baked again (a kept
 *                      zone's, trspk_zone_keep), or a bake of them part way
 *                      is given up: forget what was keyed by them -- by
 *                      record, never by element. The buffer is the module's;
 *                      do not delete it.
 *        zone_unbound  optional: zone `zone`'s elements go and its records
 *                      stay: forget what was keyed by element.
 *        poses_moved   the retained group's poses go (THE ANCHOR): the pose
 *                      table and the group's arena, as at a WORLD_CLEAR, but
 *                      not the announced tracks.
 *        zone_window   optional, telemetry: a window was presented
 *                      ("present") or became whole ("whole"), with its
 *                      counts; trspk_zone_window_json / _text format it.
 *
 *   3. Events. ZONE_BEGIN / _END / _DROP / _UNBIND / _KEEP and WORLD_PRESENT ->
 *      trspk_zone_command; BATCH3D_MODEL_ADD -> trspk_zone_add_batch with the
 *      model's face count (trspk_toridraw_face_count; an add that is no
 *      record is the lane's other paths'); WORLD_CLEAR ->
 *      trspk_zone_world_clear. Every runtime change of an element
 *      (MODEL_UNLOAD, ANIM_LOAD, a retained bake) calls trspk_zone_hide.
 *
 *   4. Draw. trspk_bake_hold first. Then trspk_zone_place gives the record a
 *      draw resolves to (a presented zone's, up, not hidden) with its part,
 *      vertex_base and vertex_count, or false for the lane's other paths. Its
 *      binding is the lane's zone base + the part (the buffer:
 *      trspk_zone_part()->buffer), its indices are relative to that buffer
 *      (vertex_base, and a projector run's own base), and the draw adds the
 *      zone's origin to every vertex: trspk_zone_origin_next says when it
 *      changed for a draw from a part's binding (TRSPK_PART_NONE for any
 *      other binding: zero), and the lane sends it (a constant attribute or
 *      a uniform; D3D9's fixed pipeline folds trspk_zone_origin into the
 *      world transform). A buffer a part: a lane's binding space
 *      needs one a part (TRSPK_PART_CAP).
 *
 *   5. Frame. trspk_bake_drawn when the frame is drawn; the host's step after
 *      it bakes, uploads and ends the replace path. A GPU loss is trspk_bake_gpu_reset:
 *      every zone is baked again from its records (a zone keeps no CPU copy).
 *
 * The scene groups elements by zone itself (toridraw_scene.c, td_zone_*) and
 * decides each keep from the build facts the world builder publishes
 * (world_zone_facts.u.c).
 */

#include "trspk_host.h"
#include "trspk_triangles.h"
#include "trspk_vbo.h"

#include "toridraw_types.h"

#include <stdbool.h>
#include <stdint.h>

/* A zone's side in tiles, and in scene units (128 a tile). */
#define TRSPK_ZONE_TILES 8
#define TRSPK_ZONE_UNITS (TRSPK_ZONE_TILES * 128)
/* Zones at once: the largest window a scene sends
 * (TORIDRAW_ZONE_WINDOW_MAX_SIDE squared: a 512-tile editor or offline load,
 * built in place) and room beside it for what is held. The table's loops run
 * to the highest slot in use (TRSPK_ZoneTable::high), not to this. */
#define TRSPK_ZONE_CAP 4352u
/* The parts of them: a buffer and a binding each (twice, Post-TFA OSRS's
 * projector), so a lane's binding space is sized by it: four a zone. */
#define TRSPK_PART_CAP 16384u
/* No part; and the retained group's own "part", placed by its anchor. */
#define TRSPK_PART_NONE TRSPK_PART_CAP
#define TRSPK_PART_RETAINED (TRSPK_PART_CAP + 1u)
/* How far the window may be from the retained group's anchor, in zones along an
 * axis, its far edge included: a retained vertex is 16 bits on ES2 and ES3, 32
 * zones of 1,024 units a side, less what a model reaches over its tile. */
#define TRSPK_ANCHOR_ZONES 28
/* What a part is cut to: as many whole records as this holds. */
#define TRSPK_ZONE_PART_BYTES (128u * 1024u)
/* The GPU bytes the zones may take beyond one picture, unless the lane says
 * another (TRSPK_BakeCaps::ahead_bytes): what is on its way and what is held
 * for walking back. Walking 8 tiles out and back finds every zone again with 16
 * MiB (worldstream/test/worldstream_sim.c). The second in low memory mode (the
 * player's toggle, TRSPK_BakeCaps::low_memory). */
#define TRSPK_ZONE_AHEAD_BYTES (16u << 20)
#define TRSPK_ZONE_AHEAD_BYTES_LOW (10u << 20)
/* A part with no free buffer of its class takes one of a class at most this
 * many classes larger (at most 1.25 x its class: a quarter spare on top of
 * the class's own fifth) before a new buffer is made. */
#define TRSPK_ZONE_CLASS_UP 1u
/* Frame steps with no zone event after which what no zone in use holds goes, a
 * buffer or a held zone a step: 10 minutes at 60 Hz, 5 at 120. A rebuild after
 * that pays for its buffers again; a player standing still gives the memory
 * back. */
#define TRSPK_ZONE_IDLE_RELEASE_FRAMES 36000u
/* Records of dropping zones released a frame step at most (and at least one
 * zone): a window's drops go in a few frames. */
#define TRSPK_ZONE_DROP_RECORDS 2048u
/* The smallest buffer size class, in vertices. */
#define TRSPK_ZONE_CLASS_MIN 1024u

enum TRSPK_ZoneState
{
    TRSPK_ZONE_FREE = 0,
    TRSPK_ZONE_RECEIVING, /* ZONE_BEGIN seen, its adds arriving */
    TRSPK_ZONE_QUEUED, /* ZONE_END seen, cut into parts: some are not up */
    TRSPK_ZONE_UPLOADED, /* every part is in its buffer: drawable */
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
    /* The part it is in, once its zone is ENDed. */
    uint32_t part;
    /* Detached at run time (trspk_zone_hide): never drawn from the zone. */
    bool hidden;
    uint32_t vertex_count;
    /* Its first vertex in the part's buffer once baked, UINT32_MAX before. */
    uint32_t vertex_base;
    struct ToriDraw_ModelHandle model;
    /* Zone-local: relative to the zone's origin. */
    struct ToriDraw_Position position;
};

/* A run of a zone's records by tile, in a buffer of its own. Its index in the table is
 * the lane's binding for it. */
struct TRSPK_Part
{
    uint32_t zone; /* TRSPK_ZONE_CAP: free */
    uint32_t next_free;
    /* Of the zone's records, in the order it was cut in (TRSPK_Zone::cut). */
    uint32_t first_record;
    uint32_t record_count;
    /* Its GPU buffer (the back end's name, 0 none), the vertices that holds
     * room for, and those its bake filled. */
    uint32_t buffer;
    uint32_t buffer_vertices;
    uint32_t used_vertices;
    /* Sent: a draw may read it. With no buffer there is nothing in it. */
    bool up;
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
    /* Sent or kept into the drawn window after its present
     * (trspk_zone_join_window): the scene waits to hear it is up. */
    bool joined;
    /* A draw was held on it since the last bake: it is baked first. */
    bool wanted;
    /* BOUND, HELD, DROPPED (GPU MEMORY). Bound: the game has elements for it.
     * Not bound, it is held, or `dropping`: to be released -- records, the
     * lane's state of them, its buffers onto the free list -- a few a frame by
     * trspk_zone_drops_release. */
    bool bound;
    bool dropping;
    /* Held, and asked for again (trspk_host_zone_claim): it stays. */
    bool claimed;
    /* Its elements went with a WORLD_CLEAR: no hole in the window, and not
     * drawn, until a ZONE_KEEP or its ZONE_DROP. */
    bool cleared;
    /* The game says what is done for it next (trspk_host.h), not the bake's
     * own step. */
    bool hosted;
    /* Drawn by the frame step `drawn_frame` (trspk_bake_hold). */
    bool drawn;
    uint32_t drawn_frame;
    /* Arrival order (ZONE_BEGIN), the queue's. */
    uint32_t serial;
    /* Its records, in arrival order (indices into the table's records). */
    int* records;
    uint32_t record_count;
    uint32_t record_cap;
    /* The same by tile: what the parts are runs of. */
    int* cut;
    uint32_t cut_cap;
    /* The vertices its records announce: its bake's cost. */
    uint64_t record_vertices;
    /* Its parts (indices into the table's), what each takes (as said to the
     * game), and how many are up: they come up in order. */
    uint32_t* parts;
    struct TRSPK_ZonePart* part_sizes;
    uint32_t part_count;
    uint32_t part_cap;
    uint32_t parts_up;
    /* Over its parts. */
    uint32_t buffer_vertices;
    uint32_t used_vertices;
};

/* A buffer no zone has, and the frame step from which it may be written. */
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
     * free list at their class, or a class up (TRSPK_ZONE_CLASS_UP) -- and
     * zones whose bake spanned more than one frame step (chunked). */
    uint32_t buffers_made;
    uint32_t buffers_reused;
    uint32_t buffers_reused_up;
    uint32_t chunked;
};

/* The table's running counts a window's stats are the difference of. */
struct TRSPK_ZoneCounts
{
    uint32_t buffers_made;
    uint32_t buffers_reused;
    uint32_t buffers_reused_up;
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
    struct TRSPK_Part* parts;
    uint32_t part_count; /* made; some may be free */
    uint32_t part_cap;
    uint32_t free_part;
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
    /* Buffers of no zone, oldest first, and the vertices they hold. */
    struct TRSPK_ZoneBuffer* free_buffers;
    uint32_t free_count;
    uint32_t free_cap;
    uint64_t free_vertices;
    /* THE ANCHOR of the retained group (trspk_retained_place): a zone of the
     * world; `anchor_next`: the next WORLD_PRESENT's base is it. */
    int anchor_x;
    int anchor_z;
    bool anchor_next;
    /* What was drawn at the last WORLD_PRESENT, in buffer vertices: the picture
     * the budget is reckoned from is this or what is drawn now, whichever is
     * larger (trspk_zone_budget_bytes). */
    uint64_t picture_vertices;
    /* The player's zone, once the game said it: what is farthest from it goes
     * first. Before, the window's middle is taken. */
    bool player_said;
    int player_x;
    int player_z;
    /* THE CHUNKED BAKE (trspk_bake.c): the zone and the part of it whose bake is
     * under way (TRSPK_ZONE_CAP none) -- the part's records before baking_next
     * are in the scratch, `baking_at` vertices as the records announce them --
     * and the frame step the zone's first part started on. */
    uint32_t baking;
    uint32_t baking_part;
    uint32_t baking_next;
    uint32_t baking_at;
    uint32_t baking_frame;
    /* The presented window; size 0 none. */
    int window_x;
    int window_z;
    int window_size;
    /* The window has every zone up ("whole" said once a present). */
    bool window_whole;
    /* Since the last present: whether a zone was begun, the frame step the
     * first was. */
    bool since_begun;
    uint32_t since_first_frame;
    /* At the last present: its frame step and counts (for "whole"). */
    struct TRSPK_ZoneWindowStats presented_stats;
    uint32_t present_frame;
    uint32_t after_uploads;
    uint64_t after_bytes;
    /* The running counts when the last window line was said (a present, or
     * its window becoming whole): the next line's are the difference. */
    struct TRSPK_ZoneCounts counts_mark;
    /* Presents so far: a lane's cached zone origin is stale when it differs
     * (trspk_zone_origin_changed). */
    uint32_t present_serial;
    /* The frame step of the last zone event, for the free list's shrink. */
    uint32_t active_frame;
    /* The scratch one part is baked into, reused (its pages stay). */
    struct TRSPK_VBO* scratch;
    struct TRSPK_Triangles scratch_triangles;
    /* Counts, for the profile and the tests: zones baked, buffers made,
     * reused and deleted, bytes uploaded, and the most buffer vertices the
     * table ever held at once (its zones' and its free list's). */
    uint32_t zones_baked;
    /* Kept zones baked again (a record never baked: trspk_zone_keep). */
    uint32_t zones_requeued;
    uint32_t buffers_made;
    uint32_t buffers_reused;
    /* Of the reused, those of a larger class than the zone's. */
    uint32_t buffers_reused_up;
    uint32_t buffers_deleted;
    /* Held zones whose room was needed, and those found again. */
    uint32_t zones_evicted;
    uint32_t zones_found;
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
 * 1.25, 1.5 and 1.75 x 2^k, at least TRSPK_ZONE_CLASS_MIN. A free buffer is
 * reused for a part of the same class. */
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

/* The zone just ended or kept is the drawn window's from here, drawn when it
 * is up (ZONE_END or ZONE_KEEP with size_zones 1): the scene is told then
 * (ToriDraw_SceneStreamZoneUp), and goes on drawing what it replaces until it
 * has heard. */
void
trspk_zone_join_window(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    uint32_t tag);

/* Zone `z` was uploaded (the bake's). */
void
trspk_zone_say_up(
    struct TRSPK_Bake* bake,
    uint32_t z);

/* ZONE_UNBIND: its elements go. Up, it is held from here on: drawn no more,
 * evicted when a part needs the room, found again by trspk_zone_claim and a
 * ZONE_KEEP. Not up, it goes. */
void
trspk_zone_unbind(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    uint32_t tag);

/* ZONE_DROP: the same, and never found again. Of a held zone too. */
void
trspk_zone_drop(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    uint32_t tag);

/* The zone with this tag, TRSPK_ZONE_CAP when there is none. */
uint32_t
trspk_zone_named(
    struct TRSPK_ZoneTable const* table,
    int zone_x,
    int zone_z,
    uint32_t tag);

/* trspk_host_zone_claim. */
bool
trspk_zone_claim(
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

static inline struct TRSPK_Part const*
trspk_zone_part(
    struct TRSPK_ZoneTable const* table,
    uint32_t part)
{
    return &table->parts[part];
}

/* Where zone `zone`'s vertices are placed in the presented scene: its origin
 * less the window's base, in scene units. */
void
trspk_zone_origin(
    struct TRSPK_ZoneTable const* table,
    uint32_t zone,
    int* out_x,
    int* out_z);

/*
 * THE ANCHOR. Animated locs' poses, and locs the server changed, are baked into
 * the lane's one retained group, where their elements stand in the window; and
 * an element goes on over a WORLD_PRESENT that moves the window's base. So they
 * are baked relative to a fixed zone of the world, the anchor, and the group is
 * drawn at the anchor's place in the window: a present moves one origin, and
 * bakes nothing.
 *   trspk_retained_place   where to bake one whose element is at `position` in
 *                          the window. The lane's bake into its retained group
 *                          asks it, and nothing else does.
 *   trspk_retained_origin  the group's own place (TRSPK_PART_RETAINED for
 *                          trspk_zone_origin_next).
 * A position is relative to the last WORLD_PRESENT's base; after a WORLD_CLEAR,
 * to the next one's. A window too far from the anchor for a 16-bit vertex
 * (TRSPK_ANCHOR_ZONES) moves it: the lane drops the group's poses
 * (backend.poses_moved), and each is baked again by the next draw that asks.
 */
struct ToriDraw_Position
trspk_retained_place(
    struct TRSPK_ZoneTable const* table,
    struct ToriDraw_Position const* position);

void
trspk_retained_origin(
    struct TRSPK_ZoneTable const* table,
    int* out_x,
    int* out_z);

/* Every zone of the presented window is on the GPU (true with no window). */
bool
trspk_zone_window_whole(struct TRSPK_ZoneTable const* table);

/* A zone of the presented window is live (the black-world watch: something
 * is meant to be drawn). */
bool
trspk_zone_any_presented(struct TRSPK_ZoneTable const* table);

/* Bytes of GPU buffer the table holds: its zones' and its free list's. */
uint64_t
trspk_zone_gpu_bytes(
    struct TRSPK_ZoneTable const* table,
    uint32_t vertex_bytes);

/* Bytes the zones' bakes filled (not their buffers' size classes). */
uint64_t
trspk_zone_filled_bytes(
    struct TRSPK_ZoneTable const* table,
    uint32_t vertex_bytes);

/* ---- for trspk_bake.c alone ------------------------------------------------ */

/* The most the zones' buffers may take together: a picture, and what is ahead
 * or held (GPU MEMORY). */
uint64_t
trspk_zone_budget_bytes(struct TRSPK_Bake const* bake);

/* A buffer for `vertices` (a size class): a free one no frame in flight
 * reads, of the class or up to TRSPK_ZONE_CLASS_UP classes larger; else a new
 * one within the budget, made room for by deleting free ones of other classes
 * and evicting held zones, the farthest first. Over the budget only when there
 * is nothing left that may go. *out_vertices: the class it was made for. 0: the
 * GPU refused. */
uint32_t
trspk_zone_buffer_take(
    struct TRSPK_Bake* bake,
    uint32_t vertices,
    uint32_t* out_vertices);

/* Would trspk_zone_buffer_take find a free one? */
bool
trspk_zone_buffer_free(
    struct TRSPK_Bake const* bake,
    uint32_t vertices);

/* A buffer no zone holds any more, written again from `ready_frame`. */
void
trspk_zone_buffer_release(
    struct TRSPK_Bake* bake,
    uint32_t buffer,
    uint32_t vertices,
    uint32_t ready_frame);

/* The zones' buffers take more than their budget: a picture became smaller, or
 * two were bound for a while. */
bool
trspk_zone_over_budget(struct TRSPK_Bake const* bake);

/* A free buffer deleted, or the farthest held zone's made free. False: nothing
 * may go. */
bool
trspk_zone_trim_one(struct TRSPK_Bake* bake);

/* Zone `zone`'s bake under way, if it is, given up (the caller tells the
 * lane: backend.zone_dropped). */
void
trspk_zone_bake_forget(
    struct TRSPK_Bake* bake,
    uint32_t zone);

/* Zone `zone`'s records and buffers go; the slot is free. */
void
trspk_zone_release(
    struct TRSPK_Bake* bake,
    uint32_t zone);

/* None of the zone's parts is up any more, their buffers free once the frames
 * in flight are out, and its records unbaked. */
void
trspk_zone_parts_reset(
    struct TRSPK_Bake* bake,
    uint32_t zone);

/* A window's buffers and chunked bakes since the last window line, into
 * `stats`, and the mark moved to now. */
void
trspk_zone_counts_take(
    struct TRSPK_ZoneTable* table,
    struct TRSPK_ZoneWindowStats* stats);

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

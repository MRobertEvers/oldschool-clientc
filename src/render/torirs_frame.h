#ifndef SRC_RENDER_TORIRS_FRAME_H
#define SRC_RENDER_TORIRS_FRAME_H

#include "render/torirs_render.h"
#include "ui/uitree_entity_overlay.h"
#include "ui/uitree_scroll.h"

#include <stdbool.h>

struct PaintersBuffer;
struct ToriDraw_Scene;
struct UITreeEmitBuffer;
struct UITreeEmitDesc;
struct World;

/** Pass coalescing for BEGIN/END_2D/3D. */
enum ToriRS_FramePassKind
{
    TORIRS_FRAME_PASS_NONE = 0,
    TORIRS_FRAME_PASS_2D,
    TORIRS_FRAME_PASS_3D,
};

/** Views the frame can hold transforms for; matches PAINTER_MAX_WORLD_VIEWS
 * and WORLDVIEW_MAX, and doubles as the descent depth cap. */
#define TORIRS_FRAME_MAX_VIEWS 64
/** Slots in the emit loop's lookahead ring; a power of two, and more than
 *  the deepest prefetch pipeline reaches (cur..cur+4). */
#define TORIRS_FRAME_LOOKAHEAD_RING 8

/**
 * One world view's descent transform (SAILING_PLAN C3, SAILING.md §5.2).
 *
 * Applied to every element of the view, in this order, before the camera
 * subtract: deck-local → pivot recenter → [flatten scale + y offset] →
 * [animation bob/roll] → yaw rotate → entity translate → parent space.
 *
 * Flattening renders the live scene through Y scale 0.01 with a pre-scale
 * offset of -1200 and a flat HSL override. Identity views use scale 1.
 */
struct ToriRS_FrameViewXform
{
    /** Terrain commands inside this view resolve through its own World. */
    struct World* world;
    /** -size_tiles*64 - cfgPivot, per axis: recenters on the rotation pivot. */
    int recenter_x;
    int recenter_z;
    /** The entity pose in its PARENT view's scene-local fine units. */
    int translate_x;
    int translate_y;
    int translate_z;
    /** Entity heading, 0..2047; composes additively down the stack. */
    int yaw;
    float flatten_scale;
    int flatten_y_offset;
    /** >= 0: every draw inside is a frame-owned copy, Y-scaled and recoloured
     *  to this HSL (the live flattened hull, torirs_frame_flat.u.h). Implies
     *  `flat`. */
    int flat_hsl;
    /** The view is drawn flattened: its draws are not pickable and carry no
     *  pose. Set alone by a strategy whose geometry is already flat. */
    bool flat;
    bool live;
};

/**
 * One overlay primitive that belongs INSIDE the 3D pass, and the painter
 * command it is drawn straight after.
 *
 * A tile marker is a wash on the ground. Drawn from the entity-overlay list it
 * is composited after the whole scene, so it lies over the player standing on
 * the tile -- which is the state the cache's "always on top" flag describes,
 * and the cache only sets that flag on some of its groups. The other state is
 * what this exists for: the same primitives, replayed in the world walk
 * immediately after the tile's own ground mesh, so everything the painter puts
 * down later -- the locs on the tile, the npc, the player -- covers it.
 *
 * `after_command` is an index into the PaintersBuffer the frame is walking.
 * The app resolves it against the buffer it has just painted, because only the
 * app can see both the marked tile and the paint; the render layer only has to
 * count commands. Marks arrive sorted ascending by it, and a mark whose tile
 * was not painted this frame (off screen, culled, under a hidden roof) is not
 * in the array at all.
 */
struct ToriRS_WorldTileMark
{
    int after_command;
    struct UITreeEntityOverlay item;
};

/**
 * Greedy frame emitter: one GFX command per ToriRS_FrameNextCommand call.
 * Translates UITreeEmitBuffer; WORLD opens a 3D pass and walks PaintersBuffer
 * when world/painters are attached.
 */
struct ToriRS_Frame
{
    struct ToriDraw_Scene* scene;
    struct UITreeEmitDesc const* emit_cmds;
    int emit_count;
    /** The strings emit_cmds name by offset (UITreeEmitDesc.text_fmt_off);
     *  NULL when the list was handed over without one (ToriRS_FrameSetEmit),
     *  which then must compose no text. */
    struct UITreeEmitText const* emit_text;

    struct World* world;
    struct PaintersBuffer* painters;
    /** Slot 0 is the root (identity, world == frame->world); 1.. are entities.
     * Rebuilt every frame by the App; a cleared table means no boats. */
    struct ToriRS_FrameViewXform views[TORIRS_FRAME_MAX_VIEWS];
    /**
     * The descent stack the BEGIN_WORLD / END_WORLD commands drive, holding the
     * transform COMPOSED from the root down — `root = R(yaw) * local + off` —
     * so an element costs one rotate regardless of how deep it is nested.
     */
    struct
    {
        struct World* world;
        int off_x;
        int off_y;
        int off_z;
        int yaw;
        float scale_y;
        int flat_hsl;
        bool flat;
        /** Which view opened this level; slot 0 (the root) is 0. Kept so a
         *  close that names a different view than the open is caught here
         *  rather than resolving terrain against the wrong world. */
        int view_id;
    } view_stack[TORIRS_FRAME_MAX_VIEWS];
    int view_depth;
    /** Shared with a world-only iterator; the owning FrameEnd frees it. */
    struct ToriRS_FrameFlatArena* flat_arena;
    struct ToriDraw_Camera world_camera;
    int cam_x;
    int cam_y;
    int cam_z;
    int canvas_w;
    int canvas_h;
    bool has_world_camera;

    enum ToriRS_FramePassKind pass;
    int emit_index;
    int painters_index;
    /** @see ToriRS_WorldTileMark. Sorted ascending by `after_command`; the
     *  cursor is the next one to draw and only ever moves forward, which is
     *  what makes the drain O(1) per command. */
    struct ToriRS_WorldTileMark const* world_tile_marks;
    int world_tile_mark_count;
    /** @see ToriRS_FrameSetWorldOverlay. */
    struct ToriRS_WorldOverlayVertex const* world_overlay;
    int world_overlay_vertex_count;
    int world_overlay_line_first;
    int world_tile_mark_cursor;
    /* The element ids of the next few painter commands, resolved once when
     * they are prefetched (a terrain command's id is a pool lookup) and
     * reused when the command comes round. Slot i & (RING-1) holds command
     * i. Eight slots, not four: the deepest pipeline the emit loop offers
     * (TORIRS_FRAME_PREFETCH_MODEL=2) resolves cur+4 while cur is still
     * pending, and a four-slot ring put both in the same slot -- the
     * prefetch evicted the current command's own id, which was then resolved
     * a second time at its turn. */
    int lookahead_index[TORIRS_FRAME_LOOKAHEAD_RING];
    int lookahead_id[TORIRS_FRAME_LOOKAHEAD_RING];
    /** ToriDraw_SceneEvents(scene), taken once at ToriRS_FrameBegin instead of
     *  per command (TORIRS_FRAME_TRIM); `scene_events_of` is the scene it was
     *  taken from, so a re-pointed scene cannot be served a stale queue. */
    struct ToriDraw_EventQueue* scene_events;
    const struct ToriDraw_Scene* scene_events_of;
    /** Set by ToriRS_FrameLeaveSceneEvents: this frame draws its emit list into
     *  pixels of its own and is not the scene's presenting frame, so it neither
     *  takes the scene's resource events nor ends the scene's frame. */
    bool leaves_scene_events;
    /* TORIRS_FRAME_DEBUG counters — painted commands that did / did not become
     * draws. Diagnostic only; nothing reads them outside the debug print. */
    int dbg_emit_element;
    int dbg_emit_terrain;
    int dbg_drop_not_live;
    int dbg_drop_no_model;
    /** One-shot latch so the wev trace reports the FIRST draw of each descent
     * and not all hundred of them. Cleared by frame_view_push. */
    bool dbg_view_traced;
    /** Sub-step within UITREE_EMIT_SCROLLBAR_V/H expansion (0 = not mid-bar). */
    int scrollbar_step;
    bool in_world;
    bool world_begun;
    bool has_queued;
    /**
     * Emit ONLY the world pass: no scene events, no interface commands, just
     * BEGIN_3D, the painter's model commands and END_3D. Set by
     * ToriRS_FrameBeginWorldOnly for a second iterator that replays the
     * painter walk somewhere other than the renderer -- the dual-core lane's
     * worker, which projects and sorts one command ahead of the draw. The
     * model commands it yields are the same ones, in the same order, as the
     * full iteration's.
     */
    bool world_only;
    /** GPU lane: pose on this owning thread before publishing model inputs. */
    bool prepare_gpu_poses;
    /** Cursor into ToriDraw_SceneEvents for unload/clear → TORIRSRC_* drain. */
    int event_index;
    struct ToriRS_RenderCommand queued;
    struct ToriRS_RenderCommand_Begin3D pending_begin_3d;
    struct ToriDraw_ModelHandle skybox;
    /** What the renderer does with the world picture after this frame's world
     *  pass (TORIRSRC_WORLD_HOLD): ToriRS_FrameSetWorldHold. */
    enum ToriRS_WorldHoldOp world_hold;
};

void
ToriRS_FrameInit(struct ToriRS_Frame* frame);

void
ToriRS_FrameSetEmit(
    struct ToriRS_Frame* frame,
    struct UITreeEmitDesc const* cmds,
    int count);

void
ToriRS_FrameSetEmitBuffer(
    struct ToriRS_Frame* frame,
    struct UITreeEmitBuffer const* buf);

void
ToriRS_FrameSetScene(
    struct ToriRS_Frame* frame,
    struct ToriDraw_Scene* scene);

/*
 * A frame that draws an emit list into pixels of its own (a plugin panel's
 * custom frame, the chrome's widgets) beside the frame the renderer presents.
 * The scene's event queue -- the static world's zones, model, animation and
 * texture loads -- belongs to the renderer that presents the scene, and a
 * frame that takes it hands those events to a renderer that throws them away:
 * the presenting renderer never sees the world's zones and the world stays pending
 * (live sid d77d9ce7, 2026-12-04: a plugin panel's frame took Fortis's rebuild).
 * Call after ToriRS_FrameSetScene, before ToriRS_FrameBegin.
 */
void
ToriRS_FrameLeaveSceneEvents(struct ToriRS_Frame* frame);

void
ToriRS_FrameSetCanvas(
    struct ToriRS_Frame* frame,
    int width,
    int height);

/** Viewport for a UITREE_EMIT_WORLD desc — shared by the render pass and the
 * pick pass so hittest and drawn pixels always agree. */
void
ToriRS_Frame_BuildWorldViewPort(
    struct UITreeEmitDesc const* desc,
    int canvas_w,
    int canvas_h,
    struct ToriDraw_ViewPort* out);

/** Optional world draw inputs for UITREE_EMIT_WORLD. */
void
ToriRS_FrameSetWorld(
    struct ToriRS_Frame* frame,
    struct World* world,
    struct PaintersBuffer* painters,
    struct ToriDraw_Camera const* camera,
    int cam_x,
    int cam_y,
    int cam_z);

/**
 * The tile markers to replay inside the world pass. @see ToriRS_WorldTileMark.
 *
 * Set after ToriRS_FrameSetWorld, with the painter buffer that call was given:
 * `after_command` indexes that buffer and means nothing against another one.
 */
/**
 * The held world picture's step for this frame (enum ToriRS_WorldHoldOp): a
 * TORIRSRC_WORLD_HOLD follows the world pass's END_3D unless it is NONE. Not
 * on a world-only iterator. @see app_world_hold_op.
 */
void
ToriRS_FrameSetWorldHold(
    struct ToriRS_Frame* frame,
    enum ToriRS_WorldHoldOp op);

void
ToriRS_FrameSetWorldTileMarks(
    struct ToriRS_Frame* frame,
    struct ToriRS_WorldTileMark const* marks,
    int count);

/** The world overlay the world pass's END_3D carries (a triangle list,
 *  ToriRS_RenderCommand_End3D); 0 for none. Not on a world-only iterator. */
void
ToriRS_FrameSetWorldOverlay(
    struct ToriRS_Frame* frame,
    struct ToriRS_WorldOverlayVertex const* vertices,
    int vertex_count,
    int line_first);

/**
 * Drop every world-entity transform, keeping the root. Called once per frame
 * before the entity walk: a despawned boat must not leave a stale World here.
 */
void
ToriRS_FrameClearViewXforms(struct ToriRS_Frame* frame);

/**
 * Bind one world entity's view (SAILING_PLAN C3). `view_id` is 1..15 — view 0
 * is the root and is set by ToriRS_FrameSetWorld. `translate_*` is the entity
 * pose in its PARENT view's scene-local fine units; `recenter_*` is
 * `-size_tiles*64 - cfgPivot`. The reserved flatten/HSL slots are set to
 * identity here; C4 grows the setter rather than the caller.
 */
void
ToriRS_FrameSetViewXform(
    struct ToriRS_Frame* frame,
    int view_id,
    struct World* world,
    int recenter_x,
    int recenter_z,
    int translate_x,
    int translate_y,
    int translate_z,
    int yaw);

void
ToriRS_FrameBegin(struct ToriRS_Frame* frame);

/**
 * Begin a WORLD-ONLY replay of the frame (see ToriRS_Frame::world_only).
 *
 * `frame` is a copy of a frame ToriRS_FrameBegin has already begun, sharing
 * that frame's buffers; this rewinds the copy's cursors without touching the
 * process-wide paint-limit step, which the original's Begin already took for
 * this frame. A world-only frame is never ended: ToriRS_FrameEnd finishes the
 * SCENE's frame (pending poses, the event queue), and that is the original's
 * to do, once.
 */
void
ToriRS_FrameBeginWorldOnly(struct ToriRS_Frame* frame);

/*
 * The element id of the painter command `distance` (1..3) after the one the
 * last ToriRS_FrameNextCommand emitted, when the emit loop's lookahead has
 * already resolved it; -1 outside the world pass, past the end, at a view
 * marker, or when it is not resolved. A renderer uses it to warm its own
 * per-element tables a step ahead of the dispatch that reads them.
 */
int
ToriRS_FrameLookaheadElementId(
    const struct ToriRS_Frame* frame,
    int distance);

/*
 * Whether a world pass is still to come this frame: an interface desc not
 * yet translated that opens one (UITREE_EMIT_WORLD), or the current pass
 * itself when it has not emitted its END_3D. A consumer that runs a per-pass
 * helper uses it at END_3D to tell "between passes" from "after the last".
 */
bool
ToriRS_FrameHasWorldPassAhead(const struct ToriRS_Frame* frame);

bool
ToriRS_FrameNextCommand(
    struct ToriRS_Frame* frame,
    struct ToriRS_RenderCommand* out);

void
ToriRS_FrameEnd(struct ToriRS_Frame* frame);

/*
 * The scene's queued resource events -- model, animation and texture loads and
 * unloads, the batches, sprite unloads -- as the commands a drawn frame hands
 * a retained renderer ahead of its passes (ToriRS_FrameNextCommand), for a
 * frame that is NOT drawn: a replay seek holds the screen, and the renderer
 * still has to learn the scene it will draw when the seek lands. `*cursor`
 * (0 to start) walks the queue; false at its end. The queue stays the scene's
 * to spend (ToriDraw_SceneFrameEnd), as after a drawn frame.
 */
bool
ToriRS_SceneNextResourceCommand(
    struct ToriDraw_Scene* scene,
    int* cursor,
    struct ToriRS_RenderCommand* out);

/*
 * Painter-command stepping (the v0 client's `cc` cap, docs/ORANGE_WEDGE.md).
 *
 * A limit >= 0 truncates the world pass after that many painter commands —
 * the painter's stream is back-to-front, so limit N shows exactly what the
 * scene looks like after the N-th paint and nothing later. -1 = unlimited.
 *
 * Seeded from TORIRS_PAINT_LIMIT on first use; TORIRS_PAINT_LIMIT_STEP=<s>
 * then advances the limit by s every frame (pair with TORIRS_BMP_SERIES for a
 * flip-book of the paint order). The app's debug keys (J/K +-1, L/, +-100,
 * I toggles unlimited) call the setter for interactive runs.
 */
void
ToriRS_Frame_PaintLimitSet(int limit);

int
ToriRS_Frame_PaintLimitGet(void);

#endif

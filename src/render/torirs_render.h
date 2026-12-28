#ifndef SRC_RENDER_TORIRS_RENDER_H
#define SRC_RENDER_TORIRS_RENDER_H

#include "toridraw.h"
#include "toridraw_font.h"
#include "toridraw_sprite.h"
#include "toridraw_types.h"

#include <stdbool.h>
#include <stdint.h>

/**
 * Soft3D contract: DRAW_MODEL is self-contained (project+sort+raster in the
 * consumer). Do not assume scene projection scratch survives across commands.
 * Future GPU backends may Project+Sort in the consumer or at END_3D; emitters
 * must not rely on Soft3D-only side effects for pick until a pick API exists.
 */

enum ToriRS_RenderCommandKind
{
    TORIRSRC_NONE = 0,

    /* --- STATE --- */
    TORIRSRC_BEGIN_3D,
    TORIRSRC_END_3D,
    TORIRSRC_BEGIN_2D,
    TORIRSRC_END_2D,
    TORIRSRC_CLEAR_RECT,
    TORIRSRC_FILL_RECT,

    /* --- RESOURCES (stubs for Soft3D when assets already live in scene) --- */
    TORIRSRC_MODEL_LOAD,
    TORIRSRC_MODEL_UNLOAD,
    TORIRSRC_ANIM_LOAD,
    TORIRSRC_ANIM_UNLOAD,
    TORIRSRC_TEX_LOAD,
    TORIRSRC_TEX_UNLOAD,
    TORIRSRC_SPRITE_LOAD,
    TORIRSRC_SPRITE_UNLOAD,
    TORIRSRC_FONT_LOAD,
    TORIRSRC_FONT_UNLOAD,

    /* --- DRAWING --- */
    TORIRSRC_DRAW_MODEL,
    TORIRSRC_DRAW_MODEL_WIDGET,
    TORIRSRC_SPRITE,
    TORIRSRC_FONT,
    TORIRSRC_LINE,
    /* Convex polygon, as a begin / point... / end run.
     *
     * A run rather than one command carrying an array: the emit layer produces
     * exactly one command per step, so a primitive whose size varies has to be
     * spelled as a sequence or the walk needs a sub-step counter threaded
     * through it and every backend. The overlay stream is bracketed the same
     * way, so one overlay item maps to one command the whole way down.
     *
     * Backends accumulate points between BEGIN and END and draw on END. A run
     * that is never closed draws nothing, which is the right failure: a
     * truncated command list should lose the polygon, not paint a half one. */
    TORIRSRC_POLYGON_BEGIN,
    TORIRSRC_POLYGON_POINT,
    TORIRSRC_POLYGON_END,

    /*
     * THE STATIC WORLD, AS ZONES -- the only way view 0's static scenery
     * reaches a GPU renderer (3rd/trspk/core/trspk_zone.h has the renderer's
     * side and the rules). It is a set of ZONES, 8 x 8 tiles on every level,
     * each named by its WORLD zone coordinate (world tile >> 3); a 104-tile
     * scene is a 13 x 13 window of them.
     *
     *   ZONE_BEGIN(zone_x, zone_z, tag)   open a zone. `tag` names it among
     *                                     the zones sent at that coordinate (a
     *                                     serial, never 0; it says nothing of
     *                                     what the zone holds). The
     *                                     BATCH3D_MODEL_ADDs that follow, up to
     *                                     its ZONE_END, are its records: each
     *                                     names the zone (zone_x / zone_z), and
     *                                     its world_position is relative to the
     *                                     ZONE'S ORIGIN (its south-west corner,
     *                                     level 0 height), not the scene base.
     *   BATCH3D_MODEL_ADD                 one record of the open zone: an
     *                                     element's model, baked once.
     *   ZONE_END(zone_x, zone_z)          the zone is complete: the renderer
     *                                     may bake it and upload it. It is
     *                                     never written again. With
     *                                     size_zones 1 it joins the window
     *                                     that is drawn, and is drawn as soon
     *                                     as it is up; the renderer says so
     *                                     (ToriDraw_SceneStreamZoneUp), and
     *                                     the scene names the elements it
     *                                     replaces in its draws until then.
     *   ZONE_DROP(zone_x, zone_z, tag)    the zone will not be drawn again;
     *                                     its GPU buffer goes back to a pool
     *                                     once no frame in flight draws from
     *                                     it. `tag` says which one: until a
     *                                     WORLD_PRESENT two zones of one
     *                                     coordinate can be live (the drawn
     *                                     scene's and the next one's).
     *   ZONE_UNBIND(zone_x, zone_z, tag)  its elements go, its content is good
     *                                     still: it is drawn no more, and the
     *                                     renderer may keep its buffers until
     *                                     it needs the room. A ZONE_KEEP of the
     *                                     same tag brings it back, if the
     *                                     renderer has it
     *                                     (core/trspk_host.h, claim).
     *   ZONE_KEEP(zone_x, zone_z, tag,    a zone the renderer holds, under that
     *     keep, keep_count)               tag, is the window to come's too: it
     *                                     is not sent again. `keep` names its
     *                                     records' elements now, in the order
     *                                     its adds came (the scene keeps a zone
     *                                     only when the new members match its
     *                                     records one for one); an
     *                                     entry whose face_count the adds would
     *                                     not have made a record of is skipped,
     *                                     one with element_id -1 is a record
     *                                     drawn no more. Its runtime hides go:
     *                                     the new scene's elements are as
     *                                     built (hides after it are theirs).
     *                                     Ids and models only: nothing baked or
     *                                     uploaded (a zone with a record never
     *                                     baked -- hidden before its bake -- is
     *                                     baked again). Begun-last for the
     *                                     present; with size_zones 1, of the
     *                                     drawn window, as ZONE_END says.
     *   WORLD_PRESENT(base_zone_x,        from this frame, draw the zones in
     *     base_zone_z, size_zones)        that window (of each coordinate the
     *                                     live zone begun or kept last). The
     *                                     only swap. Zones the window does not
     *                                     keep are dropped after it.
     *   WORLD_CLEAR(scene_reset)          view 0's static pool was cleared (a
     *                                     rebuild, or with scene_reset the
     *                                     whole scene): every RETAINED
     *                                     per-element model of it goes -- the
     *                                     pose table, the announced tracks, the
     *                                     retained group -- and the drawn
     *                                     zones' records name no element any
     *                                     more (their elements are gone; a
     *                                     ZONE_KEEP names the new ones). Zones
     *                                     go by their own ZONE_DROP; with
     *                                     scene_reset every zone goes too,
     *                                     pending or drawn, unnamed.
     *
     * Zones begun since the last WORLD_PRESENT are the PENDING window. A
     * build in place sends its window's zones and presents them at once: it
     * is drawn when all of it is up (the replace path, the loading box
     * meanwhile). A background rebuild moves the window first (THE STREAM,
     * 3rd/toridraw/toridraw_scene.h), and its zones join it one at a time: each
     * is drawn once it is up (ToriDraw_SceneStreamZoneUp), and what it replaces
     * until then.
     *
     * A rebuild sends only the zones it cannot keep: a zone of the next
     * window that the renderer holds at its coordinate is kept (ZONE_KEEP, as
     * it arrives, or at a build in place's END before the present), not begun
     * again, when the reuse rules allow (3rd/toridraw/toridraw_scene.c: the
     * world builder's rule on what the two builds read -- the scene edge,
     * locs reaching across zones, missing assets, build options, instance
     * templates -- and what happened to the zone since: a varp-driven
     * multiloc re-resolved, an add lost).
     *
     * Only view 0's static pool is zoned. A world-entity view's scenery (a
     * boat's deck) is loaded and drawn per element (MODEL_LOAD), as every
     * runtime change is: a changed or removed element hides its zone record
     * (MODEL_UNLOAD, ANIM_LOAD, a MODEL_LOAD's bake) and is drawn on the
     * retained per-element path.
     *
     * Soft3D reads the scene itself and ignores every command here.
     */
    TORIRSRC_BATCH3D_MODEL_ADD,
    TORIRSRC_ZONE_BEGIN,
    TORIRSRC_ZONE_END,
    TORIRSRC_ZONE_DROP,
    TORIRSRC_ZONE_UNBIND,
    TORIRSRC_ZONE_KEEP,
    TORIRSRC_WORLD_PRESENT,
    TORIRSRC_WORLD_CLEAR,

    /* --- BATCHING (2D) --- */
    TORIRSRC_TEX_BEGIN,
    TORIRSRC_TEX_END,
    TORIRSRC_SPRITE_BEGIN,
    TORIRSRC_SPRITE_END,
    TORIRSRC_FONT_BEGIN,
    TORIRSRC_FONT_END,

    /* --- THE HELD WORLD PICTURE (app_world_hold_op, app_viewport.c) ---
     *
     * Right after the END_3D of the frame's world pass, when the app asks: the
     * renderer keeps the world viewport's pixels just drawn (KEEP), or draws
     * the kept pixels into the viewport instead of a world it does not have
     * (DRAW: a world on the replace path). The rectangle is the one the pass's
     * BEGIN_3D opened. A renderer with no kept picture answers DRAW with a
     * black viewport. Soft3D, which never has a replace path, ignores it. */
    TORIRSRC_WORLD_HOLD,
};

enum ToriRS_WorldHoldOp
{
    TORIRS_WORLD_HOLD_NONE = 0,
    TORIRS_WORLD_HOLD_KEEP,
    TORIRS_WORLD_HOLD_DRAW,
};

struct ToriRS_RenderCommand_WorldHold
{
    enum ToriRS_WorldHoldOp op;
};

/**
 * One vertex of the WORLD OVERLAY: translucent triangles in world space
 * (scene-local fine units, y the ground height as the world's own vertices
 * have it), straight-alpha ARGB. The layout is D3DFVF_XYZ | D3DFVF_DIFFUSE.
 */
struct ToriRS_WorldOverlayVertex
{
    float x;
    float y;
    float z;
    uint32_t argb;
};

/**
 * END_3D's payload: the world overlay a depth renderer draws after the
 * world, depth-tested against it without writing depth, so a tint lies on
 * the ground and whatever stands in front of it covers it (the map editor's
 * collision layers). A triangle list; NULL / 0 when there is none. A
 * renderer that cannot depth-test ignores it: the App only fills it for one
 * that said it can (App_SetRendererWorldOverlay), and draws the 2D overlay
 * otherwise.
 */
struct ToriRS_RenderCommand_End3D
{
    struct ToriRS_WorldOverlayVertex const* overlay;
    int overlay_vertex_count;
    /** Vertices from here on are LINES: where something covers them they
     *  are still drawn, faintly, so a wall's line under the wall's own top
     *  reads; the triangles before it (fills) are simply hidden. */
    int overlay_line_first;
};

struct ToriRS_RenderCommand_Begin3D
{
    struct ToriDraw_ViewPort view_port;
    struct ToriDraw_Camera camera;
    struct ToriDraw_Position camera_position;
    /** CAM_SKYBOX's model, drawn first by the software painter (deob class135,
     *  which skips it under a GPU). TORIDRAWMK_NONE for none. */
    struct ToriDraw_ModelHandle skybox;
};

struct ToriRS_RenderCommand_Model
{
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position position;
    struct ToriDraw_Position world_position;
    int element_id;
    struct ToriDraw_Animation* animation;
    int anim_index;
    int anim_frame;
    bool dynamic;

    /* World-emitter models only: the executor may mouse-hittest the model in
     * the window right after projection (see torirs_pick.h). */
    bool pickable;
    /** Reference Model.useAABBMouseCheck: hit-test the projected bounding box
     *  rather than each face. Ground objs / npcs / players set it; a small,
     *  thin item model (a dropped pickaxe) has almost no face area at world
     *  scale and is otherwise unclickable. */
    bool pick_aabb;
    bool pick_terrain;
    /** Occluded terrain: project and hit-test but skip rasterization. */
    bool pick_only;
    int pick_tile_x; /* -1 for non-terrain */
    int pick_tile_z;
    int pick_tile_level;
    /** World-entity view this draw came out of, 0 for the root scene. For a
     *  view draw, pick_tile_x/z are that view's OWN (deck-local) tiles — the
     *  deob's per-view hovered tile — and a walk click resolves them against
     *  the view's staging base, not the root scene's. */
    int pick_view;
};

struct ToriRS_RenderCommand_ModelWidget
{
    struct ToriDraw_ModelHandle model;
    int x;
    int y;
    int w;
    int h;
    int scissor_x;
    int scissor_y;
    int scissor_w;
    int scissor_h;
    int model_zoom;
    int model_xan;
    int model_yan;
    int model_zan;
    int model_x_offset;
    int model_y_offset;
    /* Vertical centring term, added to the y translation only (the reference's
     * `model_min_y / 2` — see ToriDraw_SpriteNewFromObjIconRaster, which is the
     * composition an obj icon is authored against). 0 for an ordinary widget
     * model, which is positioned by its own record. */
    int model_center_y;
    uint8_t model_orthog;
    uint8_t model_fixed_zoom;
};

struct ToriRS_RenderCommand_ModelLoad
{
    int element_id;
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position world_position;
};

struct ToriRS_RenderCommand_AnimLoad
{
    int element_id;
    int anim_index;
    struct ToriDraw_Animation* animation;
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position world_position;
};

/* BATCH3D_MODEL_ADD: a record of the open zone (zone_x, zone_z), its
 * element's model placed at world_position, relative to the zone's origin. */
struct ToriRS_RenderCommand_Batch
{
    int element_id;
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position world_position;
    int zone_x;
    int zone_z;
};

/* ZONE_BEGIN / ZONE_END / ZONE_DROP / ZONE_UNBIND / ZONE_KEEP (zone_x, zone_z: the zone;
 * tag: which zone sent at that coordinate, a serial; ZONE_KEEP's
 * keep[keep_count]: its records' elements, the scene's until the frame ends)
 * and WORLD_PRESENT (zone_x, zone_z: the window's south-west zone;
 * size_zones: its side). */
struct ToriRS_RenderCommand_Zone
{
    int zone_x;
    int zone_z;
    uint32_t tag;
    int size_zones;
    const struct ToriDraw_ZoneKeepEntry* keep;
    int keep_count;
};

/* WORLD_CLEAR: scene_reset, every zone goes as well (the whole scene was
 * reset); without it only the retained per-element models of view 0's
 * static pool (a rebuild). */
struct ToriRS_RenderCommand_WorldClear
{
    bool scene_reset;
};

struct ToriRS_RenderCommand_TexLoad
{
    int texture_id;
    struct ToriDraw_Texture* texture;
};

struct ToriRS_RenderCommand_SpriteLoad
{
    int element_id;
    struct ToriDraw_Sprite** sprites;
    int count;
};

struct ToriRS_RenderCommand_Sprite
{
    int scene_id;
    int atlas_index;
    int x;
    int y;
    int w;
    int h;
    int scissor_x;
    int scissor_y;
    int scissor_w;
    int scissor_h;
    /**
     * Chrome rotation in camera-yaw units (2048 = full turn), consumed by
     * ToriDraw2D_BlitSpriteRotatedEx. Only read when `rotated` is set.
     * Distinct from the IF3 spriteAngle scale (65536 = full turn) the
     * SpriteTransformPixels path below uses.
     */
    int rotation_r2pi2048;
    /** Inverse-mapped rotated blit: pivot in the dst box / source sub-rect. */
    int dst_anchor_x;
    int dst_anchor_y;
    int src_anchor_x;
    int src_anchor_y;
    /** COMPASS: inverted circular alpha mask sampled axis-aligned over the dst
     *  box (never rotates with the content). 0 = unmasked. Only read when
     *  `rotated` is set. */
    int mask_scene_id;
    int mask_atlas_index;
    /** 1 = the mask's opaque pixels are the window, 0 = its transparent ones. */
    int mask_keep_opaque;
    /**
     * 1 = the staging buffer must be wiped before this rotated blit.
     *
     * Only backends that bake the rotated mask into a CPU rectangle first read
     * this -- GL3 and WebGL1, which have to hand GL a finished texture. Soft3D
     * rotates into the live framebuffer and D3D9 rotates on the GPU, so neither
     * stages anything to wipe.
     *
     * The blit writes only the destination pixels the mask admits and the
     * rotated source reaches; everything else keeps whatever was in the buffer.
     * A round window in a square box therefore leaves its corners untouched, and
     * a staging buffer reused across frames would show the previous bake there.
     * Say so here rather than making the backend wipe unconditionally: the wipe
     * is a memset of the whole pixmap, and a caller whose mask admits the entire
     * box does not need to pay it.
     *
     * Only read when `rotated` and `mask_scene_id` are both set.
     */
    uint8_t mask_needs_clear;
    /** IF3 component spriteAngle (65536 = full turn); ignored when `rotated`. */
    int sprite_angle_r2pi65536;
    int outline;
    int graphic_shadow;
    int trans;
    uint8_t rotated;
    uint8_t if3;
    uint8_t tiled;
    uint8_t flip_h;
    uint8_t flip_v;
};

struct ToriRS_RenderCommand_FontLoad
{
    int font_id;
    struct ToriDraw_Font* font;
};

struct ToriRS_RenderCommand_ClearRect
{
    int x;
    int y;
    int w;
    int h;
};

struct ToriRS_RenderCommand_FillRect
{
    int x;
    int y;
    int w;
    int h;
    int argb;
    int scissor_x;
    int scissor_y;
    int scissor_w;
    int scissor_h;
    int filled;
};

struct ToriRS_RenderCommand_Font
{
    int font_id;
    int x;
    int y;
    int w;
    int h;
    int color;
    int center;
    int y_align;
    int line_height;
    int shadowed; /* 0=none, 1=one-pixel shadow, 2=four-sided outline */
    /** Baseline mode: `y` is the text bottom (reference PixFont.drawString does
     * `y -= height2d`), not a box top. Set for world-space overlay text like
     * hitsplats, which the reference draws with `centreString`, not a widget
     * box. When 0, y/w/h/y_align describe a box (widget text). */
    int baseline;
    /** 1: the text is plain -- every byte a glyph, no markup, one line
     *  (ToriDraw2D_DrawStringPlain). Set for the chrome's text, which is the
     *  plugins' and the chrome's own, never the game's. Baseline mode only. */
    int plain;
    char const* text;
    int scissor_x;
    int scissor_y;
    int scissor_w;
    int scissor_h;
};

struct ToriRS_RenderCommand_PolygonBegin
{
    int argb;
    /** 0..255, 0 = opaque. Highlights are drawn as a wash over the model, so
     *  the fill is nearly always translucent. */
    int trans;
    int scissor_x;
    int scissor_y;
    int scissor_w;
    int scissor_h;
};

struct ToriRS_RenderCommand_PolygonPoint
{
    int x;
    int y;
};

struct ToriRS_RenderCommand_Line
{
    int x;
    int y;
    int w;
    int h;
    int argb;
    int line_width;
    uint8_t line_direction;
    int scissor_x;
    int scissor_y;
    int scissor_w;
    int scissor_h;
};

struct ToriRS_RenderCommand
{
    enum ToriRS_RenderCommandKind kind;
    union
    {
        struct ToriRS_RenderCommand_Begin3D begin_3d;
        struct ToriRS_RenderCommand_Model model;
        struct ToriRS_RenderCommand_ModelWidget model_widget;
        struct ToriRS_RenderCommand_ModelLoad model_load;
        struct ToriRS_RenderCommand_AnimLoad anim_load;
        struct ToriRS_RenderCommand_Batch batch;
        struct ToriRS_RenderCommand_Zone zone;
        struct ToriRS_RenderCommand_WorldClear world_clear;
        struct ToriRS_RenderCommand_TexLoad tex_load;
        struct ToriRS_RenderCommand_SpriteLoad sprite_load;
        struct ToriRS_RenderCommand_FontLoad font_load;
        struct ToriRS_RenderCommand_Sprite sprite;
        struct ToriRS_RenderCommand_ClearRect clear_rect;
        struct ToriRS_RenderCommand_FillRect fill_rect;
        struct ToriRS_RenderCommand_Font font;
        struct ToriRS_RenderCommand_Line line;
        struct ToriRS_RenderCommand_PolygonBegin polygon_begin;
        struct ToriRS_RenderCommand_PolygonPoint polygon_point;
        struct ToriRS_RenderCommand_WorldHold world_hold;
        struct ToriRS_RenderCommand_End3D end_3d;
    } u;
};

#endif

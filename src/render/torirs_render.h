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

    /* --- BATCHING (3D) — reserved for GPU; Soft3D no-ops --- */
    TORIRSRC_BATCH3D_BEGIN,
    TORIRSRC_BATCH3D_MODEL_ADD,
    TORIRSRC_BATCH3D_ANIM_ADD,
    TORIRSRC_BATCH3D_END,
    TORIRSRC_BATCH3D_CLEAR,
    /*
     * A STAGED world batch, for a renderer that can hold two (the GL3,
     * WebGL2, GLES3, WebGL1, GLES2 and D3D9 lanes, on
     * core/trspk_world_build.h; each says so with
     * ToriDraw_SceneSetBatchStaging, and no other lane -- soft3d, which
     * prepares nothing -- is ever sent these). The background rebuild builds the next scene beside
     * the one on screen; these let the renderer prepare its batch over the
     * frames before the swap instead of all in the swap's frame:
     *
     *   BATCH3D_STAGE_BEGIN(id)  open batch `id` beside the live batch; the
     *                            live one keeps drawing.
     *   BATCH3D_MODEL_ADD(id,..) as ever, routed by batch_id: an add naming
     *                            the stage goes into the stage. They arrive
     *                            a few hundred a frame (ToriDraw_SceneStage-
     *                            BatchStep); the renderer bakes them in its
     *                            own per-frame slice.
     *   BATCH3D_SWAP(id)         the stage becomes the live batch (as if its
     *                            END had come) and the old live batch is
     *                            dropped. Sent by the adoption, after the
     *                            BATCH3D_CLEAR(clear_all) of the old static
     *                            pool, which must therefore leave a stage
     *                            alone unless scene_reset is set.
     *   BATCH3D_CLEAR(id)        with the stage's id: the stage is dropped
     *                            (the rebuild was cancelled).
     *
     * A blocking rebuild, or a lane that never asked, sees BEGIN / ADD.. /
     * END exactly as before.
     */
    TORIRSRC_BATCH3D_STAGE_BEGIN,
    TORIRSRC_BATCH3D_SWAP,
    /*
     * THE ZONED STATIC WORLD (2026-12-13), for a lane that says it takes it
     * (ToriDraw_SceneSetZoneCommands; the WebGL2 lane, on
     * 3rd/trspk/core/trspk_zone.h, which says how a lane converts). Such a
     * lane is never sent BATCH3D_BEGIN / END / STAGE_BEGIN / SWAP: its static
     * world is a set of ZONES, 8 x 8 tiles on every level, each named by its
     * WORLD zone coordinate (world tile >> 3). A 104-tile scene is a 13 x 13
     * window of them.
     *
     *   ZONE_BEGIN(zone_x, zone_z, key)   open a zone. `key` is its content
     *                                     key, carried end to end (nothing
     *                                     compares it yet). The
     *                                     BATCH3D_MODEL_ADD / _ANIM_ADD that
     *                                     follow, up to its ZONE_END, are its
     *                                     records: their payloads are as ever,
     *                                     `zoned` is set, zone_x / zone_z name
     *                                     it, and world_position is relative to
     *                                     the ZONE'S ORIGIN (its south-west
     *                                     corner, level 0 height), not the
     *                                     scene base.
     *   ZONE_END(zone_x, zone_z)          the zone is complete: the renderer
     *                                     may bake it and upload it. It is
     *                                     never written again.
     *   ZONE_DROP(zone_x, zone_z, key)    the zone will not be drawn again;
     *                                     its GPU buffer goes back to a pool
     *                                     once no frame in flight draws from
     *                                     it. `key` says which one: until a
     *                                     WORLD_PRESENT two zones of one
     *                                     coordinate can be live (the drawn
     *                                     scene's and the next one's).
     *   WORLD_PRESENT(base_zone_x,        from this frame, draw the zones in
     *     base_zone_z, size_zones)        that window (of each coordinate the
     *                                     live zone begun last). The only
     *                                     swap. Runtime hides inside zones
     *                                     kept from the previous window are
     *                                     cleared by it.
     *
     * Zones begun since the last WORLD_PRESENT are the PENDING window: while
     * they are sent from a background rebuild (ToriDraw_SceneStageBatchBegin
     * and _Step, a few zones at a time, nearest the scene's centre first) the
     * renderer reports "every pending zone is uploaded" exactly as a stage
     * reports prepared (ToriDraw_SceneStageBatchMarkPrepared), and the job's
     * swap waits on it as before. A window presented before its zones are up
     * takes the replace path, as an unprepared SWAP does.
     *
     * Runtime changes do not go through zones: a changed or removed element
     * hides its record (MODEL_UNLOAD, ANIM_LOAD, a MODEL_LOAD's bake) and is
     * drawn on the retained per-element path, as ever.
     */
    TORIRSRC_ZONE_BEGIN,
    TORIRSRC_ZONE_END,
    TORIRSRC_ZONE_DROP,
    TORIRSRC_WORLD_PRESENT,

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

struct ToriRS_RenderCommand_Batch
{
    int batch_id;
    bool clear_all;
    /* BATCH3D_CLEAR from a whole-scene reset: a staged batch goes too. A
     * clear_all without it (view 0's static pool cleared for a rebuild)
     * leaves the stage to be swapped in. */
    bool scene_reset;
    int element_id;
    int pose_id;
    int anim_index;
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position world_position;
    /* An add inside a ZONE_BEGIN .. ZONE_END (a zoned lane's only kind):
     * the zone it belongs to, and world_position is relative to its origin. */
    bool zoned;
    int zone_x;
    int zone_z;
};

/* ZONE_BEGIN / ZONE_END / ZONE_DROP (zone_x, zone_z: the zone; key: its
 * content key) and WORLD_PRESENT (zone_x, zone_z: the window's south-west
 * zone; size_zones: its side). */
struct ToriRS_RenderCommand_Zone
{
    int zone_x;
    int zone_z;
    uint64_t key;
    int size_zones;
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
    } u;
};

#endif

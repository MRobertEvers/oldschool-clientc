#ifndef PAINTERS_H
#define PAINTERS_H

#include "toridraw_wire_sections.h"
#include "debug/painters_debug.h"
#include "impl/projection/projection.scalar_reference.h"
#include "toridraw_element_id.h"

#include <stddef.h>
#include <stdint.h>
/**
 * Coordinate naming convention:
 * c := chunk -> relative to the map chunk, 0-63
 * s := scene -> relative to the scene, however big the scene is
 * w := world -> relative to the world, 0-16k. This is the world coordinate system.
 * m := model -> model coordinates for rendering.
 */

/**
 * Tells the renderer to defer drawing locs until
 * the underlay is drawn for tiles in the direction
 * of the span.
 */
enum SpanFlag
{
    SPAN_FLAG_WEST = 1 << 0,
    SPAN_FLAG_NORTH = 1 << 1,
    SPAN_FLAG_EAST = 1 << 2,
    SPAN_FLAG_SOUTH = 1 << 3,
};

enum PaintersTileFlags
{
    /**
     * Bridge underpass slot after LinkBelow push-down: holds the former level-0 tile at grid
     * level 3, drawn via its surface tile's underpass link before the surface tile. Skipped in
     * normal level passes.
     */
    PAINTERS_TILE_FLAG_BRIDGE = 1 << 0,
    /**
     * This (surface) tile has an underpass: the tile in the same column at the level
     * PAINTERS_TILE_FLAG_UNDERPASS_LEVEL names is drawn first (painter_tile_push_down_column).
     */
    PAINTERS_TILE_FLAG_HAS_UNDERPASS = 1 << 1,
};
/* The underpass level, in the flag bits above PAINTERS_TILE_FLAG_HAS_UNDERPASS. */
#define PAINTERS_TILE_FLAG_UNDERPASS_LEVEL_SHIFT 2
#define PAINTERS_TILE_FLAG_UNDERPASS_LEVEL_MASK (0x7u << PAINTERS_TILE_FLAG_UNDERPASS_LEVEL_SHIFT)

/**
 * How a tile's record (scenegrid.h struct GridContent) and a scenery node name
 * a painter element or a pool node: -1 = none.
 *
 * Wide (int32) by default. A 4x4-square editor window around Lumbridge
 * registers 45,243 elements, 16,519 scenery nodes and 42,504 tile records
 * before a single spawn preview (an 8x8 window would be about four times
 * that), and an int16 past 32,767 wrapped negative: the dynamic element could
 * no longer be found to unlink, its node stayed linked above the high-water,
 * the next frame's append handed that index out again and the chain was a
 * cycle -- the editor hung in tile_unlink_scenery_element with "Show spawns in
 * the world" on (2026-12-13).
 *
 * Narrow (int16) where the scene is bounded and memory is the budget: one
 * Lumbridge square registers 4,534 elements, the phone's 104x104 scene is
 * about 2.6 squares of ground, and the narrow record is half the size (18
 * bytes against 36). Either way the
 * painter refuses an element at its ceiling rather than wrap
 * (painter_refused_count). -DPAINTER_INDEX_WIDE=0|1 overrides the default.
 */
#ifndef PAINTER_INDEX_WIDE
#if defined(__ANDROID__)
#define PAINTER_INDEX_WIDE 0
#else
#define PAINTER_INDEX_WIDE 1
#endif
#endif

#if PAINTER_INDEX_WIDE
typedef int32_t PainterIndex;
#define PAINTER_INDEX_MAX INT32_MAX
#else
typedef int16_t PainterIndex;
#define PAINTER_INDEX_MAX INT16_MAX
#endif

/**
 * Linked-list node in the painter's scenery pool (one node per tile footprint slot).
 * Tile grid position is implicit in the tile that heads the chain; element_idx indexes
 * painter->elements.
 */
struct SceneryNode
{
    PainterIndex element_idx;
    uint8_t span;
    int32_t next; /* pool index, or -1 */
};

/**
 * One tile's painter state, copied out for code outside the painter (tests, the
 * editor's consistency checks): the painter keeps it in its scenegrid
 * (painters/scenegrid.h), a 6-byte cell per tile and an 18-byte record only for
 * tiles that hold something, and nothing outside it reads those arrays.
 *
 * The element fields index painter->elements (-1 = none); scenery_head indexes
 * painter->scenery_pool (-1 = none).
 *
 * spans: combined span flags for all scenery on this tile (see enum SpanFlag) --
 * the directions in which tiles are waiting for us to draw, from locs larger
 * than 1x1. E.g. a 3x1 table going west-east has, from its west tile:
 * SPAN_FLAG_EAST, SPAN_FLAG_EAST | SPAN_FLAG_WEST, SPAN_FLAG_WEST. As the
 * underlays are drawn diagonally inwards from the corner, once each underlay
 * under a loc is drawn, the loc on top is drawn.
 *
 * terrain_levels: which cache levels' terrain meshes this tile's ground pass
 * emits, as a bitmask over levels 0..3. Normally just its own (1 << mesh_level);
 * the bridge push-down carries the source's bit so a shifted tile keeps
 * emitting the mesh it came with. Zero is legal and means "emit nothing" -- the
 * world builder clears the bits of levels that decoded no terrain mesh.
 * VIS_BELOW does NOT edit this set: the flag lowers visible_gte_level (the
 * reference's renderLevel, class112.method4161) and nothing else -- the mesh
 * stays on its own level and pops in its own traversal slot, after the tile
 * below fully retires.
 *
 * visible_gte_level: the tile is drawn when the UI's current view floor is >=
 * this value (tile_excluded_by_bridge_or_draw_mask). VisBelow can lower it
 * below paintgrid_level so a tile physically at paintgrid_level=2 is revealed
 * when viewing level 1. Set at init to the allocation level; overwritten after
 * world build by painter_tile_set_draw_level.
 *
 * paintgrid_level: the tile's level within the painter's grid; always the
 * level its index names.
 *
 * mesh_level: which original cache level's terrain mesh this tile renders --
 * provenance of geometry, not grid position: the bridge push-down keeps it,
 * so a shifted tile still indexes the right world terrain mesh. On non-bridge
 * columns it equals paintgrid_level.
 *
 * bridge_tile: the underpass tile's index (painter_coord_idx) for a surface
 * tile with one, else -1.
 */
struct PaintersTileView
{
    int sx;
    int sz;
    int wall_a;
    int wall_b;
    int wall_decor_a;
    int wall_decor_b;
    int ground_decor;
    int ground_object_bottom;
    int ground_object_middle;
    int ground_object_top;
    int scenery_head;
    int bridge_tile;
    unsigned spans;
    unsigned terrain_levels;
    int visible_gte_level;
    int paintgrid_level;
    int mesh_level;
    unsigned flags;
};

enum PaintersElementKind
{
    PNTRELEM_INVALID = 0,
    PNTRELEM_GROUND,
    PNTRELEM_SCENERY,
    PNTRELEM_WALL_A,
    PNTRELEM_WALL_B,
    PNTRELEM_GROUND_DECOR,
    PNTRELEM_WALL_DECOR,
    PNTRELEM_GROUND_OBJECT,
};

/** Widest loc footprint the painter tracks, per axis. Bounded by the uint8_t
 *  fields on NormalScenery; the largest real content is the rs2012 QBD arena
 *  floor at 20 tiles. */
#define PAINTER_SCENERY_MAX_SIZE 255

/** Flags on NormalScenery — draw-order hints for stacked locs / raised ground items. */
enum PaintersSceneryFlags
{
    /**
     * Ground item lifted onto a raiseobject loc (Client-TS GroundObject.height != 0).
     * Skipped in the scenery pass; emitted at tile completion after all locs.
     */
    PNTR_SCENERY_RAISED = 1 << 0,
    /**
     * Multi-tile loc that can host stacked scenery on its footprint. Undrawn
     * STACK_BASE elements block contained smaller locs (non-reference rule —
     * see docs/archive/2026-06/painter_bucket_vs_world3d.md "Loc stacking").
     */
    PNTR_SCENERY_STACK_BASE = 1 << 1,
    /**
     * Pseudo-loc standing in for a nested world view (a boat). `entity` is the
     * *view id*, not a scene element: the painter never emits a model command
     * for it. When the drain reaches it, it emits PNTR_CMD_BEGIN_WORLD, descends
     * into that view's own painter, and emits PNTR_CMD_END_WORLD on the way out.
     * @see painter_add_world_entity, painter_set_world_entity_view.
     */
    PNTR_SCENERY_WORLDENTITY = 1 << 2,
};

struct NormalScenery
{
    uint32_t entity;
    /*
     * Tile footprint, 1..PAINTER_SCENERY_MAX_SIZE.
     *
     * These were 4-bit fields, which silently clamped anything wider than 15.
     * A clamped footprint is not a cosmetic loss: compute_normal_scenery_spans
     * derives each covered tile's span flags from the clamped maximum, so the
     * loc stops waiting on the ground of the tiles past the cut and emits
     * early. The ground beyond then paints over it - a strip of terrain lying
     * on top of a floor. The rs2012 QBD arena floor (12x18 and 20x7 pieces) is
     * exactly that case; see docs/archive/2026-08/qbd_toridraw_streaks_debug.md.
     *
     * Full bytes land in what was padding, so the struct is the same size.
     */
    uint8_t size_x;
    uint8_t size_z;
    /** Reference Model.minY / bottomY — height above ground for spriteOccluded. */
    uint16_t model_height;
    /** Bitfield of PaintersSceneryFlags. */
    uint8_t flags;
};

struct GroundObject
{
    uint32_t entity;
};

enum WallSide
{
    WALL_SIDE_WEST = 1 << 0,        // 1
    WALL_SIDE_NORTH = 1 << 1,       // 2
    WALL_SIDE_EAST = 1 << 2,        // 4
    WALL_SIDE_SOUTH = 1 << 3,       // 8
    WALL_CORNER_NORTHWEST = 1 << 4, // 16
    WALL_CORNER_NORTHEAST = 1 << 5, // 32
    WALL_CORNER_SOUTHEAST = 1 << 6, // 64
    WALL_CORNER_SOUTHWEST = 1 << 7, // 128
};

struct Wall
{
    uint32_t entity;

    uint8_t side;
};

struct GroundDecor
{
    int entity;
    /** Slot occupant this element displaced, or -1. Only a *dynamic* add
     *  (painter_add_ground_decor_dynamic) ever displaces anything: a baked
     *  static decor keeps the tile until painter_reset_to_static hands it
     *  back, which is what this field is for. Static adds leave it -1 and it
     *  is never read for them. */
    int prev_slot;
};

enum ThroughWallFlags
{
    THROUGHWALL = 0x01,
    // THROUGHWALL = 0x100,
    // In OS1 and later, this is removed; only present in 2004scape.
    // THROUGHWALL_OUTSIDE = 0x200,
};

struct WallDecor
{
    uint32_t entity;

    // For throughwall, this specifies which side is the "outside".
    // enum WallSide side;
    struct
    {
        uint8_t _bf_side : 8;
        // In the 2004scape 0x100 is used to indicate an interior decor,
        // and 0x200 to indicate an exterior decor. 0x300 means draw both with same model.
        // In OS1 and deobs, this is removed and 0x100 represents both for throughwall always.
        // Both models are drawn before and after locs.
        // In this case, "side" represents the side of the wall that model_a is facing.
        // model_b faces the opposite side.
        uint8_t _bf_through_wall_flags : 8;
    };

    /** Reference Model.minY / bottomY — height above ground for spriteOccluded. */
    uint16_t model_height;
};

struct PaintersElement
{
    enum PaintersElementKind kind;

    // These are stored on the element because sometimes tiles refer to elements that are not on the
    // same tile.
    uint16_t sx;
    uint16_t sz;
    /*
     * source_level: cache level this element was placed at (painter_add_* slevel argument).
     * Fixed at add time; not updated when bridge push-down moves the element into another tile's
     * scenery_head via clone_scenery_chain. Can diverge from the host tile's paintgrid_level after
     * a bridge shift — painters must use paintgrid_level for footprint readiness, not source_level.
     */
    uint8_t source_level;

    union
    {
        struct NormalScenery _scenery;
        struct Wall _wall;
        struct GroundDecor _ground_decor;
        struct WallDecor _wall_decor;
        struct GroundObject _ground_object;
    };
};

enum PaintersCommandKind
{
    PNTR_CMD_INVALID = 0,
    PNTR_CMD_ELEMENT,
    PNTR_CMD_TERRAIN,
    /** Occluded terrain: hit-tested for picking but not rasterized. */
    PNTR_CMD_TERRAIN_PICK_ONLY,
    /** Descend into nested world view `_bf_entity` (0..PAINTER_MAX_WORLD_VIEWS-1). */
    PNTR_CMD_BEGIN_WORLD,
    /** Leave the nested world view `_bf_entity`; pairs with PNTR_CMD_BEGIN_WORLD. */
    PNTR_CMD_END_WORLD,
};

// Want to pack into 64 bits.
// 16 bits: Need 16 bits for world element idx.
// 18 bits: x,y 9 bits each = 18 bits (512x512)
// 3  bits: level (0-7)
// 4  bits: command (0-15) : scenery or terrain

// Either element or terrain.
// Entity:
// - 4  bits: kind = 1, CMD = Entity
// - 16 bits: world entity idx.
// Terrain:
// - 4  bits: kind = 2, CMD = Terrain
// - 16 bits: terrain x,y,z. (9 bits each)
struct PaintersElementCommand
{
    union
    {
        uint32_t _packed;

        struct
        {
            uint32_t _bf_kind : 4;
        };

        struct
        {
            uint32_t _bf_kind : 4;
            /* The scene index and the element KIND, side by side rather
             * than as one tagged id: a tagged id is 32 bits wide (the kind
             * sits at bit 28) and would not fit beside _bf_kind here. 20 bits
             * of index: TORIDRAW_SCENE_MAX_ELEMENTS is 131,072 (it was 16 for
             * 65,536). painter_command_element_id() puts the two back
             * together. */
            uint32_t _bf_entity : 20;
            uint32_t _bf_entity_kind : 4;
        } _entity;

        struct
        {
            uint32_t _bf_kind : 4;
            uint32_t _bf_terrain_x : 9;
            uint32_t _bf_terrain_z : 9;
            uint32_t _bf_terrain_y : 4;
        } _terrain;
    };
    /**
     * The scene element the command draws, resolved by the painter at emit
     * time: the tagged id for PNTR_CMD_ELEMENT, the tile's mesh element for
     * the two terrain kinds (from the painter's terrain_element table), -1
     * for the markers and for a terrain tile with no mesh. Saves the frame a
     * 2-3 dependent-load walk through the world's terrain entity pool per
     * terrain command (TORIRS_FRAME_TERRAIN_ID).
     */
    int32_t _element_id;
};

/** The tagged element id a PNTR_CMD_ELEMENT command names. */
static inline int
painter_command_element_id(struct PaintersElementCommand const* cmd)
{
    return ElementId_Raw(ElementId_Make(
        (enum ToriDraw_ElementKind)cmd->_entity._bf_entity_kind,
        (int)cmd->_entity._bf_entity));
}

/** Registry bound of nested world views, matching WORLDVIEW_MAX (local
 *  view slots; the deob's class61 table is a 16-bucket hash, not a bound).
 *  Also the descent depth cap. At most 64: the bucket painter keeps one bit
 *  per live view in a uint64_t. */
#define PAINTER_MAX_WORLD_VIEWS 64

/**
 * One nested world view as the parent painter sees it: which painter to descend
 * into, and where the camera sits once transformed into that view's tile space.
 * Rebuilt every frame alongside the pseudo-locs.
 *
 * A view bound with painter_set_world_entity_element has no painter: the
 * descent emits `element_id` alone between the view's two markers, and the
 * frame still composes the view's transform around it.
 */
struct PainterWorldEntityView
{
    struct Painter* painter;
    int camera_sx;
    int camera_sz;
    int camera_slevel;
    int active;
    /** Nonzero: draw `element_id` in place of painting `painter`. */
    int element_only;
    int element_id;
};

struct Painter;

struct PaintersProjectedVertex
{
    int x;
    int y;
    int z;
    int clipped;
};

typedef void (*PaintersProjectFn)(
    struct PaintersProjectedVertex* out,
    int scene_x,
    int scene_y,
    int scene_z,
    int camera_pitch,
    int camera_yaw,
    int camera_cot16,
    int near_clip,
    int screen_width,
    int screen_height,
    void* user);

/** Angle in units of (2π/2048); returns fixed-point sin (typically Q16). */
typedef int (*PaintersSinFn)(int angle_r2pi2048, void* user);

/* Bake grid parameters (must match between bake tool and runtime).
 * Pitch covers the orbit / free-cam range the app actually produces (scene-reset
 * uses 450; shake clamps 128..383; orbit can go higher). Y sweep and the pitch-
 * height offset must reach typical orbit eye heights (~1600), not the old 600
 * stub that left every sample behind the near plane. */
#ifndef PCULL_PITCH_MIN
#define PCULL_PITCH_MIN 128
#endif
#ifndef PCULL_PITCH_MAX
#define PCULL_PITCH_MAX 512
#endif
#ifndef PCULL_PITCH_STEP
#define PCULL_PITCH_STEP 32
#endif
#ifndef PCULL_YAW_STEP
#define PCULL_YAW_STEP 64
#endif
#ifndef PCULL_FRUSTUM_Y_START
#define PCULL_FRUSTUM_Y_START (-500)
#endif
#ifndef PCULL_FRUSTUM_Y_END
#define PCULL_FRUSTUM_Y_END 1500
#endif
#ifndef PCULL_Y_STEP
#define PCULL_Y_STEP 128
#endif
#ifndef PCULL_Y_GRANULARITY
#define PCULL_Y_GRANULARITY 1
#endif
/** Camera-height term in pcull_pitch_height (scene units). */
#ifndef PCULL_PITCH_HEIGHT_OFFSET
#define PCULL_PITCH_HEIGHT_OFFSET 1600
#endif

struct PaintersCullMap
{
    uint8_t* visibility;
    int radius;
    int pitch_levels;
    int yaw_levels;
    int grid_side;
    int all_visible;
};

/** Max |dz| (eye-relative tiles) the per-frame span table can cover. Must fit
 * radius 25 plus the largest orbit-eye offset (~40 at 300% zoom). */
#ifndef PAINTERS_CULLSPAN_MAX_DZ
#define PAINTERS_CULLSPAN_MAX_DZ 96
#endif
#define PAINTERS_CULLSPAN_ROWS (2 * PAINTERS_CULLSPAN_MAX_DZ + 1)

struct PaintersCullSpanParams
{
    int pitch;
    int yaw;
    /** Down-positive eye-to-ground offset in scene units (matches bake `ph`). */
    int eye_height;
    int y_lo;
    int y_hi;
    int near_clip;
    int far_clip;
    int screen_width;
    int screen_height;
    /** Mirror of ToriDraw_Camera's projection knobs, and they must be the SAME
     *  values the frame is drawn with — see the note at the focal computation
     *  in painters_cullspan.u.c. projection_mode selects; see graphics/projection.h. */
    int projection_mode;
    int projection_scale;
    int fov_rpi2048;
    int dz_min;
    int dz_max;
};

struct PaintersCullSpan
{
    int16_t row_min[PAINTERS_CULLSPAN_ROWS];
    int16_t row_max[PAINTERS_CULLSPAN_ROWS];
    int dz_min;
    int dz_max;
    int empty;
};

void
painters_cullspan_build(
    struct PaintersCullSpan* span,
    const struct PaintersCullSpanParams* params);

/** Build cullmap at runtime (CPU bake).
 * project and sin_fn are required; both receive the same user pointer.
 *
 * camera_cot16 is the resolved projection multiplier the bake assumes (see
 * toridraw_projection_cot16). It used to be a bare 512 buried in the frustum test,
 * which silently baked a scale-512 frustum no matter what the camera projected
 * with; pass what the frame will actually use. The bake is conservative
 * (padding + dilation), so it tolerates being slightly wide but not narrow. */
struct PaintersCullMap*
painters_cullmap_build(
    int radius,
    int near_clip_z,
    int screen_width,
    int screen_height,
    int camera_cot16,
    PaintersProjectFn project,
    void* user,
    PaintersSinFn sin_fn);

struct PaintersCullMap*
painters_cullmap_new_nocull(void);

/** Load from packed visibility bytes (e.g. file read by caller). Caller frees with
 * painters_cullmap_free. */
struct PaintersCullMap*
painters_cullmap_from_blob(
    const uint8_t* data,
    size_t nbytes,
    int radius);

void
painters_cullmap_free(struct PaintersCullMap* cm);

/** Visible-bit count in the (pitch, yaw) slice (0 when empty / nocull-null). */
int
painters_cullmap_slice_visible_count(
    const struct PaintersCullMap* cm,
    int pitch,
    int yaw);

void
painter_set_cullmap(
    struct Painter* painter,
    struct PaintersCullMap* cm);

/** Install a per-frame analytic span cull (clears cullspan_active when span is
 * NULL or empty). Takes precedence over the baked cullmap bit test. */
void
painter_set_cullspan(
    struct Painter* painter,
    const struct PaintersCullSpan* span);

/** Returns the painter's live cullspan when active, else NULL. */
const struct PaintersCullSpan*
painter_get_cullspan(const struct Painter* painter);

struct SceneOccluders;

/** Install (or clear, with NULL) the planar occluder set for this painter.
 * Takes ownership: painter_free / a subsequent set frees the previous set. */
void
painter_set_occluders(
    struct Painter* painter,
    struct SceneOccluders* occ);

struct SceneOccluders*
painter_get_occluders(struct Painter* painter);

void
painter_set_camera_angles(
    struct Painter* painter,
    int pitch,
    int yaw);

/** Centre the draw box on (sx, sz). Distance / wall / seed logic stays
 * eye-relative (the camera tile passed to painter_paint_*). Pass sx=sz=-1 to
 * clear and fall back to the eye tile (fuzz / tests default). */
void
painter_set_draw_center(
    struct Painter* painter,
    int sx,
    int sz);

/**
 * Scene.drawDistance — paint-box / occluder footprint radius in tiles.
 * Clamped to [25, 90] (deob Scene.setDrawDistance). Default 25.
 */
void
painter_set_draw_distance(
    struct Painter* painter,
    int draw_distance);

int
painter_get_draw_distance(const struct Painter* painter);

/** Bitmask of levels to draw (bits 0-3 for levels 0-3). Default 0xF = all levels. */
void
painter_set_level_mask(
    struct Painter* painter,
    uint8_t mask);

/** Draw only levels lo through hi inclusive (0-based). */
void
painter_set_level_range(
    struct Painter* painter,
    int lo,
    int hi);

/** Bitmask: which scratch contexts painter_new allocates up front (see painters_bucket / world3d /
 * distancemetric). */
enum PainterNewContextFlags
{
    PAINTER_NEW_CTX_BUCKET = 1u << 0,
    PAINTER_NEW_CTX_WORLD3D = 1u << 1,
    PAINTER_NEW_CTX_DISTMETRIC = 1u << 2,
};

struct Painter*
painter_new(
    int width, //
    int height,
    int levels,
    uint32_t init_contexts);

void
painter_free(
    struct Painter* painter //
);

int
painter_max_levels(struct Painter* painter);

void
painter_tile_view(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    struct PaintersTileView* out);

struct PaintersElement*
painter_element_at(
    struct Painter* painter, //
    int element);

/**
 * The LinkBelow push-down of one column (reference World.pushDown): every
 * level's tile moves one level down (1 -> 0, 2 -> 1, 3 -> 2, its walls, decor
 * and scenery chain with it), the old level-0 tile becomes the level-3
 * underpass slot (PAINTERS_TILE_FLAG_BRIDGE), and the new level-0 tile links
 * to it so its underpass draws first. paintgrid_level follows each tile to its
 * new level; mesh_level stays the source's, so a shifted tile still draws the
 * terrain mesh it came with.
 */
void
painter_tile_push_down_column(
    struct Painter* painter,
    int sx,
    int sz);

/** Replace the set of cache-level terrain meshes this tile's ground pass emits.
 *  See PaintersTileView::terrain_levels. `levels` is a bitmask over 0..3; 0 means
 *  the tile emits no terrain at all. */
void
painter_tile_set_terrain_levels(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    unsigned levels);

/** The current terrain-mesh set for a tile (see painter_tile_set_terrain_levels). */
unsigned
painter_tile_get_terrain_levels(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel);

void
painter_tile_set_draw_level(
    struct Painter* painter, //
    int sx,
    int sz,
    int slevel,
    int draw_level);

int
painter_add_normal_scenery(
    struct Painter* painter, //
    int sx,
    int sz,
    int slevel,
    int entity,
    int size_x,
    int size_y,
    int model_height);

/** Like painter_add_normal_scenery, with PaintersSceneryFlags (e.g. RAISED, STACK_BASE). */
int
painter_add_normal_scenery_ex(
    struct Painter* painter, //
    int sx,
    int sz,
    int slevel,
    int entity,
    int size_x,
    int size_y,
    int model_height,
    uint8_t flags);

void
painter_mark_static_count(struct Painter* painter);

/**
 * The world's terrain planes, read in place -- the painter keeps no copy of
 * either:
 *
 *   terrain_element  the element id each terrain mesh draws with
 *                    (World.terrain_element, indexed like the painter's tiles
 *                    over sx, sz, mesh level; -1 where no mesh), stamped on
 *                    terrain commands by the paint walk.
 *   ground_heights   the heightmap's corner heights (heights_width x
 *                    heights_height x levels), handed to the scene's
 *                    occluders for their ground tests.
 *
 * Bound once per painter, before its first paint; the planes must outlive
 * the painter (both are the scene's, and a scene swap moves them together).
 */
void
painter_bind_terrain(
    struct Painter* painter,
    int32_t const* terrain_element,
    int16_t const* ground_heights,
    int heights_width,
    int heights_height);

int
painter_terrain_element_at(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel);

/**
 * The per-cycle dynamic pass, bracketed. Between the two, painter_add_normal_scenery(_ex),
 * painter_add_world_entity, painter_add_wall and painter_add_ground_decor_dynamic are
 * RECORDED rather than applied (they return -1). Commit compares the record
 * with the previous cycle's: identical, and the static set untouched since,
 * means the tiles already hold exactly what a rebuild would produce, so the
 * tear-down (painter_reset_to_static) and the re-add are both skipped --
 * all-or-nothing, so insertion-order ties are preserved. Otherwise it resets
 * and replays the record in order. Returns 1 when it rebuilt, 0 when it
 * skipped.
 *
 * TORIRS_PAINTER_DYN_SKIP=0 turns the journal off: begin is then
 * painter_reset_to_static and the adds apply immediately, as they always did.
 */
void
painter_dynamics_begin(struct Painter* painter);

int
painter_dynamics_commit(struct Painter* painter);

/** Test hook: 1/0 forces the journal on/off for this painter, -1 follows the env knob. */
void
painter_set_dynamics_skip(
    struct Painter* painter,
    int enabled);

/** Toggle suppression of the single-slot wall / wall_decor / ground_decor
 *  registrations. Set around a runtime loc spawn (WorldBuilder_ApplyLocChange)
 *  so reusing the build path doesn't assert on / clobber the baked static tile
 *  slots; the spawned loc draws via the per-frame scenery pass instead. */
void
painter_set_suppress_slot_registration(struct Painter* painter, int suppress);

/** 0 when TORIRS_NO_GROUND_DECOR is set: every painter variant skips its
 *  ground-decor emit. A bisection knob for "is that geometry decor or floor?",
 *  which a screenshot cannot answer — shape-22 locs (floor plates, paths, the
 *  Inferno's lava floor planes) read exactly like terrain. Read once. */
int
painter_ground_decor_enabled(void);

void
painter_reset_to_static(struct Painter* painter);

/** Which store refused an element (painter_refused_count). */
enum PainterPool
{
    PAINTER_POOL_NONE = 0,
    PAINTER_POOL_ELEMENTS,
    PAINTER_POOL_SCENERY,
    PAINTER_POOL_RECORDS,
};

/** The registrations the painter refused because a store was at its ceiling
 *  (the static build's plus the last dynamic cycle's): those elements are not
 *  drawn. 0 normally. `out_pool`, `out_used`, `out_limit` (each optional)
 *  name the store that refused first, how full it is and its ceiling. An add
 *  at a ceiling skips its element, counts it and links nothing; the client
 *  log gets one "painter: ... full" line when the count changes. */
int
painter_refused_count(
    struct Painter const* painter,
    enum PainterPool* out_pool,
    int* out_used,
    int* out_limit);

/** The store's name for a message: "element list", "scenery pool", "tile records". */
const char*
painter_pool_name(enum PainterPool pool);

/** Lower the ceilings below the index type's (a test reaches the refusal
 *  path with a few elements; 0 keeps a ceiling as it is). Never raises one
 *  past what the index type can name. */
void
painter_set_limits(
    struct Painter* painter,
    int max_elements,
    int max_scenery_nodes,
    int max_records);

#define WALL_A 0
#define WALL_B 1

/** Free the exclusive wall_a/wall_b tile slot(s) whose painter element renders
 *  `entity` (a scene element id). Used when a runtime loc change removes a wall
 *  loc: the baked static painter element stays in the list but must stop
 *  claiming the tile slot, both so the dead wall stops being referenced and so
 *  a replacement wall (re-registered per frame) can claim the slot without
 *  tripping the add-time assert. */
void
painter_release_wall(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity);

/** The normal-scenery counterpart of painter_release_wall: unlink every baked
 *  static scenery element on `(sx, sz, slevel)`'s chain that renders `entity`
 *  from its whole footprint, so a runtime loc change stops the dead loc being
 *  drawn.
 *
 *  Not cosmetic bookkeeping. Scene element ids are recycled: when a `loc_del` /
 *  `loc_change` frees the old loc's scene element and the replacement is
 *  allocated the same id, the abandoned static painter element starts rendering
 *  the NEW model — so the loc draws twice, once at the stale element's place in
 *  the back-to-front order and once at its own, and everything emitted between
 *  the two is overpainted by the second. `painter_reset_to_static` cannot help:
 *  the stale element is below `static_element_count` and that is exactly the
 *  range it preserves. */
void
painter_release_scenery(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity);

/** The decoration counterpart: clear `(sx, sz, slevel)`'s baked wall decor
 *  and ground decor slots that render `entity`. Same reason as
 *  painter_release_scenery -- a slot left naming a freed scene element draws
 *  whichever loc that id is handed to next, wherever it stands, on the level
 *  of THIS tile (the editor's level row then shows another level's loc). The
 *  baked ground decor is unlinked even from under this frame's dynamic ones. */
void
painter_release_decor(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity);

int
painter_add_wall(
    struct Painter* painter, //
    int sx,
    int sz,
    int slevel,
    int entity,
    int wall_ab,
    int side);

int
painter_add_wall_decor(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity,
    int wall_ab,
    int side,
    int through_wall_flags,
    int model_height);

int
painter_add_ground_decor(
    struct Painter* painter, //
    int sx,
    int sz,
    int slevel,
    int entity);

/** Ground decor for a loc spawned at RUNTIME (a zone LOC_ADD_CHANGE), which
 *  world_cycle re-registers every frame after painter_reset_to_static has
 *  truncated the previous frame's copy.
 *
 *  Two differences from painter_add_ground_decor, both from that lifetime: it
 *  claims an occupied tile slot instead of asserting on one (a spawn can land
 *  on a tile that baked its own floor decor), and it records what it displaced
 *  so the reset can put it back.
 *
 *  Registering these as ordinary scenery -- which is what the per-frame pass
 *  did before this existed -- is not just a category error. Ground decor is
 *  emitted in a tile's BASE step, which is ahead of every scenery element whose
 *  footprint covers that tile; scenery is emitted after the base step and is
 *  ordered against the other scenery on the tile. So a puddle spawned under a
 *  big NPC drew *over* the NPC whenever its own tile sorted nearer than the
 *  NPC's anchor (Xarpus' acid). As decor it is underneath by construction. */
int
painter_add_ground_decor_dynamic(
    struct Painter* painter, //
    int sx,
    int sz,
    int slevel,
    int entity);

#define GROUND_OBJECT_BOTTOM 0
#define GROUND_OBJECT_MIDDLE 1
#define GROUND_OBJECT_TOP 2

/**
 * Register a ground-object slot on a tile (bottom / middle / top).
 *
 * Production obj stacks go through painter_add_normal_scenery_ex with
 * PNTR_SCENERY_RAISED when lifted onto a raiseobject loc — see
 * docs/archive/2026-06/painter_bucket_vs_world3d.md "Loc stacking". This API remains for the
 * painter fuzzer and for flat (height==0) piles; middle/top are unused.
 */
int
painter_add_ground_object(
    struct Painter* painter, //
    int sx,
    int sz,
    int slevel,
    int entity,
    int bottom_middle_top);

struct PaintersBuffer
{
    struct PaintersElementCommand* commands;
    int command_count;
    int command_capacity;
};

struct PaintersBuffer*
painter_buffer_new();

/** Frees a buffer from painter_buffer_new and its commands. NULL ok. */
void
painter_buffer_free(struct PaintersBuffer* buffer);

int
painter_paint(
    struct Painter* painter, //
    struct PaintersBuffer* buffer,
    int camera_sx,
    int camera_sz,
    int camera_slevel);

int
painter_paint3(
    struct Painter* painter, //
    struct PaintersBuffer* buffer,
    int camera_sx,
    int camera_sz,
    int camera_slevel);

int
painter_paint4(
    struct Painter* painter, //
    struct PaintersBuffer* buffer,
    int camera_sx,
    int camera_sz,
    int camera_slevel);

/**
 * Like painter_paint4 (distance-bucket queue + insertion-sort scenery), but uses a full
 * tile_paints memset on native and targeted bbox clear on Emscripten/WASM.
 */
int
painter_paint4_1(
    struct Painter* painter, //
    struct PaintersBuffer* buffer,
    int camera_sx,
    int camera_sz,
    int camera_slevel);

/**
 * Bind view `view_id`'s painter and its view-space camera onto `painter`, so
 * the bucket drain can descend into it when it reaches that view's pseudo-loc.
 * Cleared wholesale by painter_clear_world_entity_views; both are per-frame.
 */
void
painter_set_world_entity_view(
    struct Painter* painter,
    int view_id,
    struct Painter* view_painter,
    int camera_sx,
    int camera_sz,
    int camera_slevel);

/**
 * Bind view `view_id` as ONE scene element rather than a painter: when the
 * drain reaches the view's pseudo-loc it emits BEGIN_WORLD, `element_id`,
 * END_WORLD, and walks none of the view's tiles. A flattened sailing hull
 * drawn as a prebuilt outline (render/wev_flat_outline.c) is bound this way.
 * Cleared with the other bindings by painter_clear_world_entity_views.
 */
void
painter_set_world_entity_element(
    struct Painter* painter,
    int view_id,
    int element_id);

void
painter_clear_world_entity_views(struct Painter* painter);

/**
 * Register the per-frame pseudo-loc that carries nested view `view_id` in this
 * painter's draw order. Transient exactly like every other dynamic: the next
 * painter_reset_to_static drops it.
 *
 * `sx`/`sz` are the MIN corner of the footprint and `size_x`/`size_z` its tile
 * extent — not the entity's centre. The footprint is the axis-aligned bound of
 * the hull ROTATED by its current heading, so it changes shape as the boat
 * turns and the caller must recompute it every frame (@see Wev_FootprintTiles).
 * A fixed 1x1 under-covers: the drain wakes only the tiles inside this
 * rectangle and sorts neighbouring locs against its extent, so a long hull
 * pinned to one tile lets scenery beside it sort in front.
 */
int
painter_add_world_entity(
    struct Painter* painter,
    int level,
    int sx,
    int sz,
    int view_id,
    int model_height,
    int size_x,
    int size_z);

/*
 * The paint walk's census, always on: walks this frame, walks whose inputs
 * (camera tile and level, cull span, draw distance, level mask) were the
 * previous walk's -- what a cached walk would hit -- tiles popped, commands
 * emitted and how many of those were entities rather than static scenery.
 * A renderer that prints frame statistics reads and clears it; every other
 * renderer lets it run for the life of the process, hence 64-bit.
 */
struct TorirsPaintCensus
{
    uint64_t walks;
    uint64_t same_inputs;
    uint64_t pops;
    uint64_t commands;
    uint64_t entity_commands;
};
extern struct TorirsPaintCensus g_torirs_paint_census;

int
painter_paint_bucket(
    struct Painter* painter, //
    struct PaintersBuffer* buffer,
    int camera_sx,
    int camera_sz,
    int camera_slevel);

/** Collect the visible world set for a depth-buffered renderer. This retains
 * tile/level/frustum/bridge/occluder decisions but deliberately omits painter
 * wavefront and distance ordering. */
int
painter_collect_visible_depth(
    struct Painter* painter,
    struct PaintersBuffer* buffer,
    int camera_sx,
    int camera_sz,
    int camera_slevel);

int
painter_paint_world3d(
    struct Painter* painter, //
    struct PaintersBuffer* buffer,
    int camera_sx,
    int camera_sz,
    int camera_slevel);

/* ---- a few zones built again ---------------------------------------------- */

/* Scene elements, by index: 1, it is one of them. */
struct PainterPatchSet
{
    uint8_t const* has;
    int count;
};

/*
 * A window round an edit was built again (`from`, its painter, whose elements are of
 * the same scene), and stands at (`dx`, `dz`) tiles in `to`'s. The static elements
 * `gone` leave `to`, the static elements `come` of `from` take their places, and the
 * tiles of the zones marked in `zones` (8 x 8 tiles; x + z * `from`'s zones a side)
 * get their levels. No footprint of either reaches out of `from`. What a cycle had
 * registered in `to` is dropped, as at the next cycle's begin.
 */
void
painter_patch(
    struct Painter* to,
    struct Painter const* from,
    int dx,
    int dz,
    uint8_t const* zones,
    struct PainterPatchSet gone,
    struct PainterPatchSet come);

/* ---- a built scene's painter as bytes (world/world_wire.h) -------------- */

struct ToriDraw_WireOut;
struct ToriDraw_WireIn;

/* The static set a finished build left, occluders included. */
void
painter_wire_put(
    struct ToriDraw_WireOut* out,
    struct Painter const* painter);

/*
 * The reader, some units at a time: Begin looks over the stream and copies
 * nothing, and its bytes stay to the end. Into `painter`, a fresh one for the
 * same window; every scene element id it names is the map's.
 */
enum PainterWireSection
{
    PAINTER_WIRE_HEAD = 0,
    PAINTER_WIRE_CELLS,
    PAINTER_WIRE_CONTENTS,
    PAINTER_WIRE_NODES,
    PAINTER_WIRE_ELEMENTS,
    PAINTER_WIRE_PAINTS,
    PAINTER_WIRE_OCCLUDERS,
    PAINTER_WIRE_SECTIONS
};

struct PainterWireReader
{
    struct ToriDraw_WireSection sections[PAINTER_WIRE_SECTIONS];
    struct ToriDraw_WireCursor cursor;
    int head[16];
    size_t occluder_bytes;
};

void
PainterWireReader_Begin(
    struct PainterWireReader* self,
    struct ToriDraw_WireIn* in);

uint32_t
PainterWireReader_Units(struct PainterWireReader const* self);

void
PainterWireReader_Read(
    struct PainterWireReader* self,
    struct Painter* painter,
    struct ToriDraw_WireMap const* map,
    uint32_t units);

/* All of it is read. */
void
PainterWireReader_End(
    struct PainterWireReader const* self,
    struct Painter* painter);

#endif

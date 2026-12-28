#ifndef WORLD_BUILDER_H
#define WORLD_BUILDER_H

#include "engine/world_builder/world_paint.h"
#include "engine/world_builder/world_wire_parts.h"
#include "world/world.h"
#include "engine/world_builder/world_asset_source.h"
#include "engine/torirs_lowmem.h"
#include "contour_ground_queue.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct CacheProvider;
struct ToriDraw_Scene;
struct VarPManager;
struct Blendmap;
struct Overlaymap;
struct TerrainShapeMap;
struct DecorBuildMap;
struct Lightmap;
struct SharelightMap;
struct Shademap2;
struct FlagMap;
struct OccluderBuildmap;
struct SceneOccluders;
struct ToriRS_MapFloor;
struct WorldBuilder;
struct WorldEdit;

/* ------------------------------------------------------------------ */
/* World layouts (docs/MAPED_DESIGN.html #world)                       */
/* ------------------------------------------------------------------ */

/**
 * Who fills the scene, and how it reacts to a change.
 *
 * STATIC is the game: bake a window, free the build maps, rebuild whole
 * windows. EDIT (engine/world_builder/edit/) runs the same bake but keeps the
 * terrain build maps resident, gives every placement a stable handle, and
 * applies a tile or loc change as a local invalidation that one flush per frame
 * remeshes. The renderer, the painter and the scene API are the same for both.
 */
enum WorldBuilderLayout
{
    WORLD_BUILDER_LAYOUT_STATIC = 0,
    WORLD_BUILDER_LAYOUT_EDIT = 1,
};

/** One loc placement, in scene tiles, as the map lists it. */
struct World_LocPlacement
{
    int scene_x;
    int scene_z;
    int level;
    int loc_id;
    int shape;
    int angle;
};

/**
 * The window a rebuild bakes: a REBUILD_NORMAL zone centre (zone_center_x >= 0,
 * scene_size tiles square) or an explicit square list (zone_center_x < 0,
 * `chunks_xz` = (map_x, map_z) pairs, borrowed for the call).
 */
struct WorldBuilderWindow
{
    int zone_center_x;
    int zone_center_z;
    int scene_size;
    const int* chunks_xz;
    int chunk_count;
};

/** WorldBuilderOps.flush answers. */
enum WorldBuilderFlush
{
    /** Every queued change is on screen. */
    WORLD_BUILDER_FLUSH_OK = 0,
    /** A change this layout cannot apply locally (EDIT: a LINK_BELOW bridge
     *  flag moves painter tiles between levels) is queued: the caller re-runs
     *  the window's bake from the provider, which already holds the edit. The
     *  caller does it, not the flush, because a rebuild must drain the world's
     *  entity-removed events first and only the caller owns that drain. */
    WORLD_BUILDER_FLUSH_REBUILD = 1,
};

/** No placement. A handle is otherwise opaque and >= 0. */
#define WORLD_BUILDER_HANDLE_NONE (-1)

/**
 * The builder interface of the design's #world section. One table per layout;
 * a builder points at one (WorldBuilder_SetLayout). Call through the
 * WorldBuilder_* dispatchers below, which state each entry's contract.
 */
struct WorldBuilderOps
{
    /** "static" | "edit": what logs and tests print. */
    const char* name;
    /** Both layouts: the full bake of a window. */
    void (*rebuild_window)(
        struct WorldBuilder* builder,
        const struct WorldBuilderWindow* window);
    /** EDIT: one tile's authored-derived floor (heights resolved). STATIC has
     *  none (NULL): its answer to an edit is a window rebuild. */
    void (*tile_set)(
        struct WorldBuilder* builder,
        int scene_x,
        int scene_z,
        int level,
        const struct ToriRS_MapFloor* floor);
    /** Place a loc; returns its placement handle. */
    int (*loc_place)(
        struct WorldBuilder* builder,
        const struct World_LocPlacement* placement);
    /** Remove the placement a handle names. */
    void (*loc_remove)(
        struct WorldBuilder* builder,
        int placement_handle);
    /** EDIT: remesh dirty tiles, relight, recollide. STATIC: nothing queued. */
    int (*flush)(struct WorldBuilder* builder);
};

extern const struct WorldBuilderOps g_world_builder_ops_static;
extern const struct WorldBuilderOps g_world_builder_ops_edit;

/** Longest placement op label a hidden record keeps, NUL included -- the
 *  width of a zone LOC_ADD_CHANGE_V2 op label (SpawnContinuation loc_ops). */
#define WORLD_BUILDER_HIDDEN_LOC_OP_LEN 32

/*
 * A placement a multiloc hid (-1), remembered so a varp change can bring it back.
 *
 * The reference never drops such a placement. A loc with a transform table is a
 * DynamicObject that stays in the scene with its BASE id, and its model is
 * re-resolved on every draw: `method4108` walks the transform table and answers
 * null for a -1 rung, `method4109` then draws nothing -- and draws the child
 * again the frame the varbit changes (Deobfuscator/src_osrs239/deob/
 * class123.java, runelite's DynamicObject). This port resolves a multiloc ONCE,
 * when it places it, so the static build, the instance build and
 * WorldBuilder_ApplyLocChange write the skipped placement down here instead,
 * keyed on the tile, the level and the loc LAYER (World_SceneryFindAt's key).
 *
 * `op_flags`/`ops` are the placement's OWN menu, the same pair a zone
 * LOC_ADD_CHANGE_V2 carries (App_WorldLocChangeOps): the scene loc owns them in
 * the reference, so they survive the hide with it. A map placement has none
 * (0x1f, every label ""); a zone change that lands while its multiloc is -1
 * stamps its pair on the record (WorldBuilder_HiddenLocSetOps), and the
 * re-placement hands it back to the loc-change path.
 */
/*
 * A build's ZONE FACTS (world_zone_facts.u.c): what the zone reuse rules read
 * of it -- its window, kind and options, which of its 13 x 13 zones are safe
 * to keep (off the edge ring, reached by no large or edge-bound loc, nothing
 * missing about them), and an instance's templates. Plain data, no address:
 * it crosses the world rebuild's wire as bytes, and the scene keeps a copy.
 */
struct WorldZoneFacts
{
    uint32_t magic;
    int32_t kind; /* enum WorldBuildKind */
    int32_t base_tile_x;
    int32_t base_tile_z;
    int32_t size_tiles;
    /* Zones a side. */
    int32_t size;
    struct ToriRS_LowMem lowmem;
    int32_t lowmem_level_only;
    int32_t lowmem_level;
    /* Marks made, for the telemetry: locs that made zones unsafe (large,
     * edge-bound), and what the build missed (a loc's config, multiloc
     * child or model; a sequence; an overlay texture). */
    struct WorldZoneFactsMarks
    {
        int32_t unsafe_large;
        int32_t unsafe_edge;
        int32_t missing_loc;
        int32_t missing_seq;
        int32_t missing_texture;
    } marks;
    /* By zone, zx + zz * size: safe to keep, from or into this window; and
     * not to be kept INTO this window (a loc drawn in its rest pose because
     * its sequence was not resident: a window that had the sequence sent
     * the model posed by it). */
    uint8_t safe[13 * 13];
    uint8_t not_into[13 * 13];
    int32_t templates[4][13 * 13];
};

/** The zone reuse rule (ToriDraw_ZoneReuseRule) on two builds' facts: may the
 *  zone at world zone (zone_x, zone_z), drawn as `drawn_facts` built it, be
 *  kept by the window `next_facts` built? */
bool
WorldZoneFacts_Reusable(
    const void* drawn_facts,
    const void* next_facts,
    int zone_x,
    int zone_z);

struct WorldBuilderHiddenLoc
{
    int scene_x;
    int scene_z;
    int level;
    int loc_id;
    int shape;
    int angle;
    /** 5-bit shown mask, bit 0 = op1. */
    int op_flags;
    /** Replacement label per slot; "" keeps the loctype's. */
    char ops[5][WORLD_BUILDER_HIDDEN_LOC_OP_LEN];
};

/*
 * One build's diagnostic counters (TORIRS_REBUILD_TIMING, TORIRS_SCENERY_CENSUS).
 * Reset at a build's begin, reported at its end. On the builder rather than in
 * file statics so a build stepped across frames reports its own models, not
 * whatever another builder placed in between.
 */
struct WorldBuilderStats
{
    double model_convert_ms; /* ModelFromToriRS + merge */
    double model_transform_ms; /* apply_transforms + SD strip + bounds */
    int model_builds;
    int model_srcs;
    /* Why a placement had to build its own model. */
    int share_hit;
    int share_clone;
    int share_proto;
    int share_no_contour;
    int share_no_sharelight;
    int share_no_seq;
    /* Scenery model heap census (world_builder.c says what each half means). */
    int census_proto_n;
    size_t census_proto_b;
    int census_dup_n;
    size_t census_dup_b;
    int census_unique_n;
    size_t census_unique_b;
};

/*
 * merge_normals' scratch hash (world_sharelight.u.c): buckets the other model's
 * vertex positions. Grow-only within a build, stamped with `serial` instead of
 * cleared, released with the transient build maps.
 */
struct WorldBuilderSlh
{
    uint32_t* head; /* bucket -> first chain index */
    int32_t* next; /* per-inserted-vertex chain link, -1 ends */
    uint32_t* serial; /* bucket stamp; matches `build` if live */
    int bucket_cap;
    int next_cap;
    uint32_t build;
    /* What a lent placement's lighting writes before its colours are
     * interned (ToriDraw_LitColoursBeginWrite): 3 * colour_faces entries. */
    uint16_t* colours;
    int colour_faces;
};

/*
 * Cursors of RebuildCenterzoneEnd's three long passes. Each pass is a helper the
 * blocking End runs to completion and the stepped build runs one unit at a
 * time (WorldBuilder_BuildStep); the cursor is all that differs.
 */
/* One map square's scenery, a slice of its loc list at a time. */
struct WorldBuildSquareScenery
{
    /* The square's minimap walls and mapfunctions are painted. */
    int started;
    int loc_index;
    /* TORIRS_SCENERY_DEBUG counters, carried across the slices. */
    int dbg_total;
    int dbg_no_config;
    int dbg_no_resolve;
    int dbg_oob;
    int dbg_added;
    int dbg_level[8];
    int dbg_shape[32];
};

struct WorldBuildContour
{
    int index;
    int count;
};

struct WorldBuildTerrainMesh
{
    /* 0 = blend + sunlight not built yet, then one level per unit. */
    int stage;
    int level;
    /* TORIRS_TERRAIN_DEBUG counters, carried across the levels. */
    int dbg_active;
    int dbg_inactive;
    int dbg_no_model;
    int dbg_added;
};

struct WorldBuildLighting
{
    /* enum in world_zone_build.u.c: the zones, done. */
    int stage;
    /* The next zone in WorldBuildZones::order. */
    int at;
    /* TORIRS_REBUILD_TIMING's zones line. */
    double t_model;
    double t_light;
};

/**
 * One loc element of a build, from its placement to its zone's turn
 * (world_zone_build.u.c). The scenery stage PLACES it -- element id, world
 * record, painter entry, collision, shadow, light registration -- and its
 * model is made, contoured, posed and lit when the zone it stands in is
 * finished, or a neighbour's light needs it, whichever is first.
 */
struct WorldBuildPlacement
{
    int32_t element_id;
    int32_t loc_id;          /* the map's loc: whose config the contour pass reads */
    int32_t config_id;       /* what its transforms resolved to: whose model it is */
    int32_t seq_id;          /* the sequence it plays, -1 none */
    int32_t light;           /* its SharelightMap entry, -1: lit when its model is built */
    int16_t zone;            /* the zone it is finished with: its position's */
    int16_t x;               /* the tile it is anchored on */
    int16_t z;
    uint16_t height; /* what its place was given; its model's, when made */
    uint8_t level;
    uint8_t shape;
    uint8_t rotation;
    uint8_t deferred_angle;
    uint8_t post_orient;
    uint8_t size_x;
    uint8_t size_z;
    uint8_t positioned; /* its element was put on its tile (scenery_element_position_init) */
    uint8_t binds_seq;  /* its shape binds its sequence (a roof's does not) */
    uint8_t shared;     /* sharelight, else default-lit; read only with a light entry */
    uint8_t modelled;   /* its model is made */
};

/** The last answer of scenery_model_ask, for one map square's slice of locs
 *  (cleared at the start of each: world_builder_square_scenery_step). */
struct WorldBuildModelAsk
{
    int asked;
    int config_id;
    int shape;
    int missing;   /* a model of it cannot be had */
    int available; /* it draws something */
    int height;    /* as it will stand: resized and offset, 0 or more */
};

/** The build's placements, in placement order, and by zone once the zones'
 *  turn comes. Freed with the build maps. */
struct WorldBuildZones
{
    struct WorldBuildPlacement* placements;
    int placement_count;
    int placement_cap;
    int size;   /* zones a side */
    int* order; /* every zone, nearest the centre first */
    int finished; /* order[0 .. finished) are final */
    int taken;    /* of them, WorldBuilder_TakeFinishedZone has given */
    /* Placements by zone: members[member_first[z] .. member_first[z + 1]). */
    int* members;
    int* member_first;
    /* The config the zone's last model was made from: a zone's members come
     * by loc id, as a square lists them. Good for one zone's unit. */
    struct ToriRS_Location* config;
    int config_id;
    /* WorldBuilder_NextZoneWants: the ids of one answer, id + 1 (0: free). */
    int32_t* wanted;
    /* Models a build that loads them late never got: their locs have a place
     * and draw nothing. */
    int models_missing;
    /* By zone: the arena of what it alone draws, until it is finished
     * (world_zone_mem.u.c). NULL: none is kept, the editor's builds. */
    struct ToriMem_Group** mem;
    int mem_size;
    /* The zone the model being made is for. */
    int making;
    /* Zones made so far. */
    int made;
    /* By zone, for a builder whose zones are written out: 1 written, 2 and
     * its models let go (world_zone_wire.u.c). NULL: none is. */
    uint8_t* written;
};

/** TORIRS_ZONE_FINAL_CHECK (world_zone_final.u.c): each finished zone's sum,
 *  and the region's. */
struct WorldBuildZoneFinal
{
    uint64_t region;
    int region_noted;
    int size;
    uint64_t* sums;
    uint8_t* finished;
};

/** The window a stepped build bakes (WorldBuilder_BuildBegin*). */
enum WorldBuildKind
{
    WORLD_BUILD_NONE = 0,
    WORLD_BUILD_CENTERZONE,
    WORLD_BUILD_CHUNKLIST,
    WORLD_BUILD_INSTANCE,
};

/** Where a stepped build stands. Units run in this order. */
enum WorldBuildStage
{
    /* World_ResetScene and the builder's own resets. */
    WORLD_BUILD_STAGE_RESET = 0,
    /* The scene's static pool cleared, entity elements reconciled. */
    WORLD_BUILD_STAGE_RESET_POOL,
    /* The build maps, EDIT's begin hooks, batch begin. */
    WORLD_BUILD_STAGE_RESET_MAPS,
    /* One map square (instance: one zone) per unit. */
    WORLD_BUILD_STAGE_TERRAIN,
    WORLD_BUILD_STAGE_SCENERY,
    /* RebuildCenterzoneEnd, in pieces. */
    WORLD_BUILD_STAGE_END_COLLISION,
    /* The EDIT layout's placements; a STATIC build's are contoured with
     * their zone. */
    WORLD_BUILD_STAGE_END_CONTOUR,
    WORLD_BUILD_STAGE_END_PASSES,
    WORLD_BUILD_STAGE_END_TERRAIN_MESH,
    /* THE REGION IS COMPLETE after this one: heights, collision, records,
     * labels, minimap, area sounds, painter lists. No model has been read. */
    WORLD_BUILD_STAGE_END_REGION,
    /* The locs' models, contour and light, a zone a unit, nearest first
     * (world_zone_build.u.c). */
    WORLD_BUILD_STAGE_END_LIGHTING,
    WORLD_BUILD_STAGE_END_FINISH,
    WORLD_BUILD_STAGE_END_REPORT,
    WORLD_BUILD_STAGE_BATCH_END,
    WORLD_BUILD_STAGE_DONE,
};

/** The stepped build's request and cursor (one build per builder). */
struct WorldBuilderBuild
{
    /* Set from BuildBegin* until the build completes or is aborted. */
    int active;
    enum WorldBuildKind kind;
    enum WorldBuildStage stage;
    /* Square (or flattened zone) index within TERRAIN / SCENERY. */
    int index;
    int count;
    /* Units run in the current stage: names the unit in the timing lines. */
    int stage_unit;

    int zone_center_x;
    int zone_center_z;
    int scene_size;
    /* Owned copies of the caller's window. */
    int* chunks_xz;
    int chunk_count;
    int32_t* zones;

    /* The reset unit has run: the world is torn down and the maps exist. */
    int reset_done;
    /* This build opened the scene batch and has not closed it. */
    int batch_open;
    /* WorldBuilder_BuildModelsLate. */
    int models_late;
    /* WorldBuilder_BuildApart. */
    int apart;

    struct WorldBuildSquareScenery square_scenery;
    struct WorldBuildContour contour;
    struct WorldBuildTerrainMesh terrain_mesh;
    struct WorldBuildLighting lighting;

    /* TORIRS_REBUILD_TIMING: busy time per stage, the unit count and the
     * longest unit. Busy, not wall: a stepped build's wall clock includes
     * every frame between its steps. */
    double stage_ms[WORLD_BUILD_STAGE_DONE];
    int units;
    double longest_ms;
    char longest_name[48];
};

/**
 * Which scene elements in the builder's DYNAMIC pool are owned from outside
 * its world and must survive the rebuild sweep (SAILING_PLAN C5.1).
 *
 * `world_builder_reconcile_dynamic_elements` frees every element in the
 * builder's dynamic pool that no entity in its world claims. A deck actor's
 * element is tagged with the deck's pool -- so that the mainland's rebuild does
 * not sweep it -- and is claimed by an entity the deck world has never heard
 * of. Without this hook the deck's first rebuild after someone boards frees a
 * live player's element out from under the root world.
 *
 * Writes at most `max` element ids into `out_element_ids` and returns how many.
 */
typedef int (*WorldBuilder_ForeignDynamicClaimFn)(
    void* userdata,
    struct World* world,
    int* out_element_ids,
    int max);

struct WorldBuilder
{
    struct World* world;
    /** The world's painter and its per-cycle registration; owned. */
    struct WorldPaint* paint;
    /** Optional; NULL when no actor can be aboard. @see
     *  WorldBuilder_ForeignDynamicClaimFn. */
    WorldBuilder_ForeignDynamicClaimFn foreign_dynamic_claim_fn;
    void* foreign_dynamic_claim_userdata;
    /** What the build reads (world_asset_source.h): the provider's records,
     *  or the world rebuild worker half's own. */
    struct WorldAssetSource assets;
    /** Note each placed model's textures in the game thread's wants table
     *  (1, WorldBuilder_New's default); 0 in a world rebuild worker half. */
    int note_texture_wants;
    /** The reference's low-memory build rules, as the revision's [lowmem]
     *  row states them (engine/torirs_lowmem.h; all zero places and builds
     *  everything, WorldBuilder_New's default):
     *    - ground_decor_filter: a ground decoration (shape 22) none of whose
     *      ground_decor_keep reasons holds is not placed -- no entity,
     *      element or model for a daisy nobody can click (ClientBuild.addLoc;
     *      deob class454.method10145). A build-time rule: a loc spawned at
     *      runtime is placed regardless.
     *    - ground_untextured: a textured floor is meshed gouraud from the
     *      texture's colour and the corner's light (World.java 928/1841;
     *      deob class155).
     *    - floor_high_detail / loc_high_detail_skip: a 0x10 tile's floor or
     *      locs are not built (ClientBuild 480/885; deob rl4 664).
     *    - build_current_level: only tiles whose VisBelow draw level is
     *      lowmem_level are built (ClientBuild 480/885), unless the build
     *      holds a full_build_squares square (Client.mapBuild 5913). */
    struct ToriRS_LowMem lowmem;
    /** The player's level the next build is for (the reference's
     *  ClientBuild.minusedlevel); read only under lowmem.build_current_level.
     *  The game sets it before each build (App_WorldBuildLevel). */
    int lowmem_level;
    /** This build's answer to build_current_level, decided at its start: 0
     *  when the rule is off or one of its squares is exempt. */
    int lowmem_level_only;
    /** ToriRS_FeatureTable::loc_occluders_off for this build: 1 drops the
     *  occluder marks locs make, leaving only the terrain's flat floors
     *  (rev 242). 0, WorldBuilder_New's default, is Client-TS's rule. */
    int loc_occluders_off;
    /** ToriRS_FeatureTable::ground_decor_blocks_inactive for this build: 1
     *  (Old School) a blockwalk ground decoration blocks whether or not it is
     *  active; 0, WorldBuilder_New's default, is the 2004 rule (blockwalk and
     *  active). world_collision.u.c, and the server's apply_loc_collision
     *  through the same field. */
    int ground_decor_blocks_inactive;
    struct ToriDraw_Scene* scene;
    struct VarPManager* varp;

    struct Blendmap* blendmap;
    struct Overlaymap* overlaymap;
    struct TerrainShapeMap* terrain_shapemap;
    struct DecorBuildMap* decor_buildmap;
    struct Lightmap* lightmap;
    struct SharelightMap* sharelight_map;
    struct Shademap2* shademap;
    struct FlagMap* flag_map;
    /** Build-only mapo bitfield; freed after the greedy merge emits occluders. */
    struct OccluderBuildmap* occluder_buildmap;
    struct ContourGroundQueue contour_ground_queue;

    /** Set during scenery chunk rebuild for scenery_load_model diagnostics. */
    int scenery_mapx;
    int scenery_mapz;
    int scenery_base_loc_id;

    /** Set while WorldBuilder_ApplyLocChange spawns a loc so scenery_load_model
     *  flags the resulting pool entry runtime_spawn (per-frame painter
     *  re-registration). 0 for the normal build path. */
    int scenery_runtime_spawn;

    /** element_id -> scenery pool index for the elements the shape helper
     *  currently has in flight, so the position pass can stamp the placement
     *  debug fields (WorldEntity_SceneryDebug.draw_*) without scanning the
     *  pool. A ring rather than one slot because the double wall-decor shape
     *  loads both its elements before positioning either. -1 = empty. */
    int scenery_dbg_element[4];
    int scenery_dbg_pool[4];
    int scenery_dbg_next;

    /** Quarter turns the shape helper is deferring to a draw-time element yaw
     *  instead of baking into the vertices (animated locs — see
     *  world_builder_prerotate_placement). Set immediately before the
     *  scenery_load_model call it applies to; that call consumes and clears it,
     *  so a helper that bakes its rotation never has to reset it. */
    int scenery_deferred_angle;

    /**
     * Scene element pools this builder owns (toridraw_scene.h): the STATIC
     * half holds its terrain and scenery, the DYNAMIC half its world's
     * entities. Every world view shares one ToriDraw_Scene, so the pools are
     * what keep a boat's rebuild from freeing the mainland's elements — and
     * the mainland's rebuild from sweeping the boat's. WorldBuilder_New binds
     * the root pair; WorldBuilder_SetSceneView moves a builder onto a view's.
     */
    int static_pool;
    int dynamic_pool;

    /** Placements a multiloc currently hides (struct WorldBuilderHiddenLoc).
     *  A rebuild begin forgets them all, a loc change on the same tile and
     *  layer forgets that one, WorldBuilder_Free releases the array. */
    struct WorldBuilderHiddenLoc* hidden_locs;
    int hidden_loc_count;
    int hidden_loc_capacity;

    /** This build's zone facts (world_zone_facts.u.c), recorded from its
     *  begin while `zone_facts_open` and published to the scene at its end;
     *  a world rebuild's worker sends them with the scene's last part. */
    struct WorldZoneFacts zone_facts;
    int zone_facts_open;
    /** Raised by an asset lookup under a placement that found nothing
     *  resident; the placement loop takes it (world_zone_facts_take_missing). */
    int zone_facts_missing_hit;

    /** The layout's table (WorldBuilder_SetLayout); never NULL. */
    const struct WorldBuilderOps* ops;
    /** EDIT's resident state (edit/world_edit.h); NULL under STATIC, which
     *  is what keeps every EDIT hook in the bake a no-op for the game. */
    struct WorldEdit* edit;
    /** Set by EDIT: RebuildCenterzoneEnd leaves the terrain build maps
     *  (blend, overlay, shape, light, shade, flags) allocated after the bake
     *  instead of freeing them. 0 = the game's lifetime, unchanged. */
    int keep_build_maps;
    /** Set while EDIT re-places a placement through the build path: the
     *  placement registers like a runtime spawn (per-frame painter pass) but is
     *  lit by EDIT's local sharelight pass rather than on the spot. */
    int scenery_edit_rebake;

    struct WorldBuilderStats stats;
    struct WorldBuilderSlh slh;
    struct WorldBuildZones zones;
    struct WorldBuildModelAsk model_ask;
    struct WorldBuildZoneFinal zone_final;
    /** The stepped build (WorldBuilder_BuildBegin*); idle when !build.active. */
    struct WorldBuilderBuild build;
};

/** The layout name, "static" | "edit" -> *out. Returns 0 for anything else. */
int
WorldBuilder_LayoutParse(
    const char* name,
    enum WorldBuilderLayout* out);

/**
 * Put a builder on a layout. Call before the first bake: EDIT allocates its
 * resident state here and the next bake fills it; leaving EDIT frees it. A
 * builder starts STATIC (WorldBuilder_New).
 */
void
WorldBuilder_SetLayout(
    struct WorldBuilder* builder,
    enum WorldBuilderLayout layout);

enum WorldBuilderLayout
WorldBuilder_GetLayout(const struct WorldBuilder* builder);

/** ops->rebuild_window. */
void
WorldBuilder_RebuildWindow(
    struct WorldBuilder* builder,
    const struct WorldBuilderWindow* window);

/** ops->tile_set. Asserts the layout has one (EDIT); STATIC callers rebuild
 *  the window instead. `scene_x`/`scene_z` inside the scene. */
void
WorldBuilder_TileSet(
    struct WorldBuilder* builder,
    int scene_x,
    int scene_z,
    int level,
    const struct ToriRS_MapFloor* floor);

/** ops->loc_place. Returns the placement handle (EDIT: stable across
 *  flushes until the next bake; STATIC: the scenery pool index, valid until
 *  the next change on that tile). */
int
WorldBuilder_LocPlace(
    struct WorldBuilder* builder,
    const struct World_LocPlacement* placement);

/** ops->loc_remove. */
void
WorldBuilder_LocRemove(
    struct WorldBuilder* builder,
    int placement_handle);

/** ops->flush; once per frame. Returns enum WorldBuilderFlush. */
int
WorldBuilder_Flush(struct WorldBuilder* builder);

/**
 * The loc a placement of base loc `loc_id` draws: its multiloc chain walked
 * the way every placement walks it (VarPManager_ResolveTransform over this
 * builder's varps, the map editor's var preview included). The base's own id
 * for a plain loc; -1 when the chain hides it (or a child is not resident
 * yet, or the chain loops); WORLD_BUILDER_LOC_NOT_RESIDENT when the base's
 * config is not resident.
 */
#define WORLD_BUILDER_LOC_NOT_RESIDENT (-2)
int
WorldBuilder_ResolveLocId(
    struct WorldBuilder* builder,
    int loc_id);

/** How many placements a multiloc hides in this builder's scene right now. */
int
WorldBuilder_HiddenLocCount(struct WorldBuilder const* builder);

/** The `index`th hidden placement, 0 <= index < WorldBuilder_HiddenLocCount.
 *  Valid until the next builder call that places, changes or rebuilds. */
struct WorldBuilderHiddenLoc const*
WorldBuilder_HiddenLocGet(
    struct WorldBuilder const* builder,
    int index);

/**
 * Stamp a placement menu on the hidden record at this tile, level and loc
 * layer. Returns 1 when a record took it, 0 when nothing is hidden there --
 * the ordinary answer for a change whose loc is shown or was refused.
 */
int
WorldBuilder_HiddenLocSetOps(
    struct WorldBuilder* builder,
    int scene_x,
    int scene_z,
    int level,
    int shape,
    int op_flags,
    char const ops[5][WORLD_BUILDER_HIDDEN_LOC_OP_LEN]);

/**
 * Rewrite a loc's resize/offset so that applying them BEFORE `quarter_turns`
 * of rotation is equivalent to applying them AFTER.
 *
 * The reference orders a loc's transforms rotate -> resize -> translate. This
 * port bakes the rotation into the vertices and matches that order exactly —
 * except for animated locs, where it cannot: the reference rotates *after*
 * animating, so the rotation is deferred to a draw-time element yaw and the
 * resize/offset would otherwise be applied in the unrotated frame.
 *
 * Since R(T_o . S) = T_{Ro} . (R S R^-1) . R, applying T_{R^-1 o} and
 * R^-1 S R before R reproduces T_o . S . R. A quarter turn swaps the x/z scale
 * axes and maps an offset (x,z) -> (-z,x); the y axis is untouched.
 *
 * Exposed (rather than static) so the equivalence can be asserted in a test —
 * no loc in the shipped caches has both an animation and a non-uniform resize
 * or an x/z offset, so nothing else would catch a sign error here.
 */
void
world_builder_prerotate_placement(
    int quarter_turns,
    int* resize_x,
    int* resize_z,
    int* offset_x,
    int* offset_z);

/**
 * The sequences the built scene's locs play that the scene does not hold yet,
 * or has not the matrices of, each once: a rebuild waits for its map squares and loc models, not for
 * these (they are only drawn), so the locs that play them are built still and
 * animate once their sequence is here (WorldBuilder_BindLocSequence).
 * Writes up to `cap` (asserted to hold them); returns how many.
 */
int
WorldBuilder_LocSequencesMissing(
    struct WorldBuilder* builder,
    int* out,
    int cap);

/**
 * Sequence `seq_id` is here: bind it to every placed loc of the builder's
 * world that plays it and has none bound, as the build would have, each
 * advanced `catch_up_cycles` client cycles: how much later than a blocking
 * build's the bind is (a background rebuild's commit is that many cycles
 * after the REBUILD whose scene it is). Returns how many it bound.
 */
int
WorldBuilder_BindLocSequence(
    struct WorldBuilder* builder,
    int seq_id,
    int catch_up_cycles);

/** Apply a zone LOC change at runtime (Client-TS locChangeUnchecked): remove the
 * existing loc in the shape's layer on the tile (scene element + collision) and,
 * when loc_id >= 0, spawn the replacement (scene + collision, re-registered with
 * the painter each frame). scene_x/scene_z are scene-local tile coords. */
void
WorldBuilder_ApplyLocChange(
    struct WorldBuilder* builder,
    int scene_x,
    int scene_z,
    int level,
    int loc_id,
    int shape,
    int angle);

/*
 * The collision a loc change will leave once WorldBuilder_ApplyLocChange lands
 * it, written into `maps` (COLLISION_LEVELS entries, each NULL or a copy of
 * the world's map for that level) instead of into the world's own: whatever
 * stands in the shape's layer on the tile now is undone, then the new loc is
 * stamped through its multiloc rung. The world is not touched, so a preview
 * can never unbalance the add/del pairs the landing will make.
 *
 * For a reader that must see the change on its packet's tick while the scene
 * waits on the new loc's models (the quest driver's route/plan collision,
 * torirs_plugin_drive_ui.c). One difference from the landing, deliberate: the
 * new loc is stamped whether or not its models exist, as the server and the
 * scriptrun lane stamp it -- ApplyLocChange stamps only a loc that spawned.
 *
 * Returns 0, having undone the old loc only, when the new loc's config is not
 * resident: the caller says so rather than read the gap as open ground.
 */
int
WorldBuilder_LocChangeCollisionInto(
    struct WorldBuilder* builder,
    struct CollisionMap* const* maps,
    int scene_x,
    int scene_z,
    int level,
    int loc_id,
    int shape,
    int angle);

/** Read the environment switches a build caches, on the game thread before a
 *  worker thread builds (the world rebuild pair's prepare). */
void
WorldBuilder_PrepareStatics(void);

/**
 * The level this builder's last build was restricted to under the
 * low-memory rule build_current_level (WorldBuilder::lowmem_level), or -1
 * when it built every level (the rule off, or an exempt square in the build).
 */
int
WorldBuilder_LowmemLevelBuilt(struct WorldBuilder const* builder);

/**
 * The low-memory build's tile rule, pure: is a floor (is_loc 0) or a map loc
 * (is_loc 1) at cache level `level` left unbuilt? `settings*` are the tile's
 * settings bytes (the reference's mapl) at `level`, at 0 and at 1;
 * `level_only` / `built_level` the build's build_current_level answer and its
 * level. A 0x10 tile goes under floor_high_detail / loc_high_detail_skip
 * (ClientBuild 480/885; deob rl4 664), and under level_only every tile whose
 * VisBelow draw level is not built_level (ClientBuild.getVisBelowLevel).
 */
int
WorldBuilder_LowmemSkips(
    struct ToriRS_LowMem const* lowmem,
    int level_only,
    int built_level,
    int level,
    uint8_t settings,
    uint8_t settings_level0,
    uint8_t settings_level1,
    int is_loc);

/** A builder reading the provider's records (world_asset_source_provider.c). */
struct WorldBuilder*
WorldBuilder_New(
    struct World* world,
    struct CacheProvider* cache,
    struct ToriDraw_Scene* scene,
    struct VarPManager* varp);

/** A builder reading `assets` (copied: the table and its userdata, which must
 *  outlive the builder). */
struct WorldBuilder*
WorldBuilder_NewWithSource(
    struct World* world,
    struct WorldAssetSource const* assets,
    struct ToriDraw_Scene* scene,
    struct VarPManager* varp);

void
WorldBuilder_Free(struct WorldBuilder* builder);

struct WorldviewRegistry;

/** Despawn non-root view `id`: free its builder, then let the registry free
 *  its world and clear the slot (WorldviewRegistry_Release). */
void
WorldBuilder_ReleaseView(
    struct WorldviewRegistry* reg,
    int id);

/** Teardown: every owned view's builder and world, then the registry
 *  (WorldviewRegistry_Free). NULL is a no-op. */
void
WorldBuilder_FreeViews(struct WorldviewRegistry* reg);

/** @see WorldBuilder_ForeignDynamicClaimFn. NULL detaches. */
void
WorldBuilder_SetForeignDynamicClaimFn(
    struct WorldBuilder* builder,
    WorldBuilder_ForeignDynamicClaimFn fn,
    void* userdata);

/**
 * Bind this builder's scene elements to world view `view_id` (worldview.h) —
 * SAILING_PLAN C2. Every view builds into the ONE shared ToriDraw_Scene, so
 * the element pools are what separate them: after this call the builder
 * allocates its terrain/scenery in the view's static pool, frees only that
 * pool on a rebuild, and sweeps only the view's dynamic pool for orphaned
 * entity elements. WorldBuilder_New leaves a builder on WORLDVIEW_ROOT's pair
 * (the historic STATIC/DYNAMIC), which is why nothing single-world changes.
 *
 * Call it before the first rebuild: elements already placed keep the pool they
 * were allocated in, and the old pool's clear would no longer reach them.
 */
void
WorldBuilder_SetSceneView(
    struct WorldBuilder* builder,
    int view_id);

/*
 * TORIRS_REBUILD_TIMING=1 -- the rebuild's own wall clock, shared with the
 * load task that wraps it (task_world_load.c) so one env var times both the
 * asset span and the synchronous rebuild it ends in.
 */
int
WorldBuilder_TimingOn(void);

double
WorldBuilder_TimingNowMs(void);

void
WorldBuilder_RebuildCenterzone(
    struct WorldBuilder* builder,
    int zone_center_x,
    int zone_center_z,
    int scene_size);

void
WorldBuilder_RebuildCenterzoneBegin(
    struct WorldBuilder* builder,
    int zone_center_x,
    int zone_center_z,
    int scene_size);

void
WorldBuilder_RebuildCenterzoneChunkTerrain(
    struct WorldBuilder* builder,
    int mapx,
    int mapz);

void
WorldBuilder_RebuildCenterzoneChunkScenery(
    struct WorldBuilder* builder,
    int mapx,
    int mapz);

void
WorldBuilder_RebuildCenterzoneChunk(
    struct WorldBuilder* builder,
    int mapx,
    int mapz);

void
WorldBuilder_RebuildCenterzoneEnd(struct WorldBuilder* builder);

void
WorldBuilder_RebuildChunklist(
    struct WorldBuilder* builder,
    const int* chunks_xz,
    int count);

void
WorldBuilder_RebuildChunklistBegin(
    struct WorldBuilder* builder,
    const int* chunks_xz,
    int count);

/* ------------------------------------------------------------------ */
/* Stepped build                                                       */
/* ------------------------------------------------------------------ */

/*
 * The same bake as WorldBuilder_RebuildCenterzone / _RebuildChunklist /
 * _RebuildInstance, cut into units a caller can spread across frames: the
 * reset, each map square's (instance: zone's) terrain, each one's scenery, then
 * End in pieces -- collision, contour, the bridge/flag passes, the terrain mesh
 * a level at a time, lighting a few columns at a time, the free/occluder pass,
 * the report, the batch end. The units call the blocking path's own helpers in
 * its order, so a stepped build leaves the same state as a blocking one.
 *
 * The blocking functions stay as they are; this is a second way to run them.
 *
 * One stepped build in flight in the process at a time (BuildBegin* asserts
 * it). Every view shares one ToriDraw_Scene, and while a build into view 0's
 * static pool holds the scene batch open every element model assigned
 * anywhere is routed into the static batch arena, so while one does, no other
 * build may run and no loc change may land: the blocking entry points and
 * WorldBuilder_ApplyLocChange assert it. A stepped build into any other pool
 * opens no batch, and other builders work freely between its steps -- only its
 * own builder is closed to them.
 */

/** Nonzero = the caller's time slice is over: stop after the unit in hand. */
typedef int (*WorldBuildSpentFn)(void* userdata);

/** Record a REBUILD_NORMAL window. Cheap: the reset runs in the first step. */
void
WorldBuilder_BuildBeginCenterzone(
    struct WorldBuilder* builder,
    int zone_center_x,
    int zone_center_z,
    int scene_size);

/** Record an explicit square list (copied: `chunks_xz` is the caller's). */
void
WorldBuilder_BuildBeginChunklist(
    struct WorldBuilder* builder,
    const int* chunks_xz,
    int count);

/** Record a REBUILD_REGION grid (PKT_MAP_REBUILD_ZONES ints, copied). */
void
WorldBuilder_BuildBeginInstance(
    struct WorldBuilder* builder,
    int zone_center_x,
    int zone_center_z,
    int scene_size,
    const int32_t* zones);

/**
 * Run units until the build is complete or `spent(userdata)` says the slice
 * is over; `spent` NULL runs to completion. Always runs at least one unit.
 * Returns 1 when the build is complete (world->load_complete set as
 * RebuildCenterzoneEnd sets it, the builder idle again), else 0.
 */
int
WorldBuilder_BuildStep(
    struct WorldBuilder* builder,
    WorldBuildSpentFn spent,
    void* userdata);

/**
 * MODELS THAT COME LATE. Every record a build reads is resident before it
 * begins -- except, after this call, the locs' models. The build then says
 * which it needs and stops before it needs them, and whoever steps it brings
 * them; it loads nothing itself. As the world rebuild's sealed tasks do it
 * (coop/kinds/coop_world.h), its region and its zones on their own:
 *
 *   WorldBuilder_BuildBegin*(...);
 *   WorldBuilder_BuildModelsLate(builder); WorldBuilder_BuildApart(builder);
 *   until WorldBuilder_RegionComplete:
 *       load what WorldBuilder_RegionWants answers; WorldBuilder_BuildStep;
 *   each zone, in any order (world_wire_parts.h):
 *       load what WorldBuilder_ZoneModels answers; WorldBuilder_ZoneMake;
 *
 * Or in one build to its end, WorldBuilder_NextZoneWants before each step.
 *
 * A model asked for and still not resident at the next step cannot be had:
 * the build goes on without it. One the region did not know gives its loc no
 * place, as an absent model always has; one it knew (ModelFacts) leaves a loc
 * in its place that draws nothing.
 */
void
WorldBuilder_BuildModelsLate(struct WorldBuilder* builder);

/** The models whose facts the region needs and nobody has yet (all of the
 *  window's at once, each id once), where the build stands before it places its
 *  locs; 0 anywhere else, and 0 when every fact is known. Returns how many;
 *  writes at most `cap`. To give one: have it resident at the next step, which
 *  takes the facts of them all (it need not stay), or tell its facts
 *  (WorldAssets_ModelFacts). */
int
WorldBuilder_RegionWants(
    struct WorldBuilder* builder,
    int* ids,
    int cap);

/** The models not resident that finishing a zone needs -- its own locs' and
 *  those its light reaches -- each id once. `ahead` 0 is the zone the next step
 *  finishes, 1 the one after, so that several can be asked for in one round;
 *  -1 when there is none that far, or the region is not complete yet. Returns
 *  how many; writes at most `cap`. */
int
WorldBuilder_NextZoneWants(
    struct WorldBuilder* builder,
    int ahead,
    int* ids,
    int cap);

/** Whether the build under way has completed its region: nothing it does from
 *  here writes the World or the painter (TORIRS_ZONE_FINAL_CHECK proves it). */
int
WorldBuilder_RegionComplete(struct WorldBuilder const* builder);

/** The next unit is the first that places locs: the window is known, and
 *  WorldBuilder_RegionWants says what it lacks for them. */
int
WorldBuilder_AtLocs(struct WorldBuilder const* builder);

/** After BuildBegin*: this build is into a World and a scene that nothing
 *  else on the thread builds into, so it is stepped beside others. It goes on
 *  to its region; its zones are made one by one, whichever is asked for
 *  (WorldBuilder_ZoneMake), until it is aborted. */
void
WorldBuilder_BuildApart(struct WorldBuilder* builder);

/** The next zone a stepped build has finished and nobody has taken: its index
 *  (x + z * zones a side) in the window, nearest the centre first; -1 none. Its
 *  elements are final. Ask after each step until -1: the lists go when the
 *  build moves past its zones. */
int
WorldBuilder_TakeFinishedZone(struct WorldBuilder* builder);

/** A finished zone's static elements in the order they were made -- its locs,
 *  then its terrain by level, z, x. Returns how many; writes at most `cap`.
 *  `animated`: how many more play a sequence, bound or still to come. */
int
WorldBuilder_ZoneElements(
    struct WorldBuilder* builder,
    int zone,
    int* out,
    int cap,
    int* animated);

/** A stepped build is in flight on this builder. */
int
WorldBuilder_BuildActive(const struct WorldBuilder* builder);

/**
 * Abandon the stepped build between steps. Before its first step nothing was
 * touched and nothing is undone. After it, the scene is half built: the batch
 * is closed, the transient build maps are freed, the world stays not
 * load_complete, and the next build's reset clears what was placed.
 */
void
WorldBuilder_BuildAbort(struct WorldBuilder* builder);

/** What `live` drew goes, for its room, before the next region is read: nothing
 *  of it stands in for that one. */
void
WorldBuilder_PictureDrop(struct WorldBuilder* live);

/**
 * The region `staged` was read (world_wire_parts.h, WorldRegionReader) goes into
 * `live`'s world, before any of its zones is there: from here the game walks,
 * collides and picks in the new window, and the zones land one at a time
 * (WorldBuilder_ZoneGet).
 *
 *   - `live`'s world has the new scene half (World_SwapScene); every player,
 *     npc, stack, projectile and spotanim and its element is where it was;
 *   - the old window's elements stand in for the new ones where the two windows
 *     show the same map, and the rest of them go over the next frames; with
 *     nothing in common all go;
 *   - the scene streams (toridraw_scene.h, THE STREAM), and `queue` is what has
 *     to be made for it: what did not change is taken over as it is;
 *   - `staged` and its World, which holds the old scene half, are the caller's
 *     to free, at once.
 *
 * The caller drains `live`'s EntityRemoved first, as before a build in place.
 */
void
WorldBuilder_RegionSwap(
    struct WorldBuilder* live,
    struct WorldBuilder* staged,
    struct WorldZoneQueue* queue);

/** A loc or model config changed: no build after this one shares a model with
 *  those before it. */
void
WorldBuilder_SharedModelsForget(void);

/* The placements a finished build found hidden, and its zone facts, as bytes
 * (the world rebuild's scene part), and back into a builder that has not
 * built -- whose scene is then given the facts for its static pool
 * (ToriDraw_SceneSetZoneFacts), as a build of its own publishes them. */
struct ToriDraw_WireOut;
struct ToriDraw_WireIn;

void
WorldBuilder_WireHiddenPut(
    struct ToriDraw_WireOut* out,
    struct WorldBuilder const* builder);

void
WorldBuilder_WireHiddenGet(
    struct ToriDraw_WireIn* in,
    struct WorldBuilder* builder);

/* ------------------------------------------------------------------ */
/* Instanced scenes                                                    */
/* ------------------------------------------------------------------ */

/** Zones per axis in a REBUILD_REGION descriptor grid. 13, because that is a
 *  104-tile scene in 8-tile zones — the same 13 as PKT_MAP_REBUILD_ZONES, which
 *  is the wire's count of the same grid. */
#define WORLD_INSTANCE_ZONES 13

/**
 * Rebuild the scene from a REBUILD_REGION descriptor grid rather than from the
 * map squares under it.
 *
 * `zones` is PKT_MAP_REBUILD_ZONES ints indexed
 * `[level * 13 * 13 + zone_x * 13 + zone_z]`, each 0 (void) or the client's
 * packed template-chunk form — see struct PktMapRebuild. The scene base is
 * `(zone_center - 6) * 8` exactly as in the ordinary rebuild, so everything
 * downstream (entity coords, the minimap, the shift on the next rebuild) is
 * unchanged; only where the tiles come from differs.
 */
void
WorldBuilder_RebuildInstance(
    struct WorldBuilder* builder,
    int zone_center_x,
    int zone_center_z,
    int scene_size,
    const int32_t* zones);

/** One zone's terrain, copied from `src_zone_*` with `rotation` quarter-turns.
 *  Destination zone coords are scene-relative (0..12). */
void
WorldBuilder_RebuildInstanceZoneTerrain(
    struct WorldBuilder* builder,
    int dst_zone_x,
    int dst_zone_z,
    int dst_level,
    int src_zone_x,
    int src_zone_z,
    int src_level,
    int rotation);

/** One zone's scenery, same arguments. Must run after every zone's terrain: the
 *  loc placement reads heights the terrain pass writes. */
void
WorldBuilder_RebuildInstanceZoneScenery(
    struct WorldBuilder* builder,
    int dst_zone_x,
    int dst_zone_z,
    int dst_level,
    int src_zone_x,
    int src_zone_z,
    int src_level,
    int rotation);

/**
 * Where in a source zone the destination tile (dx, dz) comes from.
 *
 * The terrain copy's direction: it walks the destination and reads the source.
 * For rotation r and local coords in 0..7,
 *
 *     r=0  (dx, dz)        r=1  (7-dz, dx)
 *     r=2  (7-dx, 7-dz)    r=3  (dz, 7-dx)
 *
 * r is quarter-turns clockwise, the reference's sense: its instanced loader
 * puts source (x, z) at (z, 7-x) for r=1, and a loc's angle gains +r in the
 * same direction. The two must turn the same way or a turned zone's walls face
 * out of it.
 *
 * This is `ToriRSServer_MapInstanceRotateToSrc`'s twin, and the two must agree or
 * the server's collision and the client's geometry describe mirrored rooms.
 */
static inline void
world_instance_rotate_to_src(
    int rotation,
    int dx,
    int dz,
    int* out_sx,
    int* out_sz)
{
    switch( rotation & 3 )
    {
    case 1:
        *out_sx = 7 - dz;
        *out_sz = dx;
        break;
    case 2:
        *out_sx = 7 - dx;
        *out_sz = 7 - dz;
        break;
    case 3:
        *out_sx = dz;
        *out_sz = 7 - dx;
        break;
    default:
        *out_sx = dx;
        *out_sz = dz;
        break;
    }
}

/**
 * Where a source tile lands in the destination zone — the inverse, and the
 * scenery copy's direction (it walks the source's locs).
 *
 * `size_x`/`size_z` are the loc's footprint as placed, already swapped for its
 * own odd angle. The subtraction is why a 1x2 table stays over the tiles it was
 * drawn on: a quarter-turn moves its south-west corner to a different corner of
 * the rectangle, and the extent that now runs backwards has to come off.
 */
static inline void
world_instance_rotate_to_dst(
    int rotation,
    int sx,
    int sz,
    int size_x,
    int size_z,
    int* out_dx,
    int* out_dz)
{
    if( size_x < 1 )
        size_x = 1;
    if( size_z < 1 )
        size_z = 1;

    switch( rotation & 3 )
    {
    case 1:
        *out_dx = sz;
        *out_dz = 7 - sx - (size_x - 1);
        break;
    case 2:
        *out_dx = 7 - sx - (size_x - 1);
        *out_dz = 7 - sz - (size_z - 1);
        break;
    case 3:
        *out_dx = 7 - sz - (size_z - 1);
        *out_dz = sx;
        break;
    default:
        *out_dx = sx;
        *out_dz = sz;
        break;
    }
}

#endif

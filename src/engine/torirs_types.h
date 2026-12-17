#ifndef TORIRS_TYPES_H
#define TORIRS_TYPES_H

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include "engine/torirs_component_hook.h"

#include <stdint.h>

#define TORIRS_MAP_TERRAIN_X 64
#define TORIRS_MAP_TERRAIN_Z 64
#define TORIRS_MAP_TERRAIN_LEVELS 4

enum ToriRS_Kind
{
    TORIRS_KIND_MODEL,
    TORIRS_KIND_ANIMATION,
    TORIRS_KIND_TEXTURE,
    TORIRS_KIND_MAP_TERRAIN,
    TORIRS_KIND_MAP_SCENERY,
    TORIRS_KIND_FLOTYPE,
    TORIRS_KIND_UNDERLAY,
    TORIRS_KIND_LOCATION,
    TORIRS_KIND_NPCTYPE,
    TORIRS_KIND_SEQUENCE,
    // Dat2
    TORIRS_KIND_SKELETAL,
    TORIRS_KIND_SPRITE,
    TORIRS_KIND_FONT,
    TORIRS_KIND_COMPONENT,
    // Dat2
    TORIRS_KIND_COMPONENT_PACK,
    TORIRS_KIND_CLIENTSCRIPT,
    TORIRS_KIND_OBJTYPE,
    TORIRS_KIND_SPOTANIMTYPE,
    TORIRS_KIND_SOUND,
    TORIRS_KIND_COUNT,
};

typedef int16_t gc_faceint_t;
typedef int16_t gc_vertexint_t;
typedef uint16_t gc_hsl16_t;
typedef uint8_t gc_alphaint_t;
typedef uint16_t gc_boneint_t;

struct ToriRS_BoundsCylinder
{
    int center_to_top_edge;
    int center_to_bottom_edge;
    int min_y;
    int max_y;
    int radius;
    int min_z_depth_any_rotation;
};

struct ToriRS_Bones
{
    int bones_count;
    gc_boneint_t** bones;
    gc_boneint_t* bones_sizes;
};

/**
 * ToriRS_Model::flags -- decode bookkeeping, NOT render policy.
 *
 * This namespace is unrelated to ToriDraw_Model::flags (TORIDRAW_MODEL_FLAG_*),
 * which the renderer owns and whose bit 0 is TORIDRAW_MODEL_FLAG_ZBUFFER. The
 * two fields share a name and a width and nothing else; copying one into the
 * other opts every cache model into the depth-tested kernels and silently drops
 * its face priorities. ToriDraw_ModelFromToriRS deliberately does not forward
 * them -- see the comment there.
 */
#define TORIRS_MODEL_FLAG_DECODED ((uint8_t)(1u << 0))
#define TORIRS_MODEL_FLAG_TEXTURED ((uint8_t)(1u << 1))

struct ToriRS_Model
{
    uint8_t flags;
    int vertex_count;
    int face_count;
    gc_vertexint_t* vertices_x;
    gc_vertexint_t* vertices_y;
    gc_vertexint_t* vertices_z;
    gc_hsl16_t* face_colors_a;
    gc_hsl16_t* face_colors_b;
    gc_hsl16_t* face_colors_c;
    gc_faceint_t* face_indices_a;
    gc_faceint_t* face_indices_b;
    gc_faceint_t* face_indices_c;
    gc_faceint_t* face_textures;
    gc_alphaint_t* face_alphas;
    /* Per-face depth bias for the rev-241 depth buffer, or NULL
     * [class131.field1755]. RSCache_Model.face_z_offsets. */
    int8_t* face_z_offsets;
    /* The cache's render-type byte per face, or NULL (all type 0). Packed to
     * two bits a face when a ToriDraw_Model is made from this one. */
    uint8_t* face_infos;
    uint8_t* face_priorities;
    /* Uniform priority for models that carry no per-face array (header priority != 255). Only
     * meaningful when merging: the merged model's faces inherit it, which is what keeps a loc's
     * parts layered (e.g. a statue drawn over the plinth it stands on). */
    uint8_t model_priority;
    gc_hsl16_t* face_colors;
    int textured_face_count;
    gc_faceint_t* textured_p_coordinate;
    gc_faceint_t* textured_m_coordinate;
    gc_faceint_t* textured_n_coordinate;
    uint8_t* texture_render_types;
    gc_faceint_t* face_texture_coords;
    struct ToriRS_Bones* vertex_bones;
    struct ToriRS_Bones* face_bones;
    struct ToriRS_BoundsCylinder* bounds_cylinder;
    struct ToriRS_AnimayaSkin* animaya_skin; /* NULL when model has no skeletal skin */
};

struct ToriRS_AnimBase
{
    int length;
    uint8_t* types;
    uint8_t** bone_groups;
    uint16_t* bone_group_lengths;
};

struct ToriRS_AnimFrame
{
    int id;
    int length;
    int16_t* groups;
    int16_t* x;
    int16_t* y;
    int16_t* z;
    int delay;
};

struct ToriRS_Animation
{
    struct ToriRS_AnimBase* base;
    struct ToriRS_AnimFrame* frames;
    int frame_count;
};

struct ToriRS_Texture
{
    int* texels;
    int width;
    int height;
    bool opaque;
    int animation_direction;
    int animation_speed;
    int average_hsl;
};

/*
 * One tile of a map square, decoded and with its height resolved: what the
 * world builder applies and the editor derives. A VALUE, not what a square
 * stores -- a square holds the 8-byte ToriRS_MapTile below and no height at
 * all; ToriRS_MapTerrainColumn (torirs_map_from_rscache.h) makes these.
 */
struct ToriRS_MapFloor
{
    uint16_t overlay_id;
    /** The record's id + 1 (0 = none), as wide as the map states it
     *  (RSCache_MapFloor::underlay_id). */
    uint16_t underlay_id;
    /**
     * The RESOLVED height the renderer meshes from: scaled by the tile-height
     * basis, generated from Perlin noise where the file authored none, and
     * carrying the level below where it sits above level 0.
     *
     * Nothing writable survives in this field — see the authored pair below.
     */
    int16_t height;
    uint8_t settings;
    uint8_t shape;
    uint8_t rotation;

    /**
     * What the FILE said about this tile's height, kept beside what the
     * renderer uses.
     *
     * The height fixup rewrites `height` for every tile, so after it has run
     * "the file gave no height" and "the file gave this height" are the same
     * state as far as `height` is concerned. Anything that has to write terrain
     * back — the map editor — needs the difference: a tile whose height was
     * never authored must stay unauthored on disk, or a save bakes generated
     * terrain into the source and the square stops being procedural forever.
     *
     * `has_authored_height` records that the height opcode was present;
     * `authored_height` keeps the raw byte, because a tile that genuinely
     * authored zero is spelled `h1` in text and would otherwise be lost.
     */
    uint8_t has_authored_height;
    uint8_t authored_height;
};

/** ToriRS_MapTile::flags: the file stated a height (the opcode was present). */
#define TORIRS_MAP_TILE_AUTHORED_HEIGHT 0x01

/*
 * One tile as a map square STORES it: 8 bytes, what the file said and nothing
 * derived from it.
 *
 * There is no height here. The resolved height is a function of the authored
 * pair, the level below and Perlin noise at the square's world coordinates
 * (RSCache_MapTerrainFixup's rule), so it is computed where it is used --
 * ToriRS_MapTerrainColumn -- instead of being held for every tile of every
 * resident square. Shape and rotation are the attribute opcode's two views
 * (shape 0..11, rotation 0..3) and share a byte; the ids stay u16 because an
 * OldSchool map states overlay and underlay ids above 255.
 *
 * The all-zero tile is "the file said nothing here", and it is what a read of
 * a tile the square does not store answers.
 */
struct ToriRS_MapTile
{
    uint16_t overlay_id;
    /** The record's id + 1 (0 = none). */
    uint16_t underlay_id;
    uint8_t settings;
    /** shape << 2 | rotation. */
    uint8_t shape_rotation;
    /** The raw height byte; meaningless without TORIRS_MAP_TILE_AUTHORED_HEIGHT. */
    uint8_t authored_height;
    /** TORIRS_MAP_TILE_*. */
    uint8_t flags;
};

/*
 * One level of a map square: only the tiles that are not the zero tile.
 *
 * `rows[z]` has bit x set when tile (x, z) is stored; `row_start[z]` is how
 * many tiles rows 0..z-1 store, so tile (x, z) is
 * tiles[row_start[z] + popcount(rows[z] below bit x)] -- one lookup, no
 * search. Tiles are in index order (z, then x). On the LostCity maps a level 0
 * stores ~3,700 of its 4,096 tiles and an upper level, where there is one,
 * ~200-600, so a level costs what it holds plus 640 bytes of index.
 */
struct ToriRS_MapTerrainLevel
{
    uint64_t rows[TORIRS_MAP_TERRAIN_Z];
    uint16_t row_start[TORIRS_MAP_TERRAIN_Z];
    int tile_count;
    struct ToriRS_MapTile tiles[];
};

/*
 * A map square's terrain. A level whose every tile is the zero tile is not
 * stored (`levels[l]` NULL): most squares have nothing above level 0, and a
 * read of such a level answers the zero tile.
 *
 * Read through ToriRS_MapTerrainTile (stored fields) or ToriRS_MapTerrainColumn
 * (decoded floors with resolved heights); write through
 * ToriRS_MapTerrainSetLevel / ToriRS_MapTerrainSetTile.
 */
struct ToriRS_MapTerrain
{
    int map_x;
    int map_z;
    struct ToriRS_MapTerrainLevel* levels[TORIRS_MAP_TERRAIN_LEVELS];
};

static inline int
ToriRS_MapTileIsZero(struct ToriRS_MapTile tile)
{
    return tile.overlay_id == 0 && tile.underlay_id == 0 && tile.settings == 0 &&
           tile.shape_rotation == 0 && tile.authored_height == 0 && tile.flags == 0;
}

static inline int
ToriRS_MapTileShape(struct ToriRS_MapTile tile)
{
    return tile.shape_rotation >> 2;
}

static inline int
ToriRS_MapTileRotation(struct ToriRS_MapTile tile)
{
    return tile.shape_rotation & 3;
}

static inline int
ToriRS_MapTileHasAuthoredHeight(struct ToriRS_MapTile tile)
{
    return (tile.flags & TORIRS_MAP_TILE_AUTHORED_HEIGHT) != 0;
}

/** The stored tile at (x, z, level), square-local; the zero tile where the
 *  square stores none. */
static inline struct ToriRS_MapTile
ToriRS_MapTerrainTile(
    const struct ToriRS_MapTerrain* terrain,
    int x,
    int z,
    int level)
{
    const struct ToriRS_MapTerrainLevel* stored;
    struct ToriRS_MapTile zero = { 0 };
    uint64_t row;
    uint64_t bit;

    assert(terrain);
    assert(x >= 0);
    assert(x < TORIRS_MAP_TERRAIN_X);
    assert(z >= 0);
    assert(z < TORIRS_MAP_TERRAIN_Z);
    assert(level >= 0);
    assert(level < TORIRS_MAP_TERRAIN_LEVELS);

    stored = terrain->levels[level];
    if( !stored )
        return zero;
    row = stored->rows[z];
    bit = (uint64_t)1 << x;
    if( !(row & bit) )
        return zero;
    return stored->tiles[stored->row_start[z] + __builtin_popcountll(row & (bit - 1))];
}

/** A stored tile as a floor, with the height its caller resolved. */
static inline struct ToriRS_MapFloor
ToriRS_MapTileFloor(
    struct ToriRS_MapTile tile,
    int height)
{
    struct ToriRS_MapFloor floor;

    floor.overlay_id = tile.overlay_id;
    floor.underlay_id = tile.underlay_id;
    floor.height = (int16_t)height;
    floor.settings = tile.settings;
    floor.shape = (uint8_t)ToriRS_MapTileShape(tile);
    floor.rotation = (uint8_t)ToriRS_MapTileRotation(tile);
    floor.has_authored_height = (uint8_t)ToriRS_MapTileHasAuthoredHeight(tile);
    floor.authored_height = tile.authored_height;
    return floor;
}

/** What a square stores of a floor: everything but its resolved `height`,
 *  which the square derives again on read. */
static inline struct ToriRS_MapTile
ToriRS_MapFloorTile(const struct ToriRS_MapFloor* floor)
{
    struct ToriRS_MapTile tile;

    assert(floor);
    assert(floor->shape < 64);
    assert(floor->rotation < 4);
    tile.overlay_id = floor->overlay_id;
    tile.underlay_id = floor->underlay_id;
    tile.settings = floor->settings;
    tile.shape_rotation = (uint8_t)(floor->shape << 2 | floor->rotation);
    tile.authored_height = floor->authored_height;
    tile.flags = floor->has_authored_height ? TORIRS_MAP_TILE_AUTHORED_HEIGHT : 0;
    return tile;
}

struct ToriRS_MapLoc
{
    int loc_id;
    int shape_select;
    int orientation;
    int chunk_pos_x;
    int chunk_pos_z;
    int chunk_pos_level;
};

struct ToriRS_MapLocs
{
    int chunk_mapx;
    int chunk_mapz;
    struct ToriRS_MapLoc* locs;
    int locs_count;
};

struct ToriRS_Flotype
{
    int id;
    int rgb_color;
    int texture;
    int secondary_rgb_color;
    bool hide_underlay;
};

#define TORIRS_MENU_ACTION_SLOTS 5
/* 64, not 32: same reasoning as TORIRS_MENU_ACTION_LEN below -- a name can
 * carry <col=rrggbb>...</col> tags (e.g. "Ancestral Glyph"), and the longest
 * one in content is 48 bytes. A 32-byte cap truncated mid-closing-tag, which
 * left a dangling "</co" that the font markup grammar doesn't recognize and
 * so renders literally instead of being swallowed as markup. */
#define TORIRS_NAME_MAX 64
/* Examine description (reference LocType/NpcType/ObjType.desc, config opcode 3).
 * Sized well past the longest cache desc so the whole gjstr survives the copy. */
#define TORIRS_DESC_MAX 256
/* 64: matches UITREE_MENU_OPTION_LEN; col-tagged labels exceed 32 chars. */
#define TORIRS_MENU_ACTION_LEN 64

/*
 * A loc's model table: per entry a shape and its model list; `shapes` NULL is
 * one flat list (config opcode 5 / 7) that answers shape 10 only. The same
 * layout as ToriRS_Location's own shapes / models / lengths, which this can
 * view (ToriRS_LocationModelTable).
 */
struct ToriRS_LocationModels
{
    int* shapes;
    int** models;
    int* lengths;
    int count;
};

struct ToriRS_Location
{
    int id;
    char name[TORIRS_NAME_MAX];
    /** Examine text (LocType.desc, config opcode 3). Empty when the config
     *  carries none — the examine handler then falls back to "It's a <name>.". */
    char desc[TORIRS_DESC_MAX];
    char actions[TORIRS_MENU_ACTION_SLOTS][TORIRS_MENU_ACTION_LEN];
    int* shapes;
    int** models;
    int* lengths;
    int shapes_and_model_count;
    /** The low-detail table: what a low-memory client draws instead of the
     *  table above: the record's second model table
     *  (RSCache_Dat2ConfigLoc's low_detail_model_table); `count` 0 when it states one,
     *  and then both modes draw the table above. Pick through
     *  ToriRS_LocationModelTable. */
    struct ToriRS_LocationModels low_detail;
    int size_x;
    int size_z;
    int blocks_walk;
    int blocks_projectiles;
    /** LocType.forceapproach (config opcode 69): DirectionFlag bits (1 N, 2 E,
     *  4 S, 8 W) naming the sides this loc may NOT be interacted with from, in
     *  the loc's unrotated frame. 0 = any side. Consumed by the click-time
     *  approach test; the placed angle is applied at register time. */
    int force_approach;
    int wall_width;
    int seq_id;
    /** LocType `deferanimchange` (OSRS config opcode 90; deob class393.field4940).
     *  1: a LOC_ANIM read while a change placing this loc is still pending is
     *  carried onto it (deob Statics, the LOC_ANIM decode; see
     *  App_WorldSceneryAnim). */
    int defer_anim_change;
    int contoured_ground;
    int contour_ground_type;
    int contour_ground_param;
    int sharelight;
    /** LocType.occlude (config opcode 23): walls/roofs with this set contribute
     *  to the planar occluder system (Client-TS mapo marks). Default 0. */
    int occlude;
    int shadowed;
    int ambient;
    int contrast;
    int mirrored;
    int resize_x;
    int resize_height;
    int resize_z;
    int offset_x;
    int offset_y;
    int offset_z;
    int* recolors_from;
    int* recolors_to;
    int recolor_count;
    int* retextures_from;
    int* retextures_to;
    int retexture_count;
    int map_scene_id;
    int map_function_id;

    /*
     * Ambient ("area") sound. A loc with one of these emits it continuously
     * while it is in the scene, at a volume that falls off with distance --
     * waterfalls, furnaces, machinery, wind. Nothing on the wire starts them:
     * the client finds them by walking the scene it just built, which is why
     * they have to survive the config adaptor.
     *
     * `ambient_sound_ids` is an alternative *set*: when it is non-empty the loc
     * picks one at random each time, and `ambient_sound_ticks_min/max` are the
     * gap between plays. `ambient_sound_id` alone means a continuous loop.
     */
    int ambient_sound_id;
    /** Tiles at which the sound is inaudible. 0 means "no falloff stated". */
    int ambient_sound_distance;
    /** Reference "retain": keeps the sound alive briefly after the loc leaves. */
    int ambient_sound_retain;
    int ambient_sound_ticks_min;
    int ambient_sound_ticks_max;
    int* ambient_sound_ids;
    int ambient_sound_id_count;
    int transform_varbit;
    int transform_varp;
    int* transforms;
    int transform_count;
    /** LocType.active: 0 = the reference never picks this loc (see
     *  torirs_location_from_rscache.c). */
    int is_interactive;
    /** LocType.forcedecor (config opcode 73; rscache `obstructs_ground`): a
     *  ground decoration (shape 22) the low-memory build places although it
     *  is not active (ClientBuild.addLoc). */
    int force_decor;
    /** LocType.raiseobject (config opcode 75 / rscache support_items): when 1,
     *  ground item stacks on this loc's tile are drawn raised by the model
     *  height (Client-TS objRaise = minY). Defaulted in Dat2ConfigLocFinish. */
    int raiseobject;
    /**
     * The record's params (config opcode 249), as CS2's `%s` reads them.
     *
     * The WHOLE table, unlike the handful of keys this client resolves into
     * plain fields. That distinction used to be the rule here -- "the client is
     * not a script host, and a param it does not know the meaning of is not
     * data it can act on" -- and it stopped being true: the client IS a script
     * host, and clientscript 5350 reads `param_2312` off whatever the pointer
     * is over to decide which highlight group it belongs in. A key the content
     * never sets costs nothing; only records that carry params allocate.
     */
    /**
     * The record's `category` (loc opcode 61 / npc opcode 18).
     *
     * Carried for the client TRIGGER lookup: a trigger script can be bound to
     * a whole category rather than to one id, and the fishing spot indicators
     * are bound that way -- seventeen npc categories, one script each. Without
     * it the category form of the hash cannot be formed and those scripts stay
     * unreachable, which is indistinguishable from a cache that has none.
     * See game/rs_client_trigger.h. 0 is "no category".
     */
    int category;
    struct ToriRS_Param* params;
    int param_count;
};

/**
 * Param keys the CLIENT reads off a config.
 *
 * Params are ordinarily the server's: content names them and each world's
 * pack/<world>/param.pack gives the id. The client has no param names (the
 * cache's gamevals carry none), so a key it reads is pinned here -- which makes
 * this the one place the engine and a world can disagree, and the reason the
 * list is short.
 *
 * The id is the one the world's param.pack pins for the name
 * (`3096=zbuffer_model` in torirs_extras). Ids are per world, so every world
 * that names the param must pin it at this id, and no world may give this id
 * another name: tools/check_engine_ids.py (make -C src test-engine-ids) reads
 * every world's table and fails otherwise. It reads the trailing comment.
 */
#define TORIRS_PARAM_ZBUFFER_MODEL 3096 /* engine-id param zbuffer_model */

/* Maximum number of nested NpcType.multiNpc selections followed for one
 * effective type. Shared by world entities and interface chatheads so the two
 * cannot disagree about which child a shell names. */
#define TORIRS_NPC_MULTI_MAX_DEPTH 4

/** Npc overhead icon slots a type carries (npc config opcode 102's mask is a
 *  byte; the reference's override, class629, has eight). */
#define TORIRS_NPCTYPE_HEADICON_SLOTS 8

struct ToriRS_Npctype
{
    int id;
    char name[TORIRS_NAME_MAX];
    /** Examine text (NpcType.desc, config opcode 3). Jagex's own dat2 records
     *  state none -- OldSchool retired the opcode in 2006 and sends npc examine
     *  from the server -- so on a pristine cache this stays empty and the
     *  examine handler falls back to "It's a <name>.". The content pack authors
     *  it into the npc archive under that same opcode; see
     *  tools/import_examine.py. */
    char desc[TORIRS_DESC_MAX];
    char actions[TORIRS_MENU_ACTION_SLOTS][TORIRS_MENU_ACTION_LEN];
    int combat_level;
    int size;

    /*
     * Movement sounds (dat2 npc opcode 134) and their volume scale (140).
     *
     * -1 for a state with no sound. `sound_radius` is the distance in tiles
     * beyond which the npc is not heard; 0 means the record named no sounds.
     * These were decoded and discarded until now, so npcs have never been
     * audible moving.
     */
    int sound_idle;
    int sound_crawl;
    int sound_walk;
    int sound_run;
    int sound_radius;
    /** 0..255, 255 when the record does not scale them. */
    int ambient_sound_volume;
    int* models;
    int models_count;
    /** Chathead models (dat1 NpcType.heads / dat2 chathead_models). Merged and
     *  recoloured into the interface MODEL scene node when a dialogue sets an
     *  NPC head (reference NpcType.getHead). NULL/0 when the npc has no head. */
    int* heads;
    int heads_count;
    int* recolors_from;
    int* recolors_to;
    int recolor_count;
    int* retextures_from;
    int* retextures_to;
    int retexture_count;
    /** The type's recolour-all (npc config opcode 42, rev 241+; rev-242 deob
     *  class454.field5610): while `has_recolor_all`, every face of the body
     *  and the chathead takes `recolor_all` INSTEAD of the per-colour list,
     *  unless a customisation sends its own (class454.method10217). The
     *  retextures still apply. Absent for no opcode 42, or 65535 there (-1 as
     *  the reference's short). A flag, not a -1 value: 0 is a colour, and a
     *  type built zeroed must not paint itself black. */
    bool has_recolor_all;
    int recolor_all;
    /*
     * Movement animation set (-1 = none).
     *
     * The comment that used to sit here said "this rev's NPC config has no
     * turnanim/runanim — turning falls back to walkanim". That is true of dat1
     * and it quietly became the rule for dat2 as well, where the whole set
     * exists: opcodes 15/16 are the turn-on-the-spot pair, 114/115 the run set
     * and 116/117 the crawl set, and `dat2_config_npc.c` has decoded all of
     * them for as long as it has existed. They stopped here.
     *
     * The cost was not theoretical. `World_UpdateMoverMovementAndAnimation`
     * already picks `runanim` over `walkanim` at move_speed >= 8, and
     * `World_EntityFace` already prefers `turnanim` — both have worked for
     * players the whole time — so every one of the 347 npcs that states a run
     * animation ran with its walking legs, and none of the 65 that state a turn
     * animation ever turned on the spot.
     */
    int readyanim;
    int walkanim;
    int walkanim_b;
    int walkanim_r;
    int walkanim_l;
    /** Opcodes 15/16: turn-on-the-spot, left and right. The world facet's
     *  `turnanim` is the left one and `turnanim_r` the right; rev-239
     *  Statics.method1 picks by the direction the yaw is stepping. */
    int turnanim_l;
    int turnanim_r;
    /** Opcodes 114/115: the run set, chosen by the mover at speed. */
    int runanim;
    int runanim_b;
    int runanim_r;
    int runanim_l;
    /** Opcodes 116/117: the crawl set. rev-239 method3520 selects it at move
     *  speed <= 2, which is the ordinary walk while still turning toward the
     *  step -- not only a crawl-typed step. */
    int crawlanim;
    int crawlanim_b;
    int crawlanim_r;
    int crawlanim_l;
    /** NpcType.turnspeed (dat1 opcode 103, default 32). 0 = the entity never
     *  turns — Client-TS entityFace returns immediately for those. */
    int turn_speed;
    /** NpcType opcode 109: the record clears rev-239's class405.field5146. Such
     *  an npc does not slow to speed 2 while turning mid-walk, and its queue
     *  catch-up rungs sit one tile earlier (method3520 / method3611). dat1 has
     *  no such opcode. */
    bool no_rotation_flag;
    /** NpcType opcode 130 (rev 236+): when an ACTION animation finishes, the
     *  entity's idle animator is reset to frame 0 instead of being left wherever
     *  it drifted to underneath. The reference gates its `method9990` on this
     *  exact flag (`class86.method2909` -> `class405.field5176`), and players
     *  never have it (`class105.method2909` returns a hard false). 33 npcs in
     *  osrs239 set it. */
    bool idle_anim_restart;
    /** Model scale, 128 == 1.0 (reference widthScale/heightScale, dat1 resizeh/resizev,
     *  dat2 opcodes 97/98). Applied as scale(width, height, width) — NpcModelLoader. */
    int width_scale;
    int height_scale;
    /** NpcType.alwaysontop (opcode 99). Drives the draw-order tier: the
     *  reference adds alwaysontop NPCs before other players/normal NPCs
     *  (Client.ts addNpcs), so they win the one-entity-per-tile dedup. */
    bool alwaysontop;
    /** NpcType.minimap (opcode 93, a bare flag that *clears* the default).
     *  false = this npc draws no minimap dot — how the reference hides scenery-
     *  like npcs (spawn points, glyphs, invisible event npcs) from the map.
     *  Defaults true; only a record that states opcode 93 turns it off. */
    bool minimap_visible;
    /** NpcType.interactable (dat2 opcode 107, another bare flag that *clears*
     *  the default; dat1 has no such opcode and this is true there).
     *
     *  The reference's minimap gate is BOTH flags, not opcode 93 alone:
     *  `if (var8 != null && var8.isMinimapVisible() && var8.isInteractible())`
     *  in rev-239's `method2403`, tested on the TRANSFORMED composition. Which
     *  is how Jagex hides the Theatre of Blood's Nylocas supports without ever
     *  touching opcode 93 on them — 8358 states `interactable=no` and nothing
     *  else, and the dot never draws. Reading only opcode 93 put a dot on every
     *  such record and made the cache look like it was stating the wrong thing.
     *
     *  Named for the reference field and not for pickability: nothing else in
     *  this client reads it yet, and the minimap is the one place the reference
     *  spends it that we have. */
    bool interactable;
    /**
     * Overhead prayer icon (dat2 opcode 102 / dat1 opcode 102).
     *
     * `head_icon_group` is a SPRITE GROUP id — the archive the icon lives in,
     * 440 `headicons_prayer` for every prayer-switching npc in cache.osrs239 —
     * and `head_icon_index` is the frame within it (0 melee, 1 missiles,
     * 2 magic, matching the player overhead pass). Both -1 when the record
     * states no icon, which is all but 77 of this cache's 16,292 npcs.
     *
     * Every slot the record states (up to TORIRS_NPCTYPE_HEADICON_SLOTS; the
     * record's field is a bit mask of slots), each slot its own group and
     * frame, -1 for a slot it leaves empty: the reference's npc overhead
     * draws every slot whose group and frame are set, each placed by its
     * slot (deob class405.method9179 / method9181, Statics.method6709), and
     * NPC_HEADICON_SPECIFIC's first write copies all of them (class629). No
     * record in cache.osrs239 or cache.osrs242 states more than slot 0.
     */
    int head_icon_group[TORIRS_NPCTYPE_HEADICON_SLOTS];
    int head_icon_index[TORIRS_NPCTYPE_HEADICON_SLOTS];
    /** NpcType ambient/contrast (opcodes 100/101). Contrast arrives pre-scaled
     *  by 5 from the decoder. Used when the era/manifest enables
     *  npc_light_uses_type_ambient_contrast (xrsps); Client-TS ignores them. */
    int ambient;
    int contrast;
    /** NpcType.height (OldSchool opcode 124), -1 when absent.
     *
     *  The height OVERHEADS are anchored to — health bars and hitsplats — not
     *  the model's own height and no effect on the drawn model. The reference
     *  resolves the anchor as `height == -1 ? logicalHeight : height` (NPC's
     *  override of Actor.getLogicalHeight), where logicalHeight is refreshed
     *  from the built model and defaults to 200. This field is the only way a
     *  record can move its own overheads, and it exists precisely because a
     *  model-less npc never refreshes logicalHeight from anything. */
    int height;
    /** Opcode 126 (rev 231+) footprintSize, fine units; the decoder fills
     *  0.4 * size * 128 when the record states none. The deob projects an
     *  npc's overheads from the HIGHEST ground across a square this wide
     *  (Statics.method7004, via NPC.method2869), not the ground at its centre.
     *  0 = sample the centre only, which is every revision before 231. */
    int footprint_size;
    /** Client render hint from the npc's params: draw this npc's model through
     *  the depth-tested kernels rather than the painter's sort. Param
     *  `zbuffer_model` (TORIRS_PARAM_ZBUFFER_MODEL); 0 for every npc that does
     *  not name it, which is the shipping behaviour. */
    int zbuffer_model;
    /** Dat2 opcode 147 (rev 236+) cleared the type's zbuf flag
     *  [class431.field5435]. The rev-241 depth buffer then draws the npc in
     *  two passes, colour then depth, as it draws every player (class77.
     *  method1206; TORIDRAW_MODEL_FLAG_RSZBUF_TWO_PASS). False for dat1 and
     *  for every record without the opcode. */
    bool zbuf_off;
    /** NpcType.multiNpc (dat2 opcode 106) -- same shape as a loc's transform
     *  table (ToriRS_Location.transform_*), resolved the same way, through
     *  VarPManager_ResolveTransform. A shell record with transform_count > 0
     *  carries no model of its own; `transforms[N]` is the live variant's id
     *  for varp/varbit value N, and the last entry is the fallback. -1 dat1
     *  and any record with no opcode 106. */
    int transform_varbit;
    int transform_varp;
    int* transforms;
    int transform_count;
    /**
     * The record's params (config opcode 249), as CS2's `%s` reads them.
     *
     * The WHOLE table, unlike the handful of keys this client resolves into
     * plain fields. That distinction used to be the rule here -- "the client is
     * not a script host, and a param it does not know the meaning of is not
     * data it can act on" -- and it stopped being true: the client IS a script
     * host, and clientscript 5350 reads `param_2312` off whatever the pointer
     * is over to decide which highlight group it belongs in. A key the content
     * never sets costs nothing; only records that carry params allocate.
     */
    /**
     * The record's `category` (loc opcode 61 / npc opcode 18).
     *
     * Carried for the client TRIGGER lookup: a trigger script can be bound to
     * a whole category rather than to one id, and the fishing spot indicators
     * are bound that way -- seventeen npc categories, one script each. Without
     * it the category form of the hash cannot be formed and those scripts stay
     * unreachable, which is indistinguishable from a cache that has none.
     * See game/rs_client_trigger.h. 0 is "no category".
     */
    int category;
    struct ToriRS_Param* params;
    int param_count;
};

/*
 * The entity's own facts -- size, the whole stance set, turn speed -- for a
 * multinpc are the SHELL's: the record the wire named, never the rung its
 * varbit selects. The rung draws the body and names the npc and its ops;
 * it does not move it.
 *
 * Deob (rev 239, src_osrs239_rl1_12_33): Statics.method4320 copies size
 * (op 12), turn speed, readyanim (op 13), the walk set (14/17), the idle
 * turns (15/16) and the run and crawl sets into the actor from
 * `class86.field1237` -- the type decoded off the npc-info add and the
 * changetype mask, never transformed -- and nothing in the type's decode
 * fills an absent field from a transform. `transform()` (class405.method9174)
 * is called only where the model, the name and the ops are read.
 *
 * The cache only makes sense this way. The Corsair Curse's sick crew are
 * shells stating `dream_cyrisus_sitting_up` / `_barely_conscious`, size 2 and
 * turnspeed 0 over rungs that are the crew standing in `human_ready`: taking
 * the rung stood all four up beside their beds (RSProx index 4352 sends the
 * shells with no [bas] at all). The 55 rungs whose shell states no readyanim
 * are the Recipe for Disaster council frozen in place (`hundred_*_frozen`)
 * and the fossil herbiboars: frozen BECAUSE the shell's idle is -1.
 * Verzik's `verzik_initial_base` (no size, no readyanim) under
 * `verzik_initial` (size 5, `verzik_phase1_idle`) is the same rule.
 *
 * Before 2026-10-25 this filled the rung's gaps from the shell and let a
 * rung that stated a field keep it -- the 52 records that disagree, the
 * sick crew among them, showed the wrong stance.
 */
struct ToriRS_NpcEntityFacts
{
    int size;
    int readyanim;
    int walkanim;
    int walkanim_b;
    int walkanim_l;
    int walkanim_r;
    int turnanim;
    int turnanim_r;
    int runanim;
    int runanim_b;
    int runanim_l;
    int runanim_r;
    int crawlanim;
    int crawlanim_b;
    int crawlanim_l;
    int crawlanim_r;
    int turn_speed;
};

/**
 * Fill `out` from the shell -- the record the wire named.
 *
 * `shell` may be NULL (a caller with no wire id, the hotkey spawn): then the
 * drawn record is the only one there is. It may also BE `drawn`, which every
 * non-multinpc is once the caller has looked the wire's id up.
 */
void
ToriRS_NpctypeEntityFacts(
    struct ToriRS_Npctype const* drawn,
    struct ToriRS_Npctype const* shell,
    struct ToriRS_NpcEntityFacts* out);

/* Spotanim (graphical effect) config — reference SpotType (config/SpotType.ts).
 * A single model animated by a seq, with recolour/retexture, resize and a
 * 90-degree angle, lit with custom ambient/contrast. Fed to the world as both
 * a free-standing MapSpotAnim (MAP_ANIM) and an entity-attached graphic. */
struct ToriRS_Spotanimtype
{
    int id;
    int model;   /* single model id */
    int seq;     /* animation seq id, or -1 */
    int resizeh; /* 128 == 1.0 */
    int resizev;
    int angle; /* 0 / 90 / 180 / 270 */
    int ambient;
    int contrast;
    /* Pairs [0, recol_count) / [0, retex_count) apply, in order. osrs239
     * records carry up to 9 recolour pairs and the format up to 255; the
     * source colour may be 0. Each list is allocated to its count from
     * ToriMem_Assets() (NULL when 0) and owned by the type
     * (ToriRS_SpotanimtypeFree releases it). */
    int recol_count;
    int retex_count; /* dat2 only; dat1 leaves 0 */
    int* recol_s;
    int* recol_d;
    int* retex_s;
    int* retex_d;
};

struct ToriRS_Idk
{
    int id;
    int body_part_id;
    int* model_ids;
    int model_ids_count;
    bool not_selectable;
    int recolors_from[10];
    int recolors_to[10];
    int heads[10];
};

struct ToriRS_Objtype
{
    int id;
    char name[TORIRS_NAME_MAX];
    /** Examine text (ObjType.desc, config opcode 3; dat2 raw field is `examine`).
     *  For bank notes it is synthesized in CacheProvider_ObjtypeGet (genCert). */
    char desc[TORIRS_DESC_MAX];
    char inv_actions[TORIRS_MENU_ACTION_SLOTS][TORIRS_MENU_ACTION_LEN];
    /** Ground-stack ops (ObjType.op, config opcodes 30-34) — the right-click
     *  rows for an obj lying on a tile, distinct from the inventory ops. */
    char ground_actions[TORIRS_MENU_ACTION_SLOTS][TORIRS_MENU_ACTION_LEN];
    uint8_t stackable;
    int inventory_model_id;
    /* Noted-item linkage (reference ObjType certlink/certtemplate, opcodes
     * 97/98; dat2 noted_id/noted_template). When cert_template >= 0 the item is
     * a bank note: its own model is 0 and the icon renders the cert_template
     * objtype's model (genCert), while cert_link names the base item. -1 = not
     * a note. */
    int cert_link;
    int cert_template;
    /*
     * Bank-placeholder linkage (dat2 opcodes 148/149) — the note pair's twin,
     * and read the same way. When `placeholder_template >= 0` this record is a
     * placeholder: it carries no model, no name and no ops of its own, and
     * `placeholder_link` names the item it stands for.
     *
     * The reference draws such a record by generating the *linked item's* icon
     * and nothing else (Deobfuscator Statics.method... the `field5038 != -1`
     * arm of the item-sprite builder: it renders `placeholderId` and blits it
     * straight down, with no template paper the way a note has). The greying is
     * not here — `bankmain_drawitem` sets `cc_settrans(120)` on the cell.
     *
     * -1 = not a placeholder / has no placeholder.
     */
    int placeholder_link;
    int placeholder_template;
    /** Weapon/equipment class from the cache record's `category` field, or 0.
     *  This is the key the combat interface's dbtable
     *  (`combat_interface_weapon_category`) is looked up by — cache.osrs230
     *  gives the bronze scimitar 21 and the abyssal whip 150. Carried through
     *  from the cache because nothing else can reconstruct it. */
    int category;
    /** Base GE/alch value (cache opcode 12). The loot tracker's value column
     *  is cost*qty; CS2 reads it through OC_COST (cs2_command 4003). */
    int cost;
    /** Grand Exchange tradeable: dat2 obj opcode 65 (reference ObjType
     *  field5059). OC_FIND's second argument restricts a search to these. dat1
     *  has no Grand Exchange and leaves it 0. */
    int ge_tradeable;
    /** Members-only: dat2 obj opcode 16 (reference ObjType field5030, read by
     *  OC_MEMBERS). A note or placeholder answers for the item it stands for,
     *  copied in once that item is resident (CacheProvider_ObjtypeGet). */
    int members;
    /** Bought-variant template: dat2 obj opcode 140, -1 when this is not a
     *  bought variant. Such a record is never Grand Exchange tradeable. */
    int bought_template;
    /** Shift-click inventory op, dat2 opcode 42 (reference ObjType field5070,
     *  read by OC_SHIFTCLICKIOP). A 0-based index into `inv_actions`, -1 for
     *  "this item has no shift-click op", and **-2 for "unstated"**, which is
     *  the common case: the reference then falls back to op slot 4 when that
     *  slot reads "Drop". 0 is a real index, so -2 has to be written by every
     *  construction path — a calloc'd objtype would otherwise claim op 0.
     *  dat1 has no such opcode, so a classic cache is always -2. */
    int shift_click_drop_index;
    /** Team-cape id (cache opcode 115), 0 = no team. The reference folds this
     *  out of a player's WORN equipment into ClientPlayer.team while decoding
     *  the appearance, and the "Attack" menu row consults it: two players in
     *  different non-zero teams left-click-attack regardless of the Attack
     *  option, two in the same team never do. dat1 does not decode the opcode,
     *  so it stays 0 on a classic cache. */
    int team;
    int zoom2d;
    int xan2d;
    int yan2d;
    int zan2d;
    int offset_x2d;
    int offset_y2d;
    int resize_x;
    int resize_y;
    int resize_z;
    int count_obj[10];
    int count_co[10];
    int ambient;
    int contrast;
    int* recolors_from;
    int* recolors_to;
    int recolor_count;
    int* retextures_from;
    int* retextures_to;
    int retexture_count;
    struct ToriRS_Param* params;
    int param_count;
    /* Worn-equipment model ids for the player appearance build (-1 = none). */
    int manwear;
    int manwear2;
    int manwear3;
    int womanwear;
    int womanwear2;
    int womanwear3;
    int manwear_offset_y;
    int womanwear_offset_y;
    /* Worn-equipment head model ids for the player head/chathead build
     * (reference ObjType.manhead/manhead2/womanhead/womanhead2; -1 = the item
     * covers no head, e.g. a full helm hides hair). */
    int manhead;
    int manhead2;
    int womanhead;
    int womanhead2;
    /* Modern player-composition equipment placement (dat2 ObjType
     * wearpos/wearpos2/wearpos3). The primary position receives the obj;
     * secondary positions are cleared because the item covers those body
     * parts. Dat1 has no equivalent metadata, so all three remain -1 there. */
    int wearpos;
    int wearpos2;
    int wearpos3;
};

struct ToriRS_Sequence
{
    int id;
    int frame_count;
    int* frames;
    int* iframes;
    int* delay;
    int loops;
    bool stretches;
    int priority;
    int replaceheldleft;
    int replaceheldright;
    int maxloops;
    int preanim_move;
    int postanim_move;
    int duplicate_behavior;
    /** Sequence-ordered animation resolved at world build; owned by this sequence. */
    struct ToriRS_Animation* resolved;
    /** Animaya (skeletal) animation id, or -1 if classic frame/framemap. */
    int anim_maya_id;
    /** Skeletal playback range from seq config (animMayaStart/End); duration = end - start. */
    int anim_maya_start;
    int anim_maya_end;
};

/**
 * Neutral representation of a baked Animaya skeletal animation.
 *
 * matrices is a flat array of column-major 4x4 float skinning matrices:
 *   matrices[(frame * bone_count + bone) * 16 .. +15]
 *
 * This is the final skinning matrix: animModelMatrix * invertedModelMatrix(poseId).
 * To skin a vertex: multiply its original position by the weighted sum of the
 * bone matrices for its influences (animaya groups/scales).
 */
struct ToriRS_SkeletalAnim
{
    int id;
    int bone_count;
    int frame_count;
    float* matrices; /* [frame_count * bone_count * 16] */
    /* Transparency, as ToriDraw_SkeletalAnim's: per alpha group its face
     * labels, per frame and group the curve value (x 255 onto face alpha). */
    int alpha_group_count;
    int* alpha_label_counts; /* [alpha_group_count] */
    int** alpha_labels;      /* [alpha_group_count][alpha_label_counts[g]] */
    float* alpha_values;     /* [frame_count * alpha_group_count] */
};

/** Per-vertex animaya skin data attached to a model. */
struct ToriRS_AnimayaSkin
{
    int vertex_count;
    uint8_t* group_counts; /* [vertex_count] */
    uint8_t** groups;      /* [vertex_count][group_count] bone indices  */
    uint8_t** scales;      /* [vertex_count][group_count] bone weights  */
};

/**
 * A sound effect, rendered.
 *
 * The cache stores sound effects as synthesiser programs, not recordings, so the
 * Synth effects use the era's 8-bit unsigned mono PCM (`pcm`, 128 is silence).
 * Recorded index-14 effects use the decoder's exact signed 16-bit PCM
 * (`pcm16`). Exactly one pointer is populated; publication normalises both to
 * the mixer's signed 16-bit form without throwing away recorded-sample detail.
 *
 * `loop_start`/`loop_end` are the effect's loop span in samples. The server's
 * SYNTH_SOUND carries a repeat count, so the span is kept rather than baked in:
 * one render is cached per id and the repeats are stamped in at play time
 * (ToriRS_SoundExpandLoops), which is what the reference client does too.
 *
 * `queue_delay` is the lead-in the render dropped, in client ticks. The server's
 * play delay is relative to the effect's own start, so the game adds this back
 * when queueing — otherwise an effect authored with a 600ms run-up plays 600ms
 * early.
 */
struct ToriRS_Sound
{
    int id;
    uint8_t* pcm;
    int16_t* pcm16;
    int sample_count;
    int sample_rate;
    int channels;
    int loop_start; /* -1 = the effect does not loop */
    int loop_end;
    bool ping_pong;
    int queue_delay;
};

#define TORIRS_SPRITE_REF_MAX 128
#define TORIRS_COMPONENT_TEXT_MAX 256
#define TORIRS_FONT_GLYPH_COUNT 94

struct ToriRS_SpriteFrame
{
    uint32_t* pixels_argb;
    int width;
    int height;
    int crop_x;
    int crop_y;
    int crop_width;
    int crop_height;
    /* The cache's pixel box within the frame. trim_width 0 when the producer
     * stated none. @see ToriDraw_Sprite::trim_x. */
    int trim_x;
    int trim_width;
    int trim_y;
    int trim_height;
    /* Whether the alpha byte is a real channel; carried to the ToriDraw
     * sprite this frame becomes. @see ToriDraw_Sprite::alpha_channel. */
    unsigned char alpha_channel;
};

struct ToriRS_Sprite
{
    char name[64];
    struct ToriRS_SpriteFrame* frames;
    int frame_count;
};

struct ToriRS_Font
{
    char name[16];
    uint8_t* glyph_alpha[TORIRS_FONT_GLYPH_COUNT];
    int glyph_width[TORIRS_FONT_GLYPH_COUNT];
    int glyph_height[TORIRS_FONT_GLYPH_COUNT];
    int offset_x[TORIRS_FONT_GLYPH_COUNT];
    int offset_y[TORIRS_FONT_GLYPH_COUNT];
    int advance[TORIRS_FONT_GLYPH_COUNT + 1];
    int draw_width[256];
    int line_height;
    char charcodeset[256];
};

struct ToriRS_Enum
{
    int id;
    /** The key type character (config opcode 1); 0 when the record has none. */
    char input_type;
    bool output_is_string;
    int default_int;
    char* default_string;
    int* keys;
    int* int_values;
    char** string_values;
    int count;
};

struct ToriRS_Param
{
    int key;
    int int_value;
    char* string_value; /* NULL if int */
};

struct ToriRS_Struct
{
    int id;
    struct ToriRS_Param* params;
    int param_count;
};

/**
 * The base type of every VarClanType (config group 47): what a VARCLAN packet
 * carries for the var and what PUSH_VARCLAN may read. Indexed by var id;
 * -1 for an id with no record or no type.
 */
/** One variable of a group config (deob class437). */
struct ToriRS_GroupTypeVar
{
    int type_id;
    signed char base; /* 0 int, 1 long, 2 string, -1 not a type */
    int32_t default_int;
    int64_t default_long;
    char* default_string;
};

/** A group config's variables, by scope. */
struct ToriRS_GroupType
{
    int var_count[3];
    struct ToriRS_GroupTypeVar* vars[3];
};

struct ToriRS_GroupTypes
{
    struct ToriRS_GroupType* types;
    int count;
};

struct ToriRS_VarClanTypes
{
    signed char* base_type; /* 0 int, 1 long, 2 string */
    int count;
};

struct ToriRS_ParamType
{
    int id;
    char type;
    int default_int;
    long long default_long;
    int is_string;
    char* default_string;
};

/** One rectangle of a world map area: a piece of the real world (source
 *  plane/region) blitted to a piece of the map surface (display region).
 *  The four cache section types differ only in which fields are present, so
 *  they decode into one struct — chunk granularity is 8 tiles, region 64. */
enum ToriRS_WorldMapSectionKind
{
    /* Cache type byte 0. Rectangle of regions -> rectangle of regions. */
    TORIRS_WORLDMAP_SECTION_REGION_RANGE = 0,
    /* Cache type byte 1. Single region -> single region. */
    TORIRS_WORLDMAP_SECTION_REGION = 1,
    /* Cache type byte 2. Chunk range inside one region, with a plane span. */
    TORIRS_WORLDMAP_SECTION_CHUNK_RANGE = 2,
    /* Cache type byte 3. Single chunk -> single chunk. */
    TORIRS_WORLDMAP_SECTION_CHUNK = 3,
};

struct ToriRS_WorldMapSection
{
    enum ToriRS_WorldMapSectionKind kind;
    int min_plane;
    int planes;
    /* Source (world) side. */
    int src_region_x;
    int src_region_y;
    int src_region_x_end;
    int src_region_y_end;
    int src_chunk_x;
    int src_chunk_y;
    int src_chunk_x_end;
    int src_chunk_y_end;
    /* Display (map surface) side. */
    int dst_region_x;
    int dst_region_y;
    int dst_region_x_end;
    int dst_region_y_end;
    int dst_chunk_x;
    int dst_chunk_y;
    int dst_chunk_x_end;
    int dst_chunk_y_end;
};

/** A map element placement from the "compositemap" archive. */
struct ToriRS_WorldMapIcon
{
    int element; /* map element (MEC) config id */
    int coord;   /* packed source coord: plane<<28 | x<<14 | y */
    int hidden;
};

/**
 * Where one piece of the map surface gets its tiles. `kind` 0 is a whole 64x64
 * region, `kind` 1 one 8x8 chunk of one — a region assembled from chunks has
 * several of these, all with the same dst_region_x/y.
 */
struct ToriRS_WorldMapRegionSource
{
    int kind;
    int min_plane;
    int planes;
    int src_region_x;
    int src_region_y;
    int src_chunk_x;
    int src_chunk_y;
    int dst_region_x;
    int dst_region_y;
    int dst_chunk_x;
    int dst_chunk_y;
    /* Geography table group/file. -1 at OSRS >= 238, which drops the pair. */
    int group_id;
    int file_id;
};

struct ToriRS_WorldMapArea
{
    int id;
    char* internal_name;
    char* external_name;
    int origin; /* packed coord */
    int background_colour;
    int is_main;
    int zoom;
    struct ToriRS_WorldMapSection* sections;
    int section_count;
    struct ToriRS_WorldMapIcon* icons;
    int icon_count;
    struct ToriRS_WorldMapRegionSource* region_sources;
    int region_source_count;
    /* Display-side region bounds, filled from the sections at decode time. */
    int region_low_x;
    int region_high_x;
    int region_low_y;
    int region_high_y;
    /* Overview pane (clientCode 1401): opaque ARGB from table 19's
     * compositetexture PNG for this area id. NULL when the archive has no
     * matching file. Owned here; freed with the areas object. */
    uint32_t* overview_pixels;
    int overview_width;
    int overview_height;
};

/**
 * Every world map area in the cache — one object, loaded in two halves, as the
 * reference loads it.
 *
 * THE AREAS ("details": names, origin, zoom, sections, bounds) are decoded at
 * boot (Task_Dat2WorldMapAreasLoad; reference boot state class78.field658,
 * Statics.java:38805-38823, class652.method13748), so every world map script
 * op that reads an area answers at once. THE COMPOSITE ("compositemap": the
 * surface's region sources and the element icons; "compositetexture": the
 * overview PNGs) is decoded only when the map is first shown, detached and
 * sliced, and filled into these same area records in place: an area's
 * region_sources, icons and overview_pixels are empty until then, and
 * `composite_loaded` says when they are not (what WORLDMAP_ISLOADED reports).
 * The records never move, so a pointer to an area taken before the fill stays
 * good after it.
 */
struct ToriRS_WorldMapAreas
{
    struct ToriRS_WorldMapArea* areas;
    int count;
    /** 1 once every area's composite half is filled in. */
    int composite_loaded;
};

/** Map element config ("mapFunctions", config group 35). */
struct ToriRS_MapElement
{
    int id;
    char* name;
    int text_size;
    int category;
    int sprite_id;
};

enum ToriRS_ComponentType
{
    /* Wire values from IF1/IF3 (dat1/dat2) — must match cache decode. */
    TORIRS_COMPONENT_LAYER = 0,
    TORIRS_COMPONENT_UNUSED = 1,
    TORIRS_COMPONENT_INV = 2,
    TORIRS_COMPONENT_RECT = 3,
    TORIRS_COMPONENT_TEXT = 4,
    TORIRS_COMPONENT_GRAPHIC = 5,
    TORIRS_COMPONENT_MODEL = 6,
    TORIRS_COMPONENT_INV_TEXT = 7,
    /* IF1 tooltip (2007-era caches, e.g. OldSchool revision 1): a hover box
     * whose `text` the client draws in p12 on a 0xFFFFA0 panel once the
     * pointer has rested on it (Client.drawLayer type 8). */
    TORIRS_COMPONENT_TOOLTIP = 8,
    TORIRS_COMPONENT_LINE = 9,
};

/* Some interface onLoad hooks (e.g. the bank's) declare 30+ int script params
 * (CS2_Script.int_argument_count), well past the old cap of 16. Truncating argv there
 * left the trailing script locals uninitialized (0), which surfaced as a CC_CREATE
 * with parent_id=0 several gosub calls deep. */
#define TORIRS_COMPONENT_HOOK_ARG_MAX 64
/** Matches OSRS INV slotGraphic array length (equipment silhouettes, etc.). */
#define TORIRS_INV_SLOT_MAX 20

/**
 * Target-mask flags — "what may this component be aimed at".
 *
 * Client-TS `Client.targetMask` names the low four (`& 0x1` ground obj,
 * `& 0x2` npc, `& 0x4` loc, `& 0x8` player) and they mean the same thing in
 * every generation this client reads. The held-item flag does NOT: dat1 spells
 * carry it at 0x10 (Client.ts `targetMask & 0x10` in the inventory branch, and
 * the `targetMask === 0x10` test that snaps the sidebar to the backpack), while
 * dat2 spells carry it at 0x20 — `magic_spellbook:high_alchemy` decodes to
 * exactly 0x20, and clientscript 2617 reads it as `testbit(mask, 5)`.
 *
 * Both are therefore real, era-owned values and neither is remapped on the way
 * in: `if_gettargetmask` has to hand a dat2 script back the bit its own cache
 * wrote. `ToriRS_Features.target_mask_held` is what a *client-side* reader asks
 * instead of hardcoding either one.
 */
#define TORIRS_TARGET_MASK_OBJ 0x01
#define TORIRS_TARGET_MASK_NPC 0x02
#define TORIRS_TARGET_MASK_LOC 0x04
#define TORIRS_TARGET_MASK_PLAYER 0x08
/** dat1 held-item flag (Client.ts). */
#define TORIRS_TARGET_MASK_HELD_CLASSIC 0x10
/** dat2 held-item flag (OldSchool IF3). */
#define TORIRS_TARGET_MASK_HELD_OSRS 0x20
/** Where dat2 packs the six target flags inside `clickMask`. */
#define TORIRS_TARGET_MASK_IF3_SHIFT 11
#define TORIRS_TARGET_MASK_IF3_BITS 0x3F

/** Hook string args (e.g. button labels passed to onLoad procs) are rare and
 * short — keep a small inline pool so hooks stay memcpy-safe PODs. */
#define TORIRS_COMPONENT_HOOK_STR_MAX 4
#define TORIRS_COMPONENT_HOOK_STR_LEN 80

struct ToriRS_ScriptHook
{
    int argc;
    int argv[TORIRS_COMPONENT_HOOK_ARG_MAX];
    /* Bit i set = arg position i is a string; strings fill strv[] in position
     * order (k-th set bit -> strv[k]). argv[i] is unused at string positions. */
    uint64_t str_mask;
    int str_argc;
    char strv[TORIRS_COMPONENT_HOOK_STR_MAX][TORIRS_COMPONENT_HOOK_STR_LEN];
};

struct ToriRS_Component;

/* The four inv-slot columns, split out of struct ToriRS_Component and minted
 * only for the components that are inventories. Inline they were 2800 of a
 * component's 4556 bytes -- 61% -- carried by every label, rectangle, model
 * and line in every loaded pack, roughly 4 MB across a gameframe, for the sake
 * of the few dozen grids that use them. sprite_ref is the bulk of it.
 *
 * NULL means not-an-inventory, and reads the same as the all-zero columns a
 * non-inventory component used to carry: every reader either tests the id for
 * > 0 or is already handed a NULL-checked pointer. */
struct ToriRS_ComponentInvSlots
{
    /** Raw cache inv-slot graphic ids (dat2 invSlotGraphicId). */
    int graphic_id[TORIRS_INV_SLOT_MAX];
    /** Per-slot pixel offsets (dat1 invSlotOffsetX/Y). */
    int offset_x[TORIRS_INV_SLOT_MAX];
    int offset_y[TORIRS_INV_SLOT_MAX];
    /** Empty-slot background sprite refs (dat1 invSlotGraphic name or dat2 spr:id). */
    char sprite_ref[TORIRS_INV_SLOT_MAX][TORIRS_SPRITE_REF_MAX];
};

/* Mints the block on first write. Every caller is already inside a branch that
 * has established the component is an inventory. */
struct ToriRS_ComponentInvSlots*
ToriRS_ComponentInvSlotsEnsure(struct ToriRS_Component* component);

struct ToriRS_Component
{
    /**
     * The component's strings -- sprite_ref, sprite_active_ref, text,
     * active_text, option, ops[], target_verb, target_base -- in ONE owned
     * block (ToriRS_ComponentSetStrings), never NULL: an absent one is "".
     * They were fixed arrays (1,152 of the struct's 1,680 bytes at 32-bit, for
     * strings that are mostly empty or a word); a ComponentPack's components are
     * read-only templates (the tree copies a string into its own node when it
     * builds one), so the block is set once by the converter and freed with
     * the component (torirs_component_release_owned). NULL `strings` with every
     * pointer at "" is a component with none.
     */
    char* strings;
    int id;
    enum ToriRS_ComponentType type;
    int parent_id;
    int rel_x;
    int rel_y;
    int width;
    int height;
    /** Client.ts scrollHeight / dat1 scroll. Layer content height; 0 = no vertical scroll. */
    int scroll_height;
    /** dat2 scrollWidth. Layer content width; 0 = no horizontal scroll. */
    int scroll_width;
    /** dat2 noClickThrough — a LAYER-only field, decoded beside scrollWidth /
     *  scrollHeight. The reference treats it as "input stops here": a layer
     *  carrying it swallows whatever is drawn underneath it (rt4
     *  `Cs1ScriptRunner:542` resets the minimenu to Cancel; `InterfaceList:666`
     *  unlinks the pending wheel dispatches). See UITreeComponent
     *  no_click_through, which until now only CS2's if_/cc_setnoclickthrough
     *  could set. */
    uint8_t no_click_through;
    /** IF3 layout base rect (dat2 baseX/baseY/baseWidth/baseHeight). */
    int base_x;
    int base_y;
    int base_width;
    int base_height;
    int8_t x_mode;
    int8_t y_mode;
    int8_t width_mode;
    int8_t height_mode;
    int aspect_w;
    int aspect_h;
    uint8_t if3;
    /** Raw cache graphic id (dat2 graphic); UITree scene_id when building. */
    int graphic;
    /** dat2 activeGraphic / spriteId2. */
    int graphic_active;
    /** dat2 outline (borderType). */
    int outline;
    /** dat2 graphicShadow. */
    int graphic_shadow;
    /** dat2 angle (spriteAngle, 16-bit scale in reference GL path). */
    int sprite_angle;
    uint8_t horizontal_flip;
    uint8_t vertical_flip;
    int transparency;
    /** Raw text horizontal alignment (dat2 textHorizontalAlignment). */
    int text_h_align;
    /** Raw text vertical alignment (dat2 textVerticalAlignment). */
    int text_v_align;
    /** Raw text line height (dat2 textLineHeight); 0 = font default. */
    int text_line_height;
    /** LINE widget direction: 1 = horizontal (dat2 lineDirection). */
    uint8_t line_horizontal;
    uint8_t drag_dead_zone;
    uint8_t drag_dead_time;
    char const* sprite_ref;
    /** Client.ts graphic2 / dat activeGraphic: sprite when getIfActive. */
    char const* sprite_active_ref;
    /** MODEL components only. dat1 modelType / dat2 modelType.
     *  Selects what model_id refers to and src2 render path:
     *    0 = none
     *    1 = widget obj model (spellbook runes, static previews) → bake as sprite/graphic
     *    2 = NPC chat head (model_id = npc id) → live 3D draw + anim
     *    3 = player chat head (model_id = appearance hash) → live 3D draw + anim
     *    4 = item on MODEL slot (model_id = obj id) — unsupported initially
     *    5 = local player model (equipment UI) — unsupported initially */
    int model_type;
    /** Widget/NPC/item model index when type==MODEL; meaning depends on model_type. */
    int model_id;
    /** Client.ts model2Type/model2Id: the model drawn when getIfActive() holds,
     *  the MODEL-widget twin of sprite_active_ref / active_text. Type 0 means
     *  "no model", and the reference then draws *nothing* — that is how the 254
     *  special-attack bar works: dark cover segments over a green bar, each
     *  cover going away once spec energy passes its threshold. */
    int active_model_type;
    int active_model_id;
    /** MODEL cache sequence (dat2 modelSeqId); -1 = none. Reference widget.sequenceId. */
    int model_seq_id;
    int model_active_seq_id;
    /** MODEL preview camera: dat2 modelZoom / dat1 zoom. */
    int model_zoom;
    /** MODEL preview pitch: dat2 modelXAngle / dat1 xan. */
    int model_xan;
    /** MODEL preview yaw: dat2 modelYAngle / dat1 yan. */
    int model_yan;
    /** MODEL preview roll: dat2 modelZAngle (IF3 only). */
    int model_zan;
    /** MODEL orientation: dat2 modelXOffset / anInt5907 (IF3 only). Added to X after rotate. */
    int model_x_offset;
    /** MODEL depth offset: dat2 modelYOffset / anInt5921 (IF3 only). Added to Y and Z. */
    int model_y_offset;
    /** MODEL projection mode: dat2 modelOrthographic (IF3 only).
     *  1 = orthographic projection path; 0 = perspective (objRender / drawModel2D). */
    uint8_t model_orthog;
    /** MODEL projection scale: dat2 aBoolean411 (IF3 only).
     *  Deobfuscator Widget.useFixedZoom: 1 = zoom3d = widget zoom (drawModel2DAtZoom); 0 = 512
     * (drawModel2D). */
    uint8_t model_fixed_zoom;
    /** MODEL IF3 cache extras (dat2 aShort50 / aShort49 / anInt5957 / anInt5920). */
    int16_t model_cache_short50;
    int16_t model_cache_short49;
    int32_t model_cache_an5957;
    int32_t model_cache_an5920;
    int color;
    int filled;
    int font_id;
    int center;
    int shadowed;
    /** Client.ts text: inactive label. */
    char const* text;
    /** Client.ts text2 / dat activeText. Used when script comparators pass. */
    char const* active_text;
    int inv_cols;
    int inv_rows;
    int margin_x;
    int margin_y;
    /** Inventory drag/swap allowed (reference IfType.objSwap || objReplace,
     * dat1 draggable || swappable). Equipment/worn grids decode false so their
     * items can't be dragged; the backpack decodes true. 1 = draggable. */
    int inv_can_drag;
    /** Inventory ObjType-op rows allowed (reference IfType.objOps, dat1
     * `interactable`). When false the item's Drop / wield / op1-5 rows are
     * suppressed — e.g. a shop's sell grid shows only its own iop buttons
     * (Value/Sell) + Examine. 1 = show obj ops. */
    int inv_obj_ops;
    /** Inventory "Use" row allowed (reference IfType.objUse, dat1 `usable`).
     * Suppressed on grids like the shop sell inventory. 1 = show "Use". */
    int inv_obj_use;
    /** LINE widget line thickness (dat2 lineWidth). */
    int line_width;
    /** Inv-slot columns, or NULL when this component is not an inventory.
     *  Owned; released by torirs_component_release_owned. */
    struct ToriRS_ComponentInvSlots* inv_slots;
    /** Client.ts hide: layer skipped unless hovered_component_id == component id. */
    uint8_t hide;
    int button_type;
    int client_code;
    /** IF1/IF3 clickMask / serverActiveProperties.events. */
    int32_t click_mask;
    /**
     * Which kinds of thing this component can be aimed at once its target verb
     * is armed — the reference `IfType.targetMask` / `if_gettargetmask`.
     *
     * Normalised here rather than at the call site because the two cache
     * generations store it in different places: dat1 keeps it as its own 2-byte
     * field on a BUTTON_TARGET/INV component, dat2 folds it into `clickMask`
     * bits 11..16. Both decode to the same low four flags (see
     * `TORIRS_TARGET_MASK_*`); the held-item flag is the one that moved between
     * eras, which is why reading it goes through ToriRS_Features.
     *
     * 0 for every component that is not targetable, which is what makes
     * `if_gettargetmask() != 0` the spellbook's own is-this-a-target test.
     */
    int32_t target_mask;
    /** Client.ts overLayerId. dat1 overlayer / dat2 linkedComponentId. -1 = none. */
    int over_layer_id;
    /** Client.ts colourOver: hover tint when inactive. 0 = none. */
    int over_color;
    /** Client.ts colour2: colour when getIfActive. 0 = keep base. */
    int active_color;
    /** Client.ts colour2Over: hover tint when active. 0 = none. */
    int active_over_color;
    int scripts_count;
    int** scripts;
    int* scripts_lengths;
    /** Sized independently of scripts_count in the cache format. */
    int comparator_count;
    int* script_comparator;
    int* script_operand;
    uint8_t script_kind;
    /* The eighteen script hooks, lazily allocated per kind — see
     * engine/torirs_component_hook.h for why they are no longer inline (they
     * were 51% of this struct, carried by every component whether it declared
     * one or not). Indexed by ToriRS_ComponentHookKind; go through the
     * accessors, which distinguish "absent" from "present but empty". */
    struct ToriRS_ScriptHook* hooks[TORIRS_COMPONENT_HOOK_COUNT];
    /* The transmit hooks' trigger lists, as long as the cache says (it
     * counts them in a byte). Owned, ToriMem_Assets(), NULL when empty:
     * they were inline arrays of 8 that cut longer lists without a word. */
    int inventory_triggers_count;
    int* inventory_triggers;
    int varp_triggers_count;
    int* varp_triggers;
    int stat_triggers_count;
    int* stat_triggers;
    /** GRAPHIC with no sprite refs: draw nothing, keep layout hitbox. */
    uint8_t graphic_hitbox_only;
    /** dat2 tiled: repeat sprite across IF3 layout rect. */
    uint8_t tiled;
    char const* option;
    char const* ops[TORIRS_MENU_ACTION_SLOTS];
    /** BUTTON_TARGET spell strings (dat1 targetVerb/targetText, dat2
     * targetVerb/targetText): "Cast" + "Wind Strike" form the "Cast Wind
     * Strike ..." target-mode verb. Empty when the component is not a spell. */
    char const* target_verb;
    char const* target_base;
};

struct ToriRS_ComponentPack
{
    struct ToriRS_Component* components;
    int component_count;
};

void
ToriRS_SpriteFrameFree(struct ToriRS_SpriteFrame* frame);

void
ToriRS_ComponentApplyWalkLayout(
    struct ToriRS_Component* component,
    int parent_id,
    int rel_x,
    int rel_y);

void
ToriRS_MapTerrainFree(struct ToriRS_MapTerrain* terrain);

void
ToriRS_MapLocsFree(struct ToriRS_MapLocs* locs);

void
ToriRS_FlotypeFree(struct ToriRS_Flotype* flotype);

void
ToriRS_LocationFree(struct ToriRS_Location* loc);

/*
 * The model table a scene draws `loc` with: its low-detail table when
 * `low_detail` (ToriRS_LowMem::loc_low_detail_models) and the loc has one,
 * else its own shapes / models / lengths. A view: nothing is copied, and it
 * lives as long as `loc`. Every reader that picks models to load or to build
 * asks here, so a load and the build it feeds never pick different tables.
 */
struct ToriRS_LocationModels
ToriRS_LocationModelTable(
    const struct ToriRS_Location* loc,
    int low_detail);

void
ToriRS_NpctypeFree(struct ToriRS_Npctype* npctype);

void
ToriRS_IdkFree(struct ToriRS_Idk* idk);

void
ToriRS_ObjtypeFree(struct ToriRS_Objtype* objtype);

void
ToriRS_SpotanimtypeFree(struct ToriRS_Spotanimtype* spotanimtype);

void
ToriRS_SequenceFree(struct ToriRS_Sequence* seq);

void
ToriRS_ModelFree(struct ToriRS_Model* model);

/** Free all owned arrays on model; leaves an empty shell (counts/flags unchanged). */
void
ToriRS_ModelReleaseArrays(struct ToriRS_Model* model);

void
ToriRS_ModelAssertPnmTextureInvariant(struct ToriRS_Model const* model);

void
ToriRS_AnimationFree(struct ToriRS_Animation* anim);

void
ToriRS_SkeletalAnimFree(struct ToriRS_SkeletalAnim* skeletal);

void
ToriRS_AnimayaSkinFree(struct ToriRS_AnimayaSkin* skin);

void
ToriRS_TextureFree(struct ToriRS_Texture* texture);

void
ToriRS_SpriteFree(struct ToriRS_Sprite* sprite);

void
ToriRS_FontFree(struct ToriRS_Font* font);

void
ToriRS_SoundFree(struct ToriRS_Sound* sound);

void
ToriRS_EnumFree(struct ToriRS_Enum* e);

void
ToriRS_StructFree(struct ToriRS_Struct* s);

void
ToriRS_ParamTypeFree(struct ToriRS_ParamType* p);

/** What ToriRS_ComponentSetStrings copies in: the converter's own buffers,
 *  each NUL-terminated (NULL or "" = none). */
struct ToriRS_ComponentStringsIn
{
    char const* sprite_ref;
    char const* sprite_active_ref;
    char const* text;
    char const* active_text;
    char const* option;
    char const* ops[TORIRS_MENU_ACTION_SLOTS];
    char const* target_verb;
    char const* target_base;
};

/** Point every string field of `component` at "" (no block). For a component
 *  made without a converter, and a pack slot that did not convert. */
void
ToriRS_ComponentStringsClear(struct ToriRS_Component* component);

/** Copy `in` into one block the component owns and point its fields into it
 *  (empty ones at ""). Replaces any earlier block. Each string is cut at its
 *  old fixed field's length (TORIRS_COMPONENT_TEXT_MAX and the rest), so what
 *  a reader sees is what the arrays held. */
void
ToriRS_ComponentSetStrings(
    struct ToriRS_Component* component,
    struct ToriRS_ComponentStringsIn const* in);

void
ToriRS_ComponentFree(struct ToriRS_Component* component);

void
ToriRS_ComponentPackFree(struct ToriRS_ComponentPack* pack);

size_t
ToriRS_ComponentPackSizeOf(const struct ToriRS_ComponentPack* pack);

size_t
ToriRS_MapTerrainSizeOf(const struct ToriRS_MapTerrain* terrain);

size_t
ToriRS_MapLocsSizeOf(const struct ToriRS_MapLocs* locs);

size_t
ToriRS_FlotypeSizeOf(const struct ToriRS_Flotype* flotype);

size_t
ToriRS_LocationSizeOf(const struct ToriRS_Location* loc);

size_t
ToriRS_NpctypeSizeOf(const struct ToriRS_Npctype* npctype);

size_t
ToriRS_IdkSizeOf(const struct ToriRS_Idk* idk);

size_t
ToriRS_ObjtypeSizeOf(const struct ToriRS_Objtype* objtype);

size_t
ToriRS_SpotanimtypeSizeOf(const struct ToriRS_Spotanimtype* spotanimtype);

size_t
ToriRS_SequenceSizeOf(const struct ToriRS_Sequence* seq);

size_t
ToriRS_ModelSizeOf(const struct ToriRS_Model* model);

size_t
ToriRS_AnimationSizeOf(const struct ToriRS_Animation* anim);

size_t
ToriRS_SkeletalAnimSizeOf(const struct ToriRS_SkeletalAnim* skeletal);

size_t
ToriRS_AnimayaSkinSizeOf(const struct ToriRS_AnimayaSkin* skin);

size_t
ToriRS_TextureSizeOf(const struct ToriRS_Texture* texture);

size_t
ToriRS_SpriteSizeOf(const struct ToriRS_Sprite* sprite);

size_t
ToriRS_FontSizeOf(const struct ToriRS_Font* font);

size_t
ToriRS_SoundSizeOf(const struct ToriRS_Sound* sound);

size_t
ToriRS_ComponentSizeOf(const struct ToriRS_Component* component);

#endif

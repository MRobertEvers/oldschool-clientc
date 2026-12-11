#ifndef RSCACHE_DATATYPES_DAT2_CONFIG_LOC_H
#define RSCACHE_DATATYPES_DAT2_CONFIG_LOC_H

#include "../rsbuffer.h"
#include "../rscache_presence.h"
#include "../rscache_profile.h"
#include "dat2_configs.h"
#include "dat2_entity_ops.h"

#include <stdbool.h>

enum RSCache_Dat2LocShape
{
    RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE = 0,
    RSCACHE_LOC_SHAPE_WALL_TRI_CORNER = 1,
    RSCACHE_LOC_SHAPE_WALL_TWO_SIDES = 2,
    RSCACHE_LOC_SHAPE_WALL_RECT_CORNER = 3,

    // Inside decor is not moved by wall offset.
    RSCACHE_LOC_SHAPE_WALL_DECOR_INSIDE = 4,
    // Outside decor is moved by wall offset.
    RSCACHE_LOC_SHAPE_WALL_DECOR_OUTSIDE = 5,
    RSCACHE_LOC_SHAPE_WALL_DECOR_DIAGONAL_OUTSIDE = 6,
    RSCACHE_LOC_SHAPE_WALL_DECOR_DIAGONAL_INSIDE = 7,
    RSCACHE_LOC_SHAPE_WALL_DECOR_DIAGONAL_DOUBLE = 8,

    RSCACHE_LOC_SHAPE_WALL_DIAGONAL = 9,

    RSCACHE_LOC_SHAPE_SCENERY = 10,
    RSCACHE_LOC_SHAPE_SCENERY_DIAGONAL = 11,

    RSCACHE_LOC_SHAPE_ROOF_SLOPED = 12,
    RSCACHE_LOC_SHAPE_ROOF_SLOPED_OUTER_CORNER = 13,
    RSCACHE_LOC_SHAPE_ROOF_SLOPED_INNER_CORNER = 14,
    RSCACHE_LOC_SHAPE_ROOF_SLOPED_HARD_INNER_CORNER = 15,
    RSCACHE_LOC_SHAPE_ROOF_SLOPED_HARD_OUTER_CORNER = 16,
    RSCACHE_LOC_SHAPE_ROOF_FLAT = 17,
    RSCACHE_LOC_SHAPE_ROOF_SLOPED_OVERHANG = 18,
    RSCACHE_LOC_SHAPE_ROOF_SLOPED_OVERHANG_OUTER_CORNER = 19,
    RSCACHE_LOC_SHAPE_ROOF_SLOPED_OVERHANG_INNER_CORNER = 20,
    RSCACHE_LOC_SHAPE_ROOF_SLOPED_OVERHANG_HARD_OUTER_CORNER = 21,

    RSCACHE_LOC_SHAPE_FLOOR_DECORATION = 22,
};

enum RSCache_Dat2LocParamType
{
    RSCACHE_LOC_PARAM_TYPE_INT = 0,
    RSCACHE_LOC_PARAM_TYPE_STRING = 1,
};

/**
 * The fields a loc stream can state, for `RSCache_Dat2ConfigLoc.present`.
 *
 * Keyed by meaning, not opcode: where an era moved a field to another opcode
 * (model lists became 6/7 with int ids at rev 237, the map function is 60 in
 * dat1, 82 in OldSchool and 107 in RS2, the map scene is 102 in RS2), every
 * decoder maps whichever opcode it reads onto the one field and the encoder
 * writes the current codec's spelling. Distinct opcodes that set the same
 * struct value with a different meaning are distinct fields: 17 / 18 / 27 all
 * touch the walk and projectile flags, 77 and 92 both carry the transforms, and
 * 21 / 81 / 93 / 94 / 95 each select a contour mode.
 *
 * The opcodes a layout reads but the record does not model (25, 42, 44, 45;
 * RS2's 82, 88, 90, 91, 96..99, 103..105 and 163..191; a pre-237 100 or 101; a
 * pre-220 91 or 96; pre-242 97/98) have no field: they are kept verbatim in
 * `raw_ops` and written back by the layout that read them.
 */
enum RSCache_Dat2ConfigLocField
{
    RSCACHE_LOC_FIELD_MODELS = 0,            /* 1, rev 237+ 6; RS2 nested 1 and 5 */
    RSCACHE_LOC_FIELD_MODELS_FLAT,           /* 5, rev 237+ 7 */
    RSCACHE_LOC_FIELD_NAME,                  /* 2 */
    RSCACHE_LOC_FIELD_DESC,                  /* 3 */
    RSCACHE_LOC_FIELD_SIZE_X,                /* 14 */
    RSCACHE_LOC_FIELD_SIZE_Z,                /* 15 */
    RSCACHE_LOC_FIELD_UNSOLID,               /* 17: walk and projectiles pass */
    RSCACHE_LOC_FIELD_PROJECTILES_PASS,      /* 18 */
    RSCACHE_LOC_FIELD_INTERACTIVE,           /* 19 */
    RSCACHE_LOC_FIELD_CONTOUR_GROUND,        /* 21: contour type 1 */
    RSCACHE_LOC_FIELD_SHARELIGHT,            /* 22 */
    RSCACHE_LOC_FIELD_OCCLUDE,               /* 23 */
    RSCACHE_LOC_FIELD_ANIM,                  /* 24 */
    RSCACHE_LOC_FIELD_INTERACT_TYPE_1,       /* 27 */
    RSCACHE_LOC_FIELD_WALL_WIDTH,            /* 28 */
    RSCACHE_LOC_FIELD_AMBIENT,               /* 29 */
    RSCACHE_LOC_FIELD_OP1,                   /* 30 + n (RS2 also 150 + n, n < 5) */
    RSCACHE_LOC_FIELD_OP2,                   /* 31 */
    RSCACHE_LOC_FIELD_OP3,                   /* 32 */
    RSCACHE_LOC_FIELD_OP4,                   /* 33 */
    RSCACHE_LOC_FIELD_OP5,                   /* 34 */
    RSCACHE_LOC_FIELD_OP6,                   /* 35 */
    RSCACHE_LOC_FIELD_OP7,                   /* 36 */
    RSCACHE_LOC_FIELD_OP8,                   /* 37 */
    RSCACHE_LOC_FIELD_OP9,                   /* 38 */
    RSCACHE_LOC_FIELD_CONTRAST,              /* 39 */
    RSCACHE_LOC_FIELD_RECOLOURS,             /* 40 */
    RSCACHE_LOC_FIELD_RETEXTURES,            /* 41 */
    RSCACHE_LOC_FIELD_MAP_FUNCTION,          /* dat1 60, OldSchool 82, RS2 107 */
    RSCACHE_LOC_FIELD_CATEGORY,              /* 61 */
    RSCACHE_LOC_FIELD_MIRROR,                /* 62 */
    RSCACHE_LOC_FIELD_NO_SHADOW,             /* 64 */
    RSCACHE_LOC_FIELD_RESIZE_X,              /* 65 */
    RSCACHE_LOC_FIELD_RESIZE_HEIGHT,         /* 66 */
    RSCACHE_LOC_FIELD_RESIZE_Z,              /* 67 */
    RSCACHE_LOC_FIELD_MAP_SCENE,             /* 68; RS2 and pre-237 102 */
    RSCACHE_LOC_FIELD_FORCE_APPROACH,        /* 69 */
    RSCACHE_LOC_FIELD_OFFSET_X,              /* 70 */
    RSCACHE_LOC_FIELD_OFFSET_Y,              /* 71 */
    RSCACHE_LOC_FIELD_OFFSET_Z,              /* 72 */
    RSCACHE_LOC_FIELD_FORCE_DECOR,           /* 73 */
    RSCACHE_LOC_FIELD_BREAK_ROUTEFINDING,    /* 74 */
    RSCACHE_LOC_FIELD_RAISE_OBJECT,          /* 75 */
    RSCACHE_LOC_FIELD_MULTI,                 /* 77 */
    RSCACHE_LOC_FIELD_MULTI_DEFAULT,         /* 92: 77 plus a default loc */
    RSCACHE_LOC_FIELD_SOUND,                 /* 78 */
    RSCACHE_LOC_FIELD_SOUND_RANDOM,          /* 79 */
    RSCACHE_LOC_FIELD_CONTOUR_GROUND_HEIGHT, /* 81: contour type 2 */
    RSCACHE_LOC_FIELD_NO_RANDOM_ANIM_START,  /* 89 */
    RSCACHE_LOC_FIELD_DEFER_ANIM_CHANGE,     /* OldSchool 90 */
    RSCACHE_LOC_FIELD_SOUND_DISTANCE_FADE,   /* rev 220+ 91 */
    RSCACHE_LOC_FIELD_SOUND_FADE,            /* rev 220+ 93 */
    RSCACHE_LOC_FIELD_CONTOUR_TYPE_3,        /* pre-220 93 */
    RSCACHE_LOC_FIELD_UNKNOWN1,              /* OldSchool 94 */
    RSCACHE_LOC_FIELD_CONTOUR_TYPE_4,        /* RS2 94 */
    RSCACHE_LOC_FIELD_SOUND_VISIBILITY,      /* rev 220+ 95 */
    RSCACHE_LOC_FIELD_CONTOUR_TYPE_5,        /* pre-220 95 */
    RSCACHE_LOC_FIELD_RAISE,                 /* rev 220+ 96 */
    RSCACHE_LOC_FIELD_SUB_OPS,               /* rev 237+ 100 */
    RSCACHE_LOC_FIELD_COND_OPS,              /* rev 237+ 101 */
    RSCACHE_LOC_FIELD_COND_SUB_OPS,          /* rev 237+ 102 */
    RSCACHE_LOC_FIELD_RANDOM_ANIMS,          /* 106 */
    RSCACHE_LOC_FIELD_CAMPAIGNS,             /* 160 */
    RSCACHE_LOC_FIELD_PARAMS,                /* 249 */
    RSCACHE_LOC_FIELD_COUNT
};

/*
 * One model table as a record states it: opcode 1 or 6 (a model per entry,
 * each with its shape) or 5 or 7 (one flat list, `shapes` NULL, count 1); in
 * RS2 634+ a nested table (each shape owns `lengths[i]` models).
 *
 * `opcode` is the one it was stated under. An OldSchool encoder writes a table
 * back under it when the layout reads that opcode with that id width and the
 * ids fit; otherwise under the layout's own spelling (rev 237+: 6/7). The RS2
 * nested layouts read the low-detail table as opcode 5's second block and
 * mark it `opcode` 5 even when that block is empty. `count` 0: no models.
 */
struct RSCache_Dat2ConfigLocModelTable
{
    int opcode;
    int* shapes;
    int** models;
    int* lengths;
    int count;
};

/** The payload shape of an opcode kept in `RSCache_Dat2ConfigLoc.raw_ops`. */
enum RSCache_Dat2ConfigLocRawKind
{
    RSCACHE_LOC_RAW_NONE = 0,    /* payload-free */
    RSCACHE_LOC_RAW_U8,          /* 1 byte */
    RSCACHE_LOC_RAW_U16,         /* 2 bytes */
    RSCACHE_LOC_RAW_U8_U16,      /* 3 bytes */
    RSCACHE_LOC_RAW_2U16,        /* 4 bytes */
    RSCACHE_LOC_RAW_4S8,         /* 4 bytes */
    RSCACHE_LOC_RAW_USHORTSMART, /* 1 byte below 0x80, else 2 */
    RSCACHE_LOC_RAW_PALETTE,     /* u8 count, count bytes (RS2 42) */
    RSCACHE_LOC_RAW_KIND_COUNT
};

/** One opcode kept verbatim: its code, payload shape and payload bytes. */
struct RSCache_Dat2ConfigLocRawOp
{
    int code;
    int kind;
    int size;
    /** `size` bytes, NULL when `size` is 0. */
    uint8_t* bytes;
};

struct RSCache_Dat2ConfigLoc
{
    /** Which `RSCache_Dat2ConfigLocField`s the stream stated. The encoder writes
     *  exactly these; the values below still hold the client defaults (and the
     *  derivations of `RSCache_Dat2ConfigLocFinish`) for the rest. */
    struct RSCache_Presence present;

    // Added after loading.
    int _id;

    /**
     * A record states one or more model tables (opcode 1/5/6/7), and the
     * decoder keeps what each client reading mode draws: the FIRST in
     * `model_table`, the LAST of any later ones in `low_detail_model_table`
     * (`count` 0 when it states one). The client has one slot, read first-wins
     * normally and last-wins in low memory (OSRS 239 deob class393:438/454,
     * 242 deob class406:536/562), so a third table replaces the second exactly
     * as it replaces it in a low-memory client. RS2 634+ states the low-memory
     * table as opcode 5's second block (read in low memory instead of the
     * first). Which one is drawn is the caller's choice. Per entry a shape
     * picks the model list, so the map loc's shape selects e.g. a wall's
     * angle. The encoder writes both back, the regular table first.
     */
    struct RSCache_Dat2ConfigLocModelTable model_table;
    struct RSCache_Dat2ConfigLocModelTable low_detail_model_table;

    // Null terminated strings
    char* name;
    char* desc;

    int size_x;
    int size_z;

    // Block walk can be 0, 1, or 2.
    // 2 is the default.
    // For ground-decor locs, 2 is NOT blocked walk.
    // For other locs, != 0 is blocked walk.
    // The '2' special case basically changes the default for ground-decor locs.
    int blocks_walk;
    int blocks_projectiles;

    // Both x and z.
    // LostCity/2004Scape/Pazaz-Gang call this wallwidth.
    int wall_width;

    // If this is true, then we have to do mouse interaction checks
    // The player can right click on the loc etc.
    int is_interactive;

    int contoured_ground;
    int contour_ground_type;
    int contour_ground_param;

    // This is merge_normals in rs map viewer
    // If this is true, normals of locs that share a point in space
    // are merged into a single normal.
    int sharelight;

    int occlude;

    // Animation
    int seq_id;

    // Lighting
    int ambient;
    int contrast;

    // Menu operations - null terminated strings
    char* actions[10];
    /**
     * The spelling of an action the stream stated as "hidden" (any case), which
     * `actions` holds as NULL exactly as the client does. Kept only so the
     * encoder can write the record back as it was: cache.osrs239 spells it
     * "hidden" 520 times and "Hidden" 128 times. NULL for every other slot.
     */
    char* hidden_actions[10];

    int* recolors_from;
    int* recolors_to;
    int recolor_count;

    int* retextures_from;
    int* retextures_to;
    int retexture_count;

    // Map function id is the sprite that appears on the world map.
    int map_function_id;
    /**
     * Opcode 61: the record's category, the same id space `dat2_config_npc.c`
     * decodes at opcode 18 and `dat2_config_obj.c` at 94. 0 is "no category
     * stated" and is the decoder's default, exactly as it is for the other two.
     *
     * It was `g2_12(buffer); // Skip unsigned short` until 2026-08-02. That it is a
     * *category* rather than some other u16 was not taken on faith: the ids
     * group semantically (684 is 58 records every one of which is a bank booth,
     * 237 is 11 bank chests) and they share a space with the other two domains
     * (the max across npc/obj/loc in cache.osrs239 is 2504/2506/2474, and 9 ids
     * carry both npc and loc members). `tools/loc_category_probe` prints the
     * histogram that argument is made from.
     */
    int category;
    int mirrored;
    int shadowed;

    int resize_x;
    int resize_height;
    int resize_z;

    int map_scene_id;
    /**
     * Opcode 69: the sides this loc may NOT be approached from, as a 4-bit
     * DirectionFlag mask (1 N, 2 E, 4 S, 8 W) in the loc's *unrotated* frame.
     * Consumed by the client's pathfinder approach test (Client-TS
     * CollisionMap.testLoc), which rotates it by the placed angle first:
     *   angle != 0 -> ((fa << angle) & 0xf) + (fa >> (4 - angle))
     * Default 0 = approachable from every side.
     */
    int force_approach;
    int offset_x;
    int offset_y;
    int offset_z;

    int obstructs_ground;
    int break_routefinding;
    /*
     * The blockwalk / blockrange the record DECLARED, before
     * `break_routefinding` collapses `blocks_walk`/`blocks_projectiles` to 0.
     * The collapse is the CLIENT's rule (its route finder walks through such a
     * loc); the SERVER still blocks on what was declared -- the "serverside"
     * walls and the CoX abyss floors are exactly these. Set by
     * RSCache_Dat2ConfigLocFinish; equal to the collapsed pair otherwise.
     */
    int declared_blocks_walk;
    int declared_blocks_projectiles;

    // If true, items on the same tile as are raised from the
    // ground height. For example, to appear as if they're sitting
    // on a table.
    int support_items;

    int transform_varbit;
    int transform_varp;
    // These are the ids of other locs.
    // The transform varbit or transform varp are required to know which of these
    // locs to use in place of this loc.
    int* transforms;
    int transform_count;

    int ambient_sound_id;
    int ambient_sound_distance;
    int ambient_sound_retain;

    int ambient_sound_ticks_min;
    int ambient_sound_ticks_max;

    int* ambient_sound_ids;
    int ambient_sound_id_count;

    bool seq_random_start;

    int* random_seq_ids;
    int* random_seq_delays;
    int random_seq_id_count;

    int* campaign_ids;
    int campaign_id_count;

    /* --- OSRS >= 220 sound / raise fields (opcodes 91, 93, 95, 96) --- */
    int sound_distance_fade_curve; /* opcode 91 */
    int sound_fade_in_curve;       /* opcode 93 */
    int sound_fade_in_duration;    /* opcode 93; default 300 */
    int sound_fade_out_curve;      /* opcode 93 */
    int sound_fade_out_duration;   /* opcode 93; default 300 */
    bool unknown1;                 /* opcode 94 on OSRS (payload-free) */
    bool defer_anim_change;        /* opcode 90 on OSRS (payload-free) */
    int sound_visibility;          /* opcode 95; default 2 */
    int raise;                     /* opcode 96 */

    /** Rev 237+: sub-ops / conditional ops. Plain ops still live in `actions`. */
    struct RSCache_EntityOps entity_ops;

    struct RSCache_Params params;

    /** Bytes consumed by the last decode (diagnostic: exact-consumption
     * scans compare this against the file size to detect misalignment). */
    int _consumed;
    /**
     * How many action opcodes (30..38) the decode saw, including any spelled
     * "hidden".
     *
     * Not derivable from `actions[]`: a "hidden" action is counted and then
     * stored as NULL, so counting non-NULL slots undercounts and would leave
     * those locs non-interactive. Loop state that the post-decode fixup needs,
     * so it lives in the record rather than in the decoder's stack frame.
     */
    int _actions_seen;

    /**
     * Bit i (i < 5): action slot i was last stated through 150 + i, the RS2
     * members-only op (`ops[i]`, dropped on a free world), rather than 30 + i.
     * The slot itself is `actions[i]` either way; this says which opcode
     * writes it back.
     */
    int members_actions;

    /**
     * The opcodes this record's layout reads but the record does not model
     * (see RSCache_Dat2ConfigLocField), verbatim, ordered by code (stable).
     * Written back by a layout that reads that code with the same payload
     * shape; any other layout refuses the record rather than drop them.
     */
    struct RSCache_Dat2ConfigLocRawOp* raw_ops;
    int raw_op_count;
};

#define RSCACHE_CONFIG_LOC_DECODE_DAT2 0
#define RSCACHE_CONFIG_LOC_DECODE_DAT 1
#define RSCACHE_CONFIG_LOC_DECODE_LARGE_MODEL_IDS 2
/** Kronos client: opcode 78/79 omit ambient_sound_retain G1 after distance. */
#define RSCACHE_CONFIG_LOC_DECODE_KRONOS 4
/** OSRS rev >= 220 payloads: opcode 93 is sound fades (not contour), 95/96
 * carry a byte, etc. (xrsps LocType.ts cacheInfo.revision >= 220 branches). */
#define RSCACHE_CONFIG_LOC_DECODE_OSRS_220 8
/**
 * RS2 branch (the 643 era): opcodes 1 and 5 carry a *nested* model list.
 *
 * RS2-era opcode meanings that are independent of the model-list layout.  Rev 530
 * already has those meanings, while retaining the earlier flat opcode 1/5 model lists.
 *
 * This is the difference that matters, not the handful of extra opcodes: reading an RS2
 * record with the OSRS shape desynchronises inside the very first opcode, and every
 * "unimplemented opcode" reported after that is a data byte being read as an opcode. Only
 * 651 of 2048 records in cache.rs643 survived, and those were the ones whose opcode 1
 * happened to be absent or degenerate.
 *
 * Per void's ObjectDecoder.kt (`skip`, called once for opcode 1 and twice for opcode 5).
 */
#define RSCACHE_CONFIG_LOC_DECODE_RS2 16
/** Rev 237+: opcodes 6/7 int model arrays (g4 instead of g2). */
#define RSCACHE_CONFIG_LOC_DECODE_REV237_INT_MODEL_IDS 32
/** Rev 237+: opcodes 100/101/102 EntityOps (102 is map_scene_id without this). */
#define RSCACHE_CONFIG_LOC_DECODE_REV237_ENTITY_OPS 64
/**
 * Rev 643/727 nested model lists.  Opcode 1 is `u8 count`, then per entry
 * `u8 shape, u8 model_count, model_count x model-id`; opcode 5 carries two such
 * blocks.  This must not be inferred merely from the RS2 era: rev 530 uses the
 * flat `count x (u16 model, u8 shape)` / `count x u16 model` forms.
 */
#define RSCACHE_CONFIG_LOC_DECODE_RS2_NESTED_MODELS 128
/** Rev 530 alone: opcode 95 selects contour type 5 and has no payload. */
#define RSCACHE_CONFIG_LOC_DECODE_RS2_530 256
/** Rev 242+: the multiloc is opcodes 97/98 with three-byte loc ids (0xffffff
 * is none); 242 writes every 77/92 record that way. */
#define RSCACHE_CONFIG_LOC_DECODE_REV242_MULTI24 512
/** Ours, not Jagex's (docs/PACK_REVCONFIG.md, "Wide ids on the client"):
 * loc_osrs_v4 with the 97/98 multiloc's loc ids four bytes (-1 none). A
 * pack revconfig's `[ids] wide = loc` selects it. */
#define RSCACHE_CONFIG_LOC_DECODE_WIDE_LOC_IDS 1024
/** Ours, not Jagex's (docs/PACK_REVCONFIG.md): opcode 249's param keys four
 * bytes (*_osrs_param_v1, *_osrs_wide_param_v1). `[ids] wide` with `param`,
 * and the server's bodies, select it. */
#define RSCACHE_CONFIG_LOC_DECODE_WIDE_PARAM_KEYS 2048

/**
 * The RSCACHE_CONFIG_LOC_DECODE_* word naming this profile's loc layout.
 *
 * Every word it returns names exactly one canonical form (src/forms/loc/
 * loc_forms.h lists them): the word of the revision table's loc slot. A
 * profile without a revision table is a contract violation (asserted).
 *
 * The word survives for one outside user, which takes it from here and never
 * spells one by hand: cachepack's cp_loc, which tests its bits as features of
 * the layout. Everything else takes the profile.
 */
int
RSCache_Dat2ConfigLocFlags(const struct RSCache* cache);

/**
 * Decode with the layout the cache profile's revision table names.
 *
 * Prefer this to any archive-revision-only form. A bare archive revision cannot
 * express two things the profile can: the container (a dat1 record has a different
 * string terminator and narrower ids) and a client quirk such as RSCACHE_QUIRK_KRONOS,
 * which no revision number implies because it is a build difference.
 *
 * Never NULL. A record that does not decode cleanly -- truncated, malformed, or
 * holding an opcode the layout does not have (logged on stderr, then the
 * decode stops: its payload width is unknowable) -- comes back with
 * `_consumed` short of `buffer_size`, or at it for a record cut off mid-opcode
 * (a truncated params block is rejected, not read as empty). Callers check
 * `_consumed`.
 */
struct RSCache_Dat2ConfigLoc*
RSCache_Dat2ConfigLocNewDecodeProfile(
    const struct RSCache* cache,
    char* buffer,
    int buffer_size);

/**
 * Decode into `loc` (reset to the defaults first; whatever it held is
 * dropped, not freed) with the layout the cache profile's revision table
 * names. As RSCache_Dat2ConfigLocNewDecodeProfile otherwise.
 */
void
RSCache_Dat2ConfigLocDecodeInplace(
    const struct RSCache* cache,
    struct RSCache_Dat2ConfigLoc* loc,
    char* buffer,
    int buffer_size);

/**
 * Encode a loc record for this cache. Returns bytes written, or 0 when the
 * layout cannot carry the record.
 *
 * The era flags change the *encoding*, not just the decoding: the string
 * terminator follows the container, model ids widen with
 * LARGE_MODEL_IDS, contour opcodes 93 and 95 are unavailable once the >= 220
 * payloads apply (they mean sound fades there), and the Kronos quirk drops the
 * ambient-sound retain byte. Encoding with the wrong profile produces a record the
 * target client misreads.
 *
 * It writes exactly the fields `loc->present` states (see
 * RSCache_Dat2ConfigLocField), never inferring one from its value: a field
 * stated with the default's value is written, an unstated one is not. A
 * caller building a record by hand states its fields with RSCache_PresenceSet.
 *
 * Decode -> encode -> decode through one layout gives back the same record
 * (`_consumed` aside, and `_actions_seen` up to whether it is zero): the RS2
 * nested model tables (opcode 5's second block in `low_detail_model_table`),
 * RS2's members-only actions 150..154, and every opcode the record does not
 * model (`raw_ops`) are written back in the layout's own form. What it cannot
 * reproduce byte for byte is only the order and repetition of the source: the
 * opcodes go out in the layout's order, and a field stated twice once.
 *
 * Refused (0, nothing to rely on in `out`), never written truncated: a value
 * wider than the layout's field (an id past u16 in a layout without int or
 * big-smart ids, a multiloc id past what 77/92 or 97/98 carry, a contrast that
 * is not a multiple of the layout's scale, a count past 255, a `\n` in a dat1
 * string, ...), a stated field the layout has no opcode for (the OldSchool
 * 220 sound fields in an older layout, an RS2 contour mode in OldSchool, a
 * flat model list in an RS2 nested layout, ...), a low-detail table with no
 * regular one to precede it, and a `raw_ops` entry the layout does not read
 * with that payload shape. Two conversions remain deliberate: an RS2 shape
 * group of several models is written to an OldSchool layout as one entry per
 * model (a single shape-10 group as a flat opcode 5/7 list), and an action
 * "hidden" held as NULL with no `hidden_actions` spelling (a record built by
 * hand) is written as "Hidden".
 *
 * Capacity: `out_capacity` must be at least RSCache_Dat2ConfigLocEncodeBound
 * (the buffer asserts on overflow).
 */
uint32_t
RSCache_Dat2ConfigLocEncode(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigLoc* loc,
    uint8_t* out,
    uint32_t out_capacity);

/** An upper bound on what `RSCache_Dat2ConfigLocEncode` will write, for any
 *  layout. */
uint32_t
RSCache_Dat2ConfigLocEncodeBound(const struct RSCache_Dat2ConfigLoc* loc);

void
RSCache_Dat2ConfigLocFree(struct RSCache_Dat2ConfigLoc* loc);
void
RSCache_Dat2ConfigLocFreeInplace(struct RSCache_Dat2ConfigLoc* loc);

/** Set the type's non-zero defaults on a record. Must run before any DecodeOp. */
void
RSCache_Dat2ConfigLocInit(struct RSCache_Dat2ConfigLoc* loc);

/**
 * Fix up the record once its stream is exhausted (the fix-ups are the same in
 * every layout).
 *
 * `blocks_walk`/`blocks_projectiles` collapse when `break_routefinding` is set,
 * and `is_interactive` is derived from the models, shapes and action count. None
 * of it is knowable opcode by opcode.
 */
void
RSCache_Dat2ConfigLocFinish(struct RSCache_Dat2ConfigLoc* loc);

/**
 * Handle one opcode, advancing `buffer`, through the form `cache`'s revision
 * table names (a profile without one asserts). True when consumed, false
 * when unknown (logged) or rejected.
 *
 * The extension point a server-side loc record delegates through. See
 * `opcode_codec.h`.
 */
bool
RSCache_Dat2ConfigLocDecodeOp(
    struct RSCache_Dat2ConfigLoc* loc,
    int opcode,
    struct RSCache_Buffer* buffer,
    const struct RSCache* cache);

#endif

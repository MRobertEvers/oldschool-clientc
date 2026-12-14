#ifndef SRC_TORIRSMAPED_TORIRS_MAPED_IMPORT_H
#define SRC_TORIRSMAPED_TORIRS_MAPED_IMPORT_H

/**
 * Import a chunk (design doc "Importing a chunk from another revconfig"; the
 * owner: "a tool to import a 'map chunk' from another revconfig, where you
 * choose the features you want from that revconfig; e.g. spawns, locs").
 *
 * A rectangle of tiles on chosen levels is copied from a SOURCE world into
 * the world this server serves (the TARGET), feature by feature: terrain
 * heights, floors (underlay, overlay, shape, rotation), tile settings, locs,
 * npc spawns and obj spawns. Two requests:
 *
 *   PLAN   read everything, change nothing: per feature what would be added,
 *          replaced and removed, and every problem with the choices it takes;
 *   APPLY  the same computation, then its commands applied as ONE undo step
 *          through the path the editor's own tools use (server_command:
 *          Editor_CmdApply, the undo stack, FACT_CMD to every mirror). Nothing
 *          is written until Save; Undo takes the whole import back.
 *
 * DECISIONS (docs/MAPED_IMPORT.md says them to the user):
 *
 *   Granularity. A rectangle is TILE-exact: every layer is stored per tile
 *   (.jm2 lines), per placement (.jl2 lines) or per row (.spawn), so cutting
 *   at any tile is a filter, not a re-encode. The editor's selection snaps to
 *   whole 8x8 zones by default (the design's "chunk"), and whole squares are
 *   the rectangle of a square. The OFFSET is whole zones (a multiple of 8 on
 *   each axis), as the design says: zone-keyed data the import lists but does
 *   not move ([zone,...] triggers, multiway rows) then still lines up.
 *   Rotation and mirroring are not supported: a loc's rotation, its origin
 *   for sizes over 1, a wall's side and an overlay's shape would all need
 *   remapping per shape.
 *
 *   Locs belong to the tile of their origin. A loc whose origin is inside is
 *   imported even when it reaches past the edge (counted as STRADDLE); one
 *   whose origin is outside is not.
 *
 *   Merge rules, per feature. Terrain features (heights, floors, settings)
 *   are always REPLACE on the tiles in the rectangle: a tile holds one value.
 *   Locs, npcs and objs take REPLACE (the target's things of that feature in
 *   the destination rectangle go first) or ADD (both kept; an exact duplicate
 *   is dropped, and a loc whose (level, tile, shape) the target already fills
 *   with another is dropped as a CONFLICT). REPLACE removes a spawn of the
 *   world's own edited file with a SPAWN delete, and hides one from any other
 *   file (the generated dump, a feature's .spawn) with a suppression row, the
 *   one way a world can take away a spawn it does not own.
 *
 *   Records. Locs are placed by id and spawns by name, and ids and records are
 *   per world. For every record the chunk uses, the source's name and content
 *   (a hash of every [name] block of that type under the world's [sources]
 *   configs roots) is compared with the target's:
 *     same name, same content    nothing to decide (a loc id is remapped when
 *                                the two worlds number it differently);
 *     MISSING in the target      COPY (the record's blocks become the target
 *                                world's own file configs/<world>/<name>.<type>
 *                                with a pinned id in configs/<world>/<type>.names,
 *                                placements remapped to it) or SKIP (its
 *                                placements are left out);
 *     DIFFERS in the target      KEEP (use the target's record of that name) or
 *                                SKIP. COPY is refused there: a world replacing
 *                                a record its revision also states needs the
 *                                pack's except() line, which only the build
 *                                writes today.
 *   A copied record's models, animations and sprites are named by id and are
 *   not followed: the PLAN says so for every COPY.
 *
 *   Floors (underlays, overlays) a tile uses that the target lacks are a
 *   FLOOR_MISSING problem: SKIP keeps the target's floor on those tiles.
 *
 *   The import is a copy. Later edits in the source do not reach the target
 *   (design "Edits do not propagate"); the target's first save of a square
 *   makes it the world's own (maps/<world>/, torirs_maped.c
 *   square_move_to_world).
 *
 *   Refused: a FROZEN target (a labelled revision, ^osrs[0-9]+$: its client
 *   half is its cache), an offset that is not whole zones, a rectangle larger
 *   than TORIRSMAPED_IMPORT_SIDE_MAX tiles a side, a source that cannot be
 *   read. A frozen SOURCE is fine: it is only read.
 *
 * How the source is read: from its files on disk, never from a running
 * session or a build. Its pack revconfig (pack/<src>/pack_revconfig_<src>.ini)
 * names the configs and spawns roots; pack/<src>/5_maps.pack's line for each
 * square names the file it builds (`file("osrs243/m50_50")`, a square the
 * world took from its base revision; `file("torirs/m50_50")`, its own); the
 * record ids come from pack/<src>/2_configs.client.pack's line for the type
 * (the member index and the name tables it names).
 *
 * WIRE (TORIRSMAPED_CAP_IMPORT). One request, one answer:
 *
 *   REQ_IMPORT   u32 op (TORIRSMAPED_IMPORT_OP_*), string source world,
 *                i32 x0, i32 z0, i32 x1, i32 z1 (absolute tiles, [x0, x1) x
 *                [z0, z1)), u32 levels (bit per level), i32 dx, i32 dz,
 *                u32 features (TORIRSMAPED_IMPORT_F_*), u32 add (features
 *                whose merge rule is ADD), u32 record_default (the choice for
 *                every record problem not named below),
 *                u32 n, n * (string type, string name, u32 choice),
 *                u32 floor_choice, u32 plan_hash (APPLY: the hash of the plan
 *                the user saw; 0 = do not check)
 *   FACT_IMPORT  u32 status (EditorHost_Status), u32 op, string sentence,
 *                u32 plan_hash, u32 commands,
 *                u32 n, n * (u32 feature, u32 added, u32 replaced,
 *                            u32 removed, u32 dropped),
 *                u32 n, n * (u32 kind, u32 allowed (bit per choice),
 *                            u32 choice, u32 count, string type,
 *                            string name, string text),
 *                u32 n, n * (i32 map_x, i32 map_z)  destination squares,
 *                u32 n, n * (string world, u32 frozen)  OP_WORLDS's list
 *
 * An APPLY whose recomputed plan hashes differently from `plan_hash` is
 * answered REFUSED with "the plan changed": something was edited between the
 * dry run and the confirm, and the user should see the new plan first.
 */

#include "editor/editor_cmd.h"
#include "editor/editor_spawn.h"
#include "editor/editor_types.h"
#include "torirs_maped_buf.h"

#include <stddef.h>
#include <stdint.h>

enum
{
    TORIRSMAPED_REQ_IMPORT = 30,
    TORIRSMAPED_FACT_IMPORT = 150,
    /** FACT_HELLO capability: REQ_IMPORT is answered. (1 << 14 is
     *  TORIRSMAPED_CAP_LINKS and 1 << 15 package y2's, so 1 << 16.) */
    TORIRSMAPED_CAP_IMPORT = 1 << 16,
};

enum ToriRSMapEdImportOp
{
    TORIRSMAPED_IMPORT_OP_PLAN = 0,
    TORIRSMAPED_IMPORT_OP_APPLY = 1,
    /** The worlds a source may be: every pack/<name>/ with its pack
     *  revconfig, in the answer's `worlds` (the panel's dropdown: the client
     *  may have no content tree of its own, the web's has none). */
    TORIRSMAPED_IMPORT_OP_WORLDS = 2,
};

enum ToriRSMapEdImportFeature
{
    TORIRSMAPED_IMPORT_F_HEIGHTS = 1 << 0,
    TORIRSMAPED_IMPORT_F_FLOORS = 1 << 1,
    TORIRSMAPED_IMPORT_F_SETTINGS = 1 << 2,
    TORIRSMAPED_IMPORT_F_LOCS = 1 << 3,
    TORIRSMAPED_IMPORT_F_NPCS = 1 << 4,
    TORIRSMAPED_IMPORT_F_OBJS = 1 << 5,
    TORIRSMAPED_IMPORT_F_ALL = (1 << 6) - 1,
    /** The features a merge rule applies to; the terrain ones always
     *  replace the tiles. */
    TORIRSMAPED_IMPORT_F_MERGEABLE = (1 << 3) | (1 << 4) | (1 << 5),
};

#define TORIRSMAPED_IMPORT_FEATURE_COUNT 6

enum ToriRSMapEdImportChoice
{
    TORIRSMAPED_IMPORT_COPY = 0,
    TORIRSMAPED_IMPORT_KEEP = 1,
    TORIRSMAPED_IMPORT_SKIP = 2,
};

enum ToriRSMapEdImportProblemKind
{
    /** The target has no record of that name (choices COPY, SKIP). */
    TORIRSMAPED_IMPORT_P_RECORD_MISSING = 1,
    /** Both have it, with different content (KEEP, SKIP). */
    TORIRSMAPED_IMPORT_P_RECORD_DIFFERS,
    /** A floor id the tiles use that the target lacks (SKIP). */
    TORIRSMAPED_IMPORT_P_FLOOR_MISSING,
    /** Things already in the destination: what the merge rule does to them. */
    TORIRSMAPED_IMPORT_P_OVERLAP,
    /** Locs whose footprint crosses the rectangle's edge. */
    TORIRSMAPED_IMPORT_P_STRADDLE,
    /** The source world cannot be read (no pack revconfig, no 5_maps.pack). */
    TORIRSMAPED_IMPORT_P_SOURCE,
    /** The target is a labelled revision. */
    TORIRSMAPED_IMPORT_P_FROZEN,
    /** A request the import refuses as asked (offset, size, levels). */
    TORIRSMAPED_IMPORT_P_REQUEST,
    /** Said, not decided: what the import does not carry (undecoded square
     *  layers, multiway zones, triggers, a copied record's models). */
    TORIRSMAPED_IMPORT_P_NOTE,
};

enum
{
    /** Tiles a side: 4 squares, the most a window's scene holds
     *  (EDITOR_DOC_WORLD_SIDE_MAX). */
    TORIRSMAPED_IMPORT_SIDE_MAX = 256,
    TORIRSMAPED_IMPORT_SQUARES_MAX = 25,
    TORIRSMAPED_IMPORT_CHOICES_MAX = 64,
    TORIRSMAPED_IMPORT_PROBLEMS_MAX = 96,
    TORIRSMAPED_IMPORT_WORLD_MAX = 48,
    TORIRSMAPED_IMPORT_TEXT_MAX = 200,
    TORIRSMAPED_IMPORT_SENTENCE_MAX = 400,
    TORIRSMAPED_IMPORT_WORLDS_MAX = 32,
    /** Server sections of one record a COPY carries at most. */
    TORIRSMAPED_IMPORT_SERVER_LAYERS = 6,
};

struct ToriRSMapEdImportRecordChoice
{
    char type[16];
    char name[EDITOR_CMD_NAME_MAX];
    uint32_t choice;
};

struct ToriRSMapEdImportRequest
{
    uint32_t op;
    char source[TORIRSMAPED_IMPORT_WORLD_MAX];
    int x0;
    int z0;
    int x1;
    int z1;
    uint32_t levels;
    int dx;
    int dz;
    uint32_t features;
    uint32_t add;
    uint32_t record_default;
    int choice_count;
    struct ToriRSMapEdImportRecordChoice choices[TORIRSMAPED_IMPORT_CHOICES_MAX];
    uint32_t floor_choice;
    uint32_t plan_hash;
};

struct ToriRSMapEdImportCount
{
    uint32_t feature;
    uint32_t added;
    uint32_t replaced;
    uint32_t removed;
    uint32_t dropped;
};

struct ToriRSMapEdImportProblem
{
    uint32_t kind;
    uint32_t allowed;
    uint32_t choice;
    uint32_t count;
    char type[16];
    char name[EDITOR_CMD_NAME_MAX];
    char text[TORIRSMAPED_IMPORT_TEXT_MAX];
};

struct ToriRSMapEdImportAnswer
{
    uint32_t status;
    uint32_t op;
    char sentence[TORIRSMAPED_IMPORT_SENTENCE_MAX];
    uint32_t plan_hash;
    uint32_t commands;
    int count_count;
    struct ToriRSMapEdImportCount counts[TORIRSMAPED_IMPORT_FEATURE_COUNT];
    int problem_count;
    struct ToriRSMapEdImportProblem problems[TORIRSMAPED_IMPORT_PROBLEMS_MAX];
    int square_count;
    int squares[TORIRSMAPED_IMPORT_SQUARES_MAX][2];
    /** OP_WORLDS: the worlds under pack/, and which are labelled revisions. */
    int world_count;
    char worlds[TORIRSMAPED_IMPORT_WORLDS_MAX][TORIRSMAPED_IMPORT_WORLD_MAX];
    uint8_t world_frozen[TORIRSMAPED_IMPORT_WORLDS_MAX];
};

/* ---- the codec (torirs_maped_import_codec.c; the client links it) ---------- */

/** "heights", "floors", "settings", "locs", "npcs", "objs" (bit index). */
const char*
ToriRSMapEdImport_FeatureName(uint32_t feature_bit);

/** The feature bit of a name above, 0 when none. */
uint32_t
ToriRSMapEdImport_FeatureParse(const char* name);

/** "copy", "keep", "skip". */
const char*
ToriRSMapEdImport_ChoiceName(uint32_t choice);

/** The choice of a name above, -1 when none. */
int
ToriRSMapEdImport_ChoiceParse(const char* name);

/** "record missing", "record differs", ... for a line of text. */
const char*
ToriRSMapEdImport_ProblemName(uint32_t kind);

void
ToriRSMapEdImport_RequestEncode(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdImportRequest* request);

/** 1 when `body` is a whole request (the server's reader). */
int
ToriRSMapEdImport_RequestDecode(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdImportRequest* out);

void
ToriRSMapEdImport_AnswerEncode(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdImportAnswer* answer);

/** 1 when `body` is a whole answer. A NULL body (the link failed) fills an
 *  IO_ERROR answer and returns 0. */
int
ToriRSMapEdImport_AnswerDecode(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdImportAnswer* out);

/** The plan as text, one line per count and per problem, for the agent API
 *  and a log. Returns the length written (snprintf's contract). */
int
ToriRSMapEdImport_AnswerText(
    const struct ToriRSMapEdImportAnswer* answer,
    char* out,
    size_t out_size);

/* ---- the pure planner (torirs_maped_import.c) ------------------------------ */

/** A world as the import reads it: its own lists, from its files. */
struct ToriRSMapEdImportNames
{
    /** Parallel arrays, sorted by id; `by_name` indexes them by name. */
    int64_t* ids;
    char** names;
    int* by_name;
    int count;
    int capacity;
};

enum ToriRSMapEdImportType
{
    TORIRSMAPED_IMPORT_T_LOC = 0,
    TORIRSMAPED_IMPORT_T_NPC,
    TORIRSMAPED_IMPORT_T_OBJ,
    TORIRSMAPED_IMPORT_T_UNDERLAY,
    TORIRSMAPED_IMPORT_T_OVERLAY,
};

#define TORIRSMAPED_IMPORT_TYPE_COUNT 5

struct ToriRSMapEdImportWorld
{
    char name[TORIRSMAPED_IMPORT_WORLD_MAX];
    /** 1 when its pack revconfig and 5_maps.pack were read; else `why`. */
    int readable;
    char why[TORIRSMAPED_IMPORT_TEXT_MAX];
    /** A labelled revision (^osrs[0-9]+$). */
    int frozen;
    char configs_roots[8][160];
    int configs_root_count;
    /** The .spawn files its pack/<name>/spawn.packsources names (every file the
     *  world spawns from), content-relative, in the list's order. */
    char** spawn_files;
    int spawn_file_count;
    /** (map_x << 8 | map_z) -> "maps/<folder>/m<x>_<z>", sorted by key. */
    int* square_keys;
    char** square_paths;
    int square_count;
    struct ToriRSMapEdImportNames names[TORIRSMAPED_IMPORT_TYPE_COUNT];
};

/** "loc", "npc", "obj", "underlay", "overlay". */
const char*
ToriRSMapEdImport_TypeName(enum ToriRSMapEdImportType type);

/** Read world `name` of the tree at `content_dir`. Always initialises `out`
 *  (free it with ToriRSMapEdImport_WorldFree); `readable` says whether it
 *  could. */
void
ToriRSMapEdImport_WorldLoad(
    struct ToriRSMapEdImportWorld* out,
    const char* content_dir,
    const char* name);

void
ToriRSMapEdImport_WorldFree(struct ToriRSMapEdImportWorld* world);

/** The content-relative stem ("maps/osrs243/m50_50") of square (x, z) as
 *  the world builds it, NULL when it has none. */
const char*
ToriRSMapEdImport_WorldSquare(
    const struct ToriRSMapEdImportWorld* world,
    int map_x,
    int map_z);

/** The name of id `id` of `type` in the world, NULL when none. */
const char*
ToriRSMapEdImport_WorldName(
    const struct ToriRSMapEdImportWorld* world,
    enum ToriRSMapEdImportType type,
    int64_t id);

/** The id of `name`, -1 when none. */
int64_t
ToriRSMapEdImport_WorldId(
    const struct ToriRSMapEdImportWorld* world,
    enum ToriRSMapEdImportType type,
    const char* name);

/** One record the chunk uses, resolved in both worlds. */
struct ToriRSMapEdImportRecord
{
    enum ToriRSMapEdImportType type;
    char name[EDITOR_CMD_NAME_MAX];
    int64_t source_id;
    /** -1 when the target has no record of this name. */
    int64_t target_id;
    /** FNV-1a of every [name] block of the type under the world's configs
     *  roots (CR dropped, blank lines dropped); 0 when none was found. */
    uint32_t source_hash;
    uint32_t target_hash;
    /** The source's blocks, joined (owned; NULL when none): what COPY writes. */
    char* source_text;
    /** The source's SERVER sections, one per file under server/scripts that
     *  states a block for it (`server_paths` relative to server/scripts,
     *  `server_texts` owned): what a COPY writes as the target's own overlay. */
    int server_count;
    char server_paths[TORIRSMAPED_IMPORT_SERVER_LAYERS][200];
    char* server_texts[TORIRSMAPED_IMPORT_SERVER_LAYERS];
    /** width= / length= of the source record (1 when unstated). */
    int width;
    int length;
    /** Placements and rows that use it. */
    int uses;
    /** What the plan does: COPY gets `copied_id`. */
    uint32_t choice;
    int64_t copied_id;
};

/** Free a record's owned texts (source_text, server_texts). */
void
ToriRSMapEdImport_RecordFree(struct ToriRSMapEdImportRecord* record);

/** Hash and collect the [name] blocks of `type` for every record in
 *  `records` (count of them) under `world`'s configs roots: the source half
 *  (`source` 1: source_hash, source_text, width, length) or the target half. */
void
ToriRSMapEdImport_RecordsRead(
    const char* content_dir,
    const struct ToriRSMapEdImportWorld* world,
    int source,
    struct ToriRSMapEdImportRecord* records,
    int count);

/** One spawn row of a world, with where it came from. */
struct ToriRSMapEdImportSpawn
{
    struct Editor_SpawnRow row;
    /** 1 when it is a row of the target world's own edited file for its
     *  square (a SPAWN delete takes it away); 0 for any other file (a
     *  suppression row hides it). */
    int edited;
};

struct ToriRSMapEdImportSpawns
{
    struct ToriRSMapEdImportSpawn* rows;
    int count;
    int capacity;
};

void
ToriRSMapEdImport_SpawnsFree(struct ToriRSMapEdImportSpawns* spawns);

/** Every spawn row (not suppression rows) the files the world's
 *  spawn.packsources names place inside [x0, x1) x [z0, z1) on the levels of `levels`, suppressions of the
 *  world's edited files applied. `skip_dir` (may be NULL): a folder under
 *  the content root that is not read (the target's own edited folder, whose
 *  rows come from the open documents instead). */
void
ToriRSMapEdImport_SpawnsRead(
    const char* content_dir,
    const struct ToriRSMapEdImportWorld* world,
    int x0,
    int z0,
    int x1,
    int z1,
    uint32_t levels,
    const char* skip_dir,
    struct ToriRSMapEdImportSpawns* out);

/** A square of either side, as the planner reads it: NULL when the world has
 *  no such square (a target square that does not exist yet is made). */
typedef const struct Editor_Square* (*ToriRSMapEdImportSquareFn)(
    void* ctx,
    int map_x,
    int map_z);

struct ToriRSMapEdImportInput
{
    const struct ToriRSMapEdImportRequest* request;
    ToriRSMapEdImportSquareFn source_square;
    void* source_ctx;
    ToriRSMapEdImportSquareFn target_square;
    void* target_ctx;
    const struct ToriRSMapEdImportSpawns* source_spawns;
    const struct ToriRSMapEdImportSpawns* target_spawns;
    /** Every record of the used set (Collect's), resolved (RecordsRead). */
    struct ToriRSMapEdImportRecord* records;
    int record_count;
    /** The floors' ids (record id, not the tile's id + 1) the target lacks. */
    const int* missing_underlays;
    int missing_underlay_count;
    const int* missing_overlays;
    int missing_overlay_count;
    int target_frozen;
    const char* target_name;
};

/** The ids and names the chunk uses: loc ids (as the source numbers them),
 *  npc and obj names, underlay and overlay record ids. Appends a record per
 *  distinct loc, npc and obj with `uses` counted (source_id set; the caller
 *  resolves the rest); `out_*_ids` get the floor ids (record ids). */
int
ToriRSMapEdImport_Collect(
    const struct ToriRSMapEdImportInput* input,
    struct ToriRSMapEdImportRecord* out_records,
    int max_records,
    int* out_underlays,
    int* out_underlay_count,
    int* out_overlays,
    int* out_overlay_count,
    int floors_max);

/** The commands of an import, grown on demand. */
struct ToriRSMapEdImportCmds
{
    struct Editor_Cmd* commands;
    int count;
    int capacity;
};

void
ToriRSMapEdImport_CmdsFree(struct ToriRSMapEdImportCmds* cmds);

void
ToriRSMapEdImport_CmdsPush(
    struct ToriRSMapEdImportCmds* cmds,
    const struct Editor_Cmd* command);

/**
 * The plan: counts, problems and the destination squares into `answer`, the
 * map and spawn commands into `cmds` (NULL for a plan only). Record copies
 * are the caller's (they need the target's name tables): a record whose
 * choice is COPY must have `copied_id` set before the call, and its
 * placements are remapped to it. Pure: reads only what the input hands it.
 * Returns 1 when the import can apply, 0 when it is refused (`answer`'s
 * status and sentence say why).
 */
int
ToriRSMapEdImport_Plan(
    const struct ToriRSMapEdImportInput* input,
    struct ToriRSMapEdImportAnswer* answer,
    struct ToriRSMapEdImportCmds* cmds);

/** The choice the request makes for a record (its own row, else the default,
 *  then narrowed to what the problem allows). */
uint32_t
ToriRSMapEdImport_ChoiceFor(
    const struct ToriRSMapEdImportRequest* request,
    const char* type,
    const char* name,
    uint32_t allowed);

/** The choices a record's problem allows (bit per choice): KEEP alone when
 *  the two worlds agree, KEEP or SKIP when they differ, COPY or SKIP when the
 *  target lacks it (SKIP alone when the source states no block to copy). */
uint32_t
ToriRSMapEdImport_RecordAllowed(const struct ToriRSMapEdImportRecord* record);

/** Set every record's `choice` from the request (ChoiceFor its allowed). */
void
ToriRSMapEdImport_RecordsDecide(
    const struct ToriRSMapEdImportRequest* request,
    struct ToriRSMapEdImportRecord* records,
    int count);

/** Square of an absolute tile coordinate (floor division). */
static inline int
ToriRSMapEdImport_SquareOf(int tile)
{
    return tile >= 0 ? tile / 64 : -((-tile + 63) / 64);
}

#endif

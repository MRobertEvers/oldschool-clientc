#ifndef TORIRSPACK_POLICY_H
#define TORIRSPACK_POLICY_H

/*
 * The game server's packer: what the pack revconfig means to this server.
 *
 * rscache reads the pack revconfig and assigns ids by a caller's policy
 * (rscache_packrevconfig.h); it knows nothing of clients or servers. This
 * module is that caller's knowledge (docs/PACK_REVCONFIG.md, "Who knows
 * what"):
 *
 *   - Which outputs a client sees: the output named "client".
 *   - The id classes. A config type's records: "client" (a client-side
 *     output lists the name) takes the next ids after the highest pinned id,
 *     up to the client's field for that type; "server" takes ids from
 *     0x01000000. An index's groups: both after the highest pinned id
 *     (a dat2 index is an array), client-listed first.
 *   - The client's field widths on osrs243 (16 bits for npc, loc, obj, seq,
 *     spotanim and inv; the rest are held below the server range), and
 *     `[ids] wide`, which lifts a type's limit to just below the server range.
 *   - The carried lines this server reads: `[ids] wide`, `[sources]`,
 *     `[pack] renames`.
 *   - The range check rscache does not make: a pinned id a client-side output
 *     lists must fit that type's client field.
 */

#include "rscache_packrevconfig.h"

#include <stdint.h>

/** The first id no client field holds; server-only ids start here. */
#define TORIRSPACK_SERVER_BASE 0x01000000u
/** The highest record id the server issues (format-7 file ids are 31 bits). */
#define TORIRSPACK_ID_MAX 0x7FFFFFFFu

enum
{
    TORIRSPACK_CLASS_CLIENT = 0,
    TORIRSPACK_CLASS_SERVER = 1,
    TORIRSPACK_CLASS_COUNT = 2
};

/** Every problem found, in order; each names a file and line. */
struct TorirsPack_Errors
{
    int count;
    int capacity;
    struct RSCache_PackRevError* list;
};

void
TorirsPack_ErrorsFree(struct TorirsPack_Errors* errors);

/** Appends one error (printf-style message). Always returns 0. */
int
TorirsPack_ErrorAdd(
    struct TorirsPack_Errors* errors,
    const char* file,
    int line,
    const char* fmt,
    ...);

/*
 * `[ids] wide = <type>... | all`. Every `wide` line counts; a type named that
 * the layout does not have is an error (at the line naming it).
 */
#define TORIRSPACK_WIDE_MAX 64

struct TorirsPack_Wide
{
    int all;
    int count;
    char types[TORIRSPACK_WIDE_MAX][64];
};

/** The set as RSCACHE_WIDE_* bits. */
uint32_t
TorirsPack_WideMask(const struct TorirsPack_Wide* wide);

/* `[sources]`, paths resolved against the revconfig that stated them. */
#define TORIRSPACK_ROOTS_MAX 16
#define TORIRSPACK_LANES_MAX 8

struct TorirsPack_Sources
{
    char content[1024];
    char base[1024];
    char rev[64];
    int root_count;
    char roots[TORIRSPACK_ROOTS_MAX][512];
    int lane_count;
    char lanes[TORIRSPACK_LANES_MAX][128];
    /** `scripts = <dir>`: sscompile's output directory, whose blobs
     *  (`blobs/<id>`, `scripts.info`, `script.dbg`) the server output's scripts
     *  index is packed from, and whose `scripts.pack` is that index's pack
     *  file. Empty when the layout packs no scripts. */
    char scripts[1024];
    /** `spawns = <dir>`, relative to `content` (`server/scripts`): the
     *  directory whose `.spawn` files, with each lane's
     *  `ported/<lane>/configs`, the server output's mapspawns index is built
     *  from (torirspack_mapspawns.h). Empty when the layout packs no spawns. */
    char spawns[512];
    /** `client = pure | tree` (default tree): `pure` holds the client output
     *  to the base revision's cache (cachepack's CP_Ctx.client_pure; the
     *  server output is the same either way). */
    int client_pure;
    /** `registers = <dir>`: the tree whose `fields/<type>.ini` are the
     *  server-field registers, when `content` holds none (an asset tree
     *  unpacked from a cache; cachepack's CP_Ctx.fields_root). Empty: the
     *  content tree's own. */
    char registers[1024];
    /** `server_keys = optional | stated` (cachepack reads it): `optional`
     *  when the content's records state no server key. */
    char server_keys[16];
    /** `keys = <file>`: the XTEA keys the cache's map locs are encrypted
     *  with (xteas.json), for a revision whose locs are keyed. The client
     *  output is packed with them and carries a copy as `xteas.json`, where
     *  the server's REBUILD and the client read them. Empty: none. */
    char keys[1024];
    /** `ids = <file>`: the world's answer to the engine's built-in id
     *  register, `<engine name> = <world name>` per line, written into the
     *  server output's `engine_ids` group (torirspack_format.h). Empty: the
     *  world names its records the way the engine does. */
    char ids[1024];
    /** `names = tree | revision` (default tree; cachepack's cp_tree_dir):
     *  `revision` when the revision shares the tree's asset folders and keeps
     *  its own pack files, member indexes, records and meta.ini in
     *  `pack/<rev>/` and `configs/<rev>/`. */
    int names_revision;
};

/* `[pack] renames = <file>`, else `<content>/port/renames.compack` when
 * there is one: lines of `<type> <old>=<new>`. */
struct TorirsPack_Rename
{
    char type[64];
    char old_name[256];
    char new_name[256];
};

struct TorirsPack_Renames
{
    char path[1100];
    int count;
    struct TorirsPack_Rename* list;
};

struct TorirsPack_Carried
{
    struct TorirsPack_Wide wide;
    struct TorirsPack_Sources sources;
    struct TorirsPack_Renames renames;
};

void
TorirsPack_CarriedFree(struct TorirsPack_Carried* carried);

/**
 * Read the carried lines of a loaded layout. Every malformed line is one
 * error in `errors`; returns 1 when none was added.
 */
int
TorirsPack_CarriedRead(
    const struct RSCache_PackRevConfig* config,
    struct TorirsPack_Carried* out,
    struct TorirsPack_Errors* errors);

/** Is output `name` one a client reads? */
int
TorirsPack_OutputIsClient(const char* name);

/** The bits of `config`'s client-side outputs. */
uint32_t
TorirsPack_ClientOutputs(const struct RSCache_PackRevConfig* config);

/** The highest id a client field of `type` holds, given the wide set. */
uint32_t
TorirsPack_ClientLimit(
    const struct TorirsPack_Wide* wide,
    const char* type);

/**
 * The id policy. `TorirsPack_PolicyInit` fills `out` to point at `self`; the
 * wide set is read from the layout on the first callback (the carried lines
 * are parsed before ids are assigned). A `[ids] wide` line it could not read
 * is kept in `wide_errors`, for the caller to report after the load.
 */
struct TorirsPack_Policy
{
    int wide_read;
    struct TorirsPack_Wide wide;
    struct TorirsPack_Errors wide_errors;
};

void
TorirsPack_PolicyInit(
    struct TorirsPack_Policy* self,
    struct RSCache_PackRevPolicy* out);

void
TorirsPack_PolicyFree(struct TorirsPack_Policy* self);

/** Parse every `[ids] wide` line of `config` into `out`. */
int
TorirsPack_WideRead(
    const struct RSCache_PackRevConfig* config,
    struct TorirsPack_Wide* out,
    struct TorirsPack_Errors* errors);

/**
 * Every pinned record a client-side output lists whose id is past its type's
 * client limit: one error each, at the name table's line. Returns 1 if none.
 */
int
TorirsPack_CheckPinned(
    const struct RSCache_PackRevConfig* config,
    const struct TorirsPack_Wide* wide,
    struct TorirsPack_Errors* errors);

/** Per type: records by class, pinned and assigned. */
struct TorirsPack_TypeCounts
{
    const char* type;
    uint32_t client_limit;
    int pinned[TORIRSPACK_CLASS_COUNT];
    int assigned[TORIRSPACK_CLASS_COUNT];
    uint32_t highest[TORIRSPACK_CLASS_COUNT];
};

/** `out` holds config->type_count entries. */
void
TorirsPack_CountTypes(
    const struct RSCache_PackRevConfig* config,
    const struct TorirsPack_Wide* wide,
    struct TorirsPack_TypeCounts* out);

#endif

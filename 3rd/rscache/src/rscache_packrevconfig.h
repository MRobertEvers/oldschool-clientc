#ifndef RSCACHE_PACKREVCONFIG_H
#define RSCACHE_PACKREVCONFIG_H

/*
 * The pack revconfig: one file per revision that says how the client cache and
 * the server cache are built from the content tree (docs/PACK_REVCONFIG.md).
 *
 *   ; <content>/pack/osrs243/pack_revconfig_osrs243.ini
 *   [pack]
 *   revision = 243
 *   epoch = dat2
 *
 *   [dat2_pack:client]
 *   master_index = 255
 *   2 = 2_configs.pack
 *   7 = 7_models.pack
 *
 *   [dat2_pack:server]
 *   master_index = 255
 *   2  = 2_configs.server.pack
 *   24 = 24_scripts.pack
 *
 * A section is one output. An index line names the pack file its groups come
 * from, relative to the revconfig's directory. A pack file is `id = name`
 * lines, one per group; a config index's lines go one level deeper and name
 * the type's name tables after `@`:
 *
 *   16 = varp @ varp.compack varp.server.compack
 *
 * `<type>.compack` is `id=name` (the client cache's records, Jagex's ids);
 * `<type>.server.compack` is one name per line, no ids (records only the
 * server has). A group's tables form ONE namespace: a name in two of them is
 * an error. A client section may not name a `.server.compack`.
 *
 * Server-only names get ids in a band no client field can hold,
 * RSCACHE_PACKREV_SERVER_BASE + ordinal. The ordinal comes from build state
 * when one is given (a name keeps the id it had), else from the names' sorted
 * order; new names follow the highest id in use. Nothing on disk outside the
 * build stores one (saves name their records), so a clean build may renumber.
 *
 * Both caches are stamped (RSCache_PackStamp) with the hash of everything this
 * file and its pack files and tables say, and the CRC of the client cache's
 * master index: the server refuses a client cache that does not match.
 *
 * Only dat2: the server does not run dat1 revisions.
 */

#include <stddef.h>
#include <stdint.h>

/** The first id of the server-only band. */
#define RSCACHE_PACKREV_SERVER_BASE 0x01000000u
/** A type's `[default]` record's file id in the server cache. */
#define RSCACHE_PACKREV_DEFAULT_FILE 0x00FFFFFFu

enum RSCache_PackRevOutput
{
    RSCACHE_PACKREV_CLIENT = 0,
    RSCACHE_PACKREV_SERVER = 1,
    RSCACHE_PACKREV_OUTPUTS = 2
};

/** One name of a config group's namespace. */
struct RSCache_PackRevName
{
    char* name;
    uint32_t id;
    /** From a `.server.compack`: its id is in the server band. */
    uint8_t server_only;
};

/** One line of a pack file: a group. `tables` only on a `@` line. */
struct RSCache_PackRevGroup
{
    uint32_t id;
    char* name;
    int table_count;
    char** tables;
    /** A `@` group's namespace, sorted by name. */
    int name_count;
    struct RSCache_PackRevName* names;
    /** The same names by id (indexes into `names`), sorted by id. */
    int* by_id;
};

/** One index line of an output section. */
struct RSCache_PackRevIndex
{
    uint32_t id;
    /** The pack file, as the line names it. */
    char* pack;
    int group_count;
    struct RSCache_PackRevGroup* groups;
};

struct RSCache_PackRevLayout
{
    int present;
    uint32_t master_index;
    int index_count;
    struct RSCache_PackRevIndex* indexes;
};

struct RSCache_PackRevConfig
{
    /** The revconfig's directory: pack files and tables are relative to it. */
    char* dir;
    int revision;
    struct RSCache_PackRevLayout outputs[RSCACHE_PACKREV_OUTPUTS];
    /** FNV-1a 64 over the revconfig and every pack file and table it reaches,
     *  in layout order (RSCache_PackRevLoad). */
    uint64_t hash;
};

/**
 * Parse a revconfig's text into `out` (the layout only: no pack file is read).
 * 1, or 0 with why in `err`. `dir` is kept for RSCache_PackRevLoad.
 */
int
RSCache_PackRevParse(
    const char* text,
    size_t length,
    const char* dir,
    struct RSCache_PackRevConfig* out,
    char* err,
    size_t err_size);

/**
 * Parse one pack file's text into `index`'s groups. `server` says which
 * output it is for: a client index may not name a `.server.compack`.
 */
int
RSCache_PackRevParsePack(
    const char* text,
    size_t length,
    int server,
    struct RSCache_PackRevIndex* index,
    char* err,
    size_t err_size);

/**
 * A `@` group's namespace from its tables' texts (`texts[i]` is
 * `group->tables[i]`'s contents). Server names get band ids: from `state`
 * (text RSCache_PackRevStateWrite wrote, or NULL), else sorted order. 1, or 0
 * with why: a name twice, an id twice in a compack, a malformed line.
 */
int
RSCache_PackRevBuildNames(
    struct RSCache_PackRevGroup* group,
    const char* const* texts,
    const size_t* lengths,
    const char* state,
    size_t state_length,
    char* err,
    size_t err_size);

/**
 * Read `path` and every pack file and table it reaches, build every `@`
 * group's namespace and the hash. `state_dir` (or NULL) holds the build state
 * of server ids, `<state_dir>/<index>.<group>.ids`. 1, or 0 with why.
 */
int
RSCache_PackRevLoad(
    const char* path,
    const char* state_dir,
    struct RSCache_PackRevConfig* out,
    char* err,
    size_t err_size);

/** Release everything RSCache_PackRevParse / Load allocated, after a
 *  success or a failure alike. NULL is fine. */
void
RSCache_PackRevFree(struct RSCache_PackRevConfig* config);

/** The index `id` of `output`, or NULL. */
struct RSCache_PackRevIndex*
RSCache_PackRevIndexFind(
    struct RSCache_PackRevConfig* config,
    enum RSCache_PackRevOutput output,
    uint32_t id);

/** The group `id` of `index`, or NULL. */
struct RSCache_PackRevGroup*
RSCache_PackRevGroupFind(
    struct RSCache_PackRevIndex* index,
    uint32_t id);

/** The group of `index` named `name` (a config type: "varp"), or NULL. */
struct RSCache_PackRevGroup*
RSCache_PackRevGroupNamed(
    struct RSCache_PackRevIndex* index,
    const char* name);

/** `name`'s entry in a `@` group's namespace, or NULL. */
const struct RSCache_PackRevName*
RSCache_PackRevNameFind(
    const struct RSCache_PackRevGroup* group,
    const char* name);

/** The entry with id `id`, or NULL. */
const struct RSCache_PackRevName*
RSCache_PackRevIdFind(
    const struct RSCache_PackRevGroup* group,
    uint32_t id);

/**
 * The group's server ids as build state, `name=id` lines, into an allocated
 * string (`*out_length` its length); release it with RSCache_PackRevStateFree.
 */
char*
RSCache_PackRevStateWrite(
    const struct RSCache_PackRevGroup* group,
    size_t* out_length);

void
RSCache_PackRevStateFree(char* state);

/* ---- the stamp -------------------------------------------------------- */

/** What both caches carry so the server can tell they belong together. */
struct RSCache_PackStamp
{
    uint64_t revconfig_hash;
    /** CRC-32 of the client cache's 255/255 container bytes. */
    uint32_t client_master_crc;
};

/** The stamp's text form into `out`; its length (snprintf's). */
int
RSCache_PackStampWrite(
    const struct RSCache_PackStamp* stamp,
    char* out,
    size_t out_size);

/** Parse a stamp's text. 1, or 0 when a field is missing or malformed. */
int
RSCache_PackStampParse(
    const char* text,
    size_t length,
    struct RSCache_PackStamp* out);

/** 1 when the two stamps say the same build. */
int
RSCache_PackStampMatch(
    const struct RSCache_PackStamp* a,
    const struct RSCache_PackStamp* b);

/** The CRC a stamp records for a client cache's master index container. */
uint32_t
RSCache_PackStampMasterCrc(
    const uint8_t* container,
    size_t length);

#endif /* RSCACHE_PACKREVCONFIG_H */

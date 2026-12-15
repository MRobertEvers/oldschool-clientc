#ifndef RSCACHE_PACKREVCONFIG_H
#define RSCACHE_PACKREVCONFIG_H

/*
 * The pack revconfig: a layout of one or more dat2 caches ("outputs"), index
 * by index, and the pack files and name tables each is built from. rscache
 * reads the layout, gives every name an id and keeps those ids stable across
 * builds; what the ids MEAN (which cache a reader may see, what ranges a field
 * can hold) is the caller's policy, handed in as id classes.
 *
 *   [pack]
 *   revision = 243
 *   epoch = dat2
 *   include = ../base/pack_revconfig.ini   ; applied first, wherever it sits
 *
 *   [dat2_pack:<output>]                   ; any name; up to 32 outputs
 *   master_index = 255
 *   2 = 2_configs.pack
 *   7 = 7_models.pack
 *
 *   [anything_else]                        ; carried for the caller, verbatim
 *   key = value
 *
 * A pack file lists one index's groups: `id = name` (pinned) or `name`
 * (unpinned). A group whose records are named in tables lists them after `@`:
 *
 *   9 = npc @ npc.compack extra/npc.compack
 *
 * A name table's lines are `id=name` (pinned) or `name` (bare). A record is
 * in an output when a pack file of that output lists its table, except that a
 * type table's bare line is server-only by the table's own definition: it is
 * in no client output (RSCache_PackRevOutputIsClient), so one table serves
 * both lines:
 *
 *   9 = npc @ npc.pack              ; the client's line and the server's
 *
 * All of a type's tables are one namespace across every output; all of an
 * index's groups likewise. A name twice, or an id pinned twice, is an error.
 *
 * Ids: pinned names keep their id. A type table's bare line is numbered as
 * every reader of a world's id table numbers it (rscache_nameids.h):
 * RSCACHE_SERVER_ONLY_BAND + its rank among the type's bare lines, table order
 * then line order; it is carried as pinned (`numbered` set), so no build state
 * or policy moves it. Each unpinned group name is put in an id class by
 * the caller's policy (RSCache_PackRevPolicy); a class issues ids densely,
 * from its base or after the highest pinned id in its range, in table order
 * then line order, never past its limit. Build state keeps every issued id
 * across builds and never reissues a retired one; when it cannot be honoured,
 * loading answers RSCACHE_PACKREV_RESTART.
 *
 * Paths: an include and a pack file are relative to the revconfig that names
 * it, a name table to the pack file that names it. Carried values come with
 * the directory of their file, so the caller can resolve its own paths.
 */

#include <stddef.h>
#include <stdint.h>
#include "rscache_packline.h"

struct RSCache_Dat2Disk;

#define RSCACHE_PACKREV_MAX_OUTPUTS 32
#define RSCACHE_PACKREV_MAX_CLASSES 16
#define RSCACHE_PACKSTAMP_TAG_MAX 256
/** The pack revconfig's name in a stamp, NUL included. */
#define RSCACHE_PACKSTAMP_NAME_MAX 64

enum RSCache_PackRevResult
{
    RSCACHE_PACKREV_OK = 0,
    /** The content is wrong: a malformed line, a duplicate, a full class. */
    RSCACHE_PACKREV_ERROR = 1,
    /** The content is fine but the build state cannot be honoured: an id
     *  would change meaning under whatever runs on the previous build. Build
     *  clean (load again with no state) once that is acceptable. */
    RSCACHE_PACKREV_RESTART = 2
};

/** Why a load did not answer OK. `message` is whole ("<file>:<line>: ..."). */
struct RSCache_PackRevError
{
    /** The file at fault ("build state" for the state text), or "". */
    char file[1024];
    /** Its 1-based line, or 0 when the fault is the whole file. */
    int line;
    char message[2048];
};

/** One `[dat2_pack:<name>]` output. Its ordinal is its bit in the
 *  `outputs` masks below (1u << ordinal). */
struct RSCache_PackRevOutput
{
    char* name;
    uint32_t master_index;
    /** Where it was first declared. */
    char* revconfig;
    int line;
};

/** A line of a section (or a `[pack]` key) rscache does not own. */
struct RSCache_PackRevValue
{
    /** Without brackets: "sources", "pack". */
    char* section;
    char* key;
    /** May be empty. */
    char* value;
    char* revconfig;
    /** The revconfig's directory, to resolve a relative path against. */
    char* dir;
    int line;
};

/** One index line of an output section: a pack file for that index. */
struct RSCache_PackRevPack
{
    /** Resolved and normalised. */
    char* path;
    int output;
    char* revconfig;
    int line;
};

/** One name table of a type. */
struct RSCache_PackRevTable
{
    /** Resolved and normalised. */
    char* path;
    /** The outputs whose pack files list it. */
    uint32_t outputs;
    /** The first pack file line that listed it (a borrowed pack path). */
    const char* pack;
    int pack_line;
    /** The names its pack line takes out of it with `except("<name>")`, so
     * a later table of the type can state that record instead. Every listing
     * of the table names the same set, and each must be a name it holds. */
    int except_count;
    char** excepts;
};

/** One record of a type. */
struct RSCache_PackRevRecord
{
    char* name;
    uint32_t id;
    uint8_t pinned;
    /** 1: a bare line of its table, numbered by the band rule (and so carried
     *  as `pinned`); 0: `id=name`. */
    uint8_t numbered;
    /** The policy's class for an unpinned name (index into the type's
     *  `class_labels`); -1 when pinned. */
    int id_class;
    /** Its table's `outputs`, less every client output for a bare line. */
    uint32_t outputs;
    /** Index into its type's `tables`, and the table's line. */
    int table;
    int line;
};

/** An unpinned name the build state remembers but the content no longer has:
 *  its id stays spent. */
struct RSCache_PackRevRetired
{
    char* name;
    uint32_t id;
    char* id_class;
};

/** A group whose records are named in tables: one namespace over every table
 *  of every output. */
struct RSCache_PackRevType
{
    char* name;
    /** Its index and (final) group id. */
    uint32_t index;
    uint32_t group;
    int table_count;
    struct RSCache_PackRevTable* tables;
    /** In table order, then line order. */
    int record_count;
    struct RSCache_PackRevRecord* records;
    /** `records` indexes sorted by name and by id. */
    int* by_name;
    int* by_id;
    /** The policy's classes for this namespace, by label. */
    int class_count;
    char** class_labels;
    int retired_count;
    struct RSCache_PackRevRetired* retired;
};

/** One group of an index. */
struct RSCache_PackRevGroup
{
    char* name;
    /** `file("<path>")` on its line: where its files are under its kind's
     *  folder, when that is not `name`. NULL: they are at `name`. Owned. */
    char* file;
    /** `hashname("...")` / `hashcode(N)` on its line, the grammar of a
     *  tree's pack line (rscache_packline.h): the name hash the reference
     *  table holds for it, when its name is not the hashed text.
     *  RSCACHE_PACKLINE_HASH_ABSENT: neither is stated. */
    enum RSCache_PackLineHash hash;
    /** HASH_NAME: the unescaped text. Owned. NULL otherwise. */
    char* hashname;
    /** HASH_CODE: the number. 0 otherwise. */
    int32_t hashcode;
    uint32_t id;
    uint8_t pinned;
    /** As RSCache_PackRevRecord.id_class, over the index's classes. */
    int id_class;
    /** The outputs whose pack files declare it. */
    uint32_t outputs;
    /** Where it was first declared (a borrowed pack path) and the line. */
    const char* pack;
    int line;
    /** The type when its line has `@` tables, else NULL. Owned by the
     *  config. */
    struct RSCache_PackRevType* type;
};

/** One index: one namespace over every pack file of every output. */
struct RSCache_PackRevIndex
{
    uint32_t id;
    uint32_t outputs;
    /** Every pack file of every output, in declaration order. */
    int pack_count;
    struct RSCache_PackRevPack* packs;
    /** In declaration order (outputs in ordinal order). */
    int group_count;
    struct RSCache_PackRevGroup* groups;
    int* by_name;
    int* by_id;
    int class_count;
    char** class_labels;
    int retired_count;
    struct RSCache_PackRevRetired* retired;
};

struct RSCache_PackRevConfig
{
    /** The top revconfig's path, as given. */
    char* path;
    int revision;
    int output_count;
    struct RSCache_PackRevOutput outputs[RSCACHE_PACKREV_MAX_OUTPUTS];
    /** Sorted by id. */
    int index_count;
    struct RSCache_PackRevIndex* indexes;
    /** Every type, in declaration order. */
    int type_count;
    struct RSCache_PackRevType** types;
    /** Carried lines, base revconfig first, every duplicate kept in order. */
    int value_count;
    struct RSCache_PackRevValue* values;
    /** FNV-1a 64 over every revconfig, pack file and name table reached, in
     *  the order `files` lists them. The build state does not enter it. */
    uint64_t hash;
    int file_count;
    char** files;
    /** Build state sections for namespaces the content no longer has, kept
     *  so their ids stay spent (written back by RSCache_PackRevStateWrite). */
    char* orphan_state;
};

/* ---- the caller's id policy -------------------------------------------- */

/** A range unpinned names take ids from. */
struct RSCache_PackRevIdClass
{
    /** Recorded in the build state: a name whose label changes needs a
     *  restart. Letters, digits, `_` and `-`. */
    const char* label;
    /** Non-zero: issue after the highest pinned id inside [base, limit].
     *  Zero: issue from `base`. Either way, after every id the build state
     *  ever issued inside the range, and skipping every id already taken. */
    int after_pinned;
    uint32_t base;
    /** The highest id the class may issue. */
    uint32_t limit;
};

/**
 * The caller's id policy. `classes` gives a namespace its classes (an index's
 * groups: `type` NULL; a type's records: `type` set) and returns how many,
 * 1..capacity. `classify` puts one unpinned name in one of them: a group
 * (`record` NULL) or a record of `type`. Pinned ids are not shown to the
 * policy; a caller that limits them checks them after loading.
 */
struct RSCache_PackRevPolicy
{
    void* ctx;
    int (*classes)(
        void* ctx,
        const struct RSCache_PackRevConfig* config,
        const struct RSCache_PackRevIndex* index,
        const struct RSCache_PackRevType* type,
        struct RSCache_PackRevIdClass* out,
        int capacity);
    int (*classify)(
        void* ctx,
        const struct RSCache_PackRevConfig* config,
        const struct RSCache_PackRevIndex* index,
        const struct RSCache_PackRevType* type,
        const struct RSCache_PackRevGroup* group,
        const struct RSCache_PackRevRecord* record);
};

struct RSCache_PackRevLoadOptions
{
    /** NULL: one class, "all", after the highest pin, up to 0xFFFFFFFF. */
    const struct RSCache_PackRevPolicy* policy;
    /** The previous build's state (RSCache_PackRevStateWrite's text), or
     *  NULL for a clean build. */
    const char* state;
    size_t state_length;
    /** NULL: `[sources] scripts` is read where the revconfig states it. Else
     *  the directory sscompile actually wrote: that carried value becomes
     *  this path, and every pack file the revconfig names under the stated
     *  directory (the scripts index's `scripts.pack`) is read from here. An
     *  editor session compiles into its own folder so the content tree never
     *  holds build output, while the committed revconfig keeps naming the
     *  tree's canonical place. */
    const char* scripts_dir;
};

/**
 * Read the revconfig at `path`, everything it includes, every pack file and
 * name table they reach; build every namespace and assign every id. `options`
 * is required (zero it for defaults). On OK `out` is complete; on ERROR or
 * RESTART `err` says why and `out` must still be released with
 * RSCache_PackRevFree.
 */
enum RSCache_PackRevResult
RSCache_PackRevLoad(
    const char* path,
    const struct RSCache_PackRevLoadOptions* options,
    struct RSCache_PackRevConfig* out,
    struct RSCache_PackRevError* err);

/** Release what RSCache_PackRevLoad allocated, after any result. NULL is
 *  fine. */
void
RSCache_PackRevFree(struct RSCache_PackRevConfig* config);

/** 1 when the output named `name` is a client's (`[dat2_pack:client]`): a
 *  type table's bare (server-only) line is in none. */
int
RSCache_PackRevOutputIsClient(const char* name);

/** The ordinal of the output named `name`, or -1. */
int
RSCache_PackRevOutputNamed(
    const struct RSCache_PackRevConfig* config,
    const char* name);

/** The index of the first carried value after `after` (-1 to start) in
 *  `section` whose key is `key` (NULL: any key); -1 when there is none. */
int
RSCache_PackRevValueNext(
    const struct RSCache_PackRevConfig* config,
    const char* section,
    const char* key,
    int after);

/** The index `id`, or NULL. */
struct RSCache_PackRevIndex*
RSCache_PackRevIndexFind(
    const struct RSCache_PackRevConfig* config,
    uint32_t id);

/** The group `id` of `index`, or NULL. */
struct RSCache_PackRevGroup*
RSCache_PackRevGroupFind(
    const struct RSCache_PackRevIndex* index,
    uint32_t id);

/** The group named `name` of `index`, or NULL. */
struct RSCache_PackRevGroup*
RSCache_PackRevGroupNamed(
    const struct RSCache_PackRevIndex* index,
    const char* name);

/** The type named `name`, or NULL. */
struct RSCache_PackRevType*
RSCache_PackRevTypeNamed(
    const struct RSCache_PackRevConfig* config,
    const char* name);

/** The record named `name` of `type`, or NULL. */
const struct RSCache_PackRevRecord*
RSCache_PackRevRecordNamed(
    const struct RSCache_PackRevType* type,
    const char* name);

/** The record with id `id` of `type`, or NULL. */
const struct RSCache_PackRevRecord*
RSCache_PackRevRecordFind(
    const struct RSCache_PackRevType* type,
    uint32_t id);

/**
 * The build state for the next incremental build: every id the build issued,
 * retired ones included, with its class label, as text in an allocation
 * (`*out_length` its length). Release with RSCache_PackRevStateFree.
 */
char*
RSCache_PackRevStateWrite(
    const struct RSCache_PackRevConfig* config,
    size_t* out_length);

void
RSCache_PackRevStateFree(char* state);

/* ---- the stamp -------------------------------------------------------- */

/** What the caches of one build carry so a reader can tell they belong
 *  together. */
struct RSCache_PackStamp
{
    /** The pack revconfig the build was made from: its file's stem
     *  (`pack_revconfig_osrs243`). What a client revconfig's `[pack]
     *  revconfig` names and the server prints at boot. Required: a stamp
     *  written before it was is an older build's, refused with a sentence
     *  that says rebuild (RSCache_PackStampParse). */
    char name[RSCACHE_PACKSTAMP_NAME_MAX];
    /** RSCache_PackRevConfig.hash. */
    uint64_t layout_hash;
    /** The CRC-32 of a cache's 255/255 (RSCache_MasterIndexBuild). */
    uint32_t master_crc;
    /** Whatever else the caller needs agreed, compared as bytes. */
    uint32_t tag_length;
    uint8_t tag[RSCACHE_PACKSTAMP_TAG_MAX];
};

/** Fill `stamp`. `name` is the pack revconfig's stem (1 to
 *  RSCACHE_PACKSTAMP_NAME_MAX - 1 bytes of letters, digits, `_`, `-`, `.`);
 *  `tag_length` is at most RSCACHE_PACKSTAMP_TAG_MAX. */
void
RSCache_PackStampInit(
    struct RSCache_PackStamp* stamp,
    const char* name,
    uint64_t layout_hash,
    uint32_t master_crc,
    const void* tag,
    uint32_t tag_length);

/** The stamp's text form (the tag in hex) into `out`; its length
 *  (snprintf's). */
int
RSCache_PackStampWrite(
    const struct RSCache_PackStamp* stamp,
    char* out,
    size_t out_size);

/** Parse a stamp's text. RSCACHE_PACKSTAMP_OK; RSCACHE_PACKSTAMP_OLD for a
 *  stamp with no `name` (written before it was: rebuild); else
 *  RSCACHE_PACKSTAMP_BAD (a field missing, repeated or malformed). */
#define RSCACHE_PACKSTAMP_OK 1
#define RSCACHE_PACKSTAMP_BAD 0
#define RSCACHE_PACKSTAMP_OLD (-1)
int
RSCache_PackStampParse(
    const char* text,
    size_t length,
    struct RSCache_PackStamp* out);

/** The stem of a pack revconfig's path or file name, into `out`
 *  (`pack/osrs243/pack_revconfig_osrs243.ini` -> `pack_revconfig_osrs243`).
 *  0 when it does not fit or is empty. */
int
RSCache_PackStampNameOf(
    const char* path,
    char* out,
    size_t out_size);

/** 1 when the two stamps say the same build. */
int
RSCache_PackStampMatch(
    const struct RSCache_PackStamp* a,
    const struct RSCache_PackStamp* b);

/* ---- the master index (255/255) --------------------------------------- */

/*
 * 255/255 is not on disk: it is built from the reference tables. Its container
 * is uncompressed:
 *
 *   [0]     0 (no compression)
 *   [1..4]  body length, 8 * N
 *   [5..]   N entries of CRC-32 (u32), version (u32)
 *
 * N is the highest present index + 1; an absent index is zero-filled. An
 * entry's CRC is over the index's reference-table container as served at
 * 255/i (no version trailer); its version is the table's decoded version.
 */

#define RSCACHE_MASTER_INDEX_MAX_ENTRIES 255

struct RSCache_MasterIndexEntry
{
    uint8_t present;
    uint32_t crc;
    uint32_t version;
};

/**
 * The entry for a reference-table container as it is stored at 255/i (a u16
 * or u32 version trailer is allowed and ignored); its version is decoded from
 * the container. 1, or 0 when the bytes are not a reference-table container.
 */
int
RSCache_MasterIndexEntryFromContainer(
    const uint8_t* data,
    size_t size,
    struct RSCache_MasterIndexEntry* out);

/** Encode `entries[0..count)` as 255/255 into an allocation (`*out_size` its
 *  size). Release with RSCache_MasterIndexFree. */
uint8_t*
RSCache_MasterIndexEncode(
    const struct RSCache_MasterIndexEntry* entries,
    int count,
    size_t* out_size);

/**
 * THE master index of a dat2 cache: every index whose reference table the
 * disk has (RSCache_Dat2DiskReferenceTable non-NULL), its CRC over the raw
 * 255/i container, its version from the decoded table. Returns the 255/255
 * container and its CRC-32 in `*out_crc`; NULL with why in `err` when the
 * cache has no reference table or one is malformed.
 */
uint8_t*
RSCache_MasterIndexBuild(
    struct RSCache_Dat2Disk* disk,
    size_t* out_size,
    uint32_t* out_crc,
    char* err,
    size_t err_size);

/** NULL is fine. */
void
RSCache_MasterIndexFree(uint8_t* master);

#endif /* RSCACHE_PACKREVCONFIG_H */

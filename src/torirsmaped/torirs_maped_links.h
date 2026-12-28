#ifndef SRC_TORIRSMAPED_TORIRS_MAPED_LINKS_H
#define SRC_TORIRSMAPED_TORIRS_MAPED_LINKS_H

/*
 * Editor links and jump to definition (design "Editor links and jump to
 * definition"): from a selected npc, loc, obj, interface component or tile to
 * the script trigger that runs for it, its config entry, its spawn row, and
 * the place a new trigger for it goes -- found through what the open world
 * COMPILES, never by guessing a path.
 *
 * Pure: it reads the content tree under `content_dir` and writes nothing.
 * The editor (the Triggers panel, the hotkeys, the agent API) calls it in
 * process and does the opening and the writing itself.
 *
 * THE ONE PLACE THAT KNOWS WHAT A WORLD COMPILES is ToriRSMapEd_CompileSetLoad.
 * It reads pack/<world>/script.packsources and spawn.packsources, which name
 * every file the world builds, one per line ("Revconfigs spell out EVERY FILE
 * ALWAYS"); records are found through the record lists (editor_records.h).
 * Every lookup below asks the set, never a folder.
 */

#include <stddef.h>
#include <stdint.h>

#include "editor/editor_worldfile.h"

/** Bytes of one content-relative path the links keep. */
#define TORIRSMAPED_LINKS_PATH_MAX 256
#define TORIRSMAPED_LINKS_NAME_MAX 96

/** A world's own file made from another: a listed script with the note
 *  `// version of <official> [hash <h>]` above its line (editor_worldfile.h),
 *  which the world builds and the other file not (its list names its own
 *  file, not both). Told by the note only, never by a path; provenance only
 *  (the links arrow, "changed upstream"). */
struct ToriRSMapEdArrow
{
    /** The file the note names (the revision's, or another world's). */
    char official[TORIRSMAPED_LINKS_PATH_MAX];
    /** The listed file under the note: the world's own file. */
    char copy[TORIRSMAPED_LINKS_PATH_MAX];
    /** `official`'s hash on the note, from when the file was made ("" when
     *  the note has none). */
    char hash[24];
};

/** What one world compiles. */
struct ToriRSMapEdCompileSet
{
    /** The world (the pack folder's name) and the revision it is built on
     *  (`[sources] rev`). `labelled` when the world IS a labelled revision
     *  (osrs243, osrs1): its own folder is the revision's. */
    char world[64];
    char rev[64];
    int labelled;
    /** Content-relative .rs2 paths, sorted, each once. */
    char** files;
    int file_count;
    /** Content-relative .spawn paths pack/<world>/spawn.packsources names,
     *  sorted. */
    char** spawns;
    int spawn_count;
    struct ToriRSMapEdArrow* arrows;
    int arrow_count;
    /** The tree's worlds (meta.ini's `[worlds] list`): what a path's world is
     *  read against (editor_worldfile.h Editor_WorldFileInPlace). */
    struct Editor_WorldFileWorlds worlds;
    /** The .rs2 paths the other revconfigs' script lists name, sorted: the
     *  revision's (pack/<rev>/; none on a labelled revision) and every other
     *  world's (ToriRSMapEd_CompileSetShared). */
    char** rev_files;
    int rev_file_count;
    char** other_files;
    int other_file_count;
};

/**
 * Which files world `world` compiles: pack/<world>/script.packsources, one path
 * from the content root per line (its .rs2 lines are the set; .constant and
 * .dbtable lines are the compiler's, not scripts), `//`, `;`, `#` lines
 * comments; a version note above a listed script (`// version of <path>
 * [hash <h>]`, editor_worldfile.h) is an arrow from <path> to that script. The spawn files are pack/<world>/spawn.packsources's, and the
 * record roots its pack revconfig's. A folder line or an `<official> ->
 * <copy>` line is the old form: refused, naming the line. 1 on success; 0
 * with `why` (no such world, no list, an old-form line). `out` is
 * ToriRSMapEd_CompileSetFree'd by the caller either way.
 */
int
ToriRSMapEd_CompileSetLoad(
    const char* content_dir,
    const char* world,
    struct ToriRSMapEdCompileSet* out,
    char* why,
    size_t why_size);

/** The same, with the world's script.packsources given as `sources_text` (the
 *  editor server's open document, edits not saved yet) instead of read from
 *  the tree; NULL reads the tree's. */
int
ToriRSMapEd_CompileSetLoadText(
    const char* content_dir,
    const char* world,
    const char* sources_text,
    struct ToriRSMapEdCompileSet* out,
    char* why,
    size_t why_size);

/** NULL-tolerant. */
void
ToriRSMapEd_CompileSetFree(struct ToriRSMapEdCompileSet* set);

/** 1 when the world compiles content-relative script `rel` (an .rs2), or
 *  spawns from `rel` (a .spawn). */
int
ToriRSMapEd_CompileSetHas(
    const struct ToriRSMapEdCompileSet* set,
    const char* rel);

/** Which other revconfigs' script lists name `rel`: 1 the revision's, 2
 *  another world's, both bits when both do; 0 none. For display (who else
 *  builds the file, and so sees an edit); whose file it is and whether a
 *  save writes in place are the path rule's (Editor_WorldFileOwner,
 *  Editor_WorldFileInPlace). */
int
ToriRSMapEd_CompileSetShared(
    const struct ToriRSMapEdCompileSet* set,
    const char* rel);

/** The arrow whose official side is `official_rel`, or NULL. */
const struct ToriRSMapEdArrow*
ToriRSMapEd_CompileSetArrowFor(
    const struct ToriRSMapEdCompileSet* set,
    const char* official_rel);

/* ---- the trigger index ------------------------------------------------------ */

struct ToriRSMapEdTriggerHeader
{
    char trigger[32];
    char subject[TORIRSMAPED_LINKS_NAME_MAX];
    /** Index into the set's `files`. */
    int file;
    int line;
};

/** Every `[trigger,subject]` header of every file a compile set names. */
struct ToriRSMapEdTriggerIndex
{
    struct ToriRSMapEdTriggerHeader* headers;
    int count;
    int capacity;
};

/** Read every file of `set` and list its headers (a line starting `[`, as
 *  the compiler reads one). Returns the header count. */
int
ToriRSMapEd_TriggerIndexBuild(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    struct ToriRSMapEdTriggerIndex* out);

/** A file's text as the editor server's session holds it (EDITOR's, the
 *  caller frees), or NULL to read it from the tree. */
typedef char* (*ToriRSMapEd_LinksTextFn)(void* ctx, const char* rel);

/** The same, each file read through `session_text` first: a header an Undo
 *  took back and no save has written is not listed. */
int
ToriRSMapEd_TriggerIndexBuildWith(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    ToriRSMapEd_LinksTextFn session_text,
    void* ctx,
    struct ToriRSMapEdTriggerIndex* out);

void
ToriRSMapEd_TriggerIndexFree(struct ToriRSMapEdTriggerIndex* index);

/* ---- the links' saved state -------------------------------------------------
 *
 * What the editor server keeps between starts (<session>/catalog/links.bin):
 * the compile set and every compiled file's headers with the file's size,
 * full-resolution mtime and the moment those were taken. A start serves from
 * it at once; a build that is handed the previous state as its cache walks
 * the compile set again (one listing per folder) and reads only the files
 * whose size or mtime differ -- or that were racy (an mtime not 2 s older
 * than its stat: saved with an mtime no file has, the packers' rule) -- so
 * validating it, and rebuilding after an edit, cost the walk, not 3,600
 * reads. The file: a header (magic, format, schema hash, body length, body
 * checksum) and a body naming the content tree and the world; anything that
 * does not check is refused and the state built from nothing.
 */

struct ToriRSMapEdLinksFile
{
    int64_t size;
    int64_t mtime_ns;
    int64_t stamp_ns;
    /** Its headers in the state's index. */
    int header_first;
    int header_count;
};

/** One spawn row of a world's spawn file (LinksSpawns' rows, indexed). */
struct ToriRSMapEdLinksSpawnRow
{
    char name[TORIRSMAPED_LINKS_NAME_MAX];
    int is_obj;
    int x;
    int z;
    int level;
    /** Index into the set's `spawns`, and the 1-based line. */
    int file;
    int line;
};

struct ToriRSMapEdLinksState
{
    struct ToriRSMapEdCompileSet set;
    struct ToriRSMapEdTriggerIndex index;
    /** One per `set.files`, in that order. */
    struct ToriRSMapEdLinksFile* files;
    /** Every spawn row of `set.spawns`, and one entry per spawn file (its
     *  rows from `header_first`, `header_count` of them): what LinksSpawns
     *  read from every spawn file on every question. */
    struct ToriRSMapEdLinksSpawnRow* spawn_rows;
    int spawn_row_count;
    int spawn_row_cap;
    struct ToriRSMapEdLinksFile* spawn_files;
    /** The set and the headers as one number: equal digests answer alike. */
    uint64_t digest;
    /** Files the build read (not taken from the cache). */
    int reread;
};

/** Build `out` for `world`, taking the headers of every file `cache` (may be
 *  NULL) holds unchanged. 1, or 0 with `why` (`out` freed by the caller
 *  either way). */
int
ToriRSMapEd_LinksStateBuild(
    const char* content_dir,
    const char* world,
    const struct ToriRSMapEdLinksState* cache,
    struct ToriRSMapEdLinksState* out,
    char* why,
    size_t why_size);

/** NULL-tolerant. */
void
ToriRSMapEd_LinksStateFree(struct ToriRSMapEdLinksState* state);

int
ToriRSMapEd_LinksStateSave(
    const struct ToriRSMapEdLinksState* state,
    const char* content_dir,
    const char* path,
    char* why,
    size_t why_size);

/** 1 with the state of `path` when it checks and was written for
 *  `content_dir` and `world`; 0 with the reason. */
int
ToriRSMapEd_LinksStateLoad(
    const char* path,
    const char* content_dir,
    const char* world,
    struct ToriRSMapEdLinksState* out,
    char* why,
    size_t why_size);

/** Take in edits to files the state already holds, without a walk: every
 *  named .rs2 and .spawn of the set whose size or mtime moved is read
 *  again. 1 when what the state answers changed, 0 when nothing did, -1
 *  when a walk is needed (a file made or gone, script.packsources or the pack
 *  revconfig edited): then build with the state as the cache. */
int
ToriRSMapEd_LinksStateUpdateFiles(
    const char* content_dir,
    struct ToriRSMapEdLinksState* state,
    const char* const* rels,
    int n);

struct ToriRSMapEdLink;

/** ToriRSMapEd_LinksSpawns from the state's spawn rows (no file read). */
int
ToriRSMapEd_LinksSpawnsIndexed(
    const struct ToriRSMapEdLinksState* state,
    const char* type,
    const char* name,
    int x,
    int z,
    int level,
    struct ToriRSMapEdLink* out,
    int max);

/** Everything the state answers with, as text (EDITOR's): two states agree
 *  exactly when their dumps are equal. */
char*
ToriRSMapEd_LinksStateDump(const struct ToriRSMapEdLinksState* state);

/* ---- one result row ---------------------------------------------------------- */

/** How a handler is reached (SSVM_ProviderGetByTrigger's order). */
enum ToriRSMapEdLinkTier
{
    TORIRSMAPED_LINK_SPECIFIC = 0,
    TORIRSMAPED_LINK_CATEGORY,
    TORIRSMAPED_LINK_GLOBAL,
    /** Not a handler: a coordinate literal, a spawn row, a config block. */
    TORIRSMAPED_LINK_MENTION,
};

/** Whose a row's file is, seen from the world, by the save's one path rule
 *  (editor_worldfile.h Editor_WorldFileInPlace). Which file was made from
 *  another is the arrows' business (the list's note, provenance only), not
 *  the origin's. */
enum ToriRSMapEdLinkOrigin
{
    /** In the world's place: its own, edited in place even when other
     *  worlds' lists name it (they get the change). On a labelled revision,
     *  every file it lists. */
    TORIRSMAPED_LINK_OWN = 0,
    /** In another world's place (the revision's, or another world's: whose
     *  is the row's note, "osrs243's file"): an edit gives the world a file
     *  of its own. */
    TORIRSMAPED_LINK_OTHER,
};

struct ToriRSMapEdLink
{
    /** "[opnpc1,tanner]", or what the row is ("spawn npc hans 3222 3218 0"). */
    char header[160];
    char trigger[32];
    char subject[TORIRSMAPED_LINKS_NAME_MAX];
    /** Content-relative path and 1-based line. */
    char rel[TORIRSMAPED_LINKS_PATH_MAX];
    int line;
    enum ToriRSMapEdLinkTier tier;
    enum ToriRSMapEdLinkOrigin origin;
    /** 1 for the handler the engine runs for its trigger; 0 shadowed. */
    int effective;
    /** For a config row: 1 the world's own record file, 2 another world's
     *  file (a record is stated once, whole: a world shows one). 0 for other
     *  rows. */
    int config_rank;
    /** A word or two for the picker, whose file it is: "torirs's file, made
     *  from ...", "osrs243's file: an edit gives torirs a file of its own". */
    char note[96];
};

const char*
ToriRSMapEd_LinkTierName(enum ToriRSMapEdLinkTier tier);

const char*
ToriRSMapEd_LinkOriginName(enum ToriRSMapEdLinkOrigin origin);

/** The origin of content-relative `rel` for `set`'s world. */
enum ToriRSMapEdLinkOrigin
ToriRSMapEd_LinkOrigin(
    const struct ToriRSMapEdCompileSet* set,
    const char* rel);

/** 1 when `trigger` takes a subject of `type` ("npc", "loc", "obj", "com"):
 *  opnpc1-5, apnpc*, opnpcu, opnpct, ai_* for an npc; oploc*, aploc* for a
 *  loc; opobj*, apobj*, opheld*, opheldu for an obj; if_*, inv_button* for
 *  an interface component. */
int
ToriRSMapEd_LinkTriggerTakes(
    const char* type,
    const char* trigger);

/**
 * The handlers for entity `name` of `type` with category `category` (NULL or
 * "" when it has none), ranked as the engine resolves each trigger: the
 * specific `[t,name]`, then `[t,_category]`, then `[t,_]` (opheldu asks no
 * global: its ladder is both items' types, then both categories). Within one
 * trigger the first hit is effective and the rest shadowed; the rows come
 * effective first, by trigger, then the shadowed ones. Only files `set`
 * compiles are searched. Returns the row count (at most `max`).
 */
int
ToriRSMapEd_LinksForEntity(
    const struct ToriRSMapEdCompileSet* set,
    const struct ToriRSMapEdTriggerIndex* index,
    const char* type,
    const char* name,
    const char* category,
    struct ToriRSMapEdLink* out,
    int max);

/**
 * Open config's candidates for record `name` of `type` ("npc", "loc", ...),
 * best first, by the listed file that states it (editor_records.h): the
 * world's own record file (one in its place, editor_worldfile.h
 * Editor_WorldFileInPlace), another world's file, then the revision's (shared
 * by every world on it). Each at its `[name]` line. Returns the row count.
 */
int
ToriRSMapEd_LinksConfig(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const char* type,
    const char* name,
    struct ToriRSMapEdLink* out,
    int max);

/** LinksConfig's rows for record `name` of `type` from `n` candidate
 *  `[name]` lines the caller found (the catalog's index: no file read):
 *  those LinksConfig's walk would list, ranked and ordered as it orders
 *  them. */
int
ToriRSMapEd_LinksConfigFrom(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const char* type,
    const char* name,
    const char* const* rels,
    const int* lines,
    int n,
    struct ToriRSMapEdLink* out,
    int max);

/** The spawn rows that place `name` (an npc or obj; `type` "npc" / "obj")
 *  in the world's spawn files; with `x` >= 0 the row on that tile first. */
int
ToriRSMapEd_LinksSpawns(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const char* type,
    const char* name,
    int x,
    int z,
    int level,
    struct ToriRSMapEdLink* out,
    int max);

/**
 * What is here: for tile (`x`, `z`, `level`) the `[zone,...]` and
 * `[zoneexit,...]` triggers of its 8x8 chunk, the `[mapzone,...]` and
 * `[mapzoneexit,...]` of its square, every coordinate literal in the world's
 * scripts and record files that names the tile, its chunk or its square, and
 * the spawn rows on it. Coordinates computed at run time (movecoord, inzone
 * boxes) are not found: no text names them.
 */
int
ToriRSMapEd_LinksTile(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const struct ToriRSMapEdTriggerIndex* index,
    int x,
    int z,
    int level,
    struct ToriRSMapEdLink* out,
    int max);

/* ---- where a new trigger goes ------------------------------------------------ */

struct ToriRSMapEdAddPlan
{
    /** The rule that decided (1..5), 0 when refused. */
    int rule;
    /** Content-relative file the header goes into. */
    char rel[TORIRSMAPED_LINKS_PATH_MAX];
    /** The header that would be written: "[opnpc1,tanner]". */
    char header[160];
    /** One sentence: why there, and what it means ("overrides the category
     *  _door_closed for this loc in this world"; "compiled by every world on
     *  osrs243"). */
    char note[320];
    /** Rule 4: the file (not the world's own) that already declares the
     *  handler. Make this world's own file gives it a file of its own. */
    char copy_of[TORIRSMAPED_LINKS_PATH_MAX];
    int copy_line;
};

/**
 * Where Add trigger writes `[trigger,name]` for entity `name` of `type`
 * (category `category`, may be NULL). First match wins:
 *
 *   1. the entity has triggers in a file of the world's own (one in its
 *      place, editor_worldfile.h Editor_WorldFileInPlace): that file;
 *   2. it is the world's own record: the script beside its record file
 *      (editor_worldfile.h Editor_WorldFileBeside: the record's feature in
 *      the world's place, scripts/area_thistlewick/torirs/thistle.loc ->
 *      scripts/area_thistlewick/torirs/area_thistlewick.rs2), an existing
 *      script of that folder that holds triggers of a sibling record first;
 *   3. an official entity with no `[trigger,name]` in the compile set:
 *      feature `feature`'s script in the world's place (Editor_WorldFile
 *      EDITOR_WORLDFILE_FEATURE), else the script beside the record's file;
 *   4. an official entity that has one in an official file: refused, with
 *      `copy_of` (two declarations do not compile);
 *   5. no entity (`name` NULL or "") and a quest `quest`: the quest's script
 *      in the world's place (EDITOR_WORLDFILE_QUEST).
 *
 * When the file of rule 2, 3 or 5 is not in the world's place, a world gets
 * a file of its own beside it instead (Editor_WorldFileNew's first path that
 * is the world's listed file or free; the note says so). On a labelled revision the world's folder IS the
 * revision's, and the note says every world built on it compiles the file.
 * Returns the rule.
 */
int
ToriRSMapEd_LinksPlanAdd(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const struct ToriRSMapEdTriggerIndex* index,
    const char* type,
    const char* name,
    const char* category,
    const char* trigger,
    const char* feature,
    const char* quest,
    struct ToriRSMapEdAddPlan* out);

/* ---- Make this world's own file ------------------------------------------ */

enum ToriRSMapEdCopyStatus
{
    TORIRSMAPED_COPY_OK = 0,
    /** Already made: `copy` names the world's own file, which the caller
     *  opens. */
    TORIRSMAPED_COPY_ALREADY,
    TORIRSMAPED_COPY_REFUSED,
};

struct ToriRSMapEdCopyPlan
{
    enum ToriRSMapEdCopyStatus status;
    char official[TORIRSMAPED_LINKS_PATH_MAX];
    /** The world's own file in place of `official`: the first of
     *  Editor_WorldFileNew's paths that is not `official` and that is free
     *  (or named by the world's saved list). The editor server notes
     *  the plan with its local host (Editor_HostLocalVersionOf), so the save
     *  that makes it puts its line in pack/<world>/script.packsources in place
     *  of `official`'s, with the note naming `official` above it. */
    char copy[TORIRSMAPED_LINKS_PATH_MAX];
    char hash[24];
    char why[320];
};

/**
 * Plan Make this world's own file of script `official_rel`, a file in
 * another world's place (the revision's or another world's,
 * editor_worldfile.h Editor_WorldFileInPlace). Refused for anything but an
 * .rs2 the world compiles, or an .inv its inv list names (a shop's stock:
 * the Shop panel gives the world its own pair), that is not in its place
 * (one in its place is edited in place); a .spawn is refused too (a world
 * changes an official square's spawns in its own edited spawn file). A path already taken by a
 * file the world's list does not name is passed over for the next one;
 * refused when none is free. ALREADY when the world's list names one of the
 * new file's paths and not `official_rel`. Writes nothing.
 */
enum ToriRSMapEdCopyStatus
ToriRSMapEd_LinksPlanCopy(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const char* official_rel,
    struct ToriRSMapEdCopyPlan* out);

/** FNV-1a 64 of `content_dir`/`rel`'s bytes as 16 hex digits into `out`
 *  (17 bytes); 0 when the file cannot be read. */
int
ToriRSMapEd_LinksFileHash(
    const char* content_dir,
    const char* rel,
    char out[17]);

/** 1 when an arrow's official file has changed since its copy was made (its
 *  recorded hash differs from the file's); 0 when it matches or none was
 *  recorded. */
int
ToriRSMapEd_LinksOfficialChanged(
    const char* content_dir,
    const struct ToriRSMapEdArrow* arrow);

/* ---- over the wire (REQ_LINKS / FACT_LINKS, torirs_maped_links_wire.c) -------
 *
 * The lookups above read the content tree, so they run where the tree is: in
 * the editor server. The client (the Triggers panel's Links, the link hotkeys,
 * the agent's link verbs) asks with REQ_LINKS and gets the rows back:
 *
 *   REQ_LINKS   u32 op, string type, string name, string category,
 *               string trigger, string feature, string quest, string file,
 *               i32 x, i32 z, i32 level, u32 has_tile
 *   FACT_LINKS  u32 status, string world, string why, u32 count,
 *               count * (string header, string trigger, string subject,
 *                        string rel, i32 line, u32 tier, u32 origin,
 *                        u32 effective, i32 config_rank, string note)
 *               PLAN_ADD:  i32 rule, string rel, string header, string note,
 *                          string copy_of, i32 copy_line
 *               PLAN_COPY, MAKE_COPY: u32 copy status, string official, string copy,
 *                          string hash, string why, i32 line,
 *                          bytes official_text (the official file, for the
 *                          copy's document)
 *
 * `status` is EDITOR_HOST_OK, or REFUSED with `why` (no such world, no
 * script.packsources). The server keeps the compile set and trigger index of its
 * world and reads them again after a save.
 */

#define TORIRSMAPED_LINKS_ROWS_MAX 96

enum ToriRSMapEdLinksOp
{
    /** The entity's handlers (ToriRSMapEd_LinksForEntity). */
    TORIRSMAPED_LINKS_OP_ENTITY = 1,
    TORIRSMAPED_LINKS_OP_CONFIG = 2,
    TORIRSMAPED_LINKS_OP_SPAWNS = 3,
    TORIRSMAPED_LINKS_OP_TILE = 4,
    /** The entity's handlers, then where Add trigger writes. */
    TORIRSMAPED_LINKS_OP_PLAN_ADD = 5,
    /** The entity's handlers, then Make this world's own file of `file` (or of
     *  the effective official handler's file). */
    TORIRSMAPED_LINKS_OP_PLAN_COPY = 6,
    /** PLAN_COPY's answer, and the plan goes ahead: the server notes with
     *  its local host that the plan's `copy` is the world's own file made
     *  from its `official` (Editor_HostLocalVersionOf), so the save that
     *  makes it names it with the note. PLAN_COPY alone notes nothing (a dry
     *  run). */
    TORIRSMAPED_LINKS_OP_MAKE_COPY = 7,
};

struct ToriRSMapEdLinksQuery
{
    uint32_t op;
    char type[8];
    char name[TORIRSMAPED_LINKS_NAME_MAX];
    char category[TORIRSMAPED_LINKS_NAME_MAX];
    char trigger[32];
    char feature[TORIRSMAPED_LINKS_NAME_MAX];
    char quest[TORIRSMAPED_LINKS_NAME_MAX];
    char file[TORIRSMAPED_LINKS_PATH_MAX];
    int x;
    int z;
    int level;
    int has_tile;
};

struct ToriRSMapEdLinksAnswer
{
    /** enum EditorHost_Status. */
    int status;
    char world[64];
    char why[512];
    int count;
    struct ToriRSMapEdLink rows[TORIRSMAPED_LINKS_ROWS_MAX];
    int rule;
    struct ToriRSMapEdAddPlan plan;
    struct ToriRSMapEdCopyPlan copy;
    /** PLAN_COPY: the official handler's line, and the official file's bytes
     *  (ToriMem_Editor, NUL-terminated; NULL when it could not be read). */
    int copy_line;
    char* official_text;
    uint32_t official_length;
};

struct ToriRSMapEdBuf;
struct ToriRSMapEd;

/** The editor server's links in a session (torirs_maped_links_wire.c): load
 *  the saved state in `dir` (links.bin) and serve from it at once, and start
 *  its validation -- or the first build -- on a worker thread. `verify`: once
 *  validated, build from nothing too and log any difference. */
void
ToriRSMapEd_LinksPersistIn(
    struct ToriRSMapEd* maped,
    const char* dir,
    int verify);

/** The service pass: take a finished build back; start a rebuild when an
 *  edit made the links stale (the next question then waits for it alone). */
void
ToriRSMapEd_LinksService(struct ToriRSMapEd* maped);

/** The content tree's watcher (torirs_maped_watch.c): started with a
 *  session, stopped with the server; its service pass takes what changed
 *  outside the editor to the catalog and the links, runs
 *  ToriRSMapEd_LinksService, and broadcasts FACT_CATALOG_CHANGED. */
void
ToriRSMapEd_WatchStart(struct ToriRSMapEd* maped);

void
ToriRSMapEd_WatchStop(struct ToriRSMapEd* maped);

void
ToriRSMapEd_WatchService(struct ToriRSMapEd* maped);

/** `rel` (content-relative) was written or removed by this server by a way
 *  its file host does not say (a Changes panel Discard's git restore): the
 *  watcher's event for it, while the file stays as it is now, is its own,
 *  not a change made outside the editor. */
void
ToriRSMapEd_WatchOwnFile(
    struct ToriRSMapEd* maped,
    const char* rel);

/** Wait for a build in flight (the close). */
void
ToriRSMapEd_LinksClose(struct ToriRSMapEd* maped);

/** REQ_LINKS's payload. */
void
ToriRSMapEd_LinksQueryEncode(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdLinksQuery* query);

/** FACT_LINKS into `out` for a query of `op`; 0 when it is malformed. Free
 *  with ToriRSMapEd_LinksAnswerFree either way. */
int
ToriRSMapEd_LinksAnswerDecode(
    uint32_t op,
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdLinksAnswer* out);

/** NULL-tolerant: the official text. */
void
ToriRSMapEd_LinksAnswerFree(struct ToriRSMapEdLinksAnswer* answer);

#endif

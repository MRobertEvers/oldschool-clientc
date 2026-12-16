#ifndef SRC_EDITOR_EDITOR_ALLOC_H
#define SRC_EDITOR_EDITOR_ALLOC_H

/**
 * Names and ids for new records, by the tree's one id rule
 * (docs/PACK_REVCONFIG.md, "Name tables: one format, one id rule" and "How
 * unpinned names get ids"; 3rd/rscache/src/rscache_nameids.h).
 *
 * A new config record is a new line in the world's id table of the
 * namespace, `pack/<world>/<ns>.pack` (docs/PACK_REVCONFIG.md, "One id table
 * per world and type"; the world is the active one, else the tree's own
 * revision, Editor_AllocTableWorld):
 *
 *   - a SERVER-ONLY record is a bare `name` line. No id is chosen and none is
 *     written: the build numbers every unpinned name
 *     (RSCache_ServerOnlyIdBase(high-water) + n, in order of first
 *     appearance), and nothing on disk may store an id we gave one;
 *   - a CLIENT-VISIBLE record (one a client cache holds, e.g. a copied loc
 *     with model data) is a pinned `id=name` line, id = the mark + 1: the
 *     highest pin of this table and of every other world's (meta.ini's
 *     `[worlds] list`), so a world that restates this one never meets it
 *     at an id it gave another name.
 *
 * The id the editor shows for a new name in-session is the id
 * RSCache_NameIdsLoad gives it once the line is in the table: the state
 * below holds every table's text (the root's from its open document when
 * one is open, so a second new name before a save lands after the first)
 * and numbers them by the loader's rule after every append. Names another
 * world's table binds are taken as well. editor_alloc_test holds
 * the numbering to RSCache_NameIdsLoad on the real tree and on fixtures.
 *
 * Vars (varp, varbit, varc) carry their kind in their name: a new one is
 * coined `<kind>_torirs_<name>`, a bare name a table holds prefixed is that
 * var, and a full name is taken as written. Varps live in the server's varp
 * array, so a varp id at or past TORIRSSERVER_VARP_COUNT (torirs_server.h)
 * is refused rather than handed out to be dropped by the server's bounds
 * check.
 *
 * NOTHING HERE WRITES A FILE. The result is a list of commands -- TEXT_SPLICEs
 * appending the table line, and a CFG_BLOCK add for the record -- that the
 * authority applies as one stroke, so it is undoable, every mirror sees it,
 * and Save writes it like any other edit. The TEXT document is
 * "table:<world>/<ns>" (Editor_AllocDocKey).
 */

#include "editor_cmd.h"

#include <stddef.h>
#include <stdint.h>

enum Editor_AllocTarget
{
    /** A bare `name` line: server-only, numbered by the build. */
    EDITOR_ALLOC_SERVER_ONLY = 0,
    /** A pinned `id=name` line at the next pinned id: a client cache holds
     *  the record. */
    EDITOR_ALLOC_CLIENT,
};

enum Editor_AllocStatus
{
    EDITOR_ALLOC_OK = 0,
    /** The name is already bound; the result carries its id and spelling. */
    EDITOR_ALLOC_EXISTS,
    /** This namespace's ids are not numbered from a table (component: a
     *  composed id). */
    EDITOR_ALLOC_REFUSED,
    /** Past the namespace's ceiling (varps beyond the server's array). */
    EDITOR_ALLOC_FULL,
    /** Not a name a `[block]` header can carry, or too long once prefixed. */
    EDITOR_ALLOC_BAD_NAME,
    /** The output command array is too small. */
    EDITOR_ALLOC_NO_ROOM,
};

/** name -> id, open addressing; names owned. */
struct Editor_AllocNames
{
    char** names;
    /** Per slot: the full spelling a bare name stands for, or NULL. */
    char** spellings;
    int64_t* ids;
    int capacity;
    int count;
};

struct Editor_AllocNs
{
    char ns[48];
    /** First client-range id that may not be handed out (0 = no ceiling);
     *  server-only ids (from server_base) are bounded by the server's
     *  server-only slots instead (varps: TORIRSSERVER_VARP_SERVER_ONLY_MAX). */
    int64_t ceiling;
    /** Composed ids (component): no table numbers one. */
    int not_allocatable;
    /** "varp_" / "varbit_" / "varc_", or "". */
    char prefix[8];

    /** The highest pin of every other world's table of the namespace, -1
     *  when none. */
    int64_t index_high;
    /** The tree's own revision (meta.ini's rev_name). */
    char tree_rev[64];
    /** The world whose table this is (Editor_AllocTableWorld, else
     *  tree_rev): pack/<world>/<ns>.pack. */
    char world[64];
    /** [0] the world's table as the state numbers it (an owned copy, coined
     *  lines appended; absent is empty). */
    int table_count;
    char** table_text;
    size_t* table_length;
    /** The content tree, and the index pack's open text standing for its
     *  file (a namespace with no table: 3_interfaces), owned, when given. */
    char* content_dir;
    char* index_text;
    size_t index_length;
    int has_index_text;

    /* What the rule gives the tables (recomputed after every append). */
    /** 0 when a table is malformed or binds a name two ways; `error` says
     *  where. Nothing is allocated from such a state. */
    int valid;
    char error[512];
    /** The mark (this table's pins and every other world's), -1 when none,
     *  and the first server-only id. */
    int64_t high_water;
    int64_t server_base;
    /** The table's bare lines: one appended takes server_base + this. */
    int root_unpinned;
    /** Every table name -> its id; the member indexes' names -> theirs; for
     *  prefixed namespaces, the rest of every prefixed name -> its id and
     *  full spelling. */
    struct Editor_AllocNames tables;
    struct Editor_AllocNames members;
    struct Editor_AllocNames bare;
};

/** Frees and zeroes. NULL-tolerant. */
void
Editor_AllocNsFree(struct Editor_AllocNs* state);

/**
 * Build the state for `ns` from the content tree at `content_dir`: the
 * member indexes and every name table, as RSCache_NameIdsLoad reads them.
 * Read-only. Returns 0 when the content root cannot be read at all, or a
 * table is malformed (`state->error` says which line); the state is still
 * initialised and must be freed.
 */
int
Editor_AllocNsLoad(
    struct Editor_AllocNs* state,
    const char* content_dir,
    const char* ns);

struct Editor_AllocText;

/**
 * Editor_AllocNsLoad with the root's member index and the root's name table
 * taken from the given texts instead of the files -- the CURRENT text of an
 * open document (a new name not saved yet, or one an undo took back). NULL
 * reads the file; a text whose `text` is NULL is an absent (empty) one.
 */
int
Editor_AllocNsLoadWith(
    struct Editor_AllocNs* state,
    const char* content_dir,
    const char* ns,
    const struct Editor_AllocText* index_text,
    const struct Editor_AllocText* names_text);

/** 1 when a table or a member index binds `name` (for a var, its prefixed
 *  spelling too): the id and the bound spelling, each when asked for. */
int
Editor_AllocNsLookup(
    const struct Editor_AllocNs* state,
    const char* name,
    int64_t* out_id,
    char* out_spelling,
    size_t spelling_size);

/** 1 when the state's own table (the world's) names `name`: a line for it
 *  is there already. */
int
Editor_AllocNsInTable(
    const struct Editor_AllocNs* state,
    const char* name);

/** The id the next fresh name appended to the root's table would get. */
int64_t
Editor_AllocNsNextId(
    const struct Editor_AllocNs* state,
    enum Editor_AllocTarget target);

/**
 * Choose a spelling for `name`, append its line to the state's copy of the
 * root's table and renumber, so the next call allocates past it. The id is
 * the one RSCache_NameIdsLoad gives the name after the append.
 * EDITOR_ALLOC_EXISTS fills the bound id and spelling instead. Nothing is
 * emitted.
 */
enum Editor_AllocStatus
Editor_AllocNsCoin(
    struct Editor_AllocNs* state,
    enum Editor_AllocTarget target,
    const char* name,
    int64_t* out_id,
    char* out_name,
    size_t name_size);

/* ---- emitting --------------------------------------------------------------- */

/** The current text of a TEXT document; text NULL = absent (reads as empty). */
struct Editor_AllocText
{
    const char* text;
    size_t length;
};

/**
 * TEXT document keys: `which` "names" is "table:<world>/<ns>", the world's
 * id table of the namespace (pack/<world>/<ns>.pack, Editor_AllocTableWorld);
 * "index" is the index pack of a namespace with no table ("pack:<ns>.pack"
 * for 3_interfaces / component, a file of the tree's pack/<rev>/). Returns 0
 * when it does not fit, `which` is neither, an "index" is asked of a
 * namespace with a table, or no world is known.
 */
int
Editor_AllocDocKey(
    const char* ns,
    const char* which,
    char* out,
    size_t out_size);

/**
 * The bytes appended to the name table `current` for one new line: a missing
 * final newline, a short header when the table is empty, then `name` (`id`
 * < 0) or `id=name`. Returns the length, or 0 when `out_size` is too small.
 */
size_t
Editor_AllocNamesAppend(
    const char* ns,
    const struct Editor_AllocText* current,
    int64_t id,
    const char* name,
    char* out,
    size_t out_size);

/**
 * Append `bytes` to the end of the TEXT document `doc_key` whose current
 * text is `current`, as TEXT_SPLICE commands of at most
 * EDITOR_CMD_SPLICE_MAX bytes each, verbatim. Returns the number written, or
 * -1 when `max` is too small.
 */
int
Editor_AllocEmitAppend(
    const char* doc_key,
    const struct Editor_AllocText* current,
    const char* bytes,
    size_t length,
    struct Editor_Cmd* out,
    int max);

struct Editor_AllocRequest
{
    const char* ns;
    /** The name as the user typed it (bare for a var; prefixed is adopted). */
    const char* name;
    enum Editor_AllocTarget target;
    /** Also emit CFG_BLOCK add for "<ns>:<coined name>". */
    int add_record;
    /** The root's name table's current text (the state's root table must be
     *  this text: Editor_AllocNsLoadWith it). */
    struct Editor_AllocText names_file;
    /** The active world (Editor_AllocWorld: "torirs"), or NULL for the tree
     *  itself. Set: the record goes to the world's own new record file
     *  ("<ns>:<name>@world:<path>", Editor_AllocRecordKey). The table
     *  line always goes to the state's world's table. */
    const char* world;
};

struct Editor_AllocResult
{
    enum Editor_AllocStatus status;
    int64_t id;
    char name[EDITOR_CMD_NAME_MAX];
    int command_count;
};

/**
 * Allocate and emit: Coin, then the table line and the record's CFG_BLOCK
 * add, in that order, into `out`. On anything but EDITOR_ALLOC_OK no command
 * is emitted and the state is unchanged (EXISTS fills the bound id and name).
 */
enum Editor_AllocStatus
Editor_AllocPlan(
    struct Editor_AllocNs* state,
    const struct Editor_AllocRequest* request,
    struct Editor_Cmd* out,
    int max,
    struct Editor_AllocResult* result);

/* ---- copying a record (design #save, "Save as new") ------------------------ */

struct Editor_AllocCopyRequest
{
    /** The namespace, which is also the CFG document's type ("loc"). */
    const char* ns;
    /** The record copied: its CFG document's current text (the whole
     *  `[name]` block, header included) and its name. */
    const char* source_name;
    const char* source_text;
    size_t source_length;
    /** The copy's name as typed. */
    const char* new_name;
    /** Server-only or client-visible (a copy with model data a client
     *  draws is EDITOR_ALLOC_CLIENT). */
    enum Editor_AllocTarget target;
    /** The root's name table's current text, as Editor_AllocRequest. */
    struct Editor_AllocText names_file;
    /** As Editor_AllocRequest: the active world, NULL for the tree. */
    const char* world;
};

/** Commands one copy of `source_length` bytes can need at most: the table
 *  line (split into splices), the CFG_BLOCK add, and one command per line of
 *  the source. */
int
Editor_AllocCopyCommandBound(const struct Editor_AllocCopyRequest* request);

/**
 * A config record copied to a new name with a fresh id, as one list of
 * commands for one undo step: everything Editor_AllocPlan emits for the new
 * name (the table line, the CFG_BLOCK add of
 * "<ns>:<new name>"), then every FIELD line of the source block, in order,
 * on the new record — a CFG_FIELD insert positioned at its line
 * ("key#occurrence@line"), or, for a value CFG_FIELD cannot carry (empty, or
 * past EDITOR_CMD_VALUE_MAX - 1 bytes) and for an OTHER line, a TEXT_SPLICE
 * of the whole line at the end of the record. Comments and blank lines are
 * not copied. The new record's CFG document must be empty when the commands
 * apply (a name nobody holds).
 *
 * EDITOR_ALLOC_REFUSED when the source text holds no `[source_name]` header;
 * every other status is Editor_AllocPlan's. Nothing is emitted unless OK.
 */
enum Editor_AllocStatus
Editor_AllocCopyPlan(
    struct Editor_AllocNs* state,
    const struct Editor_AllocCopyRequest* request,
    struct Editor_Cmd* out,
    int max,
    struct Editor_AllocResult* result);

/* ---- the server half of a copy ------------------------------------------------
 *
 * A record is not one block (editor_cfg.h, "a record across its layers"): an
 * npc's hitpoints, its attack / defend / death anims, attackrate, damagetype,
 * its wander and leash, huntmode -- everything the SERVER reads -- are
 * stated in server overlays (a feature's <file>.<type> beside its scripts:
 * the generated layers and the authored one), not in the record's base
 * block. A copy that carried only the cache block made a monster that looked
 * like its source and fought like nothing (engine defaults; 2026-11-09). So
 * the copy also gets ONE authored overlay of its own -- the record editor's
 * file, scripts/edited/<name>/<root>/<name>.<type> (editor_worldfile.h
 * EDITOR_WORLDFILE_EDITED) -- holding what the source's overlays resolve to,
 * in the same undo step.
 */

/** One server overlay of the source: its path from the content root and the
 *  text of the source's block in it (its CFG document; empty when the file
 *  has no block for the record). */
struct Editor_AllocOverlayLayer
{
    const char* overlay;
    const char* text;
    size_t length;
};

/** "scripts/edited/<new_name>/<root>/<new_name>.<ns>": where the copy's
 *  server fields go, from the content root, in the world `root` it is made in
 *  (Editor_HostServerRoot: "torirs"; never NULL or ""). 0 when it does not
 *  fit. */
int
Editor_AllocCopyOverlayPath(
    const char* ns,
    const char* new_name,
    const char* root,
    char* out,
    size_t out_size);

/** Commands Editor_AllocCopyOverlayPlan can need at most for these layers. */
int
Editor_AllocCopyOverlayBound(
    const struct Editor_AllocOverlayLayer* layers,
    int count);

/**
 * The source record's server fields as commands on the copy's own overlay
 * document ("<ns>:<new_name>@scripts/edited/<new_name>/<root>/<new_name>.<ns>",
 * Editor_AllocCopyOverlayPath with `world` as its root):
 * a CFG_BLOCK add, then one line per field the layers RESOLVE to -- merged
 * as the pack merges them (Editor_CfgRecordResolve: rank, then path; a param
 * by its name), so a field two layers state is written once, with the value
 * the server reads. The document must be empty when they apply.
 *
 * Returns the commands written; 0 when the layers state nothing (`count` 0,
 * or no block in any of them); -1 when `max` is under
 * Editor_AllocCopyOverlayBound, a layer cannot be added (more than the
 * record editor's layers) or the overlay's document key does not fit (a
 * long name: "<ns>:<name>@scripts/edited/<name>/<root>/<name>.<ns>" spells
 * it three times).
 */
int
Editor_AllocCopyOverlayPlan(
    const char* ns,
    const char* source_name,
    const char* new_name,
    const char* world,
    const struct Editor_AllocOverlayLayer* layers,
    int count,
    struct Editor_Cmd* out,
    int max);

/* ---- the active world ---------------------------------------------------------
 *
 * Which tree a new record belongs to (docs/PACK_REVCONFIG.md, the owner's
 * ruling of 2026-12-11): the editor makes content for the pack revconfig its
 * client revconfig names, and the world is that pack revconfig's own name
 * (pack_revconfig_torirs_extras.ini -> torirs_extras). A world is one
 * meta.ini's `[worlds] list` names; no folder or marker file says it. Its
 * new files go in its place (editor_worldfile.h, the one layout rule): a new
 * client-visible record (Copy to new), pinned in pack/<world>/<ns>.pack, its
 * own server-only names, its squares, scripts and spawns.
 *
 * A labelled revision (a name tools/pack_revconfig_init.py's is_labelled
 * matches, ^osrs[0-9]+$: osrs243, osrs1) is FROZEN: its client half is its
 * cache, so nothing that changes the client is saved there. Its server-only
 * saves go to its own files: a listed revision that is not the tree's own
 * (osrs1) is named as the world; the tree's revision (osrs243) is the tree.
 *
 * Any other name whose pack revconfig the tree lacks, or that meta.ini's
 * `[worlds] list` does not name, is a
 * world not made yet (EDITOR_ALLOC_WORLD_UNMADE): nothing is served, rather
 * than saving its work into the tree or another world's folders.
 *
 * One world per process: the pack revconfig and the active world are
 * process-global (both the client and the torirsmaped daemon set them once at
 * boot).
 */

/** A record's CFG document key: "<ns>:<name>" (its base block, where the lists
 *  say), or in the world `world` "<ns>:<name>@world:<path>", the world's own
 *  new record file (editor_worldfile.h EDITOR_WORLDFILE_RECORD,
 *  scripts/<npc|general>/<world>/<name>.<ns>). */
void
Editor_AllocRecordKey(
    const char* ns,
    const char* name,
    const char* world,
    char* out,
    size_t out_size);

/** The pack revconfig the editor makes content for (a file name or path,
 *  "pack_revconfig_torirs.ini"); NULL or "" when none was named. */
void
Editor_AllocSetPackRevconfig(const char* pack_revconfig);

/** The name Editor_AllocSetPackRevconfig was given, "" when none. */
const char*
Editor_AllocPackRevconfig(void);

/** Its name for a sentence ("osrs243" of pack_revconfig_osrs243.ini), or
 *  "this revision" when none was given. */
const char*
Editor_AllocPackRevconfigLabel(void);

enum Editor_AllocWorldKind
{
    /** No pack revconfig named: the tree itself, as before worlds. */
    EDITOR_ALLOC_WORLD_TREE,
    /** A world: not a labelled revision, its pack/<name>/pack_revconfig_<name>.ini
     *  present and meta.ini's `[worlds] list` naming it (`world`). */
    EDITOR_ALLOC_WORLD_OWN,
    /** A labelled revision: its client half is its cache (`label`; `world`
     *  too when it is listed and is not the tree's own revision: osrs1). */
    EDITOR_ALLOC_WORLD_FROZEN,
    /** A name that is neither, its pack revconfig missing or meta.ini's
     *  `[worlds] list` not naming it (`label`): a world not made yet,
     *  refused rather than served. */
    EDITOR_ALLOC_WORLD_UNMADE,
};

/** Remember the active world of `content_dir` (Editor_AllocWorld, after
 *  Editor_AllocSetPackRevconfig): a window that edits through a server
 *  keys a world's own records by it before it has their documents open.
 *  NULL or "" forgets it (and answers EDITOR_ALLOC_WORLD_TREE). Returns
 *  Editor_AllocWorld's kind: a caller refuses to serve UNMADE. */
enum Editor_AllocWorldKind
Editor_AllocSetActiveWorld(const char* content_dir);

/** The active world as an editor SERVER said it (FACT_WORLD,
 *  editor_host.h Editor_HostMapEdWorld): a window that edits through a
 *  server in another process, or on another machine, takes the server's
 *  word and reads no tree of its own. `world` "" for none. */
void
Editor_AllocAdoptWorld(
    enum Editor_AllocWorldKind kind,
    const char* world);

/** The world whose folders the editor reads and writes, as
 *  Editor_AllocSetActiveWorld found it: the pack revconfig's name for a world
 *  ("torirs", "torirs_extras"; a FROZEN "osrs1" too, whose client saves are
 *  refused elsewhere), NULL for the tree, for the tree's own revision
 *  (osrs243) and for a world not made. */
const char*
Editor_AllocActiveWorld(void);

/** The content tree's own revision as the editor server said it
 *  (FACT_WORLD's tree_rev), for a window with no tree of its own. */
void
Editor_AllocAdoptTreeRev(const char* rev);

/** The content tree's own revision (meta.ini's rev_name, or as adopted);
 *  NULL when not known. */
const char*
Editor_AllocTreeRev(void);

/** The editor server's tree: when no revision is known yet (the tree's
 *  meta.ini was written after the server opened it), read it from
 *  `content_dir`'s meta.ini, so the tree's table keys (`table:<rev>/<ns>`)
 *  can be named. Known already: nothing changes. */
void
Editor_AllocLearnTreeRev(const char* content_dir);

/** The world whose id tables a new name goes to (pack/<world>/<ns>.pack):
 *  the active world, else the pack revconfig's name (a labelled revision with
 *  no folder: osrs243), else the tree's own revision; NULL when none is
 *  known. */
const char*
Editor_AllocTableWorld(void);

/** The kind Editor_AllocSetActiveWorld found (TREE before it ran, and for no
 *  content tree). */
enum Editor_AllocWorldKind
Editor_AllocActiveWorldKind(void);

/** "tree", "own", "frozen", "unmade": for a status line or the agent API. */
const char*
Editor_AllocWorldKindName(enum Editor_AllocWorldKind kind);

/** 1 when `name` is a labelled revision (tools/pack_revconfig_init.py
 *  is_labelled, ^osrs[0-9]+$): osrs1, osrs243; not torirs, osrs_kronos. */
int
Editor_AllocIsLabelledRevision(const char* name);

/** 1 when `name` may be a world's: tools/revconfig_new.py check_name's rule
 *  (EDITOR_WORLD_NAME_LEN_MIN to _MAX of a-z, 0-9 and _, starting with a
 *  letter; not osrs<number>, a Windows device name or a folder name the tree
 *  already uses), less its "taken" test, which is for a NEW name: a world
 *  being served is its own folder. 0 with the tool's reason in `why`
 *  ("41 characters: a name is 2 to 40"). */
int
Editor_AllocWorldNameCheck(
    const char* name,
    char* why,
    size_t why_size);

/** The active world of `content_dir`: its kind, `label` the pack revconfig's
 *  name ("torirs_extras", "osrs243"; "" for the tree), and `world` the folder
 *  name the editor writes to (Editor_AllocActiveWorld's rule: OWN, and FROZEN
 *  with a folder; "" otherwise). `world_size` holds any world's name (over
 *  EDITOR_WORLD_NAME_LEN_MAX). A name Editor_AllocWorldNameCheck refuses is
 *  UNMADE: served under no name rather than under a cut one. */
enum Editor_AllocWorldKind
Editor_AllocWorld(
    const char* content_dir,
    char* world,
    size_t world_size,
    char* label,
    size_t label_size);

/** Editor_AllocWorld, and one sentence for a boot log saying which world is
 *  served, whether it is writable, and where saves go (for UNMADE: which
 *  file is missing). */
enum Editor_AllocWorldKind
Editor_AllocWorldDescribe(
    const char* content_dir,
    char* out,
    size_t out_size);

#endif

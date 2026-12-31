#ifndef DEVSTORE_DEVSTORE_H
#define DEVSTORE_DEVSTORE_H

/*
 * The development store: how a map-editor session keeps the builds of its
 * world, so that a Submit costs what the CHANGE costs and not what the world
 * costs. This header is the one contract between the store and packers
 * (src/devstore, src/torirspack, 3rd/rscache) and the editor server, the game
 * server and the clients that read what the store holds. The design is the
 * map editor design document's "Proposed: a development store for worlds".
 *
 * ## Words
 *
 *   base        A read-only build of a REVISION, shared by every world on it
 *               and every session: the client half is the revision's own
 *               cache (cache.osrs243) as it is; the server half (the
 *               revision's compiled scripts and gathered records) is built
 *               once per base key into <repo>/build/devstore/base/<key>/.
 *   generation  One build of a world in one session: the base, plus only the
 *               groups the world (and its edits) changed. Numbered 1, 2, ...
 *               per session. Written once, never modified after it is
 *               published (copy-on-write: a new generation is a new manifest
 *               and the new bytes, beside the old ones).
 *   half        The client cache or the server cache of a generation.
 *   delta       What a generation changed against its parent, in the terms
 *               the game server and the clients apply (records, scripts,
 *               squares, spawns, groups), so nothing ever diffs two caches.
 *   materialize Writing the ordinary packed pair (main_file_cache.dat2 +
 *               idx files) of a generation: byte-identical to a from-nothing
 *               `torirspack build --exact` of the same content. Only Publish
 *               and the verifier do it; nothing on the Submit path does.
 *
 * ## Where things are (a session folder S = build/sessions/<world>[@<hash>])
 *
 *   S/devstore/gen/<n>/client/      the generation's client half: a cache
 *                                   DIRECTORY that holds no main_file_cache.*
 *                                   but a DEVSTORE_OVERLAY_FILE (below) and
 *                                   the side files a pair's client folder
 *                                   holds (pack.stamp).
 *   S/devstore/gen/<n>/server/      the server half, the same way.
 *   S/devstore/gen/<n>/delta        the delta against the parent (text, below).
 *   S/devstore/gen/<n>/verify       the verifier's verdict, once it has run
 *                                   (absent until then; text, below).
 *   S/devstore/current              the newest published generation: one
 *                                   line, its number. Replaced by rename.
 *   S/devstore/blobs.pack           the generations' own group bytes,
 *                                   append-only: a byte once published is
 *                                   never rewritten.
 *   S/devstore/state/               the build service's resident state, kept
 *                                   between runs so an open is not a rebuild.
 *
 * A generation folder appears whole or not at all: it is written as
 * gen/<n>.tmp/ and renamed, and `current` is renamed into place after it. A
 * crash at any point (a killed service included) leaves the previous
 * generation as it was and readable.
 *
 * The side files of a half's folder are a pair's, same names, same bytes:
 * client/ holds pack.stamp and xteas.json (when the world has map keys);
 * server/ holds none (its stamp, names, fields, client_ids and engine_ids are
 * groups of the cache, read through the reader as before). A generation is
 * checked by the verifier, never by walking its inputs: it has no inputs.stat,
 * and its server `inputs` group is not a freshness record (a build that moved
 * no script carries the previous generation's unchanged instead of walking
 * the tree; one that moved a script writes it afresh, as its script reuse
 * needs). Nothing may check a generation against that group.
 *
 * The scripts manifest (sscompile's pack.manifest: 57k `script` rows, 3.4k
 * `unit` rows, 4.6 MB on osrs243), which a pair carries as file 1 of the
 * `inputs` group and the debugger reads to tell whether a source matches the
 * build, is in a generation's server half as an index of its own,
 * DEVSTORE_SCRIPTS_MANIFEST_INDEX, which only generations have: group 0 holds
 * the manifest's head rows (`torirs-script-pack`, `config`, `generation`,
 * `output`, `root`, `input`), and one group per compile unit holds that unit's
 * `unit` row and its `script` rows, the group named by the unit's path (the
 * reference table's name hash). A build rewrites the groups of the units it
 * recompiled and nothing else. Read it with DevStore_ScriptsManifestUnit (one
 * unit's rows: what "does this file match the build" needs) or
 * DevStore_ScriptsManifestText (the whole text, byte for byte what sscompile
 * wrote and a pair's `inputs` file 1 holds); materialize writes that text into
 * the `inputs` group where a pair has it, and writes no index
 * DEVSTORE_SCRIPTS_MANIFEST_INDEX.
 *
 * Keeping generations. Every gen/<k>/ (its delta included) is kept while any
 * later generation exists, so a consumer still running generation n while
 * n+1..m were published composes delta(n+1..m) itself: the sorted union of
 * the deltas, restart when any of them says restart. Pruning old generations
 * and compacting blobs.pack happen only when the service opens (never on the
 * Submit path), and never at or above the floor the editor server gives it
 * (`serve --floor <n>`: the lowest generation any game server or play client
 * of the session runs).
 *
 * ## Reading a generation: through the dat2 reader you already call
 *
 * A generation's half is opened with the ordinary reader,
 * RSCache_Dat2DiskNewReadOnlyFromDirectory (or any NewFromDirectory form) on
 * the half's directory. The reader finds DEVSTORE_OVERLAY_FILE there and reads
 * every (index, group) from the generation's bytes when it has them and from
 * the base otherwise; reference tables (index 255) are groups like any other,
 * so CRCs, versions and the JS5 master index come out as they would of the
 * materialized pair. Nothing that reads through the RSCache_Dat2Disk API has
 * to change.
 *
 * What DOES have to change is code that looks at the files of a cache folder
 * itself: a probe for main_file_cache.dat2 / .idxN, a stat of them as a
 * freshness stamp, an fopen of the dat2. Those ask instead:
 *
 *   DevStore_IsCacheDir(dir)        "is there a cache here" (plain or
 *                                   generation);
 *   DevStore_HasTable(dir, index)   "does it have index N" (idxN present);
 *   a generation never changes, so a stamp of its folder is its number.
 *
 * ## Building: the service
 *
 * The build service is a long-lived process per session, started and owned
 * by the editor server:
 *
 *   torirspack serve --repo <root> --content <osrs-content dir> --world <w>
 *                    --session <S> --cache-base <revision cache dir>
 *                    [--floor <n>]
 *
 * It keeps the compiler's and the packer's state in memory between builds.
 * The editor server writes requests to its stdin and reads its stdout:
 * zero or more progress lines `line <text>`, then one answer. Requests and
 * answers are text blocks ending in a line `end`; DevStore_RequestEncode /
 * DevStore_AnswerDecode below are the editor server's half of that and the
 * service uses the twins. The same build runs one-shot from the command line:
 *
 *   torirspack gen <the serve options> [--scope scripts] [--catch-up]
 *                  [--changed <path>]...      prints the answer block
 *   torirspack materialize --session <S> --generation <n> --out <dir>
 *   torirspack verify --session <S> --generation <n> [the serve options]
 *
 * The service TRUSTS the changed list: it reads, compiles and packs only what
 * the list (and what depends on it) names. The catch-up is the one exception,
 * asked for by DEVSTORE_REQUEST_CATCH_UP: the service compares the world's
 * inputs with the stamps it kept for the current generation (a walk of the
 * world) and adds what moved. The editor server asks for it with the first
 * request after an open, and on any later request when its watcher lost
 * events; the store's stamps are the only stamps. The verifier is what keeps
 * the trust honest (DEVSTORE_VERIFY_*).
 *
 * This header is plain C99 with no dependency beyond libc: the editor server,
 * the game server, the web client and the tests include it alike.
 */

#include <stddef.h>
#include <stdint.h>

/* ---- names on disk ------------------------------------------------------ */

#define DEVSTORE_DIR "devstore"
#define DEVSTORE_GEN_DIR "gen"
#define DEVSTORE_CURRENT_FILE "current"
#define DEVSTORE_BLOBS_FILE "blobs.pack"
#define DEVSTORE_DELTA_FILE "delta"
#define DEVSTORE_VERIFY_FILE "verify"
/** In a generation half's folder, in place of main_file_cache.*. */
#define DEVSTORE_OVERLAY_FILE "devstore.overlay"
/** Where shared bases live, under the repository's build folder. */
#define DEVSTORE_BASE_DIR "build/devstore/base"

/** 0 is "no generation" everywhere a generation number is passed. */
#define DEVSTORE_GEN_NONE 0u

enum DevStore_Half
{
    DEVSTORE_HALF_CLIENT = 0,
    DEVSTORE_HALF_SERVER = 1,
};

/* ---- the overlay file (DEVSTORE_OVERLAY_FILE), for reference ----------------
 *
 * Read only by 3rd/rscache's dat2 reader; written only by the store. All
 * integers little-endian.
 *
 *   u8[4]  "DSOV"
 *   u32    version (DEVSTORE_OVERLAY_VERSION)
 *   u32    generation
 *   u32    base path length, then the path: the base half's directory, a
 *          plain dat2 cache (relative paths are relative to this file's
 *          folder)
 *   u32    blobs path length, then the path (relative likewise)
 *   u64    blobs bytes this generation may read (everything it names lies
 *          below; what a later generation appended is not its)
 *   u32    flags: 1 = a group's last sector names the sector after it as its
 *          next (a server output's layout), clear = it names 0 (a client's)
 *   u32    table count, then that many u8 index ids: the order in which a
 *          materialize writes the half's indexes (the order its from-nothing
 *          build writes them, so the dat2 comes out byte-identical)
 *   u32    entry count, then per entry, ascending by (index, group):
 *            u8  index (0..36, or 255 for a reference table)
 *            u8  kind  (1: the group's bytes are in blobs; 2: the group is
 *                       ABSENT in this generation though the base has it)
 *            u16 reserved, 0
 *            u32 group
 *            u64 offset into blobs (kind 1)
 *            u32 size (kind 1: the exact idx-record bytes, the JS5
 *                container and its version trailer, as
 *                RSCache_Dat2DiskArchiveNewLoadRaw returns them)
 *            u32 reserved, 0
 *   u32    crc32 of every byte above
 */
#define DEVSTORE_OVERLAY_MAGIC "DSOV"
#define DEVSTORE_OVERLAY_VERSION 1u

/* ---- opening a generation for reading ----------------------------------- */

/**
 * The newest published generation of session folder `session_dir`
 * (S/devstore/current), or DEVSTORE_GEN_NONE when the session has none yet.
 */
uint32_t
DevStore_Current(const char* session_dir);

/**
 * The directory of generation `generation`'s `half` under `session_dir`, for
 * RSCache_Dat2DiskNew*FromDirectory, TORIRSSERVER_CACHE /
 * TORIRSSERVER_SERVER_CACHE, js5_server, the control link's reload. Returns
 * 1, or 0 when it does not fit `out_size` (asserted not to happen with a
 * PATH_MAX buffer). Does not check that it exists.
 */
int
DevStore_HalfDir(
    const char* session_dir,
    uint32_t generation,
    enum DevStore_Half half,
    char* out,
    size_t out_size);

/** S/devstore/gen/<n> itself (the delta and the verdict are in it). */
int
DevStore_GenDir(
    const char* session_dir,
    uint32_t generation,
    char* out,
    size_t out_size);

/** 1 when `dir` holds a cache: main_file_cache.dat2, or a generation's
 *  DEVSTORE_OVERLAY_FILE. What every "is there a cache here" probe asks. */
int
DevStore_IsCacheDir(const char* dir);

/** 1 when the cache in `dir` (either kind) has index `index` (0..36, or
 *  255): what a probe for main_file_cache.idxN asks. */
int
DevStore_HasTable(
    const char* dir,
    int index);

/** The generation number of the half in `dir`, or DEVSTORE_GEN_NONE for a
 *  plain dat2 cache (or none). A generation never changes, so this is a
 *  complete freshness stamp for one. */
uint32_t
DevStore_DirGeneration(const char* dir);

/* ---- the scripts manifest of a generation -------------------------------- */

/** The server half's index holding the scripts manifest, in a generation
 *  only (above every index a server revconfig uses: 2, 32, 33, 34). */
#define DEVSTORE_SCRIPTS_MANIFEST_INDEX 35

/**
 * The rows of compile unit `unit_path` (as its `unit` row names it) in the
 * scripts manifest of the generation server half in `server_dir`: its `unit`
 * row then its `script` rows, `\n`-ended, server:content's. 1, 0 when the manifest has
 * no such unit, -1 when the half has no manifest or it does not read.
 * Reads one group. (devstore_read.c: links rscache.)
 */
int
DevStore_ScriptsManifestUnit(
    const char* server_dir,
    const char* unit_path,
    char** out_text,
    size_t* out_size);

/** The whole manifest text of the generation server half in `server_dir`,
 *  byte for byte sscompile's; server:content's. 1, or 0 when there is none. Reads
 *  every unit's group: for materialize and a debugger's first load, never
 *  for a Submit. (devstore_read.c) */
int
DevStore_ScriptsManifestText(
    const char* server_dir,
    char** out_text,
    size_t* out_size);

/* ---- the delta ----------------------------------------------------------- */

enum DevStore_Change
{
    DEVSTORE_ADDED = 'a',
    DEVSTORE_CHANGED = 'c',
    DEVSTORE_REMOVED = 'r',
};

/** A group of a half's cache (index 0..36; reference tables are not listed:
 *  every index with a listed group has a new one). */
struct DevStore_DeltaGroup
{
    int index;
    int group;
    char change;
};

/**
 * A config record. In `client_records`: a record of the client cache's config
 * index (2) whose encoding changed, `type` its config group (npc 9, loc 6,
 * obj 10, ...). In `server_records`: a record of the server cache's index 2
 * (its server section, its client section, or both), `type` likewise; the
 * type's `[default]` record is id 0x00FFFFFF (TORIRSPACK_DEFAULT_RECORD).
 */
struct DevStore_DeltaRecord
{
    int type;
    int id;
    char change;
    /** server_records only: the record's name when it was added or its name
     *  changed (so a live symbol table needs no second read); NULL
     *  otherwise, and always NULL in client_records. */
    char* name;
};

/** A server script: its id in the scripts index and its name
 *  (`[opnpc1,hans]`; for a removed one, the name it had). */
struct DevStore_DeltaScript
{
    int id;
    char change;
    char* name;
};

/** A map square, by square coordinates (x >> 6, z >> 6). */
struct DevStore_DeltaSquare
{
    int x;
    int z;
};

/**
 * What generation `generation` changed against `parent`. Every list is sorted
 * and has no repeats. A generation that changed nothing is never made (the
 * build answers DEVSTORE_NO_CHANGE), so a delta lists at least one group.
 *
 * `client_groups` / `server_groups` are COMPLETE: every group of either half
 * whose bytes differ from the parent's is listed, whatever it is. The lists
 * after them say what those groups mean, for the consumers that load by
 * meaning:
 *
 *   client_records   records inside changed client config groups
 *   server_records   records of the server cache's index 2
 *   scripts          the server's scripts (the `scripts` group's info file is
 *                    in server_groups when the script count changed)
 *   squares          map squares whose client groups (terrain, locs) changed
 *   spawn_squares    map squares whose spawn list changed
 *   restart          one sentence per change the running world cannot take
 *                    live by its nature (a register, a server-only name
 *                    table, the names revision, a kind no reload takes):
 *                    when non-empty the world must restart on the
 *                    generation, and nothing of it may be applied live.
 */
struct DevStore_Delta
{
    uint32_t generation;
    uint32_t parent;

    int client_group_count;
    struct DevStore_DeltaGroup* client_groups;
    int server_group_count;
    struct DevStore_DeltaGroup* server_groups;

    int client_record_count;
    struct DevStore_DeltaRecord* client_records;
    int server_record_count;
    struct DevStore_DeltaRecord* server_records;

    int script_count;
    struct DevStore_DeltaScript* scripts;

    int square_count;
    struct DevStore_DeltaSquare* squares;
    int spawn_square_count;
    struct DevStore_DeltaSquare* spawn_squares;

    int restart_count;
    char** restart;
};

/*
 * The delta's text (S/devstore/gen/<n>/delta, and the same bytes anywhere a
 * delta travels): one record per line, `\n` endings, fields split by one
 * space, lines in this order and sorted within each kind:
 *
 *   devstore-delta 1
 *   generation <n>
 *   parent <n>                     (0 for a session's first generation: then
 *                                   every list is relative to the base)
 *   client-group <index> <group> <a|c|r>
 *   server-group <index> <group> <a|c|r>
 *   client-record <type> <id> <a|c|r>
 *   server-record <type> <id> <a|c|r> [<name>]
 *                                  (the name, the rest of the line, on an
 *                                   added record and on one whose name
 *                                   changed)
 *   script <id> <a|c|r> <name>     (the name is the rest of the line)
 *   square <x> <z>
 *   spawns <x> <z>
 *   restart <sentence>             (the rest of the line)
 *   end
 *
 * A reader refuses a file without its `end` (a delta is published before the
 * generation folder is renamed, so a reader never sees one cut short; the
 * check is for a corrupt disk) and any line it does not know.
 */
#define DEVSTORE_DELTA_HEADER "devstore-delta 1"

/** Read generation `generation`'s delta under `session_dir`. 1, or 0 with
 *  why in `why`. Free with DevStore_DeltaFree. */
int
DevStore_DeltaLoad(
    const char* session_dir,
    uint32_t generation,
    struct DevStore_Delta* out,
    char* why,
    size_t why_size);

/** Parse a delta's text. 1, or 0 with why in `why`; `*out` owns nothing on 0. */
int
DevStore_DeltaDecode(
    const char* text,
    size_t size,
    struct DevStore_Delta* out,
    char* why,
    size_t why_size);

/** A delta's text, server:content's, `*out_size` bytes (no terminator counted; one
 *  is written). */
char*
DevStore_DeltaEncode(
    const struct DevStore_Delta* delta,
    size_t* out_size);

/** 1 when the delta lists nothing at all. */
int
DevStore_DeltaEmpty(const struct DevStore_Delta* delta);

void
DevStore_DeltaFree(struct DevStore_Delta* delta);

/* ---- the build: request and answer --------------------------------------- */

enum DevStore_Scope
{
    /** Everything the changed list touches. */
    DEVSTORE_SCOPE_EVERYTHING = 0,
    /** Scripts only: the changed list's rs2 files; any other file in the
     *  list is left for a later build of everything: it is not built and the
     *  answer has a row `unbuilt <path>` for it, the path exactly as sent,
     *  which the editor server keeps in its changed set for the next build. */
    DEVSTORE_SCOPE_SCRIPTS = 1,
};

/** The list may be incomplete (files changed while no editor server ran, or
 *  the watcher lost events): compare the world's inputs with the current
 *  generation's stamps first. Any request may carry it; it costs a walk of
 *  the world, so it is for an open and for a watcher that lost events. */
#define DEVSTORE_REQUEST_CATCH_UP 1u
/** Build from the base, ignoring every earlier generation of the session
 *  (the first build of a session folder, or a request to start over). */
#define DEVSTORE_REQUEST_FROM_BASE 2u
#define DEVSTORE_REQUEST_FLAGS_KNOWN 3u

/**
 * One build. `changed` are paths relative to the content root (the folder
 * holding pack/, configs/, server/: OSRS-Content/osrs-content), '/'-separated,
 * of every content file saved, created or deleted since generation `since`
 * (a deleted file is listed like any other; the service finds it gone).
 * `since` must be the service's current generation (DevStore_Current); a
 * request against another is answered DEVSTORE_FAILED "the changed list is
 * against generation <n>, the session is at <m>" and builds nothing, because
 * a list against an older generation would silently drop what came between.
 */
struct DevStore_Request
{
    /** The asker's own number, echoed in the answer. */
    uint32_t id;
    enum DevStore_Scope scope;
    uint32_t flags;
    uint32_t since;
    int changed_count;
    const char* const* changed;
};

enum DevStore_Outcome
{
    /** A new generation is published: `generation`, its delta on disk. */
    DEVSTORE_BUILT = 1,
    /** Nothing either half holds differs from `generation` (the current
     *  one); no generation was made. */
    DEVSTORE_NO_CHANGE = 2,
    /** A compile, pack or write failed. Nothing was published; the session
     *  is at `generation` (the current one) as before. `message` is the first
     *  diagnostic in one sentence; `rows` the rest. */
    DEVSTORE_FAILED = 3,
    /** A cancel arrived before the build published: nothing was published,
     *  the resident state is as it was before the request. */
    DEVSTORE_CANCELLED = 4,
};

/** Named step times of one build, in milliseconds. */
enum DevStore_Step
{
    DEVSTORE_STEP_CATCH_UP = 0,
    DEVSTORE_STEP_COMPILE,
    DEVSTORE_STEP_CLIENT,
    DEVSTORE_STEP_SERVER,
    DEVSTORE_STEP_PUBLISH,
    DEVSTORE_STEP_COUNT,
};

/**
 * The answer names generations, never folders: a consumer finds a
 * generation's halves with DevStore_HalfDir and its delta with
 * DevStore_DeltaLoad.
 */
struct DevStore_Answer
{
    uint32_t id;
    enum DevStore_Outcome outcome;
    /** BUILT: the new generation; otherwise the current one (0: none). */
    uint32_t generation;
    /** BUILT: the generation it was built on (0: the base). */
    uint32_t parent;
    /** Wall time of the whole build, and per step. */
    uint32_t total_ms;
    uint32_t step_ms[DEVSTORE_STEP_COUNT];
    /** One sentence: what was built, or why nothing was. */
    char message[512];
    /** The failure's further lines, or (scripts scope) the unbuilt files. */
    int row_count;
    char** rows;
};

void
DevStore_AnswerFree(struct DevStore_Answer* answer);

/*
 * The service's stdin/stdout (`torirspack serve`):
 *
 *   request:  devstore-request 1
 *             id <u32>
 *             scope everything|scripts
 *             flags <u32>
 *             since <u32>
 *             changed <path>          (0 or more; the path is the rest of the line)
 *             end
 *   cancel:   devstore-cancel 1
 *             id <u32>                (the request to cancel)
 *             end
 *   progress: line <text>             (0 or more, before the answer)
 *   answer:   devstore-answer 1
 *             id <u32>
 *             outcome built|no-change|failed|cancelled
 *             generation <u32>
 *             parent <u32>
 *             ms <total> <catch-up> <compile> <client> <server> <publish>
 *             message <sentence>
 *             row <text>              (0 or more)
 *             end
 *
 * A request's text is DevStore_RequestEncode's; DevStore_AnswerDecode reads
 * an answer block from `devstore-answer 1` to `end` inclusive. The service
 * handles one request at a time, in order, and exits at end of input.
 *
 * A cancel may be written at any time. For the request in flight it stops
 * the build at its next step boundary, before anything is published, and
 * that request is answered `cancelled`; once the build has published, the
 * cancel is too late and the answer is `built`. A cancel for a request not
 * yet read drops it (answered `cancelled`); for an id the service never saw
 * it is ignored. Killing the service also leaves the previous generation
 * whole, but costs the resident state: the next start reloads it.
 */
#define DEVSTORE_REQUEST_HEADER "devstore-request 1"
#define DEVSTORE_CANCEL_HEADER "devstore-cancel 1"
#define DEVSTORE_ANSWER_HEADER "devstore-answer 1"

char*
DevStore_RequestEncode(
    const struct DevStore_Request* request,
    size_t* out_size);

/** Decode a request block. The paths point into an allocation `*out_storage`
 *  the caller frees (server:content's) after it is done with `*out`. 1, or 0 with why. */
int
DevStore_RequestDecode(
    const char* text,
    size_t size,
    struct DevStore_Request* out,
    void** out_storage,
    char* why,
    size_t why_size);

/** A cancel block for request `id`, server:content's. */
char*
DevStore_CancelEncode(
    uint32_t id,
    size_t* out_size);

char*
DevStore_AnswerEncode(
    const struct DevStore_Answer* answer,
    size_t* out_size);

int
DevStore_AnswerDecode(
    const char* text,
    size_t size,
    struct DevStore_Answer* out,
    char* why,
    size_t why_size);

/* ---- the verifier --------------------------------------------------------
 *
 * In the background, never on the Submit path, the verifier builds the
 * generation's content from nothing (`torirspack build --exact` into a
 * scratch folder), materializes the generation beside it and compares the
 * two byte for byte, then writes S/devstore/gen/<n>/verify:
 *
 *   devstore-verify 1
 *   generation <n>
 *   verdict ok|mismatch|failed
 *   ms <u32>
 *   row <text>          (mismatch: one per differing group, at most 64, then
 *                        `row ... and <k> more`; failed: why)
 *   end
 *
 * A mismatch means a changed list omitted a file (or the incremental build has
 * a bug): the Live panel shows it, the log says it, and the test fails.
 */
#define DEVSTORE_VERIFY_HEADER "devstore-verify 1"

enum DevStore_Verdict
{
    /** No verdict yet (the file is absent). */
    DEVSTORE_VERIFY_PENDING = 0,
    DEVSTORE_VERIFY_OK = 1,
    DEVSTORE_VERIFY_MISMATCH = 2,
    /** The verifier itself could not run (the from-nothing build failed). */
    DEVSTORE_VERIFY_FAILED = 3,
};

/** Generation `generation`'s verdict; the first row (or "") in `first_row`. */
enum DevStore_Verdict
DevStore_VerifyLoad(
    const char* session_dir,
    uint32_t generation,
    char* first_row,
    size_t first_row_size);

#endif

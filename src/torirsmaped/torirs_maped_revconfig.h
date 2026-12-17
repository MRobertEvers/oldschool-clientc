#ifndef SRC_TORIRSMAPED_TORIRS_MAPED_REVCONFIG_H
#define SRC_TORIRSMAPED_TORIRS_MAPED_REVCONFIG_H

/*
 * Revconfig management (design "The revconfig model": "New and New from",
 * "Opening a revconfig", "What replaces lanes"): the editor server's half of
 * File > New revconfig, New revconfig from, Open revconfig's states, and the
 * Changes panel.
 *
 * The editor server is the authority on everything here; the window only
 * asks:
 *
 *   - NAME: may this name be a new revconfig's? Editor_AllocWorldNameCheck
 *     (the shape: tools/revconfig_new.py check_name's rule, held to it by the
 *     one table both tests read, tools/revconfig_name_cases.txt) plus "taken":
 *     a folder of that name, compared without case, anywhere a revconfig's
 *     folders go in the content tree, or under revconfig/ in the repository.
 *   - JOB: New and New from are carried out by tools/revconfig_new.py, run by
 *     the editor server as a child process (the design: "The editor server runs
 *     it as a job"). So the server needs a Python 3 where it runs; the tree's
 *     builds already do (the world generator and every pack check are Python).
 *     A preview is the same tool with --dry-run.
 *   - STATES: every revconfig of the tree with its state for Open revconfig:
 *     open here, held by another session (its pid), built (the newest pair's
 *     time) or not built.
 *   - CHANGES: what the open revconfig has changed against git HEAD, in the
 *     content tree and in the repository's revconfig/<name>/ (`git status`;
 *     the server needs git where it runs, and says so when it has none).
 *   - DISCARD: put one changed file back as git HEAD has it (the Changes
 *     panel's Discard; the editor runs no git write: no commit, no stage).
 *
 * Every request answers at once (a job or a status runs on in a child
 * process; the window asks again to follow it): the window never waits.
 *
 * Wire numbers: REQ 25..29, FACT 143..147, capability 1 << 18 (the block
 * this package was given).
 */

#include <stdint.h>

#include "editor/editor_worldfile.h"

struct ToriRSMapEdBuf;
struct ToriRSMapEdReader;

enum
{
    /** string name -> FACT_REVCONFIG_NAME. */
    TORIRSMAPED_REQ_REVCONFIG_NAME = 25,
    /** u32 op, string name, string base -> FACT_REVCONFIG_JOB. */
    TORIRSMAPED_REQ_REVCONFIG_JOB = 26,
    /** (empty) -> FACT_REVCONFIG_STATES. */
    TORIRSMAPED_REQ_REVCONFIG_STATES = 27,
    /** u32 refresh -> FACT_REVCONFIG_CHANGES. */
    TORIRSMAPED_REQ_REVCONFIG_CHANGES = 28,
    /** u32 repo, string path -> FACT_REVCONFIG_DISCARD. */
    TORIRSMAPED_REQ_REVCONFIG_DISCARD = 29,

    TORIRSMAPED_FACT_REVCONFIG_NAME = 143,
    TORIRSMAPED_FACT_REVCONFIG_JOB = 144,
    TORIRSMAPED_FACT_REVCONFIG_STATES = 145,
    TORIRSMAPED_FACT_REVCONFIG_CHANGES = 146,
    TORIRSMAPED_FACT_REVCONFIG_DISCARD = 147,

    /** The five requests above. */
    TORIRSMAPED_CAP_REVCONFIG_MANAGE = 1 << 18,
};

enum
{
    TORIRSMAPED_RC_NAME_MAX = 64,
    TORIRSMAPED_RC_REASON_MAX = 256,
    TORIRSMAPED_RC_SUMMARY_MAX = 512,
    TORIRSMAPED_RC_TAIL_MAX = 1024,
    TORIRSMAPED_RC_STATES_MAX = 64,
    TORIRSMAPED_RC_PATH_MAX = 256,
    TORIRSMAPED_RC_CHANGES_MAX = 400,
};

/* ---- NAME ---------------------------------------------------------------- */

struct ToriRSMapEdRcName
{
    /** 1 the name may be a new revconfig's; 0 refused, `reason` says why. */
    uint32_t ok;
    char name[TORIRSMAPED_RC_NAME_MAX];
    char reason[TORIRSMAPED_RC_REASON_MAX];
};

/* ---- JOB ------------------------------------------------------------------ */

enum ToriRSMapEdRcJobOp
{
    /** Only report the job there is. */
    TORIRSMAPED_RC_JOB_POLL = 0,
    /** New: `base` is the revision (osrs243). */
    TORIRSMAPED_RC_JOB_NEW = 1,
    /** New from: `base` is the source revconfig. */
    TORIRSMAPED_RC_JOB_NEW_FROM = 2,
    /** The two above with --dry-run: nothing is written. */
    TORIRSMAPED_RC_JOB_PREVIEW_NEW = 3,
    TORIRSMAPED_RC_JOB_PREVIEW_NEW_FROM = 4,
};

enum ToriRSMapEdRcJobState
{
    TORIRSMAPED_RC_JOB_IDLE = 0,
    TORIRSMAPED_RC_JOB_RUNNING = 1,
    TORIRSMAPED_RC_JOB_DONE = 2,
    TORIRSMAPED_RC_JOB_FAILED = 3,
};

struct ToriRSMapEdRcJobRequest
{
    uint32_t op;
    char name[TORIRSMAPED_RC_NAME_MAX];
    char base[TORIRSMAPED_RC_NAME_MAX];
};

struct ToriRSMapEdRcJob
{
    /** Counts up per job the server started (0: none yet). */
    uint32_t id;
    uint32_t op;
    uint32_t state;
    uint32_t elapsed_ms;
    char name[TORIRSMAPED_RC_NAME_MAX];
    char base[TORIRSMAPED_RC_NAME_MAX];
    /** One sentence: what was (or would be) made, or why it failed. */
    char summary[TORIRSMAPED_RC_SUMMARY_MAX];
    /** The tool's last lines, newest last. */
    char tail[TORIRSMAPED_RC_TAIL_MAX];
};

/* ---- STATES --------------------------------------------------------------- */

enum ToriRSMapEdRcOpenState
{
    TORIRSMAPED_RC_OPEN_HERE = 0,
    /** Another live editor session holds it: `pid` is its torirsmaped. */
    TORIRSMAPED_RC_OPEN_ELSEWHERE = 1,
    /** No session folder holds a generation of it in this repository. */
    TORIRSMAPED_RC_NOT_BUILT = 2,
    /** `built_unix` is the newest generation's time (the store's current). */
    TORIRSMAPED_RC_BUILT = 3,
    /** A session is open on it and building its first pair (no game server
     *  yet): this server's own when `pid` is 0, else the session of `pid`.
     *  A window from before the state reads it as NOT_BUILT. */
    TORIRSMAPED_RC_BUILDING = 4,
};

struct ToriRSMapEdRcState
{
    char name[TORIRSMAPED_RC_NAME_MAX];
    /** editor_alloc.h's EDITOR_ALLOC_WORLD_OWN, or _FROZEN (a labelled
     *  revision: its client side opens read-only). */
    uint32_t kind;
    char revision[TORIRSMAPED_RC_NAME_MAX];
    uint32_t state;
    int32_t pid;
    int64_t built_unix;
    /** 1 when revconfig/<name>/client_revconfig_<name>.ini exists (without
     *  it the editor cannot open it). */
    uint32_t client_revconfig;
};

struct ToriRSMapEdRcStates
{
    /** The tree's own revision (meta.ini [cache] rev_name): the one revision
     *  the world generator builds a New revconfig over. */
    char tree_revision[TORIRSMAPED_RC_NAME_MAX];
    /** The revconfig this server serves ("" none). */
    char open[TORIRSMAPED_RC_NAME_MAX];
    uint32_t count;
    struct ToriRSMapEdRcState rows[TORIRSMAPED_RC_STATES_MAX];
};

/* ---- CHANGES and DISCARD -------------------------------------------------- */

enum ToriRSMapEdRcChangesState
{
    /** Nothing asked yet. */
    TORIRSMAPED_RC_CHANGES_NONE = 0,
    TORIRSMAPED_RC_CHANGES_COMPUTING = 1,
    TORIRSMAPED_RC_CHANGES_READY = 2,
    /** No git, or the tree is not a git checkout: `note` says which. */
    TORIRSMAPED_RC_CHANGES_UNAVAILABLE = 3,
};

/** Where a changed file belongs (the Changes panel's groups, in order). */
enum ToriRSMapEdRcGroup
{
    TORIRSMAPED_RC_GROUP_MAPS = 0,
    TORIRSMAPED_RC_GROUP_SPAWNS,
    TORIRSMAPED_RC_GROUP_CONFIGS,
    TORIRSMAPED_RC_GROUP_SCRIPTS,
    TORIRSMAPED_RC_GROUP_PACK,
    TORIRSMAPED_RC_GROUP_OTHER,
    TORIRSMAPED_RC_GROUP_COUNT,
};

enum
{
    /** The content tree (paths relative to it). */
    TORIRSMAPED_RC_REPO_CONTENT = 0,
    /** This repository (paths relative to its root: revconfig/<name>/...). */
    TORIRSMAPED_RC_REPO_MAIN = 1,
};

struct ToriRSMapEdRcChange
{
    uint32_t repo;
    uint32_t group;
    /** `git status --porcelain`'s two letters: " M", "??", " D", "A ". */
    char code[4];
    /** 1 when saved after the newest pair was built: Submit has not had it. */
    uint32_t unsubmitted;
    char path[TORIRSMAPED_RC_PATH_MAX];
};

struct ToriRSMapEdRcChanges
{
    uint32_t state;
    char world[TORIRSMAPED_RC_NAME_MAX];
    char note[TORIRSMAPED_RC_REASON_MAX];
    /** When the rows were read (unix seconds). */
    int64_t read_unix;
    /** Rows past TORIRSMAPED_RC_CHANGES_MAX, not sent. */
    uint32_t more;
    uint32_t count;
    struct ToriRSMapEdRcChange rows[TORIRSMAPED_RC_CHANGES_MAX];
};

struct ToriRSMapEdRcDiscard
{
    uint32_t ok;
    uint32_t repo;
    char path[TORIRSMAPED_RC_PATH_MAX];
    char reason[TORIRSMAPED_RC_REASON_MAX];
};

/* ---- the codec (torirs_maped_revconfig_codec.c: client and server) -------- */

const char*
ToriRSMapEdRc_GroupName(uint32_t group);

/** The group a changed file of revconfig `world` belongs to. */
uint32_t
ToriRSMapEdRc_GroupOf(
    uint32_t repo,
    const char* path);

/** 1 when content-relative `path` is in revconfig `world`'s place
 *  (editor_worldfile.h Editor_WorldFileInPlace, the one path rule), read
 *  against the tree's worlds `worlds`. */
int
ToriRSMapEdRc_PathIsWorlds(
    const char* path,
    const char* world,
    const struct Editor_WorldFileWorlds* worlds);

void
ToriRSMapEdRc_PutName(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdRcName* name);
int
ToriRSMapEdRc_GetName(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdRcName* out);

void
ToriRSMapEdRc_PutJobRequest(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdRcJobRequest* request);
int
ToriRSMapEdRc_GetJobRequest(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdRcJobRequest* out);

void
ToriRSMapEdRc_PutJob(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdRcJob* job);
int
ToriRSMapEdRc_GetJob(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdRcJob* out);

void
ToriRSMapEdRc_PutStates(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdRcStates* states);
int
ToriRSMapEdRc_GetStates(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdRcStates* out);

void
ToriRSMapEdRc_PutChanges(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdRcChanges* changes);
int
ToriRSMapEdRc_GetChanges(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdRcChanges* out);

void
ToriRSMapEdRc_PutDiscard(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdRcDiscard* discard);
int
ToriRSMapEdRc_GetDiscard(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdRcDiscard* out);

/** Parse `git status --porcelain=v1 -z` output (`text`, `length` bytes) of
 *  `repo` into `out`'s rows (appending), keeping only revconfig `world`'s own
 *  paths for the content tree (ToriRSMapEdRc_PathIsWorlds against `worlds`,
 *  the tree's worlds) and every path
 *  for the main repository (whose status the server asks for revconfig/<world>/
 *  only). Porcelain paths are the git checkout's, so `prefix` (where the tree
 *  sits in its checkout, "osrs-content/" for OSRS-Content; "" at the root) is
 *  taken off, and a path outside it is no row. Rows past the limit count in
 *  `out->more`. */
void
ToriRSMapEdRc_ParseStatus(
    const char* text,
    size_t length,
    uint32_t repo,
    const char* world,
    const struct Editor_WorldFileWorlds* worlds,
    const char* prefix,
    struct ToriRSMapEdRcChanges* out);

#endif

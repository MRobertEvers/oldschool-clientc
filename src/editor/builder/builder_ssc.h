#ifndef SRC_EDITOR_BUILDER_BUILDER_SSC_H
#define SRC_EDITOR_BUILDER_BUILDER_SSC_H

/**
 * The builders' compile check (design §11 "Validation"): every regeneration
 * runs the RuneScript compiler over the tree WITH the generated files in it,
 * and the errors that name those files are shown inline.
 *
 * The content tree is read-only to the editor, and the generated text is not
 * on disk until a save, so the compile runs against a STAGE: a private copy
 * of exactly the files the checked world's lists name (pack/<world>/
 * script.packsources, dbtable/varp/varbit.packsources beside it; the tree's
 * own revision is checked as a world, Builder_SscInit), with the generated
 * files written over it and listed. Nothing is walked. --out is the world's
 * build/scripts/<world> (RSCache_TreeBuildScripts) under the stage.
 * Both live under a work directory the caller names, which this module
 * refuses to put inside the content root: the work directory is the only
 * place it writes.
 *
 * The first stage copies ~40 MB; later ones re-copy only files whose size or
 * mtime moved, and drop files the tree no longer has. The compile is
 * incremental across runs (sscompile keeps <out>/ssc.state), so a re-check of
 * one edited unit answers in about a second.
 *
 *   BUILDER_SSC_COMPILE   compile into the work directory's out/ and report
 *                         errors (what the builder panel runs)
 *   BUILDER_SSC_DRY_RUN   sscompile --dry-run: which units are stale and
 *                         why; compiles nothing, so it reports no errors
 *
 * Native only: on the web and on Windows Builder_SscRun answers
 * BUILDER_SSC_UNSUPPORTED (the live editor's BuildRunner owns builds there,
 * MAPED_IMPLEMENTATION.md phase 4).
 *
 * AS A BUILD JOB (workbench 6.6, design section 9: Check runs on the server
 * pump as a BUILD job with progress lines, so the window never waits).
 * Builder_SscRun waits for the compiler, so no window calls it any
 * more: the editor server's TORIRSMAPED_BUILD_CHECK job runs `make -C src
 * maped-script-check` (src/maped/records.mk), whose tool
 * (builder_ssc_main.c) is this module in its own process -- Stage, the
 * unsaved documents the server put under <work>/puts written over the stage,
 * Run -- and prints what it found in the job's line stream:
 *
 *   check: staging what torirs's lists name under <work>/world_torirs
 *   check: staged (copied 3, dropped 0, kept 4180)
 *   check: 2 unsaved script(s) over the stage
 *   scripts/areas/area_lumbridge/torirs/hans.rs2:19: unknown command `mes2`
 *   check: 1 error(s), 0 warning(s), 0.6 s
 *
 * The diagnostics are Builder_SscFormatDiag's, the last line
 * Builder_SscFormatSummary's; a window reads them back with
 * Builder_SscTakeLine into a Builder_SscResult, as it arrives.
 */

#include <stddef.h>

#define BUILDER_SSC_PATH_MAX 1024
#define BUILDER_SSC_DIAGS_MAX 64
#define BUILDER_SSC_PUTS_MAX 16
#define BUILDER_SSC_PACKS_MAX 4

enum Builder_SscMode
{
    BUILDER_SSC_COMPILE = 0,
    BUILDER_SSC_DRY_RUN,
};

enum Builder_SscStatus
{
    /** sscompile ran and exited 0. */
    BUILDER_SSC_OK = 0,
    /** sscompile ran and exited non-zero: see the diagnostics. */
    BUILDER_SSC_FAILED,
    /** It could not be run (no binary, spawn failed, stage failed). */
    BUILDER_SSC_NOT_RUN,
    BUILDER_SSC_UNSUPPORTED,
};

struct Builder_SscDiag
{
    /** A path from the content root when it names a staged file. */
    char file[256];
    int line;
    int warning;
    char message[256];
};

struct Builder_SscResult
{
    enum Builder_SscStatus status;
    int exit_code;
    double seconds;
    struct Builder_SscDiag diags[BUILDER_SSC_DIAGS_MAX];
    int diag_count;
    int diags_dropped;
    /** The compiler's summary line ("3184 compiled, 0 reused, ..."). */
    char summary[256];
    /** Where the whole output went. */
    char log_path[BUILDER_SSC_PATH_MAX];
};

struct Builder_Ssc
{
    char sscompile[BUILDER_SSC_PATH_MAX];
    /** The content root (holds scripts/, pack/, meta.ini). */
    char content_root[BUILDER_SSC_PATH_MAX];
    char work_dir[BUILDER_SSC_PATH_MAX];
    /** The stage (the world root) and the compile's output under it. */
    char stage[BUILDER_SSC_PATH_MAX];
    char out[BUILDER_SSC_PATH_MAX];
    int staged;
    /** Files written over the stage this session (paths from the content
     *  root); the stage's refresh keeps them. */
    char puts[BUILDER_SSC_PUTS_MAX][256];
    int put_count;
    /** Files copied / dropped by the last Stage. */
    int last_copied;
    int last_dropped;
    int last_kept;
    /** The world checked (the tree's revision unless Builder_SscSetWorld
     *  named another): its name, its script list, the folder the list's
     *  lines are read under (the stage), and the name tables it compiles
     *  against. */
    char world[64];
    char sources[BUILDER_SSC_PATH_MAX];
    char world_root[BUILDER_SSC_PATH_MAX];
    char packs[BUILDER_SSC_PACKS_MAX][BUILDER_SSC_PATH_MAX];
    int pack_count;
};

/**
 * Set the runner up, checking the tree's own revision (meta.ini's rev_name:
 * pack/<rev>/script.packsources against pack/<rev>/).
 * Returns 0 -- and the runner stays unusable -- when `work_dir` is inside
 * `content_root` (the content tree is never written), the tree names no
 * revision or has no script list for it, or a path does not fit. Creates
 * nothing yet.
 */
struct LaunchSessions_Spawner;

/**
 * Who starts sscompile for Builder_SscRun: a host's
 * LaunchSessions_SystemSpawner() (platform/launch_sessions.h). Unset (NULL,
 * the default), Builder_SscRun answers BUILDER_SSC_NOT_RUN, as on the web.
 */
void
Builder_SscSetSpawner(const struct LaunchSessions_Spawner* spawner);

int
Builder_SscInit(
    struct Builder_Ssc* ssc,
    const char* sscompile,
    const char* content_root,
    const char* work_dir);

/**
 * Check what the world `world` compiles instead of the tree's revision
 * (Builder_SscInit's default): exactly <content_root>/pack/<world>/
 * script.packsources (sscompile --sources), against `packs` (the --pack set
 * torirsserver-scripts-<world> compiles with). The list's lines are paths
 * from a content root, so the stage is <work_dir>/world_<world>, the
 * compiler's content root, holding each listed file at its path; the
 * interfaces are still read from the real tree.
 * Call after Builder_SscInit, before anything is staged. Returns 0, changing
 * nothing, when the world has no script.packsources or a path does not fit.
 */
int
Builder_SscSetWorld(
    struct Builder_Ssc* ssc,
    const char* world,
    const char* const* packs,
    int pack_count);

/** Copy the files the world's lists name into the stage (see the file
 *  comment). Returns 1. */
int
Builder_SscStage(struct Builder_Ssc* ssc);

/**
 * Write `text` over the stage at `rel_path` (a script's path from the
 * content root, "scripts/edited/x/torirs/x.rs2"); `length` 0 writes an empty
 * file. Returns 0 for a path not under scripts/ or that would leave it.
 */
int
Builder_SscPut(
    struct Builder_Ssc* ssc,
    const char* rel_path,
    const char* text,
    size_t length);

/** Run sscompile over the stage (staging it first when it never was). */
enum Builder_SscStatus
Builder_SscRun(
    struct Builder_Ssc* ssc,
    enum Builder_SscMode mode,
    struct Builder_SscResult* result);

/** Parse compiler output into result->diags (exposed for the tests). File
 *  names under `stage` are rewritten relative to it. */
void
Builder_SscParseOutput(
    const char* stage,
    const char* output,
    size_t length,
    struct Builder_SscResult* result);

/** One diagnostic as the job prints it: `<file>:<line>: [warning: ]<msg>`
 *  (what Builder_SscParseOutput reads back). */
void
Builder_SscFormatDiag(
    const struct Builder_SscDiag* diag,
    char* out,
    size_t out_size);

/** The job's last line: "check: ok, 0.6 s", "check: 2 error(s), 1
 *  warning(s), 0.6 s", or "check: sscompile could not run (<why>)". */
void
Builder_SscFormatSummary(
    const struct Builder_SscResult* result,
    char* out,
    size_t out_size);

/**
 * One line of a check job's stream into `result` (which starts zeroed): a
 * diagnostic is a diag; the summary line sets status, seconds and summary
 * and returns 2; the job's own progress lines ("check: staging ...") are
 * taken as nothing. Returns 1 for a diagnostic, 2 for the summary, 0 else.
 */
int
Builder_SscTakeLine(
    struct Builder_SscResult* result,
    const char* line);

/** The errors (not warnings) about `rel_path`. */
int
Builder_SscErrorsFor(
    const struct Builder_SscResult* result,
    const char* rel_path);

#endif

#ifndef SRC_TORIRSMAPED_TORIRS_MAPED_BUILD_H
#define SRC_TORIRSMAPED_TORIRS_MAPED_BUILD_H

/*
 * BUILD and RUN on the wire, and the BuildRunner seam under them
 * (docs/MAPED_DESIGN.html #save, #run; MAPED_IMPLEMENTATION.md section 3,
 * owner live-editor).
 *
 * The editor server never assembles a tool's command line in C beyond naming
 * a make target and its variables: the makefile is the authority on how a
 * build is done (`make -C src torirsserver-packs`, `make -C src
 * maped-client-cache`, src/maped/live-editor.mk). A BuildRunner is the seam
 * between "build this" and a process that does it: the native binding spawns
 * make and streams what it prints; the test binding records the command it
 * would have run and answers from a script, so no test in a checkout whose
 * content tree is read-only ever writes a pack.
 *
 * Nothing here blocks. A runner is started, then polled once per server
 * service pass (ToriRSMapEd_Service, torirs_maped_live.h) until it is done;
 * every line it printed in between goes out as FACT_BUILD_LINE.
 *
 * Frames (requests 53..64, facts 173..190 are this owner's):
 *
 *   BUILD  u32 what (enum ToriRSMapEdBuildWhat) [, string arg]
 *          (the quest kinds name their quest, a QUEUE.tsv test_id
 *          (ToriRSMapEd_BuildQuestValid, ToriRSMapEd_BuildArgValid); the
 *          other kinds take none: ToriRSMapEd_BuildWhatTakesArg)
 *          -> broadcast FACT_BUILD_LINE  u32 what, string line   (0+)
 *             then FACT_BUILD_DONE       u32 what, u32 status (EditorHost_Status),
 *                                        u32 unit_count, unit_count * string unit,
 *                                        u32 archive_count,
 *                                        archive_count * (u32 index, u32 archive)
 *          REFUSED while another build or a RUN is in flight; UNSUPPORTED with
 *          no runner bound (TORIRSMAPED_CAP_BUILD clear) or for a `what` the
 *          runner does not offer.
 *
 *   RUN    (empty)
 *          -> SAVE_ALL's broadcasts (FACT_SAVED), then ONE build's FACT_BUILD_*
 *             stream (TORIRSMAPED_BUILD_RUN: the packs and the client cache at
 *             once, `make -j2`; RUN_STEP_BUILD), then the live link's
 *             FACT_LIVE_LINE rows, then
 *             broadcast FACT_RUN_DONE   u32 status, u32 step (the step that
 *                                       failed, or RUN_STEP_DONE),
 *                                       string message,
 *                                       u32 scripts_swapped, u32 groups_replaced,
 *                                       u32 squares_reloaded, u32 spawns_changed,
 *                                       u32 restart_count, restart_count * string
 *             and FACT_LIVE_STATUS (torirs_maped_live.h).
 *          Stops at the FIRST failure: a save that failed builds nothing, a
 *          failed build reloads nothing. Three ends a client tells apart:
 *          status OK (applied; restart rows, if any, name what an older
 *          script-pack server could not take live), status REFUSED with step
 *          RUN_STEP_RESTART (built, but NOTHING applied: the server must
 *          restart on the build, the rows say why), any other non-OK status
 *          (failed at `step`).
 *          While a RUN is in flight, broadcast FACT_RUN_PROGRESS (180):
 *             u32 step (enum ToriRSMapEdRunStep), u32 step_index (1-based),
 *             u32 step_count, u32 percent (0..100 of the whole RUN),
 *             u32 step_percent, u32 elapsed_ms (in this step),
 *             u32 remaining_ms (0xFFFFFFFF: no earlier RUN to estimate from),
 *             string detail (the unit being built, the play client's state)
 *          at every step change and at most four times a second in between.
 *          The estimate weighs each step by its duration in the last RUN that
 *          finished on this session (<live>/run_times.ini) and, for the build,
 *          by the units it has reported against that RUN's count.
 *
 * Build and live facts go to EVERY v2 connection (design #protocol): they
 * describe the shared tree and the shared live session, so every window's Live
 * panel shows the same run.
 *
 * BUILD NOTE: torirs_maped_build.c is compiled INTO torirs_maped.c (an
 * #include at its end, like the catalog and the views), so every link line
 * that names torirs_maped.c carries it. Never link it on its own.
 */

#include "torirs_maped.h"

#include <stddef.h>
#include <stdint.h>

enum
{
    TORIRSMAPED_REQ_BUILD = 53,
    TORIRSMAPED_REQ_RUN = 54,

    TORIRSMAPED_FACT_BUILD_LINE = 173,
    TORIRSMAPED_FACT_BUILD_DONE = 174,
    /** RUN's outcome (178, inside live-editor's 173..190). */
    TORIRSMAPED_FACT_RUN_DONE = 178,
    /** Where the RUN in flight is (see the header comment). */
    TORIRSMAPED_FACT_RUN_PROGRESS = 180,

    /* The Submit queue (below, "Submit"). */
    TORIRSMAPED_REQ_SUBMIT = 60,
    TORIRSMAPED_REQ_SUBMIT_CANCEL = 61,
    TORIRSMAPED_FACT_SUBMIT = 181,

    /** The whole live-editor fact range: a client that does not interpret
     *  them still knows they are broadcasts (editor_host_remote.c). */
    TORIRSMAPED_FACT_LIVE_RANGE_FIRST = 173,
    TORIRSMAPED_FACT_LIVE_RANGE_LAST = 190,
    TORIRSMAPED_REQ_LIVE_RANGE_FIRST = 53,
    TORIRSMAPED_REQ_LIVE_RANGE_LAST = 64,
};

/** What a BUILD builds (design #protocol: packs, client cache, the scripts'
 *  check). */
enum ToriRSMapEdBuildWhat
{
    /** `make -C src torirsserver-packs`: allocation, both script packs and
     *  the server pack, incremental. */
    TORIRSMAPED_BUILD_PACKS = 1,
    /** `make -C src maped-client-cache`: the incremental client config pack
     *  (cachepack pack --incremental) plus the changed map squares. */
    TORIRSMAPED_BUILD_CLIENT_CACHE = 2,
    /** Workbench 6.6 (design section 9: Check runs on the server pump as a
     *  BUILD job): `make -C src maped-script-check
     *  MAPED_CHECK_DIR=<live>/check` (src/maped/records.mk) stages the
     *  session's server/scripts under <live>/check as the builders' compile
     *  check does (editor/builder/builder_ssc.h), writes every script
     *  document the server holds UNSAVED over the stage (the server puts
     *  them in <live>/check/puts first), runs sscompile and prints one
     *  `<file>:<line>: [warning: ]<message>` line per diagnostic and a
     *  `check: ok, 0.6 s` / `check: N error(s) ...` summary
     *  (Builder_SscFormatSummary). Takes no argument. Was SCRIPTS_LINT, a
     *  number no runner ever offered. */
    TORIRSMAPED_BUILD_CHECK = 3,
    /* 4: RESERVED, never reuse (the interface editor's CS2 compile until 2026-11-09; older windows still send it). */
    /** `make -C src maped-run-build`: PACKS and CLIENT_CACHE together under
     *  -j2 (src/maped/live-editor.mk), RUN's own build. One job, one
     *  FACT_BUILD_* stream, both builds' units and archives. */
    TORIRSMAPED_BUILD_RUN = 5,
    /* 16..: the quest board's jobs (workbench 6.7; src/maped/shop-quest.mk).
     * Each names one quest; neither touches the session's packs or cache, and
     * neither is a RUN step. */
    /** `make -C src maped-quest-scaffold MAPED_QUEST=<id>`:
     *  tools/quest_gate/new_quest.py <id> writes test/quests/<id>.lua. */
    TORIRSMAPED_BUILD_QUEST_SCAFFOLD = 16,
    /** `make -C src maped-quest-gate MAPED_QUEST=<id>`: run.py <id>
     *  --no-build, then gate.py <id>, whose verdict lands in
     *  build/maped_quest_board/<id>.gate (the board reads it). */
    TORIRSMAPED_BUILD_QUEST_GATE = 17,
    /** Publish (a session with a development store): `torirspack materialize
     *  --session <live> --generation <the world's> --out
     *  <live>/publish/<generation>`, the ordinary packed pair of the
     *  generation the world runs -- byte for byte what a from-nothing build
     *  of the same content writes (src/devstore/devstore.h). The one way a
     *  full pair is made from a session. Takes no argument. */
    TORIRSMAPED_BUILD_PUBLISH = 18,
    /** The last `what`; the test runner keeps a script per value. */
    TORIRSMAPED_BUILD_WHAT_LAST = TORIRSMAPED_BUILD_PUBLISH,
};

/* ---- Submit -------------------------------------------------------------------
 *
 * Submit is the only way a change reaches the game server (design "Submit and
 * hot reload"). The word on the wire and in older tools is RUN: REQ_RUN (54)
 * is still taken, for one release, as a Submit of everything from an editor
 * window, and FACT_RUN_DONE / FACT_RUN_PROGRESS still describe the job in
 * flight step by step. What is new is the QUEUE around those steps:
 *
 *   SUBMIT  u32 scope (enum ToriRSMapEdSubmitScope), u32 origin (enum
 *           ToriRSMapEdSubmitOrigin), u32 flags (TORIRSMAPED_SUBMIT_FLAG_*),
 *           u32 nonce (the asker's own number, echoed: how it finds its job)
 *           -> broadcast FACT_SUBMIT for the new job (queued), and for every
 *              change of any job's state after that.
 *   SUBMIT_CANCEL  u32 id (0: the newest job, waiting before running)
 *           -> broadcast FACT_SUBMIT (cancelled), or FACT_LIVE_LINE saying why
 *              not (a job past its build completes; an unknown id).
 *
 *   FACT_SUBMIT  u32 id, u32 nonce, u32 scope, u32 origin, u32 flags,
 *                u32 state (enum ToriRSMapEdSubmitState),
 *                u32 outcome (enum ToriRSMapEdSubmitOutcome; NONE until DONE),
 *                u32 superseded_by (the job that took this one's place, else 0),
 *                u32 generation (the pair generation the job built, else 0),
 *                u32 elapsed_ms (since it was queued), u32 build_ms,
 *                u32 waiting (jobs queued behind the running one: 0 or 1),
 *                string message (the outcome's ONE sentence, or the state's),
 *                u32 rows, rows * string (restart reasons, unsubmitted inputs,
 *                the failure's lines)
 *
 * The rules (design "The queue"):
 *   - Requests queue; none is refused and two never run at once.
 *   - Waiting requests collapse into one: a request that arrives while one is
 *     waiting takes its place (that one reads SUPERSEDED, superseded_by the
 *     new id), with the wider scope of the two and every flag either asked
 *     for. N presses while a job builds give exactly ONE further job, which
 *     saves (snapshots) everything saved up to its own start.
 *   - A job for everything that absorbed a scripts-only request still owes
 *     it its scripts: when it ends in restart needed, or fails outside the
 *     scripts, a scripts-only job is queued next for that request's origin.
 *   - A job can be cancelled while it waits or until its pair is built (its
 *     generation folder is removed); after that it completes.
 *   - Every state goes to every window and to the asker.
 *
 * The scopes:
 *   EVERYTHING  save every dirty document, build the pair, reload, play.
 *   SCRIPTS     save the dirty rs2 documents only, then the same build and
 *               reload as everything: a world's pair build that follows the
 *               running generation after script edits alone relinks its
 *               client cache and recompiles the scripts (torirspack
 *               --previous-*: seconds). It never carries
 *               a map, spawn, record or interface edit: when such an edit was
 *               saved since the last Submit of everything (or one is built but
 *               not running: a restart is owed), the job does not run -- for
 *               a window or the debugger it is HANDED_BACK with the list (the
 *               choice is Submit everything), for the command line or an
 *               agent it FAILS with the list. Only on a world with a running
 *               generation.
 */

enum ToriRSMapEdSubmitScope
{
    TORIRSMAPED_SUBMIT_EVERYTHING = 0,
    TORIRSMAPED_SUBMIT_SCRIPTS = 1,
};

enum ToriRSMapEdSubmitOrigin
{
    TORIRSMAPED_SUBMIT_FROM_WINDOW = 0,
    TORIRSMAPED_SUBMIT_FROM_DEBUGGER = 1,
    TORIRSMAPED_SUBMIT_FROM_COMMAND_LINE = 2,
    TORIRSMAPED_SUBMIT_FROM_AGENT = 3,
    /** The editor server itself, once when a session with a development
     *  store opens on a generation built before: what changed in the
     *  content while no editor server ran (the store's catch-up). */
    TORIRSMAPED_SUBMIT_FROM_OPEN = 4,
    TORIRSMAPED_SUBMIT_ORIGIN_LAST = TORIRSMAPED_SUBMIT_FROM_OPEN,
};

/** When the outcome is restart needed, restart the session's game server on the
 *  new build at once (the controlled restart, torirs_maped_live.h) instead of
 *  leaving it to Restart world. */
#define TORIRSMAPED_SUBMIT_FLAG_AUTO_RESTART 1u
#define TORIRSMAPED_SUBMIT_FLAGS_KNOWN 1u

enum ToriRSMapEdSubmitState
{
    TORIRSMAPED_SUBMIT_QUEUED = 1,
    /** Saving and building (cancellable). */
    TORIRSMAPED_SUBMIT_BUILDING = 2,
    /** Built; reloading, restarting or seeing the play client (completes). */
    TORIRSMAPED_SUBMIT_APPLYING = 3,
    TORIRSMAPED_SUBMIT_DONE = 4,
    /** A later request took its place in the queue (superseded_by). */
    TORIRSMAPED_SUBMIT_SUPERSEDED = 5,
    TORIRSMAPED_SUBMIT_CANCELLED = 6,
};

enum ToriRSMapEdSubmitOutcome
{
    TORIRSMAPED_SUBMIT_OUTCOME_NONE = 0,
    /** The game server took the whole build live. */
    TORIRSMAPED_SUBMIT_LIVE = 1,
    /** Built, and NOTHING applied: the server reads something that changed at
     *  boot only (the rows say what). It runs the generation it ran. */
    TORIRSMAPED_SUBMIT_RESTART_NEEDED = 2,
    /** A save, compile, pack or reload failed; the world runs what it ran. The
     *  message carries the tool's first diagnostic. */
    TORIRSMAPED_SUBMIT_FAILED = 3,
    /** Nothing the server runs differs (a scripts-only job with no script
     *  changed). */
    TORIRSMAPED_SUBMIT_NO_CHANGE = 4,
    /** Not run: a choice is the asker's (a scripts-only job while other edits
     *  are unsubmitted; the rows list them). */
    TORIRSMAPED_SUBMIT_HANDED_BACK = 5,
    /** Restart needed, and the controlled restart (FLAG_AUTO_RESTART) booted
     *  the server on the new build: it all runs now. */
    TORIRSMAPED_SUBMIT_RESTARTED = 6,
};

/* Names, inline so a peer that links no server code (torirsmapedctl, the web)
 * reads them alike. */
static inline const char*
ToriRSMapEd_SubmitStateName(uint32_t state)
{
    static const char* const names[] = { "?", "queued", "building", "applying", "done", "superseded", "cancelled" };
    return state < sizeof(names) / sizeof(names[0]) ? names[state] : "?";
}

static inline const char*
ToriRSMapEd_SubmitOutcomeName(uint32_t outcome)
{
    static const char* const names[] = { "none", "applied live", "restart needed", "failed", "no change",
        "handed back", "applied by a restart" };
    return outcome < sizeof(names) / sizeof(names[0]) ? names[outcome] : "?";
}

static inline const char*
ToriRSMapEd_SubmitScopeName(uint32_t scope)
{
    return scope == TORIRSMAPED_SUBMIT_SCRIPTS ? "scripts only" : "everything";
}

static inline const char*
ToriRSMapEd_SubmitOriginName(uint32_t origin)
{
    static const char* const names[] = { "an editor window", "the debugger", "the command line", "an agent",
        "the open's catch-up" };
    return origin < sizeof(names) / sizeof(names[0]) ? names[origin] : "?";
}

/** A quest kind's argument: 1..63 bytes of [a-z0-9_] (a QUEUE.tsv test_id),
 *  which is also all a make variable on the command line may hold here.
 *  Inline, like ToriRSMapEdCatalog_KindName, so a client that links no
 *  server code (the web) can check what it sends. */
static inline int
ToriRSMapEd_BuildQuestValid(const char* quest)
{
    size_t length = 0;

    while( quest[length] )
    {
        char const c = quest[length];
        if( !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') )
            return 0;
        length++;
    }
    return length > 0 && length < 64;
}

/** 1 for the `what`s that name a quest. */
static inline int
ToriRSMapEd_BuildWhatTakesQuest(uint32_t what)
{
    return what == TORIRSMAPED_BUILD_QUEST_SCAFFOLD || what == TORIRSMAPED_BUILD_QUEST_GATE;
}

/** 1 for the `what`s whose BUILD carries a string argument: the quest kinds,
 *  and no other today. Callers ask this, not TakesQuest, so a later kind
 *  with an argument of its own is one edit here. */
static inline int
ToriRSMapEd_BuildWhatTakesArg(uint32_t what)
{
    return ToriRSMapEd_BuildWhatTakesQuest(what);
}

/** 1 when `arg` may ride a BUILD of `what` (and so a make command line): a
 *  quest kind's quest (ToriRSMapEd_BuildQuestValid). 0 for every kind that
 *  takes no argument, whatever `arg` holds. */
static inline int
ToriRSMapEd_BuildArgValid(
    uint32_t what,
    const char* arg)
{
    if( !ToriRSMapEd_BuildWhatTakesQuest(what) )
        return 0;
    return ToriRSMapEd_BuildQuestValid(arg);
}

/** RUN's steps, in order; FACT_RUN_DONE's `step`. */
enum ToriRSMapEdRunStep
{
    TORIRSMAPED_RUN_STEP_IDLE = 0,
    TORIRSMAPED_RUN_STEP_SAVE = 1,
    TORIRSMAPED_RUN_STEP_PACKS = 2,
    TORIRSMAPED_RUN_STEP_CLIENT_CACHE = 3,
    TORIRSMAPED_RUN_STEP_RELOAD = 4,
    /** Every step succeeded. */
    TORIRSMAPED_RUN_STEP_DONE = 5,
    /** After the reload: the session's play client is checked (is it on the
     *  server?) and started or restarted (torirs_maped_live.h "The play
     *  client"). Runs between RELOAD and DONE; numbered after DONE so DONE
     *  keeps the value every older peer compares against. */
    TORIRSMAPED_RUN_STEP_PLAY = 6,
    /** RUN's build since 2026-11-02: packs and client cache at once
     *  (TORIRSMAPED_BUILD_RUN). Replaces PACKS then CLIENT_CACHE in a RUN's
     *  sequence (those two remain the manual BUILD buttons' steps and names);
     *  numbered after PLAY for the same reason PLAY is after DONE. */
    TORIRSMAPED_RUN_STEP_BUILD = 7,
    /** Never a step a RUN is in: FACT_RUN_DONE's `step` (status
     *  EDITOR_HOST_REFUSED) when the build is good but the reload applied
     *  NOTHING because the game server must restart on the new build. A
     *  world's server reloads its pair whole or not at all
     *  (torirs_server_servcache_reload.c), so its RESTART_NEEDED takes
     *  nothing live; the restart rows say why. The pending set is kept until
     *  a launch boots on that build (Restart world). Distinct from DONE with
     *  restart rows: there the reload took live what it could. */
    TORIRSMAPED_RUN_STEP_RESTART = 8,
};

/** The step's name, for logs and the Live panel ("save", "packs", ...). */
const char*
ToriRSMapEd_RunStepName(uint32_t step);

const char*
ToriRSMapEd_BuildWhatName(uint32_t what);

enum
{
    TORIRSMAPED_SETUP_PATH_MAX = 1024,
    /** Squares one client build repacks by name. */
    TORIRSMAPED_BUILD_SQUARES_MAX = 512,
    /** A tool line longer than this is cut (the rest of it is dropped). */
    TORIRSMAPED_BUILD_LINE_MAX = 1024,
};

/**
 * The live SESSION: where a build reads, where it writes, and what a launched
 * live server runs. Everything a build writes lands under `live_dir`, which
 * must not be inside `content_dir` (ToriRSMapEd_SetupValid):
 *
 *   <live_dir>/scripts         the script pack (TORIRSSERVER_SCRIPT_OUT)
 *   <live_dir>/servpack        the server pack (SERVPACK_OUT)
 *   <live_dir>/cache           the client cache the live JS5 serves
 *   <live_dir>/map_archives.txt the squares the next client build repacks
 *   <live_dir>/saves           the launched server's saves and accounts
 *                              (TORIRSSERVER_SAVES), the play account's too
 *   <live_dir>/play            the play client's manifest, cache and prefs
 *   <live_dir>/logs            server.log, js5.log, io.log, play.log
 *
 * The packs read the content tree's name tables (pack/<rev>/<ns>.names) and
 * number them as they build: nothing writes an id back into the tree.
 */
struct ToriRSMapEdSessionSetup
{
    /** Repository root: builds run `make -C <repo_root>/src ...`. */
    char repo_root[TORIRSMAPED_SETUP_PATH_MAX];
    /** The content tree the builds read (TORIRSSERVER_CONTENT_DIR). */
    char content_dir[TORIRSMAPED_SETUP_PATH_MAX];
    char live_dir[TORIRSMAPED_SETUP_PATH_MAX];
    /** The client cache a first client build copies (--base); "" = none. */
    char base_cache[TORIRSMAPED_SETUP_PATH_MAX];
    /** "osrs243". */
    char rev[16];
    /** The `make` to run; "" = "make". */
    char make[TORIRSMAPED_SETUP_PATH_MAX];
    /** Directories put in front of PATH for a build ("" = none): on Windows
     *  the repository's MinGW toolchain and the directory of the sh.exe that
     *  src/makefile's POSIX recipes run under, as build_windows.ps1 sets. */
    char build_path[TORIRSMAPED_SETUP_PATH_MAX * 2];
    /** PLATFORM_OBJ_BASE the builds run with ("" = the makefile's own): an
     *  editor session's, the object folder its own binaries came from, so a
     *  build uses (and relinks) those tools and no others. */
    char obj_base[64];

    /* What LIVE_ATTACH launch starts (torirs_maped_live.h). "" binaries are
     * not started; the game server is required. */
    char server_bin[TORIRSMAPED_SETUP_PATH_MAX];
    char js5_bin[TORIRSMAPED_SETUP_PATH_MAX];
    char io_bin[TORIRSMAPED_SETUP_PATH_MAX];
    /** io_server's --manifest and --root; io_server is skipped without one. */
    char io_manifest[TORIRSMAPED_SETUP_PATH_MAX];
    char io_root[TORIRSMAPED_SETUP_PATH_MAX];
    int game_port;
    int js5_port;
    int io_port;
    /** The game server's script debugger (--debug-port, --debug-token): an
     *  editor session's allocated port and token (torirs_maped_session.h);
     *  0 starts no debugger. A server with a debug port runs `--dev`. */
    int debug_port;
    char debug_token[72];

    /* The play client (torirs_maped_live.h "The play client"): a game client
     * logged into the session's server through its JS5. "" play_bin = none. */
    char play_bin[TORIRSMAPED_SETUP_PATH_MAX];
    /** The client manifest the play manifest is written from (its cache dir,
     *  net host and port and relative paths rewritten). */
    char play_manifest[TORIRSMAPED_SETUP_PATH_MAX];
    /** The save copied in as the play account's first save, so it does not
     *  start on Tutorial Island; "" = none (a fresh character). */
    char play_fixture[TORIRSMAPED_SETUP_PATH_MAX];
    /** The play account; "" = derived from the game port
     *  (ToriRSMapEd_SetupPlayAccount). */
    char play_user[16];
    char play_pass[24];
};

/**
 * Fill a session from its roots with every derived path at its default: the
 * pack outputs under `live_dir`, the binaries under `<repo_root>/src/
 * build_opt/` (io_server under build/), ports 43620 (game), 43621 (js5),
 * 43622 (io), base cache `<repo_root>/cache.<rev>`; the play client
 * `<repo_root>/src/torirs` on `<repo_root>/manifests/manifest_<rev>.ini` with
 * the `test/quests/fixtures/fresh_lumbridge.ini` save.
 */
void
ToriRSMapEd_SetupDefaults(
    struct ToriRSMapEdSessionSetup* setup,
    const char* repo_root,
    const char* content_dir,
    const char* live_dir);

/** 1 when the session may be bound: every root set, and live_dir is not the
 *  content tree or under it (compared after resolving both). 0 with the
 *  reason in `why`. A session comes from a flag or an environment variable, so
 *  a bad one is an answer, not an assert. */
int
ToriRSMapEd_SetupValid(
    const struct ToriRSMapEdSessionSetup* setup,
    char* why,
    size_t why_size);

/** One build step. */
struct ToriRSMapEdBuildJob
{
    enum ToriRSMapEdBuildWhat what;
    /** CLIENT_CACHE: the squares saved since the last successful client
     *  build, as (map_x, map_z) pairs; their map archives are repacked. */
    const int32_t* squares;
    int square_count;
    /** The argument: a quest kind's quest (ToriRSMapEd_BuildArgValid); ""
     *  for the other kinds. */
    char quest[64];
    /** A world's pair build (packs, client cache or RUN on a world): the
     *  generation it writes, `<live>/pair/<generation>/{client,server}`
     *  (torirs_maped_live.h); 0 for every other build. */
    uint32_t pair_generation;
    /** The last good generation the build follows (torirspack build
     *  --previous-*: it reads that pair and never changes it); 0 none. */
    uint32_t pair_previous;
    /** 1 when this server's builds already built the tools for the session
     *  (`make maped-world-pair` ran its maped-world-tools step): a world's
     *  pair build is then `torirspack submit` itself (torirspack_submit.h),
     *  with no make, its parse and its tools' sub-make (~7 s of a one-script
     *  Submit on Windows, 2026-12-13). The runner sets it; 0 from a caller. */
    int tools_built;
    /** A world's build: the content files changed since the current
     *  generation (torirs_maped_watch_set.h), NULL outside a writable
     *  session. */
    const struct ToriRSMapEdChangeList* changes;
    /** A world's build in a session that keeps a development store
     *  (src/devstore/devstore.h): the build is a request to the session's
     *  build service, `pair_generation` the generation it is expected to
     *  publish. */
    int store;
    /** A Submit of scripts only (DEVSTORE_SCOPE_SCRIPTS). */
    int scripts_only;
};

/** Where a running build reports. */
struct ToriRSMapEdBuildSink
{
    void* user;
    /** One line the tool printed, without its newline. */
    void (*line)(void* user, const char* line);
    /** One unit the tool rebuilt ("compiled server/scripts/...", "repacked
     *  varp"): what FACT_BUILD_DONE lists. */
    void (*unit)(void* user, const char* unit);
    /** One archive the build wrote: what RUN's reload names. A client cache
     *  build names (index, archive) of the client cache; a packs build names
     *  (TORIRSMAPED_RELOAD_SERVPACK_INDEX, group) per server-pack group its
     *  manifest diff found changed (ToriRSMapEd_BuildServPackDiff). */
    void (*archive)(void* user, uint32_t index, uint32_t archive);
};

/**
 * The seam. `start` begins one job and returns at once; `poll` advances it
 * without blocking, reporting through `sink`, and answers 1 while it runs and
 * 0 once it finished (*out_status then set). One job at a time: the server
 * never starts a second before the first is done.
 */
struct ToriRSMapEdBuildRunner
{
    void* ctx;
    enum EditorHost_Status (*start)(void* ctx, const struct ToriRSMapEdBuildJob* job);
    int (*poll)(
        void* ctx,
        const struct ToriRSMapEdBuildSink* sink,
        enum EditorHost_Status* out_status);
    /** Stop a running job (server shutdown); no more reports. */
    void (*cancel)(void* ctx);
    /** Release ctx. May be NULL for a binding the host owns. */
    void (*free_)(void* ctx);
};

/**
 * Bind (or, with NULL, clear) the server's BuildRunner; sets
 * TORIRSMAPED_CAP_BUILD. The server takes ownership: it calls free_ at Close
 * or when another runner replaces it.
 */
void
ToriRSMapEd_SetBuildRunner(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdBuildRunner* runner);

/** Bind the session the build steps and RUN use (pack paths, the reload's
 *  script manifest, launch). Copied. Returns 0 (and binds nothing) for an
 *  invalid session. */
int
ToriRSMapEd_BindSetup(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdSessionSetup* setup);

/* ---- the commands ---------------------------------------------------------- */

enum
{
    TORIRSMAPED_BUILD_ARGV_MAX = 20,
};

/** One command: argv plus the files it reads that the runner writes first. */
struct ToriRSMapEdBuildCommand
{
    char argv[TORIRSMAPED_BUILD_ARGV_MAX][TORIRSMAPED_SETUP_PATH_MAX + 64];
    int argc;
};

/**
 * The command a job runs on `setup` -- the ONE place the make line is spelled,
 * used by the native runner to spawn and by the test runner to record.
 * Returns 0 for a `what` no command exists for.
 */
int
ToriRSMapEd_BuildCommand(
    const struct ToriRSMapEdSessionSetup* setup,
    const struct ToriRSMapEdBuildJob* job,
    struct ToriRSMapEdBuildCommand* out);

/** The command as one shell-quoted line ("make -C /r/src torirsserver-packs
 *  TORIRSSERVER_CONTENT_DIR=..."): what a log and a test compare. */
int
ToriRSMapEd_BuildCommandFormat(
    const struct ToriRSMapEdBuildCommand* command,
    char* out,
    size_t out_size);

/** Write `<live_dir>/map_archives.txt` for `job`'s squares, one
 *  `maps=<(x << 8) | z>` row each (cachepack --archive-list). 1 on success. */
int
ToriRSMapEd_BuildWriteMapList(
    const struct ToriRSMapEdSessionSetup* setup,
    const struct ToriRSMapEdBuildJob* job);

/** Feed `<cache>/client.changed` text (cp_incremental.h) to sink->archive,
 *  one `archive <table> <archive> <type>` row each. Returns the row count, or
 *  -1 for text that is not that file. */
int
ToriRSMapEd_BuildParseChanged(
    const char* text,
    size_t length,
    const struct ToriRSMapEdBuildSink* sink);

/** The reload row index that names a SERVER-PACK group, as the game server
 *  reads it (TORIRSSERVER_RELOAD_SERVPACK_INDEX, torirs_server_control.h). */
#define TORIRSMAPED_RELOAD_SERVPACK_INDEX 255u

/** The server-pack group a reload row names for a changed manifest archive
 *  (index, archive): the index itself, except the per-kind defaults (192)
 *  and client-id (193) groups, whose archive is the config kind -- those name
 *  the kind (its band group), since the server replaces a kind whole. */
uint32_t
ToriRSMapEd_BuildServPackReloadGroup(
    uint32_t index,
    uint32_t archive);

/**
 * Diff two `server/pack/pack.manifest` texts (docs/serverpack.md "The
 * manifests"): every `archive <index> <archive> <hash> ...` line whose hash
 * changed, appeared or went is a changed archive, and each distinct group
 * among them (ToriRSMapEd_BuildServPackReloadGroup) goes to sink->archive once
 * as (TORIRSMAPED_RELOAD_SERVPACK_INDEX, group) -- the rows RUN's reload sends
 * so the game server re-reads those groups (hot-reload contract section 1).
 * `*out_groups` gets the row count. Returns the changed-archive count, or -1
 * when either text is not a server-pack manifest.
 */
int
ToriRSMapEd_BuildServPackDiff(
    const char* before,
    size_t before_length,
    const char* after,
    size_t after_length,
    const struct ToriRSMapEdBuildSink* sink,
    int* out_groups);

/**
 * The line of a failed build's output that says why, out of its last
 * `count` lines (oldest first): the newest line that reads as an error
 * ("error", "failed", "refus", "cannot", "missing", "not found"), skipping
 * make's own "make: *** [...] Error N" and "== step" banners; else the newest
 * line that is neither. 0 (and `out` "") when no line qualifies.
 */
int
ToriRSMapEd_BuildFailureLine(
    const char* const* lines,
    int count,
    char* out,
    size_t out_size);

/** A tool line that names a rebuilt unit ("compiled  <path> — why",
 *  "cachepack: repacked <type> — why"): copies the unit into `out` and
 *  returns 1, else 0. */
int
ToriRSMapEd_BuildLineUnit(
    const char* line,
    char* out,
    size_t out_size);

/* ---- bindings --------------------------------------------------------------- */

struct LaunchSessions_Spawner;

/**
 * Who starts the editor server's children -- the builds, the session's game
 * server, js5_server and io_server, the play client -- for every server in
 * this process: the host's LaunchSessions_SystemSpawner()
 * (platform/launch_sessions.h; posix_spawn on Linux and macOS, CreateProcess
 * in a job object on Windows). Set it before ToriRSMapEd_Open. With none
 * (NULL, the default) the native runner, the live link's launch and the play
 * launcher bind nothing, as on the web.
 */
void
ToriRSMapEd_SetSpawner(const struct LaunchSessions_Spawner* spawner);

/**
 * The native runner: starts ToriRSMapEd_BuildCommand's command through the
 * spawner with stdout and stderr in `<live_dir>/logs/build.log`, and reads
 * that log line by line as it grows. CLIENT_CACHE writes the map list first
 * and reports `<live_dir>/cache/client.changed`'s archives plus the squares'
 * map archives once make succeeds. Returns 0 with no spawner set (the web,
 * or a host that set none), binding nothing.
 */
int
ToriRSMapEd_BuildRunnerNative(
    struct ToriRSMapEdBuildRunner* out,
    const struct ToriRSMapEdSessionSetup* setup);

/** The test runner's script for one `what`: what it prints and answers. */
struct ToriRSMapEdBuildMockScript
{
    const char* const* lines;
    int line_count;
    enum EditorHost_Status status;
    const char* const* units;
    int unit_count;
    const uint32_t* archives; /* (index, archive) pairs */
    int archive_count;
    /** Polls that report nothing before the job finishes (a slow build). */
    int idle_polls;
};

enum
{
    TORIRSMAPED_BUILD_MOCK_COMMANDS_MAX = 32,
};

/**
 * The test runner. Never spawns anything: `start` formats the command the
 * native runner WOULD run (ToriRSMapEd_BuildCommand on `setup`) into
 * `commands`, and the job then answers from `scripts[what]`. Host-owned
 * (free_ NULL); it must outlive the server it is bound to.
 */
struct ToriRSMapEdBuildMock
{
    struct ToriRSMapEdSessionSetup setup;
    struct ToriRSMapEdBuildMockScript scripts[TORIRSMAPED_BUILD_WHAT_LAST + 1];
    char commands[TORIRSMAPED_BUILD_MOCK_COMMANDS_MAX][4096];
    uint32_t command_whats[TORIRSMAPED_BUILD_MOCK_COMMANDS_MAX];
    /** The squares each recorded CLIENT_CACHE job named, as text "x_z x_z". */
    char command_squares[TORIRSMAPED_BUILD_MOCK_COMMANDS_MAX][256];
    int command_count;

    /* the job in flight */
    int running;
    uint32_t what;
    int polls;
    int cancelled;
};

void
ToriRSMapEd_BuildRunnerMock(
    struct ToriRSMapEdBuildRunner* out,
    struct ToriRSMapEdBuildMock* mock);

#endif

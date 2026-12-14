/*
 * BUILD, the BuildRunner bindings and the server's job state
 * (torirs_maped_build.h has the contract).
 *
 * BUILD NOTE: compiled INTO torirs_maped.c (`#include "torirs_maped_build.c"`
 * at its end, after the catalog and the views), never linked on its own. It
 * uses that unit's static send_frame / send_buf / save_doc, and every
 * file-scope name here starts with `build_` / `jobs_` (statics) or
 * `ToriRSMapEd` (the API) so nothing collides with it. torirs_maped_live.c
 * follows it in the same unit and shares struct ToriRSMapEdJobs.
 */

#include "torirs_maped_build.h"
#include "torirs_maped_live.h"
#include "torirs_maped_watch_set.h"
#include "devstore/devstore.h"
#include "editor/editor_alloc.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Processes and sockets: on every desktop platform. A child goes through the
 * host's spawner (platform/launch_sessions.h: posix_spawn on Linux and macOS,
 * CreateProcess in a job object on Windows), handed in by
 * ToriRSMapEd_SetSpawner; the sockets follow the game server's pattern
 * (torirsserver/torirs_server_host.c). The web has neither: there the
 * bindings that need them compile to "not available". */
#if !defined(__EMSCRIPTEN__)
#define TORIRSMAPED_JOBS_NATIVE 1
#include "platform/launch_sessions.h"
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef _WIN32
#include <direct.h>
#define jobs_mkdir(path) _mkdir(path)
#else
#define jobs_mkdir(path) mkdir(path, 0755)
extern char** environ;
#endif
/* Windows has no SIGKILL: its spawner ends a process (or a job) the same
 * way whatever the signal, so the number only has to exist. */
#ifndef SIGKILL
#define SIGKILL 9
#endif
#else
#define TORIRSMAPED_JOBS_NATIVE 0
#include <sys/stat.h>
#define jobs_mkdir(path) mkdir(path, 0755)
#endif
#ifdef _WIN32
/* winsock2.h before windows.h, or windows.h brings the old winsock.h and
 * torirs_maped_live.c's winsock2.h (this unit) collides with it. */
#include <winsock2.h>
#include <windows.h>
#endif

#if TORIRSMAPED_JOBS_NATIVE
/* Who starts the children (ToriRSMapEd_SetSpawner); NULL: no native runner. */
static const struct LaunchSessions_Spawner* g_jobs_spawner;

/** POSIX realpath into a PATH_MAX buffer, '/' separators on Windows too (the
 *  callers compare and join paths with '/'). NULL when `path` is absent. */
static char*
jobs_realpath(
    const char* path,
    char* resolved)
{
#ifdef _WIN32
    if( GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES )
    {
        errno = ENOENT;
        return NULL;
    }
    if( !_fullpath(resolved, path, PATH_MAX) )
        return NULL;
    for( char* scan = resolved; *scan; scan++ )
        if( *scan == '\\' )
            *scan = '/';
    return resolved;
#else
    return realpath(path, resolved);
#endif
}

/** 1 when `path` is a directory itself, never through a link (a junction or a
 *  symbolic link answers 0, so a recursive empty never follows one). */
static int
jobs_is_real_dir(const char* path)
{
#ifdef _WIN32
    DWORD const attrs = GetFileAttributesA(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)
           && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    struct stat st;
    return lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

static void
jobs_sleep_ms(int ms)
{
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    usleep((useconds_t)ms * 1000);
#endif
}
#endif /* TORIRSMAPED_JOBS_NATIVE */

void
ToriRSMapEd_SetSpawner(const struct LaunchSessions_Spawner* spawner)
{
#if TORIRSMAPED_JOBS_NATIVE
    g_jobs_spawner = spawner;
#else
    (void)spawner;
#endif
}

/* Replace `path` with `temp` in one step. POSIX rename does; Win32's rename
 * refuses an existing target, so MoveFileEx with REPLACE_EXISTING (as
 * platform_x_io.c and torirs_server_savefile.c do it). 0 on success. */
static int
build_replace_file(
    const char* temp,
    const char* path)
{
#ifdef _WIN32
    return MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? 0 : -1;
#else
    return rename(temp, path);
#endif
}

enum
{
    /** Spawn files a RUN's reload can name at once. */
    JOBS_SPAWNS_MAX = 128,
    JOBS_SPAWN_PATH_MAX = 192,
    /** Client archives a reload can name at once. */
    JOBS_ARCHIVES_MAX = 4096,
    JOBS_STALE_MAX = 32,
    JOBS_SUBSCRIBE_MAX = 64,
    /** Players of CTL_FACT_PLAYERS kept (and passed on in FACT_LIVE_PLAY). */
    JOBS_PLAYER_ROWS = 16,
    /** A build's last lines, kept to say why it failed. */
    JOBS_BUILD_TAIL = 24,
    JOBS_BUILD_TAIL_LINE = 512,
    /** Lines of a failed build or a dead server's log repeated to the panel. */
    JOBS_FAILURE_LINES = 6,
};

/** One player the game server reported (CTL_FACT_PLAYERS). */
struct ToriRSMapEdJobsPlayer
{
    char account[64];
    char display[64];
    uint32_t slot;
    uint32_t generation;
    int32_t x;
    int32_t z;
    int32_t level;
};

/** One Submit (torirs_maped_build.h "Submit"); id 0 is an empty slot. */
struct ToriRSMapEdSubmitJob
{
    uint32_t id;
    uint32_t nonce;
    uint32_t scope;
    uint32_t origin;
    uint32_t flags;
    uint32_t state;
    uint32_t outcome;
    uint32_t superseded_by;
    uint32_t generation;
    /** It absorbed a scripts-only request (from `owes_origin`): owed a
     *  scripts-only job when it ends without its scripts running. */
    int owes_scripts;
    uint32_t owes_origin;
    int64_t queued_ms;
    int64_t started_ms;
    uint32_t build_ms;
    uint32_t elapsed_ms;
    char message[512];
    /** A waiting job: what it waits for, in words, as its message says it
     *  ("" once nothing holds it). Never silently idle. */
    char waiting_for[200];
    /** The outcome's rows (restart reasons, unsubmitted inputs). */
    char rows[16][192];
    int row_count;
};

/**
 * Everything the server keeps about builds, RUN and the live link. One per
 * server (maped->jobs), so two embeds never share any of it.
 */
struct ToriRSMapEdJobs
{
    int have_runner;
    struct ToriRSMapEdBuildRunner runner;
    int have_setup;
    struct ToriRSMapEdSessionSetup setup;
    int have_link;
    struct ToriRSMapEdLiveLink link;
    int have_play;
    struct ToriRSMapEdPlayLauncher play;

    /* ---- the build in flight ---- */
    int building;
    uint32_t build_what;
    /** Started by RUN: its end advances RUN instead of only reporting. */
    int build_for_run;
    struct ToriRSMapEdBuf build_units;
    uint32_t build_unit_count;
    uint32_t build_archives[2 * JOBS_ARCHIVES_MAX];
    int build_archive_count;
    /** The build's last JOBS_BUILD_TAIL lines, a ring (oldest at
     *  build_tail_head when full). */
    char build_tail[JOBS_BUILD_TAIL][JOBS_BUILD_TAIL_LINE];
    int build_tail_head;
    int build_tail_count;
    /** The build's first diagnostic about a file (build_line_is_diagnostic),
     *  kept whole: a compile error is followed by hundreds of warnings and
     *  summaries, and the tail had lost it by the end (2026-12-13). */
    char build_first_error[JOBS_BUILD_TAIL_LINE];
    /** The packs or client-cache build whose last run failed (0 none): the
     *  session is not launched on what it left until that build passes. */
    uint32_t build_failed_what;

    /* ---- a world's pair generations (torirs_maped_live.h, jobs_pair_*) ---- */
    /** <live>/pair/generations.ini read (once per session, on first use). */
    int pair_loaded;
    /** The last generation number given out: the next build's is one more. */
    uint32_t pair_last;
    /** The newest generation that built: what a launch boots (0 none). */
    uint32_t pair_built;
    /** The generation the session's game server runs (0 none runs). */
    uint32_t pair_running;
    /** The generation the build in flight writes (0 none). */
    uint32_t pair_building;
    /** The build in flight said nothing any step reads moved since the
     *  generation it follows (`torirspack submit`'s "no change"): it
     *  published nothing, and nothing is reloaded. */
    int build_no_change;
    /** The changed set a world's build took (torirs_maped_watch_set.h):
     *  committed when it publishes or changes nothing, returned when it
     *  fails, so nothing saved is ever dropped from the next build. */
    struct ToriRSMapEdChangeList build_changes;
    int build_changes_taken;
    /** The session keeps a development store (its world's generations are
     *  <live>/devstore/gen/<n>/, built by the session's build service). */
    int store;
    /** The Submit in flight is of scripts only. */
    int run_scripts_only;
    /** The store's verifier on the generation the world runs (or the newest
     *  built while none runs): which generation, its verdict
     *  (enum DevStore_Verdict) and the verdict's first row; when it was
     *  last read (FACT_LIVE_STATUS carries them). */
    uint32_t verify_generation;
    uint32_t verify_verdict;
    /** A Submit's saves are owed to the catalog (merged on the service pass
     *  after the job answered: 0.2-0.6 s no Submit waits for). */
    int catalog_owed;
    /** When the reload in flight was sent (jobs_now_ms), for the log's split. */
    int64_t reload_sent_ms;
    /** The store's verifier, run by this server (`torirspack verify`): one at
     *  a time, only while no Submit runs (a Submit stops it), on the newest
     *  generation built (verify_wanted); verify_running is the one it checks. */
    int verify_pid;
    int verify_group;
    uint32_t verify_running;
    uint32_t verify_wanted;
    /** Since when (jobs_now_ms) no Submit, build or restart has run; 0 while
     *  one does. The verifier starts only once this is old enough. */
    int64_t verify_quiet_ms;
    char verify_row[192];
    int64_t verify_read_ms;
    /** The generation a launch booted, until its HELLO makes it running. */
    uint32_t pair_launching;
    /** The generation the reload in flight names. */
    uint32_t pair_reloading;
    /** Folders the last sweep could not delete (Windows: still in use), and
     *  when it ran (jobs_now_ms): the next one is tried a little later. */
    int pair_garbage;
    int64_t pair_swept_ms;

    /* ---- RUN ---- */
    uint32_t run_step;

    /* ---- the Submit queue (torirs_maped_submit.c) ---- */
    /** The job whose steps run now (id 0: none), and the one waiting behind
     *  it (id 0: none). Never more: waiting requests collapse into one. */
    struct ToriRSMapEdSubmitJob submit_running;
    struct ToriRSMapEdSubmitJob submit_waiting;
    /** The last job that ended, for a window that says HELLO later. */
    struct ToriRSMapEdSubmitJob submit_last;
    uint32_t submit_next_id;
    /** The running job is being cancelled: its end reads CANCELLED. */
    int submit_cancelling;
    /** What the running job's snapshot holds of the pending lists (their
     *  first N entries): what its success takes off them. A save during the
     *  job appends after the mark and stays owed to the next one. */
    int mark_squares;
    int mark_spawns;
    int mark_archives;
    int mark_others;
    /** Records, interfaces and other non-script texts saved since the last
     *  Submit of everything took them (keys): what a scripts-only Submit
     *  refuses to leave behind silently. */
    char pending_others[JOBS_SPAWNS_MAX][JOBS_SPAWN_PATH_MAX];
    int pending_other_count;

    /* ---- the controlled restart (torirs_maped_submit.c) ---- */
    /** enum jobs_restart_phase; 0 none. */
    int restart_phase;
    int64_t restart_started_ms;
    int64_t restart_phase_ms;
    /** The Submit job it finishes (0: Restart world from a window). */
    uint32_t restart_job;
    /** The players on the server when it began, to be seen back. */
    struct ToriRSMapEdJobsPlayer restart_players[JOBS_PLAYER_ROWS];
    int restart_player_count;
    /** The session's play client was running: it is started again. */
    int restart_play;
    char restart_message[512];

    /* ---- what the next reload names: everything since the last good one ---- */
    int32_t pending_squares[2 * TORIRSMAPED_BUILD_SQUARES_MAX];
    int pending_square_count;
    /** The squares saved that no client build has had yet (x, z pairs), as
     *  <live_dir>/maps_unbuilt.txt keeps them across sessions (jobs_unbuilt_*).
     *  `unbuilt_build_mark`: how many of them the client build in flight has. */
    int32_t unbuilt_squares[2 * TORIRSMAPED_BUILD_SQUARES_MAX];
    int unbuilt_square_count;
    int unbuilt_build_mark;
    /** Scratch squares whose files this RUN's build is reading (x, z pairs);
     *  jobs_run_scratch_remove takes the files back. */
    int32_t run_scratch[2 * EDITOR_DOC_SCRATCH_SLOTS];
    int run_scratch_count;
    char pending_spawns[JOBS_SPAWNS_MAX][JOBS_SPAWN_PATH_MAX];
    int pending_spawn_count;
    uint32_t pending_archives[2 * JOBS_ARCHIVES_MAX];
    int pending_archive_count;
    /** A world's RUN ended RUN_STEP_RESTART: the first restart_owed_* entries
     *  of each pending list are in the session's build, which the game server
     *  could not reload and runs once it boots on it. 0 again when one of
     *  them is saved anew (the build no longer has it) or pending is cleared. */
    int restart_owed;
    int restart_owed_squares;
    int restart_owed_spawns;
    int restart_owed_archives;
    int restart_owed_others;
    /** The session was launched while restart_owed: its HELLO is that boot. */
    int restart_launch;

    /* ---- the live link ---- */
    uint32_t live_state;
    int launched;
    char address[256];
    char ticket[256];
    char server_name[128];
    uint32_t players;
    uint32_t tick;
    char script_stamp[128];
    char servpack_stamp[128];
    char stale[JOBS_STALE_MAX][256];
    int stale_count;
    char message[1024];
    struct ToriRSMapEdBuf ctl_in;
    int hello_sent;
    time_t last_status;
    /** A CTL_RELOAD is out; its RELOAD_DONE advances RUN. */
    int reload_waiting;
    time_t reload_deadline;
    /** The last LIVE_SUBSCRIBE, re-sent when the link comes back. */
    char sub_player[64];
    uint32_t sub_varps[JOBS_SUBSCRIBE_MAX];
    int sub_count;
    int sub_active;

    /* ---- the server's players (CTL_FACT_PLAYERS) ---- */
    /** The server sent CTL_FACT_PLAYERS since this link attached: it answers
     *  CTL_PLAYERS (an older server would close the link on it). */
    int players_known;
    uint32_t logins;
    uint32_t players_active;
    struct ToriRSMapEdJobsPlayer player_rows[JOBS_PLAYER_ROWS];
    int player_row_count;
    time_t last_players;

    /* ---- the play client (torirs_maped_live.h) ---- */
    /** enum ToriRSMapEdPlayState. */
    uint32_t play_state;
    /** A window plays in a browser tab (LIVE_PLAY browser): never spawn. */
    int play_browser;
    int play_pid;
    /** The exit status of the last one that exited (-signal for a signal). */
    int play_exit;
    int play_starts;
    time_t play_started;
    /** Started while the session's ports were not up yet: spawn once they are
     *  (the client's boot needs JS5 at once), or give up at the deadline. */
    int play_wait_setup;
    time_t play_wait_deadline;
    /** When the session's ports were last probed for it (live_now_ms): the
     *  probe is a connect() per port, a few a second, not one per pump --
     *  an embed pumps every frame. */
    int64_t play_probe_ms;
    /** The login it holds once seen: (slot, generation) changes on a relog. */
    uint32_t play_slot;
    uint32_t play_generation;
    int32_t play_x;
    int32_t play_z;
    int32_t play_level;
    char play_message[256];

    /* ---- RUN's play step: the reload's outcome, finished after it ---- */
    int run_play_waiting;
    time_t run_play_deadline;
    char run_message[256];
    uint32_t run_counts[4];
    struct ToriRSMapEdBuf run_restart;
    uint32_t run_restart_count;

    /* ---- FACT_RUN_PROGRESS: this RUN's clock and the last RUN's durations ---- */
    /** When the step in `run_step` began (monotonic ms); 0 outside a RUN. */
    int64_t step_started_ms;
    /** This RUN's measured steps so far, by jobs_run_step_index. */
    uint32_t step_run_ms[4];
    /** The last RUN that finished on this session: per step, and the units its
     *  build reported (<live>/run_times.ini); 0 = unknown. */
    uint32_t step_last_ms[4];
    uint32_t build_last_units;
    int run_times_loaded;
    int64_t progress_sent_ms;
    char progress_detail[160];

    /* ---- the debugger (torirs_maped_submit.c; docs/SCRIPT_DEBUGGER.md §10) ---- */
    /** Repacks the game server asked for on a debugger's behalf
     *  (CTL_FACT_REPACK_REQ), each with the Submit job that carries it now
     *  (it follows the job that supersedes or owes it). */
    struct
    {
        uint32_t request;
        uint32_t job;
    } dbg_repacks[8];
    int dbg_repack_count;
    /** The last CTL_FACT_DEBUG_STATE, relayed to windows as FACT_LIVE_DEBUG,
     *  and the numbers the Live log narrates when they change. */
    struct ToriRSMapEdBuf dbg_state;
    int dbg_known;
    uint32_t dbg_clients;
    uint32_t dbg_generation;
    uint32_t dbg_threads;
    uint32_t dbg_zones;
    uint32_t dbg_waiting;
};

static void jobs_run_step_enter(struct ToriRSMapEd* maped, uint32_t step);
static void jobs_build_changes_end(struct ToriRSMapEd* maped, int kept);
static int64_t jobs_now_ms(void);
/* torirs_maped_watch.c, later in this unit. */
static void ToriRSMapEd_WatchNoteChanges(struct ToriRSMapEd* maped);
static void live_line(struct ToriRSMapEd* maped, const char* line, uint32_t length);
static void jobs_progress_broadcast(struct ToriRSMapEd* maped, int force);

static void jobs_live_broadcast_status(struct ToriRSMapEd* maped);
static void jobs_run_finish(
    struct ToriRSMapEd* maped,
    enum EditorHost_Status status,
    uint32_t step,
    const char* message,
    const uint32_t* counts,
    const struct ToriRSMapEdBuf* restart_rows,
    uint32_t restart_count);
static void jobs_run_reload(struct ToriRSMapEd* maped);
/* The Submit queue (torirs_maped_submit.c, compiled after this file). */
static void jobs_submit_request(
    struct ToriRSMapEd* maped,
    uint32_t scope,
    uint32_t origin,
    uint32_t flags,
    uint32_t nonce);
static void jobs_submit_run_ended(
    struct ToriRSMapEd* maped,
    enum EditorHost_Status status,
    uint32_t step,
    const char* message,
    const uint32_t* counts,
    const struct ToriRSMapEdBuf* restart_rows,
    uint32_t restart_count);

/* ------------------------------------------------------------------ */
/* Names                                                               */
/* ------------------------------------------------------------------ */

const char*
ToriRSMapEd_RunStepName(uint32_t step)
{
    if( step == TORIRSMAPED_RUN_STEP_IDLE )
        return "idle";
    if( step == TORIRSMAPED_RUN_STEP_SAVE )
        return "save";
    if( step == TORIRSMAPED_RUN_STEP_PACKS )
        return "packs";
    if( step == TORIRSMAPED_RUN_STEP_CLIENT_CACHE )
        return "client cache";
    if( step == TORIRSMAPED_RUN_STEP_RELOAD )
        return "reload";
    if( step == TORIRSMAPED_RUN_STEP_PLAY )
        return "play client";
    if( step == TORIRSMAPED_RUN_STEP_BUILD )
        return "build";
    if( step == TORIRSMAPED_RUN_STEP_RESTART )
        return "restart";
    if( step == TORIRSMAPED_RUN_STEP_DONE )
        return "done";
    return "?";
}

const char*
ToriRSMapEd_BuildWhatName(uint32_t what)
{
    if( what == TORIRSMAPED_BUILD_PACKS )
        return "packs";
    if( what == TORIRSMAPED_BUILD_CLIENT_CACHE )
        return "client cache";
    if( what == TORIRSMAPED_BUILD_CHECK )
        return "check";
    if( what == TORIRSMAPED_BUILD_RUN )
        return "packs and client cache";
    if( what == TORIRSMAPED_BUILD_QUEST_SCAFFOLD )
        return "quest scaffold";
    if( what == TORIRSMAPED_BUILD_QUEST_GATE )
        return "quest gate";
    if( what == TORIRSMAPED_BUILD_PUBLISH )
        return "publish";
    return "?";
}


/* ------------------------------------------------------------------ */
/* The session                                                            */
/* ------------------------------------------------------------------ */

#ifdef _WIN32
/** The PATH directories a Windows build needs (struct ToriRSMapEdSessionSetup
 *  build_path): the toolchain's bin (`repo_root` names the toolchain's root
 *  here), and the directory of sh.exe --
 *  found on PATH, else where Git for Windows installs it, the places
 *  scripts/windows_toolchain.ps1 looks. */
static void
build_windows_path(
    const char* repo_root,
    char* out,
    size_t out_size)
{
    static const char* const k_git_bins[] = { "C:/Program Files/Git/usr/bin", "C:/Program Files (x86)/Git/usr/bin",
        NULL };
    char sh[MAX_PATH];
    char* file_part = NULL;
    size_t at;

    at = (size_t)snprintf(out, out_size, "%s/bin", repo_root);
    if( SearchPathA(NULL, "sh.exe", NULL, sizeof(sh), sh, &file_part) && file_part )
    {
        file_part[0] = '\0';
        snprintf(out + at, out_size - at, ";%s", sh);
        return;
    }
    for( int i = 0; k_git_bins[i]; i++ )
    {
        snprintf(sh, sizeof(sh), "%s/sh.exe", k_git_bins[i]);
        if( GetFileAttributesA(sh) != INVALID_FILE_ATTRIBUTES )
        {
            snprintf(out + at, out_size - at, ";%s", k_git_bins[i]);
            return;
        }
    }
}
#endif

void
ToriRSMapEd_SetupDefaults(
    struct ToriRSMapEdSessionSetup* setup,
    const char* repo_root,
    const char* content_dir,
    const char* live_dir)
{
    assert(setup);
    assert(repo_root);
    assert(content_dir);
    assert(live_dir);

    memset(setup, 0, sizeof(*setup));
    snprintf(setup->repo_root, sizeof(setup->repo_root), "%s", repo_root);
    snprintf(setup->content_dir, sizeof(setup->content_dir), "%s", content_dir);
    snprintf(setup->live_dir, sizeof(setup->live_dir), "%s", live_dir);
    snprintf(setup->rev, sizeof(setup->rev), "osrs243");
    snprintf(setup->base_cache, sizeof(setup->base_cache), "%s/cache.%s", repo_root, setup->rev);
#ifdef _WIN32
    /* The Windows lane's names (build_windows.ps1, src/platform/platform.mk:
     * PLATFORM=win64, objects under build_win64*, .exe), and the toolchain
     * the repository carries rather than a `make` on PATH: an editor started
     * from Explorer or the launcher has no MinGW on PATH. TORIRS_TOOLCHAIN
     * (make.ps1's) names another copy. */
    {
        const char* toolchain = getenv("TORIRS_TOOLCHAIN");
        char root[TORIRSMAPED_SETUP_PATH_MAX];
        if( toolchain && toolchain[0] )
            snprintf(root, sizeof(root), "%s", toolchain);
        else
            snprintf(root, sizeof(root), "%s/toolchains/mingw64", repo_root);
        snprintf(setup->make, sizeof(setup->make), "%s/bin/mingw32-make.exe", root);
        if( GetFileAttributesA(setup->make) == INVALID_FILE_ATTRIBUTES )
            snprintf(setup->make, sizeof(setup->make), "mingw32-make");
        build_windows_path(root, setup->build_path, sizeof(setup->build_path));
    }
    snprintf(setup->server_bin, sizeof(setup->server_bin), "%s/src/build_win64_opt/torirsserver.exe", repo_root);
    snprintf(setup->js5_bin, sizeof(setup->js5_bin), "%s/src/build_win64_opt/js5_server.exe", repo_root);
    snprintf(setup->io_bin, sizeof(setup->io_bin), "%s/src/build_win64/io_server.exe", repo_root);
#else
    snprintf(setup->make, sizeof(setup->make), "make");
    snprintf(setup->server_bin, sizeof(setup->server_bin), "%s/src/build_opt/torirsserver", repo_root);
    snprintf(setup->js5_bin, sizeof(setup->js5_bin), "%s/src/build_opt/js5_server", repo_root);
    snprintf(setup->io_bin, sizeof(setup->io_bin), "%s/src/build/io_server", repo_root);
#endif
    snprintf(setup->io_root, sizeof(setup->io_root), "%s/build-web", repo_root);
    setup->game_port = 43620;
    setup->js5_port = 43621;
    setup->io_port = 43622;
#ifdef _WIN32
    /* The editor is the game client: the play client is this binary. */
    if( !GetModuleFileNameA(NULL, setup->play_bin, sizeof(setup->play_bin)) )
        snprintf(setup->play_bin, sizeof(setup->play_bin), "%s/dist/win64/torirs.exe", repo_root);
#else
    snprintf(setup->play_bin, sizeof(setup->play_bin), "%s/src/torirs", repo_root);
#endif
    snprintf(setup->play_manifest, sizeof(setup->play_manifest), "%s/manifests/manifest_%s.ini", repo_root,
        setup->rev);
    snprintf(setup->play_fixture, sizeof(setup->play_fixture), "%s/test/quests/fixtures/fresh_lumbridge.ini",
        repo_root);
}

/** `path` resolved when it exists, else its parent resolved plus the last
 *  component (a live dir not made yet still compares truthfully). */
static void
build_resolve(
    const char* path,
    char* out,
    size_t out_size)
{
#if TORIRSMAPED_JOBS_NATIVE
    char resolved[PATH_MAX];
    if( jobs_realpath(path, resolved) )
    {
        snprintf(out, out_size, "%s", resolved);
        return;
    }
    {
        char parent[PATH_MAX];
        const char* slash = strrchr(path, '/');
        if( slash && slash != path )
        {
            snprintf(parent, sizeof(parent), "%.*s", (int)(slash - path), path);
            if( jobs_realpath(parent, resolved) )
            {
                snprintf(out, out_size, "%s%s", resolved, slash);
                return;
            }
        }
    }
#endif
    snprintf(out, out_size, "%s", path);
}

int
ToriRSMapEd_SetupValid(
    const struct ToriRSMapEdSessionSetup* setup,
    char* why,
    size_t why_size)
{
    char live[TORIRSMAPED_SETUP_PATH_MAX + 256];
    char content[TORIRSMAPED_SETUP_PATH_MAX + 256];
    size_t content_length;

    assert(setup);
    assert(why);

    why[0] = '\0';
    if( !setup->repo_root[0] || !setup->content_dir[0] || !setup->live_dir[0] )
    {
        snprintf(why, why_size, "the session needs a repo root, a content dir and a live dir");
        return 0;
    }
    build_resolve(setup->live_dir, live, sizeof(live));
    build_resolve(setup->content_dir, content, sizeof(content));
    content_length = strlen(content);
    while( content_length > 1 && content[content_length - 1] == '/' )
        content[--content_length] = '\0';
    if( strncmp(live, content, content_length) == 0
        && (live[content_length] == '\0' || live[content_length] == '/') )
    {
        snprintf(why, why_size, "the live dir %s is inside the content tree %s: a build would write "
                                "into the tree it reads",
            live, content);
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Commands                                                            */
/* ------------------------------------------------------------------ */

static void
build_arg(
    struct ToriRSMapEdBuildCommand* command,
    const char* format,
    const char* a,
    const char* b)
{
    assert(command->argc < TORIRSMAPED_BUILD_ARGV_MAX);
    snprintf(command->argv[command->argc], sizeof(command->argv[0]), format, a, b);
    command->argc++;
}

int
ToriRSMapEd_BuildCommand(
    const struct ToriRSMapEdSessionSetup* setup,
    const struct ToriRSMapEdBuildJob* job,
    struct ToriRSMapEdBuildCommand* out)
{
    assert(setup);
    assert(job);
    assert(out);

    int const packs = job->what == TORIRSMAPED_BUILD_PACKS || job->what == TORIRSMAPED_BUILD_RUN;
    int const client = job->what == TORIRSMAPED_BUILD_CLIENT_CACHE || job->what == TORIRSMAPED_BUILD_RUN;

    memset(out, 0, sizeof(*out));
    if( ToriRSMapEd_BuildWhatTakesQuest(job->what) )
    {
        /* src/maped/shop-quest.mk: the quest board's targets run the quest
         * gate's own tools from the repository root. The quest lands on
         * make's command line, so only a valid one gets this far. */
        assert(ToriRSMapEd_BuildQuestValid(job->quest));
        build_arg(out, "%s%s", setup->make[0] ? setup->make : "make", "");
        build_arg(out, "-C%s%s", "", "");
        build_arg(out, "%s/src%s", setup->repo_root, "");
        build_arg(out, "--no-print-directory%s%s", "", "");
        build_arg(out, "%s%s",
            job->what == TORIRSMAPED_BUILD_QUEST_SCAFFOLD ? "maped-quest-scaffold" : "maped-quest-gate", "");
        build_arg(out, "MAPED_QUEST=%s%s", job->quest, "");
        build_arg(out, "TORIRSSERVER_CONTENT_DIR=%s%s", setup->content_dir, "");
        /* The session's own object folder: its tools, not the makefile's default. */
        if( setup->obj_base[0] )
            build_arg(out, "PLATFORM_OBJ_BASE=%s%s", setup->obj_base, "");
        build_arg(out, "OBJVERIFY_SKIP=1%s%s", "", "");
        return 1;
    }
    if( job->what == TORIRSMAPED_BUILD_CHECK )
    {
        /* src/maped/records.mk (workbench 6.6): the Triggers panel's and the
         * builders' Check runs here so the window never waits on a compiler.
         * Everything it writes is under the session's live directory. */
        build_arg(out, "%s%s", setup->make[0] ? setup->make : "make", "");
        build_arg(out, "-C%s%s", "", "");
        build_arg(out, "%s/src%s", setup->repo_root, "");
        build_arg(out, "--no-print-directory%s%s", "", "");
        build_arg(out, "maped-script-check%s%s", "", "");
        build_arg(out, "TORIRSSERVER_CONTENT_DIR=%s%s", setup->content_dir, "");
        /* The session's own object folder: its tools, not the makefile's default. */
        if( setup->obj_base[0] )
            build_arg(out, "PLATFORM_OBJ_BASE=%s%s", setup->obj_base, "");
        build_arg(out, "MAPED_CHECK_DIR=%s/check%s", setup->live_dir, "");
        /* On a world, Check compiles what the world compiles (its
         * script.packsources), as RUN's build does. */
        if( Editor_AllocPackRevconfig()[0] )
            build_arg(out, "MAPED_PACK_REVCONFIG=%s%s", Editor_AllocPackRevconfigLabel(), "");
        build_arg(out, "OBJVERIFY_SKIP=1%s%s", "", "");
        return 1;
    }
    if( job->what == TORIRSMAPED_BUILD_PUBLISH )
    {
        /* The generation the world runs, materialized beside the store; only
         * a store session has one (the runner names it in pair_generation). */
        char tool[TORIRSMAPED_SETUP_PATH_MAX + 64];
        char number[16];
#ifdef _WIN32
        const char* const exe = ".exe";
#else
        const char* const exe = "";
#endif
        if( !job->store || job->pair_generation == 0 )
            return 0;
        snprintf(tool, sizeof(tool), "%s/src/%s_opt/torirspack%s", setup->repo_root,
            setup->obj_base[0] ? setup->obj_base : "build", exe);
        snprintf(number, sizeof(number), "%u", (unsigned)job->pair_generation);
        build_arg(out, "%s%s", tool, "");
        build_arg(out, "materialize%s%s", "", "");
        build_arg(out, "--session%s%s", "", "");
        build_arg(out, "%s%s", setup->live_dir, "");
        build_arg(out, "--generation%s%s", "", "");
        build_arg(out, "%s%s", number, "");
        build_arg(out, "--out%s%s", "", "");
        build_arg(out, "%s/publish/%s", setup->live_dir, number);
        return 1;
    }
    /* Any other number has no command: one this server never knew, and the
     * reserved 4 (torirs_maped_build.h). Both runners answer UNSUPPORTED. */
    if( !packs && !client )
        return 0;

    /* A world's pair after the session's first build: the Submit driver
     * that `make maped-world-pair` runs after its tools step, run directly
     * from the session's object folder (src/maped/live-editor.mk). Its
     * failures read as the recipe's did ("maped-world-pair: ...", the
     * tools' own lines). */
    if( job->tools_built && setup->obj_base[0] && Editor_AllocActiveWorld() && job->pair_generation > 0 )
    {
        char tool[TORIRSMAPED_SETUP_PATH_MAX + 64];
        char generation[16];
#ifdef _WIN32
        const char* const exe = ".exe";
#else
        const char* const exe = "";
#endif
        snprintf(tool, sizeof(tool), "%s/src/%s_opt/torirspack%s", setup->repo_root, setup->obj_base, exe);
        build_arg(out, "%s%s", tool, "");
        build_arg(out, "submit%s%s", "", "");
        build_arg(out, "--content%s%s", "", "");
        build_arg(out, "%s%s", setup->content_dir, "");
        build_arg(out, "--world%s%s", "", "");
        build_arg(out, "%s%s", Editor_AllocPackRevconfigLabel(), "");
        snprintf(generation, sizeof(generation), "%u", (unsigned)job->pair_generation);
        build_arg(out, "--pair-out%s%s", "", "");
        build_arg(out, "%s/pair/%s", setup->live_dir, generation);
        if( job->pair_previous > 0 )
        {
            snprintf(generation, sizeof(generation), "%u", (unsigned)job->pair_previous);
            build_arg(out, "--pair-previous%s%s", "", "");
            build_arg(out, "%s/pair/%s", setup->live_dir, generation);
        }
        build_arg(out, "--repo%s%s", "", "");
        build_arg(out, "%s%s", setup->repo_root, "");
        /* make's TORIRSSERVER_CACHE_BASE for a world: the revision's cache
         * in the repository. */
        build_arg(out, "--cache-base%s%s", "", "");
        build_arg(out, "%s/cache.%s", setup->repo_root, setup->rev);
        snprintf(tool, sizeof(tool), "%s/src/%s_opt/sscompile%s", setup->repo_root, setup->obj_base, exe);
        build_arg(out, "--sscompile%s%s", "", "");
        build_arg(out, "%s%s", tool, "");
        return 1;
    }

    build_arg(out, "%s%s", setup->make[0] ? setup->make : "make", "");
    build_arg(out, "-C%s%s", "", "");
    build_arg(out, "%s/src%s", setup->repo_root, "");
    build_arg(out, "--no-print-directory%s%s", "", "");
    /* maped-run-build's two halves run side by side in this one make: a
     * second make under it parsed src/makefile again (0.45 s a RUN). */
    if( job->what == TORIRSMAPED_BUILD_RUN )
        build_arg(out, "-j2%s%s", "", "");
    /* src/maped/live-editor.mk: maped-live-packs seeds a brand-new session from
     * the tree's own pack outputs, then tools/build_packs.py under the
     * project's own target (the script pack and the server pack,
     * incremental); maped-client-cache is cachepack pack
     * --incremental into the live cache, then the named map squares;
     * maped-run-build is both at once under -j2. */
    if( job->what == TORIRSMAPED_BUILD_PACKS )
        build_arg(out, "maped-live-packs%s%s", "", "");
    else if( job->what == TORIRSMAPED_BUILD_CLIENT_CACHE )
        build_arg(out, "maped-client-cache%s%s", "", "");
    else
        build_arg(out, "maped-run-build%s%s", "", "");
    build_arg(out, "TORIRSSERVER_CONTENT_DIR=%s%s", setup->content_dir, "");
    /* The session's own object folder: its tools, not the makefile's default. */
    if( setup->obj_base[0] )
        build_arg(out, "PLATFORM_OBJ_BASE=%s%s", setup->obj_base, "");
    /* The manifest's pack revconfig, regenerated first (maped-pack-revconfig). */
    if( Editor_AllocPackRevconfig()[0] )
        build_arg(out, "MAPED_PACK_REVCONFIG=%s%s", Editor_AllocPackRevconfigLabel(), "");
    /* A world's RUN builds its pair into a folder of its own, the job's
     * generation, its build state inside it (maped-world-pair;
     * torirs_maped_live.c boots and reloads it), following the last good
     * generation when there is one. */
    if( Editor_AllocActiveWorld() )
    {
        char generation[16];
        assert(job->pair_generation > 0);
        snprintf(generation, sizeof(generation), "%u", (unsigned)job->pair_generation);
        build_arg(out, "MAPED_PAIR_OUT=%s/pair/%s", setup->live_dir, generation);
        if( job->pair_previous > 0 )
        {
            snprintf(generation, sizeof(generation), "%u", (unsigned)job->pair_previous);
            build_arg(out, "MAPED_PAIR_PREVIOUS=%s/pair/%s", setup->live_dir, generation);
        }
    }
    if( packs )
    {
        build_arg(out, "TORIRSSERVER_SCRIPT_OUT=%s/scripts%s", setup->live_dir, "");
        build_arg(out, "SERVPACK_OUT=%s/servpack%s", setup->live_dir, "");
    }
    if( client && !Editor_AllocActiveWorld() )
    {
        build_arg(out, "MAPED_LIVE_CACHE=%s/cache%s", setup->live_dir, "");
        build_arg(out, "TORIRSSERVER_CACHE_BASE=%s%s", setup->base_cache, "");
        build_arg(out, "MAPED_CACHE_REV=%s%s", setup->rev, "");
        if( job->square_count > 0 )
            build_arg(out, "MAPED_MAP_ARCHIVES=%s/map_archives.txt%s", setup->live_dir, "");
        else
            build_arg(out, "MAPED_MAP_ARCHIVES=%s%s", "", "");
    }
    /* Nothing of the object directory is compiled by these targets: the
     * verifier's half second per make is not owed (src/makefile). */
    build_arg(out, "OBJVERIFY_SKIP=1%s%s", "", "");
    return 1;
}

int
ToriRSMapEd_BuildCommandFormat(
    const struct ToriRSMapEdBuildCommand* command,
    char* out,
    size_t out_size)
{
    size_t at = 0;

    assert(command);
    assert(out);
    assert(out_size > 0);

    out[0] = '\0';
    for( int i = 0; i < command->argc; i++ )
    {
        const char* arg = command->argv[i];
        int plain = arg[0] != '\0';
        for( const char* p = arg; *p; p++ )
        {
            if( !(*p == '/' || *p == '.' || *p == '-' || *p == '_' || *p == '=' || *p == ':'
                    || *p == ',' || (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z')
                    || (*p >= 'A' && *p <= 'Z')) )
                plain = 0;
        }
        if( at + 1 < out_size && i > 0 )
            out[at++] = ' ';
        if( plain )
            at += (size_t)snprintf(out + at, at < out_size ? out_size - at : 0, "%s", arg);
        else
        {
            /* single-quoted, with ' as '\'' */
            if( at + 1 < out_size )
                out[at++] = '\'';
            for( const char* p = arg; *p; p++ )
            {
                if( *p == '\'' )
                    at += (size_t)snprintf(out + at, at < out_size ? out_size - at : 0, "'\\''");
                else if( at + 1 < out_size )
                    out[at++] = *p;
            }
            if( at + 1 < out_size )
                out[at++] = '\'';
        }
        if( at >= out_size )
        {
            out[out_size - 1] = '\0';
            return (int)(out_size - 1);
        }
        out[at] = '\0';
    }
    return (int)at;
}

int
ToriRSMapEd_BuildWriteMapList(
    const struct ToriRSMapEdSessionSetup* setup,
    const struct ToriRSMapEdBuildJob* job)
{
    char path[TORIRSMAPED_SETUP_PATH_MAX + 32];
    char temporary[TORIRSMAPED_SETUP_PATH_MAX + 40];
    FILE* file;
    int ok = 1;

    assert(setup);
    assert(job);
    assert(job->squares || job->square_count == 0);

    snprintf(path, sizeof(path), "%s/map_archives.txt", setup->live_dir);
    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    file = fopen(temporary, "wb");
    if( !file )
        return 0;
    fprintf(file, "# The squares the editor saved since the last client build "
                  "(torirsmaped/torirs_maped_build.h).\n");
    for( int i = 0; i < job->square_count; i++ )
    {
        int const x = job->squares[2 * i];
        int const z = job->squares[2 * i + 1];
        if( x < 0 || x > 255 || z < 0 || z > 255 )
            continue;
        if( fprintf(file, "maps=%d\n", (x << 8) | z) < 0 )
            ok = 0;
    }
    if( fclose(file) != 0 )
        ok = 0;
    return ok && build_replace_file(temporary, path) == 0;
}

int
ToriRSMapEd_BuildParseChanged(
    const char* text,
    size_t length,
    const struct ToriRSMapEdBuildSink* sink)
{
    size_t at = 0;
    int rows = 0;

    assert(text || length == 0);
    assert(sink);

    while( at < length )
    {
        char line[256];
        size_t end = at;
        unsigned table;
        unsigned archive;
        char type[64];

        while( end < length && text[end] != '\n' )
            end++;
        if( end - at >= sizeof(line) )
            return -1;
        memcpy(line, text + at, end - at);
        line[end - at] = '\0';
        at = end + 1;
        if( !line[0] )
            continue;
        if( sscanf(line, "archive %u %u %63s", &table, &archive, type) != 3 )
            return -1;
        if( sink->archive )
            sink->archive(sink->user, (uint32_t)table, (uint32_t)archive);
        rows++;
    }
    return rows;
}

/* ---- the server pack's manifest diff -------------------------------------- */

/* One `archive <index> <archive> <hash> <rev> <type>` line of a server-pack
 * manifest (docs/serverpack.md "The manifests"). */
struct build_servpack_row
{
    uint32_t index;
    uint32_t archive;
    unsigned long long hash;
};

static int
build_servpack_row_compare(
    const void* a,
    const void* b)
{
    const struct build_servpack_row* left = a;
    const struct build_servpack_row* right = b;

    if( left->index != right->index )
        return left->index < right->index ? -1 : 1;
    if( left->archive != right->archive )
        return left->archive < right->archive ? -1 : 1;
    return 0;
}

/* Every archive line of `text`, sorted. Returns the row count (*out owned by
 * the caller, NULL for none), or -1 when the text is not a server-pack
 * manifest. */
static int
build_servpack_rows(
    const char* text,
    size_t length,
    struct build_servpack_row** out)
{
    struct build_servpack_row* rows = NULL;
    int count = 0;
    int capacity = 0;
    size_t at = 0;
    int header = 0;

    assert(text || length == 0);
    assert(out);
    *out = NULL;
    while( at < length )
    {
        char line[512];
        size_t end = at;
        unsigned index;
        unsigned archive;
        unsigned long long hash;

        while( end < length && text[end] != '\n' )
            end++;
        if( end - at < sizeof(line) )
        {
            memcpy(line, text + at, end - at);
            line[end - at] = '\0';
        }
        else
            line[0] = '\0'; /* an input path that long is no archive line */
        at = end + 1;
        if( strncmp(line, "torirs-server-pack ", 19) == 0 )
            header = 1;
        if( strncmp(line, "archive ", 8) != 0 )
            continue;
        if( sscanf(line, "archive %u %u %llx", &index, &archive, &hash) != 3 )
        {
            free(rows);
            return -1;
        }
        if( count == capacity )
        {
            capacity = capacity ? capacity * 2 : 4096;
            rows = realloc(rows, (size_t)capacity * sizeof(*rows));
            assert(rows);
        }
        rows[count].index = index;
        rows[count].archive = archive;
        rows[count].hash = hash;
        count++;
    }
    if( !header )
    {
        free(rows);
        return -1;
    }
    if( count > 1 )
        qsort(rows, (size_t)count, sizeof(*rows), build_servpack_row_compare);
    *out = rows;
    return count;
}

uint32_t
ToriRSMapEd_BuildServPackReloadGroup(
    uint32_t index,
    uint32_t archive)
{
    /* The defaults (192) and client-id (193) groups hold one archive per
     * config kind, at archive = kind: the server reloads a kind whole, so the
     * row names the kind's band group, which it reads as that kind. */
    if( (index == 192u || index == 193u) && archive < 64u )
        return archive;
    return index;
}

int
ToriRSMapEd_BuildServPackDiff(
    const char* before,
    size_t before_length,
    const char* after,
    size_t after_length,
    const struct ToriRSMapEdBuildSink* sink,
    int* out_groups)
{
    struct build_servpack_row* old_rows;
    struct build_servpack_row* new_rows;
    int old_count;
    int new_count;
    int i = 0;
    int j = 0;
    int changed = 0;
    /* One reload row per group: a kind is replaced whole, so 400 changed
     * archives of loc are still one row. */
    uint8_t named[256];

    assert(sink);
    assert(out_groups);
    *out_groups = 0;
    old_count = build_servpack_rows(before, before_length, &old_rows);
    if( old_count < 0 )
        return -1;
    new_count = build_servpack_rows(after, after_length, &new_rows);
    if( new_count < 0 )
    {
        free(old_rows);
        return -1;
    }
    memset(named, 0, sizeof(named));
    while( i < old_count || j < new_count )
    {
        int order;
        uint32_t index;
        uint32_t archive;
        uint32_t group;

        if( i >= old_count )
            order = 1;
        else if( j >= new_count )
            order = -1;
        else
            order = build_servpack_row_compare(&old_rows[i], &new_rows[j]);
        if( order == 0 )
        {
            int same = old_rows[i].hash == new_rows[j].hash;
            index = new_rows[j].index;
            archive = new_rows[j].archive;
            i++;
            j++;
            if( same )
                continue;
        }
        else if( order < 0 )
        {
            /* gone from the new pack */
            index = old_rows[i].index;
            archive = old_rows[i].archive;
            i++;
        }
        else
        {
            /* new in the new pack */
            index = new_rows[j].index;
            archive = new_rows[j].archive;
            j++;
        }
        changed++;
        group = ToriRSMapEd_BuildServPackReloadGroup(index, archive);
        if( group > 254u || named[group] )
            continue;
        named[group] = 1;
        (*out_groups)++;
        if( sink->archive )
            sink->archive(sink->user, TORIRSMAPED_RELOAD_SERVPACK_INDEX, group);
    }
    free(old_rows);
    free(new_rows);
    return changed;
}

#if TORIRSMAPED_JOBS_NATIVE
/* `path` read whole into a malloc'd buffer (NUL-terminated), or NULL. Only
 * the native runner reads a file (the server pack's manifest before and
 * after a packs build), so the web, which has no runner, carries no copy. */
static char*
build_read_whole(
    const char* path,
    size_t* out_length)
{
    FILE* file = fopen(path, "rb");
    char* text;
    long size;

    *out_length = 0;
    if( !file )
        return NULL;
    if( fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0 )
    {
        fclose(file);
        return NULL;
    }
    text = malloc((size_t)size + 1);
    assert(text);
    if( fread(text, 1, (size_t)size, file) != (size_t)size )
    {
        free(text);
        fclose(file);
        return NULL;
    }
    fclose(file);
    text[size] = '\0';
    *out_length = (size_t)size;
    return text;
}
#endif /* TORIRSMAPED_JOBS_NATIVE */

/** `needle` in `text`, ignoring ASCII case. */
static int
build_has_word(
    const char* text,
    const char* needle)
{
    size_t const length = strlen(needle);
    for( const char* p = text; *p; p++ )
    {
        size_t i = 0;
        while( i < length && p[i]
               && (p[i] | 0x20) == (needle[i] | 0x20) )
            i++;
        if( i == length )
            return 1;
    }
    return 0;
}

/** The program a line's first word names when it is `<program>:` or
 *  `<program>[N]:` ("mingw32-make: ***", "/usr/bin/make[2]: Leaving",
 *  "torirspack: ..."): its name without directory or ".exe", lower case,
 *  into `out` ("" when the line does not start that way). */
static void
build_line_program(
    const char* line,
    char* out,
    size_t out_size)
{
    const char* start;
    const char* end;
    const char* name;
    size_t length;

    out[0] = '\0';
    while( *line == ' ' || *line == '\t' )
        line++;
    start = line;
    end = start;
    /* A Windows path's drive ("C:\...\mingw32-make.exe: ***") is not the
     * colon after the program. */
    if( ((start[0] | 0x20) >= 'a' && (start[0] | 0x20) <= 'z') && start[1] == ':'
        && (start[2] == '/' || start[2] == '\\') )
        end = start + 2;
    while( *end && *end != ':' && *end != '[' && *end != ' ' && *end != '\t' )
        end++;
    if( end == start || (*end != ':' && *end != '[') )
        return;
    if( *end == '[' )
    {
        const char* close = strchr(end, ']');
        if( !close || close[1] != ':' )
            return;
    }
    name = start;
    for( const char* p = start; p < end; p++ )
        if( *p == '/' || *p == '\\' )
            name = p + 1;
    length = (size_t)(end - name);
    if( length > 4 && (name[length - 4] == '.') && (name[length - 3] | 0x20) == 'e'
        && (name[length - 2] | 0x20) == 'x' && (name[length - 1] | 0x20) == 'e' )
        length -= 4;
    if( length == 0 || length >= out_size )
        return;
    for( size_t i = 0; i < length; i++ )
        out[i] = (char)(name[i] >= 'A' && name[i] <= 'Z' ? name[i] | 0x20 : name[i]);
    out[length] = '\0';
}

/** make's own words about a failure ("make: *** [x] Error 2", "make[1]:
 *  Leaving directory", and on Windows "mingw32-make: *** ...") and step
 *  banners say nothing a person needs. */
static int
build_line_is_noise(const char* line)
{
    char program[64];
    size_t length;

    while( *line == ' ' || *line == '\t' )
        line++;
    if( !line[0] )
        return 1;
    build_line_program(line, program, sizeof(program));
    length = strlen(program);
    if( length >= 4 && strcmp(program + length - 4, "make") == 0 )
        return 1;
    if( strncmp(line, "== ", 3) == 0 )
        return 1;
    return 0;
}

/** 1 when `line` is one of the build's own tools speaking ("torirspack:
 *  <dir> already holds a cache", "sscompile: 2 errors", "cachepack: ...",
 *  a maped-* target's refusal): the reason a person needs, where make's
 *  "Error 1" after it only says that something failed. */
static int
build_line_is_tool(const char* line)
{
    static const char* const tools[] = { "torirspack", "sscompile", "cachepack", "torirsserver",
        "maped-world-pair", "maped-pack-revconfig", "maped-client-cache", "maped-live-seed", NULL };
    char program[64];

    build_line_program(line, program, sizeof(program));
    for( int t = 0; tools[t]; t++ )
    {
        if( strcmp(program, tools[t]) == 0 )
            return 1;
    }
    return 0;
}

/** 1 when `line` reads as a tool's diagnostic about a file, `<file>:<line>:`
 *  and not a warning or a note: sscompile's "sscompile: quest.rs2:12: error:
 *  unknown proc", cachepack's "torirslive.enum:16: duplicate config: x". */
static int
build_line_is_diagnostic(const char* line)
{
    const char* colon = strchr(line, ':');

    if( build_line_is_noise(line) )
        return 0;
    while( colon )
    {
        const char* digit = colon + 1;
        if( *digit >= '0' && *digit <= '9' )
        {
            while( *digit >= '0' && *digit <= '9' )
                digit++;
            if( *digit == ':' && colon > line )
                return !build_has_word(digit, "warning") && !build_has_word(digit, "note:");
        }
        colon = strchr(colon + 1, ':');
    }
    return 0;
}

int
ToriRSMapEd_BuildFailureLine(
    const char* const* lines,
    int count,
    char* out,
    size_t out_size)
{
    static const char* const words[] = { "error", "failed", "refus", "cannot", "missing", "not found",
        "lacks", "undefined", "unknown", "already holds", "does not", "no such" };
    int fallback = -1;

    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    if( count <= 0 )
        return 0;
    assert(lines);
    /* The failing tool's own words first: a compiler's first diagnostic
     * (the rest often follow from it), then the last line a tool of the
     * build said about a failure. make's "*** [maped-world-pair] Error 1"
     * was what a Windows RUN reported (2026-12-13), the torirspack line
     * above it unread. */
    for( int i = 0; i < count; i++ )
    {
        if( build_line_is_diagnostic(lines[i]) )
        {
            snprintf(out, out_size, "%s", lines[i]);
            return 1;
        }
    }
    for( int i = count - 1; i >= 0; i-- )
    {
        int failure = 0;
        if( !build_line_is_tool(lines[i]) )
            continue;
        for( size_t w = 0; w < sizeof(words) / sizeof(words[0]); w++ )
            failure |= build_has_word(lines[i], words[w]);
        if( failure )
        {
            snprintf(out, out_size, "%s", lines[i]);
            return 1;
        }
    }
    for( int i = count - 1; i >= 0; i-- )
    {
        if( build_line_is_noise(lines[i]) )
            continue;
        if( fallback < 0 )
            fallback = i;
        for( size_t w = 0; w < sizeof(words) / sizeof(words[0]); w++ )
        {
            if( build_has_word(lines[i], words[w]) )
            {
                snprintf(out, out_size, "%s", lines[i]);
                return 1;
            }
        }
    }
    if( fallback < 0 )
        return 0;
    snprintf(out, out_size, "%s", lines[fallback]);
    return 1;
}

int
ToriRSMapEd_BuildLineUnit(
    const char* line,
    char* out,
    size_t out_size)
{
    static const char* const prefixes[] = { "compiled ", "cachepack: repacked " };

    assert(line);
    assert(out);

    for( size_t p = 0; p < sizeof(prefixes) / sizeof(prefixes[0]); p++ )
    {
        size_t const n = strlen(prefixes[p]);
        const char* start;
        const char* end;
        if( strncmp(line, prefixes[p], n) != 0 )
            continue;
        start = line + n;
        while( *start == ' ' )
            start++;
        /* the unit ends at the first space (its "— why" follows) */
        end = start;
        while( *end && *end != ' ' )
            end++;
        if( end == start )
            return 0;
        snprintf(out, out_size, "%.*s", (int)(end - start), start);
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Processes (native only)                                             */
/* ------------------------------------------------------------------ */

#if TORIRSMAPED_JOBS_NATIVE

/** 1 when the environment entry `entry` ("NAME=VALUE") is named by `drop`:
 *  "NAME" drops exactly NAME, "PREFIX*" every name starting with PREFIX. */
static int
jobs_env_dropped(
    const char* entry,
    const char* const* drop)
{
    const char* eq = strchr(entry, '=');
    size_t const name = eq ? (size_t)(eq - entry) : strlen(entry);

    for( int d = 0; drop && drop[d]; d++ )
    {
        size_t const length = strlen(drop[d]);
        if( length > 0 && drop[d][length - 1] == '*' )
        {
            if( name >= length - 1 && strncmp(entry, drop[d], length - 1) == 0 )
                return 1;
        }
        else if( length == name && strncmp(entry, drop[d], name) == 0 )
            return 1;
    }
    return 0;
}

/** 1 when the first `length` bytes of two environment names are the same
 *  name. Windows names are case-insensitive, and the one that matters here is
 *  spelled "Path" in a process started from Explorer, cmd or PowerShell and
 *  "PATH" in one started from a POSIX shell: compared exactly, a layered
 *  "PATH=" left the inherited "Path=" in the block ahead of it, and the
 *  loader reads the first. */
static int
jobs_env_same_name(
    const char* a,
    const char* b,
    size_t length)
{
#ifdef _WIN32
    return _strnicmp(a, b, length) == 0;
#else
    return strncmp(a, b, length) == 0;
#endif
}

/** A child's environment: this process's minus what `drop` names
 *  (jobs_env_dropped), with `extra_env` ("K=V", NULL-terminated, may be
 *  NULL) layered over it. The array is owned (free it); the strings are
 *  borrowed from environ and `extra_env`. */
static char**
jobs_env_build(
    const char* const* extra_env,
    const char* const* drop)
{
    int base = 0;
    int extra = 0;
    int n = 0;
    char** env;

    while( environ[base] )
        base++;
    while( extra_env && extra_env[extra] )
        extra++;
    env = malloc((size_t)(base + extra + 1) * sizeof(char*));
    assert(env);
    for( int i = 0; i < base; i++ )
    {
        const char* eq = strchr(environ[i], '=');
        size_t const name = eq ? (size_t)(eq - environ[i]) : strlen(environ[i]);
        int replaced = jobs_env_dropped(environ[i], drop);
        for( int e = 0; e < extra && !replaced; e++ )
        {
            if( jobs_env_same_name(extra_env[e], environ[i], name) && extra_env[e][name] == '=' )
                replaced = 1;
        }
        if( !replaced )
            env[n++] = environ[i];
    }
    for( int e = 0; e < extra; e++ )
        env[n++] = (char*)extra_env[e];
    env[n] = NULL;
    return env;
}

/** "PATH=<session build_path><sep><this process's PATH>", owned (free it), or
 *  NULL when the session names no build_path. What a build's tools need to
 *  start is what the binaries it links need to start: on Windows the session's
 *  servers and tools are linked without -static, so each imports the
 *  toolchain's libwinpthread-1.dll, and an editor started from anything but
 *  a shell with MinGW on its PATH launched a game server the loader ended
 *  before main (status -1073741515, STATUS_DLL_NOT_FOUND, an empty log). */
static char*
jobs_setup_path_env(const struct ToriRSMapEdSessionSetup* setup)
{
#ifdef _WIN32
    char const separator = ';';
#else
    char const separator = ':';
#endif
    const char* path;
    size_t size;
    char* out;

    assert(setup);
    if( !setup->build_path[0] )
        return NULL;
    path = getenv("PATH");
    size = strlen(setup->build_path) + (path ? strlen(path) : 0) + 8;
    out = malloc(size);
    assert(out);
    snprintf(out, size, "PATH=%s%c%s", setup->build_path, separator, path ? path : "");
    return out;
}

/** A child the editor server started: its pid and its process group (the
 *  spawner's group, a job object on Windows), so a stop ends what it started
 *  too (make's compilers, a server's helpers). */
struct jobs_process
{
    int pid;
    int group;
};

/** Where a child's output goes when nobody reads it. */
#ifdef _WIN32
#define JOBS_NULL_DEVICE "NUL"
#else
#define JOBS_NULL_DEVICE "/dev/null"
#endif

/** Start `argv` (PATH-searched when argv[0] names no directory) with
 *  environment `envp`, stdin from the null device, stdout and stderr to
 *  `log_path` (truncated; NULL or "" for the null device), in a process
 *  group of its own. 1 started, 0 not (errno says why). */
static int
jobs_process_start_envp(
    char* const* argv,
    char* const* envp,
    const char* log_path,
    struct jobs_process* out)
{
    int rc;

    assert(argv);
    assert(argv[0]);
    assert(envp);
    assert(out);
    assert(g_jobs_spawner);
    out->pid = 0;
    out->group = 0;
    rc = g_jobs_spawner->spawn(g_jobs_spawner->context, argv, envp,
        log_path && log_path[0] ? log_path : JOBS_NULL_DEVICE, 0, &out->pid, &out->group);
    if( rc != 0 )
    {
        out->pid = 0;
        errno = rc;
        return 0;
    }
    return 1;
}

/** As jobs_process_start_envp, the environment this process's with
 *  `extra_env` (NULL or "K=V" strings, NULL-terminated) layered over it. */
static int
jobs_process_start(
    char* const* argv,
    const char* const* extra_env,
    const char* log_path,
    struct jobs_process* out)
{
    char** env = jobs_env_build(extra_env, NULL);
    int const ok = jobs_process_start_envp(argv, env, log_path, out);
    int const saved = errno;

    free(env);
    errno = saved;
    return ok;
}

/** 1 once `process` has ended (reaped: its pid is 0 after), with its exit
 *  status in *out_exit_code (minus the signal when one ended it); 0 while it
 *  runs. */
static int
jobs_process_ended(
    struct jobs_process* process,
    int* out_exit_code)
{
    int code = -1;
    int signal_number = 0;

    assert(process);
    assert(out_exit_code);
    assert(process->pid > 0);
    if( !g_jobs_spawner->reap_child(g_jobs_spawner->context, process->pid, 0, &code, &signal_number) )
        return 0;
    *out_exit_code = signal_number ? -signal_number : code;
    process->pid = 0;
    return 1;
}

/** SIGTERM to its group, up to `grace_ms` for it to go, then SIGKILL; always
 *  reaped. A process that has ended (pid 0) is left alone. */
static void
jobs_process_stop(
    struct jobs_process* process,
    int grace_ms)
{
    int code;
    int signal_number;

    assert(process);
    if( process->pid <= 0 )
        return;
    g_jobs_spawner->signal_group(g_jobs_spawner->context, process->group, SIGTERM);
    for( int waited = 0; waited < grace_ms; waited += 20 )
    {
        if( g_jobs_spawner->reap_child(g_jobs_spawner->context, process->pid, 0, &code, &signal_number) )
        {
            process->pid = 0;
            return;
        }
        jobs_sleep_ms(20);
    }
    g_jobs_spawner->signal_group(g_jobs_spawner->context, process->group, SIGKILL);
    g_jobs_spawner->reap_child(g_jobs_spawner->context, process->pid, 1, &code, &signal_number);
    process->pid = 0;
}

/* ---- the native runner ---------------------------------------------------- */

#include "torirs_maped_build_service.c"

struct build_native
{
    struct ToriRSMapEdSessionSetup setup;
    struct ToriRSMapEdBuildJob job;
    int32_t squares[2 * TORIRSMAPED_BUILD_SQUARES_MAX];
    /** The job's make, while it runs. */
    struct jobs_process process;
    /** Its output, <live>/logs/build.log: the child writes it, each poll reads
     *  on from where the last stopped (no pipe: one path on every platform). */
    char log_path[TORIRSMAPED_SETUP_PATH_MAX + 32];
    FILE* log;
    int running;
    int exited;
    int exit_ok;
    /** "PATH=<session build_path><sep><this process's PATH>" for the build, when
     *  the session names a build_path. */
    char* path_env;
    char partial[TORIRSMAPED_BUILD_LINE_MAX];
    size_t partial_length;
    /** A packs build: `<live>/servpack/pack.manifest` as it was before the
     *  build (NULL when there was none), diffed against the one it wrote. */
    char* servpack_before;
    size_t servpack_before_length;
    /** The session's tools are built: a `make maped-world-pair` of this
     *  server got past its maped-world-tools step (the recipe's driver
     *  spoke, "maped-world-pair: ..."). Later world builds run the driver
     *  without make (ToriRSMapEdBuildJob.tools_built). */
    int tools_built;
    /** The session's build service (a store session's world builds), started
     *  at its first, kept between them; and the request in flight. */
    struct build_service* service;
    int service_mode;
    uint32_t service_id;
    /** The request in flight's text, kept until it is answered: sent again
     *  to a service started again after its tools were built. */
    char* request;
    size_t request_size;
    /** `make maped-world-tools` runs first (the session's torirspack is
     *  missing, or the service said its tools are stale), once per build. */
    int tools_phase;
    int tools_made;
};

/** The session's tools, built by their make target (under its own lock;
 *  src/maped/live-editor.mk): only when torirspack is missing or the service
 *  found them stale -- a no-op make costs seconds on Windows, so never at
 *  every open or Submit. */
static int
build_native_tools_start(struct build_native* native)
{
    char src[TORIRSMAPED_SETUP_PATH_MAX + 8];
    char obj[96];
    char* argv[8];
    const char* extra_env[2] = { NULL, NULL };
    int argc = 0;

    snprintf(src, sizeof(src), "%s/src", native->setup.repo_root);
    snprintf(obj, sizeof(obj), "PLATFORM_OBJ_BASE=%s", native->setup.obj_base[0] ? native->setup.obj_base : "build");
    argv[argc++] = native->setup.make[0] ? native->setup.make : "make";
    argv[argc++] = "-C";
    argv[argc++] = src;
    argv[argc++] = "--no-print-directory";
    argv[argc++] = "maped-world-tools";
    argv[argc++] = obj;
    argv[argc++] = "OBJVERIFY_SKIP=1";
    argv[argc] = NULL;
    free(native->path_env);
    native->path_env = jobs_setup_path_env(&native->setup);
    extra_env[0] = native->path_env;
    snprintf(native->log_path, sizeof(native->log_path), "%s/logs", native->setup.live_dir);
    jobs_mkdir(native->setup.live_dir);
    jobs_mkdir(native->log_path);
    snprintf(native->log_path, sizeof(native->log_path), "%s/logs/build.log", native->setup.live_dir);
    if( !jobs_process_start(argv, extra_env, native->log_path, &native->process) )
        return 0;
    native->tools_phase = 1;
    native->tools_made = 1;
    return 1;
}

/** Start the service when it does not run and send it the request in
 *  flight. EDITOR_HOST_OK, or why not through the log. */
static enum EditorHost_Status
build_native_service_send(struct build_native* native)
{
    char why[512];
    char* copy;

    if( !build_service_ensure(native->service, &native->setup, native->job.pair_previous, why, sizeof(why)) )
    {
        TORIRS_ERR("torirsmaped: %s\n", why);
        return EDITOR_HOST_IO_ERROR;
    }
    copy = malloc(native->request_size);
    assert(copy);
    memcpy(copy, native->request, native->request_size);
    if( !build_service_send(native->service, copy, native->request_size) )
    {
        TORIRS_ERR("torirsmaped: the build service's stdin closed; it is started again for the next build\n");
        build_service_stop(native->service, 0);
        return EDITOR_HOST_IO_ERROR;
    }
    return EDITOR_HOST_OK;
}

/** A world's build in a store session: one request to the build service
 *  (devstore.h): the changed files, the catch-up when owed, the scope. */
static enum EditorHost_Status
build_native_service_start(
    struct build_native* native,
    const struct ToriRSMapEdBuildJob* job)
{
    struct DevStore_Request request;
    const char** changed = NULL;
    char tool[TORIRSMAPED_SETUP_PATH_MAX + 64];
    uint32_t const current = DevStore_Current(native->setup.live_dir);
    enum EditorHost_Status status;

    if( !native->service )
    {
        native->service = calloc(1, sizeof(*native->service));
        assert(native->service);
    }
    memset(&request, 0, sizeof(request));
    request.id = ++native->service->next_id;
    request.scope = job->scripts_only ? DEVSTORE_SCOPE_SCRIPTS : DEVSTORE_SCOPE_EVERYTHING;
    request.since = current;
    if( current == DEVSTORE_GEN_NONE )
        request.flags |= DEVSTORE_REQUEST_FROM_BASE;
    if( job->changes && job->changes->catch_up )
        request.flags |= DEVSTORE_REQUEST_CATCH_UP;
    if( job->changes && job->changes->count > 0 )
    {
        changed = calloc((size_t)job->changes->count, sizeof(*changed));
        assert(changed);
        for( int i = 0; i < job->changes->count; i++ )
            changed[i] = job->changes->paths[i];
        request.changed_count = job->changes->count;
        request.changed = changed;
    }
    free(native->request);
    native->request = DevStore_RequestEncode(&request, &native->request_size);
    free(changed);
    native->job = *job;
    native->tools_phase = 0;
    native->tools_made = 0;
    snprintf(tool, sizeof(tool), "%s/src/%s_opt/torirspack%s", native->setup.repo_root,
        native->setup.obj_base[0] ? native->setup.obj_base : "build",
#ifdef _WIN32
        ".exe"
#else
        ""
#endif
    );
    if( !build_service_alive(native->service) && access(tool, F_OK) != 0 )
    {
        if( !build_native_tools_start(native) )
            return EDITOR_HOST_IO_ERROR;
    }
    else if( (status = build_native_service_send(native)) != EDITOR_HOST_OK )
        return status;
    native->job.squares = NULL;
    native->job.square_count = 0;
    native->job.changes = NULL;
    native->service_mode = 1;
    native->service_id = request.id;
    native->running = 1;
    native->exited = 0;
    native->exit_ok = 0;
    return EDITOR_HOST_OK;
}

/** The request in flight, once the service answered: said through `sink` as
 *  the build's last lines (FACT_BUILD_LINE, the Live log), the outcome in
 *  *out_status. 1 while it is still building. */
static int
build_native_service_poll(
    struct build_native* native,
    const struct ToriRSMapEdBuildSink* sink,
    enum EditorHost_Status* out_status)
{
    struct DevStore_Answer answer;
    char line[700];

    if( native->tools_phase )
    {
        int code = -1;
        if( !jobs_process_ended(&native->process, &code) )
            return 1;
        native->tools_phase = 0;
        /* A make that failed may have lost a race with another session's
         * make of the same tools (two revconfigs opened together): the tools
         * may be fresh all the same, and the service says so when it starts.
         * Tried once; a second `tools stale` is the failure. */
        if( code != 0 )
            TORIRS_REPORT("torirsmaped: build service: make maped-world-tools exited %d; starting the service "
                          "anyway (another session may have built the tools)\n",
                code);
        if( build_native_service_send(native) != EDITOR_HOST_OK )
        {
            snprintf(line, sizeof(line), "maped-world-pair: the session's tools did not build (make maped-world-tools "
                                         "exited %d; its log: %s)", code, native->log_path);
            if( sink->line )
                sink->line(sink->user, line);
            native->running = 0;
            native->service_mode = 0;
            *out_status = EDITOR_HOST_BAKE_FAILED;
            return 0;
        }
        return 1;
    }
    for( ;; )
    {
        if( !build_service_poll(native->service, sink, &answer) )
        {
            if( build_service_alive(native->service) )
                return 1;
            /* `tools stale`: the service would not run on tools older than
             * their sources. Built once, then the same request again. */
            if( native->service->exit_code == 3 && !native->tools_made )
            {
                build_service_stop(native->service, 0);
                if( sink->line )
                    sink->line(sink->user, "maped-world-pair: building the session's tools (they are older than "
                                           "their sources)");
                if( build_native_tools_start(native) )
                    return 1;
            }
            snprintf(line, sizeof(line), "maped-world-pair: the build service ended before it answered (its log: %s)",
                native->service->log_path);
            if( sink->line )
                sink->line(sink->user, line);
            build_service_stop(native->service, 0);
            native->running = 0;
            native->service_mode = 0;
            *out_status = EDITOR_HOST_BAKE_FAILED;
            return 0;
        }
        /* An answer to a request given up on (cancelled): not this one's. */
        if( answer.id == native->service_id )
            break;
        DevStore_AnswerFree(&answer);
    }
    native->running = 0;
    native->service_mode = 0;
    TORIRS_REPORT("torirsmaped: build service: request %u answered %lld ms after it was sent (the service's own %u ms)\n",
        (unsigned)answer.id, (long long)(jobs_now_ms() - native->service->sent_ms), (unsigned)answer.total_ms);
    snprintf(line, sizeof(line), "maped-world-pair: build service: %s in %u ms (catch-up %u, compile %u, client %u, "
                                 "server %u, publish %u)",
        answer.outcome == DEVSTORE_BUILT       ? "built"
        : answer.outcome == DEVSTORE_NO_CHANGE ? "no change"
        : answer.outcome == DEVSTORE_CANCELLED ? "cancelled"
                                               : "failed",
        (unsigned)answer.total_ms, (unsigned)answer.step_ms[DEVSTORE_STEP_CATCH_UP],
        (unsigned)answer.step_ms[DEVSTORE_STEP_COMPILE], (unsigned)answer.step_ms[DEVSTORE_STEP_CLIENT],
        (unsigned)answer.step_ms[DEVSTORE_STEP_SERVER], (unsigned)answer.step_ms[DEVSTORE_STEP_PUBLISH]);
    if( sink->line )
        sink->line(sink->user, line);
    for( int i = 0; i < answer.row_count; i++ )
    {
        if( strncmp(answer.rows[i], "unbuilt ", 8) == 0 )
            snprintf(line, sizeof(line), "maped-world-pair: unbuilt %s", answer.rows[i] + 8);
        else
            snprintf(line, sizeof(line), "%s", answer.rows[i]);
        if( sink->line )
            sink->line(sink->user, line);
    }
    if( answer.outcome == DEVSTORE_BUILT )
    {
        snprintf(line, sizeof(line), "maped-world-pair: generation %u published (on %u): %s", (unsigned)answer.generation,
            (unsigned)answer.parent, answer.message);
        *out_status = EDITOR_HOST_OK;
    }
    else if( answer.outcome == DEVSTORE_NO_CHANGE )
    {
        snprintf(line, sizeof(line), "maped-world-pair: no change since generation %u: %s", (unsigned)answer.generation,
            answer.message);
        *out_status = EDITOR_HOST_OK;
    }
    else
    {
        snprintf(line, sizeof(line), "maped-world-pair: %s", answer.message[0] ? answer.message : "the build failed");
        *out_status = EDITOR_HOST_BAKE_FAILED;
    }
    if( sink->line )
        sink->line(sink->user, line);
    DevStore_AnswerFree(&answer);
    return 0;
}

/* The session's build service started now (a store session that opens on a
 * generation it built before): its start loads the compiler's saved state
 * (seconds), which the first Submit would otherwise wait for. Nothing is
 * requested; a service already running is left alone. */
static void
build_native_service_warm(
    void* ctx,
    uint32_t floor)
{
    struct build_native* native = ctx;
    char why[512];

    if( !native->service )
    {
        native->service = calloc(1, sizeof(*native->service));
        assert(native->service);
    }
    if( !build_service_ensure(native->service, &native->setup, floor, why, sizeof(why)) )
        TORIRS_ERR("torirsmaped: %s\n", why);
}

static enum EditorHost_Status
build_native_start(
    void* ctx,
    const struct ToriRSMapEdBuildJob* job)
{
    struct build_native* native = ctx;
    struct ToriRSMapEdBuildCommand command;
    char* argv[TORIRSMAPED_BUILD_ARGV_MAX + 1];
    char logs[TORIRSMAPED_SETUP_PATH_MAX + 32];
    const char* extra_env[2] = { NULL, NULL };

    assert(native);
    assert(job);
    assert(!native->running);

    if( job->store && job->pair_generation > 0 && job->what != TORIRSMAPED_BUILD_PUBLISH )
        return build_native_service_start(native, job);
    {
        struct ToriRSMapEdBuildJob direct = *job;
        direct.tools_built = native->tools_built;
        if( !ToriRSMapEd_BuildCommand(&native->setup, &direct, &command) )
            return EDITOR_HOST_UNSUPPORTED;
    }
    native->job = *job;
    native->job.square_count =
        job->square_count < TORIRSMAPED_BUILD_SQUARES_MAX ? job->square_count : TORIRSMAPED_BUILD_SQUARES_MAX;
    if( native->job.square_count > 0 )
        memcpy(native->squares, job->squares, (size_t)native->job.square_count * 2 * sizeof(int32_t));
    native->job.squares = native->squares;

    jobs_mkdir(native->setup.live_dir);
    snprintf(logs, sizeof(logs), "%s/logs", native->setup.live_dir);
    jobs_mkdir(logs);
    snprintf(native->log_path, sizeof(native->log_path), "%s/logs/build.log", native->setup.live_dir);
    free(native->servpack_before);
    native->servpack_before = NULL;
    native->servpack_before_length = 0;
    if( job->what == TORIRSMAPED_BUILD_PACKS || job->what == TORIRSMAPED_BUILD_RUN )
    {
        char path[TORIRSMAPED_SETUP_PATH_MAX + 32];
        snprintf(path, sizeof(path), "%s/servpack/pack.manifest", native->setup.live_dir);
        native->servpack_before = build_read_whole(path, &native->servpack_before_length);
    }
    if( (job->what == TORIRSMAPED_BUILD_CLIENT_CACHE || job->what == TORIRSMAPED_BUILD_RUN)
        && native->job.square_count > 0 && !ToriRSMapEd_BuildWriteMapList(&native->setup, &native->job) )
    {
        TORIRS_ERR("torirsmaped: cannot write %s/map_archives.txt\n", native->setup.live_dir);
        return EDITOR_HOST_IO_ERROR;
    }
    for( int i = 0; i < command.argc; i++ )
        argv[i] = command.argv[i];
    argv[command.argc] = NULL;
    free(native->path_env);
    native->path_env = jobs_setup_path_env(&native->setup);
    extra_env[0] = native->path_env;
    if( !jobs_process_start(argv, extra_env, native->log_path, &native->process) )
    {
        TORIRS_ERR("torirsmaped: cannot start %s: %s\n", argv[0], strerror(errno));
        return EDITOR_HOST_IO_ERROR;
    }
    /* The spawner made the log before the child ran: follow it from here. */
    native->log = fopen(native->log_path, "rb");
    native->running = 1;
    native->exited = 0;
    native->exit_ok = 0;
    native->partial_length = 0;
    return EDITOR_HOST_OK;
}

static void
build_native_line(
    struct build_native* native,
    const struct ToriRSMapEdBuildSink* sink,
    const char* line)
{
    char unit[512];
    if( strncmp(line, "maped-world-pair: ", 18) == 0 && native->job.pair_generation > 0 )
        native->tools_built = 1;
    if( sink->line )
        sink->line(sink->user, line);
    if( sink->unit && ToriRSMapEd_BuildLineUnit(line, unit, sizeof(unit)) )
        sink->unit(sink->user, unit);
}

/* After a packs build: every server-pack archive whose manifest line moved
 * becomes a reload row (TORIRSMAPED_RELOAD_SERVPACK_INDEX, group), and one
 * line says how many. */
static void
build_native_servpack_diff(
    struct build_native* native,
    const struct ToriRSMapEdBuildSink* sink)
{
    char path[TORIRSMAPED_SETUP_PATH_MAX + 32];
    char line[256];
    char* after;
    size_t after_length;
    int groups = 0;
    int changed;

    snprintf(path, sizeof(path), "%s/servpack/pack.manifest", native->setup.live_dir);
    after = build_read_whole(path, &after_length);
    if( !native->servpack_before || !after )
    {
        snprintf(line, sizeof(line), "servpack: no manifest %s the build; no server-pack group "
                                     "is reloaded",
            native->servpack_before ? "after" : "before");
        changed = -2;
    }
    else
    {
        changed = ToriRSMapEd_BuildServPackDiff(native->servpack_before, native->servpack_before_length,
            after, after_length, sink, &groups);
        if( changed < 0 )
            snprintf(line, sizeof(line), "servpack: %s is not a server-pack manifest", path);
        else
            snprintf(line, sizeof(line), "servpack: %d archive(s) changed in %d group(s)", changed,
                groups);
    }
    if( sink->line )
        sink->line(sink->user, line);
    free(after);
    free(native->servpack_before);
    native->servpack_before = NULL;
    native->servpack_before_length = 0;
}

static int
build_native_poll(
    void* ctx,
    const struct ToriRSMapEdBuildSink* sink,
    enum EditorHost_Status* out_status)
{
    struct build_native* native = ctx;
    char chunk[16384];

    assert(native);
    assert(sink);
    assert(out_status);

    /* Polled only between a start and the poll that reported it done. */
    assert(native->running);
    if( native->service_mode )
        return build_native_service_poll(native, sink, out_status);
    /* Ended before this read, so the read below takes the last of the log. */
    if( !native->exited )
    {
        int exit_code = -1;
        if( jobs_process_ended(&native->process, &exit_code) )
        {
            native->exited = 1;
            native->exit_ok = exit_code == 0;
        }
    }
    while( native->log )
    {
        size_t got = fread(chunk, 1, sizeof(chunk), native->log);
        if( got > 0 )
        {
            for( size_t i = 0; i < got; i++ )
            {
                char c = chunk[i];
                if( c == '\n' )
                {
                    native->partial[native->partial_length] = '\0';
                    if( native->partial_length > 0 && native->partial[native->partial_length - 1] == '\r' )
                        native->partial[native->partial_length - 1] = '\0';
                    build_native_line(native, sink, native->partial);
                    native->partial_length = 0;
                }
                else if( native->partial_length + 1 < sizeof(native->partial) )
                    native->partial[native->partial_length++] = c;
            }
            continue;
        }
        /* The end of what the child has written so far: read on next poll. */
        clearerr(native->log);
        break;
    }
    if( !native->exited )
        return 1;

    if( native->log )
        fclose(native->log);
    native->log = NULL;
    if( native->partial_length > 0 )
    {
        native->partial[native->partial_length] = '\0';
        build_native_line(native, sink, native->partial);
        native->partial_length = 0;
    }
    native->running = 0;
    if( !native->exit_ok )
    {
        *out_status = EDITOR_HOST_BAKE_FAILED;
        return 0;
    }
    if( native->job.what == TORIRSMAPED_BUILD_PACKS || native->job.what == TORIRSMAPED_BUILD_RUN )
        build_native_servpack_diff(native, sink);
    if( native->job.what == TORIRSMAPED_BUILD_CLIENT_CACHE || native->job.what == TORIRSMAPED_BUILD_RUN )
    {
        char path[TORIRSMAPED_SETUP_PATH_MAX + 64];
        FILE* file;
        if( native->job.pair_generation > 0 )
            snprintf(path, sizeof(path), "%s/pair/%u/client/client.changed", native->setup.live_dir,
                (unsigned)native->job.pair_generation);
        else
            snprintf(path, sizeof(path), "%s/cache/client.changed", native->setup.live_dir);
        file = fopen(path, "rb");
        if( file )
        {
            char text[65536];
            size_t length = fread(text, 1, sizeof(text), file);
            fclose(file);
            if( ToriRSMapEd_BuildParseChanged(text, length, sink) < 0 )
                TORIRS_ERR("torirsmaped: %s is not a client.changed file\n", path);
        }
        for( int i = 0; i < native->job.square_count && sink->archive; i++ )
        {
            int const x = native->squares[2 * i];
            int const z = native->squares[2 * i + 1];
            if( x >= 0 && x <= 255 && z >= 0 && z <= 255 )
                sink->archive(sink->user, 5u, (uint32_t)((x << 8) | z));
        }
    }
    *out_status = EDITOR_HOST_OK;
    return 0;
}

static void
build_native_cancel(void* ctx)
{
    struct build_native* native = ctx;

    assert(native);
    if( native->service_mode && native->tools_phase )
    {
        jobs_process_stop(&native->process, 2000);
        native->tools_phase = 0;
        native->service_mode = 0;
        native->running = 0;
        return;
    }
    if( native->service_mode )
    {
        /* The service stops at its next step boundary, before it publishes;
         * its answer is not waited for (another request's id is not this
         * one's), and the service, with its state, stays. */
        size_t size = 0;
        char* text = DevStore_CancelEncode(native->service_id, &size);
        (void)build_service_send(native->service, text, size);
        native->service_mode = 0;
        native->running = 0;
        return;
    }
    if( native->log )
        fclose(native->log);
    native->log = NULL;
    if( native->running && !native->exited )
        jobs_process_stop(&native->process, 2000);
    native->running = 0;
}

static void
build_native_free(void* ctx)
{
    struct build_native* native = ctx;
    if( !native )
        return;
    build_native_cancel(native);
    build_service_free(native->service);
    free(native->request);
    free(native->servpack_before);
    free(native->path_env);
    free(native);
}

#endif /* TORIRSMAPED_JOBS_NATIVE */

int
ToriRSMapEd_BuildRunnerNative(
    struct ToriRSMapEdBuildRunner* out,
    const struct ToriRSMapEdSessionSetup* setup)
{
    assert(out);
    assert(setup);

    memset(out, 0, sizeof(*out));
#if TORIRSMAPED_JOBS_NATIVE
    /* No spawner, no children (a test that binds no host's). */
    if( !g_jobs_spawner )
        return 0;
    {
        struct build_native* native = calloc(1, sizeof(*native));
        assert(native);
        native->setup = *setup;
        out->ctx = native;
        out->start = build_native_start;
        out->poll = build_native_poll;
        out->cancel = build_native_cancel;
        out->free_ = build_native_free;
        return 1;
    }
#else
    (void)setup;
    return 0;
#endif
}

/* ---- the test runner -------------------------------------------------------- */

static enum EditorHost_Status
build_mock_start(
    void* ctx,
    const struct ToriRSMapEdBuildJob* job)
{
    struct ToriRSMapEdBuildMock* mock = ctx;
    struct ToriRSMapEdBuildCommand command;
    int slot;

    assert(mock);
    assert(job);
    assert(!mock->running);

    if( !ToriRSMapEd_BuildCommand(&mock->setup, job, &command) )
        return EDITOR_HOST_UNSUPPORTED;
    slot = mock->command_count < TORIRSMAPED_BUILD_MOCK_COMMANDS_MAX
               ? mock->command_count
               : TORIRSMAPED_BUILD_MOCK_COMMANDS_MAX - 1;
    ToriRSMapEd_BuildCommandFormat(&command, mock->commands[slot], sizeof(mock->commands[slot]));
    mock->command_whats[slot] = (uint32_t)job->what;
    mock->command_squares[slot][0] = '\0';
    for( int i = 0; i < job->square_count; i++ )
    {
        size_t const at = strlen(mock->command_squares[slot]);
        snprintf(mock->command_squares[slot] + at, sizeof(mock->command_squares[slot]) - at, "%s%d_%d",
            i ? " " : "", (int)job->squares[2 * i], (int)job->squares[2 * i + 1]);
    }
    if( mock->command_count < TORIRSMAPED_BUILD_MOCK_COMMANDS_MAX )
        mock->command_count++;
    mock->running = 1;
    mock->what = (uint32_t)job->what;
    mock->polls = 0;
    return EDITOR_HOST_OK;
}

static int
build_mock_poll(
    void* ctx,
    const struct ToriRSMapEdBuildSink* sink,
    enum EditorHost_Status* out_status)
{
    struct ToriRSMapEdBuildMock* mock = ctx;
    const struct ToriRSMapEdBuildMockScript* script;

    assert(mock);
    assert(sink);
    assert(out_status);
    assert(mock->running);
    assert(mock->what <= TORIRSMAPED_BUILD_WHAT_LAST);

    script = &mock->scripts[mock->what];
    if( mock->polls++ < script->idle_polls )
        return 1;
    for( int i = 0; i < script->line_count; i++ )
    {
        char unit[512];
        if( sink->line )
            sink->line(sink->user, script->lines[i]);
        if( sink->unit && ToriRSMapEd_BuildLineUnit(script->lines[i], unit, sizeof(unit)) )
            sink->unit(sink->user, unit);
    }
    for( int i = 0; i < script->unit_count && sink->unit; i++ )
        sink->unit(sink->user, script->units[i]);
    for( int i = 0; i < script->archive_count && sink->archive; i++ )
        sink->archive(sink->user, script->archives[2 * i], script->archives[2 * i + 1]);
    mock->running = 0;
    *out_status = script->status;
    return 0;
}

static void
build_mock_cancel(void* ctx)
{
    struct ToriRSMapEdBuildMock* mock = ctx;
    assert(mock);
    if( mock->running )
        mock->cancelled++;
    mock->running = 0;
}

void
ToriRSMapEd_BuildRunnerMock(
    struct ToriRSMapEdBuildRunner* out,
    struct ToriRSMapEdBuildMock* mock)
{
    assert(out);
    assert(mock);

    memset(out, 0, sizeof(*out));
    out->ctx = mock;
    out->start = build_mock_start;
    out->poll = build_mock_poll;
    out->cancel = build_mock_cancel;
    out->free_ = NULL;
}

/* ------------------------------------------------------------------ */
/* The server's job state                                              */
/* ------------------------------------------------------------------ */

static struct ToriRSMapEdJobs*
jobs_create(void)
{
    struct ToriRSMapEdJobs* jobs = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*jobs));
    assert(jobs);
    jobs->run_step = TORIRSMAPED_RUN_STEP_IDLE;
    jobs->live_state = TORIRSMAPED_LIVE_DETACHED;
    jobs->play_state = TORIRSMAPED_PLAY_NONE;
    jobs->play_x = jobs->play_z = jobs->play_level = -1;
    return jobs;
}

static void jobs_live_drop(struct ToriRSMapEd* maped, uint32_t state, const char* message);

static void
jobs_free(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;

    if( !jobs )
        return;
    if( jobs->have_link )
    {
        jobs_live_drop(maped, TORIRSMAPED_LIVE_DETACHED, "the editor server closed");
        if( jobs->link.free_ )
            jobs->link.free_(jobs->link.ctx);
    }
    if( jobs->have_play )
    {
        /* The play client is the session's, like its servers: it goes too. */
        jobs->play.stop(jobs->play.ctx);
        if( jobs->play.free_ )
            jobs->play.free_(jobs->play.ctx);
    }
    ToriRSMapEd_BufFree(&jobs->run_restart);
    /* The store's verifier is this server's child too. */
#if TORIRSMAPED_JOBS_NATIVE
    if( jobs->verify_pid > 0 )
    {
        struct jobs_process verifier;
        verifier.pid = jobs->verify_pid;
        verifier.group = jobs->verify_group;
        jobs_process_stop(&verifier, 2000);
        jobs->verify_pid = 0;
    }
#endif
    if( jobs->have_runner )
    {
        if( jobs->building && jobs->runner.cancel )
            jobs->runner.cancel(jobs->runner.ctx);
        if( jobs->runner.free_ )
            jobs->runner.free_(jobs->runner.ctx);
    }
    ToriRSMapEd_BufFree(&jobs->build_units);
    ToriRSMapEd_BufFree(&jobs->ctl_in);
    ToriRSMapEdChangeList_Free(&jobs->build_changes);
    ToriMem_Free(ToriMem_Editor(), jobs);
    maped->jobs = NULL;
}

void
ToriRSMapEd_SetBuildRunner(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdBuildRunner* runner)
{
    struct ToriRSMapEdJobs* jobs;

    assert(maped);
    assert(maped->jobs);
    jobs = maped->jobs;
    /* Replacing the runner mid-build would orphan the job's process. */
    assert(!jobs->building);

    if( jobs->have_runner && jobs->runner.free_ )
        jobs->runner.free_(jobs->runner.ctx);
    memset(&jobs->runner, 0, sizeof(jobs->runner));
    jobs->have_runner = 0;
    maped->capabilities &= ~(uint32_t)(TORIRSMAPED_CAP_BUILD | TORIRSMAPED_CAP_BUILD_CHECK);
    if( runner )
    {
        assert(runner->start);
        assert(runner->poll);
        jobs->runner = *runner;
        jobs->have_runner = 1;
        maped->capabilities |= TORIRSMAPED_CAP_BUILD | TORIRSMAPED_CAP_BUILD_CHECK;
    }
}

/* ---- squares saved and not built yet, across sessions ----------------------- */

/*
 * pending_squares lives as long as the session. A square saved, the editor
 * quit and opened again, then RUN: the new session owed the build no square,
 * the client build repacked no map, and the play client went on drawing the
 * square the last build had -- a loc placed and saved was never in the game
 * (2026-11-11). So the squares no client build has had yet are kept in
 * <live_dir>/maps_unbuilt.txt too (`maps=<(x << 8) | z>`, as map_archives.txt
 * spells them), read back when the session is set: owed to the next session's
 * first RUN. A good client build takes off the ones it was given.
 */
#define JOBS_UNBUILT_FILE "maps_unbuilt.txt"

/** Add (`map_x`, `map_z`) to the unbuilt squares: 1 when it was not there. */
static int
jobs_unbuilt_add(
    struct ToriRSMapEdJobs* jobs,
    int map_x,
    int map_z)
{
    for( int s = 0; s < jobs->unbuilt_square_count; s++ )
    {
        if( jobs->unbuilt_squares[2 * s] == map_x && jobs->unbuilt_squares[2 * s + 1] == map_z )
            return 0;
    }
    if( jobs->unbuilt_square_count >= TORIRSMAPED_BUILD_SQUARES_MAX )
        return 0;
    jobs->unbuilt_squares[2 * jobs->unbuilt_square_count] = map_x;
    jobs->unbuilt_squares[2 * jobs->unbuilt_square_count + 1] = map_z;
    jobs->unbuilt_square_count++;
    return 1;
}

static void
jobs_unbuilt_write(struct ToriRSMapEdJobs* jobs)
{
    char path[TORIRSMAPED_SETUP_PATH_MAX + 32];
    char temporary[TORIRSMAPED_SETUP_PATH_MAX + 40];
    FILE* file;
    int ok = 1;

    /* A server with no session (a harness) builds nothing and owes nothing. */
    if( !jobs->have_setup )
        return;
    jobs_mkdir(jobs->setup.live_dir);
    snprintf(path, sizeof(path), "%s/" JOBS_UNBUILT_FILE, jobs->setup.live_dir);
    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    file = fopen(temporary, "wb");
    if( !file )
    {
        TORIRS_ERR("torirsmaped: cannot write %s\n", temporary);
        return;
    }
    if( fprintf(file, "# The squares saved that no client build has had yet: the next RUN repacks them "
                      "(torirsmaped/torirs_maped_build.c).\n") < 0 )
        ok = 0;
    for( int i = 0; i < jobs->unbuilt_square_count; i++ )
    {
        if( fprintf(file, "maps=%d\n", (int)((jobs->unbuilt_squares[2 * i] << 8) | jobs->unbuilt_squares[2 * i + 1]))
            < 0 )
            ok = 0;
    }
    if( fclose(file) != 0 )
        ok = 0;
    if( !ok || build_replace_file(temporary, path) != 0 )
        TORIRS_ERR("torirsmaped: cannot write %s\n", path);
}

/** The session's unbuilt squares, owed to the next reload as if saved now. */
static void
jobs_unbuilt_read(struct ToriRSMapEdJobs* jobs)
{
    char path[TORIRSMAPED_SETUP_PATH_MAX + 32];
    char line[128];
    FILE* file;

    snprintf(path, sizeof(path), "%s/" JOBS_UNBUILT_FILE, jobs->setup.live_dir);
    file = fopen(path, "rb");
    /* No file: nothing saved since the last client build. */
    if( !file )
        return;
    while( fgets(line, sizeof(line), file) )
    {
        int archive;
        int known = 0;
        int map_x;
        int map_z;
        if( sscanf(line, "maps=%d", &archive) != 1 || archive < 0 || archive > 0xffff )
            continue;
        map_x = archive >> 8;
        map_z = archive & 0xff;
        (void)jobs_unbuilt_add(jobs, map_x, map_z);
        for( int s = 0; s < jobs->pending_square_count; s++ )
        {
            if( jobs->pending_squares[2 * s] == map_x && jobs->pending_squares[2 * s + 1] == map_z )
                known = 1;
        }
        if( known || jobs->pending_square_count >= TORIRSMAPED_BUILD_SQUARES_MAX )
            continue;
        jobs->pending_squares[2 * jobs->pending_square_count] = map_x;
        jobs->pending_squares[2 * jobs->pending_square_count + 1] = map_z;
        jobs->pending_square_count++;
    }
    fclose(file);
}

int
ToriRSMapEd_BindSetup(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdSessionSetup* setup)
{
    char why[2 * TORIRSMAPED_SETUP_PATH_MAX + 256];

    assert(maped);
    assert(maped->jobs);
    assert(setup);

    if( !ToriRSMapEd_SetupValid(setup, why, sizeof(why)) )
    {
        TORIRS_ERR("torirsmaped: session refused: %s\n", why);
        return 0;
    }
    maped->jobs->setup = *setup;
    maped->jobs->have_setup = 1;
    /* The development store: every session's world keeps one
     * (ToriRSMapEd_SessionAttach). A live dir outside a session (the live e2e
     * harness, test-live-editor's mocks) asks for it with
     * TORIRSMAPED_DEVSTORE=1 until those move onto it too. */
    {
        const char* store = getenv("TORIRSMAPED_DEVSTORE");
        maped->jobs->store = store && store[0] == '1';
    }
    /* A restart owed is the last session's build's: a launch of this one does
     * not boot it. */
    maped->jobs->restart_owed = 0;
    maped->jobs->restart_launch = 0;
    /* This session's generations are read from its own live dir, on first use
     * (jobs_pair_load): nothing of the last session's runs on this one. */
    maped->jobs->pair_loaded = 0;
    maped->jobs->pair_last = maped->jobs->pair_built = 0;
    maped->jobs->pair_running = maped->jobs->pair_building = 0;
    maped->jobs->pair_launching = maped->jobs->pair_reloading = 0;
    maped->jobs->pair_garbage = 0;
    /* The last session's unbuilt squares are in its own file already. */
    maped->jobs->unbuilt_square_count = 0;
    jobs_unbuilt_read(maped->jobs);
    return 1;
}

/** One live-editor fact to every v2 connection. */
static void
jobs_broadcast(
    struct ToriRSMapEd* maped,
    uint32_t type,
    const struct ToriRSMapEdBuf* payload)
{
    for( int i = 0; i < TORIRSMAPED_SESSION_MAX; i++ )
    {
        struct ToriRSMapEdSession* session = maped->sessions[i];
        if( session && session->alive && session->version >= TORIRSMAPED_PROTO_VERSION )
            send_buf(session, type, payload);
    }
}

/** A square saved, or a spawn file: what the next reload names. Called with
 *  every FACT_SAVED's rows (broadcast_saved). */
static void
jobs_note_saved(
    struct ToriRSMapEd* maped,
    const struct Editor_DocRef* rows,
    int count)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;

    /* Created at Open, freed at Close: a save outside that is a host bug. */
    assert(jobs);
    for( int i = 0; i < count; i++ )
    {
        if( rows[i].kind == EDITOR_DOC_SQUARE )
        {
            int map_x;
            int map_z;
            int known = 0;
            int scratch = 0;
            if( !Editor_SquareKeyParse(rows[i].key, &map_x, &map_z) )
                continue;
            /* Kept for the next session too -- unless it is a scratch
             * square this RUN wrote for its own length
             * (jobs_run_scratch_write): its files go when the build ends. */
            for( int s = 0; s < jobs->run_scratch_count; s++ )
            {
                if( jobs->run_scratch[2 * s] == map_x && jobs->run_scratch[2 * s + 1] == map_z )
                    scratch = 1;
            }
            if( !scratch && jobs_unbuilt_add(jobs, map_x, map_z) )
                jobs_unbuilt_write(jobs);
            for( int s = 0; s < jobs->pending_square_count; s++ )
            {
                if( jobs->pending_squares[2 * s] == map_x && jobs->pending_squares[2 * s + 1] == map_z )
                {
                    known = 1;
                    /* Saved again after the build a restart would boot: that
                     * build no longer holds it, so a restart applies less
                     * than is pending. Keep it all for the next RUN. */
                    if( s < jobs->restart_owed_squares )
                        jobs->restart_owed = 0;
                }
            }
            if( known )
                continue;
            if( jobs->pending_square_count >= TORIRSMAPED_BUILD_SQUARES_MAX )
            {
                TORIRS_LOG("torirsmaped: more than %d squares pending a reload; m%d_%d not named\n",
                    TORIRSMAPED_BUILD_SQUARES_MAX, map_x, map_z);
                continue;
            }
            jobs->pending_squares[2 * jobs->pending_square_count] = map_x;
            jobs->pending_squares[2 * jobs->pending_square_count + 1] = map_z;
            jobs->pending_square_count++;
        }
        else if( rows[i].kind == EDITOR_DOC_SPAWN )
        {
            char path[JOBS_SPAWN_PATH_MAX];
            int known = 0;
            if( !Editor_HostDocPath(maped->content_dir, EDITOR_DOC_SPAWN, rows[i].key, 0, path, sizeof(path)) )
                continue;
            for( int s = 0; s < jobs->pending_spawn_count; s++ )
            {
                if( strcmp(jobs->pending_spawns[s], path) == 0 )
                {
                    known = 1;
                    if( s < jobs->restart_owed_spawns )
                        jobs->restart_owed = 0; /* as for a square above */
                }
            }
            if( known )
                continue;
            if( jobs->pending_spawn_count >= JOBS_SPAWNS_MAX )
            {
                TORIRS_LOG("torirsmaped: more than %d spawn files pending a reload; %s not named\n",
                    JOBS_SPAWNS_MAX, path);
                continue;
            }
            snprintf(jobs->pending_spawns[jobs->pending_spawn_count++], JOBS_SPAWN_PATH_MAX, "%s", path);
        }
        /* A record, an interface, or a text that is not a server script
         * (a client script, a name table, a world-map area): built only by a
         * Submit of everything. A scripts-only Submit names them when it
         * refuses to leave them behind. */
        else if( rows[i].kind == EDITOR_DOC_CFG || rows[i].kind == EDITOR_DOC_IFACE
                 || (rows[i].kind == EDITOR_DOC_TEXT && strncmp(rows[i].key, "rs2:", 4) != 0) )
        {
            int known = 0;
            for( int s = 0; s < jobs->pending_other_count; s++ )
                known |= strcmp(jobs->pending_others[s], rows[i].key) == 0;
            if( !known && jobs->pending_other_count < JOBS_SPAWNS_MAX )
                snprintf(jobs->pending_others[jobs->pending_other_count++], JOBS_SPAWN_PATH_MAX, "%s", rows[i].key);
        }
    }
}

/* ---- RUN's scratch squares ---------------------------------------------------- */

/** Take back the files jobs_run_scratch_write wrote. */
static void
jobs_run_scratch_remove(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    const struct EditorHost_VTable* files = maped->files.vtable;

    for( int i = 0; i < jobs->run_scratch_count; i++ )
    {
        char key[EDITOR_DOC_KEY_MAX];

        Editor_SquareKey(key, jobs->run_scratch[2 * i], jobs->run_scratch[2 * i + 1]);
        for( int part = 0; part < 3; part++ )
            (void)files->doc_save(maped->files.user_data, EDITOR_DOC_SQUARE, key, part, NULL, 0);
    }
    jobs->run_scratch_count = 0;
}

/**
 * A scratch square has no file (EDITOR_DOC_SCRATCH_STORAGE), but RUN plays what
 * is open: left out of the build, it is a square the player logs in on with no
 * map under them. For the length of the build each one holding work is written
 * to maps/ at its slot and owed to the reload. jobs_run_scratch_remove takes
 * the files back when the build ends, so the picker and Publish never list
 * them, and no FACT_SAVED goes out: the square is still unsaved, and Save still
 * places it.
 */
static enum EditorHost_Status
jobs_run_scratch_write(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    const struct EditorHost_VTable* files = maped->files.vtable;
    void* user = maped->files.user_data;

    assert(jobs->run_scratch_count == 0);
    for( int i = 0; i < maped->doc.square_count; i++ )
    {
        struct Editor_Square* square = &maped->doc.squares[i];
        struct Editor_DocRef row;
        enum EditorHost_Status status;
        char filepack[2 * EDITOR_DOC_KEY_MAX + 16];
        int filepack_size;
        size_t size;
        char* text;

        if( !square->loaded || !Editor_DocStorageIsScratch(maped->doc.square_storage[i])
            || Editor_SquareIsBlank(square) )
            continue;
        assert(jobs->run_scratch_count < EDITOR_DOC_SCRATCH_SLOTS);
        jobs->run_scratch[2 * jobs->run_scratch_count] = square->map_x;
        jobs->run_scratch[2 * jobs->run_scratch_count + 1] = square->map_z;
        jobs->run_scratch_count++;

        memset(&row, 0, sizeof(row));
        row.kind = EDITOR_DOC_SQUARE;
        Editor_SquareKey(row.key, square->map_x, square->map_z);

        size = Editor_Jm2Emit(square, NULL, 0);
        text = ToriMem_Alloc(ToriMem_Editor(), size + 1);
        Editor_Jm2Emit(square, text, size + 1);
        status = files->doc_save(user, EDITOR_DOC_SQUARE, row.key, 0, text, size);
        ToriMem_Free(ToriMem_Editor(), text);
        if( status != EDITOR_HOST_OK )
            return status;

        size = Editor_Jl2Emit(square, NULL, 0);
        text = ToriMem_Alloc(ToriMem_Editor(), size + 1);
        Editor_Jl2Emit(square, text, size + 1);
        status = files->doc_save(user, EDITOR_DOC_SQUARE, row.key, 1, text, size);
        ToriMem_Free(ToriMem_Editor(), text);
        if( status != EDITOR_HOST_OK )
            return status;

        filepack_size = snprintf(filepack, sizeof(filepack), "0=%s.jm2\n1=%s.jl2\n", row.key, row.key);
        status = files->doc_save(user, EDITOR_DOC_SQUARE, row.key, 2, filepack, (size_t)filepack_size);
        if( status != EDITOR_HOST_OK )
            return status;
        jobs_note_saved(maped, &row, 1);
    }
    return EDITOR_HOST_OK;
}

/* ---- the build in flight ---------------------------------------------------- */

static void
jobs_build_sink_line(
    void* user,
    const char* line)
{
    struct ToriRSMapEd* maped = user;
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    struct ToriRSMapEdBuf payload;

    {
        int const slot = (jobs->build_tail_head + jobs->build_tail_count) % JOBS_BUILD_TAIL;
        snprintf(jobs->build_tail[slot], JOBS_BUILD_TAIL_LINE, "%s", line);
        if( jobs->build_tail_count < JOBS_BUILD_TAIL )
            jobs->build_tail_count++;
        else
            jobs->build_tail_head = (jobs->build_tail_head + 1) % JOBS_BUILD_TAIL;
    }
    if( !jobs->build_first_error[0] && build_line_is_diagnostic(line) )
        snprintf(jobs->build_first_error, sizeof(jobs->build_first_error), "%s", line);
    if( strncmp(line, "maped-world-pair: no change", 27) == 0 )
        jobs->build_no_change = 1;
    /* The build service's answer, said by the runner: the generation it
     * published, and the files a scripts-only build left for a later one. */
    {
        unsigned generation;
        if( jobs->store && sscanf(line, "maped-world-pair: generation %u published", &generation) == 1
            && generation > 0 )
            jobs->pair_building = generation;
        if( strncmp(line, "maped-world-pair: unbuilt ", 26) == 0 && maped->changes )
            ToriRSMapEdChangeSet_Owe(maped->changes, line + 26);
    }

    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, maped->jobs->build_what);
    ToriRSMapEd_PutBytes(&payload, line,
        (uint32_t)(strlen(line) < TORIRSMAPED_BUILD_LINE_MAX ? strlen(line) : TORIRSMAPED_BUILD_LINE_MAX));
    jobs_broadcast(maped, TORIRSMAPED_FACT_BUILD_LINE, &payload);
    ToriRSMapEd_BufFree(&payload);
}

static void
jobs_build_sink_unit(
    void* user,
    const char* unit)
{
    struct ToriRSMapEd* maped = user;
    ToriRSMapEd_PutString(&maped->jobs->build_units, unit);
    maped->jobs->build_unit_count++;
    snprintf(maped->jobs->progress_detail, sizeof(maped->jobs->progress_detail), "%s", unit);
}

static void
jobs_build_sink_archive(
    void* user,
    uint32_t index,
    uint32_t archive)
{
    struct ToriRSMapEdJobs* jobs = ((struct ToriRSMapEd*)user)->jobs;
    for( int i = 0; i < jobs->build_archive_count; i++ )
    {
        if( jobs->build_archives[2 * i] == index && jobs->build_archives[2 * i + 1] == archive )
            return;
    }
    if( jobs->build_archive_count >= JOBS_ARCHIVES_MAX )
        return;
    jobs->build_archives[2 * jobs->build_archive_count] = index;
    jobs->build_archives[2 * jobs->build_archive_count + 1] = archive;
    jobs->build_archive_count++;
}

/* ---- what CHECK reads (workbench 6.6) ---------------------------------------------
 *
 * It compiles what the AUTHORITY holds, not only what is on disk: a
 * builder's generated script and a trigger just added are documents with
 * unsaved edits. The server writes those texts under the session's live
 * directory just before the job starts -- a few small files, in-process --
 * and the job (src/maped/records.mk) reads them there. */

/** mkdir -p of `path`'s parent directories. */
static int
jobs_make_parents(const char* path)
{
#if TORIRSMAPED_JOBS_NATIVE
    char buffer[TORIRSMAPED_SETUP_PATH_MAX + 512];

    if( strlen(path) >= sizeof(buffer) )
        return 0;
    snprintf(buffer, sizeof(buffer), "%s", path);
    for( char* p = buffer + 1; *p; p++ )
    {
        if( *p != '/' )
            continue;
        *p = '\0';
        if( jobs_mkdir(buffer) != 0 && errno != EEXIST && !jobs_is_real_dir(buffer) )
            return 0;
        *p = '/';
    }
    return 1;
#else
    (void)path;
    return 0;
#endif
}

static int
jobs_write_file(
    const char* path,
    const char* text,
    size_t length)
{
    FILE* file;
    int ok;

    if( !jobs_make_parents(path) )
        return 0;
    file = fopen(path, "wb");
    if( !file )
        return 0;
    ok = length == 0 || fwrite(text, 1, length, file) == length;
    if( fclose(file) != 0 )
        ok = 0;
    return ok;
}

#if TORIRSMAPED_JOBS_NATIVE
/** Everything under `dir`, recursively, `dir` itself kept (absent is fine).
 *  Symlinks are removed, never followed. */
static void
jobs_empty_dir(const char* dir)
{
    DIR* handle = opendir(dir);
    struct dirent* entry;

    if( !handle )
        return;
    while( (entry = readdir(handle)) != NULL )
    {
        char path[TORIRSMAPED_SETUP_PATH_MAX + 1024];
        if( strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        if( jobs_is_real_dir(path) )
        {
            jobs_empty_dir(path);
            (void)rmdir(path);
        }
        else
            (void)unlink(path);
    }
    closedir(handle);
}
#endif

/**
 * CHECK: every `rs2:` document with unsaved edits into <live>/check/puts/
 * <path under server/scripts> (the job writes each over its stage and
 * deletes it), over an emptied puts/: a put a failed Check left behind
 * would otherwise be staged again over a document since saved or reverted.
 * The other kinds read nothing the server holds unsaved. Returns OK, or
 * IO_ERROR when a file cannot be written.
 */
static enum EditorHost_Status
jobs_build_prepare(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdBuildJob* job)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    char path[TORIRSMAPED_SETUP_PATH_MAX + 512];

    if( !jobs->have_setup )
        return EDITOR_HOST_OK;
    if( job->what == TORIRSMAPED_BUILD_CHECK )
    {
#if TORIRSMAPED_JOBS_NATIVE
        snprintf(path, sizeof(path), "%s/check/puts", jobs->setup.live_dir);
        jobs_empty_dir(path);
#endif
        for( int i = 0; i < maped->doc.text_count; i++ )
        {
            const struct Editor_TextDoc* doc = maped->doc.texts[i];
            if( !doc->dirty || !doc->loaded || strncmp(doc->key, "rs2:", 4) != 0 )
                continue;
            snprintf(path, sizeof(path), "%s/check/puts/%s", jobs->setup.live_dir, doc->key + 4);
            if( !jobs_write_file(path, doc->text ? doc->text : "", doc->length) )
                return EDITOR_HOST_IO_ERROR;
        }
        return EDITOR_HOST_OK;
    }
    return EDITOR_HOST_OK;
}

/* ---- a world's pair generations ---------------------------------------------
 *
 * Every build of a world's pair writes a folder of its own, <live>/pair/<n>/
 * {client,server}, n one more than the last given out (torirs_maped_live.h):
 * a cache cannot be replaced under a running server on Windows, so no build
 * writes where the running world reads. The build state stays beside them
 * (<live>/pair/pack.state), so a generation costs what a rebuild in place
 * cost. Kept: the generation the game server runs and the newest that built
 * (what a launch boots). Every other folder -- older builds, a failed or
 * cancelled build's, and the single-folder layout's <live>/pair/server from
 * before generations -- is deleted once nothing holds it; a folder Windows
 * says is in use is tried again later, and never fails a RUN.
 *
 * A published pair folder is never modified, only deleted: a build that
 * follows another may hard-link the previous generation's unchanged files
 * into its own folder (torirspack --previous-*), so the delete is a plain
 * unlink of the folder's own entries (jobs_empty_dir: never a truncate or a
 * rewrite in place, never a link followed out of the folder), which leaves
 * a file another generation shares intact. The game server holding nothing
 * of a deleted generation (maped-live-e2e, /proc/<pid>/fd) still holds.
 *
 * NOT SAFE: two editor servers on one live dir give out the same numbers. */

#define JOBS_PAIR_FILE "pair/generations.ini"

static int64_t jobs_now_ms(void);

/** 1 when the session builds a world's pair (its builds take a generation). */
static int
jobs_pair_world(void)
{
    return Editor_AllocActiveWorld() != NULL;
}

/** <live>/pair/<generation>, or its `half` ("client", "server") when given. */
static void
jobs_pair_path(
    const struct ToriRSMapEdJobs* jobs,
    uint32_t generation,
    const char* half,
    char* out,
    size_t out_size)
{
    assert(generation > 0);
    if( jobs->store )
    {
        /* <live>/devstore/gen/<n>[/client|/server]: the store's names. */
        if( half )
            DevStore_HalfDir(jobs->setup.live_dir, generation,
                strcmp(half, "server") == 0 ? DEVSTORE_HALF_SERVER : DEVSTORE_HALF_CLIENT, out, out_size);
        else
            DevStore_GenDir(jobs->setup.live_dir, generation, out, out_size);
        return;
    }
    if( half )
        snprintf(out, out_size, "%s/pair/%u/%s", jobs->setup.live_dir, (unsigned)generation, half);
    else
        snprintf(out, out_size, "%s/pair/%u", jobs->setup.live_dir, (unsigned)generation);
}

/** The generation a folder name is (digits only), or 0 when it is none. */
static uint32_t
jobs_pair_number(const char* text)
{
    unsigned long value = 0;
    if( !text[0] )
        return 0;
    for( const char* c = text; *c; c++ )
    {
        if( *c < '0' || *c > '9' || value > 100000000ul )
            return 0;
        value = value * 10 + (unsigned long)(*c - '0');
    }
    return (uint32_t)value;
}

static void
jobs_pair_save(struct ToriRSMapEdJobs* jobs)
{
    char path[TORIRSMAPED_SETUP_PATH_MAX + 64];
    char temporary[TORIRSMAPED_SETUP_PATH_MAX + 72];
    FILE* file;
    int ok = 1;

    /* The store numbers its generations itself (devstore/current). */
    if( jobs->store )
        return;

    snprintf(path, sizeof(path), "%s/pair", jobs->setup.live_dir);
    if( !jobs_make_parents(path) )
        return;
    jobs_mkdir(path);
    snprintf(path, sizeof(path), "%s/" JOBS_PAIR_FILE, jobs->setup.live_dir);
    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    file = fopen(temporary, "wb");
    if( !file )
    {
        TORIRS_ERR("torirsmaped: cannot write %s\n", temporary);
        return;
    }
    if( fprintf(file, "; The world's pair generations of this session (torirsmaped/torirs_maped_build.c):\n"
                      "; each build writes pair/<n>/; the next is last + 1; a launch boots built.\n"
                      "last = %u\nbuilt = %u\n",
            (unsigned)jobs->pair_last, (unsigned)jobs->pair_built)
        < 0 )
        ok = 0;
    if( fclose(file) != 0 )
        ok = 0;
    if( !ok || build_replace_file(temporary, path) != 0 )
        TORIRS_ERR("torirsmaped: cannot write %s\n", path);
}

/** The session's generations, once: the file's numbers, the numbering carried
 *  on past any folder a build left (a crash before the file was written),
 *  and `built` only while its folder holds both halves. */
static void
jobs_pair_load(struct ToriRSMapEdJobs* jobs)
{
    char path[TORIRSMAPED_SETUP_PATH_MAX + 64];
    char line[256];
    FILE* file;

    if( jobs->pair_loaded || !jobs->have_setup )
        return;
    jobs->pair_loaded = 1;
    if( jobs->store )
    {
        /* The store's newest published generation is what a launch boots. */
        jobs->pair_last = jobs->pair_built = DevStore_Current(jobs->setup.live_dir);
        if( jobs->pair_built > 0 )
            TORIRS_LOG("torirsmaped: development store in %s/%s: generation %u\n", jobs->setup.live_dir, DEVSTORE_DIR,
                (unsigned)jobs->pair_built);
        return;
    }
    snprintf(path, sizeof(path), "%s/" JOBS_PAIR_FILE, jobs->setup.live_dir);
    file = fopen(path, "rb");
    if( file )
    {
        while( fgets(line, sizeof(line), file) )
        {
            unsigned value;
            if( sscanf(line, " last = %u", &value) == 1 )
                jobs->pair_last = value;
            else if( sscanf(line, " built = %u", &value) == 1 )
                jobs->pair_built = value;
        }
        fclose(file);
    }
#if TORIRSMAPED_JOBS_NATIVE
    {
        DIR* dir;
        struct dirent* entry;
        snprintf(path, sizeof(path), "%s/pair", jobs->setup.live_dir);
        dir = opendir(path);
        while( dir && (entry = readdir(dir)) != NULL )
        {
            uint32_t const number = jobs_pair_number(entry->d_name);
            if( number > jobs->pair_last )
                jobs->pair_last = number;
        }
        if( dir )
            closedir(dir);
    }
    if( jobs->pair_built > 0 )
    {
        char half[TORIRSMAPED_SETUP_PATH_MAX + 64];
        int whole = 1;
        jobs_pair_path(jobs, jobs->pair_built, "server", half, sizeof(half));
        whole &= access(half, F_OK) == 0;
        jobs_pair_path(jobs, jobs->pair_built, "client", half, sizeof(half));
        whole &= access(half, F_OK) == 0;
        if( !whole )
        {
            TORIRS_LOG("torirsmaped: the session's last built generation %u is gone; the session is built again by "
                       "the next RUN\n",
                (unsigned)jobs->pair_built);
            jobs->pair_built = 0;
        }
    }
#endif
    if( jobs->pair_last > 0 )
        TORIRS_LOG("torirsmaped: world pair generations in %s/pair: last %u, built %u\n", jobs->setup.live_dir,
            (unsigned)jobs->pair_last, (unsigned)jobs->pair_built);
}

#if TORIRSMAPED_JOBS_NATIVE
/** Delete `path`, a folder of the session's own, and everything under it (a
 *  link is removed, never followed). 1 when it is gone. */
static int
jobs_remove_tree(const char* path)
{
    if( access(path, F_OK) != 0 )
        return 1;
    jobs_empty_dir(path);
    (void)rmdir(path);
    return access(path, F_OK) != 0;
}
#endif

/** Delete every generation folder nothing needs: not the running one, the
 *  newest built, the one being built, nor one a launch or a reload is
 *  switching to; and the single-folder layout's pair/server. A folder that
 *  will not go (Windows: the game server, or a stray process, still holds a
 *  file in it) is counted and tried again by jobs_pair_service. */
static void
jobs_pair_sweep(struct ToriRSMapEdJobs* jobs)
{
#if TORIRSMAPED_JOBS_NATIVE
    char path[TORIRSMAPED_SETUP_PATH_MAX + 64];
    DIR* dir;
    struct dirent* entry;
    uint32_t doomed[64];
    int doomed_count = 0;
    int old_layout = 0;

    if( !jobs->have_setup || !jobs_pair_world() )
        return;
    /* The store keeps its generations and prunes them itself, when its
     * service opens, never below the floor this server gives it. */
    if( jobs->store )
        return;
    jobs_pair_load(jobs);
    jobs->pair_swept_ms = jobs_now_ms();
    jobs->pair_garbage = 0;
    snprintf(path, sizeof(path), "%s/pair", jobs->setup.live_dir);
    dir = opendir(path);
    if( !dir )
        return;
    while( (entry = readdir(dir)) != NULL )
    {
        uint32_t const number = jobs_pair_number(entry->d_name);
        if( strcmp(entry->d_name, "server") == 0 )
            old_layout = 1;
        if( number == 0 || number == jobs->pair_running || number == jobs->pair_built
            || number == jobs->pair_building || number == jobs->pair_launching || number == jobs->pair_reloading )
            continue;
        if( doomed_count < (int)(sizeof(doomed) / sizeof(doomed[0])) )
            doomed[doomed_count++] = number;
        else
            jobs->pair_garbage++; /* the next sweep */
    }
    closedir(dir);
    for( int i = 0; i < doomed_count; i++ )
    {
        jobs_pair_path(jobs, doomed[i], NULL, path, sizeof(path));
        if( jobs_remove_tree(path) )
            TORIRS_LOG("torirsmaped: deleted the world pair generation %u (%s)\n", (unsigned)doomed[i], path);
        else
        {
            if( jobs->pair_garbage++ == 0 )
                TORIRS_LOG("torirsmaped: generation %u (%s) is still in use; deleting it later\n",
                    (unsigned)doomed[i], path);
        }
    }
    /* Before generations a world's server cache was <live>/pair/server (and
     * its client cache <live>/cache, which a tree session's live dir uses as
     * its own and so is left). Nothing boots it any more. */
    if( old_layout )
    {
        snprintf(path, sizeof(path), "%s/pair/server", jobs->setup.live_dir);
        if( jobs_remove_tree(path) )
            TORIRS_LOG("torirsmaped: deleted %s, a world pair of the layout before generations\n", path);
        else
            jobs->pair_garbage++;
    }
    /* The state every generation shared before each kept its own. */
    snprintf(path, sizeof(path), "%s/pair/pack.state", jobs->setup.live_dir);
    (void)unlink(path);
#else
    (void)jobs;
#endif
}

/** Once per service pass: the first sweep of a world's session (leftovers of an
 *  earlier editor server), then again every few seconds while something
 *  would not delete. */
static void
jobs_pair_service(struct ToriRSMapEdJobs* jobs)
{
    if( !jobs->have_setup || !jobs_pair_world() )
        return;
    if( !jobs->pair_loaded )
    {
        jobs_pair_load(jobs);
        jobs_pair_sweep(jobs);
        return;
    }
    if( jobs->pair_garbage > 0 && jobs_now_ms() - jobs->pair_swept_ms >= 5000 )
        jobs_pair_sweep(jobs);
}

/** A pair build starts: its generation, given out and written down before
 *  the build writes a byte (a restarted editor server never reuses it). It
 *  follows jobs->pair_built's folder (MAPED_PAIR_PREVIOUS), which the sweep
 *  keeps while the build runs. */
static uint32_t
jobs_pair_begin(struct ToriRSMapEdJobs* jobs)
{
    char path[TORIRSMAPED_SETUP_PATH_MAX + 64];

    jobs_pair_load(jobs);
    if( jobs->store )
    {
        /* The service publishes the next one (its answer says which). */
        jobs->pair_last = DevStore_Current(jobs->setup.live_dir);
        jobs->pair_building = jobs->pair_last + 1;
        return jobs->pair_building;
    }
    jobs->pair_last++;
    jobs->pair_building = jobs->pair_last;
    jobs_pair_save(jobs);
    /* A folder of that number from an earlier editor server that crashed
     * before writing the file: never the new build's. */
#if TORIRSMAPED_JOBS_NATIVE
    jobs_pair_path(jobs, jobs->pair_building, NULL, path, sizeof(path));
    (void)jobs_remove_tree(path);
#else
    (void)path;
#endif
    return jobs->pair_building;
}

/** The pair build in flight ended: a good one is the newest built (what a
 *  launch boots and the reload names); a failed or cancelled one's folder
 *  goes, and no earlier generation is touched. */
static void
jobs_pair_end(
    struct ToriRSMapEdJobs* jobs,
    int ok)
{
    uint32_t const generation = jobs->pair_building;

    if( generation == 0 )
        return;
    jobs->pair_building = 0;
    if( ok )
    {
        jobs->pair_built = generation;
        jobs_pair_save(jobs);
    }
    else if( !jobs->store )
    {
#if TORIRSMAPED_JOBS_NATIVE
        char path[TORIRSMAPED_SETUP_PATH_MAX + 64];
        jobs_pair_path(jobs, generation, NULL, path, sizeof(path));
        if( jobs_remove_tree(path) )
            TORIRS_LOG("torirsmaped: the failed build's generation %u is deleted; the session keeps generation %u\n",
                (unsigned)generation, (unsigned)jobs->pair_built);
#endif
    }
    jobs_pair_sweep(jobs);
}

/** Start `what`. On a refusal, FACT_BUILD_DONE says so at once. */
static enum EditorHost_Status
jobs_build_start(
    struct ToriRSMapEd* maped,
    uint32_t what,
    const char* quest,
    int for_run)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    struct ToriRSMapEdBuildJob job;
    enum EditorHost_Status status;

    assert(!jobs->building);
    assert(quest);
    memset(&job, 0, sizeof(job));
    job.what = (enum ToriRSMapEdBuildWhat)what;
    snprintf(job.quest, sizeof(job.quest), "%s", quest);
    if( what == TORIRSMAPED_BUILD_CLIENT_CACHE || what == TORIRSMAPED_BUILD_RUN )
    {
        job.squares = jobs->pending_squares;
        job.square_count = jobs->pending_square_count;
    }
    if( what == TORIRSMAPED_BUILD_PUBLISH )
    {
        jobs_pair_load(jobs);
        job.store = jobs->store;
        job.pair_generation = jobs->pair_running ? jobs->pair_running : jobs->pair_built;
    }
    if( !jobs->have_runner )
        status = EDITOR_HOST_UNSUPPORTED;
    else
    {
        status = jobs_build_prepare(maped, &job);
        /* On a world every pair build writes a generation of its own. */
        if( status == EDITOR_HOST_OK && jobs->have_setup && jobs_pair_world()
            && (what == TORIRSMAPED_BUILD_PACKS || what == TORIRSMAPED_BUILD_CLIENT_CACHE
                || what == TORIRSMAPED_BUILD_RUN) )
        {
            job.pair_generation = jobs_pair_begin(jobs);
            job.pair_previous = jobs->pair_built;
            job.store = jobs->store;
            job.scripts_only = jobs->run_scripts_only;
            /* Exactly what changed since the current generation: the saves
             * this Submit just made are in it (the journal), and whatever
             * the watcher holds is noted first. */
            if( maped->changes )
            {
                assert(!jobs->build_changes_taken);
                ToriRSMapEd_WatchNoteChanges(maped);
                ToriRSMapEdChangeSet_Take(maped->changes, &jobs->build_changes);
                jobs->build_changes_taken = 1;
                job.changes = &jobs->build_changes;
                {
                    char line[200];
                    snprintf(line, sizeof(line), "changed set: %d file(s) since the current generation%s",
                        jobs->build_changes.count, jobs->build_changes.catch_up ? ", and the catch-up" : "");
                    live_line(maped, line, (uint32_t)strlen(line));
                    TORIRS_REPORT("torirsmaped: %s%s\n", line, jobs->run_scripts_only ? " (scripts only)" : "");
                    for( int i = 0; i < jobs->build_changes.count && i < 64; i++ )
                        TORIRS_REPORT("torirsmaped:   changed %s\n", jobs->build_changes.paths[i]);
                }
            }
        }
        if( status == EDITOR_HOST_OK )
            status = jobs->runner.start(jobs->runner.ctx, &job);
        if( status != EDITOR_HOST_OK )
        {
            jobs_pair_end(jobs, 0);
            jobs_build_changes_end(maped, 0);
        }
    }
    if( status != EDITOR_HOST_OK )
        return status;

    jobs->building = 1;
    jobs->build_no_change = 0;
    jobs->build_what = what;
    jobs->build_for_run = for_run;
    /* The unbuilt squares this build has (every one is pending); a save
     * while it runs adds after the mark, and stays owed. */
    jobs->unbuilt_build_mark =
        what == TORIRSMAPED_BUILD_CLIENT_CACHE || what == TORIRSMAPED_BUILD_RUN ? jobs->unbuilt_square_count : 0;
    ToriRSMapEd_BufFree(&jobs->build_units);
    memset(&jobs->build_units, 0, sizeof(jobs->build_units));
    jobs->build_unit_count = 0;
    jobs->build_archive_count = 0;
    jobs->build_tail_head = 0;
    jobs->build_tail_count = 0;
    jobs->build_first_error[0] = '\0';
    return EDITOR_HOST_OK;
}

/** The changed set the build took: in the current generation now (`kept`),
 *  or owed to the next build. */
static void
jobs_build_changes_end(
    struct ToriRSMapEd* maped,
    int kept)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;

    if( !jobs->build_changes_taken )
        return;
    jobs->build_changes_taken = 0;
    if( !maped->changes )
    {
        ToriRSMapEdChangeList_Free(&jobs->build_changes);
        return;
    }
    if( kept )
        ToriRSMapEdChangeSet_Commit(maped->changes, &jobs->build_changes);
    else
        ToriRSMapEdChangeSet_Return(maped->changes, &jobs->build_changes);
}

static void
jobs_build_send_done(
    struct ToriRSMapEd* maped,
    uint32_t what,
    enum EditorHost_Status status,
    int with_results)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    struct ToriRSMapEdBuf payload;

    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, what);
    ToriRSMapEd_PutU32(&payload, (uint32_t)status);
    if( with_results )
    {
        ToriRSMapEd_PutU32(&payload, jobs->build_unit_count);
        if( ToriRSMapEd_BufAvailable(&jobs->build_units) > 0 )
            ToriRSMapEd_BufWrite(&payload, ToriRSMapEd_BufPeek(&jobs->build_units),
                ToriRSMapEd_BufAvailable(&jobs->build_units));
        ToriRSMapEd_PutU32(&payload, (uint32_t)jobs->build_archive_count);
        for( int i = 0; i < jobs->build_archive_count; i++ )
        {
            ToriRSMapEd_PutU32(&payload, jobs->build_archives[2 * i]);
            ToriRSMapEd_PutU32(&payload, jobs->build_archives[2 * i + 1]);
        }
    }
    else
    {
        ToriRSMapEd_PutU32(&payload, 0);
        ToriRSMapEd_PutU32(&payload, 0);
    }
    jobs_broadcast(maped, TORIRSMAPED_FACT_BUILD_DONE, &payload);
    ToriRSMapEd_BufFree(&payload);
}

/** Why the build in `jobs->build_tail` failed, one line ("" when it printed
 *  nothing useful). */
static void
jobs_build_failure_line(
    const struct ToriRSMapEdJobs* jobs,
    char* out,
    size_t out_size)
{
    const char* lines[JOBS_BUILD_TAIL] = { NULL };
    if( jobs->build_first_error[0] )
    {
        snprintf(out, out_size, "%s", jobs->build_first_error);
        return;
    }
    for( int i = 0; i < jobs->build_tail_count; i++ )
        lines[i] = jobs->build_tail[(jobs->build_tail_head + i) % JOBS_BUILD_TAIL];
    (void)ToriRSMapEd_BuildFailureLine(lines, jobs->build_tail_count, out, out_size);
}

static void live_line(struct ToriRSMapEd* maped, const char* line, uint32_t length);

/** A failed build's last lines again, after its BUILD_DONE, so the panel's
 *  log ends on the reason and not on a hundred lines of progress. */
static void
jobs_build_report_failure(
    struct ToriRSMapEd* maped,
    uint32_t what)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    int shown = 0;
    int first;
    char line[JOBS_BUILD_TAIL_LINE + 64];

    /* The last JOBS_FAILURE_LINES lines that are not make's own. */
    first = jobs->build_tail_count;
    while( first > 0 && shown < JOBS_FAILURE_LINES )
    {
        first--;
        if( !build_line_is_noise(jobs->build_tail[(jobs->build_tail_head + first) % JOBS_BUILD_TAIL]) )
            shown++;
    }
    snprintf(line, sizeof(line), "the %s build failed; its last lines:", ToriRSMapEd_BuildWhatName(what));
    live_line(maped, line, (uint32_t)strlen(line));
    /* Its first diagnostic first: the tail is often warnings after it. */
    if( jobs->build_first_error[0] )
    {
        snprintf(line, sizeof(line), "  %s", jobs->build_first_error);
        live_line(maped, line, (uint32_t)strlen(line));
    }
    for( int i = first; i < jobs->build_tail_count; i++ )
    {
        const char* text = jobs->build_tail[(jobs->build_tail_head + i) % JOBS_BUILD_TAIL];
        if( build_line_is_noise(text) )
            continue;
        snprintf(line, sizeof(line), "  %s", text);
        live_line(maped, line, (uint32_t)strlen(line));
    }
    TORIRS_LOG("torirsmaped: the %s build failed\n", ToriRSMapEd_BuildWhatName(what));
}

/** The build finished: report it, keep its archives for the reload, and move
 *  RUN on (or stop it). */
static void
jobs_build_finished(
    struct ToriRSMapEd* maped,
    enum EditorHost_Status status)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    uint32_t const what = jobs->build_what;
    int const for_run = jobs->build_for_run;
    uint32_t const generation = jobs->pair_building;

    jobs->building = 0;
    /* Nothing moved since the generation the build followed: no generation
     * was published (its number is not used again), the world keeps the one
     * it runs, and nothing is reloaded. */
    if( status == EDITOR_HOST_OK && jobs->build_no_change && generation > 0 )
    {
        char line[160];
#if TORIRSMAPED_JOBS_NATIVE
        char path[TORIRSMAPED_SETUP_PATH_MAX + 64];
        jobs_pair_path(jobs, generation, NULL, path, sizeof(path));
        (void)jobs_remove_tree(path);
#endif
        jobs->pair_building = 0;
        jobs_pair_sweep(jobs);
        jobs_run_scratch_remove(maped);
        jobs_build_changes_end(maped, 1);
        jobs_build_send_done(maped, what, status, 1);
        snprintf(line, sizeof(line), "world pair: no change since generation %u; nothing built or reloaded",
            (unsigned)jobs->pair_built);
        live_line(maped, line, (uint32_t)strlen(line));
        if( for_run )
        {
            static const uint32_t none[4] = { 0, 0, 0, 0 };
            jobs_run_finish(maped, EDITOR_HOST_OK, TORIRSMAPED_RUN_STEP_DONE, line, none, NULL, 0);
        }
        return;
    }
    jobs->build_no_change = 0;
    /* A world's generation: built, or its folder gone (the session keeps the
     * one it had). */
    jobs_pair_end(jobs, status == EDITOR_HOST_OK);
    jobs_build_changes_end(maped, status == EDITOR_HOST_OK);
    jobs_run_scratch_remove(maped);
    /* The squares a good client build had are in the session's cache now. */
    if( status == EDITOR_HOST_OK && jobs->unbuilt_build_mark > 0 )
    {
        int const mark = jobs->unbuilt_build_mark;
        memmove(jobs->unbuilt_squares, jobs->unbuilt_squares + 2 * mark,
            (size_t)(jobs->unbuilt_square_count - mark) * 2 * sizeof(int32_t));
        jobs->unbuilt_square_count -= mark;
        jobs_unbuilt_write(jobs);
    }
    jobs->unbuilt_build_mark = 0;
    jobs_build_send_done(maped, what, status, 1);
    /* Both builds name archives: the client cache's (index, archive) rows and
     * the packs build's server-pack groups (index 255, from the manifest
     * diff). Every one is owed to the next reload. */
    if( status == EDITOR_HOST_OK
        && (what == TORIRSMAPED_BUILD_CLIENT_CACHE || what == TORIRSMAPED_BUILD_PACKS
            || what == TORIRSMAPED_BUILD_RUN) )
    {
        for( int i = 0; i < jobs->build_archive_count; i++ )
        {
            int known = 0;
            for( int p = 0; p < jobs->pending_archive_count; p++ )
            {
                if( jobs->pending_archives[2 * p] == jobs->build_archives[2 * i]
                    && jobs->pending_archives[2 * p + 1] == jobs->build_archives[2 * i + 1] )
                    known = 1;
            }
            if( known || jobs->pending_archive_count >= JOBS_ARCHIVES_MAX )
                continue;
            jobs->pending_archives[2 * jobs->pending_archive_count] = jobs->build_archives[2 * i];
            jobs->pending_archives[2 * jobs->pending_archive_count + 1] = jobs->build_archives[2 * i + 1];
            jobs->pending_archive_count++;
        }
        /* Every archive owed so far is in this Submit's reload (only a build
         * adds one). */
        if( for_run )
            jobs->mark_archives = jobs->pending_archive_count;
    }
    if( what == TORIRSMAPED_BUILD_PACKS || what == TORIRSMAPED_BUILD_CLIENT_CACHE || what == TORIRSMAPED_BUILD_RUN )
    {
        if( status != EDITOR_HOST_OK )
            jobs->build_failed_what = what;
        else if( jobs->build_failed_what == what )
            jobs->build_failed_what = 0;
    }
    if( status != EDITOR_HOST_OK )
        jobs_build_report_failure(maped, what);
    /* The generation's outcome, in the Live log in every build. */
    if( generation > 0 )
    {
        char line[160];
        if( status == EDITOR_HOST_OK )
            snprintf(line, sizeof(line), "world pair: generation %u built", (unsigned)generation);
        else if( jobs->pair_built > 0 )
            snprintf(line, sizeof(line), "world pair: generation %u failed and is removed; kept generation %u, the last "
                                         "good build", (unsigned)generation, (unsigned)jobs->pair_built);
        else
            snprintf(line, sizeof(line), "world pair: generation %u failed and is removed; no generation has built yet",
                (unsigned)generation);
        live_line(maped, line, (uint32_t)strlen(line));
    }
    if( !for_run )
        return;

    if( status != EDITOR_HOST_OK )
    {
        char message[JOBS_BUILD_TAIL_LINE + 160];
        char why[JOBS_BUILD_TAIL_LINE];
        const char* which = ToriRSMapEd_BuildWhatName(what);
        uint32_t step = TORIRSMAPED_RUN_STEP_BUILD;

        jobs_build_failure_line(jobs, why, sizeof(why));
        if( what == TORIRSMAPED_BUILD_RUN )
        {
            /* The two halves ran at once: make's error lines name the half
             * that failed. */
            int packs_failed = 0;
            int client_failed = 0;
            for( int i = 0; i < jobs->build_tail_count; i++ )
            {
                const char* text = jobs->build_tail[(jobs->build_tail_head + i) % JOBS_BUILD_TAIL];
                if( strstr(text, "[torirsserver-packs]") || strstr(text, "== packs: FAILED") )
                    packs_failed = 1;
                if( strstr(text, "[maped-client-cache]") )
                    client_failed = 1;
            }
            which = packs_failed && client_failed ? "packs and client cache"
                    : packs_failed              ? "packs"
                    : client_failed             ? "client cache"
                                                : "packs and client cache";
        }
        else if( what == TORIRSMAPED_BUILD_PACKS )
            step = TORIRSMAPED_RUN_STEP_PACKS;
        else if( what == TORIRSMAPED_BUILD_CLIENT_CACHE )
            step = TORIRSMAPED_RUN_STEP_CLIENT_CACHE;
        /* RUN stops here: nothing is launched or reloaded on a failed build. */
        if( generation > 0 && jobs->pair_built > 0 )
            snprintf(message, sizeof(message),
                "the world's pair build (generation %u) failed%s%s; nothing was reloaded: the session keeps "
                "generation %u, its last good build",
                (unsigned)generation, why[0] ? ": " : "", why, (unsigned)jobs->pair_built);
        else if( generation > 0 )
            snprintf(message, sizeof(message),
                "the world's pair build (generation %u) failed%s%s; nothing was launched or reloaded",
                (unsigned)generation, why[0] ? ": " : "", why);
        else
            snprintf(message, sizeof(message), "the %s build failed%s%s; nothing was launched or reloaded",
                which, why[0] ? ": " : "", why);
        jobs_run_finish(maped, status, step, message, NULL, NULL, 0);
        return;
    }
    jobs_run_step_enter(maped, TORIRSMAPED_RUN_STEP_RELOAD);
    jobs_run_reload(maped);
}

static void
jobs_build_service(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    struct ToriRSMapEdBuildSink sink;
    enum EditorHost_Status status = EDITOR_HOST_OK;

    if( !jobs->building )
        return;
    sink.user = maped;
    sink.line = jobs_build_sink_line;
    sink.unit = jobs_build_sink_unit;
    sink.archive = jobs_build_sink_archive;
    if( jobs->runner.poll(jobs->runner.ctx, &sink, &status) )
        return;
    jobs_build_finished(maped, status);
}

/* ---- BUILD ------------------------------------------------------------------ */

static void
handle_build(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    uint32_t what;
    enum EditorHost_Status status;
    char quest[128] = "";
    int has_quest = 0;

    if( length < 4 )
    {
        session->alive = 0;
        return;
    }
    what = ToriRSMapEd_ReadU32(body);
    if( length > 4 )
    {
        /* u32 what, string arg: what the quest kinds carry. */
        struct ToriRSMapEdReader reader;
        ToriRSMapEd_ReaderInit(&reader, body + 4, length - 4);
        ToriRSMapEd_GetString(&reader, quest, sizeof(quest));
        if( reader.bad || reader.at != reader.length )
        {
            session->alive = 0;
            return;
        }
        has_quest = 1;
    }
    /* A manual BUILD never runs beside a Submit's steps or a restart; it is
     * not a Submit, so it is answered, not queued. */
    if( jobs->building || jobs->run_step != TORIRSMAPED_RUN_STEP_IDLE || jobs->submit_running.id
        || jobs->restart_phase )
        status = EDITOR_HOST_REFUSED;
    /* A kind that takes an argument without it, or another kind with one,
     * or an argument no make command line should carry, is answered, never
     * run. So is a number this server has no kind for: with an argument it
     * is REFUSED here, bare it reaches the runner, which has no command for
     * it and answers UNSUPPORTED. The reserved 4 (the interface editor's
     * compile, which carried a script name) is such a number. */
    else if( ToriRSMapEd_BuildWhatTakesArg(what) != has_quest
             || (has_quest && !ToriRSMapEd_BuildArgValid(what, quest)) )
        status = EDITOR_HOST_REFUSED;
    else
        status = jobs_build_start(maped, what, quest, 0);
    if( status != EDITOR_HOST_OK )
    {
        jobs_build_send_done(maped, what, status, 0);
        return;
    }
    /* A runner that is done at once still answers through the service pass,
     * so every build reports the same way. */
    jobs_build_service(maped);
}

/* ---- RUN ---------------------------------------------------------------------- */

/* RUN's progress (FACT_RUN_PROGRESS, torirs_maped_build.h).
 *
 * A RUN is four steps -- save, build, reload, play client -- and the bar's
 * only honest source of "how far" is how long each took the last time it ran
 * on this session: a build's tools print a line per unit, not a count, and a
 * reload answers when the server has swapped. So the session remembers the last
 * finished RUN's step durations and its build's unit count
 * (<live>/run_times.ini), the whole-RUN percent weighs the steps by them, and
 * within the build the units reported so far are set against that count.
 * Without a history the step's own clock still moves the bar, asymptotically,
 * and the remaining time reads unknown. */

static const uint32_t k_run_steps[4] = { TORIRSMAPED_RUN_STEP_SAVE, TORIRSMAPED_RUN_STEP_BUILD,
    TORIRSMAPED_RUN_STEP_RELOAD, TORIRSMAPED_RUN_STEP_PLAY };
/** The weights without a history, i.e. a session's FIRST RUN, which is the
 *  cold one: its build is a 20 s client pack on this Mac (2026-11-02). */
static const uint32_t k_run_default_ms[4] = { 300, 20000, 800, 3000 };
static const char* const k_run_times_keys[4] = { "save_ms", "build_ms", "reload_ms", "play_ms" };

static int64_t
jobs_now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int
jobs_run_step_index(uint32_t step)
{
    for( int i = 0; i < 4; i++ )
    {
        if( k_run_steps[i] == step )
            return i;
    }
    return -1;
}

static void
jobs_run_times_path(
    const struct ToriRSMapEdJobs* jobs,
    char* out,
    size_t out_size)
{
    snprintf(out, out_size, "%s/run_times.ini", jobs->setup.live_dir);
}

static void
jobs_run_times_load(struct ToriRSMapEdJobs* jobs)
{
    char path[TORIRSMAPED_SETUP_PATH_MAX + 32];
    char line[256];
    FILE* file;

    if( jobs->run_times_loaded || !jobs->have_setup )
        return;
    jobs->run_times_loaded = 1;
    jobs_run_times_path(jobs, path, sizeof(path));
    file = fopen(path, "rb");
    if( !file )
        return;
    while( fgets(line, sizeof(line), file) )
    {
        char key[64];
        unsigned value;
        if( sscanf(line, " %63[a-z_] = %u", key, &value) != 2 )
            continue;
        for( int i = 0; i < 4; i++ )
        {
            if( strcmp(key, k_run_times_keys[i]) == 0 )
                jobs->step_last_ms[i] = value;
        }
        if( strcmp(key, "build_units") == 0 )
            jobs->build_last_units = value;
    }
    fclose(file);
}

/** A RUN finished every step: its measured steps become the next RUN's
 *  estimate, on disk so a restarted editor server keeps them. */
static void
jobs_run_times_record(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    char path[TORIRSMAPED_SETUP_PATH_MAX + 32];
    int const last = jobs_run_step_index(jobs->run_step);
    FILE* file;

    if( last >= 0 && jobs->step_started_ms > 0 )
    {
        int64_t const took = jobs_now_ms() - jobs->step_started_ms;
        jobs->step_run_ms[last] = took > 0 ? (uint32_t)took : 1;
    }
    for( int i = 0; i < 4; i++ )
    {
        if( jobs->step_run_ms[i] )
            jobs->step_last_ms[i] = jobs->step_run_ms[i];
    }
    if( jobs->build_unit_count )
        jobs->build_last_units = jobs->build_unit_count;
    /* Where a Submit's time went, step by step (the build service's own
     * share and the game server's are logged where they answer). */
    TORIRS_REPORT("torirsmaped: Submit steps: %s %u, %s %u, %s %u, %s %u ms\n", k_run_times_keys[0],
        jobs->step_run_ms[0], k_run_times_keys[1], jobs->step_run_ms[1], k_run_times_keys[2], jobs->step_run_ms[2],
        k_run_times_keys[3], jobs->step_run_ms[3]);
    if( !jobs->have_setup )
        return;
    jobs_run_times_path(jobs, path, sizeof(path));
    file = fopen(path, "wb");
    if( !file )
        return;
    fprintf(file, "; The last RUN that finished on this session, step by step: what the RUN\n"
                  "; progress bar's estimate weighs by (torirsmaped/torirs_maped_build.h).\n");
    for( int i = 0; i < 4; i++ )
        fprintf(file, "%s = %u\n", k_run_times_keys[i], jobs->step_last_ms[i]);
    fprintf(file, "build_units = %u\n", jobs->build_last_units);
    fclose(file);
}

/** RUN moves to `step`: the step it leaves is timed, the new one's clock
 *  starts, and every window hears the status and a progress row. A step
 *  re-entered (PLAY decides twice) is not re-timed. */
static void
jobs_run_step_enter(
    struct ToriRSMapEd* maped,
    uint32_t step)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    int64_t const now = jobs_now_ms();
    int const leaving = jobs_run_step_index(jobs->run_step);

    if( jobs->run_step == step )
        return;
    if( leaving >= 0 && jobs->step_started_ms > 0 )
    {
        int64_t const took = now - jobs->step_started_ms;
        jobs->step_run_ms[leaving] = took > 0 ? (uint32_t)took : 1;
    }
    if( step == TORIRSMAPED_RUN_STEP_SAVE )
    {
        memset(jobs->step_run_ms, 0, sizeof(jobs->step_run_ms));
        jobs_run_times_load(jobs);
    }
    jobs->run_step = step;
    jobs->step_started_ms = now;
    jobs->progress_sent_ms = 0;
    /* The build's units are counted from this RUN's build, not the last
     * job's (its count stays until jobs_build_start resets it). */
    if( step == TORIRSMAPED_RUN_STEP_BUILD )
        jobs->build_unit_count = 0;
    if( step == TORIRSMAPED_RUN_STEP_SAVE )
        snprintf(jobs->progress_detail, sizeof(jobs->progress_detail), "saving the edited documents");
    else if( step == TORIRSMAPED_RUN_STEP_BUILD )
        snprintf(jobs->progress_detail, sizeof(jobs->progress_detail), "packs and client cache");
    else if( step == TORIRSMAPED_RUN_STEP_RELOAD )
        snprintf(jobs->progress_detail, sizeof(jobs->progress_detail), "reloading the live server");
    else
        jobs->progress_detail[0] = '\0';
    jobs_progress_broadcast(maped, 1);
}

static void
jobs_progress_broadcast(
    struct ToriRSMapEd* maped,
    int force)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    struct ToriRSMapEdBuf payload;
    int const index = jobs_run_step_index(jobs->run_step);
    int64_t const now = jobs_now_ms();
    uint32_t weights[4];
    uint64_t total = 0;
    uint64_t done = 0;
    uint64_t later = 0;
    int64_t elapsed;
    double fraction;
    double time_fraction;
    uint32_t percent;
    uint32_t remaining;
    const char* detail;

    if( index < 0 || jobs->step_started_ms <= 0 )
        return;
    if( !force && now - jobs->progress_sent_ms < 250 )
        return;
    jobs->progress_sent_ms = now;
    elapsed = now - jobs->step_started_ms;
    if( elapsed < 0 )
        elapsed = 0;
    for( int i = 0; i < 4; i++ )
    {
        weights[i] = jobs->step_last_ms[i] ? jobs->step_last_ms[i] : k_run_default_ms[i];
        total += weights[i];
        if( i < index )
            done += weights[i];
        if( i > index )
            later += weights[i];
    }
    /* The step's clock against its last duration, never reaching the end
     * on its own: a step that runs long holds at 95 %. Without a history it
     * approaches 90 % asymptotically. */
    if( jobs->step_last_ms[index] )
        time_fraction = (double)elapsed / (double)jobs->step_last_ms[index];
    else
        time_fraction = (double)elapsed / ((double)elapsed + (double)k_run_default_ms[index]);
    if( time_fraction > 0.95 )
        time_fraction = 0.95;
    fraction = time_fraction;
    if( jobs->run_step == TORIRSMAPED_RUN_STEP_BUILD && jobs->build_last_units > 0 && jobs->building )
    {
        double const units = (double)jobs->build_unit_count / (double)jobs->build_last_units;
        if( units > fraction )
            fraction = units > 0.97 ? 0.97 : units;
    }
    percent = (uint32_t)(((double)done + fraction * (double)weights[index]) * 100.0 / (double)total);
    if( percent > 99 )
        percent = 99;
    if( jobs->step_last_ms[index] )
    {
        int64_t left = (int64_t)weights[index] - elapsed;
        remaining = (uint32_t)((left > 0 ? left : 0) + (int64_t)later);
    }
    else
        remaining = 0xFFFFFFFFu;
    detail = jobs->progress_detail;
    if( jobs->run_step == TORIRSMAPED_RUN_STEP_PLAY && jobs->play_message[0] )
        detail = jobs->play_message;

    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, jobs->run_step);
    ToriRSMapEd_PutU32(&payload, (uint32_t)index + 1);
    ToriRSMapEd_PutU32(&payload, 4);
    ToriRSMapEd_PutU32(&payload, percent);
    ToriRSMapEd_PutU32(&payload, (uint32_t)(fraction * 100.0));
    ToriRSMapEd_PutU32(&payload, (uint32_t)elapsed);
    ToriRSMapEd_PutU32(&payload, remaining);
    ToriRSMapEd_PutString(&payload, detail);
    jobs_broadcast(maped, TORIRSMAPED_FACT_RUN_PROGRESS, &payload);
    ToriRSMapEd_BufFree(&payload);
}

/** Once per service pass: the bar keeps moving between the tools' lines. */
static void
jobs_progress_service(struct ToriRSMapEd* maped)
{
    if( maped->jobs->run_step != TORIRSMAPED_RUN_STEP_IDLE )
        jobs_progress_broadcast(maped, 0);
}


static void
jobs_run_finish(
    struct ToriRSMapEd* maped,
    enum EditorHost_Status status,
    uint32_t step,
    const char* message,
    const uint32_t* counts,
    const struct ToriRSMapEdBuf* restart_rows,
    uint32_t restart_count)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    struct ToriRSMapEdBuf payload;

    /* What this Submit's saves wrote goes into the catalog on the next
     * service pass, after this job has answered (jobs_run_start). */
    jobs->catalog_owed = 1;
    /* A scripts-only job's steps are not a whole Submit's: they would make
     * the next full one's estimate read seconds. */
    if( status == EDITOR_HOST_OK && jobs->submit_running.scope != TORIRSMAPED_SUBMIT_SCRIPTS )
        jobs_run_times_record(maped);
    jobs->run_step = TORIRSMAPED_RUN_STEP_IDLE;
    jobs->step_started_ms = 0;
    jobs->reload_waiting = 0;
    jobs->run_play_waiting = 0;
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, (uint32_t)status);
    ToriRSMapEd_PutU32(&payload, step);
    ToriRSMapEd_PutString(&payload, message ? message : "");
    for( int i = 0; i < 4; i++ )
        ToriRSMapEd_PutU32(&payload, counts ? counts[i] : 0);
    ToriRSMapEd_PutU32(&payload, restart_count);
    if( restart_rows && ToriRSMapEd_BufAvailable(restart_rows) > 0 )
        ToriRSMapEd_BufWrite(
            &payload, ToriRSMapEd_BufPeek(restart_rows), ToriRSMapEd_BufAvailable(restart_rows));
    TORIRS_LOG("torirsmaped: RUN %s at %s%s%s\n",
        status == EDITOR_HOST_OK ? "done" : "stopped",
        ToriRSMapEd_RunStepName(step),
        message && message[0] ? ": " : "",
        message ? message : "");
    jobs_broadcast(maped, TORIRSMAPED_FACT_RUN_DONE, &payload);
    ToriRSMapEd_BufFree(&payload);
    jobs_live_broadcast_status(maped);
    /* The job those steps were: its outcome, and the next one. */
    jobs_submit_run_ended(maped, status, step, message, counts, restart_rows, restart_count);
}

/** RUN's first step, inline: SAVE_ALL through the server's own save path. */
static enum EditorHost_Status
jobs_run_save(
    struct ToriRSMapEd* maped,
    int scripts_only,
    int* out_saved,
    int* out_failed)
{
    struct Editor_DocRef* rows;
    int capacity;
    int saved = 0;
    int failed = 0;

    *out_saved = 0;
    *out_failed = 0;
    if( !maped->writable )
        return EDITOR_HOST_LOCKED;
    capacity = maped->doc.square_count + maped->doc.spawn_count + maped->doc.text_count + 1;
    rows = ToriMem_Alloc(ToriMem_Editor(), (size_t)capacity * sizeof(*rows));
    assert(rows);
    /* A scripts-only Submit saves the rs2 documents and nothing else: a map
     * or record edit stays unsaved for the next Submit of everything. */
    for( int i = 0; i < maped->doc.text_count && scripts_only; i++ )
    {
        struct Editor_DocHandle handle = { maped->doc.texts[i]->kind, NULL, NULL, maped->doc.texts[i] };
        if( !handle.text->loaded || !handle.text->dirty || strncmp(handle.text->key, "rs2:", 4) != 0 )
            continue;
        if( save_doc(maped, &handle, &rows[saved]) == EDITOR_HOST_OK )
            saved++;
        else
            failed++;
    }
    for( int i = 0; i < maped->doc.square_count && !scripts_only; i++ )
    {
        struct Editor_DocHandle handle = { EDITOR_DOC_SQUARE, &maped->doc.squares[i], NULL, NULL };
        /* A scratch square is placed, never saved (EDITOR_DOC_SCRATCH_STORAGE). */
        if( !handle.square->loaded
            || (!Editor_DocHandleDirty(&handle) && !maped->doc.square_created[i])
            || Editor_DocStorageIsScratch(maped->doc.square_storage[i]) )
            continue;
        if( save_doc(maped, &handle, &rows[saved]) == EDITOR_HOST_OK )
            saved++;
        else
            failed++;
    }
    for( int i = 0; i < maped->doc.spawn_count && !scripts_only; i++ )
    {
        struct Editor_DocHandle handle = { EDITOR_DOC_SPAWN, NULL, maped->doc.spawns[i], NULL };
        if( !handle.spawn->loaded || !handle.spawn->dirty )
            continue;
        if( save_doc(maped, &handle, &rows[saved]) == EDITOR_HOST_OK )
            saved++;
        else
            failed++;
    }
    for( int i = 0; i < maped->doc.text_count && !scripts_only; i++ )
    {
        struct Editor_DocHandle handle = { maped->doc.texts[i]->kind, NULL, NULL, maped->doc.texts[i] };
        if( !handle.text->loaded || !handle.text->dirty )
            continue;
        if( save_doc(maped, &handle, &rows[saved]) == EDITOR_HOST_OK )
            saved++;
        else
            failed++;
    }
    /* What did land is broadcast either way: those mirrors are clean now. */
    broadcast_saved(maped, rows, saved);
    ToriMem_Free(ToriMem_Editor(), rows);
    *out_saved = saved;
    *out_failed = failed;
    return failed ? EDITOR_HOST_IO_ERROR : EDITOR_HOST_OK;
}

/**
 * A Submit job's steps, from its snapshot (the saves) to the build in flight
 * (torirs_maped_submit.c starts them; the build's end, the reload and the play
 * step follow as RUN's always did). `scripts_only`: save the rs2 documents
 * only (the queue checked that nothing else is pending). Every
 * way out that does not leave a build running ends in jobs_run_finish, which
 * ends the job.
 */
static void
jobs_run_start(
    struct ToriRSMapEd* maped,
    int scripts_only)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    enum EditorHost_Status status;
    /* One build path for both scopes: the scope decides what is saved (and
     * the queue, what may be pending). A world's pair build that follows the
     * running generation after script edits alone relinks its client cache
     * and rebuilds the scripts: seconds (torirspack --previous-*). */
    uint32_t const what = TORIRSMAPED_BUILD_RUN;
    int saved;
    int failed;
    char message[1400];

    assert(!jobs->building);
    assert(jobs->run_step == TORIRSMAPED_RUN_STEP_IDLE);
    jobs_run_step_enter(maped, TORIRSMAPED_RUN_STEP_SAVE);
    jobs->run_scripts_only = scripts_only;
    status = jobs_run_save(maped, scripts_only, &saved, &failed);
    /* The files those saves wrote go into the catalog when the Submit ends
     * (jobs_run_finish): its merge takes 0.2-0.6 s, which a Submit would
     * otherwise wait for before its build starts. The build is told them
     * through the changed set (saved_path_add), not the catalog. */
    /* The snapshot: what of the pending lists this job's build holds. A
     * scripts-only build holds none of them (the queue let it run only
     * while they were empty). */
    jobs->mark_squares = scripts_only ? 0 : jobs->pending_square_count;
    jobs->mark_spawns = scripts_only ? 0 : jobs->pending_spawn_count;
    jobs->mark_archives = scripts_only ? 0 : jobs->pending_archive_count;
    jobs->mark_others = scripts_only ? 0 : jobs->pending_other_count;
    if( status != EDITOR_HOST_OK )
    {
        if( status == EDITOR_HOST_LOCKED )
            snprintf(message, sizeof(message),
                "read-only: %s -- close it, or run this window against the daemon (nothing was saved, "
                "built or launched)",
                maped->read_only_reason[0] ? maped->read_only_reason : "another server holds the tree's lock");
        else
            snprintf(message, sizeof(message), "%d document(s) did not save", failed);
        jobs_run_finish(maped, status, TORIRSMAPED_RUN_STEP_SAVE, message, NULL, NULL, 0);
        return;
    }
    jobs_run_step_enter(maped, TORIRSMAPED_RUN_STEP_BUILD);
    /* A scripts-only Submit places no scratch square. */
    status = scripts_only ? EDITOR_HOST_OK : jobs_run_scratch_write(maped);
    if( status != EDITOR_HOST_OK )
    {
        jobs_run_scratch_remove(maped);
        jobs_run_finish(maped, status, TORIRSMAPED_RUN_STEP_BUILD,
            "a scratch square could not be written for the build; nothing was built or launched", NULL, NULL, 0);
        return;
    }
    status = jobs_build_start(maped, what, "", 1);
    if( status != EDITOR_HOST_OK )
    {
        jobs_run_scratch_remove(maped);
        jobs_build_send_done(maped, what, status, 0);
        jobs_run_finish(maped, status, TORIRSMAPED_RUN_STEP_BUILD,
            jobs->have_runner ? "the build did not start" : "this server has no build runner", NULL, NULL, 0);
        return;
    }
    jobs_live_broadcast_status(maped);
    jobs_build_service(maped);
}

/** RUN (54): a Submit of everything from an editor window, for one release
 *  (torirs_maped_build.h "Submit"). Queued like any other; never refused. */
static void
handle_run(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t length)
{
    if( length != 0 )
    {
        session->alive = 0;
        return;
    }
    jobs_submit_request(maped, TORIRSMAPED_SUBMIT_EVERYTHING, TORIRSMAPED_SUBMIT_FROM_WINDOW, 0, 0);
}

/*
 * The editor server's half of a session (torirs_maped_session.h): open on the
 * session's lock, boot its game server when it opens, keep session.json
 * current, and REQ_REVCONFIG_LIST. Compiled INTO torirs_maped.c, after the
 * build and live halves, whose job state it reads and whose launch it calls
 * (the same launch Submit's first boot and Restart world use).
 */

#include <dirent.h>

enum
{
    /* ToriRSMapEd_SessionService's boot steps. */
    SESSION_BOOT_NONE = 0,
    /** Attached: the next pass launches on the pair there is, or builds one. */
    SESSION_BOOT_START,
    /** The first pair is building (a PACKS build: every window sees it). */
    SESSION_BOOT_BUILDING,
    /** Launched (or nothing to launch): the boot step is done. */
    SESSION_BOOT_DONE,
};

static const char*
session_state_name(const struct ToriRSMapEd* maped)
{
    const struct ToriRSMapEdJobs* jobs = maped->jobs;

    if( maped->session_boot == SESSION_BOOT_BUILDING || jobs->building )
        return "building";
    if( jobs->live_state == TORIRSMAPED_LIVE_CONNECTING )
        return "booting";
    if( jobs->live_state == TORIRSMAPED_LIVE_ATTACHED )
        return "running";
    if( jobs->live_state == TORIRSMAPED_LIVE_FAILED )
        return "failed";
    return "stopped";
}

/** A line in every window's Live log and on stderr. */
static void
session_say(
    struct ToriRSMapEd* maped,
    const char* line)
{
    TORIRS_REPORT("torirsmaped: session: %s\n", line);
    live_line(maped, line, (uint32_t)strlen(line));
}

int
ToriRSMapEd_OpenSession(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdSessionInfo* info,
    char* why,
    size_t why_size)
{
    char lock[TORIRSMAPED_SESSION_PATH + 32];
    char label[TORIRSMAPED_SESSION_PATH + 64];

    assert(maped);
    assert(info);
    assert(info->dir[0]);
    assert(why);

    ToriRSMapEdSession_LockPath(info, lock, sizeof(lock));
    snprintf(label, sizeof(label), "revconfig %s on %s", info->world, info->content_root);
    maped_open(maped, info->content_root, info->repo_root, lock, label);
    if( !maped->writable )
    {
        snprintf(why, why_size, "%s: one revconfig is open in one editor at a time -- close that editor, or open "
                                "another revconfig",
            maped->read_only_reason);
        ToriRSMapEd_Close(maped);
        return 0;
    }
    ToriRSMapEd_SessionAttach(maped, info);
    /* The catalog's saved index lives in the session folder: a start serves
     * from it at once and validates it in the background
     * (torirs_maped_catalog.h, "The saved index"). */
    {
        char dir[TORIRSMAPED_SESSION_PATH + 16];
        const char* verify = getenv("TORIRSMAPED_VERIFY_CATALOG");
        const char* fresh = getenv("TORIRSMAPED_CATALOG_FRESH");
        uint32_t flags = 0;
        if( verify && verify[0] == '1' )
            flags |= TORIRSMAPED_CATALOG_PERSIST_VERIFY;
        if( fresh && fresh[0] == '1' )
            flags |= TORIRSMAPED_CATALOG_PERSIST_FRESH;
        snprintf(dir, sizeof(dir), "%s/catalog", info->dir);
        (void)ToriRSMapEdCatalog_PersistIn(maped->catalog, dir, flags);
        /* The links' compile set and trigger index beside it, the same way. */
        ToriRSMapEd_LinksPersistIn(maped, dir, (flags & TORIRSMAPED_CATALOG_PERSIST_VERIFY) != 0);
        /* Edits made in another program show within a second, and are in
         * the next Submit's changed set. */
        if( maped->writable )
            maped->changes = ToriRSMapEdChangeSet_New(maped->content_dir);
        ToriRSMapEd_WatchStart(maped);
        /* Old sessions' saved indexes (~150 MB each) do not pile up:
         * TORIRSMAPED_CATALOG_PRUNE_DAYS (default 30; 0 keeps them). */
        {
            const char* env = getenv("TORIRSMAPED_CATALOG_PRUNE_DAYS");
            int const days = env && env[0] ? atoi(env) : 30;
            char sessions[TORIRSMAPED_SESSION_PATH + 16];
            const char* slash = strrchr(info->dir, '/');
            if( days > 0 && slash && (size_t)(slash - info->dir) < sizeof(sessions) )
            {
                snprintf(sessions, sizeof(sessions), "%.*s", (int)(slash - info->dir), info->dir);
                (void)ToriRSMapEdCatalog_PruneSessions(sessions, info->dir, days);
            }
        }
    }
    return 1;
}

void
ToriRSMapEd_SessionAttach(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdSessionInfo* info)
{
    assert(maped);
    assert(maped->open);
    assert(info);
    assert(!maped->session_info);

    maped->session_info = malloc(sizeof(*maped->session_info));
    assert(maped->session_info);
    *maped->session_info = *info;
    /* A session's world is built into its development store
     * (src/devstore/devstore.h): generations, never pair folders. */
    if( maped->jobs )
    {
        maped->jobs->store = 1;
        maped->jobs->pair_loaded = 0;
    }
    maped->capabilities |= TORIRSMAPED_CAP_REVCONFIGS;
    if( info->read_only )
    {
        /* An agent that only looks: the lock is still this session's (its
         * ports and its game server are), but nothing is written. */
        maped->writable = 0;
        snprintf(maped->read_only_reason, sizeof(maped->read_only_reason),
            "this session is read-only (--read-only): saves and Submit are refused");
    }
    maped->session_boot = SESSION_BOOT_START;
    maped->session_state[0] = '\0';
    maped->session_server_pid = -1;
    maped->session_written_ms = 0;
    {
        struct ToriRSMapEdSessionState state;
        memset(&state, 0, sizeof(state));
        state.maped_pid = (int)getpid();
        state.server_state = "stopped";
        if( !ToriRSMapEdSession_WriteState(maped->session_info, &state) )
            TORIRS_ERR("torirsmaped: session: cannot write %s/session.json: %s\n", info->dir, strerror(errno));
    }
}

const struct ToriRSMapEdSessionInfo*
ToriRSMapEd_SessionInfo(const struct ToriRSMapEd* maped)
{
    assert(maped);
    return maped->session_info;
}

/** 1 while the session's boot step has not launched its game server (or
 *  given up): a waiting Submit lets it go first (torirs_maped_submit.c). */
static int
session_boot_pending(const struct ToriRSMapEd* maped)
{
    return maped->session_info && maped->open
           && (maped->session_boot == SESSION_BOOT_START || maped->session_boot == SESSION_BOOT_BUILDING);
}

/** Launch the game server on the newest pair (jobs_live_launch, the launch
 *  every boot of the world takes). */
static void
session_launch(struct ToriRSMapEd* maped)
{
    char why[512];
    char line[700];
    enum EditorHost_Status const status = jobs_live_launch(maped, why, sizeof(why));

    if( status == EDITOR_HOST_OK )
        snprintf(line, sizeof(line), "game server starting on generation %u (game port %d, debugger 127.0.0.1:%d): %.400s",
            (unsigned)maped->jobs->pair_built, maped->session_info->ports[TORIRSMAPED_SESSION_PORT_GAME],
            maped->session_info->ports[TORIRSMAPED_SESSION_PORT_DEBUG], maped->jobs->setup.server_bin);
    else
        snprintf(line, sizeof(line), "the game server was not started: %s", why);
    session_say(maped, line);
    maped->session_boot = SESSION_BOOT_DONE;
}

/** The boot step: launch on the pair there is, or build the first one. */
static void
session_boot_service(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;

    if( maped->session_boot == SESSION_BOOT_START )
    {
        if( !jobs_setup_launchable(jobs) )
        {
            session_say(maped, "no game server for this session: the editor server has no torirsserver to start "
                               "(build it, or set TORIRSMAPED_LIVE_SERVER_BIN)");
            maped->session_boot = SESSION_BOOT_DONE;
            return;
        }
        /* A Submit or attach a window asked for first wins: it boots the
         * server itself. */
        if( jobs->building || jobs->run_step != TORIRSMAPED_RUN_STEP_IDLE
            || jobs->live_state == TORIRSMAPED_LIVE_CONNECTING || jobs->live_state == TORIRSMAPED_LIVE_ATTACHED )
        {
            maped->session_boot = SESSION_BOOT_DONE;
            return;
        }
        jobs_pair_load(jobs);
        if( jobs->pair_built > 0 )
        {
            session_launch(maped);
#if TORIRSMAPED_JOBS_NATIVE
            /* The build service starts beside the game server, not at the
             * first Submit. */
            if( jobs->store && jobs->have_runner && jobs->runner.start == build_native_start )
                build_native_service_warm(jobs->runner.ctx, jobs->pair_built);
#endif
            /* A store session boots on the generation it built last, at
             * once, and then takes what changed in the content while no
             * editor server ran: one Submit that asks the store's catch-up
             * (it answers "no change" when nothing did). Never per Submit. */
            if( jobs->store && maped->changes && ToriRSMapEdChangeSet_CatchUpOwed(maped->changes)
                && !maped->session_info->read_only )
                jobs_submit_request(maped, TORIRSMAPED_SUBMIT_EVERYTHING, TORIRSMAPED_SUBMIT_FROM_OPEN, 0, 0);
            return;
        }
        /* A read-only session writes nothing, and a Submit can write into
         * the content tree (the world map's geography of an edited square
         * and that line of pack/<world>/18_worldmapgeography.pack,
         * tools/worldmap_regen.py): it runs on a pair some other session
         * built, or not at all. */
        if( maped->session_info->read_only )
        {
            session_say(maped, "read-only: this revconfig has no pair built in this session folder, so no game "
                               "server starts (open it writable once, or Submit there)");
            maped->session_boot = SESSION_BOOT_DONE;
            return;
        }
        {
            /* Two sessions' builds share the repository's tools: the build
             * itself takes the tools' lock (maped-world-tools,
             * src/maped/live-editor.mk), and the pair builds run side by side. */
            enum EditorHost_Status const status = jobs_build_start(maped, TORIRSMAPED_BUILD_PACKS, "", 0);
            char line[256];
            if( status != EDITOR_HOST_OK )
            {
                snprintf(line, sizeof(line), "the first pair did not start building (status %d): Submit builds it",
                    (int)status);
                session_say(maped, line);
                maped->session_boot = SESSION_BOOT_DONE;
                return;
            }
            maped->session_boot = SESSION_BOOT_BUILDING;
            session_say(maped, "no pair built for this revconfig yet: building it (the editor works meanwhile); "
                               "the game server starts when it is done");
            jobs_live_broadcast_status(maped);
        }
        return;
    }
    if( maped->session_boot == SESSION_BOOT_BUILDING && !jobs->building )
    {
        if( jobs->pair_built > 0 && !jobs->build_failed_what )
            session_launch(maped);
        else
        {
            session_say(maped, "the first pair did not build (its lines are in the log): fix it and Submit");
            maped->session_boot = SESSION_BOOT_DONE;
        }
    }
}

/**
 * The game server stopped on its own (it was attached, the link failed, and no
 * restart, Submit or detach asked for it): started again once, on the newest
 * pair that built, with a line in every window's Live log. A second stop within
 * a minute of that restart is reported and left: a server that dies at boot
 * would otherwise be relaunched for ever.
 */
static void
session_crash_service(
    struct ToriRSMapEd* maped,
    long long now)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    uint32_t const was = maped->session_prev_live;
    /* The drop clears `launched`: whether the server was ours is what the
     * last pass saw. */
    int const was_launched = maped->session_prev_launched;
    char line[900];

    maped->session_prev_live = jobs->live_state;
    maped->session_prev_launched = jobs->launched;
    if( maped->session_boot != SESSION_BOOT_DONE || was != TORIRSMAPED_LIVE_ATTACHED
        || jobs->live_state != TORIRSMAPED_LIVE_FAILED || !was_launched || jobs->restart_phase
        || jobs->run_step != TORIRSMAPED_RUN_STEP_IDLE || jobs->building )
        return;
    if( maped->session_restarted_ms && now - maped->session_restarted_ms < 60 * 1000 )
    {
        snprintf(line, sizeof(line),
            "the game server stopped again within a minute of its restart (%s); it is left down: its log is "
            "%s/logs/server.log, and Restart world starts it",
            jobs->message, maped->session_info->dir);
        session_say(maped, line);
        return;
    }
    snprintf(line, sizeof(line), "the game server stopped on its own (%s): starting it again, once", jobs->message);
    session_say(maped, line);
    maped->session_restarted_ms = now;
    jobs_pair_load(jobs);
    session_launch(maped);
    /* The launch's own line said what it started; what runs is attached the
     * same way a boot is. */
    maped->session_prev_live = jobs->live_state;
    maped->session_prev_launched = jobs->launched;
}

void
ToriRSMapEd_SessionService(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdSessionState state;
    int pids[3] = { 0, 0, 0 };
    const char* name;
    int play_pid;
    int play_port;
    long long const now = (long long)live_now_ms();

    assert(maped);
    if( !maped->session_info || !maped->open )
        return;
    session_boot_service(maped);
    session_crash_service(maped, now);

    /* session.json: what other tools read, rewritten when it changed (looked
     * at twice a second at most). */
    if( now - maped->session_written_ms < 500 )
        return;
    if( maped->jobs->have_link && maped->jobs->link.ctx )
        ToriRSMapEd_LiveLinkNativePids(&maped->jobs->link, pids);
    name = session_state_name(maped);
    play_pid = maped->jobs->play_pid;
    play_port = play_pid > 0 ? ToriRSMapEd_PlayAgentPort() : 0;
    if( pids[0] == maped->session_server_pid && maped->jobs->pair_built == maped->session_generation
        && strcmp(name, maped->session_state) == 0 && play_pid == maped->session_play_pid
        && play_port == maped->session_play_port )
        return;
    maped->session_play_pid = play_pid;
    maped->session_play_port = play_port;
    maped->session_written_ms = now;
    maped->session_server_pid = pids[0];
    maped->session_generation = maped->jobs->pair_built;
    snprintf(maped->session_state, sizeof(maped->session_state), "%s", name);
    memset(&state, 0, sizeof(state));
    state.maped_pid = (int)getpid();
    state.server_pid = pids[0];
    state.pair_generation = maped->jobs->pair_built;
    state.server_state = name;
    state.play_pid = play_pid;
    state.play_agent_port = play_port;
    state.play_agent_port_file = play_pid > 0 ? ToriRSMapEd_PlayAgentPortFile() : "";
    if( !ToriRSMapEdSession_WriteState(maped->session_info, &state) )
        TORIRS_ERR("torirsmaped: session: cannot write %s/session.json: %s\n", maped->session_info->dir,
            strerror(errno));
}

void
ToriRSMapEd_SessionDetach(struct ToriRSMapEd* maped)
{
    assert(maped);
    /* null-sentinel: a server that was never a session */
    if( !maped->session_info )
        return;
    ToriRSMapEdSession_Ended(maped->session_info);
    free(maped->session_info);
    maped->session_info = NULL;
}

/* ---- REQ_REVCONFIG_LIST ---------------------------------------------------- */

/** `[sources] rev` of `pack/<name>/pack_revconfig_<name>.ini` ("" unknown). */
static void
session_world_rev(
    const char* content_dir,
    const char* name,
    char* out,
    size_t out_size)
{
    char path[TORIRSMAPED_SESSION_PATH + 160];
    char line[512];
    int in_sources = 0;
    FILE* file;

    out[0] = '\0';
    snprintf(path, sizeof(path), "%s/pack/%s/pack_revconfig_%s.ini", content_dir, name, name);
    file = fopen(path, "rb");
    if( !file )
        return;
    while( fgets(line, sizeof(line), file) )
    {
        char* key = line;
        while( *key == ' ' || *key == '\t' )
            key++;
        if( *key == '[' )
        {
            in_sources = strncmp(key, "[sources]", 9) == 0;
            continue;
        }
        if( in_sources && strncmp(key, "rev", 3) == 0 && (key[3] == ' ' || key[3] == '=' || key[3] == '\t') )
        {
            char* value = strchr(key, '=');
            size_t length;
            if( !value )
                continue;
            value++;
            while( *value == ' ' || *value == '\t' )
                value++;
            length = strcspn(value, " \t\r\n;");
            snprintf(out, out_size, "%.*s", (int)length, value);
            break;
        }
    }
    fclose(file);
}

/** 1 when `name` is a labelled revision's (`osrs` and digits). */
static int
session_name_labelled(const char* name)
{
    if( strncmp(name, "osrs", 4) != 0 || !name[4] )
        return 0;
    for( const char* c = name + 4; *c; c++ )
    {
        if( *c < '0' || *c > '9' )
            return 0;
    }
    return 1;
}

static int
session_name_compare(
    const void* a,
    const void* b)
{
    return strcmp((const char*)a, (const char*)b);
}

static void
handle_revconfig_list(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t length)
{
    enum
    {
        NAMES_MAX = 256
    };
    static char names[NAMES_MAX][TORIRSMAPED_SESSION_WORLD_MAX + 8];
    char pack[TORIRSMAPED_SESSION_PATH + 16];
    struct ToriRSMapEdBuf out;
    int count = 0;
    DIR* dir;

    if( length != 0 )
    {
        session->alive = 0;
        return;
    }
    snprintf(pack, sizeof(pack), "%s/pack", maped->content_dir);
    dir = opendir(pack);
    if( dir )
    {
        struct dirent* entry;
        while( (entry = readdir(dir)) != NULL && count < NAMES_MAX )
        {
            char ini[TORIRSMAPED_SESSION_PATH + 200];
            FILE* probe;
            if( entry->d_name[0] == '.' || strlen(entry->d_name) > TORIRSMAPED_SESSION_WORLD_MAX )
                continue;
            snprintf(ini, sizeof(ini), "%s/%s/pack_revconfig_%s.ini", pack, entry->d_name, entry->d_name);
            probe = fopen(ini, "rb");
            if( !probe )
                continue;
            fclose(probe);
            snprintf(names[count++], sizeof(names[0]), "%s", entry->d_name);
        }
        closedir(dir);
    }
    qsort(names, (size_t)count, sizeof(names[0]), session_name_compare);
    memset(&out, 0, sizeof(out));
    ToriRSMapEd_PutU32(&out, (uint32_t)count);
    for( int i = 0; i < count; i++ )
    {
        char rev[64];
        session_world_rev(maped->content_dir, names[i], rev, sizeof(rev));
        ToriRSMapEd_PutString(&out, names[i]);
        ToriRSMapEd_PutU32(&out, session_name_labelled(names[i]) ? (uint32_t)EDITOR_ALLOC_WORLD_FROZEN
                                                                 : (uint32_t)EDITOR_ALLOC_WORLD_OWN);
        ToriRSMapEd_PutString(&out, rev);
    }
    send_buf(session, TORIRSMAPED_FACT_REVCONFIG_LIST, &out);
    ToriRSMapEd_BufFree(&out);
}

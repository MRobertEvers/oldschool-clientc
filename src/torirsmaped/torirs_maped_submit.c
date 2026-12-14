/*
 * The Submit queue and the controlled restart (torirs_maped_build.h "Submit",
 * torirs_maped_live.h "The controlled restart"; the design's "Submit and hot
 * reload" and "The game server and play clients", Lifecycle).
 *
 * A Submit is a JOB: an id, a scope, an origin and a state every window hears
 * (FACT_SUBMIT). The steps of the job that runs are RUN's steps as they always
 * were -- save, build, reload, play client (torirs_maped_build.c
 * jobs_run_start, torirs_maped_live.c) -- and jobs_run_finish, their one end,
 * hands the outcome back here (jobs_submit_run_ended), which says it in one
 * sentence, owes a scripts-only job where one was absorbed, restarts the
 * world when asked to, and starts the job waiting behind.
 *
 * The queue holds the running job and AT MOST ONE waiting job: a request
 * that arrives while one waits takes that one's place (superseded), so any
 * number of presses during a build give one more build, which saves
 * everything saved up to its own start.
 *
 * BUILD NOTE: compiled INTO torirs_maped.c through torirs_maped_live.c (an
 * #include at its end). Never link it on its own.
 */

enum jobs_restart_phase
{
    JOBS_RESTART_NONE = 0,
    /** CTL_RESTART sent: the server announces, saves its players, exits. */
    JOBS_RESTART_STOPPING = 1,
    /** Launched on the newest built generation; waiting for its HELLO. */
    JOBS_RESTART_BOOTING = 2,
    /** Attached: waiting for the players to be back on it. */
    JOBS_RESTART_PLAYERS = 3,
};

enum
{
    /** The old server has this long to save and go after CTL_RESTART before
     *  it is stopped as LIVE_DETACH stops it (SIGTERM, which saves too). The
     *  server drains its logout phase for up to 30 s (torirs_server_host.c). */
    JOBS_RESTART_STOP_MS = 40000,
    JOBS_RESTART_BOOT_MS = 180000,
    /** The players are waited for this long after the HELLO. */
    JOBS_RESTART_PLAYERS_MS = 120000,
};

static void jobs_submit_start_next(struct ToriRSMapEd* maped);
/* torirs_maped_session_wire.c, later in this unit: the session's own boot
 * (its first pair build, then the game server's launch) has not run yet. */
static int session_boot_pending(const struct ToriRSMapEd* maped);
static int jobs_restart_begin(
    struct ToriRSMapEd* maped,
    uint32_t job_id,
    char* why,
    size_t why_size);

/* ---- facts ---------------------------------------------------------------- */

static void
jobs_submit_payload(
    const struct ToriRSMapEdJobs* jobs,
    const struct ToriRSMapEdSubmitJob* job,
    struct ToriRSMapEdBuf* out)
{
    int64_t const now = jobs_now_ms();
    uint32_t elapsed = job->elapsed_ms;

    if( job->state != TORIRSMAPED_SUBMIT_DONE && job->state != TORIRSMAPED_SUBMIT_CANCELLED
        && job->state != TORIRSMAPED_SUBMIT_SUPERSEDED && job->queued_ms > 0 )
        elapsed = (uint32_t)(now - job->queued_ms);
    ToriRSMapEd_PutU32(out, job->id);
    ToriRSMapEd_PutU32(out, job->nonce);
    ToriRSMapEd_PutU32(out, job->scope);
    ToriRSMapEd_PutU32(out, job->origin);
    ToriRSMapEd_PutU32(out, job->flags);
    ToriRSMapEd_PutU32(out, job->state);
    ToriRSMapEd_PutU32(out, job->outcome);
    ToriRSMapEd_PutU32(out, job->superseded_by);
    ToriRSMapEd_PutU32(out, job->generation);
    ToriRSMapEd_PutU32(out, elapsed);
    ToriRSMapEd_PutU32(out, job->build_ms);
    ToriRSMapEd_PutU32(out, jobs->submit_waiting.id ? 1u : 0u);
    ToriRSMapEd_PutString(out, job->message);
    ToriRSMapEd_PutU32(out, (uint32_t)job->row_count);
    for( int i = 0; i < job->row_count; i++ )
        ToriRSMapEd_PutString(out, job->rows[i]);
}

static void
jobs_submit_broadcast(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdSubmitJob* job)
{
    struct ToriRSMapEdBuf payload;

    memset(&payload, 0, sizeof(payload));
    jobs_submit_payload(maped->jobs, job, &payload);
    jobs_broadcast(maped, TORIRSMAPED_FACT_SUBMIT, &payload);
    ToriRSMapEd_BufFree(&payload);
}

/** The queue as it is, to a window that just said HELLO (ToriRSMapEd_LiveWelcome). */
static void
jobs_submit_welcome(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdSession* session)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    const struct ToriRSMapEdSubmitJob* shown[3] = { &jobs->submit_last, &jobs->submit_running, &jobs->submit_waiting };

    for( int i = 0; i < 3; i++ )
    {
        struct ToriRSMapEdBuf payload;
        if( !shown[i]->id )
            continue;
        memset(&payload, 0, sizeof(payload));
        jobs_submit_payload(jobs, shown[i], &payload);
        send_buf(session, TORIRSMAPED_FACT_SUBMIT, &payload);
        ToriRSMapEd_BufFree(&payload);
    }
}

static void
jobs_submit_row(
    struct ToriRSMapEdSubmitJob* job,
    const char* text)
{
    if( job->row_count < (int)(sizeof(job->rows) / sizeof(job->rows[0])) )
        snprintf(job->rows[job->row_count++], sizeof(job->rows[0]), "%s", text);
}

/* ---- the debugger's repack (docs/SCRIPT_DEBUGGER.md §10) ------------------------
 *
 * A debugger launch asks the game server, which asks this editor server over
 * the control link (CTL_FACT_REPACK_REQ): the request becomes a Submit with
 * origin debugger in this queue -- so it waits behind a running Submit, joins
 * a waiting one, and is owed its scripts when a full job absorbed it -- and
 * the job that carries it answers CTL_REPACK_DONE when it ends. The request
 * follows its job: to the job that superseded it while it waited, and to the
 * scripts-only follow-up a full job owes it. */

/** `file:line:` diagnostics of the build that just failed: its first error,
 *  then the tail's other script lines (at most `max`). */
static int
jobs_debug_diagnostics(
    const struct ToriRSMapEdJobs* jobs,
    char rows[][192],
    int max)
{
    int count = 0;

    if( jobs->build_first_error[0] && count < max )
        snprintf(rows[count++], 192, "%s", jobs->build_first_error);
    for( int i = 0; i < jobs->build_tail_count && count < max; i++ )
    {
        const char* text = jobs->build_tail[(jobs->build_tail_head + i) % JOBS_BUILD_TAIL];
        int seen = 0;
        /* Errors only: a failed compile is followed by its warnings, which
         * the debugger would show as the reason (2026-12-13, the e2e). */
        if( !strstr(text, ".rs2:") || strstr(text, "warning:") )
            continue;
        if( strncmp(text, "sscompile: ", 11) == 0 )
            text += 11;
        for( int k = 0; k < count && !seen; k++ )
            seen = strncmp(rows[k], text, 191) == 0;
        if( !seen )
            snprintf(rows[count++], 192, "%s", text);
    }
    return count;
}

static void
jobs_debug_repack_answer(
    struct ToriRSMapEd* maped,
    uint32_t request,
    uint32_t outcome,
    const struct ToriRSMapEdSubmitJob* job)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    struct ToriRSMapEdBuf payload;
    char diagnostics[16][192];
    int count = 0;
    char line[640];

    if( outcome == TORIRSMAPED_SUBMIT_FAILED )
        count = jobs_debug_diagnostics(jobs, diagnostics, 16);
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, request);
    ToriRSMapEd_PutU32(&payload, outcome);
    ToriRSMapEd_PutU32(&payload, jobs->pair_running);
    ToriRSMapEd_PutString(&payload, job->message);
    if( outcome == TORIRSMAPED_SUBMIT_FAILED )
    {
        ToriRSMapEd_PutU32(&payload, (uint32_t)count);
        for( int i = 0; i < count; i++ )
            ToriRSMapEd_PutString(&payload, diagnostics[i]);
    }
    else
    {
        ToriRSMapEd_PutU32(&payload, (uint32_t)job->row_count);
        for( int i = 0; i < job->row_count; i++ )
            ToriRSMapEd_PutString(&payload, job->rows[i]);
    }
    (void)live_send(maped, TORIRSMAPED_CTL_REPACK_DONE, &payload);
    ToriRSMapEd_BufFree(&payload);
    snprintf(line, sizeof(line), "debugger: the repack it asked for (request %u) ended %s, by Submit #%u",
        (unsigned)request, outcome == 7 ? "cancelled" : ToriRSMapEd_SubmitOutcomeName(outcome), (unsigned)job->id);
    live_line(maped, line, (uint32_t)strlen(line));
}

/** Every repack carried by job `from` is carried by `to` now. */
static void
jobs_debug_repack_follow(
    struct ToriRSMapEdJobs* jobs,
    uint32_t from,
    uint32_t to)
{
    for( int i = 0; i < jobs->dbg_repack_count; i++ )
        if( jobs->dbg_repacks[i].job == from )
            jobs->dbg_repacks[i].job = to;
}

/** Job `job` ended with `outcome` (state CANCELLED: outcome 7 on the wire):
 *  the repacks it carries are answered, unless `follow_up` (a scripts-only
 *  job it owes) carries them on. */
static void
jobs_debug_repack_job_ended(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdSubmitJob* job,
    uint32_t outcome,
    uint32_t follow_up)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    int kept = 0;

    for( int i = 0; i < jobs->dbg_repack_count; i++ )
    {
        if( jobs->dbg_repacks[i].job != job->id )
        {
            jobs->dbg_repacks[kept++] = jobs->dbg_repacks[i];
            continue;
        }
        if( follow_up )
        {
            jobs->dbg_repacks[i].job = follow_up;
            jobs->dbg_repacks[kept++] = jobs->dbg_repacks[i];
            continue;
        }
        jobs_debug_repack_answer(maped, jobs->dbg_repacks[i].request, outcome, job);
    }
    jobs->dbg_repack_count = kept;
}

/** CTL_FACT_REPACK_REQ: queue the Submit, origin debugger. */
static void
jobs_debug_repack_request(
    struct ToriRSMapEd* maped,
    uint32_t request,
    uint32_t scope,
    const char* why)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    char line[256];

    snprintf(line, sizeof(line), "debugger: a %s asks for a %s Submit (request %u): Scripts repack requested by the "
                                 "debugger",
        why && why[0] ? why : "launch", scope == TORIRSMAPED_SUBMIT_SCRIPTS ? "scripts-only" : "full",
        (unsigned)request);
    live_line(maped, line, (uint32_t)strlen(line));
    if( jobs->dbg_repack_count == (int)(sizeof(jobs->dbg_repacks) / sizeof(jobs->dbg_repacks[0])) )
    {
        /* Never left unanswered: the oldest is told it was dropped. */
        struct ToriRSMapEdSubmitJob none;
        memset(&none, 0, sizeof(none));
        snprintf(none.message, sizeof(none.message), "too many repacks are waiting; this one was dropped");
        jobs_debug_repack_answer(maped, jobs->dbg_repacks[0].request, 7, &none);
        memmove(&jobs->dbg_repacks[0], &jobs->dbg_repacks[1],
            (size_t)(jobs->dbg_repack_count - 1) * sizeof(jobs->dbg_repacks[0]));
        jobs->dbg_repack_count--;
    }
    /* Registered first, under the id the request is about to get: a job that
     * cannot run (handed back) ends inside jobs_submit_request. */
    jobs->dbg_repacks[jobs->dbg_repack_count].request = request;
    jobs->dbg_repacks[jobs->dbg_repack_count].job = jobs->submit_next_id + 1;
    jobs->dbg_repack_count++;
    jobs_submit_request(maped, scope == 0 ? TORIRSMAPED_SUBMIT_EVERYTHING : TORIRSMAPED_SUBMIT_SCRIPTS,
        TORIRSMAPED_SUBMIT_FROM_DEBUGGER, 0, request);
}

/* ---- the queue -------------------------------------------------------------- */

/** The running job ended (`outcome`, its sentence in job->message): it is
 *  said, kept as the last one, owed a scripts-only follow-up when it absorbed
 *  one and its scripts did not run, and the next job starts. */
static void
jobs_submit_finish(
    struct ToriRSMapEd* maped,
    uint32_t state,
    uint32_t outcome)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    struct ToriRSMapEdSubmitJob* job = &jobs->submit_running;
    int owed;

    assert(job->id != 0);
    job->state = state;
    job->outcome = outcome;
    job->elapsed_ms = (uint32_t)(jobs_now_ms() - job->queued_ms);
    TORIRS_LOG("torirsmaped: %s\n", job->message);
    live_line(maped, job->message, (uint32_t)strlen(job->message));
    jobs_submit_broadcast(maped, job);
    /* The design's "an absorbed request is still owed its scripts": a full
     * job that absorbed a debugger's scripts-only request and then applied
     * nothing (restart needed) or failed short of the scripts. */
    owed = job->owes_scripts
           && (outcome == TORIRSMAPED_SUBMIT_RESTART_NEEDED
               || (outcome == TORIRSMAPED_SUBMIT_FAILED && !strstr(job->message, ".rs2")));
    jobs->submit_last = *job;
    memset(&jobs->submit_running, 0, sizeof(jobs->submit_running));
    jobs->submit_cancelling = 0;
    /* A debugger's repack it carries is answered now, or follows the
     * scripts-only job owed to it (the next id given out). */
    jobs_debug_repack_job_ended(maped, &jobs->submit_last, state == TORIRSMAPED_SUBMIT_CANCELLED ? 7u : outcome,
        owed ? jobs->submit_next_id + 1 : 0);
    if( owed )
    {
        char line[160];
        snprintf(line, sizeof(line), "Submit #%u absorbed a scripts-only request that its outcome did not run: "
                                     "a scripts-only Submit follows",
            (unsigned)jobs->submit_last.id);
        live_line(maped, line, (uint32_t)strlen(line));
        jobs_submit_request(maped, TORIRSMAPED_SUBMIT_SCRIPTS, jobs->submit_last.owes_origin, 0, 0);
        return; /* the request starts it, or queues it behind the waiting one */
    }
    jobs_submit_start_next(maped);
}

/**
 * 1 when a scripts-only job may run now. Else the job's outcome is set (and
 * its rows list why): a choice for a window or the debugger (HANDED_BACK), a
 * failure for the command line or an agent -- the design's "a request with
 * nobody to ask fails with the list of unsubmitted inputs".
 */
static int
jobs_submit_scripts_may_run(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdSubmitJob* job,
    uint32_t* out_outcome)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    char line[256];
    int blocked = 0;
    int const ask = job->origin == TORIRSMAPED_SUBMIT_FROM_WINDOW || job->origin == TORIRSMAPED_SUBMIT_FROM_DEBUGGER;

    *out_outcome = ask ? TORIRSMAPED_SUBMIT_HANDED_BACK : TORIRSMAPED_SUBMIT_FAILED;
    jobs_pair_load(jobs);
    if( !jobs->have_setup || !jobs_pair_world() )
    {
        snprintf(job->message, sizeof(job->message),
            "Submit #%u (scripts only) did not run: a scripts-only Submit builds on a world's running pair, and "
            "this session is not a world; Submit everything",
            (unsigned)job->id);
        return 0;
    }
    if( jobs->live_state != TORIRSMAPED_LIVE_ATTACHED || jobs->pair_running == 0 )
    {
        snprintf(job->message, sizeof(job->message),
            "Submit #%u (scripts only) did not run: no game server runs a generation of this world to build on; "
            "Submit everything (it launches the session)",
            (unsigned)job->id);
        return 0;
    }
    if( jobs->pair_built != jobs->pair_running || jobs->restart_owed )
    {
        snprintf(line, sizeof(line), "generation %u is built but the server runs generation %u (%s)",
            (unsigned)jobs->pair_built, (unsigned)jobs->pair_running,
            jobs->restart_owed ? "a restart is owed" : "its reload did not apply");
        jobs_submit_row(job, line);
        blocked++;
    }
    for( int i = 0; i < jobs->pending_square_count; i++ )
    {
        snprintf(line, sizeof(line), "square m%d_%d saved since the last Submit", (int)jobs->pending_squares[2 * i],
            (int)jobs->pending_squares[2 * i + 1]);
        jobs_submit_row(job, line);
        blocked++;
    }
    for( int i = 0; i < jobs->pending_spawn_count; i++ )
    {
        snprintf(line, sizeof(line), "spawns %.200s saved since the last Submit", jobs->pending_spawns[i]);
        jobs_submit_row(job, line);
        blocked++;
    }
    for( int i = 0; i < jobs->pending_other_count; i++ )
    {
        snprintf(line, sizeof(line), "%.200s saved since the last Submit", jobs->pending_others[i]);
        jobs_submit_row(job, line);
        blocked++;
    }
    if( !blocked )
        return 1;
    snprintf(job->message, sizeof(job->message),
        "Submit #%u (scripts only) did not run: %d other change(s) are saved but not submitted, and a "
        "scripts-only build would leave them out (%s); %s",
        (unsigned)job->id, blocked, job->rows[0],
        ask ? "Submit everything to take them with the scripts" : "Submit everything, then try again");
    return 0;
}

/**
 * What a waiting job waits for, in words; "" when it may start now. A job is
 * never queued silently: on Windows a session's first pair build takes many
 * minutes, and a Submit that said only "is queued" through all of it read as
 * stuck (2026-12-13).
 */
static void
jobs_submit_blocker(
    struct ToriRSMapEd* maped,
    char* out,
    size_t out_size)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;

    out[0] = '\0';
    if( jobs->submit_running.id )
        snprintf(out, out_size, "waiting for Submit #%u, which runs now", (unsigned)jobs->submit_running.id);
    /* The session boots its game server on its first pair before any Submit
     * runs: the Submit then reloads it live (or relaunches it on its own
     * pair), and the two never launch the server at once. */
    else if( session_boot_pending(maped) )
        snprintf(out, out_size, "%s", jobs->building
                                       ? "waiting for the first build of this revconfig's pair (the session builds "
                                         "it, then starts the game server on it)"
                                       : "waiting for the session to start its game server");
    else if( jobs->building )
        snprintf(out, out_size, "waiting for the %s build in flight", ToriRSMapEd_BuildWhatName(jobs->build_what));
    else if( jobs->restart_phase )
        snprintf(out, out_size, "waiting for the world's restart to finish");
    else if( jobs->run_step != TORIRSMAPED_RUN_STEP_IDLE )
        snprintf(out, out_size, "waiting for the %s step in flight", ToriRSMapEd_RunStepName(jobs->run_step));
}

/** The waiting job's message says what it waits for now: said again (to
 *  every window and the Live log) whenever that changes. */
static void
jobs_submit_say_waiting(
    struct ToriRSMapEd* maped,
    const char* blocker)
{
    struct ToriRSMapEdSubmitJob* job = &maped->jobs->submit_waiting;

    if( strcmp(job->waiting_for, blocker) == 0 )
        return;
    snprintf(job->waiting_for, sizeof(job->waiting_for), "%s", blocker);
    snprintf(job->message, sizeof(job->message), "Submit #%u (%s, from %s) is queued%s%s", (unsigned)job->id,
        ToriRSMapEd_SubmitScopeName(job->scope), ToriRSMapEd_SubmitOriginName(job->origin), blocker[0] ? ": " : "",
        blocker);
    if( blocker[0] )
        live_line(maped, job->message, (uint32_t)strlen(job->message));
    jobs_submit_broadcast(maped, job);
}

/** Start the waiting job, if nothing holds it; else say what does. */
static void
jobs_submit_start_next(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    struct ToriRSMapEdSubmitJob* job;
    uint32_t outcome;
    char blocker[200];

    if( !jobs->submit_waiting.id )
        return;
    /* A Submit in flight, the session's own boot, a manual BUILD or a
     * restart still owns the steps: the service pass starts the job when
     * that ends (jobs_submit_service), and meanwhile it says which. */
    jobs_submit_blocker(maped, blocker, sizeof(blocker));
    if( blocker[0] )
    {
        jobs_submit_say_waiting(maped, blocker);
        return;
    }
    jobs->submit_running = jobs->submit_waiting;
    memset(&jobs->submit_waiting, 0, sizeof(jobs->submit_waiting));
    job = &jobs->submit_running;
    job->started_ms = jobs_now_ms();
    if( job->scope == TORIRSMAPED_SUBMIT_SCRIPTS && !jobs_submit_scripts_may_run(maped, job, &outcome) )
    {
        jobs_submit_finish(maped, TORIRSMAPED_SUBMIT_DONE, outcome);
        return;
    }
    job->state = TORIRSMAPED_SUBMIT_BUILDING;
    snprintf(job->message, sizeof(job->message), "Submit #%u (%s, from %s) is building", (unsigned)job->id,
        ToriRSMapEd_SubmitScopeName(job->scope), ToriRSMapEd_SubmitOriginName(job->origin));
    jobs_submit_broadcast(maped, job);
    /* The store's verifier yields to a Submit (torirs_maped_live.c). */
    jobs_verify_stop(maped);
    jobs_run_start(maped, job->scope == TORIRSMAPED_SUBMIT_SCRIPTS);
}

static void
jobs_submit_request(
    struct ToriRSMapEd* maped,
    uint32_t scope,
    uint32_t origin,
    uint32_t flags,
    uint32_t nonce)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    struct ToriRSMapEdSubmitJob job;

    memset(&job, 0, sizeof(job));
    job.id = ++jobs->submit_next_id;
    job.nonce = nonce;
    job.scope = scope;
    job.origin = origin;
    job.flags = flags;
    job.state = TORIRSMAPED_SUBMIT_QUEUED;
    job.queued_ms = jobs_now_ms();
    if( scope == TORIRSMAPED_SUBMIT_SCRIPTS )
        job.owes_origin = origin;
    /* Waiting requests collapse into one: this one takes the waiting one's
     * place with the wider scope of the two (everything absorbs scripts,
     * which it then owes) and every flag either asked for. */
    if( jobs->submit_waiting.id )
    {
        struct ToriRSMapEdSubmitJob* waiting = &jobs->submit_waiting;
        int const absorbs_scripts =
            (waiting->scope == TORIRSMAPED_SUBMIT_SCRIPTS || waiting->owes_scripts) && scope != waiting->scope;
        if( waiting->scope == TORIRSMAPED_SUBMIT_EVERYTHING || scope == TORIRSMAPED_SUBMIT_EVERYTHING )
            job.scope = TORIRSMAPED_SUBMIT_EVERYTHING;
        job.flags |= waiting->flags;
        if( job.scope == TORIRSMAPED_SUBMIT_EVERYTHING
            && (absorbs_scripts || waiting->owes_scripts || scope == TORIRSMAPED_SUBMIT_SCRIPTS) )
        {
            job.owes_scripts = 1;
            job.owes_origin = waiting->scope == TORIRSMAPED_SUBMIT_SCRIPTS ? waiting->origin
                              : waiting->owes_scripts                     ? waiting->owes_origin
                                                                          : origin;
        }
        job.queued_ms = waiting->queued_ms;
        waiting->state = TORIRSMAPED_SUBMIT_SUPERSEDED;
        waiting->superseded_by = job.id;
        jobs_debug_repack_follow(jobs, waiting->id, job.id);
        waiting->elapsed_ms = (uint32_t)(jobs_now_ms() - waiting->queued_ms);
        snprintf(waiting->message, sizeof(waiting->message),
            "Submit #%u joined Submit #%u, which builds everything saved when it starts", (unsigned)waiting->id,
            (unsigned)job.id);
        jobs_submit_broadcast(maped, waiting);
    }
    /* Said with what it waits for, if anything holds it (the same words the
     * service pass updates while it waits). */
    jobs_submit_blocker(maped, job.waiting_for, sizeof(job.waiting_for));
    snprintf(job.message, sizeof(job.message), "Submit #%u (%s, from %s) is queued%s%s", (unsigned)job.id,
        ToriRSMapEd_SubmitScopeName(job.scope), ToriRSMapEd_SubmitOriginName(origin),
        job.waiting_for[0] ? ": " : "", job.waiting_for);
    if( job.waiting_for[0] )
        live_line(maped, job.message, (uint32_t)strlen(job.message));
    jobs->submit_waiting = job;
    jobs_submit_broadcast(maped, &jobs->submit_waiting);
    jobs_submit_start_next(maped);
}

/** "2 scripts, 1 config group, 1 square, 0 spawn changes". */
static void
jobs_submit_counts_text(
    const uint32_t* counts,
    char* out,
    size_t out_size)
{
    snprintf(out, out_size, "%u script(s) swapped, %u config group(s), %u square(s), %u spawn change(s)",
        counts ? counts[0] : 0, counts ? counts[1] : 0, counts ? counts[2] : 0, counts ? counts[3] : 0);
}

static void
jobs_submit_run_ended(
    struct ToriRSMapEd* maped,
    enum EditorHost_Status status,
    uint32_t step,
    const char* message,
    const uint32_t* counts,
    const struct ToriRSMapEdBuf* restart_rows,
    uint32_t restart_count)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    struct ToriRSMapEdSubmitJob* job = &jobs->submit_running;
    uint32_t const seconds_tenths = job->id ? (uint32_t)((jobs_now_ms() - job->started_ms) / 100) : 0;
    char took[48];
    char what[160];

    /* Steps no Submit started (none do today; a peer's old RUN is a job). */
    if( !job->id )
        return;
    job->generation = jobs->pair_built;
    if( jobs->step_run_ms[1] )
        job->build_ms = jobs->step_run_ms[1];
    snprintf(took, sizeof(took), "%u.%u s", seconds_tenths / 10, seconds_tenths % 10);
    job->row_count = 0;
    if( restart_rows && restart_count > 0 )
    {
        struct ToriRSMapEdReader reader;
        ToriRSMapEd_ReaderInit(&reader, ToriRSMapEd_BufPeek(restart_rows),
            (uint32_t)ToriRSMapEd_BufAvailable(restart_rows));
        for( uint32_t i = 0; i < restart_count && !reader.bad; i++ )
        {
            char row[192];
            ToriRSMapEd_GetString(&reader, row, sizeof(row));
            if( !reader.bad )
                jobs_submit_row(job, row);
        }
    }
    if( jobs->submit_cancelling )
    {
        snprintf(job->message, sizeof(job->message),
            "Submit #%u was cancelled during its build%s; the world runs what it ran", (unsigned)job->id,
            jobs_pair_world() ? " (its generation folder is removed)" : "");
        jobs_submit_finish(maped, TORIRSMAPED_SUBMIT_CANCELLED, TORIRSMAPED_SUBMIT_OUTCOME_NONE);
        return;
    }
    if( status == EDITOR_HOST_OK && step == TORIRSMAPED_RUN_STEP_DONE && jobs->build_no_change )
    {
        jobs->build_no_change = 0;
        snprintf(job->message, sizeof(job->message),
            "Submit #%u (%s) changed nothing in %s: nothing any step reads moved since generation %u; "
            "nothing was built or reloaded",
            (unsigned)job->id, ToriRSMapEd_SubmitScopeName(job->scope), took, (unsigned)jobs->pair_built);
        jobs_submit_finish(maped, TORIRSMAPED_SUBMIT_DONE, TORIRSMAPED_SUBMIT_NO_CHANGE);
        return;
    }
    if( status == EDITOR_HOST_OK && step == TORIRSMAPED_RUN_STEP_DONE )
    {
        jobs_submit_counts_text(counts, what, sizeof(what));
        if( job->scope == TORIRSMAPED_SUBMIT_SCRIPTS && counts && counts[0] == 0 )
        {
            snprintf(job->message, sizeof(job->message),
                "Submit #%u (scripts only) changed nothing in %s: no script differs from what the server ran; it "
                "runs generation %u",
                (unsigned)job->id, took, (unsigned)jobs->pair_running);
            jobs_submit_finish(maped, TORIRSMAPED_SUBMIT_DONE, TORIRSMAPED_SUBMIT_NO_CHANGE);
            return;
        }
        /* A session the job launched answers its HELLO later: it boots the
         * newest built generation, which is this job's. */
        if( jobs_pair_world() )
            snprintf(job->message, sizeof(job->message), "Submit #%u (%s) applied live in %s: %s; the server runs "
                                                         "generation %u",
                (unsigned)job->id, ToriRSMapEd_SubmitScopeName(job->scope), took, what,
                (unsigned)(jobs->pair_running ? jobs->pair_running : jobs->pair_built));
        else
            snprintf(job->message, sizeof(job->message), "Submit #%u (%s) applied live in %s: %s%s",
                (unsigned)job->id, ToriRSMapEd_SubmitScopeName(job->scope), took, what,
                restart_count ? "; the rest runs once the server restarts" : "");
        jobs_submit_finish(maped, TORIRSMAPED_SUBMIT_DONE, TORIRSMAPED_SUBMIT_LIVE);
        return;
    }
    if( step == TORIRSMAPED_RUN_STEP_RESTART )
    {
        char why[256];
        snprintf(job->message, sizeof(job->message),
            "Submit #%u built generation %u in %s and applied NOTHING: the game server takes this only at boot "
            "(%s); %s",
            (unsigned)job->id, (unsigned)jobs->pair_built, took, job->row_count ? job->rows[0] : "what changed",
            (job->flags & TORIRSMAPED_SUBMIT_FLAG_AUTO_RESTART) ? "restarting the world on it now"
                                                                 : "Restart world boots the server on it, and "
                                                                   "the players relog");
        if( (job->flags & TORIRSMAPED_SUBMIT_FLAG_AUTO_RESTART) && jobs_restart_begin(maped, job->id, why, sizeof(why)) )
        {
            job->state = TORIRSMAPED_SUBMIT_APPLYING;
            live_line(maped, job->message, (uint32_t)strlen(job->message));
            jobs_submit_broadcast(maped, job);
            return; /* jobs_restart_end finishes it */
        }
        if( job->flags & TORIRSMAPED_SUBMIT_FLAG_AUTO_RESTART )
        {
            size_t const at = strlen(job->message);
            snprintf(job->message + at, sizeof(job->message) - at, " (the restart did not start: %s)", why);
        }
        jobs_submit_finish(maped, TORIRSMAPED_SUBMIT_DONE, TORIRSMAPED_SUBMIT_RESTART_NEEDED);
        return;
    }
    /* Every other end is a failure, at `step`: the message carries the
     * tool's first diagnostic (jobs_build_failure_line). */
    snprintf(job->message, sizeof(job->message), "Submit #%u (%s) failed at the %s step after %s: %s",
        (unsigned)job->id, ToriRSMapEd_SubmitScopeName(job->scope), ToriRSMapEd_RunStepName(step), took,
        message && message[0] ? message : "no reason given");
    jobs_submit_finish(maped, TORIRSMAPED_SUBMIT_DONE, TORIRSMAPED_SUBMIT_FAILED);
}

/** Cancel `id` (0: the newest). 1 when it was; else `why`. */
static int
jobs_submit_cancel(
    struct ToriRSMapEd* maped,
    uint32_t id,
    char* why,
    size_t why_size)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;

    if( id == 0 )
        id = jobs->submit_waiting.id ? jobs->submit_waiting.id : jobs->submit_running.id;
    if( id != 0 && id == jobs->submit_waiting.id )
    {
        /* Out of the queue first: its fact says nothing waits any more. */
        struct ToriRSMapEdSubmitJob job = jobs->submit_waiting;
        memset(&jobs->submit_waiting, 0, sizeof(jobs->submit_waiting));
        job.state = TORIRSMAPED_SUBMIT_CANCELLED;
        job.elapsed_ms = (uint32_t)(jobs_now_ms() - job.queued_ms);
        snprintf(job.message, sizeof(job.message), "Submit #%u was cancelled before it started", (unsigned)id);
        jobs_submit_broadcast(maped, &job);
        live_line(maped, job.message, (uint32_t)strlen(job.message));
        jobs_debug_repack_job_ended(maped, &job, 7u, 0);
        return 1;
    }
    if( id == 0 || id != jobs->submit_running.id )
    {
        snprintf(why, why_size, "no Submit #%u is queued or running", (unsigned)id);
        return 0;
    }
    /* The running one, until its pair is built (the design: "after that it
     * completes"). */
    if( !jobs->building || !jobs->build_for_run )
    {
        snprintf(why, why_size, "Submit #%u is past its build (%s); it completes", (unsigned)id,
            ToriRSMapEd_SubmitStateName(jobs->submit_running.state));
        return 0;
    }
    {
        uint32_t const what = jobs->build_what;
        jobs->runner.cancel(jobs->runner.ctx);
        jobs->building = 0;
        /* A world's generation goes as a failed one's does (jobs_pair_end). */
        jobs_pair_end(jobs, 0);
        jobs_run_scratch_remove(maped);
        jobs->unbuilt_build_mark = 0;
        jobs_build_send_done(maped, what, EDITOR_HOST_REFUSED, 0);
        jobs->submit_cancelling = 1;
        jobs_run_finish(maped, EDITOR_HOST_REFUSED, TORIRSMAPED_RUN_STEP_BUILD, "cancelled during the build", NULL,
            NULL, 0);
    }
    return 1;
}

/* ---- the controlled restart ------------------------------------------------- */

static void
jobs_restart_note(
    struct ToriRSMapEd* maped,
    const char* line)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    snprintf(jobs->message, sizeof(jobs->message), "%s", line);
    live_line(maped, line, (uint32_t)strlen(line));
    jobs_live_broadcast_status(maped);
}

/**
 * Begin the controlled restart: the players on the server are remembered,
 * the server is told (CTL_RESTART: it says so to every player, saves them by
 * logging them out, and exits), then jobs_restart_service relaunches the session
 * on the newest built generation and brings the session's play client back.
 * `job_id`: the Submit it finishes (0 for Restart world). 0 with `why` when
 * it cannot.
 */
static int
jobs_restart_begin(
    struct ToriRSMapEd* maped,
    uint32_t job_id,
    char* why,
    size_t why_size)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    struct ToriRSMapEdBuf payload;
    char line[256];

    why[0] = '\0';
    if( jobs->restart_phase )
    {
        snprintf(why, why_size, "a restart is already in flight");
        return 0;
    }
    if( !jobs_setup_launchable(jobs) || !jobs->launched || jobs->live_state != TORIRSMAPED_LIVE_ATTACHED )
    {
        snprintf(why, why_size, "only a session this editor server launched, and is attached to, can be restarted "
                                "from here");
        return 0;
    }
    if( jobs->building || jobs->run_step != TORIRSMAPED_RUN_STEP_IDLE )
    {
        snprintf(why, why_size, "a build or a Submit's steps are in flight");
        return 0;
    }
    jobs->restart_job = job_id;
    jobs->restart_started_ms = jobs->restart_phase_ms = jobs_now_ms();
    jobs->restart_player_count = jobs->player_row_count;
    memcpy(jobs->restart_players, jobs->player_rows, sizeof(jobs->player_rows));
    jobs->restart_play = jobs->have_play && !jobs->play_browser
                         && (jobs->play_pid > 0 || jobs->play_state == TORIRSMAPED_PLAY_ONLINE
                             || jobs->play_state == TORIRSMAPED_PLAY_STARTING);
    jobs->restart_phase = JOBS_RESTART_STOPPING;
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutString(&payload, "The world restarts to take an update from the editor. You are saved and "
                                    "logged back in.");
    /* A server older than CTL_RESTART closes the link on it: that is a
     * stop too, and the service pass goes on the same way. */
    (void)live_send(maped, TORIRSMAPED_CTL_RESTART, &payload);
    ToriRSMapEd_BufFree(&payload);
    snprintf(line, sizeof(line), "restart: the game server announces it to %d player(s), saves them and stops",
        jobs->restart_player_count);
    jobs_restart_note(maped, line);
    return 1;
}

/** The restart ended: said once, and the Submit it was for finished. */
static void
jobs_restart_end(
    struct ToriRSMapEd* maped,
    int ok,
    const char* sentence)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    uint32_t const job_id = jobs->restart_job;

    jobs->restart_phase = JOBS_RESTART_NONE;
    jobs->restart_job = 0;
    snprintf(jobs->restart_message, sizeof(jobs->restart_message), "%s", sentence);
    jobs_restart_note(maped, sentence);
    if( job_id && jobs->submit_running.id == job_id )
    {
        struct ToriRSMapEdSubmitJob* job = &jobs->submit_running;
        snprintf(job->message, sizeof(job->message), "Submit #%u applied by a restart: %s", (unsigned)job_id,
            sentence);
        jobs_submit_finish(maped, TORIRSMAPED_SUBMIT_DONE,
            ok ? TORIRSMAPED_SUBMIT_RESTARTED : TORIRSMAPED_SUBMIT_RESTART_NEEDED);
    }
    else
        jobs_submit_start_next(maped);
}

/** The players back on the restarted server: how many of those it had, and
 *  how many at the very tile they left. */
static void
jobs_restart_players_back(
    const struct ToriRSMapEdJobs* jobs,
    int* out_back,
    int* out_same_tile)
{
    *out_back = 0;
    *out_same_tile = 0;
    for( int i = 0; i < jobs->restart_player_count; i++ )
    {
        const struct ToriRSMapEdJobsPlayer* was = &jobs->restart_players[i];
        for( int j = 0; j < jobs->player_row_count; j++ )
        {
            const struct ToriRSMapEdJobsPlayer* now = &jobs->player_rows[j];
            if( strcmp(was->account, now->account) != 0 )
                continue;
            (*out_back)++;
            if( was->x == now->x && was->z == now->z && was->level == now->level )
                (*out_same_tile)++;
            break;
        }
    }
}

static void
jobs_restart_service(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    int64_t const now = jobs_now_ms();
    char line[512];

    if( !jobs->restart_phase )
        return;
    if( jobs->restart_phase == JOBS_RESTART_STOPPING )
    {
        char why[256];
        int const gone = jobs->live_state != TORIRSMAPED_LIVE_ATTACHED;
        if( !gone && now - jobs->restart_phase_ms < JOBS_RESTART_STOP_MS )
            return;
        /* Gone by itself (it saved everyone and exited), or not in time:
         * either way the close stops what is left of it, as LIVE_DETACH does
         * (SIGTERM saves too). The play client goes with it and comes back
         * on the new server. */
        if( jobs->live_state == TORIRSMAPED_LIVE_ATTACHED || jobs->live_state == TORIRSMAPED_LIVE_CONNECTING )
            jobs_live_drop(maped, TORIRSMAPED_LIVE_DETACHED, gone ? "the game server stopped for the restart"
                                                                  : "the game server was stopped for the restart");
        if( jobs->restart_play )
            jobs_play_stop(maped, "stopped for the restart; it logs back in on the new server");
        jobs->restart_phase = JOBS_RESTART_BOOTING;
        jobs->restart_phase_ms = now;
        if( jobs_live_launch(maped, why, sizeof(why)) != EDITOR_HOST_OK )
        {
            snprintf(line, sizeof(line), "restart: the game server stopped but did not launch again: %s", why);
            jobs_restart_end(maped, 0, line);
        }
        return;
    }
    if( jobs->restart_phase == JOBS_RESTART_BOOTING )
    {
        if( jobs->live_state == TORIRSMAPED_LIVE_FAILED
            || (jobs->live_state != TORIRSMAPED_LIVE_ATTACHED && now - jobs->restart_phase_ms > JOBS_RESTART_BOOT_MS) )
        {
            snprintf(line, sizeof(line), "restart: the game server did not come back: %.300s", jobs->message);
            jobs_restart_end(maped, 0, line);
            return;
        }
        if( jobs->live_state != TORIRSMAPED_LIVE_ATTACHED )
            return;
        jobs->restart_phase = JOBS_RESTART_PLAYERS;
        jobs->restart_phase_ms = now;
        if( jobs->restart_play )
        {
            char why[256];
            if( jobs_play_start(maped, why, sizeof(why)) != EDITOR_HOST_OK )
                TORIRS_LOG("torirsmaped: restart: the play client did not start again: %s\n", why);
            jobs_live_broadcast_play(maped);
        }
        snprintf(line, sizeof(line), "restart: the game server runs generation %u (%.1f s); waiting for %d player(s)",
            (unsigned)jobs->pair_running, (double)(now - jobs->restart_started_ms) / 1000.0,
            jobs->restart_player_count);
        jobs_restart_note(maped, line);
        return;
    }
    /* JOBS_RESTART_PLAYERS */
    {
        int back;
        int same;
        double const seconds = (double)(now - jobs->restart_started_ms) / 1000.0;
        jobs_restart_players_back(jobs, &back, &same);
        if( back < jobs->restart_player_count && now - jobs->restart_phase_ms < JOBS_RESTART_PLAYERS_MS )
            return;
        if( jobs->restart_player_count == 0 )
            snprintf(line, sizeof(line), "restart: done in %.1f s; generation %u runs (nobody was logged in)", seconds,
                (unsigned)jobs->pair_running);
        else
        {
            int const at = snprintf(line, sizeof(line),
                "restart: done in %.1f s; generation %u runs; %d of %d player(s) back, %d at the tile they left",
                seconds, (unsigned)jobs->pair_running, back, jobs->restart_player_count, same);
            if( jobs->restart_player_count > 0 && at > 0 && (size_t)at < sizeof(line) )
                snprintf(line + at, sizeof(line) - (size_t)at, " (%s at %d,%d,%d)", jobs->restart_players[0].account,
                    (int)jobs->restart_players[0].x, (int)jobs->restart_players[0].z,
                    (int)jobs->restart_players[0].level);
        }
        jobs_restart_end(maped, 1, line);
    }
}

/* ---- requests ----------------------------------------------------------------- */

static void
handle_submit(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t type,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;
    struct ToriRSMapEdReader reader;

    ToriRSMapEd_ReaderInit(&reader, body, length);
    if( type == TORIRSMAPED_REQ_SUBMIT )
    {
        uint32_t const scope = ToriRSMapEd_GetU32(&reader);
        uint32_t const origin = ToriRSMapEd_GetU32(&reader);
        uint32_t const flags = ToriRSMapEd_GetU32(&reader);
        uint32_t const nonce = ToriRSMapEd_GetU32(&reader);
        if( !ToriRSMapEd_ReaderDone(&reader) || scope > TORIRSMAPED_SUBMIT_SCRIPTS
            || origin > TORIRSMAPED_SUBMIT_ORIGIN_LAST || (flags & ~TORIRSMAPED_SUBMIT_FLAGS_KNOWN) != 0 )
        {
            session->alive = 0;
            return;
        }
        jobs_submit_request(maped, scope, origin, flags, nonce);
        return;
    }
    if( type == TORIRSMAPED_REQ_SUBMIT_CANCEL )
    {
        uint32_t const id = ToriRSMapEd_GetU32(&reader);
        char why[192];
        if( !ToriRSMapEd_ReaderDone(&reader) )
        {
            session->alive = 0;
            return;
        }
        if( !jobs_submit_cancel(maped, id, why, sizeof(why)) )
        {
            /* The asker hears why; the queue did not change. */
            struct ToriRSMapEdBuf payload;
            char line[256];
            snprintf(line, sizeof(line), "cancel refused: %s", why);
            memset(&payload, 0, sizeof(payload));
            ToriRSMapEd_PutString(&payload, line);
            send_buf(session, TORIRSMAPED_FACT_LIVE_LINE, &payload);
            ToriRSMapEd_BufFree(&payload);
        }
        return;
    }
    if( type == TORIRSMAPED_REQ_LIVE_DEBUG )
    {
        /* A Debug- action or Apply now from a window, on to the game server
         * (CTL_DEBUG_REQ / CTL_APPLY_PENDING); its sentence and the new debug
         * state come back from there. */
        uint32_t const what = ToriRSMapEd_GetU32(&reader);
        uint32_t const action = ToriRSMapEd_GetU32(&reader);
        uint32_t const a = ToriRSMapEd_GetU32(&reader);
        uint32_t const b = ToriRSMapEd_GetU32(&reader);
        uint32_t const c = ToriRSMapEd_GetU32(&reader);
        char scope[160] = "";
        struct ToriRSMapEdBuf payload;
        /* A Debug break on a scope names it after the ints (Debug this). */
        if( what == 0 && action == TORIRSMAPED_CTL_DEBUG_BREAK_SCOPE )
            ToriRSMapEd_GetString(&reader, scope, sizeof(scope));
        if( !ToriRSMapEd_ReaderDone(&reader) || what > 1 )
        {
            session->alive = 0;
            return;
        }
        memset(&payload, 0, sizeof(payload));
        ToriRSMapEd_PutU32(&payload, action);
        ToriRSMapEd_PutU32(&payload, a);
        ToriRSMapEd_PutU32(&payload, b);
        ToriRSMapEd_PutU32(&payload, c);
        if( what == 0 && action == TORIRSMAPED_CTL_DEBUG_BREAK_SCOPE )
            ToriRSMapEd_PutString(&payload, scope);
        if( !live_send(maped, what == 0 ? TORIRSMAPED_CTL_DEBUG_REQ : TORIRSMAPED_CTL_APPLY_PENDING, &payload) )
            live_unavailable(maped, "debug: no game server is attached");
        ToriRSMapEd_BufFree(&payload);
        return;
    }
    /* TORIRSMAPED_REQ_LIVE_RESTART: Restart world. */
    {
        uint32_t const flags = ToriRSMapEd_GetU32(&reader);
        char why[256];
        (void)flags;
        if( !ToriRSMapEd_ReaderDone(&reader) )
        {
            session->alive = 0;
            return;
        }
        if( jobs->submit_running.id )
            snprintf(why, sizeof(why), "Submit #%u is in flight; restart after it", (unsigned)jobs->submit_running.id);
        if( jobs->submit_running.id || !jobs_restart_begin(maped, 0, why, sizeof(why)) )
        {
            char line[300];
            snprintf(line, sizeof(line), "restart refused: %s", why);
            live_line(maped, line, (uint32_t)strlen(line));
            live_unavailable(maped, line);
        }
    }
}

/** Once per service pass: the restart's phases, and a waiting job whose
 *  turn came while a manual BUILD or a restart held the steps. */
static void
jobs_submit_service(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdJobs* jobs = maped->jobs;

    jobs_restart_service(maped);
    if( jobs->submit_running.id && jobs->submit_running.state == TORIRSMAPED_SUBMIT_BUILDING
        && (jobs->run_step == TORIRSMAPED_RUN_STEP_RELOAD || jobs->run_step == TORIRSMAPED_RUN_STEP_PLAY) )
    {
        jobs->submit_running.state = TORIRSMAPED_SUBMIT_APPLYING;
        snprintf(jobs->submit_running.message, sizeof(jobs->submit_running.message),
            "Submit #%u is built (generation %u); applying it", (unsigned)jobs->submit_running.id,
            (unsigned)jobs->pair_built);
        jobs_submit_broadcast(maped, &jobs->submit_running);
    }
    /* Every pass: a waiting job starts as soon as what held it ends, and
     * says so when what holds it changes (a build ends, a restart begins). */
    if( jobs->submit_waiting.id )
        jobs_submit_start_next(maped);
}

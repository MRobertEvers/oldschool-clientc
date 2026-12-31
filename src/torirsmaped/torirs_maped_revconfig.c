/*
 * The editor server's half of revconfig management (torirs_maped_revconfig.h):
 * NAME, JOB (New, New from, their previews), STATES, CHANGES and DISCARD.
 * Compiled INTO torirs_maped.c after the session's half, whose helpers it uses
 * (session_world_rev, session_name_labelled) as it uses the build half's
 * child processes (jobs_process_*): one way to start a child on every
 * platform.
 *
 * Children, not threads: New runs tools/revconfig_new.py (the one
 * implementation of what a revconfig is made of, also run from a shell and by
 * torirsmapedctl revconfig), Changes runs `git status`. Each writes its output
 * to a file in the session's logs folder; a request reads how far it got.
 * Nothing here waits for a child.
 */

#include "mem/torirs_mem.h"
#include "torirs_maped_revconfig.h"
#include "devstore/devstore.h"

#include <time.h>

/* ---- NAME ----------------------------------------------------------------- */

/** Folder names under `dir` (no dot names), each handed to `seen`. */
static void
rc_each_child(
    const char* dir,
    void (*seen)(void* user, const char* parent, const char* name),
    void* user)
{
    DIR* handle = opendir(dir);
    struct dirent* entry;

    if( !handle )
        return;
    while( (entry = readdir(handle)) != NULL )
    {
        char path[TORIRSMAPED_SESSION_PATH + 300];
        struct stat st;
        if( entry->d_name[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        if( stat(path, &st) != 0 || !S_ISDIR(st.st_mode) )
            continue;
        seen(user, dir, entry->d_name);
    }
    closedir(handle);
}

struct rc_taken
{
    const char* name;
    const char* content_dir;
    /** Where a folder of that name was found ("" none). */
    char where[TORIRSMAPED_SESSION_PATH + 64];
};

static int
rc_same_without_case(
    const char* a,
    const char* b)
{
    for( ; *a && *b; a++, b++ )
    {
        char ca = *a >= 'A' && *a <= 'Z' ? (char)(*a - 'A' + 'a') : *a;
        char cb = *b >= 'A' && *b <= 'Z' ? (char)(*b - 'A' + 'a') : *b;
        if( ca != cb )
            return 0;
    }
    return *a == *b;
}

static void
rc_taken_leaf(
    void* user,
    const char* parent,
    const char* name)
{
    struct rc_taken* taken = user;
    const char* rel = parent + strlen(taken->content_dir);
    char where[sizeof(taken->where)];

    if( !rc_same_without_case(name, taken->name) )
        return;
    while( *rel == '/' || *rel == '\\' )
        rel++;
    snprintf(where, sizeof(where), "%s/%s/", rel, name);
    /* The first in name order, as the tool's sorted walk names it: the
     * reason does not depend on the order a folder lists in. */
    if( !taken->where[0] || strcmp(where, taken->where) < 0 )
        snprintf(taken->where, sizeof(taken->where), "%s", where);
}

/** A folder below scripts/ and every folder below it: each is taken, since a
 *  world's folder ends a feature path (RSCache_TreeSplit: the first folder
 *  named for a world), so a world named like any of them would split an
 *  existing path wrongly. */
static void
rc_taken_feature(
    void* user,
    const char* parent,
    const char* name)
{
    char path[TORIRSMAPED_SESSION_PATH + 300];

    rc_taken_leaf(user, parent, name);
    snprintf(path, sizeof(path), "%s/%s", parent, name);
    rc_each_child(path, rc_taken_feature, user);
}

/** Below scripts/: every folder at any depth but the working dumps
 *  (scripts/_unpack/). */
static void
rc_taken_scripts(
    void* user,
    const char* parent,
    const char* name)
{
    if( strcmp(name, RSCACHE_TREE_UNPACK) == 0 )
        return;
    rc_taken_feature(user, parent, name);
}

/** Each top folder of the tree: its children are where a revconfig's folders
 *  go (worldmap one level deeper: worldmap/<x>/<name>/; scripts/ at any
 *  depth), as tools/revconfig_new.py taken_names reads them. */
static void
rc_taken_top(
    void* user,
    const char* parent,
    const char* top)
{
    char path[TORIRSMAPED_SESSION_PATH + 300];

    snprintf(path, sizeof(path), "%s/%s", parent, top);
    if( strcmp(top, RSCACHE_TREE_SCRIPTS) == 0 )
    {
        rc_each_child(path, rc_taken_scripts, user);
        return;
    }
    if( strcmp(top, "worldmap") == 0 )
    {
        DIR* handle = opendir(path);
        struct dirent* entry;
        if( !handle )
            return;
        while( (entry = readdir(handle)) != NULL )
        {
            char deeper[TORIRSMAPED_SESSION_PATH + 600];
            if( entry->d_name[0] == '.' )
                continue;
            snprintf(deeper, sizeof(deeper), "%s/%s", path, entry->d_name);
            rc_each_child(deeper, rc_taken_leaf, user);
        }
        closedir(handle);
        return;
    }
    rc_each_child(path, rc_taken_leaf, user);
}

/**
 * The name rule, whole: the shape (Editor_AllocWorldNameCheck, the editor's
 * one copy of tools/revconfig_new.py check_name's rule) and whether a folder
 * of that name exists where a revconfig's folders would go. 1 ok; 0 with the
 * reason in `why`. The window never decides this itself: it asks
 * (REQ_REVCONFIG_NAME).
 */
static int
rc_name_check(
    const struct ToriRSMapEd* maped,
    const char* name,
    char* why,
    size_t why_size)
{
    struct rc_taken taken;
    char revconfigs[sizeof(maped->repo_root) + 16];

    if( !Editor_AllocWorldNameCheck(name, why, why_size) )
        return 0;
    memset(&taken, 0, sizeof(taken));
    taken.name = name;
    taken.content_dir = maped->content_dir;
    rc_each_child(maped->content_dir, rc_taken_top, &taken);
    if( !taken.where[0] && maped->repo_root[0] )
    {
        snprintf(revconfigs, sizeof(revconfigs), "%s/revconfig", maped->repo_root);
        DIR* handle = opendir(revconfigs);
        struct dirent* entry;
        while( handle && (entry = readdir(handle)) != NULL )
        {
            if( entry->d_name[0] != '.' && rc_same_without_case(entry->d_name, name) )
            {
                snprintf(taken.where, sizeof(taken.where), "revconfig/%s/ (this repository)", entry->d_name);
                break;
            }
        }
        if( handle )
            closedir(handle);
    }
    if( taken.where[0] )
    {
        snprintf(why, why_size, "'%s' is taken: %s exists (names are compared without case)", name, taken.where);
        return 0;
    }
    return 1;
}

static void
handle_revconfig_name(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdReader reader;
    struct ToriRSMapEdRcName answer;
    struct ToriRSMapEdBuf out;

    memset(&answer, 0, sizeof(answer));
    ToriRSMapEd_ReaderInit(&reader, body, length);
    ToriRSMapEd_GetString(&reader, answer.name, sizeof(answer.name));
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        session->alive = 0;
        return;
    }
    answer.ok = (uint32_t)rc_name_check(maped, answer.name, answer.reason, sizeof(answer.reason));
    memset(&out, 0, sizeof(out));
    ToriRSMapEdRc_PutName(&out, &answer);
    send_buf(session, TORIRSMAPED_FACT_REVCONFIG_NAME, &out);
    ToriRSMapEd_BufFree(&out);
}

/* ---- the children ---------------------------------------------------------- */

/** Where this server's revconfig children write: the session's logs folder,
 *  else (a server over a bare tree) the repository's build/ folder. 0 when
 *  there is neither. */
static int
rc_log_path(
    const struct ToriRSMapEd* maped,
    const char* file,
    char* out,
    size_t out_size)
{
    char dir[TORIRSMAPED_SESSION_PATH + 32];

    if( maped->session_info )
        snprintf(dir, sizeof(dir), "%s/logs", maped->session_info->dir);
    else if( maped->repo_root[0] )
        snprintf(dir, sizeof(dir), "%s/build", maped->repo_root);
    else
        return 0;
    jobs_mkdir(dir);
    snprintf(out, out_size, "%s/%s", dir, file);
    return 1;
}

/** The whole of a child's output file, NUL-terminated (free it); NULL when
 *  there is none. */
static char*
rc_read_file(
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
    text = ToriMem_Alloc(ToriMem_Editor(), (size_t)size + 1);
    assert(text);
    size = (long)fread(text, 1, (size_t)size, file);
    fclose(file);
    text[size] = '\0';
    *out_length = (size_t)size;
    return text;
}

#if TORIRSMAPED_JOBS_NATIVE

/** Start `argv` with the Python the tree's tools run under: TORIRSMAPED_PYTHON
 *  when set, else python3 then python (a Windows Python is often `python`
 *  alone; on Windows that is tried first, because a `python3` there may be
 *  the Store's stub, which starts and only prints where to get Python). */
static int
rc_start_python(
    char** argv,
    const char* log_path,
    struct jobs_process* process,
    char* tried,
    size_t tried_size)
{
    static const char* const k_extra[] = { "PYTHONUTF8=1", "PYTHONUNBUFFERED=1", NULL };
#ifdef _WIN32
    static const char* const k_names[] = { "python", "python3" };
#else
    static const char* const k_names[] = { "python3", "python" };
#endif
    const char* own = getenv("TORIRSMAPED_PYTHON");

    tried[0] = '\0';
    if( own && own[0] )
    {
        argv[0] = (char*)own;
        snprintf(tried, tried_size, "%s", own);
        return jobs_process_start(argv, k_extra, log_path, process);
    }
    for( size_t i = 0; i < sizeof(k_names) / sizeof(k_names[0]); i++ )
    {
        argv[0] = (char*)k_names[i];
        snprintf(tried + strlen(tried), tried_size - strlen(tried), "%s%s", tried[0] ? ", " : "", k_names[i]);
        if( jobs_process_start(argv, k_extra, log_path, process) )
            return 1;
    }
    return 0;
}

#endif

/* ---- JOB ------------------------------------------------------------------- */

/** The one revconfig job of this process (a server serves one tree). */
static struct
{
    struct ToriRSMapEd* owner;
    struct ToriRSMapEdRcJob job;
    int64_t started_ms;
    char log_path[TORIRSMAPED_SESSION_PATH + 64];
#if TORIRSMAPED_JOBS_NATIVE
    struct jobs_process process;
#endif
    int running;
} g_rc_job;

static int
rc_op_is_preview(uint32_t op)
{
    return op == TORIRSMAPED_RC_JOB_PREVIEW_NEW || op == TORIRSMAPED_RC_JOB_PREVIEW_NEW_FROM;
}

/** The last `want` lines of `text` into `out`. */
static void
rc_tail(
    const char* text,
    size_t length,
    int want,
    char* out,
    size_t out_size)
{
    size_t start = length;
    int lines = 0;

    while( start > 0 && (text[start - 1] == '\n' || text[start - 1] == '\r') )
        start--;
    {
        size_t const end = start;
        while( start > 0 )
        {
            if( text[start - 1] == '\n' && ++lines >= want )
                break;
            start--;
        }
        if( end - start >= out_size )
            start = end - (out_size - 1);
        snprintf(out, out_size, "%.*s", (int)(end - start), text + start);
    }
    for( char* c = out; *c; c++ )
        if( *c == '\r' )
            *c = ' ';
}

/** `text` with the content tree's and the repository's absolute paths
 *  (either slash) cut to "osrs-content/..." and "...": the window shows a
 *  line, not a path it cannot fit. */
static void
rc_shorten_paths(
    const struct ToriRSMapEd* maped,
    char* text,
    size_t size)
{
    const char* roots[2] = { maped->content_dir, maped->repo_root };
    const char* names[2] = { "osrs-content", "<repo>" };

    for( char* c = text; *c; c++ )
        if( *c == '\\' )
            *c = '/';
    for( int r = 0; r < 2; r++ )
    {
        char root[sizeof(maped->content_dir)];
        size_t n;
        char* at;
        snprintf(root, sizeof(root), "%s", roots[r]);
        for( char* c = root; *c; c++ )
            if( *c == '\\' )
                *c = '/';
        n = strlen(root);
        /* Only ever shortened: the text never grows past its buffer. */
        if( n < strlen(names[r]) )
            continue;
        while( (at = strstr(text, root)) != NULL )
        {
            size_t const keep = strlen(names[r]);
            memmove(at + keep, at + n, strlen(at + n) + 1);
            memcpy(at, names[r], keep);
        }
    }
    (void)size;
}

/** The sentence a finished job ends on, from the tool's own output: a dry run's
 *  count of what it would write, a made revconfig's line, or the refusal. */
static void
rc_job_summarise(
    const char* text,
    size_t length,
    int ok)
{
    struct ToriRSMapEdRcJob* job = &g_rc_job.job;
    int writes = 0;
    long bytes = 0;
    char generated[200] = "";
    char refused[TORIRSMAPED_RC_SUMMARY_MAX] = "";
    const char* line = text;

    while( line && line < text + length )
    {
        const char* end = memchr(line, '\n', (size_t)(text + length - line));
        size_t n = end ? (size_t)(end - line) : (size_t)(text + length - line);
        /* A Windows Python ends its lines "\r\n". */
        while( n > 0 && line[n - 1] == '\r' )
            n--;
        if( n > 9 && strncmp(line, "  write   ", 10) == 0 )
        {
            const char* paren = memchr(line, '(', n);
            writes++;
            if( paren )
                bytes += atol(paren + 1);
        }
        else if( n > 9 && strncmp(line, "  writes  ", 10) == 0 )
        {
            const char* about = strstr(line, "(about ");
            if( about && about < line + n )
                snprintf(generated, sizeof(generated), "%.*s", (int)(line + n - about - 2), about + 1);
        }
        else if( n > 15 && strncmp(line, "revconfig_new: ", 15) == 0 )
            snprintf(refused, sizeof(refused), "%.*s", (int)(n - 15), line + 15);
        line = end ? end + 1 : NULL;
    }
    for( char* c = refused; *c; c++ )
        if( *c == '\r' )
            *c = '\0';
    if( !ok )
    {
        if( refused[0] )
            snprintf(job->summary, sizeof(job->summary), "%s", refused);
        else
            snprintf(job->summary, sizeof(job->summary), "tools/revconfig_new.py failed: its output is in %s",
                g_rc_job.log_path);
        return;
    }
    if( rc_op_is_preview(job->op) )
    {
        char size[32];
        if( bytes >= 1024 * 1024 )
            snprintf(size, sizeof(size), "%.1f MB", (double)bytes / (1024.0 * 1024.0));
        else if( bytes >= 1024 )
            snprintf(size, sizeof(size), "%ld KB", (bytes + 1023) / 1024);
        else
            snprintf(size, sizeof(size), "%ld bytes", bytes);
        snprintf(job->summary, sizeof(job->summary), "%d file%s written first (%s), then pack/%s/ generated%s%s%s",
            writes, writes == 1 ? "" : "s", size, job->name, generated[0] ? " (" : "", generated,
            generated[0] ? ")" : "");
    }
    else
        snprintf(job->summary, sizeof(job->summary), "made %s: pack/%s/ and revconfig/%s/ (check-pack-revconfigs "
                                                     "holds)",
            job->name, job->name, job->name);
}

/** How far the job got: its tail, and its end once the child has ended. */
static void
rc_job_service(struct ToriRSMapEd* maped)
{
    size_t length = 0;
    char* text;
    int ended = 0;
    int ok = 0;

    if( g_rc_job.owner != maped || !g_rc_job.running )
        return;
#if TORIRSMAPED_JOBS_NATIVE
    {
        int code = -1;
        if( jobs_process_ended(&g_rc_job.process, &code) )
        {
            ended = 1;
            ok = code == 0;
        }
    }
#endif
    g_rc_job.job.elapsed_ms = (uint32_t)(live_now_ms() - g_rc_job.started_ms);
    text = rc_read_file(g_rc_job.log_path, &length);
    if( text )
    {
        rc_tail(text, length, 2, g_rc_job.job.tail, sizeof(g_rc_job.job.tail));
        rc_shorten_paths(maped, g_rc_job.job.tail, sizeof(g_rc_job.job.tail));
    }
    if( ended )
    {
        g_rc_job.running = 0;
        g_rc_job.job.state = ok ? TORIRSMAPED_RC_JOB_DONE : TORIRSMAPED_RC_JOB_FAILED;
        rc_job_summarise(text ? text : "", length, ok);
        TORIRS_REPORT("torirsmaped: revconfig: %s %s: %s\n", rc_op_is_preview(g_rc_job.job.op) ? "preview" : "job",
            g_rc_job.job.name, g_rc_job.job.summary);
        /* A made revconfig is a new pack/ folder: Open revconfig's list and
         * the catalog's revconfigs read it fresh on their next question. */
    }
    ToriMem_Free(ToriMem_Editor(), text);
}

/** Start JOB `request` (refused into `job->summary` when it cannot be). */
static void
rc_job_start(
    struct ToriRSMapEd* maped,
    const struct ToriRSMapEdRcJobRequest* request)
{
    struct ToriRSMapEdRcJob* job = &g_rc_job.job;
    int const preview = rc_op_is_preview(request->op);
    int const from = request->op == TORIRSMAPED_RC_JOB_NEW_FROM || request->op == TORIRSMAPED_RC_JOB_PREVIEW_NEW_FROM;
    char why[TORIRSMAPED_RC_REASON_MAX];

    if( g_rc_job.owner == maped && g_rc_job.running )
    {
        /* A preview gives way to anything newer; a creation runs to its end. */
        if( !rc_op_is_preview(job->op) )
            return;
#if TORIRSMAPED_JOBS_NATIVE
        jobs_process_stop(&g_rc_job.process, 2000);
#endif
        g_rc_job.running = 0;
    }
    memset(&g_rc_job, 0, sizeof(g_rc_job));
    {
        static uint32_t next_id;
        job->id = ++next_id;
    }
    g_rc_job.owner = maped;
    job->op = request->op;
    snprintf(job->name, sizeof(job->name), "%s", request->name);
    snprintf(job->base, sizeof(job->base), "%s", request->base);
    job->state = TORIRSMAPED_RC_JOB_FAILED;
    if( !preview && !maped->writable )
    {
        snprintf(job->summary, sizeof(job->summary), "refused: %s", maped->read_only_reason);
        return;
    }
    if( !rc_name_check(maped, request->name, why, sizeof(why)) )
    {
        snprintf(job->summary, sizeof(job->summary), "%s", why);
        return;
    }
    if( !request->base[0] )
    {
        snprintf(job->summary, sizeof(job->summary), "%s", from ? "New from needs the revconfig to copy"
                                                                : "New needs the revision it is based on");
        return;
    }
    if( !maped->repo_root[0] )
    {
        snprintf(job->summary, sizeof(job->summary), "this editor server was given no repository root: "
                                                     "tools/revconfig_new.py and revconfig/ live there");
        return;
    }
    if( !rc_log_path(maped, preview ? "revconfig_preview.log" : "revconfig_new.log", g_rc_job.log_path,
            sizeof(g_rc_job.log_path)) )
    {
        snprintf(job->summary, sizeof(job->summary), "no folder to write the tool's output in");
        return;
    }
#if TORIRSMAPED_JOBS_NATIVE
    if( !g_jobs_spawner )
    {
        snprintf(job->summary, sizeof(job->summary), "this editor server cannot start a child process (no spawner)");
        return;
    }
    {
        char script[sizeof(maped->repo_root) + 40];
        char* argv[16];
        char tried[160];
        int n = 0;
        snprintf(script, sizeof(script), "%s/tools/revconfig_new.py", maped->repo_root);
        argv[n++] = NULL; /* the Python, filled by rc_start_python */
        argv[n++] = script;
        argv[n++] = "--content";
        argv[n++] = maped->content_dir;
        argv[n++] = "--repo";
        argv[n++] = maped->repo_root;
        argv[n++] = from ? "new-from" : "new";
        argv[n++] = job->name;
        argv[n++] = from ? "--from" : "--revision";
        argv[n++] = job->base;
        if( preview )
            argv[n++] = "--dry-run";
        argv[n] = NULL;
        if( !rc_start_python(argv, g_rc_job.log_path, &g_rc_job.process, tried, sizeof(tried)) )
        {
            snprintf(job->summary, sizeof(job->summary), "no Python to run tools/revconfig_new.py with (tried %s; "
                                                         "set TORIRSMAPED_PYTHON): %s",
                tried, strerror(errno));
            return;
        }
    }
    g_rc_job.running = 1;
    g_rc_job.started_ms = live_now_ms();
    job->state = TORIRSMAPED_RC_JOB_RUNNING;
    snprintf(job->summary, sizeof(job->summary), "%s %s %s %s", preview ? "previewing" : "making", job->name,
        from ? "from" : "on", job->base);
    if( !preview )
        TORIRS_REPORT("torirsmaped: revconfig: %s %s %s (tools/revconfig_new.py; output in %s)\n",
            from ? "new-from" : "new", job->name, job->base, g_rc_job.log_path);
#else
    snprintf(job->summary, sizeof(job->summary), "this build of the editor server starts no child process");
#endif
}

static void
handle_revconfig_job(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdRcJobRequest request;
    struct ToriRSMapEdBuf out;

    if( !ToriRSMapEdRc_GetJobRequest(body, length, &request) || request.op > TORIRSMAPED_RC_JOB_PREVIEW_NEW_FROM )
    {
        session->alive = 0;
        return;
    }
    rc_job_service(maped);
    if( request.op != TORIRSMAPED_RC_JOB_POLL )
        rc_job_start(maped, &request);
    memset(&out, 0, sizeof(out));
    if( g_rc_job.owner == maped )
        ToriRSMapEdRc_PutJob(&out, &g_rc_job.job);
    else
    {
        struct ToriRSMapEdRcJob none;
        memset(&none, 0, sizeof(none));
        ToriRSMapEdRc_PutJob(&out, &none);
    }
    send_buf(session, TORIRSMAPED_FACT_REVCONFIG_JOB, &out);
    ToriRSMapEd_BufFree(&out);
}

/* ---- STATES ---------------------------------------------------------------- */

/** session.json's "torirsmaped" pid, 0 when there is no file or no number. */
static int
rc_session_pid(const char* session_dir)
{
    char path[TORIRSMAPED_SESSION_PATH + 32];
    size_t length = 0;
    char* text;
    const char* key;
    int pid = 0;

    snprintf(path, sizeof(path), "%s/session.json", session_dir);
    text = rc_read_file(path, &length);
    if( !text )
        return 0;
    key = strstr(text, "\"torirsmaped\"");
    if( key )
    {
        key = strchr(key, ':');
        if( key )
            pid = atoi(key + 1);
    }
    ToriMem_Free(ToriMem_Editor(), text);
    return pid;
}

/** 1 when `session_dir`/session.json says its game server is "building"
 *  (the session's first pair, before any game server). */
static int
rc_session_building(const char* session_dir)
{
    char path[TORIRSMAPED_SESSION_PATH + 32];
    size_t length = 0;
    char* text;
    int building;

    snprintf(path, sizeof(path), "%s/session.json", session_dir);
    text = rc_read_file(path, &length);
    if( !text )
        return 0;
    building = strstr(text, "\"server\": \"building\"") != NULL;
    ToriMem_Free(ToriMem_Editor(), text);
    return building;
}

/** When the session's newest generation was published (its development
 *  store: `session_dir`/devstore/gen/<current>/server), 0 when it has none. */
static int64_t
rc_newest_generation(const char* session_dir)
{
    char path[TORIRSMAPED_SESSION_PATH + 64];
    struct stat st;
    uint32_t const current = DevStore_Current(session_dir);

    if( current == DEVSTORE_GEN_NONE )
        return 0;
    if( !DevStore_HalfDir(session_dir, current, DEVSTORE_HALF_SERVER, path, sizeof(path)) )
        return 0;
    if( stat(path, &st) != 0 )
        return 0;
    return (int64_t)st.st_mtime;
}

/** meta.ini's `[cache] rev_name` (tools/revconfig_new.py tree_rev). */
static void
rc_tree_revision(
    const char* content_dir,
    char* out,
    size_t out_size)
{
    char path[TORIRSMAPED_SESSION_PATH + 16];
    char line[256];
    FILE* file;
    int in_cache = 0;

    out[0] = '\0';
    snprintf(path, sizeof(path), "%s/meta.ini", content_dir);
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
            in_cache = strncmp(key, "[cache]", 7) == 0;
            continue;
        }
        if( in_cache && strncmp(key, "rev_name", 8) == 0 )
        {
            char* value = strchr(key, '=');
            if( !value )
                continue;
            value++;
            while( *value == ' ' || *value == '\t' )
                value++;
            snprintf(out, out_size, "%.*s", (int)strcspn(value, " \t\r\n;"), value);
            break;
        }
    }
    fclose(file);
}

static int
rc_state_compare(
    const void* a,
    const void* b)
{
    return strcmp(((const struct ToriRSMapEdRcState*)a)->name, ((const struct ToriRSMapEdRcState*)b)->name);
}

/** Every revconfig of the tree and where it stands (Open revconfig). */
static void
rc_states(
    const struct ToriRSMapEd* maped,
    struct ToriRSMapEdRcStates* out)
{
    char pack[TORIRSMAPED_SESSION_PATH + 16];
    DIR* handle;
    struct dirent* entry;
    const char* open = maped->session_info ? maped->session_info->world : "";

    memset(out, 0, sizeof(*out));
    rc_tree_revision(maped->content_dir, out->tree_revision, sizeof(out->tree_revision));
    snprintf(out->open, sizeof(out->open), "%s", open);
    snprintf(pack, sizeof(pack), "%s/pack", maped->content_dir);
    handle = opendir(pack);
    while( handle && (entry = readdir(handle)) != NULL && out->count < TORIRSMAPED_RC_STATES_MAX )
    {
        struct ToriRSMapEdRcState* row = &out->rows[out->count];
        char ini[TORIRSMAPED_SESSION_PATH + 200];
        struct stat st;
        if( entry->d_name[0] == '.' || strlen(entry->d_name) > TORIRSMAPED_SESSION_WORLD_MAX )
            continue;
        snprintf(ini, sizeof(ini), "%s/%s/pack_revconfig_%s.ini", pack, entry->d_name, entry->d_name);
        if( stat(ini, &st) != 0 )
            continue;
        memset(row, 0, sizeof(*row));
        snprintf(row->name, sizeof(row->name), "%s", entry->d_name);
        row->kind = session_name_labelled(row->name) ? (uint32_t)EDITOR_ALLOC_WORLD_FROZEN
                                                     : (uint32_t)EDITOR_ALLOC_WORLD_OWN;
        session_world_rev(maped->content_dir, row->name, row->revision, sizeof(row->revision));
        if( maped->repo_root[0] )
        {
            char client[sizeof(maped->repo_root) + 200];
            snprintf(client, sizeof(client), "%s/revconfig/%s/client_revconfig_%s.ini", maped->repo_root, row->name,
                row->name);
            row->client_revconfig = stat(client, &st) == 0;
        }
        row->state = TORIRSMAPED_RC_NOT_BUILT;
        if( strcmp(row->name, open) == 0 )
            row->state = TORIRSMAPED_RC_OPEN_HERE;
        if( maped->repo_root[0] )
        {
            char dir[TORIRSMAPED_SESSION_PATH];
            char why[256];
            if( ToriRSMapEdSession_DirFor(maped->repo_root, maped->content_dir, row->name, dir, sizeof(dir), why,
                    sizeof(why)) )
            {
                int const pid = rc_session_pid(dir);
                row->built_unix = rc_newest_generation(dir);
                if( row->state != TORIRSMAPED_RC_OPEN_HERE && pid > 0 && ToriRSMapEdSession_PidAlive(pid) )
                {
                    row->state = rc_session_building(dir) ? TORIRSMAPED_RC_BUILDING : TORIRSMAPED_RC_OPEN_ELSEWHERE;
                    row->pid = pid;
                }
                else if( row->state == TORIRSMAPED_RC_OPEN_HERE && strcmp(maped->session_state, "building") == 0 )
                    row->state = TORIRSMAPED_RC_BUILDING;
                else if( row->state != TORIRSMAPED_RC_OPEN_HERE && row->built_unix > 0 )
                    row->state = TORIRSMAPED_RC_BUILT;
            }
        }
        out->count++;
    }
    if( handle )
        closedir(handle);
    qsort(out->rows, out->count, sizeof(out->rows[0]), rc_state_compare);
}

static void
handle_revconfig_states(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t length)
{
    struct ToriRSMapEdRcStates* states;
    struct ToriRSMapEdBuf out;

    if( length != 0 )
    {
        session->alive = 0;
        return;
    }
    states = ToriMem_Alloc(ToriMem_Editor(), sizeof(*states));
    assert(states);
    rc_states(maped, states);
    memset(&out, 0, sizeof(out));
    ToriRSMapEdRc_PutStates(&out, states);
    send_buf(session, TORIRSMAPED_FACT_REVCONFIG_STATES, &out);
    ToriRSMapEd_BufFree(&out);
    ToriMem_Free(ToriMem_Editor(), states);
}

/* ---- CHANGES --------------------------------------------------------------- */

/** The Changes panel's `git status`: two children (the content tree, and the
 *  repository's revconfig/<world>/), their outputs, and the last reading. */
static struct
{
    struct ToriRSMapEd* owner;
    int running;
#if TORIRSMAPED_JOBS_NATIVE
    struct jobs_process process[2];
#endif
    int ended[2];
    int code[2];
    char out_path[2][TORIRSMAPED_SESSION_PATH + 64];
    struct ToriRSMapEdRcChanges* last;
} g_rc_changes;

/** The world the Changes panel is about: the session's, else the tree's own
 *  pack revconfig name (a server over a bare tree). */
static const char*
rc_world(const struct ToriRSMapEd* maped)
{
    if( maped->session_info )
        return maped->session_info->world;
    return Editor_AllocPackRevconfig()[0] ? Editor_AllocPackRevconfigLabel() : "";
}

/** Where `dir` sits in its git checkout ("osrs-content/" for OSRS-Content's
 *  tree; "" at a checkout's root, or when no checkout holds it): the prefix
 *  porcelain paths carry. The checkout is the nearest folder up with a .git
 *  (a folder, or a worktree's file). */
static void
rc_git_prefix(
    const char* dir,
    char* out,
    size_t out_size)
{
    char at[TORIRSMAPED_SESSION_PATH];
    char probe[TORIRSMAPED_SESSION_PATH + 8];
    struct stat st;

    out[0] = '\0';
    snprintf(at, sizeof(at), "%s", dir);
    for( size_t n = strlen(at); n > 0 && (at[n - 1] == '/' || at[n - 1] == '\\'); n-- )
        at[n - 1] = '\0';
    for( int depth = 0; depth < 32; depth++ )
    {
        char* slash;
        snprintf(probe, sizeof(probe), "%s/.git", at);
        if( stat(probe, &st) == 0 )
        {
            size_t const root = strlen(at);
            if( strlen(dir) > root + 1 )
                snprintf(out, out_size, "%s/", dir + root + 1);
            for( char* c = out; *c; c++ )
                if( *c == '\\' )
                    *c = '/';
            return;
        }
        slash = strrchr(at, '/');
        {
            char* back = strrchr(at, '\\');
            if( back && (!slash || back > slash) )
                slash = back;
        }
        if( !slash )
            return;
        *slash = '\0';
    }
}

static void
rc_changes_mark_unsubmitted(
    const struct ToriRSMapEd* maped,
    struct ToriRSMapEdRcChanges* changes)
{
    int64_t built = 0;

    if( maped->session_info )
        built = rc_newest_generation(maped->session_info->dir);
    for( uint32_t i = 0; i < changes->count; i++ )
    {
        struct ToriRSMapEdRcChange* row = &changes->rows[i];
        char path[TORIRSMAPED_SESSION_PATH + TORIRSMAPED_RC_PATH_MAX + 8];
        struct stat st;
        snprintf(path, sizeof(path), "%s/%s",
            row->repo == TORIRSMAPED_RC_REPO_MAIN ? maped->repo_root : maped->content_dir, row->path);
        /* A file deleted since HEAD has no time: a delete is unsubmitted
         * until a pair is built after it, which nothing here can tell, so
         * it is marked when no pair exists at all. */
        if( stat(path, &st) != 0 )
            row->unsubmitted = built == 0;
        else
            row->unsubmitted = built == 0 || (int64_t)st.st_mtime > built;
    }
}

/* A problem of the revconfig's lists as a Changes row (the panel says
 * "in no revconfig" / "listed, gone"). */
static void
rc_changes_list_problem(
    void* context,
    int is_error,
    const char* file,
    int line,
    const char* subject,
    const char* message)
{
    struct ToriRSMapEdRcChanges* changes = context;
    struct ToriRSMapEdRcChange* row;

    (void)file;
    (void)line;
    (void)message;
    if( changes->count >= TORIRSMAPED_RC_CHANGES_MAX )
    {
        changes->more++;
        return;
    }
    row = &changes->rows[changes->count++];
    memset(row, 0, sizeof(*row));
    row->repo = TORIRSMAPED_RC_REPO_CONTENT;
    row->group = ToriRSMapEdRc_GroupOf(TORIRSMAPED_RC_REPO_CONTENT, subject);
    snprintf(row->code, sizeof(row->code), "%s", is_error ? "!G" : "!N");
    snprintf(row->path, sizeof(row->path), "%s", subject);
}

static void
rc_changes_service(struct ToriRSMapEd* maped)
{
    struct ToriRSMapEdRcChanges* changes;
    const char* world = rc_world(maped);

    if( g_rc_changes.owner != maped || !g_rc_changes.running )
        return;
#if TORIRSMAPED_JOBS_NATIVE
    for( int r = 0; r < 2; r++ )
    {
        if( !g_rc_changes.ended[r] && g_rc_changes.process[r].pid > 0 )
        {
            int code = -1;
            if( !jobs_process_ended(&g_rc_changes.process[r], &code) )
                return;
            g_rc_changes.ended[r] = 1;
            g_rc_changes.code[r] = code;
        }
    }
#endif
    g_rc_changes.running = 0;
    changes = g_rc_changes.last;
    assert(changes);
    memset(changes, 0, sizeof(*changes));
    snprintf(changes->world, sizeof(changes->world), "%s", world);
    changes->read_unix = (int64_t)time(NULL);
    if( g_rc_changes.code[0] != 0 )
    {
        size_t length = 0;
        char* text = rc_read_file(g_rc_changes.out_path[0], &length);
        changes->state = TORIRSMAPED_RC_CHANGES_UNAVAILABLE;
        snprintf(changes->note, sizeof(changes->note), "git status failed in the content tree (%s): no changes can be "
                                                       "shown",
            text && length ? strtok(text, "\r\n") : "is git installed, and is the tree a git checkout?");
        ToriMem_Free(ToriMem_Editor(), text);
        return;
    }
    for( int r = 0; r < 2; r++ )
    {
        size_t length = 0;
        char* text;
        if( g_rc_changes.code[r] != 0 )
            continue;
        text = rc_read_file(g_rc_changes.out_path[r], &length);
        if( text )
        {
            char prefix[TORIRSMAPED_SESSION_PATH];
            struct Editor_WorldFileWorlds worlds;

            (void)Editor_WorldFileWorldsRead(maped->content_dir, &worlds);
            rc_git_prefix(r == 0 ? maped->content_dir : maped->repo_root, prefix, sizeof(prefix));
            ToriRSMapEdRc_ParseStatus(text, length, (uint32_t)r, world, &worlds, prefix, changes);
        }
        ToriMem_Free(ToriMem_Editor(), text);
    }
    if( g_rc_changes.code[1] != 0 )
        snprintf(changes->note, sizeof(changes->note), "the repository's revconfig/%s/ was not read (git status "
                                                       "failed there)",
            world);
    rc_changes_mark_unsubmitted(maped, changes);
    /* And what git cannot see: the revconfig's lists against its own
     * folders (Editor_HostListsCheck), as rows of their own, "!N" a file in
     * no revconfig and "!G" a file a list names that is gone. */
    (void)Editor_HostListsCheck(maped->content_dir, world, rc_changes_list_problem, changes);
    changes->state = TORIRSMAPED_RC_CHANGES_READY;
}

static void
rc_changes_start(struct ToriRSMapEd* maped)
{
    const char* world = rc_world(maped);
    struct ToriRSMapEdRcChanges* changes;

    if( g_rc_changes.owner != maped )
    {
        ToriMem_Free(ToriMem_Editor(), g_rc_changes.last);
        memset(&g_rc_changes, 0, sizeof(g_rc_changes));
        g_rc_changes.owner = maped;
        g_rc_changes.last = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*g_rc_changes.last));
        assert(g_rc_changes.last);
    }
    if( g_rc_changes.running )
        return;
    changes = g_rc_changes.last;
    changes->state = TORIRSMAPED_RC_CHANGES_UNAVAILABLE;
    snprintf(changes->world, sizeof(changes->world), "%s", world);
    if( !world[0] )
    {
        snprintf(changes->note, sizeof(changes->note), "this editor server serves no revconfig");
        return;
    }
    if( !rc_log_path(maped, "changes_content.txt", g_rc_changes.out_path[0], sizeof(g_rc_changes.out_path[0]))
        || !rc_log_path(maped, "changes_repo.txt", g_rc_changes.out_path[1], sizeof(g_rc_changes.out_path[1])) )
    {
        snprintf(changes->note, sizeof(changes->note), "no folder to write git's output in");
        return;
    }
#if TORIRSMAPED_JOBS_NATIVE
    if( !g_jobs_spawner )
    {
        snprintf(changes->note, sizeof(changes->note), "this editor server cannot start git (no spawner)");
        return;
    }
    {
        /* Only paths with a folder named for the revconfig, at any depth
         * (scripts/<feature>/<world>/, maps/<world>/, worldmap/areas/<world>/).
         * The parse decides whose each is (ToriRSMapEdRc_PathIsWorlds). */
        char top[TORIRSMAPED_RC_NAME_MAX + 32];
        char client[TORIRSMAPED_RC_NAME_MAX + 32];
        char* argv_content[] = { "git", "-C", maped->content_dir, "status", "--porcelain=v1", "-z",
            "--untracked-files=all", "--no-renames", "--", top, NULL };
        char* argv_repo[] = { "git", "-C", maped->repo_root, "status", "--porcelain=v1", "-z",
            "--untracked-files=all", "--no-renames", "--", client, NULL };
        snprintf(top, sizeof(top), ":(glob)**/%s/**", world);
        snprintf(client, sizeof(client), "revconfig/%s/", world);
        memset(g_rc_changes.ended, 0, sizeof(g_rc_changes.ended));
        memset(g_rc_changes.code, 0, sizeof(g_rc_changes.code));
        if( !jobs_process_start(argv_content, NULL, g_rc_changes.out_path[0], &g_rc_changes.process[0]) )
        {
            snprintf(changes->note, sizeof(changes->note), "git could not be started (%s): the Changes panel needs "
                                                           "git where the editor server runs",
                strerror(errno));
            return;
        }
        if( !maped->repo_root[0]
            || !jobs_process_start(argv_repo, NULL, g_rc_changes.out_path[1], &g_rc_changes.process[1]) )
        {
            g_rc_changes.ended[1] = 1;
            g_rc_changes.code[1] = 1;
        }
        g_rc_changes.running = 1;
        changes->state = TORIRSMAPED_RC_CHANGES_COMPUTING;
        changes->note[0] = '\0';
    }
#else
    snprintf(changes->note, sizeof(changes->note), "this build of the editor server starts no child process");
#endif
}

static void
handle_revconfig_changes(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdReader reader;
    struct ToriRSMapEdBuf out;
    uint32_t refresh;

    ToriRSMapEd_ReaderInit(&reader, body, length);
    refresh = ToriRSMapEd_GetU32(&reader);
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        session->alive = 0;
        return;
    }
    rc_changes_service(maped);
    if( refresh || g_rc_changes.owner != maped )
        rc_changes_start(maped);
    memset(&out, 0, sizeof(out));
    ToriRSMapEdRc_PutChanges(&out, g_rc_changes.last);
    send_buf(session, TORIRSMAPED_FACT_REVCONFIG_CHANGES, &out);
    ToriRSMapEd_BufFree(&out);
}

/* ---- DISCARD --------------------------------------------------------------- */

/** Put content-relative `path` of the open revconfig back as git HEAD has it:
 *  a file HEAD has is rewritten from it, a file HEAD lacks is removed. Only
 *  the revconfig's own files, never one a document of this server holds with
 *  unsaved edits; the editor reloads what it shows on its next read. */
static void
rc_discard(
    struct ToriRSMapEd* maped,
    struct ToriRSMapEdRcDiscard* discard)
{
    const char* world = rc_world(maped);
    const char* root = discard->repo == TORIRSMAPED_RC_REPO_MAIN ? maped->repo_root : maped->content_dir;
    char full[TORIRSMAPED_SESSION_PATH + TORIRSMAPED_RC_PATH_MAX + 8];
    char spec[TORIRSMAPED_RC_PATH_MAX + 8];
    char out_path[TORIRSMAPED_SESSION_PATH + 64];
    char client[TORIRSMAPED_RC_NAME_MAX + 32];
    struct Editor_WorldFileWorlds worlds;

    discard->ok = 0;
    snprintf(client, sizeof(client), "revconfig/%s/", world);
    if( !maped->writable )
    {
        snprintf(discard->reason, sizeof(discard->reason), "refused: %s", maped->read_only_reason);
        return;
    }
    if( strstr(discard->path, "..") || discard->path[0] == '/' || strchr(discard->path, '\\') || strchr(discard->path, ':') )
    {
        snprintf(discard->reason, sizeof(discard->reason), "refused: %s is not a path inside the tree", discard->path);
        return;
    }
    (void)Editor_WorldFileWorldsRead(maped->content_dir, &worlds);
    if( discard->repo == TORIRSMAPED_RC_REPO_CONTENT ? !ToriRSMapEdRc_PathIsWorlds(discard->path, world, &worlds)
                                                     : strncmp(discard->path, client, strlen(client)) != 0 )
    {
        snprintf(discard->reason, sizeof(discard->reason), "refused: %s is not one of %s's own files", discard->path,
            world);
        return;
    }
    if( Editor_DocUnsavedCount(&maped->doc) > 0 )
    {
        snprintf(discard->reason, sizeof(discard->reason), "refused: %d document(s) hold unsaved edits; save or "
                                                           "discard them first",
            Editor_DocUnsavedCount(&maped->doc));
        return;
    }
    if( !rc_log_path(maped, "discard.txt", out_path, sizeof(out_path)) )
    {
        snprintf(discard->reason, sizeof(discard->reason), "no folder to write git's output in");
        return;
    }
    snprintf(full, sizeof(full), "%s/%s", root, discard->path);
    /* "./": relative to the tree, which may sit below its checkout's root
     * (OSRS-Content/osrs-content). */
    snprintf(spec, sizeof(spec), "HEAD:./%s", discard->path);
#if TORIRSMAPED_JOBS_NATIVE
    if( !g_jobs_spawner )
    {
        snprintf(discard->reason, sizeof(discard->reason), "this editor server cannot start git (no spawner)");
        return;
    }
    {
        /* `git cat-file -e HEAD:<path>`: does HEAD have it? A short child,
         * waited for (a few ms; the one wait here, on a user's click). */
        char* argv_has[] = { "git", "-C", (char*)root, "cat-file", "-e", spec, NULL };
        char* argv_restore[] = { "git", "-C", (char*)root, "restore", "--source=HEAD", "--worktree", "--",
            discard->path, NULL };
        struct jobs_process process;
        int code = -1;
        if( !jobs_process_start(argv_has, NULL, out_path, &process) )
        {
            snprintf(discard->reason, sizeof(discard->reason), "git could not be started: %s", strerror(errno));
            return;
        }
        while( !jobs_process_ended(&process, &code) )
            jobs_sleep_ms(5);
        if( code != 0 )
        {
            if( remove(full) != 0 )
            {
                snprintf(discard->reason, sizeof(discard->reason), "%s is not in HEAD and could not be removed: %s",
                    discard->path, strerror(errno));
                return;
            }
            /* A file the editor made leaves the list that named it with it:
             * a list line whose file is gone stops the next build. */
            if( discard->repo == TORIRSMAPED_RC_REPO_CONTENT )
                Editor_HostLocalListNote(&maped->files, discard->path, 0);
            discard->ok = 1;
            snprintf(discard->reason, sizeof(discard->reason), "removed %s (HEAD does not have it)", discard->path);
            return;
        }
        if( !jobs_process_start(argv_restore, NULL, out_path, &process) )
        {
            snprintf(discard->reason, sizeof(discard->reason), "git could not be started: %s", strerror(errno));
            return;
        }
        while( !jobs_process_ended(&process, &code) )
            jobs_sleep_ms(5);
        if( code != 0 )
        {
            snprintf(discard->reason, sizeof(discard->reason), "git restore failed for %s (output in %s)",
                discard->path, out_path);
            return;
        }
        discard->ok = 1;
        snprintf(discard->reason, sizeof(discard->reason), "%s is as HEAD has it again", discard->path);
    }
#else
    (void)full;
    snprintf(discard->reason, sizeof(discard->reason), "this build of the editor server starts no child process");
#endif
}

static void
handle_revconfig_discard(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    const uint8_t* body,
    uint32_t length)
{
    struct ToriRSMapEdReader reader;
    struct ToriRSMapEdRcDiscard discard;
    struct ToriRSMapEdBuf out;

    memset(&discard, 0, sizeof(discard));
    ToriRSMapEd_ReaderInit(&reader, body, length);
    discard.repo = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, discard.path, sizeof(discard.path));
    if( !ToriRSMapEd_ReaderDone(&reader) || discard.repo > TORIRSMAPED_RC_REPO_MAIN )
    {
        session->alive = 0;
        return;
    }
    rc_discard(maped, &discard);
    if( discard.ok )
    {
        TORIRS_REPORT("torirsmaped: revconfig: discard: %s\n", discard.reason);
        /* The catalog reads the file again (as after a save). */
        if( discard.repo == TORIRSMAPED_RC_REPO_CONTENT )
        {
            saved_path_add(maped, discard.path);
            catalog_saved(maped);
        }
    }
    memset(&out, 0, sizeof(out));
    ToriRSMapEdRc_PutDiscard(&out, &discard);
    send_buf(session, TORIRSMAPED_FACT_REVCONFIG_DISCARD, &out);
    ToriRSMapEd_BufFree(&out);
}

/* ---- dispatch -------------------------------------------------------------- */

/** 1 when `type` is one of this file's requests (handled). */
static int
handle_revconfig_manage(
    struct ToriRSMapEdSession* session,
    struct ToriRSMapEd* maped,
    uint32_t type,
    const uint8_t* body,
    uint32_t length)
{
    if( type == TORIRSMAPED_REQ_REVCONFIG_NAME )
        handle_revconfig_name(session, maped, body, length);
    else if( type == TORIRSMAPED_REQ_REVCONFIG_JOB )
        handle_revconfig_job(session, maped, body, length);
    else if( type == TORIRSMAPED_REQ_REVCONFIG_STATES )
        handle_revconfig_states(session, maped, length);
    else if( type == TORIRSMAPED_REQ_REVCONFIG_CHANGES )
        handle_revconfig_changes(session, maped, body, length);
    else if( type == TORIRSMAPED_REQ_REVCONFIG_DISCARD )
        handle_revconfig_discard(session, maped, body, length);
    else
        return 0;
    return 1;
}

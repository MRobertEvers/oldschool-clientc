/*
 * The development store's build and its resident service
 * (torirspack_gen.h, src/devstore/devstore.h).
 *
 * One build: the trusted changed list is handed to the packer
 * (cp_prevbuild_trust_changed), so the following build asks the file system
 * only about the files that changed; the world's pair is built following the
 * previous build's (state/prev) into state/out; then the generation is made
 * from it index by index, where its reference table moved
 * (DevStore_WriterTakePair), with the delta; state/out becomes state/prev.
 * Nothing is published until the generation is whole.
 */
#include "torirspack_gen.h"
#include "torirspack_devstore.h"

#include "../devstore/devstore_write.h"

#include "cp_prevbuild.h"

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <windows.h>
#define gen_dup _dup
#define gen_dup2 _dup2
#define gen_fdopen _fdopen
#else
#include <unistd.h>
#define gen_dup dup
#define gen_dup2 dup2
#define gen_fdopen fdopen
#endif

#define GEN_PATH 1200

struct gen_session
{
    char repo[GEN_PATH];
    char content[GEN_PATH];
    char world[128];
    char session[GEN_PATH];
    char cache_base[GEN_PATH];
    char sscompile[GEN_PATH];
    char python[GEN_PATH];
    /* This program, for the build's own tool checks. */
    char self[GEN_PATH];
    uint32_t floor;
};

static double
gen_now_ms(void)
{
#ifdef _WIN32
    LARGE_INTEGER f;
    LARGE_INTEGER n;

    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&n);
    return (double)n.QuadPart * 1000.0 / (double)f.QuadPart;
#else
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
#endif
}

static int
gen_is_dir(const char* path)
{
    struct stat info;

    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static void
gen_mkdir(const char* path)
{
#ifdef _WIN32
    _mkdir(path);
#else
    mkdir(path, 0777);
#endif
}

/* Remove a folder the service made (plain files and folders). */
static void
gen_remove_tree(const char* path)
{
#ifdef _WIN32
    char command[GEN_PATH + 64];
    char native[GEN_PATH];

    if( !gen_is_dir(path) )
        return;
    snprintf(native, sizeof(native), "%s", path);
    for( char* p = native; *p; p++ )
        if( *p == '/' )
            *p = '\\';
    snprintf(command, sizeof(command), "cmd /c rd /s /q \"%s\"", native);
    system(command);
#else
    char command[GEN_PATH + 32];

    if( !gen_is_dir(path) )
        return;
    snprintf(command, sizeof(command), "rm -rf '%s'", path);
    if( system(command) != 0 )
        fprintf(stderr, "torirspack: %s was not removed\n", path);
#endif
}

static int
gen_ends_with(
    const char* s,
    const char* tail)
{
    size_t n = strlen(s);
    size_t m = strlen(tail);

    return n >= m && strcmp(s + n - m, tail) == 0;
}

/* The rows of an answer. */
static void
gen_row(
    struct DevStore_Answer* a,
    const char* fmt,
    const char* text)
{
    char line[1400];

    snprintf(line, sizeof(line), fmt, text);
    a->rows = realloc(a->rows, (size_t)(a->row_count + 1) * sizeof(*a->rows));
    assert(a->rows);
    a->rows[a->row_count] = strdup(line);
    assert(a->rows[a->row_count]);
    a->row_count++;
}

/* The request in flight may be cancelled from the reader thread. */
static volatile int g_cancel;

static int
gen_cancelled(
    struct DevStore_Answer* a,
    uint32_t current)
{
    if( !g_cancel )
        return 0;
    a->outcome = DEVSTORE_CANCELLED;
    a->generation = current;
    snprintf(a->message, sizeof(a->message), "cancelled before anything was published: the session is at %u",
             (unsigned)current);
    return 1;
}

static void
gen_build(
    const struct gen_session* g,
    const struct DevStore_Request* req,
    struct DevStore_Answer* a,
    TorirsPack_CommandFn command)
{
    double t0 = gen_now_ms();
    double mark;
    uint32_t current = DevStore_Current(g->session);
    char state[GEN_PATH];
    char out[GEN_PATH + 32];
    char prev[GEN_PATH + 32];
    char scripts[GEN_PATH + 32];
    char probe[GEN_PATH + 96];
    char** trusted = NULL;
    int trusted_count = 0;
    int from_base;
    int trust;
    int rc;

    memset(a, 0, sizeof(*a));
    a->id = req->id;
    a->generation = current;
    if( req->since != current )
    {
        a->outcome = DEVSTORE_FAILED;
        snprintf(a->message, sizeof(a->message), "the changed list is against generation %u, the session is at %u",
                 (unsigned)req->since, (unsigned)current);
        return;
    }
    snprintf(state, sizeof(state), "%s/%s", g->session, DEVSTORE_DIR);
    gen_mkdir(g->session);
    gen_mkdir(state);
    snprintf(state, sizeof(state), "%s/%s/state", g->session, DEVSTORE_DIR);
    gen_mkdir(state);
    snprintf(out, sizeof(out), "%s/out", state);
    snprintf(prev, sizeof(prev), "%s/prev", state);
    snprintf(scripts, sizeof(scripts), "%s/scripts", state);
    snprintf(probe, sizeof(probe), "%s/pack.state", prev);
    from_base = current == DEVSTORE_GEN_NONE || (req->flags & DEVSTORE_REQUEST_FROM_BASE) != 0 ||
                !gen_is_dir(prev);
    {
        FILE* f = fopen(probe, "rb");

        if( f )
            fclose(f);
        else
            from_base = 1;
    }

    /* The list the build trusts: the scripts scope keeps the rs2 files and
     * hands the rest back, unbuilt. */
    trusted = calloc((size_t)req->changed_count + 1, sizeof(char*));
    assert(trusted);
    for( int i = 0; i < req->changed_count; i++ )
    {
        char path[GEN_PATH * 2];

        if( req->scope == DEVSTORE_SCOPE_SCRIPTS && !gen_ends_with(req->changed[i], ".rs2") )
        {
            gen_row(a, "unbuilt %s", req->changed[i]);
            continue;
        }
        snprintf(path, sizeof(path), "%s/%s", g->content, req->changed[i]);
        trusted[trusted_count] = strdup(path);
        assert(trusted[trusted_count]);
        trusted_count++;
    }
    trust = !from_base && (req->flags & DEVSTORE_REQUEST_CATCH_UP) == 0;
    if( trust && trusted_count == 0 )
    {
        a->outcome = DEVSTORE_NO_CHANGE;
        snprintf(a->message, sizeof(a->message), "nothing changed%s: the session stays at generation %u",
                 a->row_count ? " that this scope builds" : "", (unsigned)current);
        free(trusted);
        a->total_ms = (uint32_t)(gen_now_ms() - t0);
        return;
    }
    if( trust )
        cp_prevbuild_trust_changed((const char* const*)trusted, trusted_count);

    /* The pair, following the previous build's. */
    mark = gen_now_ms();
    gen_remove_tree(out);
    {
        char* argv[32];
        int n = 0;

        argv[n++] = (char*)g->self;
        argv[n++] = "submit";
        argv[n++] = "--content";
        argv[n++] = (char*)g->content;
        argv[n++] = "--world";
        argv[n++] = (char*)g->world;
        argv[n++] = "--pair-out";
        argv[n++] = out;
        if( !from_base )
        {
            argv[n++] = "--pair-previous";
            argv[n++] = prev;
        }
        argv[n++] = "--repo";
        argv[n++] = (char*)g->repo;
        argv[n++] = "--cache-base";
        argv[n++] = (char*)g->cache_base;
        argv[n++] = "--session";
        argv[n++] = state;
        argv[n++] = "--scripts";
        argv[n++] = scripts;
        if( g->sscompile[0] )
        {
            argv[n++] = "--sscompile";
            argv[n++] = (char*)g->sscompile;
        }
        if( g->python[0] )
        {
            argv[n++] = "--python";
            argv[n++] = (char*)g->python;
        }
        if( trust )
            argv[n++] = "--trusted";
        argv[n] = NULL;
        rc = TorirsPack_Submit(n, argv, command);
    }
    fflush(stdout);
    cp_prevbuild_trust_changed(NULL, 0);
    for( int i = 0; i < trusted_count; i++ )
        free(trusted[i]);
    free(trusted);
    a->step_ms[DEVSTORE_STEP_CLIENT] = (uint32_t)(gen_now_ms() - mark);
    if( rc != 0 )
    {
        a->outcome = DEVSTORE_FAILED;
        snprintf(a->message, sizeof(a->message),
                 "the world's build failed (its lines are in the service's log); the session stays at %u",
                 (unsigned)current);
        gen_remove_tree(out);
        a->total_ms = (uint32_t)(gen_now_ms() - t0);
        return;
    }
    snprintf(probe, sizeof(probe), "%s/client", out);
    if( !gen_is_dir(probe) )
    {
        /* The build's own check found nothing moved (a catch-up). */
        a->outcome = DEVSTORE_NO_CHANGE;
        snprintf(a->message, sizeof(a->message), "nothing any step reads moved: the session stays at %u",
                 (unsigned)current);
        a->total_ms = (uint32_t)(gen_now_ms() - t0);
        return;
    }
    if( gen_cancelled(a, current) )
    {
        gen_remove_tree(out);
        a->total_ms = (uint32_t)(gen_now_ms() - t0);
        return;
    }

    /* The generation: where the pair moved against the current one. */
    mark = gen_now_ms();
    {
        char why[400] = "";
        struct DevStore_Writer* w =
            DevStore_WriterBegin(g->session, current, g->cache_base, "", why, sizeof(why));
        struct DevStore_Delta delta;
        uint32_t made;

        memset(&delta, 0, sizeof(delta));
        if( !w || !DevStore_WriterTakePair(w, out, &delta, why, sizeof(why)) )
        {
            DevStore_WriterAbort(w);
            DevStore_DeltaFree(&delta);
            a->outcome = DEVSTORE_FAILED;
            snprintf(a->message, sizeof(a->message), "the generation did not write: %s", why);
            a->total_ms = (uint32_t)(gen_now_ms() - t0);
            return;
        }
        made = DevStore_WriterGeneration(w);
        if( delta.client_group_count == 0 && delta.server_group_count == 0 )
        {
            DevStore_WriterAbort(w);
            DevStore_DeltaFree(&delta);
            /* The build is the newest all the same: the next follows it. */
            gen_remove_tree(prev);
            rename(out, prev);
            a->outcome = DEVSTORE_NO_CHANGE;
            snprintf(a->message, sizeof(a->message),
                     "built, and no group of either half differs: the session stays at %u", (unsigned)current);
            a->step_ms[DEVSTORE_STEP_PUBLISH] = (uint32_t)(gen_now_ms() - mark);
            a->total_ms = (uint32_t)(gen_now_ms() - t0);
            return;
        }
        if( gen_cancelled(a, current) )
        {
            DevStore_WriterAbort(w);
            DevStore_DeltaFree(&delta);
            gen_remove_tree(out);
            a->total_ms = (uint32_t)(gen_now_ms() - t0);
            return;
        }
        {
            int client_groups = delta.client_group_count;
            int server_groups = delta.server_group_count;
            int records = delta.client_record_count + delta.server_record_count;
            int scripts_changed = delta.script_count;
            int squares = delta.square_count;
            int spawns = delta.spawn_square_count;
            int restart = delta.restart_count;

            if( !DevStore_WriterCommit(w, &delta, why, sizeof(why)) )
            {
                DevStore_DeltaFree(&delta);
                a->outcome = DEVSTORE_FAILED;
                snprintf(a->message, sizeof(a->message), "the generation did not publish: %s", why);
                a->total_ms = (uint32_t)(gen_now_ms() - t0);
                return;
            }
            DevStore_DeltaFree(&delta);
            a->outcome = DEVSTORE_BUILT;
            a->generation = made;
            a->parent = current;
            snprintf(a->message, sizeof(a->message),
                     "built generation %u on %u: %d client and %d server group(s), %d record(s), %d script(s), "
                     "%d square(s), %d spawn square(s)%s",
                     (unsigned)made, (unsigned)current, client_groups, server_groups, records, scripts_changed,
                     squares, spawns, restart ? "; the world must restart on it" : "");
        }
    }
    gen_remove_tree(prev);
    if( rename(out, prev) != 0 )
        fprintf(stderr, "torirspack: %s did not become %s: the next build starts from the base\n", out, prev);
    a->step_ms[DEVSTORE_STEP_PUBLISH] = (uint32_t)(gen_now_ms() - mark);
    a->total_ms = (uint32_t)(gen_now_ms() - t0);
}

/* The session options; the request's own (gen only) into `req`/`changed`. */
static int
gen_options(
    int argc,
    char** argv,
    struct gen_session* g,
    struct DevStore_Request* req,
    const char** changed)
{
    memset(g, 0, sizeof(*g));
    snprintf(g->self, sizeof(g->self), "%s", argv[0]);
    for( int i = 2; i < argc; i++ )
    {
        const char* v = i + 1 < argc ? argv[i + 1] : NULL;

#define GEN_OPT(flag, field)                                                    \
    if( strcmp(argv[i], flag) == 0 && v )                                       \
    {                                                                           \
        snprintf(g->field, sizeof(g->field), "%s", v);                          \
        i++;                                                                    \
        continue;                                                               \
    }
        GEN_OPT("--repo", repo)
        GEN_OPT("--content", content)
        GEN_OPT("--world", world)
        GEN_OPT("--session", session)
        GEN_OPT("--cache-base", cache_base)
        GEN_OPT("--sscompile", sscompile)
        GEN_OPT("--python", python)
#undef GEN_OPT
        if( strcmp(argv[i], "--floor") == 0 && v )
        {
            g->floor = (uint32_t)strtoul(v, NULL, 10);
            i++;
            continue;
        }
        if( req && strcmp(argv[i], "--scope") == 0 && v )
        {
            req->scope = strcmp(v, "scripts") == 0 ? DEVSTORE_SCOPE_SCRIPTS : DEVSTORE_SCOPE_EVERYTHING;
            i++;
            continue;
        }
        if( req && strcmp(argv[i], "--catch-up") == 0 )
        {
            req->flags |= DEVSTORE_REQUEST_CATCH_UP;
            continue;
        }
        if( req && strcmp(argv[i], "--from-base") == 0 )
        {
            req->flags |= DEVSTORE_REQUEST_FROM_BASE;
            continue;
        }
        if( req && strcmp(argv[i], "--changed") == 0 && v )
        {
            changed[req->changed_count++] = v;
            i++;
            continue;
        }
        fprintf(stderr, "torirspack %s: %s is not an option\n", argv[1], argv[i]);
        return 0;
    }
    if( !g->repo[0] || !g->content[0] || !g->world[0] || !g->session[0] || !g->cache_base[0] )
    {
        fprintf(stderr, "torirspack %s: --repo, --content, --world, --session and --cache-base are required\n",
                argv[1]);
        return 0;
    }
    return 1;
}

static void
gen_print_answer(
    FILE* out,
    const struct DevStore_Answer* a)
{
    size_t size = 0;
    char* text = DevStore_AnswerEncode(a, &size);

    fwrite(text, 1, size, out);
    fflush(out);
    free(text);
}

int
TorirsPack_Gen(
    int argc,
    char** argv,
    TorirsPack_CommandFn command)
{
    struct gen_session g;
    struct DevStore_Request req;
    struct DevStore_Answer a;
    const char** changed = calloc((size_t)argc + 1, sizeof(char*));
    int proto;
    FILE* out;
    int ok;

    assert(changed);
    memset(&req, 0, sizeof(req));
    req.changed = changed;
    if( !gen_options(argc, argv, &g, &req, changed) )
    {
        free(changed);
        return 2;
    }
    req.since = DevStore_Current(g.session);
    /* The answer alone on stdout; the build's lines on stderr. */
    fflush(stdout);
    proto = gen_dup(1);
    gen_dup2(2, 1);
    out = gen_fdopen(proto, "w");
    gen_build(&g, &req, &a, command);
    fflush(stdout);
    gen_print_answer(out, &a);
    ok = a.outcome == DEVSTORE_BUILT || a.outcome == DEVSTORE_NO_CHANGE;
    DevStore_AnswerFree(&a);
    free(changed);
    return ok ? 0 : 1;
}

/* ---- the service ------------------------------------------------------------ */

struct serve_queue
{
    pthread_mutex_t lock;
    pthread_cond_t ready;
    char** blocks;
    int count;
    int capacity;
    int eof;
    uint32_t in_flight;
    int busy;
};

static struct serve_queue g_queue;

static uint32_t
serve_block_id(const char* block)
{
    const char* at = strstr(block, "\nid ");

    return at ? (uint32_t)strtoul(at + 4, NULL, 10) : 0;
}

static void*
serve_reader(void* unused)
{
    char line[4200];
    char* block = NULL;
    size_t size = 0;

    (void)unused;
    while( fgets(line, sizeof(line), stdin) )
    {
        size_t n = strlen(line);

        block = realloc(block, size + n + 1);
        assert(block);
        memcpy(block + size, line, n + 1);
        size += n;
        if( strcmp(line, "end\n") != 0 && strcmp(line, "end\r\n") != 0 && strcmp(line, "end") != 0 )
            continue;
        pthread_mutex_lock(&g_queue.lock);
        if( strncmp(block, DEVSTORE_CANCEL_HEADER, strlen(DEVSTORE_CANCEL_HEADER)) == 0 )
        {
            uint32_t id = serve_block_id(block);

            if( g_queue.busy && g_queue.in_flight == id )
                g_cancel = 1;
            /* A queued request of that id is dropped (answered cancelled). */
            for( int i = 0; i < g_queue.count; i++ )
            {
                if( serve_block_id(g_queue.blocks[i]) == id )
                {
                    char* dropped = malloc(strlen(g_queue.blocks[i]) + 32);

                    assert(dropped);
                    sprintf(dropped, "cancelled %s", g_queue.blocks[i]);
                    free(g_queue.blocks[i]);
                    g_queue.blocks[i] = dropped;
                }
            }
            free(block);
        }
        else
        {
            if( g_queue.count == g_queue.capacity )
            {
                g_queue.capacity = g_queue.capacity ? g_queue.capacity * 2 : 8;
                g_queue.blocks = realloc(g_queue.blocks, (size_t)g_queue.capacity * sizeof(char*));
                assert(g_queue.blocks);
            }
            g_queue.blocks[g_queue.count++] = block;
            pthread_cond_signal(&g_queue.ready);
        }
        pthread_mutex_unlock(&g_queue.lock);
        block = NULL;
        size = 0;
    }
    free(block);
    pthread_mutex_lock(&g_queue.lock);
    g_queue.eof = 1;
    pthread_cond_signal(&g_queue.ready);
    pthread_mutex_unlock(&g_queue.lock);
    return NULL;
}

int
TorirsPack_Serve(
    int argc,
    char** argv,
    TorirsPack_CommandFn command)
{
    struct gen_session g;
    pthread_t reader;
    char stamp[GEN_PATH + 64];
    char why[480];
    int proto;
    FILE* out;

    if( !gen_options(argc, argv, &g, NULL, NULL) )
        return 2;
    /* The tools first: a service older than its sources builds with
     * yesterday's packer (torirspack_devstore.c's stamp). */
    {
        const char* slash = strrchr(argv[0], '/');
        const char* back = strrchr(argv[0], '\\');

        if( back && (!slash || back > slash) )
            slash = back;
        snprintf(stamp, sizeof(stamp), "%.*storirspack.tools.stamp", slash ? (int)(slash - argv[0] + 1) : 0,
                 argv[0]);
        if( TorirsPack_ToolsFresh(stamp, why, sizeof(why)) != 0 )
        {
            printf("tools stale: %s\n", why);
            fflush(stdout);
            return 3;
        }
    }
    fflush(stdout);
    proto = gen_dup(1);
    gen_dup2(2, 1);
    out = gen_fdopen(proto, "w");
    pthread_mutex_init(&g_queue.lock, NULL);
    pthread_cond_init(&g_queue.ready, NULL);
    pthread_create(&reader, NULL, serve_reader, NULL);
    fprintf(stderr, "torirspack serve: %s, world %s, at generation %u\n", g.session, g.world,
            (unsigned)DevStore_Current(g.session));
    for( ;; )
    {
        char* block;
        struct DevStore_Request req;
        struct DevStore_Answer a;
        void* storage = NULL;
        int cancelled;

        pthread_mutex_lock(&g_queue.lock);
        while( g_queue.count == 0 && !g_queue.eof )
            pthread_cond_wait(&g_queue.ready, &g_queue.lock);
        if( g_queue.count == 0 )
        {
            pthread_mutex_unlock(&g_queue.lock);
            break;
        }
        block = g_queue.blocks[0];
        memmove(g_queue.blocks, g_queue.blocks + 1, (size_t)(g_queue.count - 1) * sizeof(char*));
        g_queue.count--;
        cancelled = strncmp(block, "cancelled ", 10) == 0;
        g_queue.busy = !cancelled;
        g_queue.in_flight = serve_block_id(block);
        g_cancel = 0;
        pthread_mutex_unlock(&g_queue.lock);

        memset(&a, 0, sizeof(a));
        if( !DevStore_RequestDecode(cancelled ? block + 10 : block, strlen(cancelled ? block + 10 : block), &req,
                                    &storage, why, sizeof(why)) )
        {
            a.id = serve_block_id(block);
            a.outcome = DEVSTORE_FAILED;
            a.generation = DevStore_Current(g.session);
            snprintf(a.message, sizeof(a.message), "the request does not read: %s", why);
        }
        else if( cancelled )
        {
            a.id = req.id;
            a.outcome = DEVSTORE_CANCELLED;
            a.generation = DevStore_Current(g.session);
            snprintf(a.message, sizeof(a.message), "cancelled before it began");
        }
        else
            gen_build(&g, &req, &a, command);
        fflush(stdout);
        pthread_mutex_lock(&g_queue.lock);
        g_queue.busy = 0;
        pthread_mutex_unlock(&g_queue.lock);
        gen_print_answer(out, &a);
        DevStore_AnswerFree(&a);
        free(storage);
        free(block);
    }
    pthread_join(reader, NULL);
    return 0;
}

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
#include "mem/torirs_mem.h"
#include "rscache_alloc.h"
#include "torirspack_gen.h"
#include "torirspack_devstore.h"
#include "torirspack_submit.h"

#include "../devstore/devstore_write.h"

#include "cp_organize.h"
#include "cp_prevbuild.h"

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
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
    /* `serve`: the build keeps its hand-offs in this process (resident). */
    int resident;
};

/* ---- the service's journal ------------------------------------------------------
 *
 * The service keeps what a build hands the next one in memory and writes it
 * beside the state (state/cur, its generation and packer in state/cur/
 * snapshot) every GEN_SNAPSHOT_EVERY builds and at its close. In between,
 * state/journal says what moved: before each build, `gen <n>` (the generation
 * it would publish) and a `path <p>` line per listed file, flushed to disk. A
 * service started on a session whose state is an older generation's (the
 * last one was killed) cannot follow it -- the records and units say what
 * that generation held, and an edit made and undone since is invisible to
 * any list -- so its first build reads everything, and says what the journal
 * names was lost.
 */
#define GEN_SNAPSHOT_EVERY 16

static struct
{
    int builds_since_snapshot;
    /* The state on disk is not the current generation's. */
    int stale;
    /* The paths the journal names since the snapshot (content-relative). */
    char** pending;
    int pending_count;
} g_journal;

static void
gen_pending_add(const char* path)
{
    for( int i = 0; i < g_journal.pending_count; i++ )
    {
        if( strcmp(g_journal.pending[i], path) == 0 )
            return;
    }
    g_journal.pending = ToriMem_Realloc(
        ToriMem_ServerContent(), g_journal.pending, (size_t)(g_journal.pending_count + 1) * sizeof(char*));
    assert(g_journal.pending);
    g_journal.pending[g_journal.pending_count] = ToriMem_Strdup(ToriMem_ServerContent(), path);
    assert(g_journal.pending[g_journal.pending_count]);
    g_journal.pending_count++;
}

static void
gen_pending_clear(void)
{
    for( int i = 0; i < g_journal.pending_count; i++ )
        ToriMem_Free(ToriMem_ServerContent(), g_journal.pending[i]);
    ToriMem_Free(ToriMem_ServerContent(), g_journal.pending);
    g_journal.pending = NULL;
    g_journal.pending_count = 0;
}

static uint32_t
gen_snapshot_generation(const char* state)
{
    char path[GEN_PATH + 64];
    FILE* f;
    unsigned value = 0;

    snprintf(path, sizeof(path), "%s/cur/snapshot", state);
    f = fopen(path, "rb");
    if( !f )
        return DEVSTORE_GEN_NONE;
    if( fscanf(f, "%u", &value) != 1 )
        value = 0;
    fclose(f);
    return (uint32_t)value;
}

/* At the service's start: the journal's paths after the snapshot. */
static void
gen_journal_recover(
    const char* state,
    uint32_t current)
{
    char path[GEN_PATH + 64];
    char line[GEN_PATH * 2 + 32];
    uint32_t snapshot = gen_snapshot_generation(state);
    uint32_t at = DEVSTORE_GEN_NONE;
    FILE* f;

    gen_pending_clear();
    /* The state on disk is an older generation's (the service was killed
     * after it): a build cannot follow it (its records and units say what
     * that generation held, and the current one differs in ways its list
     * cannot show: an edit made and undone since). The first build reads
     * everything; the journal says what was lost. */
    g_journal.stale = current != DEVSTORE_GEN_NONE && snapshot != current;
    snprintf(path, sizeof(path), "%s/journal", state);
    f = fopen(path, "rb");
    if( !f )
        return;
    while( fgets(line, sizeof(line), f) )
    {
        line[strcspn(line, "\r\n")] = '\0';
        if( strncmp(line, "gen ", 4) == 0 )
            at = (uint32_t)strtoul(line + 4, NULL, 10);
        else if( strncmp(line, "path ", 5) == 0 && at > snapshot && at <= current )
            gen_pending_add(line + 5);
    }
    fclose(f);
    if( g_journal.stale )
        fprintf(stderr, "torirspack serve: the state was written at generation %u, the session is at %u (the "
                        "service stopped without writing it; the journal names %d file(s) since): the first "
                        "build reads everything\n",
                (unsigned)snapshot, (unsigned)current, g_journal.pending_count);
    gen_pending_clear();
}

/* Before a build: what it would publish, on disk before anything else. */
static void
gen_journal_intent(
    const char* state,
    uint32_t generation,
    const struct DevStore_Request* req)
{
    char path[GEN_PATH + 64];
    FILE* f;

    snprintf(path, sizeof(path), "%s/journal", state);
    f = fopen(path, "ab");
    if( !f )
        return;
    fprintf(f, "gen %u\n", (unsigned)generation);
    for( int i = 0; i < req->changed_count; i++ )
        fprintf(f, "path %s\n", req->changed[i]);
    fflush(f);
#ifdef _WIN32
    _commit(_fileno(f));
#else
    fsync(fileno(f));
#endif
    fclose(f);
}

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

/* Remove a folder the service made (plain files and folders). No child
 * process: one would share serve's stdin pipe (torirspack_submit.c's
 * submit_run says why that hangs on Windows). A link or junction inside is
 * removed, never followed. */
static void
gen_remove_tree(const char* path)
{
#ifdef _WIN32
    char pattern[GEN_PATH];
    WIN32_FIND_DATAA found;
    HANDLE find;

    if( !gen_is_dir(path) )
        return;
    snprintf(pattern, sizeof(pattern), "%s/*", path);
    find = FindFirstFileA(pattern, &found);
    if( find != INVALID_HANDLE_VALUE )
    {
        do
        {
            char child[GEN_PATH];

            if( strcmp(found.cFileName, ".") == 0 || strcmp(found.cFileName, "..") == 0 )
                continue;
            snprintf(child, sizeof(child), "%s/%s", path, found.cFileName);
            if( found.dwFileAttributes & FILE_ATTRIBUTE_READONLY )
                SetFileAttributesA(child, found.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
            if( (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                !(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) )
                gen_remove_tree(child);
            else if( found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY )
                RemoveDirectoryA(child);
            else
                DeleteFileA(child);
        } while( FindNextFileA(find, &found) );
        FindClose(find);
    }
    if( !RemoveDirectoryA(path) )
        fprintf(stderr, "torirspack: %s was not removed\n", path);
#else
    char command[GEN_PATH + 32];

    if( !gen_is_dir(path) )
        return;
    snprintf(command, sizeof(command), "rm -rf '%s' </dev/null 1>&2", path);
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
    a->rows = ToriMem_Realloc(ToriMem_ServerContent(), a->rows, (size_t)(a->row_count + 1) * sizeof(*a->rows));
    assert(a->rows);
    a->rows[a->row_count] = ToriMem_Strdup(ToriMem_ServerContent(), line);
    assert(a->rows[a->row_count]);
    a->row_count++;
}

/* The service's answers' stream, for the progress lines (NULL: no service). */
static FILE* g_progress;

void
TorirsPack_Progress(
    const char* fmt,
    ...)
{
    char text[1200];
    va_list args;

    if( !g_progress )
        return;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    for( char* p = text; *p; p++ )
    {
        if( *p == '\n' || *p == '\r' )
            *p = ' ';
    }
    fprintf(g_progress, "line %s\n", text);
    fflush(g_progress);
}

/* The packer that wrote the state: its executable's size and mtime. A
 * service started on another (the tools were built again) follows nothing
 * the old one kept: its first build reads everything. */
static void
gen_packer_identity(
    const char* self,
    char* out,
    size_t out_size)
{
    struct stat info;

    if( stat(self, &info) != 0 )
        snprintf(out, out_size, "none");
    else
        snprintf(out, out_size, "%lld %lld", (long long)info.st_size, (long long)info.st_mtime);
}

static int g_packer_changed;

/* The request in flight may be cancelled from the reader thread; the build
 * asks before it publishes (TorirsPack_GenCancelled). */
static volatile int g_cancel;
static int g_cancel_seen;

/* ---- what the current generation was built from, by content --------------------
 *
 * state/listed.tsv: `<fnv64 of the bytes> <path>` for files trusted builds
 * listed. A request whose every listed file holds those bytes again changes
 * nothing: answered at once, no build; a listed file that holds them is not
 * built.
 *
 * Every line is a claim about the CURRENT generation only: "it was built
 * from this file holding these bytes". So:
 *   - a trusted build that publishes a generation rewrites the lines of the
 *     files it listed, with their bytes as they were before the build read
 *     them (a save during the build is then never claimed); the other lines
 *     hold for the new generation too, as the trusted list says nothing
 *     else moved;
 *   - a trusted build that publishes nothing (failed, cancelled, or no
 *     group differs) records nothing;
 *   - any build that is not trusted (catch-up, from the base, after the
 *     packer moved, after a kill) read files no line was written for, and
 *     may have built from bytes other than a line names (a file reverted
 *     outside the editor between sessions): the file is removed before it
 *     starts, whatever its outcome. */

static int
gen_content_hash(
    const char* path,
    uint64_t* out)
{
    FILE* f = fopen(path, "rb");
    uint8_t buffer[1 << 16];
    uint64_t h = 1469598103934665603ull;
    size_t n;

    if( !f )
        return 0;
    while( (n = fread(buffer, 1, sizeof(buffer), f)) > 0 )
        for( size_t i = 0; i < n; i++ )
            h = (h ^ buffer[i]) * 1099511628211ull;
    fclose(f);
    *out = h;
    return 1;
}

static int
gen_listed_recorded(
    const char* index,
    const char* path,
    uint64_t* out)
{
    FILE* f = fopen(index, "rb");
    char line[GEN_PATH * 2 + 32];
    int found = 0;

    if( !f )
        return 0;
    while( !found && fgets(line, sizeof(line), f) )
    {
        unsigned long long h;
        int consumed = 0;

        line[strcspn(line, "\r\n")] = '\0';
        if( sscanf(line, "%llx %n", &h, &consumed) == 1 && consumed > 0 && strcmp(line + consumed, path) == 0 )
        {
            *out = (uint64_t)h;
            found = 1;
        }
    }
    fclose(f);
    return found;
}

/* 1 when every listed file holds the bytes the current generation read. */
static int
gen_listed_same(
    const char* index,
    char** paths,
    int count)
{
    for( int i = 0; i < count; i++ )
    {
        uint64_t before;
        uint64_t now;

        if( !gen_listed_recorded(index, paths[i], &before) || !gen_content_hash(paths[i], &now) || now != before )
            return 0;
    }
    return count > 0;
}

static void
gen_listed_record(
    const char* index,
    char** paths,
    const uint64_t* hashes,
    const int* hashed,
    int count)
{
    char fresh[GEN_PATH + 160];
    char line[GEN_PATH * 2 + 32];
    FILE* in;
    FILE* out;

    snprintf(fresh, sizeof(fresh), "%s.new", index);
    out = fopen(fresh, "wb");
    if( !out )
        return;
    in = fopen(index, "rb");
    while( in && fgets(line, sizeof(line), in) )
    {
        char* space = strchr(line, ' ');
        int listed = 0;

        line[strcspn(line, "\r\n")] = '\0';
        for( int i = 0; space && i < count && !listed; i++ )
            listed = strcmp(space + 1, paths[i]) == 0;
        if( !listed )
            fprintf(out, "%s\n", line);
    }
    if( in )
        fclose(in);
    /* A listed file that was not there (removed) claims nothing. */
    for( int i = 0; i < count; i++ )
    {
        if( hashed[i] )
            fprintf(out, "%016llx %s\n", (unsigned long long)hashes[i], paths[i]);
    }
    fclose(out);
    remove(index);
    rename(fresh, index);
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
    uint32_t after;
    char state[GEN_PATH + 32];
    char next[GEN_PATH + 64];
    char cur[GEN_PATH + 64];
    char scripts[GEN_PATH + 64];
    char probe[GEN_PATH + 128];
    char listed[GEN_PATH + 64];
    char** trusted = NULL;
    int trusted_count = 0;
    uint64_t* hashes = NULL;
    int* hashed = NULL;
    int from_base;
    int trust;
    int snapshot;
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
    gen_mkdir(g->session);
    snprintf(state, sizeof(state), "%s/%s", g->session, DEVSTORE_DIR);
    gen_mkdir(state);
    snprintf(state, sizeof(state), "%s/%s/state", g->session, DEVSTORE_DIR);
    gen_mkdir(state);
    /* state/cur: the previous build's state (pack.state and its companions);
     * state/next: this build's, and its scratch halves. */
    snprintf(next, sizeof(next), "%s/next", state);
    snprintf(cur, sizeof(cur), "%s/cur", state);
    snprintf(scripts, sizeof(scripts), "%s/scripts", state);
    snprintf(probe, sizeof(probe), "%s/pack.state", cur);
    from_base = current == DEVSTORE_GEN_NONE || (req->flags & DEVSTORE_REQUEST_FROM_BASE) != 0;
    if( g->resident && g_packer_changed && !from_base )
    {
        TorirsPack_Progress("the packer changed since the last build: this build reads everything");
        from_base = 1;
    }
    if( g->resident && g_journal.stale && !from_base )
    {
        TorirsPack_Progress("the service stopped without writing its state: this build reads everything");
        from_base = 1;
    }
    {
        FILE* f = fopen(probe, "rb");

        if( f )
            fclose(f);
        else
            from_base = 1;
    }

    /* The list the build trusts: the scripts scope keeps the rs2 files and
     * hands the rest back, unbuilt. */
    trusted = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)req->changed_count + 1, sizeof(char*));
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
        /* A save's temporary file is no content (the save renames it). */
        if( gen_ends_with(req->changed[i], ".tmp") )
        {
            fprintf(stderr, "torirspack serve: %s ignored: a save's temporary file\n", req->changed[i]);
            continue;
        }
        /* A file listed again with the bytes the current generation was
         * built from (a watcher's late echo of a save) costs nothing. */
        if( !from_base && (req->flags & DEVSTORE_REQUEST_CATCH_UP) == 0 )
        {
            char listed_index[GEN_PATH + 64];
            uint64_t before;
            uint64_t now;

            snprintf(listed_index, sizeof(listed_index), "%s/listed.tsv", state);
            if( gen_listed_recorded(listed_index, path, &before) && gen_content_hash(path, &now) && now == before )
            {
                fprintf(stderr, "torirspack serve: %s holds the bytes generation %u was built from: not built\n",
                        req->changed[i], (unsigned)current);
                continue;
            }
        }
        trusted[trusted_count] = ToriMem_Strdup(ToriMem_ServerContent(), path);
        assert(trusted[trusted_count]);
        trusted_count++;
    }
    trust = !from_base && (req->flags & DEVSTORE_REQUEST_CATCH_UP) == 0;
    snprintf(listed, sizeof(listed), "%s/listed.tsv", state);
    /* An untrusted build leaves no claim behind (above). */
    if( !trust )
        remove(listed);
    if( trust && gen_listed_same(listed, trusted, trusted_count) )
    {
        a->outcome = DEVSTORE_NO_CHANGE;
        snprintf(a->message, sizeof(a->message),
                 "the listed files hold the bytes generation %u was built from: nothing to build", (unsigned)current);
        for( int i = 0; i < trusted_count; i++ )
            ToriMem_Free(ToriMem_ServerContent(), trusted[i]);
        ToriMem_Free(ToriMem_ServerContent(), trusted);
        a->total_ms = (uint32_t)(gen_now_ms() - t0);
        return;
    }
    if( trust && trusted_count == 0 )
    {
        a->outcome = DEVSTORE_NO_CHANGE;
        snprintf(a->message, sizeof(a->message), "nothing changed%s: the session stays at generation %u",
                 a->row_count ? " that this scope builds" : "", (unsigned)current);
        ToriMem_Free(ToriMem_ServerContent(), trusted);
        a->total_ms = (uint32_t)(gen_now_ms() - t0);
        return;
    }
    if( trust )
    {
        cp_prevbuild_trust_changed((const char* const*)trusted, trusted_count);
        /* The listed files' bytes before the build reads them: what a
         * published generation is claimed to be built from. */
        hashes = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)trusted_count + 1, sizeof(*hashes));
        hashed = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)trusted_count + 1, sizeof(*hashed));
        assert(hashes);
        assert(hashed);
        for( int i = 0; i < trusted_count; i++ )
            hashed[i] = gen_content_hash(trusted[i], &hashes[i]);
    }
    g_cancel_seen = 0;
    cp_client_crcs_refusal_clear();

    if( from_base )
        TorirsPack_Progress("generation %u: a build from the base (every group: a minute or more)",
                            (unsigned)current + 1);
    else
        TorirsPack_Progress("generation %u: building %d listed file(s)", (unsigned)current + 1, trusted_count);
    /* Scripts, the generators, the build: it publishes the generation. */
    mark = gen_now_ms();
    gen_remove_tree(next);
    snapshot = !g->resident || from_base || g_journal.builds_since_snapshot + 1 >= GEN_SNAPSHOT_EVERY;
    if( g->resident )
        gen_journal_intent(state, current + 1, req);
    {
        char* argv[38];
        char seed[GEN_PATH + 64];
        int n = 0;

        argv[n++] = (char*)g->self;
        argv[n++] = "submit";
        argv[n++] = "--content";
        argv[n++] = (char*)g->content;
        argv[n++] = "--world";
        argv[n++] = (char*)g->world;
        argv[n++] = "--pair-out";
        argv[n++] = next;
        if( !from_base )
        {
            argv[n++] = "--pair-previous";
            argv[n++] = cur;
        }
        /* The session's first generation: the repository's pure pair of the
         * world, when it is a whole seed (torirspack_seed.h); a later build
         * from the base (the packer changed, a forced one) reads everything. */
        if( current == DEVSTORE_GEN_NONE )
        {
            snprintf(seed, sizeof(seed), "%s/build/servcache/%s", g->repo, g->world);
            argv[n++] = "--seed";
            argv[n++] = seed;
        }
        argv[n++] = "--repo";
        argv[n++] = (char*)g->repo;
        argv[n++] = "--cache-base";
        argv[n++] = (char*)g->cache_base;
        argv[n++] = "--session";
        argv[n++] = state;
        argv[n++] = "--scripts";
        argv[n++] = scripts;
        argv[n++] = "--generation";
        argv[n++] = (char*)g->session;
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
        if( g->resident )
            argv[n++] = "--resident";
        if( g->resident && snapshot )
            argv[n++] = "--snapshot";
        argv[n] = NULL;
        rc = TorirsPack_Submit(n, argv, command);
    }
    fflush(stdout);
    cp_prevbuild_trust_changed(NULL, 0);
    a->step_ms[DEVSTORE_STEP_CLIENT] = (uint32_t)(gen_now_ms() - mark);
    after = DevStore_Current(g->session);
    /* What the generation now current was built from: only a trusted build
     * that published one says (above). */
    if( trust && rc == 0 && after != current )
        gen_listed_record(listed, trusted, hashes, hashed, trusted_count);
    /* Published but failed after: the listed files' old lines no longer hold
     * for the generation now current, and their new bytes are not vouched. */
    else if( trust && after != current )
        remove(listed);
    for( int i = 0; i < trusted_count; i++ )
        ToriMem_Free(ToriMem_ServerContent(), trusted[i]);
    ToriMem_Free(ToriMem_ServerContent(), trusted);
    ToriMem_Free(ToriMem_ServerContent(), hashes);
    ToriMem_Free(ToriMem_ServerContent(), hashed);
    if( rc != 0 && after == current )
    {
        a->outcome = g_cancel_seen ? DEVSTORE_CANCELLED : DEVSTORE_FAILED;
        /* A labelled revision's refused client group: its one sentence (which
         * record, which key, what to do) is the answer, not "see the log". */
        if( !g_cancel_seen && cp_client_crcs_refusal()[0] )
            snprintf(a->message, sizeof(a->message), "%s; the session stays at %u", cp_client_crcs_refusal(),
                     (unsigned)current);
        else
            snprintf(a->message, sizeof(a->message),
                     g_cancel_seen ? "cancelled before anything was published: the session stays at %u"
                                   : "the world's build failed (its lines are in the service's log); the session stays at %u",
                     (unsigned)current);
        gen_remove_tree(next);
        a->total_ms = (uint32_t)(gen_now_ms() - t0);
        return;
    }

    /* A published generation's build state becomes the one the next build
     * follows; one that published nothing is dropped (its memo names a
     * generation that was never made). The scratch halves are not kept. The
     * service's build keeps its state in memory: only its ids (pack.state)
     * move, and the rest when it was a snapshot. */
    mark = gen_now_ms();
    snprintf(probe, sizeof(probe), "%s/pack.state", next);
    if( rc == 0 )
    {
        g_packer_changed = 0;
        g_journal.stale = 0;
    }
    if( g->resident && after != current && !snapshot )
    {
        char kept[GEN_PATH + 96];

        snprintf(kept, sizeof(kept), "%s/pack.state", cur);
        remove(kept);
        if( rename(probe, kept) != 0 )
            fprintf(stderr, "torirspack: %s did not become %s\n", probe, kept);
        g_journal.builds_since_snapshot++;
    }
    if( after == current || (g->resident && !snapshot) )
        gen_remove_tree(next);
    {
        FILE* f = fopen(probe, "rb");

        if( f )
        {
            char half[GEN_PATH + 96];

            fclose(f);
            snprintf(half, sizeof(half), "%s/client", next);
            gen_remove_tree(half);
            snprintf(half, sizeof(half), "%s/server", next);
            gen_remove_tree(half);
            gen_remove_tree(cur);
            if( rename(next, cur) != 0 )
                fprintf(stderr, "torirspack: %s did not become %s: the next build starts from the base\n", next,
                        cur);
            else if( g->resident )
            {
                char path[GEN_PATH + 96];
                FILE* f;

                snprintf(path, sizeof(path), "%s/snapshot", cur);
                f = fopen(path, "wb");
                if( f )
                {
                    char packer[128];

                    gen_packer_identity(g->self, packer, sizeof(packer));
                    fprintf(f, "%u\n%s\n", (unsigned)after, packer);
                    fclose(f);
                }
                snprintf(path, sizeof(path), "%s/journal", state);
                remove(path);
                g_journal.builds_since_snapshot = 0;
                TorirsPack_SubmitCompilerSave();
            }
        }
    }
    if( after == current )
    {
        a->outcome = DEVSTORE_NO_CHANGE;
        snprintf(a->message, sizeof(a->message), "nothing either half holds moved: the session stays at %u",
                 (unsigned)current);
        a->step_ms[DEVSTORE_STEP_PUBLISH] = (uint32_t)(gen_now_ms() - mark);
        a->total_ms = (uint32_t)(gen_now_ms() - t0);
        return;
    }
    {
        struct DevStore_Delta delta;
        char why[400] = "";

        a->outcome = DEVSTORE_BUILT;
        a->generation = after;
        a->parent = current;
        if( DevStore_DeltaLoad(g->session, after, &delta, why, sizeof(why)) )
        {
            snprintf(a->message, sizeof(a->message),
                     "built generation %u on %u: %d client and %d server group(s), %d record(s), %d script(s), "
                     "%d square(s), %d spawn square(s)%s",
                     (unsigned)after, (unsigned)current, delta.client_group_count, delta.server_group_count,
                     delta.client_record_count + delta.server_record_count, delta.script_count, delta.square_count,
                     delta.spawn_square_count, delta.restart_count ? "; the world must restart on it" : "");
            DevStore_DeltaFree(&delta);
        }
        else
            snprintf(a->message, sizeof(a->message), "built generation %u on %u (its delta: %s)", (unsigned)after,
                     (unsigned)current, why);
    }
    a->step_ms[DEVSTORE_STEP_PUBLISH] = (uint32_t)(gen_now_ms() - mark);
    a->total_ms = (uint32_t)(gen_now_ms() - t0);
}

int
TorirsPack_GenCancelled(void)
{
    if( g_cancel )
        g_cancel_seen = 1;
    return g_cancel;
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
    ToriMem_Free(ToriMem_ServerContent(), text);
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
    const char** changed = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)argc + 1, sizeof(char*));
    int proto;
    FILE* out;
    int ok;

    assert(changed);
    memset(&req, 0, sizeof(req));
    req.changed = changed;
    if( !gen_options(argc, argv, &g, &req, changed) )
    {
        ToriMem_Free(ToriMem_ServerContent(), changed);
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
    ToriMem_Free(ToriMem_ServerContent(), changed);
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

        block = ToriMem_Realloc(ToriMem_ServerContent(), block, size + n + 1);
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
                    char* dropped = ToriMem_Alloc(ToriMem_ServerContent(), strlen(g_queue.blocks[i]) + 32);

                    assert(dropped);
                    sprintf(dropped, "cancelled %s", g_queue.blocks[i]);
                    ToriMem_Free(ToriMem_ServerContent(), g_queue.blocks[i]);
                    g_queue.blocks[i] = dropped;
                }
            }
            ToriMem_Free(ToriMem_ServerContent(), block);
        }
        else
        {
            if( g_queue.count == g_queue.capacity )
            {
                g_queue.capacity = g_queue.capacity ? g_queue.capacity * 2 : 8;
                g_queue.blocks = ToriMem_Realloc(
                    ToriMem_ServerContent(), g_queue.blocks, (size_t)g_queue.capacity * sizeof(char*));
                assert(g_queue.blocks);
            }
            g_queue.blocks[g_queue.count++] = block;
            pthread_cond_signal(&g_queue.ready);
        }
        pthread_mutex_unlock(&g_queue.lock);
        block = NULL;
        size = 0;
    }
    ToriMem_Free(ToriMem_ServerContent(), block);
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
    g.resident = 1;
    g_progress = out;
    {
        char state[GEN_PATH + 32];

        snprintf(state, sizeof(state), "%s/%s/state", g.session, DEVSTORE_DIR);
        gen_journal_recover(state, DevStore_Current(g.session));
        /* The state on disk was written by another packer: not followed. */
        {
            char path[GEN_PATH + 64];
            char line[256] = "";
            char packer[128];
            FILE* f;

            snprintf(path, sizeof(path), "%s/cur/snapshot", state);
            f = fopen(path, "rb");
            if( f )
            {
                if( !fgets(line, sizeof(line), f) || !fgets(line, sizeof(line), f) )
                    line[0] = '\0';
                fclose(f);
                line[strcspn(line, "\r\n")] = '\0';
                gen_packer_identity(g.self, packer, sizeof(packer));
                g_packer_changed =
                    DevStore_Current(g.session) != DEVSTORE_GEN_NONE && line[0] && strcmp(line, packer) != 0;
                if( g_packer_changed )
                    fprintf(stderr, "torirspack serve: the packer changed since the state was written: the first "
                                    "build reads everything\n");
            }
        }
        /* The script compiler, opened now on its saved state (not by the
         * first Submit that edits a script). */
        {
            char scripts[GEN_PATH + 64];
            char sscompile[GEN_PATH + 32];
            double t0 = gen_now_ms();

            gen_mkdir(g.session);
            snprintf(scripts, sizeof(scripts), "%s/%s", g.session, DEVSTORE_DIR);
            gen_mkdir(scripts);
            gen_mkdir(state);
            snprintf(scripts, sizeof(scripts), "%s/scripts", state);
            if( g.sscompile[0] )
                snprintf(sscompile, sizeof(sscompile), "%s", g.sscompile);
            else
            {
                const char* slash = strrchr(g.self, '/');
                const char* back = strrchr(g.self, '\\');

                if( back && (!slash || back > slash) )
                    slash = back;
#ifdef _WIN32
                snprintf(sscompile, sizeof(sscompile), "%.*ssscompile.exe", slash ? (int)(slash - g.self + 1) : 0,
                         g.self);
#else
                snprintf(sscompile, sizeof(sscompile), "%.*ssscompile", slash ? (int)(slash - g.self + 1) : 0,
                         g.self);
#endif
            }
            if( TorirsPack_SubmitCompilerOpen(g.content, g.world, scripts, sscompile, g.self) )
                fprintf(stderr, "torirspack serve: the script compiler is open (%.0f ms)\n", gen_now_ms() - t0);
        }
    }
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
        ToriMem_Free(ToriMem_ServerContent(), storage);
        ToriMem_Free(ToriMem_ServerContent(), block);
    }
    pthread_join(reader, NULL);
    /* The kept state, written for the next service on this session: it
     * follows this one's last build instead of reading everything. */
    if( g_journal.builds_since_snapshot > 0 )
    {
        char state[GEN_PATH + 64];
        char path[GEN_PATH + 96];
        uint32_t current = DevStore_Current(g.session);

        snprintf(state, sizeof(state), "%s/%s/state/cur/pack.state", g.session, DEVSTORE_DIR);
        if( TorirsPack_ResidentSnapshot(state, current) )
        {
            FILE* f;
            char packer[128];

            snprintf(path, sizeof(path), "%s/%s/state/cur/snapshot", g.session, DEVSTORE_DIR);
            f = fopen(path, "wb");
            if( f )
            {
                gen_packer_identity(g.self, packer, sizeof(packer));
                fprintf(f, "%u\n%s\n", (unsigned)current, packer);
                fclose(f);
            }
            snprintf(path, sizeof(path), "%s/%s/state/journal", g.session, DEVSTORE_DIR);
            remove(path);
            fprintf(stderr, "torirspack serve: the state written at generation %u\n", (unsigned)current);
        }
        else
            fprintf(stderr, "torirspack serve: the state did not write: the next service reads everything\n");
    }
    TorirsPack_SubmitCompilerClose(1);
    return 0;
}

/* ---- the verifier ------------------------------------------------------------ *
 *
 * The generation against the same content built from nothing: a full exact
 * build into a scratch folder (no previous build, no trusted list), the
 * generation materialized beside it, every cache file compared byte for byte,
 * and where a half differs, its groups one by one for the rows. The verdict
 * goes to gen/<n>/verify (devstore.h). It assumes the content tree holds no
 * change the generation was not built from: the editor server starts it when
 * its changed set is empty, and drops a verdict a later Submit overtook.
 */

#include "archive.h"
#include "dat2disk.h"
#include "dat2overlay.h"
#include "reference_table.h"

static int
verify_same_file(
    const char* a,
    const char* b)
{
    FILE* fa = fopen(a, "rb");
    FILE* fb = fopen(b, "rb");
    int same = fa && fb;
    char ba[1 << 16];
    char bb[1 << 16];

    while( same )
    {
        size_t na = fread(ba, 1, sizeof(ba), fa);
        size_t nb = fread(bb, 1, sizeof(bb), fb);

        if( na != nb || memcmp(ba, bb, na) != 0 )
            same = 0;
        if( na == 0 )
            break;
    }
    if( fa )
        fclose(fa);
    if( fb )
        fclose(fb);
    return same;
}

/* Rows for the groups of `half` that differ between two packed caches. */
static int
verify_group_rows(
    const char* half,
    const char* expected_dir,
    const char* actual_dir,
    FILE* out,
    int rows)
{
    struct RSCache_Dat2Disk* e = RSCache_Dat2DiskOpenPlainReadOnly(expected_dir);
    struct RSCache_Dat2Disk* a = RSCache_Dat2DiskOpenPlainReadOnly(actual_dir);
    int more = 0;

    for( int t = 0; e && a && t < RSCACHE_DAT2_DISK_TABLE_CAPACITY; t++ )
    {
        struct RSCache_ReferenceTable* et = RSCache_Dat2DiskReferenceTable(e, t);
        struct RSCache_ReferenceTable* at = RSCache_Dat2DiskReferenceTable(a, t);
        int n = et ? et->id_count : 0;

        if( !et && !at )
            continue;
        if( !et || !at )
        {
            if( rows < 64 )
                fprintf(out, "row %s idx%d is %s\n", half, t, et ? "missing from the generation" : "extra in the generation");
            else
                more++;
            rows++;
            continue;
        }
        /* The index's reference table itself (versions, name hashes, sizes:
         * what no group's bytes show, and what the master index's CRC
         * covers). The client's: a server table lists the carried `inputs`
         * group (above), whose entry is not compared. */
        if( strcmp(half, "client") == 0 )
        {
            uint8_t* x = NULL;
            uint8_t* y = NULL;
            int xs = 0;
            int ys = 0;
            int differs;

            e->store.get(e->store.user, RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID, t, &x, &xs);
            differs = a->store.get(a->store.user, RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID, t, &y, &ys) != 1 ||
                      xs != ys || memcmp(x, y, (size_t)xs) != 0;
            RSCACHE_FREE(x);
            RSCACHE_FREE(y);
            if( differs )
            {
                if( rows < 64 )
                    fprintf(out, "row %s idx%d reference table differs\n", half, t);
                else
                    more++;
                rows++;
            }
        }
        for( int k = 0; k < n; k++ )
        {
            int id = et->ids[k];
            uint8_t* x = NULL;
            uint8_t* y = NULL;
            int xs = 0;
            int ys = 0;
            int differs;

            /* A generation's `inputs` group is no freshness record and is
             * carried, not walked (devstore.h): not compared. */
            if( t == 32 && (et->flags & RSCACHE_REFTABLE_FLAG_IDENTIFIERS) )
            {
                char inputs[] = "inputs";

                if( RSCache_ReferenceTableIdentifier(et, id) == RSCache_ArchiveNameHashDat2(inputs) )
                    continue;
            }
            e->store.get(e->store.user, t, id, &x, &xs);
            if( a->store.get(a->store.user, t, id, &y, &ys) != 1 )
                differs = 1;
            else
                differs = xs != ys || memcmp(x, y, (size_t)xs) != 0;
            RSCACHE_FREE(x);
            RSCACHE_FREE(y);
            if( !differs )
                continue;
            if( rows < 64 )
                fprintf(out, "row %s idx%d group %d differs\n", half, t, id);
            else
                more++;
            rows++;
        }
    }
    RSCache_Dat2DiskFree(e);
    RSCache_Dat2DiskFree(a);
    (void)more;
    return rows;
}

int
TorirsPack_Verify(
    int argc,
    char** argv,
    TorirsPack_CommandFn command)
{
    struct gen_session g;
    struct DevStore_Request req;
    const char* changed[1];
    char verify[GEN_PATH + 64];
    char pair[GEN_PATH + 96];
    char mat[GEN_PATH + 96];
    char vstate[GEN_PATH + 96];
    char vscripts[GEN_PATH + 96];
    char gen_dir[GEN_PATH + 64];
    char tmp[GEN_PATH + 128];
    char final_path[GEN_PATH + 128];
    char why[512] = "";
    double t0 = gen_now_ms();
    uint32_t generation;
    const char* verdict = "ok";
    int rows = 0;
    int rc;
    FILE* out;
    char* rows_text = NULL;
    size_t rows_size = 0;
    FILE* rows_out;

    memset(&req, 0, sizeof(req));
    req.changed = changed;
    {
        /* --generation <n> is the verifier's own option; the rest the
         * service's. */
        int n = 0;
        char** rest = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)argc + 1, sizeof(char*));

        assert(rest);
        generation = DEVSTORE_GEN_NONE;
        for( int i = 0; i < argc; i++ )
        {
            if( i >= 2 && strcmp(argv[i], "--generation") == 0 && i + 1 < argc )
            {
                generation = (uint32_t)strtoul(argv[++i], NULL, 10);
                continue;
            }
            rest[n++] = argv[i];
        }
        rc = gen_options(n, rest, &g, NULL, NULL);
        ToriMem_Free(ToriMem_ServerContent(), rest);
        if( !rc )
            return 2;
    }
    if( generation == DEVSTORE_GEN_NONE )
        generation = DevStore_Current(g.session);
    if( generation == DEVSTORE_GEN_NONE )
    {
        fprintf(stderr, "torirspack verify: %s has no generation\n", g.session);
        return 2;
    }
    snprintf(verify, sizeof(verify), "%s/%s/verify", g.session, DEVSTORE_DIR);
    gen_remove_tree(verify);
    gen_mkdir(verify);
    snprintf(pair, sizeof(pair), "%s/pair", verify);
    snprintf(mat, sizeof(mat), "%s/mat", verify);
    snprintf(vstate, sizeof(vstate), "%s/state", verify);
    snprintf(vscripts, sizeof(vscripts), "%s/scripts", verify);
    gen_mkdir(vstate);
    gen_mkdir(mat);
    {
        char rows_path[GEN_PATH + 96];

        snprintf(rows_path, sizeof(rows_path), "%s/rows.txt", verify);
        rows_out = fopen(rows_path, "w+b");
        assert(rows_out);
    }

    /* 1. The content from nothing. */
    {
        char* sub[24];
        int n = 0;

        sub[n++] = g.self;
        sub[n++] = "submit";
        sub[n++] = "--content";
        sub[n++] = g.content;
        sub[n++] = "--world";
        sub[n++] = g.world;
        sub[n++] = "--pair-out";
        sub[n++] = pair;
        sub[n++] = "--repo";
        sub[n++] = g.repo;
        sub[n++] = "--cache-base";
        sub[n++] = g.cache_base;
        sub[n++] = "--session";
        sub[n++] = vstate;
        sub[n++] = "--scripts";
        sub[n++] = vscripts;
        if( g.sscompile[0] )
        {
            sub[n++] = "--sscompile";
            sub[n++] = g.sscompile;
        }
        if( g.python[0] )
        {
            sub[n++] = "--python";
            sub[n++] = g.python;
        }
        sub[n] = NULL;
        rc = TorirsPack_Submit(n, sub, command);
    }
    fflush(stdout);
    if( rc != 0 )
    {
        verdict = "failed";
        fprintf(rows_out, "row the from-nothing build failed (see the verifier's log)\n");
        rows = 1;
    }

    /* 2. The generation, materialized; 3. compared. */
    for( int k = 0; rc == 0 && k < 2; k++ )
    {
        const char* half = k == 0 ? "client" : "server";
        char half_dir[GEN_PATH + 64];
        char expected[GEN_PATH + 128];
        char actual[GEN_PATH + 128];
        static const char* const files[] = { "main_file_cache.dat2", "main_file_cache.idx255", NULL };
        int half_differs = 0;

        DevStore_HalfDir(g.session, generation, (enum DevStore_Half)k, half_dir, sizeof(half_dir));
        snprintf(expected, sizeof(expected), "%s/%s", pair, half);
        snprintf(actual, sizeof(actual), "%s/%s", mat, half);
        gen_mkdir(actual);
        if( !DevStore_Materialize(half_dir, actual, why, sizeof(why)) )
        {
            verdict = "failed";
            fprintf(rows_out, "row the generation's %s half does not materialize: %s\n", half, why);
            rows++;
            break;
        }
        for( int f = 0; files[f]; f++ )
        {
            char x[GEN_PATH + 200];
            char y[GEN_PATH + 200];

            snprintf(x, sizeof(x), "%s/%s", expected, files[f]);
            snprintf(y, sizeof(y), "%s/%s", actual, files[f]);
            if( !verify_same_file(x, y) )
                half_differs = 1;
        }
        for( int t = 0; !half_differs && t < RSCACHE_DAT2_DISK_TABLE_CAPACITY; t++ )
        {
            char x[GEN_PATH + 200];
            char y[GEN_PATH + 200];
            FILE* probe;

            snprintf(x, sizeof(x), "%s/main_file_cache.idx%d", expected, t);
            snprintf(y, sizeof(y), "%s/main_file_cache.idx%d", actual, t);
            probe = fopen(x, "rb");
            if( probe )
            {
                fclose(probe);
                if( !verify_same_file(x, y) )
                    half_differs = 1;
            }
            else if( (probe = fopen(y, "rb")) != NULL )
            {
                fclose(probe);
                half_differs = 1;
            }
        }
        if( half_differs )
        {
            int before = rows;

            rows = verify_group_rows(half, expected, actual, rows_out, rows);
            /* Every group the same but the carried `inputs`: the files differ
             * by where that group's bytes sit, and the generation holds the
             * content. */
            if( rows > before )
                verdict = "mismatch";
        }
    }
    if( rows > 64 )
        fprintf(rows_out, "row ... and %d more\n", rows - 64);
    fflush(rows_out);
    {
        long size = ftell(rows_out);

        rows_text = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)(size > 0 ? size : 0) + 1, 1);
        assert(rows_text);
        if( size > 0 && fseek(rows_out, 0, SEEK_SET) == 0 )
            rows_size = fread(rows_text, 1, (size_t)size, rows_out);
        rows_text[rows_size] = '\0';
    }
    fclose(rows_out);

    /* The verdict, beside the generation (never inside its halves). */
    DevStore_GenDir(g.session, generation, gen_dir, sizeof(gen_dir));
    snprintf(tmp, sizeof(tmp), "%s/%s.tmp", gen_dir, DEVSTORE_VERIFY_FILE);
    snprintf(final_path, sizeof(final_path), "%s/%s", gen_dir, DEVSTORE_VERIFY_FILE);
    out = fopen(tmp, "wb");
    if( out )
    {
        fprintf(out, "%s\ngeneration %u\nverdict %s\nms %u\n%send\n", DEVSTORE_VERIFY_HEADER, (unsigned)generation,
                verdict, (unsigned)(gen_now_ms() - t0), rows_text ? rows_text : "");
        fclose(out);
        remove(final_path);
        rename(tmp, final_path);
    }
    printf("torirspack verify: generation %u: %s (%d row(s), %.0f ms)\n", (unsigned)generation, verdict, rows,
           gen_now_ms() - t0);
    if( rows_text )
        fputs(rows_text, stdout);
    ToriMem_Free(ToriMem_ServerContent(), rows_text);
    gen_remove_tree(verify);
    return strcmp(verdict, "ok") == 0 ? 0 : 1;
}

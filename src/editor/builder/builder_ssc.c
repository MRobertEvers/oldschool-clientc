#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "builder_ssc.h"

#include "mem/torirs_mem.h"
#include "rscache_nameids.h"
#include "rscache_packsources.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A filesystem and processes: every desktop. sscompile starts through the
 * spawner the host hands in (Builder_SscSetSpawner; platform/launch_sessions.h:
 * posix_spawn on Linux and macOS, CreateProcess on Windows). */
#if defined(__EMSCRIPTEN__)
#define BUILDER_SSC_NATIVE 0
#else
#define BUILDER_SSC_NATIVE 1
#include "platform/launch_sessions.h"
#include <dirent.h>
#include <limits.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef _WIN32
#include <direct.h>
#include <sys/utime.h>
#include <windows.h>
#define ssc_mkdir(path) _mkdir(path)
#else
#include <utime.h>
#define ssc_mkdir(path) mkdir(path, 0755)
extern char** environ;
#endif
#endif

#if BUILDER_SSC_NATIVE
/* Who starts sscompile; NULL: Builder_SscRun answers NOT_RUN. */
static const struct LaunchSessions_Spawner* g_ssc_spawner;

/** POSIX realpath; on Windows '/' separators (the callers join with '/'). */
static char*
ssc_realpath(
    const char* path,
    char* resolved)
{
#ifdef _WIN32
    if( GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES )
        return NULL;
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
#endif

void
Builder_SscSetSpawner(const struct LaunchSessions_Spawner* spawner)
{
#if BUILDER_SSC_NATIVE
    g_ssc_spawner = spawner;
#else
    (void)spawner;
#endif
}

static int
copy_path(
    char* out,
    size_t out_size,
    const char* text)
{
    int written = snprintf(out, out_size, "%s", text);
    return written >= 0 && (size_t)written < out_size;
}

/* ---- the parser (portable) ----------------------------------------------- */

static int
contains(
    const char* text,
    size_t length,
    const char* needle)
{
    size_t needle_length = strlen(needle);

    for( size_t i = 0; i + needle_length <= length; i++ )
    {
        if( memcmp(text + i, needle, needle_length) == 0 )
            return 1;
    }
    return 0;
}

void
Builder_SscParseOutput(
    const char* stage,
    const char* output,
    size_t length,
    struct Builder_SscResult* result)
{
    const char* at = output;
    const char* end = output + length;
    size_t stage_length;

    assert(stage);
    assert(output || length == 0);
    assert(result);

    stage_length = strlen(stage);
    while( at < end )
    {
        const char* line_end = memchr(at, '\n', (size_t)(end - at));
        const char* line;
        size_t line_length;
        const char* colon;

        if( !line_end )
            line_end = end;
        line = at;
        line_length = (size_t)(line_end - at);
        at = line_end < end ? line_end + 1 : end;

        if( line_length > 11 && memcmp(line, "sscompile: ", 11) == 0 )
        {
            /* "sscompile: 3184 compiled, ..." is the summary; anything else
             * with that prefix is a note or a located warning. */
            if( contains(line, line_length, " compiled, ") )
            {
                size_t copy = line_length - 11 < sizeof(result->summary) - 1
                                  ? line_length - 11
                                  : sizeof(result->summary) - 1;
                memcpy(result->summary, line + 11, copy);
                result->summary[copy] = '\0';
                continue;
            }
            line += 11;
            line_length -= 11;
        }

        /* <file>:<line>: <message> */
        colon = memchr(line, ':', line_length);
        while( colon )
        {
            const char* digits = colon + 1;
            const char* after = digits;
            while( after < line + line_length && *after >= '0' && *after <= '9' )
                after++;
            if( after > digits && after + 1 < line + line_length && after[0] == ':' && after[1] == ' ' )
            {
                struct Builder_SscDiag* diag;
                const char* file = line;
                size_t file_length = (size_t)(colon - line);
                const char* message = after + 2;
                size_t message_length = (size_t)(line + line_length - message);

                if( result->diag_count >= BUILDER_SSC_DIAGS_MAX )
                {
                    result->diags_dropped++;
                    break;
                }
                diag = &result->diags[result->diag_count++];
                memset(diag, 0, sizeof(*diag));
                if( file_length > stage_length && memcmp(file, stage, stage_length) == 0
                    && file[stage_length] == '/' )
                {
                    file += stage_length + 1;
                    file_length -= stage_length + 1;
                }
                if( file_length >= sizeof(diag->file) )
                    file_length = sizeof(diag->file) - 1;
                memcpy(diag->file, file, file_length);
                diag->line = atoi(digits);
                if( message_length >= 9 && memcmp(message, "warning: ", 9) == 0 )
                {
                    diag->warning = 1;
                    message += 9;
                    message_length -= 9;
                }
                if( message_length >= sizeof(diag->message) )
                    message_length = sizeof(diag->message) - 1;
                memcpy(diag->message, message, message_length);
                break;
            }
            colon = memchr(colon + 1, ':', (size_t)(line + line_length - colon - 1));
        }
    }
}

void
Builder_SscFormatDiag(
    const struct Builder_SscDiag* diag,
    char* out,
    size_t out_size)
{
    assert(diag);
    assert(out);
    assert(out_size > 0);
    snprintf(out, out_size, "%s:%d: %s%s", diag->file, diag->line, diag->warning ? "warning: " : "", diag->message);
}

void
Builder_SscFormatSummary(
    const struct Builder_SscResult* result,
    char* out,
    size_t out_size)
{
    int errors = 0;
    int warnings = 0;

    assert(result);
    assert(out);
    assert(out_size > 0);
    for( int i = 0; i < result->diag_count; i++ )
    {
        errors += !result->diags[i].warning;
        warnings += result->diags[i].warning;
    }
    if( result->status == BUILDER_SSC_OK && errors == 0 )
        snprintf(out, out_size, "check: ok, %.1f s", result->seconds);
    else if( result->status == BUILDER_SSC_OK || result->status == BUILDER_SSC_FAILED )
        snprintf(out, out_size, "check: %d error(s), %d warning(s), %.1f s", errors + result->diags_dropped, warnings,
            result->seconds);
    else
        snprintf(out, out_size, "check: sscompile could not run (%s)",
            result->status == BUILDER_SSC_UNSUPPORTED ? "not on this platform" : "no binary or stage");
}

int
Builder_SscTakeLine(
    struct Builder_SscResult* result,
    const char* line)
{
    int errors = 0;
    int warnings = 0;
    double seconds = 0.0;
    int const before = result->diag_count;

    assert(result);
    assert(line);
    if( strncmp(line, "check: ", 7) == 0 )
    {
        const char* rest = line + 7;
        if( sscanf(rest, "ok, %lf s", &seconds) == 1 )
        {
            result->status = BUILDER_SSC_OK;
            result->seconds = seconds;
        }
        else if( sscanf(rest, "%d error(s), %d warning(s), %lf s", &errors, &warnings, &seconds) == 3 )
        {
            result->status = errors ? BUILDER_SSC_FAILED : BUILDER_SSC_OK;
            result->seconds = seconds;
        }
        else if( strncmp(rest, "sscompile could not run", 23) == 0 )
            result->status = strstr(rest, "platform") ? BUILDER_SSC_UNSUPPORTED : BUILDER_SSC_NOT_RUN;
        else
            return 0;
        snprintf(result->summary, sizeof(result->summary), "%s", rest);
        return 2;
    }
    Builder_SscParseOutput("", line, strlen(line), result);
    return result->diag_count > before;
}

int
Builder_SscErrorsFor(
    const struct Builder_SscResult* result,
    const char* rel_path)
{
    int count = 0;

    assert(result);
    assert(rel_path);
    for( int i = 0; i < result->diag_count; i++ )
    {
        if( !result->diags[i].warning && strcmp(result->diags[i].file, rel_path) == 0 )
            count++;
    }
    return count;
}

#if BUILDER_SSC_NATIVE

/* ---- paths --------------------------------------------------------------- */

/** realpath() of `path`, or of its longest existing ancestor with the rest
 *  appended -- what the path WILL be once created. */
static int
resolve_future(
    const char* path,
    char* out,
    size_t out_size)
{
    char probe[PATH_MAX];
    char resolved[PATH_MAX];
    size_t cut;

    if( !copy_path(probe, sizeof(probe), path) )
        return 0;
    cut = strlen(probe);
    for( ;; )
    {
        if( ssc_realpath(probe, resolved) )
        {
            int written = snprintf(out, out_size, "%s%s", resolved, path + cut);
            return written >= 0 && (size_t)written < out_size;
        }
        while( cut > 0 && probe[cut - 1] != '/' )
            cut--;
        if( cut == 0 )
        {
            /* Relative with no existing part: resolve against the cwd. */
            if( !getcwd(resolved, sizeof(resolved)) )
                return 0;
            {
                int written = snprintf(out, out_size, "%s/%s", resolved, path);
                return written >= 0 && (size_t)written < out_size;
            }
        }
        cut--;
        probe[cut] = '\0';
        if( cut == 0 )
        {
            probe[0] = '/';
            probe[1] = '\0';
            cut = 1;
            if( ssc_realpath(probe, resolved) )
            {
                int written = snprintf(out, out_size, "%s", path);
                return written >= 0 && (size_t)written < out_size;
            }
            return 0;
        }
    }
}

static int
path_inside(
    const char* path,
    const char* root)
{
    size_t length = strlen(root);
    return strncmp(path, root, length) == 0 && (path[length] == '/' || path[length] == '\0');
}

static int
make_dirs(const char* path)
{
    char dir[PATH_MAX];
    size_t length;

    if( !copy_path(dir, sizeof(dir), path) )
        return 0;
    length = strlen(dir);
    for( size_t i = 1; i <= length; i++ )
    {
        if( dir[i] == '/' || dir[i] == '\0' )
        {
            char saved = dir[i];
            dir[i] = '\0';
            if( ssc_mkdir(dir) != 0 && errno != EEXIST )
                return 0;
            dir[i] = saved;
        }
    }
    return 1;
}

static int
make_parent_dirs(const char* file_path)
{
    char dir[PATH_MAX];
    char* slash;

    if( !copy_path(dir, sizeof(dir), file_path) )
        return 0;
    slash = strrchr(dir, '/');
    if( !slash )
        return 1;
    *slash = '\0';
    return make_dirs(dir);
}

int
Builder_SscInit(
    struct Builder_Ssc* ssc,
    const char* sscompile,
    const char* content_root,
    const char* work_dir)
{
    char content_real[PATH_MAX];
    char work_real[PATH_MAX];

    assert(ssc);
    assert(sscompile);
    assert(content_root);
    assert(work_dir);

    memset(ssc, 0, sizeof(*ssc));
    if( !ssc_realpath(content_root, content_real) )
        return 0;
    if( !resolve_future(work_dir, work_real, sizeof(work_real)) )
        return 0;
    /* The one rule this module exists to keep: nothing it writes is in the
     * content tree (MAPED_IMPLEMENTATION.md section 0). */
    if( path_inside(work_real, content_real) || path_inside(content_real, work_real) )
        return 0;
    if( !copy_path(ssc->sscompile, sizeof(ssc->sscompile), sscompile)
        || !copy_path(ssc->content_root, sizeof(ssc->content_root), content_real)
        || !copy_path(ssc->work_dir, sizeof(ssc->work_dir), work_real) )
        return 0;
    if( snprintf(ssc->stage, sizeof(ssc->stage), "%s/scripts", work_real) >= (int)sizeof(ssc->stage)
        || snprintf(ssc->out, sizeof(ssc->out), "%s/out", work_real) >= (int)sizeof(ssc->out) )
        return 0;
    /* The tree's own revision is checked as a world is: exactly what its
     * lists name (pack/<rev>/script.packsources and the record lists beside
     * it), against its name tables, pack/<rev>/ and configs/<rev>/ (meta.ini's
     * rev_name). A world's check replaces it (Builder_SscSetWorld). Nothing
     * is walked: until the records were organized the revision's check was
     * sscompile's walk of server/scripts, which read the varbit bases from
     * the export configs/<rev>/all.varbit. */
    {
        char pack[PATH_MAX];
        char configs[PATH_MAX];
        const char* packs[2] = { pack, configs };
        const char* rev;

        if( !RSCache_TreePackDir(ssc->content_root, pack, sizeof(pack))
            || !RSCache_TreeConfigsDir(ssc->content_root, configs, sizeof(configs)) )
            return 0;
        rev = strrchr(pack, '/');
        rev = rev ? rev + 1 : pack;
        if( !Builder_SscSetWorld(ssc, rev, packs, 2) )
            return 0;
    }
    return 1;
}

/* ---- staging ------------------------------------------------------------- */

static int
is_put(
    const struct Builder_Ssc* ssc,
    const char* rel)
{
    for( int i = 0; i < ssc->put_count; i++ )
    {
        if( strcmp(ssc->puts[i], rel) == 0 )
            return 1;
    }
    return 0;
}

static int
copy_file(
    const char* from,
    const char* to,
    const struct stat* info)
{
    FILE* in = fopen(from, "rb");
    FILE* out;
    char buffer[65536];
    size_t got;
    int ok = 1;
    struct utimbuf stamp;

    if( !in )
        return 0;
    if( !make_parent_dirs(to) )
    {
        fclose(in);
        return 0;
    }
    out = fopen(to, "wb");
    if( !out )
    {
        fclose(in);
        return 0;
    }
    while( (got = fread(buffer, 1, sizeof(buffer), in)) > 0 )
    {
        if( fwrite(buffer, 1, got, out) != got )
        {
            ok = 0;
            break;
        }
    }
    fclose(in);
    if( fclose(out) != 0 )
        ok = 0;
    /* The copy carries the source's mtime, so the next stage can tell an
     * unchanged file by size and mtime alone. */
    stamp.actime = info->st_atime;
    stamp.modtime = info->st_mtime;
    utime(to, &stamp);
    return ok;
}

int
Builder_SscSetWorld(
    struct Builder_Ssc* ssc,
    const char* world,
    const char* const* packs,
    int pack_count)
{
    char sources[PATH_MAX];
    char root[PATH_MAX];
    char stage[PATH_MAX];
    char out[PATH_MAX];
    struct stat info;

    assert(ssc);
    assert(world);
    assert(world[0]);
    assert(packs);
    assert(pack_count > 0);
    assert(pack_count <= BUILDER_SSC_PACKS_MAX);
    assert(!ssc->staged);
    assert(ssc->work_dir[0]);

    /* A world's name is a folder name; anything else would put the stage
     * outside the work dir. */
    if( strchr(world, '/') || strchr(world, '\\') || world[0] == '.' || strlen(world) >= sizeof(ssc->world) )
        return 0;
    if( snprintf(sources, sizeof(sources), "%s/pack/%s/script.packsources", ssc->content_root, world)
            >= (int)sizeof(sources)
        || snprintf(root, sizeof(root), "%s/world_%s", ssc->work_dir, world) >= (int)sizeof(root)
        || snprintf(stage, sizeof(stage), "%s/server/scripts", root) >= (int)sizeof(stage)
        || snprintf(out, sizeof(out), "%s/out", root) >= (int)sizeof(out) )
        return 0;
    if( stat(sources, &info) != 0 || !S_ISREG(info.st_mode) )
        return 0;
    for( int i = 0; i < pack_count; i++ )
    {
        assert(packs[i]);
        if( !copy_path(ssc->packs[i], sizeof(ssc->packs[i]), packs[i]) )
            return 0;
    }
    if( !copy_path(ssc->sources, sizeof(ssc->sources), sources)
        || !copy_path(ssc->world_root, sizeof(ssc->world_root), root)
        || !copy_path(ssc->stage, sizeof(ssc->stage), stage) || !copy_path(ssc->out, sizeof(ssc->out), out) )
        return 0;
    snprintf(ssc->world, sizeof(ssc->world), "%s", world);
    ssc->pack_count = pack_count;
    return 1;
}

/* One of a world's lists staged under its root: every file it names, at the
 * same path from the world root as from the content root, so the compiler
 * reads each line the build reads (under --content-root <world root>) and an
 * unsaved script put over the stage in its place. A listed file the tree no
 * longer has goes from the stage too: the build would not find it either.
 * A list that does not read stages nothing; the compiler says why it does not
 * read. */
static void
stage_list(
    struct Builder_Ssc* ssc,
    const char* list,
    const char* const* tails,
    int tail_count)
{
    struct RSCache_PackSources sources;
    char why[512];

    if( !RSCache_PackSourcesRead(list, tails, tail_count, &sources, why, sizeof(why)) )
        return;
    for( int i = 0; i < sources.count; i++ )
    {
        const char* rel = sources.paths[i];
        char source[PATH_MAX];
        char target[PATH_MAX];
        struct stat info;
        struct stat staged;

        if( strncmp(rel, "server/scripts/", 15) == 0 && is_put(ssc, rel + 15) )
            continue;
        if( snprintf(source, sizeof(source), "%s/%s", ssc->content_root, rel) >= (int)sizeof(source)
            || snprintf(target, sizeof(target), "%s/%s", ssc->world_root, rel) >= (int)sizeof(target) )
            continue;
        if( stat(source, &info) != 0 || !S_ISREG(info.st_mode) )
        {
            if( unlink(target) == 0 )
                ssc->last_dropped++;
            continue;
        }
        if( stat(target, &staged) == 0 && staged.st_size == info.st_size && staged.st_mtime == info.st_mtime )
        {
            ssc->last_kept++;
            continue;
        }
        if( copy_file(source, target, &info) )
            ssc->last_copied++;
    }
    RSCache_PackSourcesFree(&sources);
}

int
Builder_SscStage(struct Builder_Ssc* ssc)
{
    /* Exactly the files the world's lists name (the script list and the
     * three record lists the compiler reads beside it: the dbtable columns,
     * the varps' whole-write declarations, the varbits' bases), nothing
     * walked. Until 2026-12-14 a world's stage was the walk of
     * server/scripts, and the dbtable files dbtable.packsources names from
     * configs/ were not under the world root: no column resolved and every
     * Check failed. */
    static const char* const script_tails[] = { ".rs2", ".constant" };
    static const char* const dbtable_tails[] = { ".dbtable" };
    static const char* const varp_tails[] = { ".varp" };
    static const char* const varbit_tails[] = { ".varbit" };
    char list[PATH_MAX];
    const char* slash;
    int dir_length;

    assert(ssc);
    assert(ssc->stage[0]);
    assert(ssc->world[0]);

    ssc->last_copied = 0;
    ssc->last_dropped = 0;
    ssc->last_kept = 0;
    if( !make_dirs(ssc->stage) || !make_dirs(ssc->out) )
        return 0;
    slash = strrchr(ssc->sources, '/');
    dir_length = slash ? (int)(slash - ssc->sources) : 0;
    stage_list(ssc, ssc->sources, script_tails, 2);
    snprintf(list, sizeof(list), "%.*s/dbtable.packsources", dir_length, ssc->sources);
    stage_list(ssc, list, dbtable_tails, 1);
    snprintf(list, sizeof(list), "%.*s/varp.packsources", dir_length, ssc->sources);
    stage_list(ssc, list, varp_tails, 1);
    snprintf(list, sizeof(list), "%.*s/varbit.packsources", dir_length, ssc->sources);
    stage_list(ssc, list, varbit_tails, 1);
    ssc->staged = 1;
    return 1;
}

/* The lists the compiler reads, under <world root>/pack/<world>/: the four
 * the stage was made from, the script list with a line for each unsaved
 * script put over the stage that it does not name yet (a builder's new file
 * is listed when it is saved; until then the check compiles it all the
 * same). Into `out`: the script list's path. */
static int
stage_lists(
    struct Builder_Ssc* ssc,
    char* out,
    size_t out_size)
{
    static const char* const names[] = { "script", "dbtable", "varp", "varbit" };
    static const char* const script_tails[] = { ".rs2", ".constant" };
    const char* slash = strrchr(ssc->sources, '/');
    int const dir_length = slash ? (int)(slash - ssc->sources) : 0;
    char dir[PATH_MAX];

    if( snprintf(dir, sizeof(dir), "%s/pack/%s", ssc->world_root, ssc->world) >= (int)sizeof(dir)
        || snprintf(out, out_size, "%s/script.packsources", dir) >= (int)out_size || !make_dirs(dir) )
        return 0;
    for( size_t n = 0; n < sizeof(names) / sizeof(names[0]); n++ )
    {
        char from[PATH_MAX];
        char to[PATH_MAX];
        struct stat info;
        FILE* file;

        snprintf(from, sizeof(from), "%.*s/%s.packsources", dir_length, ssc->sources, names[n]);
        snprintf(to, sizeof(to), "%s/%s.packsources", dir, names[n]);
        if( stat(from, &info) != 0 )
        {
            /* No such list: none staged either (the compiler says so). */
            unlink(to);
            continue;
        }
        if( !copy_file(from, to, &info) )
            return 0;
        if( n != 0 || ssc->put_count == 0 )
            continue;
        {
            struct RSCache_PackSources listed;
            char why[512];

            if( !RSCache_PackSourcesRead(from, script_tails, 2, &listed, why, sizeof(why)) )
                continue;
            file = fopen(to, "ab");
            if( !file )
            {
                RSCache_PackSourcesFree(&listed);
                return 0;
            }
            fputs("\n// unsaved scripts the check compiles (builder_ssc.c stage_lists)\n", file);
            for( int p = 0; p < ssc->put_count; p++ )
            {
                const char* put = ssc->puts[p];
                size_t length = strlen(put);
                int named = 0;
                char line[300];

                if( !(length > 4 && strcmp(put + length - 4, ".rs2") == 0)
                    && !(length > 9 && strcmp(put + length - 9, ".constant") == 0) )
                    continue;
                snprintf(line, sizeof(line), "server/scripts/%s", put);
                for( int i = 0; i < listed.count && !named; i++ )
                    named = strcmp(listed.paths[i], line) == 0;
                if( !named )
                    fprintf(file, "%s\n", line);
            }
            RSCache_PackSourcesFree(&listed);
            if( fclose(file) != 0 )
                return 0;
        }
    }
    return 1;
}

int
Builder_SscPut(
    struct Builder_Ssc* ssc,
    const char* rel_path,
    const char* text,
    size_t length)
{
    char target[PATH_MAX];
    FILE* file;
    int ok;

    assert(ssc);
    assert(rel_path);
    assert(text || length == 0);

    if( rel_path[0] == '\0' || rel_path[0] == '/' || strstr(rel_path, "..") || strlen(rel_path) >= 256 )
        return 0;
    if( snprintf(target, sizeof(target), "%s/%s", ssc->stage, rel_path) >= (int)sizeof(target) )
        return 0;
    if( !make_parent_dirs(target) )
        return 0;
    file = fopen(target, "wb");
    if( !file )
        return 0;
    ok = length == 0 || fwrite(text, 1, length, file) == length;
    if( fclose(file) != 0 )
        ok = 0;
    if( ok && !is_put(ssc, rel_path) && ssc->put_count < BUILDER_SSC_PUTS_MAX )
        copy_path(ssc->puts[ssc->put_count++], sizeof(ssc->puts[0]), rel_path);
    return ok;
}

static double
now_seconds(void)
{
#ifdef _WIN32
    LARGE_INTEGER frequency;
    LARGE_INTEGER counter;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart / (double)frequency.QuadPart;
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
#endif
}

enum Builder_SscStatus
Builder_SscRun(
    struct Builder_Ssc* ssc,
    enum Builder_SscMode mode,
    struct Builder_SscResult* result)
{
    char sources[PATH_MAX];
    char* argv[16 + 2 * BUILDER_SSC_PACKS_MAX];
    int argc = 0;
    int pid = 0;
    int group = 0;
    int exit_code = -1;
    int signal_number = 0;
    double start;
    FILE* log;

    assert(ssc);
    assert(result);
    assert(ssc->stage[0]);

    memset(result, 0, sizeof(*result));
    result->status = BUILDER_SSC_NOT_RUN;
    if( !g_ssc_spawner )
        return result->status;
#ifdef _WIN32
    if( access(ssc->sscompile, F_OK) != 0 ) /* Windows has no execute bit */
#else
    if( access(ssc->sscompile, X_OK) != 0 )
#endif
        return result->status;
    if( !ssc->staged && !Builder_SscStage(ssc) )
        return result->status;
    snprintf(result->log_path, sizeof(result->log_path), "%s/sscompile.log", ssc->work_dir);
    /* A world (the tree's revision is one, Builder_SscInit): exactly its
     * lists, read under the world root (whose server/scripts is the stage),
     * its name tables as the caller gave them, and the interfaces of the real
     * tree (the world root has none). */
    if( !stage_lists(ssc, sources, sizeof(sources)) )
        return result->status;
    argv[argc++] = ssc->sscompile;
    argv[argc++] = "--sources";
    argv[argc++] = sources;
    argv[argc++] = "--out";
    argv[argc++] = ssc->out;
    argv[argc++] = "--content-root";
    argv[argc++] = ssc->world_root;
    argv[argc++] = "--component-root";
    argv[argc++] = ssc->content_root;
    for( int i = 0; i < ssc->pack_count; i++ )
    {
        argv[argc++] = "--pack";
        argv[argc++] = ssc->packs[i];
    }
    if( mode == BUILDER_SSC_DRY_RUN )
        argv[argc++] = "--dry-run";
    argv[argc] = NULL;
    start = now_seconds();
    if( g_ssc_spawner->spawn(g_ssc_spawner->context, argv, environ, result->log_path, 0, &pid, &group) != 0 )
        return result->status;
    g_ssc_spawner->reap_child(g_ssc_spawner->context, pid, 1, &exit_code, &signal_number);
    result->seconds = now_seconds() - start;
    result->exit_code = signal_number ? -1 : exit_code;
    result->status = result->exit_code == 0 ? BUILDER_SSC_OK : BUILDER_SSC_FAILED;

    log = fopen(result->log_path, "rb");
    if( log )
    {
        long size;
        char* text;

        fseek(log, 0, SEEK_END);
        size = ftell(log);
        fseek(log, 0, SEEK_SET);
        if( size > 0 )
        {
            text = ToriMem_Alloc(ToriMem_Editor(), (size_t)size + 1);
            assert(text);
            size = (long)fread(text, 1, (size_t)size, log);
            text[size] = '\0';
            Builder_SscParseOutput(ssc->stage, text, (size_t)size, result);
            ToriMem_Free(ToriMem_Editor(), text);
        }
        fclose(log);
    }
    return result->status;
}

#else /* !BUILDER_SSC_NATIVE */

int
Builder_SscInit(
    struct Builder_Ssc* ssc,
    const char* sscompile,
    const char* content_root,
    const char* work_dir)
{
    assert(ssc);
    assert(sscompile);
    assert(content_root);
    assert(work_dir);
    memset(ssc, 0, sizeof(*ssc));
    return 0;
}

int
Builder_SscSetWorld(
    struct Builder_Ssc* ssc,
    const char* world,
    const char* const* packs,
    int pack_count)
{
    assert(ssc);
    assert(world);
    assert(packs);
    (void)pack_count;
    return 0;
}

int
Builder_SscStage(struct Builder_Ssc* ssc)
{
    assert(ssc);
    return 0;
}

int
Builder_SscPut(
    struct Builder_Ssc* ssc,
    const char* rel_path,
    const char* text,
    size_t length)
{
    assert(ssc);
    assert(rel_path);
    assert(text || length == 0);
    return 0;
}

enum Builder_SscStatus
Builder_SscRun(
    struct Builder_Ssc* ssc,
    enum Builder_SscMode mode,
    struct Builder_SscResult* result)
{
    assert(ssc);
    assert(result);
    (void)mode;
    memset(result, 0, sizeof(*result));
    result->status = BUILDER_SSC_UNSUPPORTED;
    return result->status;
}

#endif

/*
 * The resident compiler (ssc_service.h): after any sequence of builds, the
 * handle's scripts and manifest equal, script for script and byte for byte,
 * what sscompile writes on the same tree with the same history, and every
 * script equals what `sscompile --full` compiles from the handle's saved
 * state (same_as_reference). Each step edits a small tree under $TMPDIR,
 * builds, and compares:
 *
 *   open from nothing; a proc body; a proc signature other units call (they
 *   compile too, and say why); a constant another unit reads (the symbol
 *   table reloads); a deleted script and a deleted file; a new file (the
 *   units after it move); a renamed script and its caller in one request; a
 *   syntax error (the handle is exactly as before) and then its fix; a
 *   signature change that breaks a caller, then both fixed; a build of
 *   nothing; a file changed behind the handle's back, found by a catch-up;
 *   a path the compiler does not read. Every result is also published as
 *   the generation's scripts-manifest groups (devstore_scripts.h), which must
 *   join to the manifest at every step and read back through devstore.h.
 *
 * `--bench <content> <world> <state dir> <unit rel> [<signature rel> <proc>]`
 * times an open of a real world and one-unit requests on it (bench mode
 * edits the files it is given and puts them back).
 *
 *   make -C src test-ssc-service
 */
#include "mem/torirs_mem.h"
#include "rscache_alloc.h"
#include "ssc_build.h"
#include "ssc_service.h"
#include "devstore/devstore_scripts.h"

#include "archive.h"
#include "checksum.h"
#include "dat2disk.h"
#include "reference_table.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <utime.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define make_dir(p) _mkdir(p)
#else
#include <sys/time.h>
#include <unistd.h>
#define make_dir(p) mkdir((p), 0755)
#endif

static int g_checks;
static int g_failures;

#define CHECK(cond)                                                                                         \
    do                                                                                                      \
    {                                                                                                       \
        g_checks++;                                                                                         \
        if( !(cond) )                                                                                       \
        {                                                                                                   \
            g_failures++;                                                                                   \
            fprintf(stderr, "%s:%d: FAILED: %s\n", __FILE__, __LINE__, #cond);                              \
        }                                                                                                   \
    } while( 0 )

static char g_root[600];    /* the test's folder */
static char g_content[700]; /* the content tree */
static char g_scripts[800];
static char g_pack[800];
static char g_state[800];
static char g_cli[800];   /* sscompile's own folder, step to step */
static char g_sources[900]; /* the world's script list (sscompile --sources) */
static char g_list_dir[900]; /* its folder, pack/w/ */
static int g_step;
static time_t g_clock;

static double
now_ms(void)
{
#ifdef _WIN32
    LARGE_INTEGER f;
    LARGE_INTEGER c;

    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
#else
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
#endif
}

static char*
read_file(
    const char* path,
    size_t* out_length)
{
    FILE* f = fopen(path, "rb");
    long size;
    char* data;

    *out_length = 0;
    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    data = (char*)ToriMem_Alloc(ToriMem_Compiler(), (size_t)size + 1);
    if( fread(data, 1, (size_t)size, f) != (size_t)size )
        size = 0;
    data[size] = '\0';
    fclose(f);
    *out_length = (size_t)size;
    return data;
}

/* Every write is stamped in the past, each later than the last, so a size and
 * mtime always move with an edit and never sit inside the racy window: the
 * rows the handle and the reference build write do not depend on the clock. */
static void
stamp(const char* path)
{
    struct utimbuf times;

    g_clock += 7;
    times.actime = g_clock;
    times.modtime = g_clock;
    utime(path, &times);
}

static void
write_text(
    const char* dir,
    const char* name,
    const char* text)
{
    char path[1200];
    FILE* f;

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "wb");
    if( !f )
    {
        fprintf(stderr, "cannot write %s\n", path);
        exit(2);
    }
    fputs(text, f);
    fclose(f);
    stamp(path);
}

static void
remove_file(
    const char* dir,
    const char* name)
{
    char path[1200];

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    remove(path);
}

/* 1 when `text` (not NUL-terminated, `length` bytes) holds `needle`. */
static int
memmem_text(
    const char* text,
    size_t length,
    const char* needle)
{
    size_t n = strlen(needle);

    for( size_t i = 0; text && i + n <= length; i++ )
    {
        if( memcmp(text + i, needle, n) == 0 )
            return 1;
    }
    return 0;
}

static void
config_for(
    struct SSC_ServiceConfig* config,
    const char* state_dir,
    const char** packs)
{
    memset(config, 0, sizeof(*config));
    config->content_root = g_content;
    config->sources_list = g_sources;
    packs[0] = g_pack;
    config->packs = packs;
    config->pack_count = 1;
    config->state_dir = state_dir;
}

/* The first line where two texts differ, for the log. */
static void
show_difference(
    const char* label,
    const char* a,
    size_t a_length,
    const char* b,
    size_t b_length)
{
    size_t at = 0;
    size_t line = 0;

    while( at < a_length && at < b_length && a[at] == b[at] )
    {
        if( a[at] == '\n' )
            line = at + 1;
        at++;
    }
    fprintf(stderr, "  %s differs at byte %zu:\n    handle:    %.*s\n    reference: %.*s\n", label, at,
            (int)(strcspn(a + line, "\n")), a + line, (int)(strcspn(b + line, "\n")), b + line);
}

/*
 * The generation's scripts-manifest index as a publish leaves it
 * (devstore_scripts.h): every result handed to DevStore_ScriptsManifestPublish,
 * the groups kept here by name hash. Joined, they must be the manifest.
 */
struct Group
{
    int32_t hash;
    uint8_t* bytes;
    size_t size;
};

static struct Group g_groups[256];
static int g_group_count;

static int
put_group(
    void* context,
    int32_t hash,
    const uint8_t* bytes,
    size_t size)
{
    int at = 0;

    (void)context;
    while( at < g_group_count && g_groups[at].hash != hash )
        at++;
    if( at == g_group_count )
    {
        if( g_group_count == (int)(sizeof(g_groups) / sizeof(g_groups[0])) )
            return 0;
        g_group_count++;
    }
    else
        ToriMem_Free(ToriMem_Compiler(), g_groups[at].bytes);
    g_groups[at].hash = hash;
    g_groups[at].bytes = (uint8_t*)ToriMem_Alloc(ToriMem_Compiler(), size);
    memcpy(g_groups[at].bytes, bytes, size);
    g_groups[at].size = size;
    return 1;
}

static int
remove_group(
    void* context,
    int32_t hash)
{
    (void)context;
    for( int i = 0; i < g_group_count; i++ )
    {
        if( g_groups[i].hash != hash )
            continue;
        ToriMem_Free(ToriMem_Compiler(), g_groups[i].bytes);
        g_groups[i] = g_groups[--g_group_count];
        return 1;
    }
    return 0;
}

static void
publish(const struct SSC_ServiceResult* result)
{
    struct DevStore_ScriptsUnit units[64];

    if( result->status != SSC_SERVICE_OK )
        return;
    CHECK(result->unit_count <= 64);
    for( int i = 0; i < result->unit_count && i < 64; i++ )
    {
        units[i].path = result->units[i].path;
        units[i].text = result->units[i].text;
        units[i].length = result->units[i].length;
    }
    CHECK(DevStore_ScriptsManifestPublish(result->head_changed ? result->head_text : NULL, result->head_length, units,
                                          result->unit_count < 64 ? result->unit_count : 64, 1, put_group,
                                          remove_group, NULL));
}

/* A group's text: past the container's 5-byte head (compression 0, length),
 * before the 2-byte version trailer. */
static const char*
group_text(
    const struct Group* group,
    size_t* length)
{
    *length = ((size_t)group->bytes[1] << 24) | ((size_t)group->bytes[2] << 16) | ((size_t)group->bytes[3] << 8) |
              group->bytes[4];
    CHECK(group->bytes[0] == 0);
    CHECK(group->size == *length + 7);
    return (const char*)group->bytes + 5;
}

static int
groups_join_to_manifest(struct SSC_Service* service)
{
    struct DevStore_ScriptsUnit units[256];
    const char* head = NULL;
    size_t head_length = 0;
    int count = 0;
    char* joined;
    char* text;
    size_t joined_length;
    size_t length;
    int same;

    for( int i = 0; i < g_group_count; i++ )
    {
        size_t n;
        const char* t = group_text(&g_groups[i], &n);

        if( g_groups[i].hash == 0 )
        {
            head = t;
            head_length = n;
            continue;
        }
        units[count].path = "";
        units[count].text = t;
        units[count].length = n;
        count++;
    }
    if( !head )
        return 0;
    joined = DevStore_ScriptsManifestJoin(head, head_length, units, count, &joined_length);
    text = SSC_ServiceManifestText(service, &length);
    same = joined_length == length && memcmp(joined, text, length) == 0;
    if( !same )
        show_difference("the joined index-35 groups", joined, joined_length, text, length);
    ToriMem_Free(ToriMem_ServerContent(), joined);
    ToriMem_Free(ToriMem_Compiler(), text);
    return same;
}

/* The groups written as a plain cache's index 35, its reference table naming
 * each by its hash, then read back through devstore.h's readers. */
static void
check_readers(struct SSC_Service* service)
{
    char dir[900];
    char path[1200];
    struct RSCache_ReferenceTable* table = (struct RSCache_ReferenceTable*)RSCACHE_CALLOC(1, sizeof(*table));
    uint8_t* raw;
    uint32_t raw_size;
    uint8_t* container;
    uint32_t bound;
    char* text;
    char* expected;
    size_t length;
    size_t expected_length;
    FILE* f;

    snprintf(dir, sizeof(dir), "%s/index35", g_root);
    make_dir(dir);
    table->format = 6;
    table->version = 1;
    table->flags = RSCACHE_REFTABLE_FLAG_IDENTIFIERS;
    table->ids = (int*)RSCACHE_CALLOC((size_t)g_group_count + 1, sizeof(int));
    table->archive_count = g_group_count;
    table->archives = (struct RSCache_ReferenceTableArchive*)RSCACHE_CALLOC((size_t)g_group_count + 1, sizeof(*table->archives));
    for( int i = 0; i < g_group_count; i++ )
    {
        RSCache_Dat2DiskWriteArchive(dir, DEVSTORE_SCRIPTS_MANIFEST_INDEX, i, g_groups[i].bytes, (int)g_groups[i].size);
        RSCache_ReferenceTableSetHasArchive(table, i, true);
        RSCache_ReferenceTableSetIdentifier(table, i, g_groups[i].hash);
        table->archives[i].crc = (int)RSCache_Crc32Buffer(g_groups[i].bytes, (int)g_groups[i].size - 2);
        table->archives[i].version = 1;
        table->archives[i].children.count = 1;
        table->archives[i].children.files = RSCACHE_CALLOC(1, sizeof(*table->archives[i].children.files));
        table->ids[i] = i;
    }
    table->id_count = g_group_count;
    bound = RSCache_ReferenceTableEncodeBound(table);
    raw = (uint8_t*)ToriMem_Alloc(ToriMem_Compiler(), bound + 1);
    raw_size = RSCache_ReferenceTableEncode(table, raw, bound);
    RSCache_ReferenceTableFree(table);
    bound = RSCache_ArchiveEncodeBound(raw_size, RSCACHE_ARCHIVE_COMPRESSION_NONE);
    container = (uint8_t*)ToriMem_Alloc(ToriMem_Compiler(), bound);
    raw_size = RSCache_ArchiveEncode(container, bound, raw, raw_size, RSCACHE_ARCHIVE_COMPRESSION_NONE, NULL);
    RSCache_Dat2DiskWriteArchive(dir, 255, DEVSTORE_SCRIPTS_MANIFEST_INDEX, container, (int)raw_size);
    RSCache_Dat2DiskWriteFlush();
    ToriMem_Free(ToriMem_Compiler(), raw);
    ToriMem_Free(ToriMem_Compiler(), container);
    snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", dir, DEVSTORE_SCRIPTS_MANIFEST_INDEX);
    f = fopen(path, "ab");
    if( f )
        fclose(f);

    CHECK(DevStore_HasTable(dir, DEVSTORE_SCRIPTS_MANIFEST_INDEX));
    CHECK(DevStore_ScriptsManifestText(dir, &text, &length) == 1);
    expected = SSC_ServiceManifestText(service, &expected_length);
    CHECK(text && length == expected_length && memcmp(text, expected, length) == 0);
    ToriMem_Free(ToriMem_ServerContent(), text);
    ToriMem_Free(ToriMem_Compiler(), expected);
    {
        const char* units[] = { "scripts/a.rs2", "scripts/bb.rs2", "scripts/d.rs2" };

        for( int i = 0; i < 3; i++ )
        {
            CHECK(DevStore_ScriptsManifestUnit(dir, units[i], &text, &length) == 1);
            expected = SSC_ServiceManifestUnit(service, units[i], &expected_length);
            CHECK(text && expected && length == expected_length && memcmp(text, expected, length) == 0);
            ToriMem_Free(ToriMem_ServerContent(), text);
            ToriMem_Free(ToriMem_Compiler(), expected);
        }
    }
    CHECK(DevStore_ScriptsManifestUnit(dir, "scripts/e.rs2", &text, &length) == 0);
    CHECK(text == NULL);
    snprintf(path, sizeof(path), "%s/no_cache_here", g_root);
    CHECK(DevStore_ScriptsManifestUnit(path, "scripts/a.rs2", &text, &length) == -1);
    CHECK(DevStore_ScriptsManifestText(path, &text, &length) == 0);
    printf("  %-58s %s\n", "the index-35 groups read back (devstore.h's readers)", g_failures ? "see above" : "ok");
}

/* The manifest with its revision and mtime columns blanked: a unit row's
 * mtime and revision, an input row's mtime, a script row's revision (what a
 * `--full` build states afresh; see same_as_reference). */
static char*
mask_revisions(
    const char* text,
    size_t length,
    size_t* out_length)
{
    char* out = (char*)ToriMem_Alloc(ToriMem_Compiler(), length + 1);
    size_t at = 0;
    size_t used = 0;

    while( at < length )
    {
        const char* line = text + at;
        const char* end = memchr(line, '\n', length - at);
        size_t line_length = end ? (size_t)(end - line) + 1 : length - at;
        int unit = strncmp(line, "unit ", 5) == 0;
        int input = strncmp(line, "input ", 6) == 0;
        int script = strncmp(line, "script ", 7) == 0;
        int field = 0;

        for( size_t i = 0; i < line_length; i++ )
        {
            int blank;

            if( line[i] == ' ' )
                field++;
            blank = (unit && (field == 2 || field == 4)) || (input && field == 2) || (script && field == 3);
            if( blank && line[i] != ' ' )
                continue;
            out[used++] = line[i];
        }
        at += line_length;
    }
    out[used] = '\0';
    *out_length = used;
    return out;
}

/* The handle against the outputs sscompile wrote into `dir`. */
static int
same_as_dir(
    struct SSC_Service* service,
    const char* dir,
    int masked,
    const char* label)
{
    char path[1200];
    char* text;
    char* expected;
    size_t length;
    size_t expected_length;
    int ok = 1;

    text = SSC_ServiceManifestText(service, &length);
    snprintf(path, sizeof(path), "%s/pack.manifest", dir);
    expected = read_file(path, &expected_length);
    if( expected && masked )
    {
        char* a = mask_revisions(text, length, &length);
        char* b = mask_revisions(expected, expected_length, &expected_length);

        ToriMem_Free(ToriMem_Compiler(), text);
        ToriMem_Free(ToriMem_Compiler(), expected);
        text = a;
        expected = b;
    }
    if( !expected || length != expected_length || memcmp(text, expected, length) != 0 )
    {
        FILE* f;

        ok = 0;
        if( expected )
            show_difference("pack.manifest", text, length, expected, expected_length);
        /* Beside the reference's, for a diff by hand. */
        snprintf(path, sizeof(path), "%s/handle.manifest", dir);
        f = fopen(path, "wb");
        if( f )
        {
            fwrite(text, 1, length, f);
            fclose(f);
        }
    }
    ToriMem_Free(ToriMem_Compiler(), text);
    ToriMem_Free(ToriMem_Compiler(), expected);

    text = SSC_ServiceDbgText(service, &length);
    snprintf(path, sizeof(path), "%s/script.dbg", dir);
    expected = read_file(path, &expected_length);
    if( !expected || length != expected_length || memcmp(text, expected, length) != 0 )
    {
        ok = 0;
        fprintf(stderr, "  script.dbg differs\n");
    }
    ToriMem_Free(ToriMem_Compiler(), text);
    ToriMem_Free(ToriMem_Compiler(), expected);

    text = SSC_ServiceScriptsPackText(service, &length);
    snprintf(path, sizeof(path), "%s/scripts.pack", dir);
    expected = read_file(path, &expected_length);
    if( !expected || length != expected_length || memcmp(text, expected, length) != 0 )
    {
        ok = 0;
        fprintf(stderr, "  scripts.pack differs\n");
    }
    ToriMem_Free(ToriMem_Compiler(), text);
    ToriMem_Free(ToriMem_Compiler(), expected);

    for( int32_t id = 0; id < SSC_ServiceEntryCount(service) + 2; id++ )
    {
        struct SSC_ServiceScript script;
        int held = SSC_ServiceScriptAt(service, id, &script);

        snprintf(path, sizeof(path), "%s/blobs/%d", dir, id);
        expected = read_file(path, &expected_length);
        if( held != (expected != NULL) ||
            (held && (script.length != expected_length || memcmp(script.bytes, expected, expected_length) != 0)) )
        {
            ok = 0;
            fprintf(stderr, "  script %d differs (handle %s, reference %s)\n", id, held ? "holds one" : "none",
                    expected ? "holds one" : "none");
        }
        ToriMem_Free(ToriMem_Compiler(), expected);
    }
    if( !ok )
        fprintf(stderr, "%s: the handle is not what sscompile wrote into %s\n", label, dir);
    return ok;
}

static int
run_sscompile(
    const char* out,
    int full)
{
    char why[256];
    const char* packs[1];
    struct SSC_ServiceConfig config;
    struct SSC_BuildConfig* parsed;
    struct SSC_BuildOptions* options;
    int rc;

    config_for(&config, out, packs);
    parsed = SSC_BuildConfigParse(&config, why, sizeof(why));
    if( !parsed )
        return 2;
    options = SSC_BuildConfigOptions(parsed);
    options->full = full;
    rc = SSC_BuildPack(options);
    SSC_BuildConfigFree(parsed);
    return rc;
}

/*
 * The bar, two ways:
 *
 *   1. sscompile itself, run on the same tree after every step into a folder
 *      of its own (its state carried from step to step as a command line's
 *      is): everything equal, the revisions and the generation included;
 *   2. `sscompile --full` on the handle's saved state: every unit compiled
 *      from its source, the ids kept, nothing reused. Every script, script.dbg
 *      and scripts.pack equal, and the manifest but for its revision and mtime
 *      columns (a full build counts every unit it compiled again as a
 *      revision and states every mtime as of now, where a build that only
 *      found touched files keeps the manifest it had: sscompile's rules, not
 *      a difference in what was compiled).
 */
static int
same_as_reference(
    struct SSC_Service* service,
    const char* label)
{
    char ref[900];
    char path[1200];
    char why[256];
    char* state;
    size_t state_length;
    int ok;

    CHECK(run_sscompile(g_cli, 0) == 0);
    ok = same_as_dir(service, g_cli, 0, label);

    CHECK(SSC_ServiceSave(service, 0, why, sizeof(why)));
    snprintf(ref, sizeof(ref), "%s/ref%d", g_root, ++g_step);
    make_dir(ref);
    snprintf(path, sizeof(path), "%s/ssc.state", g_state);
    state = read_file(path, &state_length);
    CHECK(state != NULL);
    if( state )
    {
        FILE* f;

        snprintf(path, sizeof(path), "%s/ssc.state", ref);
        f = fopen(path, "wb");
        fwrite(state, 1, state_length, f);
        fclose(f);
        ToriMem_Free(ToriMem_Compiler(), state);
    }
    CHECK(run_sscompile(ref, 1) == 0);
    ok &= same_as_dir(service, ref, 1, label);
    ok &= groups_join_to_manifest(service);
    printf("  %-58s %s\n", label, ok ? "same as sscompile and sscompile --full" : "DIFFERS");
    return ok;
}

static int
result_lists_dependent(
    const struct SSC_ServiceResult* result,
    const char* path)
{
    for( int i = 0; i < result->dependent_count; i++ )
    {
        if( strcmp(result->dependents[i].path, path) == 0 )
            return 1;
    }
    return 0;
}

static int
result_changes(
    const struct SSC_ServiceResult* result,
    const char* name)
{
    for( int i = 0; i < result->changed_count; i++ )
    {
        if( strcmp(result->changed[i].name, name) == 0 )
            return result->changed[i].change;
    }
    return 0;
}

static int
result_removes(
    const struct SSC_ServiceResult* result,
    const char* name)
{
    for( int i = 0; i < result->removed_count; i++ )
    {
        if( strcmp(result->removed[i].name, name) == 0 )
            return 1;
    }
    return 0;
}

static int
result_rows(
    const struct SSC_ServiceResult* result,
    const char* path)
{
    for( int i = 0; i < result->unit_count; i++ )
    {
        if( strcmp(result->units[i].path, path) == 0 )
            return result->units[i].text ? 1 : -1;
    }
    return 0;
}

static const struct SSC_ServiceResult*
build(
    struct SSC_Service* service,
    const char* const* changed,
    int count,
    uint32_t flags,
    const char* label)
{
    double start = now_ms();
    const struct SSC_ServiceResult* result = SSC_ServiceBuild(service, changed, count, NULL, 0, flags);

    publish(result);

    printf("  %-58s status %d, %d compiled, %d changed, %d removed, %d rows, %.2f ms\n", label,
           (int)result->status, result->compiled_count, result->changed_count, result->removed_count,
           result->unit_count, now_ms() - start);
    if( result->status != SSC_SERVICE_OK && result->diagnostics_length )
        printf("    %.*s", (int)result->diagnostics_length, result->diagnostics);
    return result;
}

/* A snapshot of everything a failed request must not move. */
struct Snapshot
{
    char* manifest;
    size_t manifest_length;
    char* dbg;
    size_t dbg_length;
    int32_t entry_count;
    uint64_t hashes[256];
};

static void
snapshot_take(
    struct SSC_Service* service,
    struct Snapshot* snapshot)
{
    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->manifest = SSC_ServiceManifestText(service, &snapshot->manifest_length);
    snapshot->dbg = SSC_ServiceDbgText(service, &snapshot->dbg_length);
    snapshot->entry_count = SSC_ServiceEntryCount(service);
    for( int32_t id = 0; id < 256; id++ )
    {
        struct SSC_ServiceScript script;

        if( SSC_ServiceScriptAt(service, id, &script) )
            snapshot->hashes[id] = script.hash ^ (uint64_t)script.length;
    }
}

static int
snapshot_same(
    struct SSC_Service* service,
    const struct Snapshot* before)
{
    struct Snapshot now;
    int same;

    snapshot_take(service, &now);
    same = now.manifest_length == before->manifest_length &&
           memcmp(now.manifest, before->manifest, now.manifest_length) == 0 &&
           now.dbg_length == before->dbg_length && memcmp(now.dbg, before->dbg, now.dbg_length) == 0 &&
           now.entry_count == before->entry_count && memcmp(now.hashes, before->hashes, sizeof(now.hashes)) == 0;
    ToriMem_Free(ToriMem_Compiler(), now.manifest);
    ToriMem_Free(ToriMem_Compiler(), now.dbg);
    return same;
}

static void
snapshot_free(struct Snapshot* snapshot)
{
    ToriMem_Free(ToriMem_Compiler(), snapshot->manifest);
    ToriMem_Free(ToriMem_Compiler(), snapshot->dbg);
}

static void
run_sequence(void)
{
    const char* packs[1];
    struct SSC_ServiceConfig config;
    const struct SSC_ServiceResult* result;
    struct SSC_Service* service;
    struct Snapshot before;

    make_dir(g_content);
    make_dir(g_scripts);
    make_dir(g_pack);
    make_dir(g_list_dir);
    make_dir(g_state);
    write_text(g_pack, "obj.pack", "995=coins\n385=shark\n");
    /* What compiles is what the world's list names: a file the list does not
     * name is no unit, and a new or deleted file is a change of the list. */
    write_text(g_list_dir, "script.packsources",
               "scripts/a.rs2\nscripts/b.rs2\nscripts/c.rs2\nscripts/consts.constant\nscripts/d.rs2\n"
               "scripts/e.rs2\n");
    write_text(g_list_dir, "dbtable.packsources", "// no tables\n");
    write_text(g_list_dir, "varp.packsources", "// no varps\n");
    write_text(g_list_dir, "varbit.packsources", "// no varbits\n");
    write_text(g_scripts, "consts.constant", "^d_value = 7\n");
    write_text(g_scripts, "a.rs2",
               "[proc,a_one]()(int)\n"
               "return(calc(1 + 2));\n"
               "\n"
               "[proc,a_two](int $x)(int)\n"
               "return(calc($x * 2));\n");
    write_text(g_scripts, "b.rs2",
               "[proc,b_add](int $a, int $b)(int)\n"
               "return(calc($a + $b));\n");
    write_text(g_scripts, "c.rs2",
               "[proc,c_use]()(int)\n"
               "return(~b_add(1, 2));\n");
    write_text(g_scripts, "d.rs2",
               "[proc,d_const]()(int)\n"
               "return(^d_value);\n");
    write_text(g_scripts, "e.rs2",
               "[proc,e_alone]()(int)\n"
               "def_int $local = 4;\n"
               "return($local);\n");

    printf("open from nothing, then edit\n");
    config_for(&config, g_state, packs);
    service = SSC_ServiceOpen(&config, 0, &result);
    CHECK(service != NULL);
    if( !service )
    {
        printf("%.*s", (int)result->diagnostics_length, result->diagnostics);
        SSC_ServiceResultRelease(result);
        return;
    }
    CHECK(result->status == SSC_SERVICE_OK);
    CHECK(result->complete == 1);
    publish(result);
    CHECK(result->compiled_count == 5);
    CHECK(result->changed_count == 6);
    CHECK(result->unit_count == 5);
    CHECK(same_as_reference(service, "open"));

    /* A body. */
    {
        const char* changed[] = { "scripts/a.rs2" };

        write_text(g_scripts, "a.rs2",
                   "[proc,a_one]()(int)\n"
                   "return(calc(1 + 2));\n"
                   "\n"
                   "[proc,a_two](int $x)(int)\n"
                   "return(calc($x * 3));\n");
        result = build(service, changed, 1, 0, "a proc's body");
        CHECK(result->status == SSC_SERVICE_OK);
        CHECK(result->complete == 0);
        CHECK(result->compiled_count == 1);
        CHECK(result->dependent_count == 0);
        CHECK(result->changed_count == 1);
        CHECK(result_changes(result, "[proc,a_two]") == 'c');
        CHECK(result_rows(result, "scripts/a.rs2") == 1);
        CHECK(result->unit_count == 1);
        CHECK(result->head_changed == 1); /* generation, script.dat */
        CHECK(same_as_reference(service, "a proc's body"));
    }

    /* A signature others call: they compile too. */
    {
        const char* changed[] = { "scripts/b.rs2" };

        write_text(g_scripts, "b.rs2",
                   "[proc,b_add](int $a, obj $b)(int)\n"
                   "return(calc($a + $b));\n");
        result = build(service, changed, 1, 0, "a signature c.rs2 calls");
        CHECK(result->status == SSC_SERVICE_OK);
        CHECK(result->compiled_count == 2);
        CHECK(result->dependent_count == 1);
        CHECK(result_lists_dependent(result, "scripts/c.rs2"));
        CHECK(result_changes(result, "[proc,b_add]") == 'c');
        CHECK(same_as_reference(service, "a signature c.rs2 calls"));
    }

    /* A constant another unit reads. */
    {
        const char* changed[] = { "scripts/consts.constant" };

        write_text(g_scripts, "consts.constant", "^d_value = 9\n");
        result = build(service, changed, 1, 0, "a constant d.rs2 reads");
        CHECK(result->status == SSC_SERVICE_OK);
        CHECK(result->compiled_count == 1);
        CHECK(result_lists_dependent(result, "scripts/d.rs2"));
        CHECK(result_changes(result, "[proc,d_const]") == 'c');
        CHECK(same_as_reference(service, "a constant d.rs2 reads"));
    }

    /* A deleted script, and a deleted file. */
    {
        const char* changed[] = { "scripts/a.rs2", "scripts/e.rs2", "pack/w/script.packsources" };

        write_text(g_scripts, "a.rs2",
                   "[proc,a_two](int $x)(int)\n"
                   "return(calc($x * 3));\n");
        remove_file(g_scripts, "e.rs2");
        write_text(g_list_dir, "script.packsources",
                   "scripts/a.rs2\nscripts/b.rs2\nscripts/c.rs2\nscripts/consts.constant\nscripts/d.rs2\n");
        result = build(service, changed, 3, 0, "a deleted script and a deleted file");
        CHECK(result->status == SSC_SERVICE_OK);
        CHECK(result->removed_count == 2);
        CHECK(result_removes(result, "[proc,a_one]"));
        CHECK(result_removes(result, "[proc,e_alone]"));
        CHECK(result_rows(result, "scripts/e.rs2") == -1);
        CHECK(result->dbg_changed == 1); /* e_alone had a local */
        CHECK(same_as_reference(service, "a deleted script and a deleted file"));
    }

    /* A new file between others: theirs move up one place. */
    {
        const char* changed[] = { "scripts/bb.rs2", "pack/w/script.packsources" };

        write_text(g_scripts, "bb.rs2",
                   "[proc,bb_new]()(int)\n"
                   "return(~a_two(5));\n");
        write_text(g_list_dir, "script.packsources",
                   "scripts/a.rs2\nscripts/b.rs2\nscripts/bb.rs2\nscripts/c.rs2\nscripts/consts.constant\n"
                   "scripts/d.rs2\n");
        result = build(service, changed, 2, 0, "a new file");
        CHECK(result->status == SSC_SERVICE_OK);
        CHECK(result_changes(result, "[proc,bb_new]") == 'a');
        CHECK(result->info_changed == 1);
        CHECK(result_rows(result, "scripts/bb.rs2") == 1);
        CHECK(result_rows(result, "scripts/c.rs2") == 1);
        CHECK(result_rows(result, "scripts/a.rs2") == 0);
        CHECK(same_as_reference(service, "a new file"));
    }

    /* A renamed script and its caller, in one request. */
    {
        const char* changed[] = { "scripts/bb.rs2", "scripts/c.rs2" };

        write_text(g_scripts, "bb.rs2",
                   "[proc,bb_renamed]()(int)\n"
                   "return(~a_two(5));\n");
        write_text(g_scripts, "c.rs2",
                   "[proc,c_use]()(int)\n"
                   "return(calc(~b_add(1, 2) + ~bb_renamed));\n");
        result = build(service, changed, 2, 0, "a renamed script and its caller");
        CHECK(result->status == SSC_SERVICE_OK);
        CHECK(result_removes(result, "[proc,bb_new]"));
        CHECK(result_changes(result, "[proc,bb_renamed]") == 'a');
        CHECK(result_changes(result, "[proc,c_use]") == 'c');
        CHECK(same_as_reference(service, "a renamed script and its caller"));
    }

    /* A syntax error: nothing moves. Then its fix. */
    {
        const char* changed[] = { "scripts/a.rs2" };

        snapshot_take(service, &before);
        write_text(g_scripts, "a.rs2",
                   "[proc,a_two](int $x)(int)\n"
                   "return(calc($x * 3);\n"
                   "[proc,a_three]()(int)\n"
                   "return(1);\n");
        result = build(service, changed, 1, 0, "a syntax error");
        CHECK(result->status == SSC_SERVICE_COMPILE_ERROR);
        CHECK(strstr(result->diagnostics, "a.rs2:") != NULL);
        CHECK(snapshot_same(service, &before));
        snapshot_free(&before);
        write_text(g_scripts, "a.rs2",
                   "[proc,a_two](int $x)(int)\n"
                   "return(calc($x * 3));\n"
                   "[proc,a_three]()(int)\n"
                   "return(1);\n");
        result = build(service, changed, 1, 0, "its fix");
        CHECK(result->status == SSC_SERVICE_OK);
        CHECK(result_changes(result, "[proc,a_three]") == 'a');
        CHECK(same_as_reference(service, "a syntax error, then its fix"));
    }

    /* A signature change that breaks an unlisted caller: refused whole. */
    {
        const char* changed[] = { "scripts/b.rs2" };
        const char* both[] = { "scripts/b.rs2", "scripts/c.rs2" };

        snapshot_take(service, &before);
        write_text(g_scripts, "b.rs2",
                   "[proc,b_add](int $a, int $b, int $c)(int)\n"
                   "return(calc($a + $b + $c));\n");
        result = build(service, changed, 1, 0, "a signature that breaks c.rs2");
        CHECK(result->status == SSC_SERVICE_COMPILE_ERROR);
        CHECK(strstr(result->diagnostics, "c.rs2") != NULL);
        CHECK(snapshot_same(service, &before));
        snapshot_free(&before);
        write_text(g_scripts, "c.rs2",
                   "[proc,c_use]()(int)\n"
                   "return(calc(~b_add(1, 2, 3) + ~bb_renamed));\n");
        result = build(service, both, 2, 0, "both fixed");
        CHECK(result->status == SSC_SERVICE_OK);
        CHECK(same_as_reference(service, "a breaking signature, then both fixed"));
    }

    /* A duplicate name across files: refused, nothing moves. */
    {
        const char* changed[] = { "scripts/d.rs2" };

        snapshot_take(service, &before);
        write_text(g_scripts, "d.rs2",
                   "[proc,d_const]()(int)\n"
                   "return(^d_value);\n"
                   "[proc,a_two](int $x)(int)\n"
                   "return($x);\n");
        result = build(service, changed, 1, 0, "a name another file declares");
        CHECK(result->status == SSC_SERVICE_COMPILE_ERROR);
        CHECK(snapshot_same(service, &before));
        snapshot_free(&before);
        write_text(g_scripts, "d.rs2",
                   "[proc,d_const]()(int)\n"
                   "return(^d_value);\n");
        result = build(service, changed, 1, 0, "back as it was");
        CHECK(result->status == SSC_SERVICE_OK);
        CHECK(same_as_reference(service, "a duplicate name, then back"));
    }

    /* Nothing; a path the compiler does not read; a change found by a catch-up. */
    {
        const char* readme[] = { "README.md" };

        result = build(service, NULL, 0, 0, "nothing");
        CHECK(result->status == SSC_SERVICE_OK);
        CHECK(result->compiled_count == 0);
        CHECK(result->changed_count == 0);
        CHECK(result->unit_count == 0);
        CHECK(result->head_changed == 0);
        result = build(service, readme, 1, 0, "a path the compiler does not read");
        CHECK(result->status == SSC_SERVICE_OK);
        CHECK(result->ignored_count == 1);
        write_text(g_scripts, "d.rs2",
                   "[proc,d_const]()(int)\n"
                   "return(calc(^d_value + 1));\n");
        result = build(service, NULL, 0, SSC_SERVICE_CATCH_UP, "a change no one listed, by catch-up");
        CHECK(result->status == SSC_SERVICE_OK);
        CHECK(result_changes(result, "[proc,d_const]") == 'c');
        CHECK(same_as_reference(service, "a catch-up"));
    }

    check_readers(service);

    /* A handle opened again on the saved state starts where this one is. */
    {
        char why[256];
        struct SSC_Service* again;
        char* a;
        char* b;
        size_t a_length;
        size_t b_length;

        CHECK(SSC_ServiceSave(service, 0, why, sizeof(why)));
        again = SSC_ServiceOpen(&config, 0, &result);
        CHECK(again != NULL);
        if( again )
        {
            CHECK(result->compiled_count == 0);
            a = SSC_ServiceManifestText(service, &a_length);
            b = SSC_ServiceManifestText(again, &b_length);
            CHECK(a_length == b_length && memcmp(a, b, a_length) == 0);
            ToriMem_Free(ToriMem_Compiler(), a);
            ToriMem_Free(ToriMem_Compiler(), b);
            SSC_ServiceClose(again);
        }
        else
            SSC_ServiceResultRelease(result);
    }
    SSC_ServiceClose(service);
}


/*
 * A world's script list (`--sources`, pack/<w>/script.packsources): every
 * script and constant file it compiles, one per line, with the record lists
 * beside it (dbtable.packsources, varp.packsources). A listed `.constant` is
 * part of the configuration (sscompile hashes its stamp into its key, so an
 * edit of one is a new configuration to it: every unit compiles again and
 * every revision starts over). And the list itself, gaining a file.
 */
static void
run_sources_sequence(void)
{
    char world[900];
    char world2[900];
    char list_dir[900];
    const char* packs[1];
    struct SSC_ServiceConfig config;
    const struct SSC_ServiceResult* result;
    struct SSC_Service* service;

    for( int i = 0; i < g_group_count; i++ )
        ToriMem_Free(ToriMem_Compiler(), g_groups[i].bytes);
    g_group_count = 0;
    snprintf(g_content, sizeof(g_content), "%s/content2", g_root);
    snprintf(g_scripts, sizeof(g_scripts), "%s/base", g_content);
    snprintf(g_pack, sizeof(g_pack), "%s/pack", g_content);
    snprintf(g_state, sizeof(g_state), "%s/state2", g_root);
    snprintf(g_cli, sizeof(g_cli), "%s/cli2", g_root);
    snprintf(world, sizeof(world), "%s/world", g_content);
    snprintf(world2, sizeof(world2), "%s/world2", g_content);
    snprintf(list_dir, sizeof(list_dir), "%s/pack/w", g_content);
    snprintf(g_list_dir, sizeof(g_list_dir), "%s", list_dir);
    snprintf(g_sources, sizeof(g_sources), "%s/script.packsources", list_dir);
    make_dir(g_content);
    make_dir(g_scripts);
    make_dir(g_pack);
    make_dir(list_dir);
    make_dir(world);
    make_dir(world2);
    make_dir(g_state);
    write_text(g_pack, "obj.pack", "995=coins\n");
    write_text(list_dir, "script.packsources", "base/base.rs2\nworld/w.constant\nworld/w.rs2\n");
    write_text(list_dir, "dbtable.packsources", "// no tables\n");
    write_text(list_dir, "varp.packsources", "// no varps\n");
    write_text(list_dir, "varbit.packsources", "// no varbits\n");
    write_text(g_scripts, "base.rs2",
               "[proc,base_one]()(int)\n"
               "return(2);\n");
    write_text(world, "w.constant", "^w_value = 3\n");
    write_text(world, "w.rs2",
               "[proc,w_use]()(int)\n"
               "return(calc(^w_value + ~base_one));\n");
    write_text(world2, "x.rs2",
               "[proc,x_new]()(int)\n"
               "return(~w_use);\n");

    printf("a world's script list\n");
    config_for(&config, g_state, packs);
    service = SSC_ServiceOpen(&config, 0, &result);
    CHECK(service != NULL);
    if( !service )
    {
        printf("%.*s", (int)result->diagnostics_length, result->diagnostics);
        SSC_ServiceResultRelease(result);
        return;
    }
    CHECK(result->compiled_count == 2);
    publish(result);
    CHECK(same_as_reference(service, "open on a script list"));
    {
        const char* changed[] = { "world/w.constant" };

        write_text(world, "w.constant", "^w_value = 4\n");
        result = build(service, changed, 1, 0, "a world folder's constant (a new configuration)");
        CHECK(result->status == SSC_SERVICE_OK);
        CHECK(result_changes(result, "[proc,w_use]") == 'c');
        CHECK(result->head_changed == 1);
        CHECK(same_as_reference(service, "a world folder's constant"));
    }
    {
        const char* changed[] = { "pack/w/script.packsources" };

        write_text(list_dir, "script.packsources",
                   "base/base.rs2\nworld/w.constant\nworld/w.rs2\nworld2/x.rs2\n");
        result = build(service, changed, 1, 0, "the list gains a file");
        CHECK(result->status == SSC_SERVICE_OK);
        CHECK(result_changes(result, "[proc,x_new]") == 'a');
        CHECK(same_as_reference(service, "the list gains a file"));
    }
    {
        const char* changed[] = { "base/base.rs2" };

        write_text(g_scripts, "base.rs2",
                   "[proc,base_one]()(int)\n"
                   "return(5);\n");
        result = build(service, changed, 1, 0, "then a body, as before");
        CHECK(result->status == SSC_SERVICE_OK);
        CHECK(result->compiled_count == 1);
        CHECK(same_as_reference(service, "then a body"));
    }
    SSC_ServiceClose(service);

    /* The retired forms stop the open, naming the line and the converter: a
     * folder line, an `<official> -> <copy>` line, a record list missing. */
    {
        static const struct
        {
            const char* file;
            const char* text;
            const char* said;
        } refused[] = {
            { "script.packsources", "base/base.rs2\nworld/\n", "script.packsources:2: \"world/\" names a folder" },
            { "script.packsources", "base/base.rs2\nbase/base.rs2 -> world/w.rs2\n",
              "script.packsources:2: `base/base.rs2 -> world/w.rs2` swaps one file for another" },
            { "script.packsources", "base/base.rs2\nworld/w.varp\n", "is not a .rs2 or .constant file" },
            { "varp.packsources", "world/\n", "varp.packsources:1: \"world/\" names a folder" },
            { "varbit.packsources", "world/\n", "varbit.packsources:1: \"world/\" names a folder" },
        };

        for( int r = 0; r < (int)(sizeof(refused) / sizeof(refused[0])); r++ )
        {
            char state[1000];

            write_text(list_dir, "script.packsources", "base/base.rs2\n");
            write_text(list_dir, "varp.packsources", "// no varps\n");
            write_text(list_dir, "varbit.packsources", "// no varbits\n");
            write_text(list_dir, refused[r].file, refused[r].text);
            snprintf(state, sizeof(state), "%s/refused%d", g_root, r);
            make_dir(state);
            config_for(&config, state, packs);
            service = SSC_ServiceOpen(&config, 0, &result);
            CHECK(service == NULL);
            if( service )
            {
                SSC_ServiceClose(service);
                continue;
            }
            printf("  refused: %.*s\n", (int)result->diagnostics_length, result->diagnostics);
            CHECK(memmem_text(result->diagnostics, result->diagnostics_length, refused[r].said));
            CHECK(r == 2 ||
                  memmem_text(result->diagnostics, result->diagnostics_length, "one line per file instead"));
            SSC_ServiceResultRelease(result);
        }
        write_text(list_dir, "varp.packsources", "// no varps\n");
        write_text(list_dir, "varbit.packsources", "// no varbits\n");
        remove_file(list_dir, "dbtable.packsources");
        config_for(&config, g_state, packs);
        service = SSC_ServiceOpen(&config, 0, &result);
        CHECK(service == NULL);
        if( service )
            SSC_ServiceClose(service);
        else
        {
            CHECK(memmem_text(result->diagnostics, result->diagnostics_length,
                              "dbtable.packsources does not open"));
            SSC_ServiceResultRelease(result);
        }
    }
    g_sources[0] = '\0';
}

/* --bench: a real world, timed. */
static int
bench(
    int argc,
    char** argv)
{
    const char* content = argv[2];
    const char* world = argv[3];
    const char* state = argv[4];
    const char* unit = argv[5];
    char sources[1200];
    char pack[1200];
    char configs[1200];
    const char* packs[2];
    struct SSC_ServiceConfig config;
    const struct SSC_ServiceResult* result;
    struct SSC_Service* service;
    char path[1200];
    char* original;
    size_t length;
    double start;
    const char* rev = "osrs243";

    snprintf(sources, sizeof(sources), "%s/pack/%s/script.packsources", content, world);
    snprintf(pack, sizeof(pack), "%s/pack/%s", content, rev);
    snprintf(configs, sizeof(configs), "%s/configs/%s", content, rev);
    packs[0] = pack;
    packs[1] = configs;
    memset(&config, 0, sizeof(config));
    config.content_root = content;
    config.sources_list = sources;
    config.packs = packs;
    config.pack_count = 2;
    config.state_dir = state;
    start = now_ms();
    service = SSC_ServiceOpen(&config, 0, &result);
    printf("open: %.1f ms (%d compiled, %d scripts)\n", now_ms() - start, result->compiled_count,
           result->changed_count);
    if( !service )
    {
        printf("%.*s", (int)result->diagnostics_length, result->diagnostics);
        return 1;
    }
    snprintf(path, sizeof(path), "%s/%s", content, unit);
    original = read_file(path, &length);
    for( int round = 0; round < 6; round++ )
    {
        FILE* f = fopen(path, "wb");
        const char* changed[] = { unit };

        /* Odd rounds: a blank line first, which moves every line number and
         * so every script's bytes; even rounds: a comment at the end, which
         * moves the file and none of its scripts. */
        if( round % 2 )
            fputs("\n", f);
        fwrite(original, 1, length, f);
        fprintf(f, "\n// bench %d\n", round);
        fclose(f);
        start = now_ms();
        result = SSC_ServiceBuild(service, changed, 1, NULL, 0, 0);
        printf("one unit (%s, %s): %.2f ms, status %d, %d compiled, %d changed [scan %.2f, symbols %.2f, "
               "check %.2f, compile %.2f, output %.2f]\n",
               unit, round % 2 ? "every line moved" : "a comment", now_ms() - start, (int)result->status,
               result->compiled_count, result->changed_count, result->ms_scan,
               result->ms_symbols, result->ms_check, result->ms_compile, result->ms_output);
    }
    {
        FILE* f = fopen(path, "wb");
        const char* changed[] = { unit };

        fwrite(original, 1, length, f);
        fclose(f);
        result = SSC_ServiceBuild(service, changed, 1, NULL, 0, 0);
    }
    ToriMem_Free(ToriMem_Compiler(), original);
    if( argc >= 8 )
    {
        /* A signature change: `<proc>`'s first `int $` parameter becomes an
         * `obj` (callers still compile; every one of them must). */
        const char* sig = argv[6];
        const char* proc = argv[7];
        char* text;
        char* at;
        char header[256];

        snprintf(path, sizeof(path), "%s/%s", content, sig);
        original = read_file(path, &length);
        snprintf(header, sizeof(header), "[proc,%s](int $", proc);
        at = strstr(original, header);
        if( !at )
        {
            printf("no `%s` in %s\n", header, sig);
        }
        else
        {
            for( int round = 0; round < 2; round++ )
            {
                FILE* f = fopen(path, "wb");
                const char* changed[] = { sig };

                text = (char*)ToriMem_Alloc(ToriMem_Compiler(), length + 8);
                memcpy(text, original, (size_t)(at - original));
                sprintf(text + (at - original), "[proc,%s](%s $", proc, round == 0 ? "obj" : "int");
                strcat(text, at + strlen(header));
                fputs(text, f);
                fclose(f);
                ToriMem_Free(ToriMem_Compiler(), text);
                start = now_ms();
                result = SSC_ServiceBuild(service, changed, 1, NULL, 0, 0);
                printf("signature (%s %s): %.2f ms, status %d, %d compiled (%d dependents) [check %.2f, "
                       "compile %.2f, output %.2f]\n",
                       proc, round == 0 ? "int->obj" : "obj->int", now_ms() - start, (int)result->status,
                       result->compiled_count, result->dependent_count, result->ms_check, result->ms_compile,
                       result->ms_output);
                if( result->status )
                    printf("%.*s", (int)(result->diagnostics_length > 2000 ? 2000 : result->diagnostics_length),
                           result->diagnostics);
            }
        }
        {
            FILE* f = fopen(path, "wb");
            const char* changed[] = { sig };

            fwrite(original, 1, length, f);
            fclose(f);
            SSC_ServiceBuild(service, changed, 1, NULL, 0, 0);
        }
        ToriMem_Free(ToriMem_Compiler(), original);
    }
    start = now_ms();
    {
        char why[256];

        SSC_ServiceSave(service, 0, why, sizeof(why));
    }
    printf("save: %.1f ms\n", now_ms() - start);
    start = now_ms();
    SSC_ServiceClose(service);
    printf("close: %.1f ms\n", now_ms() - start);
    return 0;
}

int
main(int argc, char** argv)
{
    const char* tmp = getenv("TMPDIR");
    int rc;

    setvbuf(stdout, NULL, _IONBF, 0);
    ToriMem_Init();
    if( argc >= 6 && strcmp(argv[1], "--bench") == 0 )
    {
        rc = bench(argc, argv);
        ToriMem_Shutdown();
        return rc;
    }
    if( !tmp )
        tmp = getenv("TEMP");
    if( !tmp )
        tmp = "/tmp";
    g_clock = time(NULL) - 100000;
    snprintf(g_root, sizeof(g_root), "%s/ssc_service_test_%ld", tmp, (long)time(NULL));
    make_dir(g_root);
    snprintf(g_content, sizeof(g_content), "%s/content", g_root);
    snprintf(g_scripts, sizeof(g_scripts), "%s/scripts", g_content);
    snprintf(g_pack, sizeof(g_pack), "%s/pack", g_content);
    snprintf(g_list_dir, sizeof(g_list_dir), "%s/pack/w", g_content);
    snprintf(g_sources, sizeof(g_sources), "%s/script.packsources", g_list_dir);
    snprintf(g_state, sizeof(g_state), "%s/state", g_root);
    snprintf(g_cli, sizeof(g_cli), "%s/cli", g_root);
    run_sequence();
    run_sources_sequence();
    printf("ssc_service: %d checks, %d failed (under %s)\n", g_checks, g_failures, g_root);
    for( int i = 0; i < g_group_count; i++ )
        ToriMem_Free(ToriMem_Compiler(), g_groups[i].bytes);
    g_group_count = 0;
    ToriMem_Shutdown();
    return g_failures ? 1 : 0;
}

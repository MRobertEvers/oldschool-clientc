/*
 * The config store's gather (engine/dat2/task_dat2_cfgstore_gather.c) when
 * the cache cannot answer at once, and when it answers without what the store
 * needs. Against the real cache of the revision named on the command line:
 *
 *   late     every read held back for a while, as the browser's JS5 producer
 *            holds a read while the server is not up yet (a deploy's restart):
 *            the gather waits, has filed nothing while it waits, and then
 *            hands over exactly what a prompt gather hands over;
 *   noref    the reference table for the config archive answered absent (a
 *            directory with no cache in it): the gather stops the process,
 *            naming table 2, in a release build too. It used to carry on with
 *            a NULL table (the assert compiled out) and die three steps later
 *            as "torimem: FATAL: calloc size overflows" (2026-12-01);
 *   nogroup  a reference table without a config group the store needs: the
 *            same, naming the table and the group.
 *
 * Each case runs in a child process: two of them must abort, and the deferral
 * is read once per process.
 *
 *   make -C src test-cfgstore-gather OSRS_REV=osrs243
 */

#include "task/asyncio.h"
#include "cfgstore/cfgstore_disk.h"
#include "task/workers/task_workers.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "platform/platform_x_io.h"
#include "task/task_runner.h"

#include <assert.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int g_failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

static uint64_t
mono_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* The gather, set up the way the boot sets it up: a build cache over the
 * cache's executor, its asset queue the runner's. */
struct Lane
{
    struct RSCache profile;
    struct RSCache_Dat2Disk* disk;
    struct PlatformX_IO* px;
    struct Dat2BuildCache* bc;
    struct CacheProvider* provider;
    struct TaskRunner runner;
};

static int
lane_open(
    struct Lane* lane,
    char const* dir,
    char const* profile_name,
    int sparse)
{
    memset(lane, 0, sizeof(*lane));
    if( !RSCache_ProfileByName(profile_name, &lane->profile) )
    {
        printf("   no cache profile named %s\n", profile_name);
        return 0;
    }
    lane->disk = sparse ? RSCache_Dat2DiskNewSparseFromDirectory(dir) : RSCache_Dat2DiskNewFromDirectory(dir);
    if( !lane->disk )
    {
        printf("   cannot open %s\n", dir);
        return 0;
    }
    RSCache_Dat2DiskSetProfile(lane->disk, &lane->profile);
    lane->px = PlatformX_IO_New();
    assert(lane->px);
    PlatformX_IO_InitDat2Disk(lane->px, lane->disk);
    lane->runner.queue = ToriRS_TaskQueue_New();
    lane->runner.pass = ToriRS_Pass_New();
    lane->runner.px = lane->px;
    lane->runner.role = TASK_RUNNER_ROLE_LOAD;
    lane->runner.parallel = 1;
    lane->bc = dat2_buildcache_new();
    lane->provider = dat2_buildcache_as_provider(lane->bc);
    CacheProvider_SetProfile(lane->provider, &lane->profile);
    CacheProvider_SetAssetQueue(lane->provider, lane->runner.queue);
    CacheProvider_SetTaskWorkers(lane->provider, TaskWorkers_New(lane->runner.queue, lane->runner.queue, NULL));
    return 1;
}

/* Frames of the asset queue until the gather is done or `limit_ms` has
 * passed. Returns the ms it took; *waited_ms is how long it was still
 * running with nothing filed. */
static uint64_t
lane_gather(
    struct Lane* lane,
    struct CfgStore_Containers* out,
    uint64_t limit_ms,
    uint64_t* waited_ms)
{
    uint64_t const t0 = mono_ms();
    int steps = 0;

    memset(out, 0, sizeof(*out));
    *waited_ms = 0;
    ToriRS_TaskQueue_Add(lane->runner.queue, CreateTask_Dat2CfgStoreGather(lane->provider, out));
    while( lane->runner.queue->head && mono_ms() - t0 < limit_ms )
    {
        (void)TaskRunner_PumpToStandstill(&lane->runner, 1 << 20, &steps);
        if( lane->runner.queue->head && out->count == 0 )
            *waited_ms = mono_ms() - t0;
        if( lane->runner.queue->head )
            usleep(2000);
    }
    return mono_ms() - t0;
}

/* The containers as one line: how many, and an FNV-1a over every one's
 * table, archive, size, bytes and file ids, in order. */
static void
print_containers(
    char const* tag,
    struct CfgStore_Containers const* c)
{
    uint64_t h = 1469598103934665603ull;
    uint64_t bytes = 0;

#define MIX(v)                                                                                     \
    do                                                                                             \
    {                                                                                              \
        h ^= (uint64_t)(uint32_t)(v);                                                              \
        h *= 1099511628211ull;                                                                     \
    } while( 0 )
    for( int i = 0; i < c->count; i++ )
    {
        struct CfgStore_Container const* k = &c->items[i];
        MIX(k->table);
        MIX(k->archive);
        MIX(k->size);
        MIX(k->file_count);
        for( int b = 0; b < k->size; b++ )
            MIX(k->bytes[b]);
        for( int f = 0; f < k->file_count; f++ )
            MIX(k->file_ids[f]);
        bytes += (uint64_t)k->size;
    }
#undef MIX
    printf("%s containers=%d bytes=%llu fnv=%016llx\n", tag, c->count, (unsigned long long)bytes,
        (unsigned long long)h);
}

static int
case_prompt(
    char const* cache,
    char const* profile)
{
    struct Lane lane;
    struct CfgStore_Containers out;
    uint64_t waited;

    if( !lane_open(&lane, cache, profile, 0) )
        return 2;
    (void)lane_gather(&lane, &out, 60000, &waited);
    if( lane.runner.queue->head )
        return 3;
    print_containers("RESULT", &out);
    return 0;
}

/* Every read held LATE_MS, the way a read waits in the browser's producer
 * while the server is not up. */
#define LATE_MS 600

static int
case_late(
    char const* cache,
    char const* profile)
{
    struct Lane lane;
    struct CfgStore_Containers out;
    uint64_t waited;
    uint64_t took;
    char ms[16];

    snprintf(ms, sizeof(ms), "%d", LATE_MS);
    setenv("TORIRS_IO_DEFER_MS", ms, 1);
    if( !lane_open(&lane, cache, profile, 0) )
        return 2;
    took = lane_gather(&lane, &out, 120000, &waited);
    if( lane.runner.queue->head )
        return 3;
    printf("WAITED %llu ms with nothing filed, done in %llu ms\n", (unsigned long long)waited,
        (unsigned long long)took);
    print_containers("RESULT", &out);
    return 0;
}

static int
case_noref(
    char const* empty_dir,
    char const* profile)
{
    struct Lane lane;
    struct CfgStore_Containers out;
    uint64_t waited;

    if( !lane_open(&lane, empty_dir, profile, 1) )
        return 2;
    (void)lane_gather(&lane, &out, 60000, &waited);
    /* Reaching here is the failure: it carried on. */
    printf("CARRIED ON containers=%d\n", out.count);
    return 0;
}

static int
case_nogroup(
    char const* cache,
    char const* profile)
{
    struct Lane lane;
    struct CfgStore_Containers out;
    uint64_t waited;
    int const* groups;
    int const ngroups = CfgStore_ConfigGroups(&groups);
    struct RSCache_ReferenceTable* configs;
    struct RSCache_Dat2DiskArchive* raw;

    if( !lane_open(&lane, cache, profile, 0) )
        return 2;
    /* A first gather files the real reference table; then one group the
     * store needs is struck from it, and the second gather finds it filed. */
    (void)lane_gather(&lane, &out, 60000, &waited);
    if( lane.runner.queue->head )
        return 3;
    if( !dat2_buildcache_reference_table_get(lane.bc, RSCACHE_DAT2_TABLE_CONFIGS) || ngroups < 2 )
        return 4;
    /* The one filed is the disk's as well: a table of its own is filed instead. */
    raw = RSCache_Dat2DiskArchiveNewLoad(lane.disk, RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID,
        RSCache_Dat2DiskTableId(lane.disk, RSCACHE_DAT2_TABLE_CONFIGS));
    assert(raw);
    configs = RSCache_ReferenceTableNewDecode(raw->data, raw->data_size);
    assert(configs);
    RSCache_Dat2DiskArchiveFree(raw);
    dat2_buildcache_reference_table_add(lane.bc, RSCACHE_DAT2_TABLE_CONFIGS, configs);
    RSCache_ReferenceTableEdit(configs);
    RSCache_ReferenceTableSetHasArchive(configs, groups[1], false);
    printf("STRUCK group %d\n", groups[1]);
    fflush(stdout);
    (void)lane_gather(&lane, &out, 60000, &waited);
    printf("CARRIED ON containers=%d\n", out.count);
    return 0;
}

/* One case in a child: its stdout and stderr into `log`, its wait status
 * returned. */
static int
run_child(
    char const* self,
    char const* which,
    char const* arg,
    char const* profile,
    char const* log)
{
    pid_t pid;
    int status = 0;

    fflush(stdout);
    pid = fork();
    assert(pid >= 0);
    if( pid == 0 )
    {
        FILE* f = freopen(log, "w", stdout);
        assert(f);
        (void)f;
        dup2(fileno(stdout), fileno(stderr));
        setvbuf(stdout, NULL, _IONBF, 0);
        execl(self, self, "--case", which, arg, profile, (char*)NULL);
        _exit(127);
    }
    while( waitpid(pid, &status, 0) < 0 )
        ;
    return status;
}

static char*
slurp(char const* path)
{
    FILE* f = fopen(path, "rb");
    long n;
    char* s;

    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    s = malloc((size_t)n + 1);
    assert(s);
    if( fread(s, 1, (size_t)n, f) != (size_t)n )
        n = 0;
    s[n] = '\0';
    fclose(f);
    return s;
}

static char*
line_of(
    char const* text,
    char const* prefix)
{
    char const* at = text ? strstr(text, prefix) : NULL;
    size_t n;
    char* line;

    if( !at )
        return NULL;
    n = strcspn(at, "\n");
    line = malloc(n + 1);
    assert(line);
    memcpy(line, at, n);
    line[n] = '\0';
    return line;
}

int
main(
    int argc,
    char** argv)
{
    char const* cache;
    char const* profile;
    char tmp[512];
    char empty[600];
    char log_prompt[600], log_late[600], log_noref[600], log_nogroup[600];
    char* prompt_text;
    char* late_text;
    char* text;
    char* prompt_line;
    char* late_line;
    char* waited_line;
    char want[160];
    int status;

    if( argc == 5 && strcmp(argv[1], "--case") == 0 )
    {
        if( strcmp(argv[2], "prompt") == 0 )
            return case_prompt(argv[3], argv[4]);
        if( strcmp(argv[2], "late") == 0 )
            return case_late(argv[3], argv[4]);
        if( strcmp(argv[2], "noref") == 0 )
            return case_noref(argv[3], argv[4]);
        if( strcmp(argv[2], "nogroup") == 0 )
            return case_nogroup(argv[3], argv[4]);
        return 2;
    }
    if( argc < 3 )
    {
        printf("usage: %s <dat2 cache dir> <profile, e.g. osrs243>\n", argv[0]);
        return 2;
    }
    cache = argv[1];
    profile = argv[2];
    {
        struct stat st;
        if( stat(cache, &st) != 0 )
        {
            printf("cfgstore_gather_test: SKIP, %s is not here\n", cache);
            return 0;
        }
    }
    snprintf(tmp, sizeof(tmp), "%s", getenv("TMPDIR") && getenv("TMPDIR")[0] ? getenv("TMPDIR") : "/tmp");
    snprintf(empty, sizeof(empty), "%s/cfgstore_gather_test_%d", tmp, (int)getpid());
    if( mkdir(empty, 0700) != 0 )
    {
        printf("cannot make %s\n", empty);
        return 2;
    }
    snprintf(log_prompt, sizeof(log_prompt), "%s/prompt.log", empty);
    snprintf(log_late, sizeof(log_late), "%s/late.log", empty);
    snprintf(log_noref, sizeof(log_noref), "%s/noref.log", empty);
    snprintf(log_nogroup, sizeof(log_nogroup), "%s/nogroup.log", empty);

    printf("TEST: %s (%s): a gather whose reads are held back waits, then hands over the same containers\n",
        cache, profile);
    status = run_child(argv[0], "prompt", cache, profile, log_prompt);
    prompt_text = slurp(log_prompt);
    prompt_line = line_of(prompt_text, "RESULT ");
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0 && prompt_line, "the prompt gather did not finish:\n%s",
        prompt_text ? prompt_text : "");
    status = run_child(argv[0], "late", cache, profile, log_late);
    late_text = slurp(log_late);
    late_line = line_of(late_text, "RESULT ");
    waited_line = line_of(late_text, "WAITED ");
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0 && late_line, "the late gather did not finish:\n%s",
        late_text ? late_text : "");
    if( prompt_line && late_line )
    {
        unsigned long long waited = 0;
        CHECK(strcmp(prompt_line, late_line) == 0, "late %s != prompt %s", late_line, prompt_line);
        CHECK(waited_line && sscanf(waited_line, "WAITED %llu", &waited) == 1 && waited >= LATE_MS / 2,
            "the gather did not wait for its reads (%s)", waited_line ? waited_line : "no WAITED line");
        printf("   %s\n   %s\n", waited_line ? waited_line : "", late_line);
    }

    printf("TEST: no reference table for the config archive: the gather stops, naming table 2\n");
    status = run_child(argv[0], "noref", empty, profile, log_noref);
    text = slurp(log_noref);
    snprintf(want, sizeof(want), "cfgstore: FATAL: no reference table for table %d (configs)",
        (int)RSCACHE_DAT2_TABLE_CONFIGS);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT, "the gather did not abort (status %#x):\n%s",
        status, text ? text : "");
    CHECK(text && strstr(text, want), "no \"%s\" line:\n%s", want, text ? text : "");
    if( text && strstr(text, want) )
        printf("   %s\n", line_of(text, "cfgstore: FATAL"));
    free(text);

    printf("TEST: a reference table without a config group the store needs: the gather stops, naming both\n");
    status = run_child(argv[0], "nogroup", cache, profile, log_nogroup);
    text = slurp(log_nogroup);
    {
        int const* groups;
        (void)CfgStore_ConfigGroups(&groups);
        snprintf(want, sizeof(want), "cfgstore: FATAL: the reference table for table %d (configs) has no group %d",
            (int)RSCACHE_DAT2_TABLE_CONFIGS, groups[1]);
    }
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT, "the gather did not abort (status %#x):\n%s",
        status, text ? text : "");
    CHECK(text && strstr(text, want), "no \"%s\" line:\n%s", want, text ? text : "");
    if( text && strstr(text, want) )
        printf("   %s\n", line_of(text, "cfgstore: FATAL"));
    free(text);

    {
        char rm[700];
        snprintf(rm, sizeof(rm), "rm -rf '%s'", empty);
        if( system(rm) != 0 )
            printf("   could not remove %s\n", empty);
    }
    if( g_failures )
    {
        printf("cfgstore_gather_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("cfgstore_gather_test: PASS\n");
    return 0;
}
